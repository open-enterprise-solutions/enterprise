#ifndef __METADATA_H__
#define __METADATA_H__

#include <atomic>   // std::atomic — MSVC supplied this transitively
#include <concepts>  // std::derived_from — what GetAnyArrayObject and FindAnyObjectByFilter hand back
#include <map>
#include <memory>
#include <optional>
#include <functional>
#include <shared_mutex>   // ibByteCodeStorage — its rows are read by every session's thread
#include <utility>   // std::forward — MakeShared
#include <vector>

#include "backend/moduleManager/moduleManager.h"
#include "backend/backend_form.h"      // ibFormType, ibBackendMetaDocument — what a notifier is told about
#include "backend/value_ptr.h"
#include "backend/ctorRegistry.h"
#include "backend/restructureInfo.h"   // ibRestructureInfo — per-metadata restructure ledger (member below)

///////////////////////////////////////////////////////////////////////////////
class BACKEND_API ibValueMetaObjectSharedModule;
class BACKEND_API ibValueMetaObjectModuleBase;
class BACKEND_API ibValueMetaObjectGenericData;
class BACKEND_API ibValueMetaObjectFormBase;
///////////////////////////////////////////////////////////////////////////////
class BACKEND_API ibCtorMetaValueType;
class BACKEND_API ibMetaData;
///////////////////////////////////////////////////////////////////////////////

// ⭐⭐ THE SUBSCRIPTION TO A METADATA — and it lives beside the thing it subscribes to.
//
// Max, 2026-09-01: *"ibBackendMetadataTree will be called the notifier and live in the file with
// the metadata."* It was `ibBackendMetadataTree` in a header of its own, and both halves of that
// were wrong. It is not a TREE — a tree is one of the things that can hold one, and the engine has
// no business knowing that. And it is not somewhere else — a subscription is only meaningful next
// to what it subscribes to, and putting it here is what let ibMetaData stop forward-declaring it.
//
// ⚠ THE DIRECTION IS THE WHOLE POINT. Nothing is ever READ out of a notifier: the metadata is
// changed, and everyone watching is TOLD. A host with nobody watching — a fully server-side one,
// which has no tree at all — has an empty list and loses nothing by it.
//
// ⚠ AND IT STAYS GUI-FREE. Nothing below names a window, a dialog or a wx control: a DECISION
// arrives as a std::function and an OUTCOME leaves as words. A studio answers with a dialog, an
// MCP tool answers from an argument, and neither fact is visible from in here.
class BACKEND_API ibMetaDataNotifier {
public:

	virtual ~ibMetaDataNotifier() {}

	// ⭐⭐ IS THIS THE ASSISTANT — and it is not a preference, it is what makes the assistant a PEER
	// of the person rather than a special case (Max, 2026-09-01: *"we give you the chance to fill it
	// in first and then there is no check… two notifiers register, and we need you to always get it
	// first"*).
	//
	// A create can arrive UNFINISHED — a form that does not yet know which kind it is — and the
	// studio's answer to that is to ASK: a modal wizard, right for a click, impossible for a tool.
	// Whoever FILLS the gap must be told before whoever would ASK about it. So the assistant answers
	// from its arguments, and by the time the tree hears the same stage the form already knows what
	// it is and there is nothing left to ask.
	//
	// 🛑 THE ALTERNATIVE WAS A SOURCE CHECK — an id on the broadcast, or a flag saying "a tool is
	// acting", tested by everything that would open a dialog. Built and taken out within the hour:
	// it makes every asking site carry a question about who called it, forever, and the sixty-first
	// site forgets to. Being told in the right ORDER removes the question instead of answering it.
	virtual bool IsAssistant() const { return false; }

	// =========================================================================================
	//  1. THE TWO SIGNALS — said outward, answered by nobody
	// =========================================================================================
	//
	// ⚠ THE DIRECTION IS THE WHOLE POINT, and these two are it. Nothing is READ out of a notifier:
	// the metadata changed, and everyone watching is TOLD. The last method that returned an answer
	// the engine then acted on was `SelectFormType` — *"which kind of form is this?"*, asked in the
	// middle of creating a form, with the create refused if the person closed the dialog. That is the
	// engine reaching into a viewer for a decision, and it could not run where there is none.
	//
	// 🛑 AND NOTHING CARRIES STATE EITHER. `Modify(bool)` and `SetReadOnly(bool)` were here and are
	// not (Max, 2026-09-01: *"we set the flag and the notifier broadcasts — I do not know that there
	// is any point"*): both handed a watcher a COPY of state the metadata already keeps, and a copy
	// has a moment of being wrong. A watcher is told THAT it changed and reads WHAT it is -
	// `IsModified()`, `IsEditable()`, right there on the object that is the authority for them.

	// ⭐⭐ THE APPLICATION IS NO LONGER WHAT YOU LAST READ — the coarse one.
	//
	// ibMetaData says it from Modify(), which every door that changes anything already ends in. So
	// the engine never reaches for a viewer: whoever is watching put itself on the list.
	//
	// 🛑 THREE SIGNALS WERE TRIED FIRST and removed the same day: created / renamed / removed, each
	// carrying the object. That made the ENGINE describe an edit to something whose whole job is to
	// re-read, and it tied "something changed" to "a studio exists". A watcher knows how to refresh
	// itself; the only thing it cannot know is WHEN, and that is all this says.
	//
	// ⚠ BOTH DIRECTIONS COME THROUGH IT. A save resets the modified flag without changing a row,
	// and a watcher's chrome has to follow — so `Modify(false)` is as much a change as `true`.
	//
	// ⚠ It arrives on the thread that made the change. A watcher with a window marshals to its own
	// thread — the engine does not, because it does not know there is a window.
	virtual void MetaDataChanged() {}

	// ⭐⭐ ONE SIGNAL WITH A STAGE, not a verb per occasion — the fine one.
	//
	// A metaobject already passes through named stages of its own — OnCreate / OnLoad / OnSave /
	// OnBeforeRun / OnAfterRun / OnBeforeClose / OnAfterClose / OnDelete / OnRename / OnReload — and a
	// watcher wants exactly those. Giving the notifier one method per occasion produced three in a
	// morning and would have produced ten; Max, 2026-09-01: *"just move this whole pair over there,
	// and then all the events collapse by themselves."*
	//
	// So the stage is an ARGUMENT. Everything a watcher used to be told through a verb of its own
	// arrives here, and adding a stage to the platform adds nothing to this class.
	//
	// ⭐ THE ENGINE STATES A FACT AND 🛑S. What a watcher does with it is its own: the studio's
	// tree asks a person which kind a new form is and writes the answer in, closes the editors of an
	// object that is going away, re-reads itself when the shape changed. None of that can refuse the
	// stage — by the time this arrives the thing has already happened.
	//
	// ⭐ THE PAIRS ARE THE POINT. A container is read in and eventually let go; it is brought to
	// life and eventually torn down; an object is made and eventually removed. A stage with no
	// opposite is usually one that was noticed rather than designed.
	//
	//     Loaded  ↔ Closed      the tree exists / the tree is going
	//     Run     ↔ Closed      it is alive (modules registered, types available)
	//     Created ↔ Removed     one object
	//     Saved                   written out — no opposite, and correctly so
	//     Renamed / Edited        edits to something that already exists
	enum class ibMetaStage {
		// ⭐⭐ CREATED IS THE RESULT — one object, finished, said once (Max, 2026-09-01: *"Created
		// IS the result, do not reinvent the wheel"*). Not the moment the shell appears: the moment
		// every phase has run, every child has grown and the name is the one that was actually free.
		//
		// ⚠ THE CHILDREN INSIDE IT DO NOT SPEAK. A paste grows a whole subtree, and each node of it
		// is made with `runObject == false` — the flag that already says *this is not a result, it
		// is a part of one* — so none of them announce (Max: *"the children inside must not clog
		// the channel saying they were created — nobody can see them anyway"*). One object asked
		// for, one announcement, and a watcher may act on it fully: draw the row, take the person
		// to it, read its properties.
		Created,

		Loaded,      // read in from a file or the database
		Run,         // …and brought to life — every ctor registered, every reference resolved
		Saved,
		Renamed,     // the name is already the new one
		Removed,     // …and it is gone: said LAST, when the teardown ran and nothing refused it
		Closed,      // the whole container is going — sent BEFORE the teardown, for the same reason
		Edited,      // a property on it was written — the fine-grained one
		Moved,       // it changed its place among its siblings: the ORDER changed, not what anything holds

