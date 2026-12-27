#include "crashGuard.h"

#include "journal.h"                 // the technology journal opens with the guard, before anything else
#include "core/core_exception.h"         // ibCoreException — a refusal, named as such in the dump's reason
#include "core/fileSystem.h"        // crashdumps/ sits with the journal, in the diagnostic folder

#include "core/fdatetime.h"         // ibDateTime — the stamp a dump and a log line carry

#include <fstream>
#include <atomic>
#include <cstdarg>      // va_list — the journal's vararg door
#include <cstdint>      // std::uint64_t — a thread's id on macOS
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
#include <set>          // ibAssertFailure - the places already said
#include <string>
#include <utility>

#ifdef __IBMSW__
#include <windows.h>
#include <dbghelp.h>
#include <intrin.h>     // _ReturnAddress — where abort handed over, the dump's exception address
#pragma comment(lib, "dbghelp.lib")
#else
// POSIX backtrace — glibc + macOS libSystem. FreeBSD same header.
// Wrap behind a feature check if a future port lacks it.
#include <execinfo.h>
#include <fcntl.h>
#include <pthread.h>        // pthread_threadid_np — a thread's id on macOS
#include <sys/mman.h>
#include <sys/syscall.h>    // SYS_gettid — on Linux
#include <unistd.h>
#endif

