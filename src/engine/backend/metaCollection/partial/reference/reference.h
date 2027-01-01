#ifndef _REFERENCE_H__
#define _REFERENCE_H__

#include "backend/compiler/value.h"
#include "backend/valueInfo.h"
#include "backend/srcDataObject.h"   // ibSourceDataObject base — a reference IS a source object (vends its target's explorer)
#include "core/description/typeDescription.h"   // ibTypeDescription — CoerceHopType validates the pin against a field's CURRENT type filter
#include "backend/databaseLayer/transactionTicket.h"   // ibTransactionTicket — ibReferenceTicket lives until a transaction ends

#include <optional>

//********************************************************************************************
//*                                     Defines                                              *
//********************************************************************************************

class BACKEND_API ibMetaData;

//********************************************************************************************

class BACKEND_API ibValueMetaObjectRecordDataRef;
class BACKEND_API ibValueRecordDataObjectRef;

//********************************************************************************************

// ⭐ HOW MUCH OF THE ROW IS WANTED NOW — the one axis the creation doors actually differ on, said as
// a type instead of as a function name and a bool. Three names used to carry this: `CreateRaw` read
// nothing, `CreateFromPtr` read without settling, `Create` read and settled — and none of the three
// names mentioned reading at all.
enum class ibReferenceLoad {
	// ⭐⭐ THE DEFAULT: read nothing now; the row loads the first time somebody asks what this
	// reference IS (Max, 2026-08-24: "we made every reference read nothing by default"). Creating a
	// reference is stating an IDENTITY — this catalogue, this row — and an identity costs no query.
	//
	// It was `Latched` until then, so everyone paid for a read whether or not they wanted the row:
	// the field pickers create a reference PER TARGET TYPE purely to ask what fields it has, with an
	// EMPTY guid, and every one of those went to the database for a row that does not exist. That is
	// what "the picker lags" was.
	//
	// REQUIRED on the value-ctor path (ibCtorMetaValueTypeReference::CreateObject): reading there
	// recurses — the row's attributes are themselves references, re-entering CreateObject -> stack
	// overflow.
	OnDemand,

	// Read the row now, but do not mark the reference settled: a later PrepareRef reads it again.
	Unlatched,

	// Read the row now and mark it settled — later PrepareRef calls are no-ops.
	Latched
};

// ⭐ WHAT A REFERENCE KNOWS NOW — three states, one field (Max, 2026-09-12). It is born RAW, an identity
// and nothing else; a batch tells it what it SAYS (ReadBatch) — the fields its kind is said by, in its own
// values, the rest unread; and the first time anything asks it for more, the object is read and it is FULL
// (PrepareRef).
enum class ibReferenceState {
	Raw,
	Presentation,
	Full
};


//********************************************************************************************


//********************************************************************************************

class BACKEND_API ibValueReferenceDataObject : public ibValueDataObject, public ibSourceDataObject {
	public:
private:
	enum helperAlias {
		eProperty,
		eTable
	};
private:
	ibValueReferenceDataObject() : ibValueDataObject(ibNullGuid, true, ibValueTypes::TYPE_VALUE, true) {}
	ibValueReferenceDataObject(const ibValueMetaObjectRecordDataRef* metaObject, const ibGuid& objGuid = ibNullGuid);
public:

	// A NEW reference value's key is a PLAIN unique guid — no encoding, no type baked in. The type is carried
	// separately (the _RTRef column / this reference's metaObject), so the key is pure identity: an all-zero
	// guid is an unset reference, a full random guid is a real one. (Minted in commonObject.cpp's new-object
	// branch via ibNewUniqueGuid — see ibValueRecordDataObjectRef.)

	// The key as it is stored (_RRRef) — the guid's bytes alone, the type carried beside it (_RTRef); an unset reference is
	// the empty guid. None — of no metaobject.
	std::optional<ibReference> GetReferenceData() const {
		return m_metaObject != nullptr ? std::optional<ibReference>(m_objGuid) : std::nullopt;
	}