		// STAR2 A RESTRUCTURE IS THE ONE THING SOMEBODY ELSE CAN START UNDER YOU. Max, 2026-09-01:
		// *"the one who calls has the exclusive right to SEE the changes; everyone else is just sent
		// a notification that something is happening — you do not need it for yourself, because you
		// know you started it, but you do need to know when someone started it besides you."*
		//
		// So the ledger goes to the CALLER, through `decide` (metadataApplication.h), and these two
		// go to everyone: a studio learns the assistant applied, the assistant learns the person
		// at the keyboard did. The initiator hears its own and ignores them, which costs nothing.
		Applying,    // the database is being restructured — do not read it until one of the next two
		Applied,     // …and it now runs this application
		// …and it does not. TWO OCCASIONS, and they are the same fact from either end: an APPLY that
		// declined, refused or threw (the transaction was rolled back), and a deliberate ROLLBACK —
		// the application taken back from the database on purpose. Either way what is in memory
		// after it is the database's copy and not what the person had been editing, so a watcher
		// holding anything of the old one is holding freed memory.
		Reverted,
	};

	virtual void MetaObjectChanged(ibMetaStage stage, class ibValueMetaObject* object) {}

	// =========================================================================================
	//  2. THE TWO MODAL EDITORS — the named remainder
	// =========================================================================================
	//
	// ⚠ THEY ARE HERE BECAUSE WHAT THEY OPEN IS NOT A METAOBJECT. Everything else a metaobject
	// offers to open is named by an ibMetaMenuItem and opened by whoever has the windows — "open
	// object module" needs no verb because a module IS a metaobject. Predefined values and the start
	// page are surfaces with no identity of their own, so there is nothing for an item to carry and a
	// verb is what is left.
	//
	// Giving them an identity is a metatype decision, not a refactor. Until it is made, these two
	// stay — and they are the whole reason this section is not empty.

#pragma region __predefined_values_h__
	virtual void EditPredefinedValues(class ibValueMetaObjectRecordDataHierarchyMutableRef* obj) {}
#pragma endregion

#pragma region __home_page_h__
	virtual void EditHomePage(class ibValueMetaObjectApplication* obj) {}
#pragma endregion
};

///////////////////////////////////////////////////////////////////////////////

// Module-storage skeleton — list of shared-module descriptors that
// belong to the metadata. Studio-mutation API (Add/Rename/Remove) +
// read-only iteration for runtime mm. One instance per metadata; held
// by value on ibMetaData so the accessor never returns nullptr (empty
// storage is the default for metadata kinds without init modules).
class BACKEND_API ibModuleStorage {
public:
	bool AddSharedModule(ibValueMetaObjectSharedModule* sharedModule);
	bool RenameSharedModule(ibValueMetaObjectSharedModule* sharedModule, const ibString& newName);
	bool RemoveSharedModule(ibValueMetaObjectSharedModule* sharedModule);

	// Drop every registration — used on the RunDatabase bail-out path, where
	// some shared modules already registered (in OnBeforeRunMetaObject) before the
	// failure, CloseDatabase won't run (IsOpen() stays false), and the next
	// load rebuilds the metaobject tree out from under these raw pointers.
	void Clear() { m_initModules.clear(); }

	const std::vector<ibValueMetaObjectSharedModule*>& GetCompileModules() const { return m_initModules; }

private:
	std::vector<ibValueMetaObjectSharedModule*> m_initModules;
};

///////////////////////////////////////////////////////////////////////////////

// ⭐ Bytecode storage — the compiled bytecode of the application, held in memory (Max, 2026-11-16). One
// instance per open application, on its image beside the module storage. It reads the application's rows of
// the AOT cache as the application opens — one statement — and every module of every session takes its code
// from here: a module knows of no table, no key and no lock. The table is ibByteCodeCache's
// (compiler/cache/byteCodeCache.h), the interface every row is read and saved through; this holds what was read
// and decides what is taken, what is rebuilt and what stays off the table.
//
// Before it a module read its own row every time it was compiled, and a session compiles its root and some
// fifteen shared modules as it comes up — an HTTP request being a session (docs/private/load-million-rows.md § 13).
//
// TWO PROCESSES ON ONE BASE meet in the table. A module this one does not hold is looked for there again before
// it is compiled, and compiled under the module's key — once, whoever else asks meanwhile (ibByteCodeCache::Load
// with `compile`). What it does hold it does not look for there again: its rows fit one another, which is all
// the dependency check asks.
class BACKEND_API ibByteCodeStorage {
public:
	// Reads the rows of `owner`'s application. An owner with no digest — an external report or data tool —
	// has none, and nothing is held for it.
	explicit ibByteCodeStorage(const ibMetaData* owner);

	// The module's bytecode: what is held, else what the cache gives — read from the table, or made by `compile` and
	// saved — and held from then on. `outBc` comes back whole except for m_parent, which the caller wires up.
	// false — `compile` failed.
	bool Load(struct ibByteCode& outBc, const ibGuid& descId, const std::function<bool(ibByteCode&)>& compile);

	// What is held, and nothing more: false is a miss. What the caller then compiles is neither saved nor held
	// (a compile under an eval, moduleInfo.cpp).
	bool Load(struct ibByteCode& outBc, const ibGuid& descId);

	// The row goes, here and in the table: the module's text moved under its bytecode, or the row no longer fits
	// what is loaded.
	void Invalidate(const ibGuid& descId);

	// The application was replaced: the table is the new one's from here on. What this one's sessions still
	// compile is held here and saved nowhere — the table holds one row a module, and theirs would take the new
	// application's.
	void Detach();

private:
	// The owner's digest (ibMetaData::GetApplicationMD5) — what the cache is asked under. Empty — nothing is held.
	const ibString m_applicationMd5;
	// The two below: readers together, a row kept or the mark set alone. Held for the lookup, never across a
	// compile or a statement.
	std::shared_mutex m_mutex;
	// The rows by descriptor, as the blobs they were saved as: those read as the application opened, then each
	// one a miss made.
	std::map<ibGuid, class ibMemoryBuffer> m_rows;
	// Detach was called.
	bool m_detached = false;
};

///////////////////////////////////////////////////////////////////////////////

// ibDeferredForm (the lazy form-construction marker stored in the compile-value cache) now lives in
// metaFormObject.h — it is only used there, and its constructor reads IsPasteMode off the complete form type.

///////////////////////////////////////////////////////////////////////////////

// Compile-value cache — stores compiled ibValue pointers for studio's
// intellisense / metadata-property previews. Created only on metadata
// applications that support studio editing (ibMetaDataApplicationStorage);
// runtime applications leave m_compileCache nullptr → callsites use
// `if (auto* cc = metaData->GetCompileCache())` instead of StudioMode().
//
// Two AddCompileModule overloads share storage:
//   - (meta, ibValue*)        — caller already has the compiled value
//                               (catalog/document/register/manager modules).
//                               Stored as immediate; Find returns directly.
//   - (meta, ibDeferredForm)  — caller can't build eagerly (forms whose
//                               compile module needs the session's root
//                               mm ready). Stored with a rebuilder
//                               descriptor; Find lazily Constructs on
//                               first lookup and caches the result while
//                               keeping the rebuilder alive for later
//                               invalidations.
//
// FindCompileModuleRef is const but mutates the cache via mutable storage —
// lazy materialization replaces deferred entries with built ibValue without
// changing the API contract for callers.
class BACKEND_API ibCompileValueCache {
public:
	// Studio-own module manager (the pre-session-split application-level mm the
	// Studio lost when runtime moved into per-session ibSession::m_root). Held
	// here so the editor reads shared-module units + named context from a manager
	// that tracks the CURRENT studio state, decoupled from the runtime session's
	// CreateMainModule timing. Owned by this cache. See project_common_module_designer_cache.
	explicit ibCompileValueCache(ibValueModuleManagerStudio* moduleManager = nullptr);

