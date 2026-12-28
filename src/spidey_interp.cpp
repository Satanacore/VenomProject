#include "spidey_interp.h"
#include "spidey_menu.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

#define HLSL_CPU
#include "common/rt64_hlslpp.h"
#include "hle/rt64_application.h"
#include "hle/rt64_game_frame.h"
#include "hle/rt64_rdp.h"
#include "hle/rt64_rsp.h"
#include "hle/rt64_state.h"
#include "hle/rt64_workload_queue.h"
#include "gbi/rt64_gbi_extended.h"
#include "gbi/rt64_gbi_f3dex2.h"
#include "rt64_extended_gbi.h"

namespace {

static constexpr int kMaxDlDepth = 32;

static RT64::GBIFunction s_orig_mtx        = nullptr;
static RT64::GBIFunction s_orig_vtx        = nullptr;
static RT64::GBIFunction s_orig_dl         = nullptr;
static RT64::GBIFunction s_orig_enddl      = nullptr;
static RT64::GBIFunction s_orig_setscissor = nullptr;
static RT64::GBIFunction s_orig_fillrect   = nullptr;
static RT64::GBIFunction s_orig_movemem    = nullptr;
static RT64::GBIFunction s_orig_moveword   = nullptr;

// Physical RDRAM address of the 4-vertex Spidey Compass directional arrow mesh (0x800E5E08).
static constexpr uint32_t kCompassArrowVtxPhys = 0x000E5E08u;
static constexpr uint32_t kCompassArrowMtxId   = 0x7000C001u;

// Per-display-list-execution shadow state (runs on the single graphics/DL thread under send_dl mutex)
static uint32_t s_dl_addr_stack[kMaxDlDepth]{};
static uint32_t s_dl_bone_seq[kMaxDlDepth]{};
static int      s_dl_depth = 0;
static uint32_t s_frame_proj_seq = 0;

static std::atomic<uint32_t> s_last_tagged_projs{ 0 };
static std::atomic<uint32_t> s_last_tagged_world{ 0 };
static uint32_t s_cur_tagged_projs = 0;
static uint32_t s_cur_tagged_world = 0;

static inline uint32_t hash_transform_id(uint32_t sub_dl_phys, uint32_t bone_idx) {
    // FNV-1a mix producing a stable, non-zero, non-AUTO (0xFFFFFFFF) semantic ID
    uint32_t h = 2166136261u;
    h ^= (sub_dl_phys & 0x00FFFFFFu);
    h *= 16777619u;
    h ^= (bone_idx + 1u);
    h *= 16777619u;
    // Keep bit 31 clear so camera projection IDs (0xC0000000+) never collide with world IDs
    h = (h & 0x7FFFFFFFu);
    if (h == 0u || h == G_EX_ID_AUTO) h = 0x10000001u;
    return h;
}

static uint32_t peek_upcoming_sub_dl(RT64::State* state, RT64::DisplayList* cur_dl) {
    if (!state || !cur_dl) return 0u;
    // Spider-Man's render bucket loop (0x800D0078 & 0x800D0668) emits G_MTX immediately followed by G_DL (0xDE)
    // (or separated by 1 state command like G_GEOMETRYMODE / G_MOVEWORD).
    for (int step = 1; step <= 2; ++step) {
        RT64::DisplayList* nxt = cur_dl + step;
        uint8_t op = static_cast<uint8_t>(nxt->w0 >> 24);
        if (op == 0xDFu) break; // G_ENDDL
        if (op == 0xDAu) break; // Another G_MTX before any G_DL
        if (op == 0xDEu) {      // G_DL
            uint32_t seg_addr = nxt->w1;
            uint32_t phys = state->rsp->fromSegmentedMasked(seg_addr) & 0x00FFFFFFu;
            if (phys >= 0x1000u && phys < 0x007F0000u) {
                return phys;
            }
            break;
        }
    }
    return 0u;
}

static void spidey_gbi_dl(RT64::State* state, RT64::DisplayList** dl) {
    if (state && dl && *dl) {
        const uint8_t branch = static_cast<uint8_t>((*dl)->p0(16, 8));
        const uint32_t sub_phys = state->rsp->fromSegmentedMasked((*dl)->w1) & 0x00FFFFFFu;
        if (branch == 0) {
            if (s_dl_depth < kMaxDlDepth) {
                s_dl_addr_stack[s_dl_depth] = sub_phys;
                s_dl_bone_seq[s_dl_depth] = 0;
                s_dl_depth++;
            }
        } else if (s_dl_depth > 0) {
            s_dl_addr_stack[s_dl_depth - 1] = sub_phys;
            s_dl_bone_seq[s_dl_depth - 1] = 0;
        }
    }
    if (s_orig_dl) s_orig_dl(state, dl);
}

static void spidey_gbi_enddl(RT64::State* state, RT64::DisplayList** dl) {
    if (s_dl_depth > 0) {
        s_dl_depth--;
    }
    if (s_orig_enddl) s_orig_enddl(state, dl);
}

static bool peek_is_compass_arrow_mtx(RT64::State* state, RT64::DisplayList* cur_dl) {
    if (!state || !state->rsp || !cur_dl) return false;
    // FUN_80029e60 emits G_MTX MODELVIEW|LOAD followed by 7 RDP/RSP commands and G_VTX 0x800E5E08.
    for (int step = 1; step <= 12; ++step) {
        RT64::DisplayList* nxt = cur_dl + step;
        uint8_t op = static_cast<uint8_t>(nxt->w0 >> 24);
        if (op == 0xDFu || op == 0xDAu || op == 0xDEu) break;
        if (op == F3DEX2_G_VTX) {
            uint32_t phys = state->rsp->fromSegmentedMasked(nxt->w1) & 0x00FFFFFFu;
            return (phys == kCompassArrowVtxPhys);
        }
    }
    return false;
}

static void spidey_gbi_vtx(RT64::State* state, RT64::DisplayList** dl) {
    if (state && state->rsp && state->rdp && dl && *dl) {
        const uint32_t phys = state->rsp->fromSegmentedMasked((*dl)->w1) & 0x00FFFFFFu;
        if (phys == kCompassArrowVtxPhys) {
            // FUN_80029e60 omits clearing G_CULL_BACK (0x0400), G_AC_THRESHOLD / G_ZS_PRIM
            // (otherModeL bits 0..2), and G_CYC_1CYCLE (otherModeH bits 20..21). Whenever the
            // last 3D draw before the HUD left G_CULL_BACK, G_ZS_PRIM, G_AC_THRESHOLD, or
            // 2-cycle/copy mode enabled, the 2-triangle compass arrow vanished completely.
            // Force clean, cull-free 1-cycle 2D HUD state immediately before loading arrow vertices.
            state->rsp->modifyGeometryMode(~(state->rsp->cullBothMask | 0x001F0001u), 0x00200004u);
            state->rsp->setOtherModeH(2u, G_MDSFT_CYCLETYPE, G_CYC_1CYCLE);
            state->rsp->setOtherModeL(3u, 0u, G_AC_NONE | G_ZS_PIXEL);
        }
    }
    if (s_orig_vtx) s_orig_vtx(state, dl);
}

static void spidey_gbi_mtx(RT64::State* state, RT64::DisplayList** dl) {
    if (state && state->rsp && dl && *dl) {
        const uint8_t raw_params = static_cast<uint8_t>((*dl)->p0(0, 8));
        const uint8_t params = raw_params ^ state->rsp->pushMask;
        const bool is_proj = (params & state->rsp->projMask) != 0;

        if (is_proj) {
            // Use G_EX_ID_AUTO for camera/scene projections so RT64's minimum-difference scene matcher
            // matches every 3D camera seamlessly even when dynamic shadow/HUD/sky projections appear or disappear!
            s_frame_proj_seq++;
            s_cur_tagged_projs++;
            state->rsp->matrixId(
                G_EX_ID_AUTO,
                /*push=*/false,
                /*proj=*/true,
                /*decompose=*/false,
                /*pos=*/G_EX_COMPONENT_AUTO,
                /*rot=*/G_EX_COMPONENT_AUTO,
                /*scale=*/G_EX_COMPONENT_AUTO,
                /*skew=*/G_EX_COMPONENT_AUTO,
                /*persp=*/G_EX_COMPONENT_AUTO,
                /*vpos=*/G_EX_COMPONENT_SKIP,
                /*vtc=*/G_EX_COMPONENT_SKIP,
                /*tile=*/G_EX_COMPONENT_AUTO,
                /*lookat=*/G_EX_COMPONENT_AUTO,
                /*order=*/G_EX_ORDER_AUTO,
                /*aspect=*/G_EX_ASPECT_AUTO,
                /*editable=*/G_EX_EDIT_NONE,
                /*idIsAddress=*/false,
                /*editGroup=*/false
            );
        } else {
            // ModelView matrix: buildings, rooftops, Spider-Man bones, enemies, props.
            // Give the Spidey Compass arrow (0x800E5E08) a dedicated stable matrix ID so it
            // smoothly interpolates rotation at high refresh rates and NEVER cross-matches with
            // other untextured 2-triangle orthographic HUD elements.
            const bool is_compass = peek_is_compass_arrow_mtx(state, *dl);
            s_cur_tagged_world++;
            state->rsp->matrixId(
                is_compass ? kCompassArrowMtxId : G_EX_ID_AUTO,
                /*push=*/false,
                /*proj=*/false,
                /*decompose=*/true,
                /*pos=*/G_EX_COMPONENT_AUTO,
                /*rot=*/G_EX_COMPONENT_AUTO,
                /*scale=*/G_EX_COMPONENT_AUTO,
                /*skew=*/G_EX_COMPONENT_AUTO,
                /*persp=*/G_EX_COMPONENT_AUTO,
                /*vpos=*/G_EX_COMPONENT_SKIP,
                /*vtc=*/G_EX_COMPONENT_SKIP,
                /*tile=*/G_EX_COMPONENT_AUTO,
                /*lookat=*/G_EX_COMPONENT_AUTO,
                /*order=*/is_compass ? G_EX_ORDER_LINEAR : G_EX_ORDER_AUTO,
                /*aspect=*/G_EX_ASPECT_AUTO,
                /*editable=*/G_EX_EDIT_NONE,
                /*idIsAddress=*/false,
                /*editGroup=*/false
            );
        }
    }

    if (s_orig_mtx) s_orig_mtx(state, dl);
}

static void spidey_gbi_setscissor(RT64::State* state, RT64::DisplayList** dl) {
    if (state && state->rdp && dl && *dl && spidey_settings_get().aspect_mode == 1) {
        const uint8_t mode = static_cast<uint8_t>((*dl)->p1(24, 2));
        int32_t ulx = static_cast<int32_t>((*dl)->p0(12, 12));
        int32_t uly = static_cast<int32_t>((*dl)->p0(0, 12));
        int32_t lrx = static_cast<int32_t>((*dl)->p1(12, 12));
        int32_t lry = static_cast<int32_t>((*dl)->p1(0, 12));

        // Spider-Man (2000) N64 clamps full-screen scissors inward by its CRT TV overscan margin
        // (8px on 640x480 -> [8..631], 4-8px on 320x240 -> [4..315]). Because fbPair.scissorRect
        // starts at [0..fbW] from the initial clear, that 8px inset defeats RT64's coversWholeWidth
        // check and forces all 3D scenes into a 4:3 pillarbox. Snap full-width CRT-inset scissors
        // back to [0..fbW] when 16:9 Widescreen Expand is active, leaving narrow sub-rects untouched.
        const int32_t fbW = static_cast<int32_t>(state->rdp->colorImage.width);
        if (fbW >= 256) {
            const int32_t fbW_fx = fbW * 4;
            const int32_t margin_fx = (fbW >= 480) ? 64 : 40; // 16px on 640w, 10px on 320w
            if (ulx >= 0 && ulx <= margin_fx && lrx >= (fbW_fx - margin_fx) && lrx <= fbW_fx) {
                ulx = 0;
                lrx = fbW_fx;
            }
        }
        state->rdp->setScissor(mode, ulx, uly, lrx, lry);
        return;
    }
    if (s_orig_setscissor) s_orig_setscissor(state, dl);
}

static void spidey_gbi_fillrect(RT64::State* state, RT64::DisplayList** dl) {
    if (state && state->rdp && dl && *dl && spidey_settings_get().aspect_mode == 1) {
        int32_t ulx = static_cast<int32_t>((*dl)->p1(12, 12));
        int32_t uly = static_cast<int32_t>((*dl)->p1(0, 12));
        int32_t lrx = static_cast<int32_t>((*dl)->p0(12, 12));
        int32_t lry = static_cast<int32_t>((*dl)->p0(0, 12));

        // Widen full-width CRT-inset G_FILLRECTs (Z-buffer clear 0xF69DC75C 0x00020020 and
        // cutscene letterbox/fade bars) to full [0..fbW] so the entire 16:9 depth & color targets
        // clear cleanly edge-to-edge without leaving uninitialized margins.
        const int32_t fbW = static_cast<int32_t>(state->rdp->colorImage.width);
        if (fbW >= 256) {
            const int32_t fbW_fx = fbW * 4;
            const int32_t margin_fx = (fbW >= 480) ? 64 : 40;
            if (ulx >= 0 && ulx <= margin_fx && lrx >= (fbW_fx - margin_fx) && lrx <= fbW_fx) {
                ulx = 0;
                lrx = fbW_fx;
            }
        }
        state->rdp->fillRect(ulx, uly, lrx, lry);
        return;
    }
    if (s_orig_fillrect) s_orig_fillrect(state, dl);
}

static void spidey_gbi_movemem(RT64::State* state, RT64::DisplayList** dl) {
    if (s_orig_movemem) s_orig_movemem(state, dl);
    if (state && state->rsp && state->rdp && dl && *dl && spidey_settings_get().aspect_mode == 1) {
        const uint8_t index = static_cast<uint8_t>((*dl)->p0(0, 8));
        if (index == F3DEX2_G_MV_VIEWPORT && state->rsp->viewportStackSize > 0) {
            const float fbW = static_cast<float>(state->rdp->colorImage.width);
            if (fbW >= 256.0f) {
                auto& vp = state->rsp->viewportStack[state->rsp->viewportStackSize - 1];
                const float halfW = std::fabs(vp.scale.x);
                const float left  = vp.translate.x - halfW;
                const float right = vp.translate.x + halfW;
                const float margin_px = (fbW >= 480.0f) ? 16.0f : 10.0f;
                if (left >= -2.0f && left <= margin_px && right >= (fbW - margin_px) && right <= (fbW + 2.0f)) {
                    vp.scale.x = (vp.scale.x < 0.0f) ? (-fbW * 0.5f) : (fbW * 0.5f);
                    vp.translate.x = fbW * 0.5f;
                    state->rsp->viewportChanged = true;
                }
            }
        }
    }
}

static void spidey_gbi_moveword(RT64::State* state, RT64::DisplayList** dl) {
    if (state && state->rsp && dl && *dl) {
        const uint8_t type = static_cast<uint8_t>((*dl)->p0(16, 8));
        if (type == G_MW_FOG && spidey_get_current_screen_id() == 15u) {
            const float draw_mult = std::clamp(spidey_settings_get().draw_distance_mult, 1.0f, 2.5f);
            const int16_t raw_mul = static_cast<int16_t>((*dl)->p1(16, 16));
            const int16_t raw_off = static_cast<int16_t>((*dl)->p1(0, 16));
            if (draw_mult > 1.001f && raw_mul > 0) {
                // Push fog start & end distances outward proportionally with draw_distance_mult
                // using RT64's native float RSPFog (avoiding N64 int16_t overflow past 32767)
                // while keeping fog alpha = (raw_mul + raw_off) ~= 256 at the extended far plane
                // so distant rooftops fade smoothly into atmospheric fog without exposing the void.
                const float far_alpha  = static_cast<float>(raw_mul) + static_cast<float>(raw_off);
                const float scaled_mul = static_cast<float>(raw_mul) * draw_mult;
                const float scaled_off = far_alpha - scaled_mul;
                state->rsp->fog.mul    = scaled_mul;
                state->rsp->fog.offset = scaled_off;
                state->rsp->fogChanged = true;
                return;
            }
        }
    }
    if (s_orig_moveword) s_orig_moveword(state, dl);
}

} // namespace

