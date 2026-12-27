#ifndef __APP_CLUSTER_CONSOLE_H__
#define __APP_CLUSTER_CONSOLE_H__

// THE CONSOLE OF THE APPLICATION CLUSTERS — where a person tells the clusters which bases they serve: a list of clusters,
// this machine's and others', and in each its bases added, changed and taken away while it runs, its servers started and
// stopped, its sessions seen and ended, its administrators. A relative of the launcher: that one goes into what is set up,
// this one sets up what the clusters bring up.
//
// It keeps the list of the clusters alone (clusterList.h). What a cluster serves is the cluster's own (server.conf in its
// folder), said over its control socket (core/server/clusterConnection.h) — so any number of consoles show the same.

#include <memory>

#include <wx/app.h>

#include "core/net/ioThreads.h"
#include "deskgui/app.h"

class ibConsoleFrame;

class ibAppClusterConsole : public ibWxApp {
public:

	virtual wxString GetExeName() const override { return wxT("appcluster-console"); }

	virtual bool DoOnInit() override;
	virtual int  OnExit() override;

#if wxUSE_CMDLINE_PARSER
	virtual void OnInitCmdLine(wxCmdLineParser& parser) override;
	virtual bool OnCmdLineParsed(wxCmdLineParser& parser) override;
#endif

private:

	wxString                     m_folder;   // the cluster it was opened for (--dir); empty — the list as it is
	std::unique_ptr<ibIoThreads> m_io;       // the clusters' connections'
};

wxDECLARE_APP(ibAppClusterConsole);

#endif
