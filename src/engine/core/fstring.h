#ifndef __FSTRING_H__
#define __FSTRING_H__

// =============================================================================
// ibString (fstring.h) — the engine's own string, as a FACADE.
//
// Outside, an ibString is ONE POINTER (sizeof(void*)) — the handle the rest of
// the engine passes, returns and keeps in a value's union — on ONE BLOCK: the count
// of the ibStrings holding it, the length, the room, and the char16_t characters
// (UTF-16, on every OS) right after them — ibNumber's scheme for its heap tier
// (fnumber.h). The block's header is visible here, so a string is copied and READ
// inline; it is made, written into and freed in the module (fstring.cpp), from a
// per-thread pool. A copy of a string is one more owner of the text, not a copy of
// the characters; a write goes to a text of its own (copy on write); an empty
// string holds nothing and allocates nothing.
//
// The ONLY thing it does with wxWidgets is convert itself to/from a wxString at
// the boundary (operator wxString / ctor). Every operation is its own — ported
// from the wx sources where relevant — and works directly on the char16_t buffer,
// constructing no wxString.
//
// ⭐ THE BOUNDARY IS TEMPLATES OVER wxString, AND wx IS NOT INCLUDED (Max, 2026-11-13). wxString is only named
// here (declared, below); a template is made where it is called, and only a program that includes wx itself can
// call it — the core, the engine and the server never include wx, and a call there is a compile error (an
// incomplete type), never a link to wx.
//
// operator wxString is IMPLICIT on purpose: ibString is the value-storage type
// and wxString is the boundary, so an ibString flows transparently into the
// wxString-shaped call sites (wx APIs on a client) without
// scattering .ToWxString() everywhere. The reverse (wxString -> ibString) is the
// implicit ctor. All other ops stay native.
//
// ⭐ WHY char16_t: ONE WIDTH ON EVERY OS. wchar_t is two bytes on Windows and four on
// Linux and macOS, so a text's length, an index into it and its bytes on the wire
// (OES-RPC writes UTF-16LE) were one thing on one OS and another on the next. The
// wide text stays the BOUNDARY — a wxT("…") literal, std::wstring, wxString, the C
// library's wide calls: read as it lies where wchar_t is two bytes, converted where
// it is four. The runtime indexes strings by unit, so Mid/Find/StrLen stay O(1)
// (docs/private/value-audit.md); the file is fstring.h because string.h would
// shadow the C <string.h>.
// =============================================================================

#include <atomic>        // the owners' count the facade knows (copy / let go inline)
#include <concepts>      // std::same_as, std::floating_point — how Format tells an argument's kind
#include <cstddef>
#include <cstdint>
#include <cwchar>        // std::swprintf — ibString::Format; WCHAR_MAX — how wide the boundary's character is
#include <cwctype>       // std::iswdigit, std::iswspace — a digit and a space (a letter and its case: below)
#include <functional>    // std::less — an ordered container's key (below)
#include <iosfwd>        // std::ostream — operator<<
#include <string>
#include <string_view>
#include <tuple>         // std::apply — ibString::Format holds its arguments for the call
#include <type_traits>
#include <utility>       // std::declval — what Format holds a text as

#include "core/coreApi.h"   // CORE_API, ibChar, ibT
#include "core/hash.h"      // the mixer — GetHash

// wx's string and what a Format argument of it can be — named, not included: the boundary's templates are made only
// where a program includes wx itself.
class wxString;
class wxCStrData;
class wxUniChar;
class wxUniCharRef;

// --- a character: its class and its case ------------------------------------
// For a character of any width: ours, the boundary's wchar_t, and wx's own (a wxString read by index gives a
// wxUniChar, which converts to every integer type but char16_t alike). The case comes back as the character it was
// given.
//
// ⭐ A LETTER AND ITS CASE ARE UNICODE'S, not the process locale's: ASCII here, inline, and past it the overloads for
// char32_t below - ICU's (core/localization/character.cpp), the same on every system. The C library answered by the
// locale the process was set to: in "C" - a test, a server in a container - it knew no Cyrillic letter and raised
// none, and in a Turkish one `i` rose to `İ`. A digit and a space stay the C library's: a number is read in ASCII.

// The letter and the case of a character past ASCII, as Unicode has them.
CORE_API bool ibIsAlpha(char32_t c);
CORE_API bool ibIsUpper(char32_t c);
CORE_API bool ibIsLower(char32_t c);
CORE_API char32_t ibToLower(char32_t c);
CORE_API char32_t ibToUpper(char32_t c);

template<class C> inline bool ibIsDigit(C c) { return std::iswdigit(static_cast<wint_t>(c)) != 0; }
template<class C> inline bool ibIsSpace(C c) { return std::iswspace(static_cast<wint_t>(c)) != 0; }
template<class C> inline bool ibIsAlpha(C c) {
	const char32_t u = static_cast<wint_t>(c);
	return u < 0x80 ? ((u | 0x20) >= U'a' && (u | 0x20) <= U'z') : ibIsAlpha(u);
}
template<class C> inline bool ibIsAlnum(C c) { return ibIsAlpha(c) || ibIsDigit(c); }
template<class C> inline bool ibIsUpper(C c) {
	const char32_t u = static_cast<wint_t>(c);
	return u < 0x80 ? (u >= U'A' && u <= U'Z') : ibIsUpper(u);
}
template<class C> inline bool ibIsLower(C c) {
	const char32_t u = static_cast<wint_t>(c);
	return u < 0x80 ? (u >= U'a' && u <= U'z') : ibIsLower(u);
}

