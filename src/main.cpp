#include "spidey_paths.h"
extern "C" {
    int g_spidey_clear_fade = 0;
    int g_spidey_tint_quads = 0;
    int g_spidey_dump_full_dl = 0;
    int g_spidey_autotest = 0;
}
#include <cstdint>
extern "C" { uint32_t g_spidey_mainloop_ticks = 0; const char* g_spidey_leaf_name = "none";
#include <cstdio>
extern "C" uint32_t g_spidey_mainloop_ticks;
extern "C" uint32_t g_spidey_last_func;
extern const char* g_spidey_leaf_name;
extern const char* g_spidey_leaf_ring[4];
extern uint32_t g_spidey_leaf_idx;
#include <windows.h>
static LONG WINAPI spidey_veh(EXCEPTION_POINTERS* ep) {
    printf("\n[SpideyDiag] CRASH_TRAP (exc=0x%08lX) @ Ticks=%u | Leaf=%s | LastFn=0x%08X | Chain: %s -> %s -> %s -> %s\n",
        ep->ExceptionRecord->ExceptionCode, g_spidey_mainloop_ticks, g_spidey_leaf_name, g_spidey_last_func,
        g_spidey_leaf_ring[(g_spidey_leaf_idx-4)&3], g_spidey_leaf_ring[(g_spidey_leaf_idx-3)&3],
        g_spidey_leaf_ring[(g_spidey_leaf_idx-2)&3], g_spidey_leaf_ring[(g_spidey_leaf_idx-1)&3]);
    fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH;
}
static void spidey_atexit_trap() {
    printf("\n[SpideyDiag] ATEXIT_TRAP @ Ticks=%u | Leaf=%s | LastFn=0x%08X\n",
        g_spidey_mainloop_ticks, g_spidey_leaf_name, g_spidey_last_func);
    fflush(stdout);
} const char* g_spidey_leaf_ring[4] = {"none","none","none","none"}; uint32_t g_spidey_leaf_idx = 0;
const char* spidey_get_leaf(int back) { return g_spidey_leaf_ring[(g_spidey_leaf_idx - (uint32_t)back) & 3u]; } }
#include <cstdio>
extern "C" uint32_t g_spidey_mainloop_ticks;
extern "C" uint32_t g_spidey_last_func;
extern const char* g_spidey_leaf_name;
extern const char* g_spidey_leaf_ring[4];
extern uint32_t g_spidey_leaf_idx;
#include <windows.h>

#include <dbghelp.h>
#include <cstdio>
extern "C" uint32_t g_spidey_mainloop_ticks;
extern "C" uint32_t g_spidey_last_func;
extern const char* g_spidey_leaf_name;
extern const char* g_spidey_leaf_ring[4];
extern uint32_t g_spidey_leaf_idx;
#include <windows.h>

#include <dbghelp.h>
#include <objbase.h>
#include <SDL.h>
#include <SDL_syswm.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <mmsystem.h>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
static std::mutex g_log_mtx; extern "C" void spidey_trace_fn(const char* name) { std::lock_guard<std::mutex> lk(g_log_mtx); FILE* f = fopen(spidey_path("spidey_boot.log").c_str(), "a"); if (f) { fprintf(f, "TRACE: %s\n", name); fclose(f); } }
extern "C" void spidey_log_hex(const char* tag, uint32_t val) { std::ofstream f(spidey_path("spidey_boot.log"), std::ios::app); if (f) f << tag << ": 0x" << std::hex << val << std::endl; }
extern "C" void spidey_diag_log(const char*, ...);
static void log_boot(const char* msg) { std::ofstream f(spidey_path("spidey_boot.log"), std::ios::app); if (f) f << msg << std::endl; }
#include <memory>
#include <vector>
#include "xxHash/xxhash.h"
#include "recomp.h"
#include "funcs.h"
#include "spidey_input.h"
#include "spidey_menu.h"
#include "spidey_interp.h"
#include "spidey_bug_logger.h"
#include "spidey_audio_out.h"
#include "spidey_paths.h"
#include "render/rt64_fsr4.h"
#include "recomp_overlays.inl"
#include "librecomp/game.hpp"
#include "librecomp/overlays.hpp"
#include "librecomp/rsp.hpp"
#include "ultramodern/ultramodern.hpp"
#include "ultramodern/renderer_context.hpp"
#define HLSL_CPU
#include "common/rt64_hlslpp.h"
#include "hle/rt64_application.h"
#include "gbi/rt64_gbi_extended.h"
#include "gbi/rt64_gbi_f3dex2.h"
#include "gbi/rt64_gbi_rdp.h"

static SDL_Window* g_sdl_window = nullptr;
static std::thread::id g_window_thread_id{};
static ultramodern::renderer::WindowHandle g_win_handle{};
static std::atomic<bool> g_running{ true };
static std::atomic<int> g_pending_fullscreen{ -1 };   // -1=none, 0=windowed, 1=fullscreen
static std::atomic<int> g_pending_menu_action{ 0 };   // 0=none, 1=open, 2=close, 3=toggle
static std::atomic<bool> g_is_fullscreen{ false };
static std::mutex g_vblank_mtx;
static std::condition_variable g_vblank_cv;
static uint64_t g_vblank_seq = 0;
class SpideyRT64RendererContext;
static SpideyRT64RendererContext* g_rt64_ctx = nullptr;

static void spidey_request_fullscreen(bool fs) {
    g_pending_fullscreen.store(fs ? 1 : 0);
}

static void spidey_request_toggle_fullscreen() {
    bool next = !g_is_fullscreen.load();
    spidey_settings_get().fullscreen = next;
    spidey_settings_save();
    g_pending_fullscreen.store(next ? 1 : 0);
}

static void spidey_request_toggle_menu() {
    g_pending_menu_action.store(3);
}

static void spidey_request_close_menu() {
    g_pending_menu_action.store(2);
}

static void spidey_update_cursor_visibility();
static void spidey_process_pending_window_actions();

extern uint32_t g_spidey_gfx_tasks;
static void poll_sdl_input();
class SpideyRT64RendererContext final : public ultramodern::renderer::RendererContext {
public:
    std::unique_ptr<RT64::Application> app;
    uint8_t dummy_header[0x40]{}, dummy_dmem[0x1000]{}, dummy_imem[0x1000]{};
    uint32_t dummy_mi_intr = 0, dpc_start = 0, dpc_end = 0, dpc_current = 0, dpc_status = 0, dpc_clock = 0, dpc_bufbusy = 0, dpc_pipebusy = 0, dpc_tmem = 0;

    SpideyRT64RendererContext(uint8_t* rdram, ultramodern::renderer::WindowHandle win_handle, bool developer_mode) {
        chosen_api = ultramodern::renderer::GraphicsApi::Vulkan;
        auto* vi = ultramodern::renderer::get_vi_regs();
        RT64::Application::Core core{};
        core.window = win_handle.window;
        core.HEADER = dummy_header; core.RDRAM = rdram; core.DMEM = dummy_dmem; core.IMEM = dummy_imem;
        core.MI_INTR_REG = &dummy_mi_intr; core.DPC_START_REG = &dpc_start; core.DPC_END_REG = &dpc_end;
        core.DPC_CURRENT_REG = &dpc_current; core.DPC_STATUS_REG = &dpc_status; core.DPC_CLOCK_REG = &dpc_clock;
        core.DPC_BUFBUSY_REG = &dpc_bufbusy; core.DPC_PIPEBUSY_REG = &dpc_pipebusy; core.DPC_TMEM_REG = &dpc_tmem;
        core.VI_STATUS_REG = &vi->VI_STATUS_REG; core.VI_ORIGIN_REG = &vi->VI_ORIGIN_REG; core.VI_WIDTH_REG = &vi->VI_WIDTH_REG;
        core.VI_INTR_REG = &vi->VI_INTR_REG; core.VI_V_CURRENT_LINE_REG = &vi->VI_V_CURRENT_LINE_REG; core.VI_TIMING_REG = &vi->VI_TIMING_REG;
        core.VI_V_SYNC_REG = &vi->VI_V_SYNC_REG; core.VI_H_SYNC_REG = &vi->VI_H_SYNC_REG; core.VI_LEAP_REG = &vi->VI_LEAP_REG;
        core.VI_H_START_REG = &vi->VI_H_START_REG; core.VI_V_START_REG = &vi->VI_V_START_REG; core.VI_V_BURST_REG = &vi->VI_V_BURST_REG;
        core.VI_X_SCALE_REG = &vi->VI_X_SCALE_REG; core.VI_Y_SCALE_REG = &vi->VI_Y_SCALE_REG;
        core.checkInterrupts = []() {};

        RT64::ApplicationConfiguration appCfg;
        appCfg.appId = "SpideyHDRecomp"; appCfg.dataPath = spidey_root_dir();
        appCfg.detectDataPath = false; appCfg.useConfigurationFile = true;

        app = std::make_unique<RT64::Application>(core, appCfg);
        app->userConfig.developerMode = developer_mode;
        spidey_settings_apply_to_rt64(app.get(), false);

        auto sres = app->setup(0);
        log_boot(sres == RT64::Application::SetupResult::Success ? "RT64_SETUP_OK" : "RT64_SETUP_FAILED");
        spidey_buglog_write(sres == RT64::Application::SetupResult::Success ? SPIDEY_LOG_INFO : SPIDEY_LOG_ERROR,
            "RT64", "RT64::Application::setup() -> %s (code=%d)",
            sres == RT64::Application::SetupResult::Success ? "SUCCESS" : "FAILED", (int)sres);
        if (sres == RT64::Application::SetupResult::Success) {
            setup_result = ultramodern::renderer::SetupResult::Success;
            if (app->appWindow) {
                app->appWindow->sdlWindow = g_sdl_window;
            }
            app->userConfig.developerMode = true;
            spidey_settings_apply_to_rt64(app.get(), true);
            app->customOverlayCallback = [appPtr = app.get()](
                RT64::UserConfiguration& uCfg,
                RT64::EnhancementConfiguration& eCfg,
                bool& genChanged,
                bool& resChanged,
                bool& enhChanged
            ) {
                spidey_menu_draw(appPtr, uCfg, eCfg, genChanged, resChanged, enhChanged);
            };
            if (spidey_settings_get().fullscreen) {
                spidey_request_fullscreen(true);
            }

            // Auto-load any external AI/HD Texture Packs (.rtz, .zip, or subfolders) in textures/packs
            if (app->textureCache) {
                std::filesystem::path packsDir(spidey_path("textures/packs"));
                std::vector<RT64::ReplacementDirectory> dirs;
                if (std::filesystem::exists(packsDir) && std::filesystem::is_directory(packsDir)) {
                    for (const auto& entry : std::filesystem::directory_iterator(packsDir)) {
                        auto ext = entry.path().extension().string();
                        if (entry.is_directory() || ext == ".rtz" || ext == ".zip") {
                            dirs.emplace_back(entry.path());
                        }
                    }
                }
                if (!dirs.empty()) {
                    app->textureCache->loadReplacementDirectories(dirs);
                    printf("[SpideyHD] Loaded %zu external HD texture pack(s) from textures/packs\n", dirs.size());
                    fflush(stdout);
                }
                printf("[SpideyHD] Graphics Engine Ready: AMD FSR 4.1.2 + Ray-Tracing + Dynamic Lighting + 4x AI Tex + Frame Gen\n");
                printf("[SpideyHD] Press [F2] / [Home] / [Back+Start] for Settings & Controller Remap | [F11] / [Alt+Enter] for Fullscreen\n");
                fflush(stdout);
            }
        } else {
            setup_result = ultramodern::renderer::SetupResult::GraphicsAPINotFound;
        }
    }

