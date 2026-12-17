#include "metaData.h"
#include "backend/objCtor.h"
#include "core/diagnostics/debugTrace.h"   // ibDebugTraceEnabled — class-registration tracing is opt-in
#include "backend/query/queryableFactory.h"   // ibMetaQueryableFactory — the per-application source factory (complete here)

// The image's studio infrastructure (compile cache + its module-manager) is built by the owner metadata's
// CreateStudioCache() — each kind decides (studio-only, nullptr otherwise). Dropping the image later releases
// the manager (RAII → DestroyMainModule), so there's no separate teardown to mirror.
ibMetaImage::ibMetaImage(ibMetaData* owner)
{
	if (owner != nullptr)
		m_compileCache = owner->CreateStudioCache();   // nullptr ⇒ no studio infra for this kind
	// Every open snapshot gets its OWN source factory — metadata-backed queryables register into it, the platform's
	// sources are made for this application in it, and resolve descends to the global factory on a miss. Dropping
	// the image frees it (RAII), same lifecycle as the compile cache.
	m_sourceFactory = std::make_unique<ibMetaQueryableFactory>(owner);
	// The bytecode of an application that RUNS is read here — once, as it opens — and held for every session's
	// modules (ibByteCodeStorage). A studio's own copy has the compile cache above and runs none.
	if (owner != nullptr && m_compileCache == nullptr)
		m_byteCodeStorage = std::make_unique<ibByteCodeStorage>(owner);
}

// Out of line (see the header): m_sourceFactory's unique_ptr deleter needs the complete ibQueryableFactory, present here.
ibMetaImage::~ibMetaImage() = default;

// --- ibMetaImage ctor-factory facade (out of line: these deref ibCtorMetaValueType,
//     complete here via objCtor.h; the clsid/name lookups + ForEachCtor are inline) ---

void ibMetaImage::RegisterCtor(ibCtorMetaValueType* typeCtor)
{
	// One byte of its class names its kind and its metaclass (clsid.h's blocks): a metaclass its kind does not list
	// reads back as a plugin's, and every family and barrier of it would miss it.
	ibASSERT_MSG(clsid_metaclass(typeCtor->GetClassType()) == clsid_metaclass(typeCtor->GetMetaObject()->GetClassType()),
		ibT("a kind's list in core/clsid.h does not hold this metaclass"));
	typeCtor->CallEvent(ibCtorObjectTypeEvent::ibCtorObjectTypeEvent_Register);
	m_factoryCtors.Register(typeCtor);   // registry takes ownership (shared_ptr)
}

void ibMetaImage::UnregisterCtor(ibCtorMetaValueType* typeCtor)
{
	typeCtor->CallEvent(ibCtorObjectTypeEvent::ibCtorObjectTypeEvent_UnRegister);
	m_factoryCtors.Unregister(typeCtor);   // registry owns it → freed here; typeCtor dangles after
}

// ⭐ BY THE ID THE PAIR SPELLS. A metaobject's type is registered under `kind | metaclass | metaId` (objCtor.h):
// the kind of refType, the metaobject's metaclass — its class's id — and its metaId. So the id is built
// and looked up; this walked every type of the application instead, and was asked on every GetClassType of
// an object, a record set, a manager — every event raised. An external data tool files its object and manager
// under kinds of their own, the second probe. What is found is checked to be this metaobject's: an id names
// one within an application, and the metaobject handed in may be another application's.
ibCtorMetaValueType* ibMetaImage::FindCtor(const ibValueMetaObject* metaValue, ibCtorObjectMetaType refType) const
{
	if (metaValue == nullptr)
		return nullptr;
	const ibAppMetaId metaId = metaValue->GetAppMetaId();
	const ibClassMetaclass metaclass = clsid_metaclass(metaValue->GetClassType());
	ibCtorMetaValueType* typeCtor = m_factoryCtors.Find(make_clsid_dynamic(metaId, metatype_to_kind(refType), metaclass));
	if (typeCtor == nullptr && refType == ibCtorObjectMetaType::ibCtorObjectMetaType_Object)
		typeCtor = m_factoryCtors.Find(externalObject_to_clsid(metaId, metaclass));
	else if (typeCtor == nullptr && refType == ibCtorObjectMetaType::ibCtorObjectMetaType_Manager)
		typeCtor = m_factoryCtors.Find(externalManager_to_clsid(metaId, metaclass));
	return typeCtor != nullptr && typeCtor->GetMetaObject() == metaValue ? typeCtor : nullptr;
}

