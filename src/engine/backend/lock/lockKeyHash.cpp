#include "backend/lock/lockKeyHash.h"

#include "backend/lock/lockException.h"   // ibBackendLockException — a value a key does not take
#include "core/crypto/sha256.hpp"
#include "core/hash.h"   // FieldsHash — the mixer every value hash folds through
#include "core/stringUtils.h"   // ibCaseFoldLess — the order a key's names stand in

#include <algorithm>
#include <vector>
#include <cstdint>

namespace {

// Type tags for the canonical byte serialization. Stable across
// releases — adding a new type appends a new tag, never reorders.
// (5 was a reference's: a lock key is written by its values' hashes now
// — AppendKeyText — and nothing else hashes a reference here.)
enum class FieldTag : std::uint8_t {
	Null    = 0,
	String  = 1,
	Number  = 2,
	Boolean = 3,
	Date    = 4,
};

// Sorted copy of the keyFields (case-insensitive on name to match the
// existing OES metadata-identifier convention). std::stable_sort so a
// caller that intentionally repeats a name keeps order — though
// duplicate names in keyFields is itself questionable, we don't
// reject it here.
std::vector<std::pair<ibString, ibValue>>
SortByName(const std::vector<std::pair<ibString, ibValue>>& keyFields)
{
	std::vector<std::pair<ibString, ibValue>> sorted = keyFields;
	std::stable_sort(sorted.begin(), sorted.end(),
		[](const auto& a, const auto& b) {
			return a.first.CmpNoCase(b.first) < 0;
		});
	return sorted;
}

// Append little-endian uint32 length prefix + raw UTF-8 bytes of the
// string. Empty strings encode as 4 zero bytes.
void AppendString(std::vector<std::uint8_t>& buf, const ibString& s)
{
	const auto utf8 = s.utf8_str();
	const std::uint32_t len = static_cast<std::uint32_t>(utf8.length());
	for (int i = 0; i < 4; ++i)
		buf.push_back(static_cast<std::uint8_t>((len >> (i * 8)) & 0xFF));
	const std::uint8_t* p = reinterpret_cast<const std::uint8_t*>(utf8.data());
	buf.insert(buf.end(), p, p + len);
}

// Encode a single key field's value into the buffer. Throws on
// unsupported types — extend as new key value types appear.
void EncodeValue(std::vector<std::uint8_t>& buf, const ibValue& v)
{
	const auto t = v.GetType();
	if (v.IsEmpty()) {
		buf.push_back(static_cast<std::uint8_t>(FieldTag::Null));
		return;
	}
	switch (t) {
	case ibValueTypes::TYPE_STRING:
		buf.push_back(static_cast<std::uint8_t>(FieldTag::String));
		AppendString(buf, v.GetString());
		break;
	case ibValueTypes::TYPE_NUMBER:
		// ibNumber::ToString() yields a canonical decimal form
		// (no trailing zero noise) — identical for equal numbers
		// regardless of how they were constructed.
		buf.push_back(static_cast<std::uint8_t>(FieldTag::Number));
		AppendString(buf, v.GetNumber().ToString());
		break;
	case ibValueTypes::TYPE_BOOLEAN:
		buf.push_back(static_cast<std::uint8_t>(FieldTag::Boolean));
		buf.push_back(v.GetBoolean() ? 1 : 0);
		break;
	case ibValueTypes::TYPE_DATE:
		buf.push_back(static_cast<std::uint8_t>(FieldTag::Date));
		// "YYYY-MM-DDTHH:MM:SS" off the date's own parts (fdatetime.h) — locale-independent,
		// sortable, exact, and the same text for the same date on every machine.
		{
			ibDateTimeParts p;
			v.GetDate().ToParts(p);
			AppendString(buf, ibString::Format(ibT("%04d-%02u-%02uT%02u:%02u:%02u"), p.m_year, p.m_month, p.m_day, p.m_hour, p.m_minute, p.m_second));
		}
		break;
	default:
		ibBackendLockException::Throw(ibBackendLockException::Kind::UnsupportedKey,
			_("Lock key contains an unsupported value type"));
	}
}

// Hex-encode the 32-byte SHA-256 digest into 64 lowercase chars.
ibString ToHex(const std::uint8_t digest[ibSHA256::DIGEST_SIZE])
{
	static const char kHex[17] = "0123456789abcdef";
	ibChar text[ibSHA256::DIGEST_SIZE * 2];
	for (size_t i = 0; i < ibSHA256::DIGEST_SIZE; ++i) {
		text[i * 2]     = kHex[(digest[i] >> 4) & 0x0F];
		text[i * 2 + 1] = kHex[ digest[i]       & 0x0F];
	}
	ibString out;
	out.append(text, ibSHA256::DIGEST_SIZE * 2);
	return out;
}

// A number's last `width` digits, the zeros before it written — a key's date and its hashes. Not a format string: a key
// is written for every row a posting holds, and its formats were a tenth of posting 5 000 accruals (sampler, 2026-12-23).
void AppendDigits(ibString& out, std::uint32_t value, std::uint32_t base, size_t width)
{
	static const char kDigits[17] = "0123456789abcdef";
	ibChar text[10];
	for (size_t at = width; at-- > 0; value /= base)
		text[at] = kDigits[value % base];
	out.append(text, width);
}

// ⭐⭐ A FIELD'S VALUE AS THE KEY WRITES IT — conflicts are read from this text (Overlap). A DATE AND A NUMBER AS
// THEMSELVES, so a range is read against them: a date `@YYYY-MM-DDTHH:MM:SS.mmm` off its own parts (fdatetime.h) —
// fixed width, so the text's order is the date's — and a number `#` and its canonical decimal (ibNumber::ToString: 1
// and 1.0 one text, 1.5 and 1.7 two). ANY OTHER VALUE ITS HASH, the value's own (GetValueHash), because the hash is
// what two equal values share: a reference hashes by its guid, a text by its characters. It was GetString(), the
// value as a person reads it: a reference wrote its presentation, which two items may share, and a date the locale's
// format.
//
// Equal values write one text; two values that share a hash meet — a lock wider than asked, never narrower, which is
// the contract GetValueHash is written to ("coarser is safe"). The low 32 bits: the hash is computed in 64 and handed
// back as size_t, so a 32-bit and a 64-bit process on one base agree on these.
void AppendKeyText(ibString& out, const ibValue& v)
{
	switch (v.GetType()) {
	case ibValueTypes::TYPE_DATE: {
		ibDateTimeParts p;
		v.GetDate().ToParts(p);
		out += ibT('@');
		AppendDigits(out, static_cast<std::uint32_t>(p.m_year), 10, 4);
		out += ibT('-');
		AppendDigits(out, p.m_month, 10, 2);
		out += ibT('-');
		AppendDigits(out, p.m_day, 10, 2);
		out += ibT('T');
		AppendDigits(out, p.m_hour, 10, 2);
		out += ibT(':');
		AppendDigits(out, p.m_minute, 10, 2);
		out += ibT(':');
		AppendDigits(out, p.m_second, 10, 2);
		out += ibT('.');
		AppendDigits(out, p.m_millisecond, 10, 3);
		return;
	}
	case ibValueTypes::TYPE_NUMBER:
		out += ibT('#');
		out += v.GetNumber().ToString();
		return;
	default:
		AppendDigits(out, static_cast<std::uint32_t>(v.GetValueHash()), 16, 8);
	}
}

// The fields of a canonical key back, one at a time in the order Canonicalize wrote them — where they lie in the text:
// a write asks this of its every key against every lock another session holds on the table by other fields, and the
// names and the values copied out for it were a third of taking the locks (sampler, 2026-12-23).
struct KeyFields {
	std::u16string_view m_rest;
	std::u16string_view m_name, m_value;

