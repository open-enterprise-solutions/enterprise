#ifndef _SIZER_ITEM_H_
#define _SIZER_ITEM_H_

#include "frmserver/frmserver.h"
#include "backend/propertyManager/propertyObject.h"             // ibPropertyObject — what it is
#include "backend/propertyManager/property/propertyEnum.h"      // ibPropertyEnum — the stretch
#include "backend/propertyManager/property/propertyNumber.h"    // ibPropertyUInteger — the share
#include "frmserver/visualView/controlEnum.h"                   // ibValueEnumStretch

class ibValueFrame;
class ibDataNode;   // serialize/dataBuilder.h — universal node (control -> node)

// ⭐ THE CONTROL'S PLACE IN THE LAYOUT ABOVE — whether it stretches across the form and down it. A CHILD of its control, as
// a field's view is (field.h): a window and a layout make one and attach it (ibValueFrame::GetSizerItem), so its
// properties show, save and are scripted as the control's, in the control's node. Was a node of the form's tree that
// wrapped each control (Max, 2026-11-23: "the same child — back then it could not attach to properties"). The server decides
// by them the axes the control takes (GetStretch); a client lays it out by that.
// ⚠ BY THE FORM'S AXES, NOT BY THE LAYOUT'S DIRECTION (Max, 2026-12-03: "a proportion is a thing nobody understands; in
// the other platform there is none, and everything works"). A share of the spare room along the layout's direction
// (Proportion) and a stretch across it (Stretch) meant one thing in a row and the other in a column, and a margin of the
// control's own on each side (Border) set the gaps one control at a time; the gaps are the layout's now (ibValueLayout's
// HorizontalSpacing and VerticalSpacing).
// ⭐ AUTO IS DECIDED HERE, ON THE SERVER, for every client (GetStretch → the State's Stretch): the desktop and the browser
// each worked it out on their own and were changed together (2026-12-04, Max: one road).
class FRMSERVER_API ibSizerItem : public ibPropertyObject {
	public:

	explicit ibSizerItem(ibValueFrame* control) : m_control(control) {}

	// …answering as its control: outside, the control is the one object.
	virtual ibString GetClassName() const override;
	virtual ibString GetObjectTypeName() const override;
	virtual bool IsEditable() const override;
	virtual const ibMetaData* GetMetaData() const override;

	// Its properties, read from and written into its control's node.
	bool ReadData(const ibDataNode& node);
	bool WriteData(ibDataNode& node) const;

	// The axes its control takes the room along (ibValueFrame::GetStretch): Yes and No as they say, Auto its control's
	// kind's (GetAutoStretch).
	int GetStretch(int along) const;
	// Its share of the room in its row or column, against the others there that have one: the person moves the bar between two
	// of them, as in a splitter. For a control that takes the room both ways — a table, a sheet, a layout with one in it; none
	// (0) for one that takes it one way, a field stretched across: its row is not a pane.
	int GetShare() const;

	// What a client lays its control out by, into the control's State: the two above.
	void OnUpdate(ibDataNode& state) const;
	// The bar beside its control let go of, the share now that one: the person's, kept with how they arranged the form.
	void OnResized(int share);

protected:

	virtual void OnPropertyRefresh() override;

private:

	ibValueFrame* const m_control;

	ibPropertyCategory* m_categorySizerItem = ibPropertyObject::CreatePropertyCategory(ibT("SizerItem"), _("Placement"));
	ibPropertyEnum<ibValueEnumStretch>* m_propertyHorizontalStretch = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumStretch>>(m_categorySizerItem, ibT("HorizontalStretch"), _("Stretch horizontally"),
		_("Whether the control takes the width there is. Auto (the default): as its kind does - a table, a sheet, a text area, an HTML view, a chart and pages do, a line laid across does, a layout does in a column and in a row where something in it does; a field, a button and a static keep their own width. No: its own width. Yes: the width there is, shared evenly with the others beside it that stretch."),
		ibStretch_Auto);
	ibPropertyEnum<ibValueEnumStretch>* m_propertyVerticalStretch = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumStretch>>(m_categorySizerItem, ibT("VerticalStretch"), _("Stretch vertically"),
		_("Whether the control takes the height there is. Auto (the default): as its kind does - a table, a sheet, a text area, an HTML view, a chart and pages do, a line laid down does, a layout does in a row and in a column where something in it does; a field, a button and a static keep their own height. No: its own height. Yes: the height there is, shared evenly with the others under it that stretch."),
		ibStretch_Auto);
	// Shown where there is one (OnPropertyRefresh).
	ibPropertyUInteger* m_propertyShare = ibPropertyObject::CreateProperty<ibPropertyUInteger>(m_categorySizerItem, ibT("Share"), _("Share"),
		_("The control's share of the room it takes with the others beside it, as the bar between them was left. 0 (the default): the room is shared evenly."), 0);
};

#endif
