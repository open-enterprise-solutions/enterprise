#ifndef __CELL_DESCRIPTION_H__
#define __CELL_DESCRIPTION_H__

#include "core/core.h"
#include "core/fstring.h"
#include "core/graphics/colour.h"
#include "core/graphics/font.h"
#include "core/graphics/picture.h"   // a drawing's picture is its bytes (ibSpreadsheetPictureDescription)
#include "core/description/pictureDescription.h"   // …and where they come from, as a control's picture says it
#include "core/localization/localization.h"   // a cell's text holds every language (IsEmptyCell)
#include "core/refCounter.h"                    // ibSharedValue — its look is one for every cell of that look
#include "core/variant.h"                       // …and what it was composed from is a value

#include <functional>      // the width a text takes, measured by whoever lays it out (IsCellWrapped)
#include <unordered_map>   // the sizes' index — MSVC drags it in transitively, libstdc++ does not
#include <variant>
#include <memory>          // the cells' blocks — see m_cellAt: their addresses must survive a later insert
#include <new>             // …and each cell is made in place inside its block
#include <vector>
#include <cstdint>
#include <cstring>         // a picture compared by its bytes
#include <algorithm>

////////////////////////////////////////
// spreadsheet defines
//
// ⭐ THE NUMBERS ARE wx's, WRITTEN OUT — wxHORIZONTAL, wxALIGN_*, wxPENSTYLE_*, wxELLIPSIZE_*. The core knows no
// toolkit, and a sheet is written and read by its numbers: the grid passes one straight to wx, a file stores it.

enum ibSpreadsheetOrientation {
	ibOrient_Horizontal = 0x0004,   // wxHORIZONTAL
	ibOrient_Vertical = 0x0008      // wxVERTICAL
};

enum ibSpreadsheetAlignmentHorz {
	ibAlignmentHorz_Left = 0x0000,     // wxALIGN_LEFT
	ibAlignmentHorz_Center = 0x0900,   // wxALIGN_CENTER
	ibAlignmentHorz_Right = 0x0200     // wxALIGN_RIGHT
};

enum ibSpreadsheetAlignmentVert {
	ibAlignmentVert_Top = 0x0000,      // wxALIGN_TOP
	ibAlignmentVert_Center = 0x0900,   // wxALIGN_CENTER
	ibAlignmentVert_Bottom = 0x0400    // wxALIGN_BOTTOM
};

enum ibSpreadsheetFitMode {
	// Run on over the empty cells beside it, on the side the alignment leaves free (after it aligned left, before it
	// aligned right, both ways centred); where it cannot, break onto further lines in a row of automatic height and be
	// cut in a row of its own height (ibSpreadsheetDescription::IsCellWrapped). The default.
	ibFitMode_Auto = 4,
	ibFitMode_Clip = 5,
	// Wrap the text onto further lines inside the cell instead of running past its edge or cutting
	// it off. The commonest placement in real blanks by a wide margin - a header cell that reads
	// "Quantity of packages" over a 15mm column has nowhere else to go (measured over 186 templates,
	// 2026-09-05). Appended, never inserted: the value is what gets serialised.
	ibFitMode_Wrap = 6,
	// A line wider than the cell is not shown at all: the `#` that fit stand in its place (Max, 2026-11-26) — a
	// number cut or run on would read as another number.
	ibFitMode_Mask = 7
};

enum ibSpreadsheetPenStyle {
	ibPenStyle_Transparent = 106,   // wxPENSTYLE_TRANSPARENT
	ibPenStyle_Solid = 100,         // wxPENSTYLE_SOLID
	ibPenStyle_Dot = 101,           // wxPENSTYLE_DOT
	ibPenStyle_ShortDash = 103,     // wxPENSTYLE_SHORT_DASH
	ibPenStyle_DotDash = 104,       // wxPENSTYLE_DOT_DASH
	ibPenStyle_LongDash = 102,      // wxPENSTYLE_LONG_DASH
};

enum ibSpreadsheetFillType {
	ibSpreadsheetFillType_StrText = 1, //default
	ibSpreadsheetFillType_StrParameter,
	ibSpreadsheetFillType_StrTemplate
};

///////////////////////////////////////

const static int s_defaultRowHeight = 15;
const static int s_rowLabelWidth = 40;

const static int s_defaultColWidth = 70;
const static int s_colLabelHeight = 15;

// ⭐ THE SHEET'S ORDINARY FONT — what the font IS (ibFont), not a toolkit object: a value, copied as a value,
// counted by nobody. A wxFont here was counted in a plain int, so one shared by the sessions of a server was freed
// under one of them ("m_count > 0 failed in DecRef()", 2026-10-06), and one made for each cell copied was an object
// of the GDI for each cell (46 thousand cells ran a process out of them, 2026-10-08). The toolkit's font is made
// where the sheet is drawn.
inline ibFont ibDefaultSpreadsheetFont() {
	ibFont font;
	font.m_pointSize = 8;
	return font;
}

// ⭐ THE SHEET'S ORDINARY COLOURS — the platform's, not the system's. A cell nobody coloured is drawn in these, and the
// editor writes what it draws into the cell it touches: taken from the system (wxSYS_COLOUR_WINDOW / WINDOWTEXT), a
// template edited under a dark macOS appearance was saved with (23,23,23) on White, and the system's theme became
// part of the application (studio, 2026-10-27). The same two colours on every client and every theme.
inline ibColour ibDefaultSpreadsheetBackgroundColour() {
	return ibColour(255, 255, 255);
}

inline ibColour ibDefaultSpreadsheetTextColour() {
	return ibColour(0, 0, 0);
}

///////////////////////////////////////

struct ibSpreadsheetBorderDescription {

	bool operator == (const ibSpreadsheetBorderDescription& rhs) const {
		return m_style == rhs.m_style &&
			m_width == rhs.m_width && m_colour == rhs.m_colour;
	}

	ibSpreadsheetPenStyle m_style = ibPenStyle_Transparent;
	ibColour m_colour = ibColour(0, 0, 0);
	int m_width = 1;
};

struct ibSpreadsheetCellDescription {

	enum ibFitMode
	{
		// This is a hack to save space: the first 4 elements of this enum are
		// the same as those of wxEllipsizeMode.
		Mode_Unset = 0,             // wxELLIPSIZE_NONE
		Mode_EllipsizeStart = 1,    // wxELLIPSIZE_START
		Mode_EllipsizeMiddle = 2,   // wxELLIPSIZE_MIDDLE
		Mode_EllipsizeEnd = 3,      // wxELLIPSIZE_END
		Mode_Auto,
		Mode_Clip,
		// ⚠ AND THE SHEET-LEVEL `ibSpreadsheetFitMode` GETS THE SAME MEMBER AT THE SAME VALUE. The
		// two enums are separate and count alike from Auto = 4 on purpose; adding a mode to one
		// and not the other compiles everywhere except where the two meet, which is exactly how
		// this one first failed (2026-09-05).
		Mode_Wrap,
		Mode_Mask
	};

	// ⭐ HOW A CELL LOOKS — not what it says or where it stands. ONE FOR EVERY CELL OF THAT LOOK (ibSharedValue): a sheet of a
	// hundred thousand cells has a dozen looks, and a cell carried 130 bytes of its own of it (2026-12-29).
	struct ibStyle {

		// Whether the other LOOKS the same — every field of a look, each by its own equality.
		bool operator == (const ibStyle& rhs) const {
			return m_alignHorz == rhs.m_alignHorz
				&& m_alignVert == rhs.m_alignVert
				&& m_textOrient == rhs.m_textOrient
				&& m_backgroundColour == rhs.m_backgroundColour
				&& m_textColour == rhs.m_textColour
				&& m_borderAt[0] == rhs.m_borderAt[0] && m_borderAt[1] == rhs.m_borderAt[1] && m_borderAt[2] == rhs.m_borderAt[2] && m_borderAt[3] == rhs.m_borderAt[3]
				&& m_fitMode == rhs.m_fitMode
				&& m_acrossSelection == rhs.m_acrossSelection
				&& m_font == rhs.m_font;
		}

		int m_alignHorz = ibAlignmentHorz_Left;
		int m_alignVert = ibAlignmentVert_Top;
		int m_textOrient = ibOrient_Horizontal;
		// 🛑 UNSET, LIKE THE COLOURS BELOW — and for the same reason, found the same way. A cell used to
		// be born holding the sheet's default font, so the node writer had to ASK whether that font was
		// still the default one; and asking two wxFonts whether they are equal MEASURES them —
		// wxFontBase::operator== calls GetPixelSize(), which opens a wxScreenDC. On a machine with no
		// screen that is a crash, not a slow answer: six round-trip tests died with SIGSEGV inside GTK
		// while the ones that wrote no cell passed (CI, 2026-09-02).
		//
		// ⭐ A FONT NOBODY SET IS NOT A FONT. It is written when it IsOk() and resolved by the getter
		// below, exactly as an unset colour is — so nothing on the writing side has to know what the
		// default looks like, and no path without a screen ever asks a toolkit object to measure itself.
		ibFont m_font;
		// 🛑 NOT SEEDED FROM THE SYSTEM. An unset colour is UNSET — it is not the window colour written
		// down early. Asking wxSystemSettings here made every cell CONSTRUCTION a question to the
		// desktop, and on GTK that question builds a GtkStyleContext, which needs a display connection:
		// on a headless runner it is a fatal Gtk-ERROR, so every test that created a single cell died
		// with SIGTRAP while the one that created none passed (CI, 2026-08-20).
		//
		// ⭐ AND IT WAS A LAYER VIOLATION BEFORE IT WAS A CRASH: what the desktop's window colour is happens
		// to be a question only something with a screen can answer — so it is asked where there IS one:
		// the getters below answer an unset colour as unset, and the side that DRAWS resolves it.
		ibColour m_backgroundColour;
		ibColour m_textColour;
		ibSpreadsheetBorderDescription m_borderAt[4]; //left, right, top, bottom
		ibFitMode m_fitMode = ibFitMode::Mode_Auto;
		// Aligned across the run of cells after it that say the same, not across the cell alone: a heading written in the
		// first narrow column and centred over the whole sheet (Excel's Center Across Selection). A rule of drawing — the
		// cells stay the sheet's own, and whoever lays the sheet out asks the run of GetCellAcrossCols.
		bool m_acrossSelection = false;
	};

	ibSpreadsheetCellDescription(int row, int col) : m_row(row), m_col(col) {}
	ibSpreadsheetCellDescription(const ibSpreadsheetCellDescription& rhs) : m_row(rhs.m_row), m_col(rhs.m_col) { SetCell(&rhs); }

	bool IsEmptyValue() const { return m_value.IsEmpty(); }

	void GetValue(ibString& s) const { s = m_value; }
	void SetValue(const ibString& s) { m_value = s; }

	//special set
	const ibString& GetValue() const { return m_value; }

	bool IsEmptyParameter() const { return GetParameter().IsEmpty(); }

	void GetParameter(ibString& s) const { s = GetParameter(); }
	void SetParameter(const ibString& s) { m_details = s; }

