#include "appClusterTray.h"

#include <wx/cmdline.h>
#include <wx/filename.h>
#include <wx/msgdlg.h>
#include <wx/process.h>
#include <wx/utils.h>   // wxExecute

#ifdef __WXMSW__
#include <windows.h>   // the service manager — the end of the cluster's service read
#endif

#include "core/diagnostics/crashGuard.h"   // ibCrashGuard::Install — the process's journal and dumps
#include "core/fileSystem.h"
#include "core/serialize/dataBuilder.h"
#include "core/server/systemService.h"
#include "core/startProcess.h"

#include "clusterTray.h"

wxIMPLEMENT_APP(ibAppClusterTray);

namespace {

// How often a cluster not reached is tried again.
constexpr int kTimerMs = 2000;

// Where the cluster says why it did not serve: its journal, beside the program.
ibString JournalFolder()
{
	return wxFileName(ibDiagnosticFolder(), wxT("journal")).GetFullPath();
}

#ifdef __WXMSW__

// The cluster's service stopped — and the code it stopped with.
bool ClusterServiceStopped(unsigned long& code)
{
	const SC_HANDLE manager = ::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
	if (manager == nullptr)
		return false;
	const SC_HANDLE service = ::OpenServiceW(manager, ibClusterControl::ServiceName, SERVICE_QUERY_STATUS);
	SERVICE_STATUS status{};
	const bool read = service != nullptr && ::QueryServiceStatus(service, &status) != FALSE;
	if (service != nullptr)
		::CloseServiceHandle(service);
	::CloseServiceHandle(manager);
	if (!read || status.dwCurrentState != SERVICE_STOPPED)
		return false;
	code = status.dwWin32ExitCode == ERROR_SERVICE_SPECIFIC_ERROR ? status.dwServiceSpecificExitCode : status.dwWin32ExitCode;
	return true;
}

#endif

} // namespace

ibAppClusterTray::ibAppClusterTray() :
	m_connection(m_io, [this](ibClusterConnection::ibTask task) { CallAfter(std::move(task)); }, [this] { OnClusterChanged(); })
{
}

// Out of line: the tray is only declared in the header.
ibAppClusterTray::~ibAppClusterTray() = default;

#if wxUSE_CMDLINE_PARSER

void ibAppClusterTray::OnInitCmdLine(wxCmdLineParser& parser)
{
	parser.AddOption(wxT("d"), wxT("dir"), "Server folder of the cluster shown (default: server beside the executable)",
		wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);

	wxApp::OnInitCmdLine(parser);
}

bool ibAppClusterTray::OnCmdLineParsed(wxCmdLineParser& parser)
{
	wxString folder = ibServerConfig::DefaultFolder();
	parser.Found(wxT("dir"), &folder);
	m_folder = folder;

	return wxApp::OnCmdLineParsed(parser);
}

#endif

bool ibAppClusterTray::OnInit()
{
	// THE JOURNAL AND THE DUMPS — the first act, as every application of the platform does.
	ibCrashGuard::Install(wxT("appcluster-tray"));

	if (!wxApp::OnInit())
		return false;

	// AS THE MACHINE IS SET: it has no theme to choose, so its menu and its message boxes are the system's look (Max,
	// 2026-11-24) — the programs on ibWxApp take it there (deskgui/app.h), this one is on wx's own application.
	SetAppearance(Appearance::System);

	// No window of its own: a message box closed is not the last window gone.
	SetExitOnFrameDelete(false);

	m_config = std::make_unique<ibServerConfig>(m_folder);
	m_tray = std::make_unique<ibClusterTray>(*this);
	ibString error;
	m_connection.Open(*m_config, error);   // not there: said in the menu, and tried again on the timer
	m_tray->Draw();

	m_timer.Bind(wxEVT_TIMER, &ibAppClusterTray::OnTimer, this);
	m_timer.Start(kTimerMs);
	return true;
}

int ibAppClusterTray::OnRun()
{
	const int code = wxApp::OnRun();
	// THE ICON GOES AS THE LOOP ENDS, whichever way it ended. wx's cleanup deletes every top-level window BEFORE OnExit
	// (CallOnExit), the icon's hidden one among them; an icon deleted after it deletes that window a second time.
	m_tray.reset();
	return code;
}

