////////////////////////////////////////////////////////////////////////////
//	Description : the form editor's attribute tree — the desktop's walk (designer/win/editor/visualEditor/
//	              visualEditorAttributeTree.cpp) on the server's form: its rows drawn beside the form, the rows under
//	              one given when the tab is asked (Composition), and the tree's doors (Attribute)
////////////////////////////////////////////////////////////////////////////

#include "docViewFormEdit.h"

#include "backend/backend_picture.h"                                 // ibBackendPicture::SendPicture — a table's row drawn as one
#include "backend/metaCollection/partial/reference/reference.h"   // ibValueReferenceDataObject::Create (reference-as-source)
#include "backend/metaData.h"                                       // GetFactoryCountChanges — the version the rows are written at
#include "backend/srcDataObject.h"                                  // ibSourceDataObject / ibSourceExplorer / ConvertToMetaIds
#include "backend/system/value/valueDataComposition.h"              // g_valueDataCompositionCLSID — drags as a gridbox
#include "backend/system/value/valueSpreadsheet.h"                  // g_valueSpreadsheetCLSID — so does a document
#include "backend/system/value/valueTable.h"                        // ibIsColumnsEditable — the attributes Add column is offered to
#include "backend/tabularModel.h"                                   // ibValueModel — the columns of the model an attribute holds
#include "core/serialize/dataBuilder.h"
#include "frmserver/visualView/ctrl/form.h"
#include "frmserver/visualView/ctrl/formAttribute.h"
#include "frmserver/visualView/ctrl/formAddedColumn.h"             // a column the form adds to a section's rows (#785)
#include "frmserver/visualView/ctrl/gridBox.h"                      // g_controlGridBoxCLSID
#include "frmserver/visualView/ctrl/tableBox.h"                     // g_controlTableBoxCLSID
#include "frmserver/visualView/ctrl/field.h"                        // g_controlFieldCLSID
#include "protocol/protocol.h"
#include "protocol/protocolStudio.h"   // ibProtocol::ibView::ibFormDesigner

