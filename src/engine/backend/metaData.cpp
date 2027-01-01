////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : metaData
////////////////////////////////////////////////////////////////////////////

#include "metaData.h"

#include "backend/appHost.h"                  // ibApplicationInstanceScope — the last holder works for the base
#include "backend/backend_exception.h"
#include "backend/compiler/byteCode.h"              // ibByteCode — a held row is read out into one
#include "backend/compiler/cache/byteCodeCache.h"   // ibByteCodeCache — the table ibByteCodeStorage reads and saves through
#include "backend/featureOption/featureOptionGate.h"  // ibFeatureOptionGate::Forget — the answers about a metadata let go
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/metaFormObject.h"
#include "backend/query/queryableFactory.h"                           // ibQueryableFactory::Register/Unregister — the per-application source registry
#include "backend/query/provider/database/structure/schemaSnapshot.h" // ibSchemaSnapshot — BuildSchemaSnapshot
#include "core/serialize/dataBuilder.h"                               // ibDataBuilder / ibBinaryProvider — a copied object's properties, as bytes
#include "core/memory/memoryPool.h"                                   // ibMemoryPool::Drain — a metadata's texts, let go
#include "core/memory/memoryStream.h"                                 // ibReaderMemory / ibWriterMemory — a bytecode row to and from its blob
#include "core/build.h"                                               // kApplicationFormatVersion, GetPlatformVersion — a tree's header

#include <algorithm>
#include <cwctype>
#include <mutex>   // std::unique_lock — a bytecode row kept
#include <optional>
#include <string>
#include <unordered_set>
#include <variant>   // ibByteCodeStorage's row

//**************************************************************************************************
//*                          the last holder — see MakeShared in metaData.h                         *
//**************************************************************************************************

void ibMetaData::Dispose(ibMetaData* metaData)
{
	// Working for its base while it closes, when it has one — a close asks for the base.
	std::optional<ibApplicationInstanceScope> working;
	if (ibApplicationInstance* const applicationInstance = metaData->GetApplicationInstance())
		working.emplace(applicationInstance);
	// A release never throws — it runs where the last reference drops, a destructor among them. A close that refused
	// is said, and the metadata goes regardless.
	const ibValueMetaObject* const root = metaData->GetRootMetaObject();
	const ibString name = root != nullptr ? root->GetName() : ibString();
	try {
		if (metaData->IsOpen()) {
			ibJournalInfo(ibT("metadata"), ibT("'%s' %s closed: its last holder let it go"), name,
				metaData->GetApplicationMD5());
			metaData->CloseDatabase(ibRuntimeRequest(forceCloseFlag));
		}
	}
	catch (const ibCoreException& err) {
		ibJournalWarning(ibT("metadata"), ibT("'%s' did not close: %s"), name, err.GetErrorDescription());
	}
	catch (...) {
		ibJournalWarning(ibT("metadata"), ibT("'%s' did not close"), name);
	}
	// What the gate answered of it goes with it: the next metadata made at this address is another application, and an
	// application whose digest nobody computed (a file's) would be read the answers of this one.
	ibFeatureOptionGate::Forget(metaData);
	delete metaData;
	// …AND THE TEXTS IT WAS MADE OF ARE HANDED BACK. A metadata goes in one breath — the name, the label and the help of
	// every property of every object, megabytes of small blocks — and they go to the cache of THIS thread (ibMemoryPool),
	// while the next one is loaded on whichever thread its session gets, out of new memory. A server a studio came to and
	// left kept some ten megabytes of each visit, thread after thread, past a gigabyte (2026-12-23).
	ibMemoryPool::Drain();
}

//**************************************************************************************************
//*                          copy-aware identity resolve (metaId <-> guid)                          *
//**************************************************************************************************

ibGuid ibMetaData::GuidByMetaId(const ibAppMetaId& id) const
{
	const ibValueMetaObject* meta = FindAnyObjectByFilter(id, true);
	return meta != nullptr && meta->IsAllowed() ? meta->GetCommonGuid() : ibNullGuid;
}

ibAppMetaId ibMetaData::MetaIdByGuid(const ibGuid& guid) const
{
	if (!guid.isValid())
		return ibAppMetaId();
	const ibValueMetaObject* meta = FindAnyObjectByFilter(guid, true);
	return meta != nullptr && meta->IsAllowed() ? meta->GetAppMetaId() : ibAppMetaId();
}

// The whole structure this application declares — see the header. The walk
// itself belongs to the metaobjects (ibValueMetaObject::ContributeTables descends
// its children); this only names WHERE it starts, which is the one thing every
// caller was repeating.
//
// ⭐ …THE READY CONFIGURATION'S — its root holds every package's objects, a switched-off one's too: what a switched-off
// package added stays in the schema and is only out of reach (ibFeatureOptionGate), so a switch is no DDL and a dump
// keeps its rows (Max, 2026-12-08).
ibSchemaSnapshot ibMetaData::BuildSchemaSnapshot() const
{
	ibSchemaSnapshot snapshot;
	if (const ibValueMetaObject* const rootObject = GetRootMetaObject())
		rootObject->ContributeTables(snapshot);
	return snapshot;
}

// Register the source into THIS application's OWN factory (the metaobject calls it on run: GetMetaData()->RegisterSource).
// Only metadata-backed sources register now; each application keeps its own set. No factory (closed) → no-op.
void ibMetaData::RegisterSource(ibQueryableSourceDescriptor* descriptor) const
{
	if (ibQueryableFactory* factory = GetSourceFactory())
		factory->Register(descriptor);
}

void ibMetaData::UnregisterSource(ibQueryableSourceDescriptor* descriptor) const
{
	if (ibQueryableFactory* factory = GetSourceFactory())
		factory->Unregister(descriptor);
}

//**************************************************************************************************
//*                                       ibModuleStorage                                          *
//**************************************************************************************************

bool ibModuleStorage::AddSharedModule(ibValueMetaObjectSharedModule* sharedModule)
{
	if (sharedModule == nullptr)
		return false;
	auto it = std::find(m_initModules.begin(), m_initModules.end(), sharedModule);
	if (it == m_initModules.end())
		m_initModules.emplace_back(sharedModule);
	return true;
}