// …given back through wint_t, as the C library gave it: a wxUniChar is made from that, and from a char32_t ambiguously
template<class C> inline C ibToLower(C c) {
	const char32_t u = static_cast<wint_t>(c);
	return static_cast<C>(static_cast<wint_t>(u < 0x80 ? ((u >= U'A' && u <= U'Z') ? u + 0x20 : u) : ibToLower(u)));
}
template<class C> inline C ibToUpper(C c) {
	const char32_t u = static_cast<wint_t>(c);
	return static_cast<C>(static_cast<wint_t>(u < 0x80 ? ((u >= U'a' && u <= U'z') ? u - 0x20 : u) : ibToUpper(u)));
}

#if WCHAR_MAX > 0xFFFF
// ibString::wc_str()'s text where wchar_t is four bytes: our characters converted, a std::wstring the wide call
// reads as its pointer — held to the end of the expression it is asked in.
struct ibWideBuffer : std::wstring {
	using std::wstring::wstring;
	operator const wchar_t*() const noexcept { return c_str(); }
};
#endif

// --- ibString ---------------------------------------------------------------

// ⭐ EXPORTED MEMBER BY MEMBER, NOT AS A CLASS. A class marked dllimport has its constructor and destructor CALLED
// through the import table by MSVC even where their bodies are here (measured 2026-11-02: `~ibString` was 32 920 such
// calls in a Release backend.dll); a member marked alone leaves the rest of the class to be inlined. What has no body
// here carries CORE_API itself.
class ibString
{
public:
	static constexpr size_t npos = static_cast<size_t>(-1);

	// --- construction / copy / move ---
	// An empty string holds no text at all; anything else makes the text once, and a COPY of an
	// ibString is one more owner of that text — no characters are copied until somebody writes.
	ibString() noexcept = default;
	CORE_API ibString(const ibChar* s);
	CORE_API ibString(const ibChar* s, size_t n);
	CORE_API explicit ibString(ibChar c, size_t count = 1);  // wxString(ch, count), explicit: a character is not a string
	// The wide boundary — a wxT("…") literal, std::wstring: its characters as they are where wchar_t is two
	// bytes, a character past the basic plane made a surrogate pair where it is four.
	CORE_API ibString(const wchar_t* ws);
	CORE_API ibString(const wchar_t* ws, size_t n);
	CORE_API ibString(const std::wstring& ws);
	CORE_API ibString(const char* utf8);

	// Copy, assign and let go INLINE: a copy is one more owner (an atomic step on the count the facade
	// knows), and only the last owner's going reaches into the module (Free).
	ibString(const ibString& o) noexcept : m_impl(o.m_impl) { Hold(m_impl); }
	ibString(ibString&& o) noexcept : m_impl(o.m_impl) { o.m_impl = nullptr; }
	ibString& operator=(const ibString& o) noexcept {
		if (m_impl == o.m_impl) return *this;   // the same text again (a loop writing one value into one slot): no count touched
		Hold(o.m_impl);   // first — `s = s` must not let go of the text it is about to keep
		Release(m_impl);
		m_impl = o.m_impl;
		return *this;
	}
	ibString& operator=(ibString&& o) noexcept {
		if (this != &o) { Release(m_impl); m_impl = o.m_impl; o.m_impl = nullptr; }
		return *this;
	}
	~ibString() { Release(m_impl); }

	// --- the wx boundary (the only place wxString is touched): templates, made where wx is included ---
	// Both directions implicit: ibString IS the value type, wxString the
	// boundary — call sites that expect a wxString get one transparently.
	template <std::same_as<wxString> S>
	ibString(const S& s) : ibString(s.ToStdWstring()) {}
	template <std::same_as<wxString> S = wxString>
	S ToWxString() const {
#if WCHAR_MAX <= 0xFFFF
		return S(wc_str(), Len());
#else
		return S(wc_str());
#endif
	}
	template <std::same_as<wxString> S>
	operator S() const { return ToWxString<S>(); }

	// --- the wide boundary: the OS's wide calls, the C library's, wx's ---
	// Where wchar_t is two bytes (Windows) it is UTF-16 as ours is, and the characters are read where they lie;
	// where it is four they are converted, for the expression that reads them.
#if WCHAR_MAX <= 0xFFFF
	const wchar_t* wc_str() const noexcept { return reinterpret_cast<const wchar_t*>(c_str()); }
#else
	CORE_API ibWideBuffer wc_str() const;
#endif

	// --- other conversions (native) ---
	// READING IS INLINE — the length and the characters are in the block's header (Shared, below), so asking a
	// string for them is no call into the module, as it was not before the text went behind the facade.
	const ibChar* c_str() const noexcept { return m_impl != nullptr ? m_impl->Chars() : ibT(""); }

