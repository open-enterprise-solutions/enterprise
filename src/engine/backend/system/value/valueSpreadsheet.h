#ifndef __VALUE_SPREADSHEET_DOC_H__
#define __VALUE_SPREADSHEET_DOC_H__

#include "backend/compiler/value.h"
#include "core/spreadsheet/spreadsheetObject.h"
#include "backend/spreadsheetModel.h"   // ibValueSpreadsheetModel — a document IS one

// The document a GRIDBOX shows, and an attribute type in its own right: creating the control creates
// the variable, and a composition composes INTO it. Named here so a window can offer the type without
// re-deriving the id from its registration key.
constexpr ibClassId g_valueSpreadsheetCLSID = value_to_clsid("VL_SPSTD");

void ibValueSpreadsheetDocument_BindNames(ibValue::ibMemberTable& helper, const ibValue* ctx);

// ⭐⭐ A DOCUMENT IS A SPREADSHEET MODEL — the plainest one: what makes something a model here is
// HOLDING the backend sheet and handing it back, and that is precisely what this value does. The
// composer does the same and, on top of it, knows how to produce the content.
//
// The sheet itself lives on the base (m_spreadsheetDoc) — one place, whichever of the two holds it.
class BACKEND_API ibValueSpreadsheetDocument : public ibValueSpreadsheetModel {
	public:

	// A hand-filled sheet IS already the result: there is nothing to produce.
	virtual bool Compose() override { return true; }

	// ⭐ THE VALUE SHOWS *THIS* DOCUMENT — the whole of it, in one move. A document is not just its
	// description: the drill-down PARAMETERS (the values behind the cells) and the edit mode live on
	// the object, so handing over the description alone leaves cells bound to names nothing answers
	// to — the report looks right and stops opening anything (2026-08-20).
	//
	// Which is what a composition needs: it builds into a document of its own (off the UI thread, so
	// the shown one is not being written to while it is painted) and then this puts that document in
	// place, complete.
	void SetSpreadsheetDocument(const std::shared_ptr<ibSpreadsheetObject>& doc) {
		if (doc) m_spreadsheetDoc = doc;
	}

	ibSpreadsheetDescription& GetSpreadsheetDesc() { return m_spreadsheetDoc->GetSpreadsheetDesc(); }
	const ibSpreadsheetDescription& GetSpreadsheetDesc() const { return m_spreadsheetDoc->GetSpreadsheetDesc(); }

	ibValueSpreadsheetDocument(const ibSpreadsheetDescription& spreadsheetDesc = ibSpreadsheetDescription()) :
		ibValueSpreadsheetModel(spreadsheetDesc) {
		// The surface it always had, bound per instance: the model carries a members table of its
		// own, where the shared one belonged to the base this no longer derives.
		m_members.Bind(&ibValueSpreadsheetDocument_BindNames, this);
	}

	virtual bool IsEmpty() const { return m_spreadsheetDoc->IsEmptyDocument(); }

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);        //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   //attribute value

	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);       //function call
	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray);       //procudre call

	// DoGetPMethods (protected) + the members table come from the base, and so does the SHEET
	// itself (ibValueSpreadsheetModel::m_spreadsheetDoc) — holding it is what makes this a model.
};

#pragma region enumeration 
#include "backend/compiler/enumUnit.h"
class BACKEND_API ibValueEnumSpreadsheetOrient :
	public ibValueEnumeration<ibSpreadsheetOrientation> {
	public:

	ibValueEnumSpreadsheetOrient() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibSpreadsheetOrientation::ibOrient_Horizontal, ibT("Horizontal"), ibTRANSLATE("Horizontal"));
		AddEnumeration(ibSpreadsheetOrientation::ibOrient_Vertical, ibT("Vertical"), ibTRANSLATE("Vertical"));
	}

private:
};

class BACKEND_API ibValueEnumSpreadsheetHorizontalAlignment :
	public ibValueEnumeration<ibSpreadsheetAlignmentHorz> {
	public:

	ibValueEnumSpreadsheetHorizontalAlignment() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibSpreadsheetAlignmentHorz::ibAlignmentHorz_Left, ibT("Left"), ibTRANSLATE("Left"));
		AddEnumeration(ibSpreadsheetAlignmentHorz::ibAlignmentHorz_Center, ibT("Center"), ibTRANSLATE("Center"));
		AddEnumeration(ibSpreadsheetAlignmentHorz::ibAlignmentHorz_Right, ibT("Right"), ibTRANSLATE("Right"));
	}

private:
};

