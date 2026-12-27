#include "systemService.h"

#ifdef __IBMSW__

#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

#include <windows.h>

#include "core/core_exception.h"   // ibSysErrorMsgStr
#include "core/fileSystem.h"       // ibExecutablePath, ibPathOf — the command the manager starts

namespace {

// What the manager is told a stop may take, the longest of its programs': the cluster finishes one not done by then by
// killing its servers (ibClusterWorker).
constexpr DWORD kStopWaitMs = 35000;

// WHERE THE CONNECTION STANDS — told by the manager's thread, waited for by the main one.
enum class ibConnection { Waiting, Connected, Refused };

std::thread             s_dispatcher;   // the manager's: it returns once the service is said to be stopped
std::mutex              s_mutex;
std::condition_variable s_told;
ibConnection            s_connection = ibConnection::Waiting;
DWORD                   s_refusal = 0;
SERVICE_STATUS_HANDLE   s_handle = nullptr;
std::function<void()>   s_stop;
std::wstring            s_name;         // the service's, as the manager knows it

ibString Refusal(const ibChar* what, DWORD code)
{
	return ibString::Format(ibT("%s: %s"), what, ibSysErrorMsgStr(code));
}

void Report(DWORD state, DWORD code = 0)
{
	SERVICE_STATUS status{};
	status.dwServiceType             = SERVICE_WIN32_OWN_PROCESS;
	status.dwCurrentState            = state;
	status.dwControlsAccepted        = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
	status.dwWin32ExitCode           = code == 0 ? NO_ERROR : ERROR_SERVICE_SPECIFIC_ERROR;
	status.dwServiceSpecificExitCode = code;
	status.dwWaitHint                = state == SERVICE_STOP_PENDING ? kStopWaitMs : 0;
	::SetServiceStatus(s_handle, &status);
}

DWORD WINAPI OnControl(DWORD control, DWORD, void*, void*)
{
	switch (control) {
	case SERVICE_CONTROL_STOP:
	case SERVICE_CONTROL_SHUTDOWN:
		Report(SERVICE_STOP_PENDING);
		s_stop();
		return NO_ERROR;
	case SERVICE_CONTROL_INTERROGATE:
		return NO_ERROR;
	}
	return ERROR_CALL_NOT_IMPLEMENTED;
}

void WINAPI ServiceMain(DWORD, wchar_t**)
{
	s_handle = ::RegisterServiceCtrlHandlerExW(s_name.c_str(), OnControl, nullptr);
	const DWORD refusal = ::GetLastError();
	if (s_handle != nullptr)
		Report(SERVICE_RUNNING);
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		s_connection = s_handle != nullptr ? ibConnection::Connected : ibConnection::Refused;
		s_refusal = refusal;
	}
	s_told.notify_all();
}

} // namespace

bool ibSystemService::Install(const wchar_t* name, const wchar_t* title, const ibString& description,
	const ibString& folder, ibString& error)
{
	// The folder whole, and no separator after it: one before the closing quote would escape the quote.
	std::error_code failed;
	std::filesystem::path absolute = std::filesystem::absolute(ibPathOf(folder), failed).lexically_normal();
	if (failed) {
		error = ibString::Format(ibT("the folder %s has no full path"), folder);
		return false;
	}
	if (!absolute.has_filename() && absolute.has_relative_path())
		absolute = absolute.parent_path();
	const ibString command = ibString::Format(ibT("\"%s\" --service --dir=\"%s\""), ibExecutablePath(),
		ibTextOf(absolute));

	const SC_HANDLE manager = ::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
	if (manager == nullptr) {
		error = Refusal(ibT("the service manager is not opened - an administrator installs a service"), ::GetLastError());
		return false;
	}
	const SC_HANDLE service = ::CreateServiceW(manager, name, title, SERVICE_CHANGE_CONFIG, SERVICE_WIN32_OWN_PROCESS,
		SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command.wc_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
	if (service == nullptr) {
		error = Refusal(ibT("the service is not installed"), ::GetLastError());
		::CloseServiceHandle(manager);
		return false;
	}
	// The manager takes the text it only reads as writable: it is handed a copy of its own.
	std::wstring said = ibString::Format(ibT("%s: %s"), description, ibTextOf(absolute)).wc_str();
	SERVICE_DESCRIPTIONW described{ said.data() };
	::ChangeServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, &described);
	::CloseServiceHandle(service);
	::CloseServiceHandle(manager);
	return true;
}