	// UTF-8 form for DB / serialization / wire — native codec, no wxString.
	CORE_API std::string ToUtf8() const;
	CORE_API void SetUtf8(const char* p, size_t n);

	// --- query / element access / iteration (no conversion) ---
	bool   IsEmpty() const noexcept { return m_impl == nullptr || m_impl->m_len == 0; }
	// True when the string is empty or contains only whitespace. No
	// allocation — scans the buffer directly (cf. IsBlankString).
	CORE_API bool IsBlank() const noexcept;
	size_t Len()     const noexcept { return m_impl != nullptr ? m_impl->m_len : 0; }   // UTF-16 units
	size_t Length()  const noexcept { return Len(); }  // wxString-name alias (migration convenience)
	// A text this string owns alone is emptied where it is, and keeps its capacity for what comes next;
	// a shared one is let go.
	CORE_API void Clear() noexcept;
	ibString& Empty()      { Clear(); return *this; }   // wx's Empty() CLEARS; IsEmpty() asks
	// Read at the terminator too: s[Len()] is '\0'.
	ibChar operator[](size_t i) const { return c_str()[i]; }
	// ⚠ A WRITABLE CHARACTER makes the text this string's own first; the reference is good until the
	// string is next copied or changed — held across a copy, it would write into both.
	CORE_API ibChar& operator[](size_t i);
	ibChar GetChar(size_t i) const { return c_str()[i]; }
	CORE_API void SetChar(size_t i, ibChar c);
	ibChar Last() const { return View().back(); }
	using const_iterator = const ibChar*;
	using iterator       = ibChar*;
	const ibChar* begin() const noexcept { return c_str(); }
	const ibChar* end()   const noexcept { return c_str() + Len(); }
	CORE_API ibChar* begin();   // ⚠ as operator[] above
	CORE_API ibChar* end();

	// --- the std::basic_string spelling: positions, npos = not found ---
	bool   empty()  const noexcept { return IsEmpty(); }
	void   clear()        noexcept { Clear(); }
	size_t length() const noexcept { return Len(); }
	size_t size()   const noexcept { return Len(); }
	size_t find(const ibString& sub, size_t start = 0) const { return View().find(sub.View(), start); }
	size_t find(ibChar c, size_t start = 0) const          { return View().find(c, start); }
	size_t rfind(const ibString& sub, size_t start = npos) const { return View().rfind(sub.View(), start); }
	size_t rfind(ibChar c, size_t start = npos) const         { return View().rfind(c, start); }
	CORE_API size_t find_first_of(const ibString& set, size_t start = 0) const;
	size_t find_first_of(ibChar c, size_t start = 0) const             { return View().find(c, start); }
	CORE_API size_t find_last_of(const ibString& set, size_t start = npos) const;
	CORE_API size_t find_first_not_of(const ibString& set, size_t start = 0) const;
	size_t find_first_not_of(ibChar c, size_t start = 0) const         { return View().find_first_not_of(c, start); }
	size_t find_last_not_of(ibChar c, size_t start = npos) const       { return View().find_last_not_of(c, start); }
	CORE_API ibString substr(size_t pos = 0, size_t count = npos) const;
	CORE_API ibString& erase(size_t pos = 0, size_t count = npos);
	CORE_API ibString& insert(size_t pos, const ibString& s);
	ibString& insert(size_t pos, size_t count, ibChar c) { return insert(pos, ibString(c, count)); }
	ibString& replace(size_t pos, size_t count, const ibString& s) { erase(pos, count); return insert(pos, s); }
	ibString& append(const ibString& s) { return *this += s; }
	CORE_API ibString& append(const ibChar* s, size_t n);
	ibString& append(size_t count, ibChar c) { return Append(c, count); }
	CORE_API void push_back(ibChar c);
	CORE_API void reserve(size_t n);
	CORE_API void resize(size_t n, ibChar c = ibT('\0'));
	void swap(ibString& o) noexcept { Shared* const held = m_impl; m_impl = o.m_impl; o.m_impl = held; }

