#ifndef __CLSID_H__
#define __CLSID_H__

// uint64_t, not `unsigned wxLongLong_t`. Same width everywhere, so nothing serialised
// changes — but the same TYPE as the std::uint64_t the reader/writer layer speaks in. Those two
// spellings are identical on Windows (both unsigned __int64) and DIFFERENT on LP64, where
// uint64_t is `unsigned long` and wxLongLong_t is `long long`; a chunk id could then not
// bind to `std::uint64_t&` and every such call failed to compile. One base for every 64-bit id.
#include <cstdint>
#include <iterator>   // std::size — the metaclass table
typedef uint64_t ibClassId;

// SELF-CONTAINED: this header's own declarations use ibString (ib_clsid_hash, clsid_to_string,
// the make_clsid family), so it includes it rather than relying on whoever includes it first
// having pulled the string in already. It once had that dependency on wxString and never
// declared it — invisible while every includer happened to be a .cpp that included wx earlier,
// and a hard error the moment a translation unit (a test) reached for it directly.
#include "core/fstring.h"

// …and what a dynamic id's body is made of: the application's metaId.
#include "core/appMetaId.h"

//*******************************************************************************************
//*                       FNV-1a 64 hash — encoding for ibClassId                           *
//*******************************************************************************************
//
// constexpr hash from a class name string to a 64-bit ibClassId.
// Replaces the legacy 8-byte ASCII pack (MK_CLSID / packed string_to_clsid):
//   - no 8-character length limit, names of any length supported
//   - dynamic prefix+metaId encoding no longer silently truncates at >9999999
//   - collision-checked: 0 collisions across 163 PascalCase names + 181
//     legacy XX_YYY names + 1.6M dynamic (16 prefixes x metaId 1..100000)
//
// Algorithm: FNV-1a 64-bit (offset 0xCBF29CE484222325, prime 0x100000001B3).
// Self-contained, deterministic across compilers / platforms / runs.

constexpr ibClassId ib_clsid_hash(const char* s) {
	ibClassId h = 14695981039346656037ULL;
	while (*s) {
		h ^= static_cast<unsigned char>(*s++);
		h *= 1099511628211ULL;
	}
	return h;
}

// Runtime overload for wxString — used by the per-kind generators' wxString overloads
// (make_clsid(const wxString&, kind), below) for callsites that pass wxT("XX") or a runtime
// string. utf8_str() returns a scoped buffer valid through the end of the full expression;
// ib_clsid_hash(const char*) reads it and returns by value.
inline ibClassId ib_clsid_hash(const ibString& s) {
	if (s.IsEmpty()) return 0;
	return ib_clsid_hash(static_cast<const char*>(s.utf8_str().data()));
}

// Reference values from the collision-check pass — if any of these fail,
// the FNV implementation has drifted and downstream registrations will
// silently produce different CLSIDs than expected.
static_assert(ib_clsid_hash("Catalog")  == 0x1F1750C1BC916638ULL, "ib_clsid_hash drift: Catalog");
static_assert(ib_clsid_hash("Document") == 0xA311A24C1471A974ULL, "ib_clsid_hash drift: Document");
static_assert(ib_clsid_hash("Number")   == 0xBBB97B1C63507DC0ULL, "ib_clsid_hash drift: Number");
static_assert(ib_clsid_hash("Button")   == 0x0312976FE9DA5951ULL, "ib_clsid_hash drift: Button");
static_assert(ib_clsid_hash("Iterator") == 0xBC8BD1C92C42730FULL, "ib_clsid_hash drift: Iterator");
static_assert(ib_clsid_hash("Form")     == 0x07AA10850D9DDCC7ULL, "ib_clsid_hash drift: Form");
static_assert(ib_clsid_hash("C_5")      == 0x0B6ADA19AA2FB1C6ULL, "ib_clsid_hash drift: C_5");
static_assert(ib_clsid_hash("R_42")     == 0x56AFDE2C3F2EF184ULL, "ib_clsid_hash drift: R_42");
static_assert(ib_clsid_hash("M_100")    == 0x2CDB7E80AB98A55CULL, "ib_clsid_hash drift: M_100");

//*******************************************************************************************
//*                         Legacy aliases — kept for source compatibility                  *
//*******************************************************************************************

// clsid_to_string previously unpacked 8-byte ASCII. With FNV hashing there is
// no inverse — return a hex representation for debug logs. For class-name
// lookup, callers should query the type registry via valueFactory.
inline ibString clsid_to_string(const ibClassId& clsid) {
	if (clsid == 0) return ibEmptyString;
	return ibString::Format(ibT("0x%016llX"), static_cast<uint64_t>(clsid));
}

