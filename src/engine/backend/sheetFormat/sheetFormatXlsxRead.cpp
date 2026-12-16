////////////////////////////////////////////////////////////////////////////
//	Description : an Excel workbook, read into our own document
////////////////////////////////////////////////////////////////////////////

// ⭐⭐ THE WORKBOOK BECOMES ONE DOCUMENT, ITS SHEETS SEPARATED BY PAGE BREAKS
// (Max, 2026-08-26). We have no tabs; what a second sheet means here is "this
// part prints separately", and the document already says that. So the sheets are
// laid one under another and a row break is put between them.
//
// ⚠ A ZIP IS READ FORWARD ONLY. ibZipReader hands out entries in the order
// they were stored and cannot seek back, and the parts refer to each other
// (workbook -> rels -> sheets, cells -> sharedStrings). So the pass below COLLECTS
// what it needs into memory first and interprets afterwards — a spreadsheet's
// parts are text and small beside its cells.

#include "backend/sheetFormat/sheetFormatXlsx.h"
#include "core/xml/xmlDocument.h"   // ibXmlDocument - a part read whole
#include "core/core_exception.h"         // ibCoreException - what a part that does not parse is refused with
#include "core/diagnostics/journal.h"   // ibJournalStopwatch / ibJournalInfo — what a read of a book cost, step by step

#include "core/zip/zip.h"                // ibZipReader - the package, entry by entry
#include "core/spreadsheet/spreadsheetObject.h"   // a document read whole — its sheet, and how it goes on paper

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

// A1 -> (row, col), zero-based. Returns false on anything that is not a reference.
bool CellAt(const ibString& ref, int& row, int& col)
{
	col = 0;
	size_t at = 0;
	for (; at < ref.length() && ibIsAlpha(ref[at]); at++)
		col = col * 26 + (ibToUpper(ref[at]) - ibT('A') + 1);

	if (at == 0 || at >= ref.length())
		return false;

	long number = 0;
	if (!ref.Mid(at).ToLong(&number) || number <= 0)
		return false;

	row = static_cast<int>(number) - 1;
	col -= 1;
	return true;
}

// Every part of the package, by name, as the bytes the zip holds — read in one forward pass and handed to the parser
// as they are (ibXmlDocument's bytes): a part made a string first was decoded whole, then encoded back for the parser.
using ibPackage = std::map<ibString, ibMemoryBuffer>;

// ⭐⭐ A PART NAME IS CASE-INSENSITIVE, so there is ONE spelling of it in this file and the entry is
// folded onto it the moment it is read — never compared as it happened to be stored.
//
// 🛑 IT WAS COMPARED AS STORED, and a real workbook stored `xl/SharedStrings.xml` while naming it
// `xl/sharedStrings.xml` in both `[Content_Types].xml` and the relationship that points at it. The
// part was therefore skipped as one we do not read, every `t="s"` cell resolved to nothing, and the
// sheet arrived with its geometry intact and not one word in it (Max, 2026-08-30: *"it does not load
// the header at all"* — it loaded no text anywhere).
//
// ⚠ AND THE LOOKUPS BELOW USE THE SAME KEY. Normalising on the way in and then searching for a
// capital letter would be the same defect one step further along.
ibString PartKey(const ibString& name)
{
	ibString key = name;
	key.Replace(ibT("\\"), ibT("/"));
	if (key.StartsWith(ibT("/")))
		key = key.Mid(1);
	return key.Lower();
}

// ⚠ AND `true` IS `1`. An XSD boolean has FOUR spellings — `1`/`0` and `true`/`false` — Excel writes
// the first pair and other producers write the second, so an attribute compared against one of them
// reads every file that chose the other as "absent". The workbook above says `customHeight="true"`.
bool BoolOf(const ibXmlNode* node, const ibString& attribute, bool absent = false)
{
	const ibString value = node->GetAttribute(attribute, ibEmptyString);
	if (value.IsEmpty())
		return absent;
	return value == ibT("1") || value.IsSameAs(ibT("true"), false);
}

// What a sheet is made of, as far as this reader is concerned: which sheets there are and in what
// order (workbook + its rels), the strings they share, the STYLES they point at, and the sheets.
//
// ⭐⭐ THE STYLES ARE READ NOW, and until they were the reader gave back a document that looked
// nothing like the one written: fills, fonts, borders and alignment all sat in `xl/styles.xml`, the
// cells pointed at them with `s="…"`, and this side read the text alone (Max, 2026-08-30: *"reading
// does not take the styles into account"*). Writing them and not reading them is one format
// implemented twice, in opposite directions, with only one of them finished.
bool IsPartWeRead(const ibString& key)
{
	return key == ibT("xl/workbook.xml")
		|| key == ibT("xl/_rels/workbook.xml.rels")
		|| key == ibT("xl/sharedstrings.xml")
		|| key == ibT("xl/styles.xml")
		|| key.StartsWith(ibT("xl/worksheets/"));
}

// ---------------------------------------------------------------------------
// The look of one cell, as `xl/styles.xml` states it. A cell names an index into
// `cellXfs`; the entry there names a font, a fill and a border by index of their
// own, so the part is read once into flat tables and the cells then cost a lookup.
// ---------------------------------------------------------------------------
struct XlsxStyle {
	ibFont   m_font;
	bool     m_hasFont = false;
	ibColour m_textColour;
	ibColour m_fillColour;
	ibSpreadsheetBorderDescription m_border[4];   // left, right, top, bottom
	bool     m_hasBorder[4] = { false, false, false, false };
	int      m_alignHorz = ibAlignmentHorz_Left;
	int      m_alignVert = ibAlignmentVert_Top;
	bool     m_hasAlign = false;
	bool     m_acrossSelection = false;   // `centerContinuous` — a run Excel centres its text across
	int      m_textOrient = ibOrient_Horizontal;
	ibSpreadsheetCellDescription::ibFitMode m_fitMode = ibSpreadsheetCellDescription::Mode_Auto;
	bool     m_readOnly = false;
};

