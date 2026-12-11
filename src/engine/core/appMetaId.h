#ifndef _CORE_APP_META_ID_H__
#define _CORE_APP_META_ID_H__

// The application's metaId — what a dynamic clsid is made of (clsid.h), so it stands under it; core.h has the other
// ids. Self-contained, as clsid.h is.
#include <compare>
#include <concepts>
#include <cstdint>

typedef int ibMetaId;
// A PACKAGE'S ID — an application's package numbers its objects as an application does, from 1000 up, and this
// tells its numbers from everybody else's. The application itself is package 0; a package's is folded from its guid
// (make_packageId, core.h), so it is the same in every base.
typedef int ibPackageId;

// ⭐ THE APPLICATION'S METAID — a metaId as the application sees it, every package's told apart: one number of 53 bits,
// inside the 56 of a dynamic clsid's body (clsid.h), a table's and a column's name, an id on the wire. The metaId keeps
// its 32 bits whole, in every configuration (Max, 2026-12-09: a catalog of fifty attributes and tens of tables takes
// hundreds, an ERP of many modules would reach a million — the metaId is looked at for decades); the package takes the
// 21 above it, the application's own being 0, so `>> 32` alone tells whose an id is. 21 and not 24, so that every id is
// a number a double holds exactly — a browser's, a JSON reader's (Max, 2026-12-11: at 24, seven packages in eight gave
// ids past 2^53, a BigInt in the browser).
//
// 🛑 A STRUCTURE, NOT A NUMBER: a bare metaId does not turn into one by itself, nor one into a bare metaId — counted
// in its own tree, a bare one names the application's object of that number from wherever it is asked, a package's
// or not (Max, 2026-12-08: three such lookups found by reading). It is made of its two parts, or read back whole
// from 64 bits (a clsid, the storage, the wire); 32 bits are refused at compile time.
class ibAppMetaId {
public:
	static constexpr int kMetaIdBits = 32;                               // the metaId, whole
	static constexpr ibPackageId kPackageIdEnd = 1 << 21;                // a package's number, 1 … 2^21 - 1, above it

	constexpr ibAppMetaId() = default;   // 0 — no metaobject's

	// …made of the two. The metaId goes in as its 32 bits, so a negative one (a synthetic object's) comes back as itself.
	constexpr ibAppMetaId(ibPackageId package, ibMetaId metaId)
		: m_value((static_cast<std::int64_t>(static_cast<std::uint32_t>(package) & (kPackageIdEnd - 1)) << kMetaIdBits)
			| static_cast<std::int64_t>(static_cast<std::uint32_t>(metaId))) {}

	// …or read back whole, as 64 bits hold it — by itself: a door or a search that takes one takes the 64 bits a caller
	// holds (a member's data, a source's hop, a column's id), and nobody wraps them on the way (Max, 2026-12-09).
	template<std::integral T> requires (sizeof(T) == sizeof(std::int64_t))
	constexpr ibAppMetaId(T value) : m_value(static_cast<std::int64_t>(value)) {}
	template<std::integral T> requires (sizeof(T) < sizeof(std::int64_t))
	ibAppMetaId(T) = delete;   // a bare metaId: say its package — ibAppMetaId(package, metaId)

	// …and assigned the same way: 64 bits whole, a bare metaId refused.
	template<std::integral T> requires (sizeof(T) == sizeof(std::int64_t))
	constexpr ibAppMetaId& operator=(T value) { m_value = static_cast<std::int64_t>(value); return *this; }
	template<std::integral T> requires (sizeof(T) < sizeof(std::int64_t))
	ibAppMetaId& operator=(T) = delete;

	// …and given back whole the same way, to whatever holds 64 bits (the storage, the wire, a column's id) — by itself
	// too; to fewer bits refused, as a bare metaId it is not.
	template<std::integral T> requires (sizeof(T) == sizeof(std::int64_t))
	constexpr operator T() const { return static_cast<T>(m_value); }
	template<std::integral T> requires (sizeof(T) < sizeof(std::int64_t))
	operator T() const = delete;

	constexpr std::int64_t GetValue() const { return m_value; }
	constexpr ibPackageId GetPackage() const { return static_cast<ibPackageId>(m_value >> kMetaIdBits); }
	constexpr ibMetaId GetMetaId() const { return static_cast<ibMetaId>(static_cast<std::uint32_t>(m_value)); }
	constexpr bool IsOk() const { return m_value > 0; }

	friend constexpr bool operator==(const ibAppMetaId&, const ibAppMetaId&) = default;
	friend constexpr auto operator<=>(const ibAppMetaId&, const ibAppMetaId&) = default;
	// …and with 64 bits as they are: the number read as one and the one given as a number would be two ways to the same
	// answer, and the compiler would take neither. Fewer bits are a bare metaId: refused.
	friend constexpr bool operator==(const ibAppMetaId& id, std::int64_t value) { return id.m_value == value; }
	friend constexpr auto operator<=>(const ibAppMetaId& id, std::int64_t value) { return id.m_value <=> value; }
	template<std::integral T> requires (sizeof(T) < sizeof(std::int64_t))
	friend bool operator==(const ibAppMetaId&, T) = delete;

private:
	std::int64_t m_value = 0;
};

static_assert(sizeof(ibAppMetaId) == sizeof(std::int64_t), "one number, as it is stored and sent");
static_assert(ibAppMetaId(0, 1005).GetValue() == 1005, "the application's are its metaIds");
static_assert(ibAppMetaId(0, -5).GetPackage() == 0 && ibAppMetaId(0, -5).GetMetaId() == -5,
	"…a synthetic object's negative one too");
static_assert(ibAppMetaId(1, 0x7FFFFFFF).GetPackage() == 1 && ibAppMetaId(1, 0x7FFFFFFF).GetMetaId() == 0x7FFFFFFF,
	"a package's gives back its package and its metaId, all 32 bits of it");
static_assert(ibAppMetaId(ibAppMetaId::kPackageIdEnd - 1, -1).GetValue() < (std::int64_t(1) << 53),
	"…all of it a number a double holds exactly, and so inside the 56 bits a clsid gives it");

#endif