ibValue ibMetaData::CreateObject(const ibClassId& clsid, ibValue** paParams, const long lSizeArray) const
{
	const ibCtorMetaValueType* typeCtor = GetTypeCtor(clsid);

	if (typeCtor != nullptr) {

		// Owned from the moment it exists — see ibValue::CreateObject. A refusal throws, and the owner
		// lets it go.
		//
		// ⚠ WHAT THE CTOR MAKES IS THE ANSWER, WHATEVER IT IS — an object, a manager, a reference, and for a
		// characteristic the value its chart makes, which for a chart of several types is the empty value and
		// holds no object at all. `IsReference()` stood here, the old pointer's null check carried into a value
		// (2026-09-21), and it asked the wrong thing: the empty cell of a characteristic column (an account's
		// analytics) asserted in Debug and was thrown away in Release (2026-09-26, two dumps from a ledger's
		// list). Init() asks the held object, and a value that holds none has nothing to initialise.
		ibValue newObject = typeCtor->CreateObject();

		bool succes = true;
		if (lSizeArray > 0)
			succes = newObject.Init(paParams, lSizeArray);
		else
			succes = newObject.Init();

		if (!succes)
			ibBackendException::Error(_("Error initializing object '%s'"), typeCtor->GetClassName());

		// Name surface builds lazily on first GetPMethods() — no eager populate.
		return newObject;
	}

	return ibValue::CreateObject(clsid, paParams, lSizeArray);
}

void ibMetaData::RegisterCtor(ibCtorMetaValueType* typeCtor)
{
	if (typeCtor == nullptr)   // checked BEFORE the assert below dereferences it
		return;

	ibASSERT(typeCtor->GetClassType() > 0);

	{
		if (ibMetaData::IsRegisterCtor(typeCtor->GetClassType())) {
			// The register*() macros hand us a raw `new`; the raise leaves nobody to free it.
			// (ibValue's path is covered by value_register's catch — the metadata macros have none.)
			const ibString className = typeCtor->GetClassName();
			delete typeCtor;
			ibBackendException::Error(_("Object '%s' is exist"), className);
			return;
		}

		// OFF unless asked for — see the note on OES_TRACE_METAIDS in metaObject.cpp. One line per
		// registered class is a hundred lines of "as expected" before anything interesting happens.
		static const bool s_traceTypes = ibDebugTraceEnabled("OES_TRACE_TYPES");
		if (s_traceTypes)
			ibJournalInfo(ibT("metadata"), ibT("register %s -> %s"),
				typeCtor->GetClassName(), clsid_to_string(typeCtor->GetClassType()));

		ibASSERT(m_image);                 // registration happens only while open (image live)
		m_image->RegisterCtor(typeCtor);   // facade: CallEvent(Register) + register
		m_factoryCtorCountChanges++;       // factory changed → advance the invalidation version
	}
}

void ibMetaData::UnRegisterCtor(ibCtorMetaValueType*& typeCtor)
{
	if (typeCtor != nullptr && ibMetaData::IsRegisterCtor(typeCtor->GetClassType())) {

		// Behind the same gate as its twin above, and it should have been from the start: closing a
		// application unregisters every class it declared, so this was a hundred lines of "as
		// expected" at every shutdown while the REGISTER side of the same pair stayed quiet.
		static const bool s_traceTypes = ibDebugTraceEnabled("OES_TRACE_TYPES");
		if (s_traceTypes)
			ibJournalInfo(ibT("metadata"), ibT("unregister %s -> %s"),
				typeCtor->GetClassName(), clsid_to_string(typeCtor->GetClassType()));

		// Facade: CallEvent(UnRegister) + unregister. The registry owns the ctor via
		// shared_ptr, so this FREES it — null the caller's (by-ref) pointer so nobody
		// dereferences the now-dangling ctor (replaces the old wxDELETE that nulled it).
		ibASSERT(m_image);                 // unregistration happens only while open
		m_image->UnregisterCtor(typeCtor);
		m_factoryCtorCountChanges++;       // factory changed → advance the invalidation version
		typeCtor = nullptr;
	}
	else {
		// typeCtor may BE the null here — say so instead of dereferencing it to build the message.
		ibBackendException::Error(_("Object '%s' is not exist"),
			typeCtor != nullptr ? typeCtor->GetClassName() : ibString(ibT("<null>")));
	}
}

void ibMetaData::UnRegisterCtor(const ibString& className)
{
	ibCtorMetaValueType* typeCtor = GetTypeCtor(className);
	if (typeCtor == nullptr) {
		ibBackendException::Error(_("Object '%s' is not exist"), className);
		return;
	}

	UnRegisterCtor(typeCtor);
}

void ibMetaData::UnRegisterCtor(const ibClassId& clsid)
{
	ibCtorMetaValueType* typeCtor = GetTypeCtor(clsid);
	if (typeCtor == nullptr) {
		ibBackendException::Error(_("Object with id '%llu' is not exist"), clsid);
		return;
	}

	UnRegisterCtor(typeCtor);
}