// Excel's nine line names back to a pen and a width. The names that differ only in
// weight collapse onto the same pen with a wider stroke, which is what the grid draws.
void PenOf(const ibString& name, ibSpreadsheetBorderDescription& border)
{
	border.m_width = 1;

	if (name == ibT("dotted") || name == ibT("hair"))
		border.m_style = ibPenStyle_Dot;
	else if (name == ibT("dashed"))
		border.m_style = ibPenStyle_ShortDash;
	else if (name == ibT("mediumDashed")) {
		border.m_style = ibPenStyle_ShortDash;
		border.m_width = 2;
	}
	else if (name == ibT("dashDot") || name == ibT("dashDotDot"))
		border.m_style = ibPenStyle_DotDash;
	else if (name == ibT("mediumDashDot") || name == ibT("mediumDashDotDot") || name == ibT("slantDashDot")) {
		border.m_style = ibPenStyle_DotDash;
		border.m_width = 2;
	}
	else if (name == ibT("medium") || name == ibT("double")) {
		border.m_style = ibPenStyle_Solid;
		border.m_width = 2;
	}
	else if (name == ibT("thick")) {
		border.m_style = ibPenStyle_Solid;
		border.m_width = 3;
	}
	else
		border.m_style = ibPenStyle_Solid;   // "thin", and anything a later Excel invents
}

// "FFD4E4D4" / "D4E4D4" -> a colour. An INDEXED or THEME colour is not resolved — those need the
// workbook's palette and its theme part, and a wrong colour is worse than the default one.
ibColour ColourOf(const ibXmlNode* node)
{
	if (node == nullptr)
		return ibColour();

	const ibString rgb = node->GetAttribute(ibT("rgb"), ibEmptyString);
	if (rgb.length() < 6)
		return ibColour();

	unsigned long value = 0;
	if (!rgb.Right(6).ToULong(&value, 16))
		return ibColour();

	return ibColour(static_cast<unsigned char>((value >> 16) & 0xFF),
	                static_cast<unsigned char>((value >> 8) & 0xFF),
	                static_cast<unsigned char>(value & 0xFF));
}

const ibXmlNode* ChildNamed(const ibXmlNode* parent, const ibString& name)
{
	for (const ibXmlNode* child = parent != nullptr ? parent->GetChildren() : nullptr;
	     child != nullptr; child = child->GetNext())
		if (child->GetName() == name)
			return child;
	return nullptr;
}

// 🛑⭐ A FONT FLAG IS THE ELEMENT **AND** ITS VALUE, and reading only the first turned every
// document from one producer into struck-through prose.
//
// In OOXML `<b/>` means bold and `<b val="0"/>` means NOT bold — the element carries an optional
// value that DENIES it. Excel simply omits the element when a flag is off, so testing for presence
// works on Excel's own files and on nothing else. LibreOffice writes every flag out explicitly,
// the off ones included: `<b val="false"/><i val="false"/><strike val="false"/>`.
//
// Read by presence, such a font came back bold, italic, underlined AND struck through — all four
// at once, on every cell of the sheet. Reported off the screen (Max, 2026-09-02: *"it keeps putting
// struck-through text"*), with a workbook that says exactly that; one defect standing on four lines
// that all looked right.
bool FontFlag(const ibXmlNode* font, const ibString& name, bool absent = false)
{
	const ibXmlNode* flag = ChildNamed(font, name);
	if (flag == nullptr)
		return absent;

	// Present and unqualified is the ordinary "on"; a value is the denial.
	const ibString value = flag->GetAttribute(ibT("val"), ibEmptyString);
	if (value.IsEmpty())
		return true;

	return !(value == ibT("0") || value.IsSameAs(ibT("false"), false));
}

// ⚠ UNDERLINE IS NOT A FLAG AT ALL — it is a STYLE with a name, and one of the names means none.
// `<u/>` is single, `<u val="double"/>` is double, and `<u val="none"/>` — what a producer writing
// everything out says for an unstyled font — is no underline whatever. The reader above cannot
// answer this one: "none" is neither 0 nor false, so it would read as switched on.
bool Underlined(const ibXmlNode* font)
{
	const ibXmlNode* flag = ChildNamed(font, ibT("u"));
	if (flag == nullptr)
		return false;

	const ibString value = flag->GetAttribute(ibT("val"), ibEmptyString);
	return value.IsEmpty() || !value.IsSameAs(ibT("none"), false);
}

// ⭐ A PART THAT DOES NOT PARSE REFUSES THE FILE — in the parser's words, naming the part (ibXmlDocument::Load).
// Swallowed here, a workbook whose shared strings did not parse was read with every string cell empty, and nobody was
// told (wx's Load under wxLogNull did the same): a half-read workbook is worse than none. An empty part is no document.
bool ParseXml(const ibMemoryBuffer& bytes, const ibString& source, ibXmlDocument& xml)
{
	if (bytes.IsEmpty())
		return false;
	xml.Load(static_cast<const char*>(bytes.GetData()), bytes.GetDataLen(), source);
	return xml.GetRoot() != nullptr;
}

