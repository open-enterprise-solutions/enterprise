////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : base manager for catalogs, docs etc..  
////////////////////////////////////////////////////////////////////////////

#include "globalContextManager.h"
#include "backend/system/value/valueJob.h"   // ScheduledJobs.Predefined — the collection, its row and the schedule
#include "backend/system/value/valueBackgroundJob.h"   // BackgroundJobs


#include "backend/objCtor.h"
#include "metaObjectCollection.h"

constexpr ibClassId g_valueManagerCollectionCLSID = system_to_clsid("MG_SYAM");

// Catalogs, Documents, … — the MANAGERS of one metatype, one per object that has one (metaObjectCollection.h).
class ibValueManagerCollection : public ibValueMetaObjectCollection {
public:

	ibValueManagerCollection() : ibValueMetaObjectCollection(nullptr), m_clsid(0) {}
	ibValueManagerCollection(const ibClassId& clsid, ibMetaData* metaData)
		: ibValueMetaObjectCollection(metaData), m_clsid(clsid) {
		for (const auto object : m_metaData->GetAnyArrayObject(clsid))
			if (m_metaData->GetTypeCtor(object, ibCtorObjectMetaType::ibCtorObjectMetaType_Manager) != nullptr)
				m_listValue.push_back(object);
	}

	// Its own id, not the registry's. Not m_clsid below: that is the kind of metadata it manages.
	virtual ibClassId GetClassType() const override { return g_valueManagerCollectionCLSID; }

	virtual ibString GetClassName() const override {
		ibCtorAbstractType* so = m_metaData != nullptr ? m_metaData->GetAvailableCtor(m_clsid) : nullptr;
		if (so != nullptr)
			return so->GetClassName() + ibT("Manager");
		return ibValueMetaObjectCollection::GetClassName();
	}

	virtual ibString GetString() const override {
		ibCtorAbstractType* so = m_metaData != nullptr ? m_metaData->GetAvailableCtor(m_clsid) : nullptr;
		if (so != nullptr)
			return so->GetClassName() + ibT("Manager");
		return ibValueMetaObjectCollection::GetString();
	}

protected:

	// The object's manager, made for the asking; an empty element — the editor's sample of a walk — has none.
	virtual ibValue ElementValue(ibValueMetaObject* const& object) const override {
		ibCtorMetaValueType* const so = object != nullptr
			? m_metaData->GetTypeCtor(object, ibCtorObjectMetaType::ibCtorObjectMetaType_Manager) : nullptr;
		return so != nullptr ? so->CreateObject() : ibValue();
	}

private:

	ibClassId m_clsid;
};


// ScheduledJobs — ONE door, TWO forks. Both kinds of scheduled job live behind the same name,
// because they are one mechanism and not two that happen to sound alike:
//
//   ScheduledJobs.Predefined.…      — the predefined jobs: no rows, no manager of their own, so
//                                     the fork IS the collection — every one of them, with its
//                                     live settings, walked with For Each.
//   ScheduledJobs.Parameterized.<Name>
//                                   — a parameterized job's manager, the ordinary one a reference
//                                     object gets: Select(), FindByDescription(), Execute(ref).
//
// Two forks rather than "predefined here, job names directly there": a name at the top level
// would put the platform's own member and an application's job in one namespace, where the first
// job called Predefined shadows the way to reach every other one. Naming both sides also says
// which kind one is looking at, which is the question a reader of the script actually has.
//
// Two forks and nothing more, so the door is a value with two properties, not a Structure: a structure is a
// map somebody fills, and counting or walking this one answered about the platform's own members. A fork is
// made when it is read, as every manager the global context hands out is — Predefined reads the base afresh.
void ibValueScheduledJobsManager_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendProp(ibT("Predefined"));
	helper.AppendProp(ibT("Parameterized"));
}

