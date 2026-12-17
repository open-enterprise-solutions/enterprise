////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : accounting register metaData
////////////////////////////////////////////////////////////////////////////

#include "accountingRegister.h"

#include <algorithm>   // std::find — the posting block is a handful of pointers
#include <limits>      // std::numeric_limits — a saved field side's id must fit a metaId
#include <set>         // the fields laid out with the posting block, asked once per attribute
#include "backend/metaCollection/dimension/metaDimensionObject.h"   // IsBalanceDimension — does this field split
#include "backend/metaCollection/resource/metaResourceObject.h"     // IsBalanceResource  — the same question of a figure
#include "core/serialize/dataBuilder.h"
#include "chartOfAccounts.h"
#include "chartOfCharacteristicTypes.h"   // the CONTOUR — a slot's value type is the chart's own composition
#include "backend/system/value/valueDynamicList.h"   // ibValueDynamicList — the standard list migrates onto the universal dynamic list
#include "backend/system/systemManager.h"            // ibValueSystemFunction::Message — the message pane, not a dialog
#include "backend/metadataApplication.h"
#include "backend/moduleManager/moduleManager.h"

namespace {

// A breakdown slot's caption on side `sidePrefix` — the side SAID, as every reading of the register says it
// (ibRegSideCaption: "Дт" / "Кт"), and nothing where the register has one side. The prefix went in as it is
// SPELLED, so a Ukrainian tree read "Аналітика Dr1", and the credit side carried "Cr" inside its own msgid
// (Max, 2026-11-14).
ibString SideCaption(const ibString& sidePrefix)
{
	return sidePrefix.IsEmpty() ? ibString() : ibRegSideCaption(sidePrefix == ibT("Cr"));
}

ibString AccountDimensionSynonym(const ibString& sidePrefix, unsigned int no)
{
	return ibString::Format(_("Account dimension %s%u"), SideCaption(sidePrefix), no);
}

ibString AccountDimensionKindSynonym(const ibString& sidePrefix, unsigned int no)
{
	return ibString::Format(_("Account dimension %s%u kind"), SideCaption(sidePrefix), no);
}

} // namespace

ibValueMetaObjectAccountingRegister::ibValueMetaObjectAccountingRegister() : ibValueMetaObjectRegisterData()
{
	// The two totals tables are declared with their initialiser on the class itself — see
	// accountingRegister.h; nothing about them is done here.
}

