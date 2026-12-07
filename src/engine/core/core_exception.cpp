#include "core/core_exception.h"

#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>

#ifdef __IBMSW__
#include <windows.h>
#endif

namespace {
// Per-thread error history, kept in ONE process-wide registry keyed by thread
// id — deliberately not a thread_local.
//
// A thread_local with a non-trivial destructor is constructed by __dyn_tls_init
// at DLL_THREAD_ATTACH, for every thread, whether it ever raises an error or
// not, and each one costs an 8-byte destructor-registration node. A thread that
// is still running at process exit is killed without TLS teardown, so that node
// is never returned: measured 2026-07-30 as six leaked blocks, one per thread
// outliving shutdown. Per-thread state has no owner, and nothing without an
// owner can be cleaned up.
//
// A static registry has one: the CRT destroys it during exit, and the whole
// class of leak goes with it. The cost is a lock on the error path, which is by
// definition not hot.
//
// The chain is bounded to keep a runaway-throw loop (compile-side runaway, an
// FB error inside a reconnect-retry loop) from growing without limit; 64
// entries cover any startup or login sequence we want to surface to the user.
constexpr std::size_t kErrorChainMax = 64;

// Same shape as the current-session binding in session.cpp: a namespace-scope
// lock plus a map keyed by thread id. Trivially destructible flag declared
// FIRST, so it outlives the map — a thread still running during shutdown reads
// it, sees the registry is gone, and drops its error rather than touching a
// destroyed container. That window is not hypothetical here: threads outliving
// exit are exactly what this registry exists to survive.
bool s_errorsAlive = false;

std::mutex s_errorMutex;
std::unordered_map<std::thread::id, std::vector<ibString>> s_errorsByThread;

struct ibErrorsLifetime {
	ibErrorsLifetime() { s_errorsAlive = true; }
	~ibErrorsLifetime() { s_errorsAlive = false; }
} s_errorsLifetime;
} // namespace

ibCoreException::ibCoreException(const ibString& description)
	: m_descriptionUtf8(description.ToUtf8())
{
	PushLastError(description);
}

void ibCoreException::PushLastError(const ibString& description)
{
	if (description.IsEmpty() || !s_errorsAlive) return;

	std::lock_guard<std::mutex> lock(s_errorMutex);
	std::vector<ibString>& chain = s_errorsByThread[std::this_thread::get_id()];
	if (chain.size() >= kErrorChainMax)
		chain.erase(chain.begin());
	chain.push_back(description);
}

ibString ibCoreException::GetLastError()
{
	// Drain semantics preserved for legacy callers (mainApp's
	// appDataCreate* failure path). Returns the most recent entry and
	// clears the chain — same one-string surface as before.
	if (!s_errorsAlive) return ibString();

	std::lock_guard<std::mutex> lock(s_errorMutex);
	auto found = s_errorsByThread.find(std::this_thread::get_id());
	if (found == s_errorsByThread.end() || found->second.empty()) return ibString();
	ibString last = found->second.back();
	// Drop the whole entry, not just its contents: the map is then bounded by
	// threads holding a PENDING error, not by every thread ever seen.
	s_errorsByThread.erase(found);
	return last;
}

std::vector<ibString> ibCoreException::DrainLastErrors()
{
	std::vector<ibString> out;
	if (!s_errorsAlive) return out;

	std::lock_guard<std::mutex> lock(s_errorMutex);
	auto found = s_errorsByThread.find(std::this_thread::get_id());
	if (found != s_errorsByThread.end()) {
		out.swap(found->second);
		s_errorsByThread.erase(found);
	}
	return out;
}

std::vector<ibString> ibCoreException::PeekLastErrors()
{
	if (!s_errorsAlive) return {};

	std::lock_guard<std::mutex> lock(s_errorMutex);
	auto found = s_errorsByThread.find(std::this_thread::get_id());
	return found != s_errorsByThread.end() ? found->second : std::vector<ibString>();
}

const char* ibCoreException::what() const noexcept
{
	// The stored bytes themselves — nothing is built here, which is what lets this be noexcept.
	return m_descriptionUtf8.c_str();
}

const ibString ibCoreException::GetErrorDescription() const
{
	return ibString::FromUTF8(m_descriptionUtf8.data(), m_descriptionUtf8.size());
}

std::string ibErrorText(const std::error_code& code)
{
#ifdef __IBMSW__
	// The standard library asks FormatMessageA: the ANSI code page, Cyrillic on a Russian Windows, which read as UTF-8
	// is nothing at all — "Assistant access did not start: ." (2026-10-23). Asked here in Unicode. So for asio's,
	// under a category of its own ("asio.system") for the same codes — every socket's error is of it: "the server's
	// socket dropped: " said nothing more (2026-10-24, a cluster's server killed).
	if (code.category() == std::system_category() || std::strcmp(code.category().name(), "asio.system") == 0) {
		wchar_t* text = nullptr;
		const DWORD length = ::FormatMessageW(
			FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
			static_cast<DWORD>(code.value()), 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
		ibString said = text != nullptr ? ibString(text, length) : ibString();
		::LocalFree(text);
		return said.Trim().ToUtf8();   // the system ends its sentence with a line break
	}
#endif
	return code.message();
}

ibString ibSysErrorMsgStr(const unsigned long code)
{
	const std::string text = ibErrorText(std::error_code(static_cast<int>(code), std::system_category()));
	if (text.empty())
		return ibString::Format(ibT("0x%08lX"), code);
	return ibString::FromUTF8(text.data(), text.size());
}