// string_to_clsid is GONE — every callsite now uses a per-kind generator below
// (value_to_clsid / control_to_clsid / … keep the legacy "XX_YYY" string as the body,
// but bake the registrar's KIND into the high byte). The kind comes from WHERE the type is
// registered (the *_TYPE_REGISTER macro family), never from the string prefix.

//*******************************************************************************************
//*                     Class-kind tag — the high byte of ibClassId                         *
//*******************************************************************************************
//
//   ibClassId layout:   [63:56] code (1 byte)   |   [55:0] body (56 bits)
//   …a static one:      [63:56] its kind   |   [55:0] its name's hash
//   …a metaclass's:     [63:56] Metadata   |   [55:48] itself   |   [47:0] 0
//   …a dynamic one:     [63:56] its kind AND its metaclass, one code   |   [55:0] the application's metaId
//                       — [55:32] the package (0: the application's own) | [31:0] the metaId, whole
//
// The CODE is the class OF the id — read straight from the id, statelessly, with NO ibMetaData lookup (the old
// GetVTById hung on one application image; a code read is global): its kind, and a metaobject value's metaclass, by
// a table made at compile time (kIbClsidDecode, below). The BODY carries identity: the name-derived FNV hash (static
// types, masked to 56 bits), a metaclass's number (kIbClsidMetaclassNames) or the application's metaId (dynamic types
// — the package and the metaId it counts, appMetaId.h). `IsReference(id)` etc. read the byte and the table.
//
// Plugins get NO kind bit: a plugin component registers under a name the CORE prefixes
// with the plugin's unique key, so the hash body stays unique across plugins — uniqueness
// is in the string/body, not extra bits. A plugin's new metaclass brings its families with
// its own metaclass id (below).

enum ibClassKind : unsigned char {
	ibClassKind_None      = 0x00,   // unspecified — pure hash body (legacy string_to_clsid)

	// --- static families — one per *_TYPE_REGISTER macro (the ctor already knows its kind) ---
	ibClassKind_Primitive = 0x01,   // PRIMITIVE_TYPE_REGISTER  (Number / String / Date / …)
	ibClassKind_Value     = 0x02,   // VALUE_TYPE_REGISTER      (Array / Struct / DynamicList / …)
	ibClassKind_Control   = 0x03,   // CONTROL_TYPE_REGISTER    (Button / form controls)
	ibClassKind_System    = 0x04,   // SYSTEM_TYPE_REGISTER     (non-creatable system objects)
	ibClassKind_Enum      = 0x05,   // ENUM_TYPE_REGISTER       (system enumerations)
	ibClassKind_Context   = 0x06,   // CONTEXT_TYPE_REGISTER    (singleton context objects)
	ibClassKind_Metadata  = 0x07,   // a metaobject DEFINITION (the MD_* umbrella)
	ibClassKind_Picture   = 0x08,   // a picture / icon id (the PC_* g_pic*CLSID — not a creatable type)

	// --- dynamic metaobject runtime values — mirror ibCtorObjectMetaType (objCtorDefs.h), kind = 0x0F + metatype. The
	//     kind is not the code of its ids: each has a block of codes, one a metaclass (kIbClsidBlocks, below). ---
	ibClassKind_Reference            = 0x10,   // _Reference          (was "R_<metaId>")
	ibClassKind_Object               = 0x12,   // _Object             (was "O_<metaId>"; 0x11 was a per-metaobject list)
	ibClassKind_Manager              = 0x13,   // _Manager            (was "M_<metaId>")
	ibClassKind_Selection            = 0x14,   // _Selection          (was "S_<metaId>")
	ibClassKind_TabularSection       = 0x15,   // _TabularSection     (was "T_"; this IS "table" — tabular parts ONLY)
	ibClassKind_TabularSectionString = 0x16,   // _TabularSection_String (was "B_")
	ibClassKind_Characteristic       = 0x17,   // _Characteristic
	ibClassKind_RecordSet            = 0x18,   // _RecordSet          (was "H_")
	ibClassKind_RecordSetString      = 0x19,   // _RecordSet_String   (was "P_")
	ibClassKind_RecordKey            = 0x1A,   // _RecordKey          (was "A_")
	ibClassKind_RecordManager        = 0x1B,   // _RecordManager      (was "D_")

	// external (file-loaded) DataTool/Report variants — same metaId AND meta-kind as the
	// internal Object/Manager, so they need their OWN kind to stay collision-free under a
	// constructive (metaId) body (the old "EO_"/"EM_" prefixes; GetMetaTypeCtor still reports
	// Object/Manager).
	ibClassKind_ExternalObject       = 0x1C,
	ibClassKind_ExternalManager      = 0x1D,
};

