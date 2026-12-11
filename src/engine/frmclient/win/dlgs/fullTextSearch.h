#ifndef _FRMCLIENT_FULL_TEXT_SEARCH_H__
#define _FRMCLIENT_FULL_TEXT_SEARCH_H__

#include "deskgui/univ/dialog.h"
#include "deskgui/univ/ctrl/listCtrl.h"

#include "frmclient/frmclient.h"
#include "protocol/protocolNode.h"

class ibButton;
class ibCheckBox;
class ibGauge;
class ibStaticText;
class ibTextCtrl;

// THE BASE'S FULL-TEXT SEARCH INDEX - Administration → Full-text search index: the mode switched, the index built and
// cleared, as the server's schema holds them (frmserver/schema/workspace/fullTextSearch.cpp). The build goes a portion
// per call, so the window stays alive and Stop is heard between portions; a stopped build is told how far it got.
class FRMCLIENT_API ibDialogFullTextSearch : public ibDialog {
public:

	ibDialogFullTextSearch(wxWindow* parent, const ibProtocolNode& shown);

private:

	// What the server says now, read into the window.
	void Show(const ibProtocolNode& shown);
	// The schema asked again; false - refused, and the person told why.
	bool Refresh();
	// One of the schema's commands; false - refused, and the person told why.
	bool Command(int command, bool withEnabled = false, bool enabled = false);

	void OnEnabled(wxCommandEvent& event);
	void OnUpdate(wxCommandEvent& event);
	void OnStop(wxCommandEvent& event);
	void OnClear(wxCommandEvent& event);
	void OnClose(wxCloseEvent& event);

	ibCheckBox*   m_enabled = nullptr;
	ibStaticText* m_state = nullptr;
	ibStaticText* m_updated = nullptr;
	ibGauge*      m_gauge = nullptr;
	ibButton*     m_update = nullptr;
	ibButton*     m_stop = nullptr;
	ibButton*     m_clear = nullptr;
	ibButton*     m_close = nullptr;

	bool      m_running = false;
	bool      m_stopAsked = false;
	bool      m_indexTrue = false;
	long long m_indexed = 0;
	long long m_total = 0;
};

// FIND IN DATA - the records holding every word of a text, among those the person may read; a double click opens one
// in its form. Not modal: the record opens beside it, and the person goes on to the next.
class FRMCLIENT_API ibDialogFullTextFind : public ibDialog {
public:

	ibDialogFullTextFind(wxWindow* parent);

private:

	void OnFind(wxCommandEvent& event);
	void OnOpen(wxListEvent& event);
	void OnClose(wxCloseEvent& event);

	ibTextCtrl*   m_text = nullptr;
	ibStaticText* m_found = nullptr;
	ibListCtrl*   m_hits = nullptr;
};

#endif
