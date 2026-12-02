#include "advpropString.h"

#include "frmclient/backend/propertyManager/propertyObject.h"                     // ibPropertyObject
#include "frmclient/backend/propertyManager/property/variant/variantSerializable.h"   // the value — the string's node
#include "frmclient/propertyManager/property/private/prop.h"                 // ibPGPropertyFlags_*
#include "frmclient/propertyManager/property/private/propertyRegistry.h"
#include "frmclient/mainFrame/settings/keybinder.h"   // ibKeyBinder — a key pressed, written as the options' page writes it
#include "deskgui/univ/propgrid/editors.h"   // ibPGTextCtrlEditor — the key cell's editor
#include "deskgui/univ/ctrl/textCtrl.h"
#include "deskgui/univ/dialog.h"
#include "deskgui/univ/messageDialog.h"

namespace {

// The text a value holds, as the server stores it (a String node) — a translated string's every language, raw…
wxString ReadText(const ibVariant& value)
{
	return ibVariantSerializable::GetNodeValue(value).AsString();
}

// …and the value of another: the same property's, read as the words given.
ibVariant WriteText(const wxString& text, const wxString& words)
{
	return ibVariant(new ibVariantSerializable(ibDataValue::String(text), words));
}

// -----------------------------------------------------------------------
// ibPGShortcutEditor
// -----------------------------------------------------------------------

// ⭐ A KEY TAKEN BY A PRESS (Max, 2026-11-30): the text is read-only, and the key pressed in it — any, Delete and Backspace
// among them, with its modifiers — is what it holds, written as a menu writes it, as the options' page of keys writes it
// (ibKeyBinder). On every port the press comes to the field first (wxEVT_CHAR_HOOK), before a menu's or a window's
// accelerator would take it — F5 in the studio is written, not run. Tab alone still walks the grid. The field's "×"
// clears it (ibTextCtrl::ShowClearButton): the one way to have none.
class ibPGShortcutEditor : public ibPGTextCtrlEditor {
public:

	virtual wxString GetName() const override { return wxT("ShortcutCtrl"); }

	virtual ibPGWindowList CreateControls(ibPropertyGrid* propGrid, ibPGProperty* property, const wxPoint& pos,
		const wxSize& size) const override
	{
		// The field the grid makes, its text as the text editor's (ibPGTextCtrlEditor::CreateControls) - read-only for a
		// read-only property, its "×" locked with it (ibTextCtrl::SetEditable).
		const bool readOnly = property->HasFlag(ibPGFlags::ReadOnly);
		const ibPGPropValFormatFlags format = !readOnly && !property->IsValueUnspecified()
			? ibPGPropValFormatFlags::EditableValue : ibPGPropValFormatFlags::Null;
		ibTextCtrl* const text = propGrid->GenerateEditorTextCtrl(pos, size, property->GetValueAsString(format), nullptr);
		text->ShowClearButton();
		if (readOnly)
			return text;

		// …and a key cell's text is not typed: its "×" given back
		text->SetEditable(false);
		text->EnableClearButton(true);
		text->Bind(wxEVT_CHAR_HOOK, [propGrid, text](wxKeyEvent& event) {
			if (event.GetKeyCode() == WXK_TAB && !event.HasAnyModifiers()) {
				event.Skip();
				return;
			}
			// A modifier on its own is half a key: wait for the rest.
			const ibKeyBinder::Key key = ibKeyBinder::GetEventAsKeyBinding(event);
			if (key.code == 0)
				return;
			text->ChangeValue(ibKeyBinder::GetKeyBindingAsText(key));
			propGrid->EditorsValueWasModified();
			propGrid->CommitChangesFromEditor();
		});
		return text;
	}