	// IDENTITY = type + guid, and it is expressed by the COMPARISON, not by a rendered key.
	// CompareValueLS below orders by guid then by metaId (the _RTRef + _RRRef pair the database uses),
	// and GetValueHash buckets by the guid — so grouping, join and dedup over a reference line up with
	// the DB key exactly as they did through the old GetHashKey string, without building one.
	// NOT the guid alone: a reference COLUMN can target several types, so the type disambiguates two
	// refs that share a guid — which the comparison keeps and the hash resolves in the bucket.

	void PrepareRef(bool createData = true);

	// What it read is let go and it is raw again: the next question reads the row afresh. Asked when what it read is
	// no longer what the base holds — its object was written or deleted, once the write is committed
	// (ibValueRecordDataObjectRef::CommitWriteScope / CommitDeleteScope), and again when an outer transaction it was
	// committed in is rolled back (ibReferenceTicket) — and when it takes another identity (DoDeserialize). A section handed out
	// keeps what it holds; the next one asked for is built and read anew.
	void InvalidateData();

	virtual ~ibValueReferenceDataObject();

	// ⭐ ONE WAY TO MAKE A REFERENCE, ASKED THREE WAYS. The overloads differ ONLY in how the caller
	// happens to name the type — a metaobject in hand, a metaId, or the clsid stored in a row — and
	// they all end in the same body. How much is READ is the `load` argument, never the function name.
	//
	// There were five names before, and they encoded the two axes on top of each other: `CreateRaw`
	// and `CreateFromPtr` were named after WHERE THEIR ARGUMENTS CAME FROM while actually differing
	// in HOW DEEPLY THEY READ, and plain `Create` meant "read and settle" in two overloads and "read
	// nothing" in a third. The verb said nothing about what happened, so the only way to know was to
	// open the body — which is what a name is for.
	//
	// The row is read HERE, at creation, and the getters find it already in hand — which is what lets
	// GetString and GetValueByMetaId stay const without casting anything away. OnDemand is for the
	// callers that must not read yet (the value-ctor path, which would recurse) and for the ones that
	// only ever wanted the key.
	static ibValueReferenceDataObject* Create(const ibValueMetaObjectRecordDataRef* metaObject,
	                                          const ibGuid& objGuid = ibNullGuid,
	                                          ibReferenceLoad load = ibReferenceLoad::OnDemand);

	static ibValueReferenceDataObject* Create(const ibMetaData* metaData, const ibAppMetaId& id,
	                                          const ibGuid& objGuid = ibNullGuid,
	                                          ibReferenceLoad load = ibReferenceLoad::OnDemand);

	// Reconstruct from a stored row: `refClsid` is the _RTRef target type, `ptr` the pure _RRRef guid blob.
	// The type comes from the column (clsid -> metaObject), NOT from the key bytes.
	//
	// ⚠ NO DEFAULT LOAD HERE, deliberately. This overload used to read nothing while its two siblings
	// read everything, all four under the name `Create` — so a caller reading the header saw one verb
	// and got two behaviours. Its three callers now say which they want.
	static ibValueReferenceDataObject* Create(const ibMetaData* metaData, const ibClassId& refClsid,
	                                          void* ptr, ibReferenceLoad load);

	// The pinned-type twin materialiser for the dot-walk — STATIC, on the REFERENCE (the side that knows how to
	// build one, and where the metaData coupling BELONGS). If `out` is not already the pinned reference type (a
	// composite field's UNDEFINED, or a different target), replace it with an empty typed twin of the pin, built
	// from `metaData`. Returns true iff a twin was substituted. A source's own GetValueBySourceHop calls this
	// with its GetSourceMetaData() — so ibSourceDataObject itself stays free of metadata / reference creation.
	// `filter`: the field's CURRENT declared type. If non-empty, the pin must be among its clsids (ContainType) —
	// a value-table column RETYPED in the studio leaves a stale pin, and CoerceHopType must NOT fabricate the
	// old twin over a now-dead path. A METADATA-fixed field (record / reference gate — its type cannot be
	// retyped at runtime) passes an EMPTY filter and skips the check.
	static bool CoerceHopType(const ibSourceHop& hop, ibValue& out, const ibTypeDescription& filter, const ibMetaData* metaData);