    bool valid() override { return app != nullptr && setup_result == ultramodern::renderer::SetupResult::Success; }
    bool update_config(const ultramodern::renderer::GraphicsConfig&, const ultramodern::renderer::GraphicsConfig&) override {
        if (app) { app->updateUserConfig(false); app->updateEnhancementConfig(); }
        return true;
    }
    void enable_instant_present() override {}
    void send_dl(const OSTask* task) override {
        static std::mutex s_dl_mtx;
        std::lock_guard<std::mutex> lk(s_dl_mtx);
        if (!app || !task || !app->core.RDRAM) return;

        if (app->interpreter) {
            static RT64::GBI s_f3dex2{};
            if (s_f3dex2.ucode == RT64::GBIUCode::Unknown) {
                s_f3dex2.ucode = RT64::GBIUCode::F3DEX2;
                RT64::GBI_RDP::setup(&s_f3dex2, true);
                RT64::GBI_F3DEX2::setup(&s_f3dex2);
                // Spider-Man (2000) N64 runs on "RSP Gfx ucode F3DEX.NoN fifo 2.08" (no near-plane clipping).
                // Enabling NoN clamps negative clip-Z instead of discarding it, fixing both the 2D ortho
                // Spidey Compass arrow (z=100 -> clipZ=-100) and close-up building/wall polygons!
                s_f3dex2.flags.NoN = true;
                spidey_interp_hook_gbi(&s_f3dex2);
            }
            app->interpreter->hleGBI = &s_f3dex2;
            if (app->state && app->state->rsp) app->state->rsp->setGBI(&s_f3dex2);
            if (app->state && s_f3dex2.resetFromTask) s_f3dex2.resetFromTask(app->state.get());
            if (app->state) spidey_interp_begin_frame(app->state.get());
        }

        uint32_t raw_ptr = static_cast<uint32_t>(task->t.data_ptr);
        if (raw_ptr == 0) raw_ptr = static_cast<uint32_t>(static_cast<uint64_t>(task->t.data_ptr) >> 32);
        uint32_t dl_addr = raw_ptr & 0x00FFFFFFu;
        if (dl_addr == 0 || dl_addr >= 0x01000000u) return;

        uint8_t* rdram = app->core.RDRAM;
        uint32_t sz = static_cast<uint32_t>(task->t.data_size);
        if (sz >= 8 && sz < 0x100000u) {
            uint32_t real_sz = sz;
            for (uint32_t scan = 0; scan < 0x8000u && (dl_addr + scan + 8) < 0x01000000u; scan += 8) {
                uint32_t op_scan = ((uint32_t)MEM_W(0, (int32_t)(0x80000000u | (dl_addr + scan)))) >> 24;
                if (op_scan == 0xDF) { real_sz = scan + 8; break; }
            }
            if (real_sz < sz) real_sz = sz;

            static bool s_zbuf_cleared = false;
            if (!s_zbuf_cleared) {
                std::memset(rdram + 0x00340000u, 0x00, 0x60000u);
                std::memset(rdram + 0x00380000u, 0xFF, 0x20000u);
                s_zbuf_cleared = true;
            }

            // Detect screen/state transitions (e.g., Marvel Splash -> Press Start -> Main Menu -> Comics -> Level)
            // and clear all 3 rotating RT64 framebuffers once BEFORE startFbOperations so stale previous screens
            // never bleed behind Press Start while multi-panel CPU-decoded comics remain 100% intact!
            uint32_t cur_id  = *(uint32_t*)(rdram + 0x0E3270);
            uint32_t next_id = *(uint32_t*)(rdram + 0x0E3274);
            uint32_t scr_ptr = *(uint32_t*)(rdram + 0x0E327C);
            {
                static uint32_t s_last_cur_id = 0xFFFFFFFFu;
                static uint32_t s_last_next_id = 0xFFFFFFFFu;
                static uint32_t s_last_scr_ptr = 0xFFFFFFFFu;
                if (cur_id != s_last_cur_id || next_id != s_last_next_id || scr_ptr != s_last_scr_ptr) {
                    s_last_cur_id = cur_id;
                    s_last_next_id = next_id;
                    s_last_scr_ptr = scr_ptr;
                    if (app->sharedQueueResources) {
                        app->sharedQueueResources->screenTransitionClearFrames.store(18);
                    }
                }
            }

            // On the startup Legal Copyright notice (NextID/CurID == 6 with ~764 font G_TEXRECT glyphs),
            // Spider-Man's 3D crawling model starts rendering prematurely at the bottom-left edge before
            // the legal text fades out into the Marvel/Activision/Neversoft splash screen.
            // Temporarily terminate the display list right before the first 3D G_MTX (0xDA) ONLY while
            // the 400+ legal text glyphs are active, then restore RDRAM untouched immediately after!
            uint32_t legal_patch_addr = 0;
            uint32_t legal_saved_w[4] = {};
            if (cur_id == 6u || next_id == 6u) {
                uint32_t texrects_before_3d = 0;
                uint32_t first_mtx_addr = 0;
                for (uint32_t scan = 0; scan < 0x18000u && (dl_addr + scan + 16u) < 0x01000000u; scan += 8u) {
                    uint32_t w0 = static_cast<uint32_t>(MEM_W(0, static_cast<int32_t>(0x80000000u | (dl_addr + scan))));
                    uint32_t op = w0 >> 24;
                    if (op == 0xE4u) {
                        ++texrects_before_3d;
                        scan += 16u; // F3DEX2 G_TEXRECT is 24 bytes (0xE4 + 0xE1 + 0xF1)
                    } else if (op == 0xDAu) {
                        first_mtx_addr = dl_addr + scan;
                        break;
                    } else if (op == 0xDFu) {
                        break;
                    }
                }
                if (texrects_before_3d >= 400u && first_mtx_addr != 0u && (first_mtx_addr + 16u) < 0x01000000u) {
                    legal_patch_addr = first_mtx_addr;
                    for (uint32_t k = 0; k < 4u; ++k) {
                        legal_saved_w[k] = static_cast<uint32_t>(MEM_W(0, static_cast<int32_t>(0x80000000u | (legal_patch_addr + k * 4u))));
                    }
                    // Emit G_RDPFULLSYNC (0xE9000000 0x00000000) + G_ENDDL (0xDF000000 0x00000000)
                    MEM_W(0, static_cast<int32_t>(0x80000000u | (legal_patch_addr + 0u)))  = static_cast<int32_t>(0xE9000000u);
                    MEM_W(0, static_cast<int32_t>(0x80000000u | (legal_patch_addr + 4u)))  = 0;
                    MEM_W(0, static_cast<int32_t>(0x80000000u | (legal_patch_addr + 8u)))  = static_cast<int32_t>(0xDF000000u);
                    MEM_W(0, static_cast<int32_t>(0x80000000u | (legal_patch_addr + 12u))) = 0;
                }
            }

            // Let sp.cpp's sanitized F3DEX2 display list execute unmodified and do NOT call a second empty fullSync()!
            app->processDisplayLists(app->core.RDRAM, dl_addr, dl_addr + real_sz, true);

            if (legal_patch_addr != 0u) {
                for (uint32_t k = 0; k < 4u; ++k) {
                    MEM_W(0, static_cast<int32_t>(0x80000000u | (legal_patch_addr + k * 4u))) = static_cast<int32_t>(legal_saved_w[k]);
                }
            }
            if (app->state) { app->state->dpInterrupt(); }
            // updateScreen() runs on VBlank in update_screen() so F1 overlay works normally
        }
    }
    void send_dummy_workload(uint32_t) override { if (app) app->updateScreen(); static int wl_log = 0; if (++wl_log <= 3 && app->state) { spidey_log_hex("RT64_WORKLOAD_ID", app->state->workloadId); spidey_log_hex("RT64_PRESENT_ID", app->state->presentId); } }
    void update_screen() override { poll_sdl_input(); if (app) app->updateScreen(); static int wl_log = 0; if (++wl_log <= 3 && app->state) { spidey_log_hex("RT64_WORKLOAD_ID", app->state->workloadId); spidey_log_hex("RT64_PRESENT_ID", app->state->presentId); } }
    void shutdown() override { if (app) { app->end(); app.reset(); } }
    uint32_t get_display_framerate() const override { return 120; }
    float get_resolution_scale() const override { return 4.0f; }
};
static std::unique_ptr<ultramodern::renderer::RendererContext> create_rt64_renderer(
    uint8_t* rdram, ultramodern::renderer::WindowHandle window_handle, bool developer_mode) {
    auto ptr = std::make_unique<SpideyRT64RendererContext>(rdram, window_handle, true);
    g_rt64_ctx = ptr.get();
    return ptr;
}
RspExitReason spidey_n_aspMain_ucode(uint8_t* rdram, uint32_t ucode_addr);
static RspExitReason spidey_rsp_ucode_fallback(uint8_t*, uint32_t) { return RspExitReason::Broke; }
static std::mutex g_spidey_rsp_audio_mtx;
static std::atomic<uint32_t> g_spidey_audio_tasks{0};
static std::atomic<int>      g_spidey_in_audio_task{0};
extern std::recursive_mutex g_spidey_n64_cpu_mtx;
extern "C" void spidey_alloc_impl(uint8_t* rdram, recomp_context* ctx) {
    uint32_t raw_sz = static_cast<uint32_t>(ctx->r4);
    if (raw_sz == 0 || raw_sz > 0x00400000u) raw_sz = 0x00080000u;
    uint32_t sz = (raw_sz + 15u) & ~15u;
    recomp_context ac = *ctx;
    ac.r4 = S32(0x800FBAD0u);
    ac.r5 = static_cast<int64_t>(static_cast<int32_t>(sz));
    ac.r6 = 16;
    FUN_800beb3c(rdram, &ac);
    uint32_t ptr = static_cast<uint32_t>(ac.r2);
    if (ptr < 0x80100000u || ptr >= 0x807F0000u) {
        static uint32_t s_bump = 0x807C0000u;
        if (s_bump + sz >= 0x807F0000u) s_bump = 0x807C0000u;
        ptr = s_bump;
        s_bump += sz;
        std::memset(rdram + (ptr & 0x007FFFFFu), 0, sz);
    }
    { static int ac_cnt = 0; if (++ac_cnt <= 40) spidey_diag_log("[ALLOC] #%d rawsz=%06X sz=%06X ptr=%08X\n", ac_cnt, raw_sz, sz, ptr); }
    ctx->r2 = static_cast<int64_t>(static_cast<int32_t>(ptr));
}