void ibMetaData::InvalidateNames() const
{
	// No image ⇒ the application is closed ⇒ nothing of this metadata is registered, so there is
	// no cache to bring up to date. (IsOpen() is exactly `m_image != nullptr`.)
	if (m_image)
		m_image->InvalidateCtorNames();
	// …AND THE QUERY'S SOURCES, filed by name the same way — filed again here, at the rename: they are looked up from
	// every query's thread. Only the ctors were told, so a renamed register was refused by every query under its new
	// name and its old (2026-12-17). The factory is the one RegisterSource files into — an external report's is its host's.
	if (ibQueryableFactory* const factory = GetSourceFactory())
		factory->RebuildNames();
}

bool ibMetaData::IsRegisterCtor(const ibString& className) const
{
	if (className.IsEmpty())
		return false;
	if (m_image && m_image->HasCtor(className))
		return true;
	return ibValue::IsRegisterCtor(className);
}

bool ibMetaData::IsRegisterCtor(const ibString& className, ibCtorObjectType objectType) const
{
	if (className.IsEmpty())
		return false;
	// Names are unique within the factory, so the single name-match decides.
	const ibCtorMetaValueType* typeCtor = m_image ? m_image->FindCtor(className) : nullptr;
	if (typeCtor != nullptr && objectType == typeCtor->GetObjectTypeCtor())
		return true;
	return ibValue::IsRegisterCtor(className, objectType);
}

bool ibMetaData::IsRegisterCtor(const ibString& className, ibCtorObjectType objectType, ibCtorObjectMetaType refType) const
{
	if (className.IsEmpty())
		return false;
	const ibCtorMetaValueType* typeCtor = m_image ? m_image->FindCtor(className) : nullptr;
	if (typeCtor != nullptr
		&& ibCtorObjectType::ibCtorObjectType_object_meta_value == typeCtor->GetObjectTypeCtor()
		&& refType == typeCtor->GetMetaTypeCtor())
		return true;
	return ibValue::IsRegisterCtor(className, objectType);
}

bool ibMetaData::IsRegisterCtor(const ibClassId& clsid) const
{
	if (ibMetaData::GetTypeCtor(clsid) != nullptr)
		return true;
	return ibValue::IsRegisterCtor(clsid);
}

ibClassId ibMetaData::GetIdObjectFromString(const ibString& className) const
{
	const ibCtorMetaValueType* typeCtor = GetTypeCtor(className);
	if (typeCtor != nullptr)
		return typeCtor->GetClassType();
	return ibValue::GetIdObjectFromString(className);
}

ibString ibMetaData::GetNameObjectFromId(const ibClassId& clsid, bool upper) const
{
	const ibCtorMetaValueType* typeCtor = GetTypeCtor(clsid);
	if (typeCtor != nullptr)
		return upper ? typeCtor->GetClassName().Upper() : typeCtor->GetClassName();
	return ibValue::GetNameObjectFromId(clsid, upper);
}

ibClassId ibMetaData::GetIdObjectFromMetaId(const ibAppMetaId& metaId, ibCtorObjectMetaType refType) const
{
	// (metaId, refType) key — metadata-specific, kept linear (not the hot clsid path). A metaId not found is
	// 0: it used to fall to ibValue::GetIdByVT, whose unsigned char took the metaId's low byte, so 1024 came
	// back Undefined and 1029 Null.
	ibClassId result = 0;   // RegisterCtor guarantees GetClassType() > 0, so 0 = not-found
	if (m_image) m_image->ForEachCtor([&](const ibCtorMetaValueType* typeCtor) {
		if (result != 0) return;
		const ibValueMetaObject* metaValue = typeCtor->GetMetaObject();
		ibASSERT(metaValue);
		if (refType == typeCtor->GetMetaTypeCtor() && metaId == metaValue->GetAppMetaId())
			result = typeCtor->GetClassType();
	});

	// ⭐ …AND NOT FOUND HERE, IN THE OWNER'S, as its type ctors are (an external data tool's or report's GetTypeCtor) and
	// its objects (FindObjectByFilter): what an external's field refers to is its application's. Asked of its own image
	// only, a reference attribute's choice parameters offered no field to narrow — "this field refers to nothing" over a
	// DocumentRef (Max, 2026-11-24).
	ibMetaData* owner = nullptr;
	if (result == 0 && GetOwner(owner) && owner != nullptr && owner != this)
		return owner->GetIdObjectFromMetaId(metaId, refType);
	return result;
}

