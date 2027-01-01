////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : scenarios run with no window
////////////////////////////////////////////////////////////////////////////

#include "unattendedRun.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>

#include <wx/arrstr.h>
#include <wx/dir.h>
#include <wx/filename.h>

#include "core/fileKind.h"
#include "core/localization/dictionary.h"
#include "protocol/protocolTesting.h"
#include "scenarioRows.h"

#ifdef __WXMSW__
#include <windows.h>   // the console this program was started from: a program with windows has none of its own
#endif

namespace ibScn = ibProtocol::ibSchema::ibScenarios;

namespace {

// How often it is asked how the run goes.
constexpr std::chrono::milliseconds kAsked(200);

ibProtocolNode ForScenarios()
{
	ibProtocolNode params;
	params.SetValue(ibProtocol::ibSchema::Schema, static_cast<int>(ibProtocol::ibSchema::ibKind::Scenarios));
	return params;
}

} // namespace

void ibUnattendedRun::Say(const ibString& line)
{
#ifdef __WXMSW__
	// Sent to a file or a pipe it is written there; else to the console of whoever started it.
	static const HANDLE s_sent = ::GetStdHandle(STD_OUTPUT_HANDLE);
	static const HANDLE s_console = s_sent != nullptr && s_sent != INVALID_HANDLE_VALUE ? nullptr
		: ::AttachConsole(ATTACH_PARENT_PROCESS) ? ::CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr)
		: nullptr;
	DWORD written = 0, mode = 0;
	const wxString whole = wxString(line) + wxT("\r\n");
	if (const HANDLE console = s_console != nullptr ? s_console : s_sent; ::GetConsoleMode(console, &mode))
		::WriteConsoleW(console, whole.wc_str(), static_cast<DWORD>(whole.length()), &written, nullptr);
	else if (const wxScopedCharBuffer utf8 = whole.utf8_str(); console != nullptr)
		::WriteFile(console, utf8.data(), static_cast<DWORD>(utf8.length()), &written, nullptr);
#else
	std::fputs((wxString(line) + wxT("\n")).utf8_str(), stdout);
	std::fflush(stdout);
#endif
}

bool ibUnattendedRun::Call(ibProtocol::ibMethod method, const ibProtocolNode& params, ibProtocolNode& answer)
{
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	if (!m_communicator->Call(method, params, answer, refusal, error)) {
		Say(error);
		return false;
	}
	for (const ibProtocolNode& said : answer.FindChild(ibProtocol::ibFrame::Messages).Children())
		Say(said.GetString(ibProtocol::ibFrame::ibMessage::Text));
	return true;
}

bool ibUnattendedRun::Command(int command, const ibProtocolNode& args)
{
	ibProtocolNode params = ForScenarios(), answer;
	params.SetValue(ibProtocol::ibSchema::Command, command).SetValue(ibProtocol::ibSchema::Args, args);
	if (!Call(ibProtocol::ibMethod::Schema, params, answer))
		return false;
	// What it would ask a person is what stopped it: nobody is there to answer.
	if (const ibProtocolNode asked = m_communicator->GetFrame().FindChild(ibProtocol::ibFrame::Request); !asked.IsEmpty()) {
		Say(asked.GetString(ibProtocol::ibRequest::ibMessage::Text));
		return false;
	}
	// …and its own refusal is a message, as it is shown to a person.
	const std::vector<ibProtocolNode> messages = answer.FindChild(ibProtocol::ibFrame::Messages).Children();
	return std::none_of(messages.begin(), messages.end(), [](const ibProtocolNode& said) {
		return said.GetInt(ibProtocol::ibFrame::ibMessage::Level) == static_cast<int>(ibProtocol::ibFrame::ibMessage::ibLevel::Error); });
}

bool ibUnattendedRun::Login(const ibString& user, const ibString& password)
{
	ibProtocolNode answer;
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	if (m_communicator->Connect(ibProtocol::ibLogin::ibMode::Testing, answer, refusal, error)
	    && m_communicator->Login(user, password, answer, refusal, error))
		return true;
	Say(ibString::Format(_("Could not log in: %s"), !error.IsEmpty() ? error : ibString(_("The start was refused."))));
	return false;
}