class BACKEND_API ibValueEnumSpreadsheetVerticalAlignment :
	public ibValueEnumeration<ibSpreadsheetAlignmentVert> {
	public:

	ibValueEnumSpreadsheetVerticalAlignment() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibSpreadsheetAlignmentVert::ibAlignmentVert_Top, ibT("Top"), ibTRANSLATE("Top"));
		AddEnumeration(ibSpreadsheetAlignmentVert::ibAlignmentVert_Center, ibT("Center"), ibTRANSLATE("Center"));
		AddEnumeration(ibSpreadsheetAlignmentVert::ibAlignmentVert_Bottom, ibT("Bottom"), ibTRANSLATE("Bottom"));
	}

private:
};

class BACKEND_API ibValueEnumSpreadsheetFitMode :
	public ibValueEnumeration<ibSpreadsheetFitMode> {
	public:

	ibValueEnumSpreadsheetFitMode() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibSpreadsheetFitMode::ibFitMode_Auto, ibT("Auto"), ibTRANSLATE("Auto"));
		AddEnumeration(ibSpreadsheetFitMode::ibFitMode_Clip, ibT("Clip"), ibTRANSLATE("Clip"));
		AddEnumeration(ibSpreadsheetFitMode::ibFitMode_Wrap, ibT("Wrap"), ibTRANSLATE("Wrap"));
		AddEnumeration(ibSpreadsheetFitMode::ibFitMode_Mask, ibT("Mask"), ibTRANSLATE_IN_CONTEXT("text placement", "Mask"), ibT("text placement"));
	}

private:
};

class BACKEND_API ibValueEnumSpreadsheetBorder :
	public ibValueEnumeration<ibSpreadsheetPenStyle> {
	public:

	ibValueEnumSpreadsheetBorder() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibSpreadsheetPenStyle::ibPenStyle_Transparent, ibT("None"), ibTRANSLATE("None"));
		AddEnumeration(ibSpreadsheetPenStyle::ibPenStyle_Solid, ibT("Solid"), ibTRANSLATE("Solid"));
		AddEnumeration(ibSpreadsheetPenStyle::ibPenStyle_Dot, ibT("Dotted"), ibTRANSLATE("Dotted"));
		AddEnumeration(ibSpreadsheetPenStyle::ibPenStyle_ShortDash, ibT("ThinDashed"), ibTRANSLATE("Thin dashed"));
		AddEnumeration(ibSpreadsheetPenStyle::ibPenStyle_DotDash, ibT("ThickDashed"), ibTRANSLATE("Thick dashed"));
		AddEnumeration(ibSpreadsheetPenStyle::ibPenStyle_LongDash, ibT("LargeDashed"), ibTRANSLATE("Large dashed"));
	}

private:

};

class BACKEND_API ibValueEnumSpreadsheetFillType :
	public ibValueEnumeration<ibSpreadsheetFillType> {
	public:

	ibValueEnumSpreadsheetFillType() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibSpreadsheetFillType::ibSpreadsheetFillType_StrText, ibT("Text"), ibTRANSLATE("Text"));
		AddEnumeration(ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter, ibT("Parameter"), ibTRANSLATE("Parameter"));
		AddEnumeration(ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate, ibT("Template"), ibTRANSLATE("Template"));
	}

private:

};

// What a drawing over the cells shows (ibSpreadsheetDrawingType) — what SpreadsheetDocument.Drawings.Add is given.
class BACKEND_API ibValueEnumSpreadsheetDrawingType :
	public ibValueEnumeration<ibSpreadsheetDrawingType> {
	public:

	ibValueEnumSpreadsheetDrawingType() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibSpreadsheetDrawingType::ibDrawingType_Picture, ibT("Picture"), ibTRANSLATE("Picture"));
		AddEnumeration(ibSpreadsheetDrawingType::ibDrawingType_Line, ibT("Line"), ibTRANSLATE("Line"));
		AddEnumeration(ibSpreadsheetDrawingType::ibDrawingType_Rectangle, ibT("Rectangle"), ibTRANSLATE("Rectangle"));
	}

private:

};

// …and how a drawing's picture fills its box (ibSpreadsheetPictureDescription), as the client's inspector offers it.
class BACKEND_API ibValueEnumSpreadsheetPictureSize :
	public ibValueEnumeration<ibSpreadsheetPictureSize> {
	public:

	ibValueEnumSpreadsheetPictureSize() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibSpreadsheetPictureSize::ibPictureSize_Stretch, ibT("Stretch"), ibTRANSLATE("Stretch"));
		AddEnumeration(ibSpreadsheetPictureSize::ibPictureSize_Proportional, ibT("Proportional"), ibTRANSLATE("Proportional"));
		AddEnumeration(ibSpreadsheetPictureSize::ibPictureSize_Natural, ibT("Natural"), ibTRANSLATE("Natural size"));
	}

private:

};

