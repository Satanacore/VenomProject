#include "spidey_updater.h"
#include "spidey_version.h"
#include "spidey_paths.h"
#include "spidey_bug_logger.h"

#include <json/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

// ============================================================================
// Pure C++17 FIPS 180-4 SHA-256 (zero external crypto dependencies)
// ============================================================================
class Sha256 {
public:
    Sha256() { reset(); }

    void reset() {
        m_state[0] = 0x6a09e667u; m_state[1] = 0xbb67ae85u;
        m_state[2] = 0x3c6ef372u; m_state[3] = 0xa54ff53au;
        m_state[4] = 0x510e527fu; m_state[5] = 0x9b05688cu;
        m_state[6] = 0x1f83d9abu; m_state[7] = 0x5be0cd19u;
        m_bitlen = 0;
        m_buflen = 0;
    }

    void update(const uint8_t* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            m_buf[m_buflen++] = data[i];
            if (m_buflen == 64) {
                transform(m_buf);
                m_bitlen += 512;
                m_buflen = 0;
            }
        }
    }

    std::string final_hex_upper() {
        uint64_t total_bits = m_bitlen + static_cast<uint64_t>(m_buflen) * 8ull;
        m_buf[m_buflen++] = 0x80u;
        if (m_buflen > 56) {
            while (m_buflen < 64) m_buf[m_buflen++] = 0;
            transform(m_buf);
            m_buflen = 0;
        }
        while (m_buflen < 56) m_buf[m_buflen++] = 0;
        for (int i = 7; i >= 0; --i) {
            m_buf[56 + (7 - i)] = static_cast<uint8_t>((total_bits >> (i * 8)) & 0xFFu);
        }
        transform(m_buf);

        static const char kHex[] = "0123456789ABCDEF";
        std::string out;
        out.reserve(64);
        for (int i = 0; i < 8; ++i) {
            for (int shift = 28; shift >= 0; shift -= 4) {
                out.push_back(kHex[(m_state[i] >> shift) & 0xFu]);
            }
        }
        return out;
    }

private:
    static inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

    void transform(const uint8_t block[64]) {
        static constexpr uint32_t k[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
        };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   (static_cast<uint32_t>(block[i * 4 + 3]));
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = m_state[0], b = m_state[1], c = m_state[2], d = m_state[3];
        uint32_t e = m_state[4], f = m_state[5], g = m_state[6], h = m_state[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = h + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            h = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        m_state[0] += a; m_state[1] += b; m_state[2] += c; m_state[3] += d;
        m_state[4] += e; m_state[5] += f; m_state[6] += g; m_state[7] += h;
    }

    uint32_t m_state[8]{};
    uint64_t m_bitlen = 0;
    uint8_t  m_buf[64]{};
    size_t   m_buflen = 0;
};

static std::string compute_file_sha256_upper(const fs::path& p, std::string& out_err) {
    std::ifstream in(p, std::ios::binary);
    if (!in.is_open()) {
        out_err = "Could not open downloaded file for SHA-256 verification.";
        return "";
    }
    Sha256 hasher;
    std::vector<uint8_t> buf(65536);
    while (in.good()) {
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        std::streamsize n = in.gcount();
        if (n > 0) hasher.update(buf.data(), static_cast<size_t>(n));
    }
    if (in.bad()) {
        out_err = "I/O error while reading downloaded file for SHA-256 verification.";
        return "";
    }
    return hasher.final_hex_upper();
}

static std::string to_lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

static std::string to_upper_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

static std::string strip_leading_v(std::string v) {
    while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front()))) v.erase(v.begin());
    if (!v.empty() && (v.front() == 'v' || v.front() == 'V')) v.erase(v.begin());
    while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
    return v;
}

