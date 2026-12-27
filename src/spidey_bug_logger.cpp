#include "spidey_bug_logger.h"

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>
#include <dxgi.h>
#include <intrin.h>

#include <atomic>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "dbghelp.lib")

namespace {

namespace fs = std::filesystem;

std::mutex                 g_bl_mtx;
std::string                g_bl_dir;
std::string                g_bl_path;
std::string                g_bl_prev_path;
std::string                g_bl_component = "SpideyApp";
FILE*                      g_bl_file      = nullptr;
bool                       g_bl_inited    = false;
bool                       g_bl_sym_init  = false;
std::atomic<bool>          g_bl_crashing{ false };
SpideyCrashContextCallback g_bl_ctx_cb    = nullptr;

const char* level_to_str(int level) {
    switch (level) {
        case SPIDEY_LOG_DEBUG: return "DEBUG";
        case SPIDEY_LOG_INFO:  return "INFO ";
        case SPIDEY_LOG_PERF:  return "PERF ";
        case SPIDEY_LOG_WARN:  return "WARN ";
        case SPIDEY_LOG_BUG:   return "BUG  ";
        case SPIDEY_LOG_ERROR: return "ERROR";
        case SPIDEY_LOG_CRASH: return "CRASH";
        default:               return "INFO ";
    }
}

void format_timestamp(char* buf, size_t sz) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    snprintf(buf, sz, "%04u-%02u-%02u %02u:%02u:%02u.%03u",
        (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
        (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond,
        (unsigned)st.wMilliseconds);
}

void write_raw_unlocked(const char* text) {
    if (!g_bl_file || !text) return;
    fseek(g_bl_file, 0, SEEK_END);
    fputs(text, g_bl_file);
    fflush(g_bl_file);
}

void write_line_unlocked(int level, const char* tag, const char* msg) {
    if (!g_bl_file) return;
    fseek(g_bl_file, 0, SEEK_END);
    char ts[32];
    format_timestamp(ts, sizeof(ts));
    DWORD tid = GetCurrentThreadId();
    fprintf(g_bl_file, "[%s] [%s] [%s|T%lu] [%s] %s\n",
        ts,
        level_to_str(level),
        g_bl_component.c_str(),
        (unsigned long)tid,
        (tag && tag[0]) ? tag : "GEN",
        msg ? msg : "");
    fflush(g_bl_file);
}

std::string get_cpu_brand() {
    int info[4]{};
    char brand[64]{};
    __cpuid(info, 0x80000000);
    unsigned maxExt = static_cast<unsigned>(info[0]);
    if (maxExt >= 0x80000004u) {
        __cpuid(reinterpret_cast<int*>(brand + 0),  0x80000002);
        __cpuid(reinterpret_cast<int*>(brand + 16), 0x80000003);
        __cpuid(reinterpret_cast<int*>(brand + 32), 0x80000004);
        brand[48] = '\0';
        std::string s(brand);
        size_t first = s.find_first_not_of(' ');
        if (first != std::string::npos) s = s.substr(first);
        return s;
    }
    return "Unknown x64 CPU";
}

std::string get_os_version_string() {
    typedef LONG(WINAPI* RtlGetVersionFn)(PRTL_OSVERSIONINFOW);
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (ntdll) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (fn) {
            RTL_OSVERSIONINFOW rovi{};
            rovi.dwOSVersionInfoSize = sizeof(rovi);
            if (fn(&rovi) == 0) {
                const char* name = (rovi.dwMajorVersion == 10 && rovi.dwBuildNumber >= 22000)
                    ? "Windows 11" : "Windows 10";
                char out[128];
                snprintf(out, sizeof(out), "%s (Version %lu.%lu Build %lu)",
                    name, (unsigned long)rovi.dwMajorVersion,
                    (unsigned long)rovi.dwMinorVersion, (unsigned long)rovi.dwBuildNumber);
                return out;
            }
        }
    }
    return "Windows x64";
}

void dump_gpu_adapters_unlocked() {
    HMODULE hDxgi = LoadLibraryA("dxgi.dll");
    if (!hDxgi) {
        write_line_unlocked(SPIDEY_LOG_WARN, "SYS", "Could not load dxgi.dll for GPU enumeration.");
        return;
    }
    typedef HRESULT(WINAPI* CreateDXGIFactory1Fn)(REFIID, void**);
    auto fnCreate = reinterpret_cast<CreateDXGIFactory1Fn>(GetProcAddress(hDxgi, "CreateDXGIFactory1"));
    IDXGIFactory1* factory = nullptr;
    if (fnCreate && SUCCEEDED(fnCreate(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) && factory) {
        IDXGIAdapter1* adapter = nullptr;
        for (UINT idx = 0; factory->EnumAdapters1(idx, &adapter) != DXGI_ERROR_NOT_FOUND; ++idx) {
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(adapter->GetDesc1(&desc))) {
                char name[256]{};
                WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
                char line[512];
                snprintf(line, sizeof(line),
                    "GPU[%u]: %s | Vendor=0x%04X Device=0x%04X | DedicatedVRAM=%llu MB | SharedMem=%llu MB%s",
                    idx, name, desc.VendorId, desc.DeviceId,
                    (unsigned long long)(desc.DedicatedVideoMemory / (1024ULL * 1024ULL)),
                    (unsigned long long)(desc.SharedSystemMemory / (1024ULL * 1024ULL)),
                    (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ? " [SOFTWARE]" : "");
                write_line_unlocked(SPIDEY_LOG_INFO, "GPU", line);
            }
            adapter->Release();
        }
        factory->Release();
    }
    FreeLibrary(hDxgi);
}

void dump_stack_walk_unlocked(HANDLE proc, HANDLE thread, CONTEXT* ctxIn) {
    if (!ctxIn) return;
    CONTEXT ctx = *ctxIn;
    STACKFRAME64 frame{};
#ifdef _M_X64
    DWORD machine = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset    = ctx.Rip;
    frame.AddrPC.Mode      = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp;
    frame.AddrFrame.Mode   = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp;
    frame.AddrStack.Mode   = AddrModeFlat;
#else
    DWORD machine = IMAGE_FILE_MACHINE_I386;
    frame.AddrPC.Offset    = ctx.Eip;
    frame.AddrPC.Mode      = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Ebp;
    frame.AddrFrame.Mode   = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Esp;
    frame.AddrStack.Mode   = AddrModeFlat;
#endif

    char symBuf[sizeof(SYMBOL_INFO) + 256]{};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(symBuf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen   = 255;

    write_raw_unlocked("  --- CALL STACK (Most Recent Call First) ---\n");
    for (int depth = 0; depth < 32; ++depth) {
        if (!StackWalk64(machine, proc, thread, &frame, &ctx, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) {
            break;
        }
        DWORD64 pc = frame.AddrPC.Offset;
        if (pc == 0) break;

        std::string modStr = "unknown";
        DWORD64 modOff = 0;
        HMODULE hMod = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(pc), &hMod) && hMod) {
            char modPath[MAX_PATH]{};
            if (GetModuleFileNameA(hMod, modPath, MAX_PATH)) {
                const char* slash = strrchr(modPath, '\\');
                modStr = slash ? (slash + 1) : modPath;
                modOff = pc - reinterpret_cast<DWORD64>(hMod);
            }
        }

        char lineBuf[1024];
        DWORD64 symDisp = 0;
        IMAGEHLP_LINE64 lineInfo{};
        lineInfo.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
        DWORD lineDisp = 0;

        if (SymFromAddr(proc, pc, &symDisp, sym)) {
            if (SymGetLineFromAddr64(proc, pc, &lineDisp, &lineInfo)) {
                snprintf(lineBuf, sizeof(lineBuf),
                    "  #%02d  0x%016llX  %s+0x%llX  %s+0x%llX  (%s:%lu)\n",
                    depth, (unsigned long long)pc,
                    modStr.c_str(), (unsigned long long)modOff,
                    sym->Name, (unsigned long long)symDisp,
                    lineInfo.FileName, (unsigned long)lineInfo.LineNumber);
            } else {
                snprintf(lineBuf, sizeof(lineBuf),
                    "  #%02d  0x%016llX  %s+0x%llX  %s+0x%llX\n",
                    depth, (unsigned long long)pc,
                    modStr.c_str(), (unsigned long long)modOff,
                    sym->Name, (unsigned long long)symDisp);
            }
        } else {
            snprintf(lineBuf, sizeof(lineBuf),
                "  #%02d  0x%016llX  %s+0x%llX\n",
                depth, (unsigned long long)pc,
                modStr.c_str(), (unsigned long long)modOff);
        }
        write_raw_unlocked(lineBuf);
    }
}

void dump_game_context_unlocked() {
    if (!g_bl_ctx_cb) return;
    char ctxBuf[4096]{};
    try {
        g_bl_ctx_cb(ctxBuf, sizeof(ctxBuf));
    } catch (...) {
        snprintf(ctxBuf, sizeof(ctxBuf), "(Failed to collect game context callback)");
    }
    if (ctxBuf[0]) {
        write_raw_unlocked("  --- LIVE GAME / ENGINE STATE AT CRASH ---\n");
        write_raw_unlocked(ctxBuf);
        if (ctxBuf[strlen(ctxBuf) - 1] != '\n') write_raw_unlocked("\n");
    }
}

void write_bug_report_footer_unlocked() {
    char buf[512];
    snprintf(buf, sizeof(buf),
        "  --- HOW TO REPORT THIS BUG ---\n"
        "  Please attach this entire file when reporting an issue:\n"
        "    %s\n"
        "  Also mention what you were doing right before the crash (menu, comic, level, settings).\n"
        "================================================================================\n\n",
        g_bl_path.c_str());
    write_raw_unlocked(buf);
}

LONG WINAPI spidey_unhandled_exception_filter(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    // Ignore benign debugger / thread-naming / OutputDebugString notifications.
    if (code == 0x40010006u || code == 0x406D1388u) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    if (g_bl_crashing.exchange(true)) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (!g_bl_file && !g_bl_path.empty()) {
        g_bl_file = fopen(g_bl_path.c_str(), "a");
    }
    if (!g_bl_file) return EXCEPTION_CONTINUE_SEARCH;

    char ts[32];
    format_timestamp(ts, sizeof(ts));
    DWORD64 addr = reinterpret_cast<DWORD64>(ep->ExceptionRecord->ExceptionAddress);
    std::string explanation = spidey_buglog_explain_code(code);

    char hdr[1024];
    snprintf(hdr, sizeof(hdr),
        "\n================================================================================\n"
        "  [CRASH REPORT] %s (%s | PID=%lu | TID=%lu)\n"
        "================================================================================\n"
        "  EXCEPTION CODE : 0x%08lX\n"
        "  WHY IT HAPPENED: %s\n"
        "  FAULT ADDRESS  : 0x%016llX\n",
        ts, g_bl_component.c_str(),
        (unsigned long)GetCurrentProcessId(), (unsigned long)GetCurrentThreadId(),
        (unsigned long)code, explanation.c_str(), (unsigned long long)addr);
    write_raw_unlocked(hdr);

    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        ULONG_PTR op = ep->ExceptionRecord->ExceptionInformation[0];
        ULONG_PTR target = ep->ExceptionRecord->ExceptionInformation[1];
        const char* opStr = (op == 0) ? "READING" : (op == 1) ? "WRITING" : (op == 8) ? "EXECUTING (DEP)" : "ACCESSING";
        const char* hint = "";
        if (target == 0) {
            hint = " -> NULL POINTER DEREFERENCE (code tried to use a nullptr!)";
        } else if (target < 0x10000ULL) {
            hint = " -> NEAR-NULL POINTER DEREFERENCE (struct/object pointer was NULL + field offset!)";
        } else if (target >= 0xFFFFFFFFFFFF0000ULL) {
            hint = " -> NEGATIVE/INVALID POINTER (corrupt index or sign-extended 32-bit address!)";
        }
        char avBuf[512];
        snprintf(avBuf, sizeof(avBuf),
            "  ACCESS DETAILS : Invalid memory access while %s address 0x%016llX%s\n",
            opStr, (unsigned long long)target, hint);
        write_raw_unlocked(avBuf);
    }

    HMODULE hMod = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(addr), &hMod) && hMod) {
        char modPath[MAX_PATH]{};
        GetModuleFileNameA(hMod, modPath, MAX_PATH);
        char modBuf[512];
        snprintf(modBuf, sizeof(modBuf),
            "  FAULT MODULE   : %s (+0x%llX)\n",
            modPath, (unsigned long long)(addr - reinterpret_cast<DWORD64>(hMod)));
        write_raw_unlocked(modBuf);
    }

    // Memory usage at crash time
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        char memBuf[256];
        snprintf(memBuf, sizeof(memBuf),
            "  PROCESS MEMORY : WorkingSet=%llu MB | PrivateCommit=%llu MB | PeakWorkingSet=%llu MB\n",
            (unsigned long long)(pmc.WorkingSetSize / (1024ULL * 1024ULL)),
            (unsigned long long)(pmc.PrivateUsage / (1024ULL * 1024ULL)),
            (unsigned long long)(pmc.PeakWorkingSetSize / (1024ULL * 1024ULL)));
        write_raw_unlocked(memBuf);
    }

    HANDLE proc = GetCurrentProcess();
    if (!g_bl_sym_init) {
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(proc, g_bl_dir.empty() ? nullptr : g_bl_dir.c_str(), TRUE);
        g_bl_sym_init = true;
    }

    char symBuf[sizeof(SYMBOL_INFO) + 256]{};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(symBuf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen   = 255;
    DWORD64 disp = 0;
    if (SymFromAddr(proc, addr, &disp, sym)) {
        char fBuf[512];
        snprintf(fBuf, sizeof(fBuf), "  CRASH FUNCTION : %s (+0x%llX)\n", sym->Name, (unsigned long long)disp);
        write_raw_unlocked(fBuf);
    }
    IMAGEHLP_LINE64 lineInfo{};
    lineInfo.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
    DWORD lineDisp = 0;
    if (SymGetLineFromAddr64(proc, addr, &lineDisp, &lineInfo)) {
        char lBuf[512];
        snprintf(lBuf, sizeof(lBuf), "  SOURCE LINE    : %s:%lu\n", lineInfo.FileName, (unsigned long)lineInfo.LineNumber);
        write_raw_unlocked(lBuf);
    }

#ifdef _M_X64
    if (ep->ContextRecord) {
        const CONTEXT& c = *ep->ContextRecord;
        char regBuf[512];
        snprintf(regBuf, sizeof(regBuf),
            "  --- CPU REGISTERS (x64) ---\n"
            "  RIP=%016llX  RSP=%016llX  RBP=%016llX  EFLAGS=%08lX\n"
            "  RAX=%016llX  RBX=%016llX  RCX=%016llX  RDX=%016llX\n"
            "  RSI=%016llX  RDI=%016llX  R8 =%016llX  R9 =%016llX\n"
            "  R10=%016llX  R11=%016llX  R12=%016llX  R13=%016llX\n"
            "  R14=%016llX  R15=%016llX\n",
            (unsigned long long)c.Rip, (unsigned long long)c.Rsp, (unsigned long long)c.Rbp, (unsigned long)c.EFlags,
            (unsigned long long)c.Rax, (unsigned long long)c.Rbx, (unsigned long long)c.Rcx, (unsigned long long)c.Rdx,
            (unsigned long long)c.Rsi, (unsigned long long)c.Rdi, (unsigned long long)c.R8,  (unsigned long long)c.R9,
            (unsigned long long)c.R10, (unsigned long long)c.R11, (unsigned long long)c.R12, (unsigned long long)c.R13,
            (unsigned long long)c.R14, (unsigned long long)c.R15);
        write_raw_unlocked(regBuf);
    }
#endif

    dump_game_context_unlocked();
    dump_stack_walk_unlocked(proc, GetCurrentThread(), ep->ContextRecord);
    write_bug_report_footer_unlocked();

    return EXCEPTION_CONTINUE_SEARCH;
}

