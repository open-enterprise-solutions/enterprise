#ifndef __CORE_SERVER_SYSTEM_SERVICE_H__
#define __CORE_SERVER_SYSTEM_SERVICE_H__

// A SERVER AS A SERVICE OF THE SYSTEM — Windows' service manager: installed to start with the system
// (`<program> --install`), run under it (`--service`), removed (`--uninstall`). The program does the same work either
// way; the manager only starts it and asks it to stop. Elsewhere a systemd unit runs the program as it is
// (`<program> --service`), and SIGTERM stops it: there is nothing to connect to. The cluster's (appcluster,
// ibClusterControl::ServiceName) and the web server's: a service is a program's, one to a machine, by its name.

#include <functional>

#include "core/core.h"
#include "core/fstring.h"

namespace ibSystemService {

	// Installed — `"<this program>" --service --dir="<folder>"`, started with the system as LocalSystem, shown by its
	// title, described as `description` with the folder after it — or removed, stopped first. False, with the reason.
	CORE_API bool Install(const wchar_t* name, const wchar_t* title, const ibString& description, const ibString& folder,
		ibString& error);
	CORE_API bool Uninstall(const wchar_t* name, ibString& error);

	// THE SERVICE ASKED TO START, by another program — or found running. False: not installed, `installed` false, and the
	// program is started as one; or refused, with the reason.
	CORE_API bool Start(const wchar_t* name, bool& installed, ibString& error);

	// UNDER THE MANAGER: its connection kept on a thread of its own, and `stop` called there when it asks the service to
	// stop. False, with the reason, when this process was not started by it.
	CORE_API bool Connect(const wchar_t* name, std::function<void()> stop, ibString& error);
	// The service gone — said to the manager with the program's exit code, the last thing the process does. Nothing,
	// when it is not connected.
	CORE_API void Disconnect(int code);
}

#endif