std::vector<XlsxStyle> ReadStyles(const ibMemoryBuffer& bytes, const ibString& source)
{
	std::vector<XlsxStyle> byIndex;
	ibXmlDocument xml;
	if (!ParseXml(bytes, source, xml))
		return byIndex;

	struct Fill  { ibColour m_colour; };
	struct Border { ibSpreadsheetBorderDescription m_side[4]; bool m_has[4] = { false, false, false, false }; };

	std::vector<ibFont>  fonts;
	std::vector<ibColour> fontColours;
	std::vector<Fill>    fills;
	std::vector<Border>  borders;

	// ⚠ THE TABLES ARE INDEXED BY POSITION, SO ONLY THEIR OWN ELEMENTS COUNT. The document keeps the whitespace
	// between elements and the comments, and an indented styles.xml counted as one would give every cell the style
	// of its neighbour.
	for (const ibXmlNode* table = xml.GetRoot()->GetChildren(); table != nullptr; table = table->GetNext()) {
		if (table->GetName() == ibT("fonts")) {
			for (const ibXmlNode* font = table->GetChildren(); font != nullptr; font = font->GetNext()) {
				if (font->GetName() != ibT("font"))
					continue;
				double size = 8.0;
				if (const ibXmlNode* sz = ChildNamed(font, ibT("sz")))
					sz->GetAttribute(ibT("val"), ibT("8")).ToCDouble(&size);
				ibString face;
				if (const ibXmlNode* name = ChildNamed(font, ibT("name")))
					face = name->GetAttribute(ibT("val"), ibEmptyString);

				ibFont made;
				made.m_pointSize = static_cast<int>(size + 0.5);
				made.m_faceName = face;
				made.m_weight = FontFlag(font, ibT("b")) ? ibFONTWEIGHT_BOLD : ibFONTWEIGHT_NORMAL;
				made.m_style = FontFlag(font, ibT("i")) ? ibFONTSTYLE_ITALIC : ibFONTSTYLE_NORMAL;
				made.m_underlined = Underlined(font);
				made.m_strikethrough = FontFlag(font, ibT("strike"));
				fonts.push_back(made);
				fontColours.push_back(ColourOf(ChildNamed(font, ibT("color"))));
			}
		}
		else if (table->GetName() == ibT("fills")) {
			for (const ibXmlNode* fill = table->GetChildren(); fill != nullptr; fill = fill->GetNext()) {
				if (fill->GetName() != ibT("fill"))
					continue;
				Fill made;
				if (const ibXmlNode* pattern = ChildNamed(fill, ibT("patternFill")))
					if (pattern->GetAttribute(ibT("patternType"), ibEmptyString) == ibT("solid"))
						made.m_colour = ColourOf(ChildNamed(pattern, ibT("fgColor")));
				fills.push_back(made);
			}
		}
		else if (table->GetName() == ibT("borders")) {
			static const ibString sideName[4] = { ibT("left"), ibT("right"), ibT("top"), ibT("bottom") };
			for (const ibXmlNode* border = table->GetChildren(); border != nullptr; border = border->GetNext()) {
				if (border->GetName() != ibT("border"))
					continue;
				Border made;
				for (int i = 0; i < 4; i++) {
					const ibXmlNode* side = ChildNamed(border, sideName[i]);
					if (side == nullptr)
						continue;
					const ibString line = side->GetAttribute(ibT("style"), ibEmptyString);
					if (line.IsEmpty() || line == ibT("none"))
						continue;
					made.m_has[i] = true;
					PenOf(line, made.m_side[i]);
					const ibColour colour = ColourOf(ChildNamed(side, ibT("color")));
					if (colour.IsOk())
						made.m_side[i].m_colour = colour;
				}
				borders.push_back(made);
			}
		}
	}

	// …and `cellXfs`, which is what a cell's `s` indexes. Read last, because it points at the three
	// tables above and they must be in hand.
	for (const ibXmlNode* table = xml.GetRoot()->GetChildren(); table != nullptr; table = table->GetNext()) {
		if (table->GetName() != ibT("cellXfs"))
			continue;

		for (const ibXmlNode* xf = table->GetChildren(); xf != nullptr; xf = xf->GetNext()) {
			if (xf->GetName() != ibT("xf"))
				continue;
			XlsxStyle style;
			long index = 0;

			if (xf->GetAttribute(ibT("fontId"), ibT("0")).ToLong(&index)
				&& index >= 0 && static_cast<size_t>(index) < fonts.size()) {
				style.m_font    = fonts[static_cast<size_t>(index)];
				style.m_hasFont = style.m_font.IsOk();
				style.m_textColour = fontColours[static_cast<size_t>(index)];
			}
			if (xf->GetAttribute(ibT("fillId"), ibT("0")).ToLong(&index)
				&& index >= 0 && static_cast<size_t>(index) < fills.size())
				style.m_fillColour = fills[static_cast<size_t>(index)].m_colour;
			if (xf->GetAttribute(ibT("borderId"), ibT("0")).ToLong(&index)
				&& index >= 0 && static_cast<size_t>(index) < borders.size())
				for (int i = 0; i < 4; i++) {
					style.m_hasBorder[i] = borders[static_cast<size_t>(index)].m_has[i];
					style.m_border[i]    = borders[static_cast<size_t>(index)].m_side[i];
				}

			if (const ibXmlNode* align = ChildNamed(xf, ibT("alignment"))) {
				const ibString horz = align->GetAttribute(ibT("horizontal"), ibEmptyString);
				const ibString vert = align->GetAttribute(ibT("vertical"), ibEmptyString);
				if (horz == ibT("center") || horz == ibT("centerContinuous"))
					style.m_alignHorz = ibAlignmentHorz_Center;
				else if (horz == ibT("right"))  style.m_alignHorz = ibAlignmentHorz_Right;
				// …and `centerContinuous` is our alignment across selection: the cells of the run say it as Excel's do
				style.m_acrossSelection = horz == ibT("centerContinuous");
				if (vert == ibT("center"))      style.m_alignVert = ibAlignmentVert_Center;
				else if (vert == ibT("bottom")) style.m_alignVert = ibAlignmentVert_Bottom;
				style.m_hasAlign = !horz.IsEmpty() || !vert.IsEmpty();

				// ⚠ `justify` AND `distributed` HAVE NO PLACE OF THEIR OWN HERE, and both mean the
				// text fills the cell's width — which is `wrapText` by another route, so the cell is
				// confined rather than left to spill.
				const bool spread = horz == ibT("justify") || horz == ibT("distributed")
					|| BoolOf(align, ibT("wrapText"));
				if (spread)
					// ⭐ AND IT IS `Wrap` NOW, WHICH IS WHAT THE FILE ACTUALLY SAID. This read
					// `wrapText` as `Clip` because there was no wrapping mode to read it into, so an
					// imported blank came back with its column headings cut off mid-word — the one
					// placement most of them use. The approximation is gone; the mapping is exact
					// in both directions.
					style.m_fitMode = ibSpreadsheetCellDescription::Mode_Wrap;

				// An angle back to a direction: anything that is not level is drawn vertically here.
				long rotation = 0;
				if (align->GetAttribute(ibT("textRotation"), ibT("0")).ToLong(&rotation) && rotation != 0)
					style.m_textOrient = ibOrient_Vertical;
			}

			if (const ibXmlNode* protect = ChildNamed(xf, ibT("protection")))
				style.m_readOnly = BoolOf(protect, ibT("locked"));

			byIndex.push_back(style);
		}
	}

	return byIndex;
}

