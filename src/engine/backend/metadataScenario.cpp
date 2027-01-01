////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : external metaData - for scenarios
////////////////////////////////////////////////////////////////////////////

#include "metadataScenario.h"

#include "backend/appData.h"
#include "backend/backend_diagnostic.h"
#include "backend/backend_exception.h"
#include "backend/compiler/scriptCheck.h"   // ibCheckModule
#include "backend/scenarioInfo.h"           // those attached to the base
#include "backend/temp/tempStorage.h"       // ibTempFile — a client's file
#include "core/serialize/dataBuilder.h"  // ibDataBuilder / ibBinaryProvider — top-level structure builder

ibMetaDataScenario::ibMetaDataScenario() : ibMetaData(),
m_version(version_oes_last)
{
	const bool created = CreateRoot(m_rootObject);
	ibASSERT_MSG(created, "CreateRoot() == false");
}

ibMetaDataScenario::~ibMetaDataScenario()
{
	m_moduleManager = nullptr;   // …while the module it runs is still there
	m_rootObject->RemoveAllChildren(true);   // keepPinned: the module is bound to the root for life
	// m_rootObject (ibValuePtr) releases the root after this body.
}

ibValueMetaObjectScenario* ibMetaDataScenario::GetScenario() const
{
	return m_rootObject; // ibValuePtr operator T*
}

const ibValueMetaObject* ibMetaDataScenario::GetRootMetaObject() const
{
	return m_rootObject;
}

ibValueMetaObject* ibMetaDataScenario::GetRootMetaObject()
{
	return m_rootObject;
}

ibString ibMetaDataScenario::GetLangCode() const
{
	return activeMetaData->GetLangCode();
}

std::unique_ptr<ibCompileValueCache> ibMetaDataScenario::CreateStudioCache()
{
	// Studio mode only — the cache backs the code editor, its manager bound to the scenario's module. Called by the image ctor.
	if (!appData->StudioMode())
		return nullptr;
	auto cache = std::make_unique<ibCompileValueCache>();
	cache->SetModuleManager(new ibValueModuleManagerStudio(this, m_rootObject->GetScenarioModule()));
	return cache;
}

bool ibMetaDataScenario::RunDatabase(const ibRuntimeRequest& request)
{
	// Creates the runtime image and drops it on any exit that is no Commit, as the external data tool's (metadataDataTool.cpp).
	LoadGuard load(this);

	if (!m_rootObject->RunSubtree(request.m_flags, ibValueMetaObject::ibRunPhase::Before))
		return false;
	if (auto* cc = GetCompileCache()) {
		if (auto* mgr = cc->GetModuleManager())
			mgr->CreateMainModule();
	}
	m_moduleManager = new ibValueModuleRuntimeManagerExternalScenario(m_rootObject);
	if (!m_moduleManager->CreateMainModule())
		return false;
	// The studio's check and its hints ask the module of the value that carries it.
	if (auto* cc = GetCompileCache())
		cc->AddCompileModule(m_rootObject->GetScenarioModule(), m_moduleManager);
	if (!m_rootObject->RunSubtree(request.m_flags, ibValueMetaObject::ibRunPhase::After))
		return false;

	// Nothing is started: a scenario runs when it is asked to (StartMainModule of its root module).
	load.Commit();
	return true;
}

bool ibMetaDataScenario::CloseDatabase(const ibRuntimeRequest& /*request*/)
{
	if (!IsOpen())
		return true;   // a file refused as it opened is closed by this road too

	// Said before the teardown: whoever shows something of it shuts it now.
	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Closed, GetRootMetaObject());

	if (!m_rootObject->CloseSubtree(ibValueMetaObject::ibRunPhase::Before))   // un-resolve
		return false;
	if (auto* cc = GetCompileCache()) {
		cc->RemoveCompileModule(m_rootObject->GetScenarioModule());
		if (auto* mgr = cc->GetModuleManager())
			mgr->DestroyMainModule();
		cc->SetModuleManager(nullptr);
	}
	m_moduleManager = nullptr;
	if (!m_rootObject->CloseSubtree(ibValueMetaObject::ibRunPhase::After))    // un-register
		return false;

	m_image.reset();   // drop the runtime image ⇒ closed (frees ctors + modules + cache)
	return true;
}

bool ibMetaDataScenario::CreateRoot(ibValuePtr<ibValueMetaObjectScenario>& root)
{
	// Held where it is to stand BEFORE it is created: the numbers of what is in it are counted from this container's root.
	root = new ibValueMetaObjectScenario;
	ibNameRequest request;
	request.m_clsid = g_metaScenarioCLSID;
	request.m_prefix = root->GetClassName();
	root->SetName(ibMetaData::GetNewName(nullptr, request));
	if (!root->OnCreateMetaObject(this, newObjectFlag) || !root->OnLoadMetaObject(this))
		return false;
	root->InvalidateNames();
	return true;
}

bool ibMetaDataScenario::LoadFromBuffer(const ibMemoryBuffer& buffer, const ibString& name)
{
	ibReaderMemory readerData(buffer.GetData(), buffer.GetDataLen());
	if (readerData.eof())
		return false;
	m_fullPath = name;

	// Read into a root of its own: one that does not read leaves the scenario open here as it was.
	ibValuePtr<ibValueMetaObjectScenario> fresh;
	if (!CreateRoot(fresh) || !LoadRootTree(fresh, g_metaScenarioCLSID, readerData))
		return false;
	if (IsOpen() && !CloseDatabase(ibRuntimeRequest(forceCloseFlag)))
		return false;
	m_rootObject = fresh;
	return RunDatabase();
}