void spidey_terminate_handler() {
    std::string reason = "Unknown unhandled C++ exception or std::terminate() called";
    try {
        if (auto ep = std::current_exception()) {
            std::rethrow_exception(ep);
        }
    } catch (const std::exception& e) {
        reason = std::string("Uncaught C++ std::exception: ") + e.what();
    } catch (...) {
        reason = "Uncaught non-standard C++ exception";
    }

    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (g_bl_file) {
        write_raw_unlocked("\n================================================================================\n");
        write_line_unlocked(SPIDEY_LOG_CRASH, "TERMINATE", reason.c_str());
        dump_game_context_unlocked();

        CONTEXT ctx{};
        RtlCaptureContext(&ctx);
        HANDLE proc = GetCurrentProcess();
        if (!g_bl_sym_init) {
            SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
            SymInitialize(proc, g_bl_dir.empty() ? nullptr : g_bl_dir.c_str(), TRUE);
            g_bl_sym_init = true;
        }
        dump_stack_walk_unlocked(proc, GetCurrentThread(), &ctx);
        write_bug_report_footer_unlocked();
    }
    std::abort();
}

void spidey_signal_handler(int sig) {
    if (g_bl_crashing.exchange(true)) {
        _exit(128 + sig);
    }
    const char* name = "UNKNOWN_SIGNAL";
    const char* why  = "Process received a fatal C runtime signal.";
    switch (sig) {
        case SIGABRT: name = "SIGABRT"; why = "Abort called (assertion failure, std::terminate, or heap/CRT fatal check)."; break;
        case SIGSEGV: name = "SIGSEGV"; why = "Segmentation fault (invalid memory read/write or null pointer dereference)."; break;
        case SIGFPE:  name = "SIGFPE";  why = "Floating-point or integer arithmetic fault (e.g. divide by zero)."; break;
        case SIGILL:  name = "SIGILL";  why = "Illegal CPU instruction (corrupt jump target or unsupported instruction)."; break;
    }

    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (g_bl_file) {
        char buf[512];
        snprintf(buf, sizeof(buf),
            "\n================================================================================\n"
            "  [FATAL SIGNAL] %s (signal=%d)\n"
            "  WHY IT HAPPENED: %s\n",
            name, sig, why);
        write_raw_unlocked(buf);
        dump_game_context_unlocked();

        CONTEXT ctx{};
        RtlCaptureContext(&ctx);
        HANDLE proc = GetCurrentProcess();
        if (!g_bl_sym_init) {
            SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
            SymInitialize(proc, g_bl_dir.empty() ? nullptr : g_bl_dir.c_str(), TRUE);
            g_bl_sym_init = true;
        }
        dump_stack_walk_unlocked(proc, GetCurrentThread(), &ctx);
        write_bug_report_footer_unlocked();
    }
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

} // namespace