void spidey_interp_hook_gbi(RT64::GBI* gbi) {
    if (!gbi) return;
    RT64::GBI_EXTENDED::initialize();
    s_orig_mtx        = gbi->map[F3DEX2_G_MTX];
    s_orig_vtx        = gbi->map[F3DEX2_G_VTX];
    s_orig_dl         = gbi->map[F3DEX2_G_DL];
    s_orig_enddl      = gbi->map[F3DEX2_G_ENDDL];
    s_orig_setscissor = gbi->map[0xEDu]; // G_SETSCISSOR
    s_orig_fillrect   = gbi->map[0xF6u]; // G_FILLRECT
    s_orig_movemem    = gbi->map[F3DEX2_G_MOVEMEM];
    s_orig_moveword   = gbi->map[F3DEX2_G_MOVEWORD];

    gbi->map[F3DEX2_G_MTX]      = &spidey_gbi_mtx;
    gbi->map[F3DEX2_G_VTX]      = &spidey_gbi_vtx;
    gbi->map[F3DEX2_G_DL]       = &spidey_gbi_dl;
    gbi->map[F3DEX2_G_ENDDL]    = &spidey_gbi_enddl;
    gbi->map[0xEDu]             = &spidey_gbi_setscissor;
    gbi->map[0xF6u]             = &spidey_gbi_fillrect;
    gbi->map[F3DEX2_G_MOVEMEM]  = &spidey_gbi_movemem;
    gbi->map[F3DEX2_G_MOVEWORD] = &spidey_gbi_moveword;
}