bool ibUnattendedRun::Choose(ibProtocolNode& args)
{
	ibProtocolNode shown;
	if (!Call(ibProtocol::ibMethod::Schema, ForScenarios(), shown))
		return false;
	const std::vector<ibProtocolNode> attached = shown.FindChild(ibScn::Scenarios).Children();
	const auto take = [&](const wxString& path) {
		ibString file, error;
		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		if (m_communicator->Upload(path, file, refusal, error))
			args.Child(ibScn::Scenarios).AddChild().SetValue(ibScn::File, file);
		else
			Say(ibString::Format(_("The file '%s' was not sent: %s"), ibString(path), error));
		return !file.IsEmpty();
	};

	if (!m_folder.IsEmpty()) {
		wxArrayString paths;
		wxDir::GetAllFiles(m_folder, &paths, ibFileMask(ibFileKind::Scenario), wxDIR_FILES);
		paths.Sort();
		for (const wxString& path : paths)
			if (!take(path))
				return false;
		// …and what of the base's own the folder has not got: run by somebody there, and by nobody here.
		for (const ibProtocolNode& row : attached)
			if (!wxFileName::FileExists(wxFileName(m_folder, ibFileName(ibFileKind::Scenario, row.GetString(ibScn::Name))).GetFullPath()))
				Say(ibString::Format(_("Attached to the base and not in the folder, not run: %s"), row.GetString(ibScn::Name)));
	}
	else if (!m_scenario.IsEmpty()) {
		// A file that is there, else one of the list - as the window takes it (ibFrontendMainFrameTesting::RunScenario).
		if (wxFileName::FileExists(m_scenario)) {
			if (!take(m_scenario))
				return false;
		}
		else if (const ibProtocolNode* const row = ibFindScenarioRow(attached, ibScn::Id, m_scenario))
			args.Child(ibScn::Scenarios).AddChild().SetValue(ibScn::Id, row->GetString(ibScn::Id));
	}
	else
		for (const ibProtocolNode& row : attached)
			args.Child(ibScn::Scenarios).AddChild().SetValue(ibScn::Id, row.GetString(ibScn::Id));
	if (!args.Has(ibScn::Scenarios)) {
		Say(!m_folder.IsEmpty() ? _("There are no scenarios in this folder.") : !m_scenario.IsEmpty() ? _("There is no such scenario.")
			: _("No scenario is attached to this base."));
		return false;
	}

	if (!m_person.IsEmpty()) {
		const std::vector<ibProtocolNode> users = shown.FindChild(ibScn::Users).Children();
		const ibProtocolNode* const row = ibFindScenarioRow(users, ibScn::User, m_person);
		if (row == nullptr) {
			Say(ibString::Format(_("There is no user '%s'."), ibString(m_person)));
			return false;
		}
		args.Child(ibScn::Runners).AddChild().SetValue(ibScn::User, row->GetString(ibScn::User));
	}
	args.SetValue(ibScn::AtOnce, static_cast<int>(m_atOnce));
	return true;
}

bool ibUnattendedRun::Follow()
{
	for (int known = 0;;) {
		ibProtocolNode params = ForScenarios(), shown;
		params.Child(ibProtocol::ibSchema::Args).SetValue(ibScn::Known, known);
		if (!Call(ibProtocol::ibMethod::Schema, params, shown))
			return false;
		for (const ibProtocolNode& line : shown.FindChild(ibScn::Lines).Children()) {
			++known;
			switch (static_cast<ibScn::ibResult>(line.GetInt(ibScn::Result))) {
			case ibScn::ibResult::Passed:  ++m_passed;  break;
			case ibScn::ibResult::Failed:
			case ibScn::ibResult::Stopped: ++m_failed;  break;
			case ibScn::ibResult::Skipped: ++m_skipped; break;
			case ibScn::ibResult::Message: break;
			}
			wxString result = line.GetString(ibScn::Title);
			result << wxT("  ") << line.GetString(ibScn::Scenario);
			for (const char* const part : { ibScn::Person, ibScn::Name, ibScn::Said })
				if (const wxString said = line.GetString(part); !said.IsEmpty())
					result << wxT(" - ") << said;
			if (const long long took = line.GetInt(ibScn::Milliseconds); took != 0) {
				result << wxT(" (") << ibString::Format(_("%lld ms"), took) << wxT(")");
				m_milliseconds += took;
			}
			Say(result);
		}
		if (!shown.GetBool(ibScn::Active))
			return true;
		std::this_thread::sleep_for(kAsked);
	}
}

int ibUnattendedRun::Run(std::unique_ptr<ibProtocolConnection> connection, const ibString& user, const ibString& password)
{
	constexpr int kNotRun = 2;
	if (connection == nullptr)
		return kNotRun;
	m_communicator = std::make_unique<ibCommunicator>(std::move(connection));
	ibProtocolNode args;
	if (!Login(user, password) || !Choose(args) || !Command(static_cast<int>(ibProtocol::ibSchema::ibCommand::Start), args) || !Follow())
		return kNotRun;

	const int tests = m_passed + m_failed + m_skipped;
	Say(ibString::Format(_("Tests: %d, passed: %d, failed: %d, skipped: %d"), tests, m_passed, m_failed, m_skipped) + ibT(". ")
		+ ibString::Format(_("The tests took %.1f s"), m_milliseconds / 1000.0));
	if (!m_report.IsEmpty()) {
		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		ibString file, error;
		ibProtocolNode asked;
		if (m_communicator->MakeFile(wxFileName(m_report).GetFullName(), file, refusal, error))
			asked.SetValue(ibScn::File, file);
		if (file.IsEmpty() || !Command(static_cast<int>(ibScn::ibCommand::Report), asked) || !m_communicator->Download(file, m_report, refusal, error)) {
			Say(ibString::Format(_("The sheet was not written into '%s'"), ibString(m_report)));
			return kNotRun;
		}
	}
	return tests == 0 ? kNotRun : m_failed != 0 ? 1 : 0;
}