	explicit KeyFields(const ibString& keyData) : m_rest(keyData.c_str(), keyData.length()) {}

	bool Next()
	{
		if (m_rest.empty())
			return false;
		const std::size_t to = m_rest.find(ibT(';'));
		const std::u16string_view part = m_rest.substr(0, to);
		m_rest = to == std::u16string_view::npos ? std::u16string_view() : m_rest.substr(to + 1);
		const std::size_t eq = part.find(ibT('='));
		m_name  = part.substr(0, eq);
		m_value = eq == std::u16string_view::npos ? std::u16string_view() : part.substr(eq + 1);
		return true;
	}
};

// Two names in the order Canonicalize sorts them by (ibCaseFoldLess): before, the same, after.
int CompareNames(std::u16string_view a, std::u16string_view b)
{
	const std::size_t length = a.size() < b.size() ? a.size() : b.size();
	const ibChar* const l = a.data();
	const ibChar* const r = b.data();
	for (std::size_t i = 0; i < length; ++i) {
		if (l[i] == r[i])
			continue;
		const ibChar x = ibToUpper(l[i]), y = ibToUpper(r[i]);
		if (x != y)
			return x < y ? -1 : 1;
	}
	return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

} // namespace

namespace ibLockKey {

ibString Hash(const std::vector<std::pair<ibString, ibValue>>& keyFields)
{
	// Empty key → empty namespace lock — represented as a single
	// well-known sentinel hash so all "whole namespace" acquires
	// collide. SHA-256 of empty input would also work but the
	// constant makes the intent explicit in DB inspection.
	if (keyFields.empty())
		return ibString(ibT("0000000000000000000000000000000000000000000000000000000000000000"));

	const auto sorted = SortByName(keyFields);

	std::vector<std::uint8_t> buf;
	buf.reserve(64 * sorted.size());   // rough — name + value + overhead

	for (const auto& kv : sorted) {
		AppendString(buf, kv.first);
		EncodeValue(buf, kv.second);
	}

	std::uint8_t digest[ibSHA256::DIGEST_SIZE];
	ibSHA256::Hash(buf.data(), buf.size(), digest);
	return ToHex(digest);
}

// The key's hash of its text (ibLockItem::KeyHash): the values' own hashes, the ones the conflict reads.
ibString Hash(const ibString& keyData)
{
	if (keyData.IsEmpty())
		return Hash(std::vector<std::pair<ibString, ibValue>>());   // the whole table — the sentinel
	const auto utf8 = keyData.utf8_str();
	std::uint8_t digest[ibSHA256::DIGEST_SIZE];
	ibSHA256::Hash(reinterpret_cast<const std::uint8_t*>(utf8.data()), utf8.length(), digest);
	return ToHex(digest);
}

ibString Canonicalize(const std::vector<std::pair<ibString, ibValue>>& keyFields,
                      const std::vector<ibLockRange>& keyRanges)
{
	// A bound is written as a value is when the text keeps its order — a date, a number; any other is open.
	const auto bounded = [](const ibValue& v) {
		const auto type = v.GetType();
		return type == ibValueTypes::TYPE_DATE || type == ibValueTypes::TYPE_NUMBER;
	};

	// ⭐ THE NAMES IN THE ORDER OF THEIR FOLDED CHARACTERS (ibCaseFoldLess), as Overlap walks them — not a sort for a
	// reader: asked of the collator (CmpNoCase), a name cost a key more than its value. Nothing is copied to
	// order them, and the text is written once, in place: a key is made for every row a posting holds.
	struct ibPart {
		const ibString*    m_name;
		const ibValue*     m_value;   // null — a range
		const ibLockRange* m_range;
	};
	std::vector<ibPart> parts;
	parts.reserve(keyFields.size() + keyRanges.size());
	for (const auto& [name, value] : keyFields)
		parts.push_back({ &name, &value, nullptr });
	for (const ibLockRange& range : keyRanges)
		if (bounded(range.from) || bounded(range.to))   // open both ways — any value, a field not named
			parts.push_back({ &range.field, nullptr, &range });
	std::stable_sort(parts.begin(), parts.end(),
		[](const ibPart& a, const ibPart& b) { return ibCaseFoldLess()(*a.m_name, *b.m_name); });

	ibString out;
	out.reserve(parts.size() * 32);
	for (const ibPart& part : parts) {
		if (!out.IsEmpty())
			out += ibT(';');
		out += *part.m_name;
		out += ibT('=');
		if (part.m_value != nullptr)
			AppendKeyText(out, *part.m_value);
		else {
			out += ibT('[');
			if (bounded(part.m_range->from))
				AppendKeyText(out, part.m_range->from);
			out += ibT(',');
			if (bounded(part.m_range->to))
				AppendKeyText(out, part.m_range->to);
			out += ibT(']');
		}
	}
	return out;
}

bool Overlap(const ibString& keyData, const ibString& otherKeyData)
{
	// A field's text as the values it holds — a value from itself to itself, a range `[from,to]` its bounds, an open
	// one empty.
	const auto isRange = [](std::u16string_view text) { return !text.empty() && text.front() == ibT('['); };
	const auto bounds = [isRange](std::u16string_view text) -> std::pair<std::u16string_view, std::u16string_view> {
		if (!isRange(text))
			return { text, text };
		const std::size_t comma = text.find(ibT(','));
		return { text.substr(1, comma - 1), text.substr(comma + 1, text.length() - comma - 2) };
	};
	// Whether a bound comes no later than another: a date's text is its order, a number is read back. An open bound,
	// and two of no order between them (a hash, a date against a number), are taken to — what cannot be told apart
	// meets.
	const auto notAfter = [](std::u16string_view a, std::u16string_view b) {
		if (a.empty() || b.empty() || a.front() != b.front())
			return true;
		if (a.front() == ibT('@'))
			return a <= b;   // fixed width, digits and signs: the characters' order is the date's
		const auto number = [](std::u16string_view text) { return ibString(text.data() + 1, text.size() - 1); };
		ibNumber x, y;
		if (a.front() == ibT('#') && x.FromString(number(a)) && y.FromString(number(b)))
			return x.Compare(y) <= 0;
		return true;
	};

	// Both lists are sorted by name as Canonicalize wrote them: walk them together, and compare the fields
	// both name. A field only one of them names is any value to the other.
	KeyFields mine(keyData), theirs(otherKeyData);
	bool more = mine.Next() && theirs.Next();
	while (more) {
		const int byName = CompareNames(mine.m_name, theirs.m_name);
		if (byName < 0)
			more = mine.Next();
		else if (byName > 0)
			more = theirs.Next();
		else {
			const std::u16string_view a = mine.m_value, b = theirs.m_value;
			if (a != b) {
				if (!isRange(a) && !isRange(b))
					return false;   // two values: one text each
				const auto [aFrom, aTo] = bounds(a);
				const auto [bFrom, bTo] = bounds(b);
				if (!notAfter(aFrom, bTo) || !notAfter(bFrom, aTo))
					return false;
			}
			more = mine.Next() && theirs.Next();
		}
	}
	return true;
}

std::uint64_t FieldsHash(const ibString& keyData)
{
	std::uint64_t hash = kIbHashBasis;
	bool inName = true, inRange = false;   // a name runs to its '=', its value to the next ';' — a range's folded too
	for (std::size_t at = 0; at < keyData.length(); ++at) {
		const ibChar c = keyData[at];
		if (c == ibT(';')) {
			hash = ibHashCombine(hash, static_cast<std::uint64_t>(';'));
			inName  = true;
			inRange = false;
		}
		else if (c == ibT('=')) {
			inName  = false;
			inRange = keyData[at + 1] == ibT('[');
		}
		else if (inName)
			hash = ibHashCombine(hash, static_cast<std::uint64_t>(c >= ibT('A') && c <= ibT('Z') ? c - ibT('A') + ibT('a') : c));
		else if (inRange)
			hash = ibHashCombine(hash, static_cast<std::uint64_t>(c));
	}
	return hash != 0 ? hash : 1;
}

} // namespace ibLockKey

//**********************************************************************
//*           ibLockItem — hash / canonical accessors                  *
//**********************************************************************
// Delegates to the free functions above so the byte-layout discipline
// stays in one translation unit; made from keyFields as they are at the
// call, never kept (lockTypes.h says why).

// The key's hash is its TEXT's — the values' own hashes, the same ones the conflict reads — so a key of any value
// hashes, and no table is asked what a reference is. The whole table (no field) is Hash's sentinel.
ibString ibLockItem::KeyHash() const
{
	return ibLockKey::Hash(KeyData());
}

ibString ibLockItem::KeyData() const
{
	return ibLockKey::Canonicalize(keyFields, keyRanges);
}
