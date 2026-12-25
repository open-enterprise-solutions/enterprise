#ifndef _CORE_SPREADSHEET_OBJECT_H__
#define _CORE_SPREADSHEET_OBJECT_H__

////////////////////////////////////////////////////////////////////////////
// ibSpreadsheetObject — THE SHEET AS A MODEL: its description, the parameters its cells are filled from,
// and whoever listens to it (a grid, a window across the wire). The engine's and the thin client's are this
// one class; what each side adds is a listener of its own and the value it puts into a parameter.
//
// ⚠ A PARAMETER IS A VARIANT: the engine puts in its ibValue as it is (one more holder of an object) and reads
// back ibValue(variant). The sheet asks of it only what every value answers — what it reads as.
////////////////////////////////////////////////////////////////////////////

#include "core/core.h"
#include "core/variant.h"
#include "core/guid.h"
#include "core/stringUtils.h"   // ibStringCaseFoldLess — the parameters are matched without case
#include "core/description/spreadsheetDescription.h"
#include "core/print/printParameters.h"   // ibPrintParameters — how it goes on paper, held beside the sheet, never written with it

#include <map>
#include <memory>
#include <optional>
#include <vector>

class ibSpreadsheetObject;

class CORE_API ibSpreadsheetNotifier {
public:

	virtual ~ibSpreadsheetNotifier() {}
	virtual void ClearSpreadsheet() = 0;
	virtual void EnableEditing(bool editable) = 0;
	virtual void EnableGridLines(bool enable) = 0;
	virtual void EnableHeaders(bool enable) = 0;

	//lang — the captions and the templates are read in it (GetShownValue)
	virtual void SetLangCode(const ibString& strLangCode) = 0;

	//size
	virtual void SetRowSize(int row, int height = 0) = 0;
	virtual void SetColSize(int col, int width = 0) = 0;

	//freeze
	virtual void SetRowFreeze(int row) = 0;
	virtual void SetColFreeze(int col) = 0;

	// ------ row and col formatting
	//

	virtual void SetCellBackgroundColour(int row, int col, const ibColour& colour) = 0;
	virtual void SetCellTextColour(int row, int col, const ibColour& colour) = 0;
	virtual void SetCellTextOrient(int row, int col, const int orient) = 0;
	virtual void SetCellFont(int row, int col, const ibFont& font) = 0;
	virtual void SetCellAlignment(int row, int col, const int horiz, const int vert) = 0;
	virtual void SetCellBorderLeft(int row, int col, const ibSpreadsheetBorderDescription& desc) = 0;
	virtual void SetCellBorderRight(int row, int col, const ibSpreadsheetBorderDescription& desc) = 0;
	virtual void SetCellBorderTop(int row, int col, const ibSpreadsheetBorderDescription& desc) = 0;
	virtual void SetCellBorderBottom(int row, int col, const ibSpreadsheetBorderDescription& desc) = 0;
	virtual void SetCellSize(int row, int col, int num_rows, int num_cols) = 0;
	virtual void SetCellFitMode(int row, int col, ibSpreadsheetCellDescription::ibFitMode fitMode) = 0;
	virtual void SetCellReadOnly(int row, int col, bool isReadOnly = true) = 0;

	// ------ cell brake accessors
	//
	//support printing
	virtual void AddRowBrake(int row) = 0;
	virtual void AddColBrake(int col) = 0;

	virtual void DeleteRowBrake(int row) = 0;
	virtual void DeleteColBrake(int col) = 0;

	virtual void SetRowBrake(int row) = 0;
	virtual void SetColBrake(int col) = 0;

	// ------ cell value accessors
	//
	virtual void SetCellFillType(int row, int col, ibSpreadsheetFillType type) = 0;
	virtual void SetCellValue(int row, int col, const ibString& s) = 0;

	// ------ cell parameter accessors
	//
	// A cell filled from a parameter shows its value (GetShownValue).
	virtual void SetParameter(const ibString& strParameter, const ibVariant& valueParam) = 0;

	// ------ area value accessors
	//
	virtual void PutArea(const std::shared_ptr<ibSpreadsheetObject>& doc, unsigned int groupLevel = 0) = 0;
	virtual void JoinArea(const std::shared_ptr<ibSpreadsheetObject>& doc, unsigned int groupLevel = 0) = 0;