bool ibModuleStorage::RenameSharedModule(ibValueMetaObjectSharedModule* /*sharedModule*/, const ibString& /*newName*/)
{
	// Descriptor name is owned by the descriptor itself; storage indexes
	// by raw pointer, so rename is a no-op. Kept on the API as a single
	// notification point — runtime mm picks up name changes on its own
	// during compile.
	return true;
}

bool ibModuleStorage::RemoveSharedModule(ibValueMetaObjectSharedModule* sharedModule)
{
	if (sharedModule == nullptr)
		return false;
	auto it = std::find(m_initModules.begin(), m_initModules.end(), sharedModule);
	if (it != m_initModules.end())
		m_initModules.erase(it);
	return true;
}

//**************************************************************************************************
//*                                    ibByteCodeStorage                                           *
//**************************************************************************************************

// ⭐ READ AS THE APPLICATION OPENS — ONCE, IN ONE STATEMENT (Max, 2026-11-16). The image that holds this is made
// when an application is run: after it was loaded, so its digest is known, and before any session compiles in it.
//
// WHAT THE BYTECODE IS COMPILED AGAINST, as one value. It is part of the row KEY, so a row saved under any
// earlier state of the application is not found at all — see byteCodeCache.h.
//
// ⚠ THE KEY IS THE APPLICATION'S DIGEST, and it stays that. Mixing the module's own text into
// it was tried on 2026-09-04 and taken back out: it patches the symptom at the reader's end,
// while the cause is a WRITER that changes metadata without going through the save the rest of
// the product goes through (Max: you change a form, you change objects, and you go PAST the
// standard save). In the Studio, editing a module and closing the document saves the metadata —
// the digest moves, the cache row retires by itself. A door that skips that has to be fixed at
// the door.
//
struct ibByteCodeStorage::ibRow {
	std::variant<ibMemoryBuffer, ibByteCodeConstPtr> m_code;
};

// An external report or data tool has no digest: a row under an empty one would outlive its file's text, and
// saving it weeds out every row of the base's application (byteCodeCache.cpp, WriteRow). It compiles when it is
// opened, and nothing is read or held for it.
ibByteCodeStorage::ibByteCodeStorage(const ibMetaData* owner)
	: m_applicationMd5(owner != nullptr ? owner->GetApplicationMD5() : ibString())
{
	if (m_applicationMd5.IsEmpty())
		return;
	for (auto& [descId, blob] : ibByteCodeCache::LoadAll(m_applicationMd5))
		m_rows[descId].m_code = std::move(blob);
}

ibByteCodeStorage::~ibByteCodeStorage() = default;   // here, where its row is whole

ibByteCodeConstPtr ibByteCodeStorage::Load(const ibGuid& descId, const ibByteCodeConstPtr& parent, const std::function<bool(ibByteCode&)>& compile)
{
	if (const ibByteCodeConstPtr held = Load(descId, parent))
		return held;

	const ibByteCodePtr made = std::make_shared<ibByteCode>();
	bool detached = false;
	{
		std::shared_lock<std::shared_mutex> lock(m_mutex);
		detached = m_detached;
	}

	// ⭐ TWO PROCESSES ON ONE BASE MEET HERE. What is not held is asked of the cache, and the cache looks in the table
	// again — another process may have saved the row since this application opened — and compiles only what is
	// not there either, under the module's key: whoever misses with it, in this process or another, stands in the
	// database until that compile has saved it, and reads it then.
	//
	// A DETACHED STORAGE asks the table nothing and saves nothing: the table is the new application's (Detach). Nor does
	// one with no digest — see the constructor.
	const bool ready = detached || m_applicationMd5.IsEmpty() ? compile(*made)
		: ibByteCodeCache::Load(*made, descId, m_applicationMd5, compile);
	if (!ready)
		return nullptr;
	made->m_parent = parent;

	// Bytecode the AOT writer rejects (a non-primitive constant pool entry like TYPE_REFFER) stays with its module and is held
	// nowhere: such a constant is a value of the session that compiled it, and the next one compiles for itself. What stands
	// on it finds it all the same, as long as the module lives.
	ibWriterMemory writer;
	if (!m_applicationMd5.IsEmpty() && made->SerializeAOT(writer))
		return Hold(descId, made);
	ibByteCode::Register(made);
	return made;
}

ibByteCodeConstPtr ibByteCodeStorage::Load(const ibGuid& descId, const ibByteCodeConstPtr& parent)
{
	ibRow row;
	{
		std::shared_lock<std::shared_mutex> lock(m_mutex);
		const auto it = m_rows.find(descId);
		if (it == m_rows.end())
			return nullptr;
		row = it->second;
	}

	if (const ibByteCodeConstPtr* const held = std::get_if<ibByteCodeConstPtr>(&row.m_code)) {
		if ((*held)->m_parent == parent)
			return *held;
		// ITS PARENT WAS MADE ANEW — recompiled since, or for a run of its own under an eval — and a unit runs a code only
		// under the very parent it names (ibProcUnit::Execute). The code is the same one, named under that parent.
		const ibByteCodePtr moved = std::make_shared<ibByteCode>(**held);
		moved->m_parent = parent;
		return Hold(descId, moved);
	}

	try {
		const ibByteCodePtr read = std::make_shared<ibByteCode>();
		ibReaderMemory reader(std::get<ibMemoryBuffer>(row.m_code));
		if (read->DeserializeAOT(reader) && read->ResolveAndVerifyDependencies()) {
			read->m_parent = parent;
			return Hold(descId, read);
		}
	}
	catch (...) { /* a blob that cannot be read has parted as well — below */ }

	// ⭐ A ROW THAT PARTED FROM WHAT IS LOADED IS MARKED HERE AND REBUILT BY WHOEVER FOUND IT (Max, 2026-11-16): a
	// dependency missing from the registry, or its version moved, and the row is stale for this run. It goes, here and
	// in the table, and the caller compiles — on the ordinary road that is the next step of Load with `compile`.
	Invalidate(descId);
	return nullptr;
}

