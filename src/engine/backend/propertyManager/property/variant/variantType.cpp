#include "variantType.h"
#include "backend/metaData.h"
#include "backend/objCtor.h"   // ibOpenBarriers — what a declared type holds in the application

ibString ibVariantAttribute::GetString() const
{
	ibString strDescr;
	if (m_ownerProperty != nullptr) {
		// The same owner as DoRefreshTypeDesc, and the same answer when it has no application: the value
		// registry names what it holds itself.
		const ibMetaData* metaData = m_ownerProperty->GetMetaData();
		for (const auto clsid : m_typeDesc.GetClsidList()) {
			// One look-up answers both: whether the type is known, and its name.
			const ibCtorAbstractType* typeCtor = metaData != nullptr ? metaData->GetAvailableCtor(clsid) : ibValue::GetAvailableCtor(clsid);
			if (typeCtor == nullptr)
				continue;
			strDescr = strDescr.IsEmpty() ? typeCtor->GetClassName() : strDescr + ibT(", ") + typeCtor->GetClassName();
		}
	}
	return strDescr;
}

void ibVariantAttribute::DoSetDefaultMetaType() {
	if (m_ownerProperty != nullptr)
		m_typeDesc.SetDefaultMetaType(ibBackendTypeApplicationFactory::GetDefaultTypeByFilter(m_ownerProperty->GetFilterDataType()));
}

void ibVariantAttribute::DoSetFromMetaId(const ibAppMetaId& id)
{
	if (m_ownerProperty != nullptr && id.IsOk()) {

		// An attribute is found in an application; an owner that has none (see DoRefreshTypeDesc) finds none.
		const ibMetaData* metaData = m_ownerProperty->GetMetaData();
		if (metaData == nullptr) {
			SetDefaultMetaType();
			return;
		}

		const ibValueMetaObjectAttributeBase* attribute = metaData->FindAnyObjectByFilter<ibValueMetaObjectAttributeBase>(id, true);
		if (attribute != nullptr && attribute->IsAllowed()) {
			m_typeDesc.SetDefaultMetaType(attribute->GetTypeDesc());
			return;
		}

		const ibValueMetaObjectTableData* metaTable = metaData->FindAnyObjectByFilter<ibValueMetaObjectTableData>(id, true);
		if (metaTable != nullptr && metaTable->IsAllowed()) {
			m_typeDesc.SetDefaultMetaType(metaTable->GetTypeDesc());
			return;
		}

		SetDefaultMetaType();
	}
}

void ibVariantAttribute::DoSetFromTypeId(const ibTypeDescription& td)
{
	// ⭐ THE SAME DECLARATION IS NO NEW ONE. A field bound to a source is given its leaf's type each time it is asked for its
	// own (ibVariantSource::RefreshTypeFromSource), a cell at a time, and opening the same barriers over again took 6% of a
	// loaded server's processor (2026-12-31).
	if (!(td == m_typeDesc)) {
		m_typeDesc = td;
		m_object_version = 0;   // refreshed as a new value is — its barriers derived again
	}
	RefreshTypeDesc();
}

void ibVariantAttribute::DoRefreshTypeDesc()
{
	if (m_ownerProperty != nullptr) {

		// 🛑 THE OWNER NEED NOT BELONG TO AN APPLICATION. A value table's column answers the ACTIVE one, and a
		// process may have none — a test, a headless tool before it opens a base. The check below then read the
		// application through nothing, and giving a table's column a type there was an access violation
		// (ValueTableVerbs.AColumnAddedWithoutAType_KeepsTextOfAnyLength, on every platform of CI, 2026-09-22):
		// the untyped columns every other test used never came here. Without an application there is nothing a
		// type can have been removed from — the value registry's own types stand as given, the same rule
		// ibValueTypeDescription::AdjustValue keeps for the same process.
		const ibMetaData* metaData = m_ownerProperty->GetMetaData();
		if (metaData == nullptr) {
			if (!m_typeDesc.IsOk()) SetDefaultMetaType();
			return;
		}

		const unsigned int object_version = metaData->GetFactoryCountChanges();
		if (object_version != m_object_version.load(std::memory_order_acquire)) {
			const std::lock_guard<std::mutex> lock(m_refreshMutex);
			if (object_version == m_object_version.load(std::memory_order_relaxed)) {
				if (!m_typeDesc.IsOk()) SetDefaultMetaType();
				return;
			}

			// The declaration loses a type no longer registered (over a copy of its list); what a value may be is the
			// declaration with its barriers opened (ibOpenBarriers — a barrier stands for its members). Left empty when
			// no barrier was replaced: the declaration answers then.
			const std::vector<ibClassId> declared = m_typeDesc.GetClsidList();
			for (const auto clsid : declared)
				if (!metaData->IsRegisterCtor(clsid))
					m_typeDesc.ClearMetaType(clsid);
			const ibTypeDescription holds = ibOpenBarriers(m_typeDesc, metaData);
			m_typeValueDesc = holds.GetClsidList() != m_typeDesc.GetClsidList() ? holds : ibTypeDescription();

			m_object_version.store(object_version, std::memory_order_release);
		}

		if (!m_typeDesc.IsOk()) SetDefaultMetaType();
	}
}