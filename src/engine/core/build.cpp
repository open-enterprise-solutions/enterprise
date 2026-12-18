#include "core/build.h"
#include "core/core_exception.h"           // ibCoreException — a newer format refused
#include "core/localization/dictionary.h"  // _()
#include "core/memory/memoryStream.h"      // ibWriterMemory / ibReaderMemory — a stamp's bytes
#include <cstdint>

#include <cstdio>
#include <string>
#ifdef _MSC_VER
#include <process.h>
#endif

static int start_day   = 01;   // 1
static int start_month = 01;   // January
static int start_year  = 2018; // 2018

static std::string build_date = __DATE__;

// ⭐ AND THE TIME OF IT, for whoever needs to tell two builds of ONE DAY apart. The build number
// below is a day count — right for "which release is this", useless for development, where an
// engine is rebuilt forty times between breakfast and dinner and every one of them answers 3164.
//
// 🛑 WHAT IT WAS FOR: the bytecode cache used to key on this stamp, so two builds of one day
// would not share a blob (2026-09-02). The stamp is this translation unit's compile time, and
// core is not rebuilt when the compiler changes, so a stale blob kept its key. The cache now
// keys on kAOTFormatVersion (compiler/byteCodeFormat.h). This stamp remains the spelled-out
// build, for whoever is telling two builds of one day apart.
static std::string build_time = __TIME__;

static std::string month_id[] = {
	"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"
};

static int days_in_month[12] = {
	31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
};

static unsigned int s_buildId = 0;

void CalculateBuildId()
{
	int					days;
	int					years;
	char			    month[256];

	// Width-capped: an unbounded "%s" writes as far as the input goes, and the buffer's size
	// is the only thing standing between it and the stack. The input is __DATE__, but the
	// cap belongs in the format string, not in an assumption about the caller.
	::sscanf(build_date.c_str(), "%255s %d %d", month, &days, &years);

	int					months = 0;

	for (int i = 0; i < 12; i++) {
		if (month_id[i] != month)
			continue;

		months = i;
		break;
	}

	std::uint32_t build_id = (years - start_year) * 365 + days - start_day;

	for (int i = 0; i < months; ++i)
		build_id += days_in_month[i];

	for (int i = 0; i < start_month - 1; ++i)
		build_id -= days_in_month[i];

	s_buildId = build_id;
}

ibVersionId GetBuildVersion()
{
	return version_generate(OES_VERSION_MAJOR, OES_VERSION_MINOR, OES_VERSION_RELEASE);
}

ibString FormatVersion(ibVersionId version)
{
	// version_generate read back.
	return ibString::Format(ibT("%u.%u.%u"), version / 1000, version % 1000 / 100, version % 100);
}

unsigned int GetBuildId()
{
	// Computed from __DATE__, so every caller would compute the same number — the
	// old `if (s_buildId == 0) CalculateBuildId();` raced only to the same answer.
	// Still a check-then-fill on shared state; a function-local static gets the
	// one-time, thread-safe initialisation from the language instead.
	static const unsigned int s_id = [] { CalculateBuildId(); return s_buildId; }();
	return s_id;
}

ibString GetPlatformVersion()
{
	return ibString::Format(ibT("%s.%u"), FormatVersion(GetBuildVersion()), GetBuildId());
}

// ⭐ THE BUILD, SPELLED OUT. The number above is the VERSION and is right to be stable — it says
// which engine this is, and a day's builds are one engine as far as anybody outside is concerned.
// The stamp is the same fact unfolded: the number, and the date and time it was actually compiled.
//
// Whoever needs to tell two builds of one day apart takes this one. Whoever is showing a
// version takes the number. The bytecode cache does not: its engine half is the format
// version, which moves when the bytecode does (byteCodeCache.cpp).
const char* GetBuildStamp()
{
	// "3164 (Sep  2 2026 16:55:03)" — assembled once; nothing here is meant to be parsed back.
	static const std::string s_stamp =
		std::to_string(GetBuildId()) + " (" + build_date + " " + build_time + ")";
	return s_stamp.c_str();
}

///////////////////////////////////////////////////////////////////////////////
//								ibFormatStamp
///////////////////////////////////////////////////////////////////////////////

ibFormatStamp::ibFormatStamp(unsigned int version, const ibString& platform) :
	m_version(version), m_platform(platform)
{
}

// THE RELEASE, NOT THE BUILD — "2.0.0": a format is a generation, and the builds of one release write the same bytes. With
// the build in it, every rebuild changed an unchanged application's bytes — its digest, so a plain save showed it edited,
// and every export's manifest (2026-12-18).
ibFormatStamp::ibFormatStamp(unsigned int version) :
	m_version(version), m_platform(FormatVersion(GetBuildVersion()))
{
}

void ibFormatStamp::Write(ibWriterMemory& writer) const
{
	writer.w_u32(m_version);
	writer.w_stringZ(m_platform);
}

ibFormatStamp ibFormatStamp::Read(ibReaderMemory& reader)
{
	if (reader.eof())
		return ibFormatStamp(1, ibString());
	const unsigned int version = reader.r_u32();
	ibString platform;
	reader.r_stringZ(platform);
	return ibFormatStamp(version, platform);
}

void ibFormatStamp::Check(unsigned int readable) const
{
	// A NEWER GENERATION IS NOT OPENED: what it stores this platform may not know of, and read in and written back it
	// would be lost. An older one is: its owner brings it up.
	if (m_version > readable)
		ibCoreException::Error(_("It is stored in format %u by the platform %s; the platform %s reads formats up to %u. "
			"Open it with %s or a newer one."), m_version, m_platform, ibFormatStamp(readable).GetPlatform(), readable, m_platform);
}