ibByteCodeConstPtr ibByteCodeStorage::Hold(const ibGuid& descId, const ibByteCodeConstPtr& byteCode)
{
	{
		std::unique_lock<std::shared_mutex> lock(m_mutex);
		ibRow& row = m_rows[descId];
		const ibByteCodeConstPtr* const held = std::get_if<ibByteCodeConstPtr>(&row.m_code);
		if (held != nullptr && (*held)->m_parent == byteCode->m_parent)
			return *held;
		row.m_code = byteCode;
	}
	ibByteCode::Register(byteCode);
	return byteCode;
}

void ibByteCodeStorage::Invalidate(const ibGuid& descId)
{
	bool detached = false;
	{
		std::unique_lock<std::shared_mutex> lock(m_mutex);
		m_rows.erase(descId);
		detached = m_detached;
	}
	if (!detached && !m_applicationMd5.IsEmpty())
		ibByteCodeCache::Invalidate(descId);
}

// ⚠ A compile already under way when this is called still saves its row. That costs the new application one
// recompile of that module and never a wrong answer: a row is found by its key.
void ibByteCodeStorage::Detach()
{
	std::unique_lock<std::shared_mutex> lock(m_mutex);
	m_detached = true;
}

//**************************************************************************************************
//*                                    ibCompileValueCache                                         *
//**************************************************************************************************

// Out-of-line — the complete ibValueModuleManagerStudio type is available here
// (moduleManager.h fully included), so the ibValuePtr<ibValueModuleManagerStudio>
// assign/convert (a ref-counting static_cast through ibValue*) compiles. In
// metaData.h the type is only forward-visible under the moduleManager.h cycle.
ibCompileValueCache::ibCompileValueCache(ibValueModuleManagerStudio* moduleManager)
	: m_moduleManager(moduleManager)
{
}

ibValueModuleManagerStudio* ibCompileValueCache::GetModuleManager() const
{
	return m_moduleManager;
}

void ibCompileValueCache::SetModuleManager(ibValueModuleManagerStudio* moduleManager)
{
	m_moduleManager = moduleManager;
}

bool ibCompileValueCache::AddCompileModule(const ibValueMetaObject* moduleObject, ibValue* object)
{
	if (object == nullptr)
		return true;
	auto it = m_cache.find(moduleObject);
	if (it == m_cache.end()) {
		ibCompileEntry entry;
		entry.m_value = ibValuePtr<ibValue>(object);
		m_cache.emplace(moduleObject, std::move(entry));
		return true;
	}
	return false;
}

bool ibCompileValueCache::AddCompileModule(const ibValueMetaObject* moduleObject, std::function<ibValue()> builder)
{
	if (moduleObject == nullptr)
		return false;
	// Insert/replace — second registration for the same descriptor (e.g.
	// after a studio rename + re-run) overrides the prior rebuilder
	// and drops any built value so the next Find rebuilds from scratch.
	ibCompileEntry entry;
	entry.m_deferred = std::move(builder);
	m_cache.insert_or_assign(moduleObject, std::move(entry));
	return true;
}

bool ibCompileValueCache::RemoveCompileModule(const ibValueMetaObject* moduleObject)
{
	auto it = m_cache.find(moduleObject);
	if (it != m_cache.end()) {
		m_cache.erase(it);
		return true;
	}

	return false;
}

bool ibCompileValueCache::InvalidateCompileModule(const ibValueMetaObject* moduleObject, const ibValue* saved)
{
	auto it = m_cache.find(moduleObject);
	if (it == m_cache.end()) return false;

	// The VALUE STAYS in two cases, and only its names go stale:
	//
	// - No rebuilder — the entry was registered as an already-built value (a catalog / document module, a shared
	//   module's unit). It is owned by the registering side, and only a fresh AddCompileModule(meta, value) replaces it.
	//   ⭐ Its names can go stale on their own, and for such an entry that is the whole of what "this module changed"
	//   means: in the studio a module's exports are read from its TEXT (ibRuntimeModuleDataObject::ExportMethodsToHelper —
	//   there is no bytecode there), and that surface is built once and cached. Returning false here left the caller
	//   with nothing done and nothing said, so `Module.` went on offering the exports of an older edit.
	//
	// - Stored from the value the entry holds (`saved`). 🛑 EVERY COMMIT USED TO DROP IT, and the value dropped was most
	//   often the very one just saved: the form editor and an assistant's form step edit the cache's value and save it,
	//   so the next step rebuilt the whole form from the blob it had just written — four fifths of a form tool's own time
	//   (`sample` on the studio, 2026-12-04). With the frame's draws collapsed (#682), it was most of what a step cost:
	//   a form of three hundred controls, 1178 steps, 13.9 s rebuilding, 3.3 s not.
	const bool savedFromHeld = it->second.m_value && &(*it->second.m_value) == saved;
	if (!it->second.m_deferred || savedFromHeld) {
		if (!it->second.m_value)
			return false;
		it->second.m_value->InvalidateNames();
		return true;
	}

	// Drop the cached built value; rebuilder stays so the next Find
	// triggers a Construct.
	it->second.m_value = ibValuePtr<ibValue>();
	return true;
}

ibValue* ibCompileValueCache::FindCompileModuleRef(const ibValueMetaObject* moduleObject) const
{
	auto it = m_cache.find(moduleObject);
	if (it == m_cache.end())
		return nullptr;

	// Cached built value — return directly.
	if (it->second.m_value)
		return &(*it->second.m_value);

	// Pending or invalidated — try the rebuilder. mm should be ready by
	// the time the first lookup arrives; on Construct failure the cache
	// entry is dropped to avoid retrying on every subsequent lookup.
	if (!it->second.m_deferred)
		return nullptr;

	// Re-entrancy guard: Construct internally calls
	// CreateObjectForm → CreateAndBuildForm → back into FindCompileModule
	// for the same creator. Without this guard the lookup would trigger
	// another Construct on the still-empty entry and recurse forever
	// (stack-overflow on first new-form add).
	if (it->second.m_constructing)
		return nullptr;
	it->second.m_constructing = true;

	const ibValue built = it->second.m_deferred();

	// Re-find: Construct may have called Invalidate / erase along the way.
	it = m_cache.find(moduleObject);
	if (it == m_cache.end())
		return nullptr;  // cache cleared: nobody is left to hold what we built, and it goes with `built`

	it->second.m_constructing = false;
	if (!built.IsReference()) {
		m_cache.erase(it);
		return nullptr;
	}
	it->second.m_value = ibValuePtr<ibValue>(built);
	return &(*it->second.m_value);
}