// ⭐ THE METACLASS OF A DYNAMIC VALUE: WHICH metaclass (Catalog, Document…) a reference, an object, a manager…
// belongs to, so the family is read off the id (clsid_any_of) and says what metaobject it is of. It is in the CODE with
// the kind (kIbClsidBlocks); a metaclass's own id carries its number under its code (make_clsid_metaclass). The
// platform's are numbered by the table below, a metaclass a plugin adds takes a plugin's number the day it registers.
// 0 is none, and in an ANY id, any.
enum ibClassMetaclass : uint32_t { ibClassMetaclass_None = 0 };

// ⭐⭐ THE PLATFORM'S METACLASSES, NUMBERED BY THEIR PLACE HERE, from 1 — the key each registers under (the
// `MD_*` of its g_meta…CLSID, or its name where it has none).
// 🛑 A NUMBER IS STORED IN EVERY VALUE OF THE CLASS — in a base's columns and in an application's types: a new
// metaclass goes at the END, and none is ever moved or taken out.
inline constexpr const char* kIbClsidMetaclassNames[] = {
	"MD_ACCR", "MD_ACKD", "MD_ADKD", "MD_AREG", "MD_ATTR", "MD_CAT", "MD_CHCL", "MD_CHOA", "MD_CHRC", "MD_CMDGR",
	"MD_CONS", "MD_CREG", "MD_DATT", "MD_DJRN", "MD_DMNT", "MD_DOC", "MD_DSTB", "MD_DTL", "MD_EDTL", "MD_EHND",
	"MD_ENM", "MD_ENUM", "MD_ERPT", "MD_FOPT", "MD_FRM", "MD_HTTPM", "MD_HTTPS", "MD_HTTPT", "MD_INFR", "MD_LANG",
	"MD_MNGR", "MD_MOD", "MD_MTD", "MD_OCMD", "MD_PICTR", "MD_PJOB", "MD_RESS", "MD_ROLE", "MD_RPT", "MD_SATC",
	"MD_SATT", "MD_SCMD", "MD_SEQN", "MD_SFRM", "MD_SJOB", "MD_SKTB", "MD_SMOD", "MD_SPRM", "MD_SSYST", "MD_STMP",
	"MD_TBL", "MD_TBLR", "MD_TMPL", "ConstantColumn", "AccumulationRegisterTotals", "MD_SCEN",
};

// The platform's take the lower half; a name the table does not hold — a plugin's — one of the plugins' numbers above,
// by its hash, all 64 bits folded in: as many as each kind's block keeps for plugins (kIbClsidPluginCodes). Two plugins
// that fold alike are refused at startup, as any second metaclass id is (ibValue::RegisterCtor).
constexpr ibClassMetaclass kIbClsidMetaclassPlugin = static_cast<ibClassMetaclass>(0x80);
constexpr unsigned kIbClsidPluginCodes = 4;

constexpr bool ib_clsid_same(const char* a, const char* b) {
	while (*a != '\0' && *a == *b) {
		++a;
		++b;
	}
	return *a == *b;
}

constexpr ibClassMetaclass metadata_to_metaclass(const char* name) {
	for (size_t i = 0; i < std::size(kIbClsidMetaclassNames); ++i) {
		if (ib_clsid_same(name, kIbClsidMetaclassNames[i]))
			return static_cast<ibClassMetaclass>(i + 1);
	}
	ibClassId h = ib_clsid_hash(name);
	h ^= h >> 32;
	h ^= h >> 16;
	h ^= h >> 8;
	return static_cast<ibClassMetaclass>(kIbClsidMetaclassPlugin | (h % kIbClsidPluginCodes));
}

static_assert(std::size(kIbClsidMetaclassNames) < kIbClsidMetaclassPlugin, "the platform's metaclasses fit the lower half");

// A dynamic metatype (objCtorDefs.h, 1-based) → its kind. kind = 0x0F + metatype.
constexpr ibClassKind metatype_to_kind(int metaType) { return static_cast<ibClassKind>(0x0F + metaType); }

// ⭐⭐ ONE BYTE FOR THE KIND AND THE METACLASS (Max, 2026-12-09: the metaId keeps 32 bits, the package 24, the class
// one byte — and nothing told apart less). A metaobject value's kind has a BLOCK of codes, contiguous: its first the
// kind's ANY (AnyRef), then a code a metaclass of the kind, in the order listed, then the plugins' (kIbClsidPluginCodes,
// at its end). A family is so one range of ids — `CatalogRef` its code, `AnyRef` its block (clsid_admits, and SQL's
// BETWEEN over a stored class).
// 🛑 A CODE IS STORED IN EVERY VALUE OF THE CLASS — in a base's columns and in an application's types: a metaclass a
// kind gains goes at the END of its list, before the plugins' codes, and no block is ever moved or shrunk. A kind's
// list holds the metaclasses whose values are of it (the ctors of objCtor.h, constantCtor.h, characteristicCtor.h); one
// it does not list is told apart as a plugin's is, by its number.
inline constexpr const char* kIbClsidReferenceOf[] = { "MD_CAT", "MD_DOC", "MD_ENM", "MD_CHRC", "MD_CHOA", "MD_CHCL" };
inline constexpr const char* kIbClsidObjectOf[] = { "MD_CAT", "MD_DOC", "MD_CHRC", "MD_CHOA", "MD_CHCL", "MD_DTL", "MD_RPT",
	"MD_EDTL", "MD_ERPT", "MD_CONS", "MD_FOPT", "ConstantColumn" };
