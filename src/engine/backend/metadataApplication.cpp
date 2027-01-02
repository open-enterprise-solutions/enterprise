#include "metadataApplication.h"

#include "backend/debugger/debugClient.h"
#include "backend/debugger/debugServer.h"

#include "backend/backend_mainFrame.h"
#include "backend/appData.h"
#include "backend/session/session.h"   // ibSessionKind — whom an application was made for
#include "backend/session/sessionRegistry.h"   // an apply that moves the structure lets the session's single-user mode go
#include "backend/job/jobManager.h"   // the job records are swept once the surviving jobs are known

// ms_instance / Get / Initialize / Destroy retired — ownership moved
// to ibApplicationInstance::m_activeMetaData, shared with every session let
// in while it was active (ibSession::GetMetaData). The fabric
// lives on ibApplicationInstance::CreateActiveMetaData (a studio's session's own: ibSession::AcquireMetaData),
// its tear-down in the base's Close;
// callers reach the active metadata through `appEnv::ActiveMetaData()`
// (which the legacy `activeMetaData` macro now redirects to).
//
// Subclass ctors are private + friend ibApplicationInstance, so `new
// ibMetaDataApplication()` outside that fabric is a compile error —
// matches the strict ownership rule used by the rest of the appEnv
// subsystems (sessionRegistry / lockManager / ...).

#include <fstream>
#include <filesystem>
#include <utility>   // std::exchange — Replace

#include "core/fileSystem.h"             // ibPathOf
#include "backend/backend_diagnostic.h"   // what a scenario an update leaves behind says
#include "backend/metadataScenario.h"     // …those attached to the base
#include "backend/backend_exception.h"   // catch ibBackendException at the LoadRootTree boundary
#include "backend/query/provider/database/structure/schemaSnapshot.h" // ibSchemaSnapshot / ibSchemaTable — ContributeTables drives data dump
#include "backend/query/provider/database/structure/dataMover.h" // ibDataMover::Dump / Restore (L3-3 row mover)
#include "core/serialize/provider/fileProvider.h"
#include "core/serialize/dataBuilder.h"      // ibDataBuilder / ibBinaryProvider — top-level structure builder
#include "backend/objCtor.h"                       // ibCtorMetaValueType::GetClassName — clsid -> type name

namespace {

// ⭐ THE TYPES A DIRECTORY NAMES ARE THE REGISTRY'S — Catalog, Attribute, Form: the same in every application, so an
// export reads into any one. An application's own (CatalogRef.Goods) would read back into that one alone.
ibFileProvider ApplicationFiles()
{
	ibFileProvider provider;
	provider.SetTypeResolver([](ibClassId clsid) {
		const ibCtorAbstractType* ctor = ibValue::GetAvailableCtor(clsid);
		return ctor != nullptr ? ctor->GetClassName() : ibString();
	});
	provider.SetTypeLookup([](const ibString& name) {
		const ibCtorAbstractType* ctor = ibValue::GetAvailableCtor(name);
		return ctor != nullptr ? ctor->GetClassType() : ibClassId(0);
	});
	return provider;
}

} // namespace

std::shared_ptr<ibMetaDataApplicationBase> ibMetaDataApplicationBase::Replace(
	std::shared_ptr<ibMetaDataApplicationBase>& active, std::shared_ptr<ibMetaDataApplicationBase> metaData)
{
	std::shared_ptr<ibMetaDataApplicationBase> previous = std::exchange(active, std::move(metaData));

	// The table of compiled bytecode is the new application's from here. It holds one row a module, so what the
	// sessions still working in the one before compile stays with them and is not saved.
	if (previous != nullptr && previous != active) {
		if (ibByteCodeStorage* const storage = previous->GetByteCodeStorage())
			storage->Detach();
	}
	return previous;
}

bool ibMetaDataApplicationBase::SaveApplicationToFiles(const ibString& directory)
{
	ibDataNode files;
	return SaveApplicationToFiles(files) && ibFileProvider::Publish(files, directory);
}

bool ibMetaDataApplicationBase::SaveApplicationToFiles(ibDataNode& files)
{
	ibDataNode root;
	if (!GetRootMetaObject()->BuildDataNode(root, saveToFileFlag))
		return false;
	return ApplicationFiles().Write(root, files);
}

bool ibMetaDataApplicationBase::LoadApplicationFromFiles(const ibString& directory)
{
	ibDataNode files;
	return ibFileProvider::Collect(directory, files) && LoadApplicationFromFiles(files);
}

bool ibMetaDataApplicationBase::LoadApplicationFromFiles(const ibDataNode& files)
{
	if (!IsEditable())
		ibBackendException::Error(_("This application is open for reading only."));
	ibDataNode root;
	ibFormatStamp stamp(kApplicationFormatVersion);
	if (!ApplicationFiles().Read(files, root, stamp))
		return false;
	if (root.GetClsid() != g_metaApplicationMetadataCLSID)
		ibBackendException::Error(_("The directory does not contain an application."));

	// Enter through the same detached-root load as an application file. Parsing all
	// files finishes before that door closes editors or replaces any live metadata.
	ibWriterMemory inner;
	ibBinaryProvider provider;
	if (!provider.Write(root, inner))
		return false;
	ibWriterMemory header;
	header.w_u64(sign_metadata);
	header.w_stringZ(root.GetValue<ibString>(ibT("Guid")));
	stamp.Write(header);   // the directory's own: an older one's tree is brought up by the load, as any carrier's
	ibWriterMemory metadata;
	metadata.w_chunk(static_cast<std::uint64_t>(root.GetMetaId()), inner.buffer());
	ibWriterMemory application;
	application.w_chunk(eHeaderBlock, header.buffer());
	application.w_chunk(root.GetClsid(), metadata.buffer());
	return LoadApplicationFromBuffer(application.buffer());
}