//**************************************************************************************************
//*                                          ibMetaData											   *
//**************************************************************************************************

//ID's 
ibMetaId ibMetaData::GenerateNewId()
{
	// SEED ONCE, THEN COUNT. The walk still decides where the numbering starts — an application
	// just loaded must continue past its highest existing id — but it runs once per open image
	// instead of once per new object, and what it produces is a floor, not an answer.
	if (m_nextMetaId == 0) {
		const ibValueMetaObject* rootObject = GetRootMetaObject();
		ibASSERT(rootObject);
		ibMetaId id = rootObject->GetMetaId() + 1;
		DoGenerateNewId(id, rootObject);
		m_nextMetaId = id;

		// The seed is the whole question: it is the walk's answer about what the tree CURRENTLY holds,
		// and an id already given to something the walk cannot see will be handed out a second time.
	}

	// ⚠ NEVER BACKWARDS. An id whose object was deleted does NOT return to the pool, and that is the
	// whole point: the physical column is named `fld<id>`, so re-issuing an id re-issues a column
	// NAME the database may still be holding. See the note on the declaration.
	return m_nextMetaId++;
}

void ibMetaData::DoGenerateNewId(ibMetaId& id, const ibValueMetaObject* top) const
{
	for (unsigned int idx = 0; idx < top->GetChildCount(); idx++) {
		ibValueMetaObject* child = top->GetChild(idx);
		ibASSERT(child);
		ibMetaId newId = child->GetMetaId() + 1;
		if (newId > id) {
			id = newId;
		}
		DoGenerateNewId(id, child);
	}
}

ibValueMetaObject* ibMetaData::CreateMetaObject(const ibClassId& clsidIn, ibValueMetaObject* parent, bool runObject)
{
	// ⭐ AN APPLICATION THAT MAY NOT BE EDITED IS NOT EDITED — asked at the DOOR, not at the
	// command that happens to have a person behind it (Max, 2026-09-01: *"if the metadata is in
	// read mode, it should raise if something tries to change it — or at least return false"*).
	// The studio's trees each carried their own check; a tool over MCP carried none.
	if (!IsEditable())
		return nullptr;

	// ⭐ AN OBJECT COMES IN UNDER ITS OWNER, and the owner is what keeps it: the answer is borrowed from
	// the parent's child vector. Born owned (ibCtorAbstractType::CreateObject), an object with no parent
	// would have nobody left holding it by the time it was handed back.
	if (parent == nullptr)
		return nullptr;

	// ⭐⭐ THE OWNER IS ASKED WHETHER IT HOSTS THIS KIND, AND ITS ANSWER IS TAKEN. ResolveChild
	// says both things at once: WHICH variant of the kind belongs here (a tabular section's RAM
	// MD_TBL and DB-backed MD_TBLR are the same kind, and the owner remaps a pasted child to ITS
	// variant), and, by answering 0, that it hosts no such thing at all.
	//
	// 🛑 THE ZERO WAS READ TWO WAYS, and that was the whole defect (2026-09-01). Here it used to
	// mean "the owner has no opinion — build it anyway"; in ibValueMetaObject::Init, four lines of
	// FilterChild away, the same zero means "refused". So a child its owner had already declined
	// was built, attached, refused on attachment, destroyed, and the refusal came back as
	// ibBackendRuntimeException *"Error initializing object 'Dimension'"* — an exception raised for an
	// ordinary answer, journalled at exception level, and surfaced to the person as a modal warning
	// carrying a truncated number. Pasting a register's contents onto a document produced six.
	//
	// One reading now: 0 is no, and nothing is built. The check in Init stays as the guard for the
	// other creation roads — this is the door, not the only one.
	const ibClassId clsid = parent->ResolveChild(clsidIn);
	if (clsid == 0)
		return nullptr;

	ibValue* ppParams[] = { parent };
	ibValuePtr<ibValueMetaObject> newMetaObject;

	try {
		// AddChild (inside Init via ppParams[0]=parent) takes the owning reference.
		newMetaObject = ibValue::CreateObject(clsid, ppParams, 1);
	}
	catch (...) {
		return nullptr;
	}

	if (newMetaObject != nullptr) {

		ibNameRequest request;
		request.m_clsid = clsid;
		request.m_prefix = newMetaObject->GetClassName();
		newMetaObject->SetName(GetNewName(parent, request));

		//always create meta object
		bool success = newMetaObject->OnCreateMetaObject(this, runObject ? newObjectFlag : pasteObjectFlag);

		//first initialization
		if (!success || !newMetaObject->OnLoadMetaObject(this)) {
			parent->RemoveChild(newMetaObject); // the owning vector lets it go, and our holder with it
			return nullptr;
		}

		//and running initialization
		if (runObject && (!success || !newMetaObject->OnBeforeRunMetaObject(newObjectFlag))) {
			parent->RemoveChild(newMetaObject); // the owning vector lets it go, and our holder with it
			return nullptr;
		}

		Modify(true);

		if (runObject && (!success || !newMetaObject->OnAfterRunMetaObject(newObjectFlag))) {
			parent->RemoveChild(newMetaObject); // the owning vector lets it go, and our holder with it
			return nullptr;
		}

		// ⭐ THE INVALIDATION COUNTER MOVES FOR A CREATION TOO — RemoveMetaObject's twin: a source's explorer lists its
		// object's fields at the version it was built at, and a FIELD made registers nothing, so the counter stood still
		// and a form's attribute picker kept the fields it was first asked with (2026-10-19). A shell made for a paste
		// moves it as well: the paste fills it in the same call, before anything reads it.
		m_factoryCtorCountChanges++;

		// ⭐ AND EVERYONE WATCHING IS TOLD — last, after every phase that could still undo the
		// creation, because an object that did not survive its own initialisation was never
		// created. A watcher may act on this (the studio's open editors re-gather what the metadata
		// holds); none of them can refuse it.
		//
		// 🛑 …BUT ONLY WHEN THE OBJECT IS FINISHED, AND `runObject` IS WHAT SAYS SO (Max, 2026-09-01:
		// *"the cycle is broken — you have to hold the notifier until everything has run"*). `false`
		// means this object is a SHELL somebody is about to paste or load into: its name is the one
		// GetNewName just invented, its properties are the type's defaults, and every one of them is
		// about to be replaced.
		//
		// Announcing it there is what made a watcher draw a row saying `Dimension1` beside a panel
		// saying `Warehouse4`, and a default `Length 10` under a reference type — not stale drawing,
		// but an accurate picture of a half-built object. Whoever fills the shell announces it when
		// it is full: ibValueMetaObject::PasteObject does, at its end.
		if (runObject)
			MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Created, newMetaObject);
	}

	return newMetaObject;
}

