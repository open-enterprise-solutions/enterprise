// =============================================================================
// A PDF drawn here and read back by a reader of its own: the cross-reference table walked to every object, the page
// tree walked to every page, the streams inflated, the text read off each page's drawing. The reader knows the format,
// not the code that wrote it; what each page must say is written as a literal beside the drawing that says it.
// =============================================================================

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <locale>      // std::locale::classic — PageScale
#include <map>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include "backend/sheetFormat/sheetFormatPdf.h"
#include "core/description/spreadsheetDescription.h"
#include "core/fileSystem.h"
#include "core/graphics/fontFace.h"
#include "core/memory/compression.h"
#include "core/memory/memoryBuffer.h"
#include "core/pdf/pdfDocument.h"
#include "core/spreadsheet/sheetFormat.h"
#include "core/spreadsheet/spreadsheetObject.h"

namespace {

// A font the program ships (fonts/ in the tree, found as the program finds it).
std::string ShippedFont(const char* name)
{
	const ibString folder = ibProgramSubfolder(ibT("fonts"));
	std::ifstream file(ibPathOf(folder + ibFILE_SEP_PATH + ibString::FromUTF8(name)), std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

// Font files packed into one collection (.ttc) as the format lays one out: its header with each face's place, then
// each face's table directory with its tables after it, every record pointing into the whole file.
std::string Collection(const std::vector<std::string>& fonts)
{
	const auto get = [](const std::string& bytes, size_t at, size_t width) {
		uint32_t value = 0;
		for (size_t k = 0; k < width; ++k)
			value = (value << 8) | static_cast<unsigned char>(bytes[at + k]);
		return value;
	};
	const auto put = [](std::string& bytes, size_t at, uint32_t value) {
		for (size_t k = 0; k < 4; ++k)
			bytes[at + k] = static_cast<char>(value >> (24 - 8 * k));
	};

	std::string collection("ttcf\0\1\0\0", 8);
	collection.append(4 + 4 * fonts.size(), '\0');
	put(collection, 8, static_cast<uint32_t>(fonts.size()));
	for (size_t face = 0; face < fonts.size(); ++face) {
		const std::string& font = fonts[face];
		const size_t at = collection.size();
		put(collection, 12 + 4 * face, static_cast<uint32_t>(at));
		const size_t tables = get(font, 4, 2);
		collection.append(font, 0, 12 + 16 * tables);
		for (size_t record = 12; record < 12 + 16 * tables; record += 16) {
			collection.resize((collection.size() + 3) / 4 * 4, '\0');
			put(collection, at + record + 8, static_cast<uint32_t>(collection.size()));
			collection.append(font, get(font, record + 8, 4), get(font, record + 12, 4));
		}
	}
	return collection;
}

// How wide a text is at 10 pt in a font's face, measured in a document of its own; -1 when the face is not taken.
double WidthIn(const std::string& font, int index, const ibString& text)
{
	std::ostringstream out(std::ios::binary);
	ibPdfDocument pdf(out);
	const int number = pdf.AddFont(font, index);
	if (number == ibNOT_FOUND)
		return -1;
	pdf.SetFont(number, 10);
	double width = 0;
	pdf.GetTextExtent(text, &width);
	return width;
}

class PdfReader {
public:

	explicit PdfReader(std::string bytes) : m_bytes(std::move(bytes)) {}

	// Every object the table names, found where it says each one starts; false at the first that is not there.
	bool Read() {
		if (m_bytes.rfind("%PDF-", 0) != 0)
			return false;
		const size_t start = m_bytes.rfind("startxref");
		if (start == std::string::npos)
			return false;
		const size_t table = std::stoul(m_bytes.substr(start + 9));
		if (m_bytes.compare(table, 4, "xref") != 0)
			return false;
		std::istringstream in(m_bytes.substr(table + 4));
		int first = 0, count = 0;
		in >> first >> count;
		for (int number = first; number < first + count; ++number) {
			std::string offset, generation, kind;
			in >> offset >> generation >> kind;
			if (kind != "n")
				continue;
			const size_t at = std::stoul(offset);
			const std::string head = std::to_string(number) + " 0 obj";
			if (m_bytes.compare(at, head.size(), head) != 0)
				return false;
			m_offsets[number] = at + head.size();
		}
		std::string word;
		while (in >> word && word != "trailer") {}
		std::getline(in, m_trailer, '\0');
		return !m_offsets.empty();
	}

	// An object's own text — a stream's dictionary without its bytes.
	std::string Object(int number) const {
		const auto found = m_offsets.find(number);
		if (found == m_offsets.end())
			return std::string();
		const size_t end = m_bytes.find("endobj", found->second);
		const size_t stream = m_bytes.find("stream", found->second);
		return m_bytes.substr(found->second, std::min(end, stream) - found->second);
	}

	// A stream's bytes, inflated when they say they are deflated; its length, when it is another object, read there.
	std::string Stream(int number) const {
		const std::string dictionary = Object(number);
		const size_t at = m_offsets.at(number) + dictionary.size() + 6;   // "stream"
		const size_t data = at + (m_bytes.compare(at, 2, "\r\n") == 0 ? 2 : 1);
		std::smatch length;
		size_t size = 0;
		if (std::regex_search(dictionary, length, std::regex(R"(/Length\s+(\d+)\s+0\s+R)")))
			size = std::stoul(Object(std::stoi(length[1])));
		else if (std::regex_search(dictionary, length, std::regex(R"(/Length\s+(\d+))")))
			size = std::stoul(length[1]);
		const std::string bytes = m_bytes.substr(data, size);
		if (dictionary.find("/FlateDecode") == std::string::npos)
			return bytes;
		ibMemoryBuffer inflated;
		if (!ibZlibInflate(bytes.data(), bytes.size(), inflated))
			return std::string();
		return std::string(static_cast<const char*>(inflated.GetData()), inflated.GetDataLen());
	}

	static int Ref(const std::string& text, const char* key) {
		std::smatch found;
		return std::regex_search(text, found, std::regex(std::string(key) + R"(\s+(\d+)\s+0\s+R)")) ? std::stoi(found[1]) : 0;
	}

	// The pages in their order, the page tree walked from the catalog.
	std::vector<int> Pages() const {
		std::vector<int> pages;
		Walk(Ref(Object(Ref(m_trailer, "/Root")), "/Pages"), pages);
		return pages;
	}

	// What a page says: each string it shows — two bytes a character, as Identity-H over Unicode writes them —
	// one line each.
	ibString Text(int page) const {
		const std::string drawing = Stream(Ref(Object(page), "/Contents"));
		static const std::regex shown(R"(<([0-9A-Fa-f]*)>\s*Tj)");
		ibString text;
		for (std::sregex_iterator it(drawing.begin(), drawing.end(), shown), end; it != end; ++it) {
			const std::string hex = (*it)[1];
			if (!text.IsEmpty())
				text += ibChar('\n');
			for (size_t k = 0; k + 4 <= hex.size(); k += 4)
				text += static_cast<ibChar>(std::stoul(hex.substr(k, 4), nullptr, 16));
		}
		return text;
	}

	const std::string& Bytes() const { return m_bytes; }

private:

	void Walk(int node, std::vector<int>& pages) const {
		const std::string text = Object(node);
		if (text.find("/Kids") == std::string::npos) {
			pages.push_back(node);
			return;
		}
		const std::string kids = text.substr(text.find("/Kids"));
		static const std::regex reference(R"((\d+)\s+0\s+R)");
		const std::string list = kids.substr(0, kids.find(']'));
		for (std::sregex_iterator it(list.begin(), list.end(), reference), end; it != end; ++it)
			Walk(std::stoi((*it)[1]), pages);
	}

	std::string m_bytes;
	std::map<int, size_t> m_offsets;
	std::string m_trailer;
};

std::string Written(const ibSpreadsheetDescription& sheet)
{
	std::ostringstream out(std::ios::binary);
	EXPECT_TRUE(ibSheetFormatPdf().Write(out, sheet));
	return out.str();
}

// …and as a document holding the sheet is written, on the paper it says — through the format a file's name finds, as
// Save as writes one.
std::string WrittenDocument(const ibSpreadsheetDescription& sheet, const ibPrintParameters& paper)
{
	auto document = std::make_shared<ibSpreadsheetObject>();
	document->GetSpreadsheetDesc() = sheet;
	document->SetPrintParameters(paper);
	const ibSheetFormat* format = ibSheetFormatFor(ibT("act.pdf"));
	EXPECT_NE(format, nullptr);
	std::ostringstream out(std::ios::binary);
	EXPECT_TRUE(format != nullptr && format->Write(out, *document));
	return out.str();
}

// The defaults at a scale of their own.
ibPrintParameters ScaledBy(ibPrintScale scale, int percent = 100)
{
	ibPrintParameters paper;
	paper.m_scale = scale;
	paper.m_scalePercent = percent;
	return paper;
}

// The scale a page is drawn at: the matrix its drawing starts with (`a 0 0 d e f cm`), its `a`; 0 when there is none.
double PageScale(const PdfReader& reader, int page)
{
	const std::string drawing = reader.Stream(PdfReader::Ref(reader.Object(page), "/Contents"));
	std::smatch matrix;
	if (!std::regex_search(drawing, matrix, std::regex(R"(([-\d.]+)\s+0\s+0\s+([-\d.]+)\s+[-\d.]+\s+[-\d.]+\s+cm)")))
		return 0;
	// The page's number is written with a point, whatever the machine's own mark is (std::stod reads by that one).
	std::istringstream number(matrix[1]);
	number.imbue(std::locale::classic());
	double scale = 0;
	number >> scale;
	return scale;
}

// A sheet of 15 columns of 70 — 1050 of the sheet's pixels across a page 718 wide — and `rows` rows, each named in its
// first column; the last column says where the sheet ends.
ibSpreadsheetDescription WideSheet(int rows)
{
	ibSpreadsheetDescription sheet;
	for (int row = 0; row < rows; ++row)
		sheet.SetCellValue(row, 0, ibString::Format(ibT("Row %d"), row));
	sheet.SetCellValue(0, 14, ibT("Last"));
	return sheet;
}

} // namespace

TEST(PdfDocument, TwoPagesAreReadBackWithTheirText)
{
	const std::string font = ShippedFont("LiberationSans-Regular.ttf");
	ASSERT_FALSE(font.empty()) << "fonts/LiberationSans-Regular.ttf is part of the tree";

	std::ostringstream out(std::ios::binary);
	{
		ibPdfDocument pdf(out);
		const int sans = pdf.AddFont(font);
		ASSERT_NE(sans, ibNOT_FOUND);
		pdf.SetFont(sans, 10);
		pdf.StartPage(595.28, 841.89);
		pdf.SetBrush(ibColour(255, 240, 200));
		pdf.DrawRectangle(30, 30, 200, 20);
		pdf.SetPen(ibColour(0, 0, 0), 0.75, { 3, 2 });
		pdf.DrawLine(30, 50, 230, 50);
		pdf.DrawText(ibT("Invoice"), 32, 32);
		pdf.StartPage(595.28, 841.89);
		pdf.DrawText(ibString(ibT("\u0421\u0443\u043C\u043C\u0430: 1 200,00")), 32, 32);
		pdf.DrawRotatedText(ibT("Up"), 100, 200, 90);
		ASSERT_TRUE(pdf.Close());
	}

	PdfReader reader(out.str());
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 2u);
	EXPECT_EQ(reader.Text(pages[0]), ibString(ibT("Invoice")));
	EXPECT_EQ(reader.Text(pages[1]), ibString(ibT("\u0421\u0443\u043C\u043C\u0430: 1 200,00\nUp")));
}

TEST(PdfDocument, TheFontGoesInWithOnlyTheGlyphsDrawn)
{
	const std::string font = ShippedFont("LiberationSans-Regular.ttf");
	ASSERT_FALSE(font.empty());

	std::ostringstream out(std::ios::binary);
	{
		ibPdfDocument pdf(out);
		pdf.SetFont(pdf.AddFont(font), 12);
		pdf.StartPage(200, 100);
		pdf.DrawText(ibT("abc"), 10, 10);
		ASSERT_TRUE(pdf.Close());
	}

	PdfReader reader(out.str());
	ASSERT_TRUE(reader.Read());
	EXPECT_NE(reader.Bytes().find("LiberationSans"), std::string::npos);
	EXPECT_NE(reader.Bytes().find("/ToUnicode"), std::string::npos);

	std::smatch file;
	ASSERT_TRUE(std::regex_search(reader.Bytes(), file, std::regex(R"(/FontFile2\s+(\d+)\s+0\s+R)")));
	const std::string program = reader.Stream(std::stoi(file[1]));
	ASSERT_GE(program.size(), 12u);
	EXPECT_EQ(program.substr(0, 4), std::string("\0\1\0\0", 4));   // a TrueType font
	EXPECT_LT(program.size(), font.size() / 2) << "three letters do not carry the whole font";
}

TEST(PdfDocument, TextIsMeasuredInTheFont)
{
	std::ostringstream out(std::ios::binary);
	ibPdfDocument pdf(out);
	EXPECT_EQ(pdf.AddFont("not a font at all"), ibNOT_FOUND);

	pdf.SetFont(pdf.AddFont(ShippedFont("LiberationSans-Regular.ttf")), 10);
	double one = 0, two = 0, height = 0;
	pdf.GetTextExtent(ibT("M"), &one, &height);
	pdf.GetTextExtent(ibT("MM"), &two);
	// Liberation Sans keeps Arial's metrics: an M is 1706 of 2048 to the em, a line 1854 above and 434 below.
	EXPECT_NEAR(one, 1706.0 / 2048 * 10, 0.02);
	EXPECT_NEAR(two, 2 * one, 0.001);
	EXPECT_NEAR(height, (1854.0 + 434.0) / 2048 * 10, 0.02);
	EXPECT_DOUBLE_EQ(pdf.GetCharHeight(), height);
}

// The faces of a collection (.ttc) are taken by their number: each measures and draws as the font file it came from.
TEST(PdfDocument, AFaceIsTakenOutOfACollectionByItsNumber)
{
	const std::string regular = ShippedFont("LiberationSans-Regular.ttf");
	const std::string bold = ShippedFont("LiberationSans-Bold.ttf");
	ASSERT_FALSE(regular.empty());
	ASSERT_FALSE(bold.empty());
	const std::string collection = Collection({ regular, bold });

	const ibString text = ibT("Total 1200");
	ASSERT_NE(WidthIn(regular, 0, text), WidthIn(bold, 0, text)) << "the two faces are told apart by their widths";
	EXPECT_DOUBLE_EQ(WidthIn(collection, 0, text), WidthIn(regular, 0, text));
	EXPECT_DOUBLE_EQ(WidthIn(collection, 1, text), WidthIn(bold, 0, text));
	EXPECT_EQ(WidthIn(collection, 2, text), -1) << "the collection holds two faces";
	EXPECT_EQ(WidthIn(regular, 1, text), -1) << "a font file holds one";

	std::ostringstream out(std::ios::binary);
	{
		ibPdfDocument pdf(out);
		pdf.SetFont(pdf.AddFont(collection, 1), 12);
		pdf.StartPage(200, 100);
		pdf.DrawText(text, 10, 10);
		ASSERT_TRUE(pdf.Close());
	}
	PdfReader reader(out.str());
	ASSERT_TRUE(reader.Read());
	EXPECT_EQ(reader.Text(reader.Pages().front()), text);
	EXPECT_NE(reader.Bytes().find("LiberationSans-Bold"), std::string::npos);
}

// The faces of the folder the program ships, by the names as their files write them, their weight and their slant —
// what the web server declares to a page and the PDF writer looks a cell's font up among.
TEST(FontFace, TheShippedFolderGivesEachFaceByItsNameWeightAndSlant)
{
	std::vector<ibFontFace> faces;
	ibReadFontFaces(ibProgramSubfolder(ibT("fonts")), faces);
	const auto find = [&faces](const char* file) -> const ibFontFace* {
		for (const ibFontFace& face : faces) {
			if (ibPathOf(face.m_path).filename() == file)
				return &face;
		}
		return nullptr;
	};
	EXPECT_EQ(faces.size(), 12u) << "Liberation Sans, Serif and Mono, four faces each; README and LICENSE are no fonts";
	const ibFontFace* regular = find("LiberationSans-Regular.ttf");
	const ibFontFace* boldItalic = find("LiberationMono-BoldItalic.ttf");
	ASSERT_NE(regular, nullptr);
	ASSERT_NE(boldItalic, nullptr);
	EXPECT_EQ(regular->m_family, ibString(ibT("Liberation Sans"))) << "as written, not lowered";
	EXPECT_EQ(regular->m_weight, 400);
	EXPECT_FALSE(regular->m_italic);
	EXPECT_EQ(regular->m_index, 0);
	EXPECT_EQ(boldItalic->m_family, ibString(ibT("Liberation Mono")));
	EXPECT_EQ(boldItalic->m_weight, 700);
	EXPECT_TRUE(boldItalic->m_italic);
}

// A folder below the one named is read too, a collection gives each face by its number, and a file that only bears a
// font's name is left out.
TEST(FontFace, AFolderBelowAndACollectionAreReadAndAFileThatIsNoFontIsNot)
{
	const std::string regular = ShippedFont("LiberationSans-Regular.ttf");
	const std::string bold = ShippedFont("LiberationSans-Bold.ttf");
	ASSERT_FALSE(regular.empty());
	ASSERT_FALSE(bold.empty());

	std::error_code error;
	const std::filesystem::path root = std::filesystem::temp_directory_path(error)
		/ ("oes_font_faces_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directories(root / "more", error);
	ASSERT_FALSE(error);
	const auto write = [](const std::filesystem::path& path, const std::string& bytes) {
		std::ofstream(path, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
	};
	write(root / "more" / "Pair.TTC", Collection({ regular, bold }));
	write(root / "notes.ttf", "not a font at all");

	std::vector<ibFontFace> faces;
	ibReadFontFaces(ibTextOf(root), faces);
	ibReadFontFaces(ibTextOf(root / "absent"), faces);
	std::filesystem::remove_all(root, error);

	ASSERT_EQ(faces.size(), 2u);
	EXPECT_EQ(faces[0].m_index, 0);
	EXPECT_EQ(faces[0].m_weight, 400);
	EXPECT_EQ(faces[1].m_index, 1);
	EXPECT_EQ(faces[1].m_weight, 700);
	EXPECT_EQ(faces[1].m_family, ibString(ibT("Liberation Sans")));
	EXPECT_EQ(ibPathOf(faces[1].m_path).filename(), std::filesystem::path("Pair.TTC"));
}

// A cell's font is found by its name in any case: the face named, not the stand-in a name nobody has would get.
TEST(SheetFormatPdf, ACellsFaceIsFoundByItsNameInAnyCase)
{
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, ibT("Code 1200"));
	ibFont font;
	font.m_faceName = ibT("LIBERATION MONO");
	sheet.SetCellFont(0, 0, font);

	const std::string written = Written(sheet);
	EXPECT_NE(written.find("LiberationMono"), std::string::npos);
}

TEST(SheetFormatPdf, TheFormatIsChosenByTheNameAndOnlyWrites)
{
	const ibSheetFormat* format = ibSheetFormatFor(ibT("report.PDF"));
	ASSERT_NE(format, nullptr);
	EXPECT_EQ(format->GetExtension(), ibString(ibT("pdf")));
	EXPECT_FALSE(format->CanRead());
	EXPECT_TRUE(format->CanWrite());
	EXPECT_NE(ibSheetFormatSaveFilter().find(ibT("*.pdf")), ibString::npos);
	EXPECT_EQ(ibSheetFormatMask().find(ibT("*.pdf")), ibString::npos) << "nothing opens a PDF as a sheet";
}

TEST(SheetFormatPdf, TheCellsAreWrittenRowByRow)
{
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, ibT("Name"));
	sheet.SetCellValue(0, 1, ibString(ibT("\u0421\u0443\u043C\u043C\u0430")));
	sheet.SetCellValue(1, 0, ibT("Tea"));
	sheet.SetCellValue(1, 1, ibT("12.50"));

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 1u);
	EXPECT_EQ(reader.Text(pages[0]), ibString(ibT("Name\n\u0421\u0443\u043C\u043C\u0430\nTea\n12.50")));
}

