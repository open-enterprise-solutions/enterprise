#include "valueSpreadsheet.h"
#include "backend/backend_mainFrame.h"
#include "backend/backend_localization.h"   // the session's language — what a document naming none is read in
#include "backend/session/session.h"
#include "backend/settings/settingsPrint.h"   // ibRestorePrintSettings — the print settings kept under a name

#pragma region __collection__h__

#include "backend/system/value/valueMap.h"

void ibValueSpreadsheetDocumentBorder::FillMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Style"));
	helper.AppendProp(ibT("Colour"));
	helper.AppendProp(ibT("Width"));
}

bool ibValueSpreadsheetDocumentBorder::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	return false;
}

#include "valueColour.h"

bool ibValueSpreadsheetDocumentBorder::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum)
	{
	case enPropStyle:
		pvarPropVal = ibValue::CreateEnumObject<ibValueEnumSpreadsheetBorder>(m_style);
		return true;
	case enPropColour:
		pvarPropVal = new ibValueColour(m_colour);
		return true;
	case enPropWidth:
		pvarPropVal = m_width;
		return true;
	}

	return false;
}

static void ibValueSpreadsheetDocumentRange_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendProp(ibT("Label"));
	helper.AppendProp(ibT("Start"));
	helper.AppendProp(ibT("End"));
}

class ibValueSpreadsheetDocumentRange :
	public ibValueStaticMembers<&ibValueSpreadsheetDocumentRange_BindNames> {
	public:

	enum
	{
		enPropLabel,
		enPropStart,
		enPropEnd
	};

public:

	ibValueSpreadsheetDocumentRange() : ibValueStaticMembers(ibValueTypes::TYPE_VALUE), m_label(), m_start(-1), m_end(-1) {}
	ibValueSpreadsheetDocumentRange(const ibString& label, int start, int end) : ibValueStaticMembers(ibValueTypes::TYPE_VALUE), m_label(label), m_start(start), m_end(end) {}

	virtual bool IsEmpty() const { return false; }

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) { return false; }
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) {

		switch (lPropNum)
		{
		case enPropLabel:
			pvarPropVal = m_label;
			return true;
		case enPropStart:
			pvarPropVal = m_start;
			return true;
		case enPropEnd:
			pvarPropVal = m_end;
			return true;
		}

		return false;
	}

	// DoGetPMethods (protected) + Shared<&ibValueSpreadsheetDocumentRange_BindNames> come from the base.

private:

	const ibString m_label;
	const int m_start, m_end;

};

constexpr ibClassId g_valueSpreadsheetAreaCollectionCLSID = system_to_clsid("SY_SPAEA");

class ibValueSpreadsheetDocumentAreaCollection :
	public ibValueStructure {
	public:

	// Its own id — the structure it derives from answers with the structure's (valueMap.h).
	virtual ibClassId GetClassType() const override { return g_valueSpreadsheetAreaCollectionCLSID; }

public:

	ibValueSpreadsheetDocumentAreaCollection() :
		ibValueStructure(true)
	{
	}

	// The row areas by their labels, and the named drawings by their names (below, with the drawings).
	ibValueSpreadsheetDocumentAreaCollection(const std::shared_ptr<ibSpreadsheetObject>& spreadsheetDoc);

private:

	std::shared_ptr<ibSpreadsheetObject> m_spreadsheetDoc;
};

class ibValueSpreadsheetDocumentParameterCollection : public ibValueDynamicMembers {
	public:

	enum
	{
		enCount,
		enFill,
		enGet,
		enSet,
	};

	static std::vector<ibString> ParseBrackets(const ibString& str) {

		std::vector<ibString> tokens;

		size_t start_pos = 0;
		size_t end_pos = 0;

		const ibString delimiters = ibT("[]");

		// Find the first opening or closing bracket
		start_pos = str.find_first_of(delimiters, start_pos);

		while (start_pos != ibString::npos) {

			// Find the next bracket of any type
			end_pos = str.find_first_of(delimiters, start_pos + 1);

			if (end_pos != ibString::npos) {
				// Extract the substring between the brackets
				// +1 to start after the opening bracket
				ibString token = str.substr(start_pos + 1, end_pos - start_pos - 1);
				if (!token.empty()) {
					tokens.push_back(token);
				}
				// Move start_pos to the character after the closing bracket for the next iteration
				start_pos = end_pos + 1;
			}
			else {
				// No matching end bracket found, stop
				break;
			}

			// Find the next opening bracket for the next iteration
			start_pos = str.find_first_of(delimiters, start_pos);
		}

		return tokens;
	}

public:

	ibValueSpreadsheetDocumentParameterCollection() :
		ibValueDynamicMembers(ibValueTypes::TYPE_VALUE)
	{
		// No doc → no parameters; leave the helper empty (no binder).
	}

	ibValueSpreadsheetDocumentParameterCollection(const std::shared_ptr<ibSpreadsheetObject>& spreadsheetDoc) :
		ibValueDynamicMembers(ibValueTypes::TYPE_VALUE), m_spreadsheetDoc(spreadsheetDoc)
	{
		m_members.Bind(this, &ibValueSpreadsheetDocumentParameterCollection::FillMembers);
	}

	virtual ~ibValueSpreadsheetDocumentParameterCollection() {}

	virtual bool IsEmpty() const { return false; }

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) {
		m_spreadsheetDoc->SetParameter(m_members.GetPropName(lPropNum), varPropVal);
		return true;
	}

	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) {
		pvarPropVal = ibValue(m_spreadsheetDoc->GetParameter(m_members.GetPropName(lPropNum)));   // see Get below
		return true;
	}

	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) {

		switch (lMethodNum)
		{
		case enCount:
			pvarRetValue = ibValue(ibNumber(static_cast<int>(GetPMethods()->GetNProps())));
			return true;
		case enGet:
			// 🛑 A NAME THE SHEET DOES NOT HOLD ANSWERS UNDEFINED. GetParameter leaves the slot as it
			// found it on a miss, and the slot is the caller's: a script asking for a missing parameter
			// got whatever the PREVIOUS call had answered — a figure in a column that has none (found
			// 2026-09-12, reading a composed payroll sheet back).
			pvarRetValue = ibValue(m_spreadsheetDoc->GetParameter(paParams[0]->GetString()));
			return true;
		}

		return false;
	}

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) {

		switch (lMethodNum)
		{
		case enFill:
		{
			if (paParams[0]->GetPMethods() == nullptr)
				return false;

			// EACH PARAMETER OF THE SHEET, looked for in the value by its name — asked of the VALUE, not of its member
			// table: a structure's fields are its keys, which only it knows, and from a structure nothing was filled and
			// nothing said (2026-12-25). Walked the other way, the value's first members were taken, as many as the
			// sheet has parameters: a field after them was not.
			const long lSelfProps = GetNProps();
			for (long lSelfProp = 0; lSelfProp < lSelfProps; lSelfProp++) {
				const ibString& strPropName = GetPropName(lSelfProp);
				const long lPropNum = paParams[0]->FindProp(strPropName);
				ibValue pvarRetValue;
				if (lPropNum != ibNOT_FOUND && paParams[0]->GetPropVal(lPropNum, pvarRetValue))
					m_spreadsheetDoc->SetParameter(strPropName, pvarRetValue);
			}
			return true;
		}
		case enSet:
			m_spreadsheetDoc->SetParameter(paParams[0]->GetString(), *paParams[1]);
			return true;
		}

		return false;
	}

	void FillMembers(ibMemberTable& helper) const {   // bound in ctor (was PrepareNames)

		helper.AppendFunc(ibT("Count"), ibT("Count"));
		helper.AppendProc(ibT("Fill"), 1, ibT("Fill(any : value)"));
		helper.AppendFunc(ibT("Get"), 1, ibT("Get(parameter: string)"));
		helper.AppendProc(ibT("Set"), 2, ibT("Set(parameter: string, any: value)"));

		// ⚠ FOLDED IN PLACE, NOT UPPER-CASED INTO COPIES — the names were compared as `Upper() < Upper()`, two
		// strings built per comparison, some twenty comparisons per name: on a composed sheet of 400 thousand
		// links, asking this collection for its first member took minutes (Debug, 2026-09-12).
		std::set<ibString, ibCaseFoldLess> arrParameter;

		for (int idx = 0; idx < m_spreadsheetDoc->GetSpreadsheetDesc().GetCellCount(); idx++) {

			const ibSpreadsheetCellDescription* cell = m_spreadsheetDoc->GetSpreadsheetDesc().GetCellByIdx(idx);
			if (cell == nullptr)
				continue;

			if (cell->m_fillSetType == ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter) {
				if (!cell->IsEmptyValue()) arrParameter.insert(cell->m_value);
			}
			else if (cell->m_fillSetType == ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate) {
				// BY REFERENCE — a name-surface binder runs on every rebuild, and this
				// copied a wxString per token. Same shape as valueMap.cpp's container
				// binder, which a profile put at 25% of a join.
				if (!cell->IsEmptyValue()) for (const auto& s : ParseBrackets(cell->m_value)) if (!s.IsEmpty()) arrParameter.insert(s);
			}

			if (!cell->IsEmptyParameter()) arrParameter.insert(cell->GetParameter());
		}

		for (const auto& p : arrParameter) helper.AppendProp(p);
	}

