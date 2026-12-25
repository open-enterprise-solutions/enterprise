#ifndef __LAYOUT_H__
#define __LAYOUT_H__

#include "control.h"

// ⭐ THE LAYOUT — ONE SIZER (docs/private/form-layout.md): how it lays out what it holds is its GROUPING — a column, a
// row, a row that wraps, a grid — and how it stands out from what is round it its ACCENT — its title alone, its title over
// a line, a frame with its title on it, its title on a ground of its own. The rest is every layout's whatever the two say:
// the area it keeps (MinimumSize), its gaps, its titles' line, its place in the sizer above, its title and look, whether
// it is enabled and shown.
//
// The protocol names the meaning, not a widget: a node `Layout` with its `Grouping` and `Accent`, and each client lays it
// out and draws it with what it has (ibProtocol::ibForm::ibProperty::ibLayoutGrouping, ibLayoutAccent).

constexpr ibClassId g_controlLayoutCLSID = control_to_clsid("CT_LAYT");

class ibValueLayout : public ibValueControl {
public:

	ibValueLayout();

	virtual int GetComponentType() const override { return COMPONENT_TYPE_SIZER; }

	// What it lays out.
	virtual bool FilterChild(const ibClassId& clsid) const override { return IsPlaceableControl(clsid); }

	// Its own title, when it has one.
	virtual ibString GetControlTitle() const override;

	// Its title and tooltip in the user's language, and whether it is enabled and shown — shown only while the feature
	// options of this base leave it available.
	virtual void OnUpdate(ibDataNode& state, ibVisualHost* host) override;
	virtual bool IsVisible() const override;
	virtual bool IsEnabled() const override { return m_propertyEnabled->GetValueAsBoolean(); }

	// What it holds laid out along its Grouping — a grid's cells along none.
	virtual ibOrientation GetOrient() const override;
	// Auto: across the holder it stands in, and along it where something shown in it takes the room along it too.
	virtual int GetAutoStretch(int along) const override;

	virtual ibPicture GetIcon() const override;

	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

	// A grid's rows and columns are offered for a grid alone.
	virtual void OnPropertyRefresh() override;

	static ibPicture GetIconGroup();

private:

	ibPropertyCategory* m_categoryLayout = ibPropertyObject::CreatePropertyCategory(ibT("Layout"), _("Layout"));
	ibPropertyEnum<ibValueEnumLayoutGrouping>* m_propertyGrouping = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumLayoutGrouping>>(m_categoryLayout, ibT("Grouping"), _("Grouping"),
		_("How the layout lays out its controls. Vertical (the default): one under another. Horizontal: side by side. Horizontal, wrapped: side by side, on to a new row where the next one has no room. Grid: in cells of one size, Cols of them to a row."),
		ibLayoutGrouping_Vertical);
	ibPropertyEnum<ibValueEnumLayoutAccent>* m_propertyAccent = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumLayoutAccent>>(m_categoryLayout, ibT("Accent"), _("Accent"),
		_("How the layout stands out from what is round it. None (the default): its title alone, as plain text; with no title, not at all. Weak: its title over a line. Strong: a frame with its title on it. Fill: its title on a ground of its own."),
		ibLayoutAccent_None);
	ibPropertyTString* m_propertyTitle = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryLayout, ibT("Title"), _("Title"),
		_("The layout's title, drawn above its controls as its accent draws it. Empty: none, and no room is kept for it. Can be written per language."), ibT(""));
	ibPropertyUInteger* m_propertyRows = ibPropertyObject::CreateProperty<ibPropertyUInteger>(m_categoryLayout, ibT("Rows"), _("Rows"),
		_("The number of rows in the grid. 0 (the default): as many as the controls need, given the column count."), 0);
	ibPropertyUInteger* m_propertyCols = ibPropertyObject::CreateProperty<ibPropertyUInteger>(m_categoryLayout, ibT("Cols"), _("Cols"),
		_("The number of columns in the grid; controls fill it row by row, left to right. All cells get the same size. Default 2."), 2);
	ibPropertySize* m_propertyMinSize = ibPropertyObject::CreateProperty<ibPropertySize>(m_categoryLayout, ibT("MinimumSize"), _("Minimum size"), _("The smallest size the sizer keeps for the area it lays out, in pixels; -1 on a side means no limit there. The form cannot shrink the area below it."), ibDefaultSize);
	ibPropertyEnum<ibValueEnumSpacing>* m_propertyHorizontalSpacing = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumSpacing>>(m_categoryLayout, ibT("HorizontalSpacing"), _("Horizontal spacing"),
		_("The gap between the controls the layout puts side by side - in a row, between the columns of a grid - and half of it round each of them. Auto (the default): the form's ordinary gap, as Single. None: they touch. Half, Single, Double: the ordinary gap halved, as it is, doubled."),
		ibSpacing_Auto);
	ibPropertyEnum<ibValueEnumSpacing>* m_propertyVerticalSpacing = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumSpacing>>(m_categoryLayout, ibT("VerticalSpacing"), _("Vertical spacing"),
		_("The gap between the controls the layout puts one under another - in a column, between the rows of a grid - and half of it round each of them. Auto (the default): the form's ordinary gap, as Single. None: they touch. Half, Single, Double: the ordinary gap halved, as it is, doubled."),
		ibSpacing_Auto);
	ibPropertyEnum<ibValueEnumThroughAlign>* m_propertyThroughAlign = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumThroughAlign>>(m_categoryLayout, ibT("ThroughAlign"), _("Through align"),
		_("Whether the titles of the fields inside line up with the titles of the fields around the layout, one under another, so the fields start at one edge. Auto (the default): they do, unless the layout is a column standing in a row - then it lines up its own. Use: they do. Don't use: the layout lines up its own. In a row only the first control's title joins the titles around; the ones after it keep their own width."),
		ibThroughAlign_Auto);
	ibPropertyFont* m_propertyFont = ibPropertyObject::CreateProperty<ibPropertyFont>(m_categoryLayout, ibT("Font"), _("Font"), _("The font of the layout's title. Unset: the form's font."));
	ibPropertyColour* m_propertyFG = ibPropertyObject::CreateProperty<ibPropertyColour>(m_categoryLayout, ibT("ForegroundColour"), _("Foreground"), _("The colour of the layout's title. Default: the theme's."));
	ibPropertyColour* m_propertyBG = ibPropertyObject::CreateProperty<ibPropertyColour>(m_categoryLayout, ibT("BackgroundColour"), _("Background"), _("The colour under the layout. Default: the theme's - a Fill accent's own ground, the form's for the rest."));
	ibPropertyTString* m_propertyTooltip = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryLayout, ibT("Tooltip"), _("Tooltip"), _("Text shown when the mouse pointer rests over the layout. Empty: no tooltip. Can be written per language."), ibT(""));
	ibPropertyBoolean* m_propertyEnabled = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryLayout, ibT("Enabled"), _("Enabled"), _("Whether the controls in the layout take input. Off: the layout and everything in it are greyed out."), true);
	ibPropertyBoolean* m_propertyVisible = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryLayout, ibT("Visible"), _("Visible"), _("Whether the layout is shown. Hidden, it hides everything in it and the layout above closes the gap; its controls keep their data."), true);
};

#endif