HANDLE g_n64_game_thread = nullptr; HANDLE g_game_thread_handle = nullptr; static void start_stack_sampler() { std::thread([](){ Sleep(1500); if (!g_n64_game_thread) return; SuspendThread(g_n64_game_thread); CONTEXT c{}; c.ContextFlags = CONTEXT_FULL; GetThreadContext(g_n64_game_thread, &c); STACKFRAME64 sf{}; sf.AddrPC.Offset = c.Rip; sf.AddrPC.Mode = AddrModeFlat; sf.AddrFrame.Offset = c.Rbp; sf.AddrFrame.Mode = AddrModeFlat; sf.AddrStack.Offset = c.Rsp; sf.AddrStack.Mode = AddrModeFlat; HANDLE proc = GetCurrentProcess(); SymInitialize(proc, nullptr, TRUE); char buf[sizeof(SYMBOL_INFO)+128]{}; auto* sym = (SYMBOL_INFO*)buf; sym->SizeOfStruct = sizeof(SYMBOL_INFO); sym->MaxNameLen = 127; std::ofstream f(spidey_path("spidey_boot.log"), std::ios::app); f << "SAMPLE_STACK:"; for (int i=0; i<20 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, g_n64_game_thread, &sf, &c, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr); ++i) { DWORD64 disp=0; if (SymFromAddr(proc, sf.AddrPC.Offset, &disp, sym)) f << " <- " << sym->Name << "+0x" << std::hex << disp; } f << std::endl; ResumeThread(g_n64_game_thread); }).detach(); }
extern "C" void spidey_os_pi_start_dma_impl(uint8_t* rdram, recomp_context* ctx) { static std::vector<uint8_t> s_rom; if (s_rom.empty()) { std::ifstream rf(spidey_find_rom_path(), std::ios::binary | std::ios::ate); if (rf) { auto sz = rf.tellg(); rf.seekg(0); s_rom.resize((size_t)sz); rf.read((char*)s_rom.data(), sz); } } uint32_t mb = (uint32_t)ctx->r4; uint32_t devAddr = (uint32_t)ctx->r7 & 0x0FFFFFFFu; uint32_t vAddr = (uint32_t)MEM_W(0x10, ctx->r29) & 0x1FFFFFFFu; uint32_t len = (uint32_t)MEM_W(0x14, ctx->r29); uint32_t mq = (uint32_t)MEM_W(0x18, ctx->r29); if (mb >= 0x80000000u) { uint32_t mb_mq = (uint32_t)MEM_W(0x04, (int32_t)mb); if (mb_mq >= 0x80000000u) mq = mb_mq; } if (!s_rom.empty() && len > 0 && devAddr + len <= s_rom.size() && vAddr + len <= 0x1000000u) { for (uint32_t i = 0; i < len; ++i) MEM_B(0, (int32_t)(0x80000000u | (vAddr + i))) = s_rom[devAddr + i]; } ctx->r2 = 0; if (mq >= 0x80000000u) { ctx->r4 = (int32_t)mq; ctx->r5 = (int32_t)mb; ctx->r6 = 0; osSendMesg_recomp(rdram, ctx); } }
extern "C" void spidey_ensure_wads_loaded(uint8_t* rdram, recomp_context* ctx);
extern "C" void spidey_wait_vblank(uint8_t* rdram, recomp_context* ctx) {
    // Advance Spider-Man's game logic strictly at its native 30.000 Hz tick rate (every 2nd 60Hz VI).
    // Blocking on a real ultramodern OSMesgQueue (0x807F1000) yields the N64 cooperative scheduler during the
    // ~31ms idle window so lower-priority N64 threads (including libmus audio thread FUN_800e22f8 at pri=3!)
    // execute at full 60Hz with zero CPU contention or rubber-band catch-up ticks!
    if (!g_running.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return;
    }
    auto sr4 = ctx->r4, sr5 = ctx->r5, sr6 = ctx->r6, sr2 = ctx->r2;
    // Re-initialize our 30Hz VBlank queue if boot/heap init cleared 0x807F1000 (msgCount at +0x10 must be 1!)
    OSMesgQueue* vbq = TO_PTR(OSMesgQueue, 0x807F1000u);
    if (vbq->msgCount != 1 || vbq->msg != 0x807F1020u) {
        ctx->r4 = static_cast<int64_t>(static_cast<int32_t>(0x807F1000u));
        ctx->r5 = static_cast<int64_t>(static_cast<int32_t>(0x807F1020u));
        ctx->r6 = 1;
        osCreateMesgQueue_recomp(rdram, ctx);
    }
    // Drain any stale queued VBlank tick (prevents back-to-back rubber-band catch-up ticks after hitches)
    ctx->r4 = static_cast<int64_t>(static_cast<int32_t>(0x807F1000u));
    ctx->r5 = 0;
    ctx->r6 = 0; // OS_MESG_NOBLOCK
    osRecvMesg_recomp(rdram, ctx);
    // Block until the next 30Hz VBlank tick from vi_callback (yields cleanly to N64 audio & scheduler threads!)
    ctx->r4 = static_cast<int64_t>(static_cast<int32_t>(0x807F1000u));
    ctx->r5 = 0;
    ctx->r6 = 1; // OS_MESG_BLOCK
    osRecvMesg_recomp(rdram, ctx);
    // During cutscenes/scripted movement, also enforce a minimum 33.333ms wall-clock step so
    // stock N64 30 FPS simulation pacing can never run ahead even if a VBlank edge arrived early.
    static auto s_last_tick_time = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    if (spidey_get_cutscene_30fps_lock()) {
        constexpr auto kStock30FpsPeriod = std::chrono::microseconds(33333);
        auto elapsed = now - s_last_tick_time;
        if (elapsed < kStock30FpsPeriod) {
            std::this_thread::sleep_for(kStock30FpsPeriod - elapsed);
            now = std::chrono::steady_clock::now();
        }
    }
    s_last_tick_time = now;
    ctx->r4 = sr4; ctx->r5 = sr5; ctx->r6 = sr6; ctx->r2 = sr2;
}

