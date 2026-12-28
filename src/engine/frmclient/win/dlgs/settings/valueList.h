#ifndef __SETTINGS_VALUE_LIST_H__
#define __SETTINGS_VALUE_LIST_H__

// ---------------------------------------------------------------------------
// ibDialogValueList — THE VALUES A CONDITION COMPARES WITH, when it compares with a list («in list», «not in list»,
// «in group from list»…): a line a value, each edited in the cell every settings grid edits a value in
// (ibRowValueCellRenderer), of the type of the field compared.
//
// A choice that gives several gives a line to each. A line of a field of several types that was given nothing is no
// value and does not go into the list.
// ---------------------------------------------------------------------------

#include <vector>

#include <wx/object.h>

#include "core/description/typeDescription.h"
#include "deskgui/univ/dialog.h"
#include "frmclient/backend/compiler/value.h"

class ibAuiToolBar;
class ibDataViewCtrl;
class ibMetaData;
class ibQueryGridModel;

class ibDialogValueList : public ibDialog {
public:

	// THE DOOR — `values` as the window gave them back; false: Cancel, or nothing changed.
	static bool ShowValueListDialog(wxWindow* parent, const ibTypeDescription& type, const ibMetaData* metaData,
		std::vector<ibValue>& values);

private:

	ibDialogValueList(wxWindow* parent, const ibTypeDescription& type, const ibMetaData* metaData, const std::vector<ibValue>& values);
	~ibDialogValueList();   // out of line — its model is held by a forward-declared type

	void FillRows();
	long GetSelectedLine() const;
	void SelectLine(long line);
	void EditLine(long line);
	// What was given to a line — a value, or several: those after the first stand under it.
	void SetLine(unsigned int line, const ibValue& value);

	void OnAdd();
	void OnCopy();
	void OnRemove();
	void OnMove(int step);

	ibTypeDescription    m_type;
	const ibMetaData*    m_metaData;
	std::vector<ibValue> m_values;

	ibAuiToolBar*                     m_toolbar = nullptr;
	ibDataViewCtrl*                   m_rows = nullptr;
	wxObjectDataPtr<ibQueryGridModel> m_rowsModel;
};

#endif
