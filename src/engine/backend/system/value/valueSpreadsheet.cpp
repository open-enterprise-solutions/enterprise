#include "valueSpreadsheet.h"
#include "backend/backend_mainFrame.h"
#include "backend/backend_localization.h"   // the session's language — what a document naming none is read in
#include "backend/session/session.h"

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

	ibValueSpreadsheetDocumentAreaCollection(const std::shared_ptr<ibSpreadsheetObject>& spreadsheetDoc) :
		ibValueStructure(true), m_spreadsheetDoc(spreadsheetDoc)
	{
		for (int idx = 0; idx < spreadsheetDoc->GetSpreadsheetDesc().GetAreaNumberRows(); idx++) {
			const ibSpreadsheetAreaDescription* area = spreadsheetDoc->GetSpreadsheetDesc().GetRowAreaByIdx(idx);
			if (area == nullptr)
				continue;
			ibValueStructure::Insert(area->m_label,
				new ibValueSpreadsheetDocumentRange(area->m_label, area->m_start, area->m_end));
		}
	}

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
			ibMemberTable* methodHelper = paParams[0]->GetPMethods();
			if (methodHelper != nullptr) {
				const long lSelfProps = GetPMethods()->GetNProps();
				for (int lPropPos = 0; lPropPos < lSelfProps; lPropPos++) {
					if (lPropPos >= methodHelper->GetNProps())
						continue;
					const ibString& strPropName = methodHelper ->GetPropName(lPropPos);
					long lPropNum = methodHelper->FindProp(strPropName);
					if (lPropNum == ibNOT_FOUND)
						continue;
					ibValue pvarRetValue;
					paParams[0]->GetPropVal(lPropNum, pvarRetValue);
					m_spreadsheetDoc->SetParameter(strPropName, pvarRetValue);
				}
				return true;
			}
			return false;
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

			if (!cell->IsEmptyParameter()) arrParameter.insert(cell->m_detailsParameter);
		}

		for (const auto& p : arrParameter) helper.AppendProp(p);
	}

private:

	std::shared_ptr<ibSpreadsheetObject> m_spreadsheetDoc;
};


#pragma endregion



enum
{
	eFixedLeft,
	eFixedTop,
	eAreas,
	eParameters,
	eReadOnly,
	ePrinterName,
	eLanguageCode,
	eGridLines,
	eHeaders,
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
	helper.AppendProp(ibT("Areas"), eAreas);
	helper.AppendProp(ibT("Parameters"), eParameters);
	helper.AppendProp(ibT("ReadOnly"), eReadOnly);
	helper.AppendProp(ibT("PrinterName"), ePrinterName);
	helper.AppendProp(ibT("LanguageCode"), eLanguageCode);
	// how the sheet is shown on its own — Show()'s tab draws it as its printout is drawn where both are off
	helper.AppendProp(ibT("GridLines"), eGridLines);
	helper.AppendProp(ibT("Headers"), eHeaders);

	// 🛑 THE SIGNATURE SAID `string` AND THE BODY READS `GetInteger()`. A caller following the
	// published shape passed cell names and got row 0 of column 0 — the one cell that always
	// exists, so it answered rather than refusing. Says what it takes now: a cell, by number.
	helper.AppendFunc(ibT("Area"), 2, ibT("Area(number: row, number: col = 0)"));
	helper.AppendFunc(ibT("Range"), 2, ibT("Range(number: row start, number: row end, number: col start = -1, number: col end = -1)"));
	helper.AppendProc(ibT("PutVerticalPageBreak"), ibT("PutVerticalPageBreak()"));
	helper.AppendProc(ibT("PutHorizontalPageBreak"), ibT("PutHorizontalPageBreak()"));
	helper.AppendFunc(ibT("GetArea"), 1, ibT("GetArea(string: label)"));
	helper.AppendProc(ibT("Clear"), ibT("Clear()"));
	helper.AppendProc(ibT("Print"), ibT("Print(bool: showPrintDlg = true)"));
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
	}

	return false;
}

#include "core/stringTokenizer.h"
#include "core/spreadsheet/sheetFormat.h"   // ibSheetFormatFor — the format a file's name means
#include "backend/backend_exception.h"

