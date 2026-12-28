////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : a field of a view - a file shown as the picture it is (Picture)
////////////////////////////////////////////////////////////////////////////

#include "field.h"
#include "pictureArea.h"

#include "deskgui/univ/ctrl/textCtrl.h"

void ibFieldViewPicture::Create(wxWindow* parent, const ibProtocolNode& WXUNUSED(node))
{
	m_box = new ibControl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);
	m_area = new ibPictureArea(m_box);
	m_area->EnableFrame();
	m_area->SetMinSize(m_box->FromDIP(wxSize(160, 120)));   // a photo of thousands of pixels asks for no more
	m_textCtrl = new ibTextCtrl(m_box, wxID_ANY, wxEmptyString);
	m_textCtrl->SetEditable(false);
	m_textCtrl->Bind(wxEVT_CONTROL_BUTTON_SELECT, [this](wxCommandEvent&) { Send(ibProtocol::ibEvent::ibKind::Select); });
	m_textCtrl->Bind(wxEVT_CONTROL_BUTTON_OPEN, [this](wxCommandEvent&) { Send(ibProtocol::ibEvent::ibKind::Open); });
	m_textCtrl->Bind(wxEVT_CONTROL_BUTTON_CLEAR, [this](wxCommandEvent&) { Send(ibProtocol::ibEvent::ibKind::Clear); });
	m_area->Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) { Send(ibProtocol::ibEvent::ibKind::Open); });

	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(m_area, 1, wxEXPAND | wxBOTTOM, m_box->FromDIP(4));
	sizer->Add(m_textCtrl, 0, wxEXPAND);
	m_box->SetSizer(sizer);
}

void ibFieldViewPicture::Update(const ibProtocolNode& node)
{
	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);
	m_area->SetPicture(ibPicture(state.GetBinary(ibProtocol::ibForm::ibState::Picture)));
	m_textCtrl->ChangeValue(state.GetString(ibProtocol::ibForm::ibState::Text));

	// Read-only, another is not chosen and this one not taken out; it is still saved. None there - nothing to save or take out.
	const bool writable = !state.GetBool(ibProtocol::ibForm::ibState::ReadOnly), held = state.Has(ibProtocol::ibForm::ibState::Text);
	m_textCtrl->ShowSelectButton(writable);
	m_textCtrl->ShowOpenButton(held);
	m_textCtrl->ShowClearButton(writable && held);
	// The name is not typed, the file still picked and taken out: a text that is not editable locks both.
	m_textCtrl->EnableSelectButton(writable);
	m_textCtrl->EnableClearButton(writable);
}

ibControl* ibFieldViewPicture::GetControl() const
{
	return m_box;
}