	// Out-of-line (metadata.cpp): the ibValuePtr<ibValueModuleManagerStudio>
	// assign/convert needs the COMPLETE studio type for its ref-count static_cast.
	ibValueModuleManagerStudio* GetModuleManager() const;
	// Rebind the studio manager — driven by RunDatabase (fresh metaobject) /
	// CloseDatabase (nullptr). The manager binds to the current root metaobject;
	// holding one across an application reload would dangle (the old metaobject is freed).
	void SetModuleManager(ibValueModuleManagerStudio* moduleManager);

	bool AddCompileModule(const ibValueMetaObject* moduleObject, ibValue* object);
	// Generalized deferred: the builder is Constructed lazily on first lookup.
	// Forms wrap ibDeferredForm (needs the session root mm compiled). Shared
	// modules no longer use this path — they register into the studio-mgr
	// directly via RuntimeRegisterSharedModule (see project_common_module_designer_cache).
	// insert_or_assign semantics (a re-run replaces the prior builder + drops
	// the built value). The builder answers with the OWNER of what it built — a data object's
	// creator does (born owned: its module runs inside the build).
	bool AddCompileModule(const ibValueMetaObject* moduleObject, std::function<ibValue()> builder);
	bool RemoveCompileModule(const ibValueMetaObject* moduleObject);

	// The module changed. A deferred entry (a form) drops its built value, so the next Find rebuilds it through the
	// stored rebuilder; an entry registered as a built value (a module) keeps it and only its names go stale. `saved` —
	// the value the module was stored from: the form editor and an assistant's form step both edit the value this cache
	// lent them (FindCompileModule), and saved from it, the entry already holds what was stored, so it too stays and only
	// its names go stale. False for an unknown descriptor.
	bool InvalidateCompileModule(const ibValueMetaObject* moduleObject, const ibValue* saved = nullptr);

	ibValue* FindCompileModuleRef(const ibValueMetaObject* moduleObject) const;

	template <class T>
	bool FindCompileModule(const ibValueMetaObject* moduleObject, T*& objValue) const {
		objValue = dynamic_cast<T*>(FindCompileModuleRef(moduleObject));
		return objValue != nullptr;
	}

private:
	struct ibCompileEntry {
		ibValuePtr<ibValue>           m_value;     // built value; null if pending or invalidated
		std::function<ibValue()>      m_deferred;  // rebuilder; set for lazy entries (forms / shared modules)
		bool                          m_constructing = false; // recursion guard for FindCompileModuleRef
	};
	mutable std::map<const ibValueMetaObject*, ibCompileEntry> m_cache;

	// Studio-own module manager — owning handle (ibValuePtr: IncrRef on bind,
	// DecrRef on cache destruction). Null until ibMetaDataApplicationStorage
	// wires one in. Studio-only type: holds its OWN shared-module registry with
	// compiled lightweight units, independent of the runtime managers.
	ibValuePtr<ibValueModuleManagerStudio> m_moduleManager;
};

///////////////////////////////////////////////////////////////////////////////

// Runtime-image — aggregates everything that "opening" a metadata fills and
// "closing" discards: the metadata-defined type-ctor factory, the shared-module
// skeleton, and the (studio-only) compile cache. Held by shared_ptr on ibMetaData
// (m_image): its PRESENCE is the open state — a run builds it (LoadGuard) and keeps
// it on success or drops it on failure ("the load never happened"); close tears the
// registered objects down per-node, then drops it. The registry OWNS its ctors via
// shared_ptr, so dropping the image frees them — no manual cleanup. Non-copyable /
// non-movable: lifetime is managed only through the shared_ptr.
//
// m_factoryCtorCountChanges (the monotonic invalidation counter) deliberately stays
// OUTSIDE the image, on ibMetaData — dropping the image must not reset it.
class ibQueryableFactory;         // per-application source factory lives on the snapshot (forward-decl: unique_ptr member)
class ibMetaQueryableFactory;     // the concrete per-application factory (own registry → global fallback), allocated out of line

class BACKEND_API ibMetaImage {
public:
	// The image builds its OWN studio infrastructure on construction (out of line —
	// see metadataFactory.cpp): it asks the owner metadata for its studio cache via
	// CreateStudioCache() (the compile-value cache WITH its module-manager attached;
	// nullptr for runtime / non-studio kinds). So each metadata kind decides its own
	// studio setup; the caller (LoadGuard) never pokes the image's internals.
	// owner==nullptr ⇒ a bare image (the ctor-factory + module skeleton fill during the
	// run cascade, not here).
	explicit ibMetaImage(ibMetaData* owner = nullptr);
	// Dtor is OUT OF LINE (metadataFactory.cpp): m_sourceFactory is a unique_ptr to a forward-declared
	// ibQueryableFactory, so its deleter needs the complete type there, not in this header. m_factoryCtors
	// (ibCtorRegistry) frees its ctors via type-erased shared_ptr deleters; module storage is non-owning; the
	// compile cache + source factory are unique_ptrs (free themselves).
	~ibMetaImage();
	// Managed only through shared_ptr (install / swap) — never copied or moved.
	ibMetaImage(const ibMetaImage&) = delete;
	ibMetaImage& operator=(const ibMetaImage&) = delete;
	ibMetaImage(ibMetaImage&&) = delete;
	ibMetaImage& operator=(ibMetaImage&&) = delete;

	// --- ctor-factory facade ---
	// The operations on m_factoryCtors, exposed as image methods so ibMetaData (and its
	// DataTool / Report subclasses) call `m_image->X` (guarding m_image for the
	// closed state) instead of reaching into m_factoryCtors directly. Register/Unregister
	// Ctor pair the ctor's lifecycle event with the registry mutation; the registry owns
	// the ctor via shared_ptr (UnregisterCtor frees it). RegisterCtor / UnregisterCtor /
	// FindCtor(metaValue) deref ibCtorMetaValueType, so they're defined out of line in
	// metadataFactory.cpp (complete type via objCtor.h). The clsid/name lookups and
	// ForEachCtor only move pointers, so they stay inline here.
	void RegisterCtor(ibCtorMetaValueType* typeCtor);     // CallEvent(Register)   + register (takes ownership)
	void UnregisterCtor(ibCtorMetaValueType* typeCtor);   // CallEvent(UnRegister) + unregister (frees it)
	ibCtorMetaValueType* FindCtor(const ibValueMetaObject* metaValue, ibCtorObjectMetaType refType) const;

	// One template per single-key lookup — the registry resolves the key overload
	// (clsid O(1) / type_info O(1) / name linear), so clsid / wxString / std::type_info
	// all go through one method instead of an overload per key. (Distinct arity from the
	// two-arg (metaValue, refType) overload above — no ambiguity.)
	template <typename Key> ibCtorMetaValueType* FindCtor(const Key& key) const { return m_factoryCtors.Find(key); }
	template <typename Key> bool                 HasCtor(const Key& key)  const { return m_factoryCtors.Find(key) != nullptr; }
	template <std::invocable<ibCtorMetaValueType*> Fn>
	void ForEachCtor(Fn&& fn) const { m_factoryCtors.ForEach(std::forward<Fn>(fn)); }

	// A METAOBJECT WAS RENAMED — the names its ctors compute have changed. This registry is the
	// one that holds them (the global value factory holds the STATIC types, whose names never
	// move), so the staleness belongs here. Nothing is rebuilt now: the next lookup by name does
	// it, once, however many objects were renamed.
	void InvalidateCtorNames() const { m_factoryCtors.InvalidateNames(); }

	// Module-storage + compile-cache accessors. ibMetaData exposes these as a facade
	// (GetModuleStorage / GetCompileCache), null-checking the image for the closed
	// state; on a live image module storage is always valid, the compile cache nullptr
	// unless the metadata's CreateCompileCache() made one (studio kinds).
	ibModuleStorage*       ModuleStorage()       { return &m_moduleStorage; }
	const ibModuleStorage* ModuleStorage() const { return &m_moduleStorage; }
	ibCompileValueCache*   CompileCache()  const { return m_compileCache.get(); }

	// This application's OWN source factory (metadata-backed queryables register here; resolve descends to the global
	// factory on a miss). Allocated in the image ctor. The base ptr is enough for callers (they use the virtual
	// Resolve*). See ibMetaData::GetSourceFactory facade.
	ibQueryableFactory*    SourceFactory() const { return m_sourceFactory.get(); }