inline constexpr const char* kIbClsidManagerOf[] = { "MD_CAT", "MD_DOC", "MD_ENM", "MD_CHRC", "MD_CHOA", "MD_CHCL", "MD_DTL",
	"MD_RPT", "MD_EDTL", "MD_ERPT", "MD_CONS", "MD_FOPT", "MD_INFR", "MD_ACCR", "MD_AREG", "MD_CREG", "MD_DJRN", "MD_SEQN",
	"MD_PJOB", "AccumulationRegisterTotals", "ConstantColumn" };
inline constexpr const char* kIbClsidSelectionOf[] = { "MD_CAT", "MD_DOC", "MD_CHRC", "MD_CHOA", "MD_CHCL", "MD_INFR",
	"MD_ACCR", "MD_AREG", "MD_CREG", "MD_DJRN", "MD_SEQN", "MD_PJOB" };
inline constexpr const char* kIbClsidTableOf[] = { "MD_TBL", "MD_TBLR", "MD_SKTB", "MD_DSTB" };
inline constexpr const char* kIbClsidCharacteristicOf[] = { "MD_CHRC" };
inline constexpr const char* kIbClsidRegisterOf[] = { "MD_INFR", "MD_ACCR", "MD_AREG", "MD_CREG", "MD_SEQN", "MD_PJOB",
	"AccumulationRegisterTotals" };
inline constexpr const char* kIbClsidExternalOf[] = { "MD_EDTL", "MD_ERPT", "MD_DTL", "MD_RPT" };

struct ibClsidBlock {
	ibClassKind        m_kind;
	unsigned           m_first;          // its ANY's code
	unsigned           m_size;           // its codes, the plugins' at the end
	const char* const* m_metaclasses;
	std::size_t        m_count;
};

template <std::size_t N>
constexpr ibClsidBlock ib_clsid_block(ibClassKind kind, unsigned first, unsigned size, const char* const (&metaclasses)[N]) {
	return ibClsidBlock{ kind, first, size, metaclasses, N };
}

inline constexpr ibClsidBlock kIbClsidBlocks[] = {
	ib_clsid_block(ibClassKind_Reference,            0x10, 16, kIbClsidReferenceOf),
	ib_clsid_block(ibClassKind_Object,               0x20, 32, kIbClsidObjectOf),
	ib_clsid_block(ibClassKind_Manager,              0x40, 40, kIbClsidManagerOf),
	ib_clsid_block(ibClassKind_Selection,            0x68, 24, kIbClsidSelectionOf),
	ib_clsid_block(ibClassKind_TabularSection,       0x80, 12, kIbClsidTableOf),
	ib_clsid_block(ibClassKind_TabularSectionString, 0x8C, 12, kIbClsidTableOf),
	ib_clsid_block(ibClassKind_Characteristic,       0x98,  8, kIbClsidCharacteristicOf),
	ib_clsid_block(ibClassKind_RecordSet,            0xA0, 16, kIbClsidRegisterOf),
	ib_clsid_block(ibClassKind_RecordSetString,      0xB0, 16, kIbClsidRegisterOf),
	ib_clsid_block(ibClassKind_RecordKey,            0xC0, 16, kIbClsidRegisterOf),
	ib_clsid_block(ibClassKind_RecordManager,        0xD0, 16, kIbClsidRegisterOf),
	ib_clsid_block(ibClassKind_ExternalObject,       0xE0, 12, kIbClsidExternalOf),
	ib_clsid_block(ibClassKind_ExternalManager,      0xEC, 12, kIbClsidExternalOf),
};   // 0xF8 … 0xFF: a kind to come

constexpr bool ib_clsid_blocks_fit() {
	unsigned next = 0x10;
	for (const ibClsidBlock& block : kIbClsidBlocks) {
		if (block.m_first != next || block.m_count + 1 + kIbClsidPluginCodes > block.m_size)
			return false;
		next = block.m_first + block.m_size;
	}
	return next <= 0x100;
}
static_assert(ib_clsid_blocks_fit(), "the blocks follow one another, each holds its metaclasses and the plugins', all in a byte");