namespace {

// A clsid as the wire carries it — 64 bits do not fit a JSON number.
ibString ClsidText(const ibClassId& clsid)
{
	return ibString::Format(ibT("%llu"), static_cast<unsigned long long>(clsid));
}

// The control-class CLSID a node maps to (0 = not draggable). Mirrors BuildForm's type->control choice
// for ONE node: table / section -> Table, a primitive or a reference -> Field. A composite OBJECT container (a
// non-table, non-reference metaobject: e.g. the main object attribute) has no single control -> not draggable; drag
// its fields instead. Returns the CLSID (kind-typed), not a class name: it is only the draggable gate now — the drop
// side re-resolves the class from the path.
ibClassId DropControlClass(bool isTable, const std::vector<ibAppMetaId>& refTypes, const ibTypeDescription& typeDesc)
{
	if (isTable)
		return g_controlTableBoxCLSID;
	// A composition and a spreadsheet document are draggable — both build a GRIDBOX on the drop side
	// (the box that shows a document, and a composition composes one).
	if (typeDesc.GetClsidCount() == 1 &&
		(typeDesc.ContainType(g_valueDataCompositionCLSID) || typeDesc.ContainType(g_valueSpreadsheetCLSID)))
		return g_controlGridBoxCLSID;
	if (typeDesc.GetClsidCount() == 1 &&
		(typeDesc.ContainType(ibValueTypes::TYPE_BOOLEAN)
			|| typeDesc.ContainType(ibValueTypes::TYPE_STRING)
			|| typeDesc.ContainType(ibValueTypes::TYPE_NUMBER)
			|| typeDesc.ContainType(ibValueTypes::TYPE_DATE)))
		return g_controlFieldCLSID;
	if (!refTypes.empty())              // reference (incl. composite) -> a field with the Select button
		return g_controlFieldCLSID;
	return 0;                           // composite object container -> not a single control
}

// Does this attribute have a composition to expand? A reference type expands metadata-only (targets
// present); an object / list type expands through its live source's explorer (when materialised). A
// primitive (neither) is a leaf. Cheap — the actual children are built lazily on first expand.
bool HasComposition(ibFormAttributeValue* entry, const std::vector<ibAppMetaId>& refTypes)
{
	if (!refTypes.empty())
		return true;
	if (const ibSourceDataObject* src = entry != nullptr ? entry->GetSourceValue() : nullptr) {
		const ibSourceExplorer* explorer = src->GetSourceExplorer();
		return explorer != nullptr && explorer->GetHelperCount() > 0;
	}
	return false;
}

// ONE ROW — the desktop's tree item and what its item data held (the path from the attribute, the reference's
// targets, the view flags); `id` the attribute's on a root row, none under it.
ibDataNode& AppendRow(ibDataNode& parent, const ibFormId& id, const ibString& label, const std::vector<ibSourceHop>& path,
	const std::vector<ibAppMetaId>& refTypes, bool tableSection, ibClassId dropControl, bool underList)
{
	ibDataNode& row = parent.AddChild(0, id);
	row.SetValue(ibProtocol::ibView::ibFormDesigner::Name, label);

	std::vector<ibDataValue> hops;
	for (const ibSourceHop& hop : path) {
		std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
		node->SetValue(ibProtocol::ibView::ibFormDesigner::Id, hop.m_id);
		if (hop.m_type != g_valueUndefinedCLSID)
			node->SetValue(ibProtocol::ibView::ibFormDesigner::Type, ClsidText(hop.m_type));
		hops.push_back(ibDataValue::Child(node));
	}
	row.AddField(ibProtocol::ibView::ibFormDesigner::Path, ibDataValue::Array(std::move(hops)));

	if (!refTypes.empty()) {
		std::vector<ibDataValue> ids;
		for (const ibAppMetaId& target : refTypes)
			ids.push_back(ibDataValue::Int(target));
		row.AddField(ibProtocol::ibView::ibFormDesigner::Targets, ibDataValue::Array(std::move(ids)));
		row.SetValue(ibProtocol::ibView::ibFormDesigner::HasComposition, true);   // reference -> lazy [+]
	}
	if (tableSection) {
		row.SetValue(ibProtocol::ibView::ibFormDesigner::TableSection, true);
		row.SetValue(ibProtocol::ibView::ibFormDesigner::Picture, ibBackendPicture::SendPicture(g_valueTableCLSID));   // the desktop's icon_table
	}
	if (dropControl != 0)
		row.SetValue(ibProtocol::ibView::ibFormDesigner::DropControl, ClsidText(dropControl));
	if (underList)
		row.SetValue(ibProtocol::ibView::ibFormDesigner::UnderList, true);
	return row;
}

// Append a SOURCE's fields AND table sections as child rows under `parent`, each carrying the full
// binding path (prefix + column id) + its view flags. Shows EVERYTHING — unlike the picker, which
// filters to sections OR fields; the attribute tree is a full-composition view. A REFERENCE column gets
// a [+] and expands LAZILY (references are the only cyclic source — never eager). A table section
// is finite / non-cyclic, so its columns are built inline in this same pass (a reference column INSIDE
// it still expands lazily). `metaData` resolves reference targets; `suffix` disambiguates composite-
// reference branches by target name.
// The row's own menu item that adds a column to what it is — a value table's attribute, an object's tabular section.
void AppendAddColumn(ibDataNode& row)
{
	ibDataNode& item = row.Child(ibProtocol::ibView::ibFormDesigner::Menu).AddChild(0, 0);
	item.SetValue(ibProtocol::ibView::ibFormDesigner::Name, ibString(ibProtocol::ibView::ibFormDesigner::Column));
	item.SetValue(ibProtocol::ibView::ibFormDesigner::Title, ibString(_("Add column")));
}

// `sectionsGrow`: the source is an object a form attribute holds — its tabular sections take columns the form adds to
// their rows (#785), so their rows offer Add column.
void AppendComposition(ibDataNode& parent, const std::vector<ibSourceHop>& prefix,
	const ibSourceExplorer& explorer, const ibMetaData* metaData, const ibString& suffix = ibEmptyString,
	bool parentIsList = false, bool sectionsGrow = false)
{
	for (unsigned int i = 0; i < explorer.GetHelperCount(); ++i) {
		const ibSourceExplorer* col = explorer.GetHelper(i);
		if (col == nullptr)
			continue;
		std::vector<ibSourceHop> childPath = prefix;
		childPath.push_back({ col->GetSourceId() });   // this column's hop (scalar — a reference pins its branch when ITS children descend)
		// Branches come from what a value may BE, not from what is declared: a characteristic declares
		// one class no value carries, and its branches are the chart's own references.
		const std::vector<ibAppMetaId> refTypes = ibValueReferenceDataObject::ConvertToMetaIds(col->GetTypeValueDesc().GetClsidList(), metaData);
		// The tree node is the column's IDENTITY — show its NAME, not its Caption/synonym (a control's
		// header takes the synonym; the attribute tree stays name-keyed so a column is findable by name).
		const ibString base = col->GetSourceName();
		const ibString label = suffix.IsEmpty() ? base : base + ibT(" - ") + suffix;
		// A field UNDER a list / table section is a COLUMN of that table. It IS draggable: dropped onto a
		// tablebox bound to the SAME source it appends a bound column (CreateBoundControl's tablebox branch);
		// dropped anywhere else it is declined (ResolveDropControlClass rejects a table column) so no broken
		// scalar is created. Object / reference fields (parentIsList == false) still drop as scalar controls.
		const ibClassId dropControl = DropControlClass(col->IsTableSection(), refTypes, col->GetTypeDesc());
		// …and a FIELD under it (a column's total) is no column of its rows: it drops as a scalar control.
		ibDataNode& child = AppendRow(parent, ibFormId(), label, childPath, refTypes, col->IsTableSection(), dropControl,
			parentIsList && !col->IsField());
		if (sectionsGrow && col->IsTableSection())
			AppendAddColumn(child);
		if (refTypes.empty() && col->GetHelperCount() > 0) {
			// table section / nested composite: finite, non-cyclic -> build its columns inline now. A
			// section's columns are list-like (not standalone-bindable) -> parentIsList = true for them.
			AppendComposition(child, childPath, *col, metaData, ibEmptyString, true);
		}
	}
}

} // namespace