	//special set
	const ibString& GetParameter() const {
		static const ibString s_none;
		const ibString* const parameter = std::get_if<ibString>(&m_details);
		return parameter != nullptr ? *parameter : s_none;
	}

	// What the cell was composed from, held by the cell itself — null for one that names a parameter instead (m_details),
	// and for one composed from nothing: an empty value is none.
	const ibVariant* GetDetails() const { return std::get_if<ibVariant>(&m_details); }
	void SetDetails(const ibVariant& value) {
		if (value.GetType() == ibValueTypes::TYPE_EMPTY)
			m_details = ibString();
		else
			m_details = value;
	}

	int GetSize(int* num_rows, int* num_cols) const {

		if (num_rows != nullptr)
			*num_rows = m_row_size;
		if (num_cols != nullptr)
			*num_cols = m_col_size;

		if (m_row_size == 1 && m_col_size == 1)
			return 0; // just a normal cell

		if (m_row_size < 0 || m_col_size < 0)
			return -1; // covered by a multi-span cell

		// this cell spans multiple cells to its right/bottom
		return 1;
	}

	void SetSize(int num_rows, int num_cols) {
		m_row_size = num_rows;
		m_col_size = num_cols;
	}

	void SetCell(const ibSpreadsheetCellDescription* rhs) {
		if (rhs == nullptr)
			return;
		//m_row = rhs->m_row;
		//m_col = rhs->m_col;
		m_style = rhs->m_style;
		m_row_size = rhs->m_row_size;
		m_col_size = rhs->m_col_size;
		m_isReadOnly = rhs->m_isReadOnly;
		m_fillSetType = rhs->m_fillSetType;
		m_value = rhs->m_value;
		m_details = rhs->m_details;
		m_format = rhs->m_format;
	}

	ibSpreadsheetCellDescription& operator =(const ibSpreadsheetCellDescription& rhs) {
		SetCell(&rhs);
		return *this;
	}

	// ⚠ WHAT A CELL SAYS IS PART OF WHAT A CELL IS.
	//
	// This compared fourteen things and not m_value, m_fitMode or m_isReadOnly — so two sheets
	// differing only in what was WRITTEN in them compared equal. The one thing a person looks at
	// was the one thing equality ignored, and every caller built on top inherited that: the
	// description's own operator== is this one in a loop, and ibVariantTemplate::CompareValueEQ is
	// how a property answers "did this change" about a template.
	//
	// It was found by writing a test for the round trip and discovering the assertion could not
	// fail (2026-08-31). Nothing was losing data at the time — the grid's own "did the text
	// change" check compares the strings directly — but an equality that skips the content is
	// wrong by its own name, and the first caller to trust it would have been told something
	// false with nothing to notice.
	bool operator == (const ibSpreadsheetCellDescription& rhs) const {
		return m_row == rhs.m_row && m_col == rhs.m_col
			&& m_value == rhs.m_value
			&& m_style == rhs.m_style
			&& m_row_size == rhs.m_row_size && m_col_size == rhs.m_col_size
			&& m_isReadOnly == rhs.m_isReadOnly
			&& m_fillSetType == rhs.m_fillSetType
			&& m_details == rhs.m_details
			&& m_format == rhs.m_format;
	}

	unsigned int m_row, m_col;
	ibString m_value;
	ibSharedValue<ibStyle> m_style;   // read through ->, changed through Edit()
	int m_row_size = 1, m_col_size = 1;
	bool m_isReadOnly = false;
	ibSpreadsheetFillType m_fillSetType = ibSpreadsheetFillType::ibSpreadsheetFillType_StrText;
	// ⭐ WHAT A PRESS ON THE CELL OPENS: in a template the NAME of the parameter it comes by, in a sheet that was filled or
	// composed the VALUE itself. A composed cell had both — a name made for it alone and a line in the sheet's parameters
	// filed under that name, 200 bytes a cell beside the value (2026-12-29).
	std::variant<ibString, ibVariant> m_details;
	// HOW A VALUE PUT INTO THE CELL IS WRITTEN — the format string `Format()` reads (`NFD=2`, `DF=dd.MM.yyyy`), in every
	// language it is declared in, as a field's Format is. Read where a parameter's value meets the cell
	// (ibSpreadsheetObject::ComputeStringValueFromParameters); empty: the value's own text. What the cell holds, not how
	// it looks — a style shared by several cells does not carry it (m_style).
	ibString m_format;
};

class CORE_API ibSpreadsheetCellDescriptionMemory {
public:
	//load & save object in control
	static bool LoadData(class ibReaderMemory& reader, ibSpreadsheetCellDescription& spreadsheetDesc);
	static bool SaveData(class ibWriterMemory& writer, const ibSpreadsheetCellDescription& spreadsheetDesc);

	// ⭐ THE CELL DESCRIBES ITSELF — in the node form exactly as in the byte form
	// above. The sheet writes the cells' POSITIONS and asks each cell for its own
	// contents; it does not reach into a cell's fields, any more than the byte
	// writer does. A part that cannot say what it is forces its container to know,
	// and the container then has to be edited every time the part gains a field.
	static bool ReadNode(const class ibDataValue& value, ibSpreadsheetCellDescription& spreadsheetDesc);
	static bool WriteNode(class ibDataValue& value, const ibSpreadsheetCellDescription& spreadsheetDesc);
};

struct ibSpreadsheetAreaDescription {

	ibSpreadsheetAreaDescription(const ibString& label, unsigned int start, unsigned int end)
		: m_label(label), m_start(start), m_end(end) {}

	bool operator == (const ibSpreadsheetAreaDescription& rhs) const {
		return m_label == rhs.m_label
			&& m_start == rhs.m_start && m_end == rhs.m_end;
	}

	ibString m_label;
	unsigned int m_start, m_end;
};

// Outline grouping description — orthogonal to labels.
struct ibSpreadsheetGroupDescription {
	ibSpreadsheetGroupDescription(unsigned int start, unsigned int end,
		unsigned int level = 1, bool collapsed = false, int head = -1)
		: m_start(start), m_end(end), m_level(level), m_collapsed(collapsed), m_head(head) {}

	// A group is its range, its depth, whether it opens folded and where its marker sits — all of
	// it, because all of it is stored and all of it changes what a person sees.
	bool operator == (const ibSpreadsheetGroupDescription& rhs) const {
		return m_start == rhs.m_start && m_end == rhs.m_end
			&& m_level == rhs.m_level
			&& m_collapsed == rhs.m_collapsed
			&& m_head == rhs.m_head;
	}

	unsigned int m_start, m_end;
	unsigned int m_level;
	bool m_collapsed;
	// ⭐⭐ WHERE THE MARKER SITS, when the producer already knows. Left at -1 the grid works it out
	// (the line before the range — see ibGrid::NormalizeRowGroups), which is right for a document
	// whose groups arrive as HEADINGS with a depth each.
	//
	// A cross-table's columns do not arrive that way: a heading's TOTAL closes its group rather than
	// opening it (Max, 2026-08-26), so there is no line before the range to hang the button on — the
	// marker belongs on the group's own FIRST column. Stated here, the range is taken as final and
	// the normaliser leaves it alone.
	int m_head = -1;
};

struct ibSpreadsheetRowSizeDescription
{
	ibSpreadsheetRowSizeDescription(unsigned int row, unsigned int height = 0) : m_row(row), m_height(height) {}

	bool operator == (const ibSpreadsheetRowSizeDescription& rhs) const {
		return m_row == rhs.m_row && m_height == rhs.m_height;
	}

	unsigned int m_row;
	unsigned int m_height = 0;
};

struct ibSpreadsheetColSizeDescription
{
	ibSpreadsheetColSizeDescription(unsigned int col, unsigned int width = 0) : m_col(col), m_width(width) {}

	bool operator == (const ibSpreadsheetColSizeDescription& rhs) const {
		return m_col == rhs.m_col && m_width == rhs.m_width;
	}

	unsigned int m_col;
	unsigned int m_width = 0;
};

// ⭐ HOW A PICTURE FILLS ITS PLACE — the box of the drawing it is in (ibSpreadsheetDrawingDescription). The number is what
// a sheet stores: appended, never inserted.
enum ibSpreadsheetPictureSize {
	ibPictureSize_Stretch = 0,        // over the whole place, its sides as the place's
	ibPictureSize_Proportional = 1,   // as large as the place lets it with its own sides kept, in the middle of it
	ibPictureSize_Natural = 2         // at its own size from the place's top left corner, cut at the place's edges
};

// A point of the sheet: a cell's top left corner and how far past it, in the sheet's pixels — the units of its row heights
// and column widths. An offset larger than its cell runs on into the next ones: the point is where the sum ends.
struct ibSpreadsheetAnchor {
	int m_row = 0, m_col = 0;
	int m_rowOffset = 0, m_colOffset = 0;

	bool operator == (const ibSpreadsheetAnchor& rhs) const {
		return m_row == rhs.m_row && m_col == rhs.m_col
			&& m_rowOffset == rhs.m_rowOffset && m_colOffset == rhs.m_colOffset;
	}
};

// ⭐ WHAT A DRAWING SHOWS — its TYPE. What every drawing has is its box's (ibSpreadsheetDrawingDescription); what it shows
// is its type's content, kept apart from the box and read by its type, so a type is added — a text, a chart — with no
// change to how a drawing is kept, and a reader that does not know a type steps over it. The number is what a sheet
// stores: appended, never inserted.
// Of the width it is written in (an int32): a type a later build adds is a value this one may meet without naming it —
// the reader steps over it — and an enum with no type of its own holds nothing past its names' bits.
enum ibSpreadsheetDrawingType : int {
	ibDrawingType_Picture = 0,    // a picture (ibSpreadsheetPictureDescription)
	ibDrawingType_Line = 1,       // a line from corner to corner of the box (ibSpreadsheetShapeDescription)
	ibDrawingType_Rectangle = 2   // the box itself, its line and its ground (the same)
};

// ⭐ A PICTURE, AS A DRAWING SHOWS IT. THE PICTURE IS ITS BYTES — a PNG, or an SVG's text (ibPicture) — not a reference to
// one: a sheet is a result that travels whole, to a file, to paper, to a browser, as a workbook carries its media.
// ⭐ WHERE THEY COME FROM is held beside them (m_pictureDesc), as a control's picture holds it: the engine's, the
// application's, a file's. The bytes are what every side draws; the source is what a template's picture is chosen by, and
// an application's picture is read anew where the application is — into its templates once it is run
// (ibSpreadsheetTemplateProvider::OnAfterRunMetaObject).
struct ibSpreadsheetPictureDescription {

	bool operator == (const ibSpreadsheetPictureDescription& rhs) const {
		return m_size == rhs.m_size && m_pictureDesc == rhs.m_pictureDesc
			&& m_picture.GetData().GetDataLen() == rhs.m_picture.GetData().GetDataLen()
			&& (m_picture.GetData().GetDataLen() == 0
				|| std::memcmp(m_picture.GetData().GetData(), rhs.m_picture.GetData().GetData(), m_picture.GetData().GetDataLen()) == 0);
	}