// What a code is — its kind, the metaclass it names (none for a kind's ANY and a static code), and the last code of its
// kind's block: one entry a code, made by the compiler.
struct ibClsidCode {
	ibClassKind      m_kind = ibClassKind_None;
	ibClassMetaclass m_metaclass = ibClassMetaclass_None;
	unsigned char    m_last = 0;
};

struct ibClsidCodes {
	ibClsidCode   m_decode[256] = {};
	unsigned char m_encode[0x20][256] = {};   // [kind][metaclass] → code
};

constexpr ibClsidCodes ib_clsid_codes() {
	ibClsidCodes codes;
	for (unsigned code = 0; code < 0x10; ++code)
		codes.m_decode[code].m_kind = static_cast<ibClassKind>(code);   // a static kind is its own code
	for (const ibClsidBlock& block : kIbClsidBlocks) {
		const unsigned last = block.m_first + block.m_size - 1;
		const unsigned plugins = block.m_first + block.m_size - kIbClsidPluginCodes;
		for (unsigned code = block.m_first; code <= last; ++code)
			codes.m_decode[code] = { block.m_kind, ibClassMetaclass_None, static_cast<unsigned char>(last) };
		// …a metaclass it does not list, and a plugin's, by its number among the plugins' codes.
		for (unsigned metaclass = 0; metaclass < 256; ++metaclass)
			codes.m_encode[block.m_kind][metaclass] = static_cast<unsigned char>(metaclass == 0 ? block.m_first
				: plugins + metaclass % kIbClsidPluginCodes);
		for (unsigned slot = 0; slot < kIbClsidPluginCodes; ++slot)
			codes.m_decode[plugins + slot].m_metaclass = static_cast<ibClassMetaclass>(kIbClsidMetaclassPlugin + slot);
		for (std::size_t i = 0; i < block.m_count; ++i) {
			const ibClassMetaclass metaclass = metadata_to_metaclass(block.m_metaclasses[i]);
			const unsigned code = block.m_first + 1 + static_cast<unsigned>(i);
			codes.m_encode[block.m_kind][metaclass] = static_cast<unsigned char>(code);
			codes.m_decode[code].m_metaclass = metaclass;
		}
	}
	return codes;
}

inline constexpr ibClsidCodes kIbClsidCodes = ib_clsid_codes();

// The code of a kind and a metaclass — a static kind's own; a metaobject value's from its block.
constexpr unsigned char clsid_code(ibClassKind kind, ibClassMetaclass metaclass) {
	return kind >= ibClassKind_Reference ? kIbClsidCodes.m_encode[kind][metaclass & 0xFF] : static_cast<unsigned char>(kind);
}

constexpr ibClassId kIbClsidBodyMask = (ibClassId(1) << 56) - 1;   // low 56 bits = body

// Bake a kind into a name-derived id: high byte = kind, body = FNV hash (masked to 56 bits).
// consteval: a literal's id is made by the compiler, never by a call — in Debug too. A text known only at run time takes
// the ibString overload below.
consteval ibClassId make_clsid(const char* name, ibClassKind kind) {
	return (ibClassId(static_cast<unsigned char>(kind)) << 56) | (ib_clsid_hash(name) & kIbClsidBodyMask);
}
inline ibClassId make_clsid(const ibString& name, ibClassKind kind) {
	return (ibClassId(static_cast<unsigned char>(kind)) << 56) | (ib_clsid_hash(name) & kIbClsidBodyMask);
}

// Dynamic (CONSTRUCTIVE) id: [63:56] the code of its kind and its metaclass | [55:0] the application's metaId — the
// package and the metaId it counts (appMetaId.h). (kind, application's metaId) is unique by construction, no hash, no
// possible collision: two packages' objects of one number are two classes. The metaclass says what it is of.
//
// ⭐ ANY: A FIELD LEFT AT 0 IS EVERY VALUE IT COULD HOLD. An application's metaId of 0 is no metaobject's — every package
// numbers from 1000 up, a synthetic object's is negative — so it is EVERY one of its kind and metaclass, of every
// package, and a metaclass of 0 besides makes it every one of its kind. `CatalogRef` is Reference | Catalog | 0,
// `AnyRef` Reference | 0 | 0: a barrier is spelled in the bits of what it admits, and whether it admits a value
// is read off the two ids (clsid_admits, below).
constexpr ibClassId   kIbClsidAppMetaIdMask  = kIbClsidBodyMask;
constexpr int         kIbClsidMetaclassShift = 48;
constexpr ibClassId   kIbClsidMetaclassMask  = 0xFFULL;
constexpr ibAppMetaId kIbClsidAnyMetaId      = ibAppMetaId();