///////////////////////////////////////////////////////////////////////////////
// The rows
///////////////////////////////////////////////////////////////////////////////

void ibFormDesignView::FillAttributeTree(ibDataNode& node) const
{
	const ibMetaData* metaData = m_valueForm->GetMetaData();
	// ⭐ THE VERSION OF THE APPLICATION THE ROWS ARE WRITTEN AT (Version) — what the client opened a row to was asked of
	// it: another, and the tree is built anew, a row's fields asked again as it opens. The rows alone the same, a field of
	// a catalog opened under the form kept the type it had before it was changed in another tab (2026-12-17).
	if (metaData != nullptr) {
		const std::int64_t version = metaData->GetFactoryCountChanges();
		node.SetValue(ibProtocol::ibView::ibFormDesigner::Version, version);
	}
	for (unsigned int idx = 0; idx < m_valueForm->GetAttributeCount(); idx++) {
		ibFormAttributeValue* entry = m_valueForm->GetAttribute(idx);
		const ibFormId attrId = entry->GetId();
		// A reference-typed attribute expands metadata-only (through a reference-as-source); an
		// object / list attribute expands through its live source's explorer (when materialised).
		const std::vector<ibAppMetaId> refTypes = ibValueReferenceDataObject::ConvertToMetaIds(entry->GetTypeDesc().GetClsidList(), metaData);
		const ibSourceDataObject* src = entry->GetSourceValue();
		const bool isTable = src != nullptr && src->IsTableSource();   // list-typed attribute -> a tablebox
		const ibClassId dropControl = DropControlClass(isTable, refTypes, entry->GetTypeDesc());
		ibDataNode& row = AppendRow(node, attrId, entry->GetName(), std::vector<ibSourceHop>{ { attrId } }, refTypes, isTable,
			dropControl, false);   // ROOT: holder + head-of-path
		if (entry->IsMain())
			row.SetValue(ibProtocol::ibView::ibFormDesigner::Main, true);
		if (HasComposition(entry, refTypes))
			row.SetValue(ibProtocol::ibView::ibFormDesigner::HasComposition, true);   // [+]; built lazily on expand
		// A value table or a value tree grows COLUMNS on the attribute side (the desktop's "Add column", theirs only): what
		// the row adds in itself, as a class's Menu says it.
		if (ibIsColumnsEditable(*entry->GetBindValue()))
			AppendAddColumn(row);
	}
}