ibString ibMetaData::GetNewName(ibValueMetaObject* parent, const ibNameRequest& request)
{
	const ibString currPrefix = request.m_prefix.Length() > 0 ?
		request.m_prefix : ibString(ibT("newItem"));

	// Normalise to upper case, matching stringUtils::IsSameAs's
	// case-insensitive semantics, so set lookups are exact comparisons.
	const auto toKey = [](const ibString& name) {
		return name.Upper();
	};

	// Collect the sibling names already taken by objects of this class
	// once, so each candidate is probed in O(1). The old loop rescanned
	// every child for each candidate suffix — O(children * candidates)
	// per call. FilterChild(clsid) is invariant here (every surviving
	// child has class == clsid), so it is hoisted out of the scan. The
	// object the name is for is skipped: its own entry is no collision.
	std::unordered_set<ibString> takenNames;
	if (parent != nullptr && parent->FilterChild(request.m_clsid)) {

		for (unsigned int idx = 0; idx < parent->GetChildCount(); idx++) {

			auto child = parent->GetChild(idx);
			if (request.m_metaId != 0 && child->GetMetaId() == request.m_metaId)
				continue;
			if (request.m_clsid != child->GetClassType())
				continue;
			if (child->IsDeleted())
				continue;

			takenNames.insert(toKey(child->GetName()));
		}
	}

	// forConstructor allows the bare prefix as the first candidate;
	// otherwise numbering starts at 1.
	unsigned int countRec = request.m_forConstructor ? 0 : 1;
	ibString newName = request.m_forConstructor ?
		currPrefix : ibString::Format(ibT("%s%d"), currPrefix, countRec);

	while (takenNames.contains(toKey(newName)))
		newName = ibString::Format(ibT("%s%d"), currPrefix, ++countRec);

	return newName;
}

void ibMetaData::CheckVersion(ibVersionId version, const ibString& source)
{
	// AN OLDER ONE RUNS AS IT ASKS — the platform keeps the behaviours behind it (compatibility-version.md). A newer
	// platform's is refused: run as this one's newest, it would do what its author never saw, and saved back it would be
	// written as this platform's.
	if (version > version_oes_last)
		ibBackendException::Error(_("'%s' asks to behave as the platform %s; this platform knows behaviours up to %s."),
			source, FormatVersion(version), FormatVersion(version_oes_last));
}

void ibMetaData::UpgradeFormat(unsigned int formatVersion, ibDataNode& root)
{
	// THE STEPS FROM formatVersion — the tree as an older platform wrote it, rewritten format by format as the next one
	// has it, the way the base's are (ibApplicationInstance::UpgradeFormat): a release that changes how a tree is
	// written raises kApplicationFormatVersion and puts its step in a loop here. The first format has none before it,
	// so a tree below it is one nothing brings up.
	if (formatVersion < kApplicationFormatVersion)
		ibBackendException::Error(_("No step brings an application up from format %u."), formatVersion);
	(void)root;
}

// ⭐⭐ COPY AND PASTE, AS DOORS OF THE METADATA — the pair that completes the set. Five things can
// happen to an object in an application and each is one entry point here, raising its own event:
// CreateMetaObject, RenameMetaObject, CopyMetaObject, PasteMetaObject, RemoveMetaObject (Max,
// 2026-09-01). Whoever wants to change something WITHOUT the event writes the property itself —
// that is the only way round, and it is deliberate rather than accidental.

// The payload's own shape. It travelled with the walkers and belongs beside them.
#define	headerBlock 0x002330
#define	dataBlock 0x002350
#define	childBlock 0x002370
#define	propertyBlock 0x002390