	// ⭐ THE PICTURE AND WHERE IT COMES FROM, SET TOGETHER — whoever gives one gives both: a file's source carries the
	// picture's bytes and its size as they say it, so a file's picture is stored once (the readers of either form set it
	// so too); an engine's or an application's names it, the bytes being what it was read as.
	void SetPicture(const ibPictureDescription& source, const ibPicture& picture) {
		m_pictureDesc = source, m_picture = picture;
		if (m_pictureDesc.m_type != ibPictureType::eFromFile)
			return;
		ibExternalPictureDescription& file = m_pictureDesc.m_img_data;
		const ibMemoryBuffer& bytes = picture.GetData();
		file.m_img_buffer.assign(static_cast<const char*>(bytes.GetData()), bytes.GetDataLen());
		const ibSize size = picture.GetSize();
		file.m_width = static_cast<unsigned int>(std::max(0, size.m_width));
		file.m_height = static_cast<unsigned int>(std::max(0, size.m_height));
	}

	// ⭐ WHERE THE PICTURE GOES INSIDE ITS PLACE, ONE ANSWER for every side that draws it (the grid, paper, PDF): the place's
	// width and height in, the rectangle the picture is drawn into out, relative to the place's corner. Natural can be
	// larger than the place — the drawer cuts it at the place's edges. False: nothing to draw (no picture, no place).
	bool GetDrawRect(const ibSize& place, ibRect& drawn) const {
		const ibSize own = m_picture.GetSize();
		if (place.m_width <= 0 || place.m_height <= 0 || !m_picture.IsOk())
			return false;
		drawn = ibRect(0, 0, place.m_width, place.m_height);
		if (own.m_width <= 0 || own.m_height <= 0)
			return true;   // a drawing with no size of its own fills its place whatever it is asked
		switch (m_size) {
		case ibPictureSize_Stretch:
			break;
		case ibPictureSize_Proportional:
			if ((long long)own.m_width * place.m_height > (long long)own.m_height * place.m_width)
				drawn.m_height = std::max(1, (int)((long long)place.m_width * own.m_height / own.m_width));
			else
				drawn.m_width = std::max(1, (int)((long long)place.m_height * own.m_width / own.m_height));
			drawn.m_x = (place.m_width - drawn.m_width) / 2, drawn.m_y = (place.m_height - drawn.m_height) / 2;
			break;
		case ibPictureSize_Natural:
			drawn.m_width = own.m_width, drawn.m_height = own.m_height;
			break;
		}
		return true;
	}

	ibPicture m_picture;
	ibPictureDescription m_pictureDesc;   // where m_picture comes from — a file's carries it: its bytes are the picture's
	ibSpreadsheetPictureSize m_size = ibPictureSize_Stretch;
};

// ⭐ A SHAPE, AS A DRAWING SHOWS IT — a line or a rectangle, in the pen of its box (ibSpreadsheetDrawingDescription::
// m_border): what crosses the cells where no edge of theirs runs.
struct ibSpreadsheetShapeDescription {

	bool operator == (const ibSpreadsheetShapeDescription& rhs) const {
		return m_backgroundColour == rhs.m_backgroundColour && m_rising == rhs.m_rising;
	}

	ibColour m_backgroundColour;   // a rectangle's ground, over the cells; unset — they show through
	bool m_rising = false;         // a line goes from the box's bottom left corner up to its top right one; off — from the
	                               // top left one down to the bottom right one
};

// ⭐ A DRAWING OVER THE CELLS — A BOX held by its two corners — the top left one (`m_from`) and the bottom right one
// (`m_to`), each a cell and an offset into it — so it moves and grows with the rows and columns it stands on, as a
// workbook's anchored drawing does (xdr:twoCellAnchor). It belongs to no cell: the cells under it keep what they hold, and
// an area taken out of the sheet takes the drawings whose top left corner is inside it (ibSpreadsheetObject::GetArea).
// What it shows is its type's content (ibSpreadsheetDrawingType); a type added adds its content beside m_picture.
struct ibSpreadsheetDrawingDescription {

	ibSpreadsheetDrawingDescription() = default;
	// …of a type, as one is put on a sheet: a shape has a pen from the first — with none it is nothing to see.
	explicit ibSpreadsheetDrawingDescription(ibSpreadsheetDrawingType type) : m_type(type) {
		if (IsShape())
			m_border.m_style = ibPenStyle_Solid;
	}

	bool IsShape() const { return m_type == ibDrawingType_Line || m_type == ibDrawingType_Rectangle; }

	// The same drawing to look at — its key aside: that is the sheet's, not what the drawing is.
	bool operator == (const ibSpreadsheetDrawingDescription& rhs) const {
		return m_name == rhs.m_name && m_from == rhs.m_from && m_to == rhs.m_to && m_border == rhs.m_border
			&& m_type == rhs.m_type && m_picture == rhs.m_picture && m_shape == rhs.m_shape;
	}

	// The drawing moved by whole rows and columns — an area put below or joined to the right.
	void Move(int rows, int cols) {
		m_from.m_row += rows, m_to.m_row += rows;
		m_from.m_col += cols, m_to.m_col += cols;
	}

	ibString m_name;               // how a script or a person finds it among the sheet's drawings; may be empty
	ibSpreadsheetAnchor m_from, m_to;
	ibSpreadsheetBorderDescription m_border;   // the line round its box, as a cell's edge is drawn, none by default; a
	                                           // line's own pen — its box has none round it
	ibSpreadsheetDrawingType m_type = ibDrawingType_Picture;
	ibSpreadsheetPictureDescription m_picture;   // ibDrawingType_Picture's
	ibSpreadsheetShapeDescription m_shape;       // ibDrawingType_Line's and ibDrawingType_Rectangle's

	// Which of its sheet's drawings it is while the sheet is held — given by the sheet (AddDrawing), kept through every
	// change (SetDrawing) and never written: a script's drawing holds it, as its number moves when one before it goes.
	int m_key = 0;
};

struct ibSpreadsheetDescription {

	void ClearSpreadsheet(int count = 0) {

		// (no reserve for the cells: they live in blocks, whose whole point is that they do not
		//  relocate — see m_cellAt. The index still reserves, being a hash map.)
		m_cellAt.clear();
		m_cellIndex.clear();
		m_cellIndex.reserve(count);
		m_styleAt.clear();
		m_maxRow = 0, m_maxCol = 0;

		m_rowBrakeAt.clear();
		m_colBrakeAt.clear();

		m_freezeRow = 0, m_freezeCol = 0;

		m_rowAreaAt.clear();
		m_colAreaAt.clear();

		m_drawingAt.clear();
	}

	// …AND ROOM FOR WHAT IS COMING, with nothing cleared. A writer that knows how many lines and cells it
	// is about to add — a composed table knows both before its first line — says so once, and the two
	// indexes are sized for them instead of rehashing as they fill: 400 thousand cells of the payroll
	// sheet went into the cell index one at a time, the largest single cost of writing it (6 of 22 stack
	// samples, 2026-09-12, Debug), and each of its 40 thousand lines declared a height the same way.
	void ReserveSpreadsheet(size_t rows, size_t cells) {
		m_cellIndex.reserve(m_cellAt.size() + cells);
		m_rowSizeIndex.reserve(m_rowSizeIndex.size() + rows);
		m_rowHeightAt.reserve(m_rowHeightAt.size() + rows);
	}

	bool IsEmptySpreadsheet() const {
		return GetCellCount() == 0 &&
			GetBrakeNumberRows() == 0 && GetBrakeNumberCols() == 0 &&
			GetSizeNumberRows() == 0 && GetSizeNumberCols() == 0 &&
			GetAreaNumberRows() == 0 && GetAreaNumberCols() == 0 &&
			GetDrawingCount() == 0;
	}

	// ⚠ FOUND BY ITS ADDRESS, NOT BY SCANNING. Both lookups used to be a linear
	// std::find_if over every cell, which made FILLING a sheet quadratic — and
	// filling is what a report does. Measured before the index (Debug): 1k cells
	// 5 ms, 2k 12 ms, 4k 33 ms, 8k 88 ms — the curve, not the constant. A
	// 10 000 x 10 report is 100 000 cells, i.e. tens of seconds of bookkeeping
	// before anything is drawn.
	//
	// The blocks still OWN the cells (order is insertion order, which the
	// serializer and the comparison rely on); the index only says where each one is.
	const ibSpreadsheetCellDescription* GetCell(int row, int col) const {

		if (row < 0 || col < 0)
			return nullptr;

		const size_t at = m_cellIndex.find(m_cellAt, row, col);
		return at != CellIndex::npos ? &m_cellAt[at] : nullptr;
	}

	ibSpreadsheetCellDescription* GetOrCreateCell(int row, int col) {

		if (row < 0 || col < 0)
			return nullptr;

		// ONE question to the index, not two: asked where the cell is and, when it is nowhere, told where it
		// will be in the same breath — a find and then an emplace hashed the address twice for every new
		// cell, and a table writes a new cell for every figure it has (2026-09-12, the payroll sheet).
		const size_t at = m_cellIndex.emplace(m_cellAt, row, col);
		if (at < m_cellAt.size())
			return &m_cellAt[at];

		ibSpreadsheetCellDescription& entry =
			m_cellAt.emplace_back(row, col);

		// The extent is maintained here rather than re-derived by walking every cell
		// on each GetNumberRows() — the same scan, in the other direction.
		m_maxRow = std::max(m_maxRow, entry.m_row + 1);
		m_maxCol = std::max(m_maxCol, entry.m_col + 1);

		return &entry;
	}