// HOW THE DOCUMENT GOES ON PAPER (ibPrintParameters) — which way its page is turned, and how big the
// sheet is drawn on it; the page itself is a name or its numbers (PageSize, PageWidth, PageHeight).
class BACKEND_API ibValueEnumSpreadsheetPageOrientation :
	public ibValueEnumeration<ibPageOrientation> {
	public:

	ibValueEnumSpreadsheetPageOrientation() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibPageOrientation::ibPageOrientation_Portrait, ibT("Portrait"), ibTRANSLATE("Portrait"));
		AddEnumeration(ibPageOrientation::ibPageOrientation_Landscape, ibT("Landscape"), ibTRANSLATE("Landscape"));
	}

private:

};

class BACKEND_API ibValueEnumSpreadsheetPrintScale :
	public ibValueEnumeration<ibPrintScale> {
	public:

	ibValueEnumSpreadsheetPrintScale() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibPrintScale::ibPrintScale_Actual, ibT("Actual"), ibTRANSLATE("No scaling"));
		AddEnumeration(ibPrintScale::ibPrintScale_FitPage, ibT("FitPage"), ibTRANSLATE("Fit to one page"));
		AddEnumeration(ibPrintScale::ibPrintScale_FitWidth, ibT("FitWidth"), ibTRANSLATE("Fit to page width"));
		AddEnumeration(ibPrintScale::ibPrintScale_FitHeight, ibT("FitHeight"), ibTRANSLATE("Fit to page height"));
		AddEnumeration(ibPrintScale::ibPrintScale_Percent, ibT("Percent"), ibTRANSLATE("Percent"));
	}

private:

};
#pragma endregion

// ⭐ CELLS OF A SHEET, AS A SCRIPT HOLDS THEM (SpreadsheetDocument.Area) — a rectangle from its first cell to its last,
// both included: one cell, or many. What is written goes into each of its cells, a border along its outer edge and a
// size (the cells its first cell spans) into its first cell; what is read is its first cell's. A last row or column
// ibNOT_FOUND runs to the sheet's end — whole rows, whole columns — as far as the sheet has rows or columns when the
// area is written, and takes in its first one at least.
class BACKEND_API ibValueSpreadsheetDocumentArea :
	public ibValueDynamicMembers {
	public:

	ibValueSpreadsheetDocumentArea() : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE), m_row(-1), m_col(-1), m_toRow(-1), m_toCol(-1), m_spreadsheetDoc() {
		m_members.Bind(this, &ibValueSpreadsheetDocumentArea::FillMembers);
	}
	ibValueSpreadsheetDocumentArea(std::shared_ptr<ibSpreadsheetObject>& spreadsheetDoc, int row, int col) :
		ibValueSpreadsheetDocumentArea(spreadsheetDoc, row, col, row, col) {
	}
	ibValueSpreadsheetDocumentArea(std::shared_ptr<ibSpreadsheetObject>& spreadsheetDoc, int row, int col, int toRow, int toCol) :
		ibValueDynamicMembers(ibValueTypes::TYPE_VALUE), m_row(row), m_col(col), m_toRow(toRow), m_toCol(toCol), m_spreadsheetDoc(spreadsheetDoc) {
		m_members.Bind(this, &ibValueSpreadsheetDocumentArea::FillMembers);
	}

	virtual bool IsEmpty() const;

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);        //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   //attribute value

	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);       //function call
	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray);       //procudre call

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)

private:

	int m_row, m_col;
	int m_toRow, m_toCol;   // its last cell, included; ibNOT_FOUND — to the sheet's end
	std::shared_ptr<ibSpreadsheetObject> m_spreadsheetDoc;

};

class BACKEND_API ibValueSpreadsheetDocumentBorder :
	public ibValueDynamicMembers {
	public:

	enum
	{
		enPropStyle,
		enPropColour,
		enPropWidth
	};

public:

	ibSpreadsheetPenStyle GetStyle() const { return m_style; }
	const ibColour& GetColour() const { return m_colour; }
	int GetWidth() const { return m_width; }

	ibValueSpreadsheetDocumentBorder(ibSpreadsheetPenStyle style = ibPenStyle_Transparent, const ibColour& colour = ibColour(0, 0, 0), int width = 1) :
		ibValueDynamicMembers(ibValueTypes::TYPE_VALUE), m_style(style), m_colour(colour), m_width(width) {
		m_members.Bind(this, &ibValueSpreadsheetDocumentBorder::FillMembers);
	}

	virtual bool IsEmpty() const { return false; }

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);        //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   //attribute value

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)

private:
	ibSpreadsheetPenStyle m_style = ibPenStyle_Transparent;
	ibColour m_colour = ibColour(0, 0, 0);
	int m_width = 1;

};

#endif 