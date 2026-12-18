////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : external metaData - for dataTools, reports
////////////////////////////////////////////////////////////////////////////

#include "metadataReport.h"
#include "backend/appData.h"
#include "backend/metaCollection/metaTemplateObject.h"     // the composer ibOpenReportOver declares

ibMetaDataReport::ibMetaDataReport() : ibMetaData(),
m_ownerMeta(nullptr),
m_moduleManager(nullptr),
m_rootObject(nullptr),
m_version(version_oes_last)
{
	// Compile cache (studio mode only) is built by the image ctor via
	// CreateCompileCache() below — see ibMetaDataDataTool.

	//create main metaObject
	m_rootObject = new ibValueMetaObjectExternalReport();
	ibNameRequest request;
	request.m_clsid = g_metaExternalReportCLSID;
	request.m_prefix = m_rootObject->GetClassName();
	m_rootObject->SetName(ibMetaData::GetNewName(nullptr, request));

	if (m_rootObject->OnCreateMetaObject(this, newObjectFlag)) {
		if (!m_rootObject->OnLoadMetaObject(this)) {
			ibASSERT_MSG(false, "m_rootObject->OnLoadMetaObject() == false");
		}
	}

	m_rootObject->InvalidateNames();
	// m_rootObject is an ibValuePtr — the assignment above already holds the ref.

	// ⚠ NO MODULE MANAGER YET — it is built where the report first runs (RunDatabase), on whichever road it came:
	// the loader holds this container by then (ibMetaData::MakeShared), and the object the manager makes takes its
	// own reference to it. Built here, it held nothing — nothing holds a container while it is being constructed —
	// and a report made in memory (a cell's detail: gridBoxDetail) closed under its own open form.

	m_ownerMeta = this;
}

ibMetaDataReport::ibMetaDataReport(ibMetaData* metaData, ibValueMetaObjectReport* srcReport) : ibMetaData(),
m_ownerMeta(nullptr),
m_moduleManager(nullptr),
m_rootObject(srcReport),
m_version(version_oes_last)
{
	// m_rootObject (ibValuePtr) holds the member ref beside the application's own.
	m_rootObject->InvalidateNames();

	m_ownerMeta = metaData;
}

ibMetaDataReport::~ibMetaDataReport()
{
	if (m_rootObject->IsExternalCreate()) {

		// Release the manager first, while the root is still alive — the manager
		// references the root via m_objectValue, and its dtor runs DestroyMainModule
		// (RAII). The ibValuePtr assignment to nullptr is the release.
		m_moduleManager = nullptr;

		//clear data
		if (!ClearDatabase()) {
			ibASSERT_MSG(false, "ClearDatabase() == false");
		}

		// m_rootObject (ibValuePtr) releases the root after this body.
	}
}

ibValueMetaObjectReport* ibMetaDataReport::GetReport() const
{
	return m_rootObject; // ibValuePtr operator T*
}

const ibValueMetaObject* ibMetaDataReport::GetRootMetaObject() const
{
	return m_rootObject; // ibValuePtr operator T* -> upcast to base
}

ibValueMetaObject* ibMetaDataReport::GetRootMetaObject()
{
	return m_rootObject;
}

bool ibMetaDataReport::LoadDatabase()
{
	return RunDatabase();
}

bool ibMetaDataReport::SaveDatabase()
{
	return true;
}

bool ibMetaDataReport::ClearDatabase()
{
	// Full force-replace unload: just drop the tree — owning handles cascade the
	// destruction. No OnDeleteMetaObject cascade (metadata is wholly replaced;
	// reconciliation happens on the next load). ClearSubtree is available if a
	// caller ever wants to fire the delete events explicitly before a load.
	// keepPinned: predefined object/manager modules are bound to the root for life.
	m_rootObject->RemoveAllChildren(true);
	return true;
}

////////////////////////////////////////////////////////////////////

ibString ibMetaDataReport::GetLangCode() const
{
	return activeMetaData->GetLangCode();
}

////////////////////////////////////////////////////////////////////

