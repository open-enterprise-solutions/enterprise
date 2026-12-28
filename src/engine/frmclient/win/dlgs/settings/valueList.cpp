#include "valueList.h"

#include "deskgui/univ/aui/auibar.h"
#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/dataview/dataview.h"
#include "deskgui/univ/dataview/dataviewEditOnActivate.h"   // the one way a cell opens on a double-click
#include "frmclient/backend/system/value/valueValueList.h"  // ibValueValueList — a choice that gives several
#include "frmclient/backend/system/value/valueType.h"       // ibValueTypeDescription::AdjustValue — a new line's empty value
#include "frmclient/win/dlgs/queryConstructor/queryGridModel.h"   // the one grid model for a plain list
#include "frmclient/win/dlgs/rowValueCell.h"                // the value's cell
#include "filterTreeModel.h"                                // ibFilterValueText — a value as its field's type writes it
#include "settingsStyle.h"                                  // the settings' verbs, their pictures and keys

#include <algorithm>
#include <wx/sizer.h>

namespace {

// The verbs — the toolbar's and the keys'.
enum { kCmdAdd = wxID_HIGHEST + 1, kCmdCopy, kCmdEdit, kCmdRemove, kCmdMoveUp, kCmdMoveDown };

}

ibDialogValueList::ibDialogValueList(wxWindow* parent, const ibTypeDescription& type, const ibMetaData* metaData,
	const std::vector<ibValue>& values)
	: ibDialog(parent, wxID_ANY, _("Edit value list"), wxDefaultPosition, parent->FromDIP(wxSize(380, 400)),
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
	, m_type(type), m_metaData(metaData), m_values(values)
{
	m_toolbar = new ibAuiToolBar(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORIZONTAL);
	m_toolbar->SetToolBitmapSize(FromDIP(wxSize(16, 16)));
	m_toolbar->AddTool(kCmdAdd, _("Add"), ibSettingsArt(wxASCII_STR(wxART_NEW), this), _("Add"));
	m_toolbar->AddTool(kCmdCopy, _("Copy"), ibSettingsArt(wxASCII_STR(wxART_COPY), this), _("Copy"));
	m_toolbar->AddTool(kCmdEdit, _("Edit"), ibSettingsArt(wxASCII_STR(wxART_EDIT), this), _("Edit"));
	m_toolbar->AddTool(kCmdRemove, _("Delete"), ibSettingsArt(wxASCII_STR(wxART_DELETE), this), _("Delete"));
	m_toolbar->AddSeparator();
	m_toolbar->AddTool(kCmdMoveUp, _("Move up"), ibSettingsArt(wxASCII_STR(wxART_GO_UP), this), _("Move up"));
	m_toolbar->AddTool(kCmdMoveDown, _("Move down"), ibSettingsArt(wxASCII_STR(wxART_GO_DOWN), this), _("Move down"));
	m_toolbar->Realize();
	m_toolbar->Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnAdd(); }, kCmdAdd);
	m_toolbar->Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnCopy(); }, kCmdCopy);
	m_toolbar->Bind(wxEVT_TOOL, [this](wxCommandEvent&) { EditLine(GetSelectedLine()); }, kCmdEdit);
	m_toolbar->Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnRemove(); }, kCmdRemove);
	m_toolbar->Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnMove(-1); }, kCmdMoveUp);
	m_toolbar->Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnMove(1); }, kCmdMoveDown);

	m_rows = new ibDataViewCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxDV_ROW_LINES | wxDV_SINGLE | wxDV_NO_HEADER);
	ibStyleSettingsGrid(m_rows);
	m_rowsModel = new ibQueryGridModel();
	m_rowsModel->SetReader([this](unsigned int row, unsigned int) {
		return row < m_values.size() ? ibFilterValueText(m_values[row], m_type) : wxString(); });
	m_rows->AssociateModel(m_rowsModel.get());

	ibRowValueCellRenderer* const cell = new ibRowValueCellRenderer(this, ibRowValueCellRenderer::FieldChooser(),
		[this](const ibDataViewItem& item) {
			const unsigned int row = m_rowsModel->GetRow(item);
			return row < m_values.size() ? m_values[row] : ibValue();
		},
		[this](const ibDataViewItem& item, const ibValue& value) { SetLine(m_rowsModel->GetRow(item), value); });
	cell->SetTypeSource([this](const ibDataViewItem&) { return m_type; }, [this] { return m_metaData; });
	m_rows->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Value"), cell, kGridCol1, FromDIP(340), wxAlignment::wxALIGN_LEFT));
	ibDataViewEditOnActivate(m_rows);
	ibBindToolKeys(m_rows->GetMainWindow(), m_toolbar, {
		{ wxACCEL_NORMAL, WXK_INSERT, kCmdAdd },
		{ wxACCEL_NORMAL, WXK_F9, kCmdCopy },
		{ wxACCEL_NORMAL, WXK_F2, kCmdEdit },
		{ wxACCEL_NORMAL, WXK_DELETE, kCmdRemove } });

	wxBoxSizer* const head = new wxBoxSizer(wxHORIZONTAL);
	head->Add(new ibStaticText(this, wxID_ANY, _("Values:")), wxSizerFlags().CentreVertical().Border(wxRIGHT, FromDIP(6)));
	head->AddStretchSpacer();
	head->Add(m_toolbar);
	wxBoxSizer* const outer = new wxBoxSizer(wxVERTICAL);
	outer->Add(head, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT | wxTOP, FromDIP(6)));
	outer->Add(m_rows, wxSizerFlags(1).Expand().Border(wxALL, FromDIP(6)));
	outer->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(6)));
	SetSizer(outer);

	FillRows();
	SelectLine(0);
	CentreOnParent();
}

