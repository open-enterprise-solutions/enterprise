////////////////////////////////////////////////////////////////////////////
//	Description : document journal - metaData
////////////////////////////////////////////////////////////////////////////

#include "documentJournal.h"
#include "documentJournalManager.h"
#include "document.h"

#include "backend/metaData.h"
#include "backend/objCtor.h"
#include "core/serialize/dataBuilder.h"
#include "backend/system/value/valueDynamicList.h"   // ibCreateList — the list form rides the universal dynamic list

//***********************************************************************
//*                    the documents a journal lists                    *
//***********************************************************************

ibPropertyChoiceMode ibPropertyJournalDocuments::GetValueList(ibPropertyChoiceList& list)
{
	return CreateValueList(list, ibPropertyChoiceMode::Mult, { g_metaDocumentCLSID });
}

//***********************************************************************
//*                              metaData                               *
//***********************************************************************

ibValueMetaObjectDocumentJournal::ibValueMetaObjectDocumentJournal() : ibValueMetaObjectGenericData()
{
	// After the properties it reads: a journal is never without its reading, a journal of nothing has one too.
	m_queryable = std::make_shared<ibDocumentJournalQueryable>(this);
}

// The standard procedures it declares (ibValueMetaObject::GetStandartProcedures).
void ibValueMetaObjectDocumentJournal::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Manager) {
		list.SetDefaultProcedure(ibT("FormGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("Form"), ibT("Cancel") });
	}
}

ibValueMetaObjectDocumentJournal::~ibValueMetaObjectDocumentJournal()
{
}

std::vector<const ibValueMetaObjectDocument*> ibValueMetaObjectDocumentJournal::GetDocuments() const
{
	std::vector<const ibValueMetaObjectDocument*> documents;
	if (m_metaData == nullptr)
		return documents;

	const ibMetaDescription& listed = GetRegisteredDocuments();
	for (unsigned int idx = 0; idx < listed.GetTypeCount(); idx++) {
		const ibValueMetaObject* found = m_metaData->FindAnyObjectByFilter(listed.GetByIdx(idx));
		const ibValueMetaObjectDocument* document = nullptr;
		if (found != nullptr && !found->IsDeleted() && found->ConvertToValue(document) && document != nullptr)
			documents.push_back(document);
	}
	return documents;
}

// ⭐ THE MANAGER MODULE IS THE JOURNAL'S OWN, so the journal drives it through every event itself, as every kind
// with one does (sequenceMetadata.cpp): the base knows nothing of it.
bool ibValueMetaObjectDocumentJournal::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectGenericData::OnCreateMetaObject(metaData, flags))
		return false;

	return (*m_propertyManagerModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectDocumentJournal::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyManagerModule)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectGenericData::OnLoadMetaObject(metaData);
}

// ⭐ A JOURNAL OF NO DOCUMENT IS NOT SAVED. Its rows are its documents': with none listed it has no rows, no
// column types, and no document for Add to make. Said into the ledger and refused, not thrown, as the accounting
// register says its missing chart (accountingRegisterMetadata.cpp): an exception out of the save would leave the
// application's write open.
bool ibValueMetaObjectDocumentJournal::OnSaveMetaObject(int flags)
{
	if (GetDocuments().empty()) {
		RestructureError(ibString::Format(
			_("%s: at least one document is required - a journal lists documents, and its rows are theirs"), GetName()));
		return false;
	}
	if (!(*m_propertyManagerModule)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectGenericData::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectDocumentJournal::OnDeleteMetaObject()
{
	if (!(*m_propertyManagerModule)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectGenericData::OnDeleteMetaObject();
}

// ⭐ THE MANAGER IS THE JOURNAL'S, AND SO ARE THE SELECTION AND THE SOURCE. Its module, `DocumentJournals.<Name>`
// and its Select() for code, `DocumentJournal.<Name>` for a query and a list - a journal creates nothing else.
bool ibValueMetaObjectDocumentJournal::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyManagerModule)->OnBeforeRunMetaObject(flags))
		return false;

	registerManager();
	registerSelection();
	return ibValueMetaObjectGenericData::OnBeforeRunMetaObject(flags);
}

// …and the reading is made again here, once every document has run: its columns are typed by theirs.
bool ibValueMetaObjectDocumentJournal::OnAfterRunMetaObject(int flags)
{
	if (!(*m_propertyManagerModule)->OnAfterRunMetaObject(flags))
		return false;

	if (!ibValueMetaObjectGenericData::OnAfterRunMetaObject(flags))
		return false;
	m_queryable = std::make_shared<ibDocumentJournalQueryable>(this);
	m_metaData->RegisterSource(&m_source);
	return true;
}

