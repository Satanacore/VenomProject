#include "spidey_mempak.h"
#include "spidey_bug_logger.h"
#include "spidey_paths.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

// Standard libultra PFS error codes & flags
constexpr int32_t kPfsOk           = 0;
constexpr int32_t kPfsErrNoPack    = 1;
constexpr int32_t kPfsErrInvalid   = 5;
constexpr int32_t kPfsDataFull     = 6;
constexpr int32_t kPfsDirFull      = 7;
constexpr int32_t kPfsErrExist     = 8;

constexpr uint8_t kPfsRead         = 0;
constexpr uint8_t kPfsWrite        = 1;
constexpr int32_t kPfsInitialized  = 1;

// Standard 32 KB N64 Controller Pak geometry: 16 notes, 123 free 256-byte data pages (31,488 bytes)
constexpr int32_t  kMaxFiles       = 16;
constexpr uint32_t kPageSize       = 256;
constexpr uint32_t kTotalPages     = 123;
constexpr uint32_t kMaxDataBytes   = kTotalPages * kPageSize;

constexpr char     kFileMagic[8]   = { 'S', 'P', 'I', 'D', 'E', 'Y', 'M', 'P' };
constexpr uint32_t kFileVersion    = 1;

struct VirtualNote {
    bool                 used = false;
    uint16_t             company_code = 0;
    uint32_t             game_code = 0;
    std::array<uint8_t, 16> game_name{};
    std::array<uint8_t, 4>  ext_name{};
    std::vector<uint8_t> data;
};

static std::mutex                       g_pak_mtx;
static bool                             g_pak_loaded = false;
static std::array<VirtualNote, kMaxFiles> g_notes;

static std::string pak_file_path() {
    return spidey_path("config/saves/spidey_mempak.sav");
}

static std::string pak_last_slot_path() {
    return spidey_path("config/saves/spidey_mempak.last");
}

static int32_t read_last_slot_file() {
    std::ifstream in(pak_last_slot_path());
    int32_t slot = -1;
    if (in.is_open() && (in >> slot)) {
        if (slot >= 0 && slot < kMaxFiles) return slot;
    }
    return -1;
}

static void write_last_slot_file(int32_t slot) {
    try {
        std::filesystem::path p(pak_last_slot_path());
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path());
    } catch (...) {}
    std::ofstream out(pak_last_slot_path(), std::ios::trunc);
    if (out.is_open()) {
        out << slot << "\n";
    }
}

static bool valid_rdram_ptr(uint32_t addr) {
    uint32_t phys = addr & 0x1FFFFFFFu;
    return (addr >= 0x80000000u && addr < 0x80800000u && phys < 0x00800000u);
}

static void read_rdram_bytes(uint8_t* rdram, uint32_t n64_ptr, uint8_t* dst, uint32_t len) {
    if (!valid_rdram_ptr(n64_ptr)) {
        std::memset(dst, 0, len);
        return;
    }
    int32_t base = static_cast<int32_t>(n64_ptr);
    for (uint32_t i = 0; i < len; ++i) {
        dst[i] = static_cast<uint8_t>(MEM_BU(static_cast<int32_t>(i), base));
    }
}

static void write_rdram_bytes(uint8_t* rdram, uint32_t n64_ptr, const uint8_t* src, uint32_t len) {
    if (!valid_rdram_ptr(n64_ptr)) return;
    int32_t base = static_cast<int32_t>(n64_ptr);
    for (uint32_t i = 0; i < len; ++i) {
        MEM_B(static_cast<int32_t>(i), base) = src[i];
    }
}

static uint32_t used_pages_locked() {
    uint32_t pages = 0;
    for (const auto& n : g_notes) {
        if (n.used) {
            pages += static_cast<uint32_t>((n.data.size() + kPageSize - 1u) / kPageSize);
        }
    }
    return pages;
}

static int32_t used_files_locked() {
    int32_t cnt = 0;
    for (const auto& n : g_notes) {
        if (n.used) ++cnt;
    }
    return cnt;
}

