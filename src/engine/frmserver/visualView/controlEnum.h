#ifndef __CONTROL_ENUM_H__
#define __CONTROL_ENUM_H__

enum ibTitleLocation {
	eLeft = 1,
	eRight,
	eNoTitle    // None: no caption shown (Max, 2026-11-23); not eNone — backend_core.h's enumerator
};

// Where a button's picture stands: Auto where the button puts it (on the left), on the left or the right of its caption,
// or a tile - the picture large over the caption and the Note under them. The numbers are the ones a saved form holds
// and the client reads (ibProtocol::ibForm::ibProperty::ibPictureLocation).
enum ibPictureLocation {
	ibPictureLocation_Auto,
	ibPictureLocation_Left,
	ibPictureLocation_Right,
	ibPictureLocation_Tile
};

// Where a command bar has the commands it fills itself with: on the left, before the ones put on it by hand, or on the right of
// them - a form's own Save first, its Close and Help after it.
enum ibAutoFillLocation {
	ibAutoFillLocation_Left,
	ibAutoFillLocation_Right
};

// How a button is drawn: a button, or a hyperlink - the same button with no face and no frame, its caption underlined.
// The numbers are the ones a saved form holds and the client reads (ibProtocol::ibForm::ibProperty::ibButtonView).
enum ibButtonView {
	ibButtonView_Button,
	ibButtonView_Hyperlink
};

// What a field is for: typed into, on or off, shown, one of its items picked, how far a number has come, a number moved
// between two ends, a file shown as the picture it is. The numbers are the ones a saved form holds and the client reads (ibProtocol::ibForm::ibProperty::
// ibFieldView).
enum ibFieldView {
	ibFieldView_Input,
	ibFieldView_Flag,
	ibFieldView_Label,
	ibFieldView_Switch,
	ibFieldView_Gauge,
	ibFieldView_Slider,
	ibFieldView_Picture
};

// What a table's column's cells are for: typed into, on or off, shown — a field's first three, by the same numbers
// (ibProtocol::ibForm::ibProperty::ibColumnView).
enum ibColumnView {
	ibColumnView_Input,
	ibColumnView_Flag,
	ibColumnView_Label
};

// How a layout lays out what is in it: in a column, in a row, in a row that wraps, in cells of one size. The numbers are
// the ones a saved form holds and the client reads (ibProtocol::ibForm::ibProperty::ibLayoutGrouping).
enum ibLayoutGrouping {
	ibLayoutGrouping_Vertical,
	ibLayoutGrouping_Horizontal,
	ibLayoutGrouping_HorizontalWrap,
	ibLayoutGrouping_Grid
};

// How a layout stands out from what is round it: its title alone, its title over a line, a frame with its title on it,
// its title on a background of its own. The numbers are the ones a saved form holds and the client reads
// (ibProtocol::ibForm::ibProperty::ibLayoutAccent).
enum ibLayoutAccent {
	ibLayoutAccent_None,
	ibLayoutAccent_Weak,
	ibLayoutAccent_Strong,
	ibLayoutAccent_Fill
};

// What a static shows: its text, a heading or a note; a line, across or down; a picture. The numbers are the ones a saved form holds
// and the client reads (ibProtocol::ibForm::ibProperty::ibStaticView).
enum ibStaticView {
	ibStaticView_Text,
	ibStaticView_Line,
	ibStaticView_Picture
};

enum ibRepresentation {
	ibRepresentation_Auto,
	ibRepresentation_Text,
	ibRepresentation_Picture,
	ibRepresentation_PictureAndText
};

// ⭐ WHETHER A CONTROL STRETCHES ALONG ONE AXIS OF THE FORM — across (HorizontalStretch) or down (VerticalStretch),
// whatever the layout it stands in lays out along (Max, 2026-12-03: "a proportion is a thing nobody understands"):
// Auto, its kind's answer — a table, a sheet, a text area, an HTML view, a chart and pages both ways, a line along its
// Orient, a layout across the one it stands in and along it where something shown in it stretches that way, a field,
// a button and a text neither; No, its own size; Yes, the room there is, shared evenly with the others that stretch
// along it. The numbers are the ones a saved form holds and the client reads (ibProtocol::ibForm::ibProperty::ibStretch).
enum ibStretch {
	ibStretch_Auto = 0,
	ibStretch_No,
	ibStretch_Yes
};

