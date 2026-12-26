#include "valueSpreadsheet.h"


enum
{
	eBackgroundColour,
	eTextColour,
	eTextOrient,
	eFont,

	eAlignmentHorz,
	eAlignmentVert,

	eBorderLeft,
	eBorderRight,
	eBorderTop,
	eBorderBottom,

	eSize,
	eReadOnly,

	eValue,
	eFormat
};

void ibValueSpreadsheetDocumentArea::FillMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("BackgroundColour"));
	helper.AppendProp(ibT("TextColour"));
	helper.AppendProp(ibT("TextOrient"));
	helper.AppendProp(ibT("Font"));
	helper.AppendProp(ibT("AlignHorizontal"));
	helper.AppendProp(ibT("AlignVertical"));

	helper.AppendProp(ibT("BorderLeft"));
	helper.AppendProp(ibT("BorderRight"));
	helper.AppendProp(ibT("BorderTop"));
	helper.AppendProp(ibT("BorderBottom"));

	helper.AppendProp(ibT("Size"));
	helper.AppendProp(ibT("ReadOnly"));

	helper.AppendProp(ibT("Value"));
	helper.AppendProp(ibT("Format"));
}

#include "valueFont.h"
#include "valueColour.h"
#include "valueSize.h"

// The last row or column of an area's side: its own, or — the side running to the sheet's end — the last one the sheet
// has now, and the side's first at least.
static int LastLine(int first, int last, int lines)
{
	return last != ibNOT_FOUND ? last : std::max(first, lines - 1);
}

bool ibValueSpreadsheetDocumentArea::IsEmpty() const
{
	if (m_spreadsheetDoc == nullptr)
		return true;
	const int toRow = LastLine(m_row, m_toRow, m_spreadsheetDoc->GetNumberRows());
	const int toCol = LastLine(m_col, m_toCol, m_spreadsheetDoc->GetNumberCols());
	for (int row = m_row; row <= toRow; row++) {
		for (int col = m_col; col <= toCol; col++) {
			if (!m_spreadsheetDoc->IsEmptyCell(row, col))
				return false;
		}
	}
	return true;
}

