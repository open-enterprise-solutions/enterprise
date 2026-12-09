#ifndef _CORE_VARIANT_H__
#define _CORE_VARIANT_H__

////////////////////////////////////////////////////////////////////////////
// ibVariant — THE VALUE: one word that is a flag, a number, a date, a text — or a REFERENCE, counted, to an object.
// A literal (the translator's constant), a property's value and the thin client's value are each one; the engine's
// runtime ibValue (backend/compiler/value.h) derives from it and adds the runtime: the factory, the members, the calls.
////////////////////////////////////////////////////////////////////////////
//
// An OBJECT is a class derived from this one, made with its kind (TYPE_VALUE, TYPE_ENUM), and a variant holds it by
// reference: a copy of the variant is one more holder of the same object, which sees it change. What an object is
// (its class, how it reads, what it equals) it answers itself; what a side makes of a node it alone knows is that
// side's (the client's ibCtorAbstractType, the server's registry) — the core has no factory.
//
// Counted by its own count: no smart pointer holds one, a variant (or ibVariantPtr, core/variant_ptr.h) does.
//
////////////////////////////////////////////////////////////////////////////

#include "core/core.h"
#include "core/fdatetime.h"
#include "core/fnumber.h"
#include "core/fstring.h"
#include "core/fboolean.h"   // ibBoolean — the flag in the word

#include <atomic>
#include <concepts>      // the pointer catch-all below (same_as)
#include <string>
#include <type_traits>   // std::remove_cv_t, std::is_convertible_v — the same catch-all

class ibDataNode;

// EXPORTED MEMBER BY MEMBER, as ibString is (fstring.h says why): what has no body here carries CORE_API itself. Its
// vtable and type info are the class's own, so the class carries CORE_API_VTABLE (coreApi.h) — on Linux and macOS
// they are otherwise hidden inside core.
class CORE_API_VTABLE ibVariant {
public:
	// The kind, and whether the value may be written.
	ibValueTypes m_typeClass;  // 1 byte (enum : unsigned char)
	bool m_bReadOnly;          // 1 byte
private:
	// ⭐ THE COUNT FILLS THE HOLE BEFORE THE UNION. The two bytes above leave the rest of their word
	// empty (the union is 8-aligned); declared at the end of the class the count took a word of its
	// own there, so x64 paid 8 bytes of padding on every value: vptr 8 + 1 + 1 + 6 empty + union 8 +
	// count 4 + 4 empty = 32. Here it is 8 + 1 + 1 + 2 + 4 + 8 = 24 (x86 stays 24 either way).
	// std::atomic (not wxAtomicInt) — same 4 bytes, but a defined memory model. Never copied / moved:
	// the copy/move ctors value-init it to 0, Copy/Move only touch the payload.
	std::atomic<unsigned int> m_refCount;
public:
	// ⭐ ONE WORD FOR EVERY KIND. A string and a number live IN the union beside the pointers:
	// each is one handle whose heap part (the text, a heap-tier BigImpl) counts its owners, so a
	// copy of a value is a count and not a copy — and the number no longer takes 8 bytes of its own.
	//
	// 🛑 THE UNION'S EMPTY STATE IS ALL-ZERO BITS, and it is a valid value of EVERY member: a null
	// pointer, a false, the empty date (fdatetime.h: count 0), the empty string (no text) and the number
	// 0 (fnumber.h: tag 0 = immediate). The constructors zero the whole word (m_dData() — 8 bytes on x86
	// as well, where a pointer is 4); Reset() ends the life of a string or a number — letting go of its text — and
	// zeroes it again. So whatever member is written next writes over a valid empty one. Never write
	// a string or a number member over a non-zero word of another kind: its old text would be kept.
	union {
		ibBoolean        m_bData;  //TYPE_BOOLEAN — one byte
		ibDateTime       m_dData;  //TYPE_DATE — one word, the count of a wall-clock reading
		ibVariant*       m_pRef;   //TYPE_REFFER (+ VALUE/ENUM/OLE/... aliased)
		// TYPE_CONST_REFFER — read-only view of a NON-owned object (const
		// ibValueMetaObject* from the metadata tree). Aliases m_pRef in storage
		// (same 8 bytes), but the const type documents intent and Reset()/dtor
		// must NEVER ref-count or delete through it — the tree owns the object.
		const ibVariant* m_pConstRef;
		ibString         m_sData;  //TYPE_STRING — a handle on a shared text; empty = no text
		ibNumber         m_fData;  //TYPE_NUMBER — one tagged word; a heap tier is shared
	};
public:

