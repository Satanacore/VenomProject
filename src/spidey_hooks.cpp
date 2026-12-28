#include <thread>
#include <windows.h>
#include <windows.h>
#include "recomp.h"
#include "funcs.h"
#include "spidey_input.h"
#include "spidey_mempak.h"
#include "spidey_menu.h"
#include "spidey_subtitles.h"
#include "spidey_bug_logger.h"
#include "spidey_paths.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdarg>
#include <cmath>
#include <mutex>

extern std::recursive_mutex g_spidey_n64_cpu_mtx;
extern "C" int g_spidey_autotest;
extern "C" uint32_t g_spidey_mainloop_ticks;

extern "C" void spidey_log_hex(const char* tag, uint32_t val);
extern "C" void spidey_diag_log(const char* fmt, ...) {
    static FILE* f = nullptr;
    if (!f) f = fopen(spidey_path("spidey_diag.log").c_str(), "a");
    char msg[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (f) {
        fputs(msg, f);
        fflush(f);
    }
    // Mirror notable diagnostics, guards, warnings, and errors into spidey_bug_report.log
    if (strstr(msg, "MEMSET_GUARD") || strstr(msg, "BLOCKED") || strstr(msg, "NULL_JUMP")) {
        spidey_buglog_write(SPIDEY_LOG_BUG, "HOOK", "%s", msg);
    } else if (strstr(msg, "WARN") || strstr(msg, "FAIL") || strstr(msg, "ERROR")) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "HOOK", "%s", msg);
    } else if (strstr(msg, "CGAME_RUN") || strstr(msg, "ENSURE") || strstr(msg, "SEED")) {
        spidey_buglog_write(SPIDEY_LOG_INFO, "HOOK", "%s", msg);
    }
}
extern "C" void spidey_alloc_impl(uint8_t* rdram, recomp_context* ctx);
extern "C" void spidey_pi_rom_read_impl(uint8_t* rdram, recomp_context* ctx);
extern "C" void spidey_submit_gfx_task(uint8_t* rdram, recomp_context* ctx);

extern "C" const char* spidey_get_leaf(int back);
extern "C" void spidey_hook_memset(uint8_t* rdram, recomp_context* ctx) {
    uint32_t dst = (uint32_t)ctx->r4;
    uint8_t  val = (uint8_t)(ctx->r5 & 0xFFu);
    uint32_t len = (uint32_t)ctx->r6;
    ctx->r2 = (int64_t)(int32_t)dst;
    if (len == 0) return;
    if (dst < 0x800E0000u || dst >= 0x80800000u || len > 0x00720000u || (dst + len) > 0x80800000u) {
        static int bad_ms = 0;
        if (++bad_ms <= 40) {
            spidey_diag_log("[MEMSET_GUARD] #%d BLOCKED dst=%08X val=%02X len=%08X ra=%08X sp=%08X chain=%s->%s->%s->%s\n",
                bad_ms, dst, (unsigned)val, len, (uint32_t)ctx->r31, (uint32_t)ctx->r29,
                spidey_get_leaf(4), spidey_get_leaf(3), spidey_get_leaf(2), spidey_get_leaf(1));
        }
        return;
    }
    uint32_t cur = dst;
    uint32_t end = dst + len;
    while (cur < end && (cur & 3u)) {
        MEM_B(0, (int32_t)cur) = val;
        cur++;
    }
    uint32_t wval = (uint32_t)val | ((uint32_t)val << 8) | ((uint32_t)val << 16) | ((uint32_t)val << 24);
    while (cur + 4u <= end) {
        MEM_W(0, (int32_t)cur) = (int32_t)wval;
        cur += 4u;
    }
    while (cur < end) {
        MEM_B(0, (int32_t)cur) = val;
        cur++;
    }
}

extern "C" void spidey_hook_pkr_open(uint8_t* rdram, recomp_context* ctx) {
    spidey_diag_log("[PKR_OPEN] a0=%08X a1=%08X sp=%08X\n", (uint32_t)ctx->r4, (uint32_t)ctx->r5, (uint32_t)ctx->r29);
    // native FUN_800ce3b0 stores a1 at [a0+4] itself; do not duplicate/modify.
}

extern "C" void spidey_hook_pkr_stream_open(uint8_t* rdram, recomp_context* ctx) {
    spidey_diag_log("[PKR_STREAM_OPEN] a0=%08X a1=%08X sp=%08X\n", (uint32_t)ctx->r4, (uint32_t)ctx->r5, (uint32_t)ctx->r29);
}

extern "C" void spidey_hook_pkr_chunk(uint8_t* rdram, recomp_context* ctx) {
    // NOTE: r7/a3 here is the destination buffer pointer, NOT an async flag.
    // Do not clobber it.
}

extern "C" void spidey_hook_pkr_read_sync(uint8_t* rdram, recomp_context* ctx) {
    // r7/a3 at FUN_800bb194 entry is the async queue flag. Force synchronous mode.
    // Do NOT touch the caller's stack: [caller_sp+0x10] is the 5th argument (page count=1).
    ctx->r7 = 0;
}

extern "C" void spidey_hook_pi_read(uint8_t* rdram, recomp_context* ctx) {
    int64_t roff = ctx->r5, sz = ctx->r6, dst = ctx->r7;
    ctx->r4 = roff;
    ctx->r5 = dst;
    ctx->r6 = sz;
    spidey_pi_rom_read_impl(rdram, ctx);
    ctx->r2 = 1;
}

extern "C" void spidey_hook_pi_async_read(uint8_t* rdram, recomp_context* ctx) {
    int64_t roff = ctx->r5, sz = ctx->r6, dst = ctx->r7;
    ctx->r4 = roff;
    ctx->r5 = dst;
    ctx->r6 = sz;
    spidey_pi_rom_read_impl(rdram, ctx);
}
extern "C" int g_in_native_tex_load = 0;
static void spidey_dump_wad_state(uint8_t* rdram, const char* tag) {
    spidey_diag_log("[WADSTATE %s] global(800FBF44): %08X %08X %08X %08X | texwad(80105090): %08X %08X %08X %08X %08X %08X %08X %08X | texmgr(801050E0): table=%08X count=%d cache=%d\n",
        tag,
        (uint32_t)MEM_W(0, S32(0x800FBF44u)), (uint32_t)MEM_W(4, S32(0x800FBF44u)), (uint32_t)MEM_W(8, S32(0x800FBF44u)), (uint32_t)MEM_W(12, S32(0x800FBF44u)),
        (uint32_t)MEM_W(0, S32(0x80105090u)), (uint32_t)MEM_W(4, S32(0x80105090u)), (uint32_t)MEM_W(8, S32(0x80105090u)), (uint32_t)MEM_W(12, S32(0x80105090u)),
        (uint32_t)MEM_W(16, S32(0x80105090u)), (uint32_t)MEM_W(20, S32(0x80105090u)), (uint32_t)MEM_W(24, S32(0x80105090u)), (uint32_t)MEM_W(28, S32(0x80105090u)),
        (uint32_t)MEM_W(0, S32(0x801050E0u)), (int32_t)MEM_W(4, S32(0x801050E0u)), (uint32_t)MEM_W(8, S32(0x801050E0u)));
}
extern "C" void spidey_ensure_wads_loaded(uint8_t* rdram, recomp_context* ctx) {
    static bool wad_init_done = false;
    if (wad_init_done) return;
    wad_init_done = true;
    spidey_dump_wad_state(rdram, "ensure_enter");

    // 1. Read TexWAD table (0x420 bytes = 262 textures/fonts) from ROM 0x0089E9CE into 0x803C0000
    recomp_context ic = *ctx;
    ic.r4 = 0x0089E9CE;
    ic.r5 = S32(0x803C0000u);
    ic.r6 = 0x420;
    spidey_pi_rom_read_impl(rdram, &ic);

    uint32_t tex_cnt = (uint32_t)MEM_W(0x0, S32(0x803C0000u));
    printf("[SpideyDiag] TEXWAD_DIRECT_LOAD: cnt=0x%X (%u) off0=0x%X off5=0x%X\n",
        tex_cnt, tex_cnt,
        (uint32_t)MEM_W(0x4, S32(0x803C0000u)),
        (uint32_t)MEM_W(0x18, S32(0x803C0000u)));
    fflush(stdout);

    spidey_diag_log("[ENSURE] tex_cnt=%X\n", tex_cnt);
    if (tex_cnt == 0x106u) { spidey_diag_log("[ENSURE] TexWAD table cached at 0x803C0000 (262 entries)\n"); }
    spidey_dump_wad_state(rdram, "ensure_exit");
}
extern "C" void spidey_sync_venom_palettes(uint8_t* rdram);

