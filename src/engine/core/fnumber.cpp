#include <limits>
#include "core/fnumber.h"

#include "core/memory/memoryStream.h" // ibReaderMemory / ibWriterMemory
#include "core/memory/memoryPool.h"   // ibMemoryPool — the heap tier's block, as a text's
#include "core/fstring.h"       // ibString — ToString into the engine's string

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <new>           // the heap tier's block, made in place
#include <ostream>
#include <stdexcept>
#include <string>
#include <type_traits>   // std::conditional — the digits' character, by the text written
#include <vector>

// Carry/borrow primitives.
//
// On MSVC targeting x86/x64 we use the documented _addcarry_u32 / _subborrow_u32
// intrinsics from <intrin.h>, which compile to single ADC/SBB instructions.
//
// On clang/gcc — x86 or otherwise — the portable 64-bit-wide fallback is used.
// On x86 those compilers reliably pattern-match it back to ADC/SBB; on ARM /
// AArch64 (Linux servers, Apple Silicon) it stays a 64-bit add+shift, which is
// still single-cycle on modern cores. Either way the surface stays portable
// — no platform-specific headers leak past this block.
#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
#  include <intrin.h>
#  define IB_USE_MSVC_CARRY_INTRIN 1
#endif

namespace
{
	inline unsigned char ibAddCarry32(unsigned char c_in, uint32_t a, uint32_t b, uint32_t* out)
	{
#if defined(IB_USE_MSVC_CARRY_INTRIN)
		return _addcarry_u32(c_in, a, b, out);
#else
		const uint64_t s = static_cast<uint64_t>(a) + b + c_in;
		*out = static_cast<uint32_t>(s);
		return static_cast<unsigned char>((s >> 32) & 1u);
#endif
	}

	inline unsigned char ibSubBorrow32(unsigned char b_in, uint32_t a, uint32_t b, uint32_t* out)
	{
#if defined(IB_USE_MSVC_CARRY_INTRIN)
		return _subborrow_u32(b_in, a, b, out);
#else
		const uint64_t d = static_cast<uint64_t>(a) - b - b_in;
		*out = static_cast<uint32_t>(d);
		return static_cast<unsigned char>((d >> 32) & 1u);
#endif
	}
}

// ibNumber::BigImpl — heap-tier storage and arithmetic, fully self-contained.
//
// Mantissa is stored sign-magnitude:
//   - `limbs` holds the absolute value in little-endian base-2^32 (limbs[0] is LSB).
//     Empty vector and a vector of all zeros both represent 0; we keep it trimmed.
//   - `negative` is the sign bit. Zero is canonicalised as not-negative.
//   - `exp` is the base-10 exponent. Value = (negative ? -1 : 1) * |limbs| * 10^exp.
//
// Algorithms are textbook schoolbook implementations (Add/Sub/Mul) and Knuth's
// algorithm D, limb by limb, for Div. No dependency on ttmath here — bit packing of the
// inline tier and these routines are everything ibNumber uses.

struct ibNumber::BigImpl
{
	// ⭐ THE LIMBS STAND IN THE NUMBER: eight of them, 256 bits — a sum, a product, a quotient of any two numbers of
	// 38 digits — and only more go to the heap. In a std::vector every step of every operation took a block of its
	// own and gave it back, under the one lock all of them share: eight scripts multiplying at once did the work of
	// one (measured 2026-12-23).
	class Limbs
	{
	public:
		Limbs() noexcept {}
		explicit Limbs(size_t size) { resize(size); }
		Limbs(std::initializer_list<uint32_t> list) { assign(list.begin(), list.end()); }
		Limbs(const Limbs& o) { assign(o.begin(), o.end()); }
		Limbs(Limbs&& o) noexcept { Take(o); }
		~Limbs() { Free(); }
		Limbs& operator=(const Limbs& o) { if (this != &o) assign(o.begin(), o.end()); return *this; }
		Limbs& operator=(Limbs&& o) noexcept { if (this != &o) { Free(); Take(o); } return *this; }

		size_t          size() const noexcept { return m_size; }
		bool            empty() const noexcept { return m_size == 0; }
		uint32_t*       data() noexcept { return m_data; }
		const uint32_t* data() const noexcept { return m_data; }
		uint32_t*       begin() noexcept { return m_data; }
		const uint32_t* begin() const noexcept { return m_data; }
		uint32_t*       end() noexcept { return m_data + m_size; }
		const uint32_t* end() const noexcept { return m_data + m_size; }
		uint32_t&       operator[](size_t i) noexcept { return m_data[i]; }
		uint32_t        operator[](size_t i) const noexcept { return m_data[i]; }
		uint32_t        back() const noexcept { return m_data[m_size - 1]; }

		void clear() noexcept { m_size = 0; }
		void pop_back() noexcept { --m_size; }
		void push_back(uint32_t limb) { if (m_size == m_cap) reserve(m_cap * 2); m_data[m_size++] = limb; }
		// Room for `cap` limbs, those held kept.
		void reserve(size_t cap) {
			if (cap <= m_cap)
				return;
			uint32_t* const room = new uint32_t[cap];
			std::copy(begin(), end(), room);
			Free();
			m_data = room;
			m_cap = cap;
		}
		// `size` limbs, the new ones zero.
		void resize(size_t size) {
			reserve(size);
			if (size > m_size)
				std::fill(end(), m_data + size, 0u);
			m_size = size;
		}
		// [from, to) is not this number's own.
		void assign(const uint32_t* from, const uint32_t* to) {
			m_size = 0;
			reserve(static_cast<size_t>(to - from));
			m_size = static_cast<size_t>(std::copy(from, to, m_data) - m_data);
		}

	private:
		static constexpr size_t kInPlace = 8;

		void Free() noexcept { if (m_data != m_inPlace) delete[] m_data; }
		void Take(Limbs& o) noexcept {
			m_size = o.m_size;
			m_cap = o.m_cap;
			if (o.m_data == o.m_inPlace) {
				m_data = m_inPlace;
				std::copy(o.begin(), o.end(), m_inPlace);
			}
			else
				m_data = o.m_data;
			o.m_data = o.m_inPlace;
			o.m_size = 0;
			o.m_cap = kInPlace;
		}

		uint32_t* m_data = m_inPlace;
		size_t    m_size = 0, m_cap = kInPlace;
		uint32_t  m_inPlace[kInPlace];
	};

	Limbs limbs;
	bool                  negative;
	int32_t               exp;

	BigImpl() noexcept : negative(false), exp(0) {}

	// ---- magnitude utilities (operate on limbs only, ignore sign) ----------------

	static bool IsZeroMag(const Limbs& v) noexcept
	{
		for (uint32_t l : v) if (l) return false;
		return true;
	}

	static void TrimMag(Limbs& v) noexcept
	{
		while (!v.empty() && v.back() == 0) v.pop_back();
	}

	// Returns -1, 0, +1 for |a| vs |b|.
	static int CmpMag(const Limbs& a,
	                  const Limbs& b) noexcept
	{
		// Both are assumed trimmed; if not, normalise via TrimMag at call sites.
		if (a.size() != b.size())
			return a.size() < b.size() ? -1 : 1;
		for (size_t i = a.size(); i-- > 0; ) {
			if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
		}
		return 0;
	}

	// out = a + b (magnitudes). Uses ADC-style carry chain.
	static Limbs AddMag(const Limbs& a,
	                                    const Limbs& b)
	{
		const size_t n = std::max(a.size(), b.size());
		Limbs r;
		r.reserve(n + 1);
		unsigned char carry = 0;
		for (size_t i = 0; i < n; ++i) {
			const uint32_t av = i < a.size() ? a[i] : 0u;
			const uint32_t bv = i < b.size() ? b[i] : 0u;
			uint32_t sum;
			carry = ibAddCarry32(carry, av, bv, &sum);
			r.push_back(sum);
		}
		if (carry) r.push_back(1u);
		return r;
	}

	// out = a - b (magnitudes). Caller guarantees |a| >= |b|. SBB-style borrow chain.
	static Limbs SubMag(const Limbs& a,
	                                    const Limbs& b)
	{
		Limbs r;
		r.reserve(a.size());
		unsigned char borrow = 0;
		for (size_t i = 0; i < a.size(); ++i) {
			const uint32_t av = a[i];
			const uint32_t bv = i < b.size() ? b[i] : 0u;
			uint32_t diff;
			borrow = ibSubBorrow32(borrow, av, bv, &diff);
			r.push_back(diff);
		}
		TrimMag(r);
		return r;
	}

	// out = a * b (magnitudes). Schoolbook O(n*m).
	static Limbs MulMag(const Limbs& a,
	                                    const Limbs& b)
	{
		if (IsZeroMag(a) || IsZeroMag(b)) return {};
		Limbs r(a.size() + b.size());
		for (size_t i = 0; i < a.size(); ++i) {
			uint64_t carry = 0;
			for (size_t j = 0; j < b.size(); ++j) {
				uint64_t cur = static_cast<uint64_t>(a[i]) * b[j] + r[i + j] + carry;
				r[i + j] = static_cast<uint32_t>(cur);
				carry    = cur >> 32;
			}
			r[i + b.size()] += static_cast<uint32_t>(carry);
		}
		TrimMag(r);
		return r;
	}

	// v *= s (small unsigned multiplier). Grows v if needed.
	static void MulMagSmall(Limbs& v, uint32_t s)
	{
		if (s == 0) { v.clear(); return; }
		if (s == 1) return;
		uint64_t carry = 0;
		for (size_t i = 0; i < v.size(); ++i) {
			uint64_t cur = static_cast<uint64_t>(v[i]) * s + carry;
			v[i]  = static_cast<uint32_t>(cur);
			carry = cur >> 32;
		}
		while (carry) {
			v.push_back(static_cast<uint32_t>(carry));
			carry >>= 32;
		}
	}

	// v /= s, returns remainder. s != 0.
	static uint32_t DivMagSmall(Limbs& v, uint32_t s)
	{
		uint64_t rem = 0;
		for (size_t i = v.size(); i-- > 0; ) {
			uint64_t cur = (rem << 32) | v[i];
			v[i] = static_cast<uint32_t>(cur / s);
			rem  = cur % s;
		}
		TrimMag(v);
		return static_cast<uint32_t>(rem);
	}

	// v % s, v untouched. s != 0.
	static uint32_t ModMagSmall(const Limbs& v, uint32_t s) noexcept
	{
		uint64_t rem = 0;
		for (size_t i = v.size(); i-- > 0; )
			rem = ((rem << 32) | v[i]) % s;
		return static_cast<uint32_t>(rem);
	}

	// v += 1, in place.
	static void IncrementMag(Limbs& v)
	{
		for (uint32_t& limb : v)
			if (++limb != 0) return;
		v.push_back(1u);
	}

	// q = a / b, r = a % b. Knuth's algorithm D (TAOCP 4.3.1) on 32-bit limbs: one quotient LIMB per
	// step, estimated from the remainder's top two limbs and corrected at most twice. The base-2
	// division it replaces took one step per BIT and allocated a new remainder on every set bit —
	// 10^6/7 at fifteen places was ~70 steps, ~35 allocations and 2.3 us. A one-limb divisor (a
	// price divided by a quantity) is a single pass of DivMagSmall.
	static void DivModMag(const Limbs& a,
	                      const Limbs& b,
	                      Limbs& q,
	                      Limbs& r)
	{
		q.clear();
		r.clear();
		size_t n = b.size();
		while (n > 0 && b[n - 1] == 0) --n;
		if (n == 0) {
			throw std::runtime_error("ibNumber: division by zero");
		}
		size_t m = a.size();
		while (m > 0 && a[m - 1] == 0) --m;

		if (n == 1) {
			q.assign(a.begin(), a.begin() + m);
			const uint32_t rem = DivMagSmall(q, b[0]);
			if (rem != 0) r.push_back(rem);
			return;
		}
		if (m < n) { r.assign(a.begin(), a.begin() + m); return; }

		// D1: normalise — both shifted left until the divisor's top limb has its high bit set, which
		// is what bounds the estimate below to at most two too large.
		int s = 0;
		while (((b[n - 1] << s) & 0x80000000u) == 0) ++s;
		Limbs vn(n), un(m + 1);
		for (size_t i = n - 1; i > 0; --i)
			vn[i] = static_cast<uint32_t>(((static_cast<uint64_t>(b[i]) << 32) | b[i - 1]) >> (32 - s));
		vn[0] = b[0] << s;
		un[m] = static_cast<uint32_t>(static_cast<uint64_t>(a[m - 1]) >> (32 - s));
		for (size_t i = m - 1; i > 0; --i)
			un[i] = static_cast<uint32_t>(((static_cast<uint64_t>(a[i]) << 32) | a[i - 1]) >> (32 - s));
		un[0] = a[0] << s;

		const uint64_t kBase = 1ull << 32;
		q.clear();
		q.resize(m - n + 1);
		for (size_t j = m - n + 1; j-- > 0; ) {
			// D3: the quotient limb estimated from the top two limbs, corrected by the third.
			const uint64_t top = (static_cast<uint64_t>(un[j + n]) << 32) | un[j + n - 1];
			uint64_t qhat = top / vn[n - 1];
			uint64_t rhat = top % vn[n - 1];
			while (qhat >= kBase || qhat * vn[n - 2] > ((rhat << 32) | un[j + n - 2])) {
				--qhat;
				rhat += vn[n - 1];
				if (rhat >= kBase) break;
			}
			// D4: multiply and subtract.
			int64_t borrow = 0;
			for (size_t i = 0; i < n; ++i) {
				const uint64_t p = qhat * vn[i];
				const int64_t t = static_cast<int64_t>(un[i + j]) - borrow - static_cast<int64_t>(p & 0xFFFFFFFFu);
				un[i + j] = static_cast<uint32_t>(t);
				borrow = static_cast<int64_t>(p >> 32) - (t >> 32);
			}
			const int64_t t = static_cast<int64_t>(un[j + n]) - borrow;
			un[j + n] = static_cast<uint32_t>(t);
			q[j] = static_cast<uint32_t>(qhat);
			// D6: the estimate was one too large — the divisor is added back.
			if (t < 0) {
				--q[j];
				uint64_t carry = 0;
				for (size_t i = 0; i < n; ++i) {
					const uint64_t sum = static_cast<uint64_t>(un[i + j]) + vn[i] + carry;
					un[i + j] = static_cast<uint32_t>(sum);
					carry = sum >> 32;
				}
				un[j + n] += static_cast<uint32_t>(carry);
			}
		}
		// D8: the remainder, shifted back.
		r.resize(n);
		for (size_t i = 0; i + 1 < n; ++i)
			r[i] = static_cast<uint32_t>(((static_cast<uint64_t>(un[i + 1]) << 32) | un[i]) >> s);
		r[n - 1] = un[n - 1] >> s;
		TrimMag(q);
		TrimMag(r);
	}