TEST(SheetFormatPdf, AnEmptySheetIsOneBlankPage)
{
	PdfReader reader(Written(ibSpreadsheetDescription()));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 1u);
	EXPECT_TRUE(reader.Text(pages[0]).IsEmpty());
}

// A4 between margins of 10 mm is 1046 of the sheet's pixels high and 718 wide: 69 rows of 15, 10 columns of 70.
TEST(SheetFormatPdf, ALongSheetIsCutIntoBandsOfRows)
{
	ibSpreadsheetDescription sheet;
	for (int row = 0; row < 200; ++row)
		sheet.SetCellValue(row, 0, ibString::Format(ibT("Row %d"), row));

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 3u);
	EXPECT_TRUE(reader.Text(pages[1]).StartsWith(ibT("Row 69\n")));
	EXPECT_TRUE(reader.Text(pages[2]).StartsWith(ibT("Row 138\n")));
	EXPECT_TRUE(reader.Text(pages[2]).EndsWith(ibT("Row 199")));
}

TEST(SheetFormatPdf, AWideSheetIsCutIntoBandsOfColumnsLeftToRight)
{
	ibSpreadsheetDescription sheet;
	for (int col = 0; col < 15; ++col)
		sheet.SetCellValue(0, col, ibString::Format(ibT("C%d"), col));

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 2u);
	EXPECT_EQ(reader.Text(pages[0]), ibString(ibT("C0\nC1\nC2\nC3\nC4\nC5\nC6\nC7\nC8\nC9")));
	EXPECT_EQ(reader.Text(pages[1]), ibString(ibT("C10\nC11\nC12\nC13\nC14")));
}