	// A single outline group was added via the block API (BeginRowGroup/EndRowGroup).
	// Default = no-op so existing notifiers keep compiling.
	virtual void RowAreaAdded(unsigned int start, unsigned int end, unsigned int level) {}
	virtual void ColAreaAdded(unsigned int start, unsigned int end, unsigned int level) {}

	// A drawing over the cells was added, changed or taken away — what shows the sheet draws its drawings anew.
	virtual void DrawingsChanged() {}
};

class CORE_API ibSpreadsheetObject {
public:

	ibSpreadsheetObject() : m_docGuid(ibNewUniqueGuid), m_editable(true) {}
	ibSpreadsheetObject(const ibSpreadsheetDescription& spreadsheetDesc) : m_docGuid(ibNewUniqueGuid), m_editable(true), m_spreadsheetDesc(spreadsheetDesc) {}

	ibSpreadsheetDescription& GetSpreadsheetDesc() { return m_spreadsheetDesc; }
	const ibSpreadsheetDescription& GetSpreadsheetDesc() const { return m_spreadsheetDesc; }

	bool IsEmptyDocument() const { return m_spreadsheetDesc.IsEmptySpreadsheet(); }

	// ⭐ COMPOSED STILL (Max, 2026-12-23) — the work that fills it, held by the sheet: whoever shows it draws the wheel over it
	// meanwhile, and the work goes with it — a tab closed over it, the last holder gone. None: the sheet is what it is.
	bool IsComposing() const { return m_composing != nullptr; }
	void SetComposing(const std::shared_ptr<void>& work) { m_composing = work; m_composeError.Clear(); }
	// …OR NOT COMPOSED, AND WHY (Max, 2026-12-29: "where the wheel turns is where it should come") — the work ended and gave
	// nothing: whoever shows the sheet says it over it, till it is composed again. Empty: nothing was refused.
	const ibString& GetComposeError() const { return m_composeError; }
	void SetComposeError(const ibString& error) { m_composing.reset(); m_composeError = error; }

	// …AND WHAT WAS COMPOSED, TAKEN WHOLE — its cells, the values they were composed from, how it is shown and goes on
	// paper; nothing is copied. The sheet stays the one it was: its guid and who watches it are its own, and they are told.
	ibSpreadsheetObject& operator=(ibSpreadsheetObject&& composed);

#pragma region __notifier_h__

	void ClearSpreadsheet(int count = 0);

	// ------ edit control functions
	//
	bool IsEditable() const { return m_editable; }
	void EnableEditing(bool edit);

	// How the sheet is shown on its own — its grid lines, and the labels round it: the document's, as its editing is;
	// not kept with its cells.
	bool GridLinesEnabled() const { return m_gridLines; }
	void EnableGridLines(bool enable);
	bool HeadersEnabled() const { return m_headers; }
	void EnableHeaders(bool enable);

	//lang
	const ibString& GetLangCode() const { return m_docLangCode; }
	void SetLangCode(const ibString& strLangCode);

	//printer
	const ibString& GetPrinterName() const { return m_docPrinterName; }
	void SetPrinterName(const ibString& strPrinterName) { m_docPrinterName = strPrinterName; }

	// How the sheet goes on paper — its paper, orientation, margins and scale: the printout and the PDF. The document's,
	// as its printer is; not kept with its cells, and nothing on screen changes.
	const ibPrintParameters& GetPrintParameters() const { return m_printParameters; }
	void SetPrintParameters(const ibPrintParameters& printParams) { m_printParameters = printParams; }

	// The name a person's print settings are kept under (the settings storage's Print shelf): set, the ones kept come
	// back into the description; set in the print window's Page Setup, those are kept. Empty — none kept.
	const ibString& GetPrintParametersKey() const { return m_printParametersKey; }
	void SetPrintParametersKey(const ibString& printParametersKey) { m_printParametersKey = printParametersKey; }

	//area
	ibSpreadsheetDescription GetArea(int rowLeft, int rowRight, int colTop = -1, int colBottom = -1);
	ibSpreadsheetDescription GetAreaByName(const ibString& strAreaLeftName, const ibString& strAreaTopName = ibString());