bool ReadPackage(std::istream& input, ibPackage& parts)
{
	ibZipReader zip(input);
	for (ibString entry; zip.GetNextEntry(entry); ) {
		const ibString name = PartKey(entry);

		// ⭐ ONLY THE PARTS THIS READER SPEAKS, NAMED — not everything except a list of what to
		// skip. The two read the same on the files we thought of and differently on the rest:
		// a workbook also carries themes, printer settings, drawings, certificates, and
		// xl/calcChain.xml — which is the FORMULA DEPENDENCY GRAPH and on a large sheet rivals
		// the sheet itself in size. Skipping four names left all of those being read into memory
		// to be ignored, which is most of what made a big workbook slow to open.
		if (!IsPartWeRead(name))
			continue;

		// Straight into the part's bytes. A part that does not read whole refuses the file: half a workbook is worse
		// than none.
		if (!zip.ReadEntry(parts[name]))
			return false;
	}

	return !parts.empty();
}

// <sst><si><t>text</t></si>… — the table Excel puts repeated strings in. A cell
// then says t="s" and carries the INDEX.
//
// ⚠ A STRING MAY BE SPLIT ACROSS RUNS (<si><r><t>Total</t></r><r><t> 2026</t></r></si>)
// when part of it is formatted differently — reading only the first <t> silently
// truncates every such cell, which is exactly what a heading looks like.
void ReadSharedStrings(const ibPackage& parts, std::vector<ibString>& strings)
{
	const auto found = parts.find(ibT("xl/sharedstrings.xml"));
	if (found == parts.end())
		return;

	ibXmlDocument xml;
	if (!ParseXml(found->second, found->first, xml))
		return;

	for (ibXmlNode* si = xml.GetRoot()->GetChildren(); si != nullptr; si = si->GetNext()) {
		if (si->GetName() != ibT("si"))
			continue;

		ibString text;
		for (ibXmlNode* part = si->GetChildren(); part != nullptr; part = part->GetNext()) {
			if (part->GetName() == ibT("t"))
				text += part->GetNodeContent();
			else if (part->GetName() == ibT("r")) {
				for (ibXmlNode* run = part->GetChildren(); run != nullptr; run = run->GetNext())
					if (run->GetName() == ibT("t"))
						text += run->GetNodeContent();
			}
		}
		strings.push_back(text);
	}
}

// The sheets, in the order the workbook lists them — which is the order a person
// sees the tabs in, and therefore the order they must be laid out in.
void ReadSheetOrder(const ibPackage& parts, std::vector<ibString>& sheetParts)
{
	// workbook.xml gives each sheet an r:id; the rels part says which file that is.
	std::map<ibString, ibString> targetById;

	ibXmlDocument rels;
	const auto relsPart = parts.find(ibT("xl/_rels/workbook.xml.rels"));
	if (relsPart != parts.end() && ParseXml(relsPart->second, relsPart->first, rels)) {
		for (ibXmlNode* rel = rels.GetRoot()->GetChildren(); rel != nullptr; rel = rel->GetNext()) {
			const ibString id = rel->GetAttribute(ibT("Id"));
			ibString target = rel->GetAttribute(ibT("Target"));
			if (id.IsEmpty() || target.IsEmpty())
				continue;
			if (!target.StartsWith(ibT("/")))
				target = ibT("xl/") + target;
			targetById[id] = PartKey(target);
		}
	}

	ibXmlDocument workbook;
	const auto workbookPart = parts.find(ibT("xl/workbook.xml"));
	if (workbookPart != parts.end() && ParseXml(workbookPart->second, workbookPart->first, workbook)) {
		for (ibXmlNode* node = workbook.GetRoot()->GetChildren(); node != nullptr; node = node->GetNext()) {
			if (node->GetName() != ibT("sheets"))
				continue;
			for (ibXmlNode* sheet = node->GetChildren(); sheet != nullptr; sheet = sheet->GetNext()) {
				const ibString id = sheet->GetAttribute(ibT("r:id"), sheet->GetAttribute(ibT("id")));
				const auto target = targetById.find(id);
				if (target != targetById.end())
					sheetParts.push_back(target->second);
			}
		}
	}

	// A WORKBOOK THAT NAMES NOTHING WE CAN FOLLOW still usually has the first sheet
	// where everyone puts it. Better one sheet than an empty document.
	if (sheetParts.empty() && parts.find(ibT("xl/worksheets/sheet1.xml")) != parts.end())
		sheetParts.push_back(ibT("xl/worksheets/sheet1.xml"));
}

