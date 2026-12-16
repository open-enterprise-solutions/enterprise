#include "choiceParameters.h"

#include "core/formatString.h"   // ibFormatString::FromTypeDesc — a value shown as the field's type writes it
#include "frmclient/backend/propertyManager/propertyObject.h"                  // ibBackendProperty — the row the window is over
#include "frmclient/backend/propertyManager/property/propertyChoiceLink.h"     // the server's catalogue, read off the row
#include "frmclient/win/dlgs/callbackDropTarget.h"                            // a field dragged over from the left
#include "frmclient/win/dlgs/queryConstructor/queryGridModel.h"               // the one grid model for a plain list
#include "frmclient/win/dlgs/rowValueCell.h"                                  // the Value cell — a filter's value's door
#include "frmclient/win/dlgs/settings/settingsStyle.h"                        // the filter's verbs, their pictures and keys
#include "deskgui/univ/aui/auibar.h"
#include "deskgui/univ/dataview/dataview.h"
#include "deskgui/univ/dataview/dataviewEditOnActivate.h"   // …and the one way a cell opens on a double-click
#include "deskgui/univ/dataview/dvrenderers.h"              // the Field cell: its picture and its word
#include "deskgui/univ/ctrl/staticLine.h"
#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/messageDialog.h"                     // the refusal OK gives on a row with no value
#include "deskgui/univ/panel.h"
#include "deskgui/univ/splitterWindow.h"

#include <algorithm>
#include <wx/dnd.h>
#include <wx/imaglist.h>
#include <wx/sizer.h>

namespace {

// ⭐ `Filter.` IS WHAT A PARAMETER IS, as its companion's window spells it (choiceParameterLinks.cpp).
const wxString kFilter = wxT("Filter.");

// The verbs — the toolbar's and the keys'.
enum { kCmdAdd = wxID_HIGHEST + 1, kCmdRemove };

}

ibDialogChoiceParameters::ibDialogChoiceParameters(wxWindow* parent, ibBackendProperty* property,
	const ibChoiceParametersDescription& params)
	: ibDialog(parent, wxID_ANY, _("Choice parameters"), wxDefaultPosition, wxSize(720, 400),
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
	, m_params(params)
{
	BuildCatalogue(property);

	// Draggable split, as the filter's: LEFT the available fields, RIGHT the rows.
	ibSplitterWindow* const splitter = new ibSplitterWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxSP_LIVE_UPDATE | wxSP_3DSASH);
	splitter->SetMinimumPaneSize(FromDIP(120));
	wxWindow* const left = BuildAvailablePane(splitter);
	wxWindow* const right = BuildRowsPane(splitter);
	splitter->SplitVertically(left, right, FromDIP(240));

	wxBoxSizer* const outer = new wxBoxSizer(wxVERTICAL);
	outer->Add(splitter, wxSizerFlags(1).Expand().Border(wxALL, FromDIP(6)));
	outer->Add(new ibStaticLine(this), wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, FromDIP(6)));
	outer->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), wxSizerFlags().Expand().Border(wxALL, FromDIP(6)));
	SetSizer(outer);

	FillRows();
	CentreOnParent();
}

ibDialogChoiceParameters::~ibDialogChoiceParameters() = default;

// THE CATALOGUE — the fields of what this one refers to, per type, those that hold a fixed value, each with its type and
// what that lists (the row's Targets). With one target type the type's prefix would be noise.
void ibDialogChoiceParameters::BuildCatalogue(ibBackendProperty* property)
{
	m_fieldIcon = ibValue::GetIconGroup();   // the attribute picture, as the filter's field tree wears it
	if (property == nullptr)
		return;

	const ibPropertyObject* const owner = property->GetPropertyObject();   // CONST: the non-const GetMetaData wxFAILs
	m_metaData = owner != nullptr ? owner->GetMetaData() : nullptr;

	ibPropertyChoiceList targets;
	ibFieldReferenceTypes(property, targets);
	for (unsigned int type = 0; type < targets.GetCount(); type++) {
		ibTarget target;
		target.m_label = targets.GetName(type).ToWxString();
		if (targets.GetBitmap(type).IsOk())
			target.m_icon.CopyFromBitmap(targets.GetBitmap(type));
		m_targets.push_back(target);

		ibPropertyChoiceList fields;
		ibChoiceParameterList(property, targets.GetId(type), fields);
		for (unsigned int idx = 0; idx < fields.GetCount(); idx++) {
			ibOffered offered;
			offered.m_id = fields.GetId(idx);
			if (!ibChoiceParameterType(property, targets.GetId(type), offered.m_id, offered.m_type, offered.m_values,
					offered.m_captions, offered.m_empty))
				continue;   // no fixed value is held for it
			offered.m_target = m_targets.size() - 1;
			offered.m_field = fields.GetName(idx).ToWxString();
			offered.m_label = targets.GetCount() > 1 ? target.m_label + wxT(".") + offered.m_field : offered.m_field;
			const wxBitmap& picture = fields.GetBitmap(idx);
			if (picture.IsOk())
				offered.m_icon.CopyFromBitmap(picture);
			m_offered.push_back(std::move(offered));
		}
	}
}