	// --- slicing / search (unit-indexed — wxString's names and answers) ---
	CORE_API ibString Mid(size_t first, size_t count = npos) const;
	CORE_API ibString Left(size_t count) const;
	CORE_API ibString Right(size_t count) const;
	// Characters from..to INCLUSIVE, as wx has it.
	ibString SubString(size_t from, size_t to) const { return Mid(from, to - from + 1); }
	// wx's Find: an int, ibNOT_FOUND (-1) when absent, and a CHARACTER may be sought from the end.
	// A search from a position is `find` above — std's name for std's meaning.
	int    Find(const ibString& sub) const { return AsFound(View().find(sub.View())); }
	int    Find(ibChar c, bool fromEnd = false) const { return AsFound(fromEnd ? View().rfind(c) : View().find(c)); }
	bool   Contains(const ibString& sub) const { return find(sub) != npos; }
	CORE_API size_t Freq(ibChar c) const;
	CORE_API bool StartsWith(const ibString& p, ibString* rest = nullptr) const;
	CORE_API bool EndsWith(const ibString& s, ibString* rest = nullptr) const;
	// wx's four, with wx's answers when the character is absent: BeforeFirst / AfterLast give the whole
	// string, AfterFirst / BeforeLast give nothing.
	CORE_API ibString BeforeFirst(ibChar c, ibString* rest = nullptr) const;
	CORE_API ibString AfterFirst(ibChar c) const;
	CORE_API ibString BeforeLast(ibChar c, ibString* rest = nullptr) const;
	CORE_API ibString AfterLast(ibChar c) const;
	// Shell-style mask — `*` any run, `?` one character — ported from wxString::Matches.
	CORE_API bool Matches(const ibString& mask) const;
	// A query's LIKE — `%` any run, `_` one character, `[0-9ab]` one of a class, `[^0-9]` one out of it — with the case
	// aside. A `[` nothing closes, and an empty `[]`, are themselves; what means something is itself in a class: `100[%]`.
	CORE_API bool MatchesLike(const ibString& pattern) const;

	// --- case: per-char loop ported from wxString::MakeLower/MakeUpper. ---
	CORE_API ibString Lower() const;
	CORE_API ibString Upper() const;
	CORE_API ibString& MakeLower();
	CORE_API ibString& MakeUpper();

	// --- trim / pad: IN PLACE, as wxString has them ---
	// Nothing to cut leaves a shared text shared.
	CORE_API ibString& Trim(bool fromRight = true);
	// Both ends, as a COPY — the runtime's TrimAll, for a string that is not to be changed.
	CORE_API ibString TrimAll() const;
	enum stripType { leading = 0x1, trailing = 0x2, both = 0x3 };
	CORE_API ibString Strip(int how = trailing) const;
	CORE_API ibString& Pad(size_t count, ibChar c = ibT(' '), bool fromRight = true);
	CORE_API ibString& Truncate(size_t len);
	CORE_API ibString& RemoveLast(size_t n = 1);
	ibString& Remove(size_t pos, size_t len = npos) { return erase(pos, len); }

	// --- numbers: wxString::ToLong & co — the WHOLE string must be the number, as wx requires ---
	CORE_API bool IsNumber() const;
	CORE_API bool ToLong(long* val, int base = 10) const;
	CORE_API bool ToULong(unsigned long* val, int base = 10) const;
	CORE_API bool ToLongLong(long long* val, int base = 10) const;
	CORE_API bool ToULongLong(unsigned long long* val, int base = 10) const;
	CORE_API bool ToInt(int* val, int base = 10) const;
	CORE_API bool ToUInt(unsigned int* val, int base = 10) const;
	CORE_API bool ToDouble(double* val) const;    // the current locale's decimal point, as wx
	CORE_API bool ToCDouble(double* val) const;   // always '.', whatever the locale

	// --- mutation / concat ---
	// Appending to nothing is taking the other text as it is — one more owner, no characters copied.
	CORE_API ibString& operator+=(const ibString& o);
	CORE_API ibString& operator+=(const ibChar* s);
	CORE_API ibString& operator+=(const wchar_t* s);
	CORE_API ibString& operator+=(ibChar c);
	ibString& Append(const ibString& o)     { return *this += o; }
	CORE_API ibString& Append(ibChar c, size_t count = 1);
	ibString& Prepend(const ibString& o)    { return insert(0, o); }
	// A text on the left is read, not taken: taken by value it was counted up only for the append to copy it out
	// of the shared block and count it down again — two atomic steps per `a + b`. One block of both lengths
	// instead; a temporary on the left (`a + b + c`) is appended to where it lies.
	friend ibString operator+(const ibString& a, const ibString& b)
	{
		if (b.IsEmpty()) return a;
		if (a.IsEmpty()) return b;
		ibString r;
		r.reserve(a.Len() + b.Len());
		r.append(a.c_str(), a.Len());
		r.append(b.c_str(), b.Len());
		return r;
	}
	friend ibString operator+(ibString&& a, const ibString& b) { a += b; return std::move(a); }
	// Exact matches for a literal or a character on either side, so `name + ibT(".")` is one append, not a text
	// made of the literal first…
	friend ibString operator+(const ibString& a, const ibChar* b)
	{
		const size_t n = b != nullptr ? std::char_traits<ibChar>::length(b) : 0;
		if (n == 0) return a;
		ibString r;
		r.reserve(a.Len() + n);
		r.append(a.c_str(), a.Len());
		r.append(b, n);
		return r;
	}
	friend ibString operator+(ibString&& a, const ibChar* b) { a += b; return std::move(a); }
	friend ibString operator+(const ibChar* a, const ibString& b) { ibString r(a); r += b; return r; }
	friend ibString operator+(ibString a, ibChar b) { a += b; return a; }
	friend ibString operator+(ibChar a, const ibString& b) { ibString r; r += a; r += b; return r; }
	// …and so `name + wxT(".")` is OURS — without them wx's operator+(const wxString&, const wchar_t*) is an
	// equal candidate and the call is ambiguous.
	friend ibString operator+(ibString a, const wchar_t* b) { a += b; return a; }
	friend ibString operator+(const wchar_t* a, const ibString& b) { ibString r(a); r += b; return r; }