// THE GAP A LAYOUT KEEPS between what it holds, along one axis (HorizontalSpacing, VerticalSpacing) — for what is in it
// and in the layouts in it that say none of their own: Auto, the one above it (the form's: Single). A control keeps half
// of it on each side, so two side by side stand a whole one apart and one stands half of it in from its layout's edge.
// The numbers are the ones a saved form holds and the client reads (ibProtocol::ibForm::ibProperty::ibSpacing).
enum ibSpacing {
	ibSpacing_Auto = 0,
	ibSpacing_None,
	ibSpacing_Half,
	ibSpacing_Single,
	ibSpacing_Double
};

// WHETHER A LAYOUT'S TITLES LINE UP WITH THE ONES AROUND IT (ThroughAlign) — the fields' titles of a column end at one
// x, through the layouts in it (ibLabelGrid). Auto: a layout joins the column it stands in, unless it is a column
// itself standing in a row — columns side by side line up each their own; Use: it joins there too; DontUse: it lines
// up its own wherever it stands. In a row only the first takes the column's place; what follows it lines up apart, a
// field's title its own width. The numbers are the ones a saved form holds and the client reads
// (ibProtocol::ibForm::ibProperty::ibThroughAlign).
enum ibThroughAlign {
	ibThroughAlign_Auto = 0,
	ibThroughAlign_Use,
	ibThroughAlign_DontUse
};

// Where a notebook's tabs are (its OrientPage) - none: the notebook is a panel, the active page alone. The numbers are
// the ones a saved form holds (Top and Bottom were wx's flags) and the ones the client reads
// (ibProtocol::ibForm::ibNotebook::ibTabLocation).
enum ibTabLocation {
	ibTabLocation_None = 0,
	ibTabLocation_Top = 1,
	ibTabLocation_Bottom = 8
};

// How a form field is filled, over what its type says (the metaobject's QuickChoice): Auto takes the type's answer,
// Use offers the drop-down of the matching items for a reference whose type does not, DontUse opens the list form for
// one whose type does. A field of a number or a date keeps its own window either way.
enum ibQuickChoiceMode {
	ibQuickChoiceMode_Auto = 0,
	ibQuickChoiceMode_Use,
	ibQuickChoiceMode_DontUse
};

// What a form field may be given from a hierarchical catalog, over what its attribute says (the attribute's Select):
// Auto takes the attribute's answer, the other three name an ibSelectMode (ibTypeControlFactory::GetSelectMode).
enum ibChoiceFoldersAndItems {
	ibChoiceFoldersAndItems_Auto = 0,
	ibChoiceFoldersAndItems_Items,
	ibChoiceFoldersAndItems_Folders,
	ibChoiceFoldersAndItems_FoldersAndItems
};

#include "frmserver/frmserver.h"
#include "core/graphics/geometry.h"   // ibOrientation, ibAlignment - in wx's numbers, which the client draws by

#pragma region enumeration
#include "backend/compiler/enumUnit.h"
class FRMSERVER_API ibValueEnumOrient :
	public ibValueEnumeration<ibOrientation> {
	public:
	ibValueEnumOrient() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibOrientation_Horizontal, ibT("Horizontal"), ibTRANSLATE("Horizontal"));
		AddEnumeration(ibOrientation_Vertical, ibT("Vertical"), ibTRANSLATE("Vertical"));
	}
private:
};

class FRMSERVER_API ibValueEnumStretch :
	public ibValueEnumeration<ibStretch> {
	public:
	ibValueEnumStretch() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibStretch_Auto, ibT("Auto"), ibTRANSLATE("Auto"));
		AddEnumeration(ibStretch_No, ibT("No"), ibTRANSLATE("No"));
		AddEnumeration(ibStretch_Yes, ibT("Yes"), ibTRANSLATE("Yes"));
	}