	// PutArea begins a new line below the sheet; JoinArea goes on with that line — at its first row, right of what it
	// holds so far (of the whole sheet, where no area was put).
	// What lands is read in this document's language (LanguageCode), else in the area's own; where neither names
	// one, in its reader's — the session's, which the core cannot know and the caller says (#680).
	void PutArea(const std::shared_ptr<ibSpreadsheetObject>& doc, unsigned int groupLevel = 0,
		const ibString& strReaderLangCode = ibString());
	void JoinArea(const std::shared_ptr<ibSpreadsheetObject>& doc, unsigned int groupLevel = 0,
		const ibString& strReaderLangCode = ibString());

	// Block-style outline grouping. Nest freely: BeginRowGroup(); Put(doc, 1);
	// BeginRowGroup(); Put(doc, 2); EndRowGroup(); EndRowGroup();
	// On End* the range between the matching Begin* and the current row/col
	// count becomes a new outline group at depth = stack size + 1.
	void BeginRowGroup();
	void EndRowGroup();
	void BeginColGroup();
	void EndColGroup();

	// ------ grid dimensions
	//

	int GetNumberRows() const { return m_spreadsheetDesc.GetNumberRows(); }
	int GetNumberCols() const { return m_spreadsheetDesc.GetNumberCols(); }

	// ------ row and col formatting
	//

	//size
	void SetRowSize(int row, int height = 0);
	void SetColSize(int col, int width = 0);

	int GetRowSize(int row) const { return m_spreadsheetDesc.GetRowSize(row); }
	bool IsRowShown(int row) const { return m_spreadsheetDesc.IsRowShown(row); }

	int GetColSize(int col) const { return m_spreadsheetDesc.GetColSize(col); }
	bool IsColShown(int col) const { return m_spreadsheetDesc.IsColShown(col); }

	//cell
	ibColour GetCellBackgroundColour(int row, int col) const { return m_spreadsheetDesc.GetCellBackgroundColour(row, col); }
	void SetCellBackgroundColour(int row, int col, const ibColour& colour);

	ibColour GetCellTextColour(int row, int col) const { return m_spreadsheetDesc.GetCellTextColour(row, col); }
	void SetCellTextColour(int row, int col, const ibColour& colour);

	int GetCellTextOrient(int row, int col) const { return m_spreadsheetDesc.GetCellTextOrient(row, col); }
	void SetCellTextOrient(int row, int col, const int orient);

	ibFont GetCellFont(int row, int col) const { return m_spreadsheetDesc.GetCellFont(row, col); }
	void SetCellFont(int row, int col, const ibFont& font);

	void GetCellAlignment(int row, int col, int* horiz, int* vert) const { m_spreadsheetDesc.GetCellAlignment(row, col, horiz, vert); }
	void SetCellAlignment(int row, int col, const int horiz, const int vert);

	ibSpreadsheetBorderDescription GetCellBorderLeft(int row, int col) const { return m_spreadsheetDesc.GetCellBorderLeft(row, col); }
	void SetCellBorderLeft(int row, int col, const ibSpreadsheetBorderDescription& desc);

	ibSpreadsheetBorderDescription GetCellBorderRight(int row, int col) const { return m_spreadsheetDesc.GetCellBorderRight(row, col); }
	void SetCellBorderRight(int row, int col, const ibSpreadsheetBorderDescription& desc);

	ibSpreadsheetBorderDescription GetCellBorderTop(int row, int col) const { return m_spreadsheetDesc.GetCellBorderTop(row, col); }
	void SetCellBorderTop(int row, int col, const ibSpreadsheetBorderDescription& desc);

	ibSpreadsheetBorderDescription GetCellBorderBottom(int row, int col) const { return m_spreadsheetDesc.GetCellBorderBottom(row, col); }
	void SetCellBorderBottom(int row, int col, const ibSpreadsheetBorderDescription& desc);

	// ⭐ THE WHOLE CELL IN ONE CALL, from a description of one — for a writer that sets several things about
	// a cell at once (a composed table: its text, alignment, details link, fill, font and edges). Each
	// setter above finds the cell again, and a sheet of 360 thousand cells made that nine lookups a cell
	// (2026-09-12). Whoever is listening is told each thing as the single setters tell it.
	void SetCell(int row, int col, const ibSpreadsheetCellDescription& desc);

	int GetCellSize(int row, int col, int* num_rows, int* num_cols) const { return m_spreadsheetDesc.GetCellSize(row, col, num_rows, num_cols); }
	void SetCellSize(int row, int col, int num_rows, int num_cols);

