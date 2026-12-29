#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <cstdlib>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <SDL.h>
#include <nfd.h>
#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#include <json/json.hpp>
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>
#undef STB_IMAGE_IMPLEMENTATION

#include "spidey_input.h"
#include "spidey_game_ui_assets.h"
#include "spidey_bug_logger.h"
#include "spidey_paths.h"
#include "spidey_version.h"
#include "spidey_updater.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

// All launcher paths are resolved relative to SpideyLauncher.exe so the same
// binary works from a development build tree and from an installed copy.
static std::string spidey_dev_dep(const char* rel) {
    std::error_code ec;
    fs::path p = fs::weakly_canonical(fs::path(spidey_root_dir()) / ".." / rel, ec);
    return ec ? (spidey_root_dir() + "/../" + rel) : spidey_normalize_slashes(p.string());
}

// Development defaults are only pre-filled when the folder/file actually exists
// (e.g. in a dev build tree). In an installed copy these stay empty and the
// user picks their build folder / tool paths in Build Studio.
static std::string spidey_existing_or_empty(const std::string& path) {
    std::error_code ec;
    return fs::exists(path, ec) ? spidey_normalize_slashes(path) : std::string();
}

static bool spidey_is_cmake_build_dir(const std::string& dir) {
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec)) return false;
    return fs::exists(fs::path(dir) / "CMakeCache.txt", ec);
}

// True only when the launcher is running from the full source checkout (or a
// CMake build tree of it). Installed/portable copies ship the prebuilt game
// executable and therefore expose only ROM Setup, never the developer build UI.
static bool spidey_has_dev_source_tree() {
    std::error_code ec;
    fs::path root(spidey_root_dir());
    return fs::exists(root / "CMakeLists.txt", ec) &&
           fs::exists(root / "src" / "launcher.cpp", ec);
}
static const bool kDevBuild = spidey_has_dev_source_tree();

static const std::string kProjectRoot  = spidey_root_dir();
static const std::string kSettingsPath = spidey_path("spidey_settings.json");
static const std::string kLauncherCfg  = spidey_path("spidey_launcher.cfg");
static const std::string kPacksDir     = spidey_path("textures/packs");
static const std::string kGameExe      = spidey_find_game_exe();
static const std::string kGameRomDst   = spidey_find_rom_path();
static const std::string kDefaultBgImg = spidey_path("assets/launcher_bg.jpg");
static const std::string kGameUiDir    = spidey_path("assets/game_ui");

struct GameSettings {
    bool  fullscreen           = false;
    int   aspect_mode          = 1;     // 0=4:3, 1=16:9 Expand
    float draw_distance_mult   = 1.0f;  // 1.0..2.5x Draw Distance & Fog
    int   res_scale            = 0;     // 0=Auto, 1..16 = 1x..16x (up to 8K SSAA + AMD FSR 1.0)
    int   msaa_mode            = 1;     // 0=Off, 1=2x, 2=4x, 3=8x
    bool  triple_buffering     = true;
    bool  remove_black_borders = true;

    int   frame_gen_mode       = 5;     // 0=30, 1=60, 2=120, 3=180, 4=240, 5=Auto Refresh
    int   screen_upscaler      = 4;     // 0=AMD FSR 1.0, 1=Lanczos-2+CAS, 2=Linear+CAS, 3=Crisp, 4=AMD FSR 4.1.2 ML
    bool  ai_4x_textures       = true;
    float sharpness            = 0.60f;

    bool  ray_tracing          = true;
    float rt_strength          = 0.55f;
    bool  dynamic_lighting     = true;
    float dyn_light_strength   = 0.65f;
    int   lighting_mood        = 0;
    bool  time_of_day_enabled  = false;
    int   time_of_day_mode     = 0;

    bool  aces_tonemap         = true;
    bool  bloom_enabled        = true;
    float bloom_strength       = 0.18f;
    bool  color_enhance        = true;
    float saturation           = 1.22f;
    float contrast             = 1.05f;
    float brightness           = 0.01f;
    bool  overscan_mask        = true;
    float top_overscan_crop    = 0.014f;

    float master_volume        = 1.0f;
    bool  audio_muted          = false;

    bool  black_venom             = false;
    bool  subtitles_enabled       = true;
    bool  noir_filter             = false;
    bool  spiderverse_filter      = false;
    bool  spiderverse_choppy_anim = false;

    SpideyControllerConfig controller;

    GameSettings() {
        spidey_input_reset_defaults(controller);
    }
};

struct BuildConfig {
    std::string rom_path             = kGameRomDst;
    std::string symbols_path         = spidey_path("spidey_syms_mapped.txt");
    std::string n64recomp_exe        = spidey_existing_or_empty(spidey_dev_dep("N64Recomp-src/build/Release/N64Recomp.exe"));
    std::string recompiled_funcs_dir = spidey_existing_or_empty(spidey_dev_dep("N64Recomp-src/RecompiledFuncs"));
    std::string build_dir; // No default: the user picks their CMake build folder in Build Studio.
    std::string bg_image_path        = kDefaultBgImg;
    float       bg_dim               = 0.34f;
    bool        auto_check_updates   = true;
};

enum NavTab : int {
    TAB_HOME = 0,
    TAB_GRAPHICS = 1,
    TAB_CONTROLLER = 2,
    TAB_MODS = 3,
    TAB_ROM = 4,
    TAB_HOTKEYS = 5
};

static GameSettings g_gs;
static BuildConfig  g_bcfg;
static int          g_active_tab = TAB_HOME;
static std::mutex   g_log_mtx;
static std::vector<std::string> g_logs;
static std::atomic<bool>  g_busy{ false };
static std::atomic<float> g_progress{ 0.0f };
static std::string  g_status = "Ready to Play";
static std::string  g_toast_msg;
static float        g_toast_timer = 0.0f;
static bool         g_update_banner_dismissed = false;
static bool         g_update_manual_check     = false;
static bool         g_show_release_notes      = false;
static bool         g_test_update_dryrun      = false;
static bool         g_test_update_autodl      = false;
static HANDLE       g_game_proc = nullptr;

// Bonus JAKKS Spider-Man Plug & Play (standalone MAME process) state
static SDL_Window*           g_main_win = nullptr;
static bool                  g_mame_exe_exists = false;
static bool                  g_jak_spdm_exists = false;
static bool                  g_jak_spd3_exists = false;
static bool                  g_mame_unlocked   = false;
static std::string           g_minigame_dir;
static std::string           g_minigame_user_dir;
static std::string           g_mame_exe_path;
static std::atomic<bool>     g_mame_running{ false };
static std::atomic<bool>     g_mame_just_exited{ false };
static std::atomic<uint32_t> g_mame_exit_code{ 0 };
static std::atomic<bool>     g_mame_extracting{ false };
static std::atomic<bool>     g_mame_extract_done{ false };
static std::atomic<bool>     g_mame_extract_ok{ false };
static std::string           g_mame_pending_rom;
static std::string           g_mame_pending_title;
static std::string           g_mame_active_title;
static std::thread           g_mame_wait_thread;
static std::thread           g_mame_extract_thread;

// Cached environment inspection
static bool         g_exe_exists = false;
static bool         g_rom_valid  = false;
static std::string  g_rom_title  = "Not Verified";
static std::string  g_rom_format = "";
static size_t       g_pack_count = 0;

// Authentic In-Game Spider-Man (2000) Fonts & Sprite Assets
static ImFont* g_font_body  = nullptr;
static ImFont* g_font_h2    = nullptr;
static ImFont* g_font_title = nullptr;
static ImFont* g_font_mono  = nullptr;
static SpideyBitmapFontData g_spidey_ui_font_data;
static SpideyBitmapFontData g_spidey_evil_font_data;
static SpideyGameAssets     g_assets;

// Background Artwork Texture (Venom)
static SDL_Texture* g_bg_tex = nullptr;
static int          g_bg_w   = 0;
static int          g_bg_h   = 0;
static SDL_Renderer* g_ren_ptr = nullptr;

static bool load_background_texture(SDL_Renderer* ren, const std::string& path) {
    if (!ren) return false;
    if (g_bg_tex) { SDL_DestroyTexture(g_bg_tex); g_bg_tex = nullptr; g_bg_w = 0; g_bg_h = 0; }
    int w = 0, h = 0, comp = 0;
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0) return false;
    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_UpdateTexture(tex, nullptr, pixels, w * 4);
        g_bg_tex = tex;
        g_bg_w = w;
        g_bg_h = h;
    }
    stbi_image_free(pixels);
    return g_bg_tex != nullptr;
}

static void show_toast(const std::string& msg, float duration = 2.6f) {
    g_toast_msg = msg;
    g_toast_timer = duration;
}

static void add_log(const std::string& line) {
    {
        std::lock_guard<std::mutex> lk(g_log_mtx);
        g_logs.push_back(line);
        if (g_logs.size() > 800) g_logs.erase(g_logs.begin());
    }
    int lvl = SPIDEY_LOG_INFO;
    if (line.find("[ERROR]") != std::string::npos || line.find("FAILED") != std::string::npos) lvl = SPIDEY_LOG_ERROR;
    else if (line.find("[WARN]") != std::string::npos) lvl = SPIDEY_LOG_WARN;
    spidey_buglog_write(lvl, "LAUNCHER", "%s", line.c_str());
}

static bool load_game_settings();

static bool is_game_running() {
    if (!g_game_proc) return false;
    DWORD code = 0;
    if (GetExitCodeProcess(g_game_proc, &code) && code == STILL_ACTIVE) return true;
    CloseHandle(g_game_proc);
    g_game_proc = nullptr;
    // Reload spidey_settings.json so any changes made inside the in-game [F2] menu
    // are immediately reflected in the Launcher and never overwritten on next Play.
    load_game_settings();
    spidey_buglog_log_process_exit("SpideyHDRecomp.exe", static_cast<uint32_t>(code));
    if (code != 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "[ERROR] SpideyHDRecomp.exe exited abnormally (0x%08lX) -> %s",
            (unsigned long)code, spidey_buglog_explain_code(code).c_str());
        {
            std::lock_guard<std::mutex> lk(g_log_mtx);
            g_logs.push_back(msg);
        }
        show_toast("Game crashed! Full report saved to spidey_bug_report.log", 6.0f);
    } else {
        add_log("[OK] SpideyHDRecomp.exe exited cleanly (code 0).");
    }
    return false;
}

static bool safe_exists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

static bool safe_is_dir(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

static void open_external_url(const std::string& url);

static fs::path resolve_minigame_dir() {
    fs::path exe_rel = fs::path(spidey_exe_dir()) / "extras" / "minigame";
#ifdef _WIN32
    if (safe_exists(exe_rel / "mame.exe")) {
        return exe_rel;
    }
    if (spidey_root_dir() != spidey_exe_dir()) {
        fs::path root_rel = fs::path(spidey_root_dir()) / "extras" / "minigame";
        if (safe_exists(root_rel / "mame.exe") || safe_exists(root_rel / "roms" / "jak_spdm.zip") || safe_is_dir(root_rel)) {
            return root_rel;
        }
    }
#else
    if (safe_exists(exe_rel / "mame") || safe_exists(exe_rel / "roms" / "jak_spdm.zip") || safe_exists(exe_rel / "roms" / "jak_spd3.zip")) {
        return exe_rel;
    }
    if (spidey_root_dir() != spidey_exe_dir()) {
        fs::path root_rel = fs::path(spidey_root_dir()) / "extras" / "minigame";
        if (safe_exists(root_rel / "mame") || safe_exists(root_rel / "roms" / "jak_spdm.zip") || safe_exists(root_rel / "roms" / "jak_spd3.zip") || safe_is_dir(root_rel)) {
            return root_rel;
        }
    }
#endif
    return exe_rel;
}

#ifndef _WIN32
static fs::path resolve_linux_minigame_user_dir() {
    const char* home = std::getenv("HOME");
    if (home && home[0]) {
        return fs::path(home) / ".local" / "share" / "VenomProject" / "minigame";
    }
    return fs::path(spidey_root_dir()) / "extras" / "minigame";
}

static bool is_linux_executable_file(const fs::path& p) {
    return safe_exists(p) && !safe_is_dir(p) && (access(p.c_str(), X_OK) == 0);
}

static std::string find_linux_mame_executable(const fs::path& local_mg_dir, const fs::path& user_mg_dir) {
    // 1. Local bundled binary relative to executable / AppDir
    fs::path bundled = local_mg_dir / "mame";
    if (is_linux_executable_file(bundled)) {
        return bundled.string();
    }
    // 2. User-installed portable binary in ~/.local/share/VenomProject/minigame/mame
    fs::path user_bin = user_mg_dir / "mame";
    if (is_linux_executable_file(user_bin)) {
        return user_bin.string();
    }
    // 3. System $PATH lookup via access(..., X_OK)
    if (const char* path_env = std::getenv("PATH")) {
        std::string path_str(path_env);
        size_t pos = 0;
        while (pos <= path_str.size()) {
            size_t next = path_str.find(':', pos);
            std::string dir = (next == std::string::npos) ? path_str.substr(pos) : path_str.substr(pos, next - pos);
            if (!dir.empty()) {
                fs::path cand = fs::path(dir) / "mame";
                if (is_linux_executable_file(cand)) {
                    return cand.string();
                }
            }
            if (next == std::string::npos) break;
            pos = next + 1;
        }
    }
    // 4. Explicit fallback to standard Debian/Ubuntu/Fedora/Arch MAME locations
    const char* std_paths[] = { "/usr/bin/mame", "/usr/games/mame", "/usr/local/bin/mame" };
    for (const char* sp : std_paths) {
        fs::path cand(sp);
        if (is_linux_executable_file(cand)) {
            return cand.string();
        }
    }
    return {};
}
#endif

static void refresh_minigame_status() {
    fs::path local_dir = resolve_minigame_dir();
    g_minigame_dir = spidey_normalize_slashes(local_dir.string());
#ifdef _WIN32
    g_minigame_user_dir = g_minigame_dir;
    fs::path mame_exe   = local_dir / "mame.exe";
    g_mame_exe_exists   = safe_exists(mame_exe);
    g_mame_exe_path     = g_mame_exe_exists ? spidey_normalize_slashes(mame_exe.string()) : std::string();
    g_jak_spdm_exists   = safe_exists(local_dir / "roms" / "jak_spdm.zip");
    g_jak_spd3_exists   = safe_exists(local_dir / "roms" / "jak_spd3.zip");
    g_mame_unlocked     = g_mame_exe_exists && g_jak_spdm_exists;
#else
    fs::path user_dir   = resolve_linux_minigame_user_dir();
    g_minigame_user_dir = spidey_normalize_slashes(user_dir.string());
    g_mame_exe_path     = find_linux_mame_executable(local_dir, user_dir);
    g_mame_exe_exists   = !g_mame_exe_path.empty();
    g_jak_spdm_exists   = safe_exists(local_dir / "roms" / "jak_spdm.zip") || safe_exists(user_dir / "roms" / "jak_spdm.zip");
    g_jak_spd3_exists   = safe_exists(local_dir / "roms" / "jak_spd3.zip") || safe_exists(user_dir / "roms" / "jak_spd3.zip");
    g_mame_unlocked     = g_mame_exe_exists && (g_jak_spdm_exists || g_jak_spd3_exists);
#endif
}

#ifdef _WIN32
static bool is_7z_sfx_exe(const fs::path& exe_path) {
    std::ifstream in(exe_path, std::ios::binary);
    if (!in.is_open()) return false;
    // Official MAME Windows releases are 7-Zip SFX archives whose 6-byte 7z magic
    // appears right after the ~100-350 KB SFX stub.
    std::vector<uint8_t> buf(512 * 1024);
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    const size_t n = static_cast<size_t>(in.gcount());
    if (n < 6) return false;
    static const uint8_t k7zSig[6] = { 0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C };
    for (size_t i = 0; i + 6 <= n; ++i) {
        if (std::memcmp(buf.data() + i, k7zSig, 6) == 0) {
            return true;
        }
    }
    return false;
}

static void extract_mame_sfx_async(const fs::path& sfx_path, const fs::path& mg_dir, bool delete_sfx_after,
                                   const char* auto_launch_rom = nullptr, const char* auto_launch_title = nullptr) {
    if (g_mame_extracting.load()) {
        show_toast("Already extracting MAME - please wait...", 2.5f);
        return;
    }
    if (g_mame_extract_thread.joinable()) {
        g_mame_extract_thread.join();
    }

    g_mame_pending_rom   = auto_launch_rom ? auto_launch_rom : "";
    g_mame_pending_title = auto_launch_title ? auto_launch_title : "";
    g_mame_extract_ok.store(false);
    g_mame_extract_done.store(false);
    g_mame_extracting.store(true);

    show_toast("Detected MAME 7-Zip installer - extracting to extras/minigame/...", 5.0f);
    add_log(std::string("[MINIGAME] Extracting MAME 7-Zip SFX: ") + spidey_normalize_slashes(sfx_path.string()));

    fs::path sfx_copy = sfx_path;
    fs::path dst_dir  = mg_dir;
    g_mame_extract_thread = std::thread([sfx_copy, dst_dir, delete_sfx_after]() mutable {
        std::error_code ec;
        fs::create_directories(dst_dir / "roms", ec);
        fs::create_directories(dst_dir / "cfg", ec);
        fs::create_directories(dst_dir / "nvram", ec);

        // Make sure the SFX never executes from the destination mame.exe path itself
        // (which causes 7-Zip "Can not delete output file: being used by another process").
        fs::path run_sfx = sfx_copy;
        bool should_delete = delete_sfx_after;
        fs::path target_mame = dst_dir / "mame.exe";
        if (fs::exists(target_mame, ec) && fs::equivalent(sfx_copy, target_mame, ec)) {
            ec.clear();
            fs::path tmp_sfx = dst_dir / "_mame_sfx_installer.exe";
            fs::remove(tmp_sfx, ec);
            ec.clear();
            fs::rename(target_mame, tmp_sfx, ec);
            if (ec) {
                add_log(std::string("[ERROR] Failed to stage MAME SFX for extraction: ") + ec.message());
                g_mame_extract_ok.store(false);
                g_mame_extracting.store(false);
                g_mame_extract_done.store(true);
                return;
            }
            run_sfx = tmp_sfx;
            should_delete = true;
        }

        std::string sfx_native = run_sfx.make_preferred().string();
        std::string dir_native = dst_dir.make_preferred().string();
        // 7-Zip SFX silent extraction directly into extras/minigame/ (overwrite all)
        std::string cmd = "\"" + sfx_native + "\" -o\"" + dir_native + "\" -y";
        std::vector<char> cmd_buf(cmd.begin(), cmd.end());
        cmd_buf.push_back('\0');

        STARTUPINFOA si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        bool ok = false;
        if (CreateProcessA(sfx_native.c_str(), cmd_buf.data(), nullptr, nullptr, FALSE, 0, nullptr, dir_native.c_str(), &si, &pi)) {
            CloseHandle(pi.hThread);
            WaitForSingleObject(pi.hProcess, INFINITE);
            DWORD code = 1;
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hProcess);
            ok = (code == 0) && fs::exists(target_mame, ec) && !is_7z_sfx_exe(target_mame);
            char mb[160];
            snprintf(mb, sizeof(mb), "[MINIGAME] MAME SFX extraction finished (code=%lu, ok=%d).", (unsigned long)code, ok ? 1 : 0);
            add_log(mb);
        } else {
            DWORD err = GetLastError();
            char eb[192];
            snprintf(eb, sizeof(eb), "[ERROR] Failed to start MAME SFX extractor (Win32 error=%lu).", (unsigned long)err);
            add_log(eb);
        }

        if (should_delete) {
            ec.clear();
            fs::remove(run_sfx, ec);
        }

        g_mame_extract_ok.store(ok);
        g_mame_extracting.store(false);
        g_mame_extract_done.store(true);
    });
}
#endif

static void launch_jakks_minigame(const char* rom_short_name, const char* display_title) {
    if (g_mame_extracting.load()) {
        show_toast("MAME is currently extracting - please wait a moment...", 3.0f);
        return;
    }
    if (g_mame_running.load()) {
        show_toast("JAKKS Plug & Play is already running!", 2.5f);
        return;
    }
    refresh_minigame_status();
    if (!g_mame_exe_exists) {
#ifdef _WIN32
        show_toast("Place mame.exe and jak_spdm.zip in extras/minigame/ to unlock.", 4.0f);
#else
        show_toast("Install 'mame' (e.g., sudo apt install mame) and place jak_spdm.zip in ~/.local/share/VenomProject/minigame/roms/ to unlock.", 4.5f);
#endif
        return;
    }

#ifdef _WIN32
    fs::path mg_dir(g_minigame_dir);
    fs::path mame_exe = mg_dir / "mame.exe";
    fs::path rom_zip  = mg_dir / "roms" / (std::string(rom_short_name) + ".zip");
    if (!safe_exists(rom_zip)) {
        show_toast("Missing minigame ROM in extras/minigame/roms/", 3.5f);
        return;
    }

    // If the user dropped/copied an official MAME 7-Zip SFX archive as mame.exe,
    // safely stage-rename and extract it first (avoiding self-overwrite lock) and auto-launch!
    if (is_7z_sfx_exe(mame_exe)) {
        extract_mame_sfx_async(mame_exe, mg_dir, true, rom_short_name, display_title);
        return;
    }

    std::error_code ec;
    fs::create_directories(mg_dir / "cfg", ec);
    fs::create_directories(mg_dir / "nvram", ec);

    std::string exe_native = mame_exe.make_preferred().string();
    std::string dir_native = mg_dir.make_preferred().string();
    std::string cmd_line = "\"" + exe_native + "\" " + std::string(rom_short_name)
        + " -rompath \".\\roms\" -cfg_directory \".\\cfg\" -nvram_directory \".\\nvram\""
        + " -skip_gameinfo -nowindow -joy -nofilter";
    std::vector<char> cmd_buf(cmd_line.begin(), cmd_line.end());
    cmd_buf.push_back('\0');

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessA(
            exe_native.c_str(),
            cmd_buf.data(),
            nullptr,
            nullptr,
            FALSE,
            0,
            nullptr,
            dir_native.c_str(),
            &si,
            &pi)) {
        DWORD err = GetLastError();
        char eb[256];
        snprintf(eb, sizeof(eb), "[ERROR] Failed to launch MAME (%s, Win32 error=%lu).", rom_short_name, (unsigned long)err);
        add_log(eb);
        show_toast("Failed to launch JAKKS Plug & Play (mame.exe error)", 4.0f);
        return;
    }

    CloseHandle(pi.hThread);
    g_mame_active_title = display_title ? display_title : "JAKKS Spider-Man Plug & Play";
    g_mame_running.store(true);
    g_mame_just_exited.store(false);
    add_log(std::string("[MINIGAME] Launched ") + g_mame_active_title + " (" + rom_short_name + ")");

    // Minimize and hide the launcher window while MAME runs; controller polling pauses automatically.
    if (g_main_win) {
        SDL_MinimizeWindow(g_main_win);
        SDL_HideWindow(g_main_win);
    }

    if (g_mame_wait_thread.joinable()) {
        g_mame_wait_thread.join();
    }
    HANDLE hProc = pi.hProcess;
    g_mame_wait_thread = std::thread([hProc]() {
        WaitForSingleObject(hProc, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(hProc, &code);
        CloseHandle(hProc);
        g_mame_exit_code.store(static_cast<uint32_t>(code));
        g_mame_running.store(false);
        g_mame_just_exited.store(true);
    });
#else
    fs::path local_dir(g_minigame_dir);
    fs::path user_dir(g_minigame_user_dir);
    fs::path local_roms = local_dir / "roms";
    fs::path user_roms  = user_dir / "roms";
    fs::path user_cfg   = user_dir / "cfg";
    fs::path user_nvram = user_dir / "nvram";

    std::string rom_file = std::string(rom_short_name) + ".zip";
    if (!safe_exists(local_roms / rom_file) && !safe_exists(user_roms / rom_file)) {
        show_toast("Missing minigame ROM in ~/.local/share/VenomProject/minigame/roms/", 4.0f);
        return;
    }

    // Ensure writable user storage exists (AppImages mount as read-only filesystems).
    std::error_code ec;
    fs::create_directories(user_roms, ec);
    fs::create_directories(user_cfg, ec);
    fs::create_directories(user_nvram, ec);

    // MAME expects ';' as the multi-directory rompath separator on all platforms.
    std::string combined_rompath = (local_roms != user_roms)
        ? (local_roms.string() + ";" + user_roms.string())
        : user_roms.string();

    std::string mame_bin = g_mame_exe_path;
    std::string rom_arg(rom_short_name);
    std::string cfg_arg   = user_cfg.string();
    std::string nvram_arg = user_nvram.string();
    std::string work_dir  = user_dir.string();

    pid_t pid = fork();
    if (pid < 0) {
        add_log(std::string("[ERROR] fork() failed launching MAME: ") + std::strerror(errno));
        show_toast("Failed to launch JAKKS Plug & Play (fork error)", 4.0f);
        return;
    }
    if (pid == 0) {
        if (chdir(work_dir.c_str()) != 0) {
            // Non-fatal: MAME receives absolute paths for rompath/cfg/nvram.
        }
        const char* argv[] = {
            mame_bin.c_str(),
            rom_arg.c_str(),
            "-rompath",        combined_rompath.c_str(),
            "-cfg_directory",  cfg_arg.c_str(),
            "-nvram_directory", nvram_arg.c_str(),
            "-skip_gameinfo",
            "-nowindow",
            "-joy",
            "-nofilter",
            nullptr
        };
        execvp(mame_bin.c_str(), const_cast<char* const*>(argv));
        _exit(127);
    }

    g_mame_active_title = display_title ? display_title : "JAKKS Spider-Man Plug & Play";
    g_mame_running.store(true);
    g_mame_just_exited.store(false);
    add_log(std::string("[MINIGAME] Launched ") + g_mame_active_title + " (" + rom_short_name + ") via " + mame_bin);

    // Minimize and hide the launcher window while MAME runs; controller polling pauses automatically.
    if (g_main_win) {
        SDL_MinimizeWindow(g_main_win);
        SDL_HideWindow(g_main_win);
    }

    if (g_mame_wait_thread.joinable()) {
        g_mame_wait_thread.join();
    }
    g_mame_wait_thread = std::thread([pid]() {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0) {
            if (errno != EINTR) break;
        }
        uint32_t code = WIFEXITED(status) ? static_cast<uint32_t>(WEXITSTATUS(status)) : 1u;
        g_mame_exit_code.store(code);
        g_mame_running.store(false);
        g_mame_just_exited.store(true);
    });