private:

	std::shared_ptr<ibSpreadsheetObject> m_spreadsheetDoc;
};

#include "backend/appData.h"               // ibApplicationInstance — the application a picture of its own is read from
#include "backend/metadataApplication.h"   // ibMetaDataApplicationBase : ibMetaData — GetActiveMetaData() base cast
#include "backend/backend_exception.h"
#include "valuePicture.h"                  // ibValuePicture — a drawing's picture as a script holds it

// ⭐ WHERE A DRAWING'S BOX STANDS ON ITS SHEET — its top left corner and its size, in the sheet's units (those of its row
// heights and column widths) from the sheet's top left corner: the rows and columns before each corner and the offsets
// into them, a hidden one counted as none and a row of automatic height at the height it is stored with. The way back,
// a point to the cell it falls in, is the sheet's (ibSpreadsheetDescription::GetAnchorPoint).
static ibRect DrawingPlace(const ibSpreadsheetDescription& desc, const ibSpreadsheetDrawingDescription& drawing)
{
	const auto top = [&desc](int row) { int y = 0; for (int r = 0; r < row; r++) y += desc.GetRowSize(r); return y; };
	const auto left = [&desc](int col) { int x = 0; for (int c = 0; c < col; c++) x += desc.GetColSize(c); return x; };
	const int x = left(drawing.m_from.m_col) + drawing.m_from.m_colOffset;
	const int y = top(drawing.m_from.m_row) + drawing.m_from.m_rowOffset;
	return ibRect(x, y, left(drawing.m_to.m_col) + drawing.m_to.m_colOffset - x, top(drawing.m_to.m_row) + drawing.m_to.m_rowOffset - y);
}

// ⭐ A DRAWING OVER THE CELLS, AS A SCRIPT HOLDS IT — the sheet's own, held by the key the sheet gave it
// (ibSpreadsheetDrawingDescription::m_key), so it stays that drawing when one before it is taken away; read in the
// sheet and changed there (ibSpreadsheetObject::SetDrawing, which tells what shows the sheet). What every drawing has
// is its box's: its name, its type, the line round it and where it stands — over cells (Place) or at a position
// (Left, Top, Width, Height). What it shows is its TYPE's — members of the type's own, as the editor's inspector shows
// a type's own properties (gridEditor.h): a picture's are Picture and PictureSize, a rectangle's BackgroundColour, a
// line's Rising, and a type added adds its members here. A value of another type than a member takes is refused by the value's own door (ConvertToType,
// ConvertToEnumValue).
class ibValueSpreadsheetDocumentDrawing : public ibValueDynamicMembers {
	public:

	enum
	{
		enPropName,
		enPropType,
		enPropBorder,
		enPropLeft,
		enPropTop,
		enPropWidth,
		enPropHeight,
		enPropPicture,
		enPropPictureSize,
		enPropBackgroundColour,
		enPropRising,
	};

	enum
	{
		enPlace,
	};

	ibValueSpreadsheetDocumentDrawing() :
		ibValueDynamicMembers(ibValueTypes::TYPE_VALUE)
	{
		// No doc → no drawing; leave the helper empty (no binder).
	}

	ibValueSpreadsheetDocumentDrawing(const std::shared_ptr<ibSpreadsheetObject>& spreadsheetDoc, int idx) :
		ibValueDynamicMembers(ibValueTypes::TYPE_VALUE), m_spreadsheetDoc(spreadsheetDoc)
	{
		const ibSpreadsheetDrawingDescription* const drawing = spreadsheetDoc->GetSpreadsheetDesc().GetDrawingByIdx(idx);
		m_key = drawing != nullptr ? drawing->m_key : 0;
		m_members.Bind(this, &ibValueSpreadsheetDocumentDrawing::FillMembers);
	}

	virtual bool IsEmpty() const override { return GetDrawing() == nullptr; }