bool ibMetaData::CopyMetaObject(const ibValueMetaObject* object, ibWriterMemory& writer) const
{
	if (object == nullptr)
		return false;

	// Nothing is announced: the application did not change.

#pragma region _copy_guard_h_

	// Every node of the copied subtree is stamped with a fresh copy-guid for the duration, so a
	// form inside it writes its source hops in COPY format and the paste can re-home them. Cleared
	// on the way out, whatever happens.
	class ibControlCopyGuard {

		static void Generate(const ibValueMetaObject* copyObject) {
			for (unsigned int idx = 0; idx < copyObject->GetChildCount(); idx++)
				Generate(copyObject->GetChild(idx));
			copyObject->m_metaCopyGuid = ibNewUniqueGuid;
		}

		static void Erase(const ibValueMetaObject* copyObject) {
			for (unsigned int idx = 0; idx < copyObject->GetChildCount(); idx++)
				Erase(copyObject->GetChild(idx));
			copyObject->m_metaCopyGuid = ibNullGuid;
		}

	public:

		ibControlCopyGuard(const ibValueMetaObject* copyObject) : m_copyObject(copyObject) { Generate(m_copyObject); }
		~ibControlCopyGuard() { Erase(m_copyObject); }

	protected:
		const ibValueMetaObject* m_copyObject = nullptr;
	};

	ibControlCopyGuard controlCopyGuard(object);

#pragma endregion

	ibASSERT(object->m_metaCopyGuid.isValid());

#pragma region _copy_fill_h_

	class ibControlMemoryWriter {
	public:

		static bool CopyObject(const ibValueMetaObject* copyObject, ibWriterMemory& writer)
		{
			ibWriterMemory writerHeaderMemory;
			writerHeaderMemory.w_s32(copyObject->m_metaData->GetVersion());
			writerHeaderMemory.w_stringZ(copyObject->m_metaCopyGuid);
			// NO CLASS ID IN THE HEADER, deliberately. A paste is a MERGE BY NAME (see
			// ibPropertyObject::PasteProperty): the TARGET's class is decided by where the paste
			// lands, and the payload only supplies values for the properties the two share —
			// pasting a Document onto a Constant is a legitimate request, not a mismatch to refuse.
			// A class id here would only tempt the next reader to compare and reject.
			writer.w_chunk(headerBlock, writerHeaderMemory.pointer(), writerHeaderMemory.size());

			ibWriterMemory writerChildMemory;

			for (ibValueMetaObject* object : copyObject->m_children) {

				if (!copyObject->FilterChild(object->GetClassType()))
					continue;
				if (object->IsDeleted())
					continue;
				ibWriterMemory writerMemory;
				if (!CopyObject(object, writerMemory))
					return false;

				writerChildMemory.w_chunk(object->GetClassType(), writerMemory.pointer(), writerMemory.size());
			}

			writer.w_chunk(childBlock, writerChildMemory.pointer(), writerChildMemory.size());

			ibWriterMemory writerDataMemory;

			ibDataBuilder properties;
			if (!copyObject->CopyProperty(properties.Root()))
				return false;
			// …a block of its own: a set that names nothing is not written after it, and what looks for one goes from block to block.
			ibWriterMemory writerPropertyMemory;
			if (!properties.Save(ibBinaryProvider(), writerPropertyMemory))
				return false;
			writerDataMemory.w_chunk(propertyBlock, writerPropertyMemory.buffer());

			if (!copyObject->SaveInterface(writerDataMemory))
				return false;

			if (!copyObject->SaveRole(writerDataMemory))
				return false;

			if (!copyObject->SaveComposition(writerDataMemory) || !copyObject->SaveFeatureOptions(writerDataMemory))
				return false;

			writer.w_chunk(dataBlock, writerDataMemory.pointer(), writerDataMemory.size());
			return true;
		}
	};

#pragma endregion

	return ibControlMemoryWriter::CopyObject(object, writer);
}