private:
};

class FRMSERVER_API ibValueEnumSpacing :
	public ibValueEnumeration<ibSpacing> {
	public:
	ibValueEnumSpacing() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibSpacing_Auto, ibT("Auto"), ibTRANSLATE("Auto"));
		AddEnumeration(ibSpacing_None, ibT("None"), ibTRANSLATE("None"));
		AddEnumeration(ibSpacing_Half, ibT("Half"), ibTRANSLATE_IN_CONTEXT("spacing", "Half"), ibT("spacing"));
		AddEnumeration(ibSpacing_Single, ibT("Single"), ibTRANSLATE_IN_CONTEXT("spacing", "Single"), ibT("spacing"));
		AddEnumeration(ibSpacing_Double, ibT("Double"), ibTRANSLATE_IN_CONTEXT("spacing", "Double"), ibT("spacing"));
	}
private:
};

class FRMSERVER_API ibValueEnumThroughAlign :
	public ibValueEnumeration<ibThroughAlign> {
	public:
	ibValueEnumThroughAlign() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibThroughAlign_Auto, ibT("Auto"), ibTRANSLATE("Auto"));
		AddEnumeration(ibThroughAlign_Use, ibT("Use"), ibTRANSLATE("Use"));
		AddEnumeration(ibThroughAlign_DontUse, ibT("DontUse"), ibTRANSLATE("Don't use"));
	}
private:
};

class FRMSERVER_API ibValueEnumOrientNotebookPage :
	public ibValueEnumeration<ibTabLocation> {
	public:
	ibValueEnumOrientNotebookPage() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibTabLocation::ibTabLocation_Top, ibT("Top"), ibTRANSLATE("Top"));
		AddEnumeration(ibTabLocation::ibTabLocation_Bottom, ibT("Bottom"), ibTRANSLATE("Bottom"));
		AddEnumeration(ibTabLocation::ibTabLocation_None, ibT("None"), ibTRANSLATE("None"));
	}
private:
};

class FRMSERVER_API ibValueEnumHorizontalAlignment :
	public ibValueEnumeration<ibAlignment> {
	public:
	ibValueEnumHorizontalAlignment() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibAlignment_Left, ibT("Left"), ibTRANSLATE("Left"));
		AddEnumeration(ibAlignment_Center, ibT("Center"), ibTRANSLATE("Center"));
		AddEnumeration(ibAlignment_Right, ibT("Right"), ibTRANSLATE("Right"));
	}
private:
};

class FRMSERVER_API ibValueEnumVerticalAlignment :
	public ibValueEnumeration<ibAlignment> {
	public:
	ibValueEnumVerticalAlignment() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibAlignment_Top, ibT("Top"), ibTRANSLATE("Top"));
		AddEnumeration(ibAlignment_Center, ibT("Center"), ibTRANSLATE("Center"));
		AddEnumeration(ibAlignment_Bottom, ibT("Bottom"), ibTRANSLATE("Bottom"));
	}
private:
};

class FRMSERVER_API ibValueEnumTitleLocation :
	public ibValueEnumeration<ibTitleLocation> {
	public:
	ibValueEnumTitleLocation() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibTitleLocation::eLeft, ibT("Left"), ibTRANSLATE("Left"));
		AddEnumeration(ibTitleLocation::eRight, ibT("Right"), ibTRANSLATE("Right"));
		AddEnumeration(ibTitleLocation::eNoTitle, ibT("None"), ibTRANSLATE("None"));
	}
private:
};

class FRMSERVER_API ibValueEnumPictureLocation :
	public ibValueEnumeration<ibPictureLocation> {
	public:
	ibValueEnumPictureLocation() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibPictureLocation::ibPictureLocation_Auto, ibT("Auto"), ibTRANSLATE("Auto"));
		AddEnumeration(ibPictureLocation::ibPictureLocation_Left, ibT("Left"), ibTRANSLATE("Left"));
		AddEnumeration(ibPictureLocation::ibPictureLocation_Right, ibT("Right"), ibTRANSLATE("Right"));
		AddEnumeration(ibPictureLocation::ibPictureLocation_Tile, ibT("Tile"), ibTRANSLATE("Tile"));
	}
