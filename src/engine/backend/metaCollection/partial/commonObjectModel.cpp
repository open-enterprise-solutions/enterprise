////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : tabular sections - model
////////////////////////////////////////////////////////////////////////////

#include "commonObject.h"

//***********************************************************************************
//*                                  Model                                          *
//***********************************************************************************

void ibValueRecordSetObject::GetValueByRow(ibVariant& variant,
	const ibDataViewItem& row, ibModelId col) const
{
	ibComposerNode* node = GetViewData<ibComposerNode>(row);
	if (node == nullptr)
		return;
	// ⭐ THE LINE'S NUMBER IS ITS PLACE IN THE SET - 1, 2, 3 top down (Max, 2026-12-16): the number the write gives it
	// (SaveData numbers by place, not by what the line holds). Held, it read 0 on a line typed in and the stored number
	// on one read, and a line put between two came out 5(1), 3(0), 2(2).
	if (m_metaObject->IsRegisterLineNumber(col)) {
		const long index = StorageIndexOf(row);
		if (index >= 0)
			variant = static_cast<signed int>(index + 1);
		return;
	}
	node->GetValue(col, variant);
}

#include "backend/metaData.h"
#include "core/picturePredefined.h"   // g_pic*CLSID - the set's own standard command icons

bool ibValueRecordSetObject::SetValueByRow(const ibVariant& variant,
	const ibDataViewItem& row, ibModelId col)
{
	const ibString &strData = variant.GetString();
	ibComposerNode* node = GetViewData<ibComposerNode>(row);
	if (node == nullptr)
		return false;

	const ibValueMetaObjectRegisterData* metaObject = GetMetaObject();
	ibASSERT(metaObject);
	ibValueMetaObjectAttributeBase* metaObjectAttribute = metaObject->FindAnyAttributeObjectByFilter(col);
	if (metaObjectAttribute == nullptr)
		return false;   // not a field of the line, or one its register has switched off
	// Through the line's own door, as a tabular section's cell goes: it settles the value by the field's link and says the
	// set is changed, or the posting would skip a set put right by hand (SetValueByMetaId says why).
	ibValue newValue = metaObjectAttribute->CreateValue();
	if (strData.Length() > 0) {
		std::vector<ibValue> listValue;
		if (!newValue.FindValue(strData, ibChoiceCondition(), listValue))
			return false;
		return SetValueByMetaId(row, col, listValue.at(0));
	}
	return SetValueByMetaId(row, col, newValue);
}

// ⭐ THE SET ON A FORM IS PUT RIGHT BY HAND - a document's movements, as a tabular section's rows are: the value table's
// four commands on the selected line, and a set a command changed says so, or the posting would skip it.
void ibValueRecordSetObject::GetCommandCollection(const ibFormType& /*formType*/, std::vector<ibCommandItem>& commands) const
{
	commands.emplace_back(eAddValue,    ibT("Add"),    _("Add"),    g_picAddCLSID,    ibT("Insert"), true).SetRowAction(ibRowAction::Add);
	commands.emplace_back(eCopyValue,   ibT("Copy"),   _("Copy"),   g_picCopyCLSID,   ibT("F9")).SetRowAction(ibRowAction::Copy);
	commands.emplace_back(eEditValue,   ibT("Edit"),   _("Edit"),   g_picEditCLSID,   ibT("F2"));
	commands.emplace_back(eDeleteValue, ibT("Delete"), _("Delete"), g_picDeleteCLSID, ibT("Delete")).SetRowAction(ibRowAction::Delete);
}

void ibValueRecordSetObject::CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* /*srcForm*/)
{
	if (ibBackendException::IsEvalMode())
		return;
	// The displayed line is a composer copy: its place and its row in the storage, through the bridge.
	const long line = StorageIndexOf(ctx.m_selection);
	ibComposerNode* node = ctx.m_selection.IsOk() ? StorageRowOf(ctx.m_selection) : nullptr;
	switch (lNumAction) {
	case eAddValue:
		AppendRow(line >= 0 ? line + 1 : 0);
		break;
	case eCopyValue: {
		if (node == nullptr)
			return;
		// After the line it copies; its number is the write's to give.
		ibComposerNode* copy = new ibComposerNode();
		for (unsigned int idx = 0; idx < m_recordColumnCollection->GetColumnCount(); idx++) {
			const ibModelId col = m_recordColumnCollection->GetColumnInfo(idx)->GetColumnId();
			copy->AppendTableValue(col, m_metaObject->IsRegisterLineNumber(col) ? ibValue() : node->GetTableValue(col));
		}
		ibValueModelStorage::Insert(copy, ctx.m_selection);
		break;
	}
	case eDeleteValue:
		for (const ibDataViewItem& item : ctx.m_selectedItemArray)
			DeleteValue(item);   // the set marks itself
		return;
	default:
		return;   // Edit: the front opens the cell's editor, nothing is changed yet
	}
	Modify(true);
}