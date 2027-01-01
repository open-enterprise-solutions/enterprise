#include "docViewScenarios.h"

#include "backend/backend_exception.h"
#include "backend/backend_mainFrame.h"
#include "backend/metadataScenario.h"
#include "backend/session/session.h"
#include "backend/temp/tempStorage.h"   // ibTempFile — the name of the file it is saved as
#include "core/fileKind.h"
#include "core/fileSystem.h"

#include "frmserver/client/clientFrame.h"
#include "frmserver/docView/docManager.h"
#include "protocol/protocolStudio.h"   // ibProtocol::ibView::ibModule

namespace {

// Put up as the registration journal is: made by its template, titled, and gone again when its view could not be.
bool Open(ibDocManager& manager, ibDocument* document, const ibString& title)
{
	document->SetTitle(title);
	manager.AddDocument(document);
	if (document->OnCreate(ibEmptyString, 0))
		return true;
	document->DeleteAllViews();
	return false;
}

} // namespace

void ibScenarioTextView::OnDraw(ibDataNode& frame)
{
	ibModuleTextView::OnDraw(frame);
	frame.Child(ibProtocol::ibView::State).SetValue(ibProtocol::ibView::ibModule::Scenario, GetDocument()->GetUniqueIdentifier());
}

ibScenarioListDocument* ibScenarioListDocument::Show()
{
	ibDocManager* const manager = ibDocManager::GetDocumentManager();
	if (manager == nullptr)
		return nullptr;
	for (ibDocument* const document : manager->GetDocumentsVector())
		if (ibScenarioListDocument* const already = dynamic_cast<ibScenarioListDocument*>(document)) {
			already->Activate();
			return already;
		}
	ibScenarioListDocument* const made = manager->CreateDocument<ibScenarioListDocument>();
	return made != nullptr && Open(*manager, made, _("Testing")) ? made : nullptr;
}

bool ibScenarioFileDocument::DoOpenDocument(const ibString& filename)
{
	// …no scenario is refused here, in its own words; the run reads the file itself (ibSchemaScenarios).
	const std::shared_ptr<ibMetaDataScenario> opened = ibMetaData::MakeShared<ibMetaDataScenario>();
	return opened->LoadFromTempFile(filename) && opened->CloseDatabase(ibRuntimeRequest(forceCloseFlag));
}

void ibScenarioEditDocument::Show(const ibScenarioInfo& info)
{
	ibDocManager* const manager = ibDocManager::GetDocumentManager();
	if (manager == nullptr)
		return;
	if (ibMetaDataDocument* const already = Find(info.m_strScenarioGuid)) {
		already->Activate();
		return;
	}
	const std::shared_ptr<ibMetaDataScenario> opened = ibMetaData::MakeShared<ibMetaDataScenario>();
	if (!opened->LoadFromBuffer(info.m_data, info.m_strScenarioGuid))
		ibBackendException::Error(_("The scenario '%s' could not be opened"), info.m_strName);
	ibScenarioEditDocument* const made = manager->CreateDocument<ibScenarioEditDocument>();
	if (made == nullptr)
		return;
	made->m_scenario = info.m_strScenarioGuid;
	made->m_metaData = opened;
	made->ShowModule();
	Open(*manager, made, ibString::Format(_("Scenario: %s"), info.m_strName));
}

ibMetaDataDocument* ibScenarioEditDocument::Find(const ibString& scenarioGuid)
{
	const ibDocManager* const manager = ibDocManager::GetDocumentManager();
	return manager != nullptr ? manager->FindMetaDataDocument(scenarioGuid) : nullptr;   // its metadata is called by it (Show)
}

ibMetaData* ibScenarioEditDocument::GetMetaData() const
{
	return m_metaData.get();
}

void ibScenarioEditDocument::ShowModule()
{
	SetMetaObject(m_metaData->GetScenario()->GetScenarioModule());
}

bool ibScenarioEditDocument::OnCreate(const ibString& path, long flags)
{
	if (m_metaData == nullptr)   // File → New, and Open; the list's comes with its own (Show)
		m_metaData = ibMetaData::MakeShared<ibMetaDataScenario>();
	return ibMetaDataDocument::OnCreate(path, flags);
}

bool ibScenarioEditDocument::OnNewDocument()
{
	if (!ibMetaDataDocument::OnNewDocument())
		return false;
	m_metaData->GetScenario()->SetName(GetTitle());
	m_metaData->Modify(true);
	if (!m_metaData->RunDatabase())
		return false;
	ShowModule();
	return true;
}

bool ibScenarioEditDocument::DoOpenDocument(const ibString& filename)
{
	if (!m_metaData->LoadFromTempFile(filename))
		return false;
	ShowModule();
	return true;
}

bool ibScenarioEditDocument::DoSaveDocument(const ibString& filename)
{
	// Called as its file is: a scenario has no tree to be named in.
	m_metaData->GetScenario()->SetName(ibTextOf(ibPathOf(ibTempFile(filename).GetName()).stem()));
	return m_metaData->SaveToTempFile(filename);
}

bool ibScenarioEditDocument::IsModified() const
{
	return m_metaData != nullptr && m_metaData->IsModified();
}

void ibScenarioEditDocument::Modify(bool modified)
{
	if (m_metaData != nullptr)
		m_metaData->Modify(modified);
}

bool ibScenarioEditDocument::CanSave() const
{
	return ibModuleTextDocument::SyntaxControl(GetMetaObject(), /*throwMessage*/false);
}

bool ibScenarioEditDocument::OnSaveModified()
{
	const ibClientFrame* const frame = ibClientFrame::GetFrame();
	if (frame == nullptr || frame->IsClosingWindow())
		return true;   // nobody is there to answer
	return ibDocument::OnSaveModified();
}

bool ibScenarioEditDocument::Save()
{
	if (!CanSave())
		return false;
	if (m_scenario.IsEmpty())
		return ibMetaDataDocument::Save();
	ibScenarioInfo info;
	info.m_strScenarioGuid = m_scenario;
	info.m_strName = m_metaData->GetScenario()->GetName();
	if (!m_metaData->SaveToBuffer(info.m_data))
		return false;
	ibScenarioInfo::Save(info);
	Modify(false);
	return true;
}

bool ibScenarioEditDocument::OnCloseDocument()
{
	return m_metaData->CloseDatabase(ibRuntimeRequest(forceCloseFlag)) && ibMetaDocument::OnCloseDocument();
}