static int32_t find_note_locked(
    uint16_t company_code,
    uint32_t game_code,
    const std::array<uint8_t, 16>& game_name,
    const std::array<uint8_t, 4>& ext_name,
    bool match_game_name = true,
    bool match_ext_name = true
) {
    for (int32_t i = 0; i < kMaxFiles; ++i) {
        const auto& n = g_notes[i];
        if (!n.used) continue;
        if (n.company_code == company_code &&
            n.game_code == game_code &&
            (!match_game_name || n.game_name == game_name) &&
            (!match_ext_name  || n.ext_name  == ext_name)) {
            return i;
        }
    }
    return -1;
}

static void load_pak_locked() {
    if (g_pak_loaded) return;
    g_pak_loaded = true;

    for (auto& n : g_notes) {
        n = VirtualNote{};
    }

    const std::string path = pak_file_path();
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        printf("[SpideyMemPak] Ready (new virtual 32KB Controller Pak -> %s)\n", path.c_str());
        fflush(stdout);
        return;
    }

    char magic[8] = {};
    uint32_t ver = 0;
    uint32_t count = 0;
    in.read(magic, 8);
    in.read(reinterpret_cast<char*>(&ver), sizeof(ver));
    in.read(reinterpret_cast<char*>(&count), sizeof(count));
    if (!in || std::memcmp(magic, kFileMagic, 8) != 0 || ver != kFileVersion || count > static_cast<uint32_t>(kMaxFiles)) {
        printf("[SpideyMemPak] Warning: invalid header in %s, initializing fresh virtual pak.\n", path.c_str());
        fflush(stdout);
        return;
    }

    int loaded_notes = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t used = 0;
        uint16_t cc = 0;
        uint32_t gc = 0;
        std::array<uint8_t, 16> gn{};
        std::array<uint8_t, 4>  en{};
        uint32_t sz = 0;

        in.read(reinterpret_cast<char*>(&used), 1);
        in.read(reinterpret_cast<char*>(&cc), 2);
        in.read(reinterpret_cast<char*>(&gc), 4);
        in.read(reinterpret_cast<char*>(gn.data()), 16);
        in.read(reinterpret_cast<char*>(en.data()), 4);
        in.read(reinterpret_cast<char*>(&sz), 4);
        if (!in) break;

        if (sz > kMaxDataBytes) sz = kMaxDataBytes;
        std::vector<uint8_t> buf(sz);
        if (sz > 0) {
            in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
            if (!in) break;
        }

        if (used != 0 && sz > 0) {
            g_notes[i].used = true;
            g_notes[i].company_code = cc;
            g_notes[i].game_code = gc;
            g_notes[i].game_name = gn;
            g_notes[i].ext_name = en;
            g_notes[i].data = std::move(buf);
            ++loaded_notes;
        }
    }

    printf("[SpideyMemPak] Loaded virtual Controller Pak from %s (%d saved note(s), %u/%u pages used)\n",
        path.c_str(), loaded_notes, used_pages_locked(), kTotalPages);
    fflush(stdout);
    spidey_buglog_write(SPIDEY_LOG_INFO, "MEMPAK",
        "Loaded virtual Controller Pak from %s (%d note(s), %u/%u pages used)",
        path.c_str(), loaded_notes, used_pages_locked(), kTotalPages);
}