	// …and wx's own string where it still meets ours — a translation `_("…")`, a wx call's answer. Exact,
	// so the mix is not ambiguous (the two convert into each other), and what comes out is OURS.
	template <std::same_as<wxString> S>
	ibString& operator+=(const S& s) { return *this += ibString(s); }
	template <std::same_as<wxString> S>
	friend ibString operator+(ibString a, const S& b) { a += b; return a; }
	template <std::same_as<wxString> S>
	friend ibString operator+(const S& a, const ibString& b) { ibString r(a); r += b; return r; }

	// wx's stream-style append. Numbers are written as wxString writes them; a character of either width is a
	// character, not the number `int` would take it for.
	ibString& operator<<(const ibString& s) { return *this += s; }
	ibString& operator<<(const ibChar* s) { return *this += s; }
	ibString& operator<<(const wchar_t* s)  { return *this += s; }
	template <std::same_as<wxString> S>
	ibString& operator<<(const S& s) { return *this += s; }
	ibString& operator<<(ibChar c)        { return *this += c; }
	ibString& operator<<(wchar_t c)         { return *this += static_cast<ibChar>(c); }
	ibString& operator<<(int n)                { return *this += Format(ibT("%d"), n); }
	ibString& operator<<(unsigned int n)       { return *this += Format(ibT("%u"), n); }
	ibString& operator<<(long n)               { return *this += Format(ibT("%ld"), n); }
	ibString& operator<<(unsigned long n)      { return *this += Format(ibT("%lu"), n); }
	ibString& operator<<(long long n)          { return *this += Format(ibT("%lld"), n); }
	ibString& operator<<(unsigned long long n) { return *this += Format(ibT("%llu"), n); }
	ibString& operator<<(double d)             { return *this += Format(ibT("%g"), d); }

	// Replace `from` with `to`, in place over the buffer — every occurrence, or the first only
	// (wxString::Replace semantics). Returns the count. Empty `from` is a no-op (as wxString — it
	// would otherwise loop forever). Nothing found leaves a shared text shared.
	CORE_API size_t Replace(const ibString& from, const ibString& to, bool replaceAll = true);

	// --- comparison (native; case-insensitive folds per-char via ibToLower) ---
	bool operator==(const ibString& o) const noexcept { return m_impl == o.m_impl || View() == o.View(); }
	bool operator<(const ibString& o)  const { return Cmp(o) < 0; }
	bool operator>(const ibString& o)  const { return o < *this; }
	bool operator<=(const ibString& o) const { return !(o < *this); }
	bool operator>=(const ibString& o) const { return !(*this < o); }
	// …and against a literal, exact — see operator+ above for why.
	bool operator==(const ibChar* s) const noexcept { return View().compare(s != nullptr ? s : ibT("")) == 0; }
	CORE_API bool operator==(const wchar_t* s) const;
	template <std::same_as<wxString> S>
	bool operator==(const S& s) const { return *this == ibString(s); }
	// …and against UTF-8 — a protocol's word, a narrow literal: the bytes decoded as they are compared, no text made of
	// them (either string would make one, and the two of them made the comparison ambiguous).
	CORE_API bool operator==(const char* utf8) const noexcept;
	// Inline, with SameText: a name a lookup compares is short, and most often the same one — or one text, shared.
	bool IsSameAs(const ibString& o, bool caseSensitive = true) const {
		return m_impl == o.m_impl || SameText(c_str(), Len(), o.c_str(), o.Len(), caseSensitive);
	}
	// …and exact for a literal and for wx's own string (a bytecode's names), read where they lie —
	// the ones operator== has, and for the same reason. A literal's length is the compiler's.
	bool IsSameAs(const ibChar* s, bool caseSensitive = true) const {
		if (s == nullptr) s = ibT("");
		return SameText(c_str(), Len(), s, std::char_traits<ibChar>::length(s), caseSensitive);
	}
	CORE_API bool IsSameAs(const wchar_t* s, bool caseSensitive = true) const;
	template <std::same_as<wxString> S>
	bool IsSameAs(const S& s, bool caseSensitive = true) const { return IsSameAs(ibString(s), caseSensitive); }
	bool IsSameAs(ibChar c, bool caseSensitive = true) const {
		const std::u16string_view text = View();
		return text.size() == 1 && (caseSensitive ? text[0] == c : ibToLower(text[0]) == ibToLower(c));
	}
	// ⭐ THE ORDER A SORT PUTS WORDS IN - Unicode's, CLDR's root by ICU (localization/collation.cpp): every alphabet at once,
	// each in its own order, a capital beside its small letter, whatever languages one list holds - "apple", "Banana",
	// "арбуз", "ґанок", "Ёж", "яблоко", "中文". Two texts that order calls equal and that are not the same characters (é
	// written as one character and as two, a soft hyphen) are told apart by the characters' numbers, so 0 is the same
	// text and nothing else: a map's key stays one key. operator==, the hash and IsSameAs are the characters'.
	CORE_API int  Cmp(const ibString& o) const;
	// …and the same order without case (localization/collation.cpp): 0 is what IsSameAs(…, false) calls equal.
	CORE_API int  CmpNoCase(const ibString& o) const;
	CORE_API bool IsAscii() const noexcept;
	// THE TEXT'S HASH — by its characters, the ones operator== compares (core/hash.h): a key of an unordered
	// container, a value's hash and a lock key read this one.
	std::uint64_t GetHash() const noexcept {
		std::uint64_t h = kIbHashBasis;
		for (const ibChar ch : View())
			h = ibHashCombine(h, ch);
		return h;
	}
	// The same, case-blind: folded by ibToLower, as IsSameAs and CmpNoCase fold, so texts they call one are one number.
	std::uint64_t GetHashNoCase() const noexcept {
		std::uint64_t h = kIbHashBasis;
		for (const ibChar ch : View())
			h = ibHashCombine(h, ibToLower(ch));
		return h;
	}