#endif
}

static void browse_for_mame_exe() {
    nfdu8char_t* outPath = nullptr;
#ifdef _WIN32
    nfdu8filteritem_t filters[1] = { { "MAME Executable (mame.exe)", "exe" } };
    if (NFD_OpenDialogU8(&outPath, filters, 1, nullptr) != NFD_OKAY || !outPath) {
        return;
    }
#else
    if (NFD_OpenDialogU8(&outPath, nullptr, 0, nullptr) != NFD_OKAY || !outPath) {
        return;
    }
#endif
    fs::path src(outPath);
    NFD_FreePathU8(outPath);

    std::error_code ec;
#ifdef _WIN32
    fs::path mg_dir = resolve_minigame_dir();
    fs::create_directories(mg_dir / "roms", ec);
    fs::create_directories(mg_dir / "cfg", ec);
    fs::create_directories(mg_dir / "nvram", ec);

    // Official MAME Windows downloads (e.g. mame028x_64bit.exe) are 7-Zip self-extractors.
    // Extract directly from the installer path into extras/minigame/ so it never tries to
    // overwrite itself while running!
    if (is_7z_sfx_exe(src)) {
        extract_mame_sfx_async(src, mg_dir, false);
        return;
    }

    fs::path dst = mg_dir / "mame.exe";
#else
    // Write to writable user storage (~/.local/share/VenomProject/minigame/mame) so AppImages stay read-only.
    fs::path mg_dir = resolve_linux_minigame_user_dir();
    fs::create_directories(mg_dir / "roms", ec);
    fs::create_directories(mg_dir / "cfg", ec);
    fs::create_directories(mg_dir / "nvram", ec);
    fs::path dst = mg_dir / "mame";
#endif
    bool already_same = false;
    if (fs::exists(dst, ec)) {
        already_same = fs::equivalent(src, dst, ec);
        ec.clear();
    }
    if (!already_same) {
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            add_log(std::string("[ERROR] Failed to copy MAME binary: ") + ec.message());
            show_toast("Failed to copy MAME executable!", 4.0f);
            return;
        }
    }
#ifndef _WIN32
    chmod(dst.c_str(), 0755);
#endif

    refresh_minigame_status();
    add_log(std::string("[MINIGAME] Installed MAME binary -> ") + spidey_normalize_slashes(dst.string()));
    if (g_mame_unlocked) {
        show_toast("Installed MAME - JAKKS Plug & Play unlocked!", 3.5f);
    } else {
        show_toast("Installed MAME (now browse for jak_spdm.zip to unlock)", 4.0f);
    }
}

static void browse_for_jakks_rom_zip() {
    nfdu8char_t* outPath = nullptr;
    nfdu8filteritem_t filters[1] = { { "MAME ROM Archive (.zip)", "zip" } };
    if (NFD_OpenDialogU8(&outPath, filters, 1, nullptr) != NFD_OKAY || !outPath) {
        return;
    }
    fs::path src(outPath);
    NFD_FreePathU8(outPath);

    std::error_code ec;
#ifdef _WIN32
    fs::path mg_dir = resolve_minigame_dir();
#else
    fs::path mg_dir = resolve_linux_minigame_user_dir();
#endif
    fs::path roms_dir = mg_dir / "roms";
    fs::create_directories(roms_dir, ec);
    fs::create_directories(mg_dir / "cfg", ec);
    fs::create_directories(mg_dir / "nvram", ec);

    std::string fname = src.filename().string();
    std::string fname_lower = fname;
    std::transform(fname_lower.begin(), fname_lower.end(), fname_lower.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    // Route Spider-Man 3 (2007) zips to jak_spd3.zip and 2004 Spider-Man zips to jak_spdm.zip.
    const bool is_sp3 = (fname_lower.find("spd3") != std::string::npos ||
                         fname_lower.find("spider-man 3") != std::string::npos ||
                         fname_lower.find("spiderman 3") != std::string::npos ||
                         fname_lower.find("spiderman3") != std::string::npos);
    const char* dst_name = is_sp3 ? "jak_spd3.zip" : "jak_spdm.zip";
    fs::path dst = roms_dir / dst_name;

    bool already_same = false;
    if (fs::exists(dst, ec)) {
        already_same = fs::equivalent(src, dst, ec);
        ec.clear();
    }
    if (!already_same) {
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            add_log(std::string("[ERROR] Failed to copy ROM zip: ") + ec.message());
            show_toast("Failed to copy .zip into minigame roms folder!", 4.0f);
            return;
        }
    }

    refresh_minigame_status();
    add_log(std::string("[MINIGAME] Installed ") + dst_name + " -> " + spidey_normalize_slashes(dst.string()));
    if (g_mame_unlocked) {
        show_toast(std::string("Installed ") + dst_name + " - JAKKS Plug & Play unlocked!", 3.5f);
    } else {
#ifdef _WIN32
        show_toast(std::string("Installed ") + dst_name + " (place mame.exe in extras/minigame/ to unlock)", 4.0f);
#else
        show_toast(std::string("Installed ") + dst_name + " (install 'mame', e.g., sudo apt install mame, to unlock)", 4.5f);
#endif
    }
}

static void draw_jakks_minigame_button(const char* popup_id, float min_btn_w, float btn_h, bool show_inline_note) {
    const bool extracting = g_mame_extracting.load();
    const bool both_roms  = g_mame_unlocked && g_jak_spdm_exists && g_jak_spd3_exists;
    const bool disabled   = extracting || !g_mame_unlocked || g_mame_running.load() || g_busy.load();

    ImGui::BeginDisabled(disabled);
    if (!disabled) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.14f, 0.24f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.20f, 0.30f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.95f, 0.26f, 0.34f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.00f, 0.80f, 0.32f, 0.90f));
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.17f, 0.24f, 0.72f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.14f, 0.17f, 0.24f, 0.72f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.14f, 0.17f, 0.24f, 0.72f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.32f, 0.38f, 0.50f, 0.50f));
    }

    const char* btn_label = extracting ? "Extracting MAME..." : (both_roms ? "Bonus: JAKKS Plug & Play  v" : "Bonus: JAKKS Plug & Play");
    const float btn_w = std::max(min_btn_w, ImGui::CalcTextSize(btn_label).x + 28.0f);
    if (ImGui::Button(btn_label, ImVec2(btn_w, btn_h))) {
        if (both_roms) {
            ImGui::OpenPopup(popup_id);
        } else if (g_jak_spdm_exists) {
            launch_jakks_minigame("jak_spdm", "JAKKS Spider-Man (2004 Plug & Play)");
        } else if (g_jak_spd3_exists) {
            launch_jakks_minigame("jak_spd3", "JAKKS Spider-Man 3 (2007 Plug & Play)");
        }
    }
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();

#ifdef _WIN32
    const char* locked_hint = "Place mame.exe and jak_spdm.zip in extras/minigame/ to unlock.";
#else
    const char* locked_hint = "Install 'mame' (e.g., sudo apt install mame) and place jak_spdm.zip in ~/.local/share/VenomProject/minigame/roms/ to unlock.";
#endif

    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (!g_mame_unlocked) {
            ImGui::SetTooltip("%s", locked_hint);
        } else if (both_roms) {
            ImGui::SetTooltip("Choose between JAKKS Spider-Man (2004) and Spider-Man 3 (2007) Plug & Play via MAME.");
        } else if (g_jak_spdm_exists) {
            ImGui::SetTooltip("Launch JAKKS Spider-Man (2004 Plug & Play) via MAME.\nOptional: add jak_spd3.zip to unlock Spider-Man 3 too.");
        } else {
            ImGui::SetTooltip("Launch JAKKS Spider-Man 3 (2007 Plug & Play) via MAME.");
        }
    }

    if (show_inline_note) {
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::AlignTextToFramePadding();
        if (extracting) {
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.35f, 1.0f),
                "Extracting MAME archive into extras/minigame/...");
        } else if (!g_mame_unlocked) {
            ImGui::TextColored(ImVec4(0.62f, 0.70f, 0.84f, 0.90f), "%s", locked_hint);
        } else if (both_roms) {
            ImGui::TextColored(ImVec4(0.42f, 0.95f, 0.62f, 1.0f),
                "2 Plug & Play titles ready (2004 + Spider-Man 3)");
        } else if (g_jak_spdm_exists) {
            ImGui::TextColored(ImVec4(0.42f, 0.95f, 0.62f, 1.0f),
                "2004 Plug & Play Ready  (MAME)");
        } else {
            ImGui::TextColored(ImVec4(0.42f, 0.95f, 0.62f, 1.0f),
                "Spider-Man 3 Plug & Play Ready  (MAME)");
        }
    }

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.06f, 0.09f, 0.17f, 0.98f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.78f, 0.30f, 0.85f));
    if (ImGui::BeginPopup(popup_id)) {
        ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.36f, 1.0f), "SELECT JAKKS PLUG & PLAY GAME");
        ImGui::Separator();
        ImGui::Spacing();
        if (ImGui::Selectable("Spider-Man (2004 Plug & Play)   [jak_spdm]", false, 0, ImVec2(320.0f, 24.0f))) {
            launch_jakks_minigame("jak_spdm", "JAKKS Spider-Man (2004 Plug & Play)");
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::Selectable("Spider-Man 3 (2007 Plug & Play) [jak_spd3]", false, 0, ImVec2(320.0f, 24.0f))) {
            launch_jakks_minigame("jak_spd3", "JAKKS Spider-Man 3 (2007 Plug & Play)");
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
}

static void refresh_environment_status() {
    g_exe_exists = safe_exists(kGameExe);

    fs::path rom_p = safe_exists(g_bcfg.rom_path) ? fs::path(g_bcfg.rom_path) : fs::path(kGameRomDst);
    g_rom_valid = false;
    g_rom_title = "Missing ROM";
    g_rom_format = "";
    if (safe_exists(rom_p)) {
        std::ifstream in(rom_p, std::ios::binary);
        uint8_t hdr[0x40]{};
        if (in.read(reinterpret_cast<char*>(hdr), sizeof(hdr))) {
            if (hdr[0] == 0x80 && hdr[1] == 0x37) {
                g_rom_format = ".z64 (Big-Endian)";
                g_rom_valid = true;
            } else if (hdr[0] == 0x37 && hdr[1] == 0x80) {
                g_rom_format = ".v64 (Byte-Swapped)";
                for (size_t i = 0; i + 1 < sizeof(hdr); i += 2) std::swap(hdr[i], hdr[i + 1]);
                g_rom_valid = true;
            } else if (hdr[0] == 0x40 && hdr[1] == 0x12) {
                g_rom_format = ".n64 (Little-Endian)";
                for (size_t i = 0; i + 3 < sizeof(hdr); i += 4) {
                    std::swap(hdr[i], hdr[i + 3]);
                    std::swap(hdr[i + 1], hdr[i + 2]);
                }
                g_rom_valid = true;
            }
            if (g_rom_valid) {
                g_rom_title.assign(reinterpret_cast<const char*>(hdr + 0x20), 20);
                while (!g_rom_title.empty() && (g_rom_title.back() == ' ' || g_rom_title.back() == '\0')) g_rom_title.pop_back();
                if (g_rom_title.empty()) g_rom_title = "N64 ROM Verified";
            }
        }
    }

    g_pack_count = 0;
    std::error_code ec;
    if (safe_exists(kPacksDir) && safe_is_dir(kPacksDir)) {
        for (const auto& entry : fs::directory_iterator(kPacksDir, ec)) {
            auto ext = entry.path().extension().string();
            if (entry.is_directory(ec) || ext == ".rtz" || ext == ".zip") g_pack_count++;
        }
    }

    refresh_minigame_status();
}

static void save_build_cfg() {
    std::ofstream out(kLauncherCfg);
    if (!out) return;
    out << "rom_path=" << g_bcfg.rom_path << "\n";
    if (kDevBuild) {
        out << "symbols_path=" << g_bcfg.symbols_path << "\n"
            << "n64recomp_exe=" << g_bcfg.n64recomp_exe << "\n"
            << "recompiled_funcs_dir=" << g_bcfg.recompiled_funcs_dir << "\n"
            << "build_dir=" << g_bcfg.build_dir << "\n";
    }
    out << "bg_image_path=" << g_bcfg.bg_image_path << "\n"
        << "bg_dim=" << g_bcfg.bg_dim << "\n"
        << "auto_check_updates=" << (g_bcfg.auto_check_updates ? 1 : 0) << "\n";
}

static void load_build_cfg() {
    std::ifstream in(kLauncherCfg);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "rom_path") g_bcfg.rom_path = v;
        else if (k == "bg_image_path" && !v.empty()) g_bcfg.bg_image_path = v;
        else if (k == "bg_dim") { try { g_bcfg.bg_dim = std::clamp(std::stof(v), 0.10f, 0.78f); } catch (...) {} }
        else if (k == "auto_check_updates") g_bcfg.auto_check_updates = (v != "0" && v != "false");
        else if (kDevBuild && k == "symbols_path") g_bcfg.symbols_path = v;
        else if (kDevBuild && k == "n64recomp_exe") g_bcfg.n64recomp_exe = v;
        else if (kDevBuild && k == "recompiled_funcs_dir") g_bcfg.recompiled_funcs_dir = v;
        else if (kDevBuild && k == "build_dir") g_bcfg.build_dir = v;
    }
    if (!safe_exists(g_bcfg.bg_image_path) && safe_exists(kDefaultBgImg)) {
        g_bcfg.bg_image_path = kDefaultBgImg;
    }
    if (!safe_exists(g_bcfg.rom_path) && safe_exists(kGameRomDst)) {
        g_bcfg.rom_path = kGameRomDst;
    }
    if (!kDevBuild) {
        // Installed/portable copy: ignore any developer paths left in an old cfg.
        g_bcfg.symbols_path.clear();
        g_bcfg.n64recomp_exe.clear();
        g_bcfg.recompiled_funcs_dir.clear();
        g_bcfg.build_dir.clear();
        return;
    }
    // Drop stale tool/build-folder paths from a previous machine/checkout so
    // the user explicitly picks the build folder that exists on this PC.
    if (!safe_is_dir(g_bcfg.build_dir)) g_bcfg.build_dir.clear();
    if (!g_bcfg.n64recomp_exe.empty() && !safe_exists(g_bcfg.n64recomp_exe)) g_bcfg.n64recomp_exe.clear();
    if (!g_bcfg.recompiled_funcs_dir.empty() && !safe_is_dir(g_bcfg.recompiled_funcs_dir)) g_bcfg.recompiled_funcs_dir.clear();
}

static bool load_game_settings() {
    std::ifstream in(kSettingsPath);
    if (!in.is_open()) {
        spidey_input_set_config(g_gs.controller);
        return false;
    }
    try {
        nlohmann::json j;
        in >> j;
        g_gs.fullscreen           = j.value("fullscreen", g_gs.fullscreen);
        g_gs.aspect_mode          = std::clamp(j.value("aspect_mode", g_gs.aspect_mode), 0, 1);
        g_gs.draw_distance_mult   = std::clamp(j.value("draw_distance_mult", g_gs.draw_distance_mult), 1.0f, 2.5f);
        g_gs.res_scale            = std::clamp(j.value("res_scale", g_gs.res_scale), 0, 16);
        g_gs.msaa_mode            = std::clamp(j.value("msaa_mode", g_gs.msaa_mode), 0, 3);
        g_gs.triple_buffering     = j.value("triple_buffering", g_gs.triple_buffering);
        g_gs.remove_black_borders = j.value("remove_black_borders", g_gs.remove_black_borders);

        g_gs.frame_gen_mode       = std::clamp(j.value("frame_gen_mode", g_gs.frame_gen_mode), 0, 5);
        g_gs.screen_upscaler      = std::clamp(j.value("screen_upscaler", g_gs.screen_upscaler), 0, 4);
        g_gs.ai_4x_textures       = j.value("ai_4x_textures", g_gs.ai_4x_textures);
        g_gs.sharpness            = std::clamp(j.value("sharpness", g_gs.sharpness), 0.0f, 1.0f);

        g_gs.aces_tonemap         = j.value("aces_tonemap", g_gs.aces_tonemap);
        g_gs.bloom_enabled        = j.value("bloom_enabled", g_gs.bloom_enabled);
        g_gs.bloom_strength       = std::clamp(j.value("bloom_strength", g_gs.bloom_strength), 0.0f, 0.60f);
        g_gs.color_enhance        = j.value("color_enhance", g_gs.color_enhance);
        g_gs.saturation           = std::clamp(j.value("saturation", g_gs.saturation), 0.50f, 1.80f);
        g_gs.contrast             = std::clamp(j.value("contrast", g_gs.contrast), 0.75f, 1.40f);
        g_gs.brightness           = std::clamp(j.value("brightness", g_gs.brightness), -0.20f, 0.20f);
        g_gs.overscan_mask        = j.value("overscan_mask", g_gs.overscan_mask);
        g_gs.top_overscan_crop    = std::clamp(j.value("top_overscan_crop", g_gs.top_overscan_crop), 0.0f, 0.030f);
        g_gs.ray_tracing          = j.value("ray_tracing", g_gs.ray_tracing);
        g_gs.rt_strength          = std::clamp(j.value("rt_strength", g_gs.rt_strength), 0.0f, 1.0f);
        g_gs.dynamic_lighting     = j.value("dynamic_lighting", g_gs.dynamic_lighting);
        g_gs.dyn_light_strength   = std::clamp(j.value("dyn_light_strength", g_gs.dyn_light_strength), 0.0f, 1.0f);
        g_gs.lighting_mood        = std::clamp(j.value("lighting_mood", g_gs.lighting_mood), 0, 4);
        g_gs.time_of_day_enabled  = j.value("time_of_day_enabled", g_gs.time_of_day_enabled);
        g_gs.time_of_day_mode     = std::clamp(j.value("time_of_day_mode", g_gs.time_of_day_mode), 0, 4);
        g_gs.master_volume        = std::clamp(j.value("master_volume", g_gs.master_volume), 0.0f, 1.0f);
        g_gs.audio_muted          = j.value("audio_muted", g_gs.audio_muted);
        g_gs.black_venom             = j.value("black_venom", g_gs.black_venom);
        g_gs.subtitles_enabled       = j.value("subtitles_enabled", g_gs.subtitles_enabled);
        g_gs.noir_filter             = j.value("noir_filter", g_gs.noir_filter);
        g_gs.spiderverse_filter      = j.value("spiderverse_filter", g_gs.spiderverse_filter);
        g_gs.spiderverse_choppy_anim = j.value("spiderverse_choppy_anim", g_gs.spiderverse_choppy_anim);

        if (j.contains("controller") && j["controller"].is_object()) {
            const auto& jc = j["controller"];
            g_gs.controller.left_deadzone         = std::clamp(jc.value("left_deadzone", g_gs.controller.left_deadzone), 0.05f, 0.45f);
            g_gs.controller.invert_y              = jc.value("invert_y", g_gs.controller.invert_y);
            g_gs.controller.right_stick_c_buttons = jc.value("right_stick_c_buttons", g_gs.controller.right_stick_c_buttons);
            g_gs.controller.rumble_enabled        = jc.value("rumble_enabled", g_gs.controller.rumble_enabled);
            g_gs.controller.rumble_strength       = std::clamp(jc.value("rumble_strength", g_gs.controller.rumble_strength), 0.0f, 1.0f);
            if (jc.contains("primary") && jc["primary"].is_array() && jc["primary"].size() == SPIDEY_ACT_COUNT) {
                for (int i = 0; i < SPIDEY_ACT_COUNT; ++i) {
                    int v = jc["primary"][i].get<int>();
                    if (v >= PAD_NONE && v < PAD_INPUT_COUNT) g_gs.controller.primary[i] = v;
                }
            }
            if (jc.contains("secondary") && jc["secondary"].is_array() && jc["secondary"].size() == SPIDEY_ACT_COUNT) {
                for (int i = 0; i < SPIDEY_ACT_COUNT; ++i) {
                    int v = jc["secondary"][i].get<int>();
                    if (v >= PAD_NONE && v < PAD_INPUT_COUNT) g_gs.controller.secondary[i] = v;
                }
            }
        }
    } catch (...) {}

    spidey_input_set_config(g_gs.controller);
    return true;
}

static bool save_game_settings(const char* toast = nullptr) {
    g_gs.controller = spidey_input_get_config();
    nlohmann::json j;
    j["fullscreen"]           = g_gs.fullscreen;
    j["aspect_mode"]          = g_gs.aspect_mode;
    j["draw_distance_mult"]   = g_gs.draw_distance_mult;
    j["res_scale"]            = g_gs.res_scale;
    j["msaa_mode"]            = g_gs.msaa_mode;
    j["triple_buffering"]     = g_gs.triple_buffering;
    j["remove_black_borders"] = g_gs.remove_black_borders;

    j["frame_gen_mode"]       = g_gs.frame_gen_mode;
    j["screen_upscaler"]      = g_gs.screen_upscaler;
    j["ai_4x_textures"]       = g_gs.ai_4x_textures;
    j["sharpness"]            = g_gs.sharpness;

    j["aces_tonemap"]         = g_gs.aces_tonemap;
    j["bloom_enabled"]        = g_gs.bloom_enabled;
    j["bloom_strength"]       = g_gs.bloom_strength;
    j["color_enhance"]        = g_gs.color_enhance;
    j["saturation"]           = g_gs.saturation;
    j["contrast"]             = g_gs.contrast;
    j["brightness"]           = g_gs.brightness;
    j["overscan_mask"]        = g_gs.overscan_mask;
    j["top_overscan_crop"]    = g_gs.top_overscan_crop;
    j["ray_tracing"]          = g_gs.ray_tracing;
    j["rt_strength"]          = g_gs.rt_strength;
    j["dynamic_lighting"]     = g_gs.dynamic_lighting;
    j["dyn_light_strength"]   = g_gs.dyn_light_strength;
    j["lighting_mood"]        = g_gs.lighting_mood;
    j["time_of_day_enabled"]  = g_gs.time_of_day_enabled;
    j["time_of_day_mode"]     = g_gs.time_of_day_mode;
    j["master_volume"]        = g_gs.master_volume;
    j["audio_muted"]          = g_gs.audio_muted;
    j["black_venom"]             = g_gs.black_venom;
    j["subtitles_enabled"]       = g_gs.subtitles_enabled;
    j["noir_filter"]             = g_gs.noir_filter;
    j["spiderverse_filter"]      = g_gs.spiderverse_filter;
    j["spiderverse_choppy_anim"] = g_gs.spiderverse_choppy_anim;

    nlohmann::json jc;
    jc["left_deadzone"]         = g_gs.controller.left_deadzone;
    jc["invert_y"]              = g_gs.controller.invert_y;
    jc["right_stick_c_buttons"] = g_gs.controller.right_stick_c_buttons;
    jc["rumble_enabled"]        = g_gs.controller.rumble_enabled;
    jc["rumble_strength"]       = g_gs.controller.rumble_strength;
    nlohmann::json jp = nlohmann::json::array();
    nlohmann::json js = nlohmann::json::array();
    for (int i = 0; i < SPIDEY_ACT_COUNT; ++i) {
        jp.push_back(g_gs.controller.primary[i]);
        js.push_back(g_gs.controller.secondary[i]);
    }
    jc["primary"]   = jp;
    jc["secondary"] = js;
    j["controller"] = jc;

    std::ofstream out(kSettingsPath);
    if (!out.is_open()) {
        spidey_buglog_write(SPIDEY_LOG_ERROR, "LAUNCHER", "Failed to save spidey_settings.json!");
        return false;
    }
    out << j.dump(2) << std::endl;
    spidey_buglog_write(SPIDEY_LOG_INFO, "SETTINGS",
        "Saved via Launcher: Fullscreen=%d Scale=%dx Upscaler=%d MSAA=%d FG=%d RT=%d(%.2f) DynLight=%d(%.2f) Mood=%d 4xAI=%d%s%s",
        (int)g_gs.fullscreen, g_gs.res_scale, g_gs.screen_upscaler, g_gs.msaa_mode, g_gs.frame_gen_mode,
        (int)g_gs.ray_tracing, g_gs.rt_strength, (int)g_gs.dynamic_lighting, g_gs.dyn_light_strength,
        g_gs.lighting_mood, (int)g_gs.ai_4x_textures,
        toast ? " | Action=" : "", toast ? toast : "");
    if (toast) show_toast(toast);
    return true;
}

static bool normalize_and_copy_rom(const fs::path& src, const fs::path& dst, std::string& out_title);

static void launch_game_now(bool force_copy_rom = false) {
    save_game_settings();
    if (!safe_exists(kGameExe)) {
        show_toast("SpideyHDRecomp.exe is missing - please reinstall VenomProject", 4.5f);
        return;
    }
    // The game reads Spider-Man (USA).z64 from the root folder. If it is not
    // there yet (or the user clicked Copy ROM & Play with a new ROM), install it now.
    if (force_copy_rom || !safe_exists(kGameRomDst)) {
        std::string title;
        if (safe_exists(g_bcfg.rom_path) && normalize_and_copy_rom(fs::path(g_bcfg.rom_path), fs::path(kGameRomDst), title)) {
            add_log("[OK] Installed ROM: \"" + title + "\" -> " + kGameRomDst);
            refresh_environment_status();
        } else if (!safe_exists(kGameRomDst)) {
            show_toast("ROM missing - select your Spider-Man (USA) ROM in ROM Setup!", 4.5f);
            g_active_tab = TAB_ROM;
            return;
        }
    }
    if (is_game_running()) {
        show_toast("Spider-Man HD is already running!", 2.5f);
        return;
    }
    SHELLEXECUTEINFOA sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask  = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = "open";
    sei.lpFile = kGameExe.c_str();
    sei.lpDirectory = kProjectRoot.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExA(&sei)) {
        g_game_proc = sei.hProcess;
        add_log("[LAUNCH] Started SpideyHDRecomp.exe with current spidey_settings.json.");
        show_toast("Launching Spider-Man (2000) HD...", 3.0f);
    } else {
        DWORD err = GetLastError();
        char eb[192];
        snprintf(eb, sizeof(eb), "[ERROR] Failed to launch SpideyHDRecomp.exe (Win32 error=%lu).", (unsigned long)err);
        add_log(eb);
        show_toast("Failed to launch SpideyHDRecomp.exe", 3.5f);
    }
}

