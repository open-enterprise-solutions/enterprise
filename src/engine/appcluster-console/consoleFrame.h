#ifndef __CONSOLE_FRAME_H__
#define __CONSOLE_FRAME_H__

// THE CONSOLE'S WINDOW — the clusters and what they hold in a tree, what is picked out in it in a table beside. A command
// is for the row picked out in the table, and for the tree's node when there is none.
//
// What is shown is what the clusters said last (ibClusterConnection): each says its list again as it changes, and the
// window follows it row by row, the one picked out kept.

#include <map>
#include <memory>
#include <utility>
#include <vector>

#include <wx/listbase.h>
#include <wx/timer.h>
#include <wx/treebase.h>

#include "core/server/clusterConnection.h"
#include "deskgui/univ/frame.h"

#include "clusterList.h"

class ibAuiToolBar;
class ibListCtrl;
class ibMenu;
class ibTreeCtrl;

// A CLUSTER OF THE LIST, with its connection while there is one.
struct ibConsoleCluster {
	ibClusterEntry                       m_entry;
	ibString                             m_password;   // as typed, for this run alone
	bool                                 m_keepConnected = false;   // to be kept connected: lost, it is opened again
	std::unique_ptr<ibClusterConnection> m_connection;
	wxTreeItemId                         m_item;
	wxTreeItemId                         m_basesItem;
	wxTreeItemId                         m_administratorsItem;
	std::map<ibString, wxTreeItemId>     m_baseItems;
};

// WHAT A NODE OF THE TREE OR A ROW OF THE TABLE IS.
enum class ibConsoleKind { Clusters, Cluster, Bases, Base, Server, Sessions, Session, Administrators, Administrator };

struct ibConsoleNode {
	ibConsoleKind     m_kind = ibConsoleKind::Clusters;
	ibConsoleCluster* m_cluster = nullptr;
	ibString          m_base;
	unsigned          m_route = 0;
	ibString          m_id;   // a session's, or an administrator's name

	bool operator==(const ibConsoleNode& other) const
	{
		return m_kind == other.m_kind && m_cluster == other.m_cluster && m_base == other.m_base && m_route == other.m_route
			&& m_id == other.m_id;
	}
};

class ibConsoleFrame : public ibFrame {
public:

	// `folder` — this machine's cluster to open at once, added to the list when it is not there; empty — none.
	ibConsoleFrame(ibIoThreads& io, const wxString& folder);
	virtual ~ibConsoleFrame();

private:

	// A row of the table: what it is and its cells.
	using ibRow    = std::pair<ibConsoleNode, std::vector<wxString>>;
	using ibColumn = std::pair<wxString, int>;   // its title and its width

	ibConsoleCluster& AddCluster(const ibClusterEntry& entry);
	void              SaveClusters() const;
	// The cluster asked for, by its folder or its address; an administrator's password is asked for when it is not known.
	void ConnectCluster(ibConsoleCluster& cluster);

	// THE TREE — the node of an item; a cluster's nodes brought to what it said last.
	ibConsoleNode GetNode(const wxTreeItemId& item) const;
	wxTreeItemId  AppendNode(const wxTreeItemId& parent, const wxString& text, const ibConsoleNode& node);
	void          DeleteNode(const wxTreeItemId& item);
	void          UpdateCluster(ibConsoleCluster& cluster);

	// THE TABLE — of the tree's node: its columns and rows made, and what differs from the shown drawn.
	void UpdateTable();
	void FillTable(const ibConsoleNode& node, std::vector<ibColumn>& columns, std::vector<ibRow>& rows) const;
	void FitLastColumn();
	void AskSessions();

	// What a command is for, and whether it is for it.
	ibConsoleNode GetSelected() const;
	bool          CanExecuteCommand(int command, const ibConsoleNode& node) const;
	void          ExecuteCommand(int command, const ibConsoleNode& node);
	bool          Confirm(const wxString& question);
	// A verb whose refusal is said in a box.
	void          Ask(ibConsoleCluster& cluster, const char* verb, ibDataNode& message);

	void AddBase(ibConsoleCluster& cluster);
	// The kinds of a base the cluster opens are known: it asks them of its application server as it starts. Not yet — said so,
	// and asked again.
	bool CheckKinds(ibConsoleCluster& cluster);
	void ChangeSelected(const ibConsoleNode& node);
	void DeleteSelected(const ibConsoleNode& node);
	void ChangeServers(const char* verb, const ibConsoleNode& node);
	void ChangeListener(ibConsoleCluster& cluster);
	void StartCluster(ibConsoleCluster& cluster);

	void OnTreeSelected(wxTreeEvent& event);
	void OnTreeActivated(wxTreeEvent& event);
	void OnTreeMenu(wxTreeEvent& event);
	void OnRowActivated(wxListEvent& event);
	void OnRowMenu(wxListEvent& event);
	void OnTableSize(wxSizeEvent& event);
	void OnCommand(wxCommandEvent& event);
	void OnUpdateCommand(wxUpdateUIEvent& event);
	void OnTimer(wxTimerEvent& event);

	void ShowMenu(const ibConsoleNode& node);

	ibIoThreads&                                   m_io;
	std::vector<std::unique_ptr<ibConsoleCluster>> m_clusters;
	ibTreeCtrl*                                    m_tree;
	ibListCtrl*                                    m_table;
	ibAuiToolBar*                                  m_toolBar;
	wxTimer                                        m_timer;

	std::map<wxTreeItemIdValue, ibConsoleNode>     m_nodes;      // the tree's
	std::vector<ibColumn>                          m_columns;    // the table's, as shown
	std::vector<ibRow>                             m_rows;
	ibConsoleNode                                  m_sessionsOf;   // the node the sessions held are of
	std::vector<ibClusterSession>                  m_sessions;
	ibString                                       m_sessionsError;
};

#endif