	// A drawing says itself by its name — String(Drawing), and a refusal that names it.
	virtual ibString GetString() const override {
		const ibSpreadsheetDrawingDescription* const drawing = GetDrawing();
		return drawing != nullptr ? drawing->m_name : ibString();
	}

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override {
		ibSpreadsheetDrawingDescription drawing = GetDrawingOrRefuse();
		switch (m_members.GetPropData(lPropNum))
		{
		case enPropName:
			drawing.m_name = varPropVal.GetString();
			break;
		case enPropBorder:
		{
			ibValuePtr<ibValueSpreadsheetDocumentBorder> valueBorder(varPropVal.ConvertToType<ibValueSpreadsheetDocumentBorder>());
			drawing.m_border = { valueBorder->GetStyle(), valueBorder->GetColour(), valueBorder->GetWidth() };
			break;
		}
		case enPropLeft:
		case enPropTop:
		case enPropWidth:
		case enPropHeight:
		{
			// ⭐ AT A POSITION — the corner moved, the size kept, or the box sized from its corner; each corner then
			// anchored anew in the cell its point falls in, so the box still moves and grows with the rows and columns.
			const int number = varPropVal.GetInteger();
			if (number < 0)
				ibBackendRuntimeException::Error(_("SpreadsheetDocument: a drawing's place is counted from the sheet's top left corner - Left, Top, Width and Height cannot be negative"));
			const ibSpreadsheetDescription& desc = m_spreadsheetDoc->GetSpreadsheetDesc();
			ibRect place = DrawingPlace(desc, drawing);
			switch (m_members.GetPropData(lPropNum))
			{
			case enPropLeft:   place.m_x = number; break;
			case enPropTop:    place.m_y = number; break;
			case enPropWidth:  place.m_width = number; break;
			case enPropHeight: place.m_height = number; break;
			}
			drawing.m_from = desc.GetAnchorPoint(ibSpreadsheetAnchor{ 0, 0, place.m_y, place.m_x });
			drawing.m_to = desc.GetAnchorPoint(ibSpreadsheetAnchor{ 0, 0, place.m_y + place.m_height, place.m_x + place.m_width });
			break;
		}
		case enPropPicture:
		{
			// ⭐ THE PICTURE AND WHERE IT COMES FROM, AS A CONTROL'S IS SET — the engine's, the application's (read where
			// the application is, as a template's is), a file's (New StoragePicture): the bytes every side draws are
			// what the source is read as here.
			const ibPictureDescription& source = varPropVal.ConvertToType<ibValuePicture>()->GetPictureDesc();
			drawing.m_picture.SetPicture(source, ibBackendPicture::GetServerPicture(source, ibApplicationInstance::GetActiveMetaData()));
			break;
		}
		case enPropPictureSize:
			drawing.m_picture.m_size = varPropVal.ConvertToEnumValue<ibSpreadsheetPictureSize>();
			break;
		case enPropBackgroundColour:
			// …Undefined takes it away: the cells show through again
			drawing.m_shape.m_backgroundColour = varPropVal.GetType() == ibValueTypes::TYPE_EMPTY
				? ibColour() : varPropVal.ConvertToType<ibValueColour>()->m_colour;
			break;
		case enPropRising:
			drawing.m_shape.m_rising = varPropVal.GetBoolean();
			break;
		default:
			return false;
		}
		m_spreadsheetDoc->SetDrawing(GetIdx(), drawing);
		return true;
	}

	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override {
		const ibSpreadsheetDrawingDescription& drawing = GetDrawingOrRefuse();
		switch (m_members.GetPropData(lPropNum))
		{
		case enPropName:
			pvarPropVal = drawing.m_name;
			return true;
		case enPropType:
			pvarPropVal = ibValue::CreateEnumObject<ibValueEnumSpreadsheetDrawingType>(drawing.m_type);
			return true;
		case enPropBorder:
			pvarPropVal = new ibValueSpreadsheetDocumentBorder(drawing.m_border.m_style, drawing.m_border.m_colour, drawing.m_border.m_width);
			return true;
		case enPropLeft:
			pvarPropVal = ibValue(ibNumber(DrawingPlace(m_spreadsheetDoc->GetSpreadsheetDesc(), drawing).m_x));
			return true;
		case enPropTop:
			pvarPropVal = ibValue(ibNumber(DrawingPlace(m_spreadsheetDoc->GetSpreadsheetDesc(), drawing).m_y));
			return true;
		case enPropWidth:
			pvarPropVal = ibValue(ibNumber(DrawingPlace(m_spreadsheetDoc->GetSpreadsheetDesc(), drawing).m_width));
			return true;
		case enPropHeight:
			pvarPropVal = ibValue(ibNumber(DrawingPlace(m_spreadsheetDoc->GetSpreadsheetDesc(), drawing).m_height));
			return true;
		case enPropPicture:
			pvarPropVal = ibValue::CreateObjectValue<ibValuePicture>(drawing.m_picture.m_pictureDesc);
			return true;
		case enPropPictureSize:
			pvarPropVal = ibValue::CreateEnumObject<ibValueEnumSpreadsheetPictureSize>(drawing.m_picture.m_size);
			return true;
		case enPropBackgroundColour:
			if (drawing.m_shape.m_backgroundColour.IsOk())
				pvarPropVal = new ibValueColour(drawing.m_shape.m_backgroundColour);
			else
				pvarPropVal = ibValue();
			return true;
		case enPropRising:
			pvarPropVal = drawing.m_shape.m_rising;
			return true;
		}

		return false;
	}

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override {
		switch (m_members.GetMethodData(lMethodNum))
		{
		case enPlace:
		{
			// ⭐ OVER THE CELLS GIVEN, BOTH ENDS INCLUDED, counted from 0 as Area counts them: the box's top left corner
			// is its first cell's, its bottom right one the corner after its last cell — where the cell past it starts.
			ibSpreadsheetDrawingDescription drawing = GetDrawingOrRefuse();
			if (lSizeArray < 4)
				ibBackendRuntimeException::Error(_("SpreadsheetDocument: a drawing is placed from its first cell to its last - row, col, toRow and toCol, the last not before the first"));
			const int row = paParams[0]->GetInteger(), col = paParams[1]->GetInteger();
			const int toRow = paParams[2]->GetInteger(), toCol = paParams[3]->GetInteger();
			if (row < 0 || col < 0)
				ibBackendRuntimeException::Error(_("SpreadsheetDocument: cells are counted from 0 - a row or a column cannot be negative"));
			if (toRow < row || toCol < col)
				ibBackendRuntimeException::Error(_("SpreadsheetDocument: a drawing is placed from its first cell to its last - row, col, toRow and toCol, the last not before the first"));
			drawing.m_from = ibSpreadsheetAnchor{ row, col, 0, 0 };
			drawing.m_to = ibSpreadsheetAnchor{ toRow + 1, toCol + 1, 0, 0 };
			m_spreadsheetDoc->SetDrawing(GetIdx(), drawing);
			return true;
		}
		}

		return false;
	}

	void FillMembers(ibMemberTable& helper) const {   // bound in ctor

		helper.AppendProp(ibT("Name"), enPropName);
		helper.AppendProp(ibT("Type"), true, false, enPropType);
		helper.AppendProp(ibT("Border"), enPropBorder);
		helper.AppendProp(ibT("Left"), enPropLeft);
		helper.AppendProp(ibT("Top"), enPropTop);
		helper.AppendProp(ibT("Width"), enPropWidth);
		helper.AppendProp(ibT("Height"), enPropHeight);
		helper.AppendProc(ibT("Place"), 4, ibT("Place(number: row, number: col, number: toRow, number: toCol)"), enPlace);

		// …and its type's own, in the type's order
		const ibSpreadsheetDrawingDescription* const drawing = GetDrawing();
		if (drawing == nullptr)
			return;
		switch (drawing->m_type) {
		case ibDrawingType_Picture:
			helper.AppendProp(ibT("Picture"), enPropPicture);
			helper.AppendProp(ibT("PictureSize"), enPropPictureSize);
			break;
		case ibDrawingType_Line:
			helper.AppendProp(ibT("Rising"), enPropRising);
			break;
		case ibDrawingType_Rectangle:
			helper.AppendProp(ibT("BackgroundColour"), enPropBackgroundColour);
			break;
		}
	}

	// The sheet it is in and its place in the drawing order now — what the sheet's drawings find it by; ibNOT_FOUND: the
	// sheet has it no more (deleted, or the sheet cleared).
	const std::shared_ptr<ibSpreadsheetObject>& GetSpreadsheetDocument() const { return m_spreadsheetDoc; }
	int GetIdx() const {
		if (m_spreadsheetDoc == nullptr)
			return ibNOT_FOUND;
		const ibSpreadsheetDescription& desc = m_spreadsheetDoc->GetSpreadsheetDesc();
		for (int idx = 0; idx < desc.GetDrawingCount(); idx++) {
			if (desc.GetDrawingByIdx(idx)->m_key == m_key)
				return idx;
		}
		return ibNOT_FOUND;
	}

private:

	// The drawing as the sheet has it now — none: the sheet has it no more.
	const ibSpreadsheetDrawingDescription* GetDrawing() const {
		const int idx = GetIdx();
		return idx != ibNOT_FOUND ? m_spreadsheetDoc->GetSpreadsheetDesc().GetDrawingByIdx(idx) : nullptr;
	}
	const ibSpreadsheetDrawingDescription& GetDrawingOrRefuse() const {
		const ibSpreadsheetDrawingDescription* const drawing = GetDrawing();
		if (drawing == nullptr)
			ibBackendRuntimeException::Error(_("SpreadsheetDocument: the drawing is no longer in the sheet"));
		return *drawing;
	}

	std::shared_ptr<ibSpreadsheetObject> m_spreadsheetDoc;
	int m_key = 0;   // the sheet's key of it; 0 — none, never given
};

// The methods — the type's, one table for every sheet's drawings; the drawings' names are each sheet's, answered by the
// collection itself (FindProp).
static void ibValueSpreadsheetDocumentDrawingCollection_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendFunc(ibT("Add"), 1, ibT("Add(SpreadsheetDrawingType: type)"));
	helper.AppendFunc(ibT("Count"), ibT("Count()"));
	helper.AppendFunc(ibT("Get"), 1, ibT("Get(number | string | SpreadsheetDrawing: drawing)"));
	helper.AppendFunc(ibT("Index"), 1, ibT("Index(SpreadsheetDrawing: drawing) : number"));
	helper.AppendProc(ibT("Delete"), 1, ibT("Delete(number | string | SpreadsheetDrawing: drawing)"));
	helper.AppendProc(ibT("Clear"), ibT("Clear()"));
}