static bool normalize_and_copy_rom(const fs::path& src, const fs::path& dst, std::string& out_title) {
    if (fs::exists(src) && fs::exists(dst)) {
        std::error_code ec;
        if (fs::equivalent(src, dst, ec)) {
            std::ifstream in(src, std::ios::binary);
            uint8_t hdr[0x40]{};
            if (!in.read(reinterpret_cast<char*>(hdr), sizeof(hdr))) return false;
            out_title.assign(reinterpret_cast<const char*>(hdr + 0x20), 20);
            while (!out_title.empty() && (out_title.back() == ' ' || out_title.back() == '\0')) out_title.pop_back();
            return true;
        }
    }
    std::ifstream in(src, std::ios::binary | std::ios::ate);
    if (!in) return false;
    size_t sz = static_cast<size_t>(in.tellg());
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(sz);
    in.read(reinterpret_cast<char*>(buf.data()), sz);
    if (buf.size() < 0x40) return false;

    if (buf[0] == 0x37 && buf[1] == 0x80) {
        for (size_t i = 0; i + 1 < buf.size(); i += 2) std::swap(buf[i], buf[i + 1]);
    } else if (buf[0] == 0x40 && buf[1] == 0x12) {
        for (size_t i = 0; i + 3 < buf.size(); i += 4) {
            std::swap(buf[i], buf[i + 3]);
            std::swap(buf[i + 1], buf[i + 2]);
        }
    }
    out_title.assign(reinterpret_cast<const char*>(buf.data() + 0x20), 20);
    while (!out_title.empty() && (out_title.back() == ' ' || out_title.back() == '\0')) out_title.pop_back();

    std::ofstream out(dst, std::ios::binary);
    out.write(reinterpret_cast<const char*>(buf.data()), buf.size());
    return out.good();
}

static int run_command_logged(const std::string& cmd) {
    add_log("[RUN] " + cmd);
    FILE* pipe = _popen((cmd + " 2>&1").c_str(), "r");
    if (!pipe) return -1;
    char buffer[512];
    while (fgets(buffer, sizeof(buffer), pipe)) {
        std::string s(buffer);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        if (!s.empty()) add_log(s);
    }
    return _pclose(pipe);
}

// =============================================================================
// CUSTOM VECTOR ART & SPIDER-MAN UI HELPERS
// =============================================================================

static void draw_spider_emblem(ImDrawList* dl, ImVec2 center, float radius, ImU32 col) {
    dl->AddCircleFilled(ImVec2(center.x, center.y - radius * 0.24f), radius * 0.16f, col, 16);
    dl->AddCircleFilled(ImVec2(center.x, center.y + radius * 0.18f), radius * 0.23f, col, 18);
    const float leg_y[4]   = { -0.22f, -0.08f,  0.08f,  0.22f };
    const float knee_x[4]  = {  0.48f,  0.66f,  0.68f,  0.50f };
    const float knee_y[4]  = { -0.62f, -0.34f,  0.12f,  0.46f };
    const float tip_x[4]   = {  0.34f,  0.84f,  0.86f,  0.42f };
    const float tip_y[4]   = { -0.92f, -0.70f,  0.54f,  0.90f };
    float thick = std::max(1.8f, radius * 0.085f);
    for (int side = -1; side <= 1; side += 2) {
        for (int i = 0; i < 4; ++i) {
            ImVec2 p0(center.x + side * radius * 0.14f, center.y + leg_y[i] * radius);
            ImVec2 p1(center.x + side * knee_x[i] * radius, center.y + knee_y[i] * radius);
            ImVec2 p2(center.x + side * tip_x[i] * radius, center.y + tip_y[i] * radius);
            dl->AddLine(p0, p1, col, thick);
            dl->AddLine(p1, p2, col, thick * 0.85f);
        }
    }
}

static void draw_animated_web_backdrop(ImDrawList* dl, ImVec2 origin, ImVec2 size, float t, ImVec2 mouse, bool hero_open_right) {
    if (g_bg_tex) {
        // Cinema-grade atmospheric vignette over the Venom artwork:
        // Keeps Venom's snarling face & eyes clearly visible on the upper-right of Home,
        // while darkening the left rail, bottom cards, and secondary tabs for crisp legibility.
        float base_dim = std::clamp(g_bcfg.bg_dim, 0.10f, 0.78f);
        int dim_r  = static_cast<int>((hero_open_right ? base_dim * 0.52f : base_dim * 1.05f) * 255.0f);
        int dim_l  = static_cast<int>(std::min(0.86f, base_dim + 0.34f) * 255.0f);
        int dim_b  = static_cast<int>(std::min(0.92f, base_dim + 0.44f) * 255.0f);
        dl->AddRectFilledMultiColor(origin, ImVec2(origin.x + size.x, origin.y + size.y),
            IM_COL32(5, 8, 16, dim_l), IM_COL32(6, 10, 20, dim_r),
            IM_COL32(5, 7, 15, dim_b), IM_COL32(5, 8, 16, dim_b));

        // Subtle animated storm rain streaks matching the Venom rainy city scene
        for (int i = 0; i < 24; ++i) {
            float seed = static_cast<float>(i) * 37.3f;
            float rx = std::fmod(seed * 91.7f + t * 85.0f, size.x + 120.0f) - 60.0f;
            float ry = std::fmod(seed * 53.1f + t * (400.0f + (i % 5) * 60.0f), size.y + 80.0f) - 40.0f;
            float rlen = 18.0f + (i % 4) * 8.0f;
            dl->AddLine(ImVec2(origin.x + rx, origin.y + ry), ImVec2(origin.x + rx - rlen * 0.24f, origin.y + ry + rlen),
                IM_COL32(185, 215, 250, 18), 1.0f);
        }
    } else {
        ImU32 top_l = IM_COL32(8, 11, 20, 255);
        ImU32 top_r = IM_COL32(22, 10, 22, 255);
        ImU32 bot_l = IM_COL32(5, 8, 15, 255);
        ImU32 bot_r = IM_COL32(12, 9, 22, 255);
        dl->AddRectFilledMultiColor(origin, ImVec2(origin.x + size.x, origin.y + size.y), top_l, top_r, bot_r, bot_l);
    }

    // Ultra-subtle parallax corner web accent (restrained so Venom remains the centerpiece)
    ImVec2 anchor(origin.x + size.x - 14.0f, origin.y - 10.0f);
    float pull_x = std::clamp((mouse.x - anchor.x) * 0.010f, -12.0f, 12.0f);
    float pull_y = std::clamp((mouse.y - anchor.y) * 0.010f, -12.0f, 12.0f);
    anchor.x += pull_x + std::sin(t * 0.6f) * 2.0f;
    anchor.y += pull_y + std::cos(t * 0.5f) * 2.0f;

    const int num_spokes = 9;
    const float max_r = std::min(size.x, size.y) * 0.48f;
    ImVec2 spoke_dirs[num_spokes];
    for (int i = 0; i < num_spokes; ++i) {
        float ang = 1.56f + (static_cast<float>(i) / (num_spokes - 1)) * 1.58f;
        float sway = std::sin(t * 0.7f + i * 0.5f) * 0.010f;
        spoke_dirs[i] = ImVec2(std::cos(ang + sway), std::sin(ang + sway));
        ImVec2 end_pt(anchor.x + spoke_dirs[i].x * max_r, anchor.y + spoke_dirs[i].y * max_r);
        dl->AddLine(anchor, end_pt, IM_COL32(220, 60, 75, 13), 1.0f);
    }
    const int num_rings = 5;
    for (int r = 1; r <= num_rings; ++r) {
        float dist = max_r * (static_cast<float>(r) / num_rings);
        ImU32 ring_col = IM_COL32(195, 220, 255, 14 - r * 2);
        for (int i = 0; i < num_spokes - 1; ++i) {
            ImVec2 a(anchor.x + spoke_dirs[i].x * dist, anchor.y + spoke_dirs[i].y * dist);
            ImVec2 b(anchor.x + spoke_dirs[i + 1].x * dist, anchor.y + spoke_dirs[i + 1].y * dist);
            ImVec2 mid((a.x + b.x) * 0.5f - (spoke_dirs[i].x + spoke_dirs[i + 1].x) * dist * 0.032f,
                       (a.y + b.y) * 0.5f - (spoke_dirs[i].y + spoke_dirs[i + 1].y) * dist * 0.032f);
            dl->AddBezierQuadratic(a, mid, b, ring_col, 1.0f, 8);
        }
    }
}

static void draw_text_shadow(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text, float off = 2.0f) {
    if (!font) font = ImGui::GetFont();
    dl->AddText(font, size, ImVec2(pos.x + off, pos.y + off), IM_COL32(0, 0, 0, 215), text);
    dl->AddText(font, size, pos, col, text);
}

static void draw_pill_tag(ImDrawList* dl, ImVec2 pos, const char* text, ImU32 bg, ImU32 border, ImU32 fg, float* out_w = nullptr) {
    ImFont* f = g_font_mono ? g_font_mono : (g_font_body ? g_font_body : ImGui::GetFont());
    float fs = 10.5f;
    ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, text);
    float pw = ts.x + 18.0f;
    float ph = 22.0f;
    dl->AddRectFilled(pos, ImVec2(pos.x + pw, pos.y + ph), bg, 4.0f);
    dl->AddRect(pos, ImVec2(pos.x + pw, pos.y + ph), border, 4.0f, 0, 1.0f);
    dl->AddText(f, fs, ImVec2(pos.x + 9.0f, pos.y + (ph - ts.y) * 0.5f), fg, text);
    if (out_w) *out_w = pw;
}

static void draw_section_header(const char* title, const char* right_hint = nullptr) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float avail_w = ImGui::GetContentRegionAvail().x;
    // Sleek crimson vertical accent bar
    dl->AddRectFilled(ImVec2(p.x, p.y + 2.0f), ImVec2(p.x + 4.0f, p.y + 19.0f), IM_COL32(230, 42, 54, 255), 2.0f);
    ImFont* hf = g_font_h2 ? g_font_h2 : ImGui::GetFont();
    draw_text_shadow(dl, hf, 17.0f, ImVec2(p.x + 12.0f, p.y + 1.0f), IM_COL32(248, 250, 255, 255), title, 1.5f);
    if (right_hint && right_hint[0]) {
        ImFont* mf = g_font_mono ? g_font_mono : ImGui::GetFont();
        ImVec2 hs = mf->CalcTextSizeA(10.5f, FLT_MAX, 0.0f, right_hint);
        dl->AddText(mf, 10.5f, ImVec2(p.x + avail_w - hs.x, p.y + 6.0f), IM_COL32(150, 175, 215, 210), right_hint);
    }
    ImGui::Dummy(ImVec2(avail_w, 25.0f));
}

static void draw_badge(const char* text, ImVec4 bg, ImVec4 fg = ImVec4(1, 1, 1, 1)) {
    ImGui::PushStyleColor(ImGuiCol_Button, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg);
    ImGui::PushStyleColor(ImGuiCol_Text, fg);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(9.0f, 3.0f));
    ImGui::SmallButton(text);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
}

static void draw_analog_stick_pad(const char* label, float x, float y, float deadzone) {
    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(0.75f, 0.88f, 1.0f, 1.0f), "%s", label);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float sz = 112.0f;
    ImVec2 c(p.x + sz * 0.5f, p.y + sz * 0.5f);
    float rad = sz * 0.44f;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Authentic Spider-Man (2000) Web-Target Crosshair Sprite!
    if (g_assets.webtarget.valid()) {
        dl->AddImage(g_assets.webtarget.id(), p, ImVec2(p.x + sz, p.y + sz),
            ImVec2(0,0), ImVec2(1,1), IM_COL32(140, 195, 255, 220));
    } else {
        dl->AddCircle(c, rad, IM_COL32(70, 110, 180, 170), 36, 1.6f);
    }
    dl->AddCircle(c, rad * deadzone, IM_COL32(235, 65, 75, 130), 24, 1.2f);

    ImVec2 dot(c.x + std::clamp(x, -1.0f, 1.0f) * rad, c.y - std::clamp(y, -1.0f, 1.0f) * rad);
    dl->AddLine(c, dot, IM_COL32(255, 80, 90, 200), 2.0f);
    if (g_assets.websplat.valid()) {
        dl->AddImage(g_assets.websplat.id(), ImVec2(dot.x - 13.0f, dot.y - 13.0f), ImVec2(dot.x + 13.0f, dot.y + 13.0f),
            ImVec2(0,0), ImVec2(1,1), IM_COL32(255, 90, 95, 255));
    } else {
        dl->AddCircleFilled(dot, 8.0f, IM_COL32(245, 50, 60, 255), 18);
    }

    ImGui::Dummy(ImVec2(sz, sz));
    ImGui::TextDisabled("X:%+.2f Y:%+.2f", x, y);
    ImGui::EndGroup();
}

static std::string describe_resolution(int res_scale, int aspect_mode, int& out_w, int& out_h, int& est_vram_mb) {
    if (res_scale <= 0) {
        out_h = 720;
        out_w = (aspect_mode == 1) ? 1280 : 960;
        est_vram_mb = 180;
        return "Auto Window Integer Scale";
    }
    out_h = std::max(480, res_scale * 240);
    out_w = (aspect_mode == 1) ? ((out_h * 16) / 9) : ((out_h * 4) / 3);
    double per_target_mb = (static_cast<double>(out_w) * static_cast<double>(out_h) * 4.0) / (1024.0 * 1024.0);
    est_vram_mb = static_cast<int>(per_target_mb * 13.0 + 140.0);
    char buf[96];
    const char* tier =
        (res_scale >= 16) ? "8K Ultimate SSAA" :
        (res_scale >= 12) ? "6K Ultra SSAA" :
        (res_scale >= 8)  ? "4K UHD" :
        (res_scale >= 6)  ? "1440p QHD" :
        (res_scale >= 4)  ? "1080p Full HD" :
        (res_scale >= 3)  ? "720p HD" : "N64 Classic";
    snprintf(buf, sizeof(buf), "%dx  %s  (%dx%d)", res_scale, tier, out_w, out_h);
    return buf;
}

static void apply_spidey_launcher_theme() {
    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding    = 8.0f;
    st.ChildRounding     = 6.0f;
    st.FrameRounding     = 5.0f;
    st.PopupRounding     = 6.0f;
    st.ScrollbarRounding = 6.0f;
    st.GrabRounding      = 4.0f;
    st.TabRounding       = 5.0f;
    st.WindowBorderSize  = 0.0f;
    st.ChildBorderSize   = 1.0f;
    st.FrameBorderSize   = 1.0f;
    st.FramePadding      = ImVec2(10.0f, 6.0f);
    st.ItemSpacing       = ImVec2(10.0f, 7.0f);
    st.WindowPadding     = ImVec2(20.0f, 16.0f);

    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg]         = ImVec4(0.04f, 0.05f, 0.09f, 0.80f);
    c[ImGuiCol_ChildBg]          = ImVec4(0.05f, 0.07f, 0.12f, 0.72f);
    c[ImGuiCol_PopupBg]          = ImVec4(0.05f, 0.08f, 0.14f, 0.97f);
    c[ImGuiCol_Border]           = ImVec4(0.30f, 0.40f, 0.62f, 0.42f);
    c[ImGuiCol_FrameBg]          = ImVec4(0.09f, 0.13f, 0.22f, 0.94f);
    c[ImGuiCol_FrameBgHovered]   = ImVec4(0.15f, 0.22f, 0.36f, 0.98f);
    c[ImGuiCol_FrameBgActive]    = ImVec4(0.20f, 0.30f, 0.48f, 1.00f);
    c[ImGuiCol_Button]           = ImVec4(0.13f, 0.20f, 0.34f, 0.94f);
    c[ImGuiCol_ButtonHovered]    = ImVec4(0.82f, 0.14f, 0.20f, 0.98f);
    c[ImGuiCol_ButtonActive]     = ImVec4(0.95f, 0.20f, 0.25f, 1.00f);
    c[ImGuiCol_Header]           = ImVec4(0.15f, 0.25f, 0.44f, 0.88f);
    c[ImGuiCol_HeaderHovered]    = ImVec4(0.82f, 0.14f, 0.20f, 0.92f);
    c[ImGuiCol_HeaderActive]     = ImVec4(0.94f, 0.19f, 0.24f, 1.00f);
    c[ImGuiCol_SliderGrab]       = ImVec4(0.88f, 0.16f, 0.22f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(1.00f, 0.30f, 0.34f, 1.00f);
    c[ImGuiCol_CheckMark]        = ImVec4(1.00f, 0.28f, 0.32f, 1.00f);
    c[ImGuiCol_PlotHistogram]    = ImVec4(0.88f, 0.17f, 0.22f, 1.00f);
    c[ImGuiCol_TableHeaderBg]    = ImVec4(0.10f, 0.15f, 0.26f, 0.96f);
    c[ImGuiCol_TableRowBg]       = ImVec4(0.05f, 0.08f, 0.13f, 0.58f);
    c[ImGuiCol_TableRowBgAlt]    = ImVec4(0.08f, 0.11f, 0.18f, 0.68f);
    c[ImGuiCol_Separator]        = ImVec4(0.28f, 0.36f, 0.54f, 0.40f);
}

static bool draw_profile_card(const char* id, const char* title, const char* sub1, const char* sub2, bool active, float width, const SpideySprite* cover = nullptr, const SpideySprite* icon = nullptr) {
    const float card_h = 148.0f;
    ImGui::PushID(id);
    ImVec2 wp0 = ImGui::GetCursorScreenPos();
    ImVec2 wp1(wp0.x + width, wp0.y + card_h);
    bool clicked = ImGui::InvisibleButton("##pcard", ImVec2(width, card_h));
    bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 fill_top = active ? IM_COL32(48, 12, 24, 224) : (hovered ? IM_COL32(18, 26, 48, 218) : IM_COL32(10, 14, 28, 210));
    ImU32 fill_bot = active ? IM_COL32(22, 8, 16, 236)  : (hovered ? IM_COL32(10, 15, 30, 228) : IM_COL32(6, 9, 20, 226));
    ImU32 border_c = active ? IM_COL32(255, 195, 115, 255) : (hovered ? IM_COL32(220, 230, 255, 235) : IM_COL32(145, 168, 225, 185));
    ImU32 accent_c = active ? IM_COL32(235, 42, 54, 255) : (hovered ? IM_COL32(120, 175, 255, 210) : 0);

    draw_spidey_studio_panel(dl, g_assets, wp0, wp1, fill_top, fill_bot, border_c, 1.05f, accent_c);

    // Top Art Header (full-bleed framed authentic in-game Spider-Man comic cover!)
    const float inset = 7.0f;
    const float art_h = 64.0f;
    ImVec2 a0(wp0.x + inset, wp0.y + inset);
    ImVec2 a1(wp1.x - inset, wp0.y + inset + art_h);
    if (cover && cover->valid()) {
        dl->AddImage(cover->id(), a0, a1, ImVec2(0.0f, 0.08f), ImVec2(1.0f, 0.88f),
            IM_COL32(255, 255, 255, active ? 245 : (hovered ? 225 : 195)));
        // Smooth cinema gradient fade from cover into card body
        dl->AddRectFilledMultiColor(ImVec2(a0.x, a0.y + art_h * 0.25f), a1,
            IM_COL32(8, 12, 24, 0), IM_COL32(8, 12, 24, 0),
            fill_top, fill_top);
    } else {
        dl->AddRectFilled(a0, a1, IM_COL32(14, 20, 38, 220), 2.0f);
    }
    // Crisp hairline divider beneath cover art
    dl->AddLine(ImVec2(a0.x, a1.y), ImVec2(a1.x, a1.y), active ? IM_COL32(235, 50, 62, 175) : IM_COL32(120, 150, 215, 70), 1.0f);

    // Character portrait medallion tucked neatly on bottom-left of cover art
    if (icon && icon->valid()) {
        ImVec2 ip0(a0.x + 6.0f, a1.y - 34.0f);
        ImVec2 ip1(ip0.x + 30.0f, ip0.y + 32.0f);
        dl->AddRectFilled(ImVec2(ip0.x - 2.0f, ip0.y - 2.0f), ImVec2(ip1.x + 2.0f, ip1.y + 2.0f), IM_COL32(6, 9, 18, 215), 4.0f);
        dl->AddImage(icon->id(), ip0, ip1);
    }

    // Active status pill in top-right corner of cover art
    if (active) {
        ImFont* mf = g_font_mono ? g_font_mono : ImGui::GetFont();
        const char* act_lbl = "ACTIVE";
        ImVec2 ats = mf->CalcTextSizeA(9.5f, FLT_MAX, 0.0f, act_lbl);
        ImVec2 bp1(a1.x - 5.0f, a0.y + 22.0f);
        ImVec2 bp0(bp1.x - ats.x - 12.0f, a0.y + 5.0f);
        dl->AddRectFilled(bp0, bp1, IM_COL32(215, 32, 42, 240), 3.0f);
        dl->AddText(mf, 9.5f, ImVec2(bp0.x + 6.0f, bp0.y + (17.0f - ats.y) * 0.5f), IM_COL32(255, 245, 210, 255), act_lbl);
    }

    // Clean Info Body (strictly clipped inside card bounds -> ZERO text overflow!)
    dl->PushClipRect(ImVec2(wp0.x + 12.0f, a1.y + 4.0f), ImVec2(wp1.x - 12.0f, wp1.y - 8.0f), true);
    ImFont* hf = g_font_h2 ? g_font_h2 : ImGui::GetFont();
    ImFont* bf = g_font_body ? g_font_body : ImGui::GetFont();
    ImFont* mf = g_font_mono ? g_font_mono : bf;
    draw_text_shadow(dl, hf, 16.5f, ImVec2(wp0.x + 13.0f, a1.y + 9.0f),
        active ? IM_COL32(255, 232, 108, 255) : IM_COL32(246, 248, 255, 255), title, 1.2f);
    dl->AddText(bf, 11.5f, ImVec2(wp0.x + 13.0f, a1.y + 32.0f), IM_COL32(138, 206, 255, 255), sub1);
    dl->AddText(mf, 10.5f, ImVec2(wp0.x + 13.0f, a1.y + 50.0f), IM_COL32(162, 176, 204, 220), sub2);
    dl->PopClipRect();

    ImGui::PopID();
    return clicked;
}

// =============================================================================
// PAGE RENDERERS
// =============================================================================

