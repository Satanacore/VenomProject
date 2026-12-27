#include "spidey_interp.h"

#include <atomic>
#include <cstdint>

#define HLSL_CPU
#include "common/rt64_hlslpp.h"
#include "hle/rt64_application.h"
#include "hle/rt64_game_frame.h"
#include "hle/rt64_state.h"
#include "hle/rt64_workload_queue.h"
#include "gbi/rt64_gbi_extended.h"
#include "gbi/rt64_gbi_f3dex2.h"
#include "rt64_extended_gbi.h"

namespace {

static constexpr int kMaxDlDepth = 32;

static RT64::GBIFunction s_orig_mtx   = nullptr;
static RT64::GBIFunction s_orig_dl    = nullptr;
static RT64::GBIFunction s_orig_enddl = nullptr;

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
            // Use G_EX_ID_AUTO + G_EX_ORDER_AUTO with decomposed rigid interpolation so RT64's
            // mesh/texture call-hash + closest-transform matcher tracks every building seamlessly
            // across Spider-Man's double-buffered DL pool (0x8010EEA8 / 0x80118B08) and frustum
            // culling shifts — eliminating building stutter when turning the camera!
            s_cur_tagged_world++;
            state->rsp->matrixId(
                G_EX_ID_AUTO,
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
                /*order=*/G_EX_ORDER_AUTO,
                /*aspect=*/G_EX_ASPECT_AUTO,
                /*editable=*/G_EX_EDIT_NONE,
                /*idIsAddress=*/false,
                /*editGroup=*/false
            );
        }
    }

    if (s_orig_mtx) s_orig_mtx(state, dl);
}

} // namespace

void spidey_interp_hook_gbi(RT64::GBI* gbi) {
    if (!gbi) return;
    RT64::GBI_EXTENDED::initialize();
    s_orig_mtx   = gbi->map[F3DEX2_G_MTX];
    s_orig_dl    = gbi->map[F3DEX2_G_DL];
    s_orig_enddl = gbi->map[F3DEX2_G_ENDDL];
    gbi->map[F3DEX2_G_MTX]   = &spidey_gbi_mtx;
    gbi->map[F3DEX2_G_DL]    = &spidey_gbi_dl;
    gbi->map[F3DEX2_G_ENDDL] = &spidey_gbi_enddl;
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