	// ---- signed operations on BigImpl --------------------------------------------

	bool IsZero() const noexcept { return IsZeroMag(limbs); }

	void SetZero() noexcept { limbs.clear(); negative = false; }

	void ChangeSign() noexcept
	{
		if (!IsZero()) negative = !negative;
	}

	// Returns -1, 0, +1 for *this vs other (sign-aware).
	int Compare(const BigImpl& other) const noexcept
	{
		const bool az = IsZero(), bz = other.IsZero();
		if (az && bz) return 0;
		if (az)       return other.negative ? +1 : -1;
		if (bz)       return negative      ? -1 : +1;
		if (negative != other.negative) return negative ? -1 : +1;
		const int c = CmpMag(limbs, other.limbs);
		return negative ? -c : c;
	}

	void Add(const BigImpl& rhs)
	{
		if (negative == rhs.negative) {
			limbs = AddMag(limbs, rhs.limbs);
		} else {
			const int c = CmpMag(limbs, rhs.limbs);
			if (c >= 0) {
				limbs = SubMag(limbs, rhs.limbs);
			} else {
				limbs = SubMag(rhs.limbs, limbs);
				negative = rhs.negative;
			}
		}
		if (IsZeroMag(limbs)) negative = false;
		TrimMag(limbs);
	}

	void Sub(const BigImpl& rhs)
	{
		BigImpl t = rhs;
		t.ChangeSign();
		Add(t);
	}

	void Mul(const BigImpl& rhs)
	{
		const bool resNeg = (negative != rhs.negative);
		limbs = MulMag(limbs, rhs.limbs);
		negative = (IsZeroMag(limbs) ? false : resNeg);
	}

	// *this = quotient; remainder discarded.
	void Div(const BigImpl& rhs)
	{
		const bool resNeg = (negative != rhs.negative);
		Limbs q, r;
		DivModMag(limbs, rhs.limbs, q, r);
		limbs = std::move(q);
		negative = (IsZeroMag(limbs) ? false : resNeg);
	}

	// |this| *= 10^k (k >= 0). Uses 10^9 chunks (largest power of 10 fitting uint32), the rest in one.
	void MulMagPow10(int32_t k)
	{
		if (k <= 0 || IsZeroMag(limbs)) return;
		static const uint32_t kPow10[9] = { 1u, 10u, 100u, 1000u, 10000u, 100000u, 1000000u, 10000000u, 100000000u };
		limbs.reserve(limbs.size() + static_cast<size_t>(k) / 9 + 1);   // 10^9 < 2^32: a limb per chunk covers it
		while (k >= 9) { MulMagSmall(limbs, 1000000000u); k -= 9; }
		if (k > 0) MulMagSmall(limbs, kPow10[k]);
	}

	// ---- conversions -------------------------------------------------------------

	void FromInt64(int64_t v)
	{
		limbs.clear();
		if (v == 0) { negative = false; exp = 0; return; }
		uint64_t mag;
		if (v < 0) { negative = true;  mag = static_cast<uint64_t>(-(v + 1)) + 1; }
		else       { negative = false; mag = static_cast<uint64_t>(v); }
		limbs.push_back(static_cast<uint32_t>(mag));
		if (mag >> 32) limbs.push_back(static_cast<uint32_t>(mag >> 32));
		exp = 0;
	}

	// Returns true on success. Fails if magnitude doesn't fit.
	bool MagToInt64(int64_t& out) const noexcept
	{
		if (limbs.size() > 2) return false;
		uint64_t mag = 0;
		if (limbs.size() >= 1) mag  = limbs[0];
		if (limbs.size() >= 2) mag |= static_cast<uint64_t>(limbs[1]) << 32;
		if (negative) {
			static const uint64_t kAbsMin = static_cast<uint64_t>(INT64_MAX) + 1ULL;
			if (mag >  kAbsMin) return false;
			if (mag == kAbsMin) { out = INT64_MIN; return true; }
			out = -static_cast<int64_t>(mag);
		} else {
			if (mag > static_cast<uint64_t>(INT64_MAX)) return false;
			out = static_cast<int64_t>(mag);
		}
		return true;
	}

};

// ⭐ ONE BLOCK PER HEAP-TIER NUMBER: the owners' count, the exponent, the sign, how many limbs it holds and how many
// it has room for, then the limbs — one allocation from the pool, as a text's (fstring.cpp). It was the count in one
// block with a BigImpl in it, and the limbs in a std::vector in a second: two allocations from the CRT for every
// number past the immediate tier, three in a checked build (the vector's proxy) — a class id bound as a number
// among them, on every reference cell a copy into a base in memory writes (docs/private/query-one-road.md §7).
// The arithmetic still works on a BigImpl: Load and Store are the two ways between it and the block.
struct ibNumber::SharedBig
{
	std::atomic<long> m_refCount{ 1 };
	int32_t           m_exp = 0;
	uint32_t          m_size = 0;        // the limbs held — trimmed: no zero at the top, none at all for 0
	uint32_t          m_cap;             // the limbs the block has room for
	bool              m_negative = false;

	explicit SharedBig(uint32_t cap) noexcept : m_cap(cap) {}

	uint32_t*       Limbs() noexcept       { return reinterpret_cast<uint32_t*>(this + 1); }
	const uint32_t* Limbs() const noexcept { return reinterpret_cast<const uint32_t*>(this + 1); }

	bool Alone() const noexcept { return m_refCount.load(std::memory_order_acquire) == 1; }
	bool IsZero() const noexcept { return m_size == 0; }

	static size_t BytesFor(size_t cap) noexcept { return sizeof(SharedBig) + cap * sizeof(uint32_t); }

	// Room for `cap` limbs at least — and for as many more as the pool's block holds anyway (ibString::Impl::Make).
	static SharedBig* Make(size_t cap) {
		const size_t asked = BytesFor(cap);
		const int c = ibMemoryPool::detail::ClassOf(asked);
		const size_t bytes = c < 0 ? asked : ibMemoryPool::detail::kClasses[c];
		void* const place = c < 0 ? ::operator new(bytes) : ibMemoryPool::AllocateClass(c);
		return new (place) SharedBig(static_cast<uint32_t>((bytes - sizeof(SharedBig)) / sizeof(uint32_t)));
	}
	// The last owner went: the block goes back to the pool.
	static void Free(SharedBig* shared) noexcept {
		const size_t bytes = BytesFor(shared->m_cap);
		shared->~SharedBig();
		ibMemoryPool::Deallocate(shared, bytes);
	}

	void Load(BigImpl& out) const {
		out.limbs.assign(Limbs(), Limbs() + m_size);
		out.negative = m_negative;
		out.exp = m_exp;
	}
	// `src`'s limbs fit the room (the caller has asked); trimmed here, whatever `src` held at the top.
	void Store(const BigImpl& src) noexcept {
		size_t size = src.limbs.size();
		while (size != 0 && src.limbs[size - 1] == 0) --size;
		if (size != 0) std::memcpy(Limbs(), src.limbs.data(), size * sizeof(uint32_t));
		m_size = static_cast<uint32_t>(size);
		m_negative = size != 0 && src.negative;
		m_exp = size != 0 ? src.exp : 0;
	}
	// …an integer's magnitude and sign, for a block of room for two limbs at least.
	void Store(uint64_t magnitude, bool negative) noexcept {
		Limbs()[0] = static_cast<uint32_t>(magnitude);
		Limbs()[1] = static_cast<uint32_t>(magnitude >> 32);
		m_size = (magnitude >> 32) != 0 ? 2 : magnitude != 0 ? 1 : 0;
		m_negative = m_size != 0 && negative;
		m_exp = 0;
	}
};

namespace
{
	// Aligns two BigImpl operands to a common exp10 by scaling whichever has the larger
	// exp up by powers of 10. After this call a.exp == b.exp and both still represent
	// their original numerical values exactly.
	void AlignExp(ibNumber::BigImpl& a, ibNumber::BigImpl& b)
	{
		if (a.exp == b.exp) return;
		if (a.exp > b.exp) {
			a.MulMagPow10(a.exp - b.exp);
			a.exp = b.exp;
		} else {
			b.MulMagPow10(b.exp - a.exp);
			b.exp = a.exp;
		}
	}

	// The spaces a digit group is written with: a plain one, a no-break one (the presentation's own), a narrow one.
	template <class Char>
	bool IsGroupSpace(Char c)
	{
		return c == L' ' || c == static_cast<Char>(0x00A0) || c == static_cast<Char>(0x202F);
	}

	template <class Char>
	bool IsDigit(Char c)
	{
		return c >= L'0' && c <= L'9';
	}

	// Decimal parser shared by ibNumber(const wxString&) and FromString().
	// Accepts: optional sign, integer digits, optional '.' + fractional digits,
	// optional [eE][+-]?digits. Returns true if at least one digit was consumed.
	// On failure leaves `out` zeroed.
	//
	// Walks the string's buffer directly, to its terminator — ours or a wxString's — no UTF-8
	// conversion, since digits, sign, decimal point and exponent marker are all ASCII and fit in a
	// single code unit of either.
	template <class Char>
	bool TryParseString(const Char* p, ibNumber::BigImpl& out, const Char** end = nullptr)
	{
		out.limbs.clear();
		out.negative = false;
		out.exp = 0;

		if (!p) return false;

		while (*p == L' ' || *p == L'\t') ++p;

		bool negative = false;
		if (*p == L'+') ++p;
		else if (*p == L'-') { negative = true; ++p; }

		int32_t exp10 = 0;
		bool sawDigit = false;
		bool sawPoint = false;

		while (*p) {
			if (*p >= L'0' && *p <= L'9') {
				ibNumber::BigImpl::MulMagSmall(out.limbs, 10u);
				const uint32_t d = static_cast<uint32_t>(*p - L'0');
				if (d != 0) {
					if (out.limbs.empty()) out.limbs.push_back(0u);
					uint64_t cur = static_cast<uint64_t>(out.limbs[0]) + d;
					out.limbs[0] = static_cast<uint32_t>(cur);
					uint64_t carry = cur >> 32;
					size_t i = 1;
					while (carry) {
						if (i >= out.limbs.size()) out.limbs.push_back(0u);
						uint64_t cur2 = static_cast<uint64_t>(out.limbs[i]) + carry;
						out.limbs[i] = static_cast<uint32_t>(cur2);
						carry = cur2 >> 32;
						++i;
					}
				}
				if (sawPoint) --exp10;
				sawDigit = true;
				++p;
			} else if (*p == L'.' && !sawPoint) {
				sawPoint = true;
				++p;
			} else if (sawDigit && !sawPoint && IsGroupSpace(*p) && IsDigit(p[1]) && IsDigit(p[2]) && IsDigit(p[3])
				&& !IsDigit(p[4])) {
				// ⭐ A DIGIT GROUP'S SPACE IS NO PART OF THE NUMBER — `450 000.00`, the way a number is presented
				// (ibVariant::GetString, ibFormatString::Apply): between a digit and three more, before the point, it
				// is passed over, so whatever was shown reads back (Max, 2026-11-25). Any other space ends the number
				// as before: `1 2` is the 1 a text begins with.
				++p;
			} else {
				break;
			}
		}

		if (*p == L'e' || *p == L'E') {
			++p;
			bool eneg = false;
			if (*p == L'+') ++p;
			else if (*p == L'-') { eneg = true; ++p; }
			// STOPS CLIMBING AT THE CEILING, and it must: `eVal * 10` on a long run of digits overflows
			// a signed int32 - undefined behaviour that lands wherever it lands - and even a clean parse
			// of "1e2000000000" produces a value whose only property is that nobody can ever write it
			// down. Held at the limit, the range test below refuses the whole literal.
			int32_t eVal = 0;
			while (*p >= L'0' && *p <= L'9') {
				if (eVal <= ibNumber::kMaxDecodedExp10)
					eVal = eVal * 10 + (*p - L'0');
				++p;
			}
			exp10 += eneg ? -eVal : eVal;
		}

		// ⭐ TEXT IS A DOOR TOO. The same ceiling the blob decoder applies (kMaxDecodedExp10): a literal
		// naming a power of ten past anything writable is not a number this type holds, and the honest
		// answer is the one this parser already has for "that is not a number".
		if (exp10 > ibNumber::kMaxDecodedExp10 || exp10 < -ibNumber::kMaxDecodedExp10) {
			out.limbs.clear();
			return false;
		}

		if (!sawDigit) {
			out.limbs.clear();
			return false;
		}
		ibNumber::BigImpl::TrimMag(out.limbs);
		out.negative = negative && !out.IsZero();
		out.exp = exp10;
		if (end != nullptr)
			*end = p;   // the first character the number did not take
		return true;
	}
}