std::unique_ptr<ibCompileValueCache> ibMetaDataReport::CreateStudioCache()
{
	// Studio mode only; an external report additionally owns a module-manager (bound
	// to its object module). Called by the image ctor.
	if (!appData->StudioMode())
		return nullptr;
	auto cache = std::make_unique<ibCompileValueCache>();
	if (m_rootObject->IsExternalCreate())
		cache->SetModuleManager(new ibValueModuleManagerStudio(this, m_rootObject->GetObjectModule()));
	return cache;
}

bool ibMetaDataReport::RunDatabase(const ibRuntimeRequest& request)
{
	// RunSubtree fires the root's own OnBeforeRun/OnAfterRun + every descendant.
	// CreateMainModule/StartMainModule stay interleaved between the two phases.
	// Transactional like ibMetaDataApplicationFile::RunDatabase via LoadGuard: it
	// CREATES the runtime image and drops it on ANY exit that isn't Commit() — a failed
	// return OR a raised exception (exception == rollback) — so a partial run leaves the
	// metadata closed (the load "never happened"). StartMainModule runs during the build
	// (it reads the compile cache through GetCompileCache() = the live image); Commit()
	// keeps the image only once it has succeeded, so a failed start rolls back cleanly.
	LoadGuard load(this);

	if (m_rootObject->IsExternalCreate()) {

		// The runtime module manager, on the root it runs — born here, on the first run of this root: the loader
		// holds the container by now, so the object can take its own reference (see the ctor).
		if (m_moduleManager == nullptr) {
			m_moduleManager = new ibValueModuleRuntimeManagerExternalReport(weak_from_this().lock(), m_rootObject);
			m_moduleManager->InvalidateNames();
		}

		// The studio module-manager (for the report's compile cache) was already
		// built by the image ctor via CreateStudioModuleManager() — shared modules
		// register into it during RunSubtree(true) below.
		if (!m_rootObject->RunSubtree(request.m_flags, ibValueMetaObject::ibRunPhase::Before))
			return false;

		if (auto* cc = GetCompileCache()) {
			if (auto* mgr = cc->GetModuleManager())
				mgr->CreateMainModule();
		}

		if (m_moduleManager->CreateMainModule()) {
			if (!m_rootObject->RunSubtree(request.m_flags, ibValueMetaObject::ibRunPhase::After))
				return false;
			if (!m_moduleManager->StartMainModule(request))
				return false;
			load.Commit();   // keep the image → report is now open
			return true;
		}
		return false;
	}
	else if (!m_rootObject->IsExternalCreate()) {

		if (!m_rootObject->RunSubtree(request.m_flags, ibValueMetaObject::ibRunPhase::Before))
			return false;

		if (!m_rootObject->RunSubtree(request.m_flags, ibValueMetaObject::ibRunPhase::After))
			return false;

		load.Commit();
		// ⭐ ALIVE — said after Commit, because a run that did not survive its own phases never
		// happened. The mirror of Closed below.
		MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Run, GetRootMetaObject());
		return true;
	}

	return false;
}

bool ibMetaDataReport::CloseDatabase(const ibRuntimeRequest& request)
{
	// 🛑 A FAILED OPEN IS CLOSED BY THE SAME ROAD, and it must not be a trap (Max, 2026-08-20: "it
	// crashes so that you cannot even close the base afterwards"). When LoadFromFile refuses — an
	// old file, a record this build no longer understands — the framework rolls the document back,
	// and the rollback ends HERE, on a container that never opened.
	//
	// ⭐ THE ASSERT STAYS, THE EXIT HAPPENS ANYWAY (Max: "let it warn me there is an error, and let
	// it still come out — in the studio while debugging I want to know; in the runtime it does not
	// matter"). Debug tells the developer, Release closes silently, and neither traps the user:
	// nothing to close IS a successful close — the rule the destructors in this tree already follow.
	ibASSERT(IsOpen());
	if (!IsOpen())
		return true;

	// ⭐⭐ THE WHOLE CONTAINER IS GOING — said BEFORE the teardown, for the same reason `Removed`
	// is: a watcher's business with this is to shut what it is showing OF the tree, and after
	// CloseSubtree there is nothing left to find. This one signal replaces the per-NODE close
	// that used to run inside every object's OnAfterCloseMetaObject.
	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Closed, GetRootMetaObject());

	if (!ExitMainModule(request))
		return false;

	// CloseSubtree closes every descendant then the root's own hook (bottom-up);
	// it self-skips a deleted node.
	if (!m_rootObject->CloseSubtree(ibValueMetaObject::ibRunPhase::Before))   // un-resolve
		return false;

	// Symmetric to RunDatabase — tear down + release the studio manager.
	if (auto* cc = GetCompileCache()) {
		if (auto* mgr = cc->GetModuleManager())
			mgr->DestroyMainModule();
		cc->SetModuleManager(nullptr);
	}

	if (!m_rootObject->CloseSubtree(ibValueMetaObject::ibRunPhase::After))    // un-register
		return false;

	m_image.reset();   // drop the runtime image ⇒ closed (frees ctors + modules + cache)
	return true;
}