static void draw_page_home(float t, const SpideyControllerStatus& pad_st) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float avail_w = ImGui::GetContentRegionAvail().x;
    float avail_h = ImGui::GetContentRegionAvail().y;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // 1. CINEMATIC OPEN HERO SHOWCASE (leaves Venom's artwork dramatically visible on upper-right!)
    // Adapt hero height cleanly so cards & readiness strip sit flush and balanced with zero awkward dead void
    float bottom_blocks_h = 25.0f + 148.0f + 18.0f + 25.0f + 144.0f + 8.0f; // ~368px
    float hero_h = std::clamp(avail_h - bottom_blocks_h, 218.0f, 320.0f);

    // Subtle soft left-side editorial backdrop (transparent on the right so Venom shines!)
    dl->AddRectFilledMultiColor(
        ImVec2(p0.x, p0.y),
        ImVec2(p0.x + avail_w * 0.68f, p0.y + hero_h),
        IM_COL32(5, 8, 18, 175), IM_COL32(5, 8, 18, 0),
        IM_COL32(5, 8, 18, 0),   IM_COL32(5, 8, 18, 130));

    // Top-right subtle studio medallion (Spidey vs Venom HUD portraits + subtle EOR badge)
    if (g_assets.spideyhbar.valid() && g_assets.venomhbar.valid()) {
        float mx = p0.x + avail_w - 122.0f;
        float my = p0.y + 10.0f;
        dl->AddRectFilled(ImVec2(mx - 8.0f, my - 6.0f), ImVec2(p0.x + avail_w - 4.0f, my + 56.0f), IM_COL32(6, 9, 20, 155), 6.0f);
        dl->AddRect(ImVec2(mx - 8.0f, my - 6.0f), ImVec2(p0.x + avail_w - 4.0f, my + 56.0f), IM_COL32(150, 175, 230, 95), 6.0f, 0, 1.0f);
        dl->AddImage(g_assets.spideyhbar.id(), ImVec2(mx, my), ImVec2(mx + 46.0f, my + 50.0f));
        dl->AddImage(g_assets.venomhbar.id(),  ImVec2(mx + 56.0f, my), ImVec2(mx + 102.0f, my + 50.0f));
    }

    // Editorial Hero Typography on the left
    float tx = p0.x + 12.0f;
    float ty = p0.y + std::max(10.0f, (hero_h - 194.0f) * 0.36f);

    // Status pill above title
    const char* st_txt = "READY TO PLAY";
    ImU32 st_bg = IM_COL32(18, 118, 62, 225);
    ImU32 st_bd = IM_COL32(82, 235, 138, 220);
    if (is_game_running()) {
        st_txt = "GAME RUNNING";
        st_bg = IM_COL32(22, 138, 72, 240);
    } else if (g_busy.load()) {
        st_txt = "COMPILING BUILD...";
        st_bg = IM_COL32(175, 105, 18, 235);
        st_bd = IM_COL32(255, 200, 90, 230);
    } else if (!g_exe_exists || !g_rom_valid) {
        st_txt = "BUILD OR ROM NEEDED";
        st_bg = IM_COL32(180, 42, 32, 235);
        st_bd = IM_COL32(255, 120, 110, 230);
    }
    float st_w = 0.0f;
    draw_pill_tag(dl, ImVec2(tx, ty), st_txt, st_bg, st_bd, IM_COL32(255, 255, 255, 255), &st_w);
    draw_pill_tag(dl, ImVec2(tx + st_w + 8.0f, ty), "N64 RECOMPILED  |  RT64 ENGINE",
        IM_COL32(14, 22, 42, 210), IM_COL32(120, 160, 235, 140), IM_COL32(180, 215, 255, 245));

    // Main Display Title (using authentic Spider-Man Evil display font!)
    ImFont* tf = g_font_title ? g_font_title : ImGui::GetFont();
    draw_text_shadow(dl, tf, 34.0f, ImVec2(tx, ty + 32.0f), IM_COL32(255, 255, 255, 255), "SPIDER-MAN (2000)", 2.5f);
    draw_text_shadow(dl, g_font_h2 ? g_font_h2 : tf, 20.0f, ImVec2(tx + 2.0f, ty + 72.0f), IM_COL32(255, 224, 92, 255), "HD RECOMPILED EDITION", 2.0f);

    // Subtle crimson accent underline
    dl->AddRectFilledMultiColor(ImVec2(tx, ty + 101.0f), ImVec2(tx + 340.0f, ty + 103.5f),
        IM_COL32(235, 38, 52, 255), IM_COL32(235, 38, 52, 0),
        IM_COL32(235, 38, 52, 0),   IM_COL32(235, 38, 52, 255));

    // Feature spec pills
    float px = tx;
    float py = ty + 114.0f;
    struct HeroPill { const char* lbl; ImU32 bg; ImU32 bd; };
    const HeroPill hpills[] = {
        { "AMD FSR 4.1.2 ML",  IM_COL32(165, 24, 34, 220),  IM_COL32(255, 110, 120, 170) },
        { "UP TO 16X 8K SSAA", IM_COL32(26, 62, 140, 220),  IM_COL32(115, 175, 255, 170) },
        { "RAY-TRACING + TOD", IM_COL32(82, 34, 138, 220),  IM_COL32(190, 135, 255, 170) },
        { "180HZ + WASAPI DSP",IM_COL32(18, 92, 68, 220),   IM_COL32(95, 225, 175, 170) }
    };
    for (const auto& hp : hpills) {
        float w_used = 0.0f;
        draw_pill_tag(dl, ImVec2(px, py), hp.lbl, hp.bg, hp.bd, IM_COL32(248, 250, 255, 255), &w_used);
        px += w_used + 8.0f;
    }

    // Bonus JAKKS Spider-Man Plug & Play quick-launch button right in the main menu hero
    ImGui::SetCursorScreenPos(ImVec2(tx, py + 32.0f));
    draw_jakks_minigame_button("JakksHomePopup", 242.0f, 30.0f, true);

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + hero_h));

    // 2. QUICK GRAPHICS & AMD FSR 4.1.2 PROFILES
    draw_section_header("QUICK GRAPHICS PROFILES", "ALSO TOGGLEABLE IN-GAME VIA [F2]");

    const float gap = 12.0f;
    float card_w = (avail_w - gap * 3.0f) * 0.25f;
    bool p_bal = (g_gs.res_scale == 0 && g_gs.screen_upscaler == 4 && g_gs.frame_gen_mode == 5);
    bool p_4k  = (g_gs.res_scale == 8 && g_gs.screen_upscaler == 4);
    bool p_8k  = (g_gs.res_scale == 16);
    bool p_n64 = (g_gs.res_scale == 2 && g_gs.aspect_mode == 0 && g_gs.frame_gen_mode == 0);

    if (draw_profile_card("ProfBal", "FSR 4.1.2 ML", "AUTO SCALE + RTGI", "180HZ | DYN LIGHTING", p_bal, card_w, &g_assets.cov01, &g_assets.spideyhbar)) {
        g_gs.res_scale = 0; g_gs.screen_upscaler = 4; g_gs.sharpness = 0.60f;
        g_gs.msaa_mode = 1; g_gs.aspect_mode = 1; g_gs.frame_gen_mode = 5;
        g_gs.ray_tracing = true; g_gs.rt_strength = 0.55f;
        g_gs.dynamic_lighting = true; g_gs.dyn_light_strength = 0.65f; g_gs.lighting_mood = 0;
        g_gs.aces_tonemap = true; g_gs.bloom_enabled = true; g_gs.bloom_strength = 0.18f;
        g_gs.color_enhance = true; g_gs.saturation = 1.22f; g_gs.overscan_mask = true;
        save_game_settings("Applied Profile: FSR 4.1.2 ML 180Hz + Ray-Tracing");
    }
    ImGui::SameLine(0.0f, gap);
    if (draw_profile_card("Prof4K", "4K VENOM RT", "8X 4K + FSR 4.1.2", "MIDNIGHT VENOM MOOD", p_4k, card_w, &g_assets.cov05, &g_assets.venomhbar)) {
        g_gs.res_scale = 8; g_gs.screen_upscaler = 4; g_gs.sharpness = 0.68f;
        g_gs.msaa_mode = 1; g_gs.aspect_mode = 1; g_gs.frame_gen_mode = 5;
        g_gs.ray_tracing = true; g_gs.rt_strength = 0.72f;
        g_gs.dynamic_lighting = true; g_gs.dyn_light_strength = 0.75f; g_gs.lighting_mood = 1;
        g_gs.aces_tonemap = true; g_gs.bloom_enabled = true; g_gs.bloom_strength = 0.22f;
        g_gs.color_enhance = true; g_gs.saturation = 1.25f; g_gs.overscan_mask = true;
        save_game_settings("Applied Profile: 4K Ultra RT + Midnight Venom Lighting");
    }
    ImGui::SameLine(0.0f, gap);
    if (draw_profile_card("Prof8K", "8K 16X ULTRA", "16X RGSS + RTGI", "8K SSAA | 180HZ", p_8k, card_w, &g_assets.cov08, &g_assets.icon_2099)) {
        g_gs.res_scale = 16; g_gs.screen_upscaler = 4; g_gs.sharpness = 0.65f;
        g_gs.msaa_mode = 0; g_gs.aspect_mode = 1; g_gs.frame_gen_mode = 5;
        g_gs.ray_tracing = true; g_gs.rt_strength = 0.60f;
        g_gs.dynamic_lighting = true; g_gs.dyn_light_strength = 0.70f; g_gs.lighting_mood = 0;
        g_gs.aces_tonemap = true; g_gs.bloom_enabled = true; g_gs.bloom_strength = 0.18f;
        g_gs.color_enhance = true; g_gs.saturation = 1.25f; g_gs.overscan_mask = true;
        save_game_settings("Applied Profile: 8K 16x Ultra RGSS Supersampling + Ray-Tracing!");
    }
    ImGui::SameLine(0.0f, gap);
    if (draw_profile_card("ProfN64", "CLASSIC N64", "2X NATIVE | 4:3", "30 FPS | FX OFF", p_n64, card_w, &g_assets.cov04, &g_assets.icon_parker)) {
        g_gs.res_scale = 2; g_gs.screen_upscaler = 3; g_gs.sharpness = 0.0f;
        g_gs.msaa_mode = 0; g_gs.aspect_mode = 0; g_gs.frame_gen_mode = 0;
        g_gs.ray_tracing = false; g_gs.dynamic_lighting = false;
        g_gs.aces_tonemap = false; g_gs.bloom_enabled = false; g_gs.color_enhance = false;
        g_gs.overscan_mask = false;
        save_game_settings("Applied Profile: Pure Authentic N64");
    }

    ImGui::Dummy(ImVec2(0.0f, 12.0f));

    // 3. SYSTEM & ASSET READINESS (3 crisp balanced studio cards)
    draw_section_header("SYSTEM & ASSET READINESS", "WASAPI STUDIO DSP AUDIO 48KHZ");

    float sys_w = (avail_w - gap * 2.0f) / 3.0f;
    const float sys_h = 144.0f;
    auto begin_spidey_card = [&](const char* cid, float w, float h, ImU32 accent) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild(cid, ImVec2(w, h), false, ImGuiWindowFlags_NoScrollbar);
        ImVec2 c0 = ImGui::GetWindowPos();
        ImVec2 c1(c0.x + w, c0.y + h);
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, c0, c1,
            IM_COL32(10, 15, 30, 212), IM_COL32(6, 9, 20, 228),
            IM_COL32(150, 175, 230, 185), 1.05f, accent);
        ImGui::SetCursorPos(ImVec2(14.0f, 14.0f));
        ImGui::BeginGroup();
    };
    auto end_spidey_card = [&]() {
        ImGui::EndGroup();
        ImGui::EndChild();
        ImGui::PopStyleColor(2);
    };

    begin_spidey_card("CardROM", sys_w, sys_h, g_rom_valid && g_exe_exists ? IM_COL32(55, 210, 115, 220) : IM_COL32(235, 95, 65, 220));
    if (g_assets.icon_armor.valid()) { ImGui::Image(g_assets.icon_armor.id(), ImVec2(22, 24)); ImGui::SameLine(0, 8); }
    ImGui::TextColored(ImVec4(0.62f, 0.86f, 1.0f, 1.0f), "ROM & EXECUTABLE");
    ImGui::Spacing();
    ImGui::TextColored(g_rom_valid ? ImVec4(0.35f, 0.95f, 0.55f, 1.0f) : ImVec4(1.0f, 0.42f, 0.36f, 1.0f),
        "ROM: %s", g_rom_title.c_str());
    ImGui::TextDisabled("FORMAT: %s", g_rom_format.empty() ? "UNKNOWN" : g_rom_format.c_str());
    const char* bin_status = g_exe_exists ? "READY (RELEASE)" : (kDevBuild ? "NEEDS BUILD" : "MISSING (REINSTALL)");
    ImGui::TextColored(g_exe_exists ? ImVec4(0.35f, 0.95f, 0.55f, 1.0f) : ImVec4(1.0f, 0.72f, 0.32f, 1.0f),
        "BINARY: %s", bin_status);
    ImGui::SetCursorPos(ImVec2(14.0f, sys_h - 36.0f));
    if (ImGui::Button("OPEN ROM SETUP", ImVec2(sys_w - 28.0f, 24.0f))) g_active_tab = TAB_ROM;
    end_spidey_card();

    ImGui::SameLine(0.0f, gap);
    begin_spidey_card("CardGfx", sys_w, sys_h, IM_COL32(230, 44, 56, 225));
    if (g_assets.icon_2099.valid()) { ImGui::Image(g_assets.icon_2099.id(), ImVec2(22, 24)); ImGui::SameLine(0, 8); }
    ImGui::TextColored(ImVec4(0.62f, 0.86f, 1.0f, 1.0f), "ACTIVE RENDER PIPELINE");
    ImGui::Spacing();
    int rw = 0, rh = 0, vram = 0;
    describe_resolution(g_gs.res_scale, g_gs.aspect_mode, rw, rh, vram);
    const char* up_names[] = { "AMD FSR 1.0", "LANCZOS-2 + CAS", "LINEAR + CAS", "CRISP PIXEL", "AMD FSR 4.1.2 ML" };
    if (g_gs.res_scale <= 0) ImGui::Text("SCALE: AUTO (%dX%d)", rw, rh);
    else                     ImGui::Text("SCALE: %dX (%dX%d)", g_gs.res_scale, rw, rh);
    ImGui::TextColored(ImVec4(1.0f, 0.54f, 0.56f, 1.0f), "UPSCALER: %s", up_names[std::clamp(g_gs.screen_upscaler, 0, 4)]);
    ImGui::TextDisabled("RTGI: %s | TOD: %s | AI 4X: %s",
        g_gs.ray_tracing ? "ON" : "OFF", g_gs.time_of_day_enabled ? "ON" : "OFF", g_gs.ai_4x_textures ? "ON" : "OFF");
    ImGui::SetCursorPos(ImVec2(14.0f, sys_h - 36.0f));
    if (ImGui::Button("TUNE FSR 4.1.2 + 16X", ImVec2(sys_w - 28.0f, 24.0f))) g_active_tab = TAB_GRAPHICS;
    end_spidey_card();

    ImGui::SameLine(0.0f, gap);
    begin_spidey_card("CardPad", sys_w, sys_h, pad_st.connected ? IM_COL32(55, 210, 115, 220) : IM_COL32(115, 165, 245, 210));
    if (g_assets.abutton.valid()) { ImGui::Image(g_assets.abutton.id(), ImVec2(22, 22)); ImGui::SameLine(0, 8); }
    ImGui::TextColored(ImVec4(0.62f, 0.86f, 1.0f, 1.0f), "CONTROLLER & INPUT");
    ImGui::Spacing();
    if (pad_st.connected) {
        ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "ONLINE: %.22s", pad_st.name.c_str());
        ImGui::TextDisabled("RUMBLE: %s | DEADZONE: %.0f%%", pad_st.has_rumble ? "READY" : "NO", g_gs.controller.left_deadzone * 100.0f);
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.38f, 1.0f), "KEYBOARD + MOUSE READY");
        ImGui::TextDisabled("HOT-PLUG XBOX / PS5 / SWITCH");
    }
    ImGui::TextDisabled("AUDIO: WASAPI STUDIO DSP 48KHZ");
    ImGui::SetCursorPos(ImVec2(14.0f, sys_h - 36.0f));
    if (ImGui::Button("TEST & REMAP CONTROLS", ImVec2(sys_w - 28.0f, 24.0f))) g_active_tab = TAB_CONTROLLER;
    end_spidey_card();
}

static void draw_page_graphics() {
    bool dirty = false;
    float avail_w = ImGui::GetContentRegionAvail().x;

    // 1. 1x - 16x INTERNAL RESOLUTION & AMD FSR 4.1.2 HERO CARD (Refined Spider-Man Studio Panel)
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("Card16xFSR", ImVec2(avail_w, 294.0f), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, c0, ImVec2(c0.x + avail_w, c0.y + 294.0f),
            IM_COL32(10, 15, 30, 214), IM_COL32(6, 9, 20, 232),
            IM_COL32(190, 195, 240, 210), 1.05f, IM_COL32(230, 42, 54, 235));
    }
    ImGui::SetCursorPos(ImVec2(16.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_assets.icon_2099.valid()) { ImGui::Image(g_assets.icon_2099.id(), ImVec2(26, 28)); ImGui::SameLine(0, 8); }
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.35f, 1.0f), "AMD FSR 4.1.2 ML  +  1X-16X UPSCALER");
    if (g_font_h2) ImGui::PopFont();
    ImGui::SameLine();
    draw_badge("FIDELITYFX SDK V2.4.0", ImVec4(0.76f, 0.12f, 0.16f, 0.95f));

    ImGui::Spacing();

    int rw = 0, rh = 0, vram = 0;
    std::string rdesc = describe_resolution(g_gs.res_scale, g_gs.aspect_mode, rw, rh, vram);

    const float inner_w = avail_w - 32.0f;
    ImGui::SetNextItemWidth(inner_w - 165.0f);
    if (ImGui::SliderInt("Internal Scale", &g_gs.res_scale, 0, 16, rdesc.c_str())) {
        dirty = true;
    }

    ImGui::TextDisabled("Scale Presets:");
    const int scales[] = { 0, 1, 2, 4, 6, 8, 10, 12, 16 };
    const char* s_lbls[] = { "Auto", "1x", "2x", "4x (1080p)", "6x (1440p)", "8x (4K)", "10x (5K)", "12x (6K)", "16x (8K FSR)" };
    for (int i = 0; i < 9; ++i) {
        ImGui::SameLine();
        bool active = (g_gs.res_scale == scales[i]);
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.14f, 0.19f, 1.0f));
        if (ImGui::SmallButton(s_lbls[i])) {
            g_gs.res_scale = scales[i];
            if (scales[i] >= 8) g_gs.msaa_mode = 0;
            dirty = true;
        }
        if (active) ImGui::PopStyleColor();
    }

    ImGui::Spacing();
    float bar_frac = (g_gs.res_scale <= 0) ? 0.28f : (static_cast<float>(g_gs.res_scale) / 16.0f);
    char meter_txt[128];
    snprintf(meter_txt, sizeof(meter_txt), "TARGET: %dx%d  |  VRAM: ~%d MB%s",
        rw, rh, vram, g_gs.res_scale >= 12 ? "  |  2X SSAA" : "");
    ImVec2 hb0 = ImGui::GetCursorScreenPos();
    ImVec2 hb1(hb0.x + inner_w, hb0.y + 24.0f);
    draw_spidey_hud_bar(ImGui::GetWindowDrawList(), g_assets, hb0, hb1, bar_frac, meter_txt, g_gs.res_scale >= 12);
    ImGui::Dummy(ImVec2(inner_w, 26.0f));

    ImGui::Spacing();
    ImGui::TextDisabled("ML & Spatial Screen Upscaler Pipeline (FidelityFX SDK v2.4.0):");
    struct UpCard { int mode; const char* name; const char* desc; };
    const UpCard up_cards[5] = {
        { 4, "AMD FSR 4.1.2",   "ML Super-Res" },
        { 0, "AMD FSR 1.0",     "EASU + RCAS" },
        { 1, "Lanczos-2 + CAS", "16-Tap Sinc" },
        { 2, "Linear + CAS",    "Bilinear + CAS" },
        { 3, "Crisp Pixel",     "Nearest Pixel" }
    };
    float ucw = (inner_w - 32.0f) * 0.20f;
    for (int u = 0; u < 5; ++u) {
        if (u > 0) ImGui::SameLine(0.0f, 8.0f);
        bool sel = (g_gs.screen_upscaler == up_cards[u].mode);
        ImGui::PushStyleColor(ImGuiCol_Button, sel ? ImVec4(0.82f, 0.14f, 0.18f, 1.0f) : ImVec4(0.11f, 0.16f, 0.26f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_Border, sel ? ImVec4(1.0f, 0.42f, 0.45f, 1.0f) : ImVec4(0.26f, 0.34f, 0.50f, 0.50f));
        std::string btn_lbl = std::string(up_cards[u].name) + "\n" + up_cards[u].desc + "##up" + std::to_string(up_cards[u].mode);
        if (ImGui::Button(btn_lbl.c_str(), ImVec2(ucw, 48.0f))) {
            g_gs.screen_upscaler = up_cards[u].mode;
            dirty = true;
        }
        ImGui::PopStyleColor(2);
    }

    ImGui::Spacing();
    ImGui::SetNextItemWidth(inner_w * 0.34f);
    if (ImGui::SliderFloat("RCAS Sharpness", &g_gs.sharpness, 0.0f, 1.0f, "%.2f")) dirty = true;
    ImGui::SameLine(0.0f, 18.0f);
    if (ImGui::Checkbox("4x AI Textures (F6)", &g_gs.ai_4x_textures)) dirty = true;
    ImGui::SameLine(0.0f, 16.0f);
    if (ImGui::Button("Packs Folder", ImVec2(130.0f, 26.0f))) {
        fs::create_directories(kPacksDir);
        ShellExecuteA(nullptr, "open", kPacksDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::Spacing();

    // 2. LOWER TWO COLUMNS: DISPLAY & RAY-TRACING (Left) | POST-FX COLOR STUDIO (Right)
    float half_w = (avail_w - 14.0f) * 0.5f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("CardDispFG", ImVec2(half_w, 424.0f), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, c0, ImVec2(c0.x + half_w, c0.y + 424.0f),
            IM_COL32(10, 15, 30, 214), IM_COL32(6, 9, 20, 232),
            IM_COL32(150, 175, 230, 190), 1.05f, IM_COL32(95, 165, 255, 210));
    }
    ImGui::SetCursorPos(ImVec2(16.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_assets.venomhbar.valid()) { ImGui::Image(g_assets.venomhbar.id(), ImVec2(24, 26)); ImGui::SameLine(0, 6); }
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "RAY-TRACING, LIGHTING & DISPLAY");
    if (g_font_h2) ImGui::PopFont();
    ImGui::Separator();
    ImGui::Spacing();

    const float col_inner = half_w - 32.0f;
    const float combo_w   = col_inner - 165.0f;

    if (ImGui::Checkbox("Ray-Traced Reflections & RTGI", &g_gs.ray_tracing)) dirty = true;
    ImGui::SameLine(col_inner - 135.0f + 16.0f);
    ImGui::BeginDisabled(!g_gs.ray_tracing);
    ImGui::SetNextItemWidth(135.0f);
    if (ImGui::SliderFloat("##rt_s", &g_gs.rt_strength, 0.0f, 1.0f, "RT %.2f")) dirty = true;
    ImGui::EndDisabled();

    if (ImGui::Checkbox("Dynamic 3D Lighting & Specular", &g_gs.dynamic_lighting)) dirty = true;
    ImGui::SameLine(col_inner - 135.0f + 16.0f);
    ImGui::BeginDisabled(!g_gs.dynamic_lighting);
    ImGui::SetNextItemWidth(135.0f);
    if (ImGui::SliderFloat("##dl_s", &g_gs.dyn_light_strength, 0.0f, 1.0f, "Light %.2f")) dirty = true;
    ImGui::EndDisabled();

    const char* mood_items[] = { "Evening / NYC Sunset", "Night / Midnight Venom", "Day / Crisp Noon", "Cyber Neon Night", "Warm Afternoon" };
    ImGui::SetNextItemWidth(combo_w);
    if (ImGui::Combo("Lighting Mood", &g_gs.lighting_mood, mood_items, 5)) dirty = true;

    if (ImGui::Checkbox("Time of Day (PC Clock)", &g_gs.time_of_day_enabled)) dirty = true;
    ImGui::SameLine(col_inner - 135.0f + 16.0f);
    ImGui::BeginDisabled(!g_gs.time_of_day_enabled);
    ImGui::SetNextItemWidth(135.0f);
    const char* tod_items[] = { "Auto Clock", "Day", "Afternoon", "Evening", "Night" };
    if (ImGui::Combo("##tod_l", &g_gs.time_of_day_mode, tod_items, 5)) dirty = true;
    ImGui::EndDisabled();

    ImGui::Separator();
    if (ImGui::Checkbox("Borderless Fullscreen (F11 / Alt+Enter)", &g_gs.fullscreen)) dirty = true;
    {
        bool wide_on = (g_gs.aspect_mode == 1);
        if (ImGui::Checkbox("16:9 Widescreen Mode (True Expand)", &wide_on)) {
            g_gs.aspect_mode = wide_on ? 1 : 0;
            dirty = true;
        }
        ImGui::SameLine();
        ImGui::TextColored(
            wide_on ? ImVec4(0.40f, 0.94f, 0.56f, 1.0f) : ImVec4(0.68f, 0.73f, 0.82f, 1.0f),
            "(%s)", wide_on ? "16:9" : "4:3");
    }

    {
        const float dd_vals[] = { 1.0f, 1.5f, 2.0f, 2.5f };
        const char* dd_items[] = { "1.0x (Vanilla)", "1.5x (Extended)", "2.0x (Far)", "2.5x (Max)" };
        int dd_idx = 0;
        float best_diff = 99.0f;
        for (int di = 0; di < 4; ++di) {
            float d = std::abs(g_gs.draw_distance_mult - dd_vals[di]);
            if (d < best_diff) { best_diff = d; dd_idx = di; }
        }
        ImGui::SetNextItemWidth(combo_w);
        if (ImGui::Combo("Draw Distance", &dd_idx, dd_items, 4)) {
            g_gs.draw_distance_mult = dd_vals[dd_idx];
            dirty = true;
        }
    }

    const char* fg_items[] = {
        "Off - Native 30 FPS", "60 FPS (2x Interp)", "120 FPS (4x Interp)",
        "180 FPS (6x Interp)", "240 FPS (8x Interp)", "Auto Refresh Rate"
    };
    ImGui::SetNextItemWidth(combo_w);
    if (ImGui::Combo("Frame Gen", &g_gs.frame_gen_mode, fg_items, 6)) dirty = true;

    const char* msaa_items[] = { "Off", "2x MSAA (Rec.)", "4x MSAA (High)", "8x MSAA (Ultra)" };
    ImGui::SetNextItemWidth(combo_w);
    if (ImGui::Combo("Anti-Aliasing", &g_gs.msaa_mode, msaa_items, 4)) dirty = true;

    if (ImGui::Checkbox("Triple Buffering", &g_gs.triple_buffering)) dirty = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Remove Black VI Borders", &g_gs.remove_black_borders)) dirty = true;
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::SameLine(0.0f, 14.0f);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("CardPostFX", ImVec2(half_w, 424.0f), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, c0, ImVec2(c0.x + half_w, c0.y + 424.0f),
            IM_COL32(10, 15, 30, 214), IM_COL32(6, 9, 20, 232),
            IM_COL32(150, 175, 230, 190), 1.05f, IM_COL32(235, 175, 72, 210));
    }
    ImGui::SetCursorPos(ImVec2(16.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_assets.spideyhbar.valid()) { ImGui::Image(g_assets.spideyhbar.id(), ImVec2(24, 26)); ImGui::SameLine(0, 6); }
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "POST-FX & COMIC COLOR TOGGLES");
    if (g_font_h2) ImGui::PopFont();
    ImGui::Separator();
    ImGui::Spacing();

    const float pfx_w = half_w - 32.0f;
    if (ImGui::Checkbox("ACES Filmic Tone Mapping", &g_gs.aces_tonemap)) dirty = true;
    if (ImGui::Checkbox("Atmospheric Bloom", &g_gs.bloom_enabled)) dirty = true;
    ImGui::SameLine(pfx_w - 175.0f + 16.0f);
    ImGui::BeginDisabled(!g_gs.bloom_enabled);
    ImGui::SetNextItemWidth(175.0f);
    if (ImGui::SliderFloat("##bloom_s", &g_gs.bloom_strength, 0.0f, 0.60f, "Strength %.2f")) dirty = true;
    ImGui::EndDisabled();

    if (ImGui::Checkbox("Enhanced Color Grading", &g_gs.color_enhance)) dirty = true;
    ImGui::BeginDisabled(!g_gs.color_enhance);
    ImGui::SetNextItemWidth(pfx_w - 115.0f);
    if (ImGui::SliderFloat("Saturation", &g_gs.saturation, 0.50f, 1.80f, "%.2f")) dirty = true;
    ImGui::SetNextItemWidth(pfx_w - 115.0f);
    if (ImGui::SliderFloat("Contrast", &g_gs.contrast, 0.75f, 1.40f, "%.2f")) dirty = true;
    ImGui::SetNextItemWidth(pfx_w - 115.0f);
    if (ImGui::SliderFloat("Brightness", &g_gs.brightness, -0.20f, 0.20f, "%+.2f")) dirty = true;
    ImGui::EndDisabled();

    if (ImGui::Checkbox("Top Overscan Mask", &g_gs.overscan_mask)) dirty = true;
    ImGui::SameLine(pfx_w - 175.0f + 16.0f);
    ImGui::BeginDisabled(!g_gs.overscan_mask);
    ImGui::SetNextItemWidth(175.0f);
    float crop_pct = g_gs.top_overscan_crop * 100.0f;
    if (ImGui::SliderFloat("##crop_s", &crop_pct, 0.0f, 3.0f, "%.2f%%")) {
        g_gs.top_overscan_crop = crop_pct * 0.01f;
        dirty = true;
    }
    ImGui::EndDisabled();

    // Live interactive comic color swatch preview!
    ImGui::Spacing();
    ImVec2 sp0 = ImGui::GetCursorScreenPos();
    float sw = pfx_w;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec4 base_swatches[5] = {
        { 0.82f, 0.14f, 0.18f, 1.0f },
        { 0.12f, 0.28f, 0.78f, 1.0f },
        { 0.94f, 0.76f, 0.30f, 1.0f },
        { 0.22f, 0.62f, 0.78f, 1.0f },
        { 0.24f, 0.74f, 0.38f, 1.0f }
    };
    float cell = sw / 5.0f;
    float eff_c = g_gs.color_enhance ? g_gs.contrast : 1.0f;
    float eff_b = g_gs.color_enhance ? g_gs.brightness : 0.0f;
    float eff_s = g_gs.color_enhance ? g_gs.saturation : 1.0f;
    for (int s = 0; s < 5; ++s) {
        float r = std::clamp((base_swatches[s].x - 0.5f) * eff_c + 0.5f + eff_b, 0.0f, 1.0f);
        float g = std::clamp((base_swatches[s].y - 0.5f) * eff_c + 0.5f + eff_b, 0.0f, 1.0f);
        float b = std::clamp((base_swatches[s].z - 0.5f) * eff_c + 0.5f + eff_b, 0.0f, 1.0f);
        if (g_gs.aces_tonemap) {
            auto aces = [](float x) { x *= 1.12f; return std::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f); };
            r = r * 0.45f + aces(r) * 0.55f;
            g = g * 0.45f + aces(g) * 0.55f;
            b = b * 0.45f + aces(b) * 0.55f;
        }
        float luma = 0.299f * r + 0.587f * g + 0.114f * b;
        r = std::clamp(luma + (r - luma) * eff_s, 0.0f, 1.0f);
        g = std::clamp(luma + (g - luma) * eff_s, 0.0f, 1.0f);
        b = std::clamp(luma + (b - luma) * eff_s, 0.0f, 1.0f);
        dl->AddRectFilled(ImVec2(sp0.x + s * cell + 2.0f, sp0.y), ImVec2(sp0.x + (s + 1) * cell - 2.0f, sp0.y + 18.0f),
            IM_COL32(static_cast<int>(r * 255), static_cast<int>(g * 255), static_cast<int>(b * 255), 255), 4.0f);
    }
    ImGui::Dummy(ImVec2(sw, 22.0f));
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    if (dirty) save_game_settings("Graphics settings synced to spidey_settings.json");
}