bool ibMetaDataApplicationBase::LoadApplicationFromFile(const ibString& strFileName)
{
	std::ifstream in(strFileName.ToStdString(), std::ios::in | std::ios::binary);

	if (!in.is_open())
		return false;

	//go to end
	in.seekg(0, in.end);

	//get size of file
	std::streamsize fsize = in.tellg();

	//go to beginning
	in.seekg(0, in.beg);

	ibMemoryBuffer buffer(fsize);

	in.read((char*)buffer.GetWriteBuf(fsize), fsize);
	buffer.UngetWriteBuf(fsize);
	in.close();

	return LoadApplicationFromBuffer(buffer);
}

bool ibMetaDataApplicationBase::SaveApplicationToFile(const ibString& strFileName)
{
	//common data
	ibMemoryBuffer buffer;

	if (!SaveApplicationToBuffer(buffer))
		return false;

	// Atomic export (Step 5 single-commit model): build the full blob in a
	// buffer, write it to a sibling temp file, then rename over the target. The
	// rename is the one commit point — a failed or partial write never replaces
	// a good existing application file. Temp sits next to the target so the rename
	// stays on one filesystem (atomic). std::filesystem, no wx.
	namespace fs = std::filesystem;
	const fs::path dstPath = ibPathOf(strFileName);
	fs::path tmpPath = dstPath;
	tmpPath += L".tmp";

	{
		std::ofstream datafile(tmpPath, std::ios::binary | std::ios::trunc);
		if (!datafile.is_open())
			return false;

		datafile.write(reinterpret_cast<char*>(buffer.GetData()), buffer.GetDataLen());
		datafile.flush();

		const bool ok = datafile.good();
		datafile.close();
		if (!ok) {
			std::error_code ec;
			fs::remove(tmpPath, ec);
			return false;
		}
	}

	// fs::rename is the atomic commit (replaces the target on the same volume).
	std::error_code ec;
	fs::rename(tmpPath, dstPath, ec);
	if (ec) {
		std::error_code rmEc;
		fs::remove(tmpPath, rmEc);
		return false;
	}

	return true;
}

#include "backend/metaCollection/metaLanguageObject.h"

//**************************************************************************************************
//*                                          ApplicationMetadata                                   *
//**************************************************************************************************

ibMetaDataApplicationFile::ibMetaDataApplicationFile() : ibMetaDataApplicationBase(),
m_rootObject(nullptr)
{
	//create main metaObject
	m_rootObject = new ibValueMetaObjectApplication();
	//m_rootObject->SetReadOnly(!m_metaReadOnly);

	if (m_rootObject->OnCreateMetaObject(this, newObjectFlag)) {
		if (!m_rootObject->OnLoadMetaObject(this)) {
			ibASSERT_MSG(false, "m_rootObject->OnLoadMetaObject() == false");
		}
	}

	m_rootObject->InvalidateNames();
	// m_rootObject is an ibValuePtr — the assignment above already holds the ref.

	{
		ibValue* ppParams[] = { m_rootObject };
		const ibValuePtr<ibValueMetaObjectLanguage> commonLanguage =
			ibValue::CreateObject(g_metaLanguageCLSID, ppParams, 1);

		if (commonLanguage->OnCreateMetaObject(this, newObjectFlag)) {

			if (!commonLanguage->OnLoadMetaObject(this)) {
				ibASSERT_MSG(false, "commonLanguage->OnLoadMetaObject() == false");
			}

			commonLanguage->SetName(ibT("English"));
		}

		commonLanguage->InvalidateNames();
		// owned by m_rootObject's child vector (AddChild inside Init) — the holder here only covers the build

		m_rootObject->SetLanguage(commonLanguage->GetAppMetaId());
	}
}

ibMetaDataApplicationFile::~ibMetaDataApplicationFile()
{
	//clear data
	if (!ClearDatabase()) {
		ibASSERT_MSG(false, "ClearDatabase() == false");
	}

	// m_rootObject (ibValuePtr) releases the root automatically on destruction
	// (DecrRef → cascade). For an unshared root that destroys it; a still-shared
	// root (e.g. studio UI holding a ref) survives until the last holder drops.
}

////////////////////////////////////////////////////////////////////

const ibValueMetaObjectApplication* ibMetaDataApplicationFile::GetRootMetaObject() const
{
	return m_rootObject; // ibValuePtr operator T* -> raw root
}

ibValueMetaObjectApplication* ibMetaDataApplicationFile::GetRootMetaObject()
{
	return m_rootObject;
}

ibString ibMetaDataApplicationFile::GetLangCode() const
{
	if (m_rootObject != nullptr)
		return m_rootObject->GetLangCode();

	return ibT("");
}

ibString ibMetaDataApplicationBase::GetLangLocale(const ibString& strLangCode) const
{
	for (const ibValueMetaObjectLanguage* language : GetAnyArrayObject<ibValueMetaObjectLanguage>(g_metaLanguageCLSID))
		if (stringUtils::IsSameAs(strLangCode, language->GetLangCode()))
			return language->GetLangLocale();
	return ibString();
}

bool ibMetaDataApplicationFile::IsFullAccess() const
{
	// THE ADMINISTRATOR FIRST. The session's few roles answer it, and whether the application declares any is a walk over every object it
	// has - and this is asked before every read and every write (6 % of loading a thousand cards, 2026-12-27).
	if (m_rootObject == nullptr || m_rootObject->AccessRight_Administration())
		return true;

	return GetAnyArrayObject(g_metaRoleCLSID).empty();   // no roles declared at all — access is not governed by them
}

////////////////////////////////////////////////////////////////////

