#ifndef _FRMCLIENT_VIEW_LABEL_GRID_H__
#define _FRMCLIENT_VIEW_LABEL_GRID_H__

#include <functional>
#include <vector>

#include <wx/gdicmn.h>   // wxSize — a title's own extent

class wxWindow;
class ibValueFrame;

// THE LABEL COLUMNS — the fields' titles of the form lined up, through every group, frame and page (Max, 2026-11-30: "it
// cannot work in depth ... the alignment by groups"). A column of the grid is the titles that end at one x, so the fields
// after them start at one x.
// ⭐ ONE UNDER ANOTHER, NOT SIDE BY SIDE (Max, 2026-12-03: "as in the other platform"): a column — a vertical sizer, a
// notebook's page — puts what it holds in the column it stands in, through the layouts in it; a row puts its first in
// it, and each that follows lines up its own: its title right after what stands before it, its field its own width; a
// grid's cells of one column of it line up together. A layout says otherwise by its ThroughAlign (ibValueLayout::
// CollectLabelGrid): Use, it joins the column it stands in; DontUse, it lines up its own; Auto, it joins — unless it is a
// column standing in a row: columns side by side line up each their own.
// Before: a row laid what it held out in the grid's columns one after another, the fields followed in their row took the
// widest frame of their column (SetFrameWidth) — a field second in a row stood where the one above it ended, stretched to
// its width, and a header's right column started after the left one's widest field.
// Each control puts its titles in it (ibValueFrame::CollectLabelGrid): a field its caption, a layout what it holds as its
// view lays it out — the host the form, laid out as the form says (ibVisualHostClient::AlignLabels).
class ibLabelGrid {
public:

	// A title the grid lines up — a field's view's, beside its widget (ibFieldViewProvider).
	class ibTitle {
	public:

		virtual ~ibTitle() = default;

		virtual wxWindow* GetWindow() const = 0;
		// The title's own width, and the column as drawn.
		virtual wxSize GetTitleExtent() const = 0;
		virtual int GetTitleWidth() const = 0;
		virtual void SetTitleWidth(int width) = 0;   // wxDefaultCoord — the title's own
	};

	// A title in the column.
	void Add(ibTitle& title, size_t column);
	// What a holder holds, from the column it stands in: one under another (wxVERTICAL) in that column, in a row
	// (wxHORIZONTAL) the first shown there and the rest each in one of its own.
	void Add(const ibValueFrame& holder, int orient, size_t column);
	// A column of its own, apart from the others: its number.
	size_t AddColumn();

	// The titles of each column ending at one x in `root`, the form laid out (`layOut`) before they are measured and after.
	void Align(wxWindow* root, const std::function<void()>& layOut);
	// Each title given the width its column needs as the form is laid out in `root` now. False: every one had it already.
	bool Align(const wxWindow* root);

private:

	std::vector<std::vector<ibTitle*>> m_columns;
};

#endif