// The standard procedures it declares (ibValueMetaObject::GetStandartProcedures).
void ibValueMetaObjectAccountingRegister::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Object) {
		list.SetDefaultProcedure(ibT("BeforeWrite"), ibContentHelper::eProcedureHelper, { ibT("Cancel"), ibT("Replacing") });
		list.SetDefaultProcedure(ibT("OnWrite"), ibContentHelper::eProcedureHelper, { ibT("Cancel"), ibT("Replacing") });
		list.SetDefaultProcedure(ibT("BeforeDelete"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("OnDelete"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
	}
	if (kind == ibStandartProcedureKind::Manager) {
		list.SetDefaultProcedure(ibT("FormGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("Form"), ibT("Cancel") });
	}
}

ibValueMetaObjectAccountingRegister::~ibValueMetaObjectAccountingRegister()
{
}

ibValueMetaObjectFormBase* ibValueMetaObjectAccountingRegister::GetDefaultFormById(const ibFormType& id) const
{
	if (id == eFormList && m_propertyDefFormList->GetValueAsInteger() != ibNOT_FOUND)
		return FindFormObjectByFilter(m_propertyDefFormList->GetValueAsInteger());
	return nullptr;
}

#pragma region _form_builder_h_
ibFormPtr<ibBackendValueForm> ibValueMetaObjectAccountingRegister::GetListForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(request, eFormList, ownerControl,
		ibCreateList(request.m_create, GetQueryable(), GetRegisterPeriod()->GetQueryColumn()));   // migrated onto the universal dynamic list
}
#pragma endregion

bool ibValueMetaObjectAccountingRegister::ReadData(const ibDataNode& node)
{
	m_propertyAttributeRecordType->SetNodeValue(node.GetProperty(m_propertyAttributeRecordType->GetName()));
	m_propertyAttributeAccount->SetNodeValue(node.GetProperty(m_propertyAttributeAccount->GetName()));
	// THE SLOTS COME BACK FROM THE FILE, not from a count.
	//
	// Their number is the chart of accounts' business, but their IDS are theirs alone — an id is
	// what the physical column is named after (fld<metaId>), so a slot rebuilt with a fresh one
	// would point at a column holding no data. Read until the names run out: the file itself says
	// how many were saved, and that is the only source that cannot disagree with what is stored.
	// ⭐⭐ THE NAME MUST BE THE ONE THAT WAS WRITTEN — INCLUDING THE SIDE PREFIX.
	//
	// A correspondence register names its debit slots "AccountDimensionDr1", not "AccountDimension1"
	// (SyncAccountDimensionSlots: the prefix appears whenever there are two sides to tell apart). This
	// loop looked for the UNPREFIXED name only, so on a correspondence register it found nothing,
	// broke on the first iteration, and left the debit slots to be re-created from scratch.
	//
	// Re-created means NEW METAIDS — and a metaId is what the physical column is named after. Every
	// load minted a fresh set: the saved application ended up holding slots the working one had
	// never heard of, the id counter of each container marched on independently, and a dimension
	// added afterwards was handed a number a slot in the other container already owned. The apply
	// then tried to drop reference columns belonging to a slot nobody had created, which is the
	// "column FLDnnnn_RTRef does not exist" that closed every attempt.
	//
	// The side is not stored separately: the presence of the credit block below is what records
	// correspondence, and it is read the same way. So the prefix is DERIVED here exactly as it is
	// derived when writing — try the prefixed name first, fall back to the bare one for registers
	// saved one-sided.
	for (unsigned int no = 1; ; no++) {
		// ⭐⭐ BOTH SPELLINGS ARE TRIED PER SLOT — the fallback this comment always promised, but
		// which the code did not do.
		//
		// A register saved in correspondence names its debit slots AccountDimensionDr<N>, a
		// one-sided one AccountDimension<N>. The prefix used to be decided ONCE, up front, from
		// whether `AccountDimensionCr1` happened to be in the file — using a neighbouring block as
		// evidence about THIS one. So the moment the credit block was missing for any reason, the
		// debit slots were looked up under the wrong name, the very first FindProperty answered
		// null, and the loop broke on iteration one: not "the credit half is gone" but
		// a breakdown of zero slots, the WHOLE breakdown lost.
		//
		// The schema snapshot then knew of no slots at all while the DDL still built them, so every
		// apply re-issued ADD for columns that already existed — surfacing as RDB$INDEX_15 three
		// layers from here. Asking each slot for its own name costs one extra lookup and cannot be
		// wrong about a block it is not part of.
		ibString slotName = ibString::Format(ibT("AccountDimensionDr%u"), no);
		auto saved = node.FindProperty(slotName);
		if (!saved) {
			slotName = ibString::Format(ibT("AccountDimension%u"), no);
			saved = node.FindProperty(slotName);
		}
		if (!saved)
			break;

		// The label follows the name that was actually found, not a prefix guessed elsewhere.
		const ibString debitPrefix = slotName.StartsWith(ibT("AccountDimensionDr")) ? ibT("Dr") : ibEmptyString;

		ibValueMetaObjectAttributePredefined* slot = CreateEmptyType(
			slotName, AccountDimensionSynonym(debitPrefix, no),
			ibEmptyString, false, ibItemMode::ibItemMode_Item);

		const auto child = saved->AsChild();
		if (child)
			slot->LoadNode(*child);

		// The KIND half of the same pair — its own metaobject, its own id, its own column. Derived
		// from the slot's own name, so the two halves cannot end up under different spellings.
		const ibString kindName = slotName + ibT("Kind");
		ibValueMetaObjectAttributePredefined* kind = CreateEmptyType(
			kindName, AccountDimensionKindSynonym(debitPrefix, no),
			ibEmptyString, false, ibItemMode::ibItemMode_Item);

		if (auto savedKind = node.FindProperty(kindName)) {
			const auto kindChild = savedKind->AsChild();
			if (kindChild)
				kind->LoadNode(*kindChild);
		}

		m_accountDimensionKinds.push_back(kind);
		m_accountDimensionSlots.push_back(slot);
	}

	// The credit side. Its presence in the file IS the record that this register was saved in
	// correspondence mode — the property says so too, and the two are written together.
	for (unsigned int no = 1; ; no++) {
		const ibString valueName = ibString::Format(ibT("AccountDimensionCr%u"), no);
		auto savedValue = node.FindProperty(valueName);
		if (!savedValue)
			break;

		ibValueMetaObjectAttributePredefined* value = CreateEmptyType(
			valueName, AccountDimensionSynonym(ibT("Cr"), no),
			ibEmptyString, false, ibItemMode::ibItemMode_Item);
		const auto valueChild = savedValue->AsChild();
		if (valueChild)
			value->LoadNode(*valueChild);

		const ibString kindName = ibString::Format(ibT("AccountDimensionCr%uKind"), no);
		ibValueMetaObjectAttributePredefined* kind = CreateEmptyType(
			kindName, AccountDimensionKindSynonym(ibT("Cr"), no),
			ibEmptyString, false, ibItemMode::ibItemMode_Item);
		if (auto savedKind = node.FindProperty(kindName)) {
			const auto kindChild = savedKind->AsChild();
			if (kindChild)
				kind->LoadNode(*kindChild);
		}

		m_accountDimensionKindsCr.push_back(kind);
		m_accountDimensionSlotsCr.push_back(value);
	}

	if (auto savedAccountCr = node.FindProperty(ibT("AccountCr"))) {
		m_accountCr = CreateEmptyType(ibT("AccountCr"), _("Credit account"),
			ibEmptyString, false, ibItemMode::ibItemMode_Item);
		const auto child = savedAccountCr->AsChild();
		if (child)
			m_accountCr->LoadNode(*child);
	}

	// THE SIDES OF THE FIELDS KEPT PER SIDE — keyed in the file by the side and the FIELD'S id
	// (`Dr1391`, `Cr1391`), not by their names: a side is named after its field, and a field renamed
	// between two saves would otherwise leave its sides unfindable and re-created under new ids.
	if (auto saved = node.FindChild(ibT("FieldSides"))) {
		for (const std::pair<ibString, ibDataValue>& entry : saved->Fields()) {
			const bool credit = entry.first.StartsWith(ibT("Cr"));
			long long field = 0;
			// The field's application metaId, whole: a number past the widest package's is not an id this application
			// could have written.
			if ((!credit && !entry.first.StartsWith(ibT("Dr"))) || !entry.first.Mid(2).ToLongLong(&field)
			    || field <= 0 || field > ibAppMetaId(ibAppMetaId::kPackageIdEnd - 1, -1).GetValue())
				continue;

			const ibAppMetaId id = field;
			auto found = std::find_if(m_fieldSides.begin(), m_fieldSides.end(),
				[&id](const ibFieldSides& sides) { return sides.m_field == id; });
			if (found == m_fieldSides.end()) {
				ibFieldSides sides;
				sides.m_field = id;
				m_fieldSides.push_back(sides);
				found = m_fieldSides.end() - 1;
			}

			ibValueMetaObjectAttributePredefined* side = CreateEmptyType(entry.first, ibEmptyString,
				ibEmptyString, false, ibItemMode::ibItemMode_Item);
			if (const auto child = entry.second.AsChild())
				side->LoadNode(*child);
			(credit ? found->m_cr : found->m_dr) = side;
		}
	}

	m_propertyDefFormList->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormList->GetName())));

	m_propertyChartOfAccounts->SetNodeValue(node.GetProperty(m_propertyChartOfAccounts->GetName()));

	// ⭐⭐ THE TWO SWITCHES ARE READ BACK, and their absence here was the root of the whole
	// "restructuring does not apply" arc.
	//
	// Correspondence and SplitTotals were declared, edited and USED to build the schema — and never
	// written or read. So they lived for as long as the studio held the object in memory and were
	// reborn at their DEFAULTS the moment the saved application was re-read. The re-read produces
	// the BASELINE the next apply diffs against, which means:
	//   * turning a switch OFF applied correctly, then the baseline came back saying ON;
	//   * turning it ON again diffed ON against ON, emitted nothing, and left the physical table
	//     without the column the maintenance was about to be written for — "Column unknown T.SHARD_";
	//   * and it looked INTERMITTENT, because whether it broke depended on which way the setting
	//     happened to differ from the default that round.
	//
	// The accumulation register serialises its own SplitTotals (accumulationRegisterMetadata.cpp) and
	// therefore never showed any of this — the difference between the two registers that named the bug.
	//
	// An application written before this reads no property and keeps the constructor's default, which
	// is the behaviour it already had.
	m_propertyCorrespondence->SetNodeValue(node.GetProperty(m_propertyCorrespondence->GetName()));
	m_propertySplitTotals->SetNodeValue(node.GetProperty(m_propertySplitTotals->GetName()));

	// Absent sub-node = an application written before the totals tables existed. The object keeps the
	// id it was given at construction rather than being left at zero — and a zero id is what makes the
	// schema differ pour one register's columns into another's table.
	if (auto totals = node.FindChild(ibT("DebitTotals")))
		m_totalsDr->LoadNode(*totals);
	if (auto totals = node.FindChild(ibT("CreditTotals")))
		m_totalsCr->LoadNode(*totals);
	// (A file written while the account grain existed still carries `DebitAccountTotals` /
	// `CreditAccountTotals`; nothing reads them now, and the next save leaves them out.)

	m_propertyObjectModule->SetNodeValue(node.GetProperty(m_propertyObjectModule->GetName()));
	m_propertyManagerModule->SetNodeValue(node.GetProperty(m_propertyManagerModule->GetName()));

	return ibValueMetaObjectRegisterData::ReadData(node);
}