static std::array<int, 3> parse_semver(const std::string& raw) {
    std::string s = strip_leading_v(raw);
    auto dash = s.find_first_of("-+");
    if (dash != std::string::npos) s = s.substr(0, dash);
    std::array<int, 3> nums{ 0, 0, 0 };
    size_t pos = 0;
    for (int i = 0; i < 3 && pos < s.size(); ++i) {
        size_t dot = s.find('.', pos);
        std::string part = (dot == std::string::npos) ? s.substr(pos) : s.substr(pos, dot - pos);
        try { nums[i] = std::stoi(part); } catch (...) { nums[i] = 0; }
        if (dot == std::string::npos) break;
        pos = dot + 1;
    }
    return nums;
}

// Returns >0 if latest > current, 0 if equal, <0 if latest < current.
static int compare_semver(const std::string& latest, const std::string& current) {
    auto a = parse_semver(latest);
    auto b = parse_semver(current);
    for (int i = 0; i < 3; ++i) {
        if (a[i] != b[i]) return (a[i] > b[i]) ? 1 : -1;
    }
    return 0;
}

static std::string parse_sha256_manifest_for_file(const std::string& manifest, const std::string& filename) {
    std::string target_low = to_lower_ascii(filename);
    std::istringstream iss(manifest);
    std::string line;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
        if (line.size() < 65) continue;
        std::string hash = line.substr(0, 64);
        bool hex_ok = true;
        for (char c : hash) {
            if (!std::isxdigit(static_cast<unsigned char>(c))) { hex_ok = false; break; }
        }
        if (!hex_ok) continue;
        std::string rest = line.substr(64);
        size_t start = rest.find_first_not_of(" \t*");
        if (start == std::string::npos) continue;
        std::string entry = rest.substr(start);
        auto slash = entry.find_last_of("/\\");
        if (slash != std::string::npos) entry = entry.substr(slash + 1);
        if (to_lower_ascii(entry) == target_low) {
            return to_upper_ascii(hash);
        }
    }
    return "";
}

// ============================================================================
// Platform HTTP Helpers
// ============================================================================
#ifdef _WIN32

static std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

struct WinHttpGuard {
    HINTERNET h = nullptr;
    ~WinHttpGuard() { if (h) WinHttpCloseHandle(h); }
};

static bool winhttp_open_request(
    const std::string& url,
    WinHttpGuard& session,
    WinHttpGuard& connect,
    WinHttpGuard& request,
    std::string& out_err)
{
    std::wstring wurl = utf8_to_wide(url);
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        out_err = "Invalid update URL.";
        return false;
    }

    std::wstring ua = utf8_to_wide(std::string("VenomProject-Launcher/") + VENOM_APP_VERSION);
    session.h = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) {
        session.h = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!session.h) {
        out_err = "WinHTTP initialization failed.";
        return false;
    }

    WinHttpSetTimeouts(session.h, 8000, 10000, 15000, 30000);
    DWORD sec_protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &sec_protos, sizeof(sec_protos))) {
        sec_protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &sec_protos, sizeof(sec_protos));
    }

    connect.h = WinHttpConnect(session.h, host, uc.nPort, 0);
    if (!connect.h) {
        out_err = "Could not connect to GitHub.";
        return false;
    }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    request.h = WinHttpOpenRequest(connect.h, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!request.h) {
        out_err = "Could not open HTTP request.";
        return false;
    }

    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

    const wchar_t* hdrs = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
    if (!WinHttpSendRequest(request.h, hdrs, static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        out_err = "Network request failed (offline or blocked).";
        return false;
    }
    if (!WinHttpReceiveResponse(request.h, nullptr)) {
        out_err = "No response received from GitHub.";
        return false;
    }

    DWORD status = 0;
    DWORD status_sz = sizeof(status);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) {
        out_err = "GitHub returned HTTP " + std::to_string(status) + ".";
        return false;
    }
    return true;
}