class ibValueScheduledJobsManager : public ibValueStaticMembers<&ibValueScheduledJobsManager_BindNames> {
public:
	ibValueScheduledJobsManager() : ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true), m_metaData(nullptr) {}
	explicit ibValueScheduledJobsManager(ibMetaData* metaData)
		: ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true), m_metaData(metaData) {}

	virtual ibString GetString() const override { return ibT("ScheduledJobsManager"); }

	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override {
		switch (lPropNum) {
		case enPredefined:
			pvarPropVal = new ibValuePredefinedJobs(m_metaData);
			return true;
		case enParameterized:
			// The SAME parameterised manager every other metatype gets — handed this metatype's clsid.
			// Nothing about jobs is special on this side, and that is the point: a job's rows select
			// exactly like a catalog's.
			pvarPropVal = new ibValueManagerCollection(g_metaParameterizedJobCLSID, m_metaData);
			return true;
		}
		return false;
	}

private:

	// In the order the binder appends them.
	enum Prop {
		enPredefined,
		enParameterized,
	};

	ibMetaData* m_metaData;
};

enum
{
	enConstants = 0,
	enCatalogs,
	enDocuments,
	enDocumentJournals,
	enEnumerations,
	enDataTools,
	enExternalDataTools,
	enReports,
	enExternalReports,
	enInformationRegisters,
	enAccumulationRegisters,
	enChartsOfCharacteristicTypes,
	enChartsOfAccounts,
	enAccountingRegisters,
	enChartsOfCalculationTypes,
	enCalculationRegisters,
	enSequences,
	enScheduledJobs,
	enSessionParameters,
	enFeatureOptions,
	enBackgroundJobs,
	enFullTextSearch
};

void ibValueGlobalContextManager::FillMembers(ibMemberTable& helper) const
{
	// Read, never assigned: `documents = 1` in a module means this name whatever its letters' case, and the value went nowhere
	// without a word (2026-12-29).
	const auto append = [&helper](const ibString& name) { helper.AppendProp(name, true, false, ibNOT_FOUND); };

	append(ibT("Constants"));
	append(ibT("Catalogs"));
	append(ibT("Documents"));
	// The journals of documents: `DocumentJournals.<Name>`.
	append(ibT("DocumentJournals"));
	append(ibT("Enumerations"));
	append(ibT("DataTools"));
	append(ibT("ExternalDataTools"));
	append(ibT("Reports"));
	append(ibT("ExternalReports"));
	append(ibT("InformationRegisters"));
	append(ibT("AccumulationRegisters"));
	append(ibT("ChartsOfCharacteristicTypes"));
	append(ibT("ChartsOfAccounts"));
	append(ibT("AccountingRegisters"));
	append(ibT("ChartsOfCalculationTypes"));
	append(ibT("CalculationRegisters"));
	// Where a border is read and said — `Sequences.<Name>.GetBorder(…)` / `SetBorder(…)`.
	append(ibT("Sequences"));
	// ONE entry point for scheduled work, two forks inside it — Predefined and Parameterized. See
	// ibValueScheduledJobsManager above for why both live behind one name.
	append(ibT("ScheduledJobs"));
	// The application's own declared parameters of this session. Read anywhere,
	// written only by the session module (metaSessionParameterObject.h).
	append(ibT("SessionParameters"));
	// Whether a part of the application is used in this base — `FeatureOptions.<Name>.Get()`. Each
	// option IS a constant, so the manager a name yields is the constant's own (metaFeatureOptionObject.h).
	append(ibT("FeatureOptions"));
	// Work running on its own, found again — `BackgroundJobs.GetBackgroundJobs(…)`, `FindByUUID(…)`; started by
	// RunBackground. Not metadata: the jobs are the base's, whatever the application declares.
	append(ibT("BackgroundJobs"));
	// The base's full-text search - its mode and its index (valueFullTextSearch.h).
	append(ibT("FullTextSearch"));
}