extern "C" void spidey_vblank_tick(uint8_t* rdram, recomp_context* ctx) {
    uint32_t mq = static_cast<uint32_t>(ctx->r4);
    MEM_W(-0x40C8, S32(0x8010 << 16)) = 0x3D088889u; // Exact 1.0f / 30.0f s (native 30Hz physics step)
    MEM_W(-0x40C4, S32(0x8010 << 16)) = 2;
    MEM_W(-0x40C0, S32(0x8010 << 16)) = 2;
    MEM_B(0, S32(0x8010E498u)) = 0x01;
    MEM_B(0, S32(0x8010E3D0u)) = 0x01;
    if (mq == 0x800E4440u || mq == 0x8010E340u || mq == 0x8010E380u || mq == 0x8010E480u) {
        auto saved_r4 = ctx->r4, saved_r5 = ctx->r5, saved_r6 = ctx->r6;
        ctx->r5 = static_cast<int64_t>(static_cast<int32_t>(0x29Au));
        ctx->r6 = 0;
        osSendMesg_recomp(rdram, ctx);
        ctx->r4 = saved_r4; ctx->r5 = saved_r5; ctx->r6 = saved_r6;
    } else {
        static uint32_t seen[16] = {0};
        static int seen_n = 0;
        bool found = false;
        for (int i = 0; i < seen_n; ++i) if (seen[i] == mq) { found = true; break; }
        if (!found && seen_n < 16) {
            seen[seen_n++] = mq;
            spidey_diag_log("[RECV_BLOCK] mq=%08X Leaf=%s Ticks=%u\n", mq, g_spidey_leaf_name ? g_spidey_leaf_name : "?", g_spidey_mainloop_ticks);
        }
    }
}
extern "C" void spidey_submit_gfx_task(uint8_t* rdram, recomp_context* ctx) {
    static int sub_once = 0; if (++sub_once <= 3) spidey_log_hex("SUBMIT_ENTER", static_cast<uint32_t>(ctx->r5));
    uint32_t tsk = static_cast<uint32_t>(ctx->r5); if (tsk > 0 && tsk < 0x01000000u) tsk |= 0x80000000u;
    uint32_t fb  = static_cast<uint32_t>(ctx->r7);
    if (tsk >= 0x80000000u) {
        static int gts_c = 0; if (++gts_c <= 5) spidey_log_hex("GFX_TASK_SUBMIT", tsk);
        if (gts_c <= 5) spidey_log_hex("GFX_TASK_FB", fb);

        uint32_t mq = static_cast<uint32_t>(MEM_W(0x88, static_cast<int64_t>(static_cast<int32_t>(tsk))));
        if (mq >= 0x80000000u) {
            ctx->r4 = static_cast<int64_t>(static_cast<int32_t>(mq));
            ctx->r5 = MEM_W(0x8C, static_cast<int64_t>(static_cast<int32_t>(tsk)));
            ctx->r6 = 0;
            osSendMesg_recomp(rdram, ctx);
        }
        ctx->r4 = static_cast<int64_t>(static_cast<int32_t>(tsk));
        osSpTaskLoad_recomp(rdram, ctx);
        ctx->r4 = static_cast<int64_t>(static_cast<int32_t>(tsk));
        osSpTaskStartGo_recomp(rdram, ctx);
    }
}
extern "C" void spidey_submit_audio_task(uint8_t* rdram, recomp_context* ctx) {
    // FUN_800c1f98(sched=$a0, task=$a1, done_mq=$a2): run Spider-Man's recompiled n_aspMain RSP audio task
    // directly and immediately post completion to done_mq so audio runs lock-free alongside RT64 graphics!
    uint32_t tsk = static_cast<uint32_t>(ctx->r5);
    if (tsk > 0 && tsk < 0x01000000u) tsk |= 0x80000000u;
    uint32_t done_mq = static_cast<uint32_t>(ctx->r6);
    if (tsk >= 0x80000000u && tsk < 0x807FFF00u) {
        static std::once_flag s_rsp_init_once;
        std::call_once(s_rsp_init_once, []() { recomp::rsp::constants_init(); });
        OSTask* task = TO_PTR(OSTask, tsk);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_spidey_rsp_audio_mtx);
            g_spidey_in_audio_task.store(1);
            ok = recomp::rsp::run_task(rdram, task);
            g_spidey_in_audio_task.store(0);
        }
        uint32_t cnt = g_spidey_audio_tasks.fetch_add(1) + 1;
        if (cnt == 1 || cnt == 10) {
            printf("[SpideyAudio] n_aspMain RSP task #%u ok=%d type=%u ucode=0x%08X data=0x%08X list=0x%08X sz=%u\n",
                cnt, (int)ok, task->t.type, task->t.ucode, task->t.ucode_data, task->t.data_ptr, task->t.data_size);
            fflush(stdout);
            spidey_buglog_write(SPIDEY_LOG_INFO, "AUDIO",
                "n_aspMain RSP task #%u ok=%d type=%u list=0x%08X sz=%u",
                cnt, (int)ok, task->t.type, task->t.data_ptr, task->t.data_size);
        }
    }
    if (done_mq >= 0x80000000u && done_mq < 0x807FFF00u) {
        auto sr4 = ctx->r4, sr5 = ctx->r5, sr6 = ctx->r6;
        ctx->r4 = static_cast<int64_t>(static_cast<int32_t>(done_mq));
        ctx->r5 = 0;
        ctx->r6 = 0;
        osSendMesg_recomp(rdram, ctx);
        ctx->r4 = sr4; ctx->r5 = sr5; ctx->r6 = sr6;
    }
}
static RspUcodeFunc* get_spidey_rsp_ucode(const OSTask* task) {
    if (task && task->t.type == M_GFXTASK) return nullptr;
    if (task && task->t.type == M_AUDTASK) return &spidey_n_aspMain_ucode;
    return &spidey_rsp_ucode_fallback;
}

static void spidey_update_cursor_visibility() {
    if (!g_sdl_window) return;
    bool overlay_open = (g_rt64_ctx && g_rt64_ctx->app &&
        (g_rt64_ctx->app->customOverlayOpen || g_rt64_ctx->app->developerInspectorOpen));
    bool hide_cursor = g_is_fullscreen.load() && !overlay_open;
    SDL_ShowCursor(hide_cursor ? SDL_DISABLE : SDL_ENABLE);
}