static bool save_pak_locked() {
    const std::string path = pak_file_path();
    const std::string tmp_path = path + ".tmp";

    try {
        std::filesystem::path p(path);
        if (p.has_parent_path()) {
            std::filesystem::create_directories(p.parent_path());
        }
    } catch (...) {}

    std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        printf("[SpideyMemPak] ERROR: failed to open %s for writing!\n", tmp_path.c_str());
        fflush(stdout);
        return false;
    }

    const uint32_t ver = kFileVersion;
    const uint32_t count = static_cast<uint32_t>(kMaxFiles);
    out.write(kFileMagic, 8);
    out.write(reinterpret_cast<const char*>(&ver), sizeof(ver));
    out.write(reinterpret_cast<const char*>(&count), sizeof(count));

    for (int i = 0; i < kMaxFiles; ++i) {
        const auto& n = g_notes[i];
        const uint8_t used = n.used ? 1u : 0u;
        const uint32_t sz = n.used ? static_cast<uint32_t>(n.data.size()) : 0u;
        out.write(reinterpret_cast<const char*>(&used), 1);
        out.write(reinterpret_cast<const char*>(&n.company_code), 2);
        out.write(reinterpret_cast<const char*>(&n.game_code), 4);
        out.write(reinterpret_cast<const char*>(n.game_name.data()), 16);
        out.write(reinterpret_cast<const char*>(n.ext_name.data()), 4);
        out.write(reinterpret_cast<const char*>(&sz), 4);
        if (sz > 0) {
            out.write(reinterpret_cast<const char*>(n.data.data()), static_cast<std::streamsize>(sz));
        }
    }

    out.flush();
    bool ok = out.good();
    out.close();
    if (!ok) return false;

#ifdef _WIN32
    if (!MoveFileExA(tmp_path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        // Fallback copy if MoveFileEx fails across volumes/locks
        std::error_code ec;
        std::filesystem::copy_file(tmp_path, path, std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(tmp_path, ec);
        ok = !ec;
    }
#else
    std::error_code ec;
    std::filesystem::rename(tmp_path, path, ec);
    ok = !ec;
#endif
    return ok;
}

static bool pfs_is_valid_channel0(uint8_t* rdram, uint32_t pfs_ptr) {
    if (!valid_rdram_ptr(pfs_ptr)) return false;
    int32_t base = static_cast<int32_t>(pfs_ptr);
    int32_t status = static_cast<int32_t>(MEM_W(0x00, base));
    int32_t ch     = static_cast<int32_t>(MEM_W(0x08, base));
    return (status & kPfsInitialized) != 0 && ch == 0;
}

} // namespace

extern "C" void spidey_pfs_is_plug(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pattern_ptr = static_cast<uint32_t>(ctx->r5);
    if (valid_rdram_ptr(pattern_ptr)) {
        // Bit 0 = Controller 1 has our virtual Controller Pak inserted
        MEM_B(0, static_cast<int32_t>(pattern_ptr)) = 0x01;
    }
    ctx->r2 = kPfsOk;
}

extern "C" void spidey_pfs_init_pak(uint8_t* rdram, recomp_context* ctx) {
    uint32_t mq_ptr  = static_cast<uint32_t>(ctx->r4);
    uint32_t pfs_ptr = static_cast<uint32_t>(ctx->r5);
    int32_t  channel = static_cast<int32_t>(ctx->r6);

    if (channel != 0 || !valid_rdram_ptr(pfs_ptr)) {
        ctx->r2 = kPfsErrNoPack;
        return;
    }

    std::lock_guard<std::mutex> lk(g_pak_mtx);
    load_pak_locked();

    int32_t base = static_cast<int32_t>(pfs_ptr);
    MEM_W(0x00, base) = kPfsInitialized;          // status
    MEM_W(0x04, base) = static_cast<int32_t>(mq_ptr); // queue
    MEM_W(0x08, base) = 0;                        // channel
    // id[32] (0x0C..0x2B) & label[32] (0x2C..0x4B)
    for (int32_t i = 0; i < 64; ++i) {
        MEM_B(0x0C + i, base) = 0;
    }
    MEM_B(0x0C, base) = 0x81;                     // non-zero synthetic pak ID
    MEM_B(0x0D, base) = 0x53;                     // 'S'
    MEM_B(0x0E, base) = 0x50;                     // 'P'
    MEM_B(0x0F, base) = 0x44;                     // 'D'
    MEM_W(0x4C, base) = 0x0100;                   // version
    MEM_W(0x50, base) = kMaxFiles;                // dir_size (16)
    MEM_W(0x54, base) = 256;                      // inode_table
    MEM_W(0x58, base) = 512;                      // minode_table
    MEM_W(0x5C, base) = 768;                      // dir_table
    MEM_W(0x60, base) = 5;                        // inode_start_page
    MEM_B(0x64, base) = 1;                        // banks
    MEM_B(0x65, base) = 0;                        // activebank

    ctx->r2 = kPfsOk;
}