	virtual bool OnEvent(ibPropertyGrid* propGrid, ibPGProperty* property, wxWindow* primaryCtrl,
		wxEvent& event) const override
	{
		// "×" — none, given as a dialog gives a value (ValueChangeInEvent); read against the value held, or a string cell
		// takes an empty text for no change.
		if (event.GetEventType() == wxEVT_CONTROL_BUTTON_CLEAR) {
			ibVariant value = property->GetValue();
			if (property->StringToValue(value, wxString(), ibPGPropValFormatFlags::EditableValue))
				propGrid->ValueChangeInEvent(value);
			return false;
		}
		return ibPGTextCtrlEditor::OnEvent(propGrid, property, primaryCtrl, event);
	}
};

// -----------------------------------------------------------------------
// ibPGShortcutProperty
// -----------------------------------------------------------------------

// The string cell over a key (ibPropertyShortcut), taken by a press.
class ibPGShortcutProperty : public ibPGStringProperty {
public:

	ibPGShortcutProperty(const wxString& label, const wxString& name, const ibVariant& value)
		: ibPGStringProperty(label, name, value)
	{
	}

protected:

	// The editor, registered the first time a key cell is asked for it.
	virtual const ibPGEditor* DoGetEditorClass() const override
	{
		static const ibPGEditor* const editor = ibPropertyGrid::RegisterEditorClass(new ibPGShortcutEditor());
		return editor;
	}
};

} // namespace

// register frontend property
class ibPropertyStringLoader
{
public:
	ibPropertyStringLoader()
	{
		ibPropertyRegistry::Register(wxT("ibPropertyString"), [](ibBackendProperty* property) -> ibPGProperty* {
			return new ibPGStringProperty(property->GetLabel(), property->GetName(), property->GetValue());
		});
		ibPropertyRegistry::Register(wxT("ibPropertyUEString"), [](ibBackendProperty* property) -> ibPGProperty* {
			return new ibUEStringProperty(property->GetLabel(), property->GetName(), property->GetValue());
		});
		ibPropertyRegistry::Register(wxT("ibPropertyUString"), [](ibBackendProperty* property) -> ibPGProperty* {
			return new ibUStringProperty(property->GetLabel(), property->GetName(), property->GetValue());
		});
		ibPropertyRegistry::Register(wxT("ibPropertyFormat"), [](ibBackendProperty* property) -> ibPGProperty* {
			return new ibFormatStringProperty(property->GetPropertyObject(), property->GetLabel(), property->GetName(),
				property->GetValue());
		});
		ibPropertyRegistry::Register(wxT("ibPropertyTString"), [](ibBackendProperty* property) -> ibPGProperty* {
			return new ibTStringProperty(property->GetPropertyObject(), property->GetLabel(), property->GetName(),
				property->GetValue());
		});
		ibPropertyRegistry::Register(wxT("ibPropertyMString"), [](ibBackendProperty* property) -> ibPGProperty* {
			return new ibMStringProperty(property->GetLabel(), property->GetName(), property->GetValue());
		});
		ibPropertyRegistry::Register(wxT("ibPropertyShortcut"), [](ibBackendProperty* property) -> ibPGProperty* {
			return new ibPGShortcutProperty(property->GetLabel(), property->GetName(), property->GetValue());
		});
	}
}g_stringLoader;

// -----------------------------------------------------------------------
// ibPGStringProperty
// -----------------------------------------------------------------------

ibPG_IMPLEMENT_PROPERTY_CLASS(ibPGStringProperty, ibStringProperty, TextCtrl)

ibPGStringProperty::ibPGStringProperty(const wxString& label, const wxString& name, const ibVariant& value)
	: ibStringProperty(label, name)
{
	SetValue(value);
}

wxString ibPGStringProperty::ValueToString(ibVariant& value, ibPGPropValFormatFlags flags) const
{
	ibVariant held(ReadText(value));
	return ibStringProperty::ValueToString(held, flags);
}

bool ibPGStringProperty::StringToValue(ibVariant& variant, const wxString& text, ibPGPropValFormatFlags flags) const
{
	ibVariant held(ReadText(variant));
	if (!ibStringProperty::StringToValue(held, text, flags))
		return false;
	variant = WriteText(held.GetString(), held.GetString());
	return true;
}