static void spidey_process_pending_window_actions() {
    int menu_act = g_pending_menu_action.exchange(0);
    if (menu_act != 0 && g_rt64_ctx && g_rt64_ctx->app) {
        bool cur = g_rt64_ctx->app->customOverlayOpen;
        bool next = (menu_act == 1) ? true : (menu_act == 2) ? false : !cur;
        if (next != cur) {
            if (!next) spidey_input_cancel_remap();
            g_rt64_ctx->app->setCustomOverlayOpen(next);
            spidey_input_set_menu_capture(next);
            printf("[SpideyHD] Settings & Controller Menu: %s\n", next ? "OPEN" : "CLOSED");
            fflush(stdout);
        }
        if (std::this_thread::get_id() == g_window_thread_id) {
            spidey_update_cursor_visibility();
        }
    }

    if (std::this_thread::get_id() == g_window_thread_id && g_sdl_window) {
        int fs_req = g_pending_fullscreen.exchange(-1);
        if (fs_req != -1) {
            bool want_fs = (fs_req != 0);
            SDL_SetWindowFullscreen(g_sdl_window, want_fs ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
            g_is_fullscreen.store(want_fs);
            printf("[SpideyHD] Display Mode: %s\n", want_fs ? "Borderless Fullscreen" : "Windowed");
            fflush(stdout);
        }
        // Continuously enforce cursor hiding in fullscreen when no overlay is open
        // so Windows/ImGui never leaves a stray mouse arrow visible at the top of the screen!
        spidey_update_cursor_visibility();
    }
}

static void poll_sdl_input() {
    if (std::this_thread::get_id() == g_window_thread_id) {
        spidey_input_poll();
    }
    spidey_process_pending_window_actions();
}

static bool get_n64_input(int controller_num, uint16_t* buttons, float* x, float* y) {
    return spidey_input_get_n64(controller_num, buttons, x, y);
}

extern "C" void FUN_80024ad4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80024adc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80024ae4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80024aec(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80035638(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800369bc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8004a1dc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80052fdc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80055cc0(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80067314(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8006f8e4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80081590(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800826a8(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80083c20(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80086154(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8008bfb4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80093b88(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800a1970(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800a9d20(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800b36dc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800be810(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c1368(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c6614(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f50(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f48(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f40(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80024af4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c20dc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80023530(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800e26d4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800d9f3c(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80028428(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8003ff20(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80040fdc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800424fc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80045c44(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800460b8(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8005c10c(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80065c88(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80065d74(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80065e40(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80066138(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80067830(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80068c68(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8008757c(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800876d0(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800b39d8(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80031f58(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8003fee0(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800498b4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800498bc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8005c5cc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800615f0(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80061b64(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80061b6c(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80061b74(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80061b7c(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80061b84(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80068f60(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8006acfc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8006ad30(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8006c65c(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80074b58(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8007794c(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8007ca40(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800829e4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80083068(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80083070(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800ad558(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800adcec(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800adcf4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800adcfc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f58(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f60(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f68(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f70(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f78(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f80(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f88(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c1370(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800caec0(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800caec8(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800caed0(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800caed8(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800caee0(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800caee8(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800caef0(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800caef8(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8008a774(uint8_t* rdram, recomp_context* ctx);
static LONG WINAPI SpideyCrashHandler(EXCEPTION_POINTERS* ep); extern "C" void spidey_dump_decompressed_code(uint8_t* rdram, recomp_context* ctx) { ctx->r29 = static_cast<int64_t>(static_cast<int32_t>(0x800F0000u));
    std::ifstream din(spidey_path("decompressed_rdram.bin"), std::ios::binary);
    if (din) {
        din.seekg(0, std::ios::beg);
        std::vector<uint8_t> d(0x116000);
        din.read(reinterpret_cast<char*>(d.data()), d.size());
        // Restore pristine .text + .rodata + .data at exact 1:1 VRAM offsets
        for (uint32_t i = 0x00400; i < 0x116000; ++i) {
            MEM_B(0, static_cast<int64_t>(static_cast<int32_t>(0x80000000u + i))) = d[i];
        }
        MEM_W(0, static_cast<int64_t>(static_cast<int32_t>(0x80000300u))) = 1;
        MEM_W(0, static_cast<int64_t>(static_cast<int32_t>(0x80000318u))) = 0x00800000;
        { std::ifstream vt(spidey_path("decompressed_rdram.bin"), std::ios::binary); if (vt) { vt.seekg(0x11F20, std::ios::beg); std::vector<uint8_t> vtb(0xE0E0); vt.read((char*)vtb.data(), vtb.size()); for (uint32_t j=0; j<0xE0E0; ++j) MEM_B(0, (int64_t)(int32_t)(0x80011F20u + j)) = vtb[j]; } } log_boot("LOADED_PRISTINE_1TO1_CODE_AND_VTABLES");
    }
    for (const auto& f : section_0_text_funcs) {
        if (f.func != nullptr) {
            recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80000400u + f.offset), f.func);
        }
    }
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C20DCu), FUN_800c20dc); log_boot("REGISTERED_ALL_2118_FUNCTIONS"); log_boot("BOOTROM_STUBBED"); VirtualAlloc(rdram + 0x1000, 0x0FFFF000, MEM_COMMIT, PAGE_READWRITE); spidey_buglog_install_crash_handlers(); MEM_W(0, static_cast<int64_t>(static_cast<int32_t>(0x800FBAE4u))) = static_cast<int32_t>(0x807F1000u); MEM_W(0x10, static_cast<int64_t>(static_cast<int32_t>(0x807F1000u))) = 1; MEM_W(0x14, static_cast<int64_t>(static_cast<int32_t>(0x807F1000u))) = static_cast<int32_t>(0x807F1020u); MEM_W(0, static_cast<int64_t>(static_cast<int32_t>(0x800FBF98u))) = 0x400000; ctx->r4 = static_cast<int64_t>(static_cast<int32_t>(0x800E4278u)); FUN_800c0c70(rdram, ctx); MEM_W(0x1C4, static_cast<int64_t>(static_cast<int32_t>(0x800E4278u))) = static_cast<int32_t>(0x80016C30u); MEM_W(-0x1D00, S32(0x8011 << 16)) = S32(0x80340000u); MEM_W(-0x1CFC, S32(0x8011 << 16)) = S32(0x80360000u); MEM_W(-0xBC4, S32(0x8010 << 16)) = S32(0x80340000u); MEM_W(-0x1D1C, S32(0x8011 << 16)) = 0x20000; log_boot("RW_ENABLED");
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C0F48u), FUN_800c0f48);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C0F40u), FUN_800c0f40);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80024AD4u), FUN_80024ad4);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80024ADCu), FUN_80024adc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80024AE4u), FUN_80024ae4);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80024AECu), FUN_80024aec);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80024AF4u), FUN_80024af4);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80035638u), FUN_80035638);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800369BCu), FUN_800369bc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8004A1DCu), FUN_8004a1dc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80052FDCu), FUN_80052fdc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80055CC0u), FUN_80055cc0);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80067314u), FUN_80067314);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8006F8E4u), FUN_8006f8e4);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80081590u), FUN_80081590);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800826A8u), FUN_800826a8);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80083C20u), FUN_80083c20);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80086154u), FUN_80086154);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8008BFB4u), FUN_8008bfb4);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80093B88u), FUN_80093b88);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800A1970u), FUN_800a1970);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800A9D20u), FUN_800a9d20);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800B36DCu), FUN_800b36dc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800BE810u), FUN_800be810);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C1368u), FUN_800c1368);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C6614u), FUN_800c6614);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C0F50u), FUN_800c0f50);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80023530u), FUN_80023530);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800E26D4u), FUN_800e26d4);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800D9F3Cu), FUN_800d9f3c);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80028428u), FUN_80028428);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8003FF20u), FUN_8003ff20);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80040FDCu), FUN_80040fdc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800424FCu), FUN_800424fc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80045C44u), FUN_80045c44);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800460B8u), FUN_800460b8);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8005C10Cu), FUN_8005c10c);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80065C88u), FUN_80065c88);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80065D74u), FUN_80065d74);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80065E40u), FUN_80065e40);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80066138u), FUN_80066138);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80067830u), FUN_80067830);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80068C68u), FUN_80068c68);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8008757Cu), FUN_8008757c);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800876D0u), FUN_800876d0);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800B39D8u), FUN_800b39d8);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80031F58u), FUN_80031f58);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8003FEE0u), FUN_8003fee0);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800498B4u), FUN_800498b4);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800498BCu), FUN_800498bc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8005C5CCu), FUN_8005c5cc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800615F0u), FUN_800615f0);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80061B64u), FUN_80061b64);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80061B6Cu), FUN_80061b6c);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80061B74u), FUN_80061b74);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80061B7Cu), FUN_80061b7c);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80061B84u), FUN_80061b84);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80068F60u), FUN_80068f60);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8006ACFCu), FUN_8006acfc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8006AD30u), FUN_8006ad30);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8006C65Cu), FUN_8006c65c);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80074B58u), FUN_80074b58);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8007794Cu), FUN_8007794c);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8007CA40u), FUN_8007ca40);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800829E4u), FUN_800829e4);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80083068u), FUN_80083068);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x80083070u), FUN_80083070);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800AD558u), FUN_800ad558);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800ADCECu), FUN_800adcec);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800ADCF4u), FUN_800adcf4);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800ADCFCu), FUN_800adcfc);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C0F58u), FUN_800c0f58);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C0F60u), FUN_800c0f60);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C0F68u), FUN_800c0f68);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C0F70u), FUN_800c0f70);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C0F78u), FUN_800c0f78);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C0F80u), FUN_800c0f80);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C0F88u), FUN_800c0f88);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800C1370u), FUN_800c1370);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800CAEC0u), FUN_800caec0);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800CAEC8u), FUN_800caec8);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800CAED0u), FUN_800caed0);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800CAED8u), FUN_800caed8);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800CAEE0u), FUN_800caee0);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800CAEE8u), FUN_800caee8);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800CAEF0u), FUN_800caef0);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x800CAEF8u), FUN_800caef8);
    recomp::overlays::add_loaded_function(static_cast<int32_t>(0x8008A774u), FUN_8008a774);
}

extern "C" void spidey_pi_rom_read_impl(uint8_t* rdram, recomp_context* ctx) {
    static std::vector<uint8_t> rom;
    if (rom.empty()) {
        std::ifstream rf(spidey_find_rom_path(), std::ios::binary | std::ios::ate);
        if (rf) {
            std::streamsize sz = rf.tellg();
            rf.seekg(0, std::ios::beg);
            rom.resize(static_cast<size_t>(sz));
            rf.read(reinterpret_cast<char*>(rom.data()), sz);
        }
    }
    uint32_t rom_off   = static_cast<uint32_t>(ctx->r4) & 0x0FFFFFFFu;
    uint32_t dram_addr = static_cast<uint32_t>(ctx->r5) & 0x1FFFFFFFu;
    uint32_t len       = static_cast<uint32_t>(ctx->r6);
    if (rom.empty() || len == 0 || rom_off + len > rom.size() || dram_addr + len > 0x1000000u) {
        return;
    }
    for (uint32_t i = 0; i < len; ++i) {
        MEM_B(0, static_cast<int64_t>(static_cast<int32_t>(0x80000000u | (dram_addr + i)))) = rom[rom_off + i];
    }
}