	// …and filled as a cell of another sheet, its span with it — an area taken or put.
	ibSpreadsheetCellDescription* GetOrCreateCell(int row, int col, const ibSpreadsheetCellDescription* from) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->SetCell(from);
		return cell;
	}

	const ibSpreadsheetCellDescription* GetCellByIdx(size_t idx) const {
		if (idx >= m_cellAt.size())
			return nullptr;
		return &m_cellAt[idx];
	}

	int GetCellCount() const { return m_cellAt.size(); }

	int GetRowBrakeByIdx(size_t idx) const {
		if (idx >= m_rowBrakeAt.size())
			return 0;
		return m_rowBrakeAt[idx];
	}

	int GetColBrakeByIdx(size_t idx) const {
		if (idx >= m_colBrakeAt.size())
			return 0;
		return m_colBrakeAt[idx];
	}

	//drawing — over the cells, in the order they are drawn: a later one over an earlier one
	// ⭐ ONE WITH NO NAME IS NAMED D AND THE FIRST NUMBER no drawing of the sheet is called by (D1, D2…, the case not
	// minded), as a new object of an application is (ibMetaData::GetNewName): a script and a person find a drawing by its
	// name, and every door a drawing comes in by — the editor, MCP, a sheet read — passes here. Each is given a key of
	// its own here too (ibSpreadsheetDrawingDescription::m_key).
	void AddDrawing(const ibSpreadsheetDrawingDescription& drawing) {
		m_drawingAt.push_back(drawing);
		m_drawingAt.back().m_key = ++m_drawingKey;
		ibString& name = m_drawingAt.back().m_name;
		for (int number = 1; name.IsEmpty(); number++) {
			const ibString candidate = ibString::Format(ibT("D%d"), number);
			if (std::none_of(m_drawingAt.begin(), m_drawingAt.end(),
				[&candidate](const ibSpreadsheetDrawingDescription& other) { return other.m_name.IsSameAs(candidate, false); }))
				name = candidate;
		}
	}
	bool SetDrawing(size_t idx, const ibSpreadsheetDrawingDescription& drawing) {
		if (idx >= m_drawingAt.size())
			return false;
		const int key = m_drawingAt[idx].m_key;   // …still the same drawing
		m_drawingAt[idx] = drawing;
		m_drawingAt[idx].m_key = key;
		return true;
	}

	// ⭐ WHERE AN ANCHOR'S POINT REALLY IS — the cell its offsets end in and how far into it: an offset larger than its cell
	// runs on into the next ones (ibSpreadsheetAnchor), walked here through the rows' heights and the columns' widths, a
	// hidden line (none) passed over. One walk for whoever asks which cell a corner stands in: how far the sheet is shown
	// (GetShownRows), a workbook's anchor (sheetFormatXlsxWrite.cpp).
	ibSpreadsheetAnchor GetAnchorPoint(const ibSpreadsheetAnchor& anchor) const {
		ibSpreadsheetAnchor point = anchor;
		for (int size = GetRowSize(point.m_row); point.m_rowOffset > 0 && point.m_rowOffset >= size; size = GetRowSize(++point.m_row))
			point.m_rowOffset -= size;
		for (int size = GetColSize(point.m_col); point.m_colOffset > 0 && point.m_colOffset >= size; size = GetColSize(++point.m_col))
			point.m_colOffset -= size;
		return point;
	}

	// ⭐ WHAT IS SHOWN RUNS ON TO A DRAWING'S BOTTOM RIGHT CORNER (the line it ends in, when it ends inside it): a drawing
	// below the last text is printed and written with the sheet. Not the sheet's size — `GetNumberRows` is where the
	// next area is put, and a drawing running on past its area lies over the next one, as it does in the template.
	int GetShownRows() const {
		int rows = GetNumberRows();
		for (const ibSpreadsheetDrawingDescription& drawing : m_drawingAt) {
			const ibSpreadsheetAnchor end = GetAnchorPoint(drawing.m_to);
			rows = std::max({ rows, drawing.m_from.m_row + 1, end.m_row + (end.m_rowOffset > 0 ? 1 : 0) });
		}
		return rows;
	}
	int GetShownCols() const {
		int cols = GetNumberCols();
		for (const ibSpreadsheetDrawingDescription& drawing : m_drawingAt) {
			const ibSpreadsheetAnchor end = GetAnchorPoint(drawing.m_to);
			cols = std::max({ cols, drawing.m_from.m_col + 1, end.m_col + (end.m_colOffset > 0 ? 1 : 0) });
		}
		return cols;
	}
	int GetDrawingCount() const { return (int)m_drawingAt.size(); }
	const ibSpreadsheetDrawingDescription* GetDrawingByIdx(size_t idx) const {
		return idx < m_drawingAt.size() ? &m_drawingAt[idx] : nullptr;
	}
	ibSpreadsheetDrawingDescription* GetDrawingByIdx(size_t idx) {
		return idx < m_drawingAt.size() ? &m_drawingAt[idx] : nullptr;
	}
	void DeleteDrawing(size_t idx) {
		if (idx < m_drawingAt.size())
			m_drawingAt.erase(m_drawingAt.begin() + idx);
	}
	// …and every drawing whose top left corner stands in the rows given — a part of the rows read anew in their place.
	void DeleteRowDrawings(int first, int count) {
		std::erase_if(m_drawingAt, [first, count](const ibSpreadsheetDrawingDescription& drawing) {
			return drawing.m_from.m_row >= first && drawing.m_from.m_row - first < count; });
	}

	int GetBrakeNumberRows() const { return m_rowBrakeAt.size(); }
	int GetBrakeNumberCols() const { return m_colBrakeAt.size(); }

	//area
	void AddRowArea(const ibString& strAreaName,
		unsigned int start, unsigned int end) {
		m_rowAreaAt.emplace_back(strAreaName, start, end);
	}

	void DeleteRowArea(const ibString& strAreaName) {
		auto iterator = std::find_if(m_rowAreaAt.begin(), m_rowAreaAt.end(),
			[strAreaName](const auto& v) { return v.m_label.IsSameAs(strAreaName, false); });
		if (iterator != m_rowAreaAt.end())
			m_rowAreaAt.erase(iterator);
	}

	void AddColArea(const ibString& strAreaName,
		unsigned int start, unsigned int end) {
		m_colAreaAt.emplace_back(strAreaName, start, end);
	}

	void DeleteColArea(const ibString& strAreaName) {
		auto iterator = std::find_if(m_colAreaAt.begin(), m_colAreaAt.end(),
			[strAreaName](const auto& v) { return v.m_label.IsSameAs(strAreaName, false); });
		if (iterator != m_colAreaAt.end())
			m_colAreaAt.erase(iterator);
	}

	const ibSpreadsheetAreaDescription* GetRowAreaByIdx(size_t idx) const {
		if (idx >= m_rowAreaAt.size())
			return nullptr;
		return &m_rowAreaAt[idx];
	}

	const ibSpreadsheetAreaDescription* GetRowAreaByName(const ibString& strAreaName) const {
		auto iterator = std::find_if(m_rowAreaAt.begin(), m_rowAreaAt.end(),
			[strAreaName](const auto& v) { return v.m_label.IsSameAs(strAreaName, false); });
		if (iterator != m_rowAreaAt.end())
			return &*iterator;
		return nullptr;
	}

	void SetRowSizeArea(const ibString& strAreaName, int start, int end) {
		auto iterator = std::find_if(m_rowAreaAt.begin(), m_rowAreaAt.end(),
			[strAreaName](const auto& v) { return v.m_label.IsSameAs(strAreaName, false); });
		if (iterator != m_rowAreaAt.end()) {
			iterator->m_start = start;
			iterator->m_end = end;
		}
	}

	void SetRowNameArea(size_t idx, const ibString& strAreaName) {
		if (idx >= m_rowAreaAt.size())
			return;
		m_rowAreaAt[idx].m_label = strAreaName;
	}

	const ibSpreadsheetAreaDescription* GetColAreaByIdx(size_t idx) const {
		if (idx >= m_colAreaAt.size())
			return nullptr;
		return &m_colAreaAt[idx];
	}

	const ibSpreadsheetAreaDescription* GetColAreaByName(const ibString& strAreaName) const {
		auto iterator = std::find_if(m_colAreaAt.begin(), m_colAreaAt.end(),
			[strAreaName](const auto& v) { return v.m_label.IsSameAs(strAreaName, false); });
		if (iterator != m_colAreaAt.end())
			return &*iterator;
		return nullptr;
	}

	void SetColSizeArea(const ibString& strAreaName, int start, int end) {
		auto iterator = std::find_if(m_colAreaAt.begin(), m_colAreaAt.end(),
			[strAreaName](const auto& v) { return v.m_label.IsSameAs(strAreaName, false); });
		if (iterator != m_colAreaAt.end()) {
			iterator->m_start = start;
			iterator->m_end = end;
		}
	}

	void SetColNameArea(size_t idx, const ibString& strAreaName) {
		if (idx >= m_colAreaAt.size())
			return;
		m_colAreaAt[idx].m_label = strAreaName;
	}

	int GetAreaNumberRows() const { return m_rowAreaAt.size(); }
	int GetAreaNumberCols() const { return m_colAreaAt.size(); }

	// ------ outline groups (independent of label areas) ------
	void AddRowGroup(unsigned int start, unsigned int end, unsigned int level = 1, bool collapsed = false) {
		m_rowGroupAt.emplace_back(start, end, level, collapsed);
	}
	void AddColGroup(unsigned int start, unsigned int end, unsigned int level = 1, bool collapsed = false,
		int head = -1) {
		m_colGroupAt.emplace_back(start, end, level, collapsed, head);
	}
	int GetGroupNumberRows() const { return (int)m_rowGroupAt.size(); }
	int GetGroupNumberCols() const { return (int)m_colGroupAt.size(); }
	const ibSpreadsheetGroupDescription* GetRowGroupByIdx(size_t idx) const {
		return idx < m_rowGroupAt.size() ? &m_rowGroupAt[idx] : nullptr;
	}
	const ibSpreadsheetGroupDescription* GetColGroupByIdx(size_t idx) const {
		return idx < m_colGroupAt.size() ? &m_colGroupAt[idx] : nullptr;
	}
	// ⭐ ONE GROUP OFF, beside the ClearAll. A break can be withdrawn singly (DeleteRowBrake) and a
	// group could only be wiped wholesale, so folding a stretch was a decision with no way back
	// short of losing every other fold on the sheet. Matched by START and END — that pair is what
	// a group IS; level and collapsed are things it carries, not what identifies it.
	void DeleteRowGroup(unsigned int start, unsigned int end) {
		std::erase_if(m_rowGroupAt,
			[start, end](const ibSpreadsheetGroupDescription& g) {
				return g.m_start == start && g.m_end == end; });
	}
	void DeleteColGroup(unsigned int start, unsigned int end) {
		std::erase_if(m_colGroupAt,
			[start, end](const ibSpreadsheetGroupDescription& g) {
				return g.m_start == start && g.m_end == end; });
	}

	void ClearRowGroups() { m_rowGroupAt.clear(); }
	void ClearColGroups() { m_colGroupAt.clear(); }

	// ------ grid dimensions
	//

	// MAINTAINED, not re-derived. These are asked constantly — every PutArea, every
	// paint, every append decides where it lands by them — and each answer used to
	// walk the whole cell vector.
	int GetNumberRows() const { return (int)m_maxRow; }
	int GetNumberCols() const { return (int)m_maxCol; }

	// …and as long as the sheet it is a part of, its cells or not: a sheet read a part at a time (the thin client's) has
	// the rows not read yet, empty until they are. Never shorter than its cells.
	void SetNumberRows(int rows) { m_maxRow = std::max(m_maxRow, static_cast<unsigned int>(std::max(rows, 0))); }

	// ------ row and col formatting
	//

	// ⚠ BY ADDRESS, NOT BY SCANNING — the same treatment the cells got above, and for the same
	// reason. A sheet read from an .xlsx workbook calls this once per row (Excel writes `ht` on
	// every one), and a scan per call made READING a file quadratic in its rows. Drawing pays it
	// too: GetRowSize is asked for every visible line, every paint.
	void SetRowSize(int row, int height = 0) {

		if (row < 0)
			return;

		const auto iterator = m_rowSizeIndex.find(static_cast<unsigned int>(row));
		if (iterator != m_rowSizeIndex.end()) {
			m_rowHeightAt[iterator->second].m_height = height;
			return;
		}

		m_rowSizeIndex.emplace(static_cast<unsigned int>(row), m_rowHeightAt.size());
		m_rowHeightAt.emplace_back(row, height);
	}

	const ibSpreadsheetRowSizeDescription* GetRowSizeByIdx(size_t idx) const {
		if (idx >= m_rowHeightAt.size())
			return nullptr;
		return &m_rowHeightAt[idx];
	}

	void SetColSize(int col, int width = 0) {

		if (col < 0)
			return;

		const auto iterator = m_colSizeIndex.find(static_cast<unsigned int>(col));
		if (iterator != m_colSizeIndex.end()) {
			m_colWidthAt[iterator->second].m_width = width;
			return;
		}

		m_colSizeIndex.emplace(static_cast<unsigned int>(col), m_colWidthAt.size());
		m_colWidthAt.emplace_back(col, width);
	}

	const ibSpreadsheetColSizeDescription* GetColSizeByIdx(size_t idx) const {
		if (idx >= m_colWidthAt.size())
			return nullptr;
		return &m_colWidthAt[idx];
	}

	int GetRowSize(int row) const {
		if (row < 0)
			return s_defaultRowHeight;

		const auto iterator = m_rowSizeIndex.find(static_cast<unsigned int>(row));
		if (iterator != m_rowSizeIndex.end())
			return m_rowHeightAt[iterator->second].m_height;

		return s_defaultRowHeight;
	}

	// ⭐⭐ A ROW WITHOUT A HEIGHT OF ITS OWN HAS AUTOMATIC HEIGHT (Max, 2026-09-22): it is shown at the default,
	// and taller wherever what is written in it does not fit — a larger font, a caption wrapped onto more
	// lines. Whoever SHOWS the sheet works that height out (the grid and the printout, through one function
	// in the frontend: measuring text needs a screen, and the backend has none). Setting a height by hand is
	// what switches it off, and ResetRowSize is what gives it back.
	//
	// ⚠ SO A COPY TAKES A HEIGHT ONLY WHERE THERE IS ONE. GetRowSize answers the default for a row that has
	// none, and writing that answer down gives the row a height of its own — which is how every line of a
	// composed report, and of every area put into a document, used to come out fixed at 15.
	bool HasRowSize(int row) const {
		return row >= 0 && m_rowSizeIndex.find(static_cast<unsigned int>(row)) != m_rowSizeIndex.end();
	}

	void ResetRowSize(int row) {
		if (row < 0)
			return;

		const auto iterator = m_rowSizeIndex.find(static_cast<unsigned int>(row));
		if (iterator == m_rowSizeIndex.end())
			return;

		// The vector keeps the entries in the order they were made (the serializer reads it by
		// position), so the index of every entry after the removed one moves down by one.
		const size_t at = iterator->second;
		m_rowHeightAt.erase(m_rowHeightAt.begin() + at);
		m_rowSizeIndex.erase(iterator);
		for (auto& entry : m_rowSizeIndex) {
			if (entry.second > at)
				entry.second--;
		}
	}

	bool IsRowShown(int row) const { return GetRowSize(row) != 0; }

	int GetColSize(int col) const {
		if (col < 0)
			return s_defaultColWidth;

		const auto iterator = m_colSizeIndex.find(static_cast<unsigned int>(col));
		if (iterator != m_colSizeIndex.end())
			return m_colWidthAt[iterator->second].m_width;

		return s_defaultColWidth;
	}

	// A column has no automatic width — text that does not fit is clipped, wrapped or let out over the
	// neighbour, which is the cell's own placement to say. So these two mean one thing only: whether the
	// column carries a width of its own, and how it gives it up and goes back to the default.
	bool HasColSize(int col) const {
		return col >= 0 && m_colSizeIndex.find(static_cast<unsigned int>(col)) != m_colSizeIndex.end();
	}

	void ResetColSize(int col) {
		if (col < 0)
			return;

		const auto iterator = m_colSizeIndex.find(static_cast<unsigned int>(col));
		if (iterator == m_colSizeIndex.end())
			return;

		// The vector keeps the entries in the order they were made — see ResetRowSize.
		const size_t at = iterator->second;
		m_colWidthAt.erase(m_colWidthAt.begin() + at);
		m_colSizeIndex.erase(iterator);
		for (auto& entry : m_colSizeIndex) {
			if (entry.second > at)
				entry.second--;
		}
	}

	bool IsColShown(int col) const { return GetColSize(col) != 0; }

	int GetSizeNumberRows() const { return m_rowHeightAt.size(); }
	int GetSizeNumberCols() const { return m_colWidthAt.size(); }

	//cell
	// ⭐ WHAT THE CELL SAYS — an unset colour answered as UNSET. A cell that was never given one and a
	// cell that does not exist are the same answer: whatever the window colour is, and that is asked
	// by the side that paints (it has a screen; the core has none). Storing that answer at
	// construction is what took the question to a machine with no screen.
	ibColour GetCellBackgroundColour(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		return cell != nullptr ? cell->m_style->m_backgroundColour : ibColour();
	}

	void SetCellBackgroundColour(int row, int col, const ibColour& colour) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_style.Edit().m_backgroundColour = colour;
	}

	ibColour GetCellTextColour(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		return cell != nullptr ? cell->m_style->m_textColour : ibColour();
	}

	void SetCellTextColour(int row, int col, const ibColour& colour) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_style.Edit().m_textColour = colour;
	}

	int GetCellTextOrient(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr)
			return cell->m_style->m_textOrient;
		return ibOrient_Horizontal;
	}

	void SetCellTextOrient(int row, int col, const int orient) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_style.Edit().m_textOrient = orient;
	}

	ibFont GetCellFont(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		return cell != nullptr ? cell->m_style->m_font.Over(ibDefaultSpreadsheetFont()) : ibDefaultSpreadsheetFont();
	}

	void SetCellFont(int row, int col, const ibFont& font) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_style.Edit().m_font = font;
	}

	// 🛑 IT ALWAYS ANSWERS. It used to leave the outputs UNTOUCHED when the cell did not exist, and
	// every caller declares a bare `int` for them — so reading the alignment of a cell nobody has
	// written handed back whatever was on the stack, and WRITING one alignment carried the other's
	// garbage into the cell it created (`SetCellAlignment(m_row, m_col, horz, vertical)`). GCC says
	// so plainly ("may be used uninitialized") and MSVC never has (CI, 2026-08-20).
	//
	// A cell that does not exist has the alignment a new cell would have — which is what the caller
	// means by asking. Answered HERE rather than at the four call sites, so a fifth caller cannot
	// get it wrong: the same shape the colour getters already have.
	void GetCellAlignment(int row, int col, int* horiz, int* vert) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (horiz) *horiz = cell != nullptr ? cell->m_style->m_alignHorz : ibAlignmentHorz_Left;
		if (vert)  *vert  = cell != nullptr ? cell->m_style->m_alignVert : ibAlignmentVert_Top;
	}

	void SetCellAlignment(int row, int col, const int horiz, const int vert) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr) {
			ibSpreadsheetCellDescription::ibStyle& style = cell->m_style.Edit();
			style.m_alignHorz = horiz;
			style.m_alignVert = vert;
		}
	}

	ibSpreadsheetBorderDescription GetCellBorderLeft(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr) return cell->m_style->m_borderAt[0];
		return ibSpreadsheetBorderDescription();
	}

	void SetCellBorderLeft(int row, int col, const ibSpreadsheetBorderDescription& desc) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_style.Edit().m_borderAt[0] = desc;
	}

	ibSpreadsheetBorderDescription GetCellBorderRight(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr) return cell->m_style->m_borderAt[1];
		return ibSpreadsheetBorderDescription();
	}

	void SetCellBorderRight(int row, int col, const ibSpreadsheetBorderDescription& desc) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_style.Edit().m_borderAt[1] = desc;
	}

	ibSpreadsheetBorderDescription GetCellBorderTop(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr) return cell->m_style->m_borderAt[2];
		return ibSpreadsheetBorderDescription();
	}

	void SetCellBorderTop(int row, int col, const ibSpreadsheetBorderDescription& desc) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_style.Edit().m_borderAt[2] = desc;
	}

	ibSpreadsheetBorderDescription GetCellBorderBottom(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr) return cell->m_style->m_borderAt[3];
		return ibSpreadsheetBorderDescription();
	}

	void SetCellBorderBottom(int row, int col, const ibSpreadsheetBorderDescription& desc) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_style.Edit().m_borderAt[3] = desc;
	}

	int GetCellSize(int row, int col, int* num_rows, int* num_cols) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr) return cell->GetSize(num_rows, num_cols);
		if (num_rows != nullptr) *num_rows = 1;
		if (num_cols != nullptr) *num_cols = 1;
		return 0;
	}

	// ⭐⭐ A SPAN IS TWO FACTS, NOT ONE. The main cell holds how far it reaches, and every cell it
	// covers holds the NEGATIVE offset back to the main one — the convention `GetSize` already reads
	// ("covered by a multi-span cell") and the only way "is this cell somebody else's" can be asked
	// of the DOCUMENT at all.
	//
	// 🛑 ONLY THE MAIN CELL WAS EVER WRITTEN. So the document answered "an ordinary cell" for the
	// covered ones, and printing — which asks the document, not the grid — drew each of them as a
	// cell of its own: its own fill and its own rules, straight through the middle of the merged one
	// (Max, 2026-08-28: "the glitch with the merged cells"). The grid never showed it because a grid
	// works its own coverage out from the same call; nobody else could.
	void SetCellSize(int row, int col, int num_rows, int num_cols) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell == nullptr)
			return;

		// ⭐ THE GRID'S OWN MECHANISM, not a second one: release what the old span held, then mark what
		// the new one covers with `row - j, col - i` — see `wxGrid::SetCellSize`. Both steps only for
		// real spans, because a size of 0 or less is how a cell says it is somebody else's, and this
		// door is for stating a span rather than for editing that statement.
		int wasRows = 1, wasCols = 1;
		cell->GetSize(&wasRows, &wasCols);

		if (wasRows > 1 || wasCols > 1) {
			for (int r = row; r < row + wasRows; r++)
				for (int c = col; c < col + wasCols; c++)
					if (r != row || c != col) {
						ibSpreadsheetCellDescription* covered = GetOrCreateCell(r, c);
						if (covered != nullptr)
							covered->SetSize(1, 1);
					}
		}

		cell->SetSize(num_rows, num_cols);

		if ((num_rows > 1 || num_cols > 1) && num_rows >= 1 && num_cols >= 1) {
			for (int r = row; r < row + num_rows; r++)
				for (int c = col; c < col + num_cols; c++)
					if (r != row || c != col) {
						ibSpreadsheetCellDescription* covered = GetOrCreateCell(r, c);
						if (covered != nullptr)
							covered->SetSize(row - r, col - c);   // …the way back to whoever owns it
					}
		}
	}

	ibSpreadsheetCellDescription::ibFitMode GetCellFitMode(int row, int col) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr) return cell->m_style->m_fitMode;
		return ibSpreadsheetCellDescription::ibFitMode::Mode_Auto;
	}

	void SetCellFitMode(int row, int col, ibSpreadsheetCellDescription::ibFitMode fitMode) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr) cell->m_style.Edit().m_fitMode = fitMode;
	}

	// ⭐⭐ WHETHER THE CELL'S TEXT BREAKS INTO LINES AT ITS WIDTH — one answer for whoever lays the sheet out: the
	// grid, the printout, the PDF, a workbook's wrapText, and the height of a row of automatic height (HasRowSize).
	// Asked of each by itself they broke different lines, and paper came out a row apart from the screen.
	//
	// Wrap always. Auto where the text has no room to run on — the cell beside it taken on a side it runs to (after it
	// aligned left, before it aligned right, either one centred), or no column before it at all —
	// in a row of automatic height, which grows to the lines (Max, 2026-11-26: a report's column takes its long name
	// onto a second line). A row of its own height keeps it, and the text is cut as before: a block that is a fixed
	// piece of paper does not break its text into lines it has no room for. Nor does a block over several rows, whose
	// height no row answers for alone, nor text on its side.
	//
	// ⚠ THE CELL BESIDE IT IS EMPTY AS THE GRID SEES IT (ibGridCellStringRenderer::Draw runs the text over it): the
	// owner of the block it lies in, and empty in every language. Answered otherwise, a row would grow for a text the
	// screen runs on over its neighbour.
	//
	// Asked without the text's width, the sheet's end is not looked at (see the overload below): a workbook's
	// wrapText, and the run GetCellOverflowCols counts.
	bool IsCellWrapped(int row, int col) const { return IsCellWrapped(row, col, nullptr); }

	// ⭐ …AND AUTO THAT RUNS ON TO THE SHEET'S END AND STILL DOES NOT FIT THERE (Max, 2026-11-26: "those that go past
	// the print boundary"). Past the last column there is no paper: printed, such a text was cut at it, while the
	// screen ran it on over columns the sheet does not have. It breaks as by a cell after it taken, on paper and on
	// screen alike. `textWidth` is the width the text takes drawn as it stands — its widest line and what the cell
	// keeps around it, in the sheet's pixels: the fonts are whoever lays it out's, not the core's — and it is asked
	// only of a text that runs to the end.
	//
	// The sheet's first column is such an end for a text that runs back, and so is a column the text of the cell before
	// runs on over (GetCellEmptyCols): stopped right beside the cell it breaks, stopped further off it is cut there, as a
	// text running on is cut at a cell taken further off. So `textWidth` is asked by the cell: of the one before too.
	bool IsCellWrapped(int row, int col, const std::function<int(int row, int col)>& textWidth) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell == nullptr)
			return false;
		if (cell->m_style->m_fitMode == ibSpreadsheetCellDescription::Mode_Wrap)
			return true;
		if (cell->m_style->m_fitMode != ibSpreadsheetCellDescription::Mode_Auto
			&& cell->m_style->m_fitMode != ibSpreadsheetCellDescription::Mode_Unset)
			return false;

		int spanRows = 1, spanCols = 1;
		if (HasRowSize(row) || cell->GetSize(&spanRows, &spanCols) < 0 || spanRows > 1
			|| cell->m_style->m_textOrient == ibOrient_Vertical)
			return false;
		// …and a cell across selection breaks at its run's width (GetCellAcrossCols), whatever its alignment: the
		// run is as wide as it is, and a line longer than it has nowhere else to go.
		if (GetCellAcrossCols(row, col, GetNumberCols()) > 0)
			return true;

		const bool runsBefore = cell->m_style->m_alignHorz != ibAlignmentHorz_Left;
		const bool runsAfter = cell->m_style->m_alignHorz != ibAlignmentHorz_Right;
		const int nextCol = col + spanCols;
		if (runsAfter && GetCellEmptyCols(row, col, nextCol + 1, nullptr) == 0)
			return true;
		if (runsBefore && (col == 0 || GetCellEmptyCols(row, col, col - 1, nullptr) == 0))
			return true;
		if (textWidth == nullptr || IsEmptyCell(row, col))
			return false;

		const int colsRight = runsAfter ? GetCellEmptyCols(row, col, GetNumberCols(), nullptr) : 0;
		const bool runsToEnd = runsAfter && nextCol + colsRight >= GetNumberCols();
		if (!runsBefore && !runsToEnd)
			return false;

		const int over = GetCellOverWidth(row, col, textWidth);
		if (over <= 0)
			return false;
		const auto width = [this](int fromCol, int toCol) {
			int size = 0;
			for (int at = fromCol; at < toCol; at++)
				size += GetColSize(at);
			return size;
		};
		if (runsToEnd && over > width(nextCol, nextCol + colsRight))
			return true;
		if (!runsBefore)
			return false;
		const int colsLeft = GetCellEmptyCols(row, col, 0, textWidth);
		return (colsLeft == 0 || colsLeft == col) && over > width(col - colsLeft, col);
	}

	// ⭐ HOW MANY COLUMNS BESIDE THE CELL ITS TEXT RUNS ON OVER — `cols_left` before it and `cols_right` after it, those of
	// [fromCol, toCol) only (a page's band); either may be nullptr, as in GetCellSize. Auto that does not break
	// (IsCellWrapped) and is level: aligned left it runs on after the cell, aligned right before it, centred both ways,
	// each side as far as it is empty in every row the cell spans, a cell under a block answered by the block's owner
	// (IsEmptyCell). The grid, the printout and the PDF let the text out that far; a text that ends sooner draws no
	// further whatever this says.
	//
	// ⭐ WHERE TWO TEXTS RUN TO MEET OVER THE SAME EMPTY COLUMNS, the one on the left has them as far as it reaches and
	// the one running back takes the rest — asked with `textWidth`. Without it, and for a text no wider than its cell,
	// the texts are not weighed.
	//
	// ⭐ …OR THE RUN OF A CELL ACROSS SELECTION (GetCellAcrossCols), all of it after the cell.
	void GetCellOverflowCols(int row, int col, int fromCol, int toCol, int* cols_left, int* cols_right,
		const std::function<int(int row, int col)>& textWidth = nullptr) const {
		int left = 0, right = GetCellAcrossCols(row, col, toCol);

		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (right == 0 && cell != nullptr && cell->m_style->m_textOrient != ibOrient_Vertical
			&& (cell->m_style->m_fitMode == ibSpreadsheetCellDescription::Mode_Auto
				|| cell->m_style->m_fitMode == ibSpreadsheetCellDescription::Mode_Unset)
			&& cell->GetSize(nullptr, nullptr) >= 0 && !IsEmptyCell(row, col) && !IsCellWrapped(row, col, textWidth)) {
			if (cell->m_style->m_alignHorz != ibAlignmentHorz_Right)
				right = GetCellEmptyCols(row, col, toCol, nullptr);
			// (…and only when asked for: the cell before is asked its other side alone, or a row of centred texts would
			// weigh each one before it twice over at every step back)
			if (cols_left != nullptr && cell->m_style->m_alignHorz != ibAlignmentHorz_Left
				&& (textWidth == nullptr || GetCellOverWidth(row, col, textWidth) > 0)) {
				// weighed over the whole sheet and cut to the band after: the text before may start on another page
				left = GetCellEmptyCols(row, col, 0, textWidth);
				if (left > col - fromCol)
					left = col - fromCol;
			}
		}

		if (cols_left != nullptr) *cols_left = left;
		if (cols_right != nullptr) *cols_right = right;
	}

	// ⭐ THE RUN OF A CELL ACROSS SELECTION (Excel's Center Across Selection), the columns before `toCol` only: the flagged
	// cells after it that are empty and not in a block, up to the first that is not. None for a cell that is not flagged,
	// holds no text, lies on its side or spans rows: that is an ordinary one. Its text is laid across that many columns
	// after it whatever its alignment and its fit, aligned in all of them and broken at their width — the grid
	// (ibGridCellAttr::SetAcrossCols), the printout, the PDF, a workbook (centerContinuous) and the browser (acrossCols)
	// all lay it out by this answer.
	int GetCellAcrossCols(int row, int col, int toCol) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell == nullptr || !cell->m_style->m_acrossSelection || cell->m_style->m_textOrient == ibOrient_Vertical
			|| IsEmptyCell(row, col))
			return 0;
		int spanRows = 1, spanCols = 1;
		if (cell->GetSize(&spanRows, &spanCols) < 0 || spanRows > 1)
			return 0;
		int cols = 0;
		for (int at = col + spanCols; at < toCol; at++, cols++) {
			const ibSpreadsheetCellDescription* next = GetCell(row, at);
			if (next == nullptr || !next->m_style->m_acrossSelection || next->GetSize(nullptr, nullptr) != 0
				|| !IsEmptyCell(row, at))
				break;
		}
		return cols;
	}

	// ⭐ A READ THAT DOES NOT WRITE. This asked GetOrCreateCell, so ASKING whether a cell was
	// read-only MATERIALISED it — a walk that probes a sheet grew the description by every cell it
	// merely looked at. GetCell answers the same question without creating: an absent cell is not
	// read-only, which is exactly what the created-and-empty one used to answer.
	//
	// It also carried an `isReadOnly` argument it never read — a getter wearing its setter's
	// signature, one slip away from `IsCellReadOnly(r, c, false)` reading as a question that was
	// never asked.
	bool IsCellReadOnly(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		return cell != nullptr && cell->m_isReadOnly;
	}

	void SetCellReadOnly(int row, int col, bool isReadOnly = true) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr) cell->m_isReadOnly = isReadOnly;
	}

	// …and whether it is aligned across selection, read without making the cell as IsCellReadOnly is
	bool IsCellAcrossSelection(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		return cell != nullptr && cell->m_style->m_acrossSelection;
	}

	void SetCellAcrossSelection(int row, int col, bool acrossSelection = true) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr) cell->m_style.Edit().m_acrossSelection = acrossSelection;
	}

	// ------ cell brake accessors
	//
	//support printing 
	// ⭐ A BREAK r: A PAGE STARTS AT ROW r (Max, 2026-11-26) — the printout, the PDF, the grid's dashed line above r.
	// The list's MAXIMUM is the sheet's end instead, its last row (SetRowBrake), and it is stood there first when it
	// is not: on a sheet with no breaks the first one became the end and started no page, so every caller had to
	// stand the end itself before adding (Max: "that is not obvious"). At the end or past it no page starts — there
	// is the end. A break is there or not: added twice it is one, as the grid's.
	void AddRowBrake(int row) {
		if (GetNumberRows() > 0 && (m_rowBrakeAt.empty() || GetMaxRowBrake() < GetNumberRows() - 1))
			SetRowBrake(GetNumberRows() - 1);
		if (row < GetMaxRowBrake() && !IsRowBrake(row))
			m_rowBrakeAt.emplace_back(row);
	}

	void AddColBrake(int col) {
		if (GetNumberCols() > 0 && (m_colBrakeAt.empty() || GetMaxColBrake() < GetNumberCols() - 1))
			SetColBrake(GetNumberCols() - 1);
		if (col < GetMaxColBrake() && !IsColBrake(col))
			m_colBrakeAt.emplace_back(col);
	}

	void DeleteRowBrake(int row) { std::erase(m_rowBrakeAt, row); }
	void DeleteColBrake(int col) { std::erase(m_colBrakeAt, col); }

	// the sheet's end moves: written over the list's maximum — capped by the maximum itself, not by the list's last
	// entry, which is a break when one was added after the end
	void SetRowBrake(int row) {
		if (m_rowBrakeAt.size() != 0) {
			const auto end = std::max_element(m_rowBrakeAt.begin(), m_rowBrakeAt.end());
			*end = std::max<unsigned int>(std::min<unsigned int>(*end, GetNumberRows() - 1), row);
		}
		else
			m_rowBrakeAt.emplace_back(row);
	}

	void SetColBrake(int col) {
		if (m_colBrakeAt.size() != 0) {
			const auto end = std::max_element(m_colBrakeAt.begin(), m_colBrakeAt.end());
			*end = std::max<unsigned int>(std::min<unsigned int>(*end, GetNumberCols() - 1), col);
		}
		else
			m_colBrakeAt.emplace_back(col);
	}

	bool IsRowBrake(int row) const {
		auto iterator =
			std::find(m_rowBrakeAt.begin(), m_rowBrakeAt.end(), row);
		return iterator != m_rowBrakeAt.end();
	}

	bool IsColBrake(int col) const {
		auto iterator =
			std::find(m_colBrakeAt.begin(), m_colBrakeAt.end(), col);
		return iterator != m_colBrakeAt.end();
	}

	int GetMaxRowBrake() const {
		if (m_rowBrakeAt.size() != 0)
			return m_rowBrakeAt[std::distance(m_rowBrakeAt.begin(),
				std::max_element(m_rowBrakeAt.begin(), m_rowBrakeAt.end()))];
		return 0;
	}

	int GetMaxColBrake() const {
		if (m_colBrakeAt.size() != 0)
			return m_colBrakeAt[std::distance(m_colBrakeAt.begin(),
				std::max_element(m_colBrakeAt.begin(), m_colBrakeAt.end()))];
		return 0;
	}

	// ------ freeze
	//
	void SetRowFreeze(int row) { m_freezeRow = row; }
	void SetColFreeze(int col) { m_freezeCol = col; }

	int GetRowFreeze() const { return m_freezeRow; }
	int GetColFreeze() const { return m_freezeCol; }

	// ------ label and gridline formatting
	//
	int GetRowLabelSize() const { return s_rowLabelWidth; }
	int GetColLabelSize() const { return s_colLabelHeight; }

	ibFont GetLabelFont() const { return m_labelFont; }

	ibString GetRowLabelValue(int row) const { return ibString::Format(ibT("%d"), row + 1); }
	ibString GetColLabelValue(int col) const { return ibString::Format(ibT("%d"), col + 1); }

	// ------ cell value accessors
	//
	// ⭐ EMPTY AS IT IS SHOWN — a text or a template with no text in any language, a parameter with no name. One
	// answer for the grid's table (ibGridEditorTable::IsEmptyCell), a script's area (IsEmpty) and a text that runs
	// on over the cells beside it (IsCellWrapped, GetCellOverflowCols): this asked the raw value, while the grid's
	// table and the PDF each asked in a way of their own.
	bool IsEmptyCell(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell == nullptr)
			return true;
		return cell->m_fillSetType == ibSpreadsheetFillType_StrParameter
			? cell->m_value.IsEmpty() : ibLocalization::IsEmptyLocalizationString(cell->m_value);
	}

	ibSpreadsheetFillType GetFillType(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr)
			return cell->m_fillSetType;
		return ibSpreadsheetFillType::ibSpreadsheetFillType_StrText;
	}

	void SetCellFillType(int row, int col, ibSpreadsheetFillType type) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_fillSetType = type;
	}

	void GetCellValue(int row, int col, ibString& s) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr)
			s = cell->m_value;
	}

	void SetCellValue(int row, int col, const ibString& s) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_value = s;
	}

	//special string return
	ibString GetCellValue(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr)
			return cell->m_value;
		return ibString();
	}

	void GetCellDetailsParameter(int row, int col, ibString& s) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr)
			s = cell->GetParameter();
	}

	void SetCellDetailsParameter(int row, int col, const ibString& s) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->SetParameter(s);
	}

	void SetCellDetails(int row, int col, const ibVariant& value) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->SetDetails(value);
	}

	//special string return
	ibString GetCellDetailsParameter(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr)
			return cell->GetParameter();
		return ibString();
	}

	// How a value put into the cell is written (ibSpreadsheetCellDescription::m_format) — empty for a cell nobody made.
	ibString GetCellFormat(int row, int col) const {
		const ibSpreadsheetCellDescription* cell = GetCell(row, col);
		if (cell != nullptr)
			return cell->m_format;
		return ibString();
	}

	void SetCellFormat(int row, int col, const ibString& format) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell != nullptr)
			cell->m_format = format;
	}

	// The whole cell at once, from a description of one — found once instead of once per thing it says.
	// Its place and its span stay its own: a span is set by SetCellSize, which marks what it covers.
	void SetCell(int row, int col, const ibSpreadsheetCellDescription& desc) {
		ibSpreadsheetCellDescription* cell = GetOrCreateCell(row, col);
		if (cell == nullptr)
			return;
		const int rowSize = cell->m_row_size, colSize = cell->m_col_size;
		cell->SetCell(&desc);
		cell->m_style = ShareStyle(desc.m_style);
		cell->m_row_size = rowSize;
		cell->m_col_size = colSize;
	}

	bool operator == (const ibSpreadsheetDescription& rhs) const {

		if (m_cellAt != rhs.m_cellAt)
			return false;

		if (m_rowAreaAt != rhs.m_rowAreaAt || m_colAreaAt != rhs.m_colAreaAt)
			return false;

		if (m_rowBrakeAt != rhs.m_rowBrakeAt || m_colBrakeAt != rhs.m_colBrakeAt)
			return false;

		// ⚠ SIZES AND GROUPS COUNT TOO — they were both missing.
		//
		// A row's height and a column's width are stored, serialised and looked at; two sheets
		// laid out differently were compared equal because only their contents were asked about.
		// And the outline groups had a worse consequence: they gained a serialised form only this
		// week, and a round-trip assertion built on this operator would have stayed GREEN if they
		// were dropped again — an equality that cannot see a field cannot protect it.
		//
		// The index maps beside these vectors are not compared: they are where-to-look, rebuilt
		// from the vectors, and two sheets that agree on every size agree whatever their maps
		// happen to hold. Same reasoning as the read cursors in ibDataNode.
		if (m_rowHeightAt != rhs.m_rowHeightAt || m_colWidthAt != rhs.m_colWidthAt)
			return false;

		if (m_rowGroupAt != rhs.m_rowGroupAt || m_colGroupAt != rhs.m_colGroupAt)
			return false;

		if (m_drawingAt != rhs.m_drawingAt)
			return false;

		return m_freezeRow == rhs.m_freezeRow &&
			m_freezeCol == rhs.m_freezeCol;
	}