bool ibValueSpreadsheetDocumentArea::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	// ⭐ EACH OF ITS CELLS TAKES WHAT IS WRITTEN; a border goes along its outer edge — the left one down its first column,
	// the right one down its last, the top one along its first row, the bottom one along its last — and a size into its
	// first cell. One cell is its own first and last of each.
	const int toRow = LastLine(m_row, m_toRow, m_spreadsheetDoc->GetNumberRows());
	const int toCol = LastLine(m_col, m_toCol, m_spreadsheetDoc->GetNumberCols());
	const auto cells = [](int fromRow, int lastRow, int fromCol, int lastCol, const auto& set) {
		for (int row = fromRow; row <= lastRow; row++) {
			for (int col = fromCol; col <= lastCol; col++)
				set(row, col);
		}
	};

	switch (lPropNum)
	{
	case eBackgroundColour:
	{
		const ibColour colour = varPropVal.ConvertToType<ibValueColour>()->m_colour;
		cells(m_row, toRow, m_col, toCol, [&](int row, int col) { m_spreadsheetDoc->SetCellBackgroundColour(row, col, colour); });
		return true;
	}
	case eTextColour:
	{
		const ibColour colour = varPropVal.ConvertToType<ibValueColour>()->m_colour;
		cells(m_row, toRow, m_col, toCol, [&](int row, int col) { m_spreadsheetDoc->SetCellTextColour(row, col, colour); });
		return true;
	}
	case eTextOrient:
	{
		const ibSpreadsheetOrientation orient = varPropVal.ConvertToEnumValue<ibSpreadsheetOrientation>();
		cells(m_row, toRow, m_col, toCol, [&](int row, int col) { m_spreadsheetDoc->SetCellTextOrient(row, col, orient); });
		return true;
	}
	case eFont:
	{
		const ibFont font = varPropVal.ConvertToType<ibValueFont>()->m_font;
		cells(m_row, toRow, m_col, toCol, [&](int row, int col) { m_spreadsheetDoc->SetCellFont(row, col, font); });
		return true;
	}
	case eAlignmentHorz:
	{
		const ibSpreadsheetAlignmentHorz horizontal = varPropVal.ConvertToEnumValue<ibSpreadsheetAlignmentHorz>();
		cells(m_row, toRow, m_col, toCol, [&](int row, int col) {
			int vertical;
			m_spreadsheetDoc->GetCellAlignment(row, col, nullptr, &vertical);
			m_spreadsheetDoc->SetCellAlignment(row, col, horizontal, vertical);
		});
		return true;
	}
	case eAlignmentVert:
	{
		const ibSpreadsheetAlignmentVert vertical = varPropVal.ConvertToEnumValue<ibSpreadsheetAlignmentVert>();
		cells(m_row, toRow, m_col, toCol, [&](int row, int col) {
			int horizontal;
			m_spreadsheetDoc->GetCellAlignment(row, col, &horizontal, nullptr);
			m_spreadsheetDoc->SetCellAlignment(row, col, horizontal, vertical);
		});
		return true;
	}
	case eBorderLeft:
	case eBorderRight:
	case eBorderTop:
	case eBorderBottom:
	{
		ibValuePtr<ibValueSpreadsheetDocumentBorder> valueBorder(varPropVal.ConvertToType<ibValueSpreadsheetDocumentBorder>());
		const ibSpreadsheetBorderDescription border = { valueBorder->GetStyle(), valueBorder->GetColour(), valueBorder->GetWidth() };
		switch (lPropNum)
		{
		case eBorderLeft:
			cells(m_row, toRow, m_col, m_col, [&](int row, int col) { m_spreadsheetDoc->SetCellBorderLeft(row, col, border); });
			break;
		case eBorderRight:
			cells(m_row, toRow, toCol, toCol, [&](int row, int col) { m_spreadsheetDoc->SetCellBorderRight(row, col, border); });
			break;
		case eBorderTop:
			cells(m_row, m_row, m_col, toCol, [&](int row, int col) { m_spreadsheetDoc->SetCellBorderTop(row, col, border); });
			break;
		case eBorderBottom:
			cells(toRow, toRow, m_col, toCol, [&](int row, int col) { m_spreadsheetDoc->SetCellBorderBottom(row, col, border); });
			break;
		}
		return true;
	}
	case eSize:
	{
		// …but a size: how many rows and columns a cell spans is its first cell's, where the span starts
		ibValuePtr<ibValueSize> valueSize(varPropVal.ConvertToType<ibValueSize>());
		m_spreadsheetDoc->SetCellSize(m_row, m_col, valueSize->m_size.m_width, valueSize->m_size.m_height);
		return true;
	}
	case eReadOnly:
	{
		const bool readOnly = varPropVal.GetBoolean();
		cells(m_row, toRow, m_col, toCol, [&](int row, int col) { m_spreadsheetDoc->SetCellReadOnly(row, col, readOnly); });
		return true;
	}
	case eValue:
	{
		const ibString value = varPropVal.GetString();
		cells(m_row, toRow, m_col, toCol, [&](int row, int col) { m_spreadsheetDoc->SetCellValue(row, col, value); });
		return true;
	}
	case eFormat:
	{
		// How a parameter's value put into the cells is written — the format string Format() takes, every cell of the area.
		const ibString format = varPropVal.GetString();
		cells(m_row, toRow, m_col, toCol, [&](int row, int col) { m_spreadsheetDoc->SetCellFormat(row, col, format); });
		return true;
	}
	}

	return false;
}