#include <dbghelp.h>
extern "C" void FUN_80024ad4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80024adc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80024ae4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80024aec(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80035638(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800369bc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8004a1dc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80052fdc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80055cc0(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80067314(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8006f8e4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80081590(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800826a8(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80083c20(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80086154(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_8008bfb4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80093b88(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800a1970(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800a9d20(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800b36dc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800be810(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c1368(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c6614(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f50(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f48(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c0f40(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80024af4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800c20dc(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80023530(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800e26d4(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_800d9f3c(uint8_t* rdram, recomp_context* ctx);
extern "C" void FUN_80028428(uint8_t* rdram, recomp_context* ctx);
static LONG WINAPI SpideyCrashHandler(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord) {
        DWORD code = ep->ExceptionRecord->ExceptionCode;
        if (code == 0x40010006 || code == 0x80000003 || code == 0xE06D7363 || code == 0x406D1388) {
            return EXCEPTION_CONTINUE_SEARCH;
        }
        // Guard non-thread-safe dbghelp.dll and only initialize symbols once!
        static std::mutex s_sym_mtx;
        static bool s_sym_init = false;
        std::lock_guard<std::mutex> lk(s_sym_mtx);
        HANDLE proc = GetCurrentProcess();
        if (!s_sym_init) {
            SymInitialize(proc, nullptr, TRUE);
            s_sym_init = true;
        }
        char buf[sizeof(SYMBOL_INFO) + 256]{};
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        DWORD64 disp = 0;
        DWORD64 addr = reinterpret_cast<DWORD64>(ep->ExceptionRecord->ExceptionAddress);
        std::ofstream f(spidey_path("spidey_crash.log"), std::ios::app);
        f << "EXC_CODE: 0x" << std::hex << code << " AT: 0x" << addr << std::endl;
        if (code == 0xc0000005 && ep->ExceptionRecord->NumberParameters >= 2) {
            f << "ACCESS_TYPE: " << ep->ExceptionRecord->ExceptionInformation[0]
              << " TARGET_ADDR: 0x" << std::hex << ep->ExceptionRecord->ExceptionInformation[1] << std::endl;
        }
        HMODULE hMod = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)addr, &hMod) && hMod) {
            char modName[MAX_PATH]{};
            GetModuleFileNameA(hMod, modName, MAX_PATH);
            f << "MODULE: " << modName << " +0x" << std::hex << (addr - (DWORD64)hMod) << std::endl;
        }
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
        if (SymFromAddr(proc, addr, &disp, sym)) {
            f << "CRASH_FUNC: " << sym->Name << " +0x" << std::hex << disp << std::endl;
        }
        IMAGEHLP_LINE64 lineInfo{};
        lineInfo.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
        DWORD lineDisp = 0;
        if (SymGetLineFromAddr64(proc, addr, &lineDisp, &lineInfo)) {
            f << "CRASH_LINE: " << lineInfo.FileName << ":" << std::dec << lineInfo.LineNumber << std::endl;
        }
        f.close();
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

extern "C" { extern uint32_t g_spidey_mainloop_ticks; int32_t g_spidey_last_case = -1; uint32_t g_spidey_phase = 0; uint32_t g_spidey_last_msg = 0xFFFFFFFFu; uint32_t g_spidey_last_func = 0; } extern uint32_t g_spidey_gfx_tasks;
static void poll_sdl_input();
extern uint32_t g_spidey_texrects;
extern uint32_t g_spidey_tris;
extern uint32_t g_spidey_texloads;
extern bool g_spidey_dump_dl;
static uint32_t p_gfx = 0, p_tr = 0, p_tri = 0, p_tl = 0; static bool did_struct_scan = false;
static uint32_t prev_next_id = 0, prev_scr = 0;
#include <intrin.h>
extern "C" {
    uint32_t g_spidey_vi_fb = 0; extern const char* g_spidey_leaf_name;
    uint32_t g_spidey_trace_ring[16] = {0};
    uint32_t g_spidey_trace_idx = 0;
    void spidey_record_call(uint32_t addr) { if (addr == 0) { static int nc = 0; if (++nc <= 10) { printf("[SpideyDiag] NULL_JUMP_AT Leaf=%s (Ticks=%u)\n", g_spidey_leaf_name, g_spidey_mainloop_ticks); fflush(stdout); spidey_buglog_write(SPIDEY_LOG_BUG, "N64", "NULL_JUMP_AT Leaf=%s (Ticks=%u) | LastFn=0x%08X | Chain=%s->%s->%s->%s", g_spidey_leaf_name, g_spidey_mainloop_ticks, g_spidey_last_func, spidey_get_leaf(4), spidey_get_leaf(3), spidey_get_leaf(2), spidey_get_leaf(1)); } }
        g_spidey_last_func = addr;
        g_spidey_trace_ring[g_spidey_trace_idx & 15u] = addr;
        g_spidey_trace_idx++;
    }
}

static void spidey_collect_crash_context(char* outBuf, size_t outBufSize) {
    const SpideySettings& s = spidey_settings_get();
    RT64::FSR4Status fsr = RT64::GetFSR4Status();
    char ringStr[256]{};
    size_t rp = 0;
    for (int i = 16; i >= 1; --i) {
        uint32_t fn = g_spidey_trace_ring[(g_spidey_trace_idx - (uint32_t)i) & 15u];
        if (fn != 0 && rp + 12 < sizeof(ringStr)) {
            rp += (size_t)snprintf(ringStr + rp, sizeof(ringStr) - rp, "%s%08X", rp ? "->" : "", fn);
        }
    }
    snprintf(outBuf, outBufSize,
        "  N64 Ticks      : %u | Phase=%u | Case=%d | GfxTasks=%u | VI_FB=0x%08X\n"
        "  N64 State      : NextID=0x%08X | ScreenPtr=0x%08X\n"
        "  N64 Leaf Chain : %s -> %s -> %s -> %s (ActiveLeaf=%s | LastFn=0x%08X)\n"
        "  N64 Call Ring  : %s\n"
        "  Active Settings: Fullscreen=%d | ResScale=%dx | Upscaler=%d | MSAA=%d | FG=%d | RT=%d(%.2f) | DynLight=%d(%.2f) | Mood=%d | 4xAI=%d\n"
        "  FSR 4.1.2 State: Backend=%s | Provider=%s | Init=%d | Active=%d | Render=%ux%u -> Upscale=%ux%u | LastErr=%s\n",
        g_spidey_mainloop_ticks, g_spidey_phase, g_spidey_last_case, g_spidey_gfx_tasks, g_spidey_vi_fb,
        prev_next_id, prev_scr,
        spidey_get_leaf(4), spidey_get_leaf(3), spidey_get_leaf(2), spidey_get_leaf(1),
        g_spidey_leaf_name ? g_spidey_leaf_name : "none", g_spidey_last_func,
        ringStr[0] ? ringStr : "(empty)",
        (int)s.fullscreen, s.res_scale, s.screen_upscaler, s.msaa_mode, s.frame_gen_mode,
        (int)s.ray_tracing, s.rt_strength, (int)s.dynamic_lighting, s.dyn_light_strength, s.lighting_mood, (int)s.ai_4x_textures,
        fsr.backend.empty() ? "none" : fsr.backend.c_str(),
        fsr.providerVersion.empty() ? "none" : fsr.providerVersion.c_str(),
        (int)fsr.initialized, (int)fsr.activeThisFrame,
        fsr.renderWidth, fsr.renderHeight, fsr.upscaleWidth, fsr.upscaleHeight,
        fsr.lastError.empty() ? "none" : fsr.lastError.c_str());
}
extern "C" void spidey_custom_entrypoint(uint8_t* rdram, recomp_context* ctx) {
    ctx->r29 = static_cast<int64_t>(static_cast<int32_t>(0x807BFFF0u));
    spidey_dump_decompressed_code(rdram, ctx);
    osViSetMode_recomp(rdram, ctx); ctx->r4 = S32(0x800E4440u); ctx->r5 = S32(0x800E4480u); ctx->r6 = 8; osCreateMesgQueue_recomp(rdram, ctx);
    // Create dedicated 30Hz cooperative VBlank queue at 0x807F1000 (capacity 1) so spidey_wait_vblank yields to N64 audio/scheduler threads!
    ctx->r4 = S32(0x807F1000u); ctx->r5 = S32(0x807F1020u); ctx->r6 = 1; osCreateMesgQueue_recomp(rdram, ctx);
    MEM_W(-0x40D0, S32(0x8010 << 16)) = S32(0x800E4278u); MEM_W(0x1C4, S32(0x800E4278u)) = S32(0x80016C30u);
    MEM_W(0x1C48, S32(0x8001 << 16)) = S32(0xB0080516u);
    MEM_W(0x1C4C, S32(0x8001 << 16)) = S32(0xB0080516u);
    { uint32_t a = (uint32_t)MEM_W(0x1C48, S32(0x8001 << 16)); uint32_t b = (uint32_t)MEM_W(0x1C4C, S32(0x8001 << 16)); uint32_t c = *(uint32_t*)(rdram + 0x11C48); uint32_t d = *(uint32_t*)(rdram + 0x11C4C); spidey_diag_log("[SEED] read1C48=%08X read1C4C=%08X raw1C48=%08X raw1C4C=%08X\n", a, b, c, d); }
    log_boot("SEEDED_PKR_ROOT_80011C48_4C");
    // Lightweight non-blocking telemetry thread (never suspends game thread!)
    std::thread([rdram]() {
        while (g_running.load()) {
            std::this_thread::sleep_for(std::chrono::seconds(2));
            if (!g_running.load()) break;
            uint32_t next_id = *(uint32_t*)(rdram + 0x0E3274);
            uint32_t cur_scr = _byteswap_ulong(*(uint32_t*)(rdram + 0x0E327C));
            double p_fps = 0.0, p_avg = 0.0, p_max = 0.0;
            double wl_ms = 0.0, match_ms = 0.0, rcpu_ms = 0.0, rgpu_ms = 0.0, dl_ms = 0.0;
            uint32_t vi_rate = 0, tgt_rate = 0;
            uint32_t fb_w = 0, fb_h = 0;
            if (g_rt64_ctx && g_rt64_ctx->app && g_rt64_ctx->app->presentQueue && g_rt64_ctx->app->sharedQueueResources) {
                auto* app = g_rt64_ctx->app.get();
                const auto& prof = app->presentQueue->presentProfiler;
                p_avg = prof.average();
                if (p_avg > 0.05) p_fps = 1000.0 / p_avg;
                const double* data = prof.data();
                for (size_t i = 0; i < prof.size(); ++i) if (data[i] > p_max) p_max = data[i];
                vi_rate = app->sharedQueueResources->viOriginalRate;
                tgt_rate = app->sharedQueueResources->targetRate;
                if (app->workloadQueue) {
                    wl_ms    = app->workloadQueue->workloadProfiler.average();
                    match_ms = app->workloadQueue->matchingProfiler.average();
                    rcpu_ms  = app->workloadQueue->rendererCPUProfiler.average();
                    rgpu_ms  = app->workloadQueue->rendererGPUProfiler.average();
                }
                if (app->state) {
                    dl_ms = app->state->dlCpuProfiler.average();
                    auto sz = app->state->viHistory.top().vi.fbSize();
                    fb_w = sz.x; fb_h = sz.y;
                }
            }
            SpideyInterpStats ist{};
            int32_t delta_ticks = (int32_t)MEM_W(0x4188, S32(0x800E << 16));
            int32_t delta_sq    = (int32_t)MEM_W(0x418C, S32(0x800E << 16));
            if (g_rt64_ctx && g_rt64_ctx->app) {
                ist = spidey_interp_get_stats(g_rt64_ctx->app.get());
            }
            if (next_id != prev_next_id || cur_scr != prev_scr) {
                printf("[SpideyDiag] STATE_CHANGE @ Ticks=%u: NextID 0x%08X->0x%08X | Scr 0x%08X->0x%08X\n",
                    g_spidey_mainloop_ticks, prev_next_id, next_id, prev_scr, cur_scr);
                spidey_buglog_write(SPIDEY_LOG_INFO, "STATE",
                    "STATE_CHANGE @ Ticks=%u: NextID 0x%08X->0x%08X | Scr 0x%08X->0x%08X",
                    g_spidey_mainloop_ticks, prev_next_id, next_id, prev_scr, cur_scr);
                prev_next_id = next_id; prev_scr = cur_scr;
            }
            uint32_t skP = 0, skW = 0, skB = 0, wUsMax = 0;
            if (g_rt64_ctx && g_rt64_ctx->app && g_rt64_ctx->app->sharedQueueResources) {
                auto* sq = g_rt64_ctx->app->sharedQueueResources.get();
                skP = sq->dbgSkipPresent.exchange(0);
                skW = sq->dbgSkipWorkload.exchange(0);
                skB = sq->dbgBudgetSkip.exchange(0);
                wUsMax = sq->dbgWaitUsMax.exchange(0);
            }
            static uint64_t p_aud_frames = 0;
            SpideyAudioStats ast = spidey_audio_get_stats();
            double aud_in_hz = static_cast<double>(ast.total_frames_in - p_aud_frames) * 0.5;
            p_aud_frames = ast.total_frames_in;
            printf("[SpideyPerf] Gfx=%u (+%u) | dtTicks=%d dtSq=%d | Present=%.1f FPS (avg=%.1f max=%.1fms) | WL=%.1f RenGPU=%.1f | skip(P=%u W=%u B=%u wait=%.1fms) | VI=%u->%uHz | Interp Proj=%u/%u Xform=%u/%u (tag=%u/%u) | Aud(t=%u b=%u q=%u in=%.0fHz ur=%u ov=%u pk=%d %s@%uHz act=%d)\n",
                g_spidey_gfx_tasks, g_spidey_gfx_tasks - p_gfx, delta_ticks, delta_sq,
                p_fps, p_avg, p_max, wl_ms, rgpu_ms, skP, skW, skB, wUsMax / 1000.0, vi_rate, tgt_rate,
                ist.matched_projs, ist.total_projs, ist.matched_world, ist.total_world,
                ist.tagged_projs, ist.tagged_world,
                g_spidey_audio_tasks.load(), ast.total_buffers, ast.queued_frames, aud_in_hz,
                ast.underruns, ast.overflows, ast.last_peak, ast.backend, ast.out_freq, (int)ast.device_active);
            static uint32_t s_perf_tick = 0;
            static bool s_logged_fsr4_info = false;
            if (!s_logged_fsr4_info) {
                RT64::FSR4Status fsr = RT64::GetFSR4Status();
                if (fsr.initialized || !fsr.lastError.empty()) {
                    s_logged_fsr4_info = true;
                    spidey_buglog_write(fsr.initialized ? SPIDEY_LOG_INFO : SPIDEY_LOG_WARN, "FSR4",
                        "FSR4 Status: Init=%d Backend=%s Provider=%s Render=%ux%u->Upscale=%ux%u Err=%s",
                        (int)fsr.initialized, fsr.backend.c_str(), fsr.providerVersion.c_str(),
                        fsr.renderWidth, fsr.renderHeight, fsr.upscaleWidth, fsr.upscaleHeight,
                        fsr.lastError.empty() ? "none" : fsr.lastError.c_str());
                }
            }
            // Log periodic perf snapshot (every 6s) and immediately flag any gameplay stutter/hitch!
            if ((++s_perf_tick % 3u) == 1u) {
                spidey_buglog_write(SPIDEY_LOG_PERF, "PERF",
                    "Gfx=%u (+%u) | Present=%.1f FPS (avg=%.1f max=%.1fms) | WL=%.1f RenGPU=%.1f | skip(P=%u W=%u B=%u) | VI=%u->%uHz | FB=%ux%u | Interp=%u/%u",
                    g_spidey_gfx_tasks, g_spidey_gfx_tasks - p_gfx, p_fps, p_avg, p_max,
                    wl_ms, rgpu_ms, skP, skW, skB, vi_rate, tgt_rate, fb_w, fb_h, ist.matched_world, ist.total_world);
            }
            if (g_spidey_gfx_tasks > 180 && (p_max > 60.0 || (p_fps > 1.0 && p_fps < 45.0) || skP > 15)) {
                spidey_buglog_write(SPIDEY_LOG_WARN, "HITCH",
                    "Frame hitch detected @ Ticks=%u (NextID=0x%08X): Present=%.1f FPS max=%.1fms WL=%.1fms RenGPU=%.1fms skip(P=%u W=%u B=%u)",
                    g_spidey_mainloop_ticks, next_id, p_fps, p_max, wl_ms, rgpu_ms, skP, skW, skB);
            }
            p_gfx = g_spidey_gfx_tasks;
            fflush(stdout);
        }
    }).detach();
    ultramodern::init_timers(rdram);
    recomp_entrypoint(rdram, ctx); log_boot("NATIVE_80000400_RETURNED");
    ultramodern::run_next_thread_and_wait(rdram);
}
extern "C" void FUN_80000b1c(uint8_t* rdram, recomp_context* ctx);

static int spidey_extract_rom_ui_assets() {
    std::ifstream rf(spidey_find_rom_path(), std::ios::binary | std::ios::ate);
    if (!rf.is_open()) { printf("[ExtractUI] Cannot open ROM\n"); return 1; }
    size_t rom_sz = (size_t)rf.tellg(); rf.seekg(0, std::ios::beg);
    std::vector<uint8_t> rom(rom_sz);
    rf.read((char*)rom.data(), rom_sz);

    std::vector<uint8_t> rdram(0x1000000u, 0);
    std::ifstream din(spidey_path("decompressed_rdram.bin"), std::ios::binary);
    if (din.is_open()) {
        std::vector<uint8_t> d((std::istreambuf_iterator<char>(din)), std::istreambuf_iterator<char>());
        for (size_t i = 0; i < d.size() && i < 0x800000u; ++i) rdram[i ^ 3] = d[i];
    }

    const std::string out_dir = spidey_path("rom_tex_dump");
    std::filesystem::create_directories(out_dir);

    auto read_be32 = [&](size_t off) -> uint32_t {
        return ((uint32_t)rom[off] << 24) | ((uint32_t)rom[off+1] << 16) | ((uint32_t)rom[off+2] << 8) | rom[off+3];
    };

    auto dump_erz = [&](size_t rom_off, size_t comp_sz, const std::string& prefix) -> bool {
        if (rom_off + 12 > rom_sz || comp_sz < 12 || comp_sz > 0x200000u) return false;
        if (rom[rom_off] != 'E' || rom[rom_off+1] != 'R' || rom[rom_off+2] != 'Z') return false;
        uint32_t decomp_sz = read_be32(rom_off + 4);
        if (decomp_sz < 64 || decomp_sz > 0x200000u) return false;

        const uint32_t src_addr = 0x80400000u;
        const uint32_t dst_addr = 0x80580000u;
        for (size_t i = 0; i < comp_sz; ++i) rdram[((src_addr - 0x80000000u) + i) ^ 3] = rom[rom_off + i];
        memset(rdram.data() + (dst_addr - 0x80000000u), 0, std::min<size_t>(decomp_sz + 64, 0x200000u));

        recomp_context ctx{};
        ctx.r29 = (int64_t)(int32_t)0x803F0000u;
        ctx.r4  = (int64_t)(int32_t)src_addr;
        ctx.r5  = (int64_t)(int32_t)dst_addr;
        ctx.r6  = (int64_t)(int32_t)comp_sz;
        FUN_80000b1c(rdram.data(), &ctx);

        std::vector<uint8_t> out(decomp_sz);
        for (uint32_t i = 0; i < decomp_sz; ++i) out[i] = rdram[((dst_addr - 0x80000000u) + i) ^ 3];

        std::string fname = out_dir + "/" + prefix + ".bin";
        std::ofstream of(fname, std::ios::binary);
        of.write((const char*)out.data(), out.size());
        return true;
    };

    // 1. Dump all 262 TexWAD entries at 0x0089E9CE
    const size_t tw_base = 0x0089E9CEu;
    uint32_t tw_cnt = read_be32(tw_base);
    int dumped = 0;
    for (uint32_t i = 0; i < tw_cnt && i < 512; ++i) {
        uint32_t o0 = read_be32(tw_base + 4 + i * 4);
        uint32_t o1 = read_be32(tw_base + 8 + i * 4);
        if (o1 > o0) {
            char tag[64];
            snprintf(tag, sizeof(tag), "texwad_%03u", i);
            if (dump_erz(tw_base + o0, o1 - o0, tag)) dumped++;
        }
    }

    // 2. Also scan ROM for any other ERZ\x02 / ERZ\x01 blocks in the UI/frontend region (0x0 - 0xC00000)
    int extra = 0;
    for (size_t pos = 0; pos + 16 < std::min<size_t>(rom_sz, 0xC00000u); ++pos) {
        if (rom[pos] == 'E' && rom[pos+1] == 'R' && rom[pos+2] == 'Z' && (rom[pos+3] == 1 || rom[pos+3] == 2)) {
            uint32_t dsz = read_be32(pos + 4);
            uint32_t csz = read_be32(pos + 8);
            if (dsz >= 128 && dsz <= 0x100000u && csz >= 16 && csz <= 0x100000u && pos + 12 + csz <= rom_sz) {
                if (pos >= tw_base && pos < tw_base + 0x200000u) continue;
                char tag[64];
                snprintf(tag, sizeof(tag), "rom_%08X", (unsigned)pos);
                if (dump_erz(pos, csz + 12, tag)) extra++;
            }
        }
    }
    printf("[ExtractUI] Dumped %d TexWAD entries + %d extra ROM ERZ blocks to %s\n", dumped, extra, out_dir.c_str());
    return 0;
}

static void spidey_request_quit() {
    static std::atomic<bool> s_quitting{ false };
    if (s_quitting.exchange(true)) return;
    g_running.store(false);
    if (g_sdl_window) {
        SDL_HideWindow(g_sdl_window);
    }
    // Fail-safe watchdog so Alt+F4 / Window Close NEVER hangs on stuck N64/RT64 threads
    std::thread([]() {
        Sleep(250);
        TerminateProcess(GetCurrentProcess(), 0);
    }).detach();
    spidey_settings_save();
    spidey_audio_shutdown();
    spidey_buglog_shutdown("Normal game exit (Alt+F4 / Window Close)");
    timeEndPeriod(1);
    _exit(0);
}

int main(int argc, char** argv) {
    timeBeginPeriod(1);
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--autotest") == 0) g_spidey_autotest = 1;
        if (strcmp(argv[i], "--extract-ui") == 0) return spidey_extract_rom_ui_assets();
        if (strcmp(argv[i], "--dump-wav") == 0 && i + 1 < argc) spidey_audio_enable_wav_dump(argv[++i]);
    }
    spidey_buglog_init("SpideyHDRecomp", argc, argv, false);
    spidey_buglog_set_crash_context_cb(&spidey_collect_crash_context);
    spidey_buglog_install_crash_handlers();
    spidey_buglog_dump_system_info();
    spidey_buglog_dump_file("spidey_settings.json", spidey_path("spidey_settings.json").c_str());

    DWORD out_type = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
    if (out_type == FILE_TYPE_UNKNOWN) {
        if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
        FILE* fp; freopen_s(&fp, "CONOUT$", "w", stdout); freopen_s(&fp, "CONOUT$", "w", stderr);
    }
    printf("[SpideyDiag] Live terminal diagnostics attached. Bug report log: %s\n", spidey_buglog_get_path()); fflush(stdout);
    SDL_SetMainReady();
    // Audio is handled directly by our native Windows WASAPI / WinMM engine (spidey_audio_out.cpp)
    // so SDL2 never touches DirectSound/WASAPI or glitches the Windows 11 Volume Mixer!
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_HAPTIC) != 0) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "SDL", "SDL_Init with haptic failed (%s), retrying without haptic", SDL_GetError());
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
            spidey_buglog_write(SPIDEY_LOG_ERROR, "SDL", "SDL_Init FAILED: %s", SDL_GetError());
            spidey_buglog_shutdown("Aborted: SDL_Init failed");
            return 1;
        }
    }
    spidey_audio_init();
    spidey_buglog_write(SPIDEY_LOG_INFO, "SDL", "SDL2 initialized cleanly.");
    spidey_settings_load();
    spidey_menu_set_fullscreen_callback(&spidey_request_fullscreen);
    spidey_menu_set_close_callback(&spidey_request_close_menu);

    spidey_input_set_callbacks(
        &spidey_request_quit,
        []() {
            if (g_rt64_ctx && g_rt64_ctx->app) {
                g_rt64_ctx->app->processDeveloperShortcut(RT64::Application::DeveloperShortcut::Inspector);
                if (std::this_thread::get_id() == g_window_thread_id) spidey_update_cursor_visibility();
            }
        },
        []() {
            if (g_rt64_ctx && g_rt64_ctx->app && g_rt64_ctx->app->textureCache) {
                bool& en = g_rt64_ctx->app->textureCache->textureMap.replacementMapEnabled;
                en = !en;
                spidey_settings_get().ai_4x_textures = en;
                spidey_settings_save();
                printf("[SpideyHD] 4x AI Upscaled HD Textures: %s\n", en ? "ON" : "OFF");
                fflush(stdout);
            }
        },
        &spidey_request_toggle_fullscreen,
        &spidey_request_toggle_menu,
        nullptr // RT64's ApplicationWindow::sdlEventFilter already forwards SDL2 events to ImGui directly
    );
    spidey_input_init();
    // window created on graphics thread in create_window

    const std::string config_dir = spidey_path("config");
    std::filesystem::create_directories(config_dir);
    recomp::register_config_path(config_dir);

    recomp::overlays::overlay_section_table_data_t sections_data{ section_table, num_sections, num_sections };
    recomp::overlays::overlays_by_index_t overlays_data{ overlay_sections_by_index, 1 };
    recomp::overlays::register_overlays(sections_data, overlays_data);

    std::vector<uint8_t> rom_bytes;
    std::ifstream rom_in(spidey_find_rom_path(), std::ios::binary | std::ios::ate);
    if (rom_in.is_open()) {
        std::streamsize sz = rom_in.tellg(); rom_in.seekg(0, std::ios::beg);
        rom_bytes.resize(static_cast<size_t>(sz));
        rom_in.read(reinterpret_cast<char*>(rom_bytes.data()), sz);
    }
    uint64_t exact_hash = rom_bytes.empty() ? 0 : XXH3_64bits(rom_bytes.data(), rom_bytes.size());

    if (rom_bytes.empty()) {
        spidey_buglog_write(SPIDEY_LOG_ERROR, "ROM", "Spider-Man (USA).z64 could not be opened or is empty!");
    } else {
        spidey_buglog_write(SPIDEY_LOG_INFO, "ROM", "Loaded Spider-Man (USA).z64 (%zu bytes, XXH3=0x%016llX)",
            rom_bytes.size(), (unsigned long long)exact_hash);
    }

    recomp::GameEntry entry{};
    entry.rom_hash = exact_hash;
    entry.internal_name = "SPIDER-MAN"; entry.display_name = "Spider-Man (USA) HD Recomp";
    entry.game_id = u8"spidey_usa"; entry.mod_game_id = "spidey_usa";
    entry.save_type = recomp::SaveType::Eep16k; entry.is_enabled = true;
    entry.entrypoint_address = 0x80000400; entry.entrypoint = spidey_custom_entrypoint;
    entry.on_init_callback = [](uint8_t* rdram, recomp_context*) {
        std::ifstream din(spidey_path("decompressed_rdram.bin"), std::ios::binary);
        if (din) {
            std::vector<uint8_t> d(0x120000);
            din.read(reinterpret_cast<char*>(d.data()), d.size());
            for (uint32_t i = 0x16AE0; i < 0x120000; ++i) {
                MEM_B(0, static_cast<int64_t>(static_cast<int32_t>(0x80000000u | i))) = d[i];
            }
            log_boot("PRELOADED_DECOMPRESSED_RDRAM_DATA");
        }
    };
    recomp::register_game(entry);

    if (!rom_bytes.empty()) {
        std::ofstream rom_out(spidey_path("config/spidey_usa.z64"), std::ios::binary);
        rom_out.write(reinterpret_cast<const char*>(rom_bytes.data()), rom_bytes.size());
        rom_out.close();
        recomp::load_stored_rom(u8"spidey_usa"); recomp::set_rom_contents(std::move(rom_bytes));
    }

    recomp::Configuration cfg{};
    cfg.argc = argc; cfg.argv = argv; cfg.project_version = recomp::Version{ 1, 0, 0 };
    cfg.window_handle = g_win_handle;
    cfg.rsp_callbacks.get_rsp_microcode = &get_spidey_rsp_ucode;
    cfg.renderer_callbacks.create_render_context = &create_rt64_renderer;
    cfg.events_callbacks.vi_callback = []() {
        // Master 60.000Hz VI clock: pump N64 event queues & wake game 30Hz VBlank in exact lockstep!
        ultramodern::enqueue_external_message_src(0x8010E340u, 1, false, ultramodern::EventMessageSource::Vi);
        ultramodern::enqueue_external_message_src(0x8010E380u, 1, false, ultramodern::EventMessageSource::Vi);
        ultramodern::enqueue_external_message_src(0x8010E480u, 1u, false, ultramodern::EventMessageSource::Si);
        ultramodern::enqueue_external_message_src(0x800E4440u, 1, false, ultramodern::EventMessageSource::Vi);
        uint64_t seq = 0;
        {
            std::lock_guard<std::mutex> lk(g_vblank_mtx);
            seq = ++g_vblank_seq;
        }
        if ((seq & 1ull) == 0ull) {
            // Every 2nd 60Hz VI = exact 30.000Hz game logic wakeup via cooperative OSMesgQueue!
            ultramodern::enqueue_external_message_src(0x807F1000u, 1u, false, ultramodern::EventMessageSource::Vi);
        }
        g_vblank_cv.notify_all();
    };
    cfg.audio_callbacks.queue_samples = [](int16_t* samples, size_t count) {
        spidey_audio_queue_n64_samples(samples, count);
    };
    cfg.audio_callbacks.get_frames_remaining = []() -> size_t {
        return spidey_audio_get_frames_remaining();
    };
    cfg.audio_callbacks.set_frequency = [](uint32_t freq) {
        spidey_audio_set_frequency(freq);
    };
    cfg.input_callbacks.poll_input = &poll_sdl_input;
    cfg.input_callbacks.get_input = &get_n64_input;
    cfg.input_callbacks.set_rumble = &spidey_input_set_rumble;
    cfg.input_callbacks.get_connected_device_info = [](int controller_num) -> ultramodern::input::connected_device_info_t {
        if (controller_num == 0) {
            return { ultramodern::input::Device::Controller, ultramodern::input::Pak::RumblePak };
        }
        return { ultramodern::input::Device::None, ultramodern::input::Pak::None };
    };
    cfg.gfx_callbacks.create_gfx = []() -> ultramodern::gfx_callbacks_t::gfx_data_t { log_boot("CREATE_GFX_RETURNED"); return nullptr; };
    cfg.gfx_callbacks.create_window = [](ultramodern::gfx_callbacks_t::gfx_data_t) -> ultramodern::renderer::WindowHandle {
        g_window_thread_id = std::this_thread::get_id();
        g_sdl_window = SDL_CreateWindow("Spider-Man (2000) - N64 HD Recompilation", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_VULKAN);
        SDL_SetCursor(SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW));
        SDL_SysWMinfo wmInfo{}; SDL_VERSION(&wmInfo.version); SDL_GetWindowWMInfo(g_sdl_window, &wmInfo);
        g_win_handle.window = wmInfo.info.win.window;
        return g_win_handle;
    };
    cfg.gfx_callbacks.update_gfx = [](ultramodern::gfx_callbacks_t::gfx_data_t) {
        poll_sdl_input();
        static bool started = false;
        if (!started) {
            started = true;
            log_boot("UPDATE_GFX -> SPAWNING_GAME_THREAD");
            std::thread([]() { recomp::start_game(u8"spidey_usa", ""); }).detach();
        }
    };

    recomp::start(cfg);
    while (g_running.load()) { SDL_Delay(50); }
    ultramodern::enqueue_external_message_src(0x807F1000u, 1u, false, ultramodern::EventMessageSource::Vi);
    g_vblank_cv.notify_all();

    spidey_audio_shutdown();
    spidey_input_shutdown();
    SDL_DestroyWindow(g_sdl_window); SDL_Quit();
    timeEndPeriod(1);
    spidey_buglog_shutdown("Normal game exit");
    return 0;
}
