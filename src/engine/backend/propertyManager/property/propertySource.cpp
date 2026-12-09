#include "propertySource.h"
#include "backend/backend_exception.h"   // a path that does not resolve raises
#include "backend/propertyManager/property/variant/variantSource.h"   // GetIdByGuid — a pasted hop's guid back to its id
#include "core/serialize/dataBuilder.h"   // ibDataValue — node value (Binary)
#include "core/description/sourceDescription.h"       // ibSourceDescription / ibSourceHop (the id path the variant holds)
#include "core/memory/memoryStream.h"           // ibReaderMemory / ibWriterMemory — the guid-keyed node blob
#include "backend/featureOption/featureOptionGate.h"   // ibFeatureOptionGate::AnyUnavailable — IsAvailable


////////////////////////////////////////////////////////////////////////

ibVariant ibPropertySource::CreateVariantData(const ibPropertyObject* property, const ibValueTypes& type)
{
	return CreateVariantData(property, ibTypeDescription(ibValue::GetIdByVT(type)));
}

ibVariant ibPropertySource::CreateVariantData(const ibPropertyObject* property, const ibClassId& clsid)
{
	return CreateVariantData(property, ibTypeDescription(clsid));
}

ibVariant ibPropertySource::CreateVariantData(const ibPropertyObject* property, const ibTypeDescription& typeDesc)
{
	const ibBackendTypeSourceFactory* propFactory = dynamic_cast<const ibBackendTypeSourceFactory*>(property);
	if (propFactory == nullptr)
		return ibVariant();
	return ibVariant(new ibVariantSource(propFactory, typeDesc));
}

ibVariant ibPropertySource::CreateVariantData(const ibPropertyObject* property, const ibSourceId& id)
{
	const ibBackendTypeSourceFactory* propFactory = dynamic_cast<const ibBackendTypeSourceFactory*>(property);
	if (propFactory == nullptr)
		return ibVariant();
	return ibVariant(new ibVariantSource(propFactory, id));
}

ibVariant ibPropertySource::CreateVariantData(const ibPropertyObject* property, const ibGuid& id, bool fillTypeDesc)
{
	const ibBackendTypeSourceFactory* propFactory = dynamic_cast<const ibBackendTypeSourceFactory*>(property);
	if (propFactory == nullptr)
		return ibVariant();
	return ibVariant(new ibVariantSource(propFactory, id, fillTypeDesc));
}

ibVariant ibPropertySource::CreateVariantData(const ibPropertyObject* property, const ibSourceDescription& desc)
{
	const ibBackendTypeSourceFactory* propFactory = dynamic_cast<const ibBackendTypeSourceFactory*>(property);
	if (propFactory == nullptr)
		return ibVariant();
	return ibVariant(new ibVariantSource(propFactory, desc));
}

////////////////////////////////////////////////////////////////////////
ibSourceId ibPropertySource::GetValueAsSource() const { return get_cell_variant<ibVariantSource>()->GetSource(); }
ibTypeDescription& ibPropertySource::GetValueAsTypeDesc(bool fillTypeDesc) const { return get_cell_variant<ibVariantSource>()->GetSourceTypeDesc(fillTypeDesc); }
void ibPropertySource::SetValue(const ibSourceId& val) { m_propValue = CreateVariantData(m_owner, val); }
void ibPropertySource::SetValue(const ibGuid& val, bool fillTypeDesc) { m_propValue = CreateVariantData(m_owner, val, fillTypeDesc); }
void ibPropertySource::SetValue(const ibTypeDescription& val) { m_propValue = CreateVariantData(m_owner, val); }
void ibPropertySource::SetValue(const ibSourceDescription& val) { m_propValue = CreateVariantData(m_owner, val); }
////////////////////////////////////////////////////////////////////////

ibSourceDescription& ibPropertySource::GetValueAsSourceDesc() const { return get_cell_variant<ibVariantSource>()->GetSourceDesc(); }
const std::vector<ibSourceHop>& ibPropertySource::GetValueAsPath() const { return get_cell_variant<ibVariantSource>()->GetSourceDesc().GetPath(); }
ibString ibPropertySource::GetValueAsString() const { return m_propValue.GetString(); }
////////////////////////////////////////////////////////////////////////