std::unique_ptr<ibCompileValueCache> ibMetaDataApplicationFile::CreateStudioCache()
{
	const ibApplicationInstance* const application = ibApplicationInstance::Get(false);   // an application of no base has no studio
	if (application == nullptr || !application->StudioMode())
		return nullptr;
	auto cache = std::make_unique<ibCompileValueCache>();
	cache->SetModuleManager(new ibValueModuleManagerStudio(this, GetRootMetaObject()));
	return cache;
}

bool ibMetaDataApplicationFile::RunDatabase(const ibRuntimeRequest& request)
{

	ibASSERT(!IsOpen());

	if ((request.m_flags & loadApplicationFlag) == 0)
		ibCompileCode::SetCodeStyle(m_rootObject->GetCompileSyntax());

	// Transactional open as RAII (image presence == open): LoadGuard CREATES the
	// runtime image — and, for a studio-edit application, its compile cache + studio
	// module-manager (bound to the root metaobject, via CreateStudioModuleManager),
	// so shared modules can register into the manager during RunSubtree(true). The
	// guard's dtor ROLLS BACK on ANY exit that isn't Commit() — a failed RunSubtree
	// return OR a raised ibBackendException unwinding the stack — by dropping the image,
	// which frees the half-built ctors + cache + manager, leaving the metadata closed
	// (the load "never happened"). The run fills the SAME metaobject tree, so the
	// image's ctors point at live nodes.
	LoadGuard load(this);

	// RunSubtree fires OnBeforeRun/OnAfterRun on the root itself + every descendant
	// (top-down). Drive the two phases; any failure just returns false and the guard
	// rolls back. A metaobject may also RAISE during the cascade (e.g. a typed-parent
	// mismatch from ibValueMetaObject::GetParentAsType — a malformed application):
	// exception == rollback (the guard's dtor aborts as the stack unwinds). We still
	// catch it to log + return false so it doesn't escape onto the worker thread.
	try {
		// Phase 1 — REGISTER: every object announces its identity / type ctor.
		if (!m_rootObject->RunSubtree(request.m_flags, ibValueMetaObject::ibRunPhase::Before))
			return false;

		// Seed the editor's context (Manager + Catalogs/Documents/Enums + globals)
		// AFTER the register pass — the ctor-context factories register while the
		// subtree runs, so CreateMainModule must run once they're available. Common-
		// module registration already happened above (in OnBeforeRunMetaObject).
		if (auto* cc = GetCompileCache()) {
			if (auto* mgr = cc->GetModuleManager())
				mgr->CreateMainModule();
		}

		// Phase 2 — RESOLVE: cross-object references + source registration + forms /
		// object-module values (all identities now present).
		if (!m_rootObject->RunSubtree(request.m_flags, ibValueMetaObject::ibRunPhase::After))
			return false;
	}
	catch (const ibCoreException& err) {
		ibJournalError(ibT("metadata.application"),err.GetErrorDescription());
		return false;
	}

	// SWEEP THE JOB RECORDS — here, and nowhere earlier.
	//
	// sys_job holds a row per job: its schedule, its switch, when it last ran. A job that was
	// deleted in the Studio leaves one behind, and the moment to notice is exactly this one —
	// the resolve pass has just finished, so every job that still exists has announced itself,
	// and whatever is left in the table belongs to something that did not survive the
	// restructuring. Doing it at the Studio's delete instead would throw the record away while
	// the user could still walk away without saving.
	if (ibJobManager* const jobs = ibApplicationInstance::GetJobManager())
		jobs->PurgeSharedState();

	// Success — keep the image (LoadGuard.Commit): its presence IS the open state.
	load.Commit();
	// ⭐ ALIVE — said after Commit, because a run that did not survive its own phases never
	// happened. The mirror of Closed below.
	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Run, GetRootMetaObject());
	return true;
}

bool ibMetaDataApplicationFile::CloseDatabase(const ibRuntimeRequest& request)
{

	// The assert warns (Debug), the close happens anyway — see the report's twin
	// (metadataReport.cpp). An application whose open failed is torn down through this same road,
	// and it must not leave a session that cannot be shut down over a file it already refused.
	ibASSERT(IsOpen());
	if (!IsOpen())
		return true;

	// ⭐⭐ THE WHOLE CONTAINER IS GOING — said BEFORE the teardown, for the same reason `Removed`
	// is: a watcher's business with this is to shut what it is showing OF the tree, and after
	// CloseSubtree there is nothing left to find. This one signal replaces the per-NODE close
	// that used to run inside every object's OnAfterCloseMetaObject.
	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Closed, GetRootMetaObject());

	//if (!ExitMainModule(request))
	//	return false;

	// CloseSubtree closes every descendant then the root's own hook (bottom-up),
	// unregistering ctors / queryables per node while the image is still live.
	// Close is the LIFO mirror of run: un-resolve → un-register.
	if (!m_rootObject->CloseSubtree(ibValueMetaObject::ibRunPhase::Before))   // un-resolve
		return false;

	// Tear down the studio manager AND release it BEFORE the un-register phase. The
	// metaobject it binds to is about to be reset; dropping the manager now prevents a
	// dangling reference (the next RunDatabase makes a fresh one). Mirrors CreateMainModule.
	if (auto* cc = GetCompileCache()) {
		if (auto* mgr = cc->GetModuleManager())
			mgr->DestroyMainModule();
		cc->SetModuleManager(nullptr);   // ibValuePtr: releases (DecrRef → delete)
	}

	if (!m_rootObject->CloseSubtree(ibValueMetaObject::ibRunPhase::After))    // un-register
		return false;

	// Per-node teardown done — drop the runtime image: frees whatever ctors remain +
	// the module skeleton + the compile cache. Image gone ⇒ closed.
	m_image.reset();
	return true;
}