private:

	// THE LOOK A CELL IS SET WITH, as the sheet's other cells of that look hold it. Whoever writes a sheet a whole cell at a
	// time (a report) says each one's look anew, and there are a dozen of them to a hundred thousand cells — the last ones
	// first, they are what the next cell looks like. A sheet of more looks than are kept only shares less.
	const ibSharedValue<ibSpreadsheetCellDescription::ibStyle>& ShareStyle(const ibSharedValue<ibSpreadsheetCellDescription::ibStyle>& style) {
		for (size_t i = m_styleAt.size(); i > 0; --i)
			if (m_styleAt[i - 1] == style)
				return m_styleAt[i - 1];
		constexpr size_t kKept = 64;
		if (m_styleAt.size() == kKept)
			m_styleAt.erase(m_styleAt.begin());
		return m_styleAt.emplace_back(style);
	}

	// How far the cell's text, drawn as it stands, goes past the cell on a side it runs to — half of what is over on each
	// for a centred one; none or less, it fits.
	int GetCellOverWidth(int row, int col, const std::function<int(int row, int col)>& textWidth) const {
		int spanCols = 1;
		GetCellSize(row, col, nullptr, &spanCols);
		int over = textWidth(row, col);
		for (int at = col; at < col + spanCols; at++)
			over -= GetColSize(at);
		return over > 0 && GetCell(row, col)->m_style->m_alignHorz == ibAlignmentHorz_Center ? (over + 1) / 2 : over;
	}

	// The empty columns beside the cell, up to `endCol`: past the cell — those after it, before `endCol`; else those before
	// it, `endCol` among them. Empty in every row the cell spans, a cell under a block answered by the block's owner. Before
	// it, and asked with `textWidth`, less those the text of the cell they end at runs on over.
	int GetCellEmptyCols(int row, int col, int endCol, const std::function<int(int row, int col)>& textWidth) const {
		int spanRows = 1, spanCols = 1;
		GetCellSize(row, col, &spanRows, &spanCols);
		const bool after = endCol > col;
		int cols = after ? endCol - col - spanCols : col - endCol;
		for (int r = row; r < row + spanRows; r++) {
			for (int n = 0; n < cols; n++) {
				const int at = after ? col + spanCols + n : col - 1 - n;
				int ownerRow = 0, ownerCol = 0;
				if (GetCellSize(r, at, &ownerRow, &ownerCol) >= 0 || ownerRow > 0 || ownerCol > 0)
					ownerRow = ownerCol = 0;
				ownerRow += r;
				ownerCol += at;
				if (IsEmptyCell(ownerRow, ownerCol))
					continue;

				cols = n;
				if (after || cols == 0 || textWidth == nullptr)
					break;
				// a run across selection is the text's whole, however short it is
				const bool across = GetCellAcrossCols(ownerRow, ownerCol, GetNumberCols()) > 0;
				int taken = 0;
				GetCellOverflowCols(ownerRow, ownerCol, 0, GetNumberCols(), nullptr, &taken, textWidth);
				int over = across || taken == 0 ? 0 : GetCellOverWidth(ownerRow, ownerCol, textWidth);
				for (int c = at + 1; cols > 0 && taken > 0 && (across || over > 0); c++, cols--, taken--)
					over -= GetColSize(c);
				break;
			}
		}
		return cols > 0 ? cols : 0;
	}

	// The cells, in blocks that never move what they hold — see m_cellAt for why.
	class CellBlocks {
	public:
		CellBlocks() = default;
		CellBlocks(const CellBlocks& src) { CopyFrom(src); }
		CellBlocks(CellBlocks&& src) noexcept : m_blocks(std::move(src.m_blocks)), m_size(src.m_size) { src.m_size = 0; }
		CellBlocks& operator=(const CellBlocks& src) {
			if (this != &src) {
				clear();
				CopyFrom(src);
			}
			return *this;
		}
		CellBlocks& operator=(CellBlocks&& src) noexcept {
			if (this != &src) {
				clear();
				m_blocks = std::move(src.m_blocks);
				m_size = src.m_size;
				src.m_size = 0;
			}
			return *this;
		}
		~CellBlocks() { clear(); }

		size_t size() const { return m_size; }
		ibSpreadsheetCellDescription&       operator[](size_t i)       { return *At(i); }
		const ibSpreadsheetCellDescription& operator[](size_t i) const { return *At(i); }

		template <class... Args>
		ibSpreadsheetCellDescription& emplace_back(Args&&... args) {
			size_t block, offset;
			Locate(m_size, block, offset);
			if (block == m_blocks.size())
				m_blocks.emplace_back(new unsigned char[Capacity(block) * sizeof(ibSpreadsheetCellDescription)]);
			ibSpreadsheetCellDescription* const cell = new (m_blocks[block].get() + offset * sizeof(ibSpreadsheetCellDescription))
				ibSpreadsheetCellDescription(std::forward<Args>(args)...);
			++m_size;
			return *cell;
		}

		void clear() {
			for (size_t i = m_size; i > 0; --i)
				At(i - 1)->~ibSpreadsheetCellDescription();
			m_size = 0;
			m_blocks.clear();
		}

		bool operator==(const CellBlocks& rhs) const {
			if (m_size != rhs.m_size)
				return false;
			for (size_t i = 0; i < m_size; ++i)
				if (!((*this)[i] == rhs[i]))
					return false;
			return true;
		}

	private:
		// Blocks 0..3 hold 16, 32, 64 and 128 cells — 240 in all — and every block after them 256.
		static constexpr size_t kFirst = 16, kGrowing = 4, kGrown = 240, kLast = 256;
		static size_t Capacity(size_t block) { return block < kGrowing ? (kFirst << block) : kLast; }
		static void Locate(size_t i, size_t& block, size_t& offset) {
			if (i >= kGrown) {
				block  = kGrowing + (i - kGrown) / kLast;
				offset = (i - kGrown) % kLast;
				return;
			}
			size_t start = 0;
			for (block = 0; i >= start + Capacity(block); ++block)
				start += Capacity(block);
			offset = i - start;
		}

		ibSpreadsheetCellDescription* At(size_t i) const {
			size_t block, offset;
			Locate(i, block, offset);
			return reinterpret_cast<ibSpreadsheetCellDescription*>(m_blocks[block].get() + offset * sizeof(ibSpreadsheetCellDescription));
		}
		void CopyFrom(const CellBlocks& src) {
			try {
				for (size_t i = 0; i < src.m_size; ++i)
					emplace_back(src[i]);
			}
			catch (...) {
				clear();   // the cells made so far are destroyed, not leaked, and the copy says why it failed
				throw;
			}
		}

		std::vector<std::unique_ptr<unsigned char[]>> m_blocks;
		size_t m_size = 0;
	};

	// ⭐ THE CELLS BY THEIR ADDRESS — a flat table of their numbers: the address is the cell's own, read off it, so a place of
	// the table is four bytes. A map of addresses held a node a cell, 80 bytes of it on x64 — half of what the cell itself
	// took (2026-12-29). Open addressing: a taken place is passed on to the next one, at most three places of four are taken.
	class CellIndex {
	public:
		static constexpr size_t npos = static_cast<size_t>(-1);

		void clear() { m_places.clear(); }
		// Room for so many cells, with none of them moved after.
		void reserve(size_t cells) {
			if (cells > m_reserved)
				m_reserved = cells;
		}
		// The cell's number — npos: there is none at that address.
		size_t find(const CellBlocks& cells, int row, int col) const {
			return m_places.empty() ? npos : NumberAt(PlaceOf(cells, row, col));
		}
		// …or the number the next cell made is given, its place taken here.
		size_t emplace(const CellBlocks& cells, int row, int col) {
			if ((cells.size() + 1) * 4 > m_places.size() * 3)
				Grow(cells);
			const size_t place = PlaceOf(cells, row, col);
			if (m_places[place] == 0)
				m_places[place] = static_cast<std::uint32_t>(cells.size() + 1);
			return NumberAt(place);
		}

	private:
		size_t NumberAt(size_t place) const { return m_places[place] == 0 ? npos : m_places[place] - 1; }

		// Where the address stands, or the free place it would take.
		size_t PlaceOf(const CellBlocks& cells, unsigned int row, unsigned int col) const {
			std::uint64_t hash = (static_cast<std::uint64_t>(row) << 32 | col) * 0x9E3779B97F4A7C15ull;
			const size_t mask = m_places.size() - 1;
			for (size_t place = static_cast<size_t>(hash >> 32) & mask; ; place = (place + 1) & mask) {
				if (m_places[place] == 0)
					return place;
				const ibSpreadsheetCellDescription& cell = cells[m_places[place] - 1];
				if (cell.m_row == row && cell.m_col == col)
					return place;
			}
		}

		void Grow(const CellBlocks& cells) {
			size_t places = 16;
			while (places * 3 < std::max(cells.size() + 1, m_reserved) * 4)
				places *= 2;
			m_places.assign(places, 0);
			for (size_t i = 0; i < cells.size(); ++i)
				m_places[PlaceOf(cells, cells[i].m_row, cells[i].m_col)] = static_cast<std::uint32_t>(i + 1);
		}

		std::vector<std::uint32_t> m_places;   // a cell's number, counted from 1; 0 - free. A power of two of them
		size_t m_reserved = 0;
	};

	// default font
	ibFont m_labelFont;

	//size row
	std::vector <ibSpreadsheetRowSizeDescription> m_rowHeightAt;

	//size col
	std::vector <ibSpreadsheetColSizeDescription> m_colWidthAt;

	// WHERE each declared size is, keyed by the line it belongs to — the same arrangement as
	// m_cellIndex below, kept in step by SetRowSize / SetColSize, which are the only two doors
	// that add one. The vectors still OWN the entries in insertion order, which the serializer
	// and GetRowSizeByIdx read by position.
	std::unordered_map<unsigned int, size_t> m_rowSizeIndex;
	std::unordered_map<unsigned int, size_t> m_colSizeIndex;

	// 🛑⭐ A DEQUE, AND THE REASON IS A CRASH. GetOrCreateCell hands out a POINTER INTO this
	// container, and a `std::vector` moves everything it holds the moment it grows — so any
	// pointer taken before a later cell was created pointed at freed memory, and writing through
	// it corrupted the heap.
	//
	// It is not a mistake one caller made. SetCellSize (below) is built that way BY NECESSITY: it
	// takes the owner cell, then creates every cell the merge covers, then writes the span back
	// through the pointer it took first. `sheet_cell` with a colSpan on an empty template did
	// exactly that — one cell became six, the container moved, and the studio died on the next
	// line (dump designer_24140, 2026-09-02; the frame is ibMcpToolSheetCell::Call).
	//
	// ⭐ SO THE FIX IS THE CONTAINER, NOT THE TWO CALLERS. A container that never moves the elements
	// it already holds when it grows at the end — the only way cells are ever added here — keeps
	// every pointer good, and the whole class of defect is gone, including from code nobody has
	// written yet. Insertion order, indexing and equality are what this needs from it.
	//
	// 🛑 …AND IT IS BLOCKS, NOT A DEQUE, because of what a deque costs on MSVC: it keeps ONE element
	// per block for anything larger than eight bytes, so every cell was an allocation of its own, made
	// on the way in and freed on the way out — 400 thousand of each for one payroll sheet (2026-09-12,
	// Debug stack samples). CellBlocks keeps the promise the deque kept and allocates once per block.
	// The blocks grow 16, 32, 64, 128 cells and then 256 at a time, so a one-row area document does
	// not pay for a block it will never fill.
	CellBlocks m_cellAt;

	// WHERE each cell is, found by its address. Kept in step with m_cellAt by the two
	// places that touch it — GetOrCreateCell (insert) and ClearSpreadsheet (drop);
	// nothing else adds or removes a cell, which is what makes one index enough.
	// Copies with the description, so a copied sheet is consistent by construction.
	CellIndex m_cellIndex;

	// …and the looks its cells were set with, each held once (ShareStyle).
	std::vector<ibSharedValue<ibSpreadsheetCellDescription::ibStyle>> m_styleAt;

	// The extent, maintained on insert instead of re-derived by a full scan.
	unsigned int m_maxRow = 0;
	unsigned int m_maxCol = 0;

	//print brake 
	std::vector <unsigned int> m_rowBrakeAt;
	std::vector <unsigned int> m_colBrakeAt;

	//freeze 
	int m_freezeRow = 0, m_freezeCol = 0;

	//area 
	std::vector<ibSpreadsheetAreaDescription> m_rowAreaAt;
	std::vector<ibSpreadsheetAreaDescription> m_colAreaAt;

	std::vector<ibSpreadsheetGroupDescription> m_rowGroupAt;
	std::vector<ibSpreadsheetGroupDescription> m_colGroupAt;

	std::vector<ibSpreadsheetDrawingDescription> m_drawingAt;
	int m_drawingKey = 0;   // the last key given to a drawing (AddDrawing) — never given twice, not even after a clear
};