bool ibPropertySource::IsDotWalk() const
{
	// Cheap: the variant just measures the stored path length.
	return get_cell_variant<ibVariantSource>()->IsDotWalk();
}
////////////////////////////////////////////////////////////////////////

std::vector<ibBackendSourceHolder*> ibPropertySource::GetSourceList() const {
	// Via the variant (which holds the owning control's type factory) — no dependency on the frontend
	// control type.
	std::vector<ibBackendSourceHolder*> out;
	get_cell_variant<ibVariantSource>()->GetSourceList(out);
	return out;
}

////////////////////////////////////////////////////////////////////////

bool ibPropertySource::IsEmptyProperty() const {
	return get_cell_variant<ibVariantSource>()->IsEmptySource();
}

bool ibPropertySource::IsAvailable() const {
	const ibPropertyObject* owner = m_owner;   // CONST overload — the non-const one returns null (see propertyObject.h)
	if (owner == nullptr || !ibFeatureOptionGate::AnyUnavailable(owner->GetMetaData()))
		return true;
	return get_cell_variant<ibVariantSource>()->IsSourceAvailable();
}

////////////////////////////////////////////////////////////////////////

//base property for "source"
// ⭐ A SCRIPT BINDS BY THE PATH IT READS — the dotted text GetDataValue answers with (`Control.Source = "List.Price"`),
// walked by the control's own WalkSource, the walk MCP form_bind takes too (it writes through this door). An
// empty text unbinds. A path that does not resolve RAISES: left quietly unchanged, the control would go on showing
// what it showed before.
bool ibPropertySource::SetDataValue(const ibValue& varPropVal)
{
	const ibString path = varPropVal.GetString();
	if (path.IsEmpty()) {
		SetValue(ibSourceDescription());
		return true;
	}

	const ibBackendTypeSourceFactory* const factory = get_cell_variant<ibVariantSource>()->GetSourceFactory();
	SetValue(factory->WalkSource(path));
	return true;
}

// …and an UNBOUND one reads as no path at all, the text that unbinds: `A.Source = B.Source` carries an unbound B over
// as it is. "<not selected>" is the inspector's sentence for a person, not a path.
bool ibPropertySource::GetDataValue(ibValue& pvarPropVal) const
{
	pvarPropVal = IsEmptyProperty() ? ibString() : m_propValue.GetString();
	return true;
}

// READ / WRITE — the DUMB serializer: the id path verbatim, no metadata, no guids. This is the normal on-disk format.
bool ibPropertySource::ReadNodeValue(const ibDataValue& value)
{
	return ibSourceDescriptionMemory::ReadNode(value, GetValueAsSourceDesc());
}

bool ibPropertySource::WriteNodeValue(ibDataValue& value) const
{
	return ibSourceDescriptionMemory::WriteNode(value, GetValueAsSourceDesc());
}

#include "backend/backend_type.h"   // ibBackendTypeSourceFactory — what the control may be bound to
#include "backend/metaData.h"       // FindAnyObjectByFilter, GetAvailableCtor — a hop and its type, a class as its application names it
#include "backend/srcDataObject.h"  // ibSourceDataObject / ibSourceExplorer — an attribute's fields

// COPY / PASTE — their OWN binary of the source description: each metaobject hop rides its GUID instead of a raw id,
// the metaobject's GetCommonGuid, which auto-picks the copy-guid while the object is marked for copy. A hop is its
// application's metaId (ibSourceId), and so is a hop's type's clsid: each is found by it. PASTE resolves each guid back
// wherever it lives → THIS application's live id: on a paste the mark landed on the NEW object (paste-guid == copy-guid,
// ibControlPasteGuard), so it lands on IT, not the surviving original. HEAD (idx 0) is a form-local attribute id →
// always raw. This format is TRANSIENT — it lives only in the clipboard / paste transaction; the first normal
// WriteNodeValue re-emits the plain raw path.
static const unsigned char kHopRaw  = 0, kHopGuid  = 1;
static const unsigned char kTypeRaw = 0, kTypeMeta = 1;