// Drop the trailing DECIMAL zeros of a value: 0.1000000 and 0.1 are the same number written two ways,
// and every rule that measures "how many digits does this have" must see the same one. Used by the
// division on both operands (so equal inputs size the same quotient) and on its result (so a chain of
// divisions measures real digits and does not creep upward).
void TrimFractionZeros(ibNumber::BigImpl& v)
{
	while (v.exp < 0 && !ibNumber::BigImpl::IsZeroMag(v.limbs) && ibNumber::BigImpl::ModMagSmall(v.limbs, 10u) == 0) {
		ibNumber::BigImpl::DivMagSmall(v.limbs, 10u);
		++v.exp;
	}
}

// ---- bit packing ---------------------------------------------------------------------

// CanBeImmediate / PackImmediate moved to fnumber.h — the store half of every
// arithmetic fast path, which now lives in the header with its operators.

// ImmMantissa / ImmExp moved to fnumber.h — they are the innermost step of
// TryImmInts, which every arithmetic and comparison fast path goes through.

ibNumber::SharedBig* ibNumber::Shared() const
{
	return reinterpret_cast<SharedBig*>(static_cast<uintptr_t>(m_payload & ~1ULL));   // drop the tag
}

void ibNumber::StoreHeap(SharedBig* p) noexcept
{
	m_payload = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)) | 1ULL;   // tag 1 = heap
}

// ---- ctors / dtor / assignment -------------------------------------------------------

// The int and unsigned int constructors, the copies and the moves are in fnumber.h.

// The two signed 64-bit spellings share one body. `long` and `long long` are different
// TYPES even when they are the same width, so both need their own constructor — see the
// note in fnumber.h. FromSigned64 is the single implementation.
void ibNumber::FromSigned64(int64_t v) noexcept
{
	if (CanBeImmediate(v, 0)) {
		m_payload = PackImmediate(v, 0);
		return;
	}
	SharedBig* const p = SharedBig::Make(2);
	p->Store(v < 0 ? static_cast<uint64_t>(-(v + 1)) + 1 : static_cast<uint64_t>(v), v < 0);   // INT64_MIN's magnitude too
	StoreHeap(p);
}

ibNumber::ibNumber(long v) noexcept
	: m_payload(0)
{
	FromSigned64(static_cast<int64_t>(v));
}

ibNumber::ibNumber(long long v) noexcept
	: m_payload(0)
{
	FromSigned64(static_cast<int64_t>(v));
}

// Unsigned twin of FromSigned64 — same reason for two constructors over one body.
void ibNumber::FromUnsigned64(uint64_t v) noexcept
{
	if (v <= static_cast<uint64_t>(kImmMantMax)) {
		m_payload = PackImmediate(static_cast<int64_t>(v), 0);
		return;
	}
	SharedBig* const p = SharedBig::Make(2);
	p->Store(v, false);
	StoreHeap(p);
}

ibNumber::ibNumber(unsigned long v) noexcept
	: m_payload(0)
{
	FromUnsigned64(static_cast<uint64_t>(v));
}

ibNumber::ibNumber(unsigned long long v) noexcept
	: m_payload(0)
{
	FromUnsigned64(static_cast<uint64_t>(v));
}

// ⭐ A DOUBLE IS THE DECIMAL IT STANDS FOR: fifteen significant digits (DBL_DIG, numeric_limits<double>::digits10 - the
// digits a double carries through itself), as SQLite and a spreadsheet spell one. Seventeen are the double's OWN
// precision, not the decimal's: 0.43 came in as 0.42999999999999999 through every door that hands a double over - a
// database's floating column or expression, an OLE VT_R8, an ODBC SQL_DOUBLE - and its tail rode into every sum made
// of it, where the server's SUM, rounded once, answered 33.43 (#646, 2026-11-05). What a double computes over
// decimals rounds back to the decimal result at fifteen; the computations seeded here converge on their own.
ibNumber::ibNumber(double v)
	: m_payload(PackImmediate(0, 0))
{
	if (!std::isfinite(v)) return;  // NaN / Inf collapse to zero.
	wchar_t buf[64];
	const int n = std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%.15g", v);
	if (n <= 0)
		return;

	// `%g` PRINTS THE DECIMAL SEPARATOR OF THE PROCESS LOCALE, and the parser
	// below reads only the dot. A host sets a locale on startup
	// (ibApplicationHost::InitLocale -> ibSetLocale -> setlocale), so under any language
	// that separates with a comma — Russian, Ukrainian, German, French — this
	// produced "0,25", the parse failed, and the value stayed silently ZERO.
	//
	// Which killed every double-seeded computation in the class: Sqrt, Ln, Exp,
	// Log, Pow all seed their Newton iteration with `ibNumber(1.0 / …)`, so
	// Sqrt(16) returned 0 on a Russian desktop and 4 in the test suite. The
	// suite never created application data, so it never left the C locale, and
	// no arithmetic test could see it.
	ibString strDigits(buf, static_cast<size_t>(n));
	strDigits.Replace(ibT(","), ibT("."));

	BigImpl big;
	if (TryParseString(strDigits.c_str(), big))
		StoreBig(big);
}

ibNumber::ibNumber(const ibString& s)
	: m_payload(PackImmediate(0, 0))
{
	BigImpl big;
	if (TryParseString(s.c_str(), big)) StoreBig(big);
}

// A heap-tier number is SHARED: one more owner of its block, nothing copied.
void ibNumber::Hold() const noexcept
{
	Shared()->m_refCount.fetch_add(1, std::memory_order_relaxed);
}

void ibNumber::Clear() noexcept
{
	if (IsHeap()) {
		SharedBig* const shared = Shared();
		if (shared->m_refCount.fetch_sub(1, std::memory_order_acq_rel) == 1)
			SharedBig::Free(shared);   // the last owner
	}
	m_payload = PackImmediate(0, 0);
}

// ---- LoadBig / StoreBig --------------------------------------------------------------

void ibNumber::LoadBig(BigImpl& out) const
{
	if (IsImmediate()) {
		out.FromInt64(ImmMantissa());
		out.exp = ImmExp();
	} else {
		Shared()->Load(out);
	}
}

void ibNumber::StoreBig(const BigImpl& src)
{
	// Zero result — stay where we are, no churn:
	//   - If immediate: write immediate(0,0) directly, no Clear() call.
	//   - If heap: keep the block, just zero it in place. Saves a free and a make on
	//     accumulator patterns that flap to/from zero (e.g. running sum that hits zero
	//     between additions).
	//   A block is written in place only when this number owns it ALONE and its room takes
	//   the limbs; otherwise the result gets a block of its own (copy on write).
	if (src.IsZero()) {
		if (IsHeap() && Shared()->Alone())
			Shared()->Store(src);
		else
			Clear();
		return;
	}

	int64_t m64;
	if (src.MagToInt64(m64) && CanBeImmediate(m64, src.exp)) {
		Clear();
		StoreImmediate(m64, src.exp);
		return;
	}
	if (IsHeap() && Shared()->Alone() && Shared()->m_cap >= src.limbs.size()) {
		Shared()->Store(src);
		return;
	}
	SharedBig* const p = SharedBig::Make(src.limbs.size());
	p->Store(src);
	Clear();
	StoreHeap(p);
}

// ---- arithmetic ----------------------------------------------------------------------

// Cold halves of the compound operators — the immediate-integer fast paths live
// in fnumber.h (see operator+= there) and reach these only when they miss.

ibNumber& ibNumber::AddBig(const ibNumber& rhs)
{
	BigImpl a, b;
	LoadBig(a);
	rhs.LoadBig(b);
	AlignExp(a, b);
	a.Add(b);
	StoreBig(a);
	return *this;
}

ibNumber& ibNumber::SubBig(const ibNumber& rhs)
{
	BigImpl a, b;
	LoadBig(a);
	rhs.LoadBig(b);
	AlignExp(a, b);
	a.Sub(b);
	StoreBig(a);
	return *this;
}

ibNumber& ibNumber::MulBig(const ibNumber& rhs)
{
	// Two immediate numbers, whatever their exponents — an amount by a rate: the product of the mantissas at the sum
	// of the exponents, the pair the road below stores. The integers were taken in the caller (operator*=).
	if (IsImmediate() && rhs.IsImmediate()) {
		const int64_t am = ImmMantissa(), bm = rhs.ImmMantissa();
		if (am >= INT32_MIN && am <= INT32_MAX && bm >= INT32_MIN && bm <= INT32_MAX) {
			const int64_t r = am * bm;
			const int e = r != 0 ? ImmExp() + rhs.ImmExp() : 0;
			if (CanBeImmediate(r, e)) {
				StoreImmediate(r, e);
				return *this;
			}
		}
	}

	BigImpl a, b;
	LoadBig(a);
	rhs.LoadBig(b);
	a.Mul(b);
	a.exp += b.exp;
	StoreBig(a);
	return *this;
}

namespace
{
	// A QUOTIENT OF TWO IMMEDIATE NUMBERS, ON THE STACK: up to 128 bits, little-endian base 2^32 — what the
	// division below builds before it is known whether the answer fits the immediate tier.
	struct ibStackMag
	{
		uint32_t w[4] = {};

		bool IsZero() const noexcept { return (w[0] | w[1] | w[2] | w[3]) == 0; }

		// *this = *this * mul + add; false when the result would not fit the four words.
		bool MulAdd(uint32_t mul, uint32_t add) noexcept
		{
			uint64_t carry = add;
			for (uint32_t& limb : w) {
				const uint64_t cur = static_cast<uint64_t>(limb) * mul + carry;
				limb  = static_cast<uint32_t>(cur);
				carry = cur >> 32;
			}
			return carry == 0;
		}

		uint32_t Mod(uint32_t d) const noexcept
		{
			uint64_t rem = 0;
			for (int i = 3; i >= 0; --i)
				rem = ((rem << 32) | w[i]) % d;
			return static_cast<uint32_t>(rem);
		}

		void Div(uint32_t d) noexcept
		{
			uint64_t rem = 0;
			for (int i = 3; i >= 0; --i) {
				const uint64_t cur = (rem << 32) | w[i];
				w[i] = static_cast<uint32_t>(cur / d);
				rem  = cur % d;
			}
		}
	};
}