// A page starts at a break; the largest is where the sheet ends, which AddRowBrake stood on the last row itself.
TEST(SheetFormatPdf, ABreakTheSheetAsksForStartsAPage)
{
	ibSpreadsheetDescription sheet;
	for (int row = 0; row < 10; ++row)
		sheet.SetCellValue(row, 0, ibString::Format(ibT("Row %d"), row));
	sheet.AddRowBrake(5);

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 2u);
	EXPECT_TRUE(reader.Text(pages[0]).EndsWith(ibT("Row 4")));
	EXPECT_TRUE(reader.Text(pages[1]).StartsWith(ibT("Row 5\n")));
}

// The page would end after row 68, inside a block merged over rows 66 to 70: the block goes over whole.
TEST(SheetFormatPdf, APageDoesNotEndInsideAMergedCell)
{
	ibSpreadsheetDescription sheet;
	for (int row = 0; row < 100; ++row) {
		if (row < 67 || row > 70)
			sheet.SetCellValue(row, 0, ibString::Format(ibT("Row %d"), row));
	}
	sheet.SetCellSize(66, 0, 5, 1);

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 2u);
	EXPECT_TRUE(reader.Text(pages[0]).EndsWith(ibT("Row 65")));
	EXPECT_TRUE(reader.Text(pages[1]).StartsWith(ibT("Row 66\nRow 71")));
}