// ⭐ THE SHEET'S DRAWINGS, AS A SCRIPT REACHES THEM (SpreadsheetDocument.Drawings) — in the drawing order, walked by
// For Each and taken by [number], and each named one a property by its name. One added is placed on the first cell till
// Place puts it elsewhere and named D and the first number no other is called by (ibSpreadsheetDescription::
// AddDrawing), as one inserted in the editor is; one is found by its number, from 0, by its name, case aside, or as
// itself. Every change goes through the sheet's verbs, which tell what shows it.
class ibValueSpreadsheetDocumentDrawingCollection :
	public ibValueStaticMembers<&ibValueSpreadsheetDocumentDrawingCollection_BindNames> {
	public:

	enum
	{
		enAdd,
		enCount,
		enGet,
		enIndex,
		enDelete,
		enClear,
	};

	ibValueSpreadsheetDocumentDrawingCollection() :
		ibValueStaticMembers(ibValueTypes::TYPE_VALUE)
	{
		// No doc → no drawings: one made by its type's name alone, to tell what the type offers.
	}

	ibValueSpreadsheetDocumentDrawingCollection(const std::shared_ptr<ibSpreadsheetObject>& spreadsheetDoc) :
		ibValueStaticMembers(ibValueTypes::TYPE_VALUE), m_spreadsheetDoc(spreadsheetDoc)
	{
	}

	virtual bool IsEmpty() const override { return DrawingCount() == 0; }

	// ⭐ A NAMED DRAWING BY ITS NAME, read, never written. The member table carries the methods only: a property's place is
	// the drawing's number in the drawing order, answered from the sheet when asked, as a Structure answers its keys
	// (valueMap.h) — a drawing added or renamed since is reached at once, through the same value.
	virtual long GetNProps() const override { return DrawingCount(); }
	virtual long FindProp(const ibString& strPropName) const override { return FindDrawing(strPropName); }
	virtual const ibString& GetPropName(const long lPropNum) const override {
		static const ibString s_absent;
		return IsPropReadable(lPropNum) ? m_spreadsheetDoc->GetSpreadsheetDesc().GetDrawingByIdx(static_cast<int>(lPropNum))->m_name : s_absent;
	}
	virtual bool IsPropReadable(const long lPropNum) const override { return lPropNum >= 0 && lPropNum < DrawingCount(); }
	virtual bool IsPropWritable(const long lPropNum) const override { return false; }
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override { return false; }
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override {
		if (!IsPropReadable(lPropNum))
			return false;
		pvarPropVal = new ibValueSpreadsheetDocumentDrawing(m_spreadsheetDoc, static_cast<int>(lPropNum));
		return true;
	}

	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override {

		switch (lMethodNum)
		{
		case enAdd:
		{
			ibSpreadsheetDrawingDescription drawing(paParams[0]->ConvertToEnumValue<ibSpreadsheetDrawingType>());
			drawing.m_to = ibSpreadsheetAnchor{ 1, 1, 0, 0 };
			m_spreadsheetDoc->AddDrawing(drawing);
			pvarRetValue = new ibValueSpreadsheetDocumentDrawing(m_spreadsheetDoc, DrawingCount() - 1);
			return true;
		}
		case enCount:
			pvarRetValue = ibValue(ibNumber(DrawingCount()));
			return true;
		case enGet:
		{
			// …one the sheet does not hold answers Undefined, as a parameter it does not hold does
			const int idx = FindDrawing(*paParams[0]);
			if (idx != ibNOT_FOUND)
				pvarRetValue = new ibValueSpreadsheetDocumentDrawing(m_spreadsheetDoc, idx);
			else
				pvarRetValue = ibValue();
			return true;
		}
		case enIndex:
			// …its number in the drawing order, -1 for none of this sheet's
			pvarRetValue = ibValue(ibNumber(FindDrawing(*paParams[0])));
			return true;
		}

		return false;
	}

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override {

		switch (lMethodNum)
		{
		case enDelete:
			// …by its number, its name, or itself — none such takes nothing away
			m_spreadsheetDoc->DeleteDrawing(FindDrawing(*paParams[0]));
			return true;
		case enClear:
			for (int idx = DrawingCount() - 1; idx >= 0; idx--)
				m_spreadsheetDoc->DeleteDrawing(idx);
			return true;
		}

		return false;
	}

	// [number] — a drawing by its number in the drawing order, from 0, or by what else Get takes; none such is refused.
	virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue) override {
		pvarValue = TheDrawing(varKeyValue);
		return true;
	}

	// For Each — the drawings in the drawing order, as the sheet has them while it is walked.
	virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override {
		class State : public ibValueIteratorState {
		public:
			explicit State(const std::shared_ptr<ibSpreadsheetObject>& spreadsheetDoc) : m_spreadsheetDoc(spreadsheetDoc) {}
			bool MoveNext(ibValue& current) override {
				if (m_spreadsheetDoc == nullptr || m_pos >= m_spreadsheetDoc->GetSpreadsheetDesc().GetDrawingCount())
					return false;
				current = new ibValueSpreadsheetDocumentDrawing(m_spreadsheetDoc, m_pos++);
				return true;
			}
			void Reset() override { m_pos = 0; }
			long Remaining() const override {
				return m_spreadsheetDoc != nullptr ? std::max(0, m_spreadsheetDoc->GetSpreadsheetDesc().GetDrawingCount() - m_pos) : 0;
			}
			bool PeekSample(ibValue& current) const override {
				current = new ibValueSpreadsheetDocumentDrawing();
				return true;
			}
		private:
			std::shared_ptr<ibSpreadsheetObject> m_spreadsheetDoc;
			int m_pos = 0;
		};
		return std::make_shared<State>(m_spreadsheetDoc);
	}

private:

	// How many drawings the sheet has — none without a sheet.
	int DrawingCount() const { return m_spreadsheetDoc != nullptr ? m_spreadsheetDoc->GetSpreadsheetDesc().GetDrawingCount() : 0; }

	// The drawing named, as a value — none such is refused.
	ibValue TheDrawing(const ibValue& indexOrName) const {
		const int idx = FindDrawing(indexOrName);
		if (idx == ibNOT_FOUND)
			ibBackendRuntimeException::Error(_("SpreadsheetDocument: the sheet has no drawing '%s'"), indexOrName.GetString());
		return new ibValueSpreadsheetDocumentDrawing(m_spreadsheetDoc, idx);
	}

	// The drawing a script names: by its number in the drawing order, from 0, by its name, case aside, or itself, one
	// of this sheet's — ibNOT_FOUND for none such; anything else is a mistake said as one.
	int FindDrawing(const ibValue& indexOrName) const {
		// …asked whether it is a drawing with the probe, not ConvertToType: that one refuses a number or a name
		ibValueSpreadsheetDocumentDrawing* drawing = nullptr;
		if (indexOrName.ConvertToValue(drawing))
			return drawing->GetSpreadsheetDocument() == m_spreadsheetDoc ? drawing->GetIdx() : ibNOT_FOUND;
		if (indexOrName.GetType() == ibValueTypes::TYPE_NUMBER) {
			const int idx = indexOrName.GetInteger();
			return idx >= 0 && idx < DrawingCount() ? idx : ibNOT_FOUND;
		}
		if (indexOrName.GetType() != ibValueTypes::TYPE_STRING)
			ibBackendRuntimeException::Error(_("SpreadsheetDocument: a drawing is found by its number or its name, not by a value of the type '%s'"),
				indexOrName.GetClassName());
		return FindDrawing(indexOrName.GetString());
	}

	// …by its name, case aside: the first so called.
	int FindDrawing(const ibString& name) const {
		for (int idx = 0; idx < DrawingCount(); idx++) {
			if (m_spreadsheetDoc->GetSpreadsheetDesc().GetDrawingByIdx(idx)->m_name.IsSameAs(name, false))
				return idx;
		}
		return ibNOT_FOUND;
	}

	std::shared_ptr<ibSpreadsheetObject> m_spreadsheetDoc;
};