bool ibValueMetaObjectDocumentJournal::OnBeforeCloseMetaObject()
{
	m_metaData->UnregisterSource(&m_source);   // mirror of the run's RegisterSource

	if (!(*m_propertyManagerModule)->OnBeforeCloseMetaObject())
		return false;

	return ibValueMetaObjectGenericData::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectDocumentJournal::OnAfterCloseMetaObject()
{
	if (!(*m_propertyManagerModule)->OnAfterCloseMetaObject())
		return false;

	unregisterManager();
	unregisterSelection();
	return ibValueMetaObjectGenericData::OnAfterCloseMetaObject();
}

// Another list of documents, or one of them retyped or deleted, is another reading: typed by them, and reading
// them. Whoever still reads the old one keeps it until done.
bool ibValueMetaObjectDocumentJournal::OnReloadMetaObject()
{
	m_queryable = std::make_shared<ibDocumentJournalQueryable>(this);
	return ibValueMetaObjectGenericData::OnReloadMetaObject();
}

void ibValueMetaObjectDocumentJournal::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	if (property == m_propertyDocuments)
		OnReloadMetaObject();
	ibValueMetaObjectGenericData::OnPropertyChanged(property, oldValue, newValue);
}

//***********************************************************************
//*                               forms                                 *
//***********************************************************************

void ibValueMetaObjectDocumentJournal::OnCreateFormObject(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == eFormList && m_propertyDefFormList->GetValueAsInteger() == ibNOT_FOUND)
		ibPropertyGate::SetValue(this, m_propertyDefFormList, metaForm->GetAppMetaId());
}

void ibValueMetaObjectDocumentJournal::OnRemoveMetaForm(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == eFormList && m_propertyDefFormList->GetValueAsInteger() == metaForm->GetAppMetaId())
		ibPropertyGate::SetValue(this, m_propertyDefFormList, ibNOT_FOUND);
}

ibValueMetaObjectFormBase* ibValueMetaObjectDocumentJournal::GetDefaultFormById(const ibFormType& id) const
{
	if (id == eFormList && m_propertyDefFormList->GetValueAsInteger() != ibNOT_FOUND)
		return FindFormObjectByFilter(m_propertyDefFormList->GetValueAsInteger());
	return nullptr;
}

// The list shows the documents by date - what a journal is opened to look at - and reads the journal's
// queryable, which sets each document's access up itself.
ibSourcePtr<ibSourceDataObject> ibValueMetaObjectDocumentJournal::CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const
{
	switch (form_id)
	{
	case eFormList:
		return ibSourcePtr<ibSourceDataObject>(ibCreateList(request, m_queryable, m_queryable->GetDateColumn()));
	}

	return nullptr;
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectDocumentJournal::GetListForm(const ibFormRequest& request,
	ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectDocumentJournal::eFormList,
		ownerControl, ibCreateList(request.m_create, m_queryable, m_queryable->GetDateColumn())
	);
}

ibValuePtr<ibValueManagerDataObject> ibValueMetaObjectDocumentJournal::CreateManagerDataObjectValue() const
{
	return ibValuePtr<ibValueManagerDataObject>(new ibValueManagerDataObjectDocumentJournal(this));
}

//***********************************************************************
//*                          read & write                               *
//***********************************************************************

bool ibValueMetaObjectDocumentJournal::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyManagerModule->GetName(), m_propertyManagerModule->GetNodeValue());
	node.SetProperty(m_propertyDocuments->GetName(), m_propertyDocuments->GetNodeValue());
	node.SetValue(m_propertyDefFormList->GetName(), GetGuidById(m_propertyDefFormList->GetValueAsInteger()).str());
	return ibValueMetaObjectGenericData::WriteData(node);
}

bool ibValueMetaObjectDocumentJournal::ReadData(const ibDataNode& node)
{
	m_propertyManagerModule->SetNodeValue(node.GetProperty(m_propertyManagerModule->GetName()));
	m_propertyDocuments->SetNodeValue(node.GetProperty(m_propertyDocuments->GetName()));
	m_propertyDefFormList->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormList->GetName())));
	return ibValueMetaObjectGenericData::ReadData(node);
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectDocumentJournal, "DocumentJournal", g_metaDocumentJournalCLSID);
