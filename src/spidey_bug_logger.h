#pragma once

#include <cstdint>
#include <string>

#ifdef __cplusplus
extern "C" {
#endif

// Severity levels for spidey_bug_report.log (always written right next to SpideyLauncher.exe / SpideyHDRecomp.exe)
enum SpideyLogLevel {
    SPIDEY_LOG_DEBUG = 0,
    SPIDEY_LOG_INFO  = 1,
    SPIDEY_LOG_PERF  = 2,
    SPIDEY_LOG_WARN  = 3,
    SPIDEY_LOG_BUG   = 4,
    SPIDEY_LOG_ERROR = 5,
    SPIDEY_LOG_CRASH = 6
};

// Optional callback registered by SpideyHDRecomp to dump live N64/RT64 state during crashes or bug traps.
typedef void (*SpideyCrashContextCallback)(char* outBuf, size_t outBufSize);

// Initialize the bug report logger in the exact directory of the running executable.
// - componentName: e.g. "SpideyLauncher" or "SpideyHDRecomp"
// - rotateExisting: if true, moves any existing spidey_bug_report.log to spidey_bug_report_prev.log
//   before opening a new session log (Launcher passes true; Game passes false so it appends into the
//   same session log started by the Launcher, or starts fresh if none exists).
void spidey_buglog_init(const char* componentName, int argc, char** argv, bool rotateExisting);

// Flush and write a clean session footer on graceful shutdown.
void spidey_buglog_shutdown(const char* reason);

// Register callback that prints live game/N64/RT64 state when a crash or bug occurs.
void spidey_buglog_set_crash_context_cb(SpideyCrashContextCallback cb);

// Install unhandled Windows exception filter, C++ std::terminate handler, and C signal traps
// (SIGABRT, SIGSEGV, SIGFPE, SIGILL) that write a complete symbolized crash analysis + "why it happened".
void spidey_buglog_install_crash_handlers(void);

// Thread-safe printf-style structured log entry (auto-timestamped & flushed immediately).
void spidey_buglog_write(int level, const char* tag, const char* fmt, ...);

// Dump full hardware/OS/GPU/display/DLL snapshot to the log.
void spidey_buglog_dump_system_info(void);

// Dump contents of a JSON/text file (e.g. spidey_settings.json) into the log for bug reports.
void spidey_buglog_dump_file(const char* label, const char* filePath);

// Log a plain-English analysis of a Windows process exit code (useful when Launcher sees game exit/crash).
void spidey_buglog_log_process_exit(const char* procName, uint32_t exitCode);

// Returns full path to "<exe_dir>\spidey_bug_report.log".
const char* spidey_buglog_get_path(void);

// Returns full directory path containing the executable and log file ("<exe_dir>").
const char* spidey_buglog_get_dir(void);

#ifdef __cplusplus
}

// Convenience C++ helper returning a plain-English explanation of a Windows exit/exception code.
std::string spidey_buglog_explain_code(uint32_t code);
#endif