private:
};

class FRMSERVER_API ibValueEnumAutoFillLocation :
	public ibValueEnumeration<ibAutoFillLocation> {
	public:
	ibValueEnumAutoFillLocation() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibAutoFillLocation::ibAutoFillLocation_Left, ibT("Left"), ibTRANSLATE("Left"));
		AddEnumeration(ibAutoFillLocation::ibAutoFillLocation_Right, ibT("Right"), ibTRANSLATE("Right"));
	}
private:
};

class FRMSERVER_API ibValueEnumButtonView :
	public ibValueEnumeration<ibButtonView> {
	public:
	ibValueEnumButtonView() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibButtonView::ibButtonView_Button, ibT("Button"), ibTRANSLATE_IN_CONTEXT("button view", "Button"), ibT("button view"));
		AddEnumeration(ibButtonView::ibButtonView_Hyperlink, ibT("Hyperlink"), ibTRANSLATE("Hyperlink"));
	}
private:
};

class FRMSERVER_API ibValueEnumFieldView :
	public ibValueEnumeration<ibFieldView> {
	public:
	ibValueEnumFieldView() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibFieldView::ibFieldView_Input, ibT("Input"), ibTRANSLATE_IN_CONTEXT("field view", "Input"), ibT("field view"));
		AddEnumeration(ibFieldView::ibFieldView_Flag, ibT("Flag"), ibTRANSLATE_IN_CONTEXT("field view", "Flag"), ibT("field view"));
		AddEnumeration(ibFieldView::ibFieldView_Label, ibT("Label"), ibTRANSLATE_IN_CONTEXT("field view", "Label"), ibT("field view"));
		AddEnumeration(ibFieldView::ibFieldView_Switch, ibT("Switch"), ibTRANSLATE_IN_CONTEXT("field view", "Switch"), ibT("field view"));
		AddEnumeration(ibFieldView::ibFieldView_Gauge, ibT("Gauge"), ibTRANSLATE_IN_CONTEXT("field view", "Gauge"), ibT("field view"));
		AddEnumeration(ibFieldView::ibFieldView_Slider, ibT("Slider"), ibTRANSLATE_IN_CONTEXT("field view", "Slider"), ibT("field view"));
		AddEnumeration(ibFieldView::ibFieldView_Picture, ibT("Picture"), ibTRANSLATE_IN_CONTEXT("field view", "Picture"), ibT("field view"));
	}
private:
};

class FRMSERVER_API ibValueEnumColumnView :
	public ibValueEnumeration<ibColumnView> {
	public:
	ibValueEnumColumnView() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibColumnView::ibColumnView_Input, ibT("Input"), ibTRANSLATE_IN_CONTEXT("field view", "Input"), ibT("field view"));
		AddEnumeration(ibColumnView::ibColumnView_Flag, ibT("Flag"), ibTRANSLATE_IN_CONTEXT("field view", "Flag"), ibT("field view"));
		AddEnumeration(ibColumnView::ibColumnView_Label, ibT("Label"), ibTRANSLATE_IN_CONTEXT("field view", "Label"), ibT("field view"));
	}
private:
};

class FRMSERVER_API ibValueEnumLayoutGrouping :
	public ibValueEnumeration<ibLayoutGrouping> {
	public:
	ibValueEnumLayoutGrouping() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibLayoutGrouping_Vertical, ibT("Vertical"), ibTRANSLATE("Vertical"));
		AddEnumeration(ibLayoutGrouping_Horizontal, ibT("Horizontal"), ibTRANSLATE("Horizontal"));
		AddEnumeration(ibLayoutGrouping_HorizontalWrap, ibT("HorizontalWrap"), ibTRANSLATE_IN_CONTEXT("layout grouping", "Horizontal, wrapped"), ibT("layout grouping"));
		AddEnumeration(ibLayoutGrouping_Grid, ibT("Grid"), ibTRANSLATE_IN_CONTEXT("layout grouping", "Grid"), ibT("layout grouping"));
	}