static bool http_get_text(const std::string& url, std::string& out_body, std::string& out_err) {
    WinHttpGuard session, connect, request;
    if (!winhttp_open_request(url, session, connect, request, out_err)) return false;

    out_body.clear();
    std::vector<char> chunk(16384);
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request.h, &avail)) {
            out_err = "Error reading HTTP response.";
            return false;
        }
        if (avail == 0) break;
        DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(chunk.size()));
        DWORD got = 0;
        if (!WinHttpReadData(request.h, chunk.data(), to_read, &got)) {
            out_err = "Error streaming HTTP response.";
            return false;
        }
        if (got == 0) break;
        out_body.append(chunk.data(), got);
        if (out_body.size() > 4 * 1024 * 1024) break;
    }
    return true;
}

template <typename ProgressFn>
static bool http_download_file(
    const std::string& url,
    const fs::path& dst,
    uint64_t expected_size,
    std::atomic<bool>& cancel_flag,
    ProgressFn on_progress,
    std::string& out_err)
{
    WinHttpGuard session, connect, request;
    if (!winhttp_open_request(url, session, connect, request, out_err)) return false;

    uint64_t total = expected_size;
    wchar_t cl_buf[64]{};
    DWORD cl_sz = sizeof(cl_buf);
    if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                            cl_buf, &cl_sz, WINHTTP_NO_HEADER_INDEX)) {
        try {
            uint64_t parsed = std::stoull(cl_buf);
            if (parsed > 0) total = parsed;
        } catch (...) {}
    }

    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    std::ofstream out(dst, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        out_err = "Could not create temporary download file.";
        return false;
    }

    std::vector<char> buf(65536);
    uint64_t done = 0;
    on_progress(0, total);
    for (;;) {
        if (cancel_flag.load()) {
            out.close();
            fs::remove(dst, ec);
            out_err = "Download cancelled.";
            return false;
        }
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request.h, &avail)) {
            out.close();
            fs::remove(dst, ec);
            out_err = "Network error while downloading update.";
            return false;
        }
        if (avail == 0) break;
        DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(buf.size()));
        DWORD got = 0;
        if (!WinHttpReadData(request.h, buf.data(), to_read, &got)) {
            out.close();
            fs::remove(dst, ec);
            out_err = "Failed reading update data from GitHub.";
            return false;
        }
        if (got == 0) break;
        out.write(buf.data(), static_cast<std::streamsize>(got));
        if (!out.good()) {
            out.close();
            fs::remove(dst, ec);
            out_err = "Disk write failed while saving update.";
            return false;
        }
        done += got;
        on_progress(done, total);
    }
    out.close();
    if (done == 0) {
        fs::remove(dst, ec);
        out_err = "Downloaded update file was empty.";
        return false;
    }
    on_progress(done, total > 0 ? total : done);
    return true;
}

#else // Linux POSIX (uses system curl via safe fork/execvp without shell interpolation)

static bool http_get_text(const std::string& url, std::string& out_body, std::string& out_err) {
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        out_err = "Failed to create pipe for HTTP fetch.";
        return false;
    }
    std::string ua = std::string("VenomProject-Launcher/") + VENOM_APP_VERSION;
    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        const char* argv[] = {
            "curl", "-fsSL", "--connect-timeout", "8", "--max-time", "20",
            "-H", "Accept: application/vnd.github+json",
            "-A", ua.c_str(),
            url.c_str(), nullptr
        };
        execvp("curl", const_cast<char* const*>(argv));
        _exit(127);
    }
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        out_err = "Failed to fork curl for update check.";
        return false;
    }
    close(pipefd[1]);
    out_body.clear();
    char buf[8192];
    for (;;) {
        ssize_t n = read(pipefd[0], buf, sizeof(buf));
        if (n > 0) {
            out_body.append(buf, static_cast<size_t>(n));
            if (out_body.size() > 4 * 1024 * 1024) break;
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
            out_err = "curl is required on Linux for automatic updates.";
        } else {
            out_err = "Could not reach GitHub Releases (offline or rate-limited).";
        }
        return false;
    }
    return true;
}