extern "C" void spidey_hook_tex_load(uint8_t* rdram, recomp_context* ctx) {
    uint32_t tid = (uint32_t)ctx->r5; static int all_tid_c = 0; if (++all_tid_c <= 25) spidey_log_hex("REQ_TID", tid);
    static int diag_c = 0; if (++diag_c <= 80) { spidey_diag_log("[TEX_ENTER] #%d tid=%u\n", diag_c, tid); if (diag_c <= 12) spidey_dump_wad_state(rdram, "tex_enter"); }
    // Synthetic TexWAD bypass disabled: rely on the native PKR/TexWAD init chain.
    spidey_ensure_wads_loaded(rdram, ctx);
    g_in_native_tex_load = 1;
    FUN_800d6b44(rdram, ctx);
    g_in_native_tex_load = 0;

    uint32_t ent = (uint32_t)ctx->r2;
    uint32_t tex_hdr = (ent >= 0x80000000u) ? (uint32_t)MEM_W(0x4, (int32_t)ent) : 0;
    if (diag_c <= 80) spidey_diag_log("[TEX_AFTER_NATIVE] tid=%u ent=%08X hdr=%08X bpp=%u\n", tid, ent, tex_hdr, (tex_hdr >= 0x80000000u) ? (uint32_t)MEM_BU((int32_t)tex_hdr, 0x3F) : 0);
    if (tex_hdr < 0x80000000u || MEM_BU(tex_hdr, 0x3F) == 0 || MEM_BU(tex_hdr, 0x3F) > 32) {
        static uint32_t s_tex_cache[262] = {0};
        uint32_t fb_ent = 0x803B0000u + (tid & 0x7FFu) * 8;
        if (tid < 0x106u) {
            if (s_tex_cache[tid] == 0) {
                uint32_t off0 = (uint32_t)MEM_W((int32_t)(4 + tid * 4), S32(0x803C0000u));
                uint32_t off1 = (uint32_t)MEM_W((int32_t)(8 + tid * 4), S32(0x803C0000u));
                uint32_t comp_sz = (off1 > off0) ? (off1 - off0) : 0;
                if (comp_sz > 0 && comp_sz < 0x80000u) {
                    recomp_context dc = *ctx;
                    uint32_t src_buf = 0x802C0000u;
                    uint32_t raw_buf = 0x802D0000u;

                    dc.r4 = 0x0089E9CE + off0;
                    dc.r5 = (int32_t)src_buf;
                    dc.r6 = (int32_t)comp_sz;
                    spidey_pi_rom_read_impl(rdram, &dc);

                    uint32_t decomp_sz = (uint32_t)MEM_W(0x4, (int32_t)src_buf);
                    if (decomp_sz == 0 || decomp_sz > 0x200000u) decomp_sz = 0x10000u;

                    dc.r4 = (int32_t)src_buf;
                    dc.r5 = (int32_t)raw_buf;
                    FUN_80000b1c(rdram, &dc);

                    static int raw_log_cnt = 0;
                    if (++raw_log_cnt <= 10) {
                        printf("[SpideyDiag] TID_RAW[%u] (sz=0x%X): ", tid, decomp_sz);
                        for (int b = 0; b < 32; ++b) printf("%02X ", MEM_BU(raw_buf, b));
                        printf("\n"); fflush(stdout);
                    }

                    uint8_t c0 = MEM_BU(raw_buf, 0);
                    uint16_t rec_pix_sz = (uint16_t)((MEM_BU(raw_buf, 0x2A) << 8) | MEM_BU(raw_buf, 0x2B));
                    uint8_t rec_fmt = MEM_BU(raw_buf, 0x27);
                    if (tid == 5 || tid == 222 || tid == 0xde) {
                        char hx[512]; int hp = 0;
                        for (int b = 0; b < 80 && hp < 500; ++b) hp += snprintf(hx + hp, sizeof(hx) - hp, "%02X ", (unsigned)MEM_BU(raw_buf, b));
                        hx[hp] = 0;
                        spidey_diag_log("[TID_RAWFULL tid=%u sz=0x%X] %s\n", tid, decomp_sz, hx);
                    }
                    if ((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') || (c0 >= '0' && c0 <= '9') || c0 == '_') {
                        // Named texture/font record: parse with native FUN_800d61d0.
                        static int s_tex_build_depth = 0;
                        if (s_tex_build_depth < 4) {
                            s_tex_build_depth++;
                            dc.r4 = 0x88;
                            spidey_alloc_impl(rdram, &dc);
                            uint32_t dst_hdr = (uint32_t)dc.r2;
                            if (dst_hdr >= 0x80000000u) {
                                for (uint32_t z = 0; z < 0x88; z += 4) MEM_W((int32_t)z, (int32_t)dst_hdr) = 0;
                                dc.r4 = (int32_t)dst_hdr;
                                dc.r5 = (int32_t)raw_buf;
                                FUN_800d61d0(rdram, &dc);
                                uint32_t built_hdr = (uint32_t)MEM_W(0x54, (int32_t)dst_hdr);
                                uint32_t pix_ptr = (uint32_t)MEM_W(0x5C, (int32_t)dst_hdr);
                                uint8_t built_bpp = MEM_BU(dst_hdr, 0x3F);
                                if ((built_hdr >= 0x80000000u || pix_ptr >= 0x80000000u) && built_bpp >= 1 && built_bpp <= 32) {
                                    s_tex_cache[tid] = dst_hdr;
                                    printf("[SpideyDiag] TEX_NATIVE_BUILT: tid=%u hdr=0x%08X dl=0x%08X pix=0x%08X fmt=%u type=%u pixsz=0x%X\n",
                                        tid, dst_hdr, built_hdr, pix_ptr,
                                        (uint32_t)MEM_BU(dst_hdr, 0x3F), (uint32_t)MEM_BU(dst_hdr, 0x3E), (uint32_t)rec_pix_sz);
                                    fflush(stdout);
                                }
                            }
                            s_tex_build_depth--;
                        }
                    } else if (decomp_sz >= 0x100u) {
                        // Raw bitmap payload (e.g., 0x4000 = 256x128 4-bit I4 font/title sheets)
                        static uint32_t s_tex_arena = 0x802A0000u;
                        uint32_t aligned_pix_sz = (decomp_sz + 15u) & ~15u;
                        uint32_t total_sz = 0x80u + aligned_pix_sz + 0x60u;
                        uint32_t dst_hdr = s_tex_arena;
                        s_tex_arena += total_sz;
                        for (uint32_t z = 0; z < 0x80; z += 4) MEM_W((int32_t)z, (int32_t)dst_hdr) = 0;
                        for (uint32_t z = 0; z < decomp_sz; z += 4) MEM_W((int32_t)(0x80u + z), (int32_t)dst_hdr) = MEM_W((int32_t)z, (int32_t)raw_buf);
                        uint32_t pix = dst_hdr + 0x80u;
                        uint32_t tdl = (pix + aligned_pix_sz + 7u) & ~7u;

                        uint16_t tex_w = 256, tex_h = 128;
                        uint8_t  tex_fmt = 4; // G_IM_FMT_I (Intensity)
                        uint8_t  tex_bpp = 4; // 4-bit (G_IM_SIZ_4b)
                        uint32_t mask_s = 8, mask_t = 7;
                        if (decomp_sz == 0x4000u && tid != 5u) { tex_w = 128; tex_h = 64; tex_fmt = 0; tex_bpp = 16; mask_s = 7; mask_t = 6; } else if (decomp_sz == 0x2000u) { tex_w = 128; tex_h = 128; mask_s = 7; mask_t = 7; }
                        else if (decomp_sz == 0x2000u) { tex_w = 128; tex_h = 128; mask_s = 7; mask_t = 7; }
                        else if (decomp_sz == 0x8000u) { tex_w = 256; tex_h = 256; mask_s = 8; mask_t = 8; }
                        else if (decomp_sz == 0x10000u) { tex_w = 256; tex_h = 128; tex_fmt = 0; tex_bpp = 16; mask_s = 8; mask_t = 7; }

                        uint32_t siz_code = (tex_bpp == 4) ? 0u : ((tex_bpp == 8) ? 1u : 2u);
                        uint32_t load_texels = (decomp_sz >> 1);
                        if (load_texels > 2048u) load_texels = 2048u;
                        uint32_t lrs = (load_texels > 0u) ? (load_texels - 1u) : 0u;
                        uint32_t line_16b = ((tex_w * tex_bpp) + 63u) >> 6;
                        uint32_t dxt = 0u; // Linear bitmap in RDRAM: do not odd-row word-swap in LoadBlock

                        uint32_t settile_w0 = 0xF5000000u | ((uint32_t)tex_fmt << 21) | (siz_code << 19) | ((line_16b & 0x1FFu) << 9);
                        uint32_t settile_w1 = ((mask_t & 0xFu) << 14) | ((mask_s & 0xFu) << 4);
                        uint32_t tilesize_w1 = (((uint32_t)(tex_w - 1u) * 4u & 0xFFFu) << 12) | ((uint32_t)(tex_h - 1u) * 4u & 0xFFFu);

                        MEM_W(0x00, (int32_t)tdl) = (int32_t)0xE7000000u; MEM_W(0x04, (int32_t)tdl) = 0;
                        uint32_t timg_w0 = 0xFD000000u | ((uint32_t)tex_fmt << 21) | (siz_code << 19) | ((uint32_t)(tex_w - 1u) & 0xFFFu);
                        uint32_t loadtile_w0 = 0xF5000000u | ((uint32_t)tex_fmt << 21) | (siz_code << 19) | ((line_16b & 0x1FFu) << 9);
                        MEM_W(0x08, (int32_t)tdl) = (int32_t)timg_w0;     MEM_W(0x0C, (int32_t)tdl) = (int32_t)(pix & 0x00FFFFFFu);
                        MEM_W(0x10, (int32_t)tdl) = (int32_t)loadtile_w0; MEM_W(0x14, (int32_t)tdl) = (int32_t)0x07000000u;
                        MEM_W(0x18, (int32_t)tdl) = (int32_t)0xE6000000u; MEM_W(0x1C, (int32_t)tdl) = 0;
                        MEM_W(0x20, (int32_t)tdl) = (int32_t)0xF4000000u; MEM_W(0x24, (int32_t)tdl) = (int32_t)(0x07000000u | tilesize_w1);
                        MEM_W(0x28, (int32_t)tdl) = (int32_t)0xE7000000u; MEM_W(0x2C, (int32_t)tdl) = 0;
                        MEM_W(0x30, (int32_t)tdl) = (int32_t)settile_w0;  MEM_W(0x34, (int32_t)tdl) = (int32_t)settile_w1; // Configure tile=0 (default G_TEXRECT / SetTileSize target)
                        MEM_W(0x38, (int32_t)tdl) = (int32_t)0xF2000000u; MEM_W(0x3C, (int32_t)tdl) = (int32_t)tilesize_w1;
                        MEM_W(0x40, (int32_t)tdl) = (int32_t)settile_w0;  MEM_W(0x44, (int32_t)tdl) = (int32_t)(settile_w1 | (1u << 24)); // Also configure tile=1
                        MEM_W(0x48, (int32_t)tdl) = (int32_t)0xF2000000u; MEM_W(0x4C, (int32_t)tdl) = (int32_t)(tilesize_w1 | (1u << 24));
                        MEM_W(0x50, (int32_t)tdl) = (int32_t)0xDF000000u; MEM_W(0x54, (int32_t)tdl) = 0;
                        MEM_W(0x00, (int32_t)dst_hdr) = (int32_t)0xDE000000u; MEM_W(0x04, (int32_t)dst_hdr) = (int32_t)(tdl & 0x00FFFFFFu);
                        MEM_W(0x08, (int32_t)dst_hdr) = (int32_t)0xDF000000u; MEM_W(0x0C, (int32_t)dst_hdr) = 0;
                        MEM_H(0x38, (int32_t)dst_hdr) = (int16_t)tex_w;
                        MEM_H(0x3A, (int32_t)dst_hdr) = (int16_t)tex_h;
                        MEM_B(0x3E, (int32_t)dst_hdr) = tex_fmt;
                        MEM_B(0x3F, (int32_t)dst_hdr) = tex_bpp;
                        MEM_W(0x50, (int32_t)dst_hdr) = (int32_t)tdl;
                        MEM_W(0x54, (int32_t)dst_hdr) = (int32_t)tdl;
                        MEM_W(0x5C, (int32_t)dst_hdr) = (int32_t)pix;
                        MEM_H(0x6A, (int32_t)dst_hdr) = (int16_t)tid;
                        MEM_W(0x6C, (int32_t)dst_hdr) = (int32_t)0xF2000000u;
                        MEM_W(0x70, (int32_t)dst_hdr) = (int32_t)tilesize_w1;
                        s_tex_cache[tid] = dst_hdr;
                        printf("[SpideyDiag] REAL_PIX_LOADED: tid=%u hdr=0x%08X sz=0x%X pix=0x%08X fmt=%u\n", tid, dst_hdr, decomp_sz, pix, (uint32_t)rec_fmt);
                        fflush(stdout);
                    }
                }
            }
            if (s_tex_cache[tid] != 0) {
                MEM_W(0x0, (int32_t)fb_ent) = (int32_t)tid;
                MEM_W(0x4, (int32_t)fb_ent) = (int32_t)s_tex_cache[tid];
                ctx->r2 = (int64_t)(int32_t)fb_ent;
                return;
            }
        }
        uint32_t fb_hdr = 0x80290000u;
        static bool initialized = false;
        if (!initialized) {
            std::memset(rdram + 0x00290000u, 0x00, 0x10000u);
            MEM_W(0x80, (int32_t)0x80290000u) = (int32_t)0xDF000000u;
            MEM_W(0x84, (int32_t)0x80290000u) = 0;
            std::memset(rdram + 0x00290000u, 0, 0x80u);
            initialized = true;
        }
        MEM_H(0x38, (int32_t)fb_hdr) = 256;
        MEM_H(0x3A, (int32_t)fb_hdr) = 256;
        MEM_B(0x3F, (int32_t)fb_hdr) = 16;
        MEM_W(0x00, (int32_t)fb_hdr) = S32(0x80290080u);
        MEM_W(0x04, (int32_t)fb_hdr) = S32(0x80290080u);
        MEM_W(0x08, (int32_t)fb_hdr) = S32(0x80290080u);
        MEM_W(0x0C, (int32_t)fb_hdr) = S32(0x80290080u);
        MEM_W(0x10, (int32_t)fb_hdr) = S32(0x80290080u);
        MEM_W(0x54, (int32_t)fb_hdr) = S32(0x80290080u);
        MEM_W(0x5C, (int32_t)fb_hdr) = S32(0x80290100u);
        printf("[SpideyDiag] FALLBACK_TID: tid=%u\n", tid); fflush(stdout);
        MEM_W(0x0, (int32_t)fb_ent) = (int32_t)tid;
        MEM_W(0x4, (int32_t)fb_ent) = (int32_t)fb_hdr;
        ctx->r2 = (int64_t)(int32_t)fb_ent;
    } else {
        static int hit_cnt = 0;
        if (++hit_cnt <= 5) spidey_log_hex("TEX_NATIVE_LOADED_TID", tid);
        spidey_sync_venom_palettes(rdram);
    }
}

extern "C++" HANDLE g_game_thread_handle;
extern "C++" HANDLE g_n64_game_thread;
extern "C" void FUN_80024ad4(uint8_t* rdram, recomp_context* ctx) { ctx->r2 = 6; }
extern "C" void FUN_80024adc(uint8_t* rdram, recomp_context* ctx) { ctx->r2 = 5; }
extern "C" void FUN_80024ae4(uint8_t* rdram, recomp_context* ctx) { ctx->r2 = 3; }
extern "C" void FUN_80024aec(uint8_t* rdram, recomp_context* ctx) { ctx->r2 = 2; }
extern "C" void FUN_800e26d4(uint8_t* rdram, recomp_context* ctx) { ctx->r2 = S32(0x800E26E0u); }
extern "C" void FUN_800d9f3c(uint8_t* rdram, recomp_context* ctx) { }
extern "C" void FUN_800c20dc(uint8_t* rdram, recomp_context* ctx) {
    uint32_t v1 = (uint32_t)MEM_W(0x1D8, ctx->r4);
    uint32_t a2 = (uint32_t)MEM_W(0x1D4, ctx->r4);
    uint32_t v0 = (v1 << 2) + a2;
    MEM_W(0x0, (int32_t)v0) = (int32_t)ctx->r5;
    MEM_W(0x1D8, ctx->r4) = (int32_t)(v1 + 1);
}

extern "C" void spidey_wait_vblank(uint8_t* rdram, recomp_context* ctx);
extern "C" void spidey_hook_cgame_run(uint8_t* rdram, recomp_context* ctx) {
    // Move main thread onto a dedicated 128KB stack (0x807A0000..0x807BFFF0), strictly above the Z-buffer (0x80700000..0x80796040)
    // and reserved in the game's main heap (0x800FBAD0) immediately after FUN_800c1434 below.
    ctx->r29 = S32(0x807BFFF0u);
    spidey_log_hex("CGAME_RUN_NATIVE_ENTER", 1); DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_game_thread_handle, 0, FALSE, DUPLICATE_SAME_ACCESS); g_n64_game_thread = g_game_thread_handle;
    MEM_W(0x1C4C, S32(0x8001 << 16)) = S32(0xB0080516u);
    MEM_W(0x1C48, S32(0x8001 << 16)) = 0x00080516;
    MEM_W(-0x40D0, S32(0x8010 << 16)) = S32(0x800E4278u);

ctx->r4 = S32(0x800E4278u);
    ctx->r5 = S32(0x8011E750u);
    ctx->r6 = 0x002E18B0;
    MEM_W(0x1C4, S32(0x800E4278u)) = S32(0x80016C30u);
    ctx->r4 = S32(0x800E4470u); FUN_800d8320(rdram, ctx);
    ctx->r4 = S32(0x800E46B0u); FUN_800d8320(rdram, ctx);
    ctx->r4 = S32(0x800E48F0u); FUN_800d8320(rdram, ctx);
    ctx->r4 = S32(0x800E4278u);
    ctx->r5 = S32(0x8011E750u);
    ctx->r6 = 0x002E18B0;
    MEM_W(0x1C4, S32(0x800FCB40u)) = S32(0x80021F38u);
    MEM_W(0x1C4, S32(0x80107330u)) = S32(0x80022CD0u);
    MEM_W(0x327C, S32(0x800E << 16)) = 0;
    MEM_W(0x3270, S32(0x800E << 16)) = 0;
    MEM_W(0x3274, S32(0x800E << 16)) = 0;
    FUN_800c1434(rdram, ctx);
    // Reserve dedicated main-thread stack (0x807A0000..0x807BFFF0) in the game's main heap (0x800FBAD0)
    // via unlocked FUN_800bf034 so heap allocations can never overwrite active stack frames.
    {
        recomp_context rc = *ctx;
        rc.r4 = S32(0x800FBAD0u);
        rc.r5 = S32(0x807A0000u);
        rc.r6 = 0x00020000;
        FUN_800bf034(rdram, &rc);
    }
    spidey_ensure_wads_loaded(rdram, ctx);
    ctx->r4 = S32(0x800FCB40u);
    ctx->r5 = S32(0x800C2090u);
    ctx->r6 = S32(0x800E4440u);
    FUN_800c1fd0(rdram, ctx);
    // Mark Controller 0 plugged in & Expansion Pak present before CGame::Init (FUN_80023530)
    MEM_B(0x00, S32(0x8010E3D0u)) = 1;
    MEM_B(0x01, S32(0x8010E3D0u)) = 1;
    MEM_W(0x00, S32(0x800FBF94u)) = 1;
    // Run authentic CGame::Init (FUN_80023530) if FUN_800c1434 didn't already set NextID
    if (MEM_W(0x3274, S32(0x800E << 16)) == 0) {
        spidey_diag_log("[CGAME_RUN] Calling native FUN_80023530 (CGame::Init)...\n");
        ctx->r4 = S32(0x800E4278u);
        FUN_80023530(rdram, ctx);
    }
    uint32_t init_next = (uint32_t)MEM_W(0x3274, S32(0x800E << 16));
    uint32_t init_cur  = (uint32_t)MEM_W(0x3270, S32(0x800E << 16));
    uint32_t init_scr  = (uint32_t)MEM_W(0x327C, S32(0x800E << 16));
    spidey_diag_log("[CGAME_RUN] After CGame::Init: CurID=%u NextID=%u Scr=0x%08X\n", init_cur, init_next, init_scr);
    // Auto-load the latest virtual Controller Pak save note so CONTINUE & unlocks are immediately ready on Main Menu!
    spidey_mempak_autoload_latest(rdram, ctx);
    // If no state chosen or controller-missing screen (0x14), start at Title/FrontEnd (NextID=2 -> logos/intro, 3 -> CFrontEndScreen)
    if (init_next == 0) {
        MEM_W(0x3274, S32(0x800E << 16)) = 2;
    }
    spidey_log_hex("CGAME_NATIVE_LOOP_START", (uint32_t)MEM_W(0x3274, S32(0x800E << 16)));
    while (true) {
        ctx->r4 = S32(0x800E4278u);
        FUN_800c0e6c(rdram, ctx);
        spidey_wait_vblank(rdram, ctx);
    }
}