// ⭐ A METACLASS'S OWN ID CARRIES ITS NUMBER under the Metadata code, so the metaclass reads the same off the class's
// own id and off every value of it (clsid_metaclass, below), and the family read off a value names its metaclass
// exactly. Never 0, which is no metaclass.
constexpr ibClassId make_clsid_metaclass(ibClassMetaclass metaclass) {
	return (ibClassId(static_cast<unsigned char>(ibClassKind_Metadata)) << 56) | ((ibClassId(metaclass) & kIbClsidMetaclassMask) << kIbClsidMetaclassShift);
}

// The application's metaId goes in as its 56 bits, the package and its metaId already in them (appMetaId.h), under
// the code of the kind and the metaclass. Never a bare metaId: it names the application's object of that number, a
// package's or not.
constexpr ibClassId make_clsid_dynamic(const ibAppMetaId& id, ibClassKind kind, ibClassMetaclass metaclass = ibClassMetaclass_None) {
	return (ibClassId(clsid_code(kind, metaclass)) << 56) | (static_cast<ibClassId>(id) & kIbClsidAppMetaIdMask);
}

// --- static name→id wrappers — the ergonomic replacements for string_to_clsid at a
//     kind-known callsite: value_to_clsid("DynamicList"), control_to_clsid("Button"), … ---
consteval ibClassId primitive_to_clsid(const char* n) { return make_clsid(n, ibClassKind_Primitive); }
consteval ibClassId value_to_clsid    (const char* n) { return make_clsid(n, ibClassKind_Value); }
consteval ibClassId control_to_clsid  (const char* n) { return make_clsid(n, ibClassKind_Control); }
consteval ibClassId system_to_clsid   (const char* n) { return make_clsid(n, ibClassKind_System); }
consteval ibClassId enum_to_clsid     (const char* n) { return make_clsid(n, ibClassKind_Enum); }
consteval ibClassId context_to_clsid  (const char* n) { return make_clsid(n, ibClassKind_Context); }
consteval ibClassId metadata_to_clsid (const char* n) { return make_clsid_metaclass(metadata_to_metaclass(n)); }
consteval ibClassId picture_to_clsid  (const char* n) { return make_clsid(n, ibClassKind_Picture); }
// wxString overloads — for callsites passing wxT("XX") (wide literal) or a runtime string.
inline ibClassId primitive_to_clsid(const ibString& n) { return make_clsid(n, ibClassKind_Primitive); }
inline ibClassId value_to_clsid    (const ibString& n) { return make_clsid(n, ibClassKind_Value); }
inline ibClassId control_to_clsid  (const ibString& n) { return make_clsid(n, ibClassKind_Control); }
inline ibClassId system_to_clsid   (const ibString& n) { return make_clsid(n, ibClassKind_System); }
inline ibClassId enum_to_clsid     (const ibString& n) { return make_clsid(n, ibClassKind_Enum); }
inline ibClassId context_to_clsid  (const ibString& n) { return make_clsid(n, ibClassKind_Context); }
inline ibClassId metadata_to_clsid (const ibString& n) { return make_clsid_metaclass(metadata_to_metaclass(static_cast<const char*>(n.utf8_str().data()))); }
inline ibClassId picture_to_clsid  (const ibString& n) { return make_clsid(n, ibClassKind_Picture); }

// --- dynamic application's metaId→id wrappers (constructive body) — one per metaobject runtime value ---
constexpr ibClassId reference_to_clsid           (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_Reference, metaclass); }
constexpr ibClassId object_to_clsid              (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_Object, metaclass); }
constexpr ibClassId manager_to_clsid             (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_Manager, metaclass); }
constexpr ibClassId selection_to_clsid           (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_Selection, metaclass); }
constexpr ibClassId tabularSection_to_clsid      (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_TabularSection, metaclass); }
constexpr ibClassId tabularSectionString_to_clsid(const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_TabularSectionString, metaclass); }
constexpr ibClassId characteristic_to_clsid      (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_Characteristic, metaclass); }
constexpr ibClassId recordSet_to_clsid           (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_RecordSet, metaclass); }
constexpr ibClassId recordSetString_to_clsid     (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_RecordSetString, metaclass); }
constexpr ibClassId recordKey_to_clsid           (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_RecordKey, metaclass); }
constexpr ibClassId recordManager_to_clsid       (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_RecordManager, metaclass); }
constexpr ibClassId externalObject_to_clsid      (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_ExternalObject, metaclass); }
constexpr ibClassId externalManager_to_clsid     (const ibAppMetaId& id, ibClassMetaclass metaclass = ibClassMetaclass_None) { return make_clsid_dynamic(id, ibClassKind_ExternalManager, metaclass); }

