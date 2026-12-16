#include "core/spreadsheet/sheetFormat.h"

#include "core/fileKind.h"   // ibFileExtension — a path's extension
#include "core/fileSystem.h"
#include "core/spreadsheet/spreadsheetObject.h"   // a document read and written whole

#include <fstream>

// ⭐⭐ THE REGISTRY — filled by the formats themselves, never edited here.
//
// A format's own file ends with SHEET_FORMAT_REGISTER(...), so writing a format
// and reaching it are one act. This file therefore names no format at all: it
// answers "which of you reads this name" and "what does a file dialog show", and
// gains nothing when a fourth format lands.
//
// ⚠ THE LIST IS A FUNCTION-LOCAL STATIC, and that is what makes registration at
// static-initialisation time safe: a registrar in another translation unit runs
// before or after this one in an order nobody controls, and a namespace-level
// vector could still be unbuilt when the first one calls. The function builds it
// on first use, whenever that is.
namespace {
std::vector<const ibSheetFormat*>& Registry()
{
	static std::vector<const ibSheetFormat*> s_formats;
	return s_formats;
}
} // namespace

void ibRegisterSheetFormat(const ibSheetFormat* format)
{
	if (format != nullptr)
		Registry().push_back(format);
}

const std::vector<const ibSheetFormat*>& ibSheetFormats()
{
	return Registry();
}

const ibSheetFormat* ibSheetFormatFor(const ibString& fileName)
{
	// BY EXTENSION, and case-blind: a file arrives as .XLSX from one mail client and
	// .xlsx from the next, and they are the same file.
	const ibString extension = ibFileExtension(fileName);
	if (extension.IsEmpty())
		return nullptr;

	for (const ibSheetFormat* format : ibSheetFormats())
		if (extension.IsSameAs(format->GetExtension(), false))
			return format;

	return nullptr;
}

// ⚠ WHAT CAN BE OPENED, not what exists. A write-only format (Word today, PDF
// next) must not appear under Open — see ibSheetFormat::CanRead.
ibString ibSheetFormatMask()
{
	ibString mask;
	for (const ibSheetFormat* format : ibSheetFormats()) {
		if (!format->CanRead())
			continue;
		if (!mask.IsEmpty())
			mask += ibT(";");
		mask += ibT("*.") + format->GetExtension();
	}
	return mask;
}

ibString ibSheetFormatExtensions()
{
	ibString extensions;
	for (const ibSheetFormat* format : ibSheetFormats()) {
		if (!format->CanRead())
			continue;
		if (!extensions.IsEmpty())
			extensions += ibT(";");
		extensions += format->GetExtension();
	}
	return extensions;
}

// …and the other direction, as the NAMED LINES a save dialog offers. Our own
// format first, because that is the one a person means when they just press Save.
ibString ibSheetFormatSaveFilter()
{
	ibString filter;
	for (const ibSheetFormat* format : ibSheetFormats()) {
		if (!format->CanWrite())
			continue;
		if (!filter.IsEmpty())
			filter += ibT("|");
		filter += ibString::Format(ibT("%s (*.%s)|*.%s"),
			format->GetName(), format->GetExtension(), format->GetExtension());
	}
	return filter;
}

ibString ibSheetFormatSaveExtensions()
{
	ibString extensions;
	for (const ibSheetFormat* format : ibSheetFormats()) {
		if (!format->CanWrite())
			continue;
		if (!extensions.IsEmpty())
			extensions += ibT(";");
		extensions += format->GetExtension();
	}
	return extensions;
}

bool ibSheetFormat::ReadFile(const ibString& fileName, ibSpreadsheetDescription& sheet) const
{
	std::ifstream file(ibPathOf(fileName), std::ios::binary);
	return file.is_open() && Read(file, sheet);
}

bool ibSheetFormat::ReadFile(const ibString& fileName, ibSpreadsheetObject& document) const
{
	std::ifstream file(ibPathOf(fileName), std::ios::binary);
	return file.is_open() && Read(file, document);
}

bool ibSheetFormat::Read(std::istream& input, ibSpreadsheetObject& document) const
{
	// ⚠ INTO A SHEET OF ITS OWN, handed over once it is whole — and MOVED, not copied: a copy's cell makes a font of
	// its own (ibSheetFormatXlsx::Read).
	ibSpreadsheetDescription sheet;
	if (!Read(input, sheet))
		return false;
	document.GetSpreadsheetDesc() = std::move(sheet);
	return true;
}

bool ibSheetFormat::Write(std::ostream& output, const ibSpreadsheetObject& document) const
{
	return Write(output, document.GetSpreadsheetDesc());
}

// A file on disk opened for the bytes `write` puts into it.
template <typename Writer>
static bool WriteToFile(const ibString& fileName, Writer&& write)
{
	std::ofstream file(ibPathOf(fileName), std::ios::binary | std::ios::trunc);
	if (!file.is_open() || !write(file))
		return false;

	// ⚠ CLOSED EXPLICITLY and its answer read: a stream that is merely destructed can leave a file that exists, has a
	// size, and is missing its last block.
	file.close();
	return !file.fail();
}

bool ibSheetFormat::WriteFile(const ibString& fileName, const ibSpreadsheetDescription& sheet) const
{
	return WriteToFile(fileName, [&](std::ostream& output) { return Write(output, sheet); });
}

bool ibSheetFormat::WriteFile(const ibString& fileName, const ibSpreadsheetObject& document) const
{
	return WriteToFile(fileName, [&](std::ostream& output) { return Write(output, document); });
}
