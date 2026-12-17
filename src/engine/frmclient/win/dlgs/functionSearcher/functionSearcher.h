#if !defined(_FUNCTIONLIST_H__)
#define _FUNCTIONLIST_H__

#include <wx/sizer.h>
#include "deskgui/univ/ctrl/button.h"
#include "deskgui/univ/ctrl/checkBox.h"
#include "deskgui/univ/dialog.h"
#include "deskgui/univ/ctrl/listCtrl.h"

// The old desktop's:its module's procedures and functions, and the handlers it may
// have — the module's tab asked for those (ibProtocol::ibView::ibModule::ibRequest::Procedures), its document the desktop's metaobject.
class ibTabDocument;
class ibCodeEditor;

#include <vector>

struct ibFunctionList : public ibDialog
{
	wxArrayString aListName;
	wxArrayInt aListImage;

	ibCheckBox *m_Sort;
	ibButton *m_Cancel;
	ibButton *m_OK;

	ibListCtrl *m_listProcedures;

	ibTabDocument *m_docModule;
	ibCodeEditor *m_codeEditor;

	// One procedure or function of the list — an item's data is its index in m_rows, which no order of the list moves.
	struct ibProcedureRow {
		wxString m_name;
		int m_image;       // a procedure's or a function's picture
		int m_line;        // where it starts, from 1; not written yet: the line it will be written after
		int m_offset;      // its lines; wxNOT_FOUND: not written yet
		wxString m_args;   // not written yet: its parameters, as a template writes them
	};

	std::vector<ibProcedureRow> m_rows;   // as the module has them, the handlers not written yet after

public:

	ibFunctionList(ibTabDocument *moduleDoc, ibCodeEditor* parent);   // standard constructor

	void OnButtonOk(wxCommandEvent &event);
	void OnButtonCancel(wxCommandEvent &event);
	void OnCheckBoxSort(wxCommandEvent &event);
	void OnItemSelected(wxListEvent &event);

private:

	void FillList();
};

#endif // !defined(_FUNCTIONLIST_H__)
