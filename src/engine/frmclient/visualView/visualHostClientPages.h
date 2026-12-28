#ifndef _FRMCLIENT_VISUAL_HOST_CLIENT_PAGES_H__
#define _FRMCLIENT_VISUAL_HOST_CLIENT_PAGES_H__

#include <functional>
#include <vector>

#include "deskgui/univ/window.h"

// THE PAGES OF A FORM — the strip over the form of an object: the form itself and what stands beside it, its files, a report on
// it, each a form of its own shown in the same tab (ibFormVisualEditView). Words alone, the one on show underlined: a form's own
// notebook under it is drawn as tabs. Its ground is the selected tab's, which it continues, a line between it and the form's
// command bar. Which there are the server says (the tab's Pages); one picked is told to whoever made it.
class ibVisualHostPagesBar : public ibWindow {
public:

	// A page: which it is (none - the form itself), its title, and whether it may be opened now.
	struct ibPage {
		long long m_page = 0;
		wxString  m_title;
		bool      m_enabled = true;
		bool operator==(const ibPage&) const = default;
	};

	ibVisualHostPagesBar(wxWindow* parent, std::function<void(long long page)> picked);

	// The strip as it stands now, `selected` on show; with none it takes no room.
	void SetPages(const std::vector<ibPage>& pages, long long selected);

	virtual bool AcceptsFocus() const override { return false; }

protected:

	// The height its titles take, one line after another where the width is short of them.
	virtual wxSize DoGetBestClientSize() const override;

	void OnPaint(wxPaintEvent& event);
	void OnSize(wxSizeEvent& event);
	void OnMotion(wxMouseEvent& event);
	void OnLeaveWindow(wxMouseEvent& event);
	void OnLeftDown(wxMouseEvent& event);

private:

	// Each title's place, in a strip this wide.
	std::vector<wxRect> CalcPageRects(int width) const;
	// The page under the mouse - ibNOT_FOUND: none that may be picked.
	int FindPage(const wxPoint& point) const;
	void SetHovered(int idx);

	std::function<void(long long page)> m_picked;
	std::vector<ibPage>                 m_pageArray;
	long long                           m_selected = 0;
	int                                 m_hovered = wxNOT_FOUND;

	wxDECLARE_EVENT_TABLE();
	wxDECLARE_NO_COPY_CLASS(ibVisualHostPagesBar);
};

#endif