// --- stateless kind reads — no metadata, no registry, the high byte and the table of codes ---
constexpr ibClassKind clsid_kind (ibClassId c) { return kIbClsidCodes.m_decode[static_cast<unsigned char>(c >> 56)].m_kind; }

// THE APPLICATION'S METAID A DYNAMIC VALUE IS OF — its low 56 bits (make_clsid_dynamic), so the
// metaobject a dynamic value names is readable straight off the bits — no ibMetaData search, no type
// ctor. Worth having a name: a caller that already holds a reference clsid can key on the metaobject
// WITHOUT resolving it, which is the difference between a hash probe and a metadata lookup on a path
// that runs once per reference cell. Its package and its metaId are its GetPackage / GetMetaId: a
// metaId alone names an object in its own package only.
//
// ⚠ MEANINGLESS FOR A STATIC ID, whose body is a name hash. Ask the kind first (IsReference / IsObject
// / … ) — every kind from ibClassKind_Reference up is constructive; below it, the body is a hash.
constexpr ibAppMetaId clsid_appMetaId(ibClassId c) { return c & kIbClsidAppMetaIdMask; }

// …and the metaclass an id is of — a dynamic value's, in its code, or a metaclass's own (it stands under the Metadata
// code itself, make_clsid_metaclass), so `g_metaCatalogCLSID` and every catalog's reference answer alike.
constexpr ibClassMetaclass clsid_metaclass(ibClassId c) {
	const unsigned char code = static_cast<unsigned char>(c >> 56);
	return code == ibClassKind_Metadata ? static_cast<ibClassMetaclass>((c >> kIbClsidMetaclassShift) & kIbClsidMetaclassMask)
		: kIbClsidCodes.m_decode[code].m_metaclass;
}

constexpr bool IsReference     (ibClassId c) { return clsid_kind(c) == ibClassKind_Reference; }
constexpr bool IsObject        (ibClassId c) { return clsid_kind(c) == ibClassKind_Object || clsid_kind(c) == ibClassKind_ExternalObject; }
constexpr bool IsManager       (ibClassId c) { return clsid_kind(c) == ibClassKind_Manager || clsid_kind(c) == ibClassKind_ExternalManager; }
constexpr bool IsSelection     (ibClassId c) { return clsid_kind(c) == ibClassKind_Selection; }
// NOTE: this is the narrow "tabular section" KIND only — NOT the general "is this a table?"
// predicate. Table-ness spans several meta-kinds (TabularSection(+String) /
// RecordSet(+String)) and is answered through the FACTORY (ibValue::IsTableValue → the ctor's
// IsTableValue), not reconstructed from the clsid byte. Don't use this as "is a table".
constexpr bool IsTabularSection(ibClassId c) { return clsid_kind(c) == ibClassKind_TabularSection; }
constexpr bool IsCharacteristic(ibClassId c) { return clsid_kind(c) == ibClassKind_Characteristic; }
constexpr bool IsMetadata      (ibClassId c) { return clsid_kind(c) == ibClassKind_Metadata; }
constexpr bool IsControl       (ibClassId c) { return clsid_kind(c) == ibClassKind_Control; }
constexpr bool IsValue         (ibClassId c) { return clsid_kind(c) == ibClassKind_Value; }
constexpr bool IsEnum          (ibClassId c) { return clsid_kind(c) == ibClassKind_Enum; }
constexpr bool IsPrimitive     (ibClassId c) { return clsid_kind(c) == ibClassKind_Primitive; }
// Any DYNAMIC metaobject runtime value (Reference / Object / Manager / … / External*) —
// the stateless equivalent of ibCtorObjectType_object_meta_value.
constexpr bool IsMetaValue     (ibClassId c) { return clsid_kind(c) >= ibClassKind_Reference && clsid_kind(c) <= ibClassKind_ExternalManager; }

// ⭐⭐ A BARRIER, AND WHAT IT ADMITS — read off the ids, with no registry and no metadata. A dynamic id whose
// application's metaId is ANY is every value of its kind and metaclass — of its kind alone when it names no metaclass.
constexpr bool clsid_is_any(ibClassId c) { return IsMetaValue(c) && clsid_appMetaId(c) == kIbClsidAnyMetaId; }

// …and the barrier a dynamic value belongs to: its own id with the metaId left ANY — `CatalogRef.Goods` is under
// `CatalogRef`. Whether that barrier is registered is the registry's answer: a metaclass keeps one only for the
// kinds it declares (s_features).
constexpr ibClassId clsid_any_of(ibClassId c) { return make_clsid_dynamic(kIbClsidAnyMetaId, clsid_kind(c), clsid_metaclass(c)); }

