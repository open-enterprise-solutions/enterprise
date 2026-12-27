#include "consoleFrame.h"

#include <algorithm>

#include <wx/artprov.h>
#include <wx/sizer.h>
#include <wx/utils.h>        // wxExecute
#include <wx/wupdlock.h>     // wxWindowUpdateLocker

#include "core/fileSystem.h"                // ibExecutablePath
#include "core/localization/dictionary.h"   // _()
#include "core/net/httpServer.h"            // ibIsLoopback
#include "core/serialize/dataBuilder.h"
#include "core/server/systemService.h"
#include "deskgui/artProvider.h"
#include "deskgui/univ/aui/auibar.h"
#include "deskgui/univ/ctrl/listCtrl.h"
#include "deskgui/univ/ctrl/treeCtrl.h"
#include "deskgui/univ/menu.h"
#include "deskgui/univ/messageDialog.h"
#include "deskgui/univ/splitterWindow.h"
#include "deskgui/univ/textEntryDialog.h"
#include "protocol/connectionServer.h"      // ibProtocolConnectionServer::ClientTls

#include "consoleDialog.h"

namespace {

// How often a cluster not reached is tried again, and the sessions shown are asked for.
constexpr int kTimerMs = 3000;

enum {
	kAddCluster = wxID_HIGHEST + 1,
	kConnect,
	kDisconnect,
	kListener,
	kAddBase,
	kAddAdministrator,
	kChange,
	kDelete,
	kStart,
	kStop,
	kRestart,
	kRefresh,
	kCommandsEnd
};

// The commands in their order, a menu's and the tool bar's alike: a menu holds those that are for its node, a line between
// the groups.
struct ibCommand {
	int         m_id;
	bool        m_beginsGroup;    // the first of a group
	bool        m_onToolBar;     // on the tool bar too
	wxArtID     m_art;
	wxArtClient m_client;   // whose picture it is
	wxString    m_text;
};

const std::vector<ibCommand>& GetCommands()
{
	static const std::vector<ibCommand> s_commands = {
		{ kAddCluster,       true,  true,  wxART_NEW, wxART_TOOLBAR, _("Add a cluster...") },
		{ kConnect,          false, true,  wxART_LINKS, wxART_FRONTEND, _("Connect") },
		{ kDisconnect,       false, false, wxART_CROSS_MARK, wxART_TOOLBAR, _("Disconnect") },
		{ kAddBase,          true,  true,  wxART_ADD, wxART_TOOLBAR, _("Add a base...") },
		{ kAddAdministrator, false, false, wxART_ADD, wxART_TOOLBAR, _("Add an administrator...") },
		{ kChange,           false, true,  wxART_EDIT, wxART_TOOLBAR, _("Change...") },
		{ kDelete,           false, true,  wxART_DELETE, wxART_TOOLBAR, _("Delete") },
		{ kStart,            true,  true,  wxART_DEBUG_START_WITHOUT_DEBUGGING, wxART_DEBUG, _("Start") },
		{ kStop,             false, true,  wxART_STOP, wxART_TOOLBAR, _("Stop") },
		{ kRestart,          false, true,  wxART_REDO, wxART_TOOLBAR, _("Restart") },
		{ kListener,         true,  false, wxART_PROPERTY, wxART_SERVICE, _("Address and port...") },
		{ kRefresh,          true,  true,  wxART_REFRESH, wxART_TOOLBAR, _("Refresh") },
	};
	return s_commands;
}

const ibConfiguredInstance* FindBase(const ibClusterInfo& info, const ibString& name)
{
	const auto found = std::find_if(info.m_bases.begin(), info.m_bases.end(),
		[&name](const ibConfiguredInstance& base) { return base.m_name == name; });
	return found != info.m_bases.end() ? &*found : nullptr;
}

wxString GetMemoryText(std::int64_t bytes)
{
	return bytes == 0 ? wxString() : wxString::Format(_("%lld MB"), static_cast<long long>(bytes / (1024 * 1024)));
}

// Why a cluster is not open: what the last try met, kept while it is tried again.
wxString GetConnectionText(const ibConsoleCluster& cluster)
{
	const ibClusterConnection& connection = *cluster.m_connection;
	if (!connection.GetReason().IsEmpty())
		return connection.GetReason();
	return cluster.m_entry.IsLocal() || !connection.IsClosed() ? _("connecting...") : _("Connect asks for the administrator's password.");
}

// Where a base lives, as a person says it.
wxString GetPlaceText(const ibConfiguredInstance& base)
{
	if (base.m_server.IsEmpty())
		return base.m_path.IsEmpty() ? wxString(_("in the server folder")) : wxString(base.m_path);
	const wxString server = base.m_port.IsEmpty() ? wxString(base.m_server) : wxString(base.m_server) + wxT(":") + wxString(base.m_port);
	return server + wxT(" / ") + wxString(base.m_database);
}

} // namespace

