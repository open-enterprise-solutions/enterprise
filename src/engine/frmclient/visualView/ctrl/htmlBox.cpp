////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : an HTML box of a view
////////////////////////////////////////////////////////////////////////////

#include "widgets.h"

void ibValueHTMLBox::Create(wxWindow* parent, const ibProtocolNode& /*node*/)
{
	m_htmlBox = new wxHtmlWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxHW_DEFAULT_STYLE | wxBORDER_SIMPLE);
	m_ground = *wxWHITE;
}

void ibValueHTMLBox::Update(const ibProtocolNode& node)
{
	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);

	// Set again, it scrolls back to the top — only another page is.
	const wxString page = state.GetString(ibProtocol::ibForm::ibState::Page);
	if (page != m_page) {
		m_page = page;
		m_htmlBox->SetPage(m_page);
		// The window reads a page over the system's colour: that one left, the page said none.
		const wxColour ground = m_htmlBox->GetHTMLBackgroundColour();
		m_ground = ground != wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW) ? ground : *wxWHITE;
	}

	UpdateWindow(m_htmlBox, node, wxNullColour, m_ground);
}

wxWindow* ibValueHTMLBox::GetWindow() const
{
	return m_htmlBox;
}

CONTROL_REGISTER(ibValueHTMLBox, ibProtocol::ibForm::ibType::Html)