	// This application's bytecode, read as it opens — where every module of every session takes its compiled code
	// from. Null on a studio's own copy (it runs none) and on a bare image. See ibMetaData::GetByteCodeStorage facade.
	ibByteCodeStorage*     ByteCodeStorage() const { return m_byteCodeStorage.get(); }

private:

	// clsid O(1); name / (metaValue,refType) linear (see ctorRegistry.h). type_info
	// index stays empty (ibCtorMetaValueType has no concrete typeid — metaobjects
	// self-id via their own GetClassType() override, not typeid).
	ibCtorRegistry<ibCtorMetaValueType>  m_factoryCtors;
	// Shared-module skeleton — populated by descriptor's OnBeforeRunMetaObject
	// during RunDatabase. Empty for metadata kinds without init modules.
	ibModuleStorage                      m_moduleStorage;
	// Compile-value cache — studio-only. Allocated by ibMetaDataApplicationStorage's
	// ctor (and the external data tool / report ctors); nullptr on runtime applications.
	std::unique_ptr<ibCompileValueCache> m_compileCache;
	// Per-application source factory (ibMetaQueryableFactory) — this snapshot's OWN metadata-backed queryable descriptors;
	// resolve descends to the global factory on a miss. Allocated in the image ctor (out of line).
	std::unique_ptr<ibQueryableFactory> m_sourceFactory;
	// The application's bytecode held in memory — the rows of sys_bytecode_cache read in one statement as the
	// application opens. Allocated in the image ctor, for an application that runs; nullptr on a studio's copy.
	std::unique_ptr<ibByteCodeStorage>  m_byteCodeStorage;
};

///////////////////////////////////////////////////////////////////////////////

// What ibMetaData::GetNewName is asked with, held by value — the parent it is asked under goes beside it,
// as it does to CreateMetaObject and PasteMetaObject.
struct ibNameRequest {

	// The kind whose names are compared.
	ibClassId m_clsid = 0;

	// The name's stem; empty = "newItem".
	ibString m_prefix;

	// The bare prefix is the first candidate; otherwise numbering starts at 1.
	bool m_forConstructor = false;

	// Whom the name is for: its own entry under the parent is no collision (BuildNewName keeps an
	// object's name through a paste or a merge while nobody else carries it). 0 — nobody.
	ibMetaId m_metaId = 0;
};

///////////////////////////////////////////////////////////////////////////////

// ⭐ EVERY METADATA IS HELD BY A shared_ptr (Max, 2026-10-06: *"implement shared_from_this in the metadata, and hold
// the reference properly, as a shared_ptr — all the metadata"*): an application, an external report or data
// tool, an application file, both sides of a comparison. It is handed around as a plain pointer; whoever
// works in it holds `shared_from_this()` for as long as it works — a session, a document, a tree, an external
// object — and it goes with the last of them.
class BACKEND_API ibMetaData : public std::enable_shared_from_this<ibMetaData> {
	void DoGenerateNewId(ibMetaId& id, const ibValueMetaObject* top) const;

	// The next id to hand out — see GenerateNewId. 0 = not seeded yet (the first call walks the tree
	// once); reset to 0 whenever a new image is built, because a different application numbers
	// from its own tree. Minting one is a write, so GenerateNewId is not const: every caller holds the
	// metadata it adds an object to.
	ibMetaId m_nextMetaId = 0;
public:

	ibMetaData() :
		m_metaModify(false) {
	}

	virtual ~ibMetaData() {}

	// ⭐ HOW A METADATA IS MADE — std::make_shared's twin, with one difference: its last holder closes what is still
	// open before it goes (Dispose), on their own thread, working for its base meanwhile.
	template <std::derived_from<ibMetaData> T, class... Args>
	static std::shared_ptr<T> MakeShared(Args&&... args) {
		return std::shared_ptr<T>(new T(std::forward<Args>(args)...), &ibMetaData::Dispose);
	}

	// The base it belongs to — an application's (ibMetaDataApplicationBase); an external report or data tool
	// and an application read from a file belong to none.
	virtual class ibApplicationInstance* GetApplicationInstance() const { return nullptr; }

private:
	static void Dispose(ibMetaData* metaData);
public:

	// Module-storage skeleton — list of shared-module descriptors that
	// runtime mm reads in CreateMainModule to spawn its own instances.
	// Always non-null (empty for metadata kinds without init modules,
	// e.g. external data tool / report).
	// Facade over the image; null when closed (no image) — callers touch module
	// storage only while open (run / close cascades, runtime mm bring-up).
	ibModuleStorage* GetModuleStorage() { return m_image ? m_image->ModuleStorage() : nullptr; }
	const ibModuleStorage* GetModuleStorage() const { return m_image ? m_image->ModuleStorage() : nullptr; }

	// Compile-value cache — studio-only storage of compiled ibValue
	// pointers used by intellisense / metadata-property previews. Created
	// only on metadata applications that support studio editing
	// (ibMetaDataApplicationStorage's ctor allocates it). Runtime-only
	// applications leave it nullptr — callers gate by null-check
	// (`if (auto* cc = metaData->GetCompileCache())`) instead of querying
	// appData->StudioMode().
	ibCompileValueCache* GetCompileCache() const { return m_image ? m_image->CompileCache() : nullptr; }

	// This application's bytecode storage (on the image; null when closed, and on a studio's own copy) — where a
	// module takes its compiled code from (ibRuntimeModuleDataObject::Compile). It goes with the image: sessions that
	// keep a replaced application keep its storage with it.
	ibByteCodeStorage* GetByteCodeStorage() const { return m_image ? m_image->ByteCodeStorage() : nullptr; }

	// This application's OWN source factory (on the snapshot; null when closed). ONLY metadata-backed sources register here
	// now — the global (application-data) factory is empty and is a FUTURE plugin seam (the per-application factory descends
	// to it on a resolve miss). Every entry goes THROUGH metadata: registration via RegisterSource below, resolve via
	// this factory. Callers get the factory from the metadata they run on behalf of — never appData / active metadata.
	//
	// ⭐⭐ AN EXTERNAL REPORT READS ITS HOST'S TABLES. Its own container holds only what IT declares — its
	// attributes, its forms, its composers — and never a catalog or a register, so its factory is empty and
	// a query written there would be offered nothing to read (Max, 2026-08-23: "it stopped seeing the
	// tables"). Whose tables those are is a question the container already answers — GetOwner, which an
	// external report / data tool overrides and an application leaves as "nobody, I am the top".
	// Asked here, so every caller of this factory gets the same answer: the query constructor, the
	// composer's by-name FROM, a dynamic list inside an external data tool.
	class ibQueryableFactory* GetSourceFactory() const {
		ibMetaData* owner = nullptr;
		if (GetOwner(owner) && owner != nullptr && owner != this)
			return owner->GetSourceFactory();
		return m_image ? m_image->SourceFactory() : nullptr;
	}

	// Register / unregister a metadata-backed source descriptor into THIS application's OWN factory. The metaobject calls it
	// on run / close (GetMetaData()->RegisterSource(&m_queryable)) — each application keeps its own set of queryables. Out
	// of line (metaData.cpp): keeps ibQueryableFactory out of the metaobject TUs. const — the factory, not the metadata,
	// is mutated (the metadata is a stable identity; its snapshot holds the mutable registry).
	void RegisterSource(class ibQueryableSourceDescriptor* descriptor) const;
	void UnregisterSource(class ibQueryableSourceDescriptor* descriptor) const;

	// Factory for this metadata kind's studio infrastructure — called by the image
	// ctor, which takes ownership (no bool flag on the metadata). Base returns none
	// (runtime / non-studio kinds); the studio kinds override to build the
	// compile-value cache WITH its module-manager already attached (Storage always;
	// external data tool / report in studio mode — manager bound to the root metaobject /
	// object module). One method ⇒ each kind's whole studio setup lives in one place.
	virtual std::unique_ptr<ibCompileValueCache> CreateStudioCache() { return nullptr; }

	// Open state — single source of truth, lives in the open-image (see ibMetaImage).
	// One flag for File / DataTool / Report, each of which once kept its own; a
	// metadata that never opens just keeps the default false.
	virtual bool IsOpen() const { return m_image != nullptr; }

	// (The restructure ledger lives on ibMetaDataApplicationBase, not here — only an APPLICATION
	//  restructures; an external data-tool / report metadata never does. Reach it through the static
	//  ibMetaDataApplicationBase::GetRestructureInfo(), which pulls the ACTIVE application's ledger.)

