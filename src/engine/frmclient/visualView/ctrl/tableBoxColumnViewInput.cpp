////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : a table column's Input — its cells typed into
////////////////////////////////////////////////////////////////////////////

#include "tableBox.h"
#include "typeControl.h"   // ibTextCompleter

#include "deskgui/univ/ctrl/checkBox.h"   // ibCheckBox — a boolean cell's editor
#include "deskgui/univ/ctrl/textCtrl.h"   // ibTextCtrl — any other's

ibViewCellRendererInput::ibViewCellRendererInput(const ibValueModelTableBoxColumn& column)
	: ibViewCellRenderer(column, wxDATAVIEW_CELL_EDITABLE) {}

ibViewCellRendererInput::~ibViewCellRendererInput() = default;

wxWindow* ibViewCellRendererInput::CreateEditorCtrl(wxWindow* parent, wxRect labelRect, const ibVariant& value)
{
	// The editor of the edit before, if it was cancelled, is gone: neither pointer may answer for the new one.
	m_textEditor = nullptr;
	m_checkEditor = nullptr;
	m_completer.reset();

	if (value.GetType() == ibValueTypes::TYPE_BOOLEAN) {
		ibCheckBox* const checkEditor = new ibCheckBox(parent, wxID_ANY, wxEmptyString, labelRect.GetPosition(),
			labelRect.GetSize());
		checkEditor->SetBackgroundColour(GetView()->GetBackgroundColour());
		checkEditor->SetValue(value.GetBoolean());
		m_checkEditor = checkEditor;
		m_checked = value.GetBoolean();
		return checkEditor;
	}

	// Under a mask the editor starts from the text the mask is typed over — the server's EditText where the cell shows
	// another (a long date, digit groups) — laid into it: an empty date opens as its skeleton.
	const ibInputMask& mask = m_column.GetMask();
	wxString text = value.GetType() == ibValueTypes::TYPE_EMPTY ? wxString() : value.GetString().ToWxString();
	if (!mask.IsEmpty())
		text = mask.Apply(ibString(ibViewTableModel::GetCellEditText(m_item, GetOwner()->GetModelColumn()))).ToWxString();

	ibTextCtrl* const textEditor = new ibTextCtrl;
	textEditor->Show(false);   // hidden while it is made: no flicker
	if (!textEditor->Create(parent, wxID_ANY, text, labelRect.GetPosition(), labelRect.GetSize()))
		return nullptr;

	textEditor->ShowSelectButton(m_column.GetSelectButton());
	textEditor->ShowOpenButton(m_column.GetOpenButton());
	textEditor->ShowClearButton(m_column.GetClearButton());

	wxWindow* const view = GetView();
	textEditor->SetBackgroundColour(view->GetBackgroundColour());
	textEditor->SetForegroundColour(view->GetForegroundColour());
	textEditor->SetFont(view->GetFont());

	textEditor->SetPassword(m_column.GetPasswordMode());
	textEditor->SetMultiLine(m_column.GetMultilineMode());
	textEditor->SetMask(mask);
	textEditor->SetEditable(m_column.GetTextEditMode());
	// …its value still picked and cleared where its text is not typed: an editor is opened only on a cell that may be
	// written (IsCellEditable), and Select and Clear stay (Max, 2026-11-24).
	textEditor->EnableSelectButton(true);
	textEditor->EnableClearButton(true);

	textEditor->Show(true);
	// …a masked one all selected, as a masked field is entered: the first key starts the value anew.
	if (mask.IsEmpty())
		textEditor->SetInsertionPointEnd();
	else
		textEditor->SelectAll();
	m_textEditor = textEditor;
	ibValueModelTableBox* const table = m_column.GetOwner();
	if (table != nullptr && m_column.IsSubscribed(ibProtocol::ibEvent::ibKind::AutoComplete)) {
		m_completer = std::make_unique<ibTextCompleter>(textEditor,
			[table](const wxString& typed) {
				ibProtocolNode args;
				args.SetValue(ibProtocol::ibEvent::Text, typed);
				table->SendCell(ibProtocol::ibEvent::ibKind::AutoComplete, args);
			},
			[this, table](int place) {
				if (m_textEditor == nullptr)
					return;   // closed since
				ibProtocolNode args;
				args.SetValue(ibProtocol::ibEvent::Text, m_textEditor->GetValue()).SetValue(ibProtocol::ibEvent::Member, place);
				table->SendCell(ibProtocol::ibEvent::ibKind::Change, args);
				CancelEditing();   // committed: the editor closes with nothing more to say
			});
	}
	return textEditor;
}

bool ibViewCellRendererInput::GetValueFromEditorCtrl(wxWindow* editor, ibVariant& value)
{
	if (editor == nullptr)
		return false;
	bool changed = false;
	if (editor == m_checkEditor) {
		value = m_checkEditor->GetValue();
		changed = m_checkEditor->GetValue() != m_checked;
	}
	else if (editor == m_textEditor) {
		value = m_textEditor->GetValue();
		changed = m_textEditor->IsModified();   // typed into — a text the server wrote there is its own already
	}
	m_textEditor = nullptr;
	m_checkEditor = nullptr;
	return changed;
}

void ibViewCellRendererInput::Update(const ibProtocolNode& state)
{
	if (m_completer != nullptr)
		m_completer->Update(state);
}