ibNumber& ibNumber::operator/=(const ibNumber& rhs)
{
	// Exact integer division only: a single int64 divide when the remainder is
	// zero and the quotient fits immediate (the common "divide evenly" case —
	// split a total, halve, scale). Non-exact divisions (proportions /
	// percentages) and any non-integer operand fall through to the exact-decimal
	// long division below; the result is bit-identical either way.
	int64_t am, bm;
	if (TryImmInts(rhs, am, bm) && bm != 0 && am % bm == 0) {
		const int64_t q = am / bm;
		if (CanBeImmediate(q, 0)) { StoreImmediate(q, 0); return *this; }
	}

	// ⭐⭐ TWO IMMEDIATE OPERANDS ARE DIVIDED WITHOUT THE HEAP — the long division below, a block of digits at a
	// time, with every intermediate on the stack.
	//
	// The general road loads both operands into vectors, inflates the dividend, divides with vectors of its own
	// for the quotient and the remainder, and copies the answer into a new heap number: some nine allocations
	// for one `10^6 / 7`, and they were most of its 185 ns (CI, NumberBench, 2026-10-01; perf night PR #219
	// measured the division at 135 times a native one). Here the dividend is never inflated at all: the whole
	// part is one int64 division, and the digits after it come FIVE AT A TIME — a remainder is below the
	// divisor, at most 2^46, so it times 10^5 still fits in 63 bits. The quotient is built in four words on
	// the stack, and the heap is touched only to store it, when it does not fit the immediate tier.
	//
	// Every rule is the general road's, in its order — the operands trimmed of decimal zeros, the room sized
	// on them, the last digit rounded half away from zero, the quotient's zeros dropped — so the answer is
	// the same to the last bit (NumberDivision.TheImmediateRoadAnswersAsTheGeneralOne holds the two roads to
	// it). A zero on either side, and a room past 24 places (past four words), take the general road.
	if (IsImmediate() && rhs.IsImmediate() && ImmMantissa() != 0 && rhs.ImmMantissa() != 0) {
		const int64_t ma = ImmMantissa(), mb = rhs.ImmMantissa();
		uint64_t ua = ma < 0 ? 0 - static_cast<uint64_t>(ma) : static_cast<uint64_t>(ma);
		uint64_t ub = mb < 0 ? 0 - static_cast<uint64_t>(mb) : static_cast<uint64_t>(mb);
		int32_t ea = ImmExp(), eb = rhs.ImmExp();
		while (ea < 0 && ua % 10 == 0) { ua /= 10; ++ea; }   // TrimFractionZeros, on one word
		while (eb < 0 && ub % 10 == 0) { ub /= 10; ++eb; }

		const int32_t fracA = ea < 0 ? -ea : 0;
		const int32_t fracB = eb < 0 ? -eb : 0;
		int32_t extra = kDivExtraDigits;
		if (fracA + extra > kMaxDivFracDigits)
			extra = fracA >= kMaxDivFracDigits ? 0 : kMaxDivFracDigits - fracA;
		const int32_t inflate = extra + fracB;

		// |dividend| < 2^47 and 10^24 < 2^80: a quotient carried to 24 places fits the four words.
		if (inflate <= 24) {
			static constexpr uint32_t kBlockPow10[] = { 1u, 10u, 100u, 1000u, 10000u, 100000u };
			ibStackMag q;
			const uint64_t whole = ua / ub;
			uint64_t rem = ua % ub;
			q.w[0] = static_cast<uint32_t>(whole);
			q.w[1] = static_cast<uint32_t>(whole >> 32);
			bool fits = true;
			for (int32_t left = inflate; left > 0 && fits; ) {
				const int32_t step = left < 5 ? left : 5;
				rem *= kBlockPow10[step];
				const uint64_t block = rem / ub;   // below 10^5: rem was below ub before it was scaled
				rem %= ub;
				fits = q.MulAdd(kBlockPow10[step], static_cast<uint32_t>(block));
				left -= step;
			}
			if (fits && rem != 0 && 2 * rem >= ub)
				fits = q.MulAdd(1u, 1u);   // the last digit rounded, as below
			if (fits) {
				int32_t exp = ea - inflate - eb;
				while (exp < 0 && !q.IsZero() && q.Mod(10u) == 0) { q.Div(10u); ++exp; }
				const bool negative = (ma < 0) != (mb < 0);

				// Stored as StoreBig stores — the immediate tier when the magnitude fits it, the heap otherwise —
				// but without building the vector first when it is not needed.
				if (q.w[2] == 0 && q.w[3] == 0 && q.w[1] <= 0x7FFFFFFFu) {
					const int64_t magnitude = static_cast<int64_t>((static_cast<uint64_t>(q.w[1]) << 32) | q.w[0]);
					const int64_t signedMagnitude = negative ? -magnitude : magnitude;
					if (CanBeImmediate(signedMagnitude, exp)) {
						Clear();
						StoreImmediate(signedMagnitude, exp);
						return *this;
					}
				}
				size_t used = 4;
				while (used > 0 && q.w[used - 1] == 0) --used;
				BigImpl quotient;
				quotient.limbs.assign(q.w, q.w + used);
				quotient.negative = negative;
				quotient.exp      = exp;
				StoreBig(quotient);
				return *this;
			}
		}
	}

	BigImpl a, b;
	LoadBig(a);
	rhs.LoadBig(b);

	// ⭐⭐ THE QUOTIENT'S LENGTH IS DECIDED BEFORE THE DIVISION, NOT DISCOVERED DURING IT.
	//
	// A third divided by anything is an endless fraction, and there is no point at which the long
	// division "notices" it: it would go on producing digits for as long as it is asked to. So it is
	// asked for exactly as many as the rule allows (kDivExtraDigits beyond what the dividend carries,
	// kMaxDivFracDigits as the stop for a chain), and the dividend is inflated by precisely that much
	// up front. What comes out is a finite number of the declared length; nothing is left
	// half-computed, and the part that WAS computed is kept whole.
	//
	// The remainder is not lost silently either: it is what `%` returns, exactly, so quotient and
	// remainder together still reconstruct the operand to the last digit.
	//
	// MEASURED ON THE NORMALISED FORM. 0.1 and 0.1000000 are one number written two ways, and if the
	// step is measured on the way they happen to be written, two equal operands produce quotients of
	// different length — which are then not equal. Trimmed first, they cannot.
	TrimFractionZeros(a);
	TrimFractionZeros(b);

	const int32_t fracA = a.exp < 0 ? -a.exp : 0;
	const int32_t fracB = b.exp < 0 ? -b.exp : 0;

	// ⚠ THE ROOM IS A CONSTANT, NOT A FUNCTION OF THE DIVIDEND. `extra` is what gets ADDED to the
	// dividend's own digits (the inflation below is measured from a.exp), so writing `fracA + …` here
	// grants the room TWICE: the quotient comes out at 2*fracA + 15 and every division in a chain
	// DOUBLES the length — 15, 45, 105, … which is not slow, it is unbounded. (Caught by
	// NumberDivision.RoomIsAddedToTheDividendsOwnLength; the chain test simply never returned.)
	//
	// The ceiling then takes the ROOM away, never the digits that arrived: a dividend already past it
	// keeps every one of them and is granted nothing more.
	int32_t extra = kDivExtraDigits;
	if (fracA + extra > kMaxDivFracDigits)
		extra = fracA >= kMaxDivFracDigits ? 0 : kMaxDivFracDigits - fracA;

	// ⚠ THE ROOM IS ADDED TO THE DIVIDEND'S OWN LENGTH — never to its MAGNITUDE. Inflating by
	// (a.exp - b.exp + digits) would put the quotient at exactly -digits, which reads well and is a
	// trap: a dividend of 10^1000 would then be multiplied out into a thousand-digit integer to hold
	// decimal places nobody wants on a number that size. The digits asked for are the digits BEYOND
	// what the dividend already carries, so the inflation is bounded by the rule, not by the value.
	const int32_t inflate = extra + fracB;   // + fracB so the divisor's own digits do not shorten the answer
	a.MulMagPow10(inflate);
	a.exp -= inflate;
	a.exp -= b.exp;

	// ⭐ THE LAST DIGIT IS ROUNDED, NOT DROPPED. The long division hands back the remainder, and a
	// remainder of half the divisor or more means the digit above it is nearer the truth — the same
	// round-half-away-from-zero Round() applies. Truncating instead reported 2/3 as 0.666…6, which is
	// not the nearest number of that length and biases every proportion downwards.
	const bool resNeg = (a.negative != b.negative);
	BigImpl::Limbs quotient, remainder;
	BigImpl::DivModMag(a.limbs, b.limbs, quotient, remainder);
	if (!BigImpl::IsZeroMag(remainder)) {
		BigImpl::MulMagSmall(remainder, 2u);   // the remainder is not needed past this comparison
		BigImpl::TrimMag(remainder);           // CmpMag compares trimmed magnitudes
		if (BigImpl::CmpMag(remainder, b.limbs) >= 0)
			BigImpl::IncrementMag(quotient);
	}
	a.limbs    = std::move(quotient);
	a.negative = (BigImpl::IsZeroMag(a.limbs) ? false : resNeg);

	// ⭐ AND THE ZEROES IT DID NOT NEED GO AWAY. A quotient is always produced at the full declared
	// length, so 1/8 comes back as 0.125 followed by however many zeros the step asked for — which is
	// not what it is, and worse, is what the NEXT division would measure to size its own step.
	BigImpl::TrimMag(a.limbs);
	TrimFractionZeros(a);

	StoreBig(a);
	return *this;
}

ibNumber ibNumber::operator-() const
{
	// An immediate number negates in its word; a zero is (0, 0), as StoreBig stores it, and only -2^46 has no
	// immediate opposite and goes below.
	if (IsImmediate()) {
		const int64_t m = -ImmMantissa();
		const int e = m == 0 ? 0 : ImmExp();
		if (CanBeImmediate(m, e)) {
			ibNumber r;
			r.StoreImmediate(m, e);
			return r;
		}
	}

	BigImpl b;
	LoadBig(b);
	b.ChangeSign();
	ibNumber r;
	r.StoreBig(b);
	return r;
}

// Cold half only — the immediate-integer fast path moved into the header
// (see ibNumber::Compare there), so a caller resolves `i < n` without a call.
int ibNumber::CompareBig(const ibNumber& rhs) const
{
	// ⭐ TWO AMOUNTS ARE COMPARED WHERE THEY ARE ADDED (#646): both immediate, brought to one exponent as + and - bring
	// them (TryImmAligned). Only integers were compared without building two heap numbers, so a report's sort by an
	// amount or a price allocated on every comparison: 15-18% of a compose_run over 100 000 turnovers (Debug samples,
	// 2026-11-04).
	int64_t am, bm;
	int32_t exp10;
	if (TryImmAligned(rhs, am, bm, exp10))
		return (am > bm) - (am < bm);

	BigImpl a, b;
	LoadBig(a);
	rhs.LoadBig(b);
	AlignExp(a, b);
	return a.Compare(b);
}

bool ibNumber::IsZero() const noexcept
{
	if (IsImmediate()) return ImmMantissa() == 0;
	return Shared()->IsZero();
}

int64_t ibNumber::ToInt64() const
{
	if (IsImmediateInteger())
		return ImmMantissa();   // an immediate integer is its mantissa — ToInt (fnumber.h) says why it is asked first

	BigImpl b;
	LoadBig(b);
	if (b.exp > 0) {
		b.MulMagPow10(b.exp);
		b.exp = 0;
	} else if (b.exp < 0) {
		// Floor towards zero by integer-dividing magnitude by 10^|exp|.
		BigImpl::Limbs div = { 1u };
		BigImpl divisor; divisor.limbs = div;
		divisor.MulMagPow10(-b.exp);
		BigImpl::Limbs q, r;
		BigImpl::DivModMag(b.limbs, divisor.limbs, q, r);
		b.limbs = std::move(q);
		if (b.IsZero()) b.negative = false;
		b.exp = 0;
	}
	int64_t out;
	if (!b.MagToInt64(out)) {
		throw std::overflow_error("ibNumber::ToInt64 overflow");
	}
	return out;
}

// Cold half only — the immediate integer is read in the header (see ibNumber::ToInt there).
int ibNumber::ToIntBig() const
{
	BigImpl b;
	LoadBig(b);
	// Truncate fractional part toward zero by dividing magnitude by 10^|exp|.
	if (b.exp < 0) {
		BigImpl divisor; divisor.limbs.push_back(1u);
		divisor.MulMagPow10(-b.exp);
		BigImpl::Limbs q, r;
		BigImpl::DivModMag(b.limbs, divisor.limbs, q, r);
		b.limbs = std::move(q);
		if (b.IsZero()) b.negative = false;
		b.exp = 0;
	} else if (b.exp > 0) {
		b.MulMagPow10(b.exp);
		b.exp = 0;
	}
	int64_t v;
	if (!b.MagToInt64(v)) return b.negative ? INT_MIN : INT_MAX;
	if (v >  static_cast<int64_t>(INT_MAX)) return INT_MAX;
	if (v <  static_cast<int64_t>(INT_MIN)) return INT_MIN;
	return static_cast<int>(v);
}