extern "C" void spidey_hook_level_lookup(uint8_t* rdram, recomp_context* ctx) {
    uint32_t str_addr = static_cast<uint32_t>(ctx->r5);
    if (str_addr >= 0x80000000u && str_addr < 0x807FFF80u) {
        char buf[32]{};
        for (int i = 0; i < 31; ++i) {
            uint8_t ch = MEM_BU(0, static_cast<int32_t>(str_addr + i));
            if (ch == 0) break;
            buf[i] = static_cast<char>(ch);
        }
        if (buf[0] != '\0') {
            spidey_tod_set_level_name(buf);
        }
    }
}

extern "C" void spidey_hook_cgame_update(uint8_t* rdram, recomp_context* ctx) {
    // Runs right before native FUN_80023ae0 (CGame::Update). MUST preserve ctx->r4 ($a0 = CGame* this).
    int64_t saved_r4 = ctx->r4;
    spidey_sync_venom_palettes(rdram);
    static int s_upd_log = 0;
    if (++s_upd_log <= 5) {
        spidey_diag_log("[CGAME_UPD #%d] a0=%08X CurID=%d NextID=%d Scr=%08X\n",
            s_upd_log, (uint32_t)saved_r4,
            (int32_t)MEM_W(0x3270, S32(0x800E << 16)),
            (int32_t)MEM_W(0x3274, S32(0x800E << 16)),
            (uint32_t)MEM_W(0x327C, S32(0x800E << 16)));
    }
    // Enforce exact native 30Hz timestep (dt = 1/30s = 0x3D088889 -> g_DeltaTicks = 256 = 1.0 in 8.8 fixed-point)
    // right before CGame::Update (FUN_80023ae0) reads 0x800FBF38, keeping physics/timers 100% authentic.
    MEM_W(-0x40C8, S32(0x8010 << 16)) = 0x3D088889u;
    MEM_W(-0x40C4, S32(0x8010 << 16)) = 2;
    MEM_W(-0x40C0, S32(0x8010 << 16)) = 2;

    // Inject unified SDL2 GameController + Keyboard input into Spider-Man g_PadState[0] (0x8010E3D0)
    // Consume latched taps strictly once per 30Hz logic tick (never double-triggered across interpolated frames!).
    MEM_B(0x3282, S32(0x800E << 16)) = 0; // Active controller port = 0
    static uint16_t s_prev_spidey_btns = 0;
    static float    s_prev_sx = 0.0f;
    static float    s_prev_sy = 0.0f;

    SpideyPadSnapshot snap = spidey_input_consume_snapshot(0);
    uint16_t cur_btns = snap.buttons;
    float fsx = snap.stick_x;
    float fsy = snap.stick_y;
    int8_t raw_x = snap.raw_x;
    int8_t raw_y = snap.raw_y;

    // Auto-confirm initial N64 hardware notices ("EXPANSION PAK FOUND" & "NO CONTROLLER PAK") in CurID == 39 so boot proceeds cleanly to logos/title screen
    static int s_exp_frames = 0;
    uint32_t cur_id = (uint32_t)MEM_W(0x3270, S32(0x800E << 16));
    spidey_tod_update(cur_id);
    const bool game_paused = (MEM_W(0x59B4, S32(0x800F << 16)) != 0);
    spidey_subtitles_set_paused(game_paused);
    // Native 30Hz simulation pacing is already enforced above (dt=1/30s) and via VBlank;
    // never toggle RT64's live frame-gen/presentation mode mid-frame from the N64 CPU thread
    // (which caused 29 FPS / 50ms opening-cutscene hitches and a BufferUploader memcpy crash on Black Cat's cutscene).
    spidey_set_cutscene_30fps_lock(false);
    if (cur_id == 39) {
        s_exp_frames++;
        if (s_exp_frames == 12 || s_exp_frames == 13 || s_exp_frames == 28 || s_exp_frames == 29) cur_btns |= 0x8000u;
    }
    // Optional automated test script (--autotest CLI flag only; never active during normal play)
    if (g_spidey_autotest) {
        static uint32_t s_at_id = 0xFFFFFFFFu;
        static int s_at_cnt = 0;
        if (cur_id != s_at_id) { s_at_id = cur_id; s_at_cnt = 0; }
        s_at_cnt++;
        if (cur_id == 6 && s_at_cnt >= 30 && (s_at_cnt % 25) == 0) cur_btns |= 0x1000u; // Skip splash -> Press Start
        else if (cur_id == 2 && s_at_cnt >= 20 && (s_at_cnt % 25) == 0) cur_btns |= 0x1000u; // Press Start -> Main Menu
        else if (cur_id == 3) {
            // Stay on Main Menu briefly (for visual menu verification) before pressing A -> Difficulty
            if (s_at_cnt == 110 || s_at_cnt == 145) cur_btns |= 0x8000u;
        }
        else if (cur_id == 33) {
            // Difficulty Select -> Comic Intro
            if (s_at_cnt == 35 || s_at_cnt == 70 || s_at_cnt == 105) cur_btns |= 0x8000u;
        }
        else if (cur_id == 22 || cur_id == 36) {
            // Comic Intro: step through 6 distinct comic panels (press A every 50 ticks) so we visually verify EVERY panel!
            if (s_at_cnt == 55 || s_at_cnt == 105 || s_at_cnt == 155 || s_at_cnt == 205 || s_at_cnt == 255) cur_btns |= 0x8000u;
            // Then press B/Start after panel 6 to advance into Level 1
            if (s_at_cnt == 310 || s_at_cnt == 330) cur_btns |= 0x1000u;
            if (s_at_cnt == 320 || s_at_cnt == 340) cur_btns |= 0x4000u;
        }
        else if (cur_id == 15) {
            // Level 1: watch intro flythrough for 120 ticks (4s), skip once, run in circle, pause briefly & unpause with A (Continue)!
            if (s_at_cnt == 120) cur_btns |= 0x1000u;
            else if (s_at_cnt == 210) cur_btns |= 0x1000u; // Pause
            else if (s_at_cnt == 240) cur_btns |= 0x8000u; // Unpause via A (CONTINUE)
            else if (s_at_cnt > 140) {
                // Smooth circular analog stick movement to test 3D movement + camera interpolation
                float ang = (s_at_cnt - 140) * 0.06f;
                fsx = std::cos(ang);
                fsy = std::sin(ang);
                raw_x = static_cast<int8_t>(fsx * 80.0f);
                raw_y = static_cast<int8_t>(fsy * 80.0f);
            }
        }
    }

    uint32_t pad0 = 0x8010E3D0u;
    MEM_B(0x00, (int32_t)pad0) = 1; // Controller connected
    MEM_B(0x01, (int32_t)pad0) = 1; // Controller plugged in (checked by FUN_800c6948)
    uint32_t ux, uy, pux, puy;
    std::memcpy(&ux,  &fsx, 4);
    std::memcpy(&uy,  &fsy, 4);
    std::memcpy(&pux, &s_prev_sx, 4);
    std::memcpy(&puy, &s_prev_sy, 4);
    uint32_t raw_packed = (static_cast<uint32_t>(cur_btns) << 16)
                        | (static_cast<uint32_t>(static_cast<uint8_t>(raw_x)) << 8)
                        | static_cast<uint32_t>(static_cast<uint8_t>(raw_y));
    MEM_W(0x04, (int32_t)pad0) = (int32_t)ux;
    MEM_W(0x08, (int32_t)pad0) = (int32_t)uy;
    MEM_H(0x0C, (int32_t)pad0) = (int16_t)cur_btns;
    MEM_H(0x0E, (int32_t)pad0) = (int16_t)s_prev_spidey_btns;
    MEM_W(0x10, (int32_t)pad0) = (int32_t)raw_packed;
    MEM_W(0x14, (int32_t)pad0) = (int32_t)pux;
    MEM_W(0x18, (int32_t)pad0) = (int32_t)puy;
    s_prev_spidey_btns = cur_btns;
    s_prev_sx = fsx;
    s_prev_sy = fsy;
    ctx->r4 = saved_r4;
}