// One worksheet, laid into the document starting at `topRow`. Returns how many
// rows it occupied.
// ⭐⭐ EXCEL HOLDS THE DEPTH ON EVERY LINE, WE HOLD RANGES — the writer flattens the ranges into
// levels, so reading is the same journey backwards: for each depth, every unbroken run of lines at
// that depth or deeper is one group. A run whose lines are all hidden is a group that was closed.
//
// ⚠ THE RUN IS `level >= depth`, NOT `level == depth`. A group with a group inside it holds lines of
// BOTH depths; matched exactly, the outer group would come back in pieces with the inner one cut out
// of its middle.
void GroupsFromLevels(const std::map<int, int>& level, const std::map<int, bool>& hidden,
                      ibSpreadsheetDescription& document, bool rows, int offset)
{
	int deepest = 0;
	for (const auto& at : level)
		deepest = std::max(deepest, at.second);

	for (int depth = 1; depth <= deepest; depth++) {
		int start = -1, end = -1;
		bool allHidden = true;

		const auto close = [&]() {
			if (start < 0)
				return;
			if (rows) document.AddRowGroup(start + offset, end + offset, depth, allHidden);
			else      document.AddColGroup(start, end, depth, allHidden);
			start = -1;
			allHidden = true;
		};

		for (const auto& at : level) {
			if (at.second < depth) {
				close();
				continue;
			}
			if (start < 0 || at.first != end + 1) {
				close();
				start = at.first;
			}
			end = at.first;

			const auto folded = hidden.find(at.first);
			if (folded == hidden.end() || !folded->second)
				allHidden = false;
		}
		close();
	}
}

// A length in Excel's universal measure ("210mm", "21cm", "8.5in", "595pt") in millimetres; 0 — none it knows.
int MillimetresOf(const ibString& measure)
{
	static const struct {
		const ibChar* m_unit;
		double m_millimetres;
	} units[] = { { ibT("mm"), 1.0 }, { ibT("cm"), 10.0 }, { ibT("in"), 25.4 }, { ibT("pt"), 25.4 / 72 },
		{ ibT("pc"), 25.4 / 6 }, { ibT("pi"), 25.4 / 6 } };

	for (const auto& unit : units) {
		ibString number;
		double value = 0.0;
		if (measure.EndsWith(unit.m_unit, &number) && number.ToCDouble(&value) && value > 0.0)
			return static_cast<int>(value * unit.m_millimetres + 0.5);
	}
	return 0;
}

// ⭐ HOW THE SHEET GOES ON PAPER, as Excel keeps it — read over what printParams holds, so what the file leaves out
// stays. The paper by its number (g_xlsxPapers) or its size; the turn; the margins, in inches; the scale a percent, or
// a fit: sheetPr switches it on, pageSetup says the pages it fits to — 1 × 1 the page, 1 × 0 across, 0 × 1 down, more
// pages than one each way the page, ours being one.
void PaperOf(const ibXmlNode* worksheet, ibPrintParameters& printParams)
{
	if (const ibXmlNode* margins = ChildNamed(worksheet, ibT("pageMargins"))) {
		const auto margin = [margins](const ibChar* side, int& millimetres) {
			double inches = 0.0;
			if (margins->GetAttribute(side, ibEmptyString).ToCDouble(&inches) && inches >= 0.0)
				millimetres = static_cast<int>(inches * 25.4 + 0.5);
		};
		margin(ibT("left"), printParams.m_marginLeft);
		margin(ibT("top"), printParams.m_marginTop);
		margin(ibT("right"), printParams.m_marginRight);
		margin(ibT("bottom"), printParams.m_marginBottom);
	}

	const ibXmlNode* setup = ChildNamed(worksheet, ibT("pageSetup"));
	long scale = 100, across = 1, down = 1;
	if (setup != nullptr) {
		const int width = MillimetresOf(setup->GetAttribute(ibT("paperWidth"), ibEmptyString));
		const int height = MillimetresOf(setup->GetAttribute(ibT("paperHeight"), ibEmptyString));
		long code = 0;
		if (width > 0 && height > 0) {
			printParams.m_pageWidth = width;
			printParams.m_pageHeight = height;
		}
		else if (setup->GetAttribute(ibT("paperSize"), ibEmptyString).ToLong(&code)) {
			for (const ibXlsxPaper& paper : g_xlsxPapers) {
				if (paper.m_code == code) {
					printParams.m_pageWidth = paper.m_width;
					printParams.m_pageHeight = paper.m_height;
					break;
				}
			}
		}

		const ibString orientation = setup->GetAttribute(ibT("orientation"), ibEmptyString);
		if (orientation == ibT("landscape"))
			printParams.m_orientation = ibPageOrientation_Landscape;
		else if (orientation == ibT("portrait"))
			printParams.m_orientation = ibPageOrientation_Portrait;

		setup->GetAttribute(ibT("scale"), ibT("100")).ToLong(&scale);
		setup->GetAttribute(ibT("fitToWidth"), ibT("1")).ToLong(&across);
		setup->GetAttribute(ibT("fitToHeight"), ibT("1")).ToLong(&down);
	}

	const ibXmlNode* properties = ChildNamed(worksheet, ibT("sheetPr"));
	const ibXmlNode* fit = ChildNamed(properties, ibT("pageSetUpPr"));
	if (fit != nullptr && BoolOf(fit, ibT("fitToPage"))) {
		printParams.m_scale = across > 0 && down > 0 ? ibPrintScale_FitPage
			: across > 0 ? ibPrintScale_FitWidth
			: down > 0 ? ibPrintScale_FitHeight
			: ibPrintScale_Actual;
	}
	else if (scale != 100) {
		printParams.m_scale = ibPrintScale_Percent;
		printParams.m_scalePercent = static_cast<int>(std::clamp<long>(scale, g_scalePercentMin, g_scalePercentMax));
	}
	else
		printParams.m_scale = ibPrintScale_Actual;
}