// Cold half only — an immediate number is hashed in the header (see ibNumber::GetHash there). Nine zeros a step while
// they last, then one, so a 10^200 is not two hundred long divisions.
std::uint64_t ibNumber::GetHashBig() const
{
	BigImpl b;
	LoadBig(b);
	BigImpl::TrimMag(b.limbs);
	if (!b.IsZero()) {
		for (; BigImpl::ModMagSmall(b.limbs, 1000000000u) == 0; b.exp += 9)
			BigImpl::DivMagSmall(b.limbs, 1000000000u);
		for (; BigImpl::ModMagSmall(b.limbs, 10u) == 0; ++b.exp)
			BigImpl::DivMagSmall(b.limbs, 10u);
	}
	int64_t mant;
	if (b.MagToInt64(mant))
		return HashImmediate(mant, b.exp);
	std::uint64_t h = ibHashStep(kIbHashBasis, b.negative ? 1u : 0u);
	h = ibHashStep(h, static_cast<std::uint64_t>(static_cast<int64_t>(b.exp)));
	for (const uint32_t limb : b.limbs)
		h = ibHashStep(h, limb);
	return h;
}

// …and of ToUInt.
unsigned int ibNumber::ToUIntBig() const
{
	BigImpl b;
	LoadBig(b);
	if (b.negative) return 0u;
	if (b.exp < 0) {
		BigImpl divisor; divisor.limbs.push_back(1u);
		divisor.MulMagPow10(-b.exp);
		BigImpl::Limbs q, r;
		BigImpl::DivModMag(b.limbs, divisor.limbs, q, r);
		b.limbs = std::move(q);
		if (b.IsZero()) b.negative = false;
		b.exp = 0;
	} else if (b.exp > 0) {
		b.MulMagPow10(b.exp);
		b.exp = 0;
	}
	int64_t v;
	if (!b.MagToInt64(v)) return UINT_MAX;
	if (v < 0) return 0u;
	if (static_cast<uint64_t>(v) > static_cast<uint64_t>(UINT_MAX)) return UINT_MAX;
	return static_cast<unsigned int>(v);
}

int ibNumber::ToSigned64(int64_t& out) const
{
	if (IsImmediateInteger()) {   // ToInt (fnumber.h) says why it is asked first
		out = ImmMantissa();
		return 0;
	}

	BigImpl b;
	LoadBig(b);
	if (b.exp < 0) {
		BigImpl divisor; divisor.limbs.push_back(1u);
		divisor.MulMagPow10(-b.exp);
		BigImpl::Limbs q, r;
		BigImpl::DivModMag(b.limbs, divisor.limbs, q, r);
		b.limbs = std::move(q);
		if (b.IsZero()) b.negative = false;
		b.exp = 0;
	} else if (b.exp > 0) {
		b.MulMagPow10(b.exp);
		b.exp = 0;
	}
	if (!b.MagToInt64(out)) return 1; // overflow (ttmath-compat semantics)
	return 0;
}

float ibNumber::ToFloat() const
{
	return static_cast<float>(ToDouble());
}

void ibNumber::SetZero() noexcept
{
	Clear();
}

ibNumber ibNumber::Round() const
{
	BigImpl b;
	LoadBig(b);
	if (b.exp >= 0) return *this;

	BigImpl divisor; divisor.limbs.push_back(1u);
	divisor.MulMagPow10(-b.exp);
	BigImpl::Limbs q, r;
	BigImpl::DivModMag(b.limbs, divisor.limbs, q, r);

	// half-away-from-zero: if 2*r >= divisor, bump quotient by 1
	BigImpl::Limbs r2 = BigImpl::AddMag(r, r);
	if (BigImpl::CmpMag(r2, divisor.limbs) >= 0) {
		BigImpl::Limbs one; one.push_back(1u);
		q = BigImpl::AddMag(q, one);
	}

	BigImpl res;
	res.limbs   = std::move(q);
	res.negative = b.negative && !res.IsZero();
	res.exp     = 0;

	ibNumber out; out.StoreBig(res);
	return out;
}

ibNumber ibNumber::Trunc() const
{
	BigImpl b;
	LoadBig(b);
	if (b.exp < 0) {
		BigImpl divisor; divisor.limbs.push_back(1u);
		divisor.MulMagPow10(-b.exp);
		BigImpl::Limbs q, r;
		BigImpl::DivModMag(b.limbs, divisor.limbs, q, r);
		b.limbs = std::move(q);
		if (b.IsZero()) b.negative = false;
		b.exp = 0;
	}
	ibNumber out;
	out.StoreBig(b);
	return out;
}

ibNumber ibNumber::Round(int n) const
{
	if (n < 0) n = 0;
	// ⭐ AN IMMEDIATE NUMBER IS ROUNDED IN ITS WORD, as the road below rounds it: nothing past the n-th digit is
	// itself; otherwise its magnitude is divided by 10^k, half away from zero, and kept at the exponent -n — the
	// pair StoreBig would store. Through the road below every call built a BigImpl, an allocation and a free even
	// when there was nothing to cut, and a qualifier rounds every number a value table's cell hands back
	// (ibQualifierNumber::Adjust; Debug, 2026-11-14).
	if (IsImmediate()) {
		const int e = ImmExp();
		if (e >= -n)
			return *this;
		const int k = -n - e;   // > 0 digits to remove
		const int64_t m = ImmMantissa();
		const uint64_t mag = m < 0 ? static_cast<uint64_t>(-m) : static_cast<uint64_t>(m);   // < 2^46
		uint64_t q = 0;
		if (k <= 18) {   // 10^18 fits; past it the magnitude is below half of the divisor and rounds to zero
			uint64_t divisor = 1;
			for (int i = 0; i < k; ++i)
				divisor *= 10;
			q = mag / divisor;
			if (2 * (mag % divisor) >= divisor)
				++q;
		}
		if (q == 0)
			return ibNumber();
		const int64_t r = m < 0 ? -static_cast<int64_t>(q) : static_cast<int64_t>(q);
		if (CanBeImmediate(r, -n)) {
			ibNumber out;
			out.StoreImmediate(r, -n);
			return out;
		}
	}
	BigImpl b;
	LoadBig(b);
	if (b.exp >= -n) return *this;

	const int32_t toRemove = -n - b.exp; // > 0
	BigImpl divisor; divisor.limbs.push_back(1u);
	divisor.MulMagPow10(toRemove);
	BigImpl::Limbs q, r;
	BigImpl::DivModMag(b.limbs, divisor.limbs, q, r);

	BigImpl::Limbs r2 = BigImpl::AddMag(r, r);
	if (BigImpl::CmpMag(r2, divisor.limbs) >= 0) {
		BigImpl::Limbs one; one.push_back(1u);
		q = BigImpl::AddMag(q, one);
	}

	BigImpl res;
	res.limbs    = std::move(q);
	res.negative = b.negative && !res.IsZero();
	res.exp      = -n;

	ibNumber out; out.StoreBig(res);
	return out;
}

ibNumber& ibNumber::operator++()
{
	*this += ibNumber(1);
	return *this;
}

ibNumber ibNumber::operator++(int)
{
	ibNumber prev(*this);
	*this += ibNumber(1);
	return prev;
}

bool ibNumber::IsSign() const noexcept
{
	if (IsImmediate()) return ImmMantissa() < 0;
	return Shared()->m_negative;
}

void ibNumber::ChangeSign()
{
	BigImpl b;
	LoadBig(b);
	b.ChangeSign();
	StoreBig(b);
}

ibNumber ibNumber::Abs() const
{
	BigImpl b;
	LoadBig(b);
	b.negative = false;
	ibNumber r;
	r.StoreBig(b);
	return r;
}

void ibNumber::FromInt(int v) noexcept
{
	*this = ibNumber(v);
}

int ibNumber::ToUnsigned64(uint64_t& out) const
{
	if (IsImmediateInteger()) {   // ToInt (fnumber.h) says why it is asked first
		const int64_t v = ImmMantissa();
		if (v < 0) return 1;   // negative — overflow for unsigned, as below
		out = static_cast<uint64_t>(v);
		return 0;
	}

	// An integer too wide for the immediate tier is read where it lies: a class id in a bytecode's const pool is one
	// (procUnit.cpp, ClassIdOf), read on every `New` and every typed assignment — the copy below is an allocation.
	if (const SharedBig* held = IsImmediate() ? nullptr : Shared(); held != nullptr && held->m_exp == 0) {
		if (held->m_negative || held->m_size > 2) return 1;
		out = held->m_size == 0 ? 0 : held->Limbs()[0];
		if (held->m_size == 2) out |= static_cast<uint64_t>(held->Limbs()[1]) << 32;
		return 0;
	}

	BigImpl b;
	LoadBig(b);
	if (b.negative) return 1; // negative — overflow for unsigned
	if (b.exp < 0) {
		BigImpl divisor; divisor.limbs.push_back(1u);
		divisor.MulMagPow10(-b.exp);
		BigImpl::Limbs q, r;
		BigImpl::DivModMag(b.limbs, divisor.limbs, q, r);
		b.limbs = std::move(q);
		b.exp = 0;
	} else if (b.exp > 0) {
		b.MulMagPow10(b.exp);
		b.exp = 0;
	}
	if (b.limbs.size() > 2) return 1;
	uint64_t v = 0;
	if (b.limbs.size() >= 1) v  = b.limbs[0];
	if (b.limbs.size() >= 2) v |= static_cast<uint64_t>(b.limbs[1]) << 32;
	out = v;
	return 0;
}

// The four public spellings over the two conversions above. `long` and `long long` are
// distinct types even at equal width, so each needs its own overload; where the target is
// narrower than 64 bits (Windows `long`), a value outside its range reports overflow
// instead of truncating. See the note in fnumber.h.
int ibNumber::ToInt(long& out) const
{
	int64_t v = 0;
	const int rc = ToSigned64(v);
	if (rc != 0) return rc;
	if (v < static_cast<int64_t>(std::numeric_limits<long>::min()) ||
	    v > static_cast<int64_t>(std::numeric_limits<long>::max()))
		return 1;
	out = static_cast<long>(v);
	return 0;
}

int ibNumber::ToInt(long long& out) const
{
	int64_t v = 0;
	const int rc = ToSigned64(v);
	if (rc == 0) out = static_cast<long long>(v);
	return rc;
}

int ibNumber::ToInt(unsigned long& out) const
{
	uint64_t v = 0;
	const int rc = ToUnsigned64(v);
	if (rc != 0) return rc;
	if (v > static_cast<uint64_t>(std::numeric_limits<unsigned long>::max()))
		return 1;
	out = static_cast<unsigned long>(v);
	return 0;
}

int ibNumber::ToInt(unsigned long long& out) const
{
	uint64_t v = 0;
	const int rc = ToUnsigned64(v);
	if (rc == 0) out = static_cast<unsigned long long>(v);
	return rc;
}

ibNumber ibNumber::Pow(int n) const
{
	if (n == 0) return ibNumber(1);
	if (n < 0)  return ibNumber(1) / Pow(-n);
	ibNumber base(*this), result(1);
	while (n > 0) {
		if (n & 1) result *= base;
		n >>= 1;
		if (n > 0) base *= base;
	}
	return result;
}

// Working fractional precision carried through the transcendental series /
// Newton iterations below. A margin over the division step the intermediate
// values climb to (kDivStepDigits), so intermediate rounding doesn't eat the
// reported tail.
// These functions restore the high-precision Sqrt/Ln/Exp/Log/Pow that ttmath
// used to provide and that the ttmath removal had shortcut to plain double.
static constexpr int kTransWorkScale = 34;

ibNumber ibNumber::Pow(const ibNumber& n) const
{
	int64_t k = 0;
	// ToInt() TRUNCATES and returns 0 (== success) for any in-range value, so
	// "conversion succeeded" is NOT "n is an integer" — e.g. 0.5 -> k=0, success.
	// Without the equality guard, a fractional exponent fell into the integer
	// path and 2^0.5 computed as 2^0 == 1. Require n to equal its truncation.
	if (n.ToInt(k) == 0 && k >= INT_MIN && k <= INT_MAX && n == ibNumber(k)) {
		return Pow(static_cast<int>(k));   // exact: repeated multiplication
	}
	// Non-integer exponent: x^n = exp(n * ln x), defined for x > 0. For the
	// domain edges (x <= 0 with a fractional power — complex / undefined) keep
	// the old double result rather than throw.
	if (IsSign() || IsZero())
		return ibNumber(std::pow(ToDouble(), n.ToDouble()));
	return (n * Ln()).Exp();
}