#include <fstream>
#include <filesystem>

#include "core/fileSystem.h"             // ibPathOf
#include "backend/backend_exception.h"   // catch ibBackendException at the LoadRootTree boundary
#include "core/serialize/dataBuilder.h"  // ibDataBuilder / ibBinaryProvider — top-level structure builder
#include "backend/temp/tempStorage.h"       // ibTempFile — LoadFromTempFile

ibValueMetaObjectReport* ibMetaDataReport::BuildFreshRoot()
{
	// Mirror the ctor's external-root setup — the module manager is a runtime concern
	// (CreateObjectExtValue / CreateMainModule), not touched by LoadSubtree, built by
	// the run after the swap. Returned at refcount 0 — the caller's ibValuePtr adopts it.
	auto* root = new ibValueMetaObjectExternalReport();
	ibNameRequest request;
	request.m_clsid = g_metaExternalReportCLSID;
	request.m_prefix = root->GetClassName();
	root->SetName(ibMetaData::GetNewName(nullptr, request));
	if (!root->OnCreateMetaObject(this, newObjectFlag)) {
		// ⚠ RELEASED BY THE RUNTIME, not by `delete`. It IS at refcount 0 and nobody adopted it —
		// but a runtime value is destroyed THROUGH the count that owns it, never past it, and that
		// is now said in the language rather than in a comment (ibBackendRuntimeOwned). The handle
		// adopts it (1) and lets go at the end of this scope (0), which destroys it the ordinary way.
		ibValuePtr<ibValueMetaObjectExternalReport> discard(root);
		return nullptr;
	}
	if (!root->OnLoadMetaObject(this)) {
		ibASSERT_MSG(false, "BuildFreshRoot: OnLoadMetaObject() == false");
	}
	root->InvalidateNames();
	return root;
}

bool ibMetaDataReport::LoadFromFile(const ibString& strFileName)
{
	// Read the whole file up front — no tree is touched until the bytes are in
	// hand, so a read failure leaves the current report intact.
	std::ifstream in(strFileName.ToStdString(), std::ios::in | std::ios::binary);
	if (!in.is_open())
		return false;
	in.seekg(0, in.end);
	std::streamsize fsize = in.tellg();
	in.seekg(0, in.beg);
	ibMemoryBuffer tempBuffer(fsize);
	in.read((char*)tempBuffer.GetWriteBuf(fsize), fsize);
	tempBuffer.UngetWriteBuf(fsize);
	in.close();

	return LoadFromBuffer(tempBuffer, strFileName);
}

bool ibMetaDataReport::LoadFromTempFile(const ibString& id)
{
	// The parts read in order, whole — as the disk's file is read up front.
	const ibTempFile file(id);
	if (!file.IsOpened())
		return false;

	ibMemoryBuffer tempBuffer;
	ibMemoryBuffer part;
	for (int index = 0; file.ReadPart(index, part); ++index)
		tempBuffer.AppendData(part.GetData(), part.GetDataLen());

	return LoadFromBuffer(tempBuffer, file.GetName());
}