std::string spidey_buglog_explain_code(uint32_t code) {
    switch (code) {
        case 0x00000000u: return "Normal clean exit (0 - no error).";
        case 0xC0000005u: return "Access Violation (invalid memory read/write or NULL pointer dereference).";
        case 0xC0000374u: return "Windows Heap Corruption (double-free, buffer overrun, or concurrent unsynchronized native call).";
        case 0xC00000FDu: return "Stack Overflow (infinite recursion or excessive stack allocation).";
        case 0xC0000094u: return "Integer Divide by Zero.";
        case 0xC000008Eu: return "Floating-Point Divide by Zero.";
        case 0xC000001Du: return "Illegal Instruction (corrupt function pointer or jump to invalid code).";
        case 0xC0000409u: return "Stack Buffer Overrun / CRT Fast-Fail Security Check.";
        case 0xC0000135u: return "Missing Required DLL (a required runtime DLL such as SDL2.dll or FidelityFX DLL was not found).";
        case 0xC000007Bu: return "Bad Image Format (32-bit vs 64-bit DLL mismatch or corrupted DLL).";
        case 0xC000013Au: return "Terminated by Console Close / Ctrl+C.";
        case 0x80000003u: return "Breakpoint / Debug Assertion Hit.";
        case 0xE06D7363u: return "Unhandled C++ Exception (MSVC C++ throw not caught).";
        case 0x40000015u: return "Fatal Application Exit (std::abort / CRT terminate).";
        default: {
            char b[160];
            snprintf(b, sizeof(b), "Unexpected termination with Windows status/exit code 0x%08X (%u).", code, code);
            return b;
        }
    }
}