// -----------------------------------------------------------------------
// ibUStringProperty
// -----------------------------------------------------------------------

ibPG_IMPLEMENT_PROPERTY_CLASS(ibUStringProperty, ibPGStringProperty, TextCtrl)

bool ibUStringProperty::StringToValue(ibVariant& variant,
	const wxString& text,
	ibPGPropValFormatFlags flags) const
{
	if (stringUtils::FindFirstNotOfName(text) != ibNOT_FOUND) {
		ibMessageBox(_("You can enter only numbers, letters and the symbol \"_\""), _("Error entering value"));
		return false;
	}

	if (!ibPGStringProperty::StringToValue(variant, text, flags))
		return false;

	if (m_strFlags == allow_empty)
		return true;

	return text.length() > 0;
}

// -----------------------------------------------------------------------
// ibUEStringProperty
// -----------------------------------------------------------------------

ibPG_IMPLEMENT_PROPERTY_CLASS(ibUEStringProperty, ibUStringProperty, TextCtrl)

// -----------------------------------------------------------------------
// ibTStringProperty
// -----------------------------------------------------------------------

ibPG_IMPLEMENT_PROPERTY_CLASS(ibTStringProperty, ibLongStringProperty, TextCtrlAndButton)

ibTStringProperty::ibTStringProperty(const ibPropertyObject* property, const wxString& label,
	const wxString& name, const ibVariant& value)
	: ibLongStringProperty(label, name), m_ownerProperty(property)
{
	SetValue(value);
}

namespace {

// The languages a value holds — its text, raw…
ibTranslateString ReadTranslate(const ibVariant& value)
{
	return ibTranslateString(ibString(ReadText(value)));
}

// …and the value of others: the same property's, read as the language in force.
ibVariant WriteTranslate(const ibVariant& value, const ibTranslateString& translate)
{
	return WriteText(translate.GetRawText(), translate.GetString());
}

} // namespace

wxString ibTStringProperty::ValueToString(ibVariant& value, ibPGPropValFormatFlags flags) const
{
	return ReadTranslate(value).GetString();
}

bool ibTStringProperty::StringToValue(ibVariant& variant, const wxString& text, ibPGPropValFormatFlags flags) const
{
	const ibTranslateString held = ReadTranslate(variant);
	if (held.GetString() == text)
		return false;

	// ⚠ A NEW CELL, never an edit in place — the command processor caches these variants and swaps
	// them back, which is what makes undo a snapshot (property-system.md §3.2). Typed in the grid
	// means the language in force, so only that one cell differs from the cached value.
	ibTranslateString edited = held;
	edited.SetTranslate(text);

	variant = WriteTranslate(variant, edited);
	return true;
}

#include "frmclient/win/dlgs/translateConstructor/translateConstructor.h"

bool ibTStringProperty::DisplayEditorDialog(ibPropertyGrid* pg, ibVariant& value)
{
	// THE SAME WINDOW the code editor opens on a string literal — see translateConstructor.h for what
	// OK does to the text, and the three rules the window this one replaced broke quietly. Its languages are those of
	// the application the property's owner holds (a metaobject: the one it was opened from).
	ibDialogTranslateConstructor dlg(pg->GetPanel(), m_dlgTitle.empty() ? GetLabel() : m_dlgTitle,
		ReadTranslate(value), m_ownerProperty != nullptr ? m_ownerProperty->GetMetaData() : nullptr,
		HasFlag(ibPGFlags::ReadOnly), m_maxLen,
		GetBoxEditor());
	if (!ibPropertyGrid::IsSmallScreen())
		dlg.Move(pg->GetGoodEditorDialogPosition(this, dlg.GetSize()));

	if (dlg.ShowModal() != wxID_OK)
		return false;

	// ⚠ A NEW CELL, never an edit in place — see StringToValue.
	value = WriteTranslate(value, dlg.GetTranslate());
	return true;
}