ibDialogValueList::~ibDialogValueList() = default;

bool ibDialogValueList::ShowValueListDialog(wxWindow* parent, const ibTypeDescription& type, const ibMetaData* metaData,
	std::vector<ibValue>& values)
{
	ibDialogValueList dialog(parent, type, metaData, values);
	if (dialog.ShowModal() != wxID_OK)
		return false;
	std::erase_if(dialog.m_values, [](const ibValue& value) { return value.GetType() == ibValueTypes::TYPE_EMPTY; });
	if (dialog.m_values == values)
		return false;
	values = std::move(dialog.m_values);
	return true;
}

void ibDialogValueList::FillRows()
{
	m_rows->FinishEditing();   // …a line's editor stays with its line: the lines may have moved
	m_rowsModel->SetRowCount(static_cast<unsigned int>(m_values.size()));
}

long ibDialogValueList::GetSelectedLine() const
{
	const ibDataViewItem item = m_rows->GetSelection();
	return item.IsOk() ? static_cast<long>(m_rowsModel->GetRow(item)) : wxNOT_FOUND;
}

void ibDialogValueList::SelectLine(long line)
{
	if (line < 0 || static_cast<size_t>(line) >= m_values.size())
		return;
	const ibDataViewItem item = m_rowsModel->GetItem(static_cast<unsigned int>(line));
	m_rows->Select(item);
	m_rows->EnsureVisible(item);
}

// The cell opened after the window is laid out — a line added is answered where it stands.
void ibDialogValueList::EditLine(long line)
{
	if (line < 0 || static_cast<size_t>(line) >= m_values.size())
		return;
	SelectLine(line);
	const ibDataViewItem item = m_rowsModel->GetItem(static_cast<unsigned int>(line));
	m_rows->CallAfter([this, item] { m_rows->EditItem(item, m_rows->GetColumn(0)); });
}

void ibDialogValueList::SetLine(unsigned int line, const ibValue& value)
{
	if (line >= m_values.size())
		return;
	ibValueValueList* several = nullptr;
	if (!value.ConvertToValue(several) || several == nullptr) {
		m_values[line] = value;
		return;
	}
	if (several->m_listValue.empty())
		return;
	m_values[line] = several->m_listValue.front();
	m_values.insert(m_values.begin() + line + 1, several->m_listValue.begin() + 1, several->m_listValue.end());
	FillRows();
	SelectLine(static_cast<long>(line + several->m_listValue.size()) - 1);
}

//*******************************************************************
//*                             Events                              *
//*******************************************************************

void ibDialogValueList::OnAdd()
{
	// …a new line holds the empty value of the field's type, as a condition's new value does; of several types — none yet.
	const long line = GetSelectedLine() == wxNOT_FOUND ? static_cast<long>(m_values.size()) : GetSelectedLine() + 1;
	m_values.insert(m_values.begin() + line, ibValueTypeDescription::AdjustValue(m_type, m_metaData));
	FillRows();
	EditLine(line);
}

void ibDialogValueList::OnCopy()
{
	const long line = GetSelectedLine();
	if (line == wxNOT_FOUND)
		return;
	const ibValue copied = m_values[line];
	m_values.insert(m_values.begin() + line + 1, copied);
	FillRows();
	EditLine(line + 1);
}

void ibDialogValueList::OnRemove()
{
	const long line = GetSelectedLine();
	if (line == wxNOT_FOUND)
		return;
	m_values.erase(m_values.begin() + line);
	FillRows();
	SelectLine(std::min(line, static_cast<long>(m_values.size()) - 1));
}

void ibDialogValueList::OnMove(int step)
{
	const long line = GetSelectedLine(), to = line + step;
	if (line == wxNOT_FOUND || to < 0 || static_cast<size_t>(to) >= m_values.size())
		return;
	std::swap(m_values[line], m_values[to]);
	FillRows();
	SelectLine(to);
}