#include "backend/metaCollection/metaSessionParameterObject.h"   // the metatype AND the value it yields
#include "backend/metaCollection/partial/dataToolManager.h"
#include "backend/metaCollection/partial/dataReportManager.h"
#include "backend/system/value/valueFullTextSearch.h"

bool ibValueGlobalContextManager::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum)
	{
	case enConstants:
		pvarPropVal = new ibValueManagerCollection(g_metaConstantCLSID, m_metaData);
		return true;
	case enCatalogs:
		pvarPropVal = new ibValueManagerCollection(g_metaCatalogCLSID, m_metaData);
		return true;
	case enDocuments:
		pvarPropVal = new ibValueManagerCollection(g_metaDocumentCLSID, m_metaData);
		return true;
	case enDocumentJournals:
		pvarPropVal = new ibValueManagerCollection(g_metaDocumentJournalCLSID, m_metaData);
		return true;
	case enEnumerations:
		pvarPropVal = new ibValueManagerCollection(g_metaEnumerationCLSID, m_metaData);
		return true;
	case enDataTools:
		pvarPropVal = new ibValueManagerCollection(g_metaDataToolCLSID, m_metaData);
		return true;
	case enExternalDataTools:
		pvarPropVal = new ibValueManagerDataObjectExternalDataTool();
		return true;
	case enReports:
		pvarPropVal = new ibValueManagerCollection(g_metaReportCLSID, m_metaData);
		return true;
	case enExternalReports:
		pvarPropVal = new ibValueManagerDataObjectExternalReport();
		return true;
	case enInformationRegisters:
		pvarPropVal = new ibValueManagerCollection(g_metaInformationRegisterCLSID, m_metaData);
		return true;
	case enAccumulationRegisters:
		pvarPropVal = new ibValueManagerCollection(g_metaAccumulationRegisterCLSID, m_metaData);
		return true;
	case enChartsOfCharacteristicTypes:
		pvarPropVal = new ibValueManagerCollection(g_metaChartOfCharacteristicTypesCLSID, m_metaData);
		return true;
	case enChartsOfAccounts:
		pvarPropVal = new ibValueManagerCollection(g_metaChartOfAccountsCLSID, m_metaData);
		return true;
	case enAccountingRegisters:
		pvarPropVal = new ibValueManagerCollection(g_metaAccountingRegisterCLSID, m_metaData);
		return true;
	case enChartsOfCalculationTypes:
		pvarPropVal = new ibValueManagerCollection(g_metaChartOfCalculationTypesCLSID, m_metaData);
		return true;
	case enCalculationRegisters:
		pvarPropVal = new ibValueManagerCollection(g_metaCalculationRegisterCLSID, m_metaData);
		return true;
	case enSequences:
		pvarPropVal = new ibValueManagerCollection(g_metaSequenceCLSID, m_metaData);
		return true;
	case enScheduledJobs:
		pvarPropVal = new ibValueScheduledJobsManager(m_metaData);
		return true;
	case enSessionParameters:
		pvarPropVal = new ibValueSessionParameters(m_metaData);
		return true;
	case enFeatureOptions:
		pvarPropVal = new ibValueManagerCollection(g_metaFeatureOptionCLSID, m_metaData);
		return true;
	case enBackgroundJobs:
		pvarPropVal = new ibValueBackgroundJobsManager();
		return true;
	case enFullTextSearch:
		pvarPropVal = new ibValueFullTextSearchManager();
		return true;
	}

	return false;
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

SYSTEM_TYPE_REGISTER(ibValueGlobalContextManager, "GlobalContextManager", system_to_clsid("MG_SYSM"));
SYSTEM_TYPE_REGISTER(ibValueManagerCollection, "ManagerCollection", g_valueManagerCollectionCLSID);
SYSTEM_TYPE_REGISTER(ibValueScheduledJobsManager, "ScheduledJobsManager", system_to_clsid("MG_SCJOB"));