// …and one wider than the page moves no break: moved to it, the empty margin column before it was a page of its own (#808).
TEST(SheetFormatPdf, ABlockWiderThanThePageLeavesNoBlankPageBeforeIt)
{
	ibSpreadsheetDescription sheet;
	sheet.SetColSize(0, 20);
	sheet.SetCellValue(0, 1, ibT("Act"));
	sheet.SetCellSize(0, 1, 1, 14);
	for (int col = 1; col < 15; ++col)
		sheet.SetCellValue(1, col, ibString::Format(ibT("C%d"), col));

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 2u);
	EXPECT_TRUE(reader.Text(pages[0]).StartsWith(ibT("Act\nC1\n")));
	EXPECT_TRUE(reader.Text(pages[1]).EndsWith(ibT("C14")));
}

// Auto with the cell after it taken, in a row of automatic height: broken into lines, as the screen breaks it
// (IsCellWrapped) — one line of it was drawn and cut at the column before.
TEST(SheetFormatPdf, AutoWithTheCellAfterItTakenBreaksIntoLines)
{
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, ibT("A name much longer than its column"));
	sheet.SetCellValue(0, 1, ibT("100"));

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	const ibString text = reader.Text(reader.Pages().front());
	ASSERT_TRUE(text.EndsWith(ibT("\n100")));
	EXPECT_NE(text.Left(text.Len() - 4).Find(ibChar('\n')), ibNOT_FOUND) << text.ToStdString();
}