template <typename ProgressFn>
static bool http_download_file(
    const std::string& url,
    const fs::path& dst,
    uint64_t expected_size,
    std::atomic<bool>& cancel_flag,
    ProgressFn on_progress,
    std::string& out_err)
{
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    fs::remove(dst, ec);

    std::string ua = std::string("VenomProject-Launcher/") + VENOM_APP_VERSION;
    std::string dst_str = dst.string();
    pid_t pid = fork();
    if (pid == 0) {
        const char* argv[] = {
            "curl", "-fsSL", "--connect-timeout", "10",
            "-A", ua.c_str(),
            "-o", dst_str.c_str(),
            url.c_str(), nullptr
        };
        execvp("curl", const_cast<char* const*>(argv));
        _exit(127);
    }
    if (pid < 0) {
        out_err = "Failed to start curl download process.";
        return false;
    }

    on_progress(0, expected_size);
    int status = 0;
    for (;;) {
        if (cancel_flag.load()) {
            kill(pid, SIGTERM);
            waitpid(pid, &status, 0);
            fs::remove(dst, ec);
            out_err = "Download cancelled.";
            return false;
        }
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        if (r < 0) break;
        uint64_t sz = fs::exists(dst, ec) ? static_cast<uint64_t>(fs::file_size(dst, ec)) : 0;
        on_progress(sz, expected_size);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
    }

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fs::remove(dst, ec);
        out_err = "Failed to download update via curl.";
        return false;
    }
    uint64_t final_sz = fs::exists(dst, ec) ? static_cast<uint64_t>(fs::file_size(dst, ec)) : 0;
    if (final_sz == 0) {
        fs::remove(dst, ec);
        out_err = "Downloaded update file was empty.";
        return false;
    }
    on_progress(final_sz, expected_size > 0 ? expected_size : final_sz);
    return true;
}

#endif

// ============================================================================
// Updater State
// ============================================================================
struct UpdaterContext {
    std::mutex           mtx;
    SpideyUpdateSnapshot snap;
    std::string          asset_url;
    std::string          checksum_url;
    std::string          expected_sha256;
    fs::path             downloaded_path;
    std::atomic<bool>    cancel{ false };
    std::atomic<bool>    shutting_down{ false };
    std::thread          worker;
};

static UpdaterContext g_upd;

static void join_worker_if_needed() {
    if (g_upd.worker.joinable()) {
        g_upd.worker.join();
    }
}

static fs::path update_staging_dir() {
#ifdef _WIN32
    char tmp[MAX_PATH * 2]{};
    DWORD n = GetTempPathA(static_cast<DWORD>(sizeof(tmp)), tmp);
    fs::path base = (n > 0) ? fs::path(tmp) : fs::path(spidey_root_dir());
    return base / "VenomProjectUpdate";
#else
    return fs::path(spidey_path("updates"));
#endif
}

} // namespace

void spidey_updater_init(const char* override_current_version) {
    std::lock_guard<std::mutex> lk(g_upd.mtx);
    g_upd.shutting_down.store(false);
    g_upd.cancel.store(false);
    g_upd.snap = SpideyUpdateSnapshot{};
    g_upd.snap.current_version = (override_current_version && override_current_version[0])
        ? strip_leading_v(override_current_version)
        : std::string(VENOM_APP_VERSION);
    g_upd.snap.state = SpideyUpdateState::Idle;
    g_upd.snap.status_text = "Current version: v" + g_upd.snap.current_version;
}

void spidey_updater_shutdown() {
    g_upd.shutting_down.store(true);
    g_upd.cancel.store(true);
    join_worker_if_needed();
}

SpideyUpdateSnapshot spidey_updater_get_snapshot() {
    std::lock_guard<std::mutex> lk(g_upd.mtx);
    return g_upd.snap;
}

void spidey_updater_cancel() {
    g_upd.cancel.store(true);
}