bool ibPropertySource::CopyNodeValue(ibDataValue& value) const
{
	const ibVariantSource* variant = get_cell_variant<ibVariantSource>();
	const ibMetaData* const metaData = variant->GetMetaData();
	const std::vector<ibSourceHop>& path = GetValueAsPath();
	ibWriterMemory writer;
	writer.w_u32((unsigned int)path.size());
	size_t idx = 0;
	for (const ibSourceHop& hop : path) {
		const ibValueMetaObject* const object = idx > 0 && metaData != nullptr   // head is form-local -> raw
			? metaData->FindAnyObjectByFilter(ibAppMetaId(hop.m_id)) : nullptr;
		const ibGuid guid = object != nullptr && object->IsAllowed() ? object->GetCommonGuid() : ibNullGuid;
		if (guid.isValid()) { writer.w_u8(kHopGuid); writer.w_stringZ(guid.str()); }
		else                { writer.w_u8(kHopRaw);  writer.w_s64(hop.m_id); }
		const ibValueMetaObject* const typeObject = metaData != nullptr && IsMetaValue(hop.m_type)
			? metaData->FindAnyObjectByFilter(clsid_appMetaId(hop.m_type)) : nullptr;
		const ibGuid typeGuid = typeObject != nullptr && typeObject->IsAllowed() ? typeObject->GetCommonGuid() : ibNullGuid;
		if (typeGuid.isValid()) {
			writer.w_u8(kTypeMeta);
			writer.w_u64((unsigned long long)clsid_any_of(hop.m_type));   // its kind and metaclass: the type less its metaId
			writer.w_stringZ(typeGuid.str());
		}
		else                    { writer.w_u8(kTypeRaw);  writer.w_u64((unsigned long long)hop.m_type); }
		idx++;
	}
	value = ibDataValue::Binary(writer.buffer());
	return true;
}

bool ibPropertySource::PasteNodeValue(const ibDataValue& value)
{
	const ibMemoryBuffer& data = value.AsBinary();
	if (data.GetDataLen() == 0)
		return true;
	const ibVariantSource* variant = get_cell_variant<ibVariantSource>();
	const ibMetaData* const metaData = variant->GetMetaData();
	ibSourceDescription& desc = GetValueAsSourceDesc();
	desc.ClearSource();
	ibReaderMemory reader(data);
	if (reader.elapsed() < static_cast<int>(sizeof(std::uint32_t)))
		return true;
	const unsigned int count = reader.r_u32();
	for (unsigned int i = 0; i < count; i++) {
		// A HOP HERE IS VARIABLE-LENGTH (a tag, then either a guid string or a raw id, then the same
		// again for the type), so the only honest guard is "is there anything left at all" before
		// each field-group. A blob shorter than its own count stops with the hops it really had —
		// the same rule as sourceDescription.cpp, where reading past the end was found first.
		if (reader.eof())
			break;
		ibSourceId id = ibNOT_FOUND;
		if (reader.r_u8() == kHopGuid) {
			const ibGuid guid(reader.r_stringZ());
			id = variant->GetIdByGuid(guid);   // guid -> live id (the pasted object's)
		}
		else {
			id = reader.r_s64();
		}
		ibClassId type = g_valueUndefinedCLSID;
		if (reader.eof()) {                 // id read, type missing — take the hop as typeless
			desc.AppendSource(id, type);
			break;
		}
		if (reader.r_u8() == kTypeMeta) {
			const ibClassId any = (ibClassId)reader.r_u64();   // the type less its metaId — the pasted object's goes in
			const ibGuid typeGuid(reader.r_stringZ());
			const ibValueMetaObject* const typeObject = metaData != nullptr ? metaData->FindAnyObjectByFilter(typeGuid, true) : nullptr;
			type = typeObject != nullptr && typeObject->IsAllowed()
				? make_clsid_dynamic(typeObject->GetAppMetaId(), clsid_kind(any), clsid_metaclass(any)) : g_valueUndefinedCLSID;
		}
		else {
			type = (ibClassId)reader.r_u64();
		}
		desc.AppendSource(id, type);
	}
	return true;
}