// …and where it runs on to the sheet's end and is still wider there (2026-11-26): there is no paper past the last
// column, so it breaks rather than being cut at it. One that fits before the end runs on, on one line.
TEST(SheetFormatPdf, AutoStillWiderAtTheSheetsEndBreaksIntoLines)
{
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, ibT("A name much longer than the whole sheet is wide"));
	sheet.SetCellValue(1, 1, ibT("100"));   // the sheet is two columns wide

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	const ibString text = reader.Text(reader.Pages().front());
	ASSERT_TRUE(text.EndsWith(ibT("\n100")));
	EXPECT_NE(text.Left(text.Len() - 4).Find(ibChar('\n')), ibNOT_FOUND) << text.ToStdString();
}

TEST(SheetFormatPdf, AutoThatFitsBeforeTheSheetsEndRunsOnOnOneLine)
{
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, ibT("Sales (New York)"));
	sheet.SetCellValue(1, 1, ibT("100"));

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	const ibString text = reader.Text(reader.Pages().front());
	ASSERT_TRUE(text.EndsWith(ibT("\n100")));
	EXPECT_EQ(text.Left(text.Len() - 4).Find(ibChar('\n')), ibNOT_FOUND) << text.ToStdString();
}

// Aligned right it runs back over the empty cells before it, centred over both: one line, where it was broken into three.
TEST(SheetFormatPdf, AutoAlignedRightOrCentredRunsOnOnOneLine)
{
	for (const auto align : { ibAlignmentHorz_Right, ibAlignmentHorz_Center }) {
		ibSpreadsheetDescription sheet;
		sheet.SetCellValue(0, 2, ibT("Head of department"));
		sheet.SetCellAlignment(0, 2, align, ibAlignmentVert_Top);
		sheet.SetCellValue(1, 4, ibT("100"));

		PdfReader reader(Written(sheet));
		ASSERT_TRUE(reader.Read());
		EXPECT_EQ(reader.Text(reader.Pages().front()), ibT("Head of department\n100"));
	}
}

// A word wider than its column is cut between its letters, every piece kept.
TEST(SheetFormatPdf, AWordWiderThanItsColumnIsCutBetweenItsLetters)
{
	const ibString word(ibT("Electroencephalographically"));
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, word);
	sheet.SetCellFitMode(0, 0, ibSpreadsheetCellDescription::Mode_Wrap);

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	ibString text = reader.Text(reader.Pages().front());
	EXPECT_NE(text.Find(ibChar('\n')), ibNOT_FOUND);
	text.Replace(ibT("\n"), ibEmptyString);
	EXPECT_EQ(text, word);
}

// Mask: a text too wide shown as `#` in its place, one that fits as it is.
TEST(SheetFormatPdf, AMaskedTextTooWideIsWrittenAsHashes)
{
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, ibT("1 234 567 890 123 456.78"));
	sheet.SetCellFitMode(0, 0, ibSpreadsheetCellDescription::Mode_Mask);
	sheet.SetCellValue(1, 0, ibT("12.50"));
	sheet.SetCellFitMode(1, 0, ibSpreadsheetCellDescription::Mode_Mask);

	PdfReader reader(Written(sheet));
	ASSERT_TRUE(reader.Read());
	const ibString text = reader.Text(reader.Pages().front());
	ASSERT_TRUE(text.EndsWith(ibT("\n12.50")));
	const ibString masked = text.Left(text.Len() - 6);
	ASSERT_FALSE(masked.IsEmpty());
	EXPECT_EQ(masked, ibString(ibChar('#'), masked.Len()));
}

// ---------------------------------------------------------------------------
//  A script's sheet written as PDF (SpreadsheetDocument.Write, #802)
// ---------------------------------------------------------------------------

#include <filesystem>

#include "backend/compiler/value.h"
#include "backend/system/value/valueSpreadsheet.h"
#include "core/spreadsheet/spreadsheetObject.h"

// The bytes a script's Write puts into a PDF file; empty when it wrote none.
static std::string WrittenByScript(ibValue& sheet)
{
	const std::filesystem::path path = std::filesystem::temp_directory_path() / "oes-sheet-write-test.pdf";
	ibValue name(ibTextOf(path));
	ibValue* params[] = { &name };
	const long method = sheet.FindMethod(ibT("Write"));
	EXPECT_NE(ibNOT_FOUND, method);
	EXPECT_TRUE(sheet.CallAsProc(method, params, 1));

	std::ifstream file(path, std::ios::binary);
	std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	file.close();
	std::error_code ignored;
	std::filesystem::remove(path, ignored);
	return bytes;
}