static void draw_page_controller(const SpideyControllerStatus& st) {
    SpideyControllerConfig ccfg = spidey_input_get_config();
    bool ctrl_dirty = false;
    float avail_w = ImGui::GetContentRegionAvail().x;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("CardPadLive", ImVec2(avail_w, 236.0f), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, c0, ImVec2(c0.x + avail_w, c0.y + 236.0f),
            IM_COL32(10, 15, 30, 214), IM_COL32(6, 9, 20, 232),
            IM_COL32(150, 175, 230, 190), 1.05f, IM_COL32(95, 175, 255, 215));
    }
    ImGui::SetCursorPos(ImVec2(16.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_assets.abutton.valid()) { ImGui::Image(g_assets.abutton.id(), ImVec2(24, 24)); ImGui::SameLine(0, 8); }
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.35f, 1.0f), "LIVE CONTROLLER STUDIO");
    if (g_font_h2) ImGui::PopFont();
    ImGui::SameLine();
    if (st.connected) {
        draw_badge(st.name.c_str(), ImVec4(0.12f, 0.52f, 0.28f, 0.95f));
    } else {
        draw_badge("No Controller Connected (Hot-Plug Ready)", ImVec4(0.65f, 0.38f, 0.10f, 0.95f));
    }
    ImGui::Separator();

    draw_analog_stick_pad("Left Stick (Move)", st.raw_lx, st.raw_ly, ccfg.left_deadzone);
    ImGui::SameLine(0, 22.0f);
    draw_analog_stick_pad("Right Stick (C-Btns)", st.raw_rx, st.raw_ry, 0.45f);
    ImGui::SameLine(0, 26.0f);

    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(0.75f, 0.88f, 1.0f, 1.0f), "IN-GAME BUTTONS & TRIGGERS");
    // Authentic In-Game A / B / X / D-Pad live sprites!
    auto draw_live_sp = [&](const SpideySprite& sp, bool lit, float sz) {
        if (!sp.valid()) return;
        ImVec4 tint = lit ? ImVec4(1.0f, 1.0f, 0.55f, 1.0f) : ImVec4(0.55f, 0.62f, 0.78f, 0.80f);
        ImGui::ImageWithBg(sp.id(), ImVec2(sz, sz), ImVec2(0,0), ImVec2(1,1), ImVec4(0,0,0,0), tint);
    };
    draw_live_sp(g_assets.abutton, (st.active_n64_buttons & 0x8000u) != 0, 26.0f); ImGui::SameLine(0, 6);
    draw_live_sp(g_assets.bbutton, (st.active_n64_buttons & 0x4000u) != 0, 26.0f); ImGui::SameLine(0, 6);
    draw_live_sp(g_assets.buttons, (st.active_n64_buttons & 0x2000u) != 0, 26.0f); ImGui::SameLine(0, 10);
    draw_live_sp(g_assets.padu, (st.active_n64_buttons & 0x0800u) != 0, 24.0f); ImGui::SameLine(0, 4);
    draw_live_sp(g_assets.padd, (st.active_n64_buttons & 0x0400u) != 0, 24.0f); ImGui::SameLine(0, 4);
    draw_live_sp(g_assets.padl, (st.active_n64_buttons & 0x0200u) != 0, 24.0f); ImGui::SameLine(0, 4);
    draw_live_sp(g_assets.padr, (st.active_n64_buttons & 0x0100u) != 0, 24.0f);

    ImVec2 lt0 = ImGui::GetCursorScreenPos();
    draw_spidey_hud_bar(ImGui::GetWindowDrawList(), g_assets, lt0, ImVec2(lt0.x + 205.0f, lt0.y + 18.0f), st.raw_lt, "LT TRIGGER");
    ImGui::Dummy(ImVec2(205.0f, 20.0f));
    ImVec2 rt0 = ImGui::GetCursorScreenPos();
    draw_spidey_hud_bar(ImGui::GetWindowDrawList(), g_assets, rt0, ImVec2(rt0.x + 205.0f, rt0.y + 18.0f), st.raw_rt, "RT TRIGGER");
    ImGui::Dummy(ImVec2(205.0f, 20.0f));

    ImGui::SetNextItemWidth(205.0f);
    if (ImGui::SliderFloat("DEADZONE", &ccfg.left_deadzone, 0.05f, 0.40f, "%.2f")) ctrl_dirty = true;
    if (ImGui::Checkbox("INVERT Y", &ccfg.invert_y)) ctrl_dirty = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("R-STICK C", &ccfg.right_stick_c_buttons)) ctrl_dirty = true;
    ImGui::EndGroup();

    ImGui::SameLine(0, 24.0f);
    ImGui::BeginGroup();
    ImGui::TextDisabled("Rumble Pak");
    if (ImGui::Checkbox("Enable Vibration", &ccfg.rumble_enabled)) ctrl_dirty = true;
    ImGui::SetNextItemWidth(160.0f);
    float rpct = ccfg.rumble_strength * 100.0f;
    if (ImGui::SliderFloat("Strength", &rpct, 10.0f, 100.0f, "%.0f%%")) {
        ccfg.rumble_strength = rpct * 0.01f;
        ctrl_dirty = true;
    }
    ImGui::Spacing();
    if (ImGui::Button("Test Vibration", ImVec2(150.0f, 30.0f))) {
        spidey_input_set_config(ccfg);
        spidey_input_set_rumble(0, true);
        show_toast("Sent Rumble Pak pulse to Controller 1!");
        std::thread([]() {
            Sleep(260);
            spidey_input_set_rumble(0, false);
        }).detach();
    }
    if (ImGui::Button("Reset Defaults", ImVec2(150.0f, 26.0f))) {
        spidey_input_cancel_remap();
        spidey_input_reset_defaults(ccfg);
        ctrl_dirty = true;
        show_toast("Controller bindings reset to defaults");
    }
    ImGui::EndGroup();

    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::Spacing();

    int remap_act = -1;
    bool remap_sec = false;
    bool is_remapping = spidey_input_is_remapping(&remap_act, &remap_sec);
    if (is_remapping) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.55f, 0.10f, 0.15f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
        ImGui::BeginChild("RemapBanner", ImVec2(avail_w, 42.0f), true);
        ImGui::TextColored(ImVec4(1.0f, 0.96f, 0.55f, 1.0f),
            "PRESS ANY CONTROLLER BUTTON, D-PAD, TRIGGER, OR RIGHT STICK FOR [%s - %s]...",
            spidey_action_name(remap_act), remap_sec ? "Secondary" : "Primary");
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel (Esc)")) spidey_input_cancel_remap();
        ImGui::EndChild();
        ImGui::PopStyleColor(2);
        ImGui::Spacing();
    }

    float tbl_h = std::max(180.0f, ImGui::GetContentRegionAvail().y - 6.0f);
    ImGuiTableFlags tflags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("LauncherRemapTbl", 4, tflags, ImVec2(avail_w, tbl_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("N64 Button", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Spider-Man Action", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Primary Binding", ImGuiTableColumnFlags_WidthFixed, 210.0f);
        ImGui::TableSetupColumn("Secondary Binding", ImGuiTableColumnFlags_WidthFixed, 210.0f);
        ImGui::TableHeadersRow();

        for (int i = 0; i < SPIDEY_ACT_COUNT; ++i) {
            ImGui::TableNextRow();
            ImGui::PushID(i);

            ImGui::TableSetColumnIndex(0);
            bool pressed = (st.active_n64_buttons & spidey_action_bit(i)) != 0;
            if (pressed) ImGui::TextColored(ImVec4(0.35f, 1.0f, 0.50f, 1.0f), "> %s", spidey_action_name(i));
            else         ImGui::TextUnformatted(spidey_action_name(i));

            ImGui::TableSetColumnIndex(1);
            ImGui::TextDisabled("%s", spidey_action_desc(i));

            ImGui::TableSetColumnIndex(2);
            bool wp = is_remapping && remap_act == i && !remap_sec;
            std::string pl = wp ? "Listening..." : spidey_pad_input_name(ccfg.primary[i]);
            if (ImGui::Button((pl + "##P").c_str(), ImVec2(150.0f, 0.0f))) spidey_input_begin_remap(i, false);
            ImGui::SameLine();
            if (ImGui::SmallButton("X##CP")) { ccfg.primary[i] = PAD_NONE; ctrl_dirty = true; }

            ImGui::TableSetColumnIndex(3);
            bool ws = is_remapping && remap_act == i && remap_sec;
            std::string sl = ws ? "Listening..." : spidey_pad_input_name(ccfg.secondary[i]);
            if (ImGui::Button((sl + "##S").c_str(), ImVec2(150.0f, 0.0f))) spidey_input_begin_remap(i, true);
            ImGui::SameLine();
            if (ImGui::SmallButton("X##CS")) { ccfg.secondary[i] = PAD_NONE; ctrl_dirty = true; }

            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    if (ctrl_dirty) {
        g_gs.controller = ccfg;
        spidey_input_set_config(ccfg);
        save_game_settings("Controller mapping saved!");
    }
}

static void draw_page_rom_setup() {
    float avail_w = ImGui::GetContentRegionAvail().x;
    bool launch_now = false;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("CardRomSetup", ImVec2(avail_w, 268.0f), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, c0, ImVec2(c0.x + avail_w, c0.y + 268.0f),
            IM_COL32(10, 15, 30, 214), IM_COL32(6, 9, 20, 232),
            IM_COL32(150, 175, 230, 190), 1.05f, IM_COL32(55, 210, 115, 220));
    }
    ImGui::SetCursorPos(ImVec2(16.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_assets.icon_armor.valid()) { ImGui::Image(g_assets.icon_armor.id(), ImVec2(24, 26)); ImGui::SameLine(0, 8); }
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.35f, 1.0f), "SPIDER-MAN ROM SETUP");
    if (g_font_h2) ImGui::PopFont();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::PushTextWrapPos(avail_w - 20.0f);
    ImGui::TextWrapped(
        "This release includes the prebuilt game executable. Select your legally obtained Spider-Man (USA) "
        "N64 ROM (.z64, .v64 or .n64). The launcher will copy and normalize it into this folder automatically; "
        "no compiler, CMake, Python or other build tools are required.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();

    char rom_buf[512]; strncpy_s(rom_buf, g_bcfg.rom_path.c_str(), sizeof(rom_buf) - 1);
    ImGui::TextDisabled("Spider-Man (USA) N64 ROM (.z64 / .v64 / .n64)");
    ImGui::SetNextItemWidth(avail_w - 195.0f);
    if (ImGui::InputText("##rom_setup", rom_buf, sizeof(rom_buf))) { g_bcfg.rom_path = rom_buf; save_build_cfg(); refresh_environment_status(); }
    ImGui::SameLine();
    if (ImGui::Button("Select ROM...", ImVec2(155.0f, 0.0f))) {
        nfdu8char_t* outPath = nullptr;
        nfdu8filteritem_t filters[1] = { { "N64 ROMs", "z64,v64,n64" } };
        if (NFD_OpenDialogU8(&outPath, filters, 1, nullptr) == NFD_OKAY) {
            g_bcfg.rom_path = outPath;
            NFD_FreePathU8(outPath);
            save_build_cfg();
            refresh_environment_status();
            add_log("[OK] Selected ROM: " + g_bcfg.rom_path);
            show_toast("ROM path updated");
        }
    }
    ImGui::Spacing();
    if (g_rom_valid) {
        ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "ROM READY: %.28s  (%s)", g_rom_title.c_str(), g_rom_format.c_str());
    } else if (!g_bcfg.rom_path.empty() && safe_exists(g_bcfg.rom_path)) {
        ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.35f, 1.0f), "Selected file is not a valid N64 ROM.");
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.35f, 1.0f), "No ROM selected yet.");
    }
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.11f, 0.54f, 0.28f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.16f, 0.68f, 0.36f, 1.0f));
    if (ImGui::Button("COPY ROM & PLAY SPIDER-MAN", ImVec2(340.0f, 38.0f))) launch_now = true;
    ImGui::PopStyleColor(2);
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.75f, 0.85f, 1.0f, 1.0f), "HOW TO PLAY");
    ImGui::PushTextWrapPos(avail_w - 12.0f);
    ImGui::TextWrapped(
        "1. Select your Spider-Man (USA) ROM above (or place it in this folder as \"Spider-Man (USA).z64\").\n"
        "2. Press COPY ROM & PLAY SPIDER-MAN, or return to HOME & PLAY and press PLAY SPIDER-MAN.\n"
        "3. Settings, controller bindings and graphics options can be changed in the launcher or in-game with F2.");
    ImGui::PopTextWrapPos();

    if (launch_now) launch_game_now(true);
}