	ibSpreadsheetCellDescription::ibFitMode GetCellFitMode(int row, int col) { return m_spreadsheetDesc.GetCellFitMode(row, col); }
	void SetCellFitMode(int row, int col, ibSpreadsheetCellDescription::ibFitMode fitMode);
	bool IsCellWrapped(int row, int col) const { return m_spreadsheetDesc.IsCellWrapped(row, col); }
	bool IsCellWrapped(int row, int col, const std::function<int(int row, int col)>& textWidth) const { return m_spreadsheetDesc.IsCellWrapped(row, col, textWidth); }
	void GetCellOverflowCols(int row, int col, int fromCol, int toCol, int* cols_left, int* cols_right,
		const std::function<int(int row, int col)>& textWidth = nullptr) const { m_spreadsheetDesc.GetCellOverflowCols(row, col, fromCol, toCol, cols_left, cols_right, textWidth); }

	bool IsCellReadOnly(int row, int col) const { return m_spreadsheetDesc.IsCellReadOnly(row, col); }
	void SetCellReadOnly(int row, int col, bool isReadOnly = true);

	// ------ cell brake accessors
	//
	//support printing
	void AddRowBrake(int row);
	void AddColBrake(int col);

	void DeleteRowBrake(int row);
	void DeleteColBrake(int col);

	void SetRowBrake(int row);
	void SetColBrake(int col);

	bool IsRowBrake(int row) const { return m_spreadsheetDesc.IsRowBrake(row); }
	bool IsColBrake(int col) const { return m_spreadsheetDesc.IsColBrake(col); }

	int GetMaxRowBrake() const { return m_spreadsheetDesc.GetMaxRowBrake(); }
	int GetMaxColBrake() const { return m_spreadsheetDesc.GetMaxColBrake(); }

	// ------ freeze
	//
	void SetRowFreeze(int row);
	void SetColFreeze(int col);

	int GetRowFreeze() const { return m_spreadsheetDesc.GetRowFreeze(); }
	int GetColFreeze() const { return m_spreadsheetDesc.GetColFreeze(); }

	// ------ label and gridline formatting
	//
	int GetRowLabelSize() const { return m_spreadsheetDesc.GetRowLabelSize(); }
	int GetColLabelSize() const { return m_spreadsheetDesc.GetColLabelSize(); }

	ibFont GetLabelFont() const { return m_spreadsheetDesc.GetLabelFont(); }

	ibString GetRowLabelValue(int row) const { return m_spreadsheetDesc.GetRowLabelValue(row); }
	ibString GetColLabelValue(int col) const { return m_spreadsheetDesc.GetColLabelValue(col); }

	// ------ cell value accessors
	//

	bool IsEmptyCell(int row, int col) const { return m_spreadsheetDesc.IsEmptyCell(row, col); }

	ibSpreadsheetFillType GetCellFillType(int row, int col) const { return m_spreadsheetDesc.GetFillType(row, col); }
	void SetCellFillType(int row, int col, ibSpreadsheetFillType type);

	void GetCellValue(int row, int col, ibString& s) const { m_spreadsheetDesc.GetCellValue(row, col, s); }
	void SetCellValue(int row, int col, const ibString& s);

	//special string return
	ibString GetCellValue(int row, int col) const { return m_spreadsheetDesc.GetCellValue(row, col); }

	// ------ cell parameter accessors
	//
	bool GetParameter(const ibString& strParameter, ibVariant& valueParam) const;
	void SetParameter(const ibString& strParameter, const ibVariant& valueParam = ibVariant());

	// ⭐⭐ THE TEXT A CELL SHOWS — the one door the grid, the printout, the script and the landing of an
	// area (PutArea / JoinArea) all go through: a caption or a template in the language asked for, a
	// parameter by its value. Without a language, the document's own (and without that, the first written);
	// an area landing in another document is read in THAT one's, or, naming none, in its reader's (PutArea).
	ibString ComputeStringValueFromParameters(const ibString& strValue,
		ibSpreadsheetFillType type = ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter,
		const ibString& strLangCode = ibString()) const;
	// …A CELL'S: what it holds and how it is filled, a value put into it written through its format (m_format) — what
	// lands where an area is put or joined, and what a stored cell shows (GetShownValue).
	ibString ComputeStringValueFromParameters(const ibSpreadsheetCellDescription& cell, const ibString& strLangCode = ibString()) const;
	// …and a stored cell as a sheet that leaves this document holds it — a file written (Write), a client's fetch: true
	// when it is shown otherwise than it is stored, `value` the text shown, which the cell then holds as plain text.
	bool GetShownValue(const ibSpreadsheetCellDescription& cell, ibString& value) const;