void spidey_updater_check_async() {
    {
        std::lock_guard<std::mutex> lk(g_upd.mtx);
        if (g_upd.snap.state == SpideyUpdateState::Checking ||
            g_upd.snap.state == SpideyUpdateState::Downloading ||
            g_upd.snap.state == SpideyUpdateState::Verifying ||
            g_upd.snap.state == SpideyUpdateState::Installing) {
            return;
        }
        g_upd.snap.state = SpideyUpdateState::Checking;
        g_upd.snap.status_text = "Checking GitHub for updates...";
        g_upd.snap.error_text.clear();
    }
    join_worker_if_needed();
    g_upd.cancel.store(false);

    g_upd.worker = std::thread([]() {
        std::string cur_ver;
        {
            std::lock_guard<std::mutex> lk(g_upd.mtx);
            cur_ver = g_upd.snap.current_version;
        }

        const std::string api_url = std::string("https://api.github.com/repos/") + VENOM_GITHUB_REPO + "/releases/latest";
        std::string body, err;
        if (!http_get_text(api_url, body, err)) {
            if (g_upd.shutting_down.load()) return;
            spidey_buglog_write(SPIDEY_LOG_WARN, "UPDATER", "Update check failed: %s", err.c_str());
            std::lock_guard<std::mutex> lk(g_upd.mtx);
            g_upd.snap.state = SpideyUpdateState::Error;
            g_upd.snap.error_text = err;
            g_upd.snap.status_text = "Update check failed";
            return;
        }

        try {
            auto j = nlohmann::json::parse(body);
            std::string tag = j.value("tag_name", "");
            std::string latest_ver = strip_leading_v(tag);
            std::string rel_name = j.value("name", tag);
            std::string rel_notes = j.value("body", "");
            std::string rel_url = j.value("html_url", std::string("https://github.com/") + VENOM_GITHUB_REPO + "/releases/latest");

            if (latest_ver.empty()) {
                throw std::runtime_error("Latest release tag was empty.");
            }

            std::string picked_name, picked_url, picked_sha_url;
            uint64_t picked_size = 0;

            if (j.contains("assets") && j["assets"].is_array()) {
                for (const auto& a : j["assets"]) {
                    std::string aname = a.value("name", "");
                    std::string aurl  = a.value("browser_download_url", "");
                    uint64_t    asz   = a.value("size", 0ull);
                    std::string low   = to_lower_ascii(aname);
#ifdef _WIN32
                    if (low.size() > 4 && low.substr(low.size() - 4) == ".exe") {
                        if (picked_url.empty() || low.find("setup") != std::string::npos) {
                            picked_name = aname;
                            picked_url  = aurl;
                            picked_size = asz;
                        }
                    } else if (low.find("sha256") != std::string::npos && low.find("linux") == std::string::npos) {
                        picked_sha_url = aurl;
                    }
#else
                    if (low.size() > 9 && low.substr(low.size() - 9) == ".appimage") {
                        picked_name = aname;
                        picked_url  = aurl;
                        picked_size = asz;
                    } else if (low.find("sha256") != std::string::npos && low.find("linux") != std::string::npos) {
                        picked_sha_url = aurl;
                    }
#endif
                }
            }

            if (g_upd.shutting_down.load()) return;

            int cmp = compare_semver(latest_ver, cur_ver);
            std::lock_guard<std::mutex> lk(g_upd.mtx);
            g_upd.snap.latest_version = latest_ver;
            g_upd.snap.release_name   = rel_name;
            g_upd.snap.release_notes  = rel_notes;
            g_upd.snap.release_url    = rel_url;
            g_upd.snap.asset_name     = picked_name;
            g_upd.snap.total_bytes    = picked_size;
            g_upd.snap.downloaded_bytes = 0;
            g_upd.snap.progress       = 0.0f;
            g_upd.snap.sha256_verified = false;
            g_upd.asset_url           = picked_url;
            g_upd.checksum_url        = picked_sha_url;
            g_upd.expected_sha256.clear();

            if (cmp > 0 && !picked_url.empty()) {
                g_upd.snap.state = SpideyUpdateState::UpdateAvailable;
                g_upd.snap.status_text = "Update available: v" + latest_ver;
                spidey_buglog_write(SPIDEY_LOG_INFO, "UPDATER",
                    "Update available: v%s -> v%s (asset=%s, size=%llu)",
                    cur_ver.c_str(), latest_ver.c_str(), picked_name.c_str(),
                    static_cast<unsigned long long>(picked_size));
            } else {
                g_upd.snap.state = SpideyUpdateState::UpToDate;
                g_upd.snap.status_text = "Up to date (v" + cur_ver + ")";
                spidey_buglog_write(SPIDEY_LOG_INFO, "UPDATER",
                    "Launcher is up to date (current=v%s, latest=v%s)",
                    cur_ver.c_str(), latest_ver.c_str());
            }
        } catch (const std::exception& ex) {
            if (g_upd.shutting_down.load()) return;
            spidey_buglog_write(SPIDEY_LOG_WARN, "UPDATER", "Failed parsing GitHub release JSON: %s", ex.what());
            std::lock_guard<std::mutex> lk(g_upd.mtx);
            g_upd.snap.state = SpideyUpdateState::Error;
            g_upd.snap.error_text = std::string("Invalid release metadata: ") + ex.what();
            g_upd.snap.status_text = "Update check failed";
        }
    });
}