// ⭐ A SHEET'S NAMED PLACES (SpreadsheetDocument.Areas) — its row areas by their labels, each where it lies
// (SpreadsheetAreaRange), and its named drawings by their names, each the drawing itself: a print form's logo is reached
// by name as its header is. A name an area has stays the area's; a drawing so named is reached through Drawings.
ibValueSpreadsheetDocumentAreaCollection::ibValueSpreadsheetDocumentAreaCollection(const std::shared_ptr<ibSpreadsheetObject>& spreadsheetDoc) :
	ibValueStructure(true), m_spreadsheetDoc(spreadsheetDoc)
{
	const ibSpreadsheetDescription& desc = spreadsheetDoc->GetSpreadsheetDesc();
	for (int idx = 0; idx < desc.GetAreaNumberRows(); idx++) {
		const ibSpreadsheetAreaDescription* area = desc.GetRowAreaByIdx(idx);
		if (area == nullptr)
			continue;
		ibValueStructure::Insert(area->m_label,
			new ibValueSpreadsheetDocumentRange(area->m_label, area->m_start, area->m_end));
	}
	for (int idx = 0; idx < desc.GetDrawingCount(); idx++) {
		const ibString& name = desc.GetDrawingByIdx(idx)->m_name;
		ibValue taken;
		if (name.IsEmpty() || ibValueStructure::Property(name, taken))
			continue;
		ibValueStructure::Insert(name, new ibValueSpreadsheetDocumentDrawing(m_spreadsheetDoc, idx));
	}
}


#pragma endregion



enum
{
	eFixedLeft,
	eFixedTop,
	eTableHeight,
	eTableWidth,
	eAreas,
	eParameters,
	eReadOnly,
	ePrinterName,
	eLanguageCode,
	eGridLines,
	eHeaders,
	eDrawings,
	ePageSize,
	ePageWidth,
	ePageHeight,
	ePageOrientation,
	eLeftMargin,
	eTopMargin,
	eRightMargin,
	eBottomMargin,
	ePrintScale,
	ePrintScalePercent,
	ePrintParametersKey,
};

enum
{
	eArea,
	eRange,
	ePutVerticalPageBreak,
	ePutHorizontalPageBreak,
	eGetArea,
	eClear,
	ePrint,
	eShow,
	ePut,
	eJoin,
	eBeginRowGroup,
	eEndRowGroup,
	eBeginColGroup,
	eEndColGroup,
	eWrite,
};

void ibValueSpreadsheetDocument_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	//freeze row/col
	helper.AppendProp(ibT("FixedLeft"), eFixedLeft);
	helper.AppendProp(ibT("FixedTop"), eFixedTop);
	// how far it is filled, in rows and columns
	helper.AppendProp(ibT("TableHeight"), true, false, eTableHeight);
	helper.AppendProp(ibT("TableWidth"), true, false, eTableWidth);
	helper.AppendProp(ibT("Areas"), eAreas);
	helper.AppendProp(ibT("Parameters"), eParameters);
	helper.AppendProp(ibT("ReadOnly"), eReadOnly);
	helper.AppendProp(ibT("PrinterName"), ePrinterName);
	helper.AppendProp(ibT("LanguageCode"), eLanguageCode);
	// how the sheet is shown on its own — Show()'s tab draws it as its printout is drawn where both are off
	helper.AppendProp(ibT("GridLines"), eGridLines);
	helper.AppendProp(ibT("Headers"), eHeaders);
	// the drawings over its cells (SpreadsheetDrawingCollection)
	helper.AppendProp(ibT("Drawings"), eDrawings);
	// how it goes on paper — the printout's and the PDF's (ibPrintParameters); the page by its name (A4…,
	// Custom) or its numbers, those and the margins in millimetres
	helper.AppendProp(ibT("PageSize"), ePageSize);
	helper.AppendProp(ibT("PageWidth"), ePageWidth);
	helper.AppendProp(ibT("PageHeight"), ePageHeight);
	helper.AppendProp(ibT("PageOrientation"), ePageOrientation);
	helper.AppendProp(ibT("LeftMargin"), eLeftMargin);
	helper.AppendProp(ibT("TopMargin"), eTopMargin);
	helper.AppendProp(ibT("RightMargin"), eRightMargin);
	helper.AppendProp(ibT("BottomMargin"), eBottomMargin);
	helper.AppendProp(ibT("PrintScale"), ePrintScale);
	helper.AppendProp(ibT("PrintScalePercent"), ePrintScalePercent);
	// the name a person's print settings are kept under: set, they come back - what was set before it is a default
	helper.AppendProp(ibT("PrintParametersKey"), ePrintParametersKey);

	// 🛑 THE SIGNATURE SAID `string` AND THE BODY READS `GetInteger()`. A caller following the
	// published shape passed cell names and got row 0 of column 0 — the one cell that always
	// exists, so it answered rather than refusing. Says what it takes now: cells by their numbers,
	// or by a name, which is read as one.
	helper.AppendFunc(ibT("Area"), 4, ibT("Area(number: row, number: col = 0, number: toRow = row, number: toCol = col) | Area(string: name)"));
	helper.AppendFunc(ibT("Range"), 2, ibT("Range(number: row start, number: row end, number: col start = -1, number: col end = -1)"));
	helper.AppendProc(ibT("PutVerticalPageBreak"), ibT("PutVerticalPageBreak()"));
	helper.AppendProc(ibT("PutHorizontalPageBreak"), ibT("PutHorizontalPageBreak()"));
	helper.AppendFunc(ibT("GetArea"), 1, ibT("GetArea(string: label)"));
	helper.AppendProc(ibT("Clear"), ibT("Clear()"));
	helper.AppendProc(ibT("Print"), 1, ibT("Print(bool: showPrintDlg = true)"));
	helper.AppendProc(ibT("Show"), 1, ibT("Show(string: title)"));
	helper.AppendProc(ibT("Put"), 2, ibT("Put(spreadsheetDocument: table, number: groupLevel = 0)"));
	helper.AppendProc(ibT("Join"), 2, ibT("Join(spreadsheetDocument: table, number: groupLevel = 0)"));
	helper.AppendProc(ibT("BeginRowGroup"), ibT("BeginRowGroup()"));
	helper.AppendProc(ibT("EndRowGroup"), ibT("EndRowGroup()"));
	helper.AppendProc(ibT("BeginColGroup"), ibT("BeginColGroup()"));
	helper.AppendProc(ibT("EndColGroup"), ibT("EndColGroup()"));
	helper.AppendProc(ibT("Write"), 1, ibT("Write(fileName : string)"));
}