bool ibMetaDataApplicationFile::ClearDatabase()
{
	// Full force-replace unload: just drop the tree — the owning child handles
	// cascade the destruction down the subtree. No OnDeleteMetaObject cascade here:
	// the metadata is wholly replaced, and the incoming application reconciles against
	// the old one during the DDL update. (ibValueMetaObject::ClearSubtree can fire
	// the delete events explicitly before a load, if a caller ever wants that.)
	// keepPinned: the predefined application module is bound to the root for
	// life — drop only the loaded tree, keep it so the metadata finder (and the
	// debugger's EditModule) can still resolve it after reload.
	m_rootObject->RemoveAllChildren(true);
	return true;
}

bool ibMetaDataApplicationFile::LoadApplicationFromBuffer(const ibMemoryBuffer& buffer)
{
	// Close the old tree's run-state first (unregisters its ctors). For the
	// storage subclass this is virtual and also closes the saved baseline, which
	// the post-load RunDatabase re-runs — leaving that orchestration intact. We
	// do NOT pre-clear the tree: LoadRootTree builds a fresh detached root and
	// only swaps it in on success, so a failed load leaves the old tree's data
	// in place (all-or-nothing) instead of wiping it up front.
	if (IsOpen()) {
		if (!CloseDatabase(ibRuntimeRequest(forceCloseFlag))) {
			ibASSERT_MSG(false, "CloseDatabase() == false");
			return false;
		}
	}

	ibReaderMemory readerData(buffer);

	if (readerData.eof())
		return false;

	// Detached-root: on failure the live tree is untouched; on success the old
	// root is swapped out and released inside LoadRootTree.
	return LoadRootTree(g_metaApplicationMetadataCLSID, readerData);
}

ibValueMetaObjectApplication* ibMetaDataApplicationFile::BuildFreshRoot()
{
	// Same root setup the ctor gives m_rootObject — OnCreateMetaObject wires the
	// application-module property + any predefined children — minus the default
	// Language: LoadSubtree re-creates the serialized Language (and every top-level
	// object) as it loads. Returned at refcount 0 — the caller's ibValuePtr adopts it.
	auto* root = new ibValueMetaObjectApplication();
	if (root->OnCreateMetaObject(this, newObjectFlag)) {
		if (!root->OnLoadMetaObject(this)) {
			ibASSERT_MSG(false, "BuildFreshRoot: OnLoadMetaObject() == false");
		}
	}
	root->InvalidateNames();
	return root;
}

bool ibMetaDataApplicationFile::LoadRootTree(const ibClassId& clsid, ibReaderMemory& readerData)
{
	// Header (sign + application guid + the format the tree is written in) leads the tree blob in the same stream — read
	// and validate it here so the common-tree blob stays self-describing (was the separate LoadHeader). The application's
	// compatibility version is not here: it lives in the common object's data.
	//
	// 🛑 BYTES THIS BUILD CANNOT READ ARE REFUSED IN WORDS — never a quiet false. Every caller hands in
	// a blob it has already checked is not empty, so a missing header, a foreign sign or a missing
	// application block means one thing: another format. Returned as false, the studio's start
	// swallowed it and opened the DEFAULT application over an old base — an empty tree that one
	// "Update database" would have written over the real one (2026-09-28, a base of
	// 2026-09-27). Raised, it reaches the start's message box and every menu's error window.
	// ⚠ AN OLDER APPLICATION IS NOT THIS: its tree is brought up to this format (UpgradeFormat, below) and it runs as the
	// compatibility version it asks for — only bytes that are no application at all are refused here.
	const auto unreadable = []() {
		ibBackendException::Error(_("This is not an application of this platform: its header is missing or signed "
			"otherwise. Nothing was loaded."));
	};
	// …and a header that is right over a tree kept where this build does not look: an application, a different build's.
	const auto elsewhere = []() {
		ibBackendException::Error(_("This application was written by a different build, which kept its tree where this "
			"one does not look. Nothing was loaded."));
	};
	unsigned int formatVersion = 0;
	{
		std::shared_ptr<ibReaderMemory> headerReader(readerData.open_chunk(eHeaderBlock));
		if (!headerReader || headerReader->elapsed() < (int)sizeof(std::uint64_t) || headerReader->r_u64() != sign_metadata)
			unreadable();
		ibString metaGuid;
		headerReader->r_stringZ(metaGuid);
		const ibFormatStamp stamp = ibFormatStamp::Read(*headerReader);
		stamp.Check(kApplicationFormatVersion);
		formatVersion = stamp.GetVersion();
	}

	// Application is a single kind (MD_MTD == the passed clsid == GetClassType()), so the
	// data block IS keyed by the passed clsid — no external/base split like DataTool/Report.
	std::shared_ptr<ibReaderMemory> readerMemory(readerData.open_chunk(clsid));

	if (!readerMemory)
		elsewhere();

	std::uint64_t meta_id = 0;
	std::shared_ptr <ibReaderMemory> readerMetaMemory(readerMemory->open_chunk_iterator(meta_id));

	if (!readerMetaMemory)
		return true; // empty application — keep the existing root

	// Parse the stream into the universal structure tree. readerMetaMemory is the
	// root's INNER content ({ eDataBlock, eChildBlock }) — clsid/metaId already
	// peeled above — so the binary provider reads exactly what BuildDataNode wrote.
	ibValuePtr<ibValueMetaObjectApplication> fresh(BuildFreshRoot()); // adopt (refcount 0 -> 1)
	if (!fresh)
		return false;
	ibDataNode rootNode(clsid, (ibMetaId)meta_id);
	ibBinaryProvider provider;
	provider.Read(*readerMetaMemory, rootNode);
	UpgradeFormat(formatVersion, rootNode);

	// Detached-root atomic swap: apply into the freshly-built root, not the live one.
	// ApplyDataNode throws ibBackendException on a factory miss or bad data — on a
	// throw the fresh root is discarded and m_rootObject is untouched
	// (all-or-nothing). On success, swap it in and release the old root. The caller
	// has already closed the old tree's run-state (or it was never run), so the
	// DecrRef below can't leave dangling entries in the active image's factory.
	try {
		fresh->ApplyDataNode(rootNode);
	}
	catch (const ibCoreException& err) {
		// ⭐ THE ENGINE'S WORDS REACH THE USER — the twin of the report / data-tool catches.
		// An application that refuses to load is the costliest of the three to face in silence.
		ibJournalError(ibT("metadata.application"),ibT("%s"), err.GetErrorDescription());
		return false; // fresh (ibValuePtr) discards the root automatically
	}

	// Swap: the ibValuePtr assignment releases the old root (DecrRef -> cascade) and
	// IncrRefs the fresh one; the local `fresh` drops its own ref at scope exit, so
	// m_rootObject ends as the sole owner. No manual refcount.
	m_rootObject = fresh;

	// ⭐ AND EVERYONE WATCHING IS TOLD IT IS READ IN — the stage a tree answers by drawing the
	// whole thing. Said HERE rather than by each caller of the load, because there are several
	// (a file, the database, a fresh root) and a stage nobody sends is a stage that does not exist.
	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Loaded, GetRootMetaObject());
	return true;
}