ibCtorMetaValueType* ibMetaData::GetTypeCtor(const ibString& className) const
{
	return m_image ? m_image->FindCtor(className) : nullptr;   // linear by name (see ctorRegistry.h)
}

ibCtorMetaValueType* ibMetaData::GetTypeCtor(const ibClassId& clsid) const
{
	return m_image ? m_image->FindCtor(clsid) : nullptr;       // hot — O(1)
}

ibCtorMetaValueType* ibMetaData::GetTypeCtor(const ibValueMetaObject* metaValue, ibCtorObjectMetaType refType) const
{
	return m_image ? m_image->FindCtor(metaValue, refType) : nullptr;   // the id (metaValue, refType) spells — O(1)
}

ibCtorAbstractType* ibMetaData::GetAvailableCtor(const ibString& className) const
{
	if (m_image)
		if (ibCtorMetaValueType* typeCtor = m_image->FindCtor(className))
			return typeCtor;
	return ibValue::GetAvailableCtor(className);
}

ibCtorAbstractType* ibMetaData::GetAvailableCtor(const ibClassId& clsid) const
{
	if (ibCtorMetaValueType* typeCtor = ibMetaData::GetTypeCtor(clsid))
		return typeCtor;
	return ibValue::GetAvailableCtor(clsid);
}

std::vector<ibCtorMetaValueType*> ibMetaData::GetListCtorsByType() const
{
	std::vector<ibCtorMetaValueType*> retVector;
	if (m_image) m_image->ForEachCtor([&](ibCtorMetaValueType* t) { retVector.push_back(t); });
	std::sort(retVector.begin(), retVector.end(), [](const ibCtorMetaValueType* a, const ibCtorMetaValueType* b) {
		const ibValueMetaObject* ma = a->GetMetaObject(); const ibValueMetaObject* mb = b->GetMetaObject();
		// Lexicographic strict-weak-ordering — name first, metaType as tiebreak. The
		// old `name > name && metaType > metaType` conjunction is NOT a valid ordering
		// (breaks antisymmetry/transitivity) → UB in std::sort / MSVC debug "invalid
		// comparator" assert. Direction preserved (descending).
		if (ma->GetName() != mb->GetName())
			return ma->GetName() > mb->GetName();
		return a->GetMetaTypeCtor() > b->GetMetaTypeCtor();
		}
	);

	return retVector;
}

std::vector<ibCtorMetaValueType*> ibMetaData::GetListCtorsByType(const ibClassId& clsid, ibCtorObjectMetaType refType) const
{
	std::vector<ibCtorMetaValueType*> retVector;
	// Note: clsid here is the METACLASS's id (g_metaCatalogCLSID), NOT a ctor's — shared across refType variants,
	// so it's a separate (non-unique) key kept linear. A ctor's own id carries its metaobject's metaclass
	// (clsid.h), so it is compared as bits: asking each metaobject its class went to the class registry (by its
	// C++ type) once per type of the application.
	const ibClassMetaclass metaclass = clsid_metaclass(clsid);
	if (m_image) m_image->ForEachCtor([&](ibCtorMetaValueType* t) {
		if (refType == t->GetMetaTypeCtor() && clsid_metaclass(t->GetClassType()) == metaclass)
			retVector.push_back(t);
	});
	std::sort(retVector.begin(), retVector.end(), [](const ibCtorMetaValueType* a, const ibCtorMetaValueType* b) {
		const ibValueMetaObject* ma = a->GetMetaObject(); const ibValueMetaObject* mb = b->GetMetaObject();
		// Lexicographic strict-weak-ordering (see GetListCtorsByType() above).
		if (ma->GetName() != mb->GetName())
			return ma->GetName() > mb->GetName();
		return a->GetMetaTypeCtor() > b->GetMetaTypeCtor();
		}
	);
	return retVector;
}

std::vector<ibCtorMetaValueType*> ibMetaData::GetListCtorsByType(ibCtorObjectMetaType refType) const
{
	std::vector<ibCtorMetaValueType*> retVector;
	if (m_image) m_image->ForEachCtor([&](ibCtorMetaValueType* t) {
		if (refType == t->GetMetaTypeCtor()) retVector.push_back(t);
	});
	std::sort(retVector.begin(), retVector.end(), [](const ibCtorMetaValueType* a, const ibCtorMetaValueType* b) {
		const ibValueMetaObject* ma = a->GetMetaObject(); const ibValueMetaObject* mb = b->GetMetaObject();
		// Lexicographic strict-weak-ordering (see GetListCtorsByType() above).
		if (ma->GetName() != mb->GetName())
			return ma->GetName() > mb->GetName();
		return a->GetMetaTypeCtor() > b->GetMetaTypeCtor();
		}
	);
	return retVector;
}