// ---- left: the available fields, a composite field's types as nodes ----------------------------------------------------
wxWindow* ibDialogChoiceParameters::BuildAvailablePane(wxWindow* parent)
{
	ibPanel* const pane = new ibPanel(parent);
	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(new ibStaticText(pane, wxID_ANY, _("Available fields")), wxSizerFlags().Border(wxALL, FromDIP(4)));
	m_available = new ibTreeCtrl(pane, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxTR_HAS_BUTTONS | wxTR_SINGLE | wxTR_HIDE_ROOT | wxTR_LINES_AT_ROOT | wxTR_NO_LINES | wxTR_TWIST_BUTTONS);
	sizer->Add(m_available, wxSizerFlags(1).Expand().Border(wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(4)));
	pane->SetSizer(sizer);

	// ONE PICTURE, ADDED ONCE — a tree's image list is by index (the filter's ibSettingsFieldIcon).
	wxImageList* const images = new wxImageList(16, 16);
	images->Add(m_fieldIcon);
	m_available->AssignImageList(images);
	const auto pictureOf = [images](const wxIcon& icon) -> int {
		if (!icon.IsOk())
			return 0;
		for (int idx = 0; idx < images->GetImageCount(); idx++) {
			if (images->GetIcon(idx).IsSameAs(icon))
				return idx;
		}
		return images->Add(icon);
	};

	// A field of one type hangs at the root; a composite field's types are nodes, each field under its own.
	const wxTreeItemId root = m_available->AddRoot(wxEmptyString);
	std::vector<wxTreeItemId> nodes(m_targets.size(), root);
	if (m_targets.size() > 1) {
		for (size_t type = 0; type < m_targets.size(); type++) {
			const int picture = pictureOf(m_targets[type].m_icon);
			nodes[type] = m_available->AppendItem(root, m_targets[type].m_label, picture, picture);
		}
	}
	for (size_t at = 0; at < m_offered.size(); at++) {
		const ibOffered& offered = m_offered[at];
		const int picture = pictureOf(offered.m_icon);
		m_availableItems.emplace_back(m_available->AppendItem(nodes[offered.m_target], offered.m_field, picture, picture), at);
	}
	m_available->ExpandAll();

	// Carried over as the filter carries a field: a double-click, or a drag onto the rows.
	m_available->Bind(wxEVT_TREE_ITEM_ACTIVATED, [this](wxTreeEvent& event) { AddField(OfferedAt(event.GetItem())); });
	m_available->Bind(wxEVT_TREE_BEGIN_DRAG, [this](wxTreeEvent& event) {
		if (OfferedAt(event.GetItem()) == nullptr)
			return;   // a type's node is not a field
		m_dragged = event.GetItem();
		wxTextDataObject data(m_available->GetItemText(m_dragged));
		wxDropSource source(m_available);
		source.SetData(data);
		source.DoDragDrop(wxDrag_CopyOnly);
	});
	return pane;
}