// ⭐ THE IDS A TYPE ADMITS ARE ONE RANGE, from its own id up to this. A barrier's zeros are the bottom of what
// they stand for and its members fill the rest — a metaclass's family its code, a kind's ANY its whole block of codes;
// any other type is a range of one.
constexpr ibClassId clsid_admitted_max(ibClassId type) {
	if (!clsid_is_any(type))
		return type;
	const ibClsidCode& code = kIbClsidCodes.m_decode[static_cast<unsigned char>(type >> 56)];
	return code.m_metaclass != ibClassMetaclass_None ? type | kIbClsidAppMetaIdMask
		: (ibClassId(code.m_last) << 56) | kIbClsidBodyMask;
}

// Does a value of class `value` pass as `type`: inside its range — the same class, or a member of the barrier.
// Two comparisons, and the same two a type test is in SQL (`_RTRef BETWEEN type AND clsid_admitted_max`).
constexpr bool clsid_admits(ibClassId type, ibClassId value) {
	return type <= value && value <= clsid_admitted_max(type);
}

// A catalog's and a document's metaclass — their classes' ids (g_metaCatalogCLSID, g_metaDocumentCLSID).
static_assert(clsid_metaclass(metadata_to_clsid("MD_CAT")) != clsid_metaclass(metadata_to_clsid("MD_DOC")), "two metaclasses, two ids");
static_assert(clsid_metaclass(metadata_to_clsid("MD_CAT")) != ibClassMetaclass_None
	&& clsid_metaclass(metadata_to_clsid("MD_CAT")) == clsid_metaclass(reference_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_CAT")))),
	"a metaclass's id and its values' answer one metaclass");
static_assert(clsid_kind(reference_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_DOC")))) == ibClassKind_Reference
	&& clsid_kind(recordSet_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_INFR")))) == ibClassKind_RecordSet
	&& clsid_kind(value_to_clsid("Array")) == ibClassKind_Value, "the kind read back off the code, a static one's its own");
static_assert(clsid_metaclass(manager_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_X"))))
	== clsid_metaclass(metadata_to_clsid("MD_X")), "…and a plugin's metaclass, by its number");
static_assert(clsid_metaclass(metadata_to_clsid("MD_X")) >= kIbClsidMetaclassPlugin, "a name the platform does not number is a plugin's");
// Two packages' catalogs of one number: two classes, and CatalogRef admits both.
static_assert(reference_to_clsid(ibAppMetaId(0, 1005), clsid_metaclass(metadata_to_clsid("MD_CAT")))
	!= reference_to_clsid(ibAppMetaId(1, 1005), clsid_metaclass(metadata_to_clsid("MD_CAT"))), "a package's number is its own");
static_assert(clsid_appMetaId(reference_to_clsid(ibAppMetaId(ibAppMetaId::kPackageIdEnd - 1, 1005), clsid_metaclass(metadata_to_clsid("MD_CAT"))))
	== ibAppMetaId(ibAppMetaId::kPackageIdEnd - 1, 1005), "…read back off the class whole");
static_assert(clsid_admits(make_clsid_dynamic(kIbClsidAnyMetaId, ibClassKind_Reference, clsid_metaclass(metadata_to_clsid("MD_CAT"))),
	reference_to_clsid(ibAppMetaId(1, 1005), clsid_metaclass(metadata_to_clsid("MD_CAT")))), "…and a family admits every package's member");
static_assert(clsid_admits(make_clsid_dynamic(kIbClsidAnyMetaId, ibClassKind_Reference, clsid_metaclass(metadata_to_clsid("MD_CAT"))),
	reference_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_CAT")))), "a family admits its member");
static_assert(!clsid_admits(make_clsid_dynamic(kIbClsidAnyMetaId, ibClassKind_Reference, clsid_metaclass(metadata_to_clsid("MD_CAT"))),
	reference_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_DOC")))), "…and not another metaclass's");
static_assert(clsid_admits(make_clsid_dynamic(kIbClsidAnyMetaId, ibClassKind_Reference),
	reference_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_DOC")))), "AnyRef admits every reference");
static_assert(!clsid_admits(make_clsid_dynamic(kIbClsidAnyMetaId, ibClassKind_Reference),
	object_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_DOC")))), "…and nothing that is not one");
static_assert(!clsid_admits(reference_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_CAT"))),
	reference_to_clsid(ibAppMetaId(0, 43), clsid_metaclass(metadata_to_clsid("MD_CAT")))), "a single type is a range of one");
static_assert(clsid_any_of(reference_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_CAT"))))
	== make_clsid_dynamic(kIbClsidAnyMetaId, ibClassKind_Reference, clsid_metaclass(metadata_to_clsid("MD_CAT"))),
	"a catalog's reference is under CatalogRef");

#endif