bool ibMetaDataReport::LoadFromBuffer(const ibMemoryBuffer& buffer, const ibString& fullPath)
{
	ibReaderMemory readerData(buffer.GetData(), buffer.GetDataLen());
	if (readerData.eof())
		return false;

	m_fullPath = fullPath;

	// (A file read INTO an application is read here on its own, with its own ids, and then pasted into it — the paste
	// gives its objects their ids and re-homes what holds them: ReadExternal, schema/studio/metaData.cpp, #578.)

	// External (start from file): standalone report — detached-root swap. Build a
	// fresh root and load into it; on failure the live report is untouched.
	ibValuePtr<ibValueMetaObjectReport> fresh(BuildFreshRoot()); // adopt (refcount 0 -> 1)
	if (!fresh)
		return false;
	if (!LoadRootTree(fresh, g_metaExternalReportCLSID, readerData))
		return false; // fresh (ibValuePtr) discards the root automatically

	// Commit. Close the old tree's run-state first (unregisters its ctors). Then tear
	// down the old module manager BEFORE the swap — the ibValuePtr assignment releases
	// the old root, and the manager references it via m_objectValue (use-after-free if
	// the manager outlives the root). Then swap (the assignment releases old + adopts
	// fresh); the run builds the manager on the fresh root (RunDatabase).
	if (IsOpen() && !CloseDatabase(ibRuntimeRequest(forceCloseFlag)))
		return false; // fresh discarded automatically

	// Release the old manager first (its dtor runs DestroyMainModule via RAII) while
	// the old root is still alive — the manager references it via m_objectValue. Then
	// swap the root; the new manager is built on the fresh root by its run (RunDatabase).
	m_moduleManager = nullptr;

	m_rootObject = fresh; // ibValuePtr: release old root (DecrRef -> cascade), adopt fresh

	return LoadDatabase();
}

bool ibMetaDataReport::SaveToFile(const ibString& strFileName)
{
	//common data
	ibWriterMemory writerData;
	if (!SaveToBuffer(writerData, strFileName))
		return false;

	// Atomic export: write to a sibling temp file, then rename over the target
	// (single commit point — a partial/failed write never replaces a good file).
	// std::filesystem, no wx.
	namespace fs = std::filesystem;
	const fs::path dstPath = ibPathOf(strFileName);
	fs::path tmpPath = dstPath;
	tmpPath += L".tmp";

	{
		std::ofstream datafile(tmpPath, std::ios::binary | std::ios::trunc);
		if (!datafile.is_open())
			return false;

		datafile.write(reinterpret_cast<char*>(writerData.pointer()), writerData.size());
		datafile.flush();

		const bool ok = datafile.good();
		datafile.close();
		if (!ok) {
			std::error_code ec;
			fs::remove(tmpPath, ec);
			return false;
		}
	}

	std::error_code ec;
	fs::rename(tmpPath, dstPath, ec);
	if (ec) {
		std::error_code rmEc;
		fs::remove(tmpPath, rmEc);
		return false;
	}

	return true;
}

bool ibMetaDataReport::SaveToTempFile(const ibString& id)
{
	// The file, made anew of the name it was given — written as the disk's file is, whole.
	ibTempFile file;
	if (!file.Create(id, true))
		return false;

	ibWriterMemory writerData;
	if (!SaveToBuffer(writerData, file.GetName()))
		return false;

	return file.Write(writerData.pointer(), writerData.size());
}

bool ibMetaDataReport::SaveToBuffer(ibWriterMemory& writerData, const ibString& fullPath)
{
	m_fullPath = fullPath;

	//Save common object (header is written inside SaveRootTree)
	if (!SaveRootTree(g_metaExternalReportCLSID, writerData, saveApplicationFlag))
		return false;

	//Delete common object
	if (!DeleteRootTree(g_metaExternalReportCLSID))
		return false;

	return true;
}