ibValueMetaObject* ibMetaData::PasteMetaObject(const ibClassId& clsid,
	ibValueMetaObject* parentMetaObj, ibReaderMemory& reader)
{
	if (!IsEditable())   // see CreateMetaObject — the rule lives in the door
		return nullptr;

#pragma region _paste_fill_h_

	class ibControlMemoryReader {

		static bool PasteObject(ibValueMetaObject* pasteObject, ibReaderMemory& reader)
		{
			ibMetaData* metaData = pasteObject->GetMetaData();

			std::shared_ptr <ibReaderMemory>readerHeaderMemory(reader.open_chunk(headerBlock));

			/*const ibVersionId& version =*/ readerHeaderMemory->r_s32();
			pasteObject->m_metaGuid = ibGuid(readerHeaderMemory->r_stringZ());

			// MARK the pasted object as pasted — its paste-guid equals its own guid (the source copy-guid it was
			// created under). IsPasteMode() then holds while the tree runs, so a form re-loaded here re-homes its
			// source hops onto this NEW object via GetIdByGuid; the OUTER guard clears the mark on exit. This mirrors
			// ibControlCopyGuard on the copy side. No new flag — the existing paste-guid IS the mark.
			pasteObject->m_metaPasteGuid = pasteObject->m_metaGuid;

			// Running initialization AS A PASTE (pasteObjectFlag, NOT onlyLoadFlag): a pasted object is a NEW object,
			// so its RUN event must register its queryable source — exactly like a fresh create (newObjectFlag) does.
			// onlyLoadFlag gates the queryable registration OFF (the load-only pass), which left a copied catalog /
			// register unregistered → its source descriptor was unresolvable ("the source cannot see it"). — Max.
			if (!pasteObject->OnBeforeRunMetaObject(pasteObjectFlag))
				return false;

			if (!PasteData(pasteObject, reader))
				return false;

			if (!pasteObject->OnAfterRunMetaObject(pasteObjectFlag))
				return false;

			return PasteChildren(pasteObject, reader, metaData);
		}

		// The object's own data, read the same way by both entries below: its properties under a new name, its sections, its roles, the
		// shared attributes and the options it goes by.
		static bool PasteData(ibValueMetaObject* pasteObject, ibReaderMemory& reader)
		{
			std::shared_ptr <ibReaderMemory>readerDataMemory(reader.open_chunk(dataBlock));
			std::shared_ptr <ibReaderMemory>readerPropertyMemory(readerDataMemory != nullptr ? readerDataMemory->open_chunk(propertyBlock) : nullptr);

			ibDataBuilder properties;
			if (readerPropertyMemory == nullptr || !properties.Load(ibBinaryProvider(), *readerPropertyMemory)
				|| !pasteObject->PasteProperty(properties.Root()))
				return false;

			pasteObject->BuildNewName();
			return pasteObject->LoadInterface(*readerDataMemory) && pasteObject->LoadRole(*readerDataMemory)
				&& pasteObject->LoadComposition(*readerDataMemory) && pasteObject->LoadFeatureOptions(*readerDataMemory);
		}

		// The child block, read the same way by both entries below — it was written out twice, and
		// the two copies had begun to drift.
		static bool PasteChildren(ibValueMetaObject* pasteObject, ibReaderMemory& reader, ibMetaData* metaData)
		{
			std::shared_ptr <ibReaderMemory> readerChildMemory(reader.open_chunk(childBlock));
			if (readerChildMemory == nullptr)
				return true;

			ibReaderMemory* prevReaderMemory = nullptr;
			do {
				ibClassId clsid = 0;
				ibReaderMemory* readerMemory = readerChildMemory->open_chunk_iterator(clsid, &*prevReaderMemory);
				if (readerMemory == nullptr)
					break;
				if (clsid > 0) {
					// The shell for a CHILD — a part of a result, never one itself, which is what
					// `false` says. Nothing is announced for it.
					ibValueMetaObject* metaObject = metaData->CreateMetaObject(clsid, pasteObject, false);
					if (metaObject != nullptr) {
						if (!PasteObject(metaObject, *readerMemory)) {
							// THE PARENT ALREADY OWNS IT — AddChild took the owning reference inside
							// CreateMetaObject. wxDELETE frees the object behind the owner's back and
							// leaves the owning vector holding a dangling pointer it releases again
							// later. Same door CreateMetaObject's own failure path uses.
							pasteObject->RemoveChild(metaObject);
							return false;
						}
					}
					else {
						// The owner does not host this kind. Not a failure of the paste: a
						// cross-kind paste — a register's contents laid onto a document — keeps
						// what the two have in common and legitimately drops the rest, and the
						// owner is asked BEFORE anything is built (ibMetaData::CreateMetaObject).
						//
						// ⚠ SAID IN THE FILE, NOT TO THE PERSON. This was ibJournalWarning, and a
						// warning is echoed as wxLogWarning, which in a GUI application opens a
						// modal: six skipped children became a dialog listing six numbers, in
						// front of somebody who had only pressed Paste (Max, 2026-09-01: *"that's
						// a probe, isn't it?"*).
						//
						// ⚠ AND IT NAMED NOTHING. `(unsigned int)clsid` cuts a 64-bit kind-typed
						// id to 32 bits — throwing away the KIND byte, which is the half that
						// says WHAT it is — so the number identified nothing and matched nothing.
						// The metadata knows the name; ask it.
						ibJournalInfo(ibT("metadata"), ibT("PasteObject: '%s' is not hosted by '%s' - skipped"),
							metaData->GetNameObjectFromId(clsid).c_str(), pasteObject->GetClassName().c_str());
					}
				}
				prevReaderMemory = readerMemory;
			} while (true);

			return true;
		}

	public:

		// Recursively clear the paste marks once the whole tree is pasted, run and its forms re-homed — the mirror of
		// ibControlCopyGuard::Erase. RAII from PasteMetaObject.
		static void ErasePasteGuid(const ibValueMetaObject* pasteObject) {
			for (unsigned int idx = 0; idx < pasteObject->GetChildCount(); idx++)
				ErasePasteGuid(pasteObject->GetChild(idx));
			pasteObject->m_metaPasteGuid = ibNullGuid;
		}

		static bool PasteAndRunObject(ibValueMetaObject* pasteObject, ibReaderMemory& reader)
		{
			ibMetaData* metaData = pasteObject->GetMetaData();

			std::shared_ptr <ibReaderMemory>readerHeaderMemory(reader.open_chunk(headerBlock));

			/*const ibVersionId& version =*/ readerHeaderMemory->r_s32();
			/*pasteObject->m_metaGuid =*/ readerHeaderMemory->r_stringZ();

			// MARK the ROOT as pasted too — the SAME two-level rule the copy side already follows. On copy,
			// ibControlCopyGuard::Generate stamps the whole subtree ROOT + children, so IsCopyMode() holds and the
			// form writes its blob in COPY format (per-hop guid/kind tags). On paste, only the recursive CHILD
			// PasteObject stamps its objects; this ROOT entry did not — so a form copied AS PART OF a whole
			// metaobject (a child) re-homed fine, but a form copied DIRECTLY (a shared form, or a form within a
			// group) — which arrives HERE as the root — had IsPasteMode() == false and read its COPY-format blob as
			// RAW: the reader mis-parses the hop layout and drops the source-hop paths (and the attribute section).
			// Keep the root's OWN m_metaGuid (it is the paste TARGET's identity — the source guid read above is
			// intentionally discarded, unlike a child which adopts it); the mark only has to be valid for the whole
			// run so LoadControl routes to PasteNode, and the OUTER guard clears it on exit.
			pasteObject->m_metaPasteGuid = pasteObject->m_metaGuid;

			// Running initialization AS A PASTE (pasteObjectFlag, NOT onlyLoadFlag): a pasted object is a NEW object,
			// so its RUN event must register its queryable source — exactly like a fresh create (newObjectFlag) does.
			// onlyLoadFlag gates the queryable registration OFF (the load-only pass), which left a copied catalog /
			// register unregistered → its source descriptor was unresolvable ("the source cannot see it"). — Max.
			if (!pasteObject->OnBeforeRunMetaObject(pasteObjectFlag))
				return false;

			if (!PasteData(pasteObject, reader))
				return false;

			if (!pasteObject->OnAfterRunMetaObject(pasteObjectFlag))
				return false;

			if (!PasteChildren(pasteObject, reader, metaData))
				return false;

			return pasteObject->OnReloadMetaObject();
		}
	};

#pragma endregion

	// The shell — a PART, not a result. `false` is what says so, and nothing is announced for it:
	// its name is invented, its properties are the type's defaults and its children are not there.
	ibValueMetaObject* const pasted = CreateMetaObject(clsid, parentMetaObj, false);
	if (pasted == nullptr)
		return nullptr;

	bool filled = false;
	{
		// RAII: whatever the outcome, clear the paste marks once the whole tree is pasted, run and its forms
		// re-homed — the mirror of ibControlCopyGuard erasing the copy marks after a copy.
		struct ibControlPasteGuard {
			const ibValueMetaObject* m_pasteObject;
			~ibControlPasteGuard() { ibControlMemoryReader::ErasePasteGuid(m_pasteObject); }
		} pasteGuard{ pasted };

		filled = ibControlMemoryReader::PasteAndRunObject(pasted, reader);
	}

	if (!filled) {
		// A PASTE THAT FAILED LEAVES NOTHING BEHIND. The object was already in the application
		// before the payload was read, so a bad payload would otherwise leave it standing —
		// unshown, because nothing announced it, and saved with the application all the same.
		RemoveMetaObject(pasted, parentMetaObj);
		return nullptr;
	}

	// ⭐ AND NOW IT IS A RESULT: filled, its children grown, its name the one that was free, its
	// paste marks cleared. Said once, from here — the same stage an ordinary create ends in,
	// because the fact is the same.
	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Created, pasted);
	return pasted;
}