bool ibMetaDataScenario::SaveToBuffer(ibMemoryBuffer& buffer)
{
	ibWriterMemory writerData;
	if (!SaveRootTree(g_metaScenarioCLSID, writerData, saveApplicationFlag))
		return false;
	buffer = writerData.buffer();
	return true;
}

bool ibMetaDataScenario::LoadFromTempFile(const ibString& id)
{
	const ibTempFile file(id);
	ibMemoryBuffer whole;
	return file.ReadAll(whole) && LoadFromBuffer(whole, file.GetName());
}

bool ibMetaDataScenario::SaveToTempFile(const ibString& id)
{
	ibTempFile file;
	ibMemoryBuffer whole;
	if (!file.Open(id, ibTempFile::write) || !SaveToBuffer(whole))
		return false;
	m_fullPath = file.GetName();
	return file.Write(whole.GetData(), whole.GetDataLen());
}

std::vector<ibDiagnostic> ibMetaDataScenario::CheckAttached()
{
	const ibBackendException::ibEvalModeScope quiet;   // the answer is whoever asked's: nothing of it goes to the message pane
	std::vector<ibDiagnostic> found;
	for (const ibScenarioInfo::Brief& attached : ibScenarioInfo::ListAll()) {
		const ibScenarioInfo info = ibScenarioInfo::Read(ibGuid(attached.m_strScenarioGuid));
		const std::shared_ptr<ibMetaDataScenario> opened = ibMetaData::MakeShared<ibMetaDataScenario>();
		std::vector<ibDiagnostic> said;
		try {
			if (!opened->LoadFromBuffer(info.m_data, info.m_strName))
				ibBackendException::Error(_("The scenario '%s' could not be opened"), info.m_strName);
			said = ibCheckModule(opened->GetScenario()->GetScenarioModule()).m_diagnostics;
		}
		catch (const ibCoreException& refused) {
			said.emplace_back().m_message = refused.GetErrorDescription();
		}
		for (ibDiagnostic& one : said) {
			one.m_moduleName = info.m_strName;
			found.push_back(std::move(one));
		}
	}
	return found;
}

bool ibMetaDataScenario::LoadRootTree(ibValueMetaObjectScenario* root, const ibClassId& clsid, ibReaderMemory& readerData)
{
	// Bytes this build cannot read are refused in words, as an external data tool's are (metadataDataTool.cpp).
	const auto unreadable = []() {
		ibBackendException::Error(_("This build cannot read it: it is no scenario, or a different build wrote it. Nothing was loaded."));
	};
	unsigned int formatVersion = 0;
	ibVersionId version = version_oes_last;
	{
		const std::shared_ptr<ibReaderMemory> headerReader(readerData.open_chunk(eHeaderBlock));
		if (!headerReader || headerReader->r_u64() != sign_scenario)
			unreadable();
		version = headerReader->r_u32();
		ibString metaGuid;
		headerReader->r_stringZ(metaGuid);
		const ibFormatStamp stamp = ibFormatStamp::Read(*headerReader);
		stamp.Check(kApplicationFormatVersion);
		formatVersion = stamp.GetVersion();
	}

	const std::shared_ptr<ibReaderMemory> readerMemory(readerData.open_chunk(clsid));
	if (!readerMemory)
		unreadable();
	std::uint64_t meta_id = 0;
	const std::shared_ptr<ibReaderMemory> readerMetaMemory(readerMemory->open_chunk_iterator(meta_id));
	if (!readerMetaMemory)
		unreadable();

	ibDataNode rootNode(root->GetClassType(), (ibMetaId)meta_id);
	ibBinaryProvider provider;
	provider.Read(*readerMetaMemory, rootNode);
	UpgradeFormat(formatVersion, rootNode);
	root->ApplyDataNode(rootNode);   // …and what it cannot take it raises, in its own words
	CheckVersion(version, root->GetName());
	m_version = version;
	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Loaded, GetRootMetaObject());
	return true;
}

bool ibMetaDataScenario::SaveRootTree(const ibClassId& clsid, ibWriterMemory& writerData, int flags)
{
	{
		ibWriterMemory headerWriter;
		headerWriter.w_u64(sign_scenario); //sign
		headerWriter.w_u32(m_version); // the compatibility version, a rung (core/build.h)
		headerWriter.w_stringZ(m_rootObject->GetDocPath()); //guid conf
		ibFormatStamp(kApplicationFormatVersion).Write(headerWriter);
		writerData.w_chunk(eHeaderBlock, headerWriter.pointer(), headerWriter.size());
	}

	ibDataBuilder builder;
	if (!m_rootObject->BuildDataNode(builder.Root(), flags))
		return false;

	// The root's inner, framed with its identity — what LoadRootTree peels.
	ibBinaryProvider provider;
	ibWriterMemory innerWriter;
	if (!builder.Save(provider, innerWriter))
		return false;
	ibWriterMemory metaWriter;
	metaWriter.w_chunk((std::uint64_t)builder.Root().GetMetaId(), innerWriter.pointer(), innerWriter.size());
	writerData.w_chunk((std::uint64_t)clsid, metaWriter.pointer(), metaWriter.size());

	MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Saved, GetRootMetaObject());
	return true;
}
