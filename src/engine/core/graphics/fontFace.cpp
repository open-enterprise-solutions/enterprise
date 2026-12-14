////////////////////////////////////////////////////////////////////////////
//	Description : The faces a folder of font files holds, read off their tables (fontFace.h)
////////////////////////////////////////////////////////////////////////////

#include "fontFace.h"

#include "core/fileSystem.h"   // ibPathOf, ibTextOf

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

namespace {

uint16_t U16(const unsigned char* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint32_t U32(const unsigned char* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
const unsigned char* Bytes(const std::string& text) { return reinterpret_cast<const unsigned char*>(text.data()); }

// `length` bytes at `at`, or nothing when the file is shorter.
std::string ReadAt(std::ifstream& file, uint64_t at, size_t length)
{
	std::string bytes(length, '\0');
	file.clear();
	file.seekg(static_cast<std::streamoff>(at));
	file.read(bytes.data(), static_cast<std::streamsize>(length));
	return static_cast<size_t>(file.gcount()) == length ? bytes : std::string();
}

// A name out of a name table, as written — the English one Windows writes first, else any Unicode one, else the
// Macintosh one; empty when the table has none of that number.
ibString NameOf(const std::string& table, unsigned id)
{
	if (table.size() < 6)
		return ibString();
	const unsigned char* data = Bytes(table);
	const unsigned count = U16(data + 2), strings = U16(data + 4);
	const unsigned char* chosen = nullptr;
	int rank = 0;
	for (unsigned i = 0; i < count && 6 + 12 * size_t(i + 1) <= table.size(); ++i) {
		const unsigned char* record = data + 6 + 12 * i;
		if (U16(record + 6) != id)
			continue;
		const unsigned platform = U16(record), encoding = U16(record + 2), language = U16(record + 4);
		int candidate = 0;
		if (platform == 3 && (encoding == 0 || encoding == 1 || encoding == 10))
			candidate = language == 0x409 ? 4 : 3;
		else if (platform == 0)
			candidate = 2;
		else if (platform == 1 && encoding == 0)
			candidate = 1;
		if (candidate > rank) {
			rank = candidate;
			chosen = record;
		}
	}
	if (chosen == nullptr)
		return ibString();
	const size_t length = U16(chosen + 8), at = size_t(strings) + U16(chosen + 10);
	if (at + length > table.size())
		return ibString();
	ibString name;
	if (rank >= 2) {   // UTF-16, big-endian
		for (size_t k = 0; k + 1 < length; k += 2)
			name += static_cast<ibChar>(U16(data + at + k));
	}
	else {             // Macintosh Roman: what a family is named in is ASCII
		for (size_t k = 0; k < length; ++k)
			name += static_cast<ibChar>(data[at + k]);
	}
	return name;
}

// The face whose table directory is at `at` — a font file's start, or a collection's place for its face `index` —
// by its names and its look; a table is where its record says in the whole file either way. Left out, as the header
// says: outlines that are not TrueType's own (CFF) and a licence that forbids embedding.
void ReadFace(std::ifstream& file, const std::filesystem::path& path, uint32_t at, int index,
	std::vector<ibFontFace>& faces)
{
	const std::string directory = ReadAt(file, at, 12);
	if (directory.empty())
		return;
	const unsigned count = U16(Bytes(directory) + 4);
	const std::string records = ReadAt(file, uint64_t(at) + 12, 16 * size_t(count));
	if (records.empty())
		return;
	std::map<std::string, std::pair<uint32_t, uint32_t>> tables;
	for (unsigned i = 0; i < count; ++i) {
		const unsigned char* record = Bytes(records) + 16 * i;
		tables[std::string(reinterpret_cast<const char*>(record), 4)] = { U32(record + 8), U32(record + 12) };
	}
	const auto names = tables.find("name");
	if (!tables.contains("glyf") || names == tables.end())
		return;

	ibFontFace face;
	face.m_path = ibTextOf(path);
	face.m_index = index;
	const std::string table = ReadAt(file, names->second.first, std::min<uint32_t>(names->second.second, 1u << 20));
	face.m_family = NameOf(table, 1);
	face.m_typographic = NameOf(table, 16);
	if (face.m_family.IsEmpty())
		return;

	if (const auto os2 = tables.find("OS/2"); os2 != tables.end() && os2->second.second >= 64) {
		const std::string bytes = ReadAt(file, os2->second.first, 64);
		if (bytes.empty())
			return;
		const unsigned fsType = U16(Bytes(bytes) + 8);
		if ((fsType & 0x000F) == 0x0002 || (fsType & 0x0200) != 0)
			return;
		face.m_weight = U16(Bytes(bytes) + 4);
		face.m_italic = (U16(Bytes(bytes) + 62) & 0x0001) != 0;   // fsSelection
	}
	else if (const auto head = tables.find("head"); head != tables.end() && head->second.second >= 46) {
		const std::string bytes = ReadAt(file, head->second.first, 46);
		if (!bytes.empty()) {
			const unsigned style = U16(Bytes(bytes) + 44);         // macStyle
			face.m_weight = (style & 0x0001) != 0 ? 700 : 400;
			face.m_italic = (style & 0x0002) != 0;
		}
	}
	faces.push_back(std::move(face));
}

// The faces one file holds: a font file's one, or each of a collection's (.ttc), by its number there — the CJK fonts
// a system keeps come as collections.
void ReadFaces(const std::filesystem::path& path, std::vector<ibFontFace>& faces)
{
	std::ifstream file(path, std::ios::binary);
	if (!file)
		return;
	const std::string header = ReadAt(file, 0, 12);
	if (header.empty())
		return;
	if (header.compare(0, 4, "ttcf") != 0) {
		ReadFace(file, path, 0, 0, faces);
		return;
	}
	const uint32_t count = U32(Bytes(header) + 8);
	if (count > 1024)
		return;   // no collection holds that many faces: not a font
	const std::string places = ReadAt(file, 12, 4 * size_t(count));
	for (size_t i = 0; i + 4 <= places.size(); i += 4)
		ReadFace(file, path, U32(Bytes(places) + i), static_cast<int>(i / 4), faces);
}

} // namespace

void ibReadFontFaces(const ibString& folder, std::vector<ibFontFace>& faces)
{
	std::error_code error;
	for (std::filesystem::recursive_directory_iterator it(ibPathOf(folder),
			std::filesystem::directory_options::skip_permission_denied, error), end;
		!error && it != end; it.increment(error)) {
		std::error_code kind;
		if (!it->is_regular_file(kind))
			continue;
		const ibString extension = ibTextOf(it->path().extension()).Lower();
		if (extension == ibT(".ttf") || extension == ibT(".otf") || extension == ibT(".ttc"))
			ReadFaces(it->path(), faces);
	}
}