// ---- right: the rows, the toolbar over them ----------------------------------------------------------------------------
wxWindow* ibDialogChoiceParameters::BuildRowsPane(wxWindow* parent)
{
	ibPanel* const pane = new ibPanel(parent);
	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);

	// THE VERBS ARE THE FILTER'S, wearing its pictures (ibSettingsArt), and its keys press them.
	m_toolbar = new ibAuiToolBar(pane, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORIZONTAL);
	m_toolbar->SetToolBitmapSize(FromDIP(wxSize(16, 16)));
	m_toolbar->AddTool(kCmdAdd, _("Add"), ibSettingsArt(wxASCII_STR(wxART_NEW), this), _("Add"));
	m_toolbar->AddTool(kCmdRemove, _("Delete"), ibSettingsArt(wxASCII_STR(wxART_DELETE), this), _("Delete"));
	m_toolbar->Realize();
	m_toolbar->Bind(wxEVT_TOOL, [this](wxCommandEvent&) {
		AddField(OfferedAt(m_available->GetSelection()));
	}, kCmdAdd);
	m_toolbar->Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnRemove(); }, kCmdRemove);
	sizer->Add(m_toolbar, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT | wxTOP, FromDIP(4)));

	m_rows = new ibDataViewCtrl(pane, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxDV_ROW_LINES | wxDV_SINGLE);
	ibStyleSettingsGrid(m_rows);
	m_rowsModel = new ibQueryGridModel();
	m_rowsModel->SetReader([this](unsigned int row, unsigned int col) { return RowCellText(row, col); });
	m_rowsModel->SetIconColumn(kGridCol1, m_fieldIcon);
	m_rowsModel->SetIconReader([this](unsigned int row) -> wxIcon {
		const ibOffered* const offered = row < m_params.m_rows.size() ? Offered(m_params.m_rows[row].m_parameter) : nullptr;
		return offered != nullptr ? offered->m_icon : wxNullIcon;
	});
	m_rows->AssociateModel(m_rowsModel.get());

	// The field is carried over from the left, never typed: the cell only says it.
	m_rows->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Name"),
		new ibDataViewIconTextRenderer(ibDataViewIconTextRenderer::GetDefaultType(), wxDATAVIEW_CELL_INERT),
		kGridCol1, FromDIP(200), wxAlignment::wxALIGN_LEFT));

	// The value in the row's field's type — the cell works in values, a row in nodes.
	ibRowValueCellRenderer* const valueCell = new ibRowValueCellRenderer(this, ibRowValueCellRenderer::FieldChooser(),
		[this](const ibDataViewItem& item) -> ibValue {
			const unsigned int line = m_rowsModel->GetRow(item);
			if (line >= m_params.m_rows.size())
				return ibValue();
			const ibChoiceParameterDescription& row = m_params.m_rows[line];
			if (!(row.m_value == ibDataNode()))
				return ibValue::FromNode(row.m_value);
			const ibOffered* const offered = Offered(row.m_parameter);
			return offered != nullptr ? offered->m_empty : ibValue();
		},
		[this](const ibDataViewItem& item, const ibValue& value) {
			const unsigned int line = m_rowsModel->GetRow(item);
			ibDataNode node;
			if (line < m_params.m_rows.size() && value.Serialize(node))
				m_params.m_rows[line].m_value = node;
		});
	valueCell->SetTypeSource([this](const ibDataViewItem& item) -> ibTypeDescription {
			const unsigned int line = m_rowsModel->GetRow(item);
			const ibOffered* const offered = line < m_params.m_rows.size() ? Offered(m_params.m_rows[line].m_parameter) : nullptr;
			return offered != nullptr ? offered->m_type : ibTypeDescription();
		},
		[this]() { return m_metaData; });
	m_rows->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Value"), valueCell, kGridCol2, FromDIP(240),
		wxAlignment::wxALIGN_LEFT));
	sizer->Add(m_rows, wxSizerFlags(1).Expand().Border(wxALL, FromDIP(4)));
	pane->SetSizer(sizer);

	ibDataViewEditOnActivate(m_rows);
	ibBindToolKeys(m_rows->GetMainWindow(), m_toolbar, {
		{ wxACCEL_NORMAL, WXK_INSERT, kCmdAdd },
		{ wxACCEL_NORMAL, WXK_DELETE, kCmdRemove } });
	pane->SetDropTarget(new ibCallbackDropTarget([this] { AddField(OfferedAt(m_dragged)); }));
	return pane;
}

const ibDialogChoiceParameters::ibOffered* ibDialogChoiceParameters::Offered(const ibAppMetaId& id) const
{
	const auto found = std::find_if(m_offered.begin(), m_offered.end(),
		[&id](const ibOffered& offered) { return offered.m_id == id; });
	return found != m_offered.end() ? &*found : nullptr;
}

const ibDialogChoiceParameters::ibOffered* ibDialogChoiceParameters::OfferedAt(const wxTreeItemId& item) const
{
	if (!item.IsOk())
		return nullptr;
	const auto found = std::find_if(m_availableItems.begin(), m_availableItems.end(),
		[&item](const std::pair<wxTreeItemId, size_t>& node) { return node.first == item; });
	return found != m_availableItems.end() ? &m_offered[found->second] : nullptr;
}

wxString ibDialogChoiceParameters::RowCellText(unsigned int row, unsigned int col) const
{
	if (row >= m_params.m_rows.size())
		return wxString();
	const ibChoiceParameterDescription& line = m_params.m_rows[row];
	if (col == kGridCol1) {
		// ⚠ A field the catalogue does not know is a row written against one that has since gone — said, not hidden, as
		// the companion's window says it.
		const ibOffered* const offered = Offered(line.m_parameter);
		return offered != nullptr ? kFilter + offered->m_label
			: wxString(ibString::Format(_("Filter.<field %lld is gone>"), static_cast<long long>(line.m_parameter)));
	}
	if (col == kGridCol2)
		return ValueText(line);
	return wxString();
}