private:
};

class FRMSERVER_API ibValueEnumLayoutAccent :
	public ibValueEnumeration<ibLayoutAccent> {
	public:
	ibValueEnumLayoutAccent() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibLayoutAccent_None, ibT("None"), ibTRANSLATE("None"));
		AddEnumeration(ibLayoutAccent_Weak, ibT("Weak"), ibTRANSLATE_IN_CONTEXT("accent", "Weak"), ibT("accent"));
		AddEnumeration(ibLayoutAccent_Strong, ibT("Strong"), ibTRANSLATE_IN_CONTEXT("accent", "Strong"), ibT("accent"));
		AddEnumeration(ibLayoutAccent_Fill, ibT("Fill"), ibTRANSLATE_IN_CONTEXT("accent", "Fill"), ibT("accent"));
	}
private:
};

class FRMSERVER_API ibValueEnumStaticView :
	public ibValueEnumeration<ibStaticView> {
	public:
	ibValueEnumStaticView() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibStaticView::ibStaticView_Text, ibT("Text"), ibTRANSLATE_IN_CONTEXT("static view", "Text"), ibT("static view"));
		AddEnumeration(ibStaticView::ibStaticView_Line, ibT("Line"), ibTRANSLATE_IN_CONTEXT("static view", "Line"), ibT("static view"));
		AddEnumeration(ibStaticView::ibStaticView_Picture, ibT("Picture"), ibTRANSLATE_IN_CONTEXT("static view", "Picture"), ibT("static view"));
	}
private:
};

class FRMSERVER_API ibValueEnumRepresentation :
	public ibValueEnumeration<ibRepresentation> {
	public:
	ibValueEnumRepresentation() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibRepresentation::ibRepresentation_Auto, ibT("Auto"), ibTRANSLATE("Auto"));
		AddEnumeration(ibRepresentation::ibRepresentation_Text, ibT("Text"), ibTRANSLATE("Text"));
		AddEnumeration(ibRepresentation::ibRepresentation_Picture, ibT("Picture"), ibTRANSLATE("Picture"));
		AddEnumeration(ibRepresentation::ibRepresentation_PictureAndText, ibT("PictureAndText"), ibTRANSLATE("Picture and text"));
	}
private:
};

class FRMSERVER_API ibValueEnumQuickChoiceMode :
	public ibValueEnumeration<ibQuickChoiceMode> {
	public:
	ibValueEnumQuickChoiceMode() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibQuickChoiceMode::ibQuickChoiceMode_Auto, ibT("Auto"), ibTRANSLATE("Auto"));
		AddEnumeration(ibQuickChoiceMode::ibQuickChoiceMode_Use, ibT("Use"), ibTRANSLATE("Use"));
		AddEnumeration(ibQuickChoiceMode::ibQuickChoiceMode_DontUse, ibT("DontUse"), ibTRANSLATE("Don't use"));
	}
private:
};

class FRMSERVER_API ibValueEnumChoiceFoldersAndItems :
	public ibValueEnumeration<ibChoiceFoldersAndItems> {
	public:
	ibValueEnumChoiceFoldersAndItems() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibChoiceFoldersAndItems::ibChoiceFoldersAndItems_Auto, ibT("Auto"), ibTRANSLATE("Auto"));
		AddEnumeration(ibChoiceFoldersAndItems::ibChoiceFoldersAndItems_Items, ibT("Items"), ibTRANSLATE("Items"));
		AddEnumeration(ibChoiceFoldersAndItems::ibChoiceFoldersAndItems_Folders, ibT("Folders"), ibTRANSLATE("Folders"));
		AddEnumeration(ibChoiceFoldersAndItems::ibChoiceFoldersAndItems_FoldersAndItems, ibT("FoldersAndItems"), ibTRANSLATE("Folders and items"));
	}
private:
};

#pragma endregion 
#endif // !__CONTROL_ENUM_H__