extern "C" void spidey_pfs_free_blocks(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pfs_ptr   = static_cast<uint32_t>(ctx->r4);
    uint32_t bytes_ptr = static_cast<uint32_t>(ctx->r5);

    if (!pfs_is_valid_channel0(rdram, pfs_ptr)) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    std::lock_guard<std::mutex> lk(g_pak_mtx);
    load_pak_locked();

    uint32_t used_p = used_pages_locked();
    uint32_t free_p = (used_p < kTotalPages) ? (kTotalPages - used_p) : 0u;
    if (valid_rdram_ptr(bytes_ptr)) {
        MEM_W(0, static_cast<int32_t>(bytes_ptr)) = static_cast<int32_t>(free_p * kPageSize);
    }
    ctx->r2 = kPfsOk;
}

extern "C" void spidey_pfs_num_files(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pfs_ptr  = static_cast<uint32_t>(ctx->r4);
    uint32_t max_ptr  = static_cast<uint32_t>(ctx->r5);
    uint32_t used_ptr = static_cast<uint32_t>(ctx->r6);

    if (!pfs_is_valid_channel0(rdram, pfs_ptr)) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    std::lock_guard<std::mutex> lk(g_pak_mtx);
    load_pak_locked();

    if (valid_rdram_ptr(max_ptr))  MEM_W(0, static_cast<int32_t>(max_ptr))  = kMaxFiles;
    if (valid_rdram_ptr(used_ptr)) MEM_W(0, static_cast<int32_t>(used_ptr)) = used_files_locked();
    ctx->r2 = kPfsOk;
}

extern "C" void spidey_pfs_file_state(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pfs_ptr   = static_cast<uint32_t>(ctx->r4);
    int32_t  file_no   = static_cast<int32_t>(ctx->r5);
    uint32_t state_ptr = static_cast<uint32_t>(ctx->r6);

    if (!pfs_is_valid_channel0(rdram, pfs_ptr) || file_no < 0 || file_no >= kMaxFiles || !valid_rdram_ptr(state_ptr)) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    std::lock_guard<std::mutex> lk(g_pak_mtx);
    load_pak_locked();

    const auto& n = g_notes[file_no];
    if (!n.used) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    int32_t sb = static_cast<int32_t>(state_ptr);
    MEM_W(0x00, sb) = static_cast<int32_t>(n.data.size());
    MEM_W(0x04, sb) = static_cast<int32_t>(n.game_code);
    MEM_H(0x08, sb) = static_cast<int16_t>(n.company_code);
    write_rdram_bytes(rdram, state_ptr + 0x0Au, n.ext_name.data(), 4);
    write_rdram_bytes(rdram, state_ptr + 0x0Eu, n.game_name.data(), 16);
    ctx->r2 = kPfsOk;
}

extern "C" void spidey_pfs_find_file(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pfs_ptr       = static_cast<uint32_t>(ctx->r4);
    uint16_t company_code  = static_cast<uint16_t>(ctx->r5 & 0xFFFFu);
    uint32_t game_code     = static_cast<uint32_t>(ctx->r6);
    uint32_t game_name_ptr = static_cast<uint32_t>(ctx->r7);
    int32_t  sp            = static_cast<int32_t>(ctx->r29);
    uint32_t ext_name_ptr  = static_cast<uint32_t>(MEM_W(0x10, sp));
    uint32_t file_no_ptr   = static_cast<uint32_t>(MEM_W(0x14, sp));

    if (!pfs_is_valid_channel0(rdram, pfs_ptr)) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    std::array<uint8_t, 16> gn{};
    std::array<uint8_t, 4>  en{};
    if (game_name_ptr != 0) read_rdram_bytes(rdram, game_name_ptr, gn.data(), 16);
    if (ext_name_ptr  != 0) read_rdram_bytes(rdram, ext_name_ptr,  en.data(), 4);

    std::lock_guard<std::mutex> lk(g_pak_mtx);
    load_pak_locked();

    int32_t idx = find_note_locked(company_code, game_code, gn, en, game_name_ptr != 0, ext_name_ptr != 0);
    if (idx < 0) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    if (valid_rdram_ptr(file_no_ptr)) {
        MEM_W(0, static_cast<int32_t>(file_no_ptr)) = idx;
    }
    ctx->r2 = kPfsOk;
}

