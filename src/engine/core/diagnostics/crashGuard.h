#ifndef __IB_CRASH_GUARD_H__
#define __IB_CRASH_GUARD_H__

// ibCrashGuard — headless crash diagnostics. Pure functional, no wx UI.
//
// Layering:
//   - backend  (this module): SEH filter / signal handlers / minidump
//                             writer / std::set_terminate / log files /
//                             platform-native message-box. Linkable
//                             from any binary regardless of frontend.
//   - deskgui/app.h:          header-only ibWxApp base. wxApp +
//                             wxMessageBox + wxLog pre-wired
//                             pipeline on top of this guard. Inherited
//                             by the desktop's programs.
//   - console (daemon-class): this guard alone — no wx UI, just dumps
//                             and log files.
//
// What this module DOES:
//   - SetUnhandledExceptionFilter (Windows) for persistent minidumps.
//   - SIGABRT (Windows): every terminate ends in abort — on any thread
//     and any fiber — and abort writes the reason and a minidump.
//   - sigaction for SIGSEGV/SIGABRT/SIGFPE/SIGILL/SIGBUS (POSIX) with
//     async-signal-safe backtrace log.
//   - std::set_terminate (POSIX) for C++ throws nobody caught.
//   - Process-native message-box (MessageBoxW on Win, stderr on POSIX) —
//     usable from any thread, no main-loop dependency.
//   - Headless WrapStartup: try/catch + log + native message.
//
// What this module DOES NOT do (delegated to wx-aware layer):
//   - wxMessageBox.
//   - wxApp::OnExceptionInMainLoop / OnUnhandled.
//   - wxTheApp->CallAfter marshalling.

#include "core/core.h"
#include <functional>
#include <utility>      // std::forward — the journal's parameter pack

