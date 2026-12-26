#ifndef _FRMCLIENT_VIEW_NOTEBOOK_H__
#define _FRMCLIENT_VIEW_NOTEBOOK_H__

#include "deskgui/univ/aui/auibook.h"

#include "frmclient/visualView/ctrl/window.h"

class ibPanelPage;

// THE NOTEBOOK OF A VIEW — the old desktop's:its pages the controls in it, the one
// the State's ActivePage names brought up. A page picked goes to the server (Page), a tab dragged too (Move) - each with
// the next call while nothing there runs on it (Subscribed).
class ibValueNotebook : public ibValueWindow {
public:
	ibValueNotebook(ibVisualHostClient& host, long long controlId) : ibValueWindow(host, controlId) {}

	virtual void Create(wxWindow* parent, const ibProtocolNode& node) override;
	virtual void Update(const ibProtocolNode& node) override;
	// …its page the server's where the patch says so (ActivePage, Version): one the person picked and the server has not been
	// told of yet stays - the node still names the page before it.
	virtual void Update(const ibProtocolNode& node, const ibProtocolNode& patch) override;
	virtual wxWindow* GetWindow() const override { return m_notebook; }
	// …its pages' titles in the column it stands in; none while it is hidden
	virtual void CollectLabelGrid(ibLabelGrid& grid, size_t column, int orient) const override;

private:

	// Its tabs and its look, and the active page brought up.
	void UpdateNotebook(const ibProtocolNode& node);

	// The active page brought up once it is on the notebook — the server's, or the one the studio selected (a page
	// selected in the editor, ibValueNotebookPage::OnSelected); asked by the notebook as it is drawn, and by each page put
	// on it after: the pages are drawn after the notebook.
	void SelectActivePage();

	void OnPageChanged(ibAuiNotebookEvent& event);
	void OnEndDrag(ibAuiNotebookEvent& event);

	ibAuiNotebook* m_notebook = nullptr;
	long long      m_activePage = 0;   // the State's ActivePage, by its control id; 0 — none

	friend class ibValueNotebookPage;
};

// A page of a notebook: on it while the State says it is Visible, its tab the State's Title and Picture.
class ibValueNotebookPage : public ibValueControl {
public:
	ibValueNotebookPage(ibVisualHostClient& host, long long controlId) : ibValueControl(host, controlId) {}

	virtual int GetComponentType() const override { return COMPONENT_TYPE_WINDOW; }

	virtual void Create(wxWindow* parent, const ibProtocolNode& node) override;
	virtual void Update(const ibProtocolNode& node) override;
	virtual void OnSelected() override;
	virtual wxWindow* GetWindow() const override;
	virtual wxSizer*  GetSizer() const override;
	// …what is on it in the column the notebook stands in, shown or behind its tab, as the page lays it out
	virtual void CollectLabelGrid(ibLabelGrid& grid, size_t column, int orient) const override;

private:

	// The notebook it is a page of.
	ibValueNotebook* GetNotebook() const;

	ibPanelPage* m_page = nullptr;
};

#endif