bool ibValueMetaObjectAccountingRegister::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyAttributeRecordType->GetName(), m_propertyAttributeRecordType->GetNodeValue());
	node.SetProperty(m_propertyAttributeAccount->GetName(), m_propertyAttributeAccount->GetNodeValue());
	// Every LIVING pair is written, and living is the vector itself: lowering the chart's number
	// DELETES the tail pair (SyncAccountDimensionSlots), so there is no second count to consult here.
	// Written by a count beside the vector it once was, and the debit side saved three dimensions
	// while the credit loop below saved four — one register, two sizes of the same breakdown.
	for (size_t idx = 0; idx < m_accountDimensionSlots.size(); idx++) {
		auto kindChild = std::make_shared<ibDataNode>();
		m_accountDimensionKinds[idx]->SaveNode(*kindChild);
		node.SetProperty(m_accountDimensionKinds[idx]->GetName(), ibDataValue::Child(kindChild));

		auto child = std::make_shared<ibDataNode>();
		m_accountDimensionSlots[idx]->SaveNode(*child);
		node.SetProperty(m_accountDimensionSlots[idx]->GetName(), ibDataValue::Child(child));
	}

	// The credit side, when there is one. Same shape, its own names, its own ids.
	for (size_t idx = 0; idx < m_accountDimensionSlotsCr.size(); idx++) {
		auto kindChild = std::make_shared<ibDataNode>();
		m_accountDimensionKindsCr[idx]->SaveNode(*kindChild);
		node.SetProperty(m_accountDimensionKindsCr[idx]->GetName(), ibDataValue::Child(kindChild));

		auto child = std::make_shared<ibDataNode>();
		m_accountDimensionSlotsCr[idx]->SaveNode(*child);
		node.SetProperty(m_accountDimensionSlotsCr[idx]->GetName(), ibDataValue::Child(child));
	}

	if (m_accountCr != nullptr) {
		auto child = std::make_shared<ibDataNode>();
		m_accountCr->SaveNode(*child);
		node.SetProperty(m_accountCr->GetName(), ibDataValue::Child(child));
	}

	// The sides of the fields kept per side, under the side and the field's id — see ReadData.
	if (!m_fieldSides.empty()) {
		ibDataNode& sidesNode = node.Child(ibT("FieldSides"));
		for (const ibFieldSides& sides : m_fieldSides) {
			for (const bool credit : { false, true }) {
				const ibValueMetaObjectAttributePredefined* side = credit ? sides.m_cr : sides.m_dr;
				if (side == nullptr)
					continue;
				auto child = std::make_shared<ibDataNode>();
				side->SaveNode(*child);
				sidesNode.SetProperty(ibString::Format(ibT("%s%lld"), credit ? ibT("Cr") : ibT("Dr"), static_cast<long long>(sides.m_field)),
					ibDataValue::Child(child));
			}
		}
	}

	node.SetValue(m_propertyDefFormList->GetName(), GetGuidById(m_propertyDefFormList->GetValueAsInteger()).str());

	node.SetProperty(m_propertyChartOfAccounts->GetName(), m_propertyChartOfAccounts->GetNodeValue());

	// The pair the reader above explains: a setting that BUILDS THE SCHEMA has to survive the save,
	// or the baseline the next apply compares against is not the application that was applied.
	node.SetProperty(m_propertyCorrespondence->GetName(), m_propertyCorrespondence->GetNodeValue());
	node.SetProperty(m_propertySplitTotals->GetName(), m_propertySplitTotals->GetNodeValue());

	// The two totals tables are written for their IDENTITY alone: the sub-node carries each object's
	// metaId, which is what makes the id survive a save and what the schema differ matches the physical
	// table by.
	m_totalsDr->SaveNode(node.Child(ibT("DebitTotals")));
	m_totalsCr->SaveNode(node.Child(ibT("CreditTotals")));

	node.SetProperty(m_propertyObjectModule->GetName(), m_propertyObjectModule->GetNodeValue());
	node.SetProperty(m_propertyManagerModule->GetName(), m_propertyManagerModule->GetNodeValue());

	return ibValueMetaObjectRegisterData::WriteData(node);
}


#include "backend/appData.h"

bool ibValueMetaObjectAccountingRegister::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRegisterData::OnCreateMetaObject(metaData, flags)) return false;
	// A register born here owns no slots yet — the chart of accounts has not been chosen, so there is
	// nothing to walk. The walk stands here anyway because it is the SAME list every other pass takes:
	// a pass that is right only while a vector happens to be empty is a pass nobody will remember to
	// add later. A slot created afterwards asks for its own id in SyncAccountDimensionSlots.
	if (!ForEachOwnAttribute([metaData, flags](ibValueMetaObjectAttributePredefined* attribute, ibOwnAttributeRole) {
			return attribute->OnCreateMetaObject(metaData, flags); }))
		return false;
	return (*m_propertyAttributeRecordType)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyAttributeAccount)->OnCreateMetaObject(metaData, flags) &&
		// The totals tables get their ids here, from the ordinary generator — the same walk that
		// guarantees no other metaobject in the tree carries them.
		m_totalsDr->OnCreateMetaObject(metaData, flags) &&
		m_totalsCr->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyManagerModule)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyObjectModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectAccountingRegister::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributeRecordType)->OnLoadMetaObject(metaData)) return false;
	if (!(*m_propertyAttributeAccount)->OnLoadMetaObject(metaData)) return false;
	// Every attribute the file brought back — not the active count, and not the debit side alone: a
	// slot outside the count is still a live metaobject, and the credit side is not a special case
	// that each pass gets to forget. ONE walk (accountingRegister.h) so it cannot be forgotten twice.
	if (!ForEachOwnAttribute([metaData](ibValueMetaObjectAttributePredefined* attribute, ibOwnAttributeRole) {
			return attribute->OnLoadMetaObject(metaData); }))
		return false;
	if (!m_totalsDr->OnLoadMetaObject(metaData)) return false;
	if (!m_totalsCr->OnLoadMetaObject(metaData)) return false;
	if (!(*m_propertyManagerModule)->OnLoadMetaObject(metaData)) return false;
	if (!(*m_propertyObjectModule)->OnLoadMetaObject(metaData)) return false;
	return ibValueMetaObjectRegisterData::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectAccountingRegister::OnSaveMetaObject(int flags)
{
	// ⚠ THE "ONE CHART OF ACCOUNTS" RULE IS NOT CHECKED HERE, and that is a correction rather than an
	// omission. Raising from inside the save leaves the application WRITE TRANSACTION open: the
	// exception unwinds past the code that would have closed it, and the next attempt to save waits on
	// the lock until it times out as a DEADLOCK on sys_application_save — an error that names neither the
	// rule nor the register. A refusal has to happen where refusing is free.
	//
	// It lives on the schema declaration instead (accountingRegisterMetadataSchema.cpp): every rule
	// runs BEFORE the first statement, states its reason into the ledger, and greys the Apply button —
	// the same road the analytics ceiling already takes.
	//
	// ⭐ WHAT *IS* CHECKED HERE IS THE ABSENCE, AND IT IS REPORTED, NOT THROWN. "Two charts" is a
	// question about a schema that can still be computed; "no chart at all" is not — the account
	// column has no type, the analytics slots have no kinds, and every column below is derived from a
	// binding that names nothing. Saving that state produces a register nothing can be written into.
	//
	// It says so the way the chart of accounts says its own missing binding: a message in the pane
	// under the editor and a refusal to save. No exception leaves this function, so the application
	// write transaction closes normally and the next save is not met by a deadlock — which is the
	// whole reason the rule above lives elsewhere.
	if (m_propertyChartOfAccounts->IsEmptyProperty()) {
		// Into the LEDGER — see metaTemplateObject.cpp. The ledger is what restructuring fills as it
		// goes, and both readers already take it from there.
		RestructureError(ibString::Format(
			_("%s: a chart of accounts is required - the account type, the number of analytics and their type all come from it"), GetName()));
		return false;
	}

	if (!(*m_propertyAttributeRecordType)->OnSaveMetaObject(flags)) return false;
	if (!(*m_propertyAttributeAccount)->OnSaveMetaObject(flags)) return false;
	if (!ForEachOwnAttribute([flags](ibValueMetaObjectAttributePredefined* attribute, ibOwnAttributeRole) {
			return attribute->OnSaveMetaObject(flags); }))
		return false;
	if (!m_totalsDr->OnSaveMetaObject(flags)) return false;
	if (!m_totalsCr->OnSaveMetaObject(flags)) return false;
	if (!(*m_propertyManagerModule)->OnSaveMetaObject(flags)) return false;
	if (!(*m_propertyObjectModule)->OnSaveMetaObject(flags)) return false;
	return ibValueMetaObjectRegisterData::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectAccountingRegister::OnDeleteMetaObject()
{
	if (!(*m_propertyAttributeRecordType)->OnDeleteMetaObject()) return false;
	if (!(*m_propertyAttributeAccount)->OnDeleteMetaObject()) return false;
	if (!ForEachOwnAttribute([](ibValueMetaObjectAttributePredefined* attribute, ibOwnAttributeRole) {
			return attribute->OnDeleteMetaObject(); }))
		return false;
	if (!m_totalsDr->OnDeleteMetaObject()) return false;
	if (!m_totalsCr->OnDeleteMetaObject()) return false;
	if (!(*m_propertyManagerModule)->OnDeleteMetaObject()) return false;
	if (!(*m_propertyObjectModule)->OnDeleteMetaObject()) return false;
	return ibValueMetaObjectRegisterData::OnDeleteMetaObject();
}

// ⭐ ONE CHART OF ACCOUNTS. Everything this register's schema is built from — the account's type, how
// many analytics slots exist, what a slot may hold — comes from that chart and the characteristic
// chart it is bound to. Two charts would answer those questions twice, and the engine would have to
// pick one silently.
const ibValueMetaObjectChartOfAccounts* ibValueMetaObjectAccountingRegister::GetChartOfAccounts() const
{
	const ibMetaDescription& metaDesc = m_propertyChartOfAccounts->GetValueAsMetaDesc();
	for (unsigned int idx = 0; idx < metaDesc.GetTypeCount(); idx++) {
		const ibValueMetaObject* found = m_metaData != nullptr
			? m_metaData->FindAnyObjectByFilter(metaDesc.GetByIdx(idx)) : nullptr;
		const ibValueMetaObjectChartOfAccounts* chart = nullptr;
		if (found != nullptr && found->ConvertToValue(chart) && chart != nullptr)
			return chart;   // the first one IS the one — the write below refuses a second
	}
	return nullptr;
}

bool ibValueMetaObjectAccountingRegister::OnReloadMetaObject()
{
	// A studio edit of a dimension or a resource ends here (its property change reloads the owner): the
	// tick, the name and the type its sides follow may all have changed.
	SyncFieldSides();

	// ⭐⭐ WHICH TABLES THIS REGISTER OFFERS IS DECIDED BY A PROPERTY, AND THE PROPERTY CAN CHANGE.
	//
	// The registration on run asks whether the register keeps correspondence — but it asks ONCE. Turn
	// correspondence off afterwards and `.DrCrTurnovers` stays registered: the catalogue goes on
	// offering a matrix the register can no longer answer, and the property panel and the query
	// constructor say different things about the same object.
	//
	// So the answer is re-taken on reload, which is what a studio edit ends in. Unregistering is
	// unconditional (removing what is not there is a no-op) and registering follows the mode as it is
	// NOW — the same rule, asked again rather than remembered.
	//
	// 🛑 …AND A DELETED REGISTER OFFERS NOTHING. Removing an object reloads it after the delete
	// (ibMetaData::RemoveMetaObject), and this put `.DrCrTurnovers` back into the catalogue of a register
	// that was gone: the apply destroyed it, the descriptor stayed, and the next list of sources called
	// into freed memory — the studio fell over on `query_sources` (2026-11-11).
	if (m_metaData != nullptr) {
		m_metaData->UnregisterSource(&m_drCrTurnover);
		if (IsCorrespondence() && !IsDeleted())
			m_metaData->RegisterSource(&m_drCrTurnover);
	}

	if (auto* cc = m_metaData->GetCompileCache()) {
		ibValueRecordSetObjectAccountingRegister* recordSet = nullptr;
		if (cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), recordSet)) {
			if (!recordSet->InitializeObject()) return false;
		}
	}
	return true;
}