	// Reference clsids → their TARGET metaobject ids, resolved through the class factory (each clsid's type
	// ctor must be a REFERENCE ctor; its metaobject's application metaId is the target — a package's carries its
	// package). metaData-driven — the kind-byte shortcut mis-classified composite branches. Non-reference
	// clsids are skipped. Pickers call it to enumerate a COMPOSITE reference's branches.
	static std::vector<ibAppMetaId> ConvertToMetaIds(const std::vector<ibClassId>& clsids, const ibMetaData* metaData);

	// ⭐⭐ …OR EVERY RAW ONE AT ONCE — Raw to Presentation, when a query's flat list is whole
	// (ibBackendQueryProvider::ReadReferences). The query made its references and they are in the
	// register; this asks the register for the ones still RAW and tells them, a table at a time through one
	// statement, what they say — the fields their kind's template names (GenerateDataDesc) and nothing else.
	// Asked one at a time, each read its own row when it was first shown: 40 053 queries for one payroll
	// sheet (MEASURED 2026-09-12). A kind said without a field (an enumeration) is read whole instead — its
	// values are few, and its order is data a sort needs.
	static void ReadBatch();

	// Ordering primitive (three-way) — the base virtual GT/GE/LE and operator< all derive from this, so this
	// ONE method tunes all four for references. Orders by the TYPE first — catalogs, documents, enumerations —
	// then, within one type, by what its rows are ordered by (CompareDataValues), the GUID settling the rest. Documents are
	// one type here, whatever their kinds: a moment is a moment.
	// The type is NEEDED now the guid is pure: without it two references with the same guid but a
	// different target type order-equal — and EVERY empty reference has an all-zero guid, so type is the ONLY
	// thing telling an empty ref of type A from one of type B. Keeping LS==0 in lockstep with CompareValueEQ
	// (type + guid) is what dedup / merge rely on. Out-of-line (reference.cpp): m_metaObject is incomplete here.
	virtual int CompareValueLS(const ibVariant& cParam) const override;

	// ⭐⭐ EQUALITY IS THE ORDER'S OWN ANSWER, not a second opinion about it. The invariant this class is
	// written to — `LS == 0` exactly when two references are the same one — was being kept by THREE
	// separate implementations staying in step by hand: the order, this, and `!=` below, each with its
	// own cast and its own idea of what "same" means. Said once, it cannot drift, and the two operators
	// stop paying for a cast of their own.
	//
	// 🛑 That drift is not hypothetical — it is exactly the shape that cost 2026-08-29: the order said
	// "equal" where it meant "not comparable", and every hash container in the house believed it.
	//
	// …ASKED WITHOUT THE ORDER'S LAST STEP. Two references of one metatype with different guids are not the same
	// whatever their data says, and that step reads what a raw one says (ReadBatch) to order them — so equality
	// stops before it and reads nothing. It is what every container keys a reference by (ibValueEqual, value.h): a
	// hash fold, `==` in a posting, an index by value (Max, 2026-12-02). The steps both ask are one function
	// (CompareTypes, reference.cpp). Out of line: m_metaObject is incomplete here.
	virtual bool CompareValueEQ(const ibVariant& cParam) const override;

	// Hashes by the GUID — the order's FIRST key, and the whole of identity for a
	// reference that points at something. The type is deliberately left out: it
	// only ever separates references that share a guid, and leaving it out merely
	// puts those in one bucket for the comparison to sort out (see the contract
	// on ibValue::GetValueHash — coarser is safe, finer is a bug).
	//
	// It also means every EMPTY reference lands in one bucket, all-zero guid
	// being what empty IS. That is the right trade: they are few, and the
	// alternative is reaching for m_metaObject, which is incomplete in this
	// header — the reason CompareValueLS itself lives out of line.
	virtual size_t GetValueHash() const override {
		const ibGuidImpl raw = m_objGuid;
		std::uint64_t h = ibHashCombine(kIbHashBasis, raw.m_data1);
		h = ibHashCombine(h, raw.m_data2);
		h = ibHashCombine(h, raw.m_data3);
		for (const unsigned char byte : raw.m_data4)
			h = ibHashCombine(h, byte);
		return (size_t)h;
	}