ibNumber ibNumber::Sqrt() const
{
	// Negative has no real square root; the runtime wrapper
	// (ibValueSystemFunction::Sqrt) rejects it before we get here.
	// Defensive: 0 for negative / zero input.
	if (IsSign() || IsZero())
		return ibNumber();

	// High-precision square root via the DIVISION-FREE Newton iteration for
	// the reciprocal root:
	//
	//     y_{n+1} = y_n * (3 - N*y_n^2) / 2     ->  y -> 1/sqrt(N)
	//     sqrt(N) = N * y
	//
	// Why not the plain Heron x<-(x+N/x)/2: that divides the SMALL dividend N
	// (e.g. 25.5, a 2-3 digit mantissa) by the HIGH-PRECISION iterate x.
	// operator/ inflates the dividend by a fixed kExtra(=30) digits, so once
	// x carries more than ~30 significant digits the integer divmod collapses
	// the quotient (eventually to 0), and Newton degenerates into halving x
	// every step -> result = seed * 2^-iters (the sqrt(25.5) -> 5.4e-19 bug).
	//
	// This form only ever multiplies (exact, precision bounded by Round) and
	// divides by the literal 2 (a 1-limb divisor — never the small/big-divisor
	// trap). double seeds 1/sqrt(N) to ~15 digits; quadratic convergence then
	// reaches the working scale in 1-3 steps.
	double sd = std::sqrt(ToDouble());
	if (!std::isfinite(sd) || sd <= 0.0)
		sd = 1.0;   // input outside double's range — any positive seed converges
	ibNumber y(1.0 / sd);

	const ibNumber three(3), two(2);
	ibNumber prev;
	for (int i = 0; i < 64; ++i) {            // cap is a backstop; common case breaks in 1-3
		ibNumber y2   = (y * y).Round(kTransWorkScale);            // y^2
		ibNumber corr = (three - (*this) * y2).Round(kTransWorkScale); // 3 - N*y^2
		ibNumber next = (y * corr / two).Round(kTransWorkScale);   // y*(3 - N*y^2)/2
		if (next == y)            break;      // fixed point
		if (next == prev) { y = next; break; }// precision-floor wobble — settle
		prev = y;
		y = next;
	}
	ibNumber result = ((*this) * y).Round(kTransWorkScale);   // sqrt(N) = N * (1/sqrt(N))

	// Snap exact perfect squares. N*(1/sqrt(N)) lands a hair off the integer
	// for a perfect square (1/sqrt(N) has no terminating decimal), e.g.
	// sqrt(144) -> 11.9999...808. Round-and-verify via EXACT integer multiply
	// makes it 12; a non-perfect square never passes (its root is irrational),
	// so this never corrupts a genuine result.
	ibNumber ri = result.Round(0);
	if (ri * ri == *this)
		return ri;
	return result;
}

ibNumber ibNumber::Log(const ibNumber& base) const
{
	// log_base(x) = ln(x) / ln(base). Domain: x > 0, base > 0 and != 1.
	if (IsSign() || IsZero()) return ibNumber();
	if (base.IsSign() || base.IsZero() || base == ibNumber(1)) return ibNumber();
	ibNumber r = (Ln() / base.Ln()).Round(kTransWorkScale);

	// Snap exact integer powers: the irrational ln-ratio otherwise lands a hair
	// off (Log10(100) -> 1.9999...). Verify via EXACT integer Pow — only a true
	// base^k == x passes, so a non-power result is left untouched.
	int64_t k = 0;
	ibNumber rk = r.Round(0);
	if (rk.ToInt(k) == 0 && k >= INT_MIN && k <= INT_MAX && base.Pow(static_cast<int>(k)) == *this)
		return rk;
	return r;
}

ibNumber ibNumber::Ln() const
{
	// Domain x > 0; non-positive → 0 (runtime wrappers guard / report).
	if (IsSign() || IsZero()) return ibNumber();
	if (*this == ibNumber(1)) return ibNumber();   // ln(1) = 0 exact

	// Newton-Raphson for f(y) = exp(y) - x:  y <- y - 1 + x*exp(-y).
	// Quadratic convergence near the root; reuses the high-precision Exp
	// below as its primitive (no separate Taylor-for-ln machinery).
	//
	// Seed with the double logarithm (~15 correct digits → 1-2 steps to the
	// working precision). For x outside double's range, seed from the decimal
	// magnitude ≈ (intDigits - 1) * ln 10 so Newton still starts near the root.
	double seed = std::log(ToDouble());
	if (!std::isfinite(seed)) {
		const ibString s = Abs().ToString();
		const int dot = s.Find(ibT('.'));
		const int intDigits = (dot == ibNOT_FOUND) ? static_cast<int>(s.length()) : dot;
		seed = (intDigits - 1) * 2.302585092994046;   // (digits - 1) * ln(10)
	}
	ibNumber y(seed);

	const ibNumber one(1);
	ibNumber prev;
	for (int i = 0; i < 64; ++i) {           // cap is a backstop; common case breaks in 1-2
		ibNumber negY(y); negY.ChangeSign();
		ibNumber next = (y + (*this) * negY.Exp() - one).Round(kTransWorkScale);
		if (next == y) break;                // converged
		if (next == prev) { y = next; break; }   // precision-floor wobble — settle
		prev = y;
		y = next;
	}
	return y.Round(kTransWorkScale);
}

ibNumber ibNumber::Exp() const
{
	if (IsZero()) return ibNumber(1);

	// Out of the exact tier's representable range (|x| huge): exp would over/
	// underflow ibNumber's ±32767 decimal exponent anyway — let double give
	// the limiting value (inf → huge, -inf → 0).
	const double mag = std::fabs(ToDouble());
	if (!std::isfinite(mag) || mag > 75000.0)
		return ibNumber(std::exp(ToDouble()));

	// Argument reduction: exp(x) = exp(x / 2^n) ^ (2^n). Halve until the
	// reduced argument's magnitude is < ~0.5 so the Taylor series converges
	// in ~30 terms; square the partial result back n times afterwards.
	int n = 0;
	for (double m = mag; m > 0.5 && n < 4096; m *= 0.5) ++n;

	const ibNumber two(2);
	ibNumber r(*this);
	for (int i = 0; i < n; ++i) r /= two;
	r = r.Round(kTransWorkScale);

	// Taylor: exp(r) = Σ r^k / k!  with term_k = term_{k-1} * r / k. Rounding
	// each term to the working scale both bounds digit growth and provides the
	// convergence test (term rounds to zero once below the working precision).
	ibNumber sum(1), term(1);
	for (int k = 1; k < 4096; ++k) {
		term *= r;
		term /= ibNumber(k);
		term = term.Round(kTransWorkScale);
		if (term.IsZero()) break;
		sum += term;
		sum = sum.Round(kTransWorkScale);
	}

	for (int i = 0; i < n; ++i) {            // undo the halving: square n times
		sum *= sum;
		sum = sum.Round(kTransWorkScale);
	}
	return sum.Round(kTransWorkScale);
}

ibNumber& ibNumber::operator%=(const ibNumber& rhs)
{
	// Two immediate numbers brought to one exponent (integers have one, 0): one int64 remainder, the dividend's sign —
	// what the long division below leaves. A zero divisor goes below, as before.
	int64_t am, bm;
	int32_t e;
	if (TryImmAligned(rhs, am, bm, e) && bm != 0) {
		const int64_t r = am % bm;
		if (r == 0 || CanBeImmediate(r, e)) {
			StoreImmediate(r, r != 0 ? e : 0);
			return *this;
		}
	}

	BigImpl a, b;
	LoadBig(a);
	rhs.LoadBig(b);
	AlignExp(a, b);

	BigImpl::Limbs q, r;
	BigImpl::DivModMag(a.limbs, b.limbs, q, r);
	a.limbs = std::move(r);
	if (a.IsZero()) a.negative = false;
	StoreBig(a);
	return *this;
}

double ibNumber::ToDouble() const
{
	// Direct mantissa→double, no string round-trip.
	// 1. Shrink magnitude to <= 2 limbs by dividing off 10^9 chunks; bump exp.
	// 2. Convert remaining 64-bit magnitude to double (lossy if > 2^53).
	// 3. Multiply by 10^exp via std::pow (one fp multiply, sub-ulp for typical exp).
	//
	// An immediate number takes the same steps on its mantissa — 47 bits, already within two limbs — with no BigImpl
	// and no vector on the way (ToInt, fnumber.h, says why): the magnitude, the power, the sign, as below.
	if (IsImmediate()) {
		const int64_t m = ImmMantissa();
		double d = static_cast<double>(m < 0 ? -m : m);
		const int e = ImmExp();
		if (e != 0) d *= std::pow(10.0, e);
		return m < 0 ? -d : d;
	}

	BigImpl b;
	LoadBig(b);

	BigImpl::Limbs mag = b.limbs;
	int32_t expAdj = b.exp;
	while (mag.size() > 2) {
		BigImpl::DivMagSmall(mag, 1000000000u);
		expAdj += 9;
	}

	uint64_t lo = 0;
	if (mag.size() >= 1) lo  = mag[0];
	if (mag.size() >= 2) lo |= static_cast<uint64_t>(mag[1]) << 32;

	double d = static_cast<double>(lo);
	if (expAdj != 0) d *= std::pow(10.0, expAdj);
	return b.negative ? -d : d;
}

// ⭐ A NUMBER ALWAYS HAS A TEXT — even one nobody would want to read.
//
// The plain decimal expansion of a value with a large exponent is a string of that many characters,
// and it is built by RESERVING it first, so past a point the request is not slow, it THROWS:
// std::length_error, message "string too long", raised inside whoever asked for the number's text.
// That is frequently the code composing an error message ABOUT this number — a driver reporting a
// value that does not fit its column — so the number killed the sentence that was going to name it,
// and what came out was three words about a string. (See kMaxDecodedExp10.)
//
// Scientific notation is the same value in a form whose length is bounded by the DIGITS, never by the
// exponent, and FromString reads it back.

template<class Text>
static void ScientificText(Text& out, const ibChar* digits, size_t magLen, bool negative, int32_t exp)
{
	if (negative) out += '-';
	out.append(digits, 1);
	if (magLen > 1) {
		out += '.';
		out.append(digits + 1, magLen - 1);
	}
	char power[16];
	const int n = std::snprintf(power, sizeof(power), "E%+d", static_cast<int>(exp) + static_cast<int>(magLen) - 1);
	for (int i = 0; i < n; ++i)
		out += power[i];
}

// Zeros — a whole number's shifted exponent, a fraction's leading ones.
template<class Text>
static void AppendZeros(Text& out, size_t count)
{
	if (count != 0)
		out.Append('0', count);
}

// The text of digits × 10^exp: the sign, the digits with the point where the exponent puts it — zeros before them
// when the fraction is the longer — and past the ceiling the scientific form (ScientificText above).
template<class Text>
static void AppendDecimal(Text& out, const ibChar* p, size_t magLen, bool negative, int32_t exp)
{
	if (exp > ibNumber::kMaxDecodedExp10 || exp < -ibNumber::kMaxDecodedExp10) {
		ScientificText(out, p, magLen, negative, exp);
		return;
	}
	// Zeros after the point say nothing (5.00 == 5; 0.50 == 0.5), and a division leaves thirty of them even on an
	// integer-valued quotient — without the trim Message(15/5) prints 30 zeros. Only the fraction's: a whole number
	// with a shifted exponent (1000000 = mantissa 1, exp +6) keeps its zeros, they are significant.
	while (exp < 0 && magLen > 1 && p[magLen - 1] == '0') {
		--magLen;
		++exp;
	}
	if (negative) out += '-';
	if (exp >= 0) {
		out.append(p, magLen);
		AppendZeros(out, static_cast<size_t>(exp));
		return;
	}
	const size_t fracLen = static_cast<size_t>(-exp);
	if (magLen > fracLen) {
		out.append(p, magLen - fracLen);
		out += '.';
		out.append(p + magLen - fracLen, fracLen);
	}
	else {
		out += '0';
		out += '.';
		AppendZeros(out, fracLen - magLen);
		out.append(p, magLen);
	}
}

template<class Text>
void ibNumber::AppendText(Text& out) const
{
	// ⭐ THE IMMEDIATE TIER FROM THE STACK — every ordinary amount and every id, whatever its exponent: |mantissa| <
	// 2^46 fits 24 digits, and the exponent never reaches the ceiling. No BigImpl, no vector.
	if (IsImmediate()) {
		const int64_t mantissa = ImmMantissa();
		if (mantissa == 0) {
			out += '0';
			return;
		}
		const bool negative = mantissa < 0;
		uint64_t magnitude = negative ? static_cast<uint64_t>(-mantissa) : static_cast<uint64_t>(mantissa);
		ibChar digits[24];
		ibChar* const end = digits + 24;
		ibChar* p = end;
		do { *--p = static_cast<ibChar>('0' + magnitude % 10); magnitude /= 10; } while (magnitude != 0);
		AppendDecimal(out, p, static_cast<size_t>(end - p), negative, ImmExp());
		return;
	}

	BigImpl b;
	LoadBig(b);
	if (b.IsZero()) {
		out += '0';
		return;
	}

	// Build digit string directly into a back-filled buffer of the text's characters.
	// No prepend, no per-char Append, no string-conversion.
	const size_t cap = b.limbs.size() * 10 + 32;
	std::vector<ibChar> buf(cap);
	ibChar* end = buf.data() + cap;
	ibChar* p   = end;

	BigImpl::Limbs tmp = b.limbs;
	while (!BigImpl::IsZeroMag(tmp)) {
		uint32_t rem = BigImpl::DivMagSmall(tmp, 1000000000u);
		// 9 digits LSB-first, walking backwards.
		for (int i = 0; i < 9; ++i) {
			*--p = static_cast<ibChar>('0' + (rem % 10));
			rem /= 10;
		}
	}
	// Trim leading zeros from the top 9-digit chunk.
	while (p < end - 1 && *p == '0') ++p;

	AppendDecimal(out, p, static_cast<size_t>(end - p), b.negative, b.exp);
}