	virtual bool IsModified() const { return m_metaModify; }

	// ⭐⭐ THE ONE BROADCAST. Every door that changes the application already ends here —
	// CreateMetaObject, RenameMetaObject, RemoveMetaObject, every property write — so this is where
	// "it is no longer what you last read" is known, and it is said to EVERY watcher rather than to
	// a tree the engine had to know about.
	// ⚠ BOTH DIRECTIONS SAY THE SAME THING — *it is not what you last read*. A save resets the flag
	// and a watcher's chrome has to follow, so `false` is as much a change as `true`; what the flag
	// now IS gets asked (IsModified), never carried.
	virtual void Modify(bool modify = true) {

		m_metaModify = modify;

		// ⭐⭐ THE SAME MECHANISM THAT WAS IN THE STUDIO'S CAPTION, MOVED TO WHERE THE STATE IS.
		// It worked; what was wrong was WHERE IT LIVED — a file-static in one window, so the answer
		// belonged to a process rather than to an application, one copy shared by every frame and
		// every application opened in turn, and nothing else could ask for it.
		//
		// ⚠ THE ORDER IS THE MECHANISM. The fact is taken from the latch AS IT STANDS, and only then
		// is the latch moved — so a report is judged by the state that was true when it arrived.
		// Computing it lazily instead (`IsEdited()` reading both flags on demand) looks equivalent
		// and is not: it reads the latch AFTER the move, which quietly undid the re-arm below and
		// left the mark on for ever after a save (2026-09-05, with the button in front of Max).
		// This is the twin that was in the frame as `s_modified`, and dropping it as "a copy of
		// what IsModified() already says" was wrong: it is a SNAPSHOT, not a copy.
		m_metaEdited = m_metaSetModify && modify;

		// The first report is the LOAD stating what was read; every one after it is an edit.
		//
		// ⚠ AND THAT IS ONLY HALF THE RULE. A SAVE also has to re-arm it, because a save reports
		// `false` and then `true` — and without the re-arm that trailing `true` is heard as an edit
		// and the mark never clears. Re-arming needs to know whether the DATABASE is now in step,
		// which is a question about an APPLICATION and not about a metadata, so that half lives in
		// the override.
		if (!m_metaSetModify)
			m_metaSetModify = true;

		SayToNotifiers([](ibMetaDataNotifier* watching) { watching->MetaDataChanged(); });
	}

	virtual void SetVersion(const ibVersionId& version) = 0;
	virtual ibVersionId GetVersion() const = 0;

	// THE STATE OF THIS METADATA AS ONE VALUE — the MD5 of the serialised application, recomputed on
	// every load and every save. An application answers with it; containers that have no such digest
	// (external DataTool / Report, each its own file) answer empty. Anything derived FROM the
	// metadata and stored outside it — compiled bytecode, above all — keys on this, so a save produces
	// a new key and every artefact of the previous state simply stops being found.
	virtual ibString GetApplicationMD5() const { return ibEmptyString; }

	virtual ibString GetFileName() const { return ibEmptyString; }
	virtual const ibValueMetaObject* GetRootMetaObject() const { return nullptr; }
	virtual ibValueMetaObject* GetRootMetaObject() { return nullptr; }

	// THE WHOLE STRUCTURE THIS APPLICATION DECLARES — every table of every
	// metaobject of its root, in one snapshot.
	//
	// One door, because there is one answer. Five callers used to reach for the
	// common object and ask it themselves (the DDL differ, the full rebuild, the
	// application dump and its restore, the totals fold), which is four chances to ask
	// a slightly different question — and the fold, which walks what it is given,
	// would simply have folded less. Nothing open (no application) yields an
	// empty snapshot, which every caller already treats as "nothing to do".
	//
	// Out-of-line (metaData.cpp) — ibSchemaSnapshot is only forward-declared here.
	class ibSchemaSnapshot BuildSchemaSnapshot() const;

	// runtime support — every factory answers with the OWNER, empty when nothing was made (see
	// ibValue::CreateObject). A caller that needs the type asks the owner: `ibValuePtr<T> v = ...`.
	virtual ibValue CreateObject(const ibClassId& clsid, ibValue** paParams = nullptr, const long lSizeArray = 0) const;
	virtual ibValue CreateObject(const ibString& className, ibValue** paParams = nullptr, const long lSizeArray = 0) const {
		const ibClassId& clsid = GetIdObjectFromString(className);
		return CreateObject(clsid, paParams, lSizeArray);
	}

	template<typename T, typename... Args>
	inline ibValue CreateObjectValue(Args&&... args) const {
		T* const created = new T(args...);
		const ibValue owner(created);
		if (!IsRegisterCtor(created->GetClassType())) {
			ibASSERT_MSG(false, "CreateObjectValue: the type is not registered");
			return ibEmptyValue;
		}
		return owner;
	}

	void RegisterCtor(ibCtorMetaValueType* typeCtor);
	void UnRegisterCtor(ibCtorMetaValueType*& typeCtor);

	void UnRegisterCtor(const ibString& className);

	// UNREGISTER BY IDENTITY — the door every metatype's teardown uses. A metaobject's clsid is
	// CONSTRUCTIVE (its body IS the metaId), so it is the one key that a rename cannot move; the
	// by-name overload above computes its key from the CURRENT name, which is why teardown after a
	// rename used to ask for a name nobody had registered and raise in the middle of a close.
	void UnRegisterCtor(const ibClassId& clsid);

	// A METAOBJECT WAS RENAMED — mark stale every registry that files it by name: the ctors
	// (ibMetaImage::InvalidateCtorNames), and file the query's sources again (ibQueryableFactory::RebuildNames).
	// Safe on a closed metadata (no image ⇒ nothing registered ⇒ nothing to recompute).
	void InvalidateNames() const;

	virtual bool IsRegisterCtor(const ibString& className) const;
	virtual bool IsRegisterCtor(const ibString& className, ibCtorObjectType objectType) const;
	virtual bool IsRegisterCtor(const ibString& className, ibCtorObjectType objectType, enum ibCtorObjectMetaType metaType) const;

	virtual bool IsRegisterCtor(const ibClassId& clsid) const;

	virtual ibClassId GetIdObjectFromString(const ibString& className) const;
	virtual ibString GetNameObjectFromId(const ibClassId& clsid, bool upper = false) const;

	// By the application's metaId (appMetaId.h) — a package's object is found in the package its number names.
	ibClassId GetIdObjectFromMetaId(const ibAppMetaId& metaId, enum ibCtorObjectMetaType refType) const;

	virtual ibCtorMetaValueType* GetTypeCtor(const ibString& className) const;
	virtual ibCtorMetaValueType* GetTypeCtor(const ibClassId& clsid) const;
	virtual ibCtorMetaValueType* GetTypeCtor(const ibValueMetaObject* metaValue, enum ibCtorObjectMetaType refType) const;

	virtual ibCtorAbstractType* GetAvailableCtor(const ibString& className) const;
	virtual ibCtorAbstractType* GetAvailableCtor(const ibClassId& clsid) const;

	virtual std::vector<ibCtorMetaValueType*> GetListCtorsByType() const;
	virtual std::vector<ibCtorMetaValueType*> GetListCtorsByType(const ibClassId& clsid, enum ibCtorObjectMetaType refType) const;
	virtual std::vector<ibCtorMetaValueType*> GetListCtorsByType(enum ibCtorObjectMetaType refType) const;

	//get parent metadata 
	virtual bool GetOwner(ibMetaData*& metaData) const { return false; }

	// ⭐ THE PACKAGE THIS METADATA IS — 0 for the application and for whatever is no package (an external data tool, a
	// report): what its objects' application's metaIds carry (ibValueMetaObject::GetAppMetaId, core/appMetaId.h).
	virtual ibPackageId GetPackageId() const { return 0; }

	//factory version 
	virtual unsigned int GetFactoryCountChanges() const {
		return m_factoryCtorCountChanges + ibValue::GetFactoryCountChanges();
	}

	//get language code 
	virtual ibString GetLangCode() const = 0;

	//Check is full access 
	virtual bool IsFullAccess() const { return true; }