static void draw_page_hotkeys() {
    float avail_w = ImGui::GetContentRegionAvail().x;
    float half_w = (avail_w - 14.0f) * 0.5f;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("CardKeys", ImVec2(half_w, 376.0f), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, c0, ImVec2(c0.x + half_w, c0.y + 376.0f),
            IM_COL32(10, 15, 30, 214), IM_COL32(6, 9, 20, 232),
            IM_COL32(150, 175, 230, 190), 1.05f, IM_COL32(95, 165, 255, 215));
    }
    ImGui::SetCursorPos(ImVec2(16.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_assets.webcart.valid()) { ImGui::Image(g_assets.webcart.id(), ImVec2(24, 24)); ImGui::SameLine(0, 8); }
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.35f, 1.0f), "IN-GAME HOTKEYS");
    if (g_font_h2) ImGui::PopFont();
    ImGui::Separator();
    ImGui::Spacing();
    const char* hk[][2] = {
        { "F2 / HOME",         "In-Game Graphics, Audio & Controls" },
        { "F11 / ALT+ENTER",   "Toggle Borderless Fullscreen" },
        { "F6",                "Toggle 4x GPU AI Textures" },
        { "F1",                "Toggle RT64 Developer Inspector" },
        { "WASD / ARROWS",     "Move Spider-Man (Keyboard)" },
        { "ENTER / SPACE / Z", "Start / Jump / Punch / Web Zip" }
    };
    for (auto& r : hk) {
        draw_badge(r[0], ImVec4(0.16f, 0.24f, 0.42f, 0.96f), ImVec4(1.0f, 0.92f, 0.55f, 1.0f));
        ImGui::SameLine(196.0f);
        ImGui::PushTextWrapPos(half_w - 18.0f);
        ImGui::TextWrapped("%s", r[1]);
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
    }
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::SameLine(0.0f, 14.0f);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("CardFolders", ImVec2(half_w, 376.0f), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, c0, ImVec2(c0.x + half_w, c0.y + 376.0f),
            IM_COL32(10, 15, 30, 214), IM_COL32(6, 9, 20, 232),
            IM_COL32(150, 175, 230, 190), 1.05f, IM_COL32(230, 42, 54, 220));
    }
    ImGui::SetCursorPos(ImVec2(16.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_assets.venomhbar.valid()) { ImGui::Image(g_assets.venomhbar.id(), ImVec2(24, 26)); ImGui::SameLine(0, 8); }
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.35f, 1.0f), "PROJECT FOLDERS & ARTWORK");
    if (g_font_h2) ImGui::PopFont();
    ImGui::Separator();
    ImGui::Spacing();
    const float btn_w = half_w - 32.0f;
    if (ImGui::Button("Open Project Root Folder", ImVec2(btn_w, 30.0f))) {
        ShellExecuteA(nullptr, "open", kProjectRoot.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    if (ImGui::Button("Open HD Texture Packs Folder", ImVec2(btn_w, 30.0f))) {
        fs::create_directories(kPacksDir);
        ShellExecuteA(nullptr, "open", kPacksDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    if (ImGui::Button("Open spidey_settings.json", ImVec2(btn_w, 30.0f))) {
        save_game_settings();
        ShellExecuteA(nullptr, "open", kSettingsPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    if (ImGui::Button("Open Bug Report Log (spidey_bug_report.log)", ImVec2(btn_w, 30.0f))) {
        ShellExecuteA(nullptr, "open", spidey_buglog_get_path(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    if (ImGui::Button("Open Build Release / Log Folder", ImVec2(btn_w, 30.0f))) {
        ShellExecuteA(nullptr, "open", spidey_buglog_get_dir(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextDisabled("Launcher Background Artwork:");
    float dim_pct = g_bcfg.bg_dim * 100.0f;
    ImGui::SetNextItemWidth(btn_w - 125.0f);
    if (ImGui::SliderFloat("Background Dim", &dim_pct, 10.0f, 75.0f, "%.0f%%")) {
        g_bcfg.bg_dim = dim_pct * 0.01f;
        save_build_cfg();
    }
    if (ImGui::Button("Change Background Image...", ImVec2(btn_w, 28.0f))) {
        nfdu8char_t* outPath = nullptr;
        nfdu8filteritem_t filters[1] = { { "Images", "jpg,jpeg,png,bmp" } };
        if (NFD_OpenDialogU8(&outPath, filters, 1, nullptr) == NFD_OKAY) {
            g_bcfg.bg_image_path = outPath;
            NFD_FreePathU8(outPath);
            if (load_background_texture(g_ren_ptr, g_bcfg.bg_image_path)) {
                save_build_cfg();
                show_toast("Updated Launcher background image!");
            }
        }
    }
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("CardAbout", ImVec2(avail_w, 166.0f), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, c0, ImVec2(c0.x + avail_w, c0.y + 166.0f),
            IM_COL32(10, 15, 30, 214), IM_COL32(6, 9, 20, 232),
            IM_COL32(150, 175, 230, 190), 1.05f, IM_COL32(235, 175, 72, 200));
    }
    ImGui::SetCursorPos(ImVec2(16.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(1.0f, 0.44f, 0.46f, 1.0f), "SPIDER-MAN (2000) N64 HD RECOMPILATION  |  V%s", VENOM_APP_VERSION);
    if (g_font_h2) ImGui::PopFont();
    ImGui::PushTextWrapPos(avail_w - 20.0f);
    ImGui::TextWrapped(
        "Powered by N64Recomp + N64ModernRuntime + RT64 with decoupled 30Hz native physics and up to 240Hz "
        "3D transform interpolation, 1x-16x (8K) SSAA scaling, AMD FidelityFX FSR 4.1.2 ML, Ray-Tracing & Dynamic "
        "Time-of-Day lighting, native Studio DSP 48kHz audio, and full SDL2 hot-plug controller remapping.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    {
        SpideyUpdateSnapshot us = spidey_updater_get_snapshot();
        if (ImGui::Checkbox("Auto-Check for Updates", &g_bcfg.auto_check_updates)) {
            save_build_cfg();
            if (g_bcfg.auto_check_updates) {
                spidey_updater_check_async();
            }
        }
        ImGui::SameLine(0.0f, 16.0f);
        ImVec4 st_col = ImVec4(0.62f, 0.78f, 0.96f, 1.0f);
        if (us.state == SpideyUpdateState::UpdateAvailable) st_col = ImVec4(1.0f, 0.88f, 0.30f, 1.0f);
        else if (us.state == SpideyUpdateState::UpToDate)   st_col = ImVec4(0.38f, 0.92f, 0.56f, 1.0f);
        else if (us.state == SpideyUpdateState::Error)      st_col = ImVec4(1.0f, 0.45f, 0.45f, 1.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(st_col, "%s  (Updates are always optional)", us.status_text.c_str());
        if (us.state == SpideyUpdateState::UpdateAvailable && g_update_banner_dismissed) {
            ImGui::SameLine(0.0f, 10.0f);
            if (ImGui::SmallButton("SHOW UPDATE BANNER")) {
                g_update_banner_dismissed = false;
            }
        }
    }
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
}

static void draw_page_mods() {
    float avail_w = ImGui::GetContentRegionAvail().x;
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(1.0f, 0.90f, 0.36f, 1.0f), "MODS  |  CHARACTER & VISUAL ENHANCEMENTS");
    if (g_font_h2) ImGui::PopFont();
    ImGui::TextColored(ImVec4(0.76f, 0.85f, 0.96f, 0.95f),
        "Toggle built-in gameplay & visual mods here or live in-game via the [F2] Mods tab (synced automatically).");
    ImGui::Spacing();

    const float card_h = 186.0f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("CardModBlackVenom", ImVec2(avail_w, card_h), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        ImU32 accent = g_gs.black_venom ? IM_COL32(95, 225, 145, 235) : IM_COL32(72, 138, 255, 220);
        ImU32 bd_c   = g_gs.black_venom ? IM_COL32(110, 235, 165, 215) : IM_COL32(130, 165, 235, 185);
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, c0, ImVec2(c0.x + avail_w, c0.y + card_h),
            IM_COL32(10, 15, 30, 224), IM_COL32(6, 9, 20, 240), bd_c, 1.05f, accent);

        // Left visual portrait & palette swatch preview
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 box0(c0.x + 16.0f, c0.y + 14.0f);
        ImVec2 box1(box0.x + 124.0f, c0.y + card_h - 14.0f);
        dl->AddRectFilled(box0, box1, IM_COL32(8, 10, 18, 235), 8.0f);
        dl->AddRect(box0, box1, g_gs.black_venom ? IM_COL32(110, 235, 165, 180) : IM_COL32(80, 145, 255, 180), 8.0f, 0, 1.5f);

        if (g_assets.venomhbar.valid()) {
            dl->AddImage(g_assets.venomhbar.id(),
                ImVec2(box0.x + 22.0f, box0.y + 8.0f),
                ImVec2(box1.x - 22.0f, box0.y + 84.0f));
        }

        // Swatch strip showing active suit palette (Comic Black vs Classic N64 Blue)
        const ImU32 sw_black[4] = { IM_COL32(4, 6, 12, 255), IM_COL32(16, 24, 34, 255), IM_COL32(52, 80, 108, 255), IM_COL32(236, 242, 248, 255) };
        const ImU32 sw_blue[4]  = { IM_COL32(0, 8, 41, 255), IM_COL32(0, 24, 98, 255),  IM_COL32(0, 65, 164, 255),  IM_COL32(156, 189, 205, 255) };
        const ImU32* sw = g_gs.black_venom ? sw_black : sw_blue;
        float sw_w = 22.0f;
        for (int i = 0; i < 4; ++i) {
            ImVec2 s0(box0.x + 13.0f + i * (sw_w + 4.0f), box0.y + 94.0f);
            ImVec2 s1(s0.x + sw_w, s0.y + 20.0f);
            dl->AddRectFilled(s0, s1, sw[i], 3.0f);
            dl->AddRect(s0, s1, IM_COL32(210, 225, 255, 140), 3.0f, 0, 1.0f);
        }
        ImFont* mf = g_font_mono ? g_font_mono : g_font_body;
        const char* mode_lbl = g_gs.black_venom ? "COMIC BLACK" : "N64 BLUE";
        ImVec2 msz = mf->CalcTextSizeA(11.0f, FLT_MAX, 0.0f, mode_lbl);
        dl->AddText(mf, 11.0f,
            ImVec2(box0.x + ((box1.x - box0.x) - msz.x) * 0.5f, box1.y - 22.0f),
            g_gs.black_venom ? IM_COL32(120, 245, 165, 255) : IM_COL32(120, 185, 255, 255),
            mode_lbl);
    }

    ImGui::SetCursorPos(ImVec2(156.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.38f, 1.0f), "RESTORE VENOM'S VIBRANT BLACK");
    if (g_font_h2) ImGui::PopFont();
    ImGui::SameLine(0.0f, 12.0f);
    if (g_gs.black_venom) {
        draw_badge("ACTIVE", ImVec4(0.14f, 0.58f, 0.30f, 1.0f), ImVec4(0.95f, 1.0f, 0.96f, 1.0f));
    } else {
        draw_badge("VANILLA N64", ImVec4(0.14f, 0.30f, 0.64f, 1.0f), ImVec4(0.88f, 0.95f, 1.0f, 1.0f));
    }

    ImGui::Spacing();
    if (ImGui::Checkbox("Black Suit Venom", &g_gs.black_venom)) {
        save_game_settings(g_gs.black_venom
            ? "Black Suit Venom ENABLED (Comic-Accurate Black)"
            : "Black Suit Venom DISABLED (Classic N64 Blue)");
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Changes Venom's suit color from classic N64 blue to comic-accurate black.");
    }

    ImGui::Spacing();
    ImGui::PushTextWrapPos(avail_w - 22.0f);
    ImGui::TextColored(ImVec4(0.86f, 0.91f, 0.98f, 0.96f),
        "Changes Venom's suit color from classic N64 blue to comic-accurate black.");
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.66f, 0.76f, 0.90f, 0.92f),
        "Transforms Venom's gameplay model, cutscene model, and boss HUD portraits into rich obsidian comic black "
        "with subtle cool blue-slate muscular highlights while keeping his white spider emblem, eyes, teeth, and mouth crisp. "
        "Can also be toggled live mid-game or mid-cutscene from the [F2] -> Mods tab.");
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::Spacing();

    // Card 2: In-Game Subtitles with Speaker Name Labels
    const float sub_card_h = 170.0f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("SubtitlesModCard", ImVec2(avail_w, sub_card_h), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        ImVec2 c1(c0.x + avail_w, c0.y + sub_card_h);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        draw_spidey_studio_panel(dl, g_assets, c0, c1,
            IM_COL32(13, 20, 38, 224), IM_COL32(7, 11, 22, 236),
            g_gs.subtitles_enabled ? IM_COL32(95, 225, 165, 215) : IM_COL32(110, 130, 175, 165),
            1.0f,
            g_gs.subtitles_enabled ? IM_COL32(70, 225, 155, 240) : IM_COL32(120, 135, 170, 190));

        // Left: Live Mini Subtitle Overlay Preview Box
        ImVec2 pv0(c0.x + 16.0f, c0.y + 14.0f);
        ImVec2 pv1(c0.x + 140.0f, c0.y + sub_card_h - 14.0f);
        dl->AddRectFilledMultiColor(pv0, pv1,
            IM_COL32(18, 28, 52, 245), IM_COL32(18, 28, 52, 245),
            IM_COL32(8, 12, 24, 252),  IM_COL32(8, 12, 24, 252));
        dl->AddRect(pv0, pv1,
            g_gs.subtitles_enabled ? IM_COL32(95, 225, 165, 215) : IM_COL32(110, 130, 170, 140),
            6.0f, 0, 1.4f);

        if (g_gs.subtitles_enabled) {
            // Mini subtitle pill inside preview
            ImVec2 sb0(pv0.x + 8.0f, pv0.y + 34.0f);
            ImVec2 sb1(pv1.x - 8.0f, pv1.y - 34.0f);
            dl->AddRectFilled(sb0, sb1, IM_COL32(6, 10, 18, 235), 4.0f);
            dl->AddRect(sb0, sb1, IM_COL32(255, 82, 96, 185), 4.0f, 0, 1.0f);
            dl->AddRectFilled(ImVec2(sb0.x + 2.0f, sb0.y + 3.0f), ImVec2(sb0.x + 5.0f, sb1.y - 3.0f), IM_COL32(255, 82, 96, 245), 1.5f);
            dl->AddText(g_font_body ? g_font_body : ImGui::GetFont(), 9.5f, ImVec2(sb0.x + 10.0f, sb0.y + 5.0f),
                IM_COL32(255, 96, 108, 255), "SPIDER-MAN");
            dl->AddText(g_font_body ? g_font_body : ImGui::GetFont(), 9.5f, ImVec2(sb0.x + 10.0f, sb0.y + 20.0f),
                IM_COL32(244, 248, 255, 255), "\"Pizza time?\"");
            dl->AddText(g_font_body ? g_font_body : ImGui::GetFont(), 9.5f, ImVec2(sb0.x + 10.0f, sb0.y + 34.0f),
                IM_COL32(190, 215, 245, 220), "Live Captions");
        } else {
            dl->AddText(g_font_body ? g_font_body : ImGui::GetFont(), 11.0f, ImVec2(pv0.x + 22.0f, pv0.y + 44.0f),
                IM_COL32(145, 160, 190, 190), "CAPTIONS");
            dl->AddText(g_font_body ? g_font_body : ImGui::GetFont(), 11.0f, ImVec2(pv0.x + 30.0f, pv0.y + 60.0f),
                IM_COL32(145, 160, 190, 190), "HIDDEN");
        }

        const char* sub_lbl = g_gs.subtitles_enabled ? "SUBTITLES ON" : "SUBTITLES OFF";
        ImVec2 sls = ImGui::CalcTextSize(sub_lbl);
        dl->AddText(g_font_body ? g_font_body : ImGui::GetFont(), 10.5f,
            ImVec2(pv0.x + ((pv1.x - pv0.x) - sls.x * 0.85f) * 0.5f, pv1.y - 20.0f),
            g_gs.subtitles_enabled ? IM_COL32(120, 245, 175, 240) : IM_COL32(165, 180, 210, 220),
            sub_lbl);
    }

    ImGui::SetCursorPos(ImVec2(156.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(0.55f, 0.92f, 1.0f, 1.0f), "IN-GAME SUBTITLES & SPEAKER LABELS");
    if (g_font_h2) ImGui::PopFont();
    ImGui::SameLine(0.0f, 12.0f);
    if (g_gs.subtitles_enabled) {
        draw_badge("ACTIVE", ImVec4(0.14f, 0.58f, 0.30f, 1.0f), ImVec4(0.95f, 1.0f, 0.96f, 1.0f));
    } else {
        draw_badge("DISABLED", ImVec4(0.28f, 0.32f, 0.42f, 1.0f), ImVec4(0.84f, 0.88f, 0.95f, 1.0f));
    }

    ImGui::Spacing();
    if (ImGui::Checkbox("In-Game Subtitles", &g_gs.subtitles_enabled)) {
        save_game_settings(g_gs.subtitles_enabled
            ? "In-Game Subtitles ENABLED (With Speaker Labels)"
            : "In-Game Subtitles DISABLED");
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Shows live dialogue captions with color-coded speaker name labels during gameplay and cutscenes.");
    }

    ImGui::Spacing();
    ImGui::PushTextWrapPos(avail_w - 22.0f);
    ImGui::TextColored(ImVec4(0.86f, 0.91f, 0.98f, 0.96f),
        "Displays live closed captions with a color-coded speaker label whenever any character speaks.");
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.66f, 0.76f, 0.90f, 0.92f),
        "Covers gameplay quips, Black Cat tips, boss banter, and comic-book cutscenes with distinct speaker badges "
        "(Spider-Man, Stan Lee, Venom, Black Cat, Doc Ock, Scorpion, Rhino, Mysterio, Carnage, and more). "
        "Toggle ON/OFF live anytime from the [F2] -> Mods tab.");
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::Spacing();

    // Card 3: Spider-Noir Cinematic Black & White Filter
    const float noir_card_h = 176.0f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("NoirModCard", ImVec2(avail_w, noir_card_h), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        ImVec2 c1(c0.x + avail_w, c0.y + noir_card_h);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        draw_spidey_studio_panel(dl, g_assets, c0, c1,
            g_gs.noir_filter ? IM_COL32(18, 20, 26, 236) : IM_COL32(12, 17, 32, 224),
            g_gs.noir_filter ? IM_COL32(8, 9, 12, 246)   : IM_COL32(6, 10, 20, 238),
            g_gs.noir_filter ? IM_COL32(228, 232, 242, 225) : IM_COL32(120, 145, 195, 170),
            1.0f,
            g_gs.noir_filter ? IM_COL32(240, 244, 250, 245) : IM_COL32(140, 160, 205, 190));

        // Left: Live 1930s Silver-Halide Film Frame Preview Box
        ImVec2 pv0(c0.x + 16.0f, c0.y + 14.0f);
        ImVec2 pv1(c0.x + 140.0f, c0.y + noir_card_h - 14.0f);
        dl->AddRectFilledMultiColor(pv0, pv1,
            g_gs.noir_filter ? IM_COL32(42, 44, 50, 248) : IM_COL32(34, 18, 48, 245),
            g_gs.noir_filter ? IM_COL32(16, 17, 20, 250) : IM_COL32(16, 30, 60, 248),
            IM_COL32(6, 7, 10, 255), IM_COL32(10, 11, 15, 255));
        dl->AddRect(pv0, pv1,
            g_gs.noir_filter ? IM_COL32(235, 238, 245, 215) : IM_COL32(115, 140, 190, 155),
            6.0f, 0, 1.4f);

        // Mini 35mm cinema film frame with dramatic Noir spotlight beam & sprockets
        ImVec2 fm0(pv0.x + 10.0f, pv0.y + 10.0f);
        ImVec2 fm1(pv1.x - 10.0f, pv0.y + 78.0f);
        dl->AddRectFilledMultiColor(fm0, fm1,
            g_gs.noir_filter ? IM_COL32(215, 218, 224, 220) : IM_COL32(220, 58, 66, 220),
            g_gs.noir_filter ? IM_COL32(24, 26, 30, 240)    : IM_COL32(26, 68, 165, 235),
            g_gs.noir_filter ? IM_COL32(12, 13, 16, 250)    : IM_COL32(14, 24, 54, 248),
            g_gs.noir_filter ? IM_COL32(130, 134, 142, 235) : IM_COL32(245, 192, 62, 225));
        dl->AddRect(fm0, fm1, IM_COL32(235, 238, 245, 175), 3.0f, 0, 1.0f);
        // Subtle 35mm sprocket holes along top & bottom of film frame
        for (int s = 0; s < 5; ++s) {
            float sx = fm0.x + 7.0f + s * 20.0f;
            dl->AddRectFilled(ImVec2(sx, fm0.y + 3.0f), ImVec2(sx + 8.0f, fm0.y + 7.0f), IM_COL32(6, 7, 10, 215), 1.0f);
            dl->AddRectFilled(ImVec2(sx, fm1.y - 7.0f), ImVec2(sx + 8.0f, fm1.y - 3.0f), IM_COL32(6, 7, 10, 215), 1.0f);
        }
        const char* ftxt = g_gs.noir_filter ? "35MM NOIR" : "TECHNICOLOR";
        ImFont* mf = g_font_mono ? g_font_mono : g_font_body;
        ImVec2 fsz = mf->CalcTextSizeA(10.0f, FLT_MAX, 0.0f, ftxt);
        dl->AddText(mf, 10.0f,
            ImVec2(fm0.x + ((fm1.x - fm0.x) - fsz.x) * 0.5f, fm0.y + ((fm1.y - fm0.y) - fsz.y) * 0.5f),
            IM_COL32(252, 252, 255, 255), ftxt);

        // 4-tone silver-halide film strip vs comic color strip
        const ImU32 sw_noir[4]  = { IM_COL32(12, 13, 16, 255), IM_COL32(68, 72, 78, 255), IM_COL32(162, 166, 172, 255), IM_COL32(246, 245, 238, 255) };
        const ImU32 sw_color[4] = { IM_COL32(205, 34, 44, 255), IM_COL32(34, 96, 210, 255), IM_COL32(245, 198, 58, 255), IM_COL32(68, 210, 128, 255) };
        const ImU32* sw = g_gs.noir_filter ? sw_noir : sw_color;
        const float sw_w = 22.0f;
        for (int i = 0; i < 4; ++i) {
            ImVec2 s0(pv0.x + 13.0f + i * (sw_w + 4.0f), pv0.y + 88.0f);
            ImVec2 s1(s0.x + sw_w, s0.y + 18.0f);
            dl->AddRectFilled(s0, s1, sw[i], 3.0f);
            dl->AddRect(s0, s1, IM_COL32(225, 230, 240, 150), 3.0f, 0, 1.0f);
        }

        const char* n_lbl = g_gs.noir_filter ? "NOIR B&W" : "FULL COLOR";
        ImVec2 nsz = mf->CalcTextSizeA(11.0f, FLT_MAX, 0.0f, n_lbl);
        dl->AddText(mf, 11.0f,
            ImVec2(pv0.x + ((pv1.x - pv0.x) - nsz.x) * 0.5f, pv1.y - 22.0f),
            g_gs.noir_filter ? IM_COL32(240, 244, 250, 255) : IM_COL32(130, 190, 255, 240),
            n_lbl);
    }

    ImGui::SetCursorPos(ImVec2(156.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "SPIDER-NOIR CINEMATIC FILTER");
    if (g_font_h2) ImGui::PopFont();
    ImGui::SameLine(0.0f, 12.0f);
    if (g_gs.noir_filter) {
        draw_badge("NOIR ACTIVE", ImVec4(0.24f, 0.26f, 0.32f, 1.0f), ImVec4(0.98f, 0.98f, 1.0f, 1.0f));
    } else {
        draw_badge("FULL COLOR", ImVec4(0.14f, 0.30f, 0.64f, 1.0f), ImVec4(0.88f, 0.95f, 1.0f, 1.0f));
    }

    ImGui::Spacing();
    if (ImGui::Checkbox("Spider-Noir Filter (Black & White)", &g_gs.noir_filter)) {
        save_game_settings(g_gs.noir_filter
            ? "Spider-Noir Cinematic Filter ENABLED (1930s B&W)"
            : "Spider-Noir Filter DISABLED (Full Color)");
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Applies a cinematic Spider-Noir black & white silver-halide film filter to all in-game textures and cutscenes.");
    }

    ImGui::Spacing();
    ImGui::PushTextWrapPos(avail_w - 22.0f);
    ImGui::TextColored(ImVec4(0.88f, 0.91f, 0.97f, 0.96f),
        "Cinematic 1930s Spider-Noir black & white film look across all in-game textures, 3D lighting, and cutscenes.");
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.68f, 0.76f, 0.88f, 0.92f),
        "Uses panchromatic monochrome grading, deep chiaroscuro ink shadows, crisp silver highlights, soft cinema "
        "vignette, and subtle 35mm film grain. Toggle ON/OFF live anytime from the [F2] -> Mods tab.");
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::Spacing();

    // Card 4: Into the Spider-Verse Comic-Book Visual Filter + Optional 12 FPS Stepped Character Animation
    const float sv_card_h = 204.0f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("SpiderVerseModCard", ImVec2(avail_w, sv_card_h), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        ImVec2 c1(c0.x + avail_w, c0.y + sv_card_h);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        draw_spidey_studio_panel(dl, g_assets, c0, c1,
            g_gs.spiderverse_filter ? IM_COL32(28, 12, 34, 236) : IM_COL32(12, 17, 32, 224),
            g_gs.spiderverse_filter ? IM_COL32(10, 14, 30, 246) : IM_COL32(6, 10, 20, 238),
            g_gs.spiderverse_filter ? IM_COL32(255, 68, 142, 230) : IM_COL32(120, 145, 195, 170),
            1.05f,
            g_gs.spiderverse_filter ? IM_COL32(0, 232, 255, 245) : IM_COL32(140, 160, 205, 190));

        // Left: Live Comic-Book Panel Preview Box (Ben-Day dots + Red/Cyan glitch text + Ink border)
        ImVec2 pv0(c0.x + 16.0f, c0.y + 14.0f);
        ImVec2 pv1(c0.x + 140.0f, c0.y + sv_card_h - 14.0f);
        dl->AddRectFilledMultiColor(pv0, pv1,
            g_gs.spiderverse_filter ? IM_COL32(235, 34, 88, 240) : IM_COL32(24, 32, 56, 245),
            g_gs.spiderverse_filter ? IM_COL32(42, 20, 96, 248)  : IM_COL32(16, 22, 42, 248),
            IM_COL32(10, 12, 26, 255),
            g_gs.spiderverse_filter ? IM_COL32(14, 152, 196, 245) : IM_COL32(12, 18, 34, 255));
        // Bold comic ink frame + chromatic red/cyan offset outline when active
        if (g_gs.spiderverse_filter) {
            dl->AddRect(ImVec2(pv0.x - 1.5f, pv0.y), ImVec2(pv1.x - 1.5f, pv1.y), IM_COL32(255, 38, 86, 195), 6.0f, 0, 1.5f);
            dl->AddRect(ImVec2(pv0.x + 1.5f, pv0.y), ImVec2(pv1.x + 1.5f, pv1.y), IM_COL32(0, 236, 255, 195), 6.0f, 0, 1.5f);
        }
        dl->AddRect(pv0, pv1, IM_COL32(8, 8, 14, 255), 6.0f, 0, 2.2f);

        // Mini comic panel with Ben-Day halftone dot screen & diagonal cross-hatching
        ImVec2 fm0(pv0.x + 10.0f, pv0.y + 10.0f);
        ImVec2 fm1(pv1.x - 10.0f, pv0.y + 92.0f);
        dl->AddRectFilledMultiColor(fm0, fm1,
            g_gs.spiderverse_filter ? IM_COL32(255, 56, 98, 240)  : IM_COL32(64, 82, 128, 220),
            g_gs.spiderverse_filter ? IM_COL32(255, 212, 48, 235) : IM_COL32(44, 60, 102, 220),
            g_gs.spiderverse_filter ? IM_COL32(22, 168, 232, 242) : IM_COL32(20, 28, 52, 240),
            g_gs.spiderverse_filter ? IM_COL32(68, 24, 118, 245)  : IM_COL32(26, 36, 62, 240));
        // Ben-Day halftone dots overlay inside preview panel
        for (int row = 0; row < 6; ++row) {
            for (int col = 0; col < 8; ++col) {
                float dx = fm0.x + 8.0f + col * 12.5f + ((row & 1) ? 6.0f : 0.0f);
                float dy = fm0.y + 8.0f + row * 12.5f;
                if (dx < fm1.x - 4.0f && dy < fm1.y - 4.0f) {
                    float rad = g_gs.spiderverse_filter ? (1.8f + (row * 0.25f)) : 1.3f;
                    dl->AddCircleFilled(ImVec2(dx, dy), rad,
                        g_gs.spiderverse_filter ? IM_COL32(12, 8, 22, 175) : IM_COL32(10, 14, 28, 120));
                }
            }
        }
        dl->AddRect(fm0, fm1, IM_COL32(6, 6, 12, 255), 3.0f, 0, 2.0f);

        // Comic red/cyan misregistered stamp label
        ImFont* mf = g_font_mono ? g_font_mono : g_font_body;
        const char* stxt = g_gs.spiderverse_filter ? "COMIC INK" : "3D NORMAL";
        ImVec2 ssz = mf->CalcTextSizeA(10.5f, FLT_MAX, 0.0f, stxt);
        ImVec2 stp(fm0.x + ((fm1.x - fm0.x) - ssz.x) * 0.5f, fm0.y + ((fm1.y - fm0.y) - ssz.y) * 0.5f);
        if (g_gs.spiderverse_filter) {
            dl->AddText(mf, 10.5f, ImVec2(stp.x - 1.5f, stp.y), IM_COL32(255, 36, 86, 235), stxt);
            dl->AddText(mf, 10.5f, ImVec2(stp.x + 1.5f, stp.y), IM_COL32(0, 238, 255, 235), stxt);
        }
        dl->AddText(mf, 10.5f, stp, IM_COL32(255, 252, 245, 255), stxt);

        // 4-band Spider-Verse cel palette strip
        const ImU32 sw_sv[4]  = { IM_COL32(12, 10, 24, 255), IM_COL32(236, 32, 86, 255), IM_COL32(0, 212, 245, 255), IM_COL32(255, 218, 52, 255) };
        const ImU32 sw_def[4] = { IM_COL32(24, 34, 62, 255), IM_COL32(58, 86, 142, 255), IM_COL32(110, 145, 198, 255), IM_COL32(180, 200, 228, 255) };
        const ImU32* sw = g_gs.spiderverse_filter ? sw_sv : sw_def;
        const float sw_w = 22.0f;
        for (int i = 0; i < 4; ++i) {
            ImVec2 s0(pv0.x + 13.0f + i * (sw_w + 4.0f), pv0.y + 104.0f);
            ImVec2 s1(s0.x + sw_w, s0.y + 18.0f);
            dl->AddRectFilled(s0, s1, sw[i], 3.0f);
            dl->AddRect(s0, s1, IM_COL32(10, 10, 18, 240), 3.0f, 0, 1.4f);
        }

        const char* sv_lbl = g_gs.spiderverse_filter
            ? (g_gs.spiderverse_choppy_anim ? "COMIC + 12FPS" : "SPIDER-VERSE")
            : (g_gs.spiderverse_choppy_anim ? "12 FPS TWOS" : "STANDARD 3D");
        ImVec2 svsz = mf->CalcTextSizeA(10.5f, FLT_MAX, 0.0f, sv_lbl);
        dl->AddText(mf, 10.5f,
            ImVec2(pv0.x + ((pv1.x - pv0.x) - svsz.x) * 0.5f, pv1.y - 22.0f),
            g_gs.spiderverse_filter ? IM_COL32(0, 238, 255, 255) : IM_COL32(130, 190, 255, 240),
            sv_lbl);
    }

    ImGui::SetCursorPos(ImVec2(156.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(1.0f, 0.44f, 0.68f, 1.0f), "INTO THE SPIDER-VERSE FILTER");
    if (g_font_h2) ImGui::PopFont();
    ImGui::SameLine(0.0f, 12.0f);
    if (g_gs.spiderverse_filter) {
        draw_badge("SPIDER-VERSE ON", ImVec4(0.84f, 0.14f, 0.44f, 1.0f), ImVec4(1.0f, 0.98f, 0.98f, 1.0f));
    } else {
        draw_badge("STANDARD 3D", ImVec4(0.14f, 0.30f, 0.64f, 1.0f), ImVec4(0.88f, 0.95f, 1.0f, 1.0f));
    }
    if (g_gs.spiderverse_choppy_anim) {
        ImGui::SameLine(0.0f, 8.0f);
        draw_badge("12 FPS ON TWOS", ImVec4(0.06f, 0.54f, 0.68f, 1.0f), ImVec4(0.95f, 1.0f, 1.0f, 1.0f));
    }

    ImGui::Spacing();
    if (ImGui::Checkbox("Spider-Verse Filter", &g_gs.spiderverse_filter)) {
        save_game_settings(g_gs.spiderverse_filter
            ? "Into the Spider-Verse Filter ENABLED (Comic-Book Mode)"
            : "Spider-Verse Filter DISABLED (Standard 3D)");
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Applies Ben-Day halftone shadow dots, mid-tone cross-hatching, cel posterization, edge chromatic aberration, and crisp black ink outlines to 3D scenes while keeping 2D HUD, menus, and subtitles crisp.");
    }

    ImGui::SameLine(0.0f, 22.0f);
    if (ImGui::Checkbox("12 FPS Character Animation (On Twos)", &g_gs.spiderverse_choppy_anim)) {
        save_game_settings(g_gs.spiderverse_choppy_anim
            ? "12 FPS Stepped Character Animation ENABLED (On Twos)"
            : "12 FPS Stepped Character Animation DISABLED (Smooth FPS)");
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Optionally steps 3D character skeletal animations to 12 FPS (\"on twos\") while keeping camera motion, static city buildings, and 2D HUD at full high FPS.");
    }

    ImGui::Spacing();
    ImGui::PushTextWrapPos(avail_w - 22.0f);
    ImGui::TextColored(ImVec4(0.90f, 0.93f, 0.99f, 0.96f),
        "Comic-book Into the Spider-Verse 3D post-process with depth/Sobel ink outlines, cel shading, and Ben-Day halftones.");
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.70f, 0.78f, 0.90f, 0.92f),
        "Applies halftone shadow dots, mid-tone cross-hatching, cel-shaded color bands, vibrant saturation, and subtle edge "
        "red/cyan print fringing exclusively to 3D geometry so 2D HUD, menus, fonts, and subtitles remain razor-sharp. "
        "Pair with 12 FPS Character Animation (\"on twos\") for authentic Spider-Verse motion while keeping the camera smooth. "
        "Toggle live anytime in-game from the [F2] -> Mods tab.");
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::Spacing();

    // Card 5: Bonus JAKKS Spider-Man Plug & Play Minigame (Standalone MAME)
    const float jakks_card_h = 216.0f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("JakksModCard", ImVec2(avail_w, jakks_card_h), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImVec2 c0 = ImGui::GetWindowPos();
        ImVec2 c1(c0.x + avail_w, c0.y + jakks_card_h);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        draw_spidey_studio_panel(dl, g_assets, c0, c1,
            g_mame_unlocked ? IM_COL32(24, 14, 28, 232) : IM_COL32(12, 16, 28, 224),
            g_mame_unlocked ? IM_COL32(10, 10, 22, 244) : IM_COL32(6, 9, 18, 238),
            g_mame_unlocked ? IM_COL32(255, 200, 72, 225) : IM_COL32(110, 130, 175, 160),
            1.0f,
            g_mame_unlocked ? IM_COL32(238, 48, 62, 240) : IM_COL32(120, 135, 165, 180));

        // Left: Plug & Play TV Games Preview Box
        ImVec2 pv0(c0.x + 16.0f, c0.y + 14.0f);
        ImVec2 pv1(c0.x + 140.0f, c0.y + jakks_card_h - 14.0f);
        dl->AddRectFilledMultiColor(pv0, pv1,
            g_mame_unlocked ? IM_COL32(175, 24, 38, 240) : IM_COL32(26, 30, 44, 240),
            g_mame_unlocked ? IM_COL32(32, 54, 138, 245) : IM_COL32(18, 22, 34, 245),
            IM_COL32(10, 12, 22, 252), IM_COL32(14, 16, 26, 252));
        dl->AddRect(pv0, pv1,
            g_mame_unlocked ? IM_COL32(255, 205, 80, 220) : IM_COL32(110, 130, 170, 145),
            6.0f, 0, 1.5f);

        if (g_assets.spideyhbar.valid()) {
            dl->AddImage(g_assets.spideyhbar.id(),
                ImVec2(pv0.x + 28.0f, pv0.y + 14.0f),
                ImVec2(pv1.x - 28.0f, pv0.y + 84.0f),
                ImVec2(0, 0), ImVec2(1, 1),
                g_mame_unlocked ? IM_COL32(255, 255, 255, 255) : IM_COL32(150, 160, 180, 155));
        }

        ImFont* mf = g_font_mono ? g_font_mono : g_font_body;
        const char* tag1 = "TV GAMES";
        ImVec2 t1s = mf->CalcTextSizeA(10.5f, FLT_MAX, 0.0f, tag1);
        dl->AddText(mf, 10.5f,
            ImVec2(pv0.x + ((pv1.x - pv0.x) - t1s.x) * 0.5f, pv0.y + 92.0f),
            g_mame_unlocked ? IM_COL32(255, 224, 92, 255) : IM_COL32(150, 165, 195, 210), tag1);

        const char* tag2 = g_mame_unlocked ? (g_jak_spd3_exists ? "2004 + SP3" : "UNLOCKED") : "LOCKED";
        ImVec2 t2s = mf->CalcTextSizeA(11.0f, FLT_MAX, 0.0f, tag2);
        dl->AddText(mf, 11.0f,
            ImVec2(pv0.x + ((pv1.x - pv0.x) - t2s.x) * 0.5f, pv1.y - 22.0f),
            g_mame_unlocked ? IM_COL32(115, 245, 165, 255) : IM_COL32(180, 155, 140, 220), tag2);
    }

    ImGui::SetCursorPos(ImVec2(156.0f, 14.0f));
    ImGui::BeginGroup();
    if (g_font_h2) ImGui::PushFont(g_font_h2);
    ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.36f, 1.0f), "BONUS: JAKKS SPIDER-MAN PLUG & PLAY");
    if (g_font_h2) ImGui::PopFont();
    ImGui::SameLine(0.0f, 12.0f);
    if (g_mame_unlocked) {
        draw_badge("UNLOCKED", ImVec4(0.14f, 0.58f, 0.30f, 1.0f), ImVec4(0.95f, 1.0f, 0.96f, 1.0f));
        if (g_jak_spd3_exists) {
            ImGui::SameLine(0.0f, 8.0f);
            draw_badge("SPIDER-MAN 3 READY", ImVec4(0.68f, 0.14f, 0.24f, 1.0f), ImVec4(1.0f, 0.96f, 0.92f, 1.0f));
        }
    } else {
        draw_badge("LOCKED", ImVec4(0.32f, 0.30f, 0.38f, 1.0f), ImVec4(0.84f, 0.86f, 0.92f, 1.0f));
    }

    ImGui::Spacing();
    draw_jakks_minigame_button("JakksModsPopup", 230.0f, 30.0f, false);

    ImGui::SameLine(0.0f, 10.0f);
#ifdef _WIN32
    const char* folder_lbl = "Open extras/minigame Folder";
#else
    const char* folder_lbl = "Open Minigame Data Folder";
#endif
    const float folder_w   = ImGui::CalcTextSize(folder_lbl).x + 28.0f;
    if (ImGui::Button(folder_lbl, ImVec2(folder_w, 30.0f))) {
        std::error_code ec;
        fs::path mg_dir(g_minigame_user_dir.empty() ? g_minigame_dir : g_minigame_user_dir);
        fs::create_directories(mg_dir / "roms", ec);
        fs::create_directories(mg_dir / "cfg", ec);
        fs::create_directories(mg_dir / "nvram", ec);
        open_external_url(mg_dir.make_preferred().string());
    }

    // Row 2: One-click setup browsers for MAME binary and ROM .zip files
#ifdef _WIN32
    const char* mame_lbl   = "Browse for mame.exe";
#else
    const char* mame_lbl   = "Browse for mame";
#endif
    const float mame_w     = ImGui::CalcTextSize(mame_lbl).x + 28.0f;
    if (ImGui::Button(mame_lbl, ImVec2(mame_w, 28.0f))) {
        browse_for_mame_exe();
    }
    if (ImGui::IsItemHovered()) {
#ifdef _WIN32
        ImGui::SetTooltip("Select mame.exe (or official MAME 7-Zip SFX installer) to install into extras/minigame/.");
#else
        ImGui::SetTooltip("Select a portable Linux mame binary (optional if 'mame' is installed via your package manager).");
#endif
    }

    ImGui::SameLine(0.0f, 10.0f);
    const char* browse_lbl = "Browse for .zip file";
    const float browse_w   = ImGui::CalcTextSize(browse_lbl).x + 28.0f;
    if (ImGui::Button(browse_lbl, ImVec2(browse_w, 28.0f))) {
        browse_for_jakks_rom_zip();
    }
    if (ImGui::IsItemHovered()) {
#ifdef _WIN32
        ImGui::SetTooltip("Select jak_spdm.zip (2004) or jak_spd3.zip (Spider-Man 3) to copy it into extras/minigame/roms/.");
#else
        ImGui::SetTooltip("Select jak_spdm.zip (2004) or jak_spd3.zip (Spider-Man 3) to copy it into ~/.local/share/VenomProject/minigame/roms/.");
#endif
    }

    ImGui::Spacing();
    ImGui::PushTextWrapPos(avail_w - 22.0f);
    if (!g_mame_unlocked) {
#ifdef _WIN32
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.42f, 0.96f),
            "Place mame.exe and jak_spdm.zip in extras/minigame/ to unlock.");
#else
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.42f, 0.96f),
            "Install 'mame' (e.g., sudo apt install mame) and place jak_spdm.zip in ~/.local/share/VenomProject/minigame/roms/ to unlock.");
#endif
    } else {
        ImGui::TextColored(ImVec4(0.88f, 0.95f, 0.92f, 0.96f),
            "Ready to launch directly into JAKKS Pacific Spider-Man TV Games via standalone MAME (fullscreen + joystick).");
    }
    ImGui::Spacing();