namespace ibCrashGuard {

namespace {

// Where dumps land, resolved once so the SEH/signal handlers agree on a single path even after cwd
// changes — and the program's name, the dump's prefix.
//
// ⚠ PLAIN ARRAYS, NOT wxString: the guard answers until the process is gone, and a fault in the
// CRT's atexit comes after this DLL's static wxStrings were destroyed — the dump of 2026-10-07 was
// named `_7948_t6580_…`, its program's name already gone. An array has no destructor. UTF-8,
// because the signal handler may hand only bytes to snprintf.
char s_crashDir[4096] = {};
char s_exeName[64] = {};

#ifdef __IBMSW__
LPTOP_LEVEL_EXCEPTION_FILTER s_prevSehFilter = nullptr;
// ROOM FOR THE DUMP, kept from Install on. A 32-bit process dies of exhausted ADDRESS SPACE, and by then the helper
// gets no stack and dbghelp no buffers: the guard wrote nothing (appworkspace, 2026-11-16, 3.46 GB). Reserved, never
// committed — it costs address space, not memory — and given back as a crash's first act. Measured with the space
// gone: a full dump was refused with 16 MB given back and written with 18, the helper's stack included.
std::atomic<void*>           s_dumpReserve{ nullptr };
#else
std::terminate_handler       s_prevTerminate = nullptr;
#endif
std::atomic<bool>            s_installed{ false };
std::atomic<bool>            s_stopRequested{ false };   // MarkStopRequested — lock-free, so a signal handler may set it
std::atomic<void (*)(int)>   s_stopWake{ nullptr };      // InstallStopSignals — …and read this
std::atomic<bool>            s_stopped{ false };         // MarkStopped — what a console closing waits for

void EnsureCrashDir()
{
	if (s_crashDir[0] == '\0') {
		const ibString crashDir = ibDiagnosticFolder()
			+ ibFILE_SEP_PATH + ibT("crashdumps");
		std::snprintf(s_crashDir, sizeof(s_crashDir), "%s", crashDir.utf8_str().data());
	}
	std::error_code error;
	std::filesystem::create_directories(ibPathOf(ibString::FromUTF8(s_crashDir)), error);
}

// A line added at a file's end, the file made when it is not there.
void AppendLine(const ibString& path, const ibString& line)
{
	std::ofstream file(ibPathOf(path), std::ios::binary | std::ios::app);
	if (file)
		file << line.ToUtf8();
}

// WINDOWS ONLY, and declared under the same guard as its single caller (the minidump writer).
// The POSIX handler builds its path with snprintf into a stack buffer, because it runs in a signal
// context where wxString is not allowed — so off MSW this function has no user at all.
#ifdef __IBMSW__
ibString MakeDumpPath(const ibString& kindSuffix, const ibString& extension, unsigned long tid)
{
	EnsureCrashDir();
	// Stamp + pid + tid + counter — two threads crashing in the same
	// second used to land on the same filename and the second overwrote
	// the first. tid disambiguates the common case; the atomic counter
	// handles two faults on the same thread within one second. The tid is
	// the FAULTING thread's, passed in: a dump is written on a helper thread,
	// whose own id named it until 2026-11-17.
	static std::atomic<unsigned> s_seq{ 0 };
	const ibString stamp = ibDateTime::Now().Format(ibT("%Y%m%dT%H%M%S"));
	const unsigned seq = s_seq.fetch_add(1, std::memory_order_relaxed);
	return ibString::Format(ibT("%s%c%s_%s%u_t%lu_%s_%u.%s"),
		ibString::FromUTF8(s_crashDir), ibFILE_SEP_PATH,
		ibString::FromUTF8(s_exeName),
		kindSuffix,
		CurrentPidPortable(),
		tid,
		stamp,
		seq,
		extension);
}
#endif // __IBMSW__

// What was in flight when the process gave up — the exception's own words, or that there was none.
//
// Outer try / catch: if any step inside throws (bad_alloc on rethrow_exception, etc.) it MUST NOT re-enter
// std::terminate — that's an infinite recursion on most platforms. Swallowed; the caller goes on to end the process.
void LogTerminateReason()
{
	try {
		ibString reason = ibT("no exception in flight");
		try {
			auto p = std::current_exception();
			if (p) std::rethrow_exception(p);
		}
		catch (const ibCoreException& e) {
			reason = ibT("ibCoreException: ") + e.GetErrorDescription();
		}
		catch (const std::exception& e) {
			reason = ibT("std::exception: ") + ibString::FromUTF8(e.what());
		}
		catch (...) {
			reason = ibT("unknown C++ exception");
		}

		// Multiple background threads can hit terminate concurrently and
		// each one's reason should land in the log, not clobber the previous.
		// Mutex guards format-then-write — OS-level append-write is atomic
		// but a format followed by a write is not.
		static std::mutex s_logMtx;
		std::lock_guard<std::mutex> lk(s_logMtx);

		EnsureCrashDir();
		const ibString logPath = ibString::Format(ibT("%s%c%s_terminate_%u.log"),
			ibString::FromUTF8(s_crashDir), ibFILE_SEP_PATH,
			ibString::FromUTF8(s_exeName),
			CurrentPidPortable());
		AppendLine(logPath, ibString::Format(ibT("%s  tid=%lu  %s\n"),
			ibDateTime::Now().Format(ibT("%Y-%m-%dT%H:%M:%S")),
			CurrentTidPortable(),
			reason));
	}
	catch (...) {
	}
}

#ifdef __IBMSW__
struct ibDumpJob {
	EXCEPTION_POINTERS* ep = nullptr;
	DWORD tid = 0;
};

// MiniDumpWriteDump does not fit on a stack that just overflowed. This
// thread has its own stack. The filter waits, because `ep` is valid only
// until the filter returns.
DWORD WINAPI DumpOnFreshStack(void* raw)
{
	ibDumpJob* const job = static_cast<ibDumpJob*>(raw);
	const ibString dumpPath = MakeDumpPath(ibEmptyString, ibT("dmp"), job->tid);
	HANDLE hFile = ::CreateFileW(dumpPath.wc_str(), GENERIC_WRITE, 0, nullptr,
		CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (hFile == INVALID_HANDLE_VALUE)
		return 1;

	MINIDUMP_EXCEPTION_INFORMATION mei = {};
	mei.ThreadId = job->tid;
	mei.ExceptionPointers = job->ep;
	mei.ClientPointers = FALSE;

	const MINIDUMP_TYPE type = static_cast<MINIDUMP_TYPE>(
		MiniDumpWithDataSegs |
		MiniDumpWithHandleData |
		MiniDumpWithUnloadedModules |
		MiniDumpWithThreadInfo |
		MiniDumpWithFullMemory);

	::MiniDumpWriteDump(::GetCurrentProcess(), ::GetCurrentProcessId(),
		hFile, type, job->ep ? &mei : nullptr, nullptr, nullptr);
	::CloseHandle(hFile);
	return 0;
}

// The dump of a fault, of the calling thread — the unhandled filter's and the abort's. The room kept for it is given
// back first. The helper's stack is a reservation of its own: the image's default (8 MB in appworkspace) would take
// a quarter of that room.
void WriteCrashDump(EXCEPTION_POINTERS* ep)
{
	if (void* const reserve = s_dumpReserve.exchange(nullptr))
		::VirtualFree(reserve, 0, MEM_RELEASE);

	ibDumpJob job;
	job.ep = ep;
	job.tid = ::GetCurrentThreadId();
	HANDLE helper = ::CreateThread(nullptr, 256u * 1024u, &DumpOnFreshStack, &job,
		STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
	if (helper != nullptr) {
		::WaitForSingleObject(helper, 60000);
		::CloseHandle(helper);
	}
}

LONG WINAPI PersistentCrashDumpFilter(EXCEPTION_POINTERS* ep)
{
	// Persistent minidump fires before any wx-level dialog. wx wipes
	// its temp directory on dialog close; our dumps survive.
	WriteCrashDump(ep);

	// The guard page is restored after an unwind, never here. This filter
	// runs before any unwind, and _resetstkoflw in that window is what the
	// recovery function's own contract rules out.
	return s_prevSehFilter ? s_prevSehFilter(ep) : EXCEPTION_CONTINUE_SEARCH;
}
#else
// POSIX signal handler — async-signal-safe. open + write + close +
// backtrace_symbols_fd are explicitly allowed by POSIX; wxString /
// wxFile / wxLog are NOT.
void PosixCrashSignalHandler(int sig)
{
	char path[sizeof(s_crashDir) + 128];
	std::snprintf(path, sizeof(path), "%s/%s_signal_%u_t%lu.log",
		s_crashDir[0] == '\0' ? "crashdumps" : s_crashDir,
		s_exeName[0] == '\0' ? "oes" : s_exeName,
		CurrentPidPortable(),
		CurrentTidPortable());

	const int fd = ::open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (fd >= 0) {
		char hdr[256];
		const int n = std::snprintf(hdr, sizeof(hdr),
			"signal=%d  pid=%u  tid=%lu\n",
			sig, CurrentPidPortable(), CurrentTidPortable());
		// The result is deliberately not acted on: this runs inside a signal handler for a crash
		// already in progress, and there is no second way to report a failed write. Named rather
		// than dropped, because glibc marks write() warn_unused_result.
		if (n > 0) {
			const ssize_t written = ::write(fd, hdr, static_cast<size_t>(n));
			(void)written;
		}

		void* frames[64];
		const int nf = ::backtrace(frames, 64);
		::backtrace_symbols_fd(frames, nf, fd);
		::close(fd);
	}

	// Re-raise with the default handler — produces a core dump and lets
	// any chained handler (frontend's wx hook) still run on main thread.
	std::signal(sig, SIG_DFL);
	std::raise(sig);
}
#endif

#ifdef __IBMSW__
// ⭐ EVERY TERMINATE ENDS IN abort(), AND abort() RAISES SIGABRT — the one door on Windows. The CRT keeps the terminate
// handler per FIBER (its thread data lives in fiber-local storage): std::set_terminate armed only the fiber that called
// Install, and a throw out of a noexcept frame on a worker's fiber went to a bare abort — no line, no dump
// (appworkspace, 2026-11-16). Where the handler did run, the CRT's terminate() wraps it in __except, and the fault it
// raised for the filter was swallowed. The SIGABRT action is the process's: every thread, every fiber.
//
// An ordinary call on the failing fiber, not an asynchronous signal: the in-flight exception is still readable here,
// and the throw's frames are still on this stack — the dump is of it as it stands. Then the process ends with abort's
// own code. What the CRT would do next (_exit) unloads every module, and a debug layer reporting its leaks at unload
// is what stood in WER as the crash: a breakpoint in KERNELBASE.
void __cdecl OnAbortSignal(int)
{
	CONTEXT context = {};
	::RtlCaptureContext(&context);
	EXCEPTION_RECORD record = {};
	record.ExceptionCode = 0xE0E50001;     // 'OE' magic + sub-code: the process gave up
	record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
	record.ExceptionAddress = _ReturnAddress();
	EXCEPTION_POINTERS ep = { &record, &context };
	WriteCrashDump(&ep);

	LogTerminateReason();
	TerminateProcessFast(3);
}
#else
void OesTerminateHandler()
{
	// Worker / registry / debug-listener threads bypass wxApp's
	// OnUnhandledException — that only catches escapes from the wx
	// main event loop. A C++ throw unwinding off any other thread
	// hits std::terminate, which default-aborts without firing any
	// of our diagnostic chains. We capture the in-flight exception
	// text into a log, then raise SIGABRT so the signal handler writes
	// its backtrace against this thread.
	LogTerminateReason();
	std::raise(SIGABRT);

	if (s_prevTerminate) s_prevTerminate();
	std::abort();
}
#endif

} // namespace

void ArmCurrentThread()
{
#ifdef __IBMSW__
	// EXCEPTION_STACK_OVERFLOW reaches PersistentCrashDumpFilter. The dump
	// is written on a helper thread. SetThreadStackGuarantee, armed with
	// the fiber, is what leaves this filter enough stack to start it.
#else
	thread_local bool armed = false;
	if (armed)
		return;

	// ASan (and anything else that already armed this thread) owns a
	// page-aligned alternate stack. Replacing it with storage this thread
	// did not mmap is what makes a later throw abort, and what makes ASan
	// fail when it frees that stack on the way out. Keep the one in place.
	stack_t existing;
	std::memset(&existing, 0, sizeof(existing));
	if (::sigaltstack(nullptr, &existing) == 0
	    && existing.ss_sp != nullptr
	    && (existing.ss_flags & SS_DISABLE) == 0) {
		armed = true;
		return;
	}

	// backtrace_symbols_fd needs more than SIGSTKSZ. mmap, not a
	// thread_local array: the array lands in static TLS, so every thread
	// in the process carries it, and a small pthread stack then fails
	// with EINVAL.
	const long page = ::sysconf(_SC_PAGESIZE);
	const std::size_t pageSize = page > 0 ? static_cast<std::size_t>(page) : 4096u;
	const std::size_t bytes = (static_cast<std::size_t>(64 * 1024) + pageSize - 1) & ~(pageSize - 1);
	void* const mem = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (mem == MAP_FAILED)
		return;

	stack_t ss;
	std::memset(&ss, 0, sizeof(ss));
	ss.ss_sp = mem;
	ss.ss_size = bytes;
	ss.ss_flags = 0;
	if (::sigaltstack(&ss, nullptr) != 0) {
		::munmap(mem, bytes);
		return;
	}

	// Disable the alternate stack before the mapping goes away. Freeing it
	// while it is still installed is the fault the signal handler would
	// then run on.
	struct AltStack {
		void* mem = nullptr;
		std::size_t bytes = 0;
		~AltStack()
		{
			if (mem == nullptr)
				return;
			stack_t off;
			std::memset(&off, 0, sizeof(off));
			off.ss_flags = SS_DISABLE;
			::sigaltstack(&off, nullptr);
			::munmap(mem, bytes);
		}
	};
	thread_local AltStack hold;
	hold.mem = mem;
	hold.bytes = bytes;
	armed = true;
#endif
}

unsigned int CurrentPidPortable()
{
#ifdef __IBMSW__
	return static_cast<unsigned int>(::GetCurrentProcessId());
#else
	return static_cast<unsigned int>(::getpid());
#endif
}

unsigned long CurrentTidPortable()
{
#ifdef __IBMSW__
	return static_cast<unsigned long>(::GetCurrentThreadId());
#elif defined(__IBOSX__)
	std::uint64_t tid = 0;
	::pthread_threadid_np(nullptr, &tid);
	return static_cast<unsigned long>(tid);
#else
	return static_cast<unsigned long>(::syscall(SYS_gettid));
#endif
}

void Install(const ibString& exeName)
{
	// Update the label even on repeat install — frontend might call
	// after console / web layer already armed the handlers.
	std::snprintf(s_exeName, sizeof(s_exeName), "%s", exeName.utf8_str().data());

	if (s_installed.exchange(true, std::memory_order_acq_rel))
		return;

	// FIRST, before any handler — so that whatever the handlers below go on to say has somewhere
	// to be said. Every application in the tree calls Install as its first act, which is exactly
	// why the journal lives here and not in a subsystem someone might not start.
	//
	// ⭐ A DEBUG BUILD IS THE CONSENT. There, the journal is on by itself and needs no switch: a
	// developer running a Debug binary has already said what they want. A Release build does not
	// write one at all yet — turning it on there is a decision about disk, privacy and support
	// workflow, and it will be made when there is a Release story to make it for. The API stays
	// either way, so a `ibJournalInfo(...)` callsite compiles in both and simply writes nowhere.
	// Opened in both all the same: Open decides the file, and the program's name is the console's too.
	ibTechJournal::Open(exeName);

	// Before the handlers, so a fault in the rest of Install can be logged.
	// Worker threads arm themselves when they become fiber schedulers.
	ArmCurrentThread();

#ifdef __IBMSW__
	s_dumpReserve = ::VirtualAlloc(nullptr, 32u * 1024u * 1024u, MEM_RESERVE, PAGE_NOACCESS);
	if (s_prevSehFilter == nullptr)
		s_prevSehFilter = ::SetUnhandledExceptionFilter(&PersistentCrashDumpFilter);
	std::signal(SIGABRT, &OnAbortSignal);
	// The Debug CRT's abort asks for a box (Abort / Retry / Ignore) BEFORE it raises SIGABRT: the dump waited on a click
	// nobody sees on a server, and with the address space gone the box has nowhere to come up. Abort is ours now.
	_set_abort_behavior(0, _WRITE_ABORT_MSG);
#else
	if (s_prevTerminate == nullptr)
		s_prevTerminate = std::set_terminate(&OesTerminateHandler);

	// The handler may only open a file: the folder and its path are made here, before it can run.
	// Without this a fault wrote nowhere - appstudio on Linux, CI, 2026-11-12.
	EnsureCrashDir();

	struct sigaction sa;
	std::memset(&sa, 0, sizeof(sa));
	sa.sa_handler = &PosixCrashSignalHandler;
	sigemptyset(&sa.sa_mask);
	// SA_ONSTACK: the handler runs on the alternate stack ArmCurrentThread
	// installed. Without it a guard-page fault has nowhere to run and the
	// process dies with no log.
	sa.sa_flags = SA_RESTART | SA_ONSTACK;
	::sigaction(SIGSEGV, &sa, nullptr);
	::sigaction(SIGABRT, &sa, nullptr);
	::sigaction(SIGFPE,  &sa, nullptr);
	::sigaction(SIGILL,  &sa, nullptr);
	::sigaction(SIGBUS,  &sa, nullptr);
#endif
}


void LogStartupError(const ibString& exeName, const ibString& message)
{
	AppendLine(exeName + ibT("_startup.log"),
		ibDateTime::Now().Format(ibT("%Y-%m-%dT%H:%M:%S")) + ibT("  ") + message + ibT("\n"));
}

void LogUnhandledException(const ibString& exeName, const ibString& diag)
{
	AppendLine(exeName + ibT("_unhandled.log"),
		ibDateTime::Now().Format(ibT("%Y-%m-%dT%H:%M:%S")) + ibT("  ") + diag + ibT("\n"));
}

namespace {

std::atomic<ibAssertHandler> s_assertHandler{ nullptr };

} // namespace

ibAssertHandler SetAssertHandler(ibAssertHandler handler)
{
	return s_assertHandler.exchange(handler);
}

void PlatformNativeMessage(const ibString& caption, const ibString& message)
{
#ifdef __IBMSW__
	// MessageBoxW doesn't depend on the wx event loop being up. Safer
	// than wxMessageBox during startup / on background threads / after
	// teardown.
	::MessageBoxW(NULL, message.wc_str(), caption.wc_str(),
		MB_OK | MB_ICONERROR | MB_TASKMODAL);
#else
	// stderr — async-signal-safe enough, no GUI to drive in console mode.
	std::fprintf(stderr, "[%s] %s\n",
		caption.ToUTF8().c_str(),
		message.ToUTF8().c_str());
	std::fflush(stderr);
#endif
}

void TerminateProcessFast(int exitCode)
{
#ifdef __IBMSW__
	::TerminateProcess(::GetCurrentProcess(), static_cast<UINT>(exitCode));
#else
	std::_Exit(exitCode);
#endif
}

void MarkStopRequested() noexcept
{
	s_stopRequested.store(true, std::memory_order_release);
}

bool IsStopRequested() noexcept
{
	return s_stopRequested.load(std::memory_order_acquire);
}

namespace {

const int kStopSignals[] = {
	SIGINT,
	SIGTERM,
#ifdef SIGBREAK
	SIGBREAK,   // Windows: Ctrl+Break
#endif
};

void OnStopSignal(int signal)
{
	for (const int stop : kStopSignals)
		std::signal(stop, SIG_DFL);
	MarkStopRequested();
	if (void (*const wake)(int) = s_stopWake.load())
		wake(signal);
}

#ifdef __IBMSW__
// Ctrl+C and Ctrl+Break go on to the signals.
BOOL WINAPI OnConsoleClose(DWORD type)
{
	if (type != CTRL_CLOSE_EVENT && type != CTRL_LOGOFF_EVENT && type != CTRL_SHUTDOWN_EVENT)
		return FALSE;
	MarkStopRequested();
	for (int waited = 0; waited < 4500 && !s_stopped.load(); waited += 50)
		::Sleep(50);
	return TRUE;
}
#endif

} // namespace

void MarkStopped() noexcept
{
	s_stopped.store(true);
}

void InstallStopSignals(void (*wake)(int))
{
	s_stopWake.store(wake);
	for (const int stop : kStopSignals)
		std::signal(stop, OnStopSignal);
#ifdef __IBMSW__
	::SetConsoleCtrlHandler(OnConsoleClose, TRUE);   // after the signals: asked first, it passes on what is theirs
#endif
}

int WrapStartup(const ibString& exeName, std::function<int()> body)
{
	auto report = [&exeName](const ibString& msg) {
		LogStartupError(exeName, msg);
		PlatformNativeMessage(ibT("OES ") + exeName + ibT(" - startup error"), msg);
	};
	try {
		return body();
	}
	catch (const ibCoreException& e) {
		report(ibT("ibCoreException during startup: ") + e.GetErrorDescription());
		return 1;
	}
	catch (const std::exception& e) {
		report(ibT("std::exception during startup: ") + ibString::FromUTF8(e.what()));
		return 1;
	}
	catch (...) {
		report(ibT("Unknown exception during startup (non-std)"));
		return 1;
	}
}

void WriteDumpNow(const ibString& kindSuffix)
{
#ifdef __IBMSW__
	const ibString dumpPath = MakeDumpPath(kindSuffix, ibT("dmp"), CurrentTidPortable());
	HANDLE hFile = ::CreateFileW(dumpPath.wc_str(), GENERIC_WRITE, 0, nullptr,
		CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (hFile == INVALID_HANDLE_VALUE)
		return;

	// SMALLER THAN A CRASH DUMP, on purpose. The crash path takes full memory because it is the
	// last thing that will ever happen; this one runs in a process that is still working, may run
	// while a user waits, and is worth having often rather than worth having complete. Threads,
	// stacks, handles and the loaded modules answer "what was going on" — a full heap answers
	// "what was in it", which is a question a crash dump exists for.
	const MINIDUMP_TYPE type = static_cast<MINIDUMP_TYPE>(
		MiniDumpWithDataSegs |
		MiniDumpWithHandleData |
		MiniDumpWithUnloadedModules |
		MiniDumpWithThreadInfo |
		MiniDumpWithIndirectlyReferencedMemory);

	::MiniDumpWriteDump(::GetCurrentProcess(), ::GetCurrentProcessId(),
		hFile, type, nullptr, nullptr, nullptr);
	::CloseHandle(hFile);
#else
	(void)kindSuffix;   // POSIX writes its backtrace from the signal handler; no snapshot call here
#endif
}

ibString GetCrashDir()
{
	EnsureCrashDir();
	return ibString::FromUTF8(s_crashDir);
}

} // namespace ibCrashGuard

void ibAssertFailure(const char* file, int line, const char* func, const char* cond, const ibString& msg)
{
	// once per place: the hundredth copy of a line carries nothing the first did not
	static std::mutex s_mutex;
	static std::set<std::pair<std::string, int>> s_seen;
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		if (!s_seen.emplace(file != nullptr ? file : "?", line).second)
			return;
	}

	ibString where = ibString::Format(ibT("%s:%d"), ibString(file != nullptr ? file : "?"), line);
	if (func != nullptr && *func != '\0')
		where += ibT(" [in ") + ibString(func) + ibT("]");
	const ibString condition = cond != nullptr ? ibString(cond) : ibString(ibT("(no condition)"));

	if (const ibCrashGuard::ibAssertHandler handler = ibCrashGuard::s_assertHandler.load()) {
		handler(where, condition, msg);
		return;
	}

	// the place things are said - at Info, which reaches the file and not the screen; and stderr, for one that fails
	// before the journal is open
	const ibString what = msg.IsEmpty() ? condition : condition + ibT(" -- ") + msg;
	ibJournalInfo(ibT("assert"), ibT("%s: %s"), where, what);
	std::fprintf(stderr, "OES assert %s: %s\n", where.ToUTF8().c_str(), what.ToUTF8().c_str());
}