	// ⭐⭐ THE WATCHERS ARE A LIST, AND THERE IS NO WAY TO ASK FOR ONE OF THEM.
	//
	// One application is watched by more than one thing — the studio's own navigator and
	// whatever the assistant has open — and until 2026-09-01 installing a second put out the first,
	// exactly as the debugger's single bridge once did (debugger-architecture.md § 8.1).
	//
	// 🛑 `GetMetaTree()` IS GONE, and its absence is the repair rather than a side effect of it
	// (Max, 2026-09-01: *"that will not exist"*). While it existed, sixty-odd sites wrote
	// `metaData->GetMetaTree()->DoSomething()` — which reaches the FIRST watcher, silently leaves
	// every other one showing the old state, and does nothing at all in a process that has none.
	// Every one of those is now a verb ON THE METADATA, below, that says what it means: do this
	// wherever this application is being looked at.
	//
	// ⭐ THE WATCHER PUTS ITSELF ON. The direction is the whole repair (Max, 2026-09-01: *"the other
	// way round — you change something through the runtime, the tree SUBSCRIBED to the broadcast,
	// and it gets the notification"*). A tree subscribes when it is given a metadata and comes off
	// both when it is given another and when it dies — the two moments a subscription can outlive
	// what it points at.
	void AddNotifier(ibMetaDataNotifier* notifier) {
		if (notifier != nullptr)
			m_notifiers.push_back(notifier);
	}

	void RemoveNotifier(ibMetaDataNotifier* notifier) {
		std::erase(m_notifiers, notifier);
	}

	// ⭐⭐ TWO PASSES: THE ASSISTANT, THEN EVERYONE ELSE. See ibMetaDataNotifier::IsAssistant for why
	// — whoever FILLS a gap has to be told before whoever would ASK a person about it, and then the
	// second pass finds nothing left to ask.
	//
	// ⚠ WRITTEN ONCE, HERE. Five broadcasts went through five identical loops, and a rule kept in
	// five places is a rule the sixth broadcast is written without.
	template <std::invocable<ibMetaDataNotifier*> _Say>
	void SayToNotifiers(_Say say) const {

		for (ibMetaDataNotifier* watching : m_notifiers)
			if (watching->IsAssistant())
				say(watching);

		for (ibMetaDataNotifier* watching : m_notifiers)
			if (!watching->IsAssistant())
				say(watching);
	}

	// ⭐⭐ WHAT IS LEFT TO SAY OUTWARD, AFTER THE AUDIT OF 2026-09-01 — and how little it is, is the
	// result. Seventeen methods went to seven, and every one that went followed the same reading:
	//
	//   • A ROUND TRIP. `OpenObjectForm`, `Activate` and the debugger's four were called BY the UI
	//     and forwarded back INTO the UI, with the engine in the middle knowing what a form, a
	//     focus and a run line are. Each now happens where it starts — the menu item carries the
	//     metaobject (ibMetaMenuItem), the window has the navigator, the debugger has its bridge.
	//   • A CARRIED BOOL. `Modify(bool)` and `SetReadOnly(bool)` told a watcher state the metadata
	//     already keeps. A copy has a moment of being wrong; `IsModified()` and `IsEditable()` do
	//     not. The watcher is told THAT it changed and reads WHAT it is.
	//   • A SECOND ROAD. `UpdateChoiceSelection` was called explicitly AND by the stage handler;
	//     `CloseObjectForm` / `CloseMetaObject` did what `Removed` and `Closed` already say.
	//
	// ⚠ WHAT REMAINS IS TWO SIGNALS, THREE QUESTIONS AND TWO MODAL EDITORS. The signals are below;
	// the questions can refuse in words; the editors are the named remainder — they open a DIALOG
	// over a surface that is not a metaobject, which is the whole reason they still need a verb.


	void EditPredefinedValues(class ibValueMetaObjectRecordDataHierarchyMutableRef* object) {
		SayToNotifiers([object](ibMetaDataNotifier* watching) { watching->EditPredefinedValues(object); });
	}

	void EditHomePage(class ibValueMetaObjectApplication* object) {
		SayToNotifiers([object](ibMetaDataNotifier* watching) { watching->EditHomePage(object); });
	}

	// ⭐⭐ READ-ONLY IS STATE, NOT A QUESTION — and this is where it lives now.
	//
	// It was a flag on each watcher, and `IsEditable` then asked the watchers back. That is a
	// pull, and a wrong one: whether an application may be EDITED is a fact about the
	// application, not about who happens to be showing it. Two views of one application
	// disagreeing about it is not a state that means anything.
	//
	// So the metadata keeps it, and the watchers are TOLD — they need it for their own chrome
	// (greyed toolbars, a refused drag), but nobody is asked for it any more.
	// 🛑 AND IT SAYS SO ONLY WHEN IT ACTUALLY CHANGED. The announcement means "it is no longer what
	// you last read"; making it for a value that is already the current one says that of a metadata
	// nothing happened to. Loading an application ends in `SetReadOnly(m_bReadOnly)` with the same
	// value it already held (ibApplicationTree::Load) — a flip that flips nothing — and the false
	// signal that came out of it was doing visible damage: the studio's caption paints its
	// modified mark on the SECOND report it hears, so this one arrived to draw a mark the first,
	// truthful report had been suppressed for (Max, 2026-09-05: *"SetReadOnly — the mode did not
	// actually change"*).
	void SetReadOnly(bool readOnly = true) {
		if (m_metaReadOnly == readOnly)
			return;

		m_metaReadOnly = readOnly;
		SayToNotifiers([](ibMetaDataNotifier* watching) { watching->MetaDataChanged(); });
	}

	// ⭐ ONE STAGE, STATED TO EVERYONE WATCHING — see the note on the notifier. Every occasion a
	// watcher used to be told about through a verb of its own comes through here.
	void MetaObjectStage(ibMetaDataNotifier::ibMetaStage stage, class ibValueMetaObject* object) {
		// ⭐ AN EDIT MOVES THE INVALIDATION COUNTER — as a creation, a rename and a removal do, and HERE, once the
		// value stands and the object has reloaded on it: what describes a source at a version (its explorer, the
		// types a list's columns were given) is described anew. A field's type or a journal's documents change what
		// a source offers without registering anything. Moved in Modify, which OnPropertyChanging calls, a watcher
		// told there read the explorer again before the value stood, and kept the old one (2026-11-24). A move as well:
		// the order is what a source lists its fields in, and a tree its rows.
		if (stage == ibMetaDataNotifier::ibMetaStage::Edited || stage == ibMetaDataNotifier::ibMetaStage::Moved)
			m_factoryCtorCountChanges++;
		SayToNotifiers([stage, object](ibMetaDataNotifier* watching) {
			watching->MetaObjectChanged(stage, object);
		});
	}


	// Answered from what the metadata KNOWS — nobody is asked. See SetReadOnly above.
	bool IsEditable() const { return !m_metaReadOnly; }

	//run/close
	virtual bool RunDatabase(const ibRuntimeRequest& request = ibRuntimeRequest()) = 0;
	virtual bool CloseDatabase(const ibRuntimeRequest& request = ibRuntimeRequest()) = 0;

	//metaobject
	ibValueMetaObject* CreateMetaObject(const ibClassId& clsid,
		ibValueMetaObject* parentMetaObj, bool runObject = true);

	// ⭐⭐ THE OTHER WAY AN OBJECT COMES INTO AN APPLICATION, AND IT IS A DOOR OF THE METADATA TOO
	// (Max, 2026-09-01: *"the job is to make ONE door, so that the metadata has one entry point —
	// that is where the door is"*).
	//
	// A paste is a create whose contents arrive from a payload: the shell is made the quiet way
	// (runObject == false — a part, not a result), filled, and announced ONCE, here, when there is
	// something true to announce. That announcement used to be made by ibValueMetaObject::PasteObject
	// — a method of the OBJECT speaking on the metadata's behalf, which is the asymmetry this
	// removes: `Created` now leaves ibMetaData and nowhere else.
	//
	// ⚠ AND A PASTE THAT FAILS LEAVES NOTHING BEHIND. Every call site carried that rule as its own
	// two lines and one of them forgot, so a bad payload left a half-object standing in the
	// application, invisible and saved with it. The rule belongs to the door.
	ibValueMetaObject* PasteMetaObject(const ibClassId& clsid,
		ibValueMetaObject* parentMetaObj, class ibReaderMemory& reader);

