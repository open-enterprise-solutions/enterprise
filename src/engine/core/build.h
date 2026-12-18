#ifndef _CORE_BUILD_H__
#define _CORE_BUILD_H__

// THE PLATFORM'S VERSION, said once: the journal's first line reads these three, and every program's and library's
// version resource (core/version.rc2 — the resource compiler reads this file up to RC_INVOKED).
#define OES_VERSION_MAJOR   2
#define OES_VERSION_MINOR   0
#define OES_VERSION_RELEASE 0

#ifndef RC_INVOKED

#include "core/core.h"

//*******************************************************************************************
//*                                 Versions support									    *
//*******************************************************************************************

#define version_generate(major, minor, release) \
		( (major * 1000) + (minor * 100) + release )

// The compatibility ladder (compatibility-version.md): a rung per behaviour an application may still ask for. Its
// number is what an application saves, so it is written out here and does not follow the platform's version: a rung
// is added by a change of behaviour, not by a release. The alpha's rungs, 1.0.0 and 1.0.1, went with 2.0.0
// (2026-10-28) — an application of the alpha is not carried over.
enum ibProgramVersion {
	version_oes_last  = version_generate(2, 0, 0)
};

// THE FORMATS THE PLATFORM WRITES — a number per stored shape, written with what it shapes and read before it: a
// shape a later release changes is told by its number, never misread (format-freeze.md). Raised by a change of what
// is stored, never by a release; a reader meets a number above its own and refuses in words, one below it and reads
// it as it is. The platform's release beside it ("2.0.0", not its build) names who wrote; the number says how.
//
// THE BASE'S — its own tables, the columns an object's table is laid out in, the bytes a value is kept in: the
// row of sys_format. Opening a base writes nothing into it: an older base is worked in its own format
// (ibApplicationInstance::GetFormatVersion), and only an update of its application brings it up (UpgradeFormat).
constexpr unsigned int kBaseFormatVersion = 1;
// THE APPLICATION'S — the nodes its tree is written in (their names, their numbers): every file and blob that carries
// a tree says it, the base's application, an external data tool or report, a directory of files. An older tree is
// brought up as it is read (ibMetaData::UpgradeFormat), in memory: its carrier keeps its bytes until a save.
constexpr unsigned int kApplicationFormatVersion = 1;

// THE STAMP of a stored thing: the format it is written in and the platform that wrote it. Every carrier writes one and
// reads it before what it carries — the base (its sys_format row), the base's archive, an application's tree (in a base,
// in an external data tool or report, in a directory) — and asks Check: a newer format is refused in words, an older
// one is read by its owner as that format lays it out.
class CORE_API ibFormatStamp {
public:

	ibFormatStamp(unsigned int version, const ibString& platform);   // as it was read
	explicit ibFormatStamp(unsigned int version);                    // as this platform writes it

	unsigned int GetVersion() const { return m_version; }
	const ibString& GetPlatform() const { return m_platform; }

	void Write(class ibWriterMemory& writer) const;
	// …read back where it was written: a carrier written before it said one holds none — the first format, 1.
	static ibFormatStamp Read(class ibReaderMemory& reader);

	// A format above `readable` refused, naming the platform that wrote it and this one — the one sentence of every
	// carrier.
	void Check(unsigned int readable) const;

private:

	unsigned int m_version;
	ibString     m_platform;
};

// THE PLATFORM'S VERSION — the three numbers above as one (version_generate) — and a version spelled out, "2.0.0": what
// the About box, the journal's first line and the window beside its title say, of the platform and of an application's
// compatibility version alike.
CORE_API ibVersionId GetBuildVersion();
CORE_API ibString FormatVersion(ibVersionId version);

// THE BUILD — its number: the days from 2018-01-01 to the day it was compiled, the VERSION, stable across a day of
// rebuilds; one for the engine and its clients alike.
CORE_API unsigned int GetBuildId();

// THE PLATFORM'S VERSION WITH ITS BUILD — "2.0.0.3164", the two above: what the window's status bar says as the
// platform's version, and what a client and its server compare at connect — another build is refused there, in words.
CORE_API ibString GetPlatformVersion();

// THE BUILD, SPELLED OUT: the number above plus when it was actually compiled —
// "3164 (Sep  2 2026 16:55:03)". The number is the VERSION and is stable across a day of rebuilds,
// which is right for saying which engine this is and wrong for telling two of them apart; this is
// for the second question (a banner that has to be exact). The bytecode cache does not use it:
// its engine half is the format version, which moves when the bytecode does.
CORE_API const char* GetBuildStamp();

#endif // RC_INVOKED

#endif