bool ibMetaDataReport::LoadRootTree(ibValueMetaObjectReport* root, const ibClassId& clsid, ibReaderMemory& readerData)
{
	// Header (sign + version + guid) leads the tree blob in the same stream — read
	// and validate it here so the common-tree blob stays self-describing (was the
	// separate LoadHeader).
	//
	// 🛑 BYTES THIS BUILD CANNOT READ ARE REFUSED IN WORDS, as an application's are (ibMetaDataApplicationFile::
	// LoadRootTree). A quiet false here was a file opened in the application with no tab and nothing said, and the
	// studio's File → Open the same — a report saved before the kind-typed ids keeps its tree under an id this build
	// does not look for (2026-11-15, ExternalReport1.orp of 2026-08-24).
	// Two causes, two sentences: no header of this kind (another file, or a data tool's) — and a header that is right over
	// a tree kept where this build does not look (a different build's, before the kind-typed ids).
	const auto unreadable = [this]() {
		ibBackendException::Error(_("This build cannot read '%s': it has no header, or its header is another kind of "
			"file's. Nothing was loaded."), ibTextOf(ibPathOf(m_fullPath).filename()));
	};
	const auto elsewhere = [this]() {
		ibBackendException::Error(_("This build cannot read '%s': a different build wrote it and kept its tree where "
			"this one does not look. Nothing was loaded."), ibTextOf(ibPathOf(m_fullPath).filename()));
	};
	unsigned int formatVersion = 0;
	ibVersionId version = version_oes_last;
	{
		std::shared_ptr<ibReaderMemory> headerReader(readerData.open_chunk(eHeaderBlock));
		if (!headerReader || headerReader->r_u64() != sign_dataReport)
			unreadable();
		version = headerReader->r_u32();
		ibString metaGuid;
		headerReader->r_stringZ(metaGuid);
		const ibFormatStamp stamp = ibFormatStamp::Read(*headerReader);
		stamp.Check(kApplicationFormatVersion);
		formatVersion = stamp.GetVersion();
	}
	// Taken once both have let it in: a file refused leaves the open report as it was — saved, it would have been
	// written as the version this platform refused.
	CheckVersion(version, ibTextOf(ibPathOf(m_fullPath).filename()));
	m_version = version;

	// The tree's data block is keyed by the root's GetClassType() at save time — the EXTERNAL container clsid
	// (MD_ERPT). open_chunk returns an OWNED reader (shared_ptr-safe).
	(void)clsid;
	std::shared_ptr<ibReaderMemory> readerMemory(readerData.open_chunk(g_metaExternalReportCLSID));

	if (!readerMemory)
		elsewhere();

	std::uint64_t meta_id = 0;
	std::shared_ptr<ibReaderMemory> readerMetaMemory(readerMemory->open_chunk_iterator(meta_id));

	if (!readerMetaMemory)
		return true;

	// Parse the inner content into the universal structure tree, then apply into
	// the caller-provided root (a detached fresh root for the start-from-file
	// swap). ApplyDataNode throws
	// ibBackendException on a factory miss / bad data — catch at this container
	// boundary and report false (the caller discards the fresh root).
	ibDataNode rootNode(root->GetClassType(), (ibMetaId)meta_id);
	ibBinaryProvider provider;
	provider.Read(*readerMetaMemory, rootNode);
	UpgradeFormat(formatVersion, rootNode);
	try {
		root->ApplyDataNode(rootNode);

		// ⭐ AND EVERYONE WATCHING IS TOLD IT IS READ IN — the stage a tree answers by drawing the
		// whole thing. Said HERE rather than by each caller of the load, because there are several
		// (a file, the database, a fresh root) and a stage nobody sends is a stage that does not exist.
		MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Loaded, GetRootMetaObject());
		return true;
	}
	catch (const ibCoreException& err) {
		// ⭐ THE ENGINE'S WORDS REACH THE USER. This catch used to answer `false` in silence, so a
		// report that would not open looked exactly like one that opened and failed later — and the
		// failure that found this (a composer's variant nodes read as metatypes, 2026-08-20) was
		// invisible until a probe was put here. A refusal is data, never a format string.
		ibJournalError(ibT("metadata.report"),ibT("%s"), err.GetErrorDescription());
		return false;
	}
}

