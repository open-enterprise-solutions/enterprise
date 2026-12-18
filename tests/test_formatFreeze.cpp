// =============================================================================
// OES Enterprise — what the frozen format keeps: the names and numbers a base and an application store
//
// What C++ numbers, C++ pins (static_assert beside its owner: the packet's kinds in dataBuilder.cpp, a column's tags in
// columnCodec.cpp, the clsid codes in test_clsid.cpp…). What only the registry knows is pinned here, against the record
// made when the format froze (tests/fixtures/format/):
//   * a registered type's NAME — its clsid is the name's hash, and the clsid is in every value stored of it: a name
//     renamed is every stored value of the type lost;
//   * an enumeration member's NUMBER — what a property and an enum column store: a member moved is every stored value of
//     it read as another.
// A line recorded must still be there; a new one is free. OES_RECORD=1 writes the record from this build — once, when
// the format froze, and after a deliberate step of it (docs/private/format-freeze.md).
// =============================================================================

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

#include "backend/compiler/value.h"
#include "backend/compiler/typeCtor.h"

namespace {

std::filesystem::path RecordPath(const char* name)
{
	return std::filesystem::path(__FILE__).parent_path() / "fixtures" / "format" / name;
}

bool Recording()
{
	const char* record = std::getenv("OES_RECORD");
	return record != nullptr && *record != '\0' && *record != '0';
}

// The registered kinds a stored value can name.
constexpr ibCtorObjectType kStoredKinds[] = {
	ibCtorObjectType_object_primitive, ibCtorObjectType_object_value, ibCtorObjectType_object_control,
	ibCtorObjectType_object_system, ibCtorObjectType_object_enum, ibCtorObjectType_object_context,
	ibCtorObjectType_object_metadata,
};

std::set<std::string> TypeLines()
{
	std::set<std::string> lines;
	for (const ibCtorObjectType kind : kStoredKinds) {
		for (const ibCtorAbstractType* ctor : ibValue::GetListCtorsByType(kind)) {
			char id[24];
			std::snprintf(id, sizeof(id), "0x%016llX", static_cast<unsigned long long>(ctor->GetClassType()));
			lines.insert(std::string(id) + " " + ctor->GetClassName().ToStdString());
		}
	}
	return lines;
}

std::set<std::string> EnumerationLines()
{
	std::set<std::string> lines;
	for (const ibCtorAbstractType* ctor : ibValue::GetListCtorsByType(ibCtorObjectType_object_enum)) {
		ibValue enumeration = ctor->CreateObject();
		const std::string type = ctor->GetClassName().ToStdString();
		for (long i = 0; i < enumeration.GetNProps(); ++i) {
			ibValue member;
			if (!enumeration.GetPropVal(i, member))
				continue;
			lines.insert(type + "." + enumeration.GetPropName(i).ToStdString() + " = "
				+ std::to_string(member.GetInteger()));
		}
	}
	return lines;
}

// The record against the build: written when recording, else every recorded line must still be there.
void CheckAgainstRecord(const char* name, const std::set<std::string>& current)
{
	const std::filesystem::path path = RecordPath(name);
	if (Recording()) {
		std::filesystem::create_directories(path.parent_path());
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		for (const std::string& line : current)
			out << line << '\n';
		ASSERT_TRUE(out.good()) << "could not write " << path.string();
		return;
	}

	std::ifstream in(path, std::ios::binary);
	if (!in.is_open())
		GTEST_SKIP() << "the format is not frozen yet: no record at " << path.string()
			<< " - the day it freezes, run this test once with OES_RECORD=1 and commit tests/fixtures/format/";
	std::string line;
	std::string gone;
	while (std::getline(in, line)) {
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (!line.empty() && !current.contains(line))
			gone += "\n  " + line;
	}
	EXPECT_TRUE(gone.empty()) << "stored by the frozen format and gone from this build — put it back, or make the "
		"change a format step (docs/private/format-freeze.md):" << gone;
}

} // namespace

// ⭐ A REGISTERED TYPE KEEPS ITS NAME, and so its id: every value of it stored anywhere names it by that id.
TEST(FormatFreeze, RegisteredTypes_KeepTheNamesTheirIdsAreMadeOf)
{
	const std::set<std::string> current = TypeLines();
	ASSERT_FALSE(current.empty()) << "the registry is empty: nothing to compare";
	CheckAgainstRecord("types.txt", current);
}

// ⭐ AN ENUMERATION'S MEMBER KEEPS ITS NUMBER: a property and an enum column store the number, never the name.
TEST(FormatFreeze, EnumerationMembers_KeepTheirNumbers)
{
	const std::set<std::string> current = EnumerationLines();
	ASSERT_FALSE(current.empty()) << "no enumeration registered: nothing to compare";
	CheckAgainstRecord("enumerations.txt", current);
}