#include "backend/objCtor.h"

bool ibValueMetaObjectAccountingRegister::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeRecordType)->OnBeforeRunMetaObject(flags)) return false;
	if (!(*m_propertyAttributeAccount)->OnBeforeRunMetaObject(flags)) return false;
	if (!ForEachOwnAttribute([flags](ibValueMetaObjectAttributePredefined* attribute, ibOwnAttributeRole) {
			return attribute->OnBeforeRunMetaObject(flags); }))
		return false;
	if (!(*m_propertyManagerModule)->OnBeforeRunMetaObject(flags)) return false;
	if (!(*m_propertyObjectModule)->OnBeforeRunMetaObject(flags)) return false;
	registerSelection();
	return ibValueMetaObjectRegisterData::OnBeforeRunMetaObject(flags);
}

// The two questions asked of the field are its OWN: whether it is a dimension or a resource is its class,
// and whether it balances is its property. Asked through the class id and then converted — never a cast
// to find out what something is.
bool ibValueMetaObjectAccountingRegister::IsKeptPerSide(const ibValueMetaObjectAttributeBase* field) const
{
	if (field == nullptr || !IsCorrespondence())
		return false;
	if (field->GetClassType() == g_metaDimensionCLSID) {
		const ibValueMetaObjectDimension* dimension = field->ConvertToType<ibValueMetaObjectDimension>();
		return dimension != nullptr && !dimension->IsBalanceDimension();
	}
	if (field->GetClassType() == g_metaResourceCLSID) {
		const ibValueMetaObjectResource* resource = field->ConvertToType<ibValueMetaObjectResource>();
		return resource != nullptr && !resource->IsBalanceResource();
	}
	return false;
}

// ⭐⭐ THE SIDES FOLLOW THEIR FIELD — see the declaration. Four things, in the order a slot sync does them:
//
//   create   a field kept per side with no sides yet gets both, ids from the create event;
//   follow   every pair is named `<Field>Dr` / `<Field>Cr`, captioned and typed after its field — a
//            predefined attribute serialises no type, so every sync restates it;
//   mark     a pair not in use (the tick back on, correspondence off) is disabled, never deleted: its
//            columns hold figures, and a pair re-created later would come back under fresh ids;
//   delete   the pair of a field that is gone goes the ordinary way (close + delete events, the differ
//            drops its columns) — `leaving` is the field being deleted right now, not yet marked.
void ibValueMetaObjectAccountingRegister::SyncFieldSides(const ibValueMetaObjectAttributeBase* leaving, bool createMissing)
{
	std::vector<const ibValueMetaObjectAttributeBase*> fields;
	for (const auto dimension : GetDimensionArrayObject())
		if (dimension != nullptr && dimension != leaving) fields.push_back(dimension);
	for (const auto resource : GetResourceArrayObject())
		if (resource != nullptr && resource != leaving) fields.push_back(resource);

	const auto sidesOf = [this](const ibAppMetaId& field) {
		return std::find_if(m_fieldSides.begin(), m_fieldSides.end(),
			[field](const ibFieldSides& sides) { return sides.m_field == field; });
	};

	for (const ibValueMetaObjectAttributeBase* field : fields) {
		const bool perSide = IsKeptPerSide(field);
		auto found = sidesOf(field->GetAppMetaId());
		if (found == m_fieldSides.end()) {
			if (!perSide || !createMissing)
				continue;   // a side is made when it is first needed, and only by the copy that saves itself
			ibFieldSides sides;
			sides.m_field = field->GetAppMetaId();
			m_fieldSides.push_back(sides);
			found = m_fieldSides.end() - 1;
		}

		for (const bool credit : { false, true }) {
			ibValueMetaObjectAttributePredefined*& side = credit ? found->m_cr : found->m_dr;
			const ibString name = field->GetName() + (credit ? ibRegSide::Credit : ibRegSide::Debit);
			if (side == nullptr) {
				if (!createMissing)
					continue;
				side = CreateEmptyType(name, ibEmptyString, ibEmptyString, false, ibItemMode::ibItemMode_Item);
				if (m_metaData != nullptr)
					side->OnCreateMetaObject(m_metaData, 0);
			}
			if (side->GetName() != name)
				side->SetName(name);
			side->SetOwnerSynonym(ibRegColumnCaptionOf(field->GetSynonym(), ibRegSideCaption(credit)));
			side->SetOwnerPicture(field->GetColumnPicture());   // drawn as the dimension or the figure it is a side of
			side->GetTypeDesc().SetDefaultMetaType(field->GetTypeDesc());
			if (perSide) side->ClearFlag(metaDisableFlag);
			else         side->SetFlag(metaDisableFlag);
		}
	}

	// The pairs whose field is gone.
	for (auto it = m_fieldSides.begin(); it != m_fieldSides.end();) {
		const bool alive = std::any_of(fields.begin(), fields.end(),
			[&it](const ibValueMetaObjectAttributeBase* field) { return field->GetAppMetaId() == it->m_field; });
		if (alive) {
			++it;
			continue;
		}
		if (m_metaData != nullptr) {
			if (it->m_dr != nullptr) m_metaData->RemoveMetaObject(it->m_dr, this);
			if (it->m_cr != nullptr) m_metaData->RemoveMetaObject(it->m_cr, this);
		}
		it = m_fieldSides.erase(it);
	}
}