	// --- wx spellings of the conversions above ---
	std::string  ToStdString()  const { return ToUtf8(); }   // UTF-8: the core has no other narrow encoding
	std::string  ToUTF8()       const { return ToUtf8(); }
	std::string  utf8_str()     const { return ToUtf8(); }
	CORE_API static ibString FromUTF8(const char* s, size_t n = npos);
	static ibString FromUTF8(const std::string& s) { return FromUTF8(s.data(), s.size()); }
	template <class... Args>
	int Printf(const ibString& format, const Args&... args) { *this = Format(format, args...); return static_cast<int>(Len()); }

	// --- formatting: printf-style expansion (wxString::Format parity), native ---
	// The specifiers are wxString::Format's — `%s` for text, `%d`, `%ld`, `%zu`, `%.2f`, `%5s`, `%%` —
	// and HOW WIDE a number is read comes from the argument, not from the length written in the
	// format: `%d` given a 64-bit count prints the count, as wx's normalizer does. Arguments: ibString,
	// wide text, numbers, enums, pointers. A format its arguments do not answer is REFUSED — asserted,
	// and the text comes back as written — rather than read past what was passed.
	template <class... Args>
	static ibString Format(const ibString& format, const Args&... args);

	// One Unicode code point, as one unit or (past the basic plane) a surrogate pair — a `\uXXXX` in JSON.
	CORE_API void AppendCodepoint(uint32_t cp);

private:
	// ⭐ THE BLOCK'S HEADER is what the facade knows of its text: the owners' count — enough to copy a string
	// and let it go INLINE, with no call into the module (a string value's copy is the runtime's most frequent
	// string operation: measured 2026-09-26, 5.5 → 10.3 ns while it was a call) — and the length and the room,
	// with the characters right after the header in the same block — enough to READ it inline. Making a text,
	// writing into it and freeing it stay behind the facade, in Impl (fstring.cpp), which derives from this.
	struct Shared {
		Shared(long owners, size_t room) noexcept : m_refCount(owners), m_len(0), m_cap(room) {}
		std::atomic<long> m_refCount;
		size_t            m_len;   // characters, the terminator not counted
		size_t            m_cap;   // characters the block has room for, the terminator not counted
		ibChar*       Chars() noexcept       { return reinterpret_cast<ibChar*>(this + 1); }
		const ibChar* Chars() const noexcept { return reinterpret_cast<const ibChar*>(this + 1); }
	};
	struct Impl;                                  // : Shared — making and freeing the block, fstring.cpp

	static void Hold(Shared* shared) noexcept {
		if (shared != nullptr) shared->m_refCount.fetch_add(1, std::memory_order_relaxed);
	}
	static void Release(Shared* shared) noexcept {
		if (shared != nullptr && shared->m_refCount.fetch_sub(1, std::memory_order_acq_rel) == 1)
			Free(shared);
	}
	CORE_API static void Free(Shared* shared) noexcept;   // the last owner went: the text is destroyed — fstring.cpp

	// A write goes to a text this string owns alone, with room for `room` characters at least: Own copies it
	// first when anybody else holds it, and grows it when it has no room. SetLength says how much was written.
	std::u16string_view View() const noexcept { return std::u16string_view(c_str(), Len()); }   // to READ
	ibChar* Own(size_t room = 0);               // to WRITE: the characters, made this string's own
	void SetLength(size_t length) noexcept;       // …and how many of them there are now

	// wx's found-or-not: an int, -1 when absent.
	static int AsFound(size_t at) noexcept { return at == npos ? -1 : static_cast<int>(at); }
	
	// Two texts the same, a case-insensitive pair folded (ibToLower) only where the characters differ — matching
	// characters need no folding, and names that are the same usually match exactly.
	static bool SameText(const ibChar* a, size_t an, const ibChar* b, size_t bn, bool caseSensitive) noexcept {
		if (an != bn) return false;
		for (size_t i = 0; i < an; ++i) {
			if (a[i] == b[i]) continue;
			if (caseSensitive || ibToLower(a[i]) != ibToLower(b[i])) return false;
		}
		return true;
	}