#include "backend/backend_picture.h"   // ibBackendPicture::SendPicture — a class's picture, by its id
#include "backend/objCtor.h"
#include "backend/metaCollection/partial/reference/reference.h"   // ConvertToMetaIds — a field's reference targets
#include "backend/system/value/valueTable.h"   // g_valueTableCLSID — a table's picture
#include "protocol/protocolStudio.h"     // ibProtocol::ibSchema::ibProperties — the row's keys

#include <algorithm>

namespace {

// The desktop's source window (frontend advpropSource.cpp): a type as its classes' names.
ibString MakeTypeString(const ibMetaData* metaData, const ibTypeDescription& typeDesc)
{
	ibString strDescr;
	for (const ibClassId& clsid : typeDesc.GetClsidList()) {
		const ibCtorAbstractType* const typeCtor = metaData->GetAvailableCtor(clsid);
		if (typeCtor != nullptr)
			strDescr = strDescr.IsEmpty() ? typeCtor->GetClassName() : strDescr + ibT(", ") + typeCtor->GetClassName();
	}
	return strDescr.IsEmpty() ? ibString(ibT("<empty>")) : strDescr;
}

// …one of its rows, as the attribute tree's are written (docViewFormEditAttribute.cpp): the label, the path from the
// attribute (none: not one to bind to), a reference's targets — opened as the tree opens it.
ibDataNode& AppendSource(ibDataNode& parent, const ibString& label, const std::vector<ibSourceHop>& path,
	const std::vector<ibAppMetaId>& refTypes, bool tableSection)
{
	const ibMetaId place = static_cast<ibMetaId>(parent.Children().size() + 1);
	ibDataNode& row = parent.AddChild(0, place);
	row.SetValue(ibProtocol::ibView::ibFormDesigner::Name, label);

	std::vector<ibDataValue> hops;
	for (const ibSourceHop& hop : path) {
		std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
		node->SetValue(ibProtocol::ibView::ibFormDesigner::Id, hop.m_id);
		if (hop.m_type != g_valueUndefinedCLSID)
			node->SetValue(ibProtocol::ibView::ibFormDesigner::Type, ibString::Format(ibT("%llu"), static_cast<unsigned long long>(hop.m_type)));
		hops.push_back(ibDataValue::Child(node));
	}
	row.AddField(ibProtocol::ibView::ibFormDesigner::Path, ibDataValue::Array(std::move(hops)));

	if (!refTypes.empty()) {
		std::vector<ibDataValue> ids;
		for (const ibAppMetaId& target : refTypes)
			ids.push_back(ibDataValue::Int(target));
		row.AddField(ibProtocol::ibView::ibFormDesigner::Targets, ibDataValue::Array(std::move(ids)));
		row.SetValue(ibProtocol::ibView::ibFormDesigner::HasComposition, true);
	}
	if (tableSection) {
		row.SetValue(ibProtocol::ibView::ibFormDesigner::TableSection, true);
		row.SetValue(ibProtocol::ibView::ibFormDesigner::Picture, ibBackendPicture::SendPicture(g_valueTableCLSID));   // the desktop's icon_table
	}
	return row;
}

// …a table's FIELDS under a row of it (a column's total) — the table is none to bind to, but a field of it is, to a field
// and to a column of any table alike (one value). `path` is the table's. A table with no field is not offered.
void AppendTableFields(ibDataNode& parent, const ibSourceExplorer& table, const std::vector<ibSourceHop>& path,
	const ibMetaData* metaData)
{
	ibDataNode* row = nullptr;
	for (unsigned int i = 0; i < table.GetHelperCount(); ++i) {
		const ibSourceExplorer* const field = table.GetHelper(i);
		if (field == nullptr || !field->IsField())
			continue;
		if (row == nullptr)
			row = &AppendSource(parent, table.GetSourceName(), {}, {}, true);
		std::vector<ibSourceHop> fieldPath = path;
		fieldPath.push_back({ field->GetSourceId() });
		AppendSource(*row, field->GetSourceName() + ibT(" (") + MakeTypeString(metaData, field->GetTypeDesc()) + ibT(")"),
			fieldPath, {}, false);
	}
}

// …a source's columns under a row, each with `prefix` before its id; a table section is not a column — its fields are
// (AppendTableFields) — nor is a table's field (a column's total) a column of its rows.
void AppendExplorerColumns(ibDataNode& parent, const ibSourceExplorer& explorer, const std::vector<ibSourceHop>& prefix,
	const ibMetaData* metaData)
{
	for (unsigned int i = 0; i < explorer.GetHelperCount(); ++i) {
		const ibSourceExplorer* const col = explorer.GetHelper(i);
		if (col == nullptr || (explorer.IsTableSection() && col->IsField()))
			continue;
		std::vector<ibSourceHop> childPath = prefix;
		childPath.push_back({ col->GetSourceId() });
		if (col->IsTableSection()) {
			AppendTableFields(parent, *col, childPath, metaData);
			continue;
		}
		// ⭐ A FIELD WITH FIELDS OF ITS OWN IS COMPOSITE, as an object is — a table box's current row: what is chosen is
		// under it, and it only opens, by its name, as a table's row does (Max, 2026-12-02). Said by what the node HAS,
		// not guessed from its type: a reference opens through its value, and holds no fields here.
		if (col->GetHelperCount() > 0) {
			AppendExplorerColumns(AppendSource(parent, col->GetSourceName(), {}, {}, false), *col, childPath, metaData);
			continue;
		}
		// The name, the type beside it — as an attribute's field says itself (GetProtocolValue, below).
		const ibString label = col->GetSourceName() + ibT(" (") + MakeTypeString(metaData, col->GetTypeDesc()) + ibT(")");
		AppendSource(parent, label, childPath,
			ibValueReferenceDataObject::ConvertToMetaIds(col->GetClsidList(), metaData), false);
	}
}

}