bool ibMetaData::RenameMetaObject(ibValueMetaObject* metaObject, const ibString& newName)
{
	if (!IsEditable())   // see CreateMetaObject — the rule lives in the door
		return false;

	// A name is unique among the siblings OF ITS KIND, and the siblings are the PARENT's to answer
	// for. (This once searched the application's top level, so nothing nested had siblings at all:
	// a document took a second tabular section `Goods`, 2026-09-15.) The search also answers with the
	// parent itself when the parent carries the name, and that is not a sibling.
	const ibValueMetaObject* parent = metaObject->GetParent();
	const ibValueMetaObject* holder = parent != nullptr
		? parent->FindObjectByFilter<ibValueMetaObject>(newName, { metaObject->GetClassType() })
		: nullptr;
	if (holder != nullptr && holder != metaObject && holder != parent)
		return false;

	// The hook runs BEFORE the name changes: it brings the rest of the application into step with
	// the name about to be taken (a shared attribute rewrites its copies, a shared module is re-keyed
	// in the module storage), and its refusal means there is no rename.
	if (!metaObject->OnRenameMetaObject(newName))
		return false;

	metaObject->SetName(newName);
	Modify(true);

	// …and the invalidation counter moves, as for a creation: a source's explorer lists its fields by name.
	m_factoryCtorCountChanges++;

	// Announced with the new name already in place — unless the object is still being built: a
	// pasted subtree is announced ONCE, at the end of the paste (Max, 2026-09-01: *"a lot of needless
	// events get generated — they must not be sent"*).
	if (!metaObject->IsPasteMode())
		MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Renamed, metaObject);
	return true;
}

bool ibMetaData::RemoveMetaObject(ibValueMetaObject* object, ibValueMetaObject* parent)
{
	if (!IsEditable())   // see CreateMetaObject — the rule lives in the door
		return false;

	// What stands on it is asked first — a refusal raises with the reason, and nothing has been closed yet.
	object->RefuseDelete();

	// Both close phases — symmetric with CreateMetaObject's Before+After run phases.
	// The before-hook carries the real teardown (RemoveCompileModule /
	// RemoveSharedModule from the compile cache + module storage); skipping it left
	// stale module registrations that later asserted on an "empty registry".
	if (!object->OnBeforeCloseMetaObject())
		return false;
	if (object->OnAfterCloseMetaObject()) {
		if (object->OnDeleteMetaObject()) {
			object->MarkAsDeleted();

			// ⭐ THE INVALIDATION COUNTER MOVES FOR ANY REMOVAL, not only for a type's. Values that name
			// objects by id refresh themselves on it — a type description drops a type whose object is gone —
			// and a field is named the same way by a choice link, but removing a FIELD unregisters nothing,
			// so the counter stood still and the link kept a row naming nothing (2026-09-24).
			m_factoryCtorCountChanges++;

			for (unsigned int idx = 0; idx < object->GetChildCount(); idx++) {
				auto child = object->GetChild(idx);
				if (!object->FilterChild(child->GetClassType()))
					continue;
				RemoveMetaObject(child, object);
			}
		}
		object->OnReloadMetaObject();
		Modify(true);

		// ⭐⭐ SAID LAST, WHEN IT IS TRUE (Max, 2026-09-01: *"you send the delete command, it marks
		// and deletes the object, the cycle runs — and THEN the notifier broadcasts that the
		// studio must reflect the change"*). The same order the create now follows.
		//
		// 🛑 IT WAS SAID FIRST, AND SO IT WAS SAID OF THINGS THAT DID NOT HAPPEN. Every early
		// return above — a close phase that refuses, a delete hook that says no — leaves the object
		// standing in the application, and the watchers had already been told it was gone: the
		// row taken away, the editors over it closed, while the object is still there and still
		// gets saved. An announcement is a fact, not an intention.
		//
		// ⚠ THE OBJECT IS STILL FINDABLE HERE, which is what makes this possible: MarkAsDeleted
		// MARKS — it does not destroy — so a watcher can still look up what it was showing OF the
		// object and take it away.
		MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Removed, object);
		return true;
	}

	return false;
}

void ibMetaData::MetaObjectStage(ibMetaDataNotifier::ibMetaStage stage, ibValueMetaObject* object)
{
	// ⭐ AN EDIT MOVES THE INVALIDATION COUNTER — as a creation, a rename and a removal do, and HERE, once the
	// value stands and the object has reloaded on it: what describes a source at a version (its explorer, the
	// types a list's columns were given) is described anew. A field's type or a journal's documents change what
	// a source offers without registering anything. Moved in Modify, which OnPropertyChanging calls, a watcher
	// told there read the explorer again before the value stood, and kept the old one (2026-11-24). A move as well:
	// the order is what a source lists its fields in, and a tree its rows.
	if (stage == ibMetaDataNotifier::ibMetaStage::Edited || stage == ibMetaDataNotifier::ibMetaStage::Moved)
		m_factoryCtorCountChanges++;
	// …and the names made of the object — its own, and of all it stands in: a catalog's references answer to its fields'.
	for (const ibValueMetaObject* named = object; named != nullptr; named = named->GetParent())
		named->InvalidateNames();
	SayToNotifiers([stage, object](ibMetaDataNotifier* watching) {
		watching->MetaObjectChanged(stage, object);
	});
}
