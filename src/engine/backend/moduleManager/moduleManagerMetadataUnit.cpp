////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : meta-access 
////////////////////////////////////////////////////////////////////////////

#include "moduleManager.h"
#include "metaObjectCollection.h"
#include "backend/metaData.h"

#include <iterator>   // std::size — the table of kinds

// Metadata.Catalogs, … — the metaobjects of one kind themselves (metaObjectCollection.h).
class ibValueMetadataCollection : public ibValueMetaObjectCollection {
public:

	ibValueMetadataCollection() : ibValueMetaObjectCollection(nullptr) {}
	ibValueMetadataCollection(const ibClassId& clsid, ibMetaData* metaData) : ibValueMetaObjectCollection(metaData) {
		m_listValue = m_metaData->GetAnyArrayObject(clsid);
	}

protected:

	virtual ibValue ElementValue(ibValueMetaObject* const& object) const override {
		return object != nullptr ? ibValue(object) : ibValue();
	}
};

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

// …and after the kinds, what a script asks of the application itself — its name, its caption in the session's language and
// its version (ibValueMetaObjectApplication::GetApplicationVersion). Numbered after the kinds, in this order.
enum ibMetadataOwn {
	ibMetadataName,
	ibMetadataSynonym,
	ibMetadataVersion,
};

constexpr const ibChar* s_metadataOwn[] = { ibT("Name"), ibT("Synonym"), ibT("Version") };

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
		pvarPropVal = new ibValueMetadataCollection(s_metadataKinds[lPropNum].m_clsid, m_metaData);
		return true;
	}
	const ibValueMetaObject* const root = m_metaData->GetRootMetaObject();
	if (root == nullptr)
		return false;
	switch (static_cast<ibMetadataOwn>(lPropNum - (long)std::size(s_metadataKinds))) {
	case ibMetadataName:
		pvarPropVal = root->GetName();
		return true;
	case ibMetadataSynonym:
		pvarPropVal = root->GetSynonym();
		return true;
	case ibMetadataVersion: {
		// An external report's or data tool's own Metadata has no application, and no version.
		const ibValueMetaObjectApplication* const application = CastValue<ibValueMetaObjectApplication>(root);
		pvarPropVal = application != nullptr ? application->GetApplicationVersion() : ibString();
		return true;
	}
	}
	return false;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

SYSTEM_TYPE_REGISTER(ibValueMetadataCollection, "MetadataCollection", system_to_clsid("MG_MDCOL"));