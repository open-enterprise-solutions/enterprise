#ifndef _CORE_FORM_ID_H__
#define _CORE_FORM_ID_H__

// A form's element's id — made of the two numbers the application's metaId is made of, so it stands beside it
// (appMetaId.h); core.h has the other ids. Self-contained, as appMetaId.h is.
#include "core/appMetaId.h"

// ⭐ A FORM'S ELEMENT — its id inside its form, every package's told apart: one number of 53 bits, laid out as the
// application's metaId is. The number takes the low 32 — the form's own counter (ibValueForm::GenerateNewId), the form
// itself 1, its commands from 0x40000000 up; the package the 21 above them: 0 — the form's own element, wherever the form
// is (the form is what it is counted in, so no base renumbers it when the form travels in a package), another — an
// element that package added to the form. An element, an attribute and a command are one numbering: a path's first hop
// names one of them, and it is this number's 64 bits (ibSourceId).
//
// 🛑 A STRUCTURE, NOT A NUMBER, as ibAppMetaId is, and not that one: made of its two parts, or read back whole from 64
// bits (the storage, the wire, a path's hop); 32 bits are refused at compile time — a bare number names the form's own
// element, whoever asks.
class ibFormId {
public:
	constexpr ibFormId() = default;   // 0 — no element's

	// …made of the two: whose it is, and its number in the form's counter.
	constexpr ibFormId(ibPackageId package, ibMetaId number)
		: m_value((static_cast<std::int64_t>(static_cast<std::uint32_t>(package) & (ibAppMetaId::kPackageIdEnd - 1)) << ibAppMetaId::kMetaIdBits)
			| static_cast<std::int64_t>(static_cast<std::uint32_t>(number))) {}

	// …or read back whole, as 64 bits hold it — by itself: a finder takes the 64 bits a caller holds (a hop, a value off
	// the wire), and nobody wraps them on the way.
	template<std::integral T> requires (sizeof(T) == sizeof(std::int64_t))
	constexpr ibFormId(T value) : m_value(static_cast<std::int64_t>(value)) {}
	template<std::integral T> requires (sizeof(T) < sizeof(std::int64_t))
	ibFormId(T) = delete;   // a bare number: say its package — ibFormId(package, number)

	// …and assigned the same way: 64 bits whole, a bare number refused.
	template<std::integral T> requires (sizeof(T) == sizeof(std::int64_t))
	constexpr ibFormId& operator=(T value) { m_value = static_cast<std::int64_t>(value); return *this; }
	template<std::integral T> requires (sizeof(T) < sizeof(std::int64_t))
	ibFormId& operator=(T) = delete;

	// …and given back whole the same way, to whatever holds 64 bits (a hop, a model's column id, the wire); to fewer bits
	// refused.
	template<std::integral T> requires (sizeof(T) == sizeof(std::int64_t))
	constexpr operator T() const { return static_cast<T>(m_value); }
	template<std::integral T> requires (sizeof(T) < sizeof(std::int64_t))
	operator T() const = delete;

	constexpr std::int64_t GetValue() const { return m_value; }
	constexpr ibPackageId GetPackage() const { return static_cast<ibPackageId>(m_value >> ibAppMetaId::kMetaIdBits); }
	constexpr ibMetaId GetMetaId() const { return static_cast<ibMetaId>(static_cast<std::uint32_t>(m_value)); }
	constexpr bool IsOk() const { return m_value > 0; }

	friend constexpr bool operator==(const ibFormId&, const ibFormId&) = default;
	friend constexpr auto operator<=>(const ibFormId&, const ibFormId&) = default;
	// …and with 64 bits as they are (a hop): fewer bits are a bare number, refused.
	friend constexpr bool operator==(const ibFormId& id, std::int64_t value) { return id.m_value == value; }
	friend constexpr auto operator<=>(const ibFormId& id, std::int64_t value) { return id.m_value <=> value; }
	template<std::integral T> requires (sizeof(T) < sizeof(std::int64_t))
	friend bool operator==(const ibFormId&, T) = delete;

private:
	std::int64_t m_value = 0;
};

static_assert(sizeof(ibFormId) == sizeof(std::int64_t), "one number, as it is stored and sent");
static_assert(ibFormId(0, 2).GetValue() == 2, "the form's own are its counter's numbers");
static_assert(ibFormId(7, 0x40000001).GetPackage() == 7 && ibFormId(7, 0x40000001).GetMetaId() == 0x40000001,
	"a package's gives back its package and its number, a command's too");
static_assert(ibFormId(ibAppMetaId::kPackageIdEnd - 1, -1).GetValue() < (std::int64_t(1) << 53),
	"…all of it a number a double holds exactly — the browser's");

#endif