	//special value return
	ibVariant GetParameter(const ibString& strParameter) const { ibVariant valueParam; GetParameter(strParameter, valueParam); return valueParam; }

#pragma endregion

	void GetCellDetailsParameter(int row, int col, ibString& s) const { m_spreadsheetDesc.GetCellDetailsParameter(row, col, s); }
	void SetCellDetailsParameter(int row, int col, const ibString& s);
	// …and how a value put into the cell is written — the format string `Format()` reads, in every language.
	ibString GetCellFormat(int row, int col) const { return m_spreadsheetDesc.GetCellFormat(row, col); }
	void SetCellFormat(int row, int col, const ibString& format) { m_spreadsheetDesc.SetCellFormat(row, col, format); }
	// The value a cell was composed from — the cell's own, or its details parameter's in a template. False for a cell with
	// none, or for a parameter the sheet holds no value for.
	bool GetCellDetails(int row, int col, ibVariant& value) const;
	void SetCellDetails(int row, int col, const ibVariant& value) { m_spreadsheetDesc.SetCellDetails(row, col, value); }

	// ------ drawings over the cells (ibSpreadsheetDrawingDescription), by their place in the drawing order
	//
	void AddDrawing(const ibSpreadsheetDrawingDescription& drawing);
	void SetDrawing(int idx, const ibSpreadsheetDrawingDescription& drawing);
	void DeleteDrawing(int idx);


#pragma region __fs_h__

	//load/save form file
	bool LoadFromFile(const ibString& strFileName);
	bool SaveToFile(const ibString& strFileName);

#pragma endregion

	//guid
	ibGuid GetDocGuid() const { return m_docGuid; }

#pragma region __notifier_h__

	template <typename T, typename... Args>
	std::shared_ptr<ibSpreadsheetNotifier> AddNotifier(Args&&... args) {
		std::shared_ptr<ibSpreadsheetNotifier> notifier = std::make_shared<T>(std::forward<Args>(args)...);
		m_spreadsheetNotifiers.push_back(notifier);
		return notifier;
	}

	void RemoveNotifier(const std::shared_ptr<ibSpreadsheetNotifier>& notify) {
		// remove-ERASE, both halves. `std::remove` returns the new logical end — and when there is
		// nothing to remove that end IS end(), so erasing it alone is erasing past the last element:
		// undefined behaviour, and the debug runtime says so ("vector erase iterator outside range").
		// Removing a notifier twice — a view detaching after the document already dropped it — is an
		// ordinary thing to do, and it must be a no-op.
		std::erase(m_spreadsheetNotifiers, notify);
	}

#pragma endregion

private:

	//localization
	ibString m_docLangCode;

	//printer
	ibString m_docPrinterName;

	// on paper
	ibPrintParameters m_printParameters;
	ibString m_printParametersKey;

	// assoc with unique id
	ibGuid m_docGuid;

	// read only
	bool m_editable;

	// shown on its own — its grid lines, its labels
	bool m_gridLines = true, m_headers = true;

	//cell desc
	ibSpreadsheetDescription m_spreadsheetDesc;

	// Stacks of Begin*Group row/col counts — each End* pops and emits a group.
	std::vector<int> m_rowGroupStack;
	std::vector<int> m_colGroupStack;

	// The line the last PutArea began, for JoinArea to go on with: its first row and the column past what it holds.
	// None — no area was put into this sheet.
	struct ibAreaLine {
		int m_row = 0;
		int m_col = 0;
	};
	std::optional<ibAreaLine> m_areaLine;

	//param value
	std::map<ibString, ibVariant, ibStringCaseFoldLess> m_paramVector;   // matched as GetParameter matches them

	// the work that fills it still, and why the last one did not
	std::shared_ptr<void> m_composing;
	ibString m_composeError;

	//grid notifier
	std::vector<std::shared_ptr<ibSpreadsheetNotifier>> m_spreadsheetNotifiers;
};

#endif