void spidey_updater_start_download_async() {
    std::string url, sha_url, asset_name, latest_ver;
    uint64_t expected_size = 0;
    {
        std::lock_guard<std::mutex> lk(g_upd.mtx);
        if (g_upd.snap.state != SpideyUpdateState::UpdateAvailable &&
            g_upd.snap.state != SpideyUpdateState::Error) {
            return;
        }
        if (g_upd.asset_url.empty() || g_upd.snap.asset_name.empty()) {
            g_upd.snap.state = SpideyUpdateState::Error;
            g_upd.snap.error_text = "No downloadable package found for this platform.";
            return;
        }
        url           = g_upd.asset_url;
        sha_url       = g_upd.checksum_url;
        asset_name    = g_upd.snap.asset_name;
        latest_ver    = g_upd.snap.latest_version;
        expected_size = g_upd.snap.total_bytes;

        g_upd.snap.state = SpideyUpdateState::Downloading;
        g_upd.snap.downloaded_bytes = 0;
        g_upd.snap.progress = 0.0f;
        g_upd.snap.sha256_verified = false;
        g_upd.snap.error_text.clear();
        g_upd.snap.status_text = "Downloading " + asset_name + "...";
    }
    join_worker_if_needed();
    g_upd.cancel.store(false);

    g_upd.worker = std::thread([url, sha_url, asset_name, latest_ver, expected_size]() {
        // 1. Fetch optional SHA256SUMS manifest first so we can verify integrity after download.
        std::string expected_sha;
        if (!sha_url.empty()) {
            std::string manifest_body, manifest_err;
            if (http_get_text(sha_url, manifest_body, manifest_err)) {
                expected_sha = parse_sha256_manifest_for_file(manifest_body, asset_name);
                if (!expected_sha.empty()) {
                    spidey_buglog_write(SPIDEY_LOG_INFO, "UPDATER", "Loaded expected SHA-256 for %s: %s",
                        asset_name.c_str(), expected_sha.c_str());
                }
            }
        }

        fs::path stage_dir = update_staging_dir();
        std::error_code ec;
        fs::create_directories(stage_dir, ec);
        fs::path dst = stage_dir / asset_name;
        fs::path part = stage_dir / (asset_name + ".part");
        fs::remove(part, ec);

        std::string err;
        bool ok = http_download_file(url, part, expected_size, g_upd.cancel,
            [&](uint64_t done, uint64_t total) {
                std::lock_guard<std::mutex> lk(g_upd.mtx);
                g_upd.snap.downloaded_bytes = done;
                if (total > 0) {
                    g_upd.snap.total_bytes = total;
                    g_upd.snap.progress = std::clamp(static_cast<float>(done) / static_cast<float>(total), 0.0f, 1.0f);
                }
                double mb_done = static_cast<double>(done) / (1024.0 * 1024.0);
                double mb_tot  = static_cast<double>(total > 0 ? total : done) / (1024.0 * 1024.0);
                char sb[160];
                snprintf(sb, sizeof(sb), "Downloading v%s... %.1f / %.1f MB (%.0f%%)",
                    latest_ver.c_str(), mb_done, mb_tot, g_upd.snap.progress * 100.0f);
                g_upd.snap.status_text = sb;
            }, err);

        if (!ok) {
            if (g_upd.shutting_down.load()) return;
            std::lock_guard<std::mutex> lk(g_upd.mtx);
            if (g_upd.cancel.load()) {
                g_upd.snap.state = SpideyUpdateState::UpdateAvailable;
                g_upd.snap.status_text = "Update available: v" + latest_ver;
                g_upd.snap.error_text.clear();
            } else {
                spidey_buglog_write(SPIDEY_LOG_ERROR, "UPDATER", "Download failed: %s", err.c_str());
                g_upd.snap.state = SpideyUpdateState::Error;
                g_upd.snap.error_text = err;
                g_upd.snap.status_text = "Update download failed";
            }
            return;
        }

        // 2. Verify SHA-256 checksum
        {
            std::lock_guard<std::mutex> lk(g_upd.mtx);
            g_upd.snap.state = SpideyUpdateState::Verifying;
            g_upd.snap.progress = 1.0f;
            g_upd.snap.status_text = "Verifying SHA-256 checksum...";
        }

        std::string actual_sha = compute_file_sha256_upper(part, err);
        if (actual_sha.empty()) {
            fs::remove(part, ec);
            std::lock_guard<std::mutex> lk(g_upd.mtx);
            g_upd.snap.state = SpideyUpdateState::Error;
            g_upd.snap.error_text = err;
            g_upd.snap.status_text = "Verification failed";
            return;
        }

        if (!expected_sha.empty() && actual_sha != expected_sha) {
            fs::remove(part, ec);
            spidey_buglog_write(SPIDEY_LOG_ERROR, "UPDATER",
                "SHA-256 MISMATCH for %s! expected=%s actual=%s",
                asset_name.c_str(), expected_sha.c_str(), actual_sha.c_str());
            std::lock_guard<std::mutex> lk(g_upd.mtx);
            g_upd.snap.state = SpideyUpdateState::Error;
            g_upd.snap.error_text = "SHA-256 checksum mismatch! Update aborted for safety.";
            g_upd.snap.status_text = "Checksum verification failed";
            return;
        }

        fs::remove(dst, ec);
        fs::rename(part, dst, ec);
        if (ec) {
            fs::copy_file(part, dst, fs::copy_options::overwrite_existing, ec);
            fs::remove(part, ec);
        }

        spidey_buglog_write(SPIDEY_LOG_INFO, "UPDATER",
            "Update v%s downloaded & verified (%s, SHA-256=%s)",
            latest_ver.c_str(), dst.string().c_str(), actual_sha.c_str());

        std::lock_guard<std::mutex> lk(g_upd.mtx);
        g_upd.downloaded_path = dst;
        g_upd.expected_sha256 = actual_sha;
        g_upd.snap.sha256_verified = !expected_sha.empty();
        g_upd.snap.state = SpideyUpdateState::ReadyToInstall;
        g_upd.snap.status_text = "Verified v" + latest_ver + " - installing...";
    });
}

