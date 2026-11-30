#ifndef _FRMCLIENT_VIEW_LABEL_GRID_H__
#define _FRMCLIENT_VIEW_LABEL_GRID_H__

#include <functional>
#include <vector>

#include <wx/gdicmn.h>   // wxSize — a title's own extent

class wxWindow;
class ibValueFrame;

// THE LABEL COLUMNS — ONE GRID OVER THE WHOLE FORM, through every group, frame and page (Max, 2026-11-30: "it cannot
// work in depth ... the alignment by groups"). A row lays what it holds out in the grid's columns one after another; a
// column — a vertical sizer, a group's frame, a notebook's page — puts what it holds in the column it stands in and
// takes as many as its longest row; a grid puts its cells in its columns. So the left column of a document's header
// stands under the form's fields, the fields second in its rows under the form's second, and its right column after
// both.
// A column is aligned laid out, left to right: the titles of a column end at one x — where the furthest of them ends,
// whatever frames they stand in — so the fields after them start at one x; and the fields of it with something after
// them in their row take its widest frame, so the next column starts at one x too. Laid out again before each: where a
// column stands is where the one before it ends.
// Before: a column was a run of a vertical sizer, a row broke it, and a column standing in a row was given the outer
// column's width — a header's titles cut to the width of the shortest row's, the fields second in their rows at any x.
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
		// The frame after it: the widest of its column, so the column after it starts at one x.
		virtual void SetFrameWidth(int width) = 0;   // wxDefaultCoord — its own
	};

	// A title in the column; one column taken.
	size_t Add(ibTitle& title, size_t column);
	// What a holder holds, from the column it stands in: one after another in a row (wxHORIZONTAL), else in that column;
	// how many columns it takes.
	size_t Add(const ibValueFrame& holder, int orient, size_t column);

	// The titles of each column ending at one x in `root`, the form laid out again before each (`layOut`).
	void Align(wxWindow* root, const std::function<void()>& layOut);

private:

	struct ibCell {
		ibTitle* title;
		bool     followed;   // a field after it in its row starts where its frame ends
	};

	std::vector<std::vector<ibCell>> m_columns;
};

#endif