int ReadSheet(const ibMemoryBuffer& bytes, const ibString& source, const std::vector<ibString>& strings,
              const std::vector<XlsxStyle>& styles, ibSpreadsheetDescription& document, ibPrintParameters& printParams,
              int topRow, ibJournalStopwatch& parsed)
{
	ibXmlDocument xml;
	parsed.Resume();
	const bool read = ParseXml(bytes, source, xml);
	parsed.Pause();
	if (!read)
		return 0;

	int usedRows = 0;
	std::map<int, int> rowLevel, colLevel;
	std::map<int, bool> rowHidden, colHidden;

	// ⭐⭐ A SIZE IS READ AGAINST THE SHEET'S OWN DEFAULT, because that is the only thing the two
	// programs measure alike: a row of the default height is ONE LINE of the default font in both,
	// whatever number each writes for it. This workbook says 11.429 and Excel says 15 and ours says
	// 15 — taken as a number, its rows arrive a third too short; taken as a RATIO to what the sheet
	// itself calls normal, a row of ordinary height stays ordinary and a double one stays double.
	//
	// (This is the same rule the writer states from the other side, where it declares OUR defaults in
	// `sheetFormatPr` so the far side has something to measure against. Our own files scale by one.)
	double theirRow = s_defaultRowHeight;
	double theirCol = s_defaultColWidth / 7.0;

	if (const ibXmlNode* format = ChildNamed(xml.GetRoot(), ibT("sheetFormatPr"))) {
		double value = 0.0;
		if (format->GetAttribute(ibT("defaultRowHeight"), ibEmptyString).ToCDouble(&value) && value > 0.0)
			theirRow = value;
		if (format->GetAttribute(ibT("defaultColWidth"), ibEmptyString).ToCDouble(&value) && value > 0.0)
			theirCol = value;
	}

	const double rowScale = s_defaultRowHeight / theirRow;
	const double colScale = s_defaultColWidth / theirCol;

	// How it goes on paper — the FIRST sheet's, as its frozen panes below: the document has one paper.
	if (topRow == 0)
		PaperOf(xml.GetRoot(), printParams);

	for (ibXmlNode* node = xml.GetRoot()->GetChildren(); node != nullptr; node = node->GetNext()) {

		// --- frozen panes ----------------------------------------------------------
		// Only from the FIRST sheet: the document has one pair of frozen edges and the
		// sheets are laid one under another, so a later sheet's split would land on rows
		// that belong to the one before it.
		if (node->GetName() == ibT("sheetViews") && topRow == 0) {
			for (ibXmlNode* view = node->GetChildren(); view != nullptr; view = view->GetNext()) {
				const ibXmlNode* pane = ChildNamed(view, ibT("pane"));
				if (pane == nullptr)
					continue;
				long split = 0;
				if (pane->GetAttribute(ibT("xSplit"), ibT("0")).ToLong(&split) && split > 0)
					document.SetColFreeze(static_cast<int>(split));
				if (pane->GetAttribute(ibT("ySplit"), ibT("0")).ToLong(&split) && split > 0)
					document.SetRowFreeze(static_cast<int>(split));
			}
			continue;
		}

		// --- where the pages end -----------------------------------------------------
		// ⭐ A BREAK IS A FACT ABOUT THE DOCUMENT, and it was travelling one way only: written into
		// every workbook we save and read back out of none of them, so a file saved with its pages
		// laid out came home flat. `id` is the index of the first line of the NEW page, and so is
		// ours (Max, 2026-11-26) — taken as it is. The sheet's rows are read by now (the breaks
		// follow sheetData), and AddRowBrake stands the sheet's end on the last of them.
		if (node->GetName() == ibT("rowBreaks") || node->GetName() == ibT("colBreaks")) {
			const bool rows = node->GetName() == ibT("rowBreaks");

			for (ibXmlNode* brk = node->GetChildren(); brk != nullptr; brk = brk->GetNext()) {
				long at = 0;
				if (brk->GetName() != ibT("brk")
					|| !brk->GetAttribute(ibT("id"), ibT("0")).ToLong(&at) || at <= 0)
					continue;

				if (rows) document.AddRowBrake(topRow + static_cast<int>(at));
				else if (topRow == 0) document.AddColBrake(static_cast<int>(at));
			}
			continue;
		}

		// --- column widths, and where a column sits in the outline -------------------
		if (node->GetName() == ibT("cols")) {
			for (ibXmlNode* col = node->GetChildren(); col != nullptr; col = col->GetNext()) {
				long from = 0, to = 0;
				double width = 0.0;
				if (!col->GetAttribute(ibT("min"), ibT("0")).ToLong(&from) ||
					!col->GetAttribute(ibT("max"), ibT("0")).ToLong(&to))
					continue;

				const bool sized = col->GetAttribute(ibT("width"), ibEmptyString).ToCDouble(&width) && width > 0.0;
				const bool folded = BoolOf(col, ibT("hidden"));

				long depth = 0;
				col->GetAttribute(ibT("outlineLevel"), ibT("0")).ToLong(&depth);

				for (long at = from; at <= to && at > 0; at++) {
					const int index = static_cast<int>(at) - 1;
					// A hidden column is a width of nothing here, which is what «Hide» leaves behind.
					if (folded)
						document.SetColSize(index, 0);
					else if (sized)
						document.SetColSize(index, static_cast<int>(width * colScale + 0.5));

					if (depth > 0)
						colLevel[index] = static_cast<int>(depth);
					if (folded)
						colHidden[index] = true;
				}
			}
			continue;
		}

		if (node->GetName() != ibT("sheetData"))
			continue;

		// --- the cells --------------------------------------------------------------
		for (ibXmlNode* row = node->GetChildren(); row != nullptr; row = row->GetNext()) {
			if (row->GetName() != ibT("row"))
				continue;

			long rowNumber = 0;
			if (!row->GetAttribute(ibT("r"), ibT("0")).ToLong(&rowNumber) || rowNumber <= 0)
				continue;

			const int documentRow = topRow + static_cast<int>(rowNumber) - 1;
			usedRows = std::max(usedRows, static_cast<int>(rowNumber));

			// The height comes across against the sheet's own default (see `rowScale` above), and a
			// hidden row is a height of nothing, as «Hide» leaves it.
			//
			// ⚠ ONLY A HEIGHT SOMEBODY SET — `customHeight`. Excel writes `ht` on every row it has laid
			// out, the ones it fitted to their text included; read as a height of its own, each of those
			// would lose its automatic height here (spreadsheetDescription.h, HasRowSize) and stop
			// following its text the moment the workbook was opened.
			const bool folded = BoolOf(row, ibT("hidden"));

			double height = 0.0;
			if (folded)
				document.SetRowSize(documentRow, 0);
			else if (BoolOf(row, ibT("customHeight"))
				&& row->GetAttribute(ibT("ht"), ibEmptyString).ToCDouble(&height) && height > 0.0)
				document.SetRowSize(documentRow, static_cast<int>(height * rowScale + 0.5));

			long depth = 0;
			if (row->GetAttribute(ibT("outlineLevel"), ibT("0")).ToLong(&depth) && depth > 0)
				rowLevel[static_cast<int>(rowNumber) - 1] = static_cast<int>(depth);
			if (folded)
				rowHidden[static_cast<int>(rowNumber) - 1] = true;

			for (ibXmlNode* cell = row->GetChildren(); cell != nullptr; cell = cell->GetNext()) {
				if (cell->GetName() != ibT("c"))
					continue;

				int cellRow = 0, cellCol = 0;
				if (!CellAt(cell->GetAttribute(ibT("r")), cellRow, cellCol))
					continue;

				const ibString type = cell->GetAttribute(ibT("t"), ibT("n"));

				ibString value;
				for (ibXmlNode* part = cell->GetChildren(); part != nullptr; part = part->GetNext()) {
					// ⚠ <v> IS TAKEN AND <f> IS NOT. A cell may carry a formula and the
					// value the other program last computed for it; we do not evaluate
					// formulas, so the value is what a person saw there — and a formula
					// dropped into a cell as text would be a lie about what it is.
					if (part->GetName() == ibT("v"))
						value = part->GetNodeContent();
					else if (part->GetName() == ibT("is")) {
						for (ibXmlNode* inline_ = part->GetChildren(); inline_ != nullptr; inline_ = inline_->GetNext())
							if (inline_->GetName() == ibT("t"))
								value += inline_->GetNodeContent();
					}
				}

				if (type == ibT("s")) {
					long index = 0;
					if (value.ToLong(&index) && index >= 0 && static_cast<size_t>(index) < strings.size())
						value = strings[static_cast<size_t>(index)];
					else
						value.clear();
				}

				// ⭐ A CELL WITH NO TEXT IS STILL A CELL once styles are read: a filled band, a ruled
				// box, a heading's underline — none of them carry a word. Skipped on the value
				// alone, the sheet came back with its shape but none of its markings.
				long styleAt = 0;
				const bool hasStyle = cell->GetAttribute(ibT("s"), ibEmptyString).ToLong(&styleAt)
					&& styleAt >= 0 && static_cast<size_t>(styleAt) < styles.size();

				if (value.IsEmpty() && !hasStyle)
					continue;

				const int at = topRow + cellRow;
				if (!value.IsEmpty())
					document.SetCellValue(at, cellCol, value);

				if (!hasStyle)
					continue;

				const XlsxStyle& style = styles[static_cast<size_t>(styleAt)];

				if (style.m_hasFont)
					document.SetCellFont(at, cellCol, style.m_font);
				if (style.m_textColour.IsOk())
					document.SetCellTextColour(at, cellCol, style.m_textColour);
				if (style.m_fillColour.IsOk())
					document.SetCellBackgroundColour(at, cellCol, style.m_fillColour);
				if (style.m_hasAlign)
					document.SetCellAlignment(at, cellCol, style.m_alignHorz, style.m_alignVert);
				if (style.m_acrossSelection)
					document.SetCellAcrossSelection(at, cellCol);

				document.SetCellTextOrient(at, cellCol, style.m_textOrient);
				document.SetCellFitMode(at, cellCol, style.m_fitMode);
				document.SetCellReadOnly(at, cellCol, style.m_readOnly);

				if (style.m_hasBorder[0]) document.SetCellBorderLeft(at, cellCol, style.m_border[0]);
				if (style.m_hasBorder[1]) document.SetCellBorderRight(at, cellCol, style.m_border[1]);
				if (style.m_hasBorder[2]) document.SetCellBorderTop(at, cellCol, style.m_border[2]);
				if (style.m_hasBorder[3]) document.SetCellBorderBottom(at, cellCol, style.m_border[3]);
			}
		}
	}

	GroupsFromLevels(rowLevel, rowHidden, document, true, topRow);
	if (topRow == 0)
		GroupsFromLevels(colLevel, colHidden, document, false, 0);

	// --- merged cells ---------------------------------------------------------------
	for (ibXmlNode* node = xml.GetRoot()->GetChildren(); node != nullptr; node = node->GetNext()) {
		if (node->GetName() != ibT("mergeCells"))
			continue;

		for (ibXmlNode* merge = node->GetChildren(); merge != nullptr; merge = merge->GetNext()) {
			const ibString ref = merge->GetAttribute(ibT("ref"));
			const int colon = ref.Find(ibT(':'));
			if (colon == ibNOT_FOUND)
				continue;

			int fromRow = 0, fromCol = 0, toRow = 0, toCol = 0;
			if (!CellAt(ref.Left(colon), fromRow, fromCol) || !CellAt(ref.Mid(colon + 1), toRow, toCol))
				continue;

			document.SetCellSize(topRow + fromRow, fromCol, toRow - fromRow + 1, toCol - fromCol + 1);
		}
	}

	return usedRows;
}

} // namespace

