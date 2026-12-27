#pragma once

// ============================================================================
// Portable Cross-Platform Path Resolver for Spider-Man (2000) HD Recomp
// - Windows: portable Release folder (SpideyLauncher.exe + SpideyHDRecomp.exe
//   + assets/ + Spider-Man (USA).z64) or CMake build/Release/ -> ../../
// - Linux / AppImage: separates read-only bundled assets (AppDir / repo root)
//   from writable user data (~/.local/share/VenomProject when running inside
//   an AppImage or read-only directory, or repo/exe dir when writable).
// ============================================================================

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdlib>
#include <limits.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

inline std::string spidey_normalize_slashes(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    while (s.size() > 3 && s.back() == '/') s.pop_back();
    return s;
}

inline const std::string& spidey_exe_dir() {
    static std::string s_dir;
    if (s_dir.empty()) {
#ifdef _WIN32
        char buf[MAX_PATH * 2]{};
        DWORD len = GetModuleFileNameA(nullptr, buf, sizeof(buf) - 1);
        std::filesystem::path p = (len > 0) ? std::filesystem::path(buf).parent_path() : std::filesystem::current_path();
        s_dir = spidey_normalize_slashes(p.string());
#else
        char buf[PATH_MAX]{};
        ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (len > 0) {
            buf[len] = '\0';
            s_dir = spidey_normalize_slashes(std::filesystem::path(buf).parent_path().string());
        } else {
            s_dir = spidey_normalize_slashes(std::filesystem::current_path().string());
        }
#endif
    }
    return s_dir;
}

inline const std::string& spidey_root_dir() {
    static std::string s_root;
    if (s_root.empty()) {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path exe = fs::path(spidey_exe_dir());

        // 1. Portable Release layout: assets/ or ROM sits right next to the executable
        if (fs::exists(exe / "assets" / "game_ui", ec) ||
            fs::exists(exe / "assets" / "launcher_bg.jpg", ec) ||
            fs::exists(exe / "Spider-Man (USA).z64", ec)) {
            s_root = spidey_normalize_slashes(exe.string());
        } else {
            // 2. AppImage / FHS layout: <AppDir>/usr/bin/<exe> -> <AppDir>/usr/share/VenomProject
            fs::path appdir_share = fs::weakly_canonical(exe / ".." / "share" / "VenomProject", ec);
            if (!ec && (fs::exists(appdir_share / "assets" / "game_ui", ec) ||
                        fs::exists(appdir_share / "decompressed_rdram.bin", ec))) {
                s_root = spidey_normalize_slashes(appdir_share.string());
            } else {
                // 3. CMake build/Release/ layout: repo root is two levels up
                fs::path up2 = fs::weakly_canonical(exe / ".." / "..", ec);
                if (!ec && (fs::exists(up2 / "assets" / "game_ui", ec) ||
                            fs::exists(up2 / "CMakeLists.txt", ec))) {
                    s_root = spidey_normalize_slashes(up2.string());
                } else {
                    // 4. Single-level build/ or fallback to exe dir
                    fs::path up1 = fs::weakly_canonical(exe / "..", ec);
                    if (!ec && (fs::exists(up1 / "assets" / "game_ui", ec) ||
                                fs::exists(up1 / "CMakeLists.txt", ec))) {
                        s_root = spidey_normalize_slashes(up1.string());
                    } else {
                        s_root = spidey_normalize_slashes(exe.string());
                    }
                }
            }
        }
    }
    return s_root;
}

// Writable directory for saves, settings, logs, texture packs, and copied ROMs.
// On Windows (and writable Linux dev/portable dirs) this matches spidey_root_dir().
// Inside a read-only AppImage or system install on Linux, this resolves to
// $XDG_DATA_HOME/VenomProject (or ~/.local/share/VenomProject).
inline const std::string& spidey_data_dir() {
    static std::string s_data;
    if (s_data.empty()) {
#ifdef _WIN32
        s_data = spidey_root_dir();
#else
        namespace fs = std::filesystem;
        std::error_code ec;
        const char* appimage = std::getenv("APPIMAGE");
        const std::string& root = spidey_root_dir();
        bool root_writable = (!appimage || !appimage[0]) && (access(root.c_str(), W_OK) == 0);
        if (root_writable) {
            s_data = root;
        } else {
            const char* xdg = std::getenv("XDG_DATA_HOME");
            const char* home = std::getenv("HOME");
            fs::path base;
            if (xdg && xdg[0]) {
                base = fs::path(xdg) / "VenomProject";
            } else if (home && home[0]) {
                base = fs::path(home) / ".local" / "share" / "VenomProject";
            } else {
                base = fs::temp_directory_path(ec) / "VenomProject";
            }
            fs::create_directories(base, ec);
            s_data = spidey_normalize_slashes(base.string());
        }
#endif
    }
    return s_data;
}