extern "C" {

void spidey_buglog_init(const char* componentName, int argc, char** argv, bool rotateExisting) {
    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (g_bl_inited) return;

    g_bl_component = (componentName && componentName[0]) ? componentName : "SpideyApp";

    char exePath[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    fs::path ep(exePath);
    fs::path dir = ep.parent_path();
    g_bl_dir       = dir.string();
    g_bl_path      = (dir / "spidey_bug_report.log").string();
    g_bl_prev_path = (dir / "spidey_bug_report_prev.log").string();

    if (rotateExisting) {
        std::error_code ec;
        if (fs::exists(g_bl_path, ec) && fs::file_size(g_bl_path, ec) > 0) {
            fs::remove(g_bl_prev_path, ec);
            fs::rename(g_bl_path, g_bl_prev_path, ec);
        }
        g_bl_file = fopen(g_bl_path.c_str(), "w");
    } else {
        // Append to launcher's active session log if it exists and is < 8 MB; otherwise start fresh.
        std::error_code ec;
        bool tooBig = fs::exists(g_bl_path, ec) && fs::file_size(g_bl_path, ec) > (8ULL * 1024ULL * 1024ULL);
        if (tooBig) {
            fs::remove(g_bl_prev_path, ec);
            fs::rename(g_bl_path, g_bl_prev_path, ec);
            g_bl_file = fopen(g_bl_path.c_str(), "w");
        } else {
            g_bl_file = fopen(g_bl_path.c_str(), "a");
        }
    }

    g_bl_inited = true;
    if (!g_bl_file) return;

    char ts[32];
    format_timestamp(ts, sizeof(ts));
    char cwd[MAX_PATH]{};
    GetCurrentDirectoryA(MAX_PATH, cwd);

    std::string cmdline;
    for (int i = 0; i < argc && argv; ++i) {
        if (i > 0) cmdline += " ";
        cmdline += argv[i] ? argv[i] : "";
    }

    fprintf(g_bl_file,
        "================================================================================\n"
        "  SPIDER-MAN (2000) HD RECOMPILATION - DIAGNOSTIC & BUG REPORT LOG\n"
        "  Session Start : %s\n"
        "  Component     : %s (PID=%lu)\n"
        "  Executable    : %s\n"
        "  Log Location  : %s\n"
        "  Working Dir   : %s\n"
        "  Command Line  : %s\n"
        "================================================================================\n",
        ts, g_bl_component.c_str(), (unsigned long)GetCurrentProcessId(),
        exePath, g_bl_path.c_str(), cwd, cmdline.c_str());
    fflush(g_bl_file);
}

void spidey_buglog_shutdown(const char* reason) {
    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (!g_bl_file) return;
    write_line_unlocked(SPIDEY_LOG_INFO, "EXIT", reason ? reason : "Clean shutdown");
    fprintf(g_bl_file, "-------------------- END OF %s SESSION --------------------\n\n", g_bl_component.c_str());
    fflush(g_bl_file);
    fclose(g_bl_file);
    g_bl_file = nullptr;
    g_bl_inited = false;
}

void spidey_buglog_set_crash_context_cb(SpideyCrashContextCallback cb) {
    std::lock_guard<std::mutex> lk(g_bl_mtx);
    g_bl_ctx_cb = cb;
}

void spidey_buglog_install_crash_handlers(void) {
    SetUnhandledExceptionFilter(spidey_unhandled_exception_filter);
    std::set_terminate(spidey_terminate_handler);
    std::signal(SIGABRT, spidey_signal_handler);
    std::signal(SIGSEGV, spidey_signal_handler);
    std::signal(SIGFPE,  spidey_signal_handler);
    std::signal(SIGILL,  spidey_signal_handler);
}

void spidey_buglog_write(int level, const char* tag, const char* fmt, ...) {
    if (!fmt) return;
    char msg[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    // Trim trailing CR/LF so every entry is cleanly formatted on one timestamped line.
    size_t len = strlen(msg);
    while (len > 0 && (msg[len - 1] == '\n' || msg[len - 1] == '\r')) {
        msg[--len] = '\0';
    }

    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (!g_bl_file) return;
    write_line_unlocked(level, tag, msg);
}

void spidey_buglog_dump_system_info(void) {
    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (!g_bl_file) return;

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    GlobalMemoryStatusEx(&ms);

    DEVMODEA dm{};
    dm.dmSize = sizeof(dm);
    EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm);

    char buf[512];
    snprintf(buf, sizeof(buf), "OS: %s", get_os_version_string().c_str());
    write_line_unlocked(SPIDEY_LOG_INFO, "SYS", buf);

    snprintf(buf, sizeof(buf), "CPU: %s (%lu logical cores)", get_cpu_brand().c_str(), (unsigned long)si.dwNumberOfProcessors);
    write_line_unlocked(SPIDEY_LOG_INFO, "SYS", buf);

    snprintf(buf, sizeof(buf), "RAM: %llu MB available / %llu MB total (%lu%% in use)",
        (unsigned long long)(ms.ullAvailPhys / (1024ULL * 1024ULL)),
        (unsigned long long)(ms.ullTotalPhys / (1024ULL * 1024ULL)),
        (unsigned long)ms.dwMemoryLoad);
    write_line_unlocked(SPIDEY_LOG_INFO, "SYS", buf);

    snprintf(buf, sizeof(buf), "Display: %lux%lu @ %lu Hz (%lu-bit)",
        (unsigned long)dm.dmPelsWidth, (unsigned long)dm.dmPelsHeight,
        (unsigned long)dm.dmDisplayFrequency, (unsigned long)dm.dmBitsPerPel);
    write_line_unlocked(SPIDEY_LOG_INFO, "SYS", buf);

    dump_gpu_adapters_unlocked();

    // Check essential runtime DLLs right next to the executable
    const char* dlls[] = {
        "SDL2.dll",
        "dxcompiler.dll",
        "dxil.dll",
        "amd_fidelityfx_loader_dx12.dll",
        "amd_fidelityfx_upscaler_dx12.dll",
        "amd_fidelityfx_loader_vk.dll",
        "amd_fidelityfx_upscaler_vk.dll"
    };
    std::string dllSummary = "Runtime DLLs in launcher folder:";
    for (const char* d : dlls) {
        std::error_code ec;
        bool ok = fs::exists(fs::path(g_bl_dir) / d, ec);
        dllSummary += std::string(" ") + d + (ok ? "=OK" : "=MISSING");
    }
    write_line_unlocked(SPIDEY_LOG_INFO, "DLL", dllSummary.c_str());
}

void spidey_buglog_dump_file(const char* label, const char* filePath) {
    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (!g_bl_file || !filePath) return;
    std::ifstream in(filePath);
    if (!in.is_open()) {
        char buf[512];
        snprintf(buf, sizeof(buf), "%s not found at %s", label ? label : "File", filePath);
        write_line_unlocked(SPIDEY_LOG_WARN, "CFG", buf);
        return;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string body = ss.str();
    if (body.size() > 8192) body.resize(8192);
    char hdr[512];
    snprintf(hdr, sizeof(hdr), "--- %s (%s) ---", label ? label : "Config", filePath);
    write_line_unlocked(SPIDEY_LOG_INFO, "CFG", hdr);
    write_raw_unlocked(body.c_str());
    if (!body.empty() && body.back() != '\n') write_raw_unlocked("\n");
    write_raw_unlocked("--- END CONFIG ---\n");
}

void spidey_buglog_log_process_exit(const char* procName, uint32_t exitCode) {
    std::string why = spidey_buglog_explain_code(exitCode);
    int lvl = (exitCode == 0) ? SPIDEY_LOG_INFO : SPIDEY_LOG_CRASH;
    spidey_buglog_write(lvl, "PROC", "%s exited with code 0x%08X (%u) -> %s",
        procName ? procName : "Process", exitCode, exitCode, why.c_str());
}

const char* spidey_buglog_get_path(void) {
    return g_bl_path.c_str();
}

const char* spidey_buglog_get_dir(void) {
    return g_bl_dir.c_str();
}

} // extern "C"

#else // POSIX / Linux implementation

#include "spidey_paths.h"

#include <atomic>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <exception>
#include <execinfo.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <pthread.h>
#include <sstream>
#include <string>
#include <sys/time.h>
#include <sys/utsname.h>
#include <unistd.h>

namespace {

namespace fs = std::filesystem;

std::mutex                 g_bl_mtx;
std::string                g_bl_dir;
std::string                g_bl_path;
std::string                g_bl_prev_path;
std::string                g_bl_component = "SpideyApp";
FILE*                      g_bl_file      = nullptr;
bool                       g_bl_inited    = false;
std::atomic<bool>          g_bl_crashing{ false };
SpideyCrashContextCallback g_bl_ctx_cb    = nullptr;

const char* level_to_str(int level) {
    switch (level) {
        case SPIDEY_LOG_DEBUG: return "DEBUG";
        case SPIDEY_LOG_INFO:  return "INFO ";
        case SPIDEY_LOG_PERF:  return "PERF ";
        case SPIDEY_LOG_WARN:  return "WARN ";
        case SPIDEY_LOG_BUG:   return "BUG  ";
        case SPIDEY_LOG_ERROR: return "ERROR";
        case SPIDEY_LOG_CRASH: return "CRASH";
        default:               return "INFO ";
    }
}

void format_timestamp(char* buf, size_t sz) {
    struct timeval tv{};
    gettimeofday(&tv, nullptr);
    struct tm ltm{};
    localtime_r(&tv.tv_sec, &ltm);
    snprintf(buf, sz, "%04d-%02d-%02d %02d:%02d:%02d.%03d",
        ltm.tm_year + 1900, ltm.tm_mon + 1, ltm.tm_mday,
        ltm.tm_hour, ltm.tm_min, ltm.tm_sec,
        static_cast<int>(tv.tv_usec / 1000));
}

void write_raw_unlocked(const char* text) {
    if (!g_bl_file || !text) return;
    fseek(g_bl_file, 0, SEEK_END);
    fputs(text, g_bl_file);
    fflush(g_bl_file);
}

void write_line_unlocked(int level, const char* tag, const char* msg) {
    if (!g_bl_file) return;
    fseek(g_bl_file, 0, SEEK_END);
    char ts[32];
    format_timestamp(ts, sizeof(ts));
    unsigned long tid = static_cast<unsigned long>(pthread_self()) & 0xFFFFFFFFul;
    fprintf(g_bl_file, "[%s] [%s] [%s|T%lu] [%s] %s\n",
        ts, level_to_str(level), g_bl_component.c_str(), tid,
        tag ? tag : "GEN", msg ? msg : "");
    fflush(g_bl_file);
}

void dump_posix_backtrace_unlocked() {
    if (!g_bl_file) return;
    void* frames[48]{};
    int n = backtrace(frames, 48);
    char** syms = backtrace_symbols(frames, n);
    fprintf(g_bl_file, "  --- CALL STACK (Most Recent Call First) ---\n");
    for (int i = 0; i < n; ++i) {
        Dl_info info{};
        if (dladdr(frames[i], &info) && info.dli_sname) {
            ptrdiff_t off = static_cast<const char*>(frames[i]) - static_cast<const char*>(info.dli_saddr);
            fprintf(g_bl_file, "  #%02d  %p  %s (%s+0x%tx)\n",
                i, frames[i], info.dli_fname ? info.dli_fname : "?", info.dli_sname, off);
        } else {
            fprintf(g_bl_file, "  #%02d  %p  %s\n", i, frames[i], (syms && syms[i]) ? syms[i] : "?");
        }
    }
    if (syms) free(syms);
    fflush(g_bl_file);
}

void spidey_posix_signal_handler(int sig) {
    if (g_bl_crashing.exchange(true)) _exit(128 + sig);
    const char* name = "UNKNOWN";
    const char* why  = "Fatal POSIX signal";
    switch (sig) {
        case SIGSEGV: name = "SIGSEGV"; why = "Segmentation fault (invalid memory read/write or nullptr)."; break;
        case SIGABRT: name = "SIGABRT"; why = "Abnormal termination (abort() / assertion / std::terminate)."; break;
        case SIGFPE:  name = "SIGFPE";  why = "Floating-point or integer divide-by-zero exception."; break;
        case SIGILL:  name = "SIGILL";  why = "Illegal CPU instruction (corrupt jump target)."; break;
        case SIGBUS:  name = "SIGBUS";  why = "Bus error (misaligned or unmapped memory access)."; break;
    }
    if (g_bl_file) {
        char ts[32];
        format_timestamp(ts, sizeof(ts));
        fprintf(g_bl_file,
            "\n================================================================================\n"
            "  [CRASH REPORT - SIGNAL] %s (%s | PID=%d)\n"
            "================================================================================\n"
            "  SIGNAL         : %s (%d)\n"
            "  WHY IT HAPPENED: %s\n",
            ts, g_bl_component.c_str(), (int)getpid(), name, sig, why);
        if (g_bl_ctx_cb) {
            char ctxBuf[2048]{};
            g_bl_ctx_cb(ctxBuf, sizeof(ctxBuf));
            if (ctxBuf[0]) fprintf(g_bl_file, "  --- LIVE GAME / ENGINE STATE AT CRASH ---\n%s\n", ctxBuf);
        }
        dump_posix_backtrace_unlocked();
        fprintf(g_bl_file, "================================================================================\n\n");
        fflush(g_bl_file);
    }
    _exit(128 + sig);
}

void spidey_posix_terminate_handler() {
    if (g_bl_crashing.exchange(true)) _exit(1);
    std::string reason = "Unknown unhandled C++ exception or std::terminate() called";
    if (auto eptr = std::current_exception()) {
        try { std::rethrow_exception(eptr); }
        catch (const std::exception& e) { reason = std::string("Unhandled std::exception: ") + e.what(); }
        catch (...) { reason = "Unhandled non-std C++ exception"; }
    }
    if (g_bl_file) {
        char ts[32];
        format_timestamp(ts, sizeof(ts));
        fprintf(g_bl_file,
            "\n================================================================================\n"
            "  [CRASH REPORT - C++ EXCEPTION] %s (%s | PID=%d)\n"
            "================================================================================\n"
            "  WHY IT HAPPENED: %s\n",
            ts, g_bl_component.c_str(), (int)getpid(), reason.c_str());
        dump_posix_backtrace_unlocked();
        fprintf(g_bl_file, "================================================================================\n\n");
        fflush(g_bl_file);
    }
    _exit(1);
}

} // namespace

std::string spidey_buglog_explain_code(uint32_t exitCode) {
    if (exitCode == 0) return "Clean normal exit.";
    if (exitCode > 128 && exitCode < 160) {
        int sig = static_cast<int>(exitCode - 128);
        if (sig == SIGSEGV) return "Terminated by SIGSEGV (Segmentation Fault).";
        if (sig == SIGABRT) return "Terminated by SIGABRT (Abort / Assertion).";
        if (sig == SIGILL)  return "Terminated by SIGILL (Illegal Instruction).";
        if (sig == SIGFPE)  return "Terminated by SIGFPE (Arithmetic Exception).";
        if (sig == SIGKILL) return "Forcefully killed (SIGKILL).";
        return "Terminated by signal " + std::to_string(sig) + ".";
    }
    return "Exited with non-zero status code " + std::to_string(exitCode) + ".";
}

extern "C" {

void spidey_buglog_init(const char* componentName, int argc, char** argv, bool rotateExisting) {
    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (g_bl_inited) return;

    g_bl_component = (componentName && componentName[0]) ? componentName : "SpideyApp";

    std::error_code ec;
    fs::path dir(spidey_data_dir());
    fs::create_directories(dir, ec);
    g_bl_dir       = dir.string();
    g_bl_path      = (dir / "spidey_bug_report.log").string();
    g_bl_prev_path = (dir / "spidey_bug_report_prev.log").string();

    if (rotateExisting) {
        if (fs::exists(g_bl_path, ec) && fs::file_size(g_bl_path, ec) > 0) {
            fs::remove(g_bl_prev_path, ec);
            fs::rename(g_bl_path, g_bl_prev_path, ec);
        }
        g_bl_file = fopen(g_bl_path.c_str(), "w");
    } else {
        bool tooBig = fs::exists(g_bl_path, ec) && fs::file_size(g_bl_path, ec) > (8ULL * 1024ULL * 1024ULL);
        if (tooBig) {
            fs::remove(g_bl_prev_path, ec);
            fs::rename(g_bl_path, g_bl_prev_path, ec);
            g_bl_file = fopen(g_bl_path.c_str(), "w");
        } else {
            g_bl_file = fopen(g_bl_path.c_str(), "a");
        }
    }

    g_bl_inited = true;
    if (!g_bl_file) return;

    char ts[32];
    format_timestamp(ts, sizeof(ts));
    char exePath[PATH_MAX]{};
    ssize_t elen = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (elen > 0) exePath[elen] = '\0';
    char cwd[PATH_MAX]{};
    if (!getcwd(cwd, sizeof(cwd))) cwd[0] = '\0';

    std::string cmdline;
    for (int i = 0; i < argc && argv; ++i) {
        if (i > 0) cmdline += " ";
        cmdline += argv[i] ? argv[i] : "";
    }

    fprintf(g_bl_file,
        "================================================================================\n"
        "  SPIDER-MAN (2000) HD RECOMPILATION - DIAGNOSTIC & BUG REPORT LOG (LINUX)\n"
        "  Session Start : %s\n"
        "  Component     : %s (PID=%d)\n"
        "  Executable    : %s\n"
        "  Log Location  : %s\n"
        "  Working Dir   : %s\n"
        "  Command Line  : %s\n"
        "================================================================================\n",
        ts, g_bl_component.c_str(), (int)getpid(),
        exePath, g_bl_path.c_str(), cwd, cmdline.c_str());
    fflush(g_bl_file);
}

void spidey_buglog_shutdown(const char* reason) {
    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (!g_bl_file) return;
    write_line_unlocked(SPIDEY_LOG_INFO, "EXIT", reason ? reason : "Clean shutdown");
    fprintf(g_bl_file, "-------------------- END OF %s SESSION --------------------\n\n", g_bl_component.c_str());
    fflush(g_bl_file);
    fclose(g_bl_file);
    g_bl_file = nullptr;
    g_bl_inited = false;
}

void spidey_buglog_set_crash_context_cb(SpideyCrashContextCallback cb) {
    std::lock_guard<std::mutex> lk(g_bl_mtx);
    g_bl_ctx_cb = cb;
}

void spidey_buglog_install_crash_handlers(void) {
    std::set_terminate(spidey_posix_terminate_handler);
    std::signal(SIGABRT, spidey_posix_signal_handler);
    std::signal(SIGSEGV, spidey_posix_signal_handler);
    std::signal(SIGFPE,  spidey_posix_signal_handler);
    std::signal(SIGILL,  spidey_posix_signal_handler);
    std::signal(SIGBUS,  spidey_posix_signal_handler);
}

void spidey_buglog_write(int level, const char* tag, const char* fmt, ...) {
    if (!fmt) return;
    char msg[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    size_t len = strlen(msg);
    while (len > 0 && (msg[len - 1] == '\n' || msg[len - 1] == '\r')) msg[--len] = '\0';

    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (!g_bl_file) return;
    write_line_unlocked(level, tag, msg);
}

void spidey_buglog_dump_system_info(void) {
    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (!g_bl_file) return;

    struct utsname u{};
    if (uname(&u) == 0) {
        char buf[512];
        snprintf(buf, sizeof(buf), "OS: %s %s %s (%s)", u.sysname, u.release, u.version, u.machine);
        write_line_unlocked(SPIDEY_LOG_INFO, "SYS", buf);
    }

    long ncpus = sysconf(_SC_NPROCESSORS_ONLN);
    std::string cpu_model = "Unknown CPU";
    {
        std::ifstream ci("/proc/cpuinfo");
        std::string line;
        while (std::getline(ci, line)) {
            if (line.rfind("model name", 0) == 0) {
                auto pos = line.find(':');
                if (pos != std::string::npos) {
                    cpu_model = line.substr(pos + 1);
                    while (!cpu_model.empty() && cpu_model.front() == ' ') cpu_model.erase(cpu_model.begin());
                }
                break;
            }
        }
    }
    char cbuf[512];
    snprintf(cbuf, sizeof(cbuf), "CPU: %s (%ld logical cores)", cpu_model.c_str(), ncpus);
    write_line_unlocked(SPIDEY_LOG_INFO, "SYS", cbuf);

    unsigned long long memTotalKb = 0, memAvailKb = 0;
    {
        std::ifstream mi("/proc/meminfo");
        std::string k;
        unsigned long long v = 0;
        std::string unit;
        while (mi >> k >> v >> unit) {
            if (k == "MemTotal:")     memTotalKb = v;
            else if (k == "MemAvailable:") memAvailKb = v;
        }
    }
    snprintf(cbuf, sizeof(cbuf), "RAM: %llu MB available / %llu MB total",
        memAvailKb / 1024ULL, memTotalKb / 1024ULL);
    write_line_unlocked(SPIDEY_LOG_INFO, "SYS", cbuf);
}

void spidey_buglog_dump_file(const char* label, const char* filePath) {
    std::lock_guard<std::mutex> lk(g_bl_mtx);
    if (!g_bl_file || !filePath) return;
    std::ifstream in(filePath);
    if (!in.is_open()) {
        char buf[512];
        snprintf(buf, sizeof(buf), "%s not found at %s", label ? label : "File", filePath);
        write_line_unlocked(SPIDEY_LOG_WARN, "CFG", buf);
        return;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string body = ss.str();
    if (body.size() > 8192) body.resize(8192);
    char hdr[512];
    snprintf(hdr, sizeof(hdr), "--- %s (%s) ---", label ? label : "Config", filePath);
    write_line_unlocked(SPIDEY_LOG_INFO, "CFG", hdr);
    write_raw_unlocked(body.c_str());
    if (!body.empty() && body.back() != '\n') write_raw_unlocked("\n");
    write_raw_unlocked("--- END CONFIG ---\n");
}

void spidey_buglog_log_process_exit(const char* procName, uint32_t exitCode) {
    std::string why = spidey_buglog_explain_code(exitCode);
    int lvl = (exitCode == 0) ? SPIDEY_LOG_INFO : SPIDEY_LOG_CRASH;
    spidey_buglog_write(lvl, "PROC", "%s exited with code 0x%08X (%u) -> %s",
        procName ? procName : "Process", exitCode, exitCode, why.c_str());
}

const char* spidey_buglog_get_path(void) {
    return g_bl_path.c_str();
}

const char* spidey_buglog_get_dir(void) {
    return g_bl_dir.c_str();
}

} // extern "C"

#endif // _WIN32