// BRING THE SLOT SET IN LINE WITH THE CHART OF ACCOUNTS.
//
// The count is asked for, never stored here: the chart declares it, this register builds columns
// from it. Slots are created once and REUSED — a metaId is the physical column name (fld<metaId>),
// so handing a slot a fresh id would point it at a column that does not hold its data. Lowering the
// number therefore deactivates from the TAIL (the surplus stays alive, stops being contributed, and
// its column drops at the next restructuring); raising it again finds the very same slots.
//
// More than one chart may be bound; the widest one wins, because a slot that some account never
// fills costs an empty column, while a missing slot costs an account its analytics.
void ibValueMetaObjectAccountingRegister::SyncAccountDimensionSlots()
{
	unsigned int want = 0;

	const ibMetaDescription& metaDesc = m_propertyChartOfAccounts->GetValueAsMetaDesc();
	for (unsigned int idx = 0; idx < metaDesc.GetTypeCount(); idx++) {
		const ibValueMetaObject* chartOfAccounts = m_metaData->FindAnyObjectByFilter(metaDesc.GetByIdx(idx));
		const ibValueMetaObjectChartOfAccounts* chartOfAccountsObj = nullptr;
		if (chartOfAccounts != nullptr && chartOfAccounts->ConvertToValue(chartOfAccountsObj) && chartOfAccountsObj != nullptr)
			want = std::max(want, chartOfAccountsObj->GetMaxAccountDimensionCount());
	}

	// One dimension is a PAIR of columns; the side prefix appears only where there are two sides to
	// tell apart. In a one-sided register the side is already said by RecordType, so the name
	// carries none.
	auto makePair = [&](const ibString& prefix, unsigned int no,
		std::vector<ibValueMetaObjectAttributePredefined*>& kinds,
		std::vector<ibValueMetaObjectAttributePredefined*>& values) {
		// Numbered, because a slot is a POSITION: the same slot holds an item on one account and a
		// counterparty on another, so a meaningful name would be a lie. Meaning comes from the kind
		// stored next to it — which is why a slot is created as a PAIR.
		ibValueMetaObjectAttributePredefined* kind = CreateEmptyType(
			AccountDimensionKindColumnName(prefix, no),
			AccountDimensionKindSynonym(prefix, no),
			ibEmptyString, false, ibItemMode::ibItemMode_Item);

		ibValueMetaObjectAttributePredefined* value = CreateEmptyType(
			AccountDimensionColumnName(prefix, no),
			AccountDimensionSynonym(prefix, no),
			ibEmptyString, false, ibItemMode::ibItemMode_Item);

		// The id is what makes each of them a column, and it is handed out by the create event — a
		// slot born after the register's own creation has to ask for one itself. GenerateNewId is
		// monotonic, so a number it gets here can never be one a dropped slot used to own.
		if (m_metaData != nullptr) {
			kind->OnCreateMetaObject(m_metaData, 0);
			value->OnCreateMetaObject(m_metaData, 0);
		}

		kinds.push_back(kind);
		values.push_back(value);
	};

	const bool correspondence = IsCorrespondence();
	const ibString debitPrefix = GetDebitSidePrefix();

	// ⭐⭐ THE SETTING RENAMES THE DEBIT SIDE — it does not only decide what gets written.
	//
	// Turning correspondence ON makes a line name both accounts, and from that moment the inherited
	// `Account` IS the debit one. It kept its bare name anyway, so the pair read `Account` /
	// `AccountCr` while its own dimensions right beside it read `AccountDimensionDr1` /
	// `AccountDimensionCr1` — the same fact spelled two ways in one member list. Turning the setting
	// back off has to undo it just as plainly: with one side, the side is said by RecordType and the
	// prefix would be noise.
	//
	// SAFE TO RENAME: a metaId is what names the physical column (fld<metaId>), and the id is
	// untouched here — this changes what the SCRIPT calls the field, which is exactly what the
	// setting means. Applied on every Sync, so the names follow the setting in both directions,
	// including for slots created under the previous one.
	// ⚠ THE SYNONYM IS NOT GUARDED BY THE NAME. Renaming is guarded because a rename is a real edit
	// (and SetName tells the registry its by-name cache is stale); the SYNONYM is presentation and
	// costs nothing to restate. Tied to the rename it only ever landed when the name happened to
	// change too — so a register whose account was already `AccountDr` kept the caption "Account"
	// beside "Credit account", and the debit side was the one column that never said which side it is.
	auto applySideName = [](ibValueMetaObjectAttributePredefined* attribute,
		const ibString& name, const ibString& synonym) {
		if (attribute == nullptr)
			return;
		if (attribute->GetName() != name)
			attribute->SetName(name);
		attribute->SetOwnerSynonym(synonym);
	};

	applySideName(GetRegisterAccount(),
		AccountColumnName(debitPrefix), AccountColumnSynonym(debitPrefix));

	for (size_t idx = 0; idx < m_accountDimensionSlots.size(); idx++) {
		const unsigned int no = static_cast<unsigned int>(idx) + 1;
		applySideName(m_accountDimensionSlots[idx], AccountDimensionColumnName(debitPrefix, no),
			AccountDimensionSynonym(debitPrefix, no));
		if (idx < m_accountDimensionKinds.size())
			applySideName(m_accountDimensionKinds[idx], AccountDimensionKindColumnName(debitPrefix, no),
				AccountDimensionKindSynonym(debitPrefix, no));
	}

	// THE CREDIT ACCOUNT. In correspondence mode the line names both sides, so the inherited
	// Account becomes the debit one and this is its counterpart. Its type is the same as the debit
	// account's — both are references into the same chart — and it is set where that one is set.
	// ⭐ CREATED ALWAYS, not only in correspondence mode. It is a predefined attribute like every other
	// one here, and the setting decides whether anything is WRITTEN into it — not whether it exists.
	// While its creation was conditional, the credit totals table had to be keyed by the debit account
	// whenever correspondence happened to be off, and the maintenance built later keyed it by the
	// credit one: two shapes for the same table, and "Column unknown T.FLDnnnn_RRRef" when they met.
	if (m_accountCr == nullptr) {
		m_accountCr = CreateEmptyType(ibT("AccountCr"), _("Credit account"),
			ibEmptyString, false, ibItemMode::ibItemMode_Item);
		if (m_metaData != nullptr)
			m_accountCr->OnCreateMetaObject(m_metaData, 0);
	}

	while (m_accountDimensionSlots.size() < want)
		makePair(debitPrefix, static_cast<unsigned int>(m_accountDimensionSlots.size()) + 1,
			m_accountDimensionKinds, m_accountDimensionSlots);

	// The credit side is only GROWN in correspondence mode — a one-sided register needs no second
	// breakdown, so nothing is created for it. What already exists is kept (see below).
	if (correspondence) {
		while (m_accountDimensionSlotsCr.size() < want)
			makePair(ibT("Cr"), static_cast<unsigned int>(m_accountDimensionSlotsCr.size()) + 1,
				m_accountDimensionKindsCr, m_accountDimensionSlotsCr);
	}
	// ⭐⭐ AND THEY ARE NOT THROWN AWAY WHEN CORRESPONDENCE GOES OFF.
	//
	// Clearing the vectors removed the credit slots from every walk, so their COLUMNS were dropped at
	// the next apply — with whatever had been filed in them. Switching the setting back produced the
	// slots again, empty, under fresh ids, and the two snapshots disagreed about attributes that had
	// never left the application. That is the same failure the accounts had, one level down.
	//
	// So the slots stay. A one-sided register simply never writes into them, exactly as it never
	// writes into AccountCr, and the columns stand empty — which costs storage and nothing else.

	// ⭐⭐ LOWERING THE NUMBER, though, DELETES the tail pair — the ordinary attribute lifecycle.
	//
	// The number is not this register's decision: the chart of characteristic types governs the chart
	// of accounts, the chart governs every register bound to it, and the register only follows. When
	// the chart says three, the fourth pair is an attribute the author just deleted — so it goes the
	// way any deleted attribute goes (close + delete events, the deleted mark, the purge on save),
	// the differ drops its columns, and raising the number again creates a NEW pair under new ids,
	// exactly as re-creating an attribute would.
	//
	// It was kept alive "for later" for a while, deactivated by a count beside the vector — and that
	// count was a second currency: two sizes for one breakdown, a file carrying three dimensions on
	// one side and four on the other, and accessors that answered null on the debit side while the
	// credit side still answered a live slot. (Correspondence going OFF is the paragraph above and
	// stays a mark, not a delete: the number has not changed, and neither has what exists.)
	auto removePair = [&](std::vector<ibValueMetaObjectAttributePredefined*>& kinds,
		std::vector<ibValueMetaObjectAttributePredefined*>& values) {
		if (m_metaData != nullptr) {
			m_metaData->RemoveMetaObject(values.back(), this);
			m_metaData->RemoveMetaObject(kinds.back(), this);
		}
		values.pop_back();
		kinds.pop_back();
	};
	while (m_accountDimensionSlots.size() > want)
		removePair(m_accountDimensionKinds, m_accountDimensionSlots);
	while (m_accountDimensionSlotsCr.size() > want)
		removePair(m_accountDimensionKindsCr, m_accountDimensionSlotsCr);

	// ⭐ AND THE SIDE THAT IS NOT THERE IS MARKED AS SUCH — the columns stay, the FIELDS do not.
	//
	// The paragraph above is about storage; this is about what a line offers a script. A one-sided
	// register showed `AccountCr` and a whole credit breakdown beside its single account, all of them
	// writable and none of them ever written — the reader could not tell which of the two accounts
	// was the real one. metaDisableFlag is the mark the platform already uses for exactly this (a
	// catalog with no owner, an independent information register's Recorder), and the member walk
	// obeys it, so the mark alone is the whole change.
	const auto markSide = [](ibValueMetaObjectAttributePredefined* attribute, bool active) {
		if (attribute == nullptr)
			return;
		if (active) attribute->ClearFlag(metaDisableFlag);
		else        attribute->SetFlag(metaDisableFlag);
	};

	markSide(m_accountCr, correspondence);
	// …and the record type the other way round: a one-sided line says its side by it, a posting names both
	// accounts and has no side to say (see the note above GetGenericAttributeArrayObject).
	markSide(GetRegisterRecordType(), !correspondence);
	for (ibValueMetaObjectAttributePredefined* slot : m_accountDimensionSlotsCr) markSide(slot, correspondence);
	for (ibValueMetaObjectAttributePredefined* slot : m_accountDimensionKindsCr) markSide(slot, correspondence);

	// ⭐⭐ AND THE SLOTS LEAVE HERE TYPED. A predefined attribute serialises no type — the declaration
	// lives in code, so every path that creates a slot must also finish it. While the typing was a
	// step apart, it was a step a CALLER had to remember: the register's own property change and the
	// run phase did, the chart's count change did not — so a dimension added in a live session stood
	// as a bare _TYPE column while the baseline, reloaded and run after every apply, typed the same
	// slot in full. Two readings of one slot, and the differ never converged again: every apply
	// dropped reference columns that had never been created. Typed as the tail of the sync, the slot
	// set and its types are one fact no caller can split.
	ApplyAccountDimensionSlotTypes();
}