// The workbook read: its sheets into one, how the first goes on paper into printParams.
static bool ReadWorkbook(std::istream& input, ibSpreadsheetDescription& sheet, ibPrintParameters& printParams)
{
	// Its stages timed — what of a workbook takes the time (a debug build's journal).
	ibJournalStopwatch unpacked, said, styled, filled, parsed, handed;

	unpacked.Resume();
	ibPackage parts;
	const bool opened = ReadPackage(input, parts);
	unpacked.Pause();
	if (!opened)
		return false;

	std::vector<ibString> sheetParts;
	ReadSheetOrder(parts, sheetParts);
	if (sheetParts.empty())
		return false;   // nothing in this file is a worksheet

	said.Resume();
	std::vector<ibString> strings;
	ReadSharedStrings(parts, strings);
	said.Pause();

	styled.Resume();
	const auto stylePart = parts.find(ibT("xl/styles.xml"));
	const std::vector<XlsxStyle> styles = stylePart != parts.end()
		? ReadStyles(stylePart->second, stylePart->first) : std::vector<XlsxStyle>();
	styled.Pause();

	// ⚠ FILLED INTO A DOCUMENT OF ITS OWN and handed over only once it is whole: a
	// caller that gets false must be free to keep the document it already had, and
	// a half-read workbook is worse than none.
	ibSpreadsheetDescription read;

	filled.Resume();
	int topRow = 0;
	for (size_t at = 0; at < sheetParts.size(); at++) {
		const auto part = parts.find(sheetParts[at]);
		if (part == parts.end())
			continue;

		const int top = topRow;
		const int used = ReadSheet(part->second, part->first, strings, styles, read, printParams, topRow, parsed);
		topRow += std::max(used, 1);

		// ⭐ A PAGE STARTS WITH EVERY SHEET BUT THE FIRST — that is what makes the
		// workbook's tabs into this document's pages. Placed once the sheet is read, so the
		// sheet's end stands below it (AddRowBrake): placed before, it was the end.
		if (at > 0 && top > 0)
			read.AddRowBrake(top);
	}

	// ⚠ MOVED, NOT COPIED: a copy's cell makes a font of its own (ibSpreadsheetCellDescription::SetCell) — a GDI font,
	// where this reading shares one of a style's among all its cells. A sheet of 46 thousand cells copied ran the
	// process out of them (CreateFont failed, the client hung, 2026-10-08).
	filled.Pause();
	handed.Resume();
	sheet = std::move(read);
	handed.Pause();

	ibJournalInfo(ibT("sheet"), ibT("xlsx read: %u parts unpacked %lld ms, %u strings %lld ms, %u styles %lld ms, %d rows filled %lld ms (the XML parsed %lld ms), handed %lld ms"),
		static_cast<unsigned>(parts.size()), unpacked.Ms(), static_cast<unsigned>(strings.size()), said.Ms(),
		static_cast<unsigned>(styles.size()), styled.Ms(), topRow, filled.Ms(), parsed.Ms(), handed.Ms());
	return true;
}

bool ibSheetFormatXlsx::Read(std::istream& input, ibSpreadsheetDescription& sheet) const
{
	ibPrintParameters printParams;
	return ReadWorkbook(input, sheet, printParams);
}

bool ibSheetFormatXlsx::Read(std::istream& input, ibSpreadsheetObject& document) const
{
	// ⚠ Handed over once the workbook is read whole, the sheet MOVED (ReadWorkbook); its paper over our default.
	ibSpreadsheetDescription sheet;
	ibPrintParameters printParams;
	if (!ReadWorkbook(input, sheet, printParams))
		return false;
	document.GetSpreadsheetDesc() = std::move(sheet);
	document.SetPrintParameters(printParams);
	return true;
}