ibString ibNumber::ToString() const
{
	ibString out;
	AppendText(out);
	return out;
}

void ibNumber::ToString(ibString& out) const
{
	out.clear();
	AppendText(out);
}

ibString ibNumber::ToString(const Format& fmt) const
{
	ibString out;
	ToString(fmt, out);
	return out;
}

void ibNumber::ToString(const Format& fmt, ibString& out) const
{
	// ⭐ THE IMMEDIATE TIER WITHOUT THE HEAP. An ordinary amount is a 47-bit mantissa and a small exponent,
	// so its digits fit a stack buffer and its rounding fits an int64: the text is laid out straight into
	// `out`, the same text the general branch below gives — the same half-away rounding as Round(n), the
	// same fixed count of fraction digits, the same groups, no sign on a figure that rounded to zero.
	// What this does not cover — significant-digit capping, integer padding, an exponent past 18 — goes on
	// to the general branch.
	if (IsImmediate() && fmt.precision < 0 && fmt.minIntDigits <= 0 && ImmExp() >= -18 && ImmExp() <= 18) {
		static const uint64_t s_pow10[19] = {
			1ULL, 10ULL, 100ULL, 1000ULL, 10000ULL, 100000ULL, 1000000ULL, 10000000ULL, 100000000ULL,
			1000000000ULL, 10000000000ULL, 100000000000ULL, 1000000000000ULL, 10000000000000ULL,
			100000000000000ULL, 1000000000000000ULL, 10000000000000000ULL, 100000000000000000ULL,
			1000000000000000000ULL };

		const int64_t mantissa = ImmMantissa();
		const bool negative = mantissa < 0;
		uint64_t magnitude = negative ? static_cast<uint64_t>(-mantissa) : static_cast<uint64_t>(mantissa);   // |m| < 2^46
		const int exp = ImmExp();
		const size_t intTrailingZeros = exp > 0 ? static_cast<size_t>(exp) : 0u;
		size_t fracCount = exp < 0 ? static_cast<size_t>(-exp) : 0u;

		if (fmt.fracDigits >= 0 && fracCount > static_cast<size_t>(fmt.fracDigits)) {
			const uint64_t divisor = s_pow10[fracCount - static_cast<size_t>(fmt.fracDigits)];
			const uint64_t rest = magnitude % divisor;
			magnitude /= divisor;
			if (rest * 2 >= divisor) ++magnitude;   // half away from zero, on the magnitude
			fracCount = static_cast<size_t>(fmt.fracDigits);
		}
		// …and with no count asked for, zeros after the point say nothing, as in the plain text (AppendDecimal): 1.5 * 2 is 3.
		if (fmt.fracDigits < 0)
			for (; fracCount > 0 && magnitude % 10 == 0; --fracCount)
				magnitude /= 10;

		ibChar digits[24];
		ibChar* const end = digits + 24;
		ibChar* p = end;
		uint64_t remaining = magnitude;
		do { *--p = static_cast<ibChar>(ibT('0') + remaining % 10); remaining /= 10; } while (remaining != 0);
		const size_t magLen = static_cast<size_t>(end - p);

		// The general branch's layout: the integer digits, then the fraction — leading zeros where the
		// magnitude is shorter than the fraction, then as many zeros as NFD still asks for.
		size_t intDigitsAtP = magLen, fracLeading = 0, fracDigitsAtP = 0;
		const ibChar* fracStart = p;
		if (fracCount > 0) {
			if (magLen > fracCount) {
				intDigitsAtP  = magLen - fracCount;
				fracDigitsAtP = fracCount;
				fracStart     = p + intDigitsAtP;
			}
			else {
				intDigitsAtP  = 0;
				fracDigitsAtP = magLen;
				fracLeading   = fracCount - magLen;
			}
		}
		const size_t fracPad = fmt.fracDigits >= 0 && static_cast<size_t>(fmt.fracDigits) > fracCount
			? static_cast<size_t>(fmt.fracDigits) - fracCount : 0u;
		const bool hasFraction = fmt.fracDigits >= 0 ? fmt.fracDigits > 0 : fracCount > 0;

		const size_t intLen = intDigitsAtP + intTrailingZeros;
		const size_t emitIntLen = intLen == 0 ? 1u : intLen;
		const bool useGroups = fmt.groupSize > 0 && fmt.groupSep != 0 && emitIntLen > static_cast<size_t>(fmt.groupSize);
		const bool withSign = negative && magnitude != 0;

		out.clear();
		out.reserve((withSign ? 1u : 0u) + emitIntLen + (useGroups ? (emitIntLen - 1) / static_cast<size_t>(fmt.groupSize) : 0u)
			+ (hasFraction ? 1u + fracLeading + fracDigitsAtP + fracPad : 0u));

		if (withSign) out += ibT('-');
		if (useGroups) {
			for (size_t i = 0; i < emitIntLen; ++i) {
				if (i > 0 && (emitIntLen - i) % static_cast<size_t>(fmt.groupSize) == 0)
					out += fmt.groupSep;
				out += intLen == 0 ? ibT('0') : (i < intDigitsAtP ? p[i] : ibT('0'));
			}
		}
		else if (intLen == 0)
			out += ibT('0');
		else {
			out.append(p, intDigitsAtP);
			if (intTrailingZeros > 0) out.append(intTrailingZeros, ibT('0'));
		}
		if (hasFraction) {
			out += fmt.decimalSep;
			if (fracLeading > 0)   out.append(fracLeading, ibT('0'));
			if (fracDigitsAtP > 0) out.append(fracStart, fracDigitsAtP);
			if (fracPad > 0)       out.append(fracPad, ibT('0'));
		}
		return;
	}

	// Single-pass formatter: generates the magnitude digits once into a ibChar
	// scratch buffer, then walks it forward emitting sign, int part with group
	// separators, custom decimal separator, fraction part with leading zeros.
	// No std::string, no intermediate wxString splits, no Find/Mid.

	BigImpl b;
	LoadBig(b);

	// Apply rounding on the local BigImpl. We cheat by going through a temporary
	// ibNumber (cheap — Round packs back into immediate when result fits).
	if (fmt.fracDigits >= 0) {
		ibNumber tmp;
		tmp.StoreBig(b);
		tmp = tmp.Round(fmt.fracDigits);
		tmp.LoadBig(b);
	}

	// Materialise magnitude digits LSB-first → walk back-to-front.
	const size_t cap = b.limbs.size() * 10 + 32;
	std::vector<ibChar> buf(cap);
	ibChar* end = buf.data() + cap;
	ibChar* p   = end;

	if (b.IsZero()) {
		*--p = ibT('0');
	} else {
		BigImpl::Limbs tmp = b.limbs;
		while (!BigImpl::IsZeroMag(tmp)) {
			uint32_t rem = BigImpl::DivMagSmall(tmp, 1000000000u);
			for (int i = 0; i < 9; ++i) {
				*--p = static_cast<ibChar>(ibT('0') + (rem % 10));
				rem /= 10;
			}
		}
		while (p < end - 1 && *p == ibT('0')) ++p;
	}
	const size_t magLen = static_cast<size_t>(end - p);

	// Past the ceiling the plain form cannot be built at all — see ScientificText above.
	if (b.exp > kMaxDecodedExp10 || b.exp < -kMaxDecodedExp10) {
		out.clear();
		ScientificText(out, p, magLen, b.negative, b.exp);
		return;
	}

	// Layout:
	//   exp >= 0: int = magLen digits at p, plus `exp` trailing zeros; no fraction.
	//   exp <  0: e = -exp.
	//             if magLen > e: int = first (magLen - e) digits, frac = last e.
	//             else:           int = 0 (write "0" placeholder), frac has
	//                             (e - magLen) leading zeros, then magLen digits.
	size_t intDigitsAtP = 0;     // how many digits at p belong to integer part
	size_t intTrailingZeros = 0; // for exp > 0
	size_t fracLeadingZeros = 0;
	size_t fracDigitsAtP    = 0;
	const ibChar* fracStart = p;

	bool hasFraction = false;
	if (b.exp >= 0) {
		intDigitsAtP     = magLen;
		intTrailingZeros = static_cast<size_t>(b.exp);
	} else {
		const size_t e = static_cast<size_t>(-b.exp);
		hasFraction = true;
		if (magLen > e) {
			intDigitsAtP    = magLen - e;
			fracDigitsAtP   = e;
			fracStart       = p + intDigitsAtP;
		} else {
			intDigitsAtP     = 0;
			fracDigitsAtP    = magLen;
			fracLeadingZeros = e - magLen;
			fracStart        = p;
		}
	}
	const size_t intLen = intDigitsAtP + intTrailingZeros;

	// `precision` (cap total significant digits, trim trailing fraction zeros)
	// is folded in *after* the layout — operates on what we'd emit.
	size_t fracLeadingEmit = fracLeadingZeros;
	size_t fracDigitsEmit  = fracDigitsAtP;
	if (fmt.precision >= 0 && hasFraction) {
		const int allowed = fmt.precision - static_cast<int>(intLen);
		if (allowed < 0) {
			fracLeadingEmit = 0;
			fracDigitsEmit  = 0;
			hasFraction     = false;
		} else if (static_cast<size_t>(allowed) < fracLeadingEmit + fracDigitsEmit) {
			if (static_cast<size_t>(allowed) <= fracLeadingEmit) {
				fracLeadingEmit = static_cast<size_t>(allowed);
				fracDigitsEmit  = 0;
			} else {
				fracDigitsEmit = static_cast<size_t>(allowed) - fracLeadingEmit;
			}
		}
	}
	// Trim trailing zeros from fraction, where no count of them is asked for or the digits are capped.
	if (hasFraction && (fmt.precision >= 0 || fmt.fracDigits < 0)) {
		while (fracDigitsEmit > 0 && fracStart[fracDigitsEmit - 1] == ibT('0')) --fracDigitsEmit;
		if (fracDigitsEmit == 0 && fracLeadingEmit == 0) hasFraction = false;
	}

	// ⭐ `fracDigits` IS A FIXED NUMBER OF DIGITS AFTER THE POINT, not only a rounding: 1250.5 at two
	// prints 1250.50 and 5 prints 5.00. That is what a script's `Format(x, "NFD=2")` promises in the help
	// (its own example is 1250.5), and what a money column needs to line up; it used to round and stop,
	// so the example printed 1250.5. Past the rounding above there is nothing but zeros to add or drop.
	size_t fracTrailingPad = 0;
	if (fmt.fracDigits >= 0) {
		const size_t want = static_cast<size_t>(fmt.fracDigits);
		if (!hasFraction) { fracLeadingEmit = 0; fracDigitsEmit = 0; }
		const size_t have = fracLeadingEmit + fracDigitsEmit;
		if (have > want)
			fracDigitsEmit -= std::min(fracDigitsEmit, have - want);   // zeros the rounding left behind
		else
			fracTrailingPad = want - have;
		hasFraction = want > 0;
	}

	// minIntDigits: pad integer part with leading '0' to this width.
	// "0" placeholder for an empty int part counts as one digit.
	const size_t baseIntEmit = (intLen == 0) ? 1u : intLen;
	const size_t padCount = (fmt.minIntDigits > 0
	                         && static_cast<size_t>(fmt.minIntDigits) > baseIntEmit)
	    ? static_cast<size_t>(fmt.minIntDigits) - baseIntEmit
	    : 0;
	const size_t emitIntLen = baseIntEmit + padCount;

	// Pre-size output.
	const bool useGroups = (fmt.groupSize > 0 && fmt.groupSep != 0
	                        && emitIntLen > static_cast<size_t>(fmt.groupSize));
	const size_t groupSepCount = useGroups
	    ? (emitIntLen - 1) / static_cast<size_t>(fmt.groupSize)
	    : 0;
	const size_t totalSize  = (b.negative && !b.IsZero() ? 1u : 0u)
	                        + emitIntLen + groupSepCount
	                        + (hasFraction ? 1u : 0u)
	                        + fracLeadingEmit + fracDigitsEmit + fracTrailingPad;

	out.clear();
	out.reserve(totalSize);

	if (b.negative && !b.IsZero()) out += ibT('-');

	// Integer part — leading-zero pad, then digits, with optional group separator.
	if (useGroups) {
		for (size_t i = 0; i < emitIntLen; ++i) {
			if (i > 0 && (emitIntLen - i) % static_cast<size_t>(fmt.groupSize) == 0)
				out += fmt.groupSep;
			if (i < padCount)                       out += ibT('0');
			else if (intLen == 0)                   out += ibT('0');     // base placeholder
			else {
				const size_t j = i - padCount;
				out += (j < intDigitsAtP) ? p[j] : ibT('0');             // trailing zeros for exp>0
			}
		}
	} else {
		// Fast path — append leading pad, slice, trailing zeros without per-char condition.
		// append(ptr, n) writes straight into reserved storage; wxString(ptr, n)
		// would allocate a temporary first.
		if (padCount > 0)         out.append(padCount, ibT('0'));
		if (intLen == 0)          out += ibT('0');
		else {
			if (intDigitsAtP > 0)     out.append(p, intDigitsAtP);
			if (intTrailingZeros > 0) out.append(intTrailingZeros, ibT('0'));
		}
	}

	if (hasFraction) {
		out += fmt.decimalSep;
		if (fracLeadingEmit > 0) out.append(fracLeadingEmit, ibT('0'));
		if (fracDigitsEmit > 0)  out.append(fracStart, fracDigitsEmit);
		if (fracTrailingPad > 0) out.append(fracTrailingPad, ibT('0'));
	}
}