ibPropertyObject* ibFormDesignView::FindColumnById(ibFormAttributeValue* entry, ibMetaId id)
{
	// The model the attribute holds, its column of that id — a value table's or tree's column IS the property object (the
	// desktop's SelectColumnInInspector).
	if (entry == nullptr)
		return nullptr;
	// …or one the attribute adds to a section of the object it holds (#785) — its own, kept with it.
	if (ibFormAddedColumn* const added = entry->FindAddedColumn(id))
		return added;
	ibValueModel* model = nullptr;
	if (!entry->GetBindValue()->ConvertToValue(model))
		return nullptr;
	ibValueModel::ibValueModelColumnCollection* const cols = model->GetColumnCollection();
	ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* const ci =
		cols != nullptr ? cols->GetColumnById(static_cast<unsigned int>(id)) : nullptr;
	ibPropertyObject* column = nullptr;
	return ci != nullptr && ci->ConvertToValue(column) ? column : nullptr;
}


void ibFormDesignView::ReadPath(const ibDataNode& node, ibSourceDescription& desc)
{
	desc.ClearSource();
	const auto hops = node.FindField(ibProtocol::ibView::ibFormDesigner::Path);
	if (!hops || hops->Kind() != ibDataKind::Array)
		return;
	for (const ibDataValue& hop : hops->AsArray()) {
		if (hop.Kind() != ibDataKind::Child || !hop.AsChild())
			continue;
		unsigned long long type = 0;
		hop.AsChild()->GetValue<ibString>(ibProtocol::ibView::ibFormDesigner::Type).ToULongLong(&type);
		desc.AppendSource(hop.AsChild()->GetValue<ibSourceId>(ibProtocol::ibView::ibFormDesigner::Id),
			type != 0 ? static_cast<ibClassId>(type) : g_valueUndefinedCLSID);
	}
}