	// …and its opposite. Nothing is announced by a copy — nothing in the application changed —
	// but it stands here beside the paste because the pair is the door: ibValueMetaObject's own
	// CopyObject / PasteObject are PROTECTED, and this class is the friend that may call them
	// (Max, 2026-09-01: *"copy and paste on the metaobject become protected and only the metadata
	// sees them — you reach them THROUGH the metadata"*). A caller cannot go round the door by
	// accident, because there is no longer a way to.
	bool CopyMetaObject(const ibValueMetaObject* object, class ibWriterMemory& writer) const;

	bool RenameMetaObject(ibValueMetaObject* object, const ibString& newName);
	// Answers whether it went. It was void, so a refusal — a close phase that said no, a read-only
	// application — was indistinguishable from a delete that happened, and the caller reported
	// success either way.
	bool RemoveMetaObject(ibValueMetaObject* object, ibValueMetaObject* objParent = nullptr);

#pragma region __array_h__

	//any
	template <std::derived_from<ibValueMetaObject> _T1 = ibValueMetaObject>
	std::vector<_T1*> GetAnyArrayObject(const bool use_child_filter = false) const {
		std::vector<_T1*> array;
		FillArrayObjectByFilter<_T1, ibValueMetaObject>(array, {}, use_child_filter);
		return array;
	}

	//any
	template <std::derived_from<ibValueMetaObject> _T1 = ibValueMetaObject>
	std::vector<_T1*> GetAnyArrayObject(const ibClassId& clsid, const bool use_child_filter = false) const {
		std::vector<_T1*> array;
		FillArrayObjectByFilter<_T1, ibValueMetaObject>(array, { clsid });
		return array;
	}

	//any
	template <std::derived_from<ibValueMetaObject> _T1 = ibValueMetaObject>
	std::vector<_T1*> GetAnyArrayObject(const std::initializer_list<ibClassId> filter, const bool use_child_filter = false) const {
		std::vector<_T1*> array;
		FillArrayObjectByFilter<_T1, ibValueMetaObject>(array, filter, use_child_filter);
		return array;
	}

#pragma endregion
#pragma region __filter_h__

	// Overload pair (Effective C++ Item 3): const this → const result, so the
	// runtime (which reaches ibMetaData through a const handle) gets const
	// meta-objects — they protect metadata from mutation exactly like the const
	// ibMetaData handle does. non-const this → mutable, for studio /
	// meta-internal edits. The protected FindObjectByFilter helper stays const
	// and is shared by both; the const path just narrows its result.
	template <std::derived_from<ibValueMetaObject> _T1 = ibValueMetaObject, typename _T2>
	const _T1* FindAnyObjectByFilter(const _T2& id, const bool use_child_filter = false) const {
		return FindObjectByFilter<_T2, ibValueMetaObject, _T1>(id, {}, use_child_filter);
	}
	template <std::derived_from<ibValueMetaObject> _T1 = ibValueMetaObject, typename _T2>
	_T1* FindAnyObjectByFilter(const _T2& id, const bool use_child_filter = false) {
		return FindObjectByFilter<_T2, ibValueMetaObject, _T1>(id, {}, use_child_filter);
	}

	//any
	template <std::derived_from<ibValueMetaObject> _T1 = ibValueMetaObject, typename _T2>
	const _T1* FindAnyObjectByFilter(const _T2& id, const ibClassId& clsid, const bool use_child_filter = false) const {
		return FindObjectByFilter<_T2, ibValueMetaObject, _T1>(id, { clsid }, use_child_filter);
	}
	template <std::derived_from<ibValueMetaObject> _T1 = ibValueMetaObject, typename _T2>
	_T1* FindAnyObjectByFilter(const _T2& id, const ibClassId& clsid, const bool use_child_filter = false) {
		return FindObjectByFilter<_T2, ibValueMetaObject, _T1>(id, { clsid }, use_child_filter);
	}

	//any
	template <std::derived_from<ibValueMetaObject> _T1 = ibValueMetaObject, typename _T2>
	const _T1* FindAnyObjectByFilter(const _T2& id,
		const std::initializer_list<ibClassId> filter, const bool use_child_filter = false) const {
		return FindObjectByFilter<_T2, ibValueMetaObject, _T1>(id, filter, use_child_filter);
	}
	template <std::derived_from<ibValueMetaObject> _T1 = ibValueMetaObject, typename _T2>
	_T1* FindAnyObjectByFilter(const _T2& id,
		const std::initializer_list<ibClassId> filter, const bool use_child_filter = false) {
		return FindObjectByFilter<_T2, ibValueMetaObject, _T1>(id, filter, use_child_filter);
	}

#pragma endregion

	// Copy-aware identity resolve — a metaId is application-local (shifts on copy / reorder), the
	// metaobject's GUID is stable. Serialised references (source paths, meta-description lists,
	// reference types) store the GUID and resolve back through these. One home for both the
	// source- and meta-description memory serialisers (was a file-local duplicate). GetCommonGuid
	// yields the COPY-guid mid-copy, so a binding inside a copied object points at the copy.
	ibGuid  GuidByMetaId(const ibAppMetaId& id)  const;   // metaId -> stable guid (null if absent / not allowed)
	ibAppMetaId MetaIdByGuid(const ibGuid& guid)    const;   // guid -> live metaId (not IsOk if unresolved)

	// ⭐ A METAID IS HANDED OUT ONCE PER OPEN APPLICATION, AND NEVER AGAIN.
	//
	// It used to be computed as max(every id in the live tree) + 1, on every call. Two things were
	// wrong with that, and the second one broke databases:
	//
	//   * it walked the WHOLE tree per new object — O(n) for a question a counter answers in O(1);
	//   * an id came BACK INTO CIRCULATION the moment its object left the tree. A metaobject's
	//     physical column is named after its id (`fld<id>`), so a recycled id is a recycled COLUMN
	//     NAME. Check a shared attribute out and back in and the new copy asks for the same
	//     `fld1073` the old one had — which is fine while every removal reaches the database, and
	//     permanently fatal the moment one does not: from then on every apply tries to ADD a column
	//     the table already has, and Firebird answers with a unique-key violation on
	//     RDB$RELATION_FIELDS. Found by toggling one shared attribute ten or fifteen times.
	//
	// Deleted objects are MARKED, not detached, so the old walk did hold their ids — until
	// DeleteSubtree purged them, and the id fell free again. A counter needs no such timing: it
	// only ever goes up.
	//
	// Seeded lazily from the tree the first time it is asked (so an application just loaded
	// continues after its highest id) and reset when a new image is built — a different
	// application is a different numbering.
	ibMetaId GenerateNewId();

	//generate new name
	ibString GetNewName(ibValueMetaObject* parent, const ibNameRequest& request);

#pragma region serialization

	// THE ENTRY POINT for packing a value. A caller takes the metadata it wants
	// and asks it; a value itself is BLIND to metadata and stays that way.
	//
	// What only a metadata can do is turn a class id back into an instance of a
	// APPLICATION type — a catalog reference, a document reference, an enum
	// member — whose id is derived from a metaId no static table could know.
	// Everything else it REDIRECTS to the value level
	// (compiler/valueSerialization.h), which owns the reading mechanism and the
	// built-in classes. A type nobody has reads back empty: schema-on-read.
	//
	// INSTANCE methods, not static: these run on the metadata the caller already
	// chose, and it is THAT application's ctor registry a reference has to
	// come from. Reaching for a global "active" application would be a second
	// answer to a question the caller already answered.
	//
	// The node is the same tree metadata itself is written through, so every
	// provider comes for free: binary for storage, JSON for a wire or a dump.
	//
	// FAILURE IS AN EXCEPTION, never a quiet empty. A value with no packed form,
	// a type nobody has — the caller asked for a value and there isn't one, so
	// it is told rather than handed something that looks like a legitimate
	// empty.
	//
	// Bytes are the PROVIDER's business, not a second pair of methods here: a
	// caller that wants a blob writes this node through ibBinaryProvider, a
	// caller that wants text through the JSON one, exactly as the metadata
	// itself is saved.
	void Serialize(const ibValue& cValue, class ibDataNode& node) const;
	ibValue Deserialize(const class ibDataNode& node) const;

#pragma endregion