bool ibNumber::FromString(const ibString& s)
{
	size_t length = 0;
	return FromString(s, length);
}

bool ibNumber::FromString(const ibString& s, size_t& length)
{
	BigImpl big;
	const ibChar* const begin = s.c_str();
	const ibChar* end = begin;
	if (!TryParseString(begin, big, &end)) {
		Clear();
		length = 0;
		return false;
	}
	length = static_cast<size_t>(end - begin);
	StoreBig(big);
	return true;
}

// ---- BLOB serialisation --------------------------------------------------------------
//
// Layout (little-endian, fixed):
//   [1 byte]    sign (0 = positive/zero, 1 = negative)
//   [4 bytes]   exp10 (int32_t)
//   [4 bytes]   limb_count (uint32_t)
//   [4*N bytes] limbs uint32_t LE, LSB first
// Min size = 9 bytes (zero — limb_count == 0). Round-trip exact.

void ibNumber::GetBuffer(ibMemoryBuffer& out) const
{
	// Zero is the most common runtime value (cleared records, default-init
	// fields). Encode it as an empty buffer — no header bytes, no allocation,
	// no I/O on chunked writes. SetBuffer recovers zero from len == 0.
	out.SetDataLen(0);
	if (IsZero()) return;

	BigImpl b;
	LoadBig(b);
	BigImpl::TrimMag(b.limbs);

	const uint32_t cnt   = static_cast<uint32_t>(b.limbs.size());
	const size_t   bytes = static_cast<size_t>(9) + static_cast<size_t>(cnt) * 4;

	uint8_t* dst = static_cast<uint8_t*>(out.GetWriteBuf(bytes));

	*dst++ = b.negative ? 1u : 0u;

	const uint32_t expU = static_cast<uint32_t>(b.exp);
	*dst++ = static_cast<uint8_t>( expU        & 0xFF);
	*dst++ = static_cast<uint8_t>((expU >>  8) & 0xFF);
	*dst++ = static_cast<uint8_t>((expU >> 16) & 0xFF);
	*dst++ = static_cast<uint8_t>((expU >> 24) & 0xFF);

	*dst++ = static_cast<uint8_t>( cnt        & 0xFF);
	*dst++ = static_cast<uint8_t>((cnt >>  8) & 0xFF);
	*dst++ = static_cast<uint8_t>((cnt >> 16) & 0xFF);
	*dst++ = static_cast<uint8_t>((cnt >> 24) & 0xFF);

	for (uint32_t l : b.limbs) {
		*dst++ = static_cast<uint8_t>( l        & 0xFF);
		*dst++ = static_cast<uint8_t>((l >>  8) & 0xFF);
		*dst++ = static_cast<uint8_t>((l >> 16) & 0xFF);
		*dst++ = static_cast<uint8_t>((l >> 24) & 0xFF);
	}
	out.UngetWriteBuf(bytes);
}

ibMemoryBuffer ibNumber::GetBuffer() const
{
	ibMemoryBuffer out;
	GetBuffer(out);
	return out;
}

bool ibNumber::SetBuffer(const void* data, size_t len)
{
	// Empty buffer → zero, mirroring GetBuffer's compact encoding.
	if (len == 0) { SetZero(); return true; }
	if (data == nullptr || len < 9) return false;
	const uint8_t* p = static_cast<const uint8_t*>(data);

	BigImpl b;
	b.negative = (p[0] != 0);

	const uint32_t expU = static_cast<uint32_t>(p[1])
	                   | (static_cast<uint32_t>(p[2]) <<  8)
	                   | (static_cast<uint32_t>(p[3]) << 16)
	                   | (static_cast<uint32_t>(p[4]) << 24);
	b.exp = static_cast<int32_t>(expU);

	// The blob's exponent is four bytes of somebody else's memory until it is checked — see
	// kMaxDecodedExp10. Out of range, this is not a number and never was; saying so HERE keeps the
	// fault at the cell that produced it instead of at whoever later asks for its text.
	if (b.exp > kMaxDecodedExp10 || b.exp < -kMaxDecodedExp10) {
		ibASSERT_MSG(false, ibT("ibNumber::SetBuffer - exponent out of range (corrupt blob)"));
		return false;
	}

	const uint32_t cnt = static_cast<uint32_t>(p[5])
	                   | (static_cast<uint32_t>(p[6]) <<  8)
	                   | (static_cast<uint32_t>(p[7]) << 16)
	                   | (static_cast<uint32_t>(p[8]) << 24);

	if (len < static_cast<size_t>(9) + static_cast<size_t>(cnt) * 4) return false;

	b.limbs.reserve(cnt);
	const uint8_t* lp = p + 9;
	for (uint32_t i = 0; i < cnt; ++i) {
		const uint32_t l = static_cast<uint32_t>(lp[0])
		                | (static_cast<uint32_t>(lp[1]) <<  8)
		                | (static_cast<uint32_t>(lp[2]) << 16)
		                | (static_cast<uint32_t>(lp[3]) << 24);
		b.limbs.push_back(l);
		lp += 4;
	}
	BigImpl::TrimMag(b.limbs);
	if (b.IsZero()) b.negative = false;

	StoreBig(b);
	return true;
}

bool ibNumber::SetBuffer(const ibMemoryBuffer& in)
{
	return SetBuffer(in.GetData(), in.GetDataLen());
}

// Chunk-ID owned by ibNumber: callers don't pick it. Stream R/W of an
// ibNumber wraps the blob in a w_chunk/r_chunk envelope with this ID, so
// readers find the exact same chunk the writer produced.
namespace { constexpr uint64_t kIbNumberChunk = 0x023456555ULL; }

// ⭐⭐ ZERO WRITES NOTHING, AND READS BACK AS ZERO — which is a fact about the STREAM, not a preference.
//
// GetBuffer(ibMemoryBuffer&) encodes zero as no bytes at all. Writing that as an EMPTY chunk does not
// help a reader: ibReaderMemory::r_chunk answers "not found" for a chunk of size zero, so an empty one
// is indistinguishable from an absent one — it only puts bytes on the wire that nobody will ever read
// back. So zero stays unwritten, and the READER is the half that was wrong: it answered false, which
// the mover reported as "failed to read TYPE_NUMBER from stream", one line per zero cell, about data
// that was perfectly fine.
bool ibNumber::GetBuffer(ibWriterMemory& writer) const
{
	ibMemoryBuffer buf;
	GetBuffer(buf);
	if (buf.GetDataLen() == 0) return false;   // zero — nothing to write, and nothing is what it means
	writer.w_chunk(kIbNumberChunk, buf);
	return true;
}

bool ibNumber::SetBuffer(const ibReaderMemory& reader)
{
	ibMemoryBuffer buf;
	if (!reader.r_chunk(kIbNumberChunk, buf)) {
		SetZero();     // no chunk IS the zero (see GetBuffer above) — an answer, not a failure
		return true;
	}
	return SetBuffer(buf);
}

// ---- 128-bit raw integer ------------------------------------------------------------

void ibNumber::To128Bytes(uint8_t out[16]) const
{
	BigImpl b;
	LoadBig(b);

	// Scale to integer (exp10 == 0). Truncate toward zero, like ToInt64 path.
	if (b.exp > 0) {
		b.MulMagPow10(b.exp);
		b.exp = 0;
	} else if (b.exp < 0) {
		BigImpl divisor; divisor.limbs.push_back(1u);
		divisor.MulMagPow10(-b.exp);
		BigImpl::Limbs q, r;
		BigImpl::DivModMag(b.limbs, divisor.limbs, q, r);
		b.limbs = std::move(q);
		if (b.IsZero()) b.negative = false;
		b.exp = 0;
	}

	// Pad / truncate magnitude to exactly 4 limbs (128 bits).
	uint32_t limbs[4] = { 0, 0, 0, 0 };
	const size_t n = std::min<size_t>(b.limbs.size(), 4);
	for (size_t i = 0; i < n; ++i) limbs[i] = b.limbs[i];

	// Two's-complement encoding for negative values.
	if (b.negative) {
		uint32_t inv[4] = { ~limbs[0], ~limbs[1], ~limbs[2], ~limbs[3] };
		unsigned char carry = 1;
		for (int i = 0; i < 4; ++i) {
			carry = ibAddCarry32(carry, inv[i], 0u, &limbs[i]);
		}
	}

	for (int i = 0; i < 4; ++i) {
		out[i * 4 + 0] = static_cast<uint8_t>( limbs[i]        & 0xFFu);
		out[i * 4 + 1] = static_cast<uint8_t>((limbs[i] >>  8) & 0xFFu);
		out[i * 4 + 2] = static_cast<uint8_t>((limbs[i] >> 16) & 0xFFu);
		out[i * 4 + 3] = static_cast<uint8_t>((limbs[i] >> 24) & 0xFFu);
	}
}

void ibNumber::From128Bytes(const uint8_t bytes[16])
{
	uint32_t limbs[4];
	for (int i = 0; i < 4; ++i) {
		limbs[i] =  static_cast<uint32_t>(bytes[i * 4 + 0])
		         | (static_cast<uint32_t>(bytes[i * 4 + 1]) <<  8)
		         | (static_cast<uint32_t>(bytes[i * 4 + 2]) << 16)
		         | (static_cast<uint32_t>(bytes[i * 4 + 3]) << 24);
	}

	// ⭐ WHAT FITS 64 BITS TAKES THE 64-BIT ROAD (#646): the high half is only the low half's sign spread out. A SUM over a
	// NUMERIC comes back from Firebird as INT128 whatever its size, and decoding each one into limbs made a vector per
	// number - 5% of a report over 100 000 turnovers (2026-11-04, Debug).
	const uint32_t spread = (limbs[1] & 0x80000000u) != 0 ? 0xFFFFFFFFu : 0u;
	if (limbs[2] == spread && limbs[3] == spread) {
		Clear();
		FromSigned64(static_cast<int64_t>((static_cast<uint64_t>(limbs[1]) << 32) | limbs[0]));
		return;
	}

	const bool negative = (limbs[3] & 0x80000000u) != 0;
	if (negative) {
		// Decode two's-complement: magnitude = ~(x - 1).
		unsigned char borrow = 1;
		uint32_t tmp[4];
		for (int i = 0; i < 4; ++i) {
			borrow = ibSubBorrow32(borrow, limbs[i], 0u, &tmp[i]);
			limbs[i] = ~tmp[i];
		}
	}

	BigImpl b;
	b.negative = negative;
	b.exp      = 0;
	b.limbs.assign(limbs, limbs + 4);
	BigImpl::TrimMag(b.limbs);
	if (b.IsZero()) b.negative = false;
	StoreBig(b);
}

void ibNumber::ShiftDecimal(int32_t exp10)
{
	if (exp10 == 0)
		return;
	// The inline form moves its exponent and drops the zeros the fraction does not need, in int64 —
	// a zero is (0, 0), the form every other road stores it in.
	if (IsImmediate()) {
		int64_t m = ImmMantissa();
		if (m == 0) {
			StoreImmediate(0, 0);
			return;
		}
		int32_t e = ImmExp() + exp10;
		while (e < 0 && m % 10 == 0) {
			m /= 10;
			++e;
		}
		if (CanBeImmediate(m, e)) {
			StoreImmediate(m, e);
			return;
		}
	}
	BigImpl b;
	LoadBig(b);
	b.exp += exp10;
	TrimFractionZeros(b);
	StoreBig(b);
}

// ---- stream insertion ----------------------------------------------------------------

std::ostream& operator<<(std::ostream& os, const ibNumber& n)
{
	const ibString s = n.ToString();
	const std::string utf = s.ToUtf8();
	return os << utf.data();
}