ibConsoleFrame::ibConsoleFrame(ibIoThreads& io, const wxString& folder) :
	ibFrame(nullptr, wxID_ANY, _("Application clusters"), wxDefaultPosition, wxDefaultSize), m_io(io)
{
	const wxSize picture(16, 16);
	m_toolBar = new ibAuiToolBar(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORZ_LAYOUT | ibAUI_TB_TEXT | ibAUI_TB_HORZ_TEXT);
	for (const ibCommand& command : GetCommands()) {
		if (!command.m_onToolBar)
			continue;
		if (command.m_beginsGroup && command.m_id != GetCommands().front().m_id)
			m_toolBar->AddSeparator();
		m_toolBar->AddTool(command.m_id, command.m_text, wxArtProvider::GetBitmapBundle(command.m_art, command.m_client, picture), command.m_text);
	}
	m_toolBar->Realize();

	ibSplitterWindow* const splitter = new ibSplitterWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_THIN_SASH);
	splitter->SetMinimumPaneSize(FromDIP(160));
	m_tree = new ibTreeCtrl(splitter, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTR_HAS_BUTTONS | wxTR_SINGLE | wxTR_NO_LINES | wxTR_TWIST_BUTTONS);
	m_table = new ibListCtrl(splitter, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
	splitter->SplitVertically(m_tree, m_table, FromDIP(290));

	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(m_toolBar, 0, wxEXPAND);
	sizer->Add(splitter, 1, wxEXPAND);
	SetSizer(sizer);
	CreateStatusBar(1);
	SetClientSize(FromDIP(wxSize(1040, 560)));
	Centre(wxBOTH);
#ifdef __WXMSW__
	SetIcon(wxICON(oes));
#endif

	const wxTreeItemId root = m_tree->AddRoot(_("Clusters"));
	m_nodes[root.GetID()] = ibConsoleNode();
	m_tree->SetItemBold(root);

	m_tree->Bind(wxEVT_TREE_SEL_CHANGED, &ibConsoleFrame::OnTreeSelected, this);
	m_tree->Bind(wxEVT_TREE_ITEM_ACTIVATED, &ibConsoleFrame::OnTreeActivated, this);
	m_tree->Bind(wxEVT_TREE_ITEM_RIGHT_CLICK, &ibConsoleFrame::OnTreeMenu, this);
	m_table->Bind(wxEVT_LIST_ITEM_ACTIVATED, &ibConsoleFrame::OnRowActivated, this);
	m_table->Bind(wxEVT_LIST_ITEM_RIGHT_CLICK, &ibConsoleFrame::OnRowMenu, this);
	m_table->Bind(wxEVT_SIZE, &ibConsoleFrame::OnTableSize, this);
	Bind(wxEVT_MENU, &ibConsoleFrame::OnCommand, this, kAddCluster, kCommandsEnd);   // a tool's click too: wxEVT_TOOL is it
	Bind(wxEVT_UPDATE_UI, &ibConsoleFrame::OnUpdateCommand, this, kAddCluster, kCommandsEnd);
	m_timer.Bind(wxEVT_TIMER, &ibConsoleFrame::OnTimer, this);
	m_timer.Start(kTimerMs);

	// THE LIST — and the cluster the console was opened for, by its tray. The first time, this machine's own when there is one.
	std::vector<ibClusterEntry> entries = ibReadClusterList();
	const bool first = entries.empty();
	ibString wanted = folder;
	if (first && wanted.IsEmpty() && ibServerConfig(ibServerConfig::DefaultFolder()).HasConf())
		wanted = ibServerConfig::DefaultFolder();
	if (!wanted.IsEmpty()) {
		wanted = ibServerConfig(wanted).GetFolder();   // one spelling of it
		if (std::none_of(entries.begin(), entries.end(), [&wanted](const ibClusterEntry& entry) { return entry.m_folder == wanted; })) {
			ibClusterEntry& entry = entries.emplace_back();
			entry.m_name = _("This machine");
			entry.m_folder = wanted;
		}
	}
	for (const ibClusterEntry& entry : entries) {
		ibConsoleCluster& cluster = AddCluster(entry);
		if (entry.IsLocal())   // nothing is asked for: it is reached at once
			ConnectCluster(cluster);
		if (entry.IsLocal() && entry.m_folder == wanted)
			m_tree->SelectItem(cluster.m_item);
	}
	if (!wanted.IsEmpty())
		SaveClusters();
	m_tree->Expand(root);
	if (!m_tree->GetSelection().IsOk())
		m_tree->SelectItem(m_clusters.empty() ? root : m_clusters.front()->m_item);
	UpdateTable();
}

ibConsoleFrame::~ibConsoleFrame()
{
	m_timer.Stop();
}

