////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : meta-access 
////////////////////////////////////////////////////////////////////////////

#include "moduleManager.h"
#include "metaObjectCollection.h"
#include "backend/metaData.h"
#include "backend/metaCollection/metaIntrospect.h"   // ibFindMetaObject, ibFindMetaObjectById - the two searches
#include "backend/system/value/valueType.h"          // ibValueType - what FindByType takes
#include "backend/backend_exception.h"

#include <iterator>   // std::size — the table of kinds

namespace {

// THE KINDS, one per member, in the members' order: the name a script reads and the kind it stands for. A member's
// number is its position here, so FillMembers and GetPropVal read one table.
struct ibMetadataKind {
	const ibChar* m_name;
	ibClassId     m_clsid;
};

constexpr ibMetadataKind s_metadataKinds[] = {
	{ ibT("SharedModules"),               g_metaSharedModuleCLSID },
	{ ibT("SharedForms"),                 g_metaSharedFormCLSID },
	{ ibT("SharedTemplates"),             g_metaSharedTemplateCLSID },
	{ ibT("Constants"),                   g_metaConstantCLSID },
	{ ibT("Catalogs"),                    g_metaCatalogCLSID },
	{ ibT("Documents"),                   g_metaDocumentCLSID },
	{ ibT("DocumentJournals"),            g_metaDocumentJournalCLSID },
	{ ibT("Enumerations"),                g_metaEnumerationCLSID },
	{ ibT("DataTools"),                   g_metaDataToolCLSID },
	{ ibT("Reports"),                     g_metaReportCLSID },
	{ ibT("InformationRegisters"),        g_metaInformationRegisterCLSID },
	{ ibT("AccumulationRegisters"),       g_metaAccumulationRegisterCLSID },
	{ ibT("ChartsOfCharacteristicTypes"), g_metaChartOfCharacteristicTypesCLSID },
	{ ibT("ChartsOfAccounts"),            g_metaChartOfAccountsCLSID },
	{ ibT("AccountingRegisters"),         g_metaAccountingRegisterCLSID },
	{ ibT("ChartsOfCalculationTypes"),    g_metaChartOfCalculationTypesCLSID },
	{ ibT("CalculationRegisters"),        g_metaCalculationRegisterCLSID },
	{ ibT("Sequences"),                   g_metaSequenceCLSID },
};

// …and after the kinds, what a script asks of the application itself — its name, its caption in the session's language,
// its version - the compatibility version, a number (ibMetaData::GetVersion) - and what it says of itself, each by the
// root's property of that name. Numbered after the kinds, in this order.
enum ibMetadataOwn {
	ibMetadataName,
	ibMetadataSynonym,
	ibMetadataVersion,
};

constexpr const ibChar* s_metadataOwn[] = { ibT("Name"), ibT("Synonym"), ibT("Version"), ibT("BriefInformation"),
	ibT("DetailedInformation"), ibT("Copyright"), ibT("VendorInformationAddress"), ibT("ApplicationInformationAddress") };

// The searches over the whole application, in the order the binder appends them.
enum {
	enFindByType,
	enFindByFullName,
};

} // namespace

ibValueModuleManager::ibValueMetadataUnit::ibValueMetadataUnit(ibMetaData* metaData) :
	ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true), m_metaData(metaData)
{
	m_members.Bind(this, &ibValueMetadataUnit::FillMembers);
}

ibValueModuleManager::ibValueMetadataUnit::~ibValueMetadataUnit()
{
}

void ibValueModuleManager::ibValueMetadataUnit::FillMembers(ibMemberTable& helper) const
{
	// The clsid rides whole in the property's data (64 bits) — GetPropVal dispatches by ordinal and re-supplies it.
	for (const ibMetadataKind& kind : s_metadataKinds)
		helper.AppendProp(kind.m_name, true, false, static_cast<std::int64_t>(kind.m_clsid));
	for (const ibChar* own : s_metadataOwn)
		helper.AppendProp(own, true, false, static_cast<std::int64_t>(ibNOT_FOUND));

	helper.AppendFunc(ibT("FindByType"), 1, ibT("FindByType(type : type)"));
	helper.AppendFunc(ibT("FindByFullName"), 1, ibT("FindByFullName(fullName : string)"));
}

//****************************************************************************
//*                              Override attribute                          *
//****************************************************************************

bool ibValueModuleManager::ibValueMetadataUnit::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	return false;
}

bool ibValueModuleManager::ibValueMetadataUnit::GetPropVal(const long lPropNum, ibValue& pvarPropVal)//attribute value
{
	if (lPropNum < 0)
		return false;
	if (lPropNum < (long)std::size(s_metadataKinds)) {
		pvarPropVal = new ibValueMetaObjectCollection(m_metaData->GetAnyArrayObject(s_metadataKinds[lPropNum].m_clsid), m_metaData);
		return true;
	}
	const ibValueMetaObject* const root = m_metaData->GetRootMetaObject();
	const std::size_t own = lPropNum - std::size(s_metadataKinds);
	if (root == nullptr || own >= std::size(s_metadataOwn))
		return false;
	switch (own) {
	case ibMetadataName:
		pvarPropVal = root->GetName();
		return true;
	case ibMetadataSynonym:
		pvarPropVal = root->GetSynonym();
		return true;
	case ibMetadataVersion:
		pvarPropVal = m_metaData->GetVersion();
		return true;
	}
	// The root of an external report has no such words, and says nothing.
	if (const ibProperty* const property = root->GetProperty(s_metadataOwn[own]))
		return property->GetDataValue(pvarPropVal);
	pvarPropVal = ibString();
	return true;
}

//****************************************************************************
//*                              Override method                             *
//****************************************************************************

// The metaobject a type is of - a reference's, a record set's, a section's - and the one a full name says; Undefined for a
// type of no object, a Number, and for a name nothing has.
bool ibValueModuleManager::ibValueMetadataUnit::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	ibValueMetaObject* object = nullptr;
	switch (lMethodNum) {
	case enFindByType: {
		ibValueType* type = nullptr;
		if (!paParams[0]->ConvertToValue(type))
			ibBackendRuntimeException::Error(_("Metadata.FindByType takes a type, as TypeOf(value) answers it"));
		if (IsMetaValue(type->GetOwnerTypeClass()))
			object = ibFindMetaObjectById(m_metaData, clsid_appMetaId(type->GetOwnerTypeClass()));
		break;
	}
	case enFindByFullName:
		object = ibFindMetaObject(m_metaData, paParams[0]->GetString());
		break;
	default:
		return false;
	}
	pvarRetValue = object != nullptr ? ibValue(object) : ibValue();
	return true;
}