void spidey_interp_begin_frame(RT64::State* state) {
    s_last_tagged_projs.store(s_cur_tagged_projs);
    s_last_tagged_world.store(s_cur_tagged_world);
    s_cur_tagged_projs = 0;
    s_cur_tagged_world = 0;
    s_dl_depth = 0;
    s_frame_proj_seq = 0;

    if (!state) return;

    // Inform RT64 explicitly that Spider-Man's native logic tick rate is strictly 30Hz (2 VIs/tick)
    // so RT64 smoothly interpolates 2x (60), 4x (120), 6x (180), or 8x (240) frames per tick without
    // ever altering game speed, physics, or timers.
    state->setRefreshRate(30);

    // Enable decomposed + tile/lookat interpolation on default ModelView group
    if (state->rsp) {
        state->rsp->matrixId(
            G_EX_ID_AUTO,
            false, false, true,
            G_EX_COMPONENT_AUTO, G_EX_COMPONENT_AUTO, G_EX_COMPONENT_AUTO,
            G_EX_COMPONENT_AUTO, G_EX_COMPONENT_AUTO,
            G_EX_COMPONENT_SKIP, G_EX_COMPONENT_SKIP,
            G_EX_COMPONENT_AUTO, G_EX_COMPONENT_AUTO,
            G_EX_ORDER_AUTO, G_EX_ASPECT_AUTO, G_EX_EDIT_NONE,
            false, false
        );
    }
}

SpideyInterpStats spidey_interp_get_stats(RT64::Application* app) {
    SpideyInterpStats st{};
    st.tagged_projs = s_last_tagged_projs.load();
    st.tagged_world = s_last_tagged_world.load();
    if (!app || !app->workloadQueue) return st;

    const auto& wq = *app->workloadQueue;
    const uint32_t idx = wq.curFrameIndex;
    if (idx < wq.gameFrames.size()) {
        const auto& gf = wq.gameFrames[idx];
        for (uint32_t w : gf.workloads) {
            if (w >= gf.frameMap.workloads.size()) continue;
            const auto& wm = gf.frameMap.workloads[w];
            if (!wm.mapped) continue;
            for (const auto& vp : wm.viewProjections) {
                st.total_projs++;
                if (vp.mapped) st.matched_projs++;
            }
            for (const auto& xf : wm.transforms) {
                st.total_world++;
                if (xf.mapped) st.matched_world++;
            }
        }
    }
    return st;
}