extern "C" void spidey_pfs_allocate_file(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pfs_ptr       = static_cast<uint32_t>(ctx->r4);
    uint16_t company_code  = static_cast<uint16_t>(ctx->r5 & 0xFFFFu);
    uint32_t game_code     = static_cast<uint32_t>(ctx->r6);
    uint32_t game_name_ptr = static_cast<uint32_t>(ctx->r7);
    int32_t  sp            = static_cast<int32_t>(ctx->r29);
    uint32_t ext_name_ptr  = static_cast<uint32_t>(MEM_W(0x10, sp));
    int32_t  req_size      = static_cast<int32_t>(MEM_W(0x14, sp));
    uint32_t file_no_ptr   = static_cast<uint32_t>(MEM_W(0x18, sp));

    if (!pfs_is_valid_channel0(rdram, pfs_ptr) || req_size <= 0) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    std::array<uint8_t, 16> gn{};
    std::array<uint8_t, 4>  en{};
    if (game_name_ptr != 0) read_rdram_bytes(rdram, game_name_ptr, gn.data(), 16);
    if (ext_name_ptr  != 0) read_rdram_bytes(rdram, ext_name_ptr,  en.data(), 4);

    uint32_t alloc_pages = (static_cast<uint32_t>(req_size) + kPageSize - 1u) / kPageSize;
    if (alloc_pages == 0) alloc_pages = 1;
    uint32_t alloc_bytes = alloc_pages * kPageSize;

    std::lock_guard<std::mutex> lk(g_pak_mtx);
    load_pak_locked();

    if (find_note_locked(company_code, game_code, gn, en) >= 0) {
        ctx->r2 = kPfsErrExist;
        return;
    }

    int32_t free_slot = -1;
    for (int32_t i = 0; i < kMaxFiles; ++i) {
        if (!g_notes[i].used) { free_slot = i; break; }
    }
    if (free_slot < 0) {
        ctx->r2 = kPfsDirFull;
        return;
    }

    if (used_pages_locked() + alloc_pages > kTotalPages) {
        ctx->r2 = kPfsDataFull;
        return;
    }

    auto& n = g_notes[free_slot];
    n.used = true;
    n.company_code = company_code;
    n.game_code = game_code;
    n.game_name = gn;
    n.ext_name = en;
    n.data.assign(alloc_bytes, 0);

    save_pak_locked();

    if (valid_rdram_ptr(file_no_ptr)) {
        MEM_W(0, static_cast<int32_t>(file_no_ptr)) = free_slot;
    }

    printf("[SpideyMemPak] Allocated save note #%d (company=0x%04X game=0x%08X size=%u bytes) -> %s\n",
        free_slot, company_code, game_code, alloc_bytes, pak_file_path().c_str());
    fflush(stdout);
    spidey_buglog_write(SPIDEY_LOG_INFO, "MEMPAK",
        "Allocated save note #%d (company=0x%04X game=0x%08X size=%u bytes)",
        free_slot, company_code, game_code, alloc_bytes);

    ctx->r2 = kPfsOk;
}