// THE SCRIPT'S WRITE IS THIS FORMAT, chosen by the name: the printout's pages, a parameter by its value.
TEST(SheetFormatPdf, AScriptsWriteGivesThePagesOfTheSheetAsShown)
{
	ibValue sheet = ibValue::CreateObject(ibT("SpreadsheetDocument"));
	ibValueSpreadsheetDocument* const document = sheet.ConvertToType<ibValueSpreadsheetDocument>();
	ASSERT_NE(nullptr, document);
	const std::shared_ptr<ibSpreadsheetObject> doc = document->GetSpreadsheetDocument();
	doc->SetCellValue(0, 0, ibT("Invoice"));
	doc->SetCellValue(1, 0, ibT("Total"));
	doc->SetCellFillType(1, 0, ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter);
	doc->SetParameter(ibT("Total"), ibValue(ibT("42.50")));

	PdfReader reader(WrittenByScript(sheet));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 1u);
	EXPECT_EQ(reader.Text(pages[0]), ibString(ibT("Invoice\n42.50")));
}

// ⭐ A PICTURE OVER THE CELLS IS ON THE PAGE as an image of the document.
TEST(SheetFormatPdf, APictureOverTheCellsIsDrawnAsAnImage)
{
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, ibT("Body diagram"));
	ibSpreadsheetDrawingDescription drawing;
	drawing.m_picture.m_picture = ibPicture::FromSvg(ibT("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" height=\"2\">")
		ibT("<rect width=\"4\" height=\"2\" fill=\"red\"/></svg>"));
	drawing.m_from.m_row = 1, drawing.m_to.m_row = 5, drawing.m_to.m_col = 3;
	sheet.AddDrawing(drawing);

	const std::string bytes = Written(sheet);
	PdfReader reader(bytes);
	ASSERT_TRUE(reader.Read());
	EXPECT_NE(std::string::npos, bytes.find("/Subtype /Image"));

	ibSpreadsheetDescription without;
	without.SetCellValue(0, 0, ibT("Body diagram"));
	EXPECT_EQ(std::string::npos, Written(without).find("/Subtype /Image"));
}

// ---------------------------------------------------------------------------
//  The document's paper — its scale, orientation, margins
// ---------------------------------------------------------------------------

// A sheet wider than the page goes across one page, every column on it, drawn at the page's width over the sheet's.
TEST(SheetFormatPdf, PrintScale_FitWidthGoesAcrossOnePage)
{
	ibSpreadsheetDescription sheet;
	for (int col = 0; col < 15; ++col)
		sheet.SetCellValue(0, col, ibString::Format(ibT("C%d"), col));

	PdfReader reader(WrittenDocument(sheet, ScaledBy(ibPrintScale_FitWidth)));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 1u);
	EXPECT_EQ(reader.Text(pages[0]), ibString(ibT("C0\nC1\nC2\nC3\nC4\nC5\nC6\nC7\nC8\nC9\nC10\nC11\nC12\nC13\nC14")));
	EXPECT_NEAR(PageScale(reader, pages[0]), 718.0 / 1050.0, 0.001);
}

// …and as it is, the document's sheet is laid out as the sheet alone is: bands of columns, at its size.
TEST(SheetFormatPdf, PrintScale_ActualLaysTheDocumentOutAsTheSheet)
{
	ibSpreadsheetDescription sheet;
	for (int col = 0; col < 15; ++col)
		sheet.SetCellValue(0, col, ibString::Format(ibT("C%d"), col));

	PdfReader document(WrittenDocument(sheet, ibPrintParameters())), alone(Written(sheet));
	ASSERT_TRUE(document.Read());
	ASSERT_TRUE(alone.Read());
	const std::vector<int> pages = document.Pages();
	ASSERT_EQ(pages.size(), 2u);
	ASSERT_EQ(alone.Pages().size(), 2u);
	for (size_t page = 0; page < pages.size(); ++page) {
		EXPECT_EQ(document.Text(pages[page]), alone.Text(alone.Pages()[page]));
		EXPECT_DOUBLE_EQ(PageScale(document, pages[page]), 1.0);
	}
}

// The rows follow the scale: a page 1046 high holds 1046 / (718 / 1050) = 1529 of the sheet's pixels — 101 rows of 15,
// not 69 — and the 200 rows go on two pages, not three bands of rows times two of columns.
TEST(SheetFormatPdf, PrintScale_TheRowsFollowTheScale)
{
	PdfReader reader(WrittenDocument(WideSheet(200), ScaledBy(ibPrintScale_FitWidth)));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 2u);
	EXPECT_TRUE(reader.Text(pages[0]).StartsWith(ibT("Row 0\nLast\nRow 1\n")));
	EXPECT_TRUE(reader.Text(pages[0]).EndsWith(ibT("Row 100")));
	EXPECT_TRUE(reader.Text(pages[1]).StartsWith(ibT("Row 101\n")));
	EXPECT_TRUE(reader.Text(pages[1]).EndsWith(ibT("Row 199")));

	PdfReader unscaled(WrittenDocument(WideSheet(200), ibPrintParameters()));
	ASSERT_TRUE(unscaled.Read());
	EXPECT_EQ(unscaled.Pages().size(), 6u);
}

// A fit only ever shrinks: a sheet narrower than the page keeps its size, and its pages are the ones it had.
TEST(SheetFormatPdf, PrintScale_ASheetNarrowerThanThePageKeepsItsSize)
{
	ibSpreadsheetDescription sheet;
	for (int row = 0; row < 200; ++row)
		sheet.SetCellValue(row, 0, ibString::Format(ibT("Row %d"), row));

	PdfReader reader(WrittenDocument(sheet, ScaledBy(ibPrintScale_FitWidth)));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 3u);
	EXPECT_TRUE(reader.Text(pages[1]).StartsWith(ibT("Row 69\n")));
	EXPECT_DOUBLE_EQ(PageScale(reader, pages[0]), 1.0);
}