ibConsoleCluster& ibConsoleFrame::AddCluster(const ibClusterEntry& entry)
{
	ibConsoleCluster& cluster = *m_clusters.emplace_back(std::make_unique<ibConsoleCluster>());
	cluster.m_entry = entry;
	cluster.m_connection = std::make_unique<ibClusterConnection>(m_io,
		[this](ibClusterConnection::ibTask task) { CallAfter(std::move(task)); },
		[this, &cluster] { UpdateCluster(cluster); });
	ibConsoleNode node;
	node.m_kind = ibConsoleKind::Cluster;
	node.m_cluster = &cluster;
	cluster.m_item = AppendNode(m_tree->GetRootItem(), entry.m_name, node);
	return cluster;
}

void ibConsoleFrame::SaveClusters() const
{
	std::vector<ibClusterEntry> entries;
	for (const std::unique_ptr<ibConsoleCluster>& cluster : m_clusters)
		entries.push_back(cluster->m_entry);
	if (!ibWriteClusterList(entries))
		GetStatusBar()->SetStatusText(_("The list of clusters could not be kept."));
}

void ibConsoleFrame::ConnectCluster(ibConsoleCluster& cluster)
{
	const ibClusterEntry& entry = cluster.m_entry;
	ibString error;
	cluster.m_keepConnected = true;
	if (entry.IsLocal())
		cluster.m_connection->Open(ibServerConfig(entry.m_folder), error);   // not started: said in the table, tried again
	else {
		ibString host;
		int port = 0;
		bool secure = false;
		std::shared_ptr<const ibTlsContext> tls;
		if (cluster.m_password.IsEmpty())
			cluster.m_password = ibGetPasswordFromUser(ibString::Format(_("Password of %s in the cluster %s:"), entry.m_user, entry.m_name),
				_("Connect"), wxEmptyString, this);
		if (cluster.m_password.IsEmpty())
			cluster.m_keepConnected = false;
		else if (!ibParseClusterAddress(entry.m_address, host, port, secure, error)
			|| (secure && !ibProtocolConnectionServer::ClientTls(entry.m_trusted, tls, error))) {
			cluster.m_keepConnected = false;
			ibMessageBox(error, entry.m_name, wxOK | wxICON_WARNING, this);
		}
		else
			cluster.m_connection->Open(host, static_cast<std::uint16_t>(port), std::move(tls), entry.m_user, cluster.m_password);
	}
	UpdateCluster(cluster);
}

//*******************************************************************************************
//*                                        The tree                                         *
//*******************************************************************************************

ibConsoleNode ibConsoleFrame::GetNode(const wxTreeItemId& item) const
{
	const auto found = item.IsOk() ? m_nodes.find(item.GetID()) : m_nodes.end();
	return found != m_nodes.end() ? found->second : ibConsoleNode();
}

wxTreeItemId ibConsoleFrame::AppendNode(const wxTreeItemId& parent, const wxString& text, const ibConsoleNode& node)
{
	const wxTreeItemId item = m_tree->AppendItem(parent, text);
	m_nodes[item.GetID()] = node;
	return item;
}

void ibConsoleFrame::DeleteNode(const wxTreeItemId& item)
{
	wxTreeItemIdValue cookie;
	for (wxTreeItemId child = m_tree->GetFirstChild(item, cookie); child.IsOk(); child = m_tree->GetFirstChild(item, cookie))
		DeleteNode(child);
	m_nodes.erase(item.GetID());
	m_tree->Delete(item);
}

void ibConsoleFrame::UpdateCluster(ibConsoleCluster& cluster)
{
	const ibClusterConnection& connection = *cluster.m_connection;
	m_tree->SetItemBold(cluster.m_item, connection.IsOpen());
	if (!connection.IsOpen()) {
		// Gone with what it held: whatever was picked out of it, the cluster is now.
		const ibConsoleNode picked = GetNode(m_tree->GetSelection());
		if (picked.m_cluster == &cluster && picked.m_kind != ibConsoleKind::Cluster)
			m_tree->SelectItem(cluster.m_item);
		for (wxTreeItemId* const item : { &cluster.m_basesItem, &cluster.m_administratorsItem }) {
			if (item->IsOk())
				DeleteNode(*item);
			item->Unset();
		}
		cluster.m_baseItems.clear();
		if (connection.IsRefused())
			cluster.m_password.Clear();
	}
	else {
		const ibClusterInfo& info = connection.GetInfo();
		ibConsoleNode node;
		node.m_cluster = &cluster;
		if (!cluster.m_basesItem.IsOk()) {
			node.m_kind = ibConsoleKind::Bases;
			cluster.m_basesItem = AppendNode(cluster.m_item, _("Bases"), node);
			node.m_kind = ibConsoleKind::Administrators;
			cluster.m_administratorsItem = AppendNode(cluster.m_item, _("Administrators"), node);
			m_tree->Expand(cluster.m_item);
		}
		for (auto known = cluster.m_baseItems.begin(); known != cluster.m_baseItems.end();) {
			if (FindBase(info, known->first) == nullptr) {
				const ibConsoleNode picked = GetNode(m_tree->GetSelection());
				if (picked.m_cluster == &cluster && picked.m_base == known->first)   // two clusters may hold a base of one name
					m_tree->SelectItem(cluster.m_basesItem);
				DeleteNode(known->second);
				known = cluster.m_baseItems.erase(known);
			}
			else
				++known;
		}
		for (const ibConfiguredInstance& base : info.m_bases) {
			if (cluster.m_baseItems.count(base.m_name) != 0)
				continue;
			node.m_base = base.m_name;
			node.m_kind = ibConsoleKind::Base;
			const wxTreeItemId item = AppendNode(cluster.m_basesItem, base.m_name, node);
			node.m_kind = ibConsoleKind::Sessions;
			AppendNode(item, _("Sessions"), node);
			cluster.m_baseItems[base.m_name] = item;
			m_tree->Expand(cluster.m_basesItem);
		}
	}
	UpdateTable();
}