extern "C" void spidey_pfs_delete_file(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pfs_ptr       = static_cast<uint32_t>(ctx->r4);
    uint16_t company_code  = static_cast<uint16_t>(ctx->r5 & 0xFFFFu);
    uint32_t game_code     = static_cast<uint32_t>(ctx->r6);
    uint32_t game_name_ptr = static_cast<uint32_t>(ctx->r7);
    int32_t  sp            = static_cast<int32_t>(ctx->r29);
    uint32_t ext_name_ptr  = static_cast<uint32_t>(MEM_W(0x10, sp));

    if (!pfs_is_valid_channel0(rdram, pfs_ptr)) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    std::array<uint8_t, 16> gn{};
    std::array<uint8_t, 4>  en{};
    if (game_name_ptr != 0) read_rdram_bytes(rdram, game_name_ptr, gn.data(), 16);
    if (ext_name_ptr  != 0) read_rdram_bytes(rdram, ext_name_ptr,  en.data(), 4);

    std::lock_guard<std::mutex> lk(g_pak_mtx);
    load_pak_locked();

    int32_t idx = find_note_locked(company_code, game_code, gn, en, game_name_ptr != 0, ext_name_ptr != 0);
    if (idx < 0) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    g_notes[idx] = VirtualNote{};
    save_pak_locked();
    if (read_last_slot_file() == idx) {
        write_last_slot_file(-1);
    }

    printf("[SpideyMemPak] Deleted save note #%d\n", idx);
    fflush(stdout);
    ctx->r2 = kPfsOk;
}

extern "C" void spidey_pfs_read_write_file(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pfs_ptr = static_cast<uint32_t>(ctx->r4);
    int32_t  file_no = static_cast<int32_t>(ctx->r5);
    uint8_t  flag    = static_cast<uint8_t>(ctx->r6 & 0xFFu);
    int32_t  offset  = static_cast<int32_t>(ctx->r7);
    int32_t  sp      = static_cast<int32_t>(ctx->r29);
    int32_t  nbytes  = static_cast<int32_t>(MEM_W(0x10, sp));
    uint32_t buf_ptr = static_cast<uint32_t>(MEM_W(0x14, sp));

    if (!pfs_is_valid_channel0(rdram, pfs_ptr) || file_no < 0 || file_no >= kMaxFiles ||
        offset < 0 || nbytes < 0 || !valid_rdram_ptr(buf_ptr)) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    std::lock_guard<std::mutex> lk(g_pak_mtx);
    load_pak_locked();

    auto& n = g_notes[file_no];
    if (!n.used) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    size_t uoff = static_cast<size_t>(offset);
    size_t ulen = static_cast<size_t>(nbytes);
    if (uoff + ulen > n.data.size()) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }

    if (flag == kPfsRead) {
        write_rdram_bytes(rdram, buf_ptr, n.data.data() + uoff, static_cast<uint32_t>(ulen));
        write_last_slot_file(file_no);
        printf("[SpideyMemPak] READ note #%d (off=%d len=%d bytes)\n", file_no, offset, nbytes);
        fflush(stdout);
        spidey_buglog_write(SPIDEY_LOG_INFO, "MEMPAK",
            "READ note #%d (off=%d len=%d bytes)", file_no, offset, nbytes);
        ctx->r2 = kPfsOk;
        return;
    }
    if (flag == kPfsWrite) {
        read_rdram_bytes(rdram, buf_ptr, n.data.data() + uoff, static_cast<uint32_t>(ulen));
        bool saved = save_pak_locked();
        if (saved) write_last_slot_file(file_no);
        printf("[SpideyMemPak] WRITE note #%d (off=%d len=%d bytes, saved=%d -> %s)\n",
            file_no, offset, nbytes, saved ? 1 : 0, pak_file_path().c_str());
        fflush(stdout);
        spidey_buglog_write(SPIDEY_LOG_INFO, "MEMPAK",
            "WRITE note #%d (off=%d len=%d bytes, saved=%d)", file_no, offset, nbytes, saved ? 1 : 0);
        ctx->r2 = kPfsOk;
        return;
    }

    ctx->r2 = kPfsErrInvalid;
}

extern "C" void spidey_pfs_repair_id(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pfs_ptr = static_cast<uint32_t>(ctx->r4);
    if (!valid_rdram_ptr(pfs_ptr)) {
        ctx->r2 = kPfsErrInvalid;
        return;
    }
    ctx->r2 = kPfsOk;
}

extern "C" void FUN_8004ce40(uint8_t* rdram, recomp_context* ctx);