// Down one page: 200 rows of 15 are 3000 high, drawn at 1046 / 3000 — one page, the last row on it.
TEST(SheetFormatPdf, PrintScale_FitHeightGoesDownOnePage)
{
	ibSpreadsheetDescription sheet;
	for (int row = 0; row < 200; ++row)
		sheet.SetCellValue(row, 0, ibString::Format(ibT("Row %d"), row));

	PdfReader reader(WrittenDocument(sheet, ScaledBy(ibPrintScale_FitHeight)));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 1u);
	EXPECT_TRUE(reader.Text(pages[0]).EndsWith(ibT("Row 199")));
	EXPECT_NEAR(PageScale(reader, pages[0]), 1046.0 / 3000.0, 0.001);
}

// A fit never goes below 10%, as a spreadsheet program's: 1000 rows of 15 are 15000 high, and 1046 / 15000 is 7% —
// drawn at 10% a page holds 10460 of the sheet's pixels, 697 rows, and the rest go on to a second page.
TEST(SheetFormatPdf, PrintScale_AFitGoesNoLowerThanTenPercent)
{
	ibSpreadsheetDescription sheet;
	for (int row = 0; row < 1000; ++row)
		sheet.SetCellValue(row, 0, ibString::Format(ibT("Row %d"), row));

	PdfReader reader(WrittenDocument(sheet, ScaledBy(ibPrintScale_FitHeight)));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 2u);
	EXPECT_TRUE(reader.Text(pages[1]).StartsWith(ibT("Row 697\n")));
	EXPECT_TRUE(reader.Text(pages[1]).EndsWith(ibT("Row 999")));
	EXPECT_NEAR(PageScale(reader, pages[0]), 0.1, 0.001);
}

// The sheet whole on one page: as wide and as long as the page lets it, at the smaller of the two scales.
TEST(SheetFormatPdf, PrintScale_FitPageIsOnePage)
{
	PdfReader reader(WrittenDocument(WideSheet(200), ScaledBy(ibPrintScale_FitPage)));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 1u);
	EXPECT_TRUE(reader.Text(pages[0]).StartsWith(ibT("Row 0\nLast\n")));
	EXPECT_TRUE(reader.Text(pages[0]).EndsWith(ibT("Row 199")));
	EXPECT_NEAR(PageScale(reader, pages[0]), 1046.0 / 3000.0, 0.001);
}

// At half its size a page holds 2092 of the sheet's pixels down: 139 rows of 15, the rest on a second page.
TEST(SheetFormatPdf, PrintScale_PercentDrawsTheSheetAtIt)
{
	ibSpreadsheetDescription sheet;
	for (int row = 0; row < 200; ++row)
		sheet.SetCellValue(row, 0, ibString::Format(ibT("Row %d"), row));

	PdfReader reader(WrittenDocument(sheet, ScaledBy(ibPrintScale_Percent, 50)));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 2u);
	EXPECT_TRUE(reader.Text(pages[1]).StartsWith(ibT("Row 139\n")));
	EXPECT_DOUBLE_EQ(PageScale(reader, pages[0]), 0.5);
}

// Landscape A4 is 1046 of the sheet's pixels across between its margins: twelve columns of 70 go on one page there,
// on two upright.
TEST(SheetFormatPdf, PageOrientation_LandscapeTurnsThePaper)
{
	ibSpreadsheetDescription sheet;
	for (int col = 0; col < 12; ++col)
		sheet.SetCellValue(0, col, ibString::Format(ibT("C%d"), col));

	ibPrintParameters landscape;
	landscape.m_orientation = ibPageOrientation_Landscape;
	PdfReader turned(WrittenDocument(sheet, landscape)), upright(Written(sheet));
	ASSERT_TRUE(turned.Read());
	ASSERT_TRUE(upright.Read());
	EXPECT_EQ(turned.Pages().size(), 1u);
	EXPECT_EQ(upright.Pages().size(), 2u);
}

// Margins of 30 mm leave 566 of the sheet's pixels across A4: eight columns of 70 a page.
TEST(SheetFormatPdf, Margins_AreTheDocuments)
{
	ibSpreadsheetDescription sheet;
	for (int col = 0; col < 15; ++col)
		sheet.SetCellValue(0, col, ibString::Format(ibT("C%d"), col));

	ibPrintParameters wide;
	wide.m_marginLeft = wide.m_marginRight = wide.m_marginTop = wide.m_marginBottom = 30;
	PdfReader reader(WrittenDocument(sheet, wide));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 2u);
	EXPECT_EQ(reader.Text(pages[0]), ibString(ibT("C0\nC1\nC2\nC3\nC4\nC5\nC6\nC7")));
}

// A title merged over the table from its second column on, the table wider than the page — a printed form with a narrow
// margin column. Fitted, it is one page, the title whole over every column; at its size it is cut into bands.
TEST(SheetFormatPdf, PrintScale_ATitleOverAWideTableIsOnePage)
{
	ibSpreadsheetDescription sheet;
	sheet.SetColSize(0, 20);
	sheet.SetCellValue(0, 1, ibT("Act"));
	sheet.SetCellSize(0, 1, 1, 14);
	for (int col = 1; col < 15; ++col)
		sheet.SetCellValue(1, col, ibString::Format(ibT("C%d"), col));

	PdfReader reader(WrittenDocument(sheet, ScaledBy(ibPrintScale_FitWidth)));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 1u);
	EXPECT_EQ(reader.Text(pages[0]), ibString(ibT("Act\nC1\nC2\nC3\nC4\nC5\nC6\nC7\nC8\nC9\nC10\nC11\nC12\nC13\nC14")));

	PdfReader unscaled(WrittenDocument(sheet, ibPrintParameters()));
	ASSERT_TRUE(unscaled.Read());
	EXPECT_GT(unscaled.Pages().size(), 1u);
}

