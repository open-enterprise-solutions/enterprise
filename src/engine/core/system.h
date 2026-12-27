#ifndef __CORE_SYSTEM_H__
#define __CORE_SYSTEM_H__

// THE SYSTEM AS IT IS - the machine this process runs on, the user it runs as, and the process's own command line and
// environment, as the system tells them: what wx/utils.h held for wx (wxGetHostName, wxGetUserId, wxGetOsDescription,
// wxSetEnv). Starting and stopping other processes is core/startProcess.h's; the language the system speaks is the
// locale's (core/localization/locale.h).

#include "core/core.h"

#include <cstdint>
#include <vector>

// This computer's name, as the system calls it, without a domain - what a session, a lock and the journal name it by.
CORE_API ibString ibHostName();
// The user this process runs as, as wxGetUserId gave it.
CORE_API ibString ibUserName();
// The system in words ("Windows 11 (build 26200), 64-bit edition", "Linux 6.8.0 x86_64"), what wxGetOsDescription gave
// the journal's opening lines.
CORE_API ibString ibOsDescription();
// The folders the system keeps its fonts in — the machine's, then this user's: Windows' Fonts and the user's own,
// /usr/share/fonts and its neighbours, /System/Library/Fonts and /Library/Fonts. A folder named may not exist; a font
// is looked for in them, and below them, by whoever writes one into a file (a PDF).
CORE_API std::vector<ibString> ibSystemFontFolders();

// This process's environment, as a library it loads reads it (fbclient finds its folder by FIREBIRD).
CORE_API bool ibSetEnv(const ibString& name, const ibString& value);

// This process's command line in words, the program first - what wxApp's argv held, without asking an application
// object for it: a server has none.
CORE_API std::vector<ibString> ibCommandLineArguments();
// A line typed at this process's console and not shown - a password: it travels neither on a command line nor through a
// file. A console reads it in UTF-16 on Windows, so it arrives whole in any alphabet; a pipe is read as a line of UTF-8.
CORE_API ibString ibReadPassword();

// What a process holds in memory, in bytes - `pid`, or this one: its private bytes on Windows, what it has resident on
// Linux, where running out is the OOM killer and no refusal. 0 - not known: another system, or no such process.
CORE_API std::uint64_t ibProcessMemory(long pid = 0);

#endif // __CORE_SYSTEM_H__