	//operator '!=' — the same one answer, negated. Never a third telling of it.
	virtual bool CompareValueNE(const ibVariant& cParam) const override { return !CompareValueEQ(cParam); }

	virtual bool FindValue(const ibString& input, const ibChoiceCondition& condition, std::vector<ibValue>& out) const override;

	//support source set/get data — ibValueDataObject value primitive (presentation + runtime read/copy)
	virtual bool SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal) override;
	virtual bool GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const override;
	
	// ibSourceDataObject hop gate. Set just writes the id slot. Get honours the PINNED type via CoerceHopType:
	// a COMPOSITE reference field resolves to UNDEFINED, so the shared helper hands back an empty typed TWIN of
	// the pin (this reference's own metaData) — a reference returns a TYPE, not undefined, so the hop steps on.
	virtual bool SetValueBySourceHop(const ibSourceHop& hop, const ibValue& value) override { return SetValueByMetaId(hop.m_id, value); }
	virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const override;   // out-of-line (reference.cpp): needs the referenced metaobject COMPLETE to filter the pin by the field's live type

	// ⚠ OUT OF LINE, AND THAT IS THE POINT. The body was `(const ibValueMetaObjectRecordData*)m_metaObject`
	// — a C-style cast between two types that are both INCOMPLETE here (this header deliberately does not
	// reach commonObject.h; the note on GetValueBySourceHop above says the same thing about its own body).
	// A C-style cast cannot be a static_cast on an incomplete type, so it degraded to reinterpret_cast:
	// the base adjustment is SKIPPED, and the result is right only while RecordData happens to be the
	// first base of RecordDataRef. Reordering that base clause — a cosmetic edit — would have returned a
	// wrong pointer from every reference's GetMetaObject. Defined in reference.cpp, where both types are
	// complete and the compiler does the arithmetic.
	// The base's type, not RecordData's: RecordData is not complete here, so it cannot be the covariant answer
	// (GetMetaObjectRef below is the typed one).
	virtual const ibValueMetaObjectGenericData* GetMetaObject() const override;

	// --- ibSourceDataObject: a reference IS a source object. It vends its TARGET type's explorer,
	// fueling the recursive dot-walk hop (value -> ConvertToValue<ibSourceDataObject> -> next explorer).
	// GetValueByMetaId / SetValueByMetaId above already satisfy both bases; these resolve the rest.
	// Its model is the reference — its key as the object holds it (ibValueDataObject::GetGuid).
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_objGuid; }

protected:

	virtual ibMemberTable* DoGetPMethods() const override;

	// Packing — identity only: the header carries the type, so the contents are
	// the guid (reference.cpp). The OBJECT never travels.
	virtual bool DoSerialize(class ibDataNode& node) const override;
	virtual bool DoDeserialize(const class ibDataNode& node) override;