	// In the header, with the destructor: every value of the runtime is made, copied and ended here, and the runtime
	// is across a library's border from variant.cpp, where none of it could be inlined. The constructors that take a
	// flag, a number, a date or a text write it over the zeroed word, which is every kind's empty value.
	// ⭐ noexcept WHERE NOTHING IS MADE: a copy is one more owner, a move takes the word over, and the new value is
	// never read-only, so the write-denied refusal (Reset) cannot be met; a vector moves its values when it grows only
	// when the move cannot throw. What makes a text or a number of its own (a pointer, a double, a date's parts) may.
	ibVariant() noexcept : m_typeClass(ibValueTypes::TYPE_EMPTY), m_bReadOnly(false), m_refCount(0), m_dData() {}
	ibVariant(const ibVariant& cParam) noexcept
		: m_typeClass(ibValueTypes::TYPE_EMPTY), m_bReadOnly(false), m_refCount(0), m_dData() { Copy(cParam); }
	ibVariant(ibVariant&& cParam) noexcept
		: m_typeClass(ibValueTypes::TYPE_EMPTY), m_bReadOnly(false), m_refCount(0), m_dData() { Move(std::move(cParam)); }
	ibVariant(ibVariant* pParam) noexcept
		: m_typeClass(ibValueTypes::TYPE_EMPTY), m_bReadOnly(false), m_refCount(0), m_dData() {
		if (pParam != nullptr) {
			m_typeClass = ibValueTypes::TYPE_REFFER;
			m_pRef = pParam;
			m_pRef->IncrRef();
		}
	}
	ibVariant(ibValueTypes nType, bool readOnly = false) noexcept   // the zeroed word is the empty value of every kind
		: m_typeClass(nType), m_bReadOnly(readOnly), m_refCount(0), m_dData() {}
	ibVariant(bool cParam) noexcept
		: m_typeClass(ibValueTypes::TYPE_BOOLEAN), m_bReadOnly(false), m_refCount(0), m_dData() { m_bData = cParam; }
	ibVariant(signed int cParam) noexcept
		: m_typeClass(ibValueTypes::TYPE_NUMBER), m_bReadOnly(false), m_refCount(0), m_dData() { m_fData = cParam; }
	ibVariant(unsigned int cParam) noexcept
		: m_typeClass(ibValueTypes::TYPE_NUMBER), m_bReadOnly(false), m_refCount(0), m_dData() { m_fData = cParam; }
	CORE_API ibVariant(long cParam);
	CORE_API ibVariant(long long cParam);
	// …a metaobject's application metaId, whole — the 64 bits it is (core/appMetaId.h), as a number.
	ibVariant(const ibAppMetaId& cParam) : ibVariant(static_cast<long long>(cParam.GetValue())) {}
	CORE_API ibVariant(double cParam);
	ibVariant(const ibNumber& cParam) noexcept
		: m_typeClass(ibValueTypes::TYPE_NUMBER), m_bReadOnly(false), m_refCount(0), m_dData() { m_fData = cParam; }
	ibVariant(const ibDateTime& cParam) noexcept
		: m_typeClass(ibValueTypes::TYPE_DATE), m_bReadOnly(false), m_refCount(0), m_dData() { m_dData = cParam; }
	CORE_API ibVariant(int nYear, int nMonth, int nDay, unsigned short nHour = 0, unsigned short nMinute = 0, unsigned short nSecond = 0);
	CORE_API ibVariant(const char* sParam);
	CORE_API ibVariant(const ibChar* sParam);
	CORE_API ibVariant(const std::wstring& sParam);
	ibVariant(const ibString& sParam) noexcept
		: m_typeClass(ibValueTypes::TYPE_STRING), m_bReadOnly(false), m_refCount(0), m_dData() { m_sData = sParam; }
	ibVariant(ibString&& sParam) noexcept   // the text taken over, not counted
		: m_typeClass(ibValueTypes::TYPE_STRING), m_bReadOnly(false), m_refCount(0), m_dData() { m_sData = std::move(sParam); }
	// …and a wx text, the one a window hands in: without it `ibVariant(wxs)` is ambiguous on GCC and Clang — wxString
	// reaches ibString, `const wchar_t*` and bool alike, each one user conversion away. A template, as ibString's
	// boundary is (fstring.h): made only where a program includes wx.
	template <std::same_as<wxString> S>
	ibVariant(const S& sParam) : ibVariant(ibString(sParam)) {}