// ⭐⭐ THE SLOTS' TYPES, AS A STEP OF ITS OWN — because two different moments need it.
//
// It used to live inside OnAfterRunMetaObject only, i.e. in the RUN phase. Editing does not run a
// application: picking a chart of accounts creates the slots (SyncAccountDimensionSlots) and left
// them UNTYPED until something happened to run the application again. Save in that window and the
// schema is built from typeless slots — each gets its discriminator column and nothing else — while
// the application written moments later carries the types the run then supplied.
//
// From there the two never agree again: the next apply sees the slots typed on one side of the diff
// and typeless on the other, and tries to drop reference columns that were never created. "column
// FLDnnnn_RTRef does not exist", three edits away from the cause.
//
// So the typing is a step both callers take: the run, and the moment the binding changes.
void ibValueMetaObjectAccountingRegister::ApplyAccountDimensionSlotTypes()
{
	const ibMetaDescription& metaDesc = m_propertyChartOfAccounts->GetValueAsMetaDesc();

	for (unsigned int idx = 0; idx < metaDesc.GetTypeCount(); idx++) {
		const ibValueMetaObject* chartOfAccounts = m_metaData->FindAnyObjectByFilter(metaDesc.GetByIdx(idx));
		if (chartOfAccounts == nullptr)
			continue;

		const ibValueMetaObjectChartOfAccounts* chartOfAccountsObj = nullptr;
		if (!chartOfAccounts->ConvertToValue(chartOfAccountsObj) || chartOfAccountsObj == nullptr)
			continue;

		ibPropertyChartOfCharacteristicTypes* pvhBinding = chartOfAccountsObj->GetChartOfCharacteristicTypes();
		if (pvhBinding == nullptr)
			continue;

		// ⭐ BOTH HALVES ARE THE SAME CHART, SAID TWICE, and both are asked of the REGISTRY:
		//
		//   the KIND    a REFERENCE to an element of the chart — "Contractors", "Items". That is what
		//               a kind IS: one of the chart's own elements.
		//   the VALUE   a CHARACTERISTIC of the chart — one declared type meaning "whatever this chart
		//               admits", not a copy of its composition. What it expands to stays the chart's
		//               business, asked when a picker or a conversion needs it, so a chart that gains a
		//               type does not leave every slot describing the old set.
		const ibMetaDescription& pvhDesc = pvhBinding->GetValueAsMetaDesc();

		ibTypeDescription kindTypeDesc;   // reference to an element of the chart — the KIND half
		ibTypeDescription valueTypeDesc;  // the characteristic itself — the VALUE half

		for (unsigned int pvhIdx = 0; pvhIdx < pvhDesc.GetTypeCount(); pvhIdx++) {
			const ibValueMetaObject* pvh = m_metaData->FindAnyObjectByFilter(pvhDesc.GetByIdx(pvhIdx));
			if (pvh == nullptr)
				continue;

			// The KIND is an element of the chart — an ordinary reference, exactly as a reference
			// to a catalog item.
			const ibCtorMetaValueType* pvhCtor = m_metaData->GetTypeCtor(pvh, ibCtorObjectMetaType::ibCtorObjectMetaType_Reference);
			if (pvhCtor != nullptr)
				kindTypeDesc.AppendMetaType(pvhCtor->GetClassType());

			// The VALUE is a CHARACTERISTIC of the same chart — one declared type, the mirror of the
			// kind's reference type. Not the composition copied in: the declaration says WHICH CHART,
			// and what that chart admits is answered on demand (GetTypeValueDesc), so a chart that
			// gains a type does not leave every slot describing the old set.
			const ibCtorMetaValueType* pvhValueCtor = m_metaData->GetTypeCtor(pvh, ibCtorObjectMetaType::ibCtorObjectMetaType_Characteristic);
			if (pvhValueCtor != nullptr)
				valueTypeDesc.AppendMetaType(pvhValueCtor->GetClassType());
		}

		// Both halves of every pair are typed identically across slots — slots differ by the kind
		// standing in them at run time, never by declaration.
		//
		// ⚠ BOTH SIDES, through the same walk the lifecycle uses. This counted to the ACTIVE COUNT over
		// the debit vectors, so in a correspondence register the credit slots were created, saved,
		// reloaded and given columns — and never typed. A composite column that admits nothing accepts
		// nothing: the credit breakdown was a set of columns no value could enter.
		ForEachOwnAttribute([&kindTypeDesc, &valueTypeDesc](ibValueMetaObjectAttributePredefined* attribute, ibOwnAttributeRole role) {
			switch (role) {
			case ibOwnAttributeRole::DimensionKind:
				if (kindTypeDesc.GetClsidCount() > 0)
					attribute->GetTypeDesc().SetDefaultMetaType(kindTypeDesc);
				break;
			case ibOwnAttributeRole::DimensionValue:
				if (valueTypeDesc.GetClsidCount() > 0)
					attribute->GetTypeDesc().SetDefaultMetaType(valueTypeDesc);
				break;
			case ibOwnAttributeRole::AccountCr:
				break;   // typed with the debit account above — one chart, one declaration for both sides
			case ibOwnAttributeRole::FieldSide:
				break;   // typed after its field, by SyncFieldSides
			}
			return true;
		});
	}
}