namespace ibCrashGuard {

// One-shot install. Call FIRST from main / wxApp::OnInit before anything
// that can throw or fault. exeName seeds the dump-file prefix:
// `crashdumps/<exeName>_<pid>_<stamp>_<seq>.dmp`.
//
// Idempotent — second Install with a different exeName updates the
// label but does not re-register handlers.
CORE_API void Install(const ibString& exeName);

// The POSIX handlers run on an alternate stack, so a stack overflow —
// a fiber's guard page arrives as SIGSEGV — can still be written down.
// The stack is per thread. Install arms the calling thread; a thread
// that switches fibers arms itself from ibFiber::ConvertThread.
// On Windows the unhandled filter writes the dump from a helper thread.
// The guard page is not restored there: that belongs after an unwind.
CORE_API void ArmCurrentThread();

// The process's id as the system numbers it — what the dumps and the journal's file are named with.
CORE_API unsigned int CurrentPidPortable();

// The calling thread's id as the system numbers it — what a debugger, a profiler and the dumps show; the journal's
// lines carry it too. Windows: GetCurrentThreadId; Linux: gettid; macOS: pthread_threadid_np.
CORE_API unsigned long CurrentTidPortable();


// Append `message` to `<exeName>_startup.log` next to the binary. No UI.
// Frontend / web / console wrappers add their own user-visible surface.
CORE_API void LogStartupError(const ibString& exeName,
                                  const ibString& message);

// Append `diag` to `<exeName>_unhandled.log`. No UI.
CORE_API void LogUnhandledException(const ibString& exeName,
                                        const ibString& diag);

// AN ASSERTION THAT FAILED (ibASSERT, coreApi.h - and wx's own in a window's program, ibWxApp::OnAssertFailure) is said
// by the handler set here, on the thread it failed on; none set: the journal at Info and stderr, never a window - the
// caller may be no person. Once per place either way: one in a paint handler fails at every paint. `where` is the file
// and line, and the function when known. A program that shows it (a dialog) sets one and takes it to its window itself.
// The handler set before is returned.
using ibAssertHandler = void (*)(const ibString& where, const ibString& condition, const ibString& message);
CORE_API ibAssertHandler SetAssertHandler(ibAssertHandler handler);

// Platform-native message box that does NOT depend on wx state. Safe
// from any thread; safe before wxApp construction and after wxApp
// teardown. On Windows: MessageBoxW (MB_TASKMODAL). On POSIX: writes
// "[caption] message" to stderr.
//
// Frontend / web layers should still prefer wxMessageBox or HTTP-500
// responses while the higher-level state is alive; this is the bottom
// fallback for startup failure / background-thread faults / post-exit.
CORE_API void PlatformNativeMessage(const ibString& caption,
                                       const ibString& message);

// Force-terminate the current process without running destructors or
// atexit handlers. Use only after a fault has already torn diagnostic
// state — never as a normal exit path. Windows: TerminateProcess;
// POSIX: _Exit.
CORE_API void TerminateProcessFast(int exitCode);

// THE PROCESS WAS ASKED TO STOP — SIGINT, SIGTERM, a console closing, the debugger or the cluster letting go — and is
// leaving: one fact, whoever said it (async-signal-safe: one lock-free store). A server's serving loop reads it, and so
// does a background thread whose failure would otherwise be a crash. The database client has a SIGTERM handler of its
// own (Firebird's: every attachment shut down at once), so a statement may fail before the program has begun its
// ordered stop; a failure then is the stop, not a fault. Firebird's shutdown on a signal is refused since 2026-11-12
// (firebirdInterface.cpp, RefuseSignalShutdown): its attachments live until the program lets them go.
CORE_API void MarkStopRequested() noexcept;
CORE_API bool IsStopRequested() noexcept;

// …AND THE SIGNALS THAT SAY SO: SIGINT, SIGTERM, Ctrl+Break on Windows. The first marks the stop and calls `wake`, in
// the signal's context, for whoever does not look at the fact by itself (a window's main loop). It also gives the
// signals back to their default action, so a second one ends the process: a program busy where it cannot look, or
// stuck in its stop, can still be ended the way it always could. Installed BEFORE a base opens: the database client,
// installing its handler at the first attachment, keeps this one and calls it too.
CORE_API void InstallStopSignals(void (*wake)(int) = nullptr);
// …and that the stop is done. A console window closing, a logoff or a shutdown on Windows ends the process the moment it is
// answered, so InstallStopSignals answers it once this is said, or once the seconds the system grants are over: the bases
// were cut off with their sessions in hand (2026-10-06), and a cluster left its token behind, as if it were running
// (2026-12-27).
CORE_API void MarkStopped() noexcept;

// Headless WrapStartup — runs `body` inside a try/catch, logs any
// escape to `<exeName>_startup.log` AND surfaces a PlatformNativeMessage.
// Returns body's int on success, 1 on caught error. ibWxApp::OnRun
// wraps DoOnRun with a wx-aware variant that prefers wxMessageBox
// over PlatformNativeMessage; for console / appserver / wes, this is the
// direct path.
CORE_API int WrapStartup(const ibString& exeName,
                             std::function<int()> body);

// ⭐ A DUMP RIGHT NOW, with nothing wrong yet — the process keeps running. Written when something
// reports a failure it can still walk away from: by the time a person reads the journal line, the
// state that produced it is long gone, and this is the only way to keep it.
//
// `kindSuffix` goes into the file name beside the pid and the stamp, so a deliberate dump is
// distinguishable from a crash one at a glance. No-op off Windows for now — the POSIX side writes a
// backtrace from its signal handler and has no equivalent "snapshot me" call.
CORE_API void WriteDumpNow(const ibString& kindSuffix);

// Where this process writes its dump files. Resolved on first Install,
// stable for the rest of the process. ibWxApp::OnFatalException quotes
// this path in its background-thread "we crashed, look here" message.
CORE_API ibString GetCrashDir();

} // namespace ibCrashGuard

#endif // __IB_CRASH_GUARD_H__