	// ANY OTHER POINTER IS A MISTAKE, the runtime's rule: pointer-to-bool is a standard conversion, and an unrelated
	// pointer would arrive as TRUE. Only an object (derived from this class) and a text are taken — "derived" asked as
	// the pointer converts, not as std::derived_from, whose is_base_of GCC refuses for a class only declared (value.h
	// says the rest).
	template <class T>
		requires (!std::same_as<std::remove_cv_t<T>, char> && !std::same_as<std::remove_cv_t<T>, ibChar> &&
			!std::is_convertible_v<const volatile T*, const volatile ibVariant*>)
	ibVariant(T*) = delete;

	virtual ~ibVariant() {
		if (m_typeClass == ibValueTypes::TYPE_REFFER && m_pRef && m_pRef != this)
			m_pRef->DecrRef();
		else if (m_typeClass == ibValueTypes::TYPE_STRING)
			m_sData.~ibString();   // ONLY if STRING — the word aliases m_pRef in the union
		else if (m_typeClass == ibValueTypes::TYPE_NUMBER)
			m_fData.~ibNumber();   // a heap-tier number lets go of its BigImpl
	}

	CORE_API void Reset();

	// Counted, as the runtime counts its own.
	virtual void IncrRef() noexcept { m_refCount.fetch_add(1, std::memory_order_relaxed); }
	virtual void DecrRef() noexcept {
		if (m_refCount.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
	}

	// …and so are these two: a read-only value is not written at all.
	void operator = (const ibVariant& cParam) noexcept { if (this != &cParam && !m_bReadOnly) Copy(cParam); }
	void operator = (ibVariant&& cParam) noexcept { if (this != &cParam && !m_bReadOnly) Move(std::move(cParam)); }
	CORE_API void operator = (bool cParam);
	CORE_API void operator = (short cParam);
	CORE_API void operator = (unsigned short cParam);
	CORE_API void operator = (int cParam);
	CORE_API void operator = (unsigned int cParam);
	CORE_API void operator = (long cParam);
	CORE_API void operator = (float cParam);
	CORE_API void operator = (double cParam);
	CORE_API void operator = (const ibNumber& cParam);
	CORE_API void operator = (const ibDateTime& cParam);
	CORE_API void operator = (const ibString& cParam);
	template <std::same_as<wxString> S>
	void operator = (const S& cParam) { *this = ibString(cParam); }
	CORE_API void operator = (const char* cParam);
	CORE_API void operator = (const ibChar* cParam);
	CORE_API void operator = (ibString&& cParam);
	CORE_API void operator = (ibValueTypes cParam);
	CORE_API void operator = (ibVariant* pParam);
	CORE_API void operator = (const ibVariant* pParam);

	bool operator > (const ibVariant& cParam) const { return CompareValueGT(cParam) > 0; }
	bool operator >= (const ibVariant& cParam) const { return CompareValueGE(cParam); }
	bool operator < (const ibVariant& cParam) const { return CompareValueLS(cParam) < 0; }
	bool operator <= (const ibVariant& cParam) const { return CompareValueLE(cParam); }
	bool operator == (const ibVariant& cParam) const { return CompareValueEQ(cParam); }
	bool operator != (const ibVariant& cParam) const { return CompareValueNE(cParam); }

	// The runtime's compare family: '<' is the three-way primitive, '==' type-strict, '!=' its negation.
	CORE_API virtual int  CompareValueLS(const ibVariant& cParam) const;
	CORE_API virtual int  CompareValueGT(const ibVariant& cParam) const;
	CORE_API virtual bool CompareValueGE(const ibVariant& cParam) const;
	CORE_API virtual bool CompareValueLE(const ibVariant& cParam) const;
	CORE_API virtual bool CompareValueEQ(const ibVariant& cParam) const;
	CORE_API virtual bool CompareValueNE(const ibVariant& cParam) const;

	// The object held — or this one, holding none. A walk along m_pRef, inline: every member a script reaches on an
	// object asks it, and nothing has another answer to give.
	ibVariant* GetRef() const {
		const ibVariant* held = this;
		while (held->IsReference() && held->m_pRef != nullptr)
			held = held->m_pRef;
		return const_cast<ibVariant*>(held);
	}

	template <typename T> inline bool ConvertToValue(T*& ptr) const {
		if (IsReference()) {
			ptr = dynamic_cast<T*>(GetRef());
			return ptr != nullptr;
		}
		else if (m_typeClass != ibValueTypes::TYPE_EMPTY) {
			ptr = dynamic_cast<T*>(const_cast<ibVariant*>(this));
			return ptr != nullptr;
		}
		return false;
	}
	template <typename T> inline T* ConvertToType() const { T* ptr = nullptr; return ConvertToValue(ptr) ? ptr : nullptr; }

	// A member of an enumeration as its number (an enumeration's member answers GetNumber with it).
	template <typename valT> inline valT ConvertToEnumValue() const { return static_cast<valT>(GetInteger()); }

	inline bool IsReference() const {
		return m_typeClass == ibValueTypes::TYPE_REFFER
			|| m_typeClass == ibValueTypes::TYPE_CONST_REFFER;
	}
	inline bool IsConstReference() const {
		return m_typeClass == ibValueTypes::TYPE_CONST_REFFER;
	}

	// The kind and the payload taken from another — copied (a text and a number shared, an object referred to and
	// counted) or moved; the read-only flag and the count stay this one's.
	CORE_API void Copy(const ibVariant& cOld);
	CORE_API void Move(ibVariant&& cOld);

	// INTO A NODE AND BACK — the runtime's form ({clsid, data}): the header is the base's, the contents the value's own
	// (DoSerialize). FromNode makes a primitive of a primitive's node; an object is made by the side that knows its
	// class (the core has no factory), and here reads as empty.
	CORE_API bool Serialize(ibDataNode& node) const;
	CORE_API bool Deserialize(const ibDataNode& node);
	CORE_API static ibVariant FromNode(const ibDataNode& node);

	// May this value cross into ANOTHER session?
	//
	// Everything the interpreter passes around within one session is fine; the
	// question only arises at a session boundary — handing arguments to a
	// background job, which runs on its own session and its own thread. Nothing
	// is serialised on the way (one process, one address space), so what is being
	// asked is about OWNERSHIP, not transport: is this value safe for a second
	// session to hold and read?
	//
	// Default YES, because the overwhelming majority of values are — numbers,
	// strings, dates, references, enumeration values: immutable, owned by nobody.
	// A type says NO when it is either
	//   - MUTABLE and owned by its session (a form, an open recordset, a live
	//     object): two sessions mutating one object coordinate through nothing; or
	//   - BOUND to its session's runtime (a lambda holds m_parentBc, a pointer
	//     into the compiling session's bytecode — which is per-session, built by
	//     CompileRoot; an iterator is a cursor over somebody else's collection; an
	//     OLE handle belongs to the thread that created it).
	//
	// Answering here rather than switching on the tag at the boundary is what
	// keeps the rule with the type: a new value kind states its own case, and the
	// job layer never grows a list of what it knows about.
	//
	// TYPE_REFFER and TYPE_CONST_REFFER are ALIASES, not things of their own — both
	// hop to the object they wrap and let IT answer. Without the hop the wrapper
	// would say "yes" on behalf of whatever it points at, which is exactly the
	// case that matters: a form, an object or a lambda is almost always reached
	// through one. Const-ness is not the question either — a read-only alias to a
	// mutable object still aliases a mutable object.
	virtual bool IsTransferable() const {
		if (m_pRef != nullptr && IsReference())
			return GetRef()->IsTransferable();
		return true;
	}

	CORE_API virtual void SetType(ibValueTypes type);
	CORE_API virtual ibValueTypes GetType() const;

	CORE_API virtual bool IsEmpty() const;
	bool IsNull() const { return GetType() == ibValueTypes::TYPE_NULL; }

	// Its class — a primitive's by its kind, an object's its own (0 when it names none).
	CORE_API virtual ibClassId GetClassType() const;
	// …and its class's NAME, the same way: a primitive's by the core's table (GetNameObjectFromVT, core/core.h), an
	// object's its own (empty when it names none). The engine's value answers by its registry (backend's ibValue).
	CORE_API virtual ibString GetClassName() const;

	virtual bool Init() {
		if (m_pRef != nullptr && m_typeClass == ibValueTypes::TYPE_REFFER)
			return m_pRef->Init();
		return true;
	}

	CORE_API virtual void SetValue(const ibVariant& varValue);

	CORE_API virtual bool SetBoolean(const ibString& strValue);
	CORE_API virtual bool SetNumber(const ibString& strValue);
	CORE_API virtual bool SetDate(const ibString& strValue);
	CORE_API virtual bool SetString(const ibString& strValue);
	CORE_API virtual bool SetString(ibString&& strValue);
	bool SetString(const char* sParam) { return SetString(ibString(sParam)); }
	bool SetString(const ibChar* sParam) { return SetString(ibString(sParam)); }

	// The other's value written in THIS one's kind, read from its text (a text "12" into a number) — where SetValue takes
	// the other's kind; a reference hands it to its object, and a kind with no text of its own takes the other's.
	CORE_API void SetData(const ibVariant& varValue);

	CORE_API virtual bool GetBoolean() const;
	CORE_API virtual ibNumber GetNumber() const;
	CORE_API virtual ibString GetString() const;
	CORE_API virtual ibDateTime GetDate() const;

	int GetInteger() const { return GetNumber().ToInt(); }
	unsigned int GetUInteger() const { return GetNumber().ToUInt(); }
	double GetDouble() const { return GetNumber().ToDouble(); }
	// ITS TEXT WITHOUT ITS PRESENTATION — a number its own digits (ibNumber::ToString), any other value GetString. For a
	// CODEC only: where the engine itself was handed a number and writes it into a text a machine reads — a query's
	// SQL semantics in memory, a driver's column, a header. A script that turns a number into a string gets
	// GetString, groups and all, and says `NG=0` when it wants digits; a number bound to a column goes as a number.
	ibString GetPString() const { return GetType() == ibValueTypes::TYPE_NUMBER ? GetNumber().ToString() : GetString(); }

	// The primitives' types by their class ids, both ways — the core's table (core/core.h).
	CORE_API static ibClassId GetIdByVT(const ibValueTypes& valueType);
	CORE_API static ibValueTypes GetVTById(const ibClassId& clsid);

	// A MEMBER OF AN ENUMERATION as a value — made by the side's enumeration, where T is complete.
	template <class T, typename valT = typename T::valEnumType>
	static ibVariant CreateEnumObject(const valT& v);

protected:

	// How an object writes itself into a node and reads itself back — its own.
	CORE_API virtual bool DoSerialize(ibDataNode& node) const;
	CORE_API virtual bool DoDeserialize(const ibDataNode& node);
};

#endif
