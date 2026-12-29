////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : document object
////////////////////////////////////////////////////////////////////////////

#include "document.h"
#include "backend/metaData.h"
#include "backend/system/value/valuePointInTime.h"   // the moment an object can be asked for

#include "backend/appData.h"
#include "backend/session/session.h"
#include "reference/reference.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/system/systemManager.h"
#include "backend/query/columnLayout.h"   // the date column the number's period is scanned inside


//*********************************************************************************************
//*                                  ibValueRecordDataObjectDocument	                                      *
//*********************************************************************************************

ibValueRecordDataObjectDocument::ibValueRecordDataObjectDocument(const ibValueMetaObjectDocument* metaObject, const ibGuid& objGuid) :
	ibValueRecordDataObjectRecorderRef(metaObject, objGuid)
{
	// Late-bind register cascade — must run from Document's body, not
	// RecorderRef ctor, so the virtual GetRecordDescription dispatches
	// to Document's override (see RecorderRef::InitRegisterRecords docs).
	InitRegisterRecords();
	m_members.Bind(this, &ibValueRecordDataObjectDocument::FillMethods);
}

ibValueRecordDataObjectDocument::ibValueRecordDataObjectDocument(const ibValueRecordDataObjectDocument& source) :
	ibValueRecordDataObjectRecorderRef(source)
{
	InitRegisterRecords();
	m_members.Bind(this, &ibValueRecordDataObjectDocument::FillMethods);
}

ibValueRecordDataObjectDocument::~ibValueRecordDataObjectDocument()
{
}

bool ibValueRecordDataObjectDocument::IsPosted() const
{
	ibValueMetaObjectDocument* metaDocRef = nullptr;
	if (m_metaObject->ConvertToValue(metaDocRef)) {
		return GetValueByMetaId(metaDocRef->GetDocumentPosted()->GetAppMetaId()).GetBoolean();
	}
	return false;
}

// SetDeletionMark moved up to ibValueRecordDataObjectRecorderRef —
// common recorder-flavour algorithm. See top of this file.

const ibSourceExplorer* ibValueRecordDataObjectDocument::GetSourceExplorer() const
{
	if (!m_sourceExplorer->Reset(m_metaObject->GetMetaData()->GetFactoryCountChanges(),
		ibT("Ref"), _("Ref"), m_metaObject->GetAppMetaId(), GetClassType(),
		false, false))
		return m_sourceExplorer;   // built at this version of the metadata already — read as it is
	// Its own reference, read and chosen by, not laid out (ibValueRecordDataObjectRef::GetSourceExplorer).
	m_sourceExplorer->AppendColumn(m_metaObject->GetDataReference(), m_metaObject->GetDataReference()->GetColumnId(),
		/*enabled*/false, /*visible*/true, ibEmptyString, /*select*/false);

	ibValueMetaObjectDocument* metaRef = nullptr;

	if (m_metaObject->ConvertToValue(metaRef)) {
		m_sourceExplorer->AppendColumn(metaRef->GetDocumentNumber(), metaRef->GetDocumentNumber()->GetColumnId(), false);
		m_sourceExplorer->AppendColumn(metaRef->GetDocumentDate(), metaRef->GetDocumentDate()->GetColumnId());
	}

	for (const auto object : m_metaObject->GetAttributeArrayObject()) {
		m_sourceExplorer->AppendColumn(object, object->GetColumnId());
	}

	for (const auto object : m_metaObject->GetTableArrayObject())
		object->FillSourceExplorer(*m_sourceExplorer);

	// …and the lists it writes, as a script reaches them: a field each — RegisterRecords, Sequences — and under it a table
	// per register its holder has a set of; a list with none is left out (Max, 2026-12-16). Placed by hand, as a register's
	// movements are read on a form a person makes for them: a form made from the document lays them out nowhere (`select`).
	const ibRecorderRegister* const registerRecords = m_registerRecords;
	if (registerRecords->GetSourceExplorer()->GetHelperCount() > 0)
		registerRecords->FillSourceExplorer(m_sourceExplorer->AppendField(ibT("RegisterRecords"), _("Register records"),
			g_recorderRegisterRecordsId, ibTypeDescription(registerRecords->GetClassType()), /*select*/false));
	const ibRecorderRegister* const sequenceRecords = m_sequenceRecords;
	if (sequenceRecords->GetSourceExplorer()->GetHelperCount() > 0)
		sequenceRecords->FillSourceExplorer(m_sourceExplorer->AppendField(ibT("Sequences"), _("Sequences"),
			g_recorderSequencesId, ibTypeDescription(sequenceRecords->GetClassType()), /*select*/false));

	return m_sourceExplorer;
}