// A break the sheet asks for still starts a page: the bands are the author's, the scale is the whole sheet's.
TEST(SheetFormatPdf, PrintScale_ABreakTheSheetAsksForStillStartsAPage)
{
	ibSpreadsheetDescription sheet;
	for (int col = 0; col < 15; ++col)
		sheet.SetCellValue(0, col, ibString::Format(ibT("C%d"), col));
	sheet.AddColBrake(5);

	PdfReader reader(WrittenDocument(sheet, ScaledBy(ibPrintScale_FitWidth)));
	ASSERT_TRUE(reader.Read());
	const std::vector<int> pages = reader.Pages();
	ASSERT_EQ(pages.size(), 2u);
	EXPECT_EQ(reader.Text(pages[0]), ibString(ibT("C0\nC1\nC2\nC3\nC4")));
	EXPECT_TRUE(reader.Text(pages[1]).StartsWith(ibT("C5\n")));
	EXPECT_NEAR(PageScale(reader, pages[1]), 718.0 / 1050.0, 0.001);
}

// The document's own door: SaveToFile writes its PDF at the scale it says, through the format the name finds.
TEST(SheetFormatPdf, PrintScale_SaveToFileWritesTheDocumentAsItSays)
{
	auto document = std::make_shared<ibSpreadsheetObject>();
	for (int col = 0; col < 15; ++col)
		document->GetSpreadsheetDesc().SetCellValue(0, col, ibString::Format(ibT("C%d"), col));
	document->SetPrintParameters(ScaledBy(ibPrintScale_FitWidth));

	const std::filesystem::path file = std::filesystem::temp_directory_path() / "oes-printscale-test.pdf";
	ASSERT_TRUE(document->SaveToFile(ibTextOf(file)));
	std::ifstream in(file, std::ios::binary);
	std::string bytes{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
	in.close();
	PdfReader reader(std::move(bytes));
	std::filesystem::remove(file);
	ASSERT_TRUE(reader.Read());
	EXPECT_EQ(reader.Pages().size(), 1u);
}

// …and a script's Write does too: the sheet as it is shown, across one page where the script says FitWidth.
TEST(SheetFormatPdf, PrintScale_AScriptsWriteGoesAcrossOnePage)
{
	ibValue sheet = ibValue::CreateObject(ibT("SpreadsheetDocument"));
	ibValueSpreadsheetDocument* const document = sheet.ConvertToType<ibValueSpreadsheetDocument>();
	ASSERT_NE(nullptr, document);
	const std::shared_ptr<ibSpreadsheetObject> doc = document->GetSpreadsheetDocument();
	for (int col = 0; col < 14; ++col)
		doc->SetCellValue(0, col, ibString::Format(ibT("C%d"), col));
	doc->SetCellValue(0, 14, ibT("Total"));
	doc->SetCellFillType(0, 14, ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter);
	doc->SetParameter(ibT("Total"), ibValue(ibT("42.50")));

	PdfReader asItIs(WrittenByScript(sheet));
	ASSERT_TRUE(asItIs.Read());
	EXPECT_EQ(asItIs.Pages().size(), 2u);

	const long property = sheet.FindProp(ibT("PrintScale"));
	ASSERT_NE(ibNOT_FOUND, property);
	ASSERT_TRUE(sheet.SetPropVal(property, ibValue::CreateEnumObject<ibValueEnumSpreadsheetPrintScale>(ibPrintScale_FitWidth)));
	PdfReader fitted(WrittenByScript(sheet));
	ASSERT_TRUE(fitted.Read());
	const std::vector<int> pages = fitted.Pages();
	ASSERT_EQ(pages.size(), 1u);
	EXPECT_TRUE(fitted.Text(pages[0]).EndsWith(ibT("C13\n42.50")));
	EXPECT_NEAR(PageScale(fitted, pages[0]), 718.0 / 1050.0, 0.001);
}

// THE SHEET'S PARAMETERS FILLED FROM A STRUCTURE, by their names: a structure's fields are its keys, which its member table
// does not hold, and nothing was filled and nothing said. The field wanted stands after one the sheet has no parameter for.
TEST(SheetParameters, FillTakesAStructuresFieldsByName)
{
	ibValue sheet = ibValue::CreateObject(ibT("SpreadsheetDocument"));
	const std::shared_ptr<ibSpreadsheetObject> doc = sheet.ConvertToType<ibValueSpreadsheetDocument>()->GetSpreadsheetDocument();
	doc->SetCellValue(0, 0, ibT("Total"));
	doc->SetCellFillType(0, 0, ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter);

	ibValue structure = ibValue::CreateObject(ibT("Structure"));
	for (const auto& [name, value] : { std::pair<ibString, ibString>(ibT("Extra"), ibT("x")), std::pair<ibString, ibString>(ibT("Total"), ibT("42.50")) }) {
		ibValue key(name), held(value);
		ibValue* insert[] = { &key, &held, nullptr };
		ibValue nothing;
		ASSERT_TRUE(structure.CallAsFunc(structure.FindMethod(ibT("Insert")), nothing, insert, 2));
	}

	ibValue parameters;
	ASSERT_TRUE(sheet.GetPropVal(sheet.FindProp(ibT("Parameters")), parameters));
	ibValue* fill[] = { &structure, nullptr };
	ASSERT_TRUE(parameters.CallAsProc(parameters.FindMethod(ibT("Fill")), fill, 1));
	EXPECT_EQ(ibString(ibT("42.50")), ibValue(doc->GetParameter(ibT("Total"))).GetString());
	EXPECT_TRUE(ibValue(doc->GetParameter(ibT("Extra"))).IsEmpty()) << "the sheet has no such parameter";
}