bool ibValueSpreadsheetDocument::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	switch (lPropNum)
	{
	case eFixedLeft:
		m_spreadsheetDoc->SetColFreeze(varPropVal.GetInteger());
		return true;
	case eFixedTop:
		m_spreadsheetDoc->SetRowFreeze(varPropVal.GetInteger());
		return true;
	case eTableHeight:
	case eTableWidth:
	case eAreas:
		return false;
	case eParameters:
		return false;
	case eReadOnly:
		m_spreadsheetDoc->EnableEditing(!varPropVal.GetBoolean());
		return true;
	case ePrinterName:
		m_spreadsheetDoc->SetPrinterName(varPropVal.GetString());
		return true;
	case eLanguageCode:
		m_spreadsheetDoc->SetLangCode(varPropVal.GetString());
		return true;
	case eGridLines:
		m_spreadsheetDoc->EnableGridLines(varPropVal.GetBoolean());
		return true;
	case eHeaders:
		m_spreadsheetDoc->EnableHeaders(varPropVal.GetBoolean());
		return true;
	case eDrawings:
		return false;
	case ePageSize:
	case ePageWidth:
	case ePageHeight:
	case ePageOrientation:
	case eLeftMargin:
	case eTopMargin:
	case eRightMargin:
	case eBottomMargin:
	case ePrintScale:
	case ePrintScalePercent: {
		ibPrintParameters paper = m_spreadsheetDoc->GetPrintParameters();
		const auto margin = [&varPropVal]() {
			const int millimetres = varPropVal.GetInteger();
			if (millimetres < 0)
				ibBackendRuntimeException::Error(_("SpreadsheetDocument: a margin is a number of millimetres, not %d"), millimetres);
			return millimetres;
		};
		const auto side = [&varPropVal]() {
			const int millimetres = varPropVal.GetInteger();
			if (millimetres < 1)
				ibBackendRuntimeException::Error(_("SpreadsheetDocument: a page's side is a number of millimetres, not %d"), millimetres);
			return millimetres;
		};
		switch (lPropNum) {
		case ePageSize:
			if (!paper.SetPageSize(varPropVal.GetString())) {
				ibString known;
				for (const ibPageSize& size : g_pageSizes)
					known += ibString(size.m_name) + ibT(", ");
				known += g_customPageSize;
				ibBackendRuntimeException::Error(_("SpreadsheetDocument: the page size '%s' is not known - it is one of %s"),
					varPropVal.GetString(), known);
			}
			break;
		case ePageWidth: paper.m_pageWidth = side(); break;
		case ePageHeight: paper.m_pageHeight = side(); break;
		case ePageOrientation: paper.m_orientation = varPropVal.ConvertToEnumValue<ibPageOrientation>(); break;
		case eLeftMargin: paper.m_marginLeft = margin(); break;
		case eTopMargin: paper.m_marginTop = margin(); break;
		case eRightMargin: paper.m_marginRight = margin(); break;
		case eBottomMargin: paper.m_marginBottom = margin(); break;
		case ePrintScale: paper.m_scale = varPropVal.ConvertToEnumValue<ibPrintScale>(); break;
		case ePrintScalePercent:
			paper.m_scalePercent = varPropVal.GetInteger();
			if (paper.m_scalePercent < g_scalePercentMin || paper.m_scalePercent > g_scalePercentMax)
				ibBackendRuntimeException::Error(_("SpreadsheetDocument: PrintScalePercent takes %d to %d, not %d"),
					g_scalePercentMin, g_scalePercentMax, paper.m_scalePercent);
			break;
		}
		m_spreadsheetDoc->SetPrintParameters(paper);
		return true;
	}
	case ePrintParametersKey:
		// the settings kept under the name come back over what was set before it - nothing kept, it stays as it is
		m_spreadsheetDoc->SetPrintParametersKey(varPropVal.GetString());
		ibRestorePrintSettings(*m_spreadsheetDoc);
		return true;
	}

	return false;
}

bool ibValueSpreadsheetDocument::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum)
	{
	case eFixedLeft:
		pvarPropVal = m_spreadsheetDoc->GetColFreeze();
		return true;
	case eFixedTop:
		pvarPropVal = m_spreadsheetDoc->GetRowFreeze();
		return true;
	case eTableHeight:
		pvarPropVal = m_spreadsheetDoc->GetNumberRows();
		return true;
	case eTableWidth:
		pvarPropVal = m_spreadsheetDoc->GetNumberCols();
		return true;
	case eAreas:
		pvarPropVal = new ibValueSpreadsheetDocumentAreaCollection(m_spreadsheetDoc);
		return true;
	case eParameters:
		pvarPropVal = new ibValueSpreadsheetDocumentParameterCollection(m_spreadsheetDoc);
		return true;
	case eReadOnly:
		pvarPropVal = !m_spreadsheetDoc->IsEditable();
		return true;
	case ePrinterName:
		pvarPropVal = m_spreadsheetDoc->GetPrinterName();
		return true;
	case eLanguageCode:
		pvarPropVal = m_spreadsheetDoc->GetLangCode();
		return true;
	case eGridLines:
		pvarPropVal = m_spreadsheetDoc->GridLinesEnabled();
		return true;
	case eHeaders:
		pvarPropVal = m_spreadsheetDoc->HeadersEnabled();
		return true;
	case eDrawings:
		pvarPropVal = new ibValueSpreadsheetDocumentDrawingCollection(m_spreadsheetDoc);
		return true;
	case ePageSize:
		pvarPropVal = m_spreadsheetDoc->GetPrintParameters().GetPageSize();
		return true;
	case ePageWidth:
		pvarPropVal = m_spreadsheetDoc->GetPrintParameters().m_pageWidth;
		return true;
	case ePageHeight:
		pvarPropVal = m_spreadsheetDoc->GetPrintParameters().m_pageHeight;
		return true;
	case ePageOrientation:
		pvarPropVal = ibValue::CreateEnumObject<ibValueEnumSpreadsheetPageOrientation>(m_spreadsheetDoc->GetPrintParameters().m_orientation);
		return true;
	case eLeftMargin:
		pvarPropVal = m_spreadsheetDoc->GetPrintParameters().m_marginLeft;
		return true;
	case eTopMargin:
		pvarPropVal = m_spreadsheetDoc->GetPrintParameters().m_marginTop;
		return true;
	case eRightMargin:
		pvarPropVal = m_spreadsheetDoc->GetPrintParameters().m_marginRight;
		return true;
	case eBottomMargin:
		pvarPropVal = m_spreadsheetDoc->GetPrintParameters().m_marginBottom;
		return true;
	case ePrintScale:
		pvarPropVal = ibValue::CreateEnumObject<ibValueEnumSpreadsheetPrintScale>(m_spreadsheetDoc->GetPrintParameters().m_scale);
		return true;
	case ePrintScalePercent:
		pvarPropVal = m_spreadsheetDoc->GetPrintParameters().m_scalePercent;
		return true;
	case ePrintParametersKey:
		pvarPropVal = m_spreadsheetDoc->GetPrintParametersKey();
		return true;
	}

	return false;
}

#include "core/stringTokenizer.h"
#include "core/spreadsheet/sheetFormat.h"   // ibSheetFormatFor — the format a file's name means

// ⭐ THE SHEET AS IT IS SHOWN AND PRINTED — each cell's text as the document gives it (GetShownValue): a parameter by
// its value, a template filled in, a caption in the document's language, as the client's fetch sends it
// (ibFetchSpreadsheet). A sheet put together area by area holds that text already (PutArea); a template area written
// as it is would otherwise put its parameters' names into the file. The document itself is not changed.
static ibSpreadsheetDescription ShownDescription(const ibSpreadsheetObject& document)
{
	ibSpreadsheetDescription shown = document.GetSpreadsheetDesc();
	for (int idx = 0; idx < shown.GetCellCount(); idx++) {
		const ibSpreadsheetCellDescription* const stored = shown.GetCellByIdx(idx);
		ibString text;
		if (!document.GetShownValue(*stored, text))
			continue;
		ibSpreadsheetCellDescription* const cell = shown.GetOrCreateCell(stored->m_row, stored->m_col);
		cell->m_value = text;
		cell->m_fillSetType = ibSpreadsheetFillType::ibSpreadsheetFillType_StrText;
	}
	return shown;
}