//**************************************************************************************************
//*                                          ApplicationMetadata                                   *
//**************************************************************************************************

bool ibMetaDataApplication::OnInitialize(const int flags)
{
	m_metaGuid = ibGuid::newGuid();

	if (!ibMetaDataApplicationStorage::TableAlreadyCreated())
		return false;

	// (The debug server is the base's — ibApplicationInstance::CreateActiveMetaData makes it before this runs: a
	// replaced application goes with its last holder, and the debugger must not go with it.)

	if (!LoadDatabase())
		return false;

	// Localization: pin the application's main language code (metadata
	// short-code form ru/en/uk) into the translate state of whoever loads
	// it — the base's opening. Every session takes its base's in CompileRoot;
	// the user's preferred language is assigned by SetUserInfo on
	// authentication and wins.
	ibBackendLocalization::SetUserLanguage(GetLangCode());

	if ((flags & _app_start_create_debug_server_flag) != 0) {
		// wait=true blocks bootstrap until the studio's debugClient
		// connects (OnStart must not run before breakpoints arrive).
		debugServer->CreateServer(defaultHost, ibPort::Debugger.m_first, true);
	}

	return true;
}

ibMetaDataApplication::~ibMetaDataApplication() = default;

/////////////////////////////////////////////////////////////////////////////////////////////////////

ibMetaDataApplication::ibMetaDataApplication(ib::AppDataCtorToken owner) :
	ibMetaDataApplicationFile(), m_owner(owner), m_applicationNew(true)
{
	m_applicationInstance = owner.GetApplicationInstance();
}

//**************************************************************************************************
//*                                          ApplicationSaveMetadata                               *
//**************************************************************************************************

bool ibMetaDataApplicationStorage::OnInitialize(const int flags)
{
	m_metaGuid = ibGuid::newGuid();

	// (Its tables are the base's, made as it opens — ibApplicationInstance::Open.)

	// Studio-side debugger client — the studio's session's own application holds it, as it holds everything it edits.
	m_debugClient.reset(new ibDebuggerClient(this));

	// Load database
	if (!LoadDatabase())
		return false;

#pragma region access
	// ⭐ REFUSED, NOT FALSE: the refusal goes up through the login, which tells the person in its words (ibClientHost's
	// login: Failed, "Could not log in: …"). Thrown and swallowed here, the start answered only that it was refused, and
	// the studio closed without a word on a person without the right to it (2026-12-18).
	if (!AccessRight_Administration())
		ibBackendAccessException::Error();
#pragma endregion

	// Localization: pin the process-wide default to the application's
	// main language code — studio always works with the editorial
	// baseline of the application regardless of OS locale.
	ibBackendLocalization::SetUserLanguage(GetLangCode());

	return true;
}

bool ibMetaDataApplicationStorage::OnDestroy()
{
	m_debugClient.reset();
	return true;
}

////////////////////////////////////////////////////////////////////////////////

ibMetaDataApplicationStorage::ibMetaDataApplicationStorage(ib::AppDataCtorToken owner) :
	ibMetaDataApplication(owner),
	m_applicationMetadata(MakeShared<ibMetaDataApplication>(owner)) {
	// Studio-edit application carries a compile-value cache + its module-manager —
	// built with the runtime image (CreateStudioCache below); callsites gate on
	// `if (auto* cc = metaData->GetCompileCache())` rather than appData->StudioMode().
}

// Studio-edit application: compile cache + its module-manager (bound to the common
// metaobject, rebuilt fresh with the image each run). Built by the image ctor; dropping
// the image releases the manager (RAII → DestroyMainModule).
std::unique_ptr<ibCompileValueCache> ibMetaDataApplication::CreateStudioCache()
{
	if (m_owner.GetSessionKind() != ibSessionKind::Studio)
		return nullptr;
	auto cache = std::make_unique<ibCompileValueCache>();
	cache->SetModuleManager(new ibValueModuleManagerStudio(this, GetRootMetaObject()));
	return cache;
}

ibMetaDataApplicationStorage::~ibMetaDataApplicationStorage() = default;   // the database's copy goes with its last holder

////////////////////////////////////////////////////////////////////////////////////////////////////

bool ibMetaDataApplicationStorage::LoadDatabase(int flags)
{
	// The database's copy is read here once, the first time; a rollback leaves it as it is (the database still
	// publishes it), and an apply replaces it whole — never re-read in place under the sessions working in it.
	if (m_applicationMetadata->IsOpen() || m_applicationMetadata->LoadDatabase(onlyLoadFlag)) {

		//close if opened
		if (ibMetaDataApplication::IsOpen()
			&& !CloseDatabase(ibRuntimeRequest(forceCloseFlag))) {
			return false;
		}

		if (ibMetaDataApplication::LoadDatabase()) {
			Modify(!CompareMetadata(GetApplication()));
			if (m_applicationNew)
				SaveDatabase(saveApplicationFlag);
			m_applicationNew = false;
			return true;
		}
	}

	return false;
}