	Shared* m_impl = nullptr;   // nullptr = the empty string: no text, nothing allocated
};

// One pointer: a string is a handle on its text, copied as a pointer and a count.
static_assert(sizeof(ibString) == sizeof(void*),
              "ibString must stay a single handle on its shared text");

// The empty string, named — what wx calls wxEmptyString. It holds no text, so it costs nothing to copy or to keep.
inline const ibString ibEmptyString;

// ONE TEXT FOR EVERYBODY WHO SAYS IT — the engine's one with these words, kept as long as the process runs. For the words
// of the program itself: a property's name, a literal that has no translation. They are a few thousand, and are said by
// every control of every form open in every session; a literal made a text of its own each time it was said.
// ⚠ Not for what a person or a base says: nothing leaves.
CORE_API const ibString& ibSharedText(const ibString& text);

// Written to a std stream (a test's message among them) as wxString writes itself: in UTF-8.
CORE_API std::ostream& operator<<(std::ostream& out, const ibString& s);

// TRUE WHEN THE BYTES ARE WELL-FORMED UTF-8 - no overlong form, no surrogate, nothing past the last code point. FromUTF8
// does not ask (a bad byte reads as U+FFFD); a reader that must refuse asks first: a WebSocket text message (RFC 6455,
// 8.1), a JSON-RPC body (the MCP server's POST), a file read as UTF-8 (TextReader).
CORE_API bool ibIsUtf8(const char* data, size_t size);
inline bool ibIsUtf8(const std::string& text) { return ibIsUtf8(text.data(), text.size()); }

// --- wx's own string beside our literal (a name built as `GetName() + ibRegFigure::Balance`) --------
// What the mix makes is OURS, and the match is exact. Out here, not as friends: neither operand is an
// ibString, so a friend of it is found only by MSVC's own lookup and the same line fails on GCC / Clang.
template <std::same_as<wxString> S>
inline ibString operator+(const S& a, const ibChar* b) { ibString r(a); r += b; return r; }
template <std::same_as<wxString> S>
inline ibString operator+(const ibChar* a, const S& b) { ibString r(a); r += b; return r; }
template <std::same_as<wxString> S>
inline bool operator==(const S& a, const ibChar* b) { return ibString(a) == b; }

// A key of an unordered container, as wxString is one — by its characters (GetHash). A key of an ordered one by its
// characters' numbers: a map finds by its key, it does not show its keys to a reader, and a word's order (Cmp,
// operator<, every sort) is CLDR's, with its rules paid on every step. A pair that starts with a text the same: the
// pair's own < would ask the text's.
namespace std {
template <> struct hash<ibString> {
	size_t operator()(const ibString& s) const noexcept {
		return static_cast<size_t>(s.GetHash());
	}
};
template <> struct less<ibString> {
	bool operator()(const ibString& a, const ibString& b) const noexcept {
		return u16string_view(a.c_str(), a.Len()) < u16string_view(b.c_str(), b.Len());
	}
};
template <class T> struct less<pair<ibString, T>> {
	bool operator()(const pair<ibString, T>& a, const pair<ibString, T>& b) const {
		const less<ibString> text;
		if (text(a.first, b.first))
			return true;
		if (text(b.first, a.first))
			return false;
		return less<T>()(a.second, b.second);
	}
};
}

// …and libc++ is told so. It takes std::less<T> for the type's own < whoever wrote it, and a set there looked a text up in
// the order of words among keys laid by their characters: "J1_A" beside "J10_A" was in the set and was not found.
#if __has_include(<__type_traits/make_transparent.h>)
_LIBCPP_BEGIN_NAMESPACE_STD
template <> struct __make_transparent<ibString, less<ibString>> { using type = less<ibString>; };
template <class T> struct __make_transparent<pair<ibString, T>, less<pair<ibString, T>>> { using type = less<pair<ibString, T>>; };
_LIBCPP_END_NAMESPACE_STD
#endif

// --- ibString::Format -------------------------------------------------------