// ⭐ AN ADDRESS IN R1C1 — "R2C5" a cell, "R2C2:R3C5" the cells from one to another, "R2" and "R2:R4" whole rows, "C4"
// and "C4:C5" whole columns, R and C in either case: counted from 1 as R1C1 is written, read here as Area counts, from 0,
// a whole side running to the sheet's end (ibNOT_FOUND). False: no such address, or its last cell before its first.
static bool ReadAddress(const ibString& address, int& row, int& col, int& toRow, int& toCol)
{
	// …one end: R and its number, C and its number, or both, R first — what it has not is ibNOT_FOUND
	const auto readEnd = [](std::u16string_view text, int& endRow, int& endCol) {
		const auto readLine = [&text](ibChar letter, int& line) {
			line = ibNOT_FOUND;
			if (text.empty() || (text.front() != letter && text.front() != letter + (ibT('a') - ibT('A'))))
				return true;
			text.remove_prefix(1);
			int number = 0;
			for (int digits = 0; digits < 9 && !text.empty() && text.front() >= ibT('0') && text.front() <= ibT('9'); digits++) {
				number = number * 10 + (text.front() - ibT('0'));
				text.remove_prefix(1);
			}
			if (number < 1)
				return false;   // a letter with no number, or 0
			line = number - 1;
			return true;
		};
		return readLine(ibT('R'), endRow) && readLine(ibT('C'), endCol) && text.empty()
			&& (endRow != ibNOT_FOUND || endCol != ibNOT_FOUND);
	};

	const std::u16string_view text(address.c_str(), address.length());
	const size_t colon = text.find(ibT(':'));
	int lastRow = ibNOT_FOUND, lastCol = ibNOT_FOUND;
	if (!readEnd(text.substr(0, colon), row, col))
		return false;
	if (colon == std::u16string_view::npos)
		lastRow = row, lastCol = col;
	else if (!readEnd(text.substr(colon + 1), lastRow, lastCol)
		|| (row == ibNOT_FOUND) != (lastRow == ibNOT_FOUND) || (col == ibNOT_FOUND) != (lastCol == ibNOT_FOUND))
		return false;   // a second colon, or two ends of different kinds: "R2:C4"
	if (lastRow < row || lastCol < col)
		return false;

	// …a whole side runs from the sheet's first line to its end
	toRow = row != ibNOT_FOUND ? lastRow : ibNOT_FOUND;
	toCol = col != ibNOT_FOUND ? lastCol : ibNOT_FOUND;
	row = std::max(row, 0);
	col = std::max(col, 0);
	return true;
}

bool ibValueSpreadsheetDocument::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	// ⭐ AN AREA CARRIES ITS TEMPLATE'S LANGUAGE — `Template.LanguageCode`, set once before the areas are taken, as the
	// help says. An area is a document of its own, made from the template's description, and the language — the
	// template's, not its description's — was left behind: setting it on the template changed nothing.
	const auto area = [this](const ibSpreadsheetDescription& spreadsheetDesc) {
		ibValueSpreadsheetDocument* valueArea = new ibValueSpreadsheetDocument(spreadsheetDesc);
		valueArea->GetSpreadsheetDocument()->SetLangCode(m_spreadsheetDoc->GetLangCode());
		return valueArea;
	};

	if (lMethodNum == eArea) {

		// ⭐ CELLS BY THEIR NAME — an area of rows, the whole width; an area of columns, the whole height; "Rows|Columns"
		// where the two cross, "Rows|" the rows as GetArea takes it; a drawing, itself (Drawings.<name>); else an
		// address in R1C1. An area's name is looked for first, as Areas has it.
		if (paParams[0]->GetType() == ibValueTypes::TYPE_STRING) {
			const ibString name = paParams[0]->GetString();
			const ibSpreadsheetDescription& desc = m_spreadsheetDoc->GetSpreadsheetDesc();
			const size_t bar = name.find(ibT('|'));
			const ibSpreadsheetAreaDescription* rows = nullptr;
			const ibSpreadsheetAreaDescription* cols = nullptr;
			bool named = false;
			if (bar == ibString::npos) {
				rows = desc.GetRowAreaByName(name);
				cols = rows == nullptr ? desc.GetColAreaByName(name) : nullptr;
				named = rows != nullptr || cols != nullptr;
			}
			else {
				const ibString colsName = name.Mid(bar + 1);
				rows = desc.GetRowAreaByName(name.Left(bar));
				cols = !colsName.IsEmpty() ? desc.GetColAreaByName(colsName) : nullptr;
				named = rows != nullptr && (colsName.IsEmpty() || cols != nullptr);
			}
			if (named) {
				pvarRetValue = new ibValueSpreadsheetDocumentArea(m_spreadsheetDoc,
					rows != nullptr ? static_cast<int>(rows->m_start) : 0, cols != nullptr ? static_cast<int>(cols->m_start) : 0,
					rows != nullptr ? static_cast<int>(rows->m_end) : ibNOT_FOUND, cols != nullptr ? static_cast<int>(cols->m_end) : ibNOT_FOUND);
				return true;
			}

			const ibValuePtr<ibValueSpreadsheetDocumentDrawingCollection> drawings(new ibValueSpreadsheetDocumentDrawingCollection(m_spreadsheetDoc));
			const long drawing = drawings->FindProp(name);
			if (drawing != ibNOT_FOUND)
				return drawings->GetPropVal(drawing, pvarRetValue);

			int row, col, toRow, toCol;
			if (!ReadAddress(name, row, col, toRow, toCol))
				ibBackendRuntimeException::Error(_("SpreadsheetDocument: the sheet has no area or drawing '%s', and it is no address of cells in R1C1 - R2C5, R2C2:R3C5, R2, R2:R4, C4 or C4:C5, the last not before the first"),
					name);
			pvarRetValue = new ibValueSpreadsheetDocumentArea(m_spreadsheetDoc, row, col, toRow, toCol);
			return true;
		}

		// ⭐ CELLS, WHEREVER THEY ARE — from the first to the last, both included; one cell when no last is given. A
		// document has no edge: a cell past what is filled in reads empty and takes what is written into it (the
		// description makes it on the first write). This answered only for cells that already existed and said
		// nothing for the rest — and "nothing" was the previous call's value: reading a composed report cell by cell
		// repeated its last figure past the table's end (2026-09-28).
		const int row = paParams[0]->GetInteger();
		const int col = lSizeArray > 1 ? paParams[1]->GetInteger() : 0;
		const int toRow = lSizeArray > 2 ? paParams[2]->GetInteger() : row;
		const int toCol = lSizeArray > 3 ? paParams[3]->GetInteger() : col;
		if (row < 0 || col < 0)
			ibBackendRuntimeException::Error(_("SpreadsheetDocument: cells are counted from 0 - a row or a column cannot be negative"));
		if (toRow < row || toCol < col)
			ibBackendRuntimeException::Error(_("SpreadsheetDocument: an area is taken from its first cell to its last - row, col, toRow and toCol, the last not before the first"));
		pvarRetValue = new ibValueSpreadsheetDocumentArea(m_spreadsheetDoc, row, col, toRow, toCol);
		return true;
	}
	else if (lMethodNum == eRange) {

		// ⭐ A REGION, WHEREVER IT IS — past what is filled in it holds nothing, so an end beyond the content is
		// the content's own end (no empty cells made for it), and the answer is always a document. Two refusals
		// stood here, heard by nobody (the return slot kept the call before), and the second checked the row END
		// against the number of COLUMNS.
		const int rowEnd = std::min(paParams[1]->GetInteger(), m_spreadsheetDoc->GetNumberRows());
		const int colEnd = lSizeArray > 3 ? std::min(paParams[3]->GetInteger(), m_spreadsheetDoc->GetNumberCols()) : -1;
		pvarRetValue = area(m_spreadsheetDoc->GetArea(
			paParams[0]->GetInteger(), rowEnd, lSizeArray > 2 ? paParams[2]->GetInteger() : -1, colEnd));

		return true;
	}
	else if (lMethodNum == eGetArea) {

		// "Rows|Columns" in one string, or the two names apart — one pair, one road.
		ibString rowName, colName;
		if (lSizeArray == 1) {
			ibStringTokenizer tkn(paParams[0]->GetString(), ibT("|"));
			rowName = tkn.GetNextToken();
			colName = tkn.GetNextToken();
		}
		else {
			rowName = paParams[0]->GetString();
			colName = lSizeArray > 1 ? paParams[1]->GetString() : ibString();
		}

		// 🛑 THE COLUMN HALF WAS LOOKED FOR AMONG THE ROWS. Both tokens of "Row|Column" went to
		// GetRowAreaByName, so the column block was never found — `c` came back null, the call
		// fell through to the whole row, and the intersection quietly produced a band the full
		// width of the blank instead of one column of it. GetColAreaByName has been sitting beside
		// its twin all along (spreadsheetDescription.h).
		const ibSpreadsheetAreaDescription* r = m_spreadsheetDoc->GetSpreadsheetDesc().GetRowAreaByName(rowName);
		const ibSpreadsheetAreaDescription* c = m_spreadsheetDoc->GetSpreadsheetDesc().GetColAreaByName(colName);

		// ⭐ A NAME THE TEMPLATE DOES NOT HAVE IS REFUSED, IN EITHER HALF (#729): a missing row area answered Undefined
		// and the error came later as "not an aggregate object"; a missing column block gave the whole row band — a
		// legal area, so a routine asking "is there a block X" by trying it printed the row twice. A column block alone
		// ("|Money") is an area too, as tall as the content (GetAreaByName).
		if (!colName.IsEmpty() && c == nullptr)
			ibBackendRuntimeException::Error(_("SpreadsheetDocument: the template has no column area '%s'"), colName);
		if (r == nullptr && (c == nullptr || !rowName.IsEmpty()))
			ibBackendRuntimeException::Error(_("SpreadsheetDocument: the template has no area '%s'"), rowName);

		pvarRetValue = area(m_spreadsheetDoc->GetAreaByName(r != nullptr ? r->m_label : ibString(), c != nullptr ? c->m_label : ibString()));
		return true;
	}

	return false;
}