// Read-only bundled asset resolver: checks user data dir first (for overrides),
// then falls back to the bundled root/AppDir share directory.
inline std::string spidey_asset_path(const char* rel) {
    if (!rel || !rel[0]) return spidey_root_dir();
#ifdef _WIN32
    return spidey_root_dir() + "/" + rel;
#else
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path user_p = fs::path(spidey_data_dir()) / rel;
    if (fs::exists(user_p, ec)) return spidey_normalize_slashes(user_p.string());
    fs::path root_p = fs::path(spidey_root_dir()) / rel;
    if (fs::exists(root_p, ec)) return spidey_normalize_slashes(root_p.string());
    fs::path exe_p = fs::path(spidey_exe_dir()) / rel;
    if (fs::exists(exe_p, ec)) return spidey_normalize_slashes(exe_p.string());
    return spidey_normalize_slashes(root_p.string());
#endif
}

// General path helper: read-only assets (assets/, decompressed_rdram.bin) resolve
// through spidey_asset_path(), while writable user data (settings, saves, logs,
// config/, textures/, ROMs) always resolves in spidey_data_dir().
inline std::string spidey_path(const char* rel) {
    if (!rel || !rel[0]) return spidey_data_dir();
#ifdef _WIN32
    return spidey_root_dir() + "/" + rel;
#else
    std::string r(rel);
    if (r.rfind("assets", 0) == 0 || r == "decompressed_rdram.bin" || r == "spidey_syms_mapped.txt") {
        return spidey_asset_path(rel);
    }
    return spidey_data_dir() + "/" + r;
#endif
}

inline std::string spidey_find_game_exe() {
    namespace fs = std::filesystem;
    std::error_code ec;
#ifdef _WIN32
    const char* exe_name = "SpideyHDRecomp.exe";
#else
    const char* exe_name = "SpideyHDRecomp";
#endif
    fs::path same_dir = fs::path(spidey_exe_dir()) / exe_name;
    if (fs::exists(same_dir, ec)) return spidey_normalize_slashes(same_dir.string());
    fs::path build_rel = fs::path(spidey_root_dir()) / "build" / "Release" / exe_name;
    if (fs::exists(build_rel, ec)) return spidey_normalize_slashes(build_rel.string());
    fs::path build_flat = fs::path(spidey_root_dir()) / "build" / exe_name;
    if (fs::exists(build_flat, ec)) return spidey_normalize_slashes(build_flat.string());
    return spidey_normalize_slashes(same_dir.string());
}

inline std::string spidey_find_rom_path() {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<std::string> dirs;
    dirs.push_back(spidey_data_dir());
    if (spidey_root_dir() != spidey_data_dir()) dirs.push_back(spidey_root_dir());
    if (spidey_exe_dir() != spidey_root_dir() && spidey_exe_dir() != spidey_data_dir()) {
        dirs.push_back(spidey_exe_dir());
    }
#ifndef _WIN32
    if (const char* appimg = std::getenv("APPIMAGE"); appimg && appimg[0]) {
        std::string app_parent = spidey_normalize_slashes(fs::path(appimg).parent_path().string());
        if (!app_parent.empty()) dirs.push_back(app_parent);
    }
#endif
    for (const auto& d : dirs) {
        fs::path exact = fs::path(d) / "Spider-Man (USA).z64";
        if (fs::exists(exact, ec)) return spidey_normalize_slashes(exact.string());
    }
    for (const auto& d : dirs) {
        if (!fs::exists(d, ec) || !fs::is_directory(d, ec)) continue;
        for (const auto& entry : fs::directory_iterator(d, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)tolower(c); });
            if (ext != ".z64" && ext != ".v64" && ext != ".n64") continue;
            std::string fn = entry.path().filename().string();
            if (fn.find("Uncompressed") != std::string::npos || fn == "spidey_usa.z64") continue;
            return spidey_normalize_slashes(entry.path().string());
        }
    }
    return spidey_data_dir() + "/Spider-Man (USA).z64";
}

inline bool spidey_load_rom_bytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) return false;
    std::streamsize sz = in.tellg();
    if (sz < 0x40) return false;
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(out.data()), sz)) {
        out.clear();
        return false;
    }
    // Auto-normalize .v64 (byte-swapped) and .n64 (little-endian) to big-endian .z64
    if (out[0] == 0x37 && out[1] == 0x80) {
        for (size_t i = 0; i + 1 < out.size(); i += 2) std::swap(out[i], out[i + 1]);
    } else if (out[0] == 0x40 && out[1] == 0x12) {
        for (size_t i = 0; i + 3 < out.size(); i += 4) {
            std::swap(out[i], out[i + 3]);
            std::swap(out[i + 1], out[i + 2]);
        }
    }
    return true;
}