wxString ibDialogChoiceParameters::ValueText(const ibChoiceParameterDescription& row) const
{
	if (row.m_value == ibDataNode())
		return wxString();

	const ibValue held = ibValue::FromNode(row.m_value);
	const ibOffered* const offered = Offered(row.m_parameter);
	if (offered == nullptr)
		return held.GetString().ToWxString();

	for (size_t idx = 0; idx < offered->m_values.size(); idx++) {
		if (offered->m_values[idx] == held)
			return offered->m_captions[idx];
	}

	// …as the field's type writes it — a number with its scale, a date with its fractions.
	ibFormatString format;
	return ibFormatString::FromTypeDesc(offered->m_type, format) ? format.Apply(held).ToWxString()
		: held.GetString().ToWxString();
}

void ibDialogChoiceParameters::FillRows()
{
	m_rowsModel->SetRowCount(static_cast<unsigned int>(m_params.m_rows.size()));
}

long ibDialogChoiceParameters::SelectedLine() const
{
	const ibDataViewItem item = m_rows->GetSelection();
	return item.IsOk() ? static_cast<long>(m_rowsModel->GetRow(item)) : wxNOT_FOUND;
}

void ibDialogChoiceParameters::SelectLine(long line)
{
	if (line < 0 || static_cast<size_t>(line) >= m_params.m_rows.size())
		return;
	const ibDataViewItem item = m_rowsModel->GetItem(static_cast<unsigned int>(line));
	m_rows->Select(item);
	m_rows->EnsureVisible(item);
}

// The cell opened after the window is laid out — a row added is answered where it stands.
void ibDialogChoiceParameters::EditLine(long line, unsigned int column)
{
	SelectLine(line);
	if (ibDataViewColumn* const edited = m_rows->GetColumn(column)) {
		const ibDataViewItem item = m_rowsModel->GetItem(static_cast<unsigned int>(line));
		m_rows->CallAfter([this, item, edited] { m_rows->EditItem(item, edited); });
	}
}

//*******************************************************************
//*                             Events                              *
//*******************************************************************

// ⭐ A FIELD IS CARRIED OVER ONCE: a row per parameter, as the table holds them (ibChoiceParametersDescription::SetRow) —
// one already there is selected instead. A new row's Value cell opens: the value is what it was added to answer.
void ibDialogChoiceParameters::AddField(const ibOffered* offered)
{
	if (offered == nullptr)
		return;   // a type's node, or nothing picked

	for (size_t idx = 0; idx < m_params.m_rows.size(); idx++) {
		if (m_params.m_rows[idx].m_parameter == offered->m_id) {
			SelectLine(static_cast<long>(idx));
			return;
		}
	}

	ibChoiceParameterDescription row;
	row.m_parameter = offered->m_id;
	m_params.m_rows.push_back(row);
	FillRows();
	EditLine(static_cast<long>(m_params.m_rows.size()) - 1, 1);
}

void ibDialogChoiceParameters::OnRemove()
{
	const long line = SelectedLine();
	if (line < 0 || static_cast<size_t>(line) >= m_params.m_rows.size())
		return;
	m_params.m_rows.erase(m_params.m_rows.begin() + line);
	FillRows();
	SelectLine(line < static_cast<long>(m_params.m_rows.size()) ? line : static_cast<long>(m_params.m_rows.size()) - 1);
}

// ⭐ A ROW WITHOUT A VALUE NARROWS NOTHING, and OK says so rather than dropping it: the table would lose a row the author
// added. The row is selected and its Value cell opened.
bool ibDialogChoiceParameters::Validate()
{
	for (size_t idx = 0; idx < m_params.m_rows.size(); idx++) {
		if (m_params.m_rows[idx].IsOk())
			continue;
		ibMessageBox(ibString::Format(_("Row %d has no value. Give it one in the Value column, or delete the row."),
			static_cast<int>(idx + 1)), _("Choice parameters"), wxOK | wxICON_EXCLAMATION, this);
		EditLine(static_cast<long>(idx), 1);
		return false;
	}
	return true;
}

// THE BUFFER IS WRITTEN BACK ONLY ON OK, and only changed — an OK that changed nothing does not mark the field modified.
bool ibDialogChoiceParameters::ShowChoiceParametersDialog(ibBackendProperty* property, ibChoiceParametersDescription& params)
{
	if (property == nullptr)
		return false;

	ibDialogChoiceParameters dialog(nullptr, property, params);
	if (dialog.ShowModal() != wxID_OK || dialog.GetParameters() == params)
		return false;

	params = dialog.GetParameters();
	return true;
}