bool ibValueSpreadsheetDocument::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	// ⭐ THE NEXT PAGE STARTS WHERE THE NEXT AREA WILL: the sheet's end is stood on that row, and PutArea keeps it a
	// break when it moves the end past it. Added as a break beside the end, it was the list's maximum — the end —
	// and the next area's end was written over it: the break was lost, and the end it had been stood beside stayed in
	// the list as a break one row early.
	if (lMethodNum == ePutHorizontalPageBreak) {
		m_spreadsheetDoc->SetRowBrake(m_spreadsheetDoc->GetNumberRows());
		return true;
	}
	else if (lMethodNum == ePutVerticalPageBreak) {
		m_spreadsheetDoc->SetColBrake(m_spreadsheetDoc->GetNumberCols());
		return true;
	}
	else if (lMethodNum == eClear) {
		m_spreadsheetDoc->ClearSpreadsheet();
		return true;
	}
	else if (lMethodNum == ePrint) {
		// Done either way: what the window answers — printed, or the person cancelled — is theirs, not a failed call.
		if (auto* frame = ibSession::CurrentFrame()) {
			frame->PrintSpreadsheetDocument(m_spreadsheetDoc, lSizeArray > 0 ? paParams[0]->GetBoolean() : true);
			return true;
		}
		// SAME RULE AS EVERY OTHER FRAMELESS REFUSAL, so it is the same TYPE: printing needs a
		// window, and a process without one is a process this code cannot run in. Raised as a core
		// exception it was indistinguishable from any other engine failure.
		ibBackendFormException::Error(_("printing a spreadsheet"));
		return false;
	}
	else if (lMethodNum == eShow) {
		if (auto* frame = ibSession::CurrentFrame()) {
			frame->ShowSpreadsheetDocument(paParams[0]->GetString(), m_spreadsheetDoc);
			return true;
		}
		ibBackendFormException::Error(_("showing a spreadsheet"));
		return false;
	}
	else if (lMethodNum == ePut) {
		ibValuePtr<ibValueSpreadsheetDocument> valueSpreadsheet(
			paParams[0]->ConvertToType<ibValueSpreadsheetDocument>());
		const unsigned int groupLevel = (lSizeArray > 1)
			? (unsigned int)std::max(0, paParams[1]->GetInteger()) : 0u;
		if (valueSpreadsheet)
			m_spreadsheetDoc->PutArea(valueSpreadsheet->GetSpreadsheetDocument(), groupLevel,
				ibBackendLocalization::GetUserLanguage());
		return true;
	}
	else if (lMethodNum == eJoin) {
		ibValuePtr<ibValueSpreadsheetDocument> valueSpreadsheet(
			paParams[0]->ConvertToType<ibValueSpreadsheetDocument>());
		const unsigned int groupLevel = (lSizeArray > 1)
			? (unsigned int)std::max(0, paParams[1]->GetInteger()) : 0u;
		if (valueSpreadsheet)
			m_spreadsheetDoc->JoinArea(valueSpreadsheet->GetSpreadsheetDocument(), groupLevel,
				ibBackendLocalization::GetUserLanguage());
		return true;
	}
	else if (lMethodNum == eWrite) {
		// THE FORMAT IS THE NAME'S — the registry the client's Save as asks (core/spreadsheet/sheetFormat.h), so a format
		// registered later is written with no change here. A name no format writes, and a write that did not finish, are
		// refusals naming the file: a script told nothing would mail an empty attachment.
		const ibString fileName = paParams[0]->GetString();
		const ibSheetFormat* const format = ibSheetFormatFor(fileName);
		if (format == nullptr || !format->CanWrite())
			ibBackendRuntimeException::Error(_("SpreadsheetDocument: no format writes the file '%s'"), fileName);
		// …and as it goes on paper: what the document says of that (GetPrintParameters) is not in its sheet
		ibSpreadsheetObject shown(ShownDescription(*m_spreadsheetDoc));
		shown.SetPrintParameters(m_spreadsheetDoc->GetPrintParameters());
		if (!format->WriteFile(fileName, shown))
			ibBackendRuntimeException::Error(_("SpreadsheetDocument: writing to the file '%s' failed"), fileName);
		return true;
	}
	else if (lMethodNum == eBeginRowGroup) { m_spreadsheetDoc->BeginRowGroup(); return true; }
	else if (lMethodNum == eEndRowGroup)   { m_spreadsheetDoc->EndRowGroup();   return true; }
	else if (lMethodNum == eBeginColGroup) { m_spreadsheetDoc->BeginColGroup(); return true; }
	else if (lMethodNum == eEndColGroup)   { m_spreadsheetDoc->EndColGroup();   return true; }

	return false;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueSpreadsheetDocument, "SpreadsheetDocument", g_valueSpreadsheetCLSID);
SYSTEM_TYPE_REGISTER(ibValueSpreadsheetDocumentRange, "SpreadsheetAreaRange", system_to_clsid("SY_SPPRA"));
SYSTEM_TYPE_REGISTER(ibValueSpreadsheetDocumentAreaCollection, "SpreadsheetAreaCollection", g_valueSpreadsheetAreaCollectionCLSID);
SYSTEM_TYPE_REGISTER(ibValueSpreadsheetDocumentParameterCollection, "SpreadsheetParameterCollection", system_to_clsid("SY_SPPRM"));
SYSTEM_TYPE_REGISTER(ibValueSpreadsheetDocumentDrawingCollection, "SpreadsheetDrawingCollection", system_to_clsid("SY_SPDRC"));
SYSTEM_TYPE_REGISTER(ibValueSpreadsheetDocumentDrawing, "SpreadsheetDrawing", system_to_clsid("SY_SPDRW"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetOrient, "SpreadsheetOrient", enum_to_clsid("EN_SORNT"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetHorizontalAlignment, "SpreadsheetHorizontalAlignment", enum_to_clsid("EN_SHOAL"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetVerticalAlignment, "SpreadsheetVerticalAlignment", enum_to_clsid("EN_SVEAL"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetBorder, "SpreadsheetBorder", enum_to_clsid("EN_SBORD"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetFitMode, "SpreadsheetFitMode", enum_to_clsid("EN_SFTMD"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetFillType, "SpreadsheetTemplate", enum_to_clsid("EN_SFTMP"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetDrawingType, "SpreadsheetDrawingType", enum_to_clsid("EN_SDRTP"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetPictureSize, "SpreadsheetPictureSize", enum_to_clsid("EN_SPCSZ"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetPageOrientation, "SpreadsheetPageOrientation", enum_to_clsid("EN_SPGOR"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetPrintScale, "SpreadsheetPrintScale", enum_to_clsid("EN_SPRSC"));

