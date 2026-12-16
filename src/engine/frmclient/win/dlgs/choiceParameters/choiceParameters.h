#ifndef __CHOICE_PARAMETERS_DLG_H__
#define __CHOICE_PARAMETERS_DLG_H__

// THE CHOICE PARAMETERS — the window of a field's fixed conditions (the server's ibPropertyChoiceParameters, #773): a row a
// field of what is chosen, `Filter.<field>`, and the value it must hold — only warehouses of one kind, only what is not
// marked for deletion. Its companion beside it edits the links, whose value comes from a field (choiceParameterLinks.h).
//
// It edits a BUFFER, not the property: the rows are copied in when the window opens and written back only on OK, so
// Cancel really cancels — the shape of its companion's.
//
// ⭐ LAID OUT AS A FILTER IS (Max, 2026-12-15: "as in the filter"), its window ibFilterEditor: the available fields on the
// left, carried over to the right by a double-click, a drag or the toolbar; the rows on the right, the value chosen in
// its cell. The fields are the server's catalogue — those of what this one refers to that hold a fixed value, each with
// the type it is held in (the row's Targets, ibChoiceParameterType); a composite field's types are nodes, their fields
// under them. A field the server gives no type for holds no fixed value (ibIsChoiceParameterType there).
//
// ⭐ THE VALUE IS EDITED THROUGH THE DOOR A FILTER'S VALUE IS: the row-value cell, typed by the row's field
// (ibRowValueCellRenderer) — a field of more than one type asks which first, then a number in its mask, a date on its
// calendar, an enumeration's member and a Boolean chosen, a reference's value among those its application declares — the
// studio's own window (ibShowPredefinedSelector), opened by the frame (ibFrontendMainFrame::ChooseValue). A value is read
// as the server names it, where its type lists it (the row's Values).

#include "deskgui/univ/dialog.h"
#include "deskgui/univ/ctrl/treeCtrl.h"

#include <utility>
#include <vector>

#include "frmclient/frmclient.h"   // FRMCLIENT_API
#include "frmclient/backend/compiler/value.h"   // ibValue — a listed value, compared to a row's
#include "core/description/choiceLinkDescription.h"
#include "core/description/typeDescription.h"

class FRMCLIENT_API ibBackendProperty;

class ibDialogChoiceParameters : public ibDialog {
public:

	ibDialogChoiceParameters(wxWindow* parent, ibBackendProperty* property, const ibChoiceParametersDescription& params);
	~ibDialogChoiceParameters();   // out of line — its model is held by a forward-declared type

	// ⭐ OK GOES THROUGH OR IT REFUSES, on a row with no value — see the .cpp.
	virtual bool Validate() override;

	// The edited rows — read after ShowModal() returns wxID_OK.
	const ibChoiceParametersDescription& GetParameters() const { return m_params; }

	// The studio's entry: the window over a ChoiceParameters property, and whether its rows changed. Mirrors
	// ibDialogChoiceParameterLinks::ShowChoiceParameterLinksDialog.
	static bool ShowChoiceParametersDialog(ibBackendProperty* property, ibChoiceParametersDescription& params);

private:

	// WHAT A FIELD BELONGS TO — a type this one refers to, a node of the left pane when there is more than one.
	struct ibTarget {
		wxString m_label;
		wxIcon   m_icon;
	};
	// A FIELD A ROW MAY NAME — as the server offered it: its id, the type it is a field of (m_targets), its word in the
	// Field cell and in the left pane, its picture, the type its value is held in, and what that type lists, each named.
	struct ibOffered {
		ibAppMetaId          m_id;
		size_t               m_target = 0;
		wxString             m_label;
		wxString             m_field;
		wxIcon               m_icon;
		ibTypeDescription    m_type;
		std::vector<ibValue> m_values;
		wxArrayString        m_captions;
		ibValue              m_empty;     // the type's empty value, as the server writes it: what a row given nothing holds
	};

	void BuildCatalogue(ibBackendProperty* property);
	wxWindow* BuildAvailablePane(wxWindow* parent);
	wxWindow* BuildRowsPane(wxWindow* parent);

	const ibOffered* Offered(const ibAppMetaId& id) const;
	// The field a node of the left pane stands for; a type's node, none.
	const ibOffered* OfferedAt(const wxTreeItemId& item) const;

	// What a row's cell says — the grid's reader.
	wxString RowCellText(unsigned int row, unsigned int col) const;
	// What a row's value reads as — the word its type lists it by, or its text as the field's type writes it.
	wxString ValueText(const ibChoiceParameterDescription& row) const;

	void FillRows();
	long SelectedLine() const;
	void SelectLine(long line);
	void EditLine(long line, unsigned int column);

	// The field carried over from the left: a new row, its value asked — or the row that names it already, selected.
	void AddField(const ibOffered* offered);

	void OnRemove();

	ibChoiceParametersDescription m_params;   // the buffer
	const class ibMetaData*       m_metaData = nullptr;   // the field's application — the one a type is read against
	std::vector<ibTarget>         m_targets;
	std::vector<ibOffered>        m_offered;
	wxIcon                        m_fieldIcon;   // the picture an ordinary field wears where the server sends none

	ibTreeCtrl*                                  m_available = nullptr;
	std::vector<std::pair<wxTreeItemId, size_t>> m_availableItems;   // a field's node, its place in m_offered
	wxTreeItemId                                 m_dragged;          // the node a drag carries — the drop reads it

	class ibAuiToolBar*                     m_toolbar = nullptr;
	class ibDataViewCtrl*                   m_rows = nullptr;
	wxObjectDataPtr<class ibQueryGridModel> m_rowsModel;
};

#endif // __CHOICE_PARAMETERS_DLG_H__
