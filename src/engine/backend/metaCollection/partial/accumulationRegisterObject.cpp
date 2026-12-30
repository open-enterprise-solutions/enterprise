#include "accumulationRegister.h"

#include "backend/appData.h"
#include "backend/session/session.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/system/systemManager.h"

////////////////////////////////////////////////////////////////////////////////////////////////////

// WriteRecordSet / DeleteRecordSet inherited from ibValueRecordSetObject
// (Phase B template-method) — the scaffold is in commonObject.cpp; the
// Begin/Commit + LockByKeys helpers it calls live in commonObjectRecordSetQuery.cpp.
// Phase A bug-fix bundle (Delete-path BeforeWrite/OnWrite + error text
// mismatches) folded into the base scaffold; the per-type override that
// used to carry the bugs is removed.

// 🛑 THIS ORDER IS FillMembers' ORDER. A row's data is its place on its binder's level (counted from 0 for each
// binder), and CallAsFunc switches on it — so an enumerator out of step runs a different verb: `Write` landed on
// Load, `Load` on Unload and `Unload` on Write (2026-09-03, posting a goods receipt from the sandbox).
enum func
{
	eAdd = 0,
	eAddReceipt,
	eAddExpense,
	eCount,
	eClear,
	eWriteRecordSet,
	eLoad,
	eUnload,
	eModifiedRecordSet,
	eReadRecordSet,
	eSelectedRecordSet,
	eGetMetadataRecordSet,
};

//****************************************************************************
//*                              Support methods                             *
//****************************************************************************

void ibValueRecordSetObjectAccumulationRegister::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Add"), ibT("Add()"));
	// The verb says the kind of the movement, as AddDebit / AddCredit say the side of a posting: it is not forgotten, and a
	// movement of no kind is not written.
	helper.AppendFunc(ibT("AddReceipt"), ibT("AddReceipt()"));
	helper.AppendFunc(ibT("AddExpense"), ibT("AddExpense()"));
	helper.AppendFunc(ibT("Count"), ibT("Count()"));
	helper.AppendFunc(ibT("Clear"), ibT("Clear()"));
	helper.AppendFunc(ibT("Write"), 1, ibT("Write(replace : boolean)"));
	helper.AppendFunc(ibT("Load"), 1, ibT("Load(value: table)"));
	helper.AppendFunc(ibT("Unload"), ibT("Unload()"));
	helper.AppendFunc(ibT("Modified"), ibT("Modified()"));
	helper.AppendFunc(ibT("Read"), ibT("Read()"));
	helper.AppendFunc(ibT("Selected"), ibT("Selected()"));
	helper.AppendFunc(ibT("GetMetadata"), ibT("GetMetadata()"));

	// `Filter` is NOT declared here — see informationRegisterObject.cpp: it is an export variable of
	// the set, bound in InitializeObject, and that reaches this table on its own.
}

bool ibValueRecordSetObjectAccumulationRegister::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	return ibValueRecordSetObject::SetPropVal(lPropNum, varPropVal);   // the set's own (LockForUpdate) — the base's
}

bool ibValueRecordSetObjectAccumulationRegister::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	// The set's own properties (Filter) live on the base — asked here first because a register may add
	// its own later, and answered by the base when it has none of its own. Returning false outright is
	// what kept `Filter` unreachable from outside while it was declared in this very file's member
	// table (2026-09-05).
	return ibValueRecordSetObject::GetPropVal(lPropNum, pvarPropVal);
}

namespace {

// A new movement of the kind the verb says. A register of turnovers has no such kind - its rows only add up - and an expense
// written there would add to what it was to take away.
ibValue AppendMovementLine(ibValueRecordSetObjectAccumulationRegister* recordSet, ibRecordType recordType)
{
	const ibValueMetaObjectAccumulationRegister* const meta = recordSet->GetMetaObject();
	if (meta->GetRegisterType() != ibRegisterType::eBalances)
		ibBackendRuntimeException::Error(_("register \"%s\" keeps turnovers: a movement there is neither a receipt nor an expense - use Add(), and a sum to take away with a minus"),
			meta->GetSynonym());

	ibValueRecordSetObject::ibValueRecordSetObjectRegisterReturnLine* const line =
		new ibValueRecordSetObject::ibValueRecordSetObjectRegisterReturnLine(recordSet, recordSet->GetItem(recordSet->AppendRow()));
	line->SetValueByMetaId(meta->GetRegisterRecordType()->GetAppMetaId(),
		ibValue::CreateEnumObject<ibValueEnumAccumulationRegisterRecordType>(recordType));
	return line;
}

} // namespace

bool ibValueRecordSetObjectAccumulationRegister::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueRecordSetObjectAccumulationRegister::FillMembers))
	{
	case func::eAdd:
		pvarRetValue = new ibValueRecordSetObjectRegisterReturnLine(this, GetItem(AppendRow()));
		return true;
	case func::eAddReceipt:
		pvarRetValue = AppendMovementLine(this, ibRecordType::eReceipt);
		return true;
	case func::eAddExpense:
		pvarRetValue = AppendMovementLine(this, ibRecordType::eExpense);
		return true;
	case func::eCount:
		pvarRetValue = (unsigned int)GetRowCount();
		return true;
	case func::eClear:
		ibValueModelStorage::Clear();
		// ⭐ CLEARING IS A CHANGE. Emptying the set is how a handler says "no movements" - and the
		// document's final write skips a set that is not modified, so an unmarked Clear would leave
		// yesterday's movements standing.
		Modify(true);
		return true;
	case func::eLoad:
		LoadDataFromTable(paParams[0]->ConvertToType<ibValueModel>());
		return true;
	case func::eUnload:
		pvarRetValue = SaveDataToTable();
		return true;
	case func::eWriteRecordSet:
	{
		const bool replace = lSizeArray > 0 ? paParams[0]->GetBoolean() : true;
		WriteRecordSet(replace, /*clearTable*/ !replace);
		return true;
	}
	case func::eModifiedRecordSet:
		pvarRetValue = m_objModified;
		return true;
	case func::eReadRecordSet:
		Read();
		return true;
	case func::eSelectedRecordSet:
		pvarRetValue = Selected();
		return true;
	case func::eGetMetadataRecordSet:
		pvarRetValue = GetMetaObject();
		return true;
	}

	return ibValueRecordSetObject::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}