bool ibSystemService::Uninstall(const wchar_t* name, ibString& error)
{
	const SC_HANDLE manager = ::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
	if (manager == nullptr) {
		error = Refusal(ibT("the service manager is not opened"), ::GetLastError());
		return false;
	}
	const SC_HANDLE service = ::OpenServiceW(manager, name, SERVICE_STOP | DELETE);
	if (service == nullptr) {
		error = Refusal(ibT("the service is not opened - an administrator removes a service"), ::GetLastError());
		::CloseServiceHandle(manager);
		return false;
	}
	// Stopped first — a service that is not running answers so, and is removed all the same.
	SERVICE_STATUS status{};
	::ControlService(service, SERVICE_CONTROL_STOP, &status);
	const bool removed = ::DeleteService(service) != FALSE;
	if (!removed)
		error = Refusal(ibT("the service is not removed"), ::GetLastError());
	::CloseServiceHandle(service);
	::CloseServiceHandle(manager);
	return removed;
}

bool ibSystemService::Start(const wchar_t* name, bool& installed, ibString& error)
{
	installed = false;
	const SC_HANDLE manager = ::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
	if (manager == nullptr)
		return false;
	const SC_HANDLE service = ::OpenServiceW(manager, name, SERVICE_START);
	if (service == nullptr) {
		const DWORD code = ::GetLastError();
		::CloseServiceHandle(manager);
		if (code == ERROR_SERVICE_DOES_NOT_EXIST)
			return false;
		installed = true;
		error = Refusal(ibT("the service is not opened"), code);
		return false;
	}
	installed = true;
	const bool started = ::StartServiceW(service, 0, nullptr) != FALSE;
	const DWORD code = started ? 0 : ::GetLastError();
	::CloseServiceHandle(service);
	::CloseServiceHandle(manager);
	if (started || code == ERROR_SERVICE_ALREADY_RUNNING)
		return true;
	error = Refusal(ibT("the service is not started"), code);
	return false;
}

bool ibSystemService::Connect(const wchar_t* name, std::function<void()> stop, ibString& error)
{
	s_name = name;
	s_stop = std::move(stop);
	s_dispatcher = std::thread([] {
		SERVICE_TABLE_ENTRYW table[] = {
			{ s_name.data(), ServiceMain },
			{ nullptr, nullptr }
		};
		if (!::StartServiceCtrlDispatcherW(table)) {
			const DWORD refusal = ::GetLastError();
			std::lock_guard<std::mutex> lock(s_mutex);
			if (s_connection == ibConnection::Waiting) {
				s_connection = ibConnection::Refused;
				s_refusal = refusal;
			}
		}
		s_told.notify_all();
	});

	std::unique_lock<std::mutex> lock(s_mutex);
	s_told.wait(lock, [] { return s_connection != ibConnection::Waiting; });
	if (s_connection == ibConnection::Connected)
		return true;
	lock.unlock();
	s_dispatcher.join();
	error = Refusal(ibT("the service manager is not reached - --service is the manager's to start"), s_refusal);
	return false;
}

void ibSystemService::Disconnect(int code)
{
	if (!s_dispatcher.joinable())
		return;
	Report(SERVICE_STOPPED, static_cast<DWORD>(code));
	s_dispatcher.join();
}

#else

bool ibSystemService::Install(const wchar_t*, const wchar_t*, const ibString&, const ibString&, ibString& error)
{
	error = ibT("a service is installed here by a systemd unit: ExecStart=<this program> --service --dir=<its folder>");
	return false;
}

bool ibSystemService::Uninstall(const wchar_t*, ibString& error)
{
	error = ibT("a service is removed here with its systemd unit");
	return false;
}

bool ibSystemService::Start(const wchar_t*, bool& installed, ibString&)
{
	installed = false;   // a systemd unit is started by systemctl, which asks who does it
	return false;
}

bool ibSystemService::Connect(const wchar_t*, std::function<void()>, ibString&)
{
	return true;
}

void ibSystemService::Disconnect(int)
{
}

#endif
