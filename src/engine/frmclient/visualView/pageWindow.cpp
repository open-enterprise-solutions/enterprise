////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : visual page window
////////////////////////////////////////////////////////////////////////////

#include "pageWindow.h"

#include "deskgui/univ/sizer.h"   // ibBoxSizer — a page's row or column, as the form's; ibBestSizeOf — it at its best

wxIMPLEMENT_DYNAMIC_CLASS(ibPanelPage, ibPanel);

ibPanelPage::ibPanelPage() :
	ibPanel(), m_boxSizer(nullptr)
{
}

ibPanelPage::ibPanelPage(wxWindow* parent, wxWindowID winid, const wxPoint& pos, const wxSize& size, long style, const wxString& name) :
	ibPanel(parent, winid, pos, size, style, name), m_boxSizer(nullptr)
{
	m_boxSizer = new ibBoxSizer(wxHORIZONTAL);
	SetSizer(m_boxSizer);
}

ibPanelPage::~ibPanelPage()
{
	SetSizer(nullptr);
}

wxSize ibPanelPage::DoGetBestSize() const
{
	if (m_boxSizer == nullptr)
		return ibPanel::DoGetBestSize();
	return ibBestSizeOf(*m_boxSizer);
}