class CORE_API ibSpreadsheetDescriptionMemory {
public:
	//load & save object in control
	static bool LoadData(class ibReaderMemory& reader, ibSpreadsheetDescription& spreadsheetDesc);
	static bool SaveData(class ibWriterMemory& writer, const ibSpreadsheetDescription& spreadsheetDesc);

	// node form — a genuine blob (whole sheet): a Binary value, the byte writer is
	// contained here, not in the property.
	static bool ReadNode(const class ibDataValue& value, ibSpreadsheetDescription& spreadsheetDesc);
	static bool WriteNode(class ibDataValue& value, const ibSpreadsheetDescription& spreadsheetDesc);

	// …and a PART of it, the rows [first, first + count): their cells and what the rows' bands say of them — a size, a
	// break, an area or a group that starts in them, and the sheet's end, its last break, always — with the columns' bands
	// and the freeze whole. Read back, the part takes the place of what stood in those rows and of the columns' bands: a
	// sheet read a part at a time, and a part edited handed back (the thin client's sheet, 2026-12-03).
	static bool ReadNode(const class ibDataValue& value, ibSpreadsheetDescription& spreadsheetDesc, int first, int count);
	// …and, for a client, with each cell's text as its document shows it - a caption in its language, a parameter by its value,
	// a template filled in - where `shown` says it is shown otherwise than it is stored: the cell then holds it as plain text.
	using ibShownText = std::function<bool(const ibSpreadsheetCellDescription& cell, ibString& text)>;
	static bool WriteNode(class ibDataValue& value, const ibSpreadsheetDescription& spreadsheetDesc, int first, int count,
		const ibShownText& shown = {});
};

#endif  