bool ibValueMetaObjectAccountingRegister::OnAfterRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeRecordType)->OnAfterRunMetaObject(flags)) return false;
	if (!(*m_propertyAttributeAccount)->OnAfterRunMetaObject(flags)) return false;
	if (!ForEachOwnAttribute([flags](ibValueMetaObjectAttributePredefined* attribute, ibOwnAttributeRole) {
			return attribute->OnAfterRunMetaObject(flags); }))
		return false;
	if (!(*m_propertyManagerModule)->OnAfterRunMetaObject(flags)) return false;
	if (!(*m_propertyObjectModule)->OnAfterRunMetaObject(flags)) return false;

	// ⭐ THE SLOT SET COMES FIRST, AND THE TYPING AFTER IT.
	//
	// How many slots there are, and whether there is a credit account at all, is decided here — so a
	// run that types what exists BEFORE this call types the previous state. The credit account is the
	// case that bit: turning correspondence on creates it in this very call, and the typing above it
	// had already run, so the new attribute stood in the table for a whole application run with no
	// type. Create, then declare — in that order, in one place.
	//
	// THE DIMENSION SLOTS — how many, and of what type. Two questions, two sources: the chart of
	// ACCOUNTS says how many slots exist, the chart of CHARACTERISTIC TYPES bound to it says what a
	// slot may hold. Neither is derivable from the other.
	SyncAccountDimensionSlots();

	// …and the sides of the fields kept per side: named and typed after their fields — and CREATED only by
	// the copy that saves itself. Both copies of an application are loaded by the same code; a register
	// saved before its sides existed would get them in the copy that mirrors the database too, the diff
	// of the two would be empty and their columns never created (measured 2026-09-16: the apply failed on
	// the totals trigger, "Column unknown NEW.FLD1434_TYPE"). The same rule, for the same reason, as the
	// sections of a chart of calculation types (StampIfNeverSaved).
	SyncFieldSides(/*leaving*/ nullptr, /*createMissing*/ (flags & loadApplicationFlag) == 0 && appData->StudioMode());

	// Set Account field type from Chart of Accounts binding
	const ibMetaDescription& metaDesc = m_propertyChartOfAccounts->GetValueAsMetaDesc();
	ibTypeDescription typeDesc;
	for (unsigned int idx = 0; idx < metaDesc.GetTypeCount(); idx++) {
		const ibValueMetaObject* chartOfAccounts = m_metaData->FindAnyObjectByFilter(metaDesc.GetByIdx(idx));
		if (chartOfAccounts != nullptr) {
			const ibCtorMetaValueType* so = m_metaData->GetTypeCtor(chartOfAccounts, ibCtorObjectMetaType::ibCtorObjectMetaType_Reference);
			ibASSERT(so);
			typeDesc.AppendMetaType(so->GetClassType());
		}
	}
	(*m_propertyAttributeAccount)->SetDefaultMetaType(typeDesc);
	// The credit account is a reference into the SAME chart — one declaration, both sides.
	if (m_accountCr != nullptr)
		m_accountCr->GetTypeDesc().SetDefaultMetaType(typeDesc);

	if ((*m_propertyAttributeAccount)->GetClsidCount() > 0)
		(*m_propertyAttributeAccount)->ClearFlag(metaDisableFlag);
	else
		(*m_propertyAttributeAccount)->SetFlag(metaDisableFlag);

	// ⭐ THE VIRTUAL TABLES. The base records descriptor (the movements table itself) is registered by
	// ibValueMetaObjectRegisterData below; these five are the register's own readings, reached as
	// AccountingRegister.<Name>.Balance / .Turnovers / .BalanceAndTurnovers /
	// .RecordsWithAccountDimensions — and .DrCrTurnovers ONLY in correspondence mode.
	//
	// ⚠ WHAT A REGISTER DOES NOT HAVE, IT DOES NOT OFFER. A one-sided line discards which debit
	// answered which credit at write time, so the correspondence matrix has no answer to give; a
	// source a person can pick, join, and select a wrong number from is worse than an absent one.
	m_metaData->RegisterSource(&m_balance);
	m_metaData->RegisterSource(&m_turnover);
	m_metaData->RegisterSource(&m_balanceAndTurnover);
	m_metaData->RegisterSource(&m_records);
	if (IsCorrespondence())
		m_metaData->RegisterSource(&m_drCrTurnover);

	if (auto* cc = m_metaData->GetCompileCache()) {
		if (ibValueMetaObjectRegisterData::OnAfterRunMetaObject(flags)) {
			if (!cc->AddCompileModule(m_propertyObjectModule->GetMetaObject(), [this]() -> ibValue { return CreateRecordSetObjectValue(); })) return false;
			return true;
		}
	}
	return ibValueMetaObjectRegisterData::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectAccountingRegister::OnBeforeCloseMetaObject()
{
	// ⚠ ALL FIVE, UNCONDITIONALLY — deliberately not mirroring the registration's condition. The
	// correspondence switch can be flipped while the application is open, and a close that asked the
	// CURRENT mode would leave behind whatever was registered under the previous one. Unregistering
	// something that was never registered is a no-op, so the asymmetry costs nothing and removes a
	// whole class of dangling descriptor.
	m_metaData->UnregisterSource(&m_balance);
	m_metaData->UnregisterSource(&m_turnover);
	m_metaData->UnregisterSource(&m_drCrTurnover);
	m_metaData->UnregisterSource(&m_balanceAndTurnover);
	m_metaData->UnregisterSource(&m_records);

	if (!(*m_propertyAttributeRecordType)->OnBeforeCloseMetaObject()) return false;
	if (!(*m_propertyAttributeAccount)->OnBeforeCloseMetaObject()) return false;
	if (!ForEachOwnAttribute([](ibValueMetaObjectAttributePredefined* attribute, ibOwnAttributeRole) {
			return attribute->OnBeforeCloseMetaObject(); }))
		return false;
	if (!(*m_propertyManagerModule)->OnBeforeCloseMetaObject()) return false;
	if (!(*m_propertyObjectModule)->OnBeforeCloseMetaObject()) return false;
	if (auto* cc = m_metaData->GetCompileCache()) {
		if (ibValueMetaObjectRegisterData::OnBeforeCloseMetaObject()) {
			cc->RemoveCompileModule(m_propertyObjectModule->GetMetaObject());
			return true;
		}
	}
	return ibValueMetaObjectRegisterData::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectAccountingRegister::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributeRecordType)->OnAfterCloseMetaObject()) return false;
	if (!(*m_propertyAttributeAccount)->OnAfterCloseMetaObject()) return false;
	if (!ForEachOwnAttribute([](ibValueMetaObjectAttributePredefined* attribute, ibOwnAttributeRole) {
			return attribute->OnAfterCloseMetaObject(); }))
		return false;
	if (!(*m_propertyManagerModule)->OnAfterCloseMetaObject()) return false;
	if (!(*m_propertyObjectModule)->OnAfterCloseMetaObject()) return false;
	unregisterSelection();
	return ibValueMetaObjectRegisterData::OnAfterCloseMetaObject();
}