int ibAppClusterTray::OnExit()
{
	m_timer.Stop();
	m_connection.Close();
	if (m_cluster != nullptr) {
		// Left serving: a tray closed is no stop. The process object frees itself once the cluster has ended.
		m_cluster->Unbind(wxEVT_END_PROCESS, &ibAppClusterTray::OnClusterEnded, this);
		m_cluster->Detach();
		m_cluster = nullptr;
	}
	return wxApp::OnExit();
}

void ibAppClusterTray::OnClusterChanged()
{
	if (m_connection.IsOpen())
		m_serviceStarting = false;
	if (m_tray != nullptr)
		m_tray->Draw();
}

void ibAppClusterTray::Send(const char* verb, const ibClusterServer& server)
{
	ibDataNode message;
	ibClusterControl::WriteServer(message, server);
	m_connection.Ask(verb, message, [this](const ibDataNode&, const ibString& error) {
		if (!error.IsEmpty() && m_connection.IsOpen())
			Tell(error);
	});
}

void ibAppClusterTray::StartCluster()
{
	ibString error;
	bool installed = false;
	if (ibSystemService::Start(ibClusterControl::ServiceName, installed, error)) {
		ibAppClusterTraySay(ibJournalMark::Info, wxT("the cluster's service asked to start"));
		m_serviceStarting = true;
		return;
	}
	if (installed) {
		Tell(error);
		return;
	}
	if (m_cluster != nullptr)
		return;   // started, not reached yet

	// NO SERVICE — the program, with this tray's folder: a process of its own, which a tray closed leaves serving.
	const ibString program = ibExecutablePath(wxT("appcluster"));
	const ibString command = ibString::Format(wxT("\"%s\" --dir=\"%s\""), program, m_config->GetFolder());
	m_cluster = new wxProcess();
	m_cluster->Bind(wxEVT_END_PROCESS, &ibAppClusterTray::OnClusterEnded, this);
	const long pid = wxExecute(command, wxEXEC_ASYNC | wxEXEC_HIDE_CONSOLE, m_cluster);
	if (pid == 0) {
		// Not started (wx said why) — the process object is still ours.
		delete m_cluster;
		m_cluster = nullptr;
		Tell(ibString::Format(_("%s did not start."), program));
		return;
	}
	ibAppClusterTraySay(ibJournalMark::Info, wxT("the cluster started, process %ld"), pid);
}

void ibAppClusterTray::OpenConsole()
{
	const ibString program = ibExecutablePath(wxT("appcluster-console"));
	if (ibStartProcess(ibString::Format(wxT("\"%s\" --dir=\"%s\""), program, m_config->GetFolder())) == 0)
		Tell(ibString::Format(_("%s did not start."), program));
}

void ibAppClusterTray::Tell(const ibString& what)
{
	ibAppClusterTraySay(ibJournalMark::Warning, wxT("%s"), what);
	wxMessageBox(what, _("Application cluster"), wxOK | wxICON_WARNING);
}

void ibAppClusterTray::OnTimer(wxTimerEvent&)
{
	if (m_connection.IsClosed()) {
		ibString error;
		m_connection.Open(*m_config, error);
		m_tray->Draw();
	}
#ifdef __WXMSW__
	unsigned long code = 0;
	if (m_serviceStarting && ClusterServiceStopped(code)) {
		m_serviceStarting = false;
		Tell(ibString::Format(_("The cluster's service stopped with code %lu - its journal in %s says why."), code,
			JournalFolder()));
	}
#endif
}

void ibAppClusterTray::OnClusterEnded(wxProcessEvent& event)
{
	// Freed once this event is done with it — wx leaves that to whoever handled it.
	ScheduleForDestruction(m_cluster);
	m_cluster = nullptr;
	if (event.GetExitCode() != 0) {
		Tell(ibString::Format(_("The application cluster ended with code %d - its journal in %s says why."),
			event.GetExitCode(), JournalFolder()));
	}
}