bool ibMetaDataReport::SaveRootTree(const ibClassId& clsid, ibWriterMemory& writerData, int flags)
{
	// Header (sign + compatibility version + guid + the format the tree is written in) leads the tree blob (was the
	// separate SaveHeader).
	{
		ibWriterMemory headerWriter;
		headerWriter.w_u64(sign_dataReport); //sign
		headerWriter.w_u32(m_version); // the compatibility version, a rung (core/build.h)
		headerWriter.w_stringZ(m_rootObject->GetDocPath()); //guid conf
		ibFormatStamp(kApplicationFormatVersion).Write(headerWriter);
		writerData.w_chunk(eHeaderBlock, headerWriter.pointer(), headerWriter.size());
	}

	// Top-level structure builder — BuildDataNode fills the root's clsid/metaId from the object.
	ibDataBuilder builder;
	if (!m_rootObject->BuildDataNode(builder.Root(), flags))
		return false;

	// Provider writes the root's INNER; frame it with the root identity — chunk(clsid){
	// chunk(metaId){ inner } } — exactly what LoadRootTree peels above. Frame the OUTER block
	// under the passed `clsid` — the EXTERNAL container class (MD_ERPT), fixed at the SaveToFile call
	// site — NOT the object's own GetClassType() (its BASE metadata kind, MD_RPT). This makes the
	// on-disk root class deterministic: the loader always peels the tree under the external clsid.
	ibBinaryProvider provider;
	ibWriterMemory innerWriter;
	if (!builder.Save(provider, innerWriter))
		return false;

	ibWriterMemory metaWriter;
	metaWriter.w_chunk((std::uint64_t)builder.Root().GetMetaId(), innerWriter.pointer(), innerWriter.size());
	writerData.w_chunk((std::uint64_t)clsid, metaWriter.pointer(), metaWriter.size());

	// ⭐ …and that it has been written out. A watcher shows this as "no longer modified"; nothing
	// in the tree changed, which is why this is a stage of its own and not MetaDataChanged.
	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Saved, GetRootMetaObject());
	return true;
}

bool ibMetaDataReport::DeleteRootTree(const ibClassId& clsid)
{
	// Deleted-node purge (runs during save/apply to drop IsDeleted nodes from
	// tree + DB) is owned by the node (ibValueMetaObject::DeleteSubtree).
	return m_rootObject->DeleteSubtree();
}

// ⭐⭐ DETAIL IS A NEW REPORT OVER THE SAME SCHEMA — not this report re-drawn.
//
// A form cannot be copied (Max, 2026-08-26), and it does not need to be: what a reader is asking is
// "show me this figure broken down another way", and that is a COMPOSITION, not a window. So the
// schema is copied into a FRESH external report living in memory, and that report opens its own form
// — which it generates from its composer, so nothing has to be drawn. A report an assistant builds for a
// person is the same thing with the schema written by it.
//
// ⭐ THE WHOLE CYCLE ALREADY EXISTS. `ibMetaDataReport`'s constructor builds the root, registers it
// and stands up the module manager — "so a freshly created (not-from-file) report already has it".
// Opening from a file is the same path with `LoadRootTree` in the middle; here the middle is a
// composer carrying a copy of the schema.
bool ibOpenReportOver(const ibCompositionDescription& desc, const ibString& name, const ibString& synonym)
{
	// A report in memory, held from birth: the ctor has already made its root and its module manager.
	const std::shared_ptr<ibMetaDataReport> detailMeta = ibMetaData::MakeShared<ibMetaDataReport>();
	ibValueMetaObject* root = detailMeta->GetRootMetaObject();
	if (root == nullptr)
		return false;

	if (!name.IsEmpty())
		root->SetName(name);
	if (!synonym.IsEmpty())
		root->SetSynonym(synonym);

	// …AND THE COMPOSER IT DECLARES. A report's main node IS its default composer, which is what puts
	// a gridbox on the generated form without anybody drawing one.
	ibValueMetaObjectTemplate* composer =
		root->CreateMetaObjectAndSetParent<ibValueMetaObjectTemplate>();
	if (composer == nullptr)
		return false;
	composer->SetTemplateDesc(desc);

	// REGISTERED LIKE ANY OTHER METAOBJECT — an external report's tree is registered as it is built
	// (Max: "as an external report it still has to be registered"), and a node that skipped it has no
	// ctor behind its class.
	composer->OnCreateMetaObject(detailMeta.get(), newObjectFlag);
	composer->OnLoadMetaObject(detailMeta.get());

	// ⭐ COMPOSED AS IT OPENS: what is opened here has nothing left to ask — a detail carries the reader's
	// parameters, an assistant's report was written whole. The run opens the form and hands it this.
	ibRuntimeRequest request;
	request.Set(ibReportParameter::ComposeOnOpen, true);
	return detailMeta->RunDatabase(request);
}