bool ibValueSpreadsheetDocumentArea::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum)
	{
	case eBackgroundColour:
	{
		pvarPropVal = new ibValueColour(m_spreadsheetDoc->GetCellBackgroundColour(m_row, m_col));
		return true;
	}
	case eTextColour:
	{
		pvarPropVal = new ibValueColour(m_spreadsheetDoc->GetCellTextColour(m_row, m_col));
		return true;
	}
	case eTextOrient:
	{
		pvarPropVal = ibValue::CreateEnumObject<ibValueEnumSpreadsheetOrient>(
			static_cast<ibSpreadsheetOrientation>(m_spreadsheetDoc->GetCellTextOrient(m_row, m_col)));
		return true;
	}
	case eFont:
	{
		pvarPropVal = new ibValueFont(m_spreadsheetDoc->GetCellFont(m_row, m_col));
		return true;
	}
	case eAlignmentHorz:
	{
		int horizontal;
		m_spreadsheetDoc->GetCellAlignment(m_row, m_col, &horizontal, nullptr);
		pvarPropVal = ibValue::CreateEnumObject<ibValueEnumSpreadsheetHorizontalAlignment>(
			static_cast<ibSpreadsheetAlignmentHorz>(horizontal));
		return true;
	}
	case eAlignmentVert:
	{
		int vertical;
		m_spreadsheetDoc->GetCellAlignment(m_row, m_col, nullptr, &vertical);
		pvarPropVal = ibValue::CreateEnumObject<ibValueEnumSpreadsheetVerticalAlignment>(
			static_cast<ibSpreadsheetAlignmentVert>(vertical));
		return true;
	}
	case eBorderLeft:
	{
		const ibSpreadsheetBorderDescription& borderDesc = m_spreadsheetDoc->GetCellBorderLeft(m_row, m_col);
		pvarPropVal = new ibValueSpreadsheetDocumentBorder(borderDesc.m_style, borderDesc.m_colour, borderDesc.m_width);
		return true;
	}
	case eBorderRight:
	{
		const ibSpreadsheetBorderDescription& borderDesc = m_spreadsheetDoc->GetCellBorderRight(m_row, m_col);
		pvarPropVal = new ibValueSpreadsheetDocumentBorder(borderDesc.m_style, borderDesc.m_colour, borderDesc.m_width);
		return true;
	}
	case eBorderTop:
	{
		const ibSpreadsheetBorderDescription& borderDesc = m_spreadsheetDoc->GetCellBorderTop(m_row, m_col);
		pvarPropVal = new ibValueSpreadsheetDocumentBorder(borderDesc.m_style, borderDesc.m_colour, borderDesc.m_width);
		return true;
	}
	case eBorderBottom:
	{
		const ibSpreadsheetBorderDescription& borderDesc = m_spreadsheetDoc->GetCellBorderBottom(m_row, m_col);
		pvarPropVal = new ibValueSpreadsheetDocumentBorder(borderDesc.m_style, borderDesc.m_colour, borderDesc.m_width);
		return true;
	}
	case eSize:
	{
		ibValuePtr<ibValueSize> valueSize(new ibValueSize());
		m_spreadsheetDoc->GetCellSize(m_row, m_col, &valueSize->m_size.m_width, &valueSize->m_size.m_height);
		pvarPropVal = valueSize;
		return true;
	}
	case eReadOnly:
	{
		pvarPropVal = m_spreadsheetDoc->IsCellReadOnly(m_row, m_col);
		return true;
	}
	case eValue:
	{
		// ⭐ WHAT THE CELL SAYS, NOT HOW IT IS STORED — asked of the document's one door for a
		// cell's text, the door the grid and the printout ask. A SCRIPT asking a cell what it holds
		// got `en = 'Car';` from one cell and plain text from the caption beside it
		// (2026-09-09, reading a built printout back cell by cell); it read the stored form with a
		// reader and a fallback of its own until 2026-09-21. Read AS TEXT: a document's cells are
		// text once an area has landed, and a template's cell answers with what is written in it —
		// a parameter's name, a template's own wording — in the document's language, as it always did.
		pvarPropVal = m_spreadsheetDoc->ComputeStringValueFromParameters(
			m_spreadsheetDoc->GetCellValue(m_row, m_col), ibSpreadsheetFillType::ibSpreadsheetFillType_StrText);
		return true;
	}
	case eFormat:
	{
		pvarPropVal = m_spreadsheetDoc->GetCellFormat(m_row, m_col);
		return true;
	}
	}

	return false;
}

bool ibValueSpreadsheetDocumentArea::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	return false;
}

bool ibValueSpreadsheetDocumentArea::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	return false;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

SYSTEM_TYPE_REGISTER(ibValueSpreadsheetDocumentArea, "SpreadsheetArea", system_to_clsid("VL_SPSTA"));
VALUE_TYPE_REGISTER(ibValueSpreadsheetDocumentBorder, "SpreadsheetBorderRow", value_to_clsid("VL_SPSBO"));