// ============================================================================
// Dynamic 16:9 Frustum Culling (3D Planes + 2D XZ Hull) & Draw Distance
// ============================================================================
extern "C" int g_in_derived_frustum = 0;
extern "C" int g_in_native_frustum_planes = 0;

namespace {

struct SpideyCameraFrustumCache {
    uint32_t cam_addr = 0;
    float left = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    float top = 0.0f;
    float near_plane = 0.0f;
    float far_plane = 0.0f;
    uint32_t last_gen = 0;
    bool last_in_gameplay = false;
};

static constexpr int kMaxCachedCams = 16;
static SpideyCameraFrustumCache g_cam_cache[kMaxCachedCams]{};
static int g_cam_cache_next = 0;

static inline float bits_to_f32(uint32_t u) {
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

static inline uint32_t f32_to_bits(float f) {
    uint32_t u = 0;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

static SpideyCameraFrustumCache* find_or_alloc_cam_cache(uint32_t cam_addr, bool create) {
    for (int i = 0; i < kMaxCachedCams; ++i) {
        if (g_cam_cache[i].cam_addr == cam_addr) return &g_cam_cache[i];
    }
    if (!create) return nullptr;
    for (int i = 0; i < kMaxCachedCams; ++i) {
        if (g_cam_cache[i].cam_addr == 0) {
            g_cam_cache[i].cam_addr = cam_addr;
            return &g_cam_cache[i];
        }
    }
    SpideyCameraFrustumCache* slot = &g_cam_cache[g_cam_cache_next % kMaxCachedCams];
    g_cam_cache_next = (g_cam_cache_next + 1) % kMaxCachedCams;
    *slot = {};
    slot->cam_addr = cam_addr;
    return slot;
}

} // namespace

// Hook on FUN_800cb3fc (SetFrustum(cam, left, right, bottom, top, near, far))
// Applies configurable Draw Distance scaling to primary 3D gameplay cameras
// while caching each camera's vanilla frustum so live F2 changes can rebuild cleanly.
extern "C" void spidey_hook_set_frustum(uint8_t* rdram, recomp_context* ctx) {
    if (g_in_derived_frustum > 0) return;

    const uint32_t cam = static_cast<uint32_t>(ctx->r4);
    if (cam < 0x80000000u || cam >= 0x807F0000u) return;

    const float left   = bits_to_f32(static_cast<uint32_t>(ctx->r5));
    const float right  = bits_to_f32(static_cast<uint32_t>(ctx->r6));
    const float bottom = bits_to_f32(static_cast<uint32_t>(ctx->r7));
    const float top    = bits_to_f32(static_cast<uint32_t>(MEM_W(ctx->r29, 0x10)));
    const float near_p = bits_to_f32(static_cast<uint32_t>(MEM_W(ctx->r29, 0x14)));
    const float far_p  = bits_to_f32(static_cast<uint32_t>(MEM_W(ctx->r29, 0x18)));

    if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(bottom) ||
        !std::isfinite(top) || !std::isfinite(near_p) || !std::isfinite(far_p)) {
        return;
    }
    if (right <= left || top <= bottom || near_p <= 0.0f || far_p <= near_p) {
        return;
    }

    const bool in_gameplay = (spidey_get_current_screen_id() == 15u);
    // Skip the 2D orthographic HUD camera (0x800F3958) — it has no 3D frustum planes.
    if (cam == 0x800F3958u) return;

    const uint32_t cur_gen = spidey_camera_get_config_gen();

    SpideyCameraFrustumCache* entry = find_or_alloc_cam_cache(cam, true);
    if (entry) {
        entry->left = left;
        entry->right = right;
        entry->bottom = bottom;
        entry->top = top;
        entry->near_plane = near_p;
        entry->far_plane = far_p;
        entry->last_gen = cur_gen;
        entry->last_in_gameplay = in_gameplay;
    }

    if (!in_gameplay) {
        return;
    }

    const SpideySettings& s = spidey_settings_get();
    const float draw_mult = std::clamp(s.draw_distance_mult, 1.0f, 2.5f);
    if (draw_mult > 1.001f) {
        MEM_W(0x18, ctx->r29) = static_cast<int32_t>(f32_to_bits(far_p * draw_mult));
    }
}

// Hook on FUN_800cbdb8 (per-frame camera submit)
// Detects live F2 changes to Aspect Ratio or Draw Distance and immediately
// rebuilds the camera's projection matrix, sub-frustum cache, and CPU frustum planes.
extern "C" void spidey_hook_cam_submit(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t cam = static_cast<uint32_t>(ctx->r4);
    if (cam < 0x80000000u || cam >= 0x807F0000u) return;

    // Skip the 2D orthographic HUD camera (0x800F3958) — it has no 3D frustum planes.
    if (cam == 0x800F3958u) return;

    const uint32_t cur_gen = spidey_camera_get_config_gen();
    const bool in_gameplay = (spidey_get_current_screen_id() == 15u);

    SpideyCameraFrustumCache* entry = find_or_alloc_cam_cache(cam, false);
    if (entry && (entry->last_gen != cur_gen || entry->last_in_gameplay != in_gameplay)) {
        // Re-run FUN_800cb3fc with the camera's cached vanilla frustum on a fresh stack frame
        // so spidey_hook_set_frustum applies the new Draw Distance cleanly.
        recomp_context sub = *ctx;
        sub.r29 = ADD32(ctx->r29, -0x28);
        sub.r4  = static_cast<int64_t>(static_cast<int32_t>(cam));
        sub.r5  = static_cast<int64_t>(static_cast<int32_t>(f32_to_bits(entry->left)));
        sub.r6  = static_cast<int64_t>(static_cast<int32_t>(f32_to_bits(entry->right)));
        sub.r7  = static_cast<int64_t>(static_cast<int32_t>(f32_to_bits(entry->bottom)));
        MEM_W(0x10, sub.r29) = static_cast<int32_t>(f32_to_bits(entry->top));
        MEM_W(0x14, sub.r29) = static_cast<int32_t>(f32_to_bits(entry->near_plane));
        MEM_W(0x18, sub.r29) = static_cast<int32_t>(f32_to_bits(entry->far_plane));
        FUN_800cb3fc(rdram, &sub);

        // Force FUN_800cbdb8 to rebuild CPU frustum planes (bit 0) and invalidate
        // the 9 sub-frustum matrix cache slots + re-snapshot slot 4 (bit 3).
        uint32_t flags = static_cast<uint32_t>(MEM_W(static_cast<int32_t>(cam), 0x178));
        MEM_W(0x178, static_cast<int32_t>(cam)) = static_cast<int32_t>(flags | 0x9u);
    } else {
        // Even if a camera was initialized before caching, ensure an aspect toggle
        // forces its frustum planes to rebuild immediately on the next submit.
        static uint32_t s_seen_gen = 0;
        if (s_seen_gen != cur_gen) {
            s_seen_gen = cur_gen;
            uint32_t flags = static_cast<uint32_t>(MEM_W(static_cast<int32_t>(cam), 0x178));
            MEM_W(0x178, static_cast<int32_t>(cam)) = static_cast<int32_t>(flags | 0x9u);
        }
    }
}

// Hook on FUN_800cbef8 (BuildFrustumPlanes(cam))
// Temporarily widens cam->left/right/bottom/top before computing the 5 world-space
// frustum planes (0x1D0..0x20B) and 2D XZ frustum polygon (0x260..0x2A8), then restores
// exact 4:3 base frustum values so GPU projection (expanded by RT64) stays unstretched.
extern "C" void spidey_hook_build_frustum_planes(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t cam = static_cast<uint32_t>(ctx->r4);
    const int32_t cam_s32 = static_cast<int32_t>(cam);
    if (cam < 0x80000000u || cam >= 0x807F0000u) {
        g_in_native_frustum_planes = 1;
        FUN_800cbef8(rdram, ctx);
        g_in_native_frustum_planes = 0;
        return;
    }

    const uint32_t orig_l = static_cast<uint32_t>(MEM_W(cam_s32, 0x160));
    const uint32_t orig_r = static_cast<uint32_t>(MEM_W(cam_s32, 0x164));
    const uint32_t orig_b = static_cast<uint32_t>(MEM_W(cam_s32, 0x168));
    const uint32_t orig_t = static_cast<uint32_t>(MEM_W(cam_s32, 0x16C));

    const float fl = bits_to_f32(orig_l);
    const float fr = bits_to_f32(orig_r);
    const float fb = bits_to_f32(orig_b);
    const float ft = bits_to_f32(orig_t);

    const bool wide_on = (spidey_settings_get().aspect_mode == 1);
    // 16:9 is 1.3333x wider than 4:3; widen the CPU culling cone symmetrically to 1.85x
    // horizontal and 1.25x vertical so rooftop ledges and neighboring buildings at the far
    // left/right edges never pop in/out under camera pitch, yaw, or roll.
    const float horiz_mult = wide_on ? 1.85f : 1.10f;
    const float vert_mult  = wide_on ? 1.25f : 1.08f;

    if (std::isfinite(fl) && std::isfinite(fr) && std::isfinite(fb) && std::isfinite(ft) && fr > fl && ft > fb) {
        const float mid_x  = 0.5f * (fl + fr);
        const float half_x = 0.5f * (fr - fl) * horiz_mult;
        const float mid_y  = 0.5f * (fb + ft);
        const float half_y = 0.5f * (ft - fb) * vert_mult;
        MEM_W(0x160, cam_s32) = static_cast<int32_t>(f32_to_bits(mid_x - half_x));
        MEM_W(0x164, cam_s32) = static_cast<int32_t>(f32_to_bits(mid_x + half_x));
        MEM_W(0x168, cam_s32) = static_cast<int32_t>(f32_to_bits(mid_y - half_y));
        MEM_W(0x16C, cam_s32) = static_cast<int32_t>(f32_to_bits(mid_y + half_y));
    }

    g_in_native_frustum_planes = 1;
    FUN_800cbef8(rdram, ctx);
    g_in_native_frustum_planes = 0;

    // IMPORTANT: restore using saved cam_s32 (FUN_800cbef8 clobbers ctx->r4/$a0!)
    MEM_W(0x160, cam_s32) = static_cast<int32_t>(orig_l);
    MEM_W(0x164, cam_s32) = static_cast<int32_t>(orig_r);
    MEM_W(0x168, cam_s32) = static_cast<int32_t>(orig_b);
    MEM_W(0x16C, cam_s32) = static_cast<int32_t>(orig_t);
}

// Shared helper to pad CPU culling radii ($a2) for both 3D sphere (FUN_800cdd0c) and
// 2D XZ convex-hull (FUN_800cdb64) checks so near-camera rooftop ledges and far-edge
// building chunks in 16:9 widescreen are never culled prematurely.
static void spidey_pad_cull_radius(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t cam = static_cast<uint32_t>(ctx->r4);
    if (cam < 0x80000000u || cam >= 0x807F0000u) return;

    const float radius = bits_to_f32(static_cast<uint32_t>(ctx->r6));
    if (!std::isfinite(radius) || radius < 0.0f || radius > 1.0e6f) return;

    const float near_p = bits_to_f32(static_cast<uint32_t>(MEM_W(ctx->r4, 0x170)));
    const float safe_near = (std::isfinite(near_p) && near_p > 0.0f && near_p < 500.0f) ? near_p : 10.0f;

    const bool wide_on = (spidey_settings_get().aspect_mode == 1);
    const float pad = wide_on ? std::max(safe_near * 6.0f, 96.0f) : std::max(safe_near * 2.5f, 32.0f);
    const float padded_r = radius * (wide_on ? 1.25f : 1.08f) + pad;
    ctx->r6 = static_cast<int64_t>(static_cast<int32_t>(f32_to_bits(padded_r)));
}

// Hook on FUN_800cdd0c (3D bounding-sphere frustum culler)
extern "C" void spidey_hook_cull_sphere(uint8_t* rdram, recomp_context* ctx) {
    spidey_pad_cull_radius(rdram, ctx);
}

// Hook on FUN_800cdb64 (2D XZ convex-hull frustum culler used by FUN_80050374 for world chunks)
extern "C" void spidey_hook_cull_2d(uint8_t* rdram, recomp_context* ctx) {
    spidey_pad_cull_radius(rdram, ctx);
}

// Hook inside FUN_80029e60 at 0x8002A100 (right before submitting the 2D ortho Spidey Compass arrow).
// 1. Clamps M[3][2] ($sp+0x48) from 100.0f to 0.0f so clipZ = 0.0f (screenPos.z = 0.5f, dead center
//    of [0, 1]) instead of -100.0f, eliminating any near-plane/depth-clamp edge cases.
// 2. Guards all 16 matrix floats against NaN/Inf (e.g. if player is directly above/below objective or
//    camera looks straight down while wall-crawling), falling back to a clean upright identity arrow.
extern "C" void spidey_hook_compass_arrow_mtx(uint8_t* rdram, recomp_context* ctx) {
    const int32_t sp = static_cast<int32_t>(ctx->r29);
    // Zero M[3][2] ($sp + 0x48) so the arrow sits cleanly at z = 0 in the [-1, 1] ortho depth range.
    MEM_W(0x48, sp) = 0;

    bool valid = true;
    for (int i = 0; i < 16; ++i) {
        const float v = bits_to_f32(static_cast<uint32_t>(MEM_W(0x10 + i * 4, sp)));
        if (!std::isfinite(v)) {
            valid = false;
            break;
        }
    }
    if (!valid) {
        const float tx = bits_to_f32(static_cast<uint32_t>(MEM_W(0x40, sp)));
        const float ty = bits_to_f32(static_cast<uint32_t>(MEM_W(0x44, sp)));
        const float safe_tx = std::isfinite(tx) ? tx : 266.0f;
        const float safe_ty = std::isfinite(ty) ? ty : 200.0f;
        for (int i = 0; i < 16; ++i) {
            MEM_W(0x10 + i * 4, sp) = 0;
        }
        const int32_t one_bits = static_cast<int32_t>(f32_to_bits(1.0f));
        MEM_W(0x10, sp) = one_bits;
        MEM_W(0x24, sp) = one_bits;
        MEM_W(0x38, sp) = one_bits;
        MEM_W(0x40, sp) = static_cast<int32_t>(f32_to_bits(safe_tx));
        MEM_W(0x44, sp) = static_cast<int32_t>(f32_to_bits(safe_ty));
        MEM_W(0x48, sp) = 0;
        MEM_W(0x4C, sp) = one_bits;
    }
}

// ============================================================================
// Live "Black Suit Venom" CI4 TLUT Palette Mod (Gameplay, Cutscenes & Boss HUD)
// ============================================================================
// Both Venom's gameplay model (venom.psx / WAD2[0x10A]) and cutscene model
// (venom2.psx / WAD2[0x10B]) exclusively use CI4 16-color RGBA5551 palettes for
// textures 2490..2500 (zero other models share them), plus Venom's HUD portraits
// (24=venomhbar, 272=venom_chase, 273=venom_wounded). Snapshotting vanilla TLUTs
// in RDRAM allows instant, non-destructive live toggling from [F2] -> Mods.
namespace {

struct VenomPalSlot {
    uint32_t tid;
    uint32_t tex_hdr;
    uint32_t pal_ptr;
    uint16_t vanilla[16];
    uint16_t black[16];
    bool     has_snapshot;
    bool     applied_black;
};

static VenomPalSlot s_venom_pal_slots[] = {
    { 2490u, 0, 0, {}, {}, false, false }, // Venom abs / torso
    { 2491u, 0, 0, {}, {}, false, false }, // Venom shoulders / back
    { 2492u, 0, 0, {}, {}, false, false }, // Venom forearms / legs
    { 2493u, 0, 0, {}, {}, false, false }, // Venom biceps
    { 2494u, 0, 0, {}, {}, false, false }, // Venom thighs / calves
    { 2495u, 0, 0, {}, {}, false, false }, // Venom feet / claws
    { 2496u, 0, 0, {}, {}, false, false }, // Venom chest + white spider emblem
    { 2497u, 0, 0, {}, {}, false, false }, // Venom back + white spider emblem
    { 2498u, 0, 0, {}, {}, false, false }, // Venom upper back / traps / neck
    { 2499u, 0, 0, {}, {}, false, false }, // Venom hand + white web-shooter patch
    { 2500u, 0, 0, {}, {}, false, false }, // Venom face (blue skin, white eyes/teeth, pink gums)
    {   24u, 0, 0, {}, {}, false, false }, // HUD: venomhbar
    {  272u, 0, 0, {}, {}, false, false }, // HUD: venom_chase
    {  273u, 0, 0, {}, {}, false, false }, // HUD: venom_wounded
};

static inline uint16_t pack_rgba5551(float r, float g, float b, uint16_t a_bit) {
    int r5 = std::clamp(static_cast<int>(std::lround(r * (31.0f / 255.0f))), 0, 31);
    int g5 = std::clamp(static_cast<int>(std::lround(g * (31.0f / 255.0f))), 0, 31);
    int b5 = std::clamp(static_cast<int>(std::lround(b * (31.0f / 255.0f))), 0, 31);
    return static_cast<uint16_t>((r5 << 11) | (g5 << 6) | (b5 << 1) | (a_bit ? 1u : 0u));
}

static inline bool is_pure_venom_body_tid(uint32_t tid) {
    return (tid >= 2490u && tid <= 2495u) || (tid == 2498u);
}

static void build_black_venom_palette(uint32_t tid, const uint16_t vanilla[16], uint16_t out_black[16]) {
    // First pass: find the peak blue intensity of symbiote skin entries in this texture
    // so forearms/legs/feet (2492, 2495) match torso/arms/head highlight brilliance seamlessly.
    float peak_b = 120.0f;
    for (int i = 0; i < 16; ++i) {
        uint16_t v = vanilla[i];
        if ((v & 1u) == 0u) continue;
        float r = static_cast<float>((v >> 11) & 31u) * (255.0f / 31.0f);
        float g = static_cast<float>((v >> 6)  & 31u) * (255.0f / 31.0f);
        float b = static_cast<float>((v >> 1)  & 31u) * (255.0f / 31.0f);
        if (r > 200.0f && g < 30.0f && b > 200.0f) continue;
        if (r > g + 6.0f) continue;
        if (r >= 80.0f && g >= 80.0f) continue;
        bool blue_skin = is_pure_venom_body_tid(tid) || (b >= r + 16.0f && r <= 78.0f && g <= 115.0f);
        if (blue_skin && b > peak_b) {
            peak_b = b;
        }
    }
    peak_b = std::clamp(peak_b, 118.0f, 192.0f);

    for (int i = 0; i < 16; ++i) {
        uint16_t v = vanilla[i];
        uint16_t a_bit = static_cast<uint16_t>(v & 1u);
        if (a_bit == 0u) {
            out_black[i] = v;
            continue;
        }
        float r = static_cast<float>((v >> 11) & 31u) * (255.0f / 31.0f);
        float g = static_cast<float>((v >> 6)  & 31u) * (255.0f / 31.0f);
        float b = static_cast<float>((v >> 1)  & 31u) * (255.0f / 31.0f);

        // Preserve magenta transparency key (venomhbar) and pink/red gums/mouth/tongue
        if ((r > 200.0f && g < 30.0f && b > 200.0f) || (r > g + 6.0f)) {
            out_black[i] = v;
            continue;
        }

        // Preserve & crisply whiten bright white spider emblem, eyes, and teeth
        if (r >= 80.0f && g >= 80.0f) {
            if (tid == 2496u || tid == 2497u || tid == 2500u) {
                float lum = 0.25f * r + 0.50f * g + 0.25f * b;
                float boost = std::min(255.0f, lum * 1.18f + 12.0f);
                out_black[i] = pack_rgba5551(boost * 0.96f, boost * 0.98f, std::min(255.0f, boost * 1.02f), a_bit);
            } else {
                out_black[i] = v;
            }
            continue;
        }

        bool is_blue_skin = is_pure_venom_body_tid(tid) || (b >= r + 16.0f && r <= 78.0f && g <= 115.0f);
        if (!is_blue_skin) {
            out_black[i] = v;
            continue;
        }

        // Comic-accurate vibrant obsidian black with cool blue-slate muscular specular gleam
        float t = std::clamp((b - 24.0f) / std::max(1.0f, peak_b - 24.0f), 0.0f, 1.0f);
        float p = std::pow(t, 2.15f);
        float nr = 2.0f + p * 54.0f;
        float ng = 4.0f + p * 78.0f;
        float nb = 8.0f + p * 108.0f;
        if (b <= 52.0f && r <= 12.0f) {
            nr = 0.0f;
            ng = (b <= 40.0f) ? 0.0f : 8.0f;
            nb = (b <= 46.0f) ? 8.0f : 16.0f;
        }

        // Smoothly preserve anti-aliased edge blend pixels adjacent to white eyes / spider emblem
        float edge_white = std::clamp((r - 16.0f) / 64.0f, 0.0f, 1.0f);
        if (edge_white > 0.0f && !is_pure_venom_body_tid(tid)) {
            float w_lum = std::min(230.0f, ((r + g + b) / 3.0f) * 1.15f);
            nr = nr * (1.0f - edge_white) + (w_lum * 0.94f) * edge_white;
            ng = ng * (1.0f - edge_white) + (w_lum * 0.97f) * edge_white;
            nb = nb * (1.0f - edge_white) + std::min(255.0f, w_lum * 1.04f) * edge_white;
        }
        out_black[i] = pack_rgba5551(nr, ng, nb, a_bit);
    }
}

} // namespace

extern "C" void spidey_sync_venom_palettes(uint8_t* rdram) {
    if (!rdram) return;

    const uint32_t tex_table = static_cast<uint32_t>(MEM_W(0x0, S32(0x801050E0u)));
    const uint32_t tex_count = static_cast<uint32_t>(MEM_W(0x4, S32(0x801050E0u)));
    if (tex_table < 0x80000000u || tex_table >= 0x807F0000u || tex_count < 2501u || tex_count > 4096u) {
        return;
    }

    const bool want_black = spidey_settings_get().black_venom;
    int updated_count = 0;

    for (auto& slot : s_venom_pal_slots) {
        if (slot.tid >= tex_count) continue;
        const uint32_t ent = tex_table + slot.tid * 8u;
        if (ent < 0x80000000u || ent + 8u >= 0x807F0000u) continue;

        const uint32_t ref_cnt = static_cast<uint32_t>(MEM_W(0x0, static_cast<int32_t>(ent)));
        const uint32_t tex_hdr = static_cast<uint32_t>(MEM_W(0x4, static_cast<int32_t>(ent)));
        if (ref_cnt == 0u || tex_hdr < 0x80000000u || tex_hdr + 0x80u >= 0x807F0000u) {
            // Texture unloaded (e.g. level transition) — clear cached pointer so next load re-snapshots cleanly
            slot.tex_hdr = 0;
            slot.pal_ptr = 0;
            slot.has_snapshot = false;
            slot.applied_black = false;
            continue;
        }

        const uint8_t fmt = MEM_BU(static_cast<int32_t>(tex_hdr), 0x3E);
        const uint8_t pal_cnt = MEM_BU(static_cast<int32_t>(tex_hdr), 0x40);
        const uint32_t pal_ptr = static_cast<uint32_t>(MEM_W(0x58, static_cast<int32_t>(tex_hdr)));
        if (fmt != 2u || pal_cnt != 16u || pal_ptr < 0x80000000u || pal_ptr + 32u >= 0x807F0000u) {
            continue;
        }

        if (!slot.has_snapshot || slot.tex_hdr != tex_hdr || slot.pal_ptr != pal_ptr) {
            slot.tex_hdr = tex_hdr;
            slot.pal_ptr = pal_ptr;
            for (int i = 0; i < 16; ++i) {
                slot.vanilla[i] = static_cast<uint16_t>(MEM_HU(i * 2, static_cast<int32_t>(pal_ptr)));
            }
            build_black_venom_palette(slot.tid, slot.vanilla, slot.black);
            slot.has_snapshot = true;
            slot.applied_black = false;
        }

        if (slot.applied_black != want_black) {
            const uint16_t* src = want_black ? slot.black : slot.vanilla;
            for (int i = 0; i < 16; ++i) {
                MEM_H(i * 2, static_cast<int32_t>(pal_ptr)) = static_cast<int16_t>(src[i]);
            }
            slot.applied_black = want_black;
            updated_count++;
        }
    }

    if (updated_count > 0) {
        spidey_buglog_write(SPIDEY_LOG_INFO, "MOD",
            "Black Suit Venom -> %s (%d Venom CI4 palettes updated live in RDRAM)",
            want_black ? "ON (Comic Black)" : "OFF (Classic N64 Blue)", updated_count);
    }
}
#include <thread>
#include <chrono>