#ifdef _WIN32
    const char* mame_name_lbl = "mame.exe";
#else
    const char* mame_name_lbl = "mame";
#endif
    ImGui::TextColored(ImVec4(0.68f, 0.76f, 0.90f, 0.92f),
        "Detected: %s [%s]  |  jak_spdm.zip (2004) [%s]  |  jak_spd3.zip (2007, optional) [%s]. "
        "The launcher hides and pauses controller polling while MAME runs, then restores automatically on exit.",
        mame_name_lbl,
        g_mame_exe_exists ? "FOUND" : "MISSING",
        g_jak_spdm_exists ? "FOUND" : "MISSING",
        g_jak_spd3_exists ? "FOUND" : "OPTIONAL");
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
}

static void open_external_url(const std::string& url) {
    if (url.empty()) return;
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    pid_t pid = fork();
    if (pid == 0) {
        const char* argv[] = { "xdg-open", url.c_str(), nullptr };
        execvp("xdg-open", const_cast<char* const*>(argv));
        _exit(127);
    }
#endif
}

static void draw_update_banner(const SpideyUpdateSnapshot& upd, float elapsed, bool& request_exit) {
    if (g_test_update_autodl && upd.state == SpideyUpdateState::UpdateAvailable) {
        g_test_update_autodl = false;
        spidey_updater_start_download_async();
    }
    // Auto-handoff to the verified installer / AppImage once download + SHA-256 verification succeed.
    if (upd.state == SpideyUpdateState::ReadyToInstall && !g_test_update_dryrun && !is_game_running()) {
        std::string apply_err;
        if (spidey_updater_apply_and_relaunch(apply_err)) {
            request_exit = true;
            return;
        } else if (!apply_err.empty()) {
            add_log("[ERROR] Auto-update apply failed: " + apply_err);
            show_toast("Update install failed: " + apply_err, 5.0f);
        }
    }

    const bool show_avail = (upd.state == SpideyUpdateState::UpdateAvailable && !g_update_banner_dismissed);
    const bool show_prog  = (upd.state == SpideyUpdateState::Downloading ||
                             upd.state == SpideyUpdateState::Verifying ||
                             upd.state == SpideyUpdateState::ReadyToInstall ||
                             upd.state == SpideyUpdateState::Installing);
    const bool show_err   = (upd.state == SpideyUpdateState::Error);
    const bool show_avail_collapsed = (upd.state == SpideyUpdateState::UpdateAvailable && g_update_banner_dismissed);

    float avail_w = ImGui::GetContentRegionAvail().x;
    float bar_h   = show_prog ? 76.0f : (show_avail ? 86.0f : 44.0f);

    auto calc_btn_w = [](const char* lbl, float min_w, float pad_x = 24.0f) -> float {
        return std::max(min_w, std::ceil(ImGui::CalcTextSize(lbl).x + pad_x));
    };

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("UpdateBanner", ImVec2(avail_w, bar_h), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        ImVec2 b0 = ImGui::GetWindowPos();
        ImVec2 b1(b0.x + avail_w, b0.y + bar_h);
        float pulse = 0.5f + 0.5f * std::sin(elapsed * 3.2f);
        ImU32 top_c = IM_COL32(10, 17, 32, 226);
        ImU32 bot_c = IM_COL32(6, 11, 22, 236);
        ImU32 bd_c  = IM_COL32(82, 198, 128, 170);
        ImU32 accent = IM_COL32(52, 204, 118, 220);

        if (show_avail || show_prog || show_avail_collapsed) {
            top_c = IM_COL32(28, 22, 54, 236);
            bot_c = IM_COL32(14, 18, 38, 242);
            bd_c  = IM_COL32(255, static_cast<int>(198 + 38 * pulse), 75, 240);
            accent = IM_COL32(255, 206, 66, 255);
        } else if (show_err) {
            top_c = IM_COL32(48, 16, 22, 228);
            bot_c = IM_COL32(28, 10, 15, 238);
            bd_c  = IM_COL32(235, 95, 95, 215);
            accent = IM_COL32(235, 62, 72, 240);
        } else if (upd.state == SpideyUpdateState::Checking) {
            bd_c  = IM_COL32(110, 168, 245, 190);
            accent = IM_COL32(95, 165, 255, 225);
        }
        draw_spidey_studio_panel(ImGui::GetWindowDrawList(), g_assets, b0, b1, top_c, bot_c, bd_c, 1.0f, accent);
    }

    ImGui::SetCursorPos(ImVec2(16.0f, (show_avail || show_prog) ? 10.0f : 11.0f));
    if (show_avail) {
        // Row 1: Badge + Headline (full width, never collides with buttons!)
        char head[160];
        double mb = static_cast<double>(upd.total_bytes) / (1024.0 * 1024.0);
        snprintf(head, sizeof(head), "UPDATE AVAILABLE: v%s  (CURRENT: v%s  |  %.1f MB)",
            upd.latest_version.c_str(), upd.current_version.c_str(), mb);

        draw_badge("NEW", ImVec4(0.84f, 0.14f, 0.20f, 1.0f), ImVec4(1.0f, 0.96f, 0.78f, 1.0f));
        ImGui::SameLine(0.0f, 10.0f);
        if (g_font_h2) ImGui::PushFont(g_font_h2);
        ImGui::TextColored(ImVec4(1.0f, 0.92f, 0.42f, 1.0f), "%s", head);
        if (g_font_h2) ImGui::PopFont();

        // Row 2: Optional update note on left + cleanly measured right-anchored buttons: RELEASE NOTES | UPDATE NOW | LATER
        const float notes_w = calc_btn_w("RELEASE NOTES", 136.0f, 24.0f);
        const float upd_w   = calc_btn_w("UPDATE NOW",    122.0f, 24.0f);
        const float later_w = calc_btn_w("LATER",          88.0f, 24.0f);
        const float gap     = 8.0f;
        const float btns_total_w = notes_w + gap + upd_w + gap + later_w;
        const float rx = std::max(16.0f, avail_w - 16.0f - btns_total_w);

        const float note_max_w = rx - 28.0f;
        if (note_max_w > 180.0f) {
            ImGui::SetCursorPos(ImVec2(16.0f, 52.0f));
            if (g_font_mono) ImGui::PushFont(g_font_mono);
            ImGui::PushClipRect(
                ImVec2(ImGui::GetWindowPos().x + 14.0f, ImGui::GetWindowPos().y + 42.0f),
                ImVec2(ImGui::GetWindowPos().x + rx - 10.0f, ImGui::GetWindowPos().y + bar_h - 4.0f),
                true);
            ImGui::TextColored(ImVec4(0.76f, 0.86f, 0.98f, 0.94f),
                "Optional update - click LATER to keep playing v%s.", upd.current_version.c_str());
            ImGui::PopClipRect();
            if (g_font_mono) ImGui::PopFont();
        }

        ImGui::SetCursorPos(ImVec2(rx, 43.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.20f, 0.36f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.30f, 0.52f, 1.0f));
        if (ImGui::Button("RELEASE NOTES", ImVec2(notes_w, 32.0f))) {
            g_show_release_notes = true;
        }
        ImGui::PopStyleColor(2);

        ImGui::SameLine(0.0f, gap);
        bool game_active = is_game_running();
        ImGui::BeginDisabled(game_active);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.54f, 0.26f, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.68f, 0.34f, 1.0f));
        if (ImGui::Button("UPDATE NOW", ImVec2(upd_w, 32.0f))) {
            g_update_manual_check = true;
            spidey_updater_start_download_async();
        }
        ImGui::PopStyleColor(2);
        ImGui::EndDisabled();
        if (game_active && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Close Spider-Man before installing an update.");
        }

        ImGui::SameLine(0.0f, gap);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.22f, 0.34f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.32f, 0.48f, 1.0f));
        if (ImGui::Button("LATER", ImVec2(later_w, 32.0f))) {
            g_update_banner_dismissed = true;
            show_toast("Skipped for now - you can keep playing v" + upd.current_version, 4.0f);
        }
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Dismiss this banner and keep playing your current version (v%s).", upd.current_version.c_str());
        }
    } else if (show_avail_collapsed) {
        const float btn_w = calc_btn_w("SHOW UPDATE", 128.0f, 24.0f);
        const float rx = std::max(16.0f, avail_w - 16.0f - btn_w);

        draw_badge("NEW", ImVec4(0.84f, 0.14f, 0.20f, 1.0f), ImVec4(1.0f, 0.96f, 0.78f, 1.0f));
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::PushClipRect(
            ImVec2(ImGui::GetWindowPos().x + 14.0f, ImGui::GetWindowPos().y),
            ImVec2(ImGui::GetWindowPos().x + rx - 10.0f, ImGui::GetWindowPos().y + bar_h),
            true);
        ImGui::TextColored(ImVec4(1.0f, 0.92f, 0.42f, 1.0f),
            "Update v%s available - playing current v%s", upd.latest_version.c_str(), upd.current_version.c_str());
        ImGui::PopClipRect();

        ImGui::SetCursorPos(ImVec2(rx, 9.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.54f, 0.26f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.68f, 0.34f, 1.0f));
        if (ImGui::Button("SHOW UPDATE", ImVec2(btn_w, 26.0f))) {
            g_update_banner_dismissed = false;
        }
        ImGui::PopStyleColor(2);
    } else if (show_prog) {
        ImGui::TextColored(ImVec4(1.0f, 0.92f, 0.44f, 1.0f), "%s", upd.status_text.c_str());
        if (upd.state == SpideyUpdateState::ReadyToInstall && g_test_update_dryrun) {
            ImGui::SameLine(0.0f, 12.0f);
            draw_badge(upd.sha256_verified ? "SHA-256 VERIFIED (DRY RUN)" : "DOWNLOADED (DRY RUN)",
                ImVec4(0.10f, 0.48f, 0.24f, 0.98f), ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        }

        const float cancel_w = calc_btn_w("CANCEL", 96.0f, 24.0f);
        ImGui::SetCursorPos(ImVec2(16.0f, 36.0f));
        float bar_w = avail_w - 32.0f - cancel_w - 10.0f;
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.90f, 0.20f, 0.26f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.08f, 0.11f, 0.20f, 0.95f));
        ImGui::ProgressBar(upd.progress, ImVec2(std::max(120.0f, bar_w), 24.0f));
        ImGui::PopStyleColor(2);

        ImGui::SameLine(0.0f, 10.0f);
        if (upd.state == SpideyUpdateState::Downloading) {
            if (ImGui::Button("CANCEL", ImVec2(cancel_w, 24.0f))) {
                spidey_updater_cancel();
            }
        } else if (upd.state == SpideyUpdateState::ReadyToInstall && g_test_update_dryrun) {
            if (ImGui::Button("DISMISS", ImVec2(cancel_w, 24.0f))) {
                g_update_banner_dismissed = true;
            }
        }
    } else if (show_err) {
        const float gh_w = calc_btn_w("OPEN GITHUB", 118.0f, 22.0f);
        const float re_w = calc_btn_w("RETRY",        76.0f, 22.0f);
        const float rx = std::max(16.0f, avail_w - 16.0f - gh_w - 8.0f - re_w);

        draw_badge(g_update_manual_check ? "UPDATE ERROR" : "OFFLINE",
            ImVec4(0.72f, 0.14f, 0.18f, 1.0f), ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::PushClipRect(
            ImVec2(ImGui::GetWindowPos().x + 14.0f, ImGui::GetWindowPos().y),
            ImVec2(ImGui::GetWindowPos().x + rx - 10.0f, ImGui::GetWindowPos().y + bar_h),
            true);
        if (g_update_manual_check) {
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.72f, 1.0f), "%s",
                upd.error_text.empty() ? upd.status_text.c_str() : upd.error_text.c_str());
        } else {
            ImGui::TextColored(ImVec4(0.92f, 0.78f, 0.78f, 0.96f),
                "v%s  -  Unable to check GitHub for updates (offline)", upd.current_version.c_str());
        }
        ImGui::PopClipRect();

        ImGui::SetCursorPos(ImVec2(rx, 9.0f));
        if (ImGui::Button("RETRY", ImVec2(re_w, 26.0f))) {
            g_update_manual_check = true;
            spidey_updater_check_async();
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (ImGui::Button("OPEN GITHUB", ImVec2(gh_w, 26.0f))) {
            open_external_url(upd.release_url.empty()
                ? (std::string("https://github.com/") + VENOM_GITHUB_REPO + "/releases/latest")
                : upd.release_url);
        }
    } else if (upd.state == SpideyUpdateState::Checking) {
        draw_badge("CHECKING", ImVec4(0.14f, 0.34f, 0.68f, 1.0f), ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextColored(ImVec4(0.76f, 0.88f, 1.0f, 1.0f),
            "v%s  -  Checking GitHub Releases for updates...", upd.current_version.c_str());
    } else {
        const char* auto_lbl = g_bcfg.auto_check_updates ? "AUTO-CHECK: ON" : "AUTO-CHECK: OFF";
        if (g_font_mono) ImGui::PushFont(g_font_mono);
        const ImVec2 asz = ImGui::CalcTextSize(auto_lbl);
        if (g_font_mono) ImGui::PopFont();
        const float rx = std::max(16.0f, avail_w - 18.0f - asz.x);

        draw_badge("CURRENT", ImVec4(0.10f, 0.50f, 0.28f, 1.0f), ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::PushClipRect(
            ImVec2(ImGui::GetWindowPos().x + 14.0f, ImGui::GetWindowPos().y),
            ImVec2(ImGui::GetWindowPos().x + rx - 12.0f, ImGui::GetWindowPos().y + bar_h),
            true);
        ImGui::TextColored(ImVec4(0.78f, 0.96f, 0.84f, 1.0f),
            "Your launcher and game version are current (v%s)", upd.current_version.c_str());
        ImGui::PopClipRect();

        if (rx > 220.0f) {
            if (g_font_mono) ImGui::PushFont(g_font_mono);
            ImGui::SetCursorPos(ImVec2(rx, std::round((bar_h - asz.y) * 0.5f)));
            ImGui::TextColored(ImVec4(0.56f, 0.80f, 0.98f, 0.88f), "%s", auto_lbl);
            if (g_font_mono) ImGui::PopFont();
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::Spacing();
}

static void draw_release_notes_modal(const SpideyUpdateSnapshot& upd) {
    if (g_show_release_notes) {
        ImGui::OpenPopup("UpdateReleaseNotesModal");
        g_show_release_notes = false;
    }
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(720.0f, 470.0f), ImGuiCond_Appearing);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.05f, 0.07f, 0.14f, 0.98f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.95f, 0.76f, 0.28f, 0.90f));
    if (ImGui::BeginPopupModal("UpdateReleaseNotesModal", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        if (g_font_h2) ImGui::PushFont(g_font_h2);
        ImGui::TextColored(ImVec4(1.0f, 0.90f, 0.36f, 1.0f), "VENOMPROJECT v%s - RELEASE NOTES", upd.latest_version.c_str());
        if (g_font_h2) ImGui::PopFont();

        double mb = static_cast<double>(upd.total_bytes) / (1024.0 * 1024.0);
        ImGui::TextColored(ImVec4(0.66f, 0.80f, 0.96f, 1.0f),
            "Installed: v%s   ->   Latest: v%s   |   Package: %s (%.1f MB)",
            upd.current_version.c_str(), upd.latest_version.c_str(), upd.asset_name.c_str(), mb);
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::BeginChild("NotesScroll", ImVec2(0.0f, 326.0f), true);
        if (upd.release_notes.empty()) {
            ImGui::TextWrapped("No release notes were provided for this release.");
        } else {
            ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x - 8.0f);
            ImGui::TextUnformatted(upd.release_notes.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndChild();

        ImGui::Spacing();
        bool can_dl = (upd.state == SpideyUpdateState::UpdateAvailable && !is_game_running());
        ImGui::BeginDisabled(!can_dl);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.54f, 0.26f, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.68f, 0.34f, 1.0f));
        if (ImGui::Button("UPDATE NOW", ImVec2(170.0f, 34.0f))) {
            g_update_manual_check = true;
            g_update_banner_dismissed = false;
            spidey_updater_start_download_async();
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(2);
        ImGui::EndDisabled();

        ImGui::SameLine(0.0f, 10.0f);
        if (ImGui::Button("LATER", ImVec2(118.0f, 34.0f))) {
            g_update_banner_dismissed = true;
            ImGui::CloseCurrentPopup();
        }

        ImGui::SameLine(0.0f, 10.0f);
        if (ImGui::Button("OPEN ON GITHUB", ImVec2(176.0f, 34.0f))) {
            open_external_url(upd.release_url);
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR lpCmdLine, int) {
    char* fakeArgv[2] = { const_cast<char*>("SpideyLauncher.exe"), lpCmdLine ? lpCmdLine : const_cast<char*>("") };
    int fakeArgc = (lpCmdLine && lpCmdLine[0]) ? 2 : 1;
    spidey_buglog_init("SpideyLauncher", fakeArgc, fakeArgv, true);
    spidey_buglog_install_crash_handlers();
    spidey_buglog_dump_system_info();
    spidey_buglog_dump_file("spidey_settings.json", kSettingsPath.c_str());

    const char* test_update_ver = nullptr;
    if (lpCmdLine) {
        const char* p = std::strstr(lpCmdLine, "--page=");
        if (p) g_active_tab = std::clamp(std::atoi(p + 7), 0, 5);
        if (std::strstr(lpCmdLine, "--test-update-autodl")) {
            test_update_ver = "0.0.1";
            g_test_update_dryrun = true;
            g_test_update_autodl = true;
            g_update_manual_check = true;
        } else if (std::strstr(lpCmdLine, "--test-update-dryrun")) {
            test_update_ver = "0.0.1";
            g_test_update_dryrun = true;
            g_update_manual_check = true;
        } else if (std::strstr(lpCmdLine, "--test-update")) {
            test_update_ver = "0.0.1";
            g_update_manual_check = true;
        }
    }

    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER | SDL_INIT_HAPTIC) != 0) {
        spidey_buglog_write(SPIDEY_LOG_ERROR, "SDL", "Launcher SDL_Init FAILED: %s", SDL_GetError());
        spidey_buglog_shutdown("Launcher aborted: SDL_Init failed");
        return 1;
    }
    NFD_Init();

    spidey_input_init();
    load_build_cfg();
    load_game_settings();
    refresh_environment_status();
    spidey_updater_init(test_update_ver);
    // Automatically check GitHub Releases on startup when enabled (updates are always optional; never forced).
    if (g_bcfg.auto_check_updates || test_update_ver != nullptr) {
        spidey_updater_check_async();
    }

    SDL_Window* win = SDL_CreateWindow(
        "Spider-Man (2000) HD  |  Recompiled Studio Launcher",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        1280, 820,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE
    );
    g_main_win = win;
    spidey_input_set_window(win);
    SDL_SetWindowMinimumSize(win, 1060, 680);
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) return 2;
    g_ren_ptr = ren;
    load_background_texture(ren, g_bcfg.bg_image_path);
    g_assets.load_all(ren, kGameUiDir);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    // 100% Authentic In-Game Spider-Man (2000) N64 Bitmap Fonts (ZERO Windows system fonts!)
    bool ok_ui   = g_spidey_ui_font_data.load_mempak(kGameUiDir);
    bool ok_evil = g_spidey_evil_font_data.load_evil(kGameUiDir);
    if (ok_ui) {
        g_font_body = AddSpideyBitmapFont(io.Fonts, &g_spidey_ui_font_data, 12.5f, "SpideyMempakUI");
        g_font_mono = AddSpideyBitmapFont(io.Fonts, &g_spidey_ui_font_data, 11.5f, "SpideyMempakLog");
    }
    if (!g_font_body) g_font_body = io.Fonts->AddFontDefault();
    if (ok_evil) {
        g_font_h2    = AddSpideyBitmapFont(io.Fonts, &g_spidey_evil_font_data, 18.0f, "SpideyEvilH2");
        g_font_title = AddSpideyBitmapFont(io.Fonts, &g_spidey_evil_font_data, 29.0f, "SpideyEvilTitle");
    } else if (ok_ui) {
        g_font_h2    = AddSpideyBitmapFont(io.Fonts, &g_spidey_ui_font_data, 16.0f, "SpideyUIH2");
        g_font_title = AddSpideyBitmapFont(io.Fonts, &g_spidey_ui_font_data, 24.0f, "SpideyUITitle");
    }

    apply_spidey_launcher_theme();
    ImGui_ImplSDL2_InitForSDLRenderer(win, ren);
    ImGui_ImplSDLRenderer2_Init(ren);

    add_log("[OK] Spider-Man (2000) HD Studio Launcher initialized (100% In-Game N64 UI Assets).");
    add_log("[OK] Settings synchronized with spidey_settings.json (AMD FSR 4.1.2 ML + 16x + RTGI).");

    static bool s_launcher_running = true;
    s_launcher_running = true;
    spidey_input_set_callbacks(
        []() { s_launcher_running = false; },
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        [](SDL_Event* ev) -> bool {
            if (!ev) return false;
            ImGui_ImplSDL2_ProcessEvent(ev);
            if (ev->type == SDL_QUIT) s_launcher_running = false;
            if (ev->type == SDL_KEYDOWN && ev->key.keysym.sym == SDLK_ESCAPE && spidey_input_is_remapping(nullptr, nullptr)) {
                spidey_input_cancel_remap();
            }
            return false;
        }
    );

    Uint64 start_ticks = SDL_GetPerformanceCounter();
    Uint64 freq = SDL_GetPerformanceFrequency();
    fs::file_time_type last_settings_mtime{};
    bool has_settings_mtime = false;
    {
        std::error_code ec;
        if (fs::exists(kSettingsPath, ec)) {
            last_settings_mtime = fs::last_write_time(kSettingsPath, ec);
            has_settings_mtime = !ec;
        }
    }
    float settings_poll_accum = 0.0f;
    float minigame_poll_accum = 0.0f;
    float update_poll_accum = 0.0f;
    bool  prev_game_running = false;

    while (s_launcher_running) {
        // Handle completion of background MAME 7-Zip SFX extraction.
        if (g_mame_extract_done.exchange(false)) {
            if (g_mame_extract_thread.joinable()) {
                g_mame_extract_thread.join();
            }
            refresh_minigame_status();
            if (g_mame_extract_ok.load()) {
                if (!g_mame_pending_rom.empty()) {
                    std::string rom = g_mame_pending_rom;
                    std::string ttl = g_mame_pending_title;
                    g_mame_pending_rom.clear();
                    g_mame_pending_title.clear();
                    launch_jakks_minigame(rom.c_str(), ttl.c_str());
                } else if (g_mame_unlocked) {
                    show_toast("MAME extracted cleanly - JAKKS Plug & Play unlocked!", 4.0f);
                } else {
                    show_toast("MAME extracted! Now browse for jak_spdm.zip to unlock.", 4.0f);
                }
            } else {
                g_mame_pending_rom.clear();
                g_mame_pending_title.clear();
                show_toast("MAME extraction failed - check Bug Log for details.", 4.5f);
            }
        }

        // Restore and refocus the launcher window as soon as standalone MAME exits.
        if (g_mame_just_exited.exchange(false)) {
            if (g_mame_wait_thread.joinable()) {
                g_mame_wait_thread.join();
            }
            SDL_ShowWindow(win);
            SDL_RestoreWindow(win);
            SDL_RaiseWindow(win);
            SDL_SetWindowInputFocus(win);
            refresh_minigame_status();
            uint32_t mcode = g_mame_exit_code.load();
            char mbuf[192];
            snprintf(mbuf, sizeof(mbuf), "[MINIGAME] %s exited (code=%u). Restored launcher.",
                g_mame_active_title.c_str(), static_cast<unsigned>(mcode));
            add_log(mbuf);
            show_toast("Returned from " + g_mame_active_title, 3.0f);
        }

        // While MAME is running, pause launcher controller polling and skip rendering so MAME
        // has exclusive gamepad/CPU access, while keeping the Win32/SDL quit queue responsive.
        if (g_mame_running.load()) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) {
                    s_launcher_running = false;
                }
            }
            SDL_Delay(50);
            continue;
        }

        spidey_input_poll();
        if (spidey_input_consume_remap_completed()) {
            g_gs.controller = spidey_input_get_config();
            save_game_settings("Controller binding updated & saved!");
            std::error_code ec;
            last_settings_mtime = fs::last_write_time(kSettingsPath, ec);
            has_settings_mtime = !ec;
        }
        // Enable controller navigation when not capturing a remap button
        if (spidey_input_is_remapping(nullptr, nullptr)) {
            io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
        } else {
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        }

        // Periodic automatic background update check (optional - only notifies, never forces an install).
        const bool cur_game_running = is_game_running();
        update_poll_accum += io.DeltaTime;
        if (g_bcfg.auto_check_updates && !cur_game_running) {
            SpideyUpdateSnapshot us_bg = spidey_updater_get_snapshot();
            const bool returned_from_game = (prev_game_running && !cur_game_running);
            const float retry_interval = (us_bg.state == SpideyUpdateState::Error) ? 45.0f : 300.0f;
            if ((us_bg.state == SpideyUpdateState::Idle || us_bg.state == SpideyUpdateState::UpToDate || us_bg.state == SpideyUpdateState::Error) &&
                (returned_from_game || update_poll_accum >= retry_interval)) {
                update_poll_accum = 0.0f;
                spidey_updater_check_async();
            }
        }
        prev_game_running = cur_game_running;

        // Keep launcher synchronized live if settings are toggled in-game via [F2]
        settings_poll_accum += io.DeltaTime;
        if (settings_poll_accum >= 0.5f) {
            settings_poll_accum = 0.0f;
            std::error_code ec;
            if (fs::exists(kSettingsPath, ec)) {
                auto cur_mt = fs::last_write_time(kSettingsPath, ec);
                if (!ec && (!has_settings_mtime || cur_mt != last_settings_mtime)) {
                    last_settings_mtime = cur_mt;
                    has_settings_mtime = true;
                    load_game_settings();
                }
            }
        }
        // Re-check extras/minigame files once per second so dropping mame.exe + ROM unlocks live
        minigame_poll_accum += io.DeltaTime;
        if (minigame_poll_accum >= 1.0f) {
            minigame_poll_accum = 0.0f;
            refresh_minigame_status();
        }
        SpideyControllerStatus pad_st = spidey_input_get_status();

        float elapsed = static_cast<float>(SDL_GetPerformanceCounter() - start_ticks) / static_cast<float>(freq);
        if (g_toast_timer > 0.0f) g_toast_timer = std::max(0.0f, g_toast_timer - io.DeltaTime);

        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        ImDrawList* bg_dl = ImGui::GetBackgroundDrawList();
        draw_animated_web_backdrop(bg_dl, ImVec2(0, 0), io.DisplaySize, elapsed, io.MousePos, g_active_tab == TAB_HOME);

        const float nav_w  = 244.0f;
        const float dock_h = 82.0f;

        // LEFT NAVIGATION RAIL (Sleek Studio Sidebar with Authentic Spider-Man Assets!)
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(nav_w, io.DisplaySize.y - dock_h));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 14.0f));
        ImGui::Begin("NavRail", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar);

        ImDrawList* rdl = ImGui::GetWindowDrawList();
        // Clean obsidian sidebar backdrop with crisp right vertical hairline + subtle top metallic frame
        rdl->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), ImVec2(nav_w, io.DisplaySize.y - dock_h),
            IM_COL32(7, 10, 22, 224), IM_COL32(9, 13, 28, 212),
            IM_COL32(6, 9, 19, 232),  IM_COL32(7, 10, 22, 238));
        rdl->AddLine(ImVec2(nav_w - 1.0f, 0.0f), ImVec2(nav_w - 1.0f, io.DisplaySize.y - dock_h), IM_COL32(130, 160, 225, 78), 1.0f);

        // Single prominent Spider-Man (2000) Banner Logo in the sidebar header
        if (g_assets.spiderban.valid()) {
            ImVec2 lp0(22.0f, 16.0f);
            ImVec2 lp1(nav_w - 22.0f, 80.0f);
            rdl->AddImage(g_assets.spiderban.id(), lp0, lp1);
        }
        ImFont* mf_nav = g_font_mono ? g_font_mono : g_font_body;
        const char* ver_str = "VENOMPROJECT  V" VENOM_APP_VERSION;
        ImVec2 vsz = mf_nav->CalcTextSizeA(10.0f, FLT_MAX, 0.0f, ver_str);
        rdl->AddText(mf_nav, 10.0f, ImVec2((nav_w - vsz.x) * 0.5f, 86.0f), IM_COL32(145, 175, 225, 195), ver_str);
        rdl->AddRectFilledMultiColor(ImVec2(18.0f, 106.0f), ImVec2(nav_w - 18.0f, 108.0f),
            IM_COL32(230, 42, 54, 0), IM_COL32(230, 42, 54, 215),
            IM_COL32(230, 42, 54, 215), IM_COL32(230, 42, 54, 0));

        SpideyUpdateSnapshot upd_snap = spidey_updater_get_snapshot();
        if (upd_snap.state == SpideyUpdateState::UpdateAvailable && g_update_banner_dismissed) {
            ImGui::SetCursorPos(ImVec2(24.0f, 114.0f));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.14f, 0.20f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.92f, 0.20f, 0.28f, 1.0f));
            char ubtn[64];
            snprintf(ubtn, sizeof(ubtn), "UPDATE AVAILABLE: v%s", upd_snap.latest_version.c_str());
            if (ImGui::Button(ubtn, ImVec2(nav_w - 48.0f, 24.0f))) {
                g_update_banner_dismissed = false;
            }
            ImGui::PopStyleColor(2);
            ImGui::SetCursorPos(ImVec2(14.0f, 144.0f));
        } else {
            ImGui::SetCursorPos(ImVec2(14.0f, 122.0f));
        }

        struct NavItem { int tab; const char* label; const char* sub; const SpideySprite* icon; };
        const NavItem navs[] = {
            { TAB_HOME,       "HOME & PLAY",       "PROFILES & STATUS",  &g_assets.spideyhbar },
            { TAB_GRAPHICS,   "FSR 4.1.2 + 16X",   "UPSCALER & RTGI",    &g_assets.icon_2099 },
            { TAB_CONTROLLER, "CONTROLS",          "LIVE TEST & REMAP",  &g_assets.abutton },
            { TAB_MODS,       "MODS",              "VENOM & EXTRAS",     &g_assets.venomhbar },
            { TAB_ROM,        "ROM SETUP",         "SELECT YOUR ROM",    &g_assets.icon_armor },
            { TAB_HOTKEYS,    "HOTKEYS & BG",      "PATHS & VENOM BG",   &g_assets.webcart }
        };
        for (const auto& n : navs) {
            bool active = (g_active_tab == n.tab);
            ImVec2 np0 = ImGui::GetCursorScreenPos();
            float bw_nav = nav_w - 28.0f;
            float bh_nav = 54.0f;
            ImVec2 np1(np0.x + bw_nav, np0.y + bh_nav);
            ImGui::PushID(n.tab);
            if (ImGui::InvisibleButton("##navbtn", ImVec2(bw_nav, bh_nav))) {
                g_active_tab = n.tab;
                refresh_environment_status();
            }
            bool hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            if (active) {
                draw_spidey_studio_panel(rdl, g_assets, np0, np1,
                    IM_COL32(138, 22, 34, 225), IM_COL32(82, 12, 22, 238),
                    IM_COL32(255, 200, 125, 245), 0.90f, 0);
                // Crisp glowing crimson left indicator bar
                rdl->AddRectFilled(ImVec2(np0.x + 2.0f, np0.y + 8.0f), ImVec2(np0.x + 6.0f, np1.y - 8.0f), IM_COL32(255, 215, 95, 255), 2.0f);
            } else {
                ImU32 bg = hov ? IM_COL32(24, 36, 64, 195) : IM_COL32(12, 17, 34, 105);
                ImU32 bd = hov ? IM_COL32(135, 175, 240, 150) : IM_COL32(95, 120, 175, 45);
                rdl->AddRectFilled(np0, np1, bg, 6.0f);
                rdl->AddRect(np0, np1, bd, 6.0f, 0, 1.0f);
            }

            if (n.icon && n.icon->valid()) {
                rdl->AddImage(n.icon->id(), ImVec2(np0.x + 12.0f, np0.y + 10.0f), ImVec2(np0.x + 44.0f, np0.y + 44.0f));
            }
            rdl->AddText(g_font_body, 12.5f, ImVec2(np0.x + 54.0f, np0.y + 12.0f),
                active ? IM_COL32(255, 238, 120, 255) : IM_COL32(242, 246, 255, 245), n.label);
            rdl->AddText(mf_nav, 10.0f, ImVec2(np0.x + 54.0f, np0.y + 31.0f),
                active ? IM_COL32(255, 200, 190, 230) : IM_COL32(140, 170, 215, 200), n.sub);
            ImGui::PopID();
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
        }

        // Sleek Sidebar Footer (Animated In-Game Loading Gear + Gamepad + WASAPI Status)
        float fy = io.DisplaySize.y - dock_h - 86.0f;
        ImVec2 fp0(12.0f, fy);
        ImVec2 fp1(nav_w - 12.0f, io.DisplaySize.y - dock_h - 12.0f);
        rdl->AddRectFilled(fp0, fp1, IM_COL32(9, 13, 26, 195), 6.0f);
        rdl->AddRect(fp0, fp1, IM_COL32(120, 150, 215, 70), 6.0f, 0, 1.0f);
        const SpideySprite& spin = g_assets.loading[static_cast<int>(elapsed * 4.5f) % 3];
        if (spin.valid()) {
            rdl->AddImage(spin.id(), ImVec2(fp0.x + 10.0f, fp0.y + 19.0f), ImVec2(fp0.x + 44.0f, fp0.y + 53.0f));
        }
        rdl->AddText(g_font_body, 11.5f, ImVec2(fp0.x + 52.0f, fp0.y + 13.0f),
            pad_st.connected ? IM_COL32(90, 240, 130, 255) : IM_COL32(185, 205, 235, 235),
            pad_st.connected ? "GAMEPAD ONLINE" : "KEYBOARD MODE");
        rdl->AddText(mf_nav, 10.0f, ImVec2(fp0.x + 52.0f, fp0.y + 31.0f), IM_COL32(130, 180, 235, 215), "RT64 + FSR 4.1.2");
        rdl->AddText(mf_nav, 10.0f, ImVec2(fp0.x + 52.0f, fp0.y + 47.0f), IM_COL32(120, 220, 170, 210), "WASAPI DSP 48KHZ");

        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();

        // MAIN CONTENT CANVAS
        ImGui::SetNextWindowPos(ImVec2(nav_w, 0));
        ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x - nav_w, io.DisplaySize.y - dock_h));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
        ImGui::Begin("ContentCanvas", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);

        bool updater_req_exit = false;
        draw_update_banner(upd_snap, elapsed, updater_req_exit);
        if (updater_req_exit) {
            s_launcher_running = false;
        }
        draw_release_notes_modal(upd_snap);

        switch (g_active_tab) {
            case TAB_HOME:       draw_page_home(elapsed, pad_st); break;
            case TAB_GRAPHICS:   draw_page_graphics(); break;
            case TAB_CONTROLLER: draw_page_controller(pad_st); break;
            case TAB_MODS:       draw_page_mods(); break;
            case TAB_ROM:        draw_page_rom_setup(); break;
            case TAB_HOTKEYS:    draw_page_hotkeys(); break;
        }
        ImGui::End();
        ImGui::PopStyleColor();

        // PERSISTENT BOTTOM LAUNCH DOCK (Zero-Collision Right-Anchored Controls + Studio Polish!)
        ImGui::SetNextWindowPos(ImVec2(0, io.DisplaySize.y - dock_h));
        ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, dock_h));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("LaunchDock", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar);

        ImDrawList* ddl = ImGui::GetWindowDrawList();
        const float dy0 = io.DisplaySize.y - dock_h;
        const float dy1 = io.DisplaySize.y;
        // Sleek obsidian dock bar with top crimson-to-indigo accent line
        ddl->AddRectFilledMultiColor(ImVec2(0.0f, dy0), ImVec2(io.DisplaySize.x, dy1),
            IM_COL32(7, 10, 22, 238), IM_COL32(9, 13, 28, 238),
            IM_COL32(5, 7, 16, 248),  IM_COL32(6, 9, 19, 248));
        ddl->AddRectFilledMultiColor(ImVec2(0.0f, dy0), ImVec2(io.DisplaySize.x, dy0 + 2.0f),
            IM_COL32(115, 145, 220, 120), IM_COL32(235, 44, 56, 215),
            IM_COL32(235, 44, 56, 215),   IM_COL32(115, 145, 220, 120));

        // Exact right-aligned geometry so NOTHING EVER COLLIDES at any window width!
        const float play_w    = 256.0f;
        const float play_h    = 52.0f;
        const float play_x    = io.DisplaySize.x - play_w - 18.0f;
        const float fs_btn_w  = 156.0f;
        const float fs_btn_x  = play_x - fs_btn_w - 10.0f;
        const float ws_btn_w  = 148.0f;
        const float ws_btn_x  = fs_btn_x - ws_btn_w - 10.0f;
        const float log_btn_w = 96.0f;
        const float log_btn_x = ws_btn_x - log_btn_w - 10.0f;

        // Left: Authentic Spider-Man Compass + Strictly Clipped Active Pipeline Summary
        draw_spidey_compass(ddl, g_assets, ImVec2(18.0f, dy0 + 19.0f), 82.0f, 44.0f);

        int dw = 0, dh = 0, dvram = 0;
        describe_resolution(g_gs.res_scale, g_gs.aspect_mode, dw, dh, dvram);
        std::string scale_short = (g_gs.res_scale <= 0)
            ? "AUTO"
            : (std::to_string(g_gs.res_scale) + "X " + std::to_string(dw) + "X" + std::to_string(dh));
        const char* up_short[] = { "FSR 1.0", "LANCZOS-2", "LINEAR+CAS", "CRISP", "FSR 4.1.2" };
        const char* fg_short[] = { "30 FPS", "60 FPS", "120 FPS", "180 FPS", "240 FPS", "AUTO HZ" };

        char active_line[160];
        snprintf(active_line, sizeof(active_line), "%s | %s | %s | %s%s",
            scale_short.c_str(),
            (g_gs.aspect_mode == 1) ? "16:9" : "4:3",
            up_short[std::clamp(g_gs.screen_upscaler, 0, 4)],
            fg_short[std::clamp(g_gs.frame_gen_mode, 0, 5)],
            g_gs.ray_tracing ? " | RTGI" : "");

        ddl->PushClipRect(ImVec2(110.0f, dy0 + 8.0f), ImVec2(log_btn_x - 16.0f, dy1 - 8.0f), true);
        ddl->AddText(g_font_body, 12.5f, ImVec2(112.0f, dy0 + 21.0f), IM_COL32(255, 236, 128, 255), active_line);
        if (g_toast_timer > 0.0f) {
            int ta = static_cast<int>(std::clamp(g_toast_timer, 0.0f, 1.0f) * 255.0f);
            std::string tmsg = ">> " + g_toast_msg;
            ddl->AddText(mf_nav, 11.0f, ImVec2(112.0f, dy0 + 44.0f), IM_COL32(95, 248, 145, ta), tmsg.c_str());
        } else {
            ddl->AddText(mf_nav, 10.5f, ImVec2(112.0f, dy0 + 44.0f), IM_COL32(148, 170, 205, 210),
                "SYNCED WITH IN-GAME [F2] MENU  (SPIDEY_SETTINGS.JSON)");
        }
        ddl->PopClipRect();

        // Utility Button 1: BUG LOG
        ImGui::SetCursorPos(ImVec2(log_btn_x, 22.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.10f, 0.14f, 0.24f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.25f, 0.42f, 1.00f));
        if (ImGui::Button("BUG LOG", ImVec2(log_btn_w, 38.0f))) {
            ShellExecuteA(nullptr, "open", spidey_buglog_get_path(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Open %s\nAttach this file when reporting bugs or crashes!", spidey_buglog_get_path());
        }

        // Utility Button 2: Clean 16:9 WIDESCREEN Toggle Pill
        ImGui::SetCursorPos(ImVec2(ws_btn_x, 22.0f));
        bool ws_on = (g_gs.aspect_mode == 1);
        ImGui::PushStyleColor(ImGuiCol_Button, ws_on ? ImVec4(0.14f, 0.34f, 0.62f, 0.96f) : ImVec4(0.10f, 0.14f, 0.24f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ws_on ? ImVec4(0.20f, 0.46f, 0.78f, 1.0f) : ImVec4(0.18f, 0.25f, 0.42f, 1.0f));
        if (ImGui::Button(ws_on ? "16:9 WIDE: ON" : "4:3 CLASSIC", ImVec2(ws_btn_w, 38.0f))) {
            g_gs.aspect_mode = ws_on ? 0 : 1;
            save_game_settings(g_gs.aspect_mode == 1 ? "16:9 Widescreen Mode ON" : "4:3 Original N64 Mode ON");
        }
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Toggle True 16:9 Widescreen Expand vs 4:3 Original N64\n(Also toggleable live in-game via [F2])");
        }

        // Utility Button 3: Clean FULLSCREEN Toggle Pill
        ImGui::SetCursorPos(ImVec2(fs_btn_x, 22.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, g_gs.fullscreen ? ImVec4(0.13f, 0.42f, 0.24f, 0.96f) : ImVec4(0.10f, 0.14f, 0.24f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, g_gs.fullscreen ? ImVec4(0.17f, 0.54f, 0.30f, 1.0f) : ImVec4(0.18f, 0.25f, 0.42f, 1.0f));
        if (ImGui::Button(g_gs.fullscreen ? "FULLSCREEN: ON" : "WINDOWED MODE", ImVec2(fs_btn_w, 38.0f))) {
            g_gs.fullscreen = !g_gs.fullscreen;
            save_game_settings(g_gs.fullscreen ? "Fullscreen Mode ON" : "Windowed Mode ON");
        }
        ImGui::PopStyleColor(2);

        // Hero Primary CTA: PLAY SPIDER-MAN
        ImGui::SetCursorPos(ImVec2(play_x, 15.0f));
        float pulse = 0.5f + 0.5f * std::sin(elapsed * 2.8f);
        bool running_now = is_game_running();
        ImGui::BeginDisabled(g_busy.load());
        ImVec2 pb0 = ImGui::GetCursorScreenPos();
        ImVec2 pb1(pb0.x + play_w, pb0.y + play_h);
        if (ImGui::InvisibleButton("##PlaySpideyHD", ImVec2(play_w, play_h))) {
            launch_game_now();
        }
        bool phov = ImGui::IsItemHovered();
        if (phov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

        ImU32 ptop = running_now
            ? IM_COL32(28, 152, 82, 245)
            : IM_COL32(static_cast<int>(210 + 28 * pulse + (phov ? 17 : 0)), 26, 38, 250);
        ImU32 pbot = running_now
            ? IM_COL32(16, 98, 52, 250)
            : IM_COL32(static_cast<int>(148 + 20 * pulse + (phov ? 18 : 0)), 14, 24, 255);
        draw_spidey_studio_panel(ddl, g_assets, pb0, pb1, ptop, pbot,
            phov ? IM_COL32(255, 232, 130, 255) : IM_COL32(255, 200, 110, 240), 1.05f, 0);

        if (g_assets.webcart_flame.valid()) {
            ddl->AddImage(g_assets.webcart_flame.id(), ImVec2(pb0.x + 14.0f, pb0.y + 11.0f), ImVec2(pb0.x + 48.0f, pb0.y + 41.0f));
        }
        const char* play_txt = running_now ? "GAME RUNNING" : "PLAY SPIDER-MAN";
        ImFont* pf = g_font_h2 ? g_font_h2 : g_font_body;
        ImVec2 pts = pf->CalcTextSizeA(18.5f, FLT_MAX, 0.0f, play_txt);
        draw_text_shadow(ddl, pf, 18.5f,
            ImVec2(pb0.x + 54.0f + (play_w - 64.0f - pts.x) * 0.5f, pb0.y + (play_h - pts.y) * 0.5f),
            IM_COL32(255, 250, 228, 255), play_txt, 1.5f);
        ImGui::EndDisabled();

        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();

        ImGui::Render();
        SDL_SetRenderDrawColor(ren, 8, 11, 20, 255);
        SDL_RenderClear(ren);
        if (g_bg_tex && g_bg_w > 0 && g_bg_h > 0) {
            int rw_win = 0, rh_win = 0;
            SDL_GetRendererOutputSize(ren, &rw_win, &rh_win);
            float win_aspect = static_cast<float>(rw_win) / std::max(1.0f, static_cast<float>(rh_win));
            float img_aspect = static_cast<float>(g_bg_w) / std::max(1.0f, static_cast<float>(g_bg_h));
            SDL_Rect src_rc{ 0, 0, g_bg_w, g_bg_h };
            if (img_aspect > win_aspect) {
                int crop_w = static_cast<int>(g_bg_h * win_aspect);
                src_rc.x = (g_bg_w - crop_w) / 2;
                src_rc.w = crop_w;
            } else {
                int crop_h = static_cast<int>(g_bg_w / win_aspect);
                src_rc.y = (g_bg_h - crop_h) / 2;
                src_rc.h = crop_h;
            }
            SDL_RenderCopy(ren, g_bg_tex, &src_rc, nullptr);
        }
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), ren);
        SDL_RenderPresent(ren);
    }

    g_assets.destroy_all();
    if (g_bg_tex) { SDL_DestroyTexture(g_bg_tex); g_bg_tex = nullptr; }

    if (g_mame_extract_thread.joinable()) {
        if (g_mame_extracting.load()) g_mame_extract_thread.detach();
        else                          g_mame_extract_thread.join();
    }
    if (g_mame_wait_thread.joinable()) {
        if (g_mame_running.load()) g_mame_wait_thread.detach();
        else                       g_mame_wait_thread.join();
    }
    if (g_game_proc) CloseHandle(g_game_proc);
    g_main_win = nullptr;
    spidey_updater_shutdown();
    spidey_input_shutdown();
    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    NFD_Quit();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    spidey_buglog_shutdown("Launcher closed cleanly by user");
    return 0;
}