	// ⭐ SOMEBODY HAS EDITED IT — as against a difference that was already there when the
	// application was read, which is what IsModified() answers and is true of a perfectly
	// untouched one.
	//
	// Not a stored fact of its own: being modified is what says the application changed, and the
	// only thing that has to be remembered beside it is whether the load has been heard yet.
	bool IsEdited() const { return m_metaEdited; }

protected:

#pragma region __array_h__

	template <typename _T1 = ibValueMetaObject, typename _T2 = ibValueMetaObject>
	bool FillArrayObjectByFilter(
		std::vector<_T1*>& array,
		const std::initializer_list<ibClassId> filter) const
	{
		const auto rootObject = GetRootMetaObject();
		if (rootObject != nullptr)
			return rootObject->FillArrayObjectByFilter(array, filter, false);
		return false;
	}

	template <typename _T1 = ibValueMetaObject, typename _T2 = ibValueMetaObject>
	bool FillArrayObjectByFilter(
		std::vector<_T1*>& array,
		const std::initializer_list<ibClassId> filter,
		const bool use_child_filter) const
	{
		const auto rootObject = GetRootMetaObject();
		if (rootObject != nullptr)
			return rootObject->FillArrayObjectByFilter(array, filter, use_child_filter);
		return false;
	}

#pragma endregion
#pragma region __filter_h__

	template<typename _T1, typename _T2 = ibValueMetaObject, typename _T3 = ibValueMetaObject>
	_T3* FindObjectByFilter(
		const _T1& id,
		const std::initializer_list<ibClassId> filter) const {
		return FindObjectByFilter<_T1, _T2, _T3>(id, filter, false);
	}

	template<typename _T1, typename _T2 = ibValueMetaObject, typename _T3 = ibValueMetaObject>
	_T3* FindObjectByFilter(
		const _T1& id,
		const std::initializer_list<ibClassId> filter,
		const bool use_child_filter) const {
		const auto rootObject = GetRootMetaObject();
		if (rootObject != nullptr) {
			if (_T3* const found = rootObject->FindObjectByFilter<_T3>(id, filter, use_child_filter))
				return found;
		}
		// ⭐ …AND NOT FOUND HERE, IN ITS OWNER'S — as its types are: an external data tool's application (a reference
		// attribute of its form opened empty, 2026-10-19), a package's the configuration it extends, and up from there.
		ibMetaData* owner = nullptr;
		if (GetOwner(owner) && owner != nullptr && owner != this) {
			const auto ownerObject = owner->GetRootMetaObject();
			if (ownerObject != nullptr)
				return ownerObject->FindObjectByFilter<_T3>(id, filter, false);
		}
		return nullptr;
	}

#pragma endregion

public:

	// Serialization chunk IDs for the metadata blob tree. The containers write
	// eHeaderBlock and frame the root; the per-node {eDataBlock,eChildBlock} layout
	// is emitted by ibBinaryProvider (serialize/dataBuilder.cpp), which mirrors these
	// ids for byte-compatibility (kept in sync there).
	enum
	{
		eHeaderBlock = 0x2320,
		eDataBlock = 0x2350,
		eChildBlock = 0x2370
	};

	// THE TREE AS READ BROUGHT UP from the format its carrier's stamp says (ibFormatStamp, core/build.h — at the end of the
	// header of the base's application, an external data tool or report; a directory's manifest) a step at a time, before
	// it is applied (docs/private/format-freeze.md).
	static void UpgradeFormat(unsigned int formatVersion, class ibDataNode& root);
	// THE COMPATIBILITY VERSION a tree asks for (GetVersion), as read: an older one runs as it asks, a newer platform's is
	// refused in words. Asked by every carrier — the application's root, an external data tool or report.
	static void CheckVersion(ibVersionId version, const ibString& source);

protected:

	bool m_metaModify;

	// Whether this application may be edited at all — a fact about IT, not about whoever is
	// showing it. See SetReadOnly. Default false: a metadata nobody has restricted is editable,
	// which is what the old per-tree flag defaulted to as well.
	bool m_metaReadOnly = false;

	// --- the runtime-image IS the open state ---
	// No image (m_image == nullptr) == CLOSED; a live image == OPEN. An application run
	// builds the image and either keeps it (success) or drops it (failure ⇒ the load
	// "never happened"); close tears the registered objects down per-node and then
	// drops the image. So the presence of the image replaces a separate "opened" flag,
	// and the registry inside it owns its ctors — dropping the image frees them.
	//
	// LoadGuard is the RAII transaction. Its ctor CREATES the image (assert: was
	// closed — else "run without close") + the compile cache if this metadata wants
	// one; the dtor DROPS it, rolling the load back, UNLESS Commit() ran.
	// "exception == rollback": a raised ibBackendException (or any early return)
	// unwinds through the dtor, the image is dropped, and the state is exactly the
	// closed state it started from. Dropping the image also releases the studio
	// module-manager (it lives in the cache, freed by RAII → DestroyMainModule), so
	// no separate manager teardown is needed.
	class LoadGuard {
		ibMetaData* m_meta;
		bool        m_committed = false;
	public:
		explicit LoadGuard(ibMetaData* meta) : m_meta(meta) {
			ibASSERT(m_meta->m_image == nullptr);   // must be closed first — else a run-without-close
			// A NEW TREE NUMBERS ITSELF. The id counter is seeded from whatever this load brings in,
			// so it must forget the previous application's high-water mark — otherwise a base
			// opened after a larger one would start issuing ids from the OTHER one's ceiling.
			m_meta->m_nextMetaId = 0;
			// The image ctor builds its own studio infrastructure via the owner's
			// CreateStudioCache() (cache + manager; nullptr for non-studio kinds).
			m_meta->m_image = std::make_shared<ibMetaImage>(m_meta);
		}
		~LoadGuard() {
			if (!m_committed)
				m_meta->m_image.reset();   // drop → load rolled back (frees ctors + cache + manager)
		}
		void Commit() {
			m_committed = true;   // keep the image — it is now the live application
			// ⚠⚠ AND FORGET THE SEED, because a seed taken DURING the load was taken from a tree that
			// was not finished. The counter is filled lazily on the first request; if that request
			// arrives mid-load (something creating a default object while the rest is still being
			// read), the floor is the maximum of a PARTIAL tree — below ids that arrive afterwards.
			// The old walk-every-time generator recovered by itself once the load finished; a
			// counter cannot, and would keep issuing ids that already belong to something for the
			// rest of the session. Clearing it here means the first request after a completed load
			// re-seeds from the whole tree.
			m_meta->m_nextMetaId = 0;
		}
		LoadGuard(const LoadGuard&) = delete;
		LoadGuard& operator=(const LoadGuard&) = delete;
	};

	// The runtime image: nullptr == closed, live == open. Built by LoadGuard on a run,
	// dropped on close / failed run. The registry inside owns its ctors. The factory
	// methods guard on it directly (closed ⇒ not-found); mutation happens only while open.
	std::shared_ptr<ibMetaImage> m_image;

	// Factory version — monotonic invalidation counter for compiler caches. Bumped on
	// each register / unregister; never reset when the image drops, so observers only
	// ever see it advance.
	std::atomic<unsigned int> m_factoryCtorCountChanges = 0;

protected:

	// 🛑 THIS WAS A FILE-STATIC IN THE STUDIO'S FRAME (`s_setModify`), which made the answer belong
	// to the PROCESS instead of to an application: one copy shared by every frame and every
	// application opened in turn, and unreachable by anything but the caption. Its twin
	// (`s_modified`) is gone entirely — it held what IsModified() already says.
	//
	// Protected, not private: an APPLICATION re-arms it after a save, which is a fact only that
	// class can establish — see ibMetaDataApplicationBase::Modify.
	bool m_metaSetModify = false;

	// The `s_modified` twin — the answer as it stood when the report arrived, taken before the
	// latch above moves. See the note in Modify for why it cannot be computed on demand.
	bool m_metaEdited = false;

private:

	// ⭐⭐ THE WATCHERS, AND THERE IS MORE THAN ONE. Not owned: each puts itself on in its own
	// lifetime and takes itself off before it dies — the same arrangement the debugger's bridges
	// have, and the only one in which nobody has to outlive anybody.
	std::vector<ibMetaDataNotifier*> m_notifiers;
};

#endif 