bool ibMetaDataApplicationStorage::RestoreDataFromBuffer(const ibMemoryBuffer& buffer)
{
	ibReaderMemory reader(buffer);

	// The form of the dates in the rows (chunk 3, DumpDataToBuffer) — the one this build writes, or the dump is
	// another build's and is refused whole.
	std::uint32_t form = 0;
	ibMemoryBuffer bufferForm;
	if (reader.r_chunk(3, bufferForm)) {
		ibReaderMemory readerForm(bufferForm);
		form = readerForm.r_u32();
	}
	if (form != static_cast<std::uint32_t>(ibDataMover::DateForm::DateTime))
		ibBackendException::Error(_("The data was saved by another build (date form %u) that this build cannot read. Nothing was loaded."), form);

	// THE ROWS ARE LOADED WHOLE OR NOT AT ALL: one transaction over every table, undone by the scope on any way out but the
	// last. Each statement used to be one of its own, and a loading that stopped left the tables before it filled.
	ibConnectionScope scope;
	scope.SafeBeginTransaction();

	//common data
	ibMemoryBuffer bufferData;

	if (reader.r_chunk(1, bufferData)) {

		// The SAME snapshot the dump used — read each table's rows back by its metaId and RESTORE through
		// the L3-3 mover (UPSERT / INSERT / external-UPDATE chosen off the structure).
		const ibSchemaSnapshot snapshot = m_applicationMetadata->BuildSchemaSnapshot();

		ibReaderMemory readerData(bufferData);
		for (const ibSchemaTable& table : snapshot.Tables()) {
			if (table.m_columns.empty())   // a pure scaffold / seed table (an enum) — no data to move
				continue;
			ibMemoryBuffer tableBuffer;
			if (readerData.r_chunk(table.m_id, tableBuffer)) {
				ibReaderMemory rows(tableBuffer);
				if (!ibDataMover::Restore(table, rows))
					return false;
			}
		}
	}

	//sequence
	ibMemoryBuffer bufferSequence;

	if (reader.r_chunk(2, bufferSequence)) {
		ibReaderMemory readerSequence(bufferSequence);
		LoadSequenceFromBuffer(readerSequence);
	}

	scope.SafeCommitTransaction();
	return true;
}

bool ibMetaDataApplicationFile::SaveApplicationToBuffer(ibMemoryBuffer& buffer)
{
	//common data
	ibWriterMemory writer;

	//Save common object (header is written inside SaveRootTree)
	if (!SaveRootTree(g_metaApplicationMetadataCLSID, writer, saveToFileFlag))
		return false;

	buffer = writer.buffer();
	return true;
}

bool ibMetaDataApplicationStorage::DumpDataToBuffer(ibMemoryBuffer& buffer)
{
	ibWriterMemory writer;

	//common data
	ibWriterMemory writerData;

	// ONE source of truth: the whole application's structure — the SAME snapshot the DDL differ consumes —
	// drives the data dump too. Every declared table SELECTs its rows through the L3-3 mover, framed by
	// the table's metaId (a pure scaffold / seed table, e.g. an enum, is skipped).
	const ibSchemaSnapshot snapshot = m_applicationMetadata->BuildSchemaSnapshot();
	for (const ibSchemaTable& table : snapshot.Tables()) {
		if (table.m_columns.empty())
			continue;
		ibWriterMemory tableWriter;
		if (!ibDataMover::Dump(table, tableWriter))
			return false;
		writerData.w_chunk(table.m_id, tableWriter.buffer());
	}

	writer.w_chunk(1, writerData.buffer());

	//sequence 
	ibWriterMemory writerSequence;
	if (SaveSequenceToBuffer(writerSequence))
		writer.w_chunk(2, writerSequence.buffer());

	// The form of the dates in chunk 1 (ibDataMover::DateForm): an ibDateTime's count.
	ibWriterMemory writerForm;
	writerForm.w_u32(static_cast<std::uint32_t>(ibDataMover::DateForm::DateTime));
	writer.w_chunk(3, writerForm.buffer());

	buffer = writer.buffer();
	return true;
}

bool ibMetaDataApplicationFile::SaveRootTree(const ibClassId& clsid, ibWriterMemory& writerData, int flags)
{
	// Header (sign + application guid + the format the tree is written in) leads the tree blob (was the separate SaveHeader).
	{
		ibWriterMemory headerWriter;
		headerWriter.w_u64(sign_metadata); //sign
		headerWriter.w_stringZ(m_rootObject->GetDocPath()); //guid conf
		ibFormatStamp(kApplicationFormatVersion).Write(headerWriter);
		writerData.w_chunk(eHeaderBlock, headerWriter.pointer(), headerWriter.size());
	}

	// Top-level structure builder: the tree is built into a universal ibDataNode
	// (BuildDataNode, which fills the root's clsid/metaId from the object itself) and
	// serialized through the binary provider.
	(void)clsid; // root identity now comes from the object, not this hint
	ibDataBuilder builder;
	if (!m_rootObject->BuildDataNode(builder.Root(), flags))
		return false;

	// The provider writes the root's INNER content; the container owns the identity frame.
	// Wrap it in chunk(clsid){ chunk(metaId){ inner } } — exactly what LoadRootTree peels
	// (open_chunk(clsid) -> open_chunk_iterator(metaId) -> provider.Read). Identity comes
	// from the built root, mirroring how children are framed inside the tree.
	ibBinaryProvider provider;
	ibWriterMemory innerWriter;
	if (!builder.Save(provider, innerWriter))
		return false;

	ibWriterMemory metaWriter;
	metaWriter.w_chunk((std::uint64_t)builder.Root().GetMetaId(), innerWriter.pointer(), innerWriter.size());
	writerData.w_chunk((std::uint64_t)builder.Root().GetClsid(), metaWriter.pointer(), metaWriter.size());

	// ⭐ …and that it has been written out. A watcher shows this as "no longer modified"; nothing
	// in the tree changed, which is why this is a stage of its own and not MetaDataChanged.
	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Saved, GetRootMetaObject());
	return true;
}

