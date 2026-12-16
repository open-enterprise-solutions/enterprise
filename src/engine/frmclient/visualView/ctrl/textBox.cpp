////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : a text box of a view
////////////////////////////////////////////////////////////////////////////

#include "widgets.h"

#include "frmclient/docView/templates/docViewText.h"   // ibTextBoxDocument, ibTextBoxView — what the box holds
#include "frmclient/win/editor/textEditor/textEditor.h"

ibValueTextBox::ibValueTextBox(ibVisualHostClient& host, long long controlId) : ibValueFrame(host, controlId),
m_textDocument(new ibTextBoxDocument()),
m_textView(new ibTextBoxView())   // empty until Create
{
	m_textView->SetDocument(m_textDocument);
	m_textDocument->SetSaveHandler([this]() { SendText(); });
}

ibValueTextBox::~ibValueTextBox()
{
	// The view is closed, left empty — the editor went with the box's window — and goes first: it is the document's.
	m_textView->Close(false);

	wxDELETE(m_textView);
	wxDELETE(m_textDocument);
}

ibFrontendView* ibValueTextBox::GetControlView() const
{
	// An empty view (closed, not created) has nothing to hand on.
	return m_textView->GetText() != nullptr ? m_textView : nullptr;
}

void ibValueTextBox::Create(wxWindow* parent, const ibProtocolNode& /*node*/)
{
	// The box's view is created the way a document's view is — its frame is the box's parent, and its OnCreate makes
	// the desktop's text editor there, with the window's settings; the text is the server's.
	m_textView->SetFrame(parent);
	if (!m_textView->OnCreate(m_textDocument, 0))
		return;

	m_textView->GetText()->Bind(wxEVT_KILL_FOCUS, &ibValueTextBox::OnKillFocus, this);
}

void ibValueTextBox::Update(const ibProtocolNode& node)
{
	ibTextEditor* const textEditor = m_textView->GetText();
	if (textEditor == nullptr)
		return;

	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);

	// The text — not over what is being typed: that is the person's until committed.
	if (state.Has(ibProtocol::ibForm::ibState::Text) && textEditor->GetText() == m_text) {
		m_text = state.GetString(ibProtocol::ibForm::ibState::Text);
		if (textEditor->GetText() != m_text) {
			textEditor->SetText(m_text);
			textEditor->EmptyUndoBuffer();
		}
	}
	textEditor->SetReadOnly(state.GetBool(ibProtocol::ibForm::ibState::ReadOnly));

	UpdateWindow(textEditor, node);
}

wxWindow* ibValueTextBox::GetWindow() const
{
	return m_textView->GetText();
}

//*******************************************************************
//*                             Events                              *
//*******************************************************************

void ibValueTextBox::SendText()
{
	// A box torn down loses its focus too — what was typed there goes with it.
	ibTextEditor* const textEditor = m_textView->GetText();
	if (textEditor == nullptr || textEditor->IsBeingDeleted() || textEditor->GetText() == m_text)
		return;

	m_text = textEditor->GetText();

	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Text, m_text);
	Send(ibProtocol::ibEvent::ibKind::Change, args);
}

void ibValueTextBox::OnKillFocus(wxFocusEvent& event)
{
	SendText();
	event.Skip();
}

CONTROL_REGISTER(ibValueTextBox, ibProtocol::ibForm::ibType::TextArea)