// ⭐ THE SHEET AS IT IS SHOWN AND PRINTED — each cell's text as the document gives it (ComputeStringValueFromParameters):
// a parameter by its value, a template filled in, a caption in the document's language, as the client's fetch sends
// it (ibFetchSpreadsheet). A sheet put together area by area holds that text already (PutArea); a template area written
// as it is would otherwise put its parameters' names into the file. The document itself is not changed.
static ibSpreadsheetDescription ShownDescription(const ibSpreadsheetObject& document)
{
	ibSpreadsheetDescription shown = document.GetSpreadsheetDesc();
	for (int idx = 0; idx < shown.GetCellCount(); idx++) {
		const ibSpreadsheetCellDescription* const stored = shown.GetCellByIdx(idx);
		const ibString text = document.ComputeStringValueFromParameters(stored->m_value, stored->m_fillSetType);
		if (text == stored->m_value && stored->m_fillSetType == ibSpreadsheetFillType::ibSpreadsheetFillType_StrText)
			continue;
		ibSpreadsheetCellDescription* const cell = shown.GetOrCreateCell(stored->m_row, stored->m_col);
		cell->m_value = text;
		cell->m_fillSetType = ibSpreadsheetFillType::ibSpreadsheetFillType_StrText;
	}
	return shown;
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

		// ⭐ A CELL, WHEREVER IT IS — a document has no edge: a cell past what is filled in reads empty and
		// takes what is written into it (the description makes it on the first write). This answered only for
		// cells that already existed and said nothing for the rest — and "nothing" was the previous call's
		// value: reading a composed report cell by cell repeated its last figure past the table's end
		// (2026-09-28).
		const int row = paParams[0]->GetInteger();
		const int col = lSizeArray > 1 ? paParams[1]->GetInteger() : 0;
		if (row < 0 || col < 0)
			ibBackendRuntimeException::Error(_("Cells are counted from 0 - a row or a column cannot be negative"));
		pvarRetValue = new ibValueSpreadsheetDocumentArea(m_spreadsheetDoc, row, col);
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

		if (lSizeArray == 1) {

			ibStringTokenizer tkn(paParams[0]->GetString(), ibT("|"));

			// 🛑 THE COLUMN HALF WAS LOOKED FOR AMONG THE ROWS. Both tokens of "Row|Column" went to
			// GetRowAreaByName, so the column block was never found — `c` came back null, the call
			// fell through to the whole row, and the intersection quietly produced a band the full
			// width of the blank instead of one column of it.
			//
			// ⚠ AND IT COULD NOT SHOW AS AN ERROR: a wider area is a legal area. A table assembled
			// out of column blocks came out as a stack of full-width rows, which reads as a layout
			// mistake in the template rather than as this. GetColAreaByName has been sitting beside
			// its twin all along (spreadsheetDescription.h).
			const ibSpreadsheetAreaDescription* r = m_spreadsheetDoc->GetSpreadsheetDesc().GetRowAreaByName(tkn.GetNextToken());
			const ibSpreadsheetAreaDescription* c = m_spreadsheetDoc->GetSpreadsheetDesc().GetColAreaByName(tkn.GetNextToken());

			if (!r)
				return false;

			pvarRetValue = area(m_spreadsheetDoc->GetAreaByName(r->m_label, c ? c->m_label : ibT("")));
			return true;
		}

		// Same pair, same rule — see the note above: the second name is a COLUMN block.
		const ibSpreadsheetAreaDescription* r = m_spreadsheetDoc->GetSpreadsheetDesc().GetRowAreaByName(paParams[0]->GetString());
		const ibSpreadsheetAreaDescription* c = m_spreadsheetDoc->GetSpreadsheetDesc().GetColAreaByName(lSizeArray > 1 ? paParams[1]->GetString() : ibT(""));

		if (!r)
			return false;

		pvarRetValue = area(m_spreadsheetDoc->GetAreaByName(
			r->m_label, c ? c->m_label : ibT("")));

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
			frame->PrintSpreadsheetDocument(m_spreadsheetDoc, lSizeArray > 0 ? paParams[0]->GetBoolean() : false);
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
		if (!format->WriteFile(fileName, ShownDescription(*m_spreadsheetDoc)))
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
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetOrient, "SpreadsheetOrient", enum_to_clsid("EN_SORNT"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetHorizontalAlignment, "SpreadsheetHorizontalAlignment", enum_to_clsid("EN_SHOAL"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetVerticalAlignment, "SpreadsheetVerticalAlignment", enum_to_clsid("EN_SVEAL"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetBorder, "SpreadsheetBorder", enum_to_clsid("EN_SBORD"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetFitMode, "SpreadsheetFitMode", enum_to_clsid("EN_SFTMD"));
ENUM_TYPE_REGISTER(ibValueEnumSpreadsheetFillType, "SpreadsheetTemplate", enum_to_clsid("EN_SFTMP"));