// RegisterRecords and Sequences are its holders, as Box.CurrentRow is the box. A table under either is its holder's to
// name, and is asked of this document too: every node of a source is its owner's, and a walk asks the owner of the node
// it stands on (ibSourceDataObject::StepInto). A register's id is no attribute of a document.
bool ibValueRecordDataObjectDocument::GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const
{
	ibRecorderRegister* const registerRecords = m_registerRecords;
	ibRecorderRegister* const sequenceRecords = m_sequenceRecords;
	if (hop.m_id == g_recorderRegisterRecordsId || hop.m_id == g_recorderSequencesId) {
		out = ibValue(hop.m_id == g_recorderRegisterRecordsId ? registerRecords : sequenceRecords);
		return true;
	}
	return registerRecords->GetValueBySourceHop(hop, out) || sequenceRecords->GetValueBySourceHop(hop, out) ||
		ibValueRecordDataObjectRecorderRef::GetValueBySourceHop(hop, out);
}

// ShowFormValue / GetFormValue inherited from ibValueRecordDataObject;
// CloseOnOwnerClose comes from ibValueRecordDataObjectRef::OnFormCreated.
// GetCurrentObjectFormId is inline in document.h.

//***********************************************************************************************
//*                       Document hook overrides for RecorderRef scaffold                       *
//***********************************************************************************************

void ibValueRecordDataObjectDocument::SetPosted(bool posted)
{
	ibValueMetaObjectDocument* dataRef = nullptr;
	if (!m_metaObject->ConvertToValue(dataRef))
		return;
	ibValueMetaObjectAttributePredefined* metaPosted = dataRef->GetDocumentPosted();
	ibASSERT(metaPosted);
	SetObjectValue(metaPosted->GetAppMetaId(), posted);
}

// What this document writes into, by list — the registers it posts movements to or the sequences it
// registers in. The metatype holds both; this only forwards the question.
const ibMetaDescription* ibValueRecordDataObjectDocument::GetRecordDescription(ibRecorderWrites of) const
{
	ibValueMetaObjectDocument* dataRef = nullptr;
	if (!m_metaObject->ConvertToValue(dataRef))
		return nullptr;
	return &dataRef->GetRecordDescription(of);
}

//***********************************************************************************************
//*                                   Document events                                            *
//***********************************************************************************************
// WriteObject(wm, pm) / DeleteObject scaffold moved up to
// ibValueRecordDataObjectRecorderRef — see top of this file.
// Document keeps only the hook overrides (IsPosted, SetPosted).


///////////////////////////////////////////////////////////////////////////////

enum Func {
	ePointInTime,
	eIsNew,
	eCopy,
	eFill,
	eWrite,
	eDelete,
	eModified,
	eGetFormObject,
	enGetTemplate,
	eGetMetadata,
	eLock,
	eUnlock
};

void ibValueRecordDataObjectDocument::FillMethods(ibMemberTable& helper) const
{
	// Document's own methods; the data members come from the base FillDataAttributes / FillDataTables.
	// Order is load-bearing — CallAsFunc switches on the method index (eIsNew = 0 …).
	// ⭐ THE SAME MOMENT THE REFERENCE VENDS. An object is asked when it is exactly as its reference
	// is, and both answer with the pair already assembled -- one question, one answer, whichever
	// hand it is asked from.
	helper.AppendFunc(ibT("PointInTime"), ibT("PointInTime()"));
	helper.AppendFunc(ibT("IsNew"), ibT("IsNew()"));
	helper.AppendFunc(ibT("Copy"), ibT("Copy()"));
	helper.AppendFunc(ibT("Fill"), 1, ibT("Fill(object : any)"));
	helper.AppendFunc(ibT("Write"), 2, ibT("Write(writeMode : writeMode, postingMode : postingMode)"));
	helper.AppendFunc(ibT("Delete"), ibT("Delete()"));
	helper.AppendFunc(ibT("Modified"), ibT("Modified()"));
	helper.AppendFunc(ibT("GetFormObject"), 2, ibT("GetFormObject(name : string, owner : any)"));
	helper.AppendFunc(ibT("GetTemplate"), 1, ibT("GetTemplate(name : string)"));
	helper.AppendFunc(ibT("GetMetadata"), ibT("GetMetadata()"));
	helper.AppendProc(ibT("Lock"),   ibT("Lock()"));
	helper.AppendProc(ibT("Unlock"), ibT("Unlock()"));
}