bool ibFormDesignView::FetchComposition(const ibDataNode& request, ibDataNode& response)
{
	// The row as the client holds it — what the desktop's item data held.
	ibSourceDescription desc;
	ReadPath(request, desc);
	const std::vector<ibSourceHop>& path = desc.GetPath();
	std::vector<ibAppMetaId> refTypes;
	if (const auto targets = request.FindField(ibProtocol::ibView::ibFormDesigner::Targets)) {
		if (targets->Kind() == ibDataKind::Array)
			for (const ibDataValue& id : targets->AsArray())
				refTypes.push_back(id.AsInt());
	}
	const bool underList = request.GetValue<bool>(ibProtocol::ibView::ibFormDesigner::UnderList);
	if (path.empty())
		return false;

	// Lazy composition build — the payoff of the picker being a tree: a node ships with a single [+]; its real
	// children are built HERE, once. References stay lazy (never eager) so a self / cyclic reference (A.B.A…) can't
	// blow the stack; a node already filled inline (a table section) is never asked about.
	const ibMetaData* metaData = m_valueForm->GetMetaData();
	if (metaData == nullptr)
		return false;

	ibDataNode& rows = response.Child(ibProtocol::ibView::ibFormDesigner::Rows);
	if (!refTypes.empty()) {
		// Reference node: descend into each TARGET type via an empty reference-as-source (metadata-only,
		// no live row needed) — the design-time twin of the runtime value hop. A COMPOSITE reference
		// (several targets) expands every branch, target-name-disambiguated.
		const bool multi = refTypes.size() > 1;
		for (const ibAppMetaId& target : refTypes) {
			ibValue refValue = ibValueReferenceDataObject::Create(metaData, target);   // empty typed reference (ref-counted)
			ibSourceDataObject* refSource = nullptr;
			refValue.ConvertToValue(refSource);
			if (refSource == nullptr)
				continue;
			// PIN this reference hop to the branch we descend into — the child fields carry it, so the DRAG /
			// serialized path coerces the composite reference to THIS target (else it read back <not selected>).
			std::vector<ibSourceHop> childPrefix = path;
			childPrefix.back().m_type = refValue.GetClassType();
			if (const ibSourceExplorer* explorer = refSource->GetSourceExplorer())
				AppendComposition(rows, childPrefix, *explorer, metaData,
					multi ? refSource->GetSourceCaption() : ibString(ibEmptyString), underList);
		}
	}
	else if (ibFormAttributeValue* entry = path.size() == 1 ? m_valueForm->FindAttributeById(path.front().m_id) : nullptr) {
		// Root attribute of an object / list type: expand its live source's explorer (fields + sections).
		// A LIST root's children are COLUMNS (not standalone sources) -> mark them under-list.
		if (const ibSourceDataObject* src = entry->GetSourceValue())
			if (const ibSourceExplorer* explorer = src->GetSourceExplorer())
				AppendComposition(rows, path, *explorer, metaData, ibEmptyString, src->IsTableSource(), !src->IsTableSource());
	}
	return true;
}

///////////////////////////////////////////////////////////////////////////////
// The doors
///////////////////////////////////////////////////////////////////////////////