bool ibPropertySource::GetProtocolValue(ibDataNode& row, ibReader reader)
{
	const ibBackendTypeSourceFactory* const factory = get_cell_variant<ibVariantSource>()->GetSourceFactory();
	const ibPropertyObject* const owner = m_owner;   // CONST: the non-const GetMetaData wxFAILs
	const ibMetaData* const metaData = owner != nullptr ? owner->GetMetaData() : nullptr;

	if (reader == ibReader::Cell) {
		if (!ibProperty::GetProtocolValue(row, reader))
			return false;

		// …AND BESIDE THE PATH, IN THE SAME VALUE, THE TYPE IT HOLDS (SourceType) — the desktop's Type row beneath the
		// cell (ibPGDataSourceProperty: shown bound, read only): the type as the binding resolves it from its leaf, its
		// words, and whether it may be composite (Multiple — not in a table's shape). Only the protocol carries it:
		// stored, the type is the leaf's (WriteNodeValue — the path alone). Unbound — none.
		const auto held = row.FindProperty(ibProtocol::ibSchema::ibProperties::Value);
		if (held && held->Kind() == ibDataKind::Child && !IsEmptyProperty()) {
			const ibSelectorDataType shape = factory != nullptr ? factory->GetFilterDataType() : ibSelectorDataType::ibSelectorDataType_reference;
			ibDataValue typeDesc;
			ibBackendTypeDescriptionMemory::WriteNode(typeDesc, GetValueAsTypeDesc(), metaData);
			// …written where the value lies in the row: the one under the name, filled on.
			ibDataNode& sourceType = row.Child(ibProtocol::ibSchema::ibProperties::Value).Child(ibProtocol::ibSchema::ibProperties::SourceType);
			sourceType.SetProperty(ibProtocol::ibSchema::ibProperties::Value, typeDesc);
			sourceType.SetValue(ibProtocol::ibSchema::ibProperties::Presentation,
				ibVariant(get_cell_variant<ibVariantSource>()->CloneSourceAttribute()).GetString());
			sourceType.SetValue(ibProtocol::ibSchema::ibProperties::Multiple, shape != ibSelectorDataType::ibSelectorDataType_table);

			// …and the classes the desktop's Type row offered (GetTypesByFilter by the control's shape, with what it
			// holds), in that order (Classes — Type, Name, Picture), as the application names them: the client has none
			// to name a type by, and the Type row and its window read them so.
			std::vector<ibClassId> offered;
			ibBackendTypeApplicationFactory::GetTypesByFilter(shape, metaData, offered);
			for (const ibClassId& clsid : GetValueAsTypeDesc().GetClsidList()) {
				if (std::find(offered.begin(), offered.end(), clsid) == offered.end())
					offered.push_back(clsid);
			}
			ibDataNode& named = row.Child(ibProtocol::ibSchema::ibProperties::Classes);
			for (const ibClassId& clsid : offered) {
				const ibCtorAbstractType* const ctor = metaData != nullptr
					? metaData->GetAvailableCtor(clsid) : ibValue::GetAvailableCtor(clsid);
				if (ctor == nullptr)
					continue;
				const ibMetaId place = static_cast<ibMetaId>(named.Children().size() + 1);
				ibDataNode& entry = named.AddChild(0, place);
				entry.SetValue(ibProtocol::ibSchema::ibProperties::Type, ibString::Format(ibT("%llu"), static_cast<unsigned long long>(clsid)));
				entry.SetValue(ibProtocol::ibSchema::ibProperties::Name, ctor->GetClassName());
				entry.SetValue(ibProtocol::ibSchema::ibProperties::Picture, ibBackendPicture::SendPicture(clsid));
			}
		}

		// What the desktop's source window filtered its tree by (the owner's GetFilterSourceDataType): a table, a column
		// of the table its table box is bound to, or an attribute.
		if (factory != nullptr)
			row.SetValue(ibProtocol::ibSchema::ibProperties::SourceDataType, static_cast<std::int32_t>(factory->GetFilterSourceDataType()));
		return true;
	}

	// ITS EDITOR — ITS WINDOW'S TREE (Sources), the desktop's window's (ProcessAttribute, ProcessTableColumn), written as
	// the attribute tree's rows: the roots and the rows under them; a reference's, asked as the tree opens it
	// (Composition). Asked as the window opens, not with the row: every bindable control's row carried the whole of it.
	if (factory == nullptr || metaData == nullptr)
		return false;
	ibDataNode& sources = row.Child(ibProtocol::ibSchema::ibProperties::Sources);
	const ibSourceDataType filter = factory->GetFilterSourceDataType();
	const std::vector<ibBackendSourceHolder*> holders = GetSourceList();
	if (filter != ibSourceDataType::ibSourceDataType_tableColumn) {
		// Each form attribute is the gate: path[0] = its id, then the binding walks its type. A table box — its table
		// sections; a field — its fields, a reference's opened as the tree opens it.
		const bool tableBox = filter == ibSourceDataType::ibSourceDataType_table;
		for (ibBackendSourceHolder* holder : holders) {
			if (holder == nullptr)
				continue;
			const std::vector<ibSourceHop> basePrefix{ { holder->GetId() } };
			const ibSourceDataObject* const attrSource = holder->GetSourceValue();
			const ibSourceExplorer* const explorer = attrSource != nullptr ? attrSource->GetSourceExplorer() : nullptr;
			// The holder itself is chosen as a table box takes a list whole; a field takes no table whole — a table on the
			// form is offered to it only to walk through (ibValueForm::GetSourceList): the root then only opens.
			const bool isTable = holder->GetSourceDataType() == ibSourceDataType::ibSourceDataType_table;
			const bool chosen = tableBox || !isTable;
			const ibString rootLabel = holder->GetName() + ibT(" (") + MakeTypeString(metaData, holder->GetTypeDesc()) + ibT(")");
			ibDataNode& root = AppendSource(sources, rootLabel, chosen ? basePrefix : std::vector<ibSourceHop>{}, {}, isTable);
			if (explorer == nullptr)
				continue;   // a primitive — a leaf
			// A field — its fields, a table's under a row of it, a row only opened as a row (AppendExplorerColumns, the one
			// walk a column's window takes too). The row says the field by its NAME, the type beside it — a path is chosen
			// by names (Max, 2026-11-02: a synonym says nothing there); what is chosen is its path, never its label.
			if (!tableBox) {
				AppendExplorerColumns(root, *explorer, basePrefix, metaData);
				continue;
			}
			// A table box — only table sections.
			for (unsigned int i = 0; i < explorer->GetHelperCount(); ++i) {
				const ibSourceExplorer* const col = explorer->GetHelper(i);
				if (col == nullptr || !col->IsTableSection())
					continue;
				std::vector<ibSourceHop> childPath = basePrefix;
				childPath.push_back({ col->GetSourceId() });
				AppendSource(root, col->GetSourceName(), childPath, {}, true);
			}
		}
	}
	else {
		// A column: the table its box is bound to (its columns, row-relative) and each object above it (its fields,
		// constant per row); the table and the object themselves are not columns — no path.
		const ibBackendTypeSourceFactory* const parent =
			dynamic_cast<const ibBackendTypeSourceFactory*>(factory->GetSourceObject());
		const std::vector<ibSourceHop> parentPath = parent != nullptr ? parent->GetSourceDesc().GetPath() : std::vector<ibSourceHop>{};
		const ibSourceId boundHead = parent != nullptr ? parent->GetSourceDesc().GetFirst() : ibNOT_FOUND;

		// The bound table may be a nested table section — not a form attribute: walked down from its head.
		if (parentPath.size() >= 2) {
			ibBackendSourceHolder* const headHolder = factory->FindSourceHolder(boundHead);
			const ibSourceDataObject* const headSrc = headHolder != nullptr ? headHolder->GetSourceValue() : nullptr;
			std::vector<ibValue> held;   // what the walk stepped through, alive while its level is read
			const ibSourceExplorer* boundNode = headSrc != nullptr ? headSrc->WalkColumns(parentPath, 1, held) : nullptr;
			if (boundNode != nullptr)
				AppendExplorerColumns(AppendSource(sources, boundNode->GetSourceName(), {}, {}, true), *boundNode, parentPath, metaData);
		}

		std::vector<ibSourceId> seenRoots;   // GetSourceList is queried under two filters — a root once
		for (ibBackendSourceHolder* holder : holders) {
			if (holder == nullptr || std::find(seenRoots.begin(), seenRoots.end(), holder->GetId()) != seenRoots.end())
				continue;
			seenRoots.push_back(holder->GetId());
			const ibSourceDataObject* const source = holder->GetSourceValue();
			if (source != nullptr && source == factory->GetSourceObject())
				continue;   // its own table box: the row it stands on is the bound table's above, not a current row read from each
			if (source == nullptr) {
				// A primitive attribute: its whole value, constant per row — a leaf.
				AppendSource(sources, holder->GetName(), { { holder->GetId() } }, {}, false);
				continue;
			}
			const ibSourceExplorer* const explorer = source->GetSourceExplorer();
			if (explorer == nullptr)
				continue;
			// A TABLE OF ROWS is what its source's root says it is (a list, a value table): the bound one; any other — not
			// this column's. Nor its head when the bound table is nested in it (a list's filter): that one was offered above,
			// and the head's own columns are not its rows. A table on the FORM is a table too, but its rows are no fields of
			// it — its current row is, walked as an object's fields are (below).
			if (explorer->IsTableSection()) {
				if ((boundHead != ibNOT_FOUND && holder->GetId() != boundHead) || parentPath.size() >= 2)
					continue;
				AppendExplorerColumns(AppendSource(sources, holder->GetName(), {}, {}, true), *explorer, parentPath, metaData);
			}
			else {
				AppendExplorerColumns(AppendSource(sources, holder->GetName(), {}, {}, false), *explorer,
					std::vector<ibSourceHop>{ { holder->GetId() } }, metaData);
			}
		}
	}
	return true;
}
