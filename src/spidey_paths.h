#pragma once

// ============================================================================
// Portable Executable-Relative Path Resolver for Spider-Man (2000) HD Recomp
// Works seamlessly both in a portable Release folder (SpideyLauncher.exe +
// SpideyHDRecomp.exe + assets/ + Spider-Man (USA).z64 in the same directory)
// and in a CMake development build tree (build/Release/ -> ../../).
// ============================================================================

#include <windows.h>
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
        char buf[MAX_PATH * 2]{};
        DWORD len = GetModuleFileNameA(nullptr, buf, sizeof(buf) - 1);
        std::filesystem::path p = (len > 0) ? std::filesystem::path(buf).parent_path() : std::filesystem::current_path();
        s_dir = spidey_normalize_slashes(p.string());
    }
    return s_dir;
}

inline const std::string& spidey_root_dir() {
    static std::string s_root;
    if (s_root.empty()) {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path exe = fs::path(spidey_exe_dir());

        // 1. Portable Release layout: assets/ or ROM sits right next to the .exe
        if (fs::exists(exe / "assets" / "game_ui", ec) ||
            fs::exists(exe / "Spider-Man (USA).z64", ec)) {
            s_root = spidey_normalize_slashes(exe.string());
        } else {
            // 2. CMake build/Release/ layout: repo root is two levels up
            fs::path up2 = fs::weakly_canonical(exe / ".." / "..", ec);
            if (!ec && (fs::exists(up2 / "assets" / "game_ui", ec) ||
                        fs::exists(up2 / "CMakeLists.txt", ec))) {
                s_root = spidey_normalize_slashes(up2.string());
            } else {
                // 3. Single-level build/ or fallback to exe dir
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
    return s_root;
}

inline std::string spidey_path(const char* rel) {
    if (!rel || !rel[0]) return spidey_root_dir();
    return spidey_root_dir() + "/" + rel;
}

inline std::string spidey_find_game_exe() {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path same_dir = fs::path(spidey_exe_dir()) / "SpideyHDRecomp.exe";
    if (fs::exists(same_dir, ec)) return spidey_normalize_slashes(same_dir.string());
    fs::path build_rel = fs::path(spidey_root_dir()) / "build" / "Release" / "SpideyHDRecomp.exe";
    if (fs::exists(build_rel, ec)) return spidey_normalize_slashes(build_rel.string());
    return spidey_normalize_slashes(same_dir.string());
}

inline std::string spidey_find_rom_path() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const std::string dirs[2] = { spidey_root_dir(), spidey_exe_dir() };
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
    return spidey_path("Spider-Man (USA).z64");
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