bool ibFormDesignView::FetchAttribute(const ibDataNode& request, ibDataNode& response)
{
	// The desktop's tree's handlers, on the form the client holds — not undoable here: the client takes the form answered
	// as an edit of its own.
	const ibFormId id = request.GetValue<ibFormId>(ibProtocol::ibView::ibFormDesigner::Attribute);
	ibFormAttributeValue* const entry = id.IsOk() ? m_valueForm->FindAttributeById(id) : nullptr;
	if (id.IsOk() && entry == nullptr)
		return false;

	// A value table's column of it — the row under the attribute (the desktop's SelectColumnInInspector); or one the
	// attribute adds to a section of its object, the row under that section (#785).
	const ibMetaId columnId = request.GetValue<std::int32_t>(ibProtocol::ibView::ibFormDesigner::Column);
	ibPropertyObject* const column = columnId != 0 ? FindColumnById(entry, columnId) : nullptr;
	const bool isAdded = column != nullptr && entry->FindAddedColumn(columnId) != nullptr;
	if (columnId != 0 && column == nullptr)
		return false;

	ibFormAttributeValue* shown = entry;
	ibMetaId shownColumn = columnId;
	switch (static_cast<ibProtocol::ibView::ibFormDesigner::ibCommand>(request.GetValue<std::int32_t>(ibProtocol::ibView::ibFormDesigner::Command))) {
	case ibProtocol::ibView::ibFormDesigner::ibCommand::Create:
		// Never empty: a unique name and the default type (String), the type changed in the inspector after — the
		// desktop's OnAdd, the new one shown.
		shown = m_valueForm->AttachAttribute(m_valueForm->MakeAttribute(m_valueForm->MakeUniqueAttributeName()));
		break;
	case ibProtocol::ibView::ibFormDesigner::ibCommand::Paste: {
		// The node the client copied of its form's Attributes — the whole entry, its description and its held value (a
		// dynamic list's Source, Settings), as a form save writes it; a fresh NON-main entry of it, wired in.
		const auto copied = request.FindChild(ibProtocol::ibView::ibFormDesigner::Value);
		if (!copied)
			return false;
		ibDataNode node = *copied;
		shown = m_valueForm->PasteAttribute(node);
		break;
	}
	case ibProtocol::ibView::ibFormDesigner::ibCommand::Remove:
		// The controls bound to it now render broken / empty — drawn again with the form.
		if (entry == nullptr)
			return false;
		// A column the attribute adds to a section goes from the attribute, its cells from the rows; the attribute stays.
		if (isAdded) {
			if (!entry->RemoveAddedColumn(columnId))
				return false;
			shownColumn = 0;
			break;
		}
		m_valueForm->DetachAttribute(entry);
		shown = nullptr;
		break;
	case ibProtocol::ibView::ibFormDesigner::ibCommand::SetMain:
		// None given — no main (its controls get their own command bar back); the source moved to the new main, the
		// controls drawn again with it.
		m_valueForm->SetMainAttribute(entry);
		break;
	case ibProtocol::ibView::ibFormDesigner::ibCommand::AddColumn: {
		// The desktop's OnAddColumn: a column of the value table or tree the attribute holds — its columns live in the
		// value and are saved with the attribute; named uniquely among them (Column, Column1, …), String — a column
		// added by hand is typed in, the type changed in the inspector after; the new one shown.
		if (entry == nullptr)
			return false;
		// A row under the attribute — a tabular section of the object it holds: a column the form adds to its rows,
		// named uniquely among the section's columns, a String (#785).
		ibSourceDescription at;
		ReadPath(request, at);
		if (at.GetHopCount() == 2) {
			ibFormAddedColumn* const made = entry->AddColumnToSection(ibAppMetaId(at.GetLeaf()));
			if (made == nullptr)
				return false;
			shownColumn = static_cast<ibMetaId>(made->GetColumnId());
			break;
		}
		ibValueModel* model = nullptr;
		if (!entry->GetBindValue()->ConvertToValue(model))
			return false;
		ibValueModel::ibValueModelColumnCollection* const cols = model->GetColumnCollection();
		if (cols == nullptr)
			return false;
		const ibString base = _("Column");
		ibString name = base;
		for (unsigned int suffix = 0;;) {
			bool taken = false;
			for (unsigned int c = 0; c < cols->GetColumnCount(); c++) {
				ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* ci = cols->GetColumnInfo(c);
				if (ci != nullptr && ci->GetColumnName() == name) { taken = true; break; }
			}
			if (!taken)
				break;
			name = ibString::Format(ibT("%s%u"), base, ++suffix);
		}
		ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* const added =
			cols->AddColumn(name, ibTypeDescription(g_valueStringCLSID), name);
		if (added == nullptr)
			return false;
		shownColumn = static_cast<ibMetaId>(added->GetColumnId());
		break;
	}
	case ibProtocol::ibView::ibFormDesigner::ibCommand::Set:
		if (entry == nullptr)
			return false;
		// A COLUMN'S — its own property, as the inspector's door sets it.
		if (column != nullptr) {
			if (!SetProperty(column, request))
				return false;
			break;
		}
		// THE NAME — through the form's rename, as the desktop's tree renamed it (OnEndLabelEdit): unique, and the
		// module's variable bound under it again. Text — the wire brings it back a field.
		if (request.GetValue<ibString>(ibProtocol::ibView::ibFormDesigner::Name) == ibProtocol::ibView::ibFormDesigner::Name) {
			if (!m_valueForm->RenameAttribute(entry, request.GetValue<ibString>(ibProtocol::ibView::ibFormDesigner::Value)))
				return false;
		}
		else if (!SetProperty(entry, request))
			return false;
		break;
	default:
		return false;
	}

	// An attribute is what the controls bound to it show — their titles, their columns: the form drawn whole.
	UpdateControl(m_valueForm);
	WriteForm(response);
	if (shown != nullptr)
		response.SetValue(ibProtocol::ibView::ibFormDesigner::Attribute, shown->GetId());
	if (shown != nullptr && shownColumn != 0)
		response.SetValue(ibProtocol::ibView::ibFormDesigner::Column, static_cast<std::int32_t>(shownColumn));
	return true;
}