void ibValueMetaObjectAccountingRegister::OnCreateFormObject(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == eFormList && m_propertyDefFormList->GetValueAsInteger() == ibNOT_FOUND)
		ibPropertyGate::SetValue(this, m_propertyDefFormList, metaForm->GetAppMetaId());
}

void ibValueMetaObjectAccountingRegister::OnRemoveMetaForm(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == eFormList && m_propertyDefFormList->GetValueAsInteger() == metaForm->GetAppMetaId())
		ibPropertyGate::SetValue(this, m_propertyDefFormList, ibNOT_FOUND);
}

#include "accountingRegisterManager.h"

ibValuePtr<ibValueManagerDataObject> ibValueMetaObjectAccountingRegister::CreateManagerDataObjectValue() const
{
	return ibValuePtr<ibValueManagerDataObject>(new ibValueManagerDataObjectAccountingRegister(this));
}

ibValuePtr<ibValueRecordSetObject> ibValueMetaObjectAccountingRegister::CreateRecordSetObjectRegValue(const ibUniqueKeyPair& uniqueKey) const
{
	if (auto* cc = m_metaData->GetCompileCache()) {
		ibValueRecordSetObject* pDataRef = nullptr;
		if (!cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), pDataRef))
			return ibValuePtr<ibValueRecordSetObject>(new ibValueRecordSetObjectAccountingRegister(this, uniqueKey));
		return ibValuePtr<ibValueRecordSetObject>(pDataRef);
	}
	return ibValuePtr<ibValueRecordSetObject>(new ibValueRecordSetObjectAccountingRegister(this, uniqueKey));
}

ibSourcePtr<ibSourceDataObject> ibValueMetaObjectAccountingRegister::CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const
{
	switch (form_id) {
	case eFormList: return ibSourcePtr<ibSourceDataObject>(ibCreateList(request, GetQueryable(), GetRegisterPeriod()->GetQueryColumn()));   // migrated onto the universal dynamic list
	}
	return nullptr;
}

// The register variant shows everything by default; here the KIND halves start hidden. They remain in
// the source — pickers, filters and the query see them — so this is a default, not a removal.
void ibValueMetaObjectAccountingRegister::FillSourceExplorer(ibSourceDataObject::ibSourceExplorer& explorer) const
{
	// ⭐ THE ORDER A POSTING IS READ IN: an account, then ITS breakdown; then the other
	// account, then its breakdown. That is how the entry is written on paper and how a
	// bookkeeper scans it — the account first, the analytics under it, and never the two
	// accounts pressed together with eight dimension columns trailing behind them.
	//
	// The generic attribute list is ordered for the SCHEMA (every kind, then every value —
	// see GetGenericAttributeArrayObject), which is a different question, so it is not
	// touched. This is the READING order, and the posting block is laid down where the
	// debit account stands in that list; everything else keeps its place.
	// ⭐⭐ AND A SPLIT FIELD IS PART OF THAT BLOCK. Non-balanced, it holds a value per side — the
	// currency received is not the currency paid, the quantity that left is not the quantity that
	// arrived — so each of its two COLUMNS belongs where its side is, after that side's account and
	// breakdown, exactly as a bookkeeper reads an entry and exactly as the reference lays a journal
	// out: the debit account, the debit breakdown, then the debit currency / debit quantity in one cell. Left out, the two
	// came at the end in declaration order and the pair ended up on opposite sides of `Amount`, neither
	// saying whose it was (Max, 2026-09-16: "these columns are not readable"). A BALANCED field is not part
	// of it — it is one value for the whole entry and stands with the figures.
	//
	// …AND THE TWO STACK LIKE THE BREAKDOWN DOES: a side's split fields are one thing to read, so they
	// share a group and the form draws them as one cell rather than a header per column.
	struct ibPostingColumn { const ibValueMetaObjectAttributeBase* m_field; ibString m_group; };
	std::vector<ibPostingColumn> posting;
	std::set<const ibValueMetaObjectAttributeBase*> inBlock;

	const auto place = [&](const ibValueMetaObjectAttributeBase* field, const ibString& group) {
		if (field == nullptr)
			return;
		posting.push_back({ field, group });
		inBlock.insert(field);
	};

	const auto appendSide = [&](bool creditSide) {
		for (unsigned int idx = 0; idx < GetAccountDimensionCount(); idx++) {
			const ibValueMetaObjectAttributeBase* kindSlot = GetAccountDimensionKindSlot(creditSide, idx);
			const ibValueMetaObjectAttributeBase* slot     = GetAccountDimensionSlot(creditSide, idx);
			if (kindSlot != nullptr) place(kindSlot, GetSourceGroupOf(kindSlot));
			if (slot     != nullptr) place(slot,     GetSourceGroupOf(slot));
		}
		const ibString group = creditSide ? ibT("RegisterFieldCrGroup") : ibT("RegisterFieldDrGroup");
		for (const auto dimension : GetDimensionArrayObject())
			place(GetFieldSide(creditSide, dimension), group);
		for (const auto resource : GetResourceArrayObject())
			place(GetFieldSide(creditSide, resource), group);
	};

	const ibValueMetaObjectAttributeBase* account = GetRegisterAccount();
	place(account, GetSourceGroupOf(account));
	appendSide(/*creditSide*/ false);

	// The credit block exists only where a line names both accounts. One-sided, the row IS a side and
	// there is nothing to lay beside it — a split field has no second column at all, and laying the
	// block anyway would put every one of them in the list twice.
	if (IsCorrespondence()) {
		const ibValueMetaObjectAttributeBase* accountCr = GetRegisterAccountCr();
		place(accountCr, GetSourceGroupOf(accountCr));
		appendSide(/*creditSide*/ true);
	}

	for (const ibValueMetaObjectAttributeBase* attribute : GetGenericAttributeArrayObject()) {

		if (attribute == nullptr)
			continue;

		if (inBlock.contains(attribute)) {
			// Part of the posting: laid out with the block, at the debit account's place.
			if (attribute == account)
				for (const ibPostingColumn& member : posting)
					explorer.AppendColumn(member.m_field, member.m_field->GetColumnId(), /*enabled*/true,
						/*visible*/ !IsAccountDimensionKindColumn(member.m_field), member.m_group);
			continue;
		}

		// Everything else in its own place.
		explorer.AppendColumn(attribute, attribute->GetColumnId(), /*enabled*/true, /*visible*/ true, GetSourceGroupOf(attribute));
	}
}

METADATA_TYPE_REGISTER(ibValueMetaObjectAccountingRegister, "AccountingRegister", g_metaAccountingRegisterCLSID);
