#ifndef _FRMCLIENT_VIEW_LAYOUT_H__
#define _FRMCLIENT_VIEW_LAYOUT_H__

#include "frmclient/visualView/ctrl/control.h"

class ibStaticBox;
class ibWrapSizer;
class wxGridSizer;

// Half of the gap a holder keeps between what it holds along one axis, in pixels — kept by each control on each side: a
// layout's `spacing` (HorizontalSpacing, VerticalSpacing — ibProtocol::ibForm::ibProperty::ibSpacing) as it says; Auto,
// and a holder that says none (a page, the form), the form's ordinary gap (Single).
int ibLayoutGap(const ibProtocolNode& node, const char* spacing);
// …and the one round each of what it holds: its gap along it — a grid's and a wrapping row's, the least of its two, the rest
// between its cells and its lines (ibValueLayout::Update).
int ibLayoutGap(const ibProtocolNode& holder);
// Whether a layout draws nothing round what it holds — no accent, no title, no ground of its own. The gap at its edge is
// then its holder's, as round a control, and its own stand between what it holds alone: two such groups side by side are
// as far apart as their row says, none and half included.
bool ibIsLayoutPlain(const ibProtocolNode& node);
// …and whether it is a row that wraps: its lines are its sizer's to break, and the gaps between them (ibWrapSizer).
bool ibIsLayoutWrapped(const ibProtocolNode& node);

// How a holder lays out what it holds, by its node: a layout by its Grouping — a column (wxVERTICAL), a row or a row that
// wraps (wxHORIZONTAL), a grid's cells (0: no direction), one this client does not know a column (ibValueLayout::Create);
// a page and the form by their Orient; anything else lays out nothing (0). What each control takes of the room is not
// worked out here: the server decides it (its State's Stretch, ibValueFrame::GetStretch).
int ibOrientOf(const ibProtocolNode& holder);

// THE LAYOUT OF A VIEW — one control (the server's ibValueLayout): a sizer, the one of its Grouping — a column, a row, a
// row that wraps, a grid — with a box in it, deskgui's one for every way a group is set apart (ibStaticBoxSizer over
// that sizer, ibStaticBox), which stands out as its Accent says: its title, its line, its frame or its ground. What is in
// it is built in the box, enabled and shown with it. Its properties are the server's (ibValueFrame). The grouping and the
// accent are what the layout is built with (visualHostClient.cpp, BuiltWith): a new one builds it anew.
class ibValueLayout : public ibValueControl {
public:

	ibValueLayout(ibVisualHostClient& host, long long controlId) : ibValueControl(host, controlId) {}

	virtual int GetComponentType() const override { return COMPONENT_TYPE_SIZER; }

	// The sizer of the node's grouping with the box of its accent in it — a grouping this build does not know is a column,
	// an accent a frame.
	virtual void Create(wxWindow* parent, const ibProtocolNode& node) override;
	virtual void Update(const ibProtocolNode& node) override;
	// The sizer: it stands in the layout above, and what is in the layout is laid out in it…
	virtual wxSizer* GetSizer() const override;
	// …built in its box.
	virtual wxWindow* GetChildParent() const override;
	// …what it holds, as its grouping lays it out — in the column it stands in, or in one of its own, as its ThroughAlign
	// says
	virtual void CollectLabelGrid(ibLabelGrid& grid, size_t column, int orient) const override;
	// A Fill accent's ground: the content's, as a table's.
	virtual wxColour GetPlatformBackground() const override;

private:

	// The box in its sizer — the sizer's, which destroys it.
	ibStaticBox* m_box = nullptr;
	// The sizer: a column, a row or a row that wraps; a grid — none…
	wxBoxSizer* m_sizer = nullptr;
	// …the grid's, when the grouping is a grid; the row's again, when it wraps — each keeps its gaps itself.
	wxGridSizer* m_cells = nullptr;
	ibWrapSizer* m_lines = nullptr;
	ibProtocol::ibForm::ibProperty::ibThroughAlign m_throughAlign = ibProtocol::ibForm::ibProperty::ibThroughAlign::Auto;
};

#endif