// -----------------------------------------------------------------------
// ibFormatStringProperty
// -----------------------------------------------------------------------

ibPG_IMPLEMENT_PROPERTY_CLASS(ibFormatStringProperty, ibTStringProperty, TextCtrlAndButton)

#include "frmclient/win/dlgs/formatConstructor/formatConstructor.h"

ibDialogTranslateConstructor::ibBoxEditor ibFormatStringProperty::GetBoxEditor() const
{
	return ibFormatBoxEditor(HasFlag(ibPGFlags::ReadOnly));
}

// -----------------------------------------------------------------------
// ibMStringProperty
// -----------------------------------------------------------------------

ibPG_IMPLEMENT_PROPERTY_CLASS(ibMStringProperty, ibLongStringProperty, TextCtrlAndButton)

ibMStringProperty::ibMStringProperty(const wxString& label, const wxString& name, const ibVariant& value)
	: ibLongStringProperty(label, name)
{
	SetValue(value);
}

wxString ibMStringProperty::ValueToString(ibVariant& value, ibPGPropValFormatFlags flags) const
{
	ibVariant held(ReadText(value));
	return ibLongStringProperty::ValueToString(held, flags);
}

bool ibMStringProperty::StringToValue(ibVariant& variant, const wxString& text, ibPGPropValFormatFlags flags) const
{
	ibVariant held(ReadText(variant));
	if (!ibLongStringProperty::StringToValue(held, text, flags))
		return false;
	variant = WriteText(held.GetString(), held.GetString());
	return true;
}

bool ibMStringProperty::DisplayEditorDialog(ibPropertyGrid* pg, ibVariant& value)
{
	// launch editor dialog
	ibDialog* dlg = new ibDialog(pg->GetPanel(), wxID_ANY,
		m_dlgTitle.empty() ? GetLabel() : m_dlgTitle,
		wxDefaultPosition, wxDefaultSize, m_dlgStyle);

	dlg->SetFont(pg->GetFont()); // To allow entering chars of the same set as the propGrid

	// Multi-line text editor dialog.
	const int spacing = ibPropertyGrid::IsSmallScreen() ? 4 : 8;
	wxBoxSizer* topsizer = new wxBoxSizer(wxVERTICAL);
	wxBoxSizer* rowsizer = new wxBoxSizer(wxHORIZONTAL);
	long edStyle = wxTE_MULTILINE;
	if (HasFlag(ibPGFlags::ReadOnly))
		edStyle |= wxTE_READONLY;
	ibTextCtrl* ed = new ibTextCtrl(dlg, wxID_ANY, ReadText(value),
		wxDefaultPosition, wxDefaultSize, edStyle);
	if (m_maxLen > 0)
		ed->SetMaxLength(m_maxLen);

	rowsizer->Add(ed, wxSizerFlags(1).Expand().Border(wxALL, spacing));
	topsizer->Add(rowsizer, wxSizerFlags(1).Expand());

	long btnSizerFlags = wxCANCEL;
	if (!HasFlag(ibPGFlags::ReadOnly))
		btnSizerFlags |= wxOK;
	ibStdDialogButtonSizer* buttonSizer = dlg->CreateStdDialogButtonSizer(btnSizerFlags);
	topsizer->Add(buttonSizer, wxSizerFlags(0).Right().Border(wxBOTTOM | wxRIGHT, spacing));

	dlg->SetSizer(topsizer);
	topsizer->SetSizeHints(dlg);

	if (!ibPropertyGrid::IsSmallScreen())
	{
		dlg->SetSize(dlg->FromDIP(wxSize(400, 300)));
		dlg->Move(pg->GetGoodEditorDialogPosition(this, dlg->GetSize()));
	}

	int res = dlg->ShowModal();

	if (res == wxID_OK)
	{
		value = WriteText(ed->GetValue(), ed->GetValue());
		dlg->Destroy();
		return true;
	}

	dlg->Destroy();
	return false;
}