extern "C" void spidey_mempak_autoload_latest(uint8_t* rdram, recomp_context* ctx) {
    if (!rdram || !ctx) return;

    VirtualNote chosen{};
    int32_t chosen_idx = -1;
    {
        std::lock_guard<std::mutex> lk(g_pak_mtx);
        load_pak_locked();

        auto is_spidey_save = [](const VirtualNote& n) -> bool {
            return n.used && n.game_code == 0x4E534C45u && n.data.size() >= 0x320u;
        };
        auto has_campaign_progress = [](const VirtualNote& n) -> bool {
            // 0x8C = bContinueAvailable (0x800ECCF4+0x80), 0xC8 = saved level index (0x800ECCF4+0xBC)
            return n.data[0x8C] != 0 || n.data[0xC8] != 0;
        };

        int32_t last_slot = read_last_slot_file();
        if (last_slot >= 0 && last_slot < kMaxFiles && is_spidey_save(g_notes[last_slot])) {
            chosen_idx = last_slot;
        }
        // Fallback: pick highest-index Spider-Man note with active campaign progress, else any Spider-Man note
        if (chosen_idx < 0) {
            for (int32_t i = kMaxFiles - 1; i >= 0; --i) {
                if (is_spidey_save(g_notes[i]) && has_campaign_progress(g_notes[i])) {
                    chosen_idx = i;
                    break;
                }
            }
        }
        if (chosen_idx < 0) {
            for (int32_t i = kMaxFiles - 1; i >= 0; --i) {
                if (is_spidey_save(g_notes[i])) {
                    chosen_idx = i;
                    break;
                }
            }
        }
        if (chosen_idx >= 0) {
            chosen = g_notes[chosen_idx];
        }
    }

    if (chosen_idx < 0) return;

    // Exact match to Spider-Man's native save unpacker (L_8003EDC0 in FUN_8003e4c0):
    //   0x00 -> 0x800E416B (1 byte options/flags)
    //   0x04 -> 0x800E32AC (4 bytes SFX volume float)
    //   0x08 -> 0x800E32B0 (4 bytes Music volume float)
    //   0x0C -> 0x800ECCF4 (0xD0 bytes active campaign progress / CONTINUE state)
    //   0xDC -> 0x800EC810 (0x242 bytes unlocks / comics / gallery / records)
    write_rdram_bytes(rdram, 0x800E416Bu, chosen.data.data() + 0x00, 1);
    write_rdram_bytes(rdram, 0x800E32ACu, chosen.data.data() + 0x04, 4);
    write_rdram_bytes(rdram, 0x800E32B0u, chosen.data.data() + 0x08, 4);
    write_rdram_bytes(rdram, 0x800ECCF4u, chosen.data.data() + 0x0C, 0xD0);
    write_rdram_bytes(rdram, 0x800EC810u, chosen.data.data() + 0xDC, 0x242);

    recomp_context sub = *ctx;
    FUN_8004ce40(rdram, &sub);

    char lvl[17]{};
    for (int i = 0; i < 16; ++i) {
        uint8_t c = chosen.data[0x10 + i];
        if (c == 0) break;
        lvl[i] = (c >= 32 && c < 127) ? static_cast<char>(c) : '?';
    }
    uint8_t cont_avail = static_cast<uint8_t>(MEM_BU(0x80, static_cast<int32_t>(0x800ECCF4u)));
    uint8_t prog_idx   = static_cast<uint8_t>(MEM_BU(0xBC, static_cast<int32_t>(0x800ECCF4u)));
    printf("[SpideyMemPak] Auto-loaded latest save note #%d (level='%s', prog=%u, continue=%u)\n",
        chosen_idx, lvl[0] ? lvl : "(none)", (unsigned)prog_idx, (unsigned)cont_avail);
    fflush(stdout);
    spidey_buglog_write(SPIDEY_LOG_INFO, "MEMPAK",
        "Auto-loaded latest save note #%d (level='%s', prog=%u, continue=%u)",
        chosen_idx, lvl[0] ? lvl : "(none)", (unsigned)prog_idx, (unsigned)cont_avail);
}