bool ibValueRecordDataObjectDocument::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueRecordDataObjectDocument::FillMethods))
	{
	case Func::eLock:
		TryLock();
		return true;
	case Func::eUnlock:
		Unlock();
		return true;
	}

	return ibValueRecordDataObjectRecorderRef::CallAsProc(lMethodNum, paParams, lSizeArray);
}

bool ibValueRecordDataObjectDocument::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueRecordDataObjectDocument::FillMethods))
	{
	case eIsNew:
		pvarRetValue = m_newObject;
		return true;
	case eCopy:
		pvarRetValue = CopyObject();
		return true;
	case eFill:
		FillObject(*paParams[0]);
		return true;
	case eWrite:
		// Code that names no mode posts regularly: a real-time posting re-dates the document, which code asks for.
		WriteObject(
			lSizeArray > 0 ? paParams[0]->ConvertToEnumValue<ibDocumentWriteMode>() : ibDocumentWriteMode::ibDocumentWriteMode_Write,
			lSizeArray > 1 ? paParams[1]->ConvertToEnumValue<ibDocumentPostingMode>() : ibDocumentPostingMode::ibDocumentPostingMode_Regular
		);
		return true;
	case eDelete:
		DeleteObject();
		return true;
	case ePointInTime: {
		ibValueMetaObjectDocument* metaDocRef = nullptr;
		ibDateTime when;
		if (m_metaObject->ConvertToValue(metaDocRef) && metaDocRef != nullptr) {
			const ibValue& date = GetValueByMetaId(metaDocRef->GetDocumentDate()->GetAppMetaId());
			if (date.GetType() == ibValueTypes::TYPE_DATE)
				when = date.GetDate();
		}
		pvarRetValue = new ibValuePointInTime(when, GetSourceReference());
		return true;
	}
	case eModified:
		pvarRetValue = m_objModified;
		return true;
	case Func::eGetFormObject:
		pvarRetValue = GetFormValue(
			lSizeArray > 0 ? ibFormRequest(paParams[0]->GetString()) : ibFormRequest(),
			lSizeArray > 1 ? paParams[1]->ConvertToType<ibBackendControlFrame>() : nullptr
		);
		return true;
	case Func::enGetTemplate:
		pvarRetValue = m_metaObject->GetTemplate(paParams[0]->GetString());
		return true;
	case Func::eGetMetadata:
		pvarRetValue = m_metaObject;
		return true;
	}

	return ibValueModuleDataObject::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}

ibValueRecordDataObjectRef::ibNumberSeriesKey ibValueRecordDataObjectDocument::NumberSeriesKey() const
{
	ibNumberSeriesKey key;
	const ibValueMetaObjectRecordDataRecorderRef* meta = GetMetaObject();
	if (meta == nullptr)
		return key;

	const ibNumberPeriodicity period = meta->GetNumberPeriodicity();
	if (period == ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical)
		return key;

	// The write dates the document before it asks for a number. An empty date has no period.
	const ibValue date = GetValueByMetaId(meta->GetDocumentDate()->GetAppMetaId());
	if (date.GetType() != ibValueTypes::TYPE_DATE || date.GetDate().IsEmpty())
		return key;
	const ibDateTime when = date.GetDate();

	key.m_interval = ibDocumentNumberInterval(period, when);

	const ibTotalsPeriod unit = ibNumberPeriodicityUnit(period);
	key.m_from = when.BeginOfPeriod(unit).GetValue();
	key.m_to   = when.BeginOfNextPeriod(unit).GetValue();

	const ibValueMetaObjectAttributePredefined* dateAttribute = meta->GetDocumentDate();
	if (dateAttribute != nullptr && dateAttribute->GetQueryColumn() != nullptr) {
		for (const ibColumnSlot& slot : DescribeColumnLayout(*dateAttribute->GetQueryColumn())) {
			if (slot.m_role == ibColumnRole::Date) {
				key.m_dateField = slot.m_name;
				break;
			}
		}
	}
	return key;
}