bool ibMetaDataApplicationStorage::DeleteRootTree(const ibClassId& clsid)
{
	// Deleted-node purge is owned by the node (ibValueMetaObject::DeleteSubtree).
	return m_rootObject->DeleteSubtree();
}



//**************************************************************************************************
//*      the three application verbs — see the note in metadataApplication.h                   *
//**************************************************************************************************

// ⭐ WHY IT WAS NOT SAVED — in the words of the objects that refused, which are in the ledger; the step has none of its own.
// Said here for both doors: the save's tool gathered the ledger itself and the apply answered "Failed to save the
// application." alone, with advice about a base somebody holds (2026-12-30: a register with no recorder).
static ibString GetSaveRefusal()
{
	ibString said;
	for (const ibRestructureInfo::Entry& entry : ibMetaDataApplicationBase::GetRestructureInfo())
		if (entry.type == ibRestructure::error)
			said += (said.IsEmpty() ? ibString() : ibString(ibT("\n"))) + entry.descr;
	return said.IsEmpty() ? ibString(_("Failed to save the application.")) : said;
}

bool ibMetaDataApplicationBase::SaveApplication(ibString& refusal)
{
	if (!IsEditable()) {
		refusal = _("This application is open for reading only.");
		return false;
	}

	try {
		// THE DISKETTE IS ONE CALL. It persists the application so it survives a re-login and leaves
		// the LIVE one alone — that is what applying is for, and they are two buttons because they are
		// two intentions.
		//
		// 🛑 AND IT PASSES defaultFlag, WHICH IT STOPPED DOING FOR TWO DAYS. saveApplicationFlag does not
		// mean "the text changed"; it is what opens the RESTRUCTURE branch in OnSaveDatabase, and
		// handing it to a plain save turned the diskette into a full apply — ten CREATE TABLE and six
		// ALTER TABLE during saves alone (measured by DitriXNew, 2026-09-05, issue #85). Worse, it
		// took the SAFEGUARD with it: ApplyApplication's own step 1 called this same road, so the
		// consent point below was offered a ledger for work it had already committed.
		//
		// ⭐ THE CACHE IS RETIRED BY THE KEY, NOT BY THIS FLAG. An AOT row is keyed by the build stamp
		// and the APPLICATION DIGEST, and the digest moves only when a restructure succeeds — so a
		// plain save leaves every row still true, which is correct: the runtime reads `application`, and a
		// plain save does not publish it. Chasing a stale row from here was solving a problem the key
		// already solves, and it cost the two things above.
		if (!SaveDatabase(defaultFlag)) {
			refusal = GetSaveRefusal();
			return false;
		}
	}
	catch (const ibCoreException& e) {
		refusal = e.GetErrorDescription();
		return false;
	}

	return true;
}

