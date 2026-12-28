#ifndef _function_all_h__
#define _function_all_h__

#include <functional>

#include "deskgui/univ/dialog.h"
#include "deskgui/univ/ctrl/searchCtrl.h"
#include "deskgui/univ/ctrl/treeCtrl.h"

#include "protocol/protocolNode.h"

// ALL FUNCTIONS — the objects this person may open, grouped by kind: the desktop's dialog (enterprise/win/dlg), drawn
// from the server's schema (frmserver/schema/workspace/allFunctions.cpp) instead of reading the application itself.
// An item opened is the schema's command, made by the window (`open`); the dialog goes when it is done. An application has
// hundreds of them: the search over the tree narrows it as it is typed, and a kind with nothing in it is left out - as the
// browser's (functions.js).
class ibDialogFunctionAll : public ibDialog {
public:

	using Open = std::function<bool(long long item)>;

	ibDialogFunctionAll(wxWindow* parent, const ibProtocolNode& shown, Open open,
		wxWindowID id = wxID_ANY,
		const wxString& title = _("All operations"),
		const wxPoint& pos = wxDefaultPosition, const wxSize& size = wxSize(360, 440),
		long style = wxDEFAULT_DIALOG_STYLE
	);

protected:
	void OnTreeCtrlElementsItemActivated(wxTreeEvent& event);

private:
	void BuildTree();

	const ibProtocolNode m_shown;   // the schema's answer
	ibSearchCtrl*        m_searchCtrl;
	ibTreeCtrl*          m_treeCtrlElements;
	Open                 m_open;
};


#endif // !_function_all_h__