public:
	virtual ibClassId GetSourceClassType() const override { return GetClassType(); }
	virtual ibString GetSourceCaption() const override { return GetString(); }
	virtual void SourceIncrRef() override { ibValue::IncrRef(); }
	virtual void SourceDecrRef() override { ibValue::DecrRef(); }
	// Out-of-line (reference.cpp): the explorer build needs the COMPLETE metaobject types.
	virtual const ibValueMetaObjectGenericData* GetSourceGenericObject() const override;
	virtual const ibMetaData* GetSourceMetaData() const override;
	virtual const ibSourceExplorer* GetSourceExplorer() const override;

	//support show 
	virtual void ShowValue();

	//check is empty
	virtual bool IsEmpty() const {
		return !m_objGuid.isValid();
	}

	//****************************************************************************
	//*                              Reference methods                           *
	//****************************************************************************

	bool IsEmptyRef() const {
		return IsEmpty();
	}

	const ibValueMetaObjectRecordDataRef* GetMetaObjectRef() const {
		return m_metaObject;
	}

	ibValuePtr<ibValueRecordDataObjectRef> GetObject() const;   // a new object, born owned

	//****************************************************************************
	//*                              Support methods                             *
	//****************************************************************************

	// The names every reference of `metaObject` answers to, into the one table they share — the metaobject's, which binds it.
	static void FillMembers(ibMemberTable& helper, const ibValue* metaObject);

	//****************************************************************************
	//*                              Override attribute                          *
	//****************************************************************************
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);       
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   

	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);

	//****************************************************************************
	//*                              Override type                               *
	//****************************************************************************

	//Get ref class 
	virtual ibClassId GetClassType() const;

	virtual ibString GetString() const;
	virtual ibString GetClassName() const;

	// ⭐ THE VERB GOES TO THE GOVERNOR. Asked to narrow a value, a reference hands the question to the
	// metaobject that governs it, together with itself as the element — see the definition. Nothing
	// about types is decided here.
	virtual bool AdjustOutValue(const ibValue& varValue, ibValue& out) const override;


	friend class ibValue;

private:

	bool ReadData(bool createData = true);

	// Told what it says by a row read for it: the fields its kind is said by, laid into its own values while it is
	// raw — it then answers GetString with no read of its own (ReadBatch, a batch of keys; FindValue, its rows).
	void ReadPresentation(const class ibValueMetaObjectAttributeBase* first, const class ibValueMetaObjectAttributeBase* second,
		const class ibDataQueryResult& row);

	// Was what it read, read with the rights it is asked with now?
	bool IsReadForAccess() const;

protected:

	ibReferenceState m_state = ibReferenceState::Raw;

	ibClassMetaclass m_metaclass = ibClassMetaclass_None;   // the family m_metaObject is of — asked of it once; GetClassType composes the id
	bool m_foundedRef = false;
	bool m_accessTrusted = false;   // read inside a trusted window (ibAccessTrustScope), where nobody's rights are asked — IsReadForAccess

	const ibValueMetaObjectRecordDataRef* m_metaObject = nullptr;

	// The session register this reference put itself into, held so it can strike itself out of THAT
	// one — see ibReferenceRegistry::Remember. Opaque: its type belongs to reference.cpp. Empty for
	// a reference built with no session at all (bring-up, a tool, a test), which registers nowhere.
	std::shared_ptr<void> m_registryTable;

	friend class ibReferenceRegistry;
};

//********************************************************************************************