bool spidey_updater_apply_and_relaunch(std::string& out_error) {
    fs::path pkg_path;
    std::string latest_ver;
    {
        std::lock_guard<std::mutex> lk(g_upd.mtx);
        if (g_upd.snap.state != SpideyUpdateState::ReadyToInstall || g_upd.downloaded_path.empty()) {
            out_error = "No verified update package is ready to install.";
            return false;
        }
        pkg_path = g_upd.downloaded_path;
        latest_ver = g_upd.snap.latest_version;
        g_upd.snap.state = SpideyUpdateState::Installing;
        g_upd.snap.status_text = "Installing v" + latest_ver + "...";
    }

    std::error_code ec;
    if (!fs::exists(pkg_path, ec)) {
        out_error = "Downloaded update file is missing.";
        return false;
    }

#ifdef _WIN32
    // If installed/portable (exe sits directly in root dir), pass /DIR so Inno Setup updates in-place.
    std::string params = "/SILENT /SP- /CLOSEAPPLICATIONS /AUTOUPDATE";
    if (spidey_exe_dir() == spidey_root_dir()) {
        std::string native_dir = spidey_root_dir();
        std::replace(native_dir.begin(), native_dir.end(), '/', '\\');
        params += " /DIR=\"" + native_dir + "\"";
    }

    std::string exe_str = pkg_path.string();
    spidey_buglog_write(SPIDEY_LOG_INFO, "UPDATER", "Launching Windows installer: %s %s", exe_str.c_str(), params.c_str());

    SHELLEXECUTEINFOA sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask  = SEE_MASK_NOASYNC;
    sei.lpVerb = "open";
    sei.lpFile = exe_str.c_str();
    sei.lpParameters = params.c_str();
    sei.lpDirectory  = pkg_path.parent_path().string().c_str();
    sei.nShow  = SW_SHOWNORMAL;
    if (!ShellExecuteExA(&sei)) {
        DWORD err = GetLastError();
        out_error = "Failed to launch installer (Win32 error " + std::to_string(err) + ").";
        std::lock_guard<std::mutex> lk(g_upd.mtx);
        g_upd.snap.state = SpideyUpdateState::Error;
        g_upd.snap.error_text = out_error;
        return false;
    }
    return true;
#else
    chmod(pkg_path.c_str(), 0755);

    std::string target_launch = pkg_path.string();
    const char* cur_appimage = std::getenv("APPIMAGE");
    if (cur_appimage && cur_appimage[0]) {
        fs::path cur_path(cur_appimage);
        fs::path swap_tmp = cur_path;
        swap_tmp += ".new";
        fs::copy_file(pkg_path, swap_tmp, fs::copy_options::overwrite_existing, ec);
        if (!ec) {
            chmod(swap_tmp.c_str(), 0755);
            if (::rename(swap_tmp.c_str(), cur_path.c_str()) == 0) {
                fs::remove(pkg_path, ec);
                target_launch = cur_path.string();
                spidey_buglog_write(SPIDEY_LOG_INFO, "UPDATER", "Atomically replaced AppImage: %s", target_launch.c_str());
            } else {
                fs::remove(swap_tmp, ec);
                spidey_buglog_write(SPIDEY_LOG_WARN, "UPDATER",
                    "AppImage path not writable (%s); launching downloaded AppImage from %s",
                    cur_path.c_str(), target_launch.c_str());
            }
        }
    }

    spidey_buglog_write(SPIDEY_LOG_INFO, "UPDATER", "Relaunching updated Linux AppImage: %s", target_launch.c_str());
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        char* argv_exec[2] = { const_cast<char*>(target_launch.c_str()), nullptr };
        execv(target_launch.c_str(), argv_exec);
        _exit(127);
    } else if (pid < 0) {
        out_error = "Failed to launch updated AppImage.";
        std::lock_guard<std::mutex> lk(g_upd.mtx);
        g_upd.snap.state = SpideyUpdateState::Error;
        g_upd.snap.error_text = out_error;
        return false;
    }
    return true;
#endif
}