//*******************************************************************************************
//*                                        The table                                        *
//*******************************************************************************************

void ibConsoleFrame::FillTable(const ibConsoleNode& node, std::vector<ibColumn>& columns, std::vector<ibRow>& rows) const
{
	if (node.m_kind == ibConsoleKind::Clusters) {
		columns = { { _("Cluster"), 220 }, { _("Where"), 320 }, { _("State"), 380 } };
		for (const std::unique_ptr<ibConsoleCluster>& cluster : m_clusters) {
			const ibClusterConnection& connection = *cluster->m_connection;
			ibConsoleNode row;
			row.m_kind = ibConsoleKind::Cluster;
			row.m_cluster = cluster.get();
			rows.push_back({ row, { cluster->m_entry.m_name, cluster->m_entry.GetPlace(),
				connection.IsOpen() ? wxString::Format(_("port %u, bases: %u"), static_cast<unsigned>(connection.GetInfo().m_port),
					static_cast<unsigned>(connection.GetInfo().m_bases.size()))
					: GetConnectionText(*cluster) } });
		}
		return;
	}

	const ibClusterConnection& connection = *node.m_cluster->m_connection;
	if (!connection.IsOpen()) {
		// Why there is nothing to show.
		columns = { { _("The cluster is not connected"), 900 } };
		rows.push_back({ node, { GetConnectionText(*node.m_cluster) } });
		if (node.m_cluster->m_entry.IsLocal())
			rows.push_back({ node, { _("Start brings it up, if it is not running.") } });
		return;
	}
	const ibClusterInfo& info = connection.GetInfo();
	ibConsoleNode row;
	row.m_cluster = node.m_cluster;
	switch (node.m_kind) {
	case ibConsoleKind::Cluster:
	case ibConsoleKind::Bases:
		columns = { { _("Base"), 140 }, { _("Kind"), 150 }, { _("Where"), 250 }, { _("Servers"), 80 }, { _("Clients"), 70 }, { _("Memory"), 80 }, { _("Trouble"), 260 } };
		for (const ibConfiguredInstance& base : info.m_bases) {
			unsigned serving = 0, all = 0, sockets = 0;
			std::int64_t memory = 0;
			ibString cause;
			for (const ibClusterServer& server : info.m_servers) {
				if (server.m_base != base.m_name)
					continue;
				++all;
				serving += server.m_state == ibClusterState::Serving ? 1 : 0;
				sockets += server.m_sockets;
				memory += server.m_memory;
				if (!server.m_cause.IsEmpty())
					cause = server.m_cause;
			}
			row.m_kind = ibConsoleKind::Base;
			row.m_base = base.m_name;
			rows.push_back({ row, { base.m_name, ibGetKindText(info, base.m_kind), GetPlaceText(base),
				wxString::Format(_("%u of %u"), serving, all), wxString::Format(wxT("%u"), sockets), GetMemoryText(memory), cause } });
		}
		return;
	case ibConsoleKind::Base:
		columns = { { _("Server"), 70 }, { _("State"), 220 }, { _("Clients"), 70 }, { _("Memory"), 80 }, { _("Falls"), 60 }, { _("Why it fell"), 420 } };
		for (const ibClusterServer& server : info.m_servers) {
			if (server.m_base != node.m_base)
				continue;
			row.m_kind = ibConsoleKind::Server;
			row.m_base = server.m_base;
			row.m_route = server.m_route;
			rows.push_back({ row, { wxString::Format(wxT("#%u"), server.m_route), ibClusterControl::GetStateText(server),
				wxString::Format(wxT("%u"), server.m_sockets), GetMemoryText(server.m_memory), wxString::Format(wxT("%u"), server.m_falls), server.m_cause } });
		}
		return;
	case ibConsoleKind::Sessions:
		if (!(m_sessionsOf == node))
			return;   // asked for: they are coming
		if (!m_sessionsError.IsEmpty()) {
			columns = { { _("The sessions are not known"), 900 } };
			rows.push_back({ node, { m_sessionsError } });
			return;
		}
		columns = { { _("User"), 170 }, { _("Computer"), 150 }, { _("Program"), 170 }, { _("Since"), 150 }, { _("What it does"), 280 } };
		for (const ibClusterSession& session : m_sessions) {
			row.m_kind = ibConsoleKind::Session;
			row.m_base = node.m_base;
			row.m_id = session.m_id;
			rows.push_back({ row, { session.m_user, session.m_computer, session.m_program, session.m_started, session.m_activity } });
		}
		return;
	case ibConsoleKind::Administrators:
		columns = { { _("Administrator"), 300 } };
		for (const ibString& administrator : info.m_administrators) {
			row.m_kind = ibConsoleKind::Administrator;
			row.m_id = administrator;
			rows.push_back({ row, { administrator } });
		}
		return;
	default:
		return;   // a row of the table, never a node of the tree
	}
}