namespace ibFStringFormat {

// What an argument is, as far as a format is concerned — the one fact each specifier is re-spelled for.
enum class Kind : unsigned char { Text, Int, Int64, Real, Pointer };

// What an argument is HELD as for the length of the call — the C library's printf reads wide text. Wide text
// is read WHERE IT LIES: a wide literal, a std::wstring's, a wxString's (on the wide builds this tree uses, a
// wchar buffer too), and our own characters where wchar_t is two bytes, as both are UTF-16 there. Where it is
// four, our text is made into a wide string this call owns, and so is NARROW text, decoded from UTF-8, on
// every OS. A number is widened to int or to 64 bits by its own size, a real to double, an enum to its
// number, a character to int.
#if WCHAR_MAX <= 0xFFFF
inline const wchar_t* Hold(const ibString& s) noexcept { return s.wc_str(); }
inline const wchar_t* Hold(const ibChar* s) noexcept { return s != nullptr ? reinterpret_cast<const wchar_t*>(s) : L""; }
#else
inline std::wstring Hold(const ibString& s) { return s.wc_str(); }
inline std::wstring Hold(const ibChar* s) { return ibString(s).wc_str(); }
#endif
inline auto Hold(ibChar* s) { return Hold(static_cast<const ibChar*>(s)); }
inline const wchar_t* Hold(const wchar_t* s) noexcept { return s != nullptr ? s : L""; }
inline const wchar_t* Hold(wchar_t* s) noexcept { return s != nullptr ? s : L""; }
inline const wchar_t* Hold(const std::wstring& s) noexcept { return s.c_str(); }
template <std::same_as<wxString> S>
inline const wchar_t* Hold(const S& s) noexcept { return s.wc_str(); }
template <std::same_as<wxCStrData> S>
inline const wchar_t* Hold(const S& s) noexcept { return s.AsWChar(); }
inline std::wstring Hold(const char* s) { return ibString(s).wc_str(); }
inline std::wstring Hold(char* s) { return ibString(static_cast<const char*>(s)).wc_str(); }
inline std::wstring Hold(const std::string& s) { ibString text; text.SetUtf8(s.data(), s.size()); return text.wc_str(); }
template <class C>
	requires (std::same_as<C, wxUniChar> || std::same_as<C, wxUniCharRef>)
inline int Hold(const C& c) noexcept { return static_cast<int>(c.GetValue()); }

template <class T>
	requires (std::is_arithmetic_v<T> || std::is_enum_v<T> || std::is_pointer_v<T>)
inline auto Hold(const T& v) noexcept {
	if constexpr (std::is_enum_v<T>)
		return Hold(static_cast<std::underlying_type_t<T>>(v));
	else if constexpr (std::floating_point<T>)
		return static_cast<double>(v);
	else if constexpr (std::is_pointer_v<T>)
		return static_cast<const void*>(v);
	else if constexpr (sizeof(T) > sizeof(int))
		return static_cast<std::conditional_t<std::is_signed_v<T>, long long, unsigned long long>>(v);
	else
		return static_cast<std::conditional_t<std::is_signed_v<T>, int, unsigned int>>(v);
}

// …and what swprintf is handed: a held string by its buffer, anything else as it is.
inline const wchar_t* Pass(const std::wstring& s) noexcept { return s.c_str(); }
template <class T>
inline T Pass(T v) noexcept { return v; }

template <class P>
constexpr Kind KindOf() noexcept {
	if constexpr (std::same_as<P, const wchar_t*>) return Kind::Text;
	else if constexpr (std::same_as<P, double>)    return Kind::Real;
	else if constexpr (std::same_as<P, const void*>) return Kind::Pointer;
	else return sizeof(P) > sizeof(int) ? Kind::Int64 : Kind::Int;
}

// The format as swprintf reads it, each conversion re-spelled for the argument that is there — or
// false, the format refused (fstring.cpp).
CORE_API bool Prepare(const ibString& format, const Kind* given, size_t count, std::wstring& spec);
// A format with nothing to expand: the text is final, and only `%%` reads as one `%` (fstring.cpp).
CORE_API ibString Plain(const ibString& format);

// Past this the result is not a message any more, and a format that keeps failing is not going to fit.
constexpr size_t kFormatMaxLength = size_t(1) << 24;

// swprintf into `out`, grown until the result fits — false when it never does (fstring.cpp). The one
// place the C library formats for Format: on Apple's libc the wide printf passes through the thread's
// multibyte locale, so it is called under a UTF-8 one there.
CORE_API bool Print(std::wstring& out, const wchar_t* spec, ...);

} // namespace ibFStringFormat

// Every name spelled with its namespace, and no `using namespace`: this body is instantiated inside
// whatever file calls Format, and a KindOf / Hold / Pass of that file's own would meet ours (measured:
// queryLinkModel.cpp has a KindOf of its own).
template <class... Args>
inline ibString ibString::Format(const ibString& format, const Args&... args)
{
	if constexpr (sizeof...(Args) == 0) {
		// NOTHING TO EXPAND: the text is final, and a lone '%' in it ("50% off", a script's own
		// message) is a percent sign, not a specifier missing its argument. `%%` still reads as one.
		return ibFStringFormat::Plain(format);
	}
	else {
		const auto held = std::make_tuple(ibFStringFormat::Hold(args)...);
		const ibFStringFormat::Kind given[] = {
			ibFStringFormat::KindOf<decltype(ibFStringFormat::Pass(ibFStringFormat::Hold(args)))>()... };
		std::wstring spec;
		if (!ibFStringFormat::Prepare(format, given, sizeof...(Args), spec)) {
			ibFAIL_MSG(ibT("ibString::Format: the arguments do not answer the format"));
			return format;
		}
		std::wstring out;
		const bool fits = std::apply([&](const auto&... value) {
			return ibFStringFormat::Print(out, spec.c_str(), ibFStringFormat::Pass(value)...);
		}, held);
		if (fits)
			return ibString(out.c_str(), out.size());
		ibFAIL_MSG(ibT("ibString::Format: the result does not fit"));
		return format;
	}
}

#endif // __FSTRING_H__