// ⭐⭐ ONE REFERENCE PER OBJECT, FOR AS LONG AS SOMEBODY HOLDS IT.
//
// A reference is an IDENTITY — this catalogue, this row — so two of them naming the same object are
// not two things; they are one thing counted twice. Before this they really were two: every cell of
// every list built its own, and each went to the database for its own copy of the same row. The same
// nomenclature printed on forty lines was read forty times.
//
// So the creation door asks first. If the object is already here, that one is returned and nothing is
// built — the row it has already read serves every later holder for nothing.
//
// LIFETIME NEEDS NO POLICY, which is what makes this a register rather than a cache. A reference is
// reference-counted already: when the last holder lets go, its destructor runs and it strikes itself
// out. The table therefore holds exactly what is alive and never one entry more. A base with a
// billion rows does not mean a billion entries — only what a form, a report or a script is holding
// at this moment, which is the population that existed anyway.
//
// ⚠ HASHED, NOT SCANNED. The earlier attempt walked an array on every creation — a thousand live
// references and a thousand more being built is a million comparisons, slower than the database read
// it was meant to save. Looked up by key, the cost does not depend on how many are alive.
//
// ⚠ PER SESSION, AND THAT IS NOT CAUTION — IT IS RIGHTS. Row-level access decides what a given user
// may read, and a row he may not read comes back as "not found". Sharing OBJECTS between sessions
// would be harmless (a reference is only a type and a guid); sharing what they have READ is not, and
// the read row is the entire point of the register. So it lives on the session that read it.
//
// ⚠ AND THEREFORE NO LOCK ON THE HOT PATH. A session is worked by one thread at a time — the worker
// pool leases it and other workers skip a leased session — so the table has no concurrent reader by
// construction, not by discipline. A lock here would sit on the busiest path in the engine and cost
// more than the read it saves.
class BACKEND_API ibReferenceRegistry {
public:
	// The live reference for this object in the CURRENT session, or null. Asked by the creation
	// doors before they build anything. No session (bring-up, a tool, a test) — no register, and
	// every reference is built as it always was.
	//
	// ⭐ THE RAW KEY, not an ibGuid. This is what the table is keyed by, and it is what the callers
	// already hold: a row's _RRRef blob IS an ibGuidImpl (ibReference::m_guid). Taking the rich type
	// here made the stored-row door build a whole ibGuid out of bytes that were then taken apart
	// again to form the key. Callers holding an ibGuid still just pass it — the conversion to the
	// storage form is implicit and is the same 16 bytes.
	// ⭐ THE IDENTIFIER IS THE KEY, so this is the primitive and the metaobject overload forwards to
	// it. It matters which way round that is: a caller holding a metaId or a reference clsid used to
	// have to SEARCH THE METADATA for the metaobject before it could ask a question the table answers
	// off the identifier alone. On a hit the metaobject is never needed — the live reference already
	// has it — so resolving it first was a metadata lookup spent to find something already in hand.
	static ibValueReferenceDataObject* Find(const ibAppMetaId& id, const ibGuidImpl& objGuid);

	static ibValueReferenceDataObject* Find(const ibValueMetaObjectRecordDataRef* metaObject,
	                                        const ibGuidImpl& objGuid);

	// …and the references the current session FILED since it last asked that are still raw — what ReadBatch
	// tells, and a list the query made never has to be walked for; taken, so each is asked of a batch once.
	// Its own only: a rented read files into its host's table, and each tells what it made itself. Held, so
	// none of them can go while the caller works.
	static std::vector<ibValuePtr<ibValueReferenceDataObject>> Unread();

	// Take note of a newly built one. Called by the CONSTRUCTOR, not by the doors: every reference
	// is born through it, so one call covers every way of making one — including the raw door and
	// the value-ctor path, which a per-door call would have missed, leaving exactly the twin the
	// register exists to prevent.
	static void Remember(ibValueReferenceDataObject* ref);

	// The last holder let go — called from ~ibValueReferenceDataObject, and from ONE other place:
	// PrepareRef re-homing an UNREAD reference into the session that is asking it to read (see the
	// note there). Both are the same act — striking it from the table it is leaving.
	//
	// ⚠ It strikes itself from the session it REGISTERED in, which need not be the current one: a
	// value can travel and be released elsewhere. Erasing from "whatever session is current now"
	// would leave the original table pointing at freed memory.
	static void Forget(const ibValueReferenceDataObject* ref);
};

// ⭐ THE REFERENCE LET GO OF AGAIN WHEN THE TRANSACTION IS ROLLED BACK. A write or a delete committed inside an outer
// transaction is not the base's yet: its commit only counted the level down (ibDatabaseLayer::Commit), and the reference
// that read the row again since read what the outer one may still roll back — a script's BeginTransaction(), a write,
// the reference asked, RollbackTransaction(): it went on presenting the row that never was. Held by that transaction
// (ibDatabaseLayer::AddTicket); its rollback tells it, and the reference of that object in the current session, if
// there is one, reads the row afresh the next time it is asked. A commit keeps what was read: it is the base's now.
class ibReferenceTicket : public ibTransactionTicket {
public:
	virtual void RollBack() override;

	ibReferenceTicket(const ibAppMetaId& id, const ibGuidImpl& objGuid);

private:
	ibAppMetaId m_id;
	ibGuidImpl  m_objGuid;
};

#endif