bool ibMetaDataApplicationBase::ApplyApplication(ibString& refusal,
	const std::function<bool(const ibRestructureInfo&)>& decide)
{
	if (!IsEditable()) {
		refusal = _("This application is open for reading only.");
		return false;
	}

	// ⭐ THE BASE HOLDS THIS APPLICATION ALREADY — the question app_run asks before it launches. Nothing to apply is
	// nothing to do: it took the base in single-user mode, rewrote the whole application and restructured nothing, about eight
	// seconds each, and the file grew by what it rewrote (measured 2026-10-30: 35.1 to 41.5 MB over three applies).
	if (!IsModified() && IsApplicationSave()) {
		GetRestructureInfo().Clear();
		return true;
	}

	try {
		// 0 — ⭐ SINGLE-USER MODE BEFORE THE WORK, WHEN THE STRUCTURE MOVES (#404). The first batch with DDL used
		// to be the first to ask (ibStructureBatch::Flush) — 45 to 70 seconds into an apply on a real base,
		// after the save below and the diff — and a session that connected in that window threw the whole
		// apply away. Whether the structure moves is known now, from the application in memory (the
		// differ's own snapshots, compared), so the refusal comes at once and the base stays closed to
		// newcomers until the apply ends. A code-only apply asks nothing, as before.
		//
		// THE SESSION'S OWN SINGLE-USER MODE, the one a script sets (ibSession::SetSingleUser) - not the gate's: every
		// save lets the gate's go (ibStructureBuilder::OnAfterSave), and step 1 is a save of its own. The gate finds
		// this one held and leaves it; the scope lets it go however the apply ends, as the gate lets its own go.
		// Refused in the session's words, which the catch below hands back.
		const ibSingleUserScope singleUser(IsDynamicUpdateAvailable() ? nullptr : ibSession::Current());

		// 1 — the application itself, PERSISTED AND NOTHING MORE. The restructure is steps 2-5,
		// and it is the whole reason this verb is separate from the save above.
		//
		// 🛑 THIS CARRIED saveApplicationFlag FOR TWO DAYS, and that made the apply do everything TWICE:
		// SaveDatabase is OnBefore + OnSave + OnAfter, the same trio spelled out below, so the DDL
		// ran here, `application` was published here, and the baseline was re-read here. By the time step
		// 4 offered "the one moment 'no' is free", baseline and target were equal and the ledger it
		// showed was empty. The consent point guarded nothing, and `app_apply {confirm: false}` —
		// documented as the only way to see the DDL in advance — could not work by construction.
		if (!SaveDatabase(defaultFlag)) {
			refusal = GetSaveRefusal();
			return false;
		}

		// …AND THE SCENARIOS IT LEAVES BEHIND, looked for before the base is held: written apart from the application, one that names
		// what this application has no more is run by nobody until somebody runs it. Said in the ledger below.
		const std::vector<ibDiagnostic> behind = ibMetaDataScenario::CheckAttached();

		// 2 — open the apply, AND SAY SO. Whoever asked for this knows already; whoever did NOT is the
		// reason the signal exists — the schema is about to move under them.
		//
		// ⭐⭐ THE ANSWER COMES BACK EITHER WAY (Max, 2026-09-01: *"you still get the event that says
		// the application was updated, or was not updated, and you cannot interrupt it — it is simply
		// a notification that arrives"*). A watcher that stopped reading on `Applying` has to be let go
		// on BOTH branches, so the pair is closed by a guard rather than by remembering to say it at
		// each of the exits below — two of which are throws.
		//
		// ⚠ WHAT CHANGED GOES TO THE CALLER ONLY, through `decide`. These two carry the application
		// root and nothing else: a watcher that did not start this has no business reading a ledger it
		// cannot act on, and re-reading is the only thing it can do about the news.
		struct ibApplyOutcome {
			ibMetaDataApplicationBase* const m_config;
			bool m_applied = false;
			~ibApplyOutcome() {
				m_config->MetaObjectStage(m_applied
					? ibMetaDataNotifier::ibMetaStage::Applied
					: ibMetaDataNotifier::ibMetaStage::Reverted, m_config->GetRootMetaObject());
			}
		} outcome{ this };

		MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Applying, GetRootMetaObject());

		if (!OnBeforeSaveDatabase(saveApplicationFlag)) {
			refusal = _("The update could not be started.");
			return false;
		}

		// 3 — do it; the restructure ledger fills here
		const bool saved = OnSaveDatabase(saveApplicationFlag);
		for (size_t i = 0; i < behind.size(); ++i)
			if (i == 0 || behind[i].m_moduleName != behind[i - 1].m_moduleName)   // the first thing each says; it holds nothing up
				GetRestructureInfo().AppendWarning(ibString::Format(_("The scenario '%s' does not compile any more: line %u, %s"),
					behind[i].m_moduleName, behind[i].m_line, behind[i].m_message));

		// 4 — ⭐ THE ONE MOMENT "NO" IS FREE, and it belongs to WHOEVER CALLED. The ledger is
		// complete and the transaction is still open, which is why the studio can show it and be
		// answered — and why an assistant answers from an argument instead. A caller that declines gets
		// everything rolled back and keeps the ledger it declined: a real pass, not a rehearsal
		// (schemaSnapshot.h explains why the differ has no rehearsal mode).
		//
		// ⚠ THE DATABASE IS HELD WHILE THIS RUNS. It must answer at once — a dialog is the outer
		// limit, and anything that asks back over a socket holds the base open while it waits.
		const bool declined = saved && decide
			&& !decide(ibMetaDataApplicationBase::GetRestructureInfo());

		// 5 — commit or roll back. Reached on BOTH branches: this is what closes the transaction, so a
		// path that skipped it would leave the database open.
		if (!OnAfterSaveDatabase(declined || !saved, saveApplicationFlag) || !saved) {
			refusal = _("Failed to update the database.");
			return false;
		}

		// A DECLINE IS NOT A FAILURE — it did exactly what was asked. Reported apart from one, or a
		// caller cannot tell whether to fix something or simply to say yes.
		if (declined) {
			refusal = _("Rolled back - nothing was applied.");
			return false;
		}

		// …and it is done. Said by the guard on the way out, so `Applied` cannot arrive for an apply
		// that did not happen — which is the whole value of it to a watcher that did not start it.
		outcome.m_applied = true;
	}
	catch (const ibCoreException& e) {
		// OnSaveDatabase self-rolls-back and releases single-user mode on a thrown DDL error (its own
		// try/catch), so there is no transaction left open here — only a message to carry out.
		refusal = e.GetErrorDescription();
		return false;
	}
	catch (const std::exception& e) {
		refusal = ibString::FromUTF8(e.what());
		return false;
	}

	return true;
}

bool ibMetaDataApplicationBase::RollbackApplication(ibString& refusal)
{
	if (!IsEditable()) {
		refusal = _("This application is open for reading only.");
		return false;
	}

	if (!RollbackDatabase()) {
		refusal = _("The application could not be taken back from the database.");
		return false;
	}

	// ⭐⭐ AND NOW EVERYONE IS TOLD IT IS READ IN AGAIN.
	//
	// 🛑 THIS USED TO SAY NOTHING, on the reasoning that RollbackDatabase closes, clears, loads and
	// runs — so each of those four announces its own stage and a navigator rebuilds because it
	// HEARD. Every step of that is true and the result was still an empty tree: the rows went with
	// the clear and nothing put them back (Max, 2026-09-01: *"the tree clears, the event is there,
	// it just does not refill — press the × in the search box and the tree comes back"*, which is
	// the proof that the metadata was fine and only the signal was missing).
	//
	// A ROLLBACK IS ONE ACT, and this is the verb that knows it finished. Relying on the stages of
	// its parts means relying on every one of those paths to have kept its announce — and one of
	// them has not.
	//
	// ⚠ Harmless if a part did announce: the stage a tree answers by re-reading is idempotent, and
	// a second full read costs one draw.
	//
	// ⭐ AND IT IS ITS OWN STAGE. `Reverted` says what actually happened — this application is the
	// database's again — where `Run` would only say that something is running, which was already
	// true a moment before. A watcher that wants to tell a rollback from an ordinary load can;
	// one that does not care answers them the same way, which the navigator does.
	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Reverted, GetRootMetaObject());
	return true;
}