void ibConsoleFrame::UpdateTable()
{
	const ibConsoleNode node = GetNode(m_tree->GetSelection());
	std::vector<ibColumn> columns;
	std::vector<ibRow> rows;
	FillTable(node, columns, rows);

	const long picked = m_table->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
	const bool wasPicked = picked >= 0 && static_cast<std::size_t>(picked) < m_rows.size();
	const ibConsoleNode pickedNode = wasPicked ? m_rows[picked].first : ibConsoleNode();
	const bool sameRows = columns == m_columns && std::equal(rows.begin(), rows.end(), m_rows.begin(), m_rows.end(),
		[](const ibRow& one, const ibRow& other) { return one.first == other.first; });

	if (sameRows) {
		for (std::size_t row = 0; row < rows.size(); ++row)
			for (std::size_t column = 0; column < columns.size(); ++column)
				if (rows[row].second[column] != m_rows[row].second[column])
					m_table->SetItem(static_cast<long>(row), static_cast<int>(column), rows[row].second[column]);
		m_rows = std::move(rows);
		return;
	}

	const wxWindowUpdateLocker frozen(m_table);
	if (columns != m_columns) {
		m_table->ClearAll();
		for (const auto& [title, width] : columns)
			m_table->AppendColumn(title, wxLIST_FORMAT_LEFT, FromDIP(width));
		m_columns = std::move(columns);
		FitLastColumn();
	}
	else
		m_table->DeleteAllItems();
	m_rows = std::move(rows);
	for (std::size_t row = 0; row < m_rows.size(); ++row) {
		const long at = m_table->InsertItem(static_cast<long>(row), m_rows[row].second.front());
		for (std::size_t column = 1; column < m_rows[row].second.size(); ++column)
			m_table->SetItem(at, static_cast<int>(column), m_rows[row].second[column]);
		if (wasPicked && m_rows[row].first == pickedNode)
			m_table->SetItemState(at, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
	}
}

void ibConsoleFrame::FitLastColumn()
{
	// The words that have no length of their own stand last: they take what the others leave.
	const int last = m_table->GetColumnCount() - 1;
	if (last < 0)
		return;
	int left = m_table->GetClientSize().GetWidth();
	for (int column = 0; column < last; ++column)
		left -= m_table->GetColumnWidth(column);
	m_table->SetColumnWidth(last, std::max(left, FromDIP(120)));
}

void ibConsoleFrame::AskSessions()
{
	const ibConsoleNode node = GetNode(m_tree->GetSelection());
	if (node.m_kind != ibConsoleKind::Sessions)
		return;
	ibDataNode message;
	message.SetValue(ibClusterControl::Base, node.m_base);
	node.m_cluster->m_connection->Ask(ibClusterControl::Sessions, message, [this, node](const ibDataNode& answer, const ibString& error) {
		m_sessionsOf = node;
		m_sessionsError = error;
		m_sessions.clear();
		if (error.IsEmpty())
			ibClusterControl::ReadSessions(answer, m_sessions);
		UpdateTable();
	});
}

//*******************************************************************************************
//*                                      The commands                                       *
//*******************************************************************************************

ibConsoleNode ibConsoleFrame::GetSelected() const
{
	const long row = m_table->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
	return row >= 0 && static_cast<std::size_t>(row) < m_rows.size() ? m_rows[row].first : GetNode(m_tree->GetSelection());
}

bool ibConsoleFrame::CanExecuteCommand(int command, const ibConsoleNode& node) const
{
	const ibConsoleCluster* const cluster = node.m_cluster;
	const bool open = cluster != nullptr && cluster->m_connection->IsOpen();
	const bool isCluster = node.m_kind == ibConsoleKind::Cluster;
	switch (command) {
	case kAddCluster:
		return true;
	case kConnect:   // one that is to be connected is tried again by itself
		return isCluster && !open && (!cluster->m_keepConnected || cluster->m_connection->IsRefused());
	case kDisconnect:
		return isCluster && (open || cluster->m_keepConnected);
	case kListener:
		return isCluster && open;
	case kAddBase:
		return open;
	case kAddAdministrator:
		return open && (node.m_kind == ibConsoleKind::Administrators || node.m_kind == ibConsoleKind::Administrator);
	case kChange:
		return isCluster || (open && (node.m_kind == ibConsoleKind::Base || node.m_kind == ibConsoleKind::Administrator));
	case kDelete:
		return isCluster || (open && (node.m_kind == ibConsoleKind::Base || node.m_kind == ibConsoleKind::Administrator
			|| node.m_kind == ibConsoleKind::Session));
	case kStart:
	case kStop:
	case kRestart:
		if (isCluster)
			return command == kStart ? !open && cluster->m_entry.IsLocal() : open;
		if (!open || (node.m_kind != ibConsoleKind::Base && node.m_kind != ibConsoleKind::Server))
			return false;
		// While there is one of them it does something to.
		return std::any_of(cluster->m_connection->GetInfo().m_servers.begin(), cluster->m_connection->GetInfo().m_servers.end(),
			[&](const ibClusterServer& server) {
				if (server.m_base != node.m_base || (node.m_route != 0 && server.m_route != node.m_route))
					return false;
				const bool down = server.m_state == ibClusterState::Stopped || server.m_state == ibClusterState::Fallen;
				return command == kStart ? down : command == kStop ? server.m_state != ibClusterState::Stopped : !down;
			});
	case kRefresh:
		return open;
	}
	return false;
}

void ibConsoleFrame::ExecuteCommand(int command, const ibConsoleNode& node)
{
	if (!CanExecuteCommand(command, node))
		return;
	switch (command) {
	case kAddCluster: {
		ibDialogCluster dialog(this, nullptr);
		if (dialog.ShowModal() != wxID_OK)
			return;
		ibConsoleCluster& cluster = AddCluster(dialog.GetEntry());
		cluster.m_password = dialog.GetPassword();
		SaveClusters();
		m_tree->SelectItem(cluster.m_item);
		if (cluster.m_entry.IsLocal() || !cluster.m_password.IsEmpty())
			ConnectCluster(cluster);
		return;
	}
	case kConnect:
		ConnectCluster(*node.m_cluster);
		return;
	case kDisconnect:
		node.m_cluster->m_keepConnected = false;
		node.m_cluster->m_connection->Close();
		UpdateCluster(*node.m_cluster);
		return;
	case kListener:
		ChangeListener(*node.m_cluster);
		return;
	case kAddBase:
		AddBase(*node.m_cluster);
		return;
	case kAddAdministrator:
		ibDialogAdministrator(this, *node.m_cluster->m_connection, ibString()).ShowModal();
		return;
	case kChange:
		ChangeSelected(node);
		return;
	case kDelete:
		DeleteSelected(node);
		return;
	// …of the cluster itself, of a base, or of one server of it: what is picked out.
	case kStart:
		if (node.m_kind == ibConsoleKind::Cluster)
			StartCluster(*node.m_cluster);
		else
			ChangeServers(ibClusterControl::Start, node);
		return;
	case kStop:
		if (node.m_kind != ibConsoleKind::Cluster)
			ChangeServers(ibClusterControl::Stop, node);
		else if (Confirm(ibString::Format(_("Stop the cluster '%s'? Every base of it stops being served, and everyone in them is let go."), node.m_cluster->m_entry.m_name))) {
			ibDataNode message;
			Ask(*node.m_cluster, ibClusterControl::StopCluster, message);
		}
		return;
	case kRestart:
		if (node.m_kind != ibConsoleKind::Cluster)
			ChangeServers(ibClusterControl::Restart, node);
		else if (Confirm(ibString::Format(_("Restart the cluster '%s'? Every base of it is not served for a moment, and everyone in them is let go."), node.m_cluster->m_entry.m_name))) {
			ibDataNode message;
			Ask(*node.m_cluster, ibClusterControl::RestartCluster, message);
		}
		return;
	case kRefresh: {
		ibDataNode message;
		Ask(*node.m_cluster, ibClusterControl::List, message);
		AskSessions();
		return;
	}
	}
}

bool ibConsoleFrame::Confirm(const wxString& question)
{
	return ibMessageBox(question, GetTitle(), wxYES_NO | wxICON_QUESTION, this) == wxYES;
}

void ibConsoleFrame::Ask(ibConsoleCluster& cluster, const char* verb, ibDataNode& message)
{
	cluster.m_connection->Ask(verb, message, [this, &cluster](const ibDataNode&, const ibString& error) {
		if (!error.IsEmpty() && cluster.m_connection->IsOpen())   // the line lost is said in the table
			ibMessageBox(error, cluster.m_entry.m_name, wxOK | wxICON_WARNING, this);
	});
}

bool ibConsoleFrame::CheckKinds(ibConsoleCluster& cluster)
{
	if (!cluster.m_connection->GetInfo().m_kinds.empty())
		return true;
	ibDataNode message;
	Ask(cluster, ibClusterControl::List, message);
	ibMessageBox(_("The cluster has not said yet which kinds of a base it opens: it asks its application server as it starts. Try again in a moment."),
		cluster.m_entry.m_name, wxOK | wxICON_INFORMATION, this);
	return false;
}

void ibConsoleFrame::AddBase(ibConsoleCluster& cluster)
{
	if (!CheckKinds(cluster))
		return;
	if (ibDialogBase(this, *cluster.m_connection, nullptr).ShowModal() == wxID_OK && cluster.m_basesItem.IsOk())
		m_tree->SelectItem(cluster.m_basesItem);
}

void ibConsoleFrame::ChangeSelected(const ibConsoleNode& node)
{
	ibConsoleCluster& cluster = *node.m_cluster;
	if (node.m_kind == ibConsoleKind::Administrator)
		ibDialogAdministrator(this, *cluster.m_connection, node.m_id).ShowModal();
	else if (node.m_kind == ibConsoleKind::Base) {
		const ibConfiguredInstance* const known = FindBase(cluster.m_connection->GetInfo(), node.m_base);
		if (known == nullptr || !CheckKinds(cluster))
			return;
		const ibConfiguredInstance base = *known;   // the list may come again while the dialog is open
		ibDialogBase(this, *cluster.m_connection, &base).ShowModal();
	}
	else {
		ibDialogCluster dialog(this, &cluster.m_entry);
		if (dialog.ShowModal() != wxID_OK)
			return;
		cluster.m_entry = dialog.GetEntry();
		if (!dialog.GetPassword().IsEmpty())
			cluster.m_password = dialog.GetPassword();
		SaveClusters();
		m_tree->SetItemText(cluster.m_item, cluster.m_entry.m_name);
		ConnectCluster(cluster);
	}
}

void ibConsoleFrame::DeleteSelected(const ibConsoleNode& node)
{
	ibConsoleCluster& cluster = *node.m_cluster;
	ibDataNode message;
	switch (node.m_kind) {
	case ibConsoleKind::Cluster:
		if (!Confirm(ibString::Format(_("Take the cluster '%s' off the list? The cluster itself is not touched."), cluster.m_entry.m_name)))
			return;
		m_tree->SelectItem(m_tree->GetRootItem());
		DeleteNode(cluster.m_item);
		std::erase_if(m_clusters, [&cluster](const std::unique_ptr<ibConsoleCluster>& one) { return one.get() == &cluster; });
		SaveClusters();
		UpdateTable();
		return;
	case ibConsoleKind::Base:
		if (!Confirm(ibString::Format(_("Take the base '%s' out of the cluster? Its servers stop, and the people in it are let go. Its data are not touched."), node.m_base)))
			return;
		message.SetValue(ibClusterControl::Base, node.m_base);
		Ask(cluster, ibClusterControl::DeleteBase, message);
		return;
	case ibConsoleKind::Administrator:
		if (!Confirm(ibString::Format(_("Delete the administrator '%s' of the cluster?"), node.m_id)))
			return;
		message.SetValue(ibClusterControl::User, node.m_id);
		Ask(cluster, ibClusterControl::DeleteAdministrator, message);
		return;
	case ibConsoleKind::Session:
		if (!Confirm(_("End the session? What the person has not written is lost.")))
			return;
		message.SetValue(ibClusterControl::Base, node.m_base);
		message.SetValue(ibClusterControl::Session, node.m_id);
		Ask(cluster, ibClusterControl::EndSession, message);
		return;
	default:
		return;
	}
}

void ibConsoleFrame::ChangeServers(const char* verb, const ibConsoleNode& node)
{
	ibConsoleCluster& cluster = *node.m_cluster;
	if (verb != ibClusterControl::Start) {
		unsigned sockets = 0;
		for (const ibClusterServer& server : cluster.m_connection->GetInfo().m_servers)
			if (server.m_base == node.m_base && (node.m_route == 0 || server.m_route == node.m_route))
				sockets += server.m_sockets;
		if (sockets != 0 && !Confirm(ibString::Format(_("Clients connected: %u. What they have not written is lost. Go on?"), sockets)))
			return;
	}
	ibDataNode message;
	message.SetValue(ibClusterControl::Base, node.m_base);
	if (node.m_kind == ibConsoleKind::Server)   // the base itself: every server of it
		message.SetValue(ibClusterControl::Route, static_cast<std::int32_t>(node.m_route));
	Ask(cluster, verb, message);
}

void ibConsoleFrame::ChangeListener(ibConsoleCluster& cluster)
{
	ibDialogListener dialog(this, *cluster.m_connection);
	if (dialog.ShowModal() != wxID_OK || cluster.m_entry.IsLocal())
		return;   // this machine's is found again by its folder
	// Reached by its address: the address follows the port.
	ibString host, error;
	int port = 0;
	bool secure = false;
	if (!ibParseClusterAddress(cluster.m_entry.m_address, host, port, secure, error) || port == dialog.GetPort())
		return;
	cluster.m_entry.m_address = ibString::Format(ibT("%s://%s:%d"), secure ? ibT("oess") : ibT("oes"), host, dialog.GetPort());
	SaveClusters();
	ConnectCluster(cluster);
}

void ibConsoleFrame::StartCluster(ibConsoleCluster& cluster)
{
	// ITS SERVICE, if one is installed; the program beside the console otherwise, a process of its own the console leaves
	// serving. Reached, it is shown: a cluster not reached is tried again on the timer.
	bool installed = false;
	ibString error;
	if (!ibSystemService::Start(ibClusterControl::ServiceName, installed, error)) {
		const ibString program = ibExecutablePath(ibT("appcluster"));
		if (!installed && wxExecute(ibString::Format(ibT("\"%s\" --dir=\"%s\""), program, cluster.m_entry.m_folder),
				wxEXEC_ASYNC | wxEXEC_HIDE_CONSOLE) == 0)
			error = ibString::Format(_("%s did not start."), program);
	}
	if (!error.IsEmpty())
		ibMessageBox(error, cluster.m_entry.m_name, wxOK | wxICON_WARNING, this);
	cluster.m_keepConnected = true;
	cluster.m_connection->Close();   // why it was not reached before is past
	UpdateCluster(cluster);
}

//*******************************************************************************************
//*                                       The events                                        *
//*******************************************************************************************

void ibConsoleFrame::OnTreeSelected(wxTreeEvent&)
{
	UpdateTable();
	AskSessions();
}

void ibConsoleFrame::OnTreeActivated(wxTreeEvent& event)
{
	const ibConsoleNode node = GetNode(event.GetItem());
	if (CanExecuteCommand(kConnect, node))
		ExecuteCommand(kConnect, node);
	else
		event.Skip();   // opened and closed
}

void ibConsoleFrame::OnTreeMenu(wxTreeEvent& event)
{
	m_tree->SelectItem(event.GetItem());
	ShowMenu(GetNode(event.GetItem()));
}

void ibConsoleFrame::OnRowActivated(wxListEvent& event)
{
	const ibConsoleNode node = GetSelected();
	// What the tree has a node for is gone into; the rest is changed.
	const auto known = std::find_if(m_nodes.begin(), m_nodes.end(), [&node](const auto& one) { return one.second == node; });
	if (known != m_nodes.end() && !(GetNode(m_tree->GetSelection()) == node))
		m_tree->SelectItem(wxTreeItemId(known->first));
	else
		ExecuteCommand(CanExecuteCommand(kConnect, node) ? kConnect : kChange, node);
	event.Skip();
}

void ibConsoleFrame::OnTableSize(wxSizeEvent& event)
{
	event.Skip();
	FitLastColumn();
}

void ibConsoleFrame::OnRowMenu(wxListEvent&)
{
	ShowMenu(GetSelected());
}

void ibConsoleFrame::ShowMenu(const ibConsoleNode& node)
{
	ibMenu menu;
	bool group = false;
	for (const ibCommand& command : GetCommands()) {
		group = group || command.m_beginsGroup;
		// The tool bar adds a cluster from anywhere; a menu holds what is for its node.
		const bool isClusters = node.m_kind == ibConsoleKind::Clusters || node.m_kind == ibConsoleKind::Cluster;
		if (!CanExecuteCommand(command.m_id, node) || (command.m_id == kAddCluster && !isClusters))
			continue;
		if (group && menu.GetMenuItemCount() != 0)
			menu.AppendSeparator();
		group = false;
		menu.Append(command.m_id, command.m_id == kDelete && node.m_kind == ibConsoleKind::Session ? wxString(_("End the session")) : command.m_text);
	}
	PopupMenu(&menu);
}

void ibConsoleFrame::OnCommand(wxCommandEvent& event)
{
	ExecuteCommand(event.GetId(), GetSelected());
}

void ibConsoleFrame::OnUpdateCommand(wxUpdateUIEvent& event)
{
	event.Enable(CanExecuteCommand(event.GetId(), GetSelected()));
}

void ibConsoleFrame::OnTimer(wxTimerEvent&)
{
	for (const std::unique_ptr<ibConsoleCluster>& cluster : m_clusters) {
		if (cluster->m_keepConnected && cluster->m_connection->IsClosed() && !cluster->m_connection->IsRefused()
			&& (cluster->m_entry.IsLocal() || !cluster->m_password.IsEmpty()))
			ConnectCluster(*cluster);
	}
	AskSessions();
}
