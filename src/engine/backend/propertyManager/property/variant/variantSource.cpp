#include "variantSource.h"
#include "backend/metaData.h"
#include "backend/metaCollection/partial/commonObject.h"        // ibValueMetaObjectCompositeData
#include "backend/metaCollection/attribute/metaAttributeObject.h" // ibValueMetaObjectAttributeBase
#include "backend/objCtor.h"                                       // ibCtorMetaValueType (DoRefreshTypeDesc tabular-section check)

// Defined further down; forward-declared so the type refresh (above them) can use it.
static const ibValueMetaObject* ResolveGateMeta(const ibBackendTypeSourceFactory* owner, const ibSourceDescription& srcDesc);

////////////////////////////////////////////////////////////////////////////

void ibVariantAttributeSource::DoSetFromMetaId(const ibAppMetaId& id)
{
	// The binding head is a FORM attribute (the gate): its Type IS the attribute's own Type, not a metadata
	// field lookup. A whole-attribute binding's leaf id equals the attribute id (a form-local id). A deeper
	// leaf falls through to the base as a SEED; the source-type getter (GetSourceTypeDesc -> RefreshTypeFromSource)
	// re-resolves the leaf type through the explorer, so the seed is corrected on read. The holder is asked through the
	// gate a whole binding passes (WalkSource): a table the control takes none of whole seeds nothing — a field bound to
	// a table box whole said "<not selected>" and kept the table's type (2026-12-02).
	if (m_ownerSrcProperty != nullptr && id != ibNOT_FOUND) {
		if (const ibBackendSourceColumn* whole = m_ownerSrcProperty->WalkSource(ibSourceDescription(id))) {
			m_typeDesc = whole->GetTypeDesc();
			return;
		}
	}

	ibVariantAttribute::DoSetFromMetaId(id);
}

void ibVariantAttributeSource::DoRefreshTypeDesc()
{
	if (m_ownerSrcProperty != nullptr) {

		const ibMetaData* metaData = m_ownerSrcProperty->GetMetaData();
		ibASSERT(metaData);

		// Validate tabular-section types against the binding's GATE metaobject: the START attribute's
		// type (from the control's own source path) walked to the table — NOT a single runtime source
		// object (null at studio, blind to custom object attributes). On copy / section deletion the
		// gate no longer owns the stale section → it is cleared. Gate unknown → keep (can't validate).
		const ibValueMetaObject* gateMeta = ResolveGateMeta(m_ownerSrcProperty, m_ownerSrcProperty->GetSourceDesc());

		std::set<ibClassId> clear_list;
		if (gateMeta != nullptr) {
			for (auto clsid : m_typeDesc.GetClsidList()) {
				if (!::IsTabularSection(clsid))
					continue;   // the kind off the id first: only a tabular section is looked up
				const ibCtorMetaValueType* typeCtor = metaData->GetTypeCtor(clsid);
				if (typeCtor != nullptr) {
					const ibValueMetaObject* metaTable = typeCtor->GetMetaObject();
					if (metaTable == nullptr || metaTable->GetParent() != gateMeta)
						clear_list.insert(clsid);
				}
			}
		}

		for (auto clsid : clear_list) { m_typeDesc.ClearMetaType(clsid); }
		if (!m_typeDesc.IsOk()) SetDefaultMetaType();
	}

	ibVariantAttribute::DoRefreshTypeDesc();
}

////////////////////////////////////////////////////////////////////////////

// Resolve a column id / guid APPLICATION-WIDE through the metadata's own recursive search
// (use_child_filter = true) — a dotted reference path's leaf (and its intermediate
// references) live in OTHER metaobjects, so a source-scoped lookup would miss them and
// the binding would read back as "<not selected>".
template <typename TKey>
static const ibValueMetaObject* ResolveMetaWide(const ibBackendTypeSourceFactory* owner, const TKey& key)
{
	const ibMetaData* metaData = owner != nullptr ? owner->GetMetaData() : nullptr;
	return metaData != nullptr ? metaData->FindAnyObjectByFilter(key, true) : nullptr;
}

// Each binding starts at a form ATTRIBUTE (the GATE), then resolves its deeper
// hops in the metadata. The canonical split: path[0] is gated to the FORM's own
// attribute table (a form-local id — scoped so a COPIED form binds its OWN
// attribute, never application-wide); path[i>0] are real application field / reference
// metaIds resolved APPLICATION-WIDE. The ids are application-unique and stored copy-aware
// (copy-guids), so a metaobject COPY remaps the deeper hops here WITHOUT relying
// on the attribute's stored Type (which a copy does not remap).

// The binding's GATE metaobject = the START attribute's TYPE metaobject (the object whose tabular
// sections a section-binding references). Used to validate section types per BINDING attribute
// (main OR custom object) rather than a single runtime source object — and it resolves at studio
// (no runtime source) since it comes from the attribute's Type, not a live object.
static const ibValueMetaObject* ResolveGateMeta(const ibBackendTypeSourceFactory* owner,
	const ibSourceDescription& srcDesc)
{
	if (owner == nullptr || !srcDesc.IsOk()) return nullptr;
	// FAMILY-BLIND gate: the head attribute's LIVE source value hands out its metaobject directly —
	// a metaobject source (catalog / document list) yields its composite, a queryable dynamic list
	// yields null (no metaobject → no tabular section to validate). Replaces the old
	// clsid → GetTypeCtor → ConvertToMetaValue gate, which assumed every source IS a metaobject.
	ibBackendSourceHolder* holder = owner->FindSourceHolder(srcDesc.GetFirst());
	const ibSourceDataObject* source = holder != nullptr ? holder->GetSourceValue() : nullptr;
	return source != nullptr ? source->GetSourceMetaObject() : nullptr;
}

// The dot-walk lives on the OWNER factory (ibBackendTypeSourceFactory::WalkSource) — it owns the
// source list + metadata. These accessors just hand it the source-id path.

ibString ibVariantSource::GetString() const
{
	bool valid = false;
	ibString text;
	if (m_ownerProperty != nullptr)
		m_ownerProperty->WalkSource(m_sourceDesc, &valid, &text);
	return valid ? text : ibString(_("<not selected>"));
}

////////////////////////////////////////////////////////////////////////////

ibSourceId ibVariantSource::GetIdByGuid(const ibGuid& guid) const
{
	if (!guid.isValid()) return ibNOT_FOUND;
	const ibValueMetaObject* metaObject = ResolveMetaWide(m_ownerProperty, guid);
	return metaObject != nullptr && metaObject->IsAllowed() ? metaObject->GetAppMetaId() : ibNOT_FOUND;
}

ibGuid ibVariantSource::GetGuidById(const ibMetaId& id) const
{
	if (id == ibNOT_FOUND) return ibNullGuid;
	const ibValueMetaObject* metaObject = ResolveMetaWide(m_ownerProperty, id);
	// GetCommonGuid auto-selects the right guid: the copy-guid while the metaobject is in copy mode, its plain guid
	// otherwise — so a hop keyed on it round-trips on a normal reopen and re-homes to the copy after a paste.
	return metaObject != nullptr && metaObject->IsAllowed() ? metaObject->GetCommonGuid() : ibNullGuid;
}

////////////////////////////////////////////////////////////////////////////

bool ibVariantSource::IsEmptySource() const
{
	bool valid = false;
	if (m_ownerProperty != nullptr)
		m_ownerProperty->WalkSource(m_sourceDesc, &valid, nullptr);
	return !valid;
}

// The same walk the dot makes (WalkSource: the head gates to the form's attribute, the hops walk its explorer),
// asked the one question more it answers on the way.
bool ibVariantSource::IsSourceAvailable() const
{
	const std::vector<ibSourceHop>& path = m_sourceDesc.GetPath();
	if (m_ownerProperty == nullptr || path.size() < 2)
		return true;
	ibBackendSourceHolder* holder = m_ownerProperty->FindSourceHolder(m_sourceDesc.GetFirst());
	const ibSourceDataObject* source = holder != nullptr ? holder->GetSourceValue() : nullptr;
	const ibBackendSourceColumn* leaf = nullptr;
	bool available = true;
	return source == nullptr || !source->WalkColumns(path, 1, leaf, nullptr, nullptr, nullptr, &available) || available;
}

////////////////////////////////////////////////////////////////////////////

void ibVariantSource::RefreshTypeFromSource() const
{
	// Type FOLLOWS the source through the explorer walk (metadata-agnostic). WalkSource gates path[0] to the
	// holder and walks the explorer to the leaf column, whose GetTypeDesc() is authoritative — so a value-table
	// / dynamic-list column (no metaobject) gets its REAL type, never an application-wide FindAnyObjectByFilter
	// collision. A whole-attribute binding (path size 1) is its own leaf — the gate attribute, its OWN Type.
	// No leaf — a path that no longer resolves → seeded from the gate attribute (SetFromMetaDesc(path[0]) resolves
	// it in DoSetFromMetaId); an empty path clears the helper.
	const ibBackendSourceColumn* leaf = m_ownerProperty != nullptr
		? m_ownerProperty->WalkSource(m_sourceDesc) : nullptr;
	if (leaf != nullptr) {
		m_attributeSource->SetFromTypeDesc(leaf->GetTypeDesc());
		return;
	}
	// ⭐ …AND A NODE NO COLUMN STANDS BEHIND IS ITS OWN LEAF — a tabular section, a list's filter (AppendTable), a column's
	// total (AppendField): it says its type itself, so it is asked of the node the same walk stands on. Unasked, it was
	// typed as the attribute it was reached from — a list's sort shown as a DynamicList (2026-11-30), a total as the
	// ValueTable it adds up (2026-12-01).
	const std::vector<ibSourceHop>& path = m_sourceDesc.GetPath();
	ibBackendSourceHolder* holder = m_ownerProperty != nullptr && path.size() > 1
		? m_ownerProperty->FindSourceHolder(m_sourceDesc.GetFirst()) : nullptr;
	const ibSourceDataObject* source = holder != nullptr ? holder->GetSourceValue() : nullptr;
	std::vector<ibValue> held;
	const ibSourceDataObject::ibSourceExplorer* node = source != nullptr ? source->WalkColumns(path, 1, held) : nullptr;
	if (node != nullptr)
		m_attributeSource->SetFromTypeDesc(node->GetTypeDesc());
	else
		m_attributeSource->SetFromMetaDesc(m_sourceDesc.GetFirst());
}

void ibVariantSource::SetSource(const ibSourceId& id, bool fillTypeDesc)
{
	// Selecting a direct source resets the path to a single leaf.
	if (id != ibNOT_FOUND)
		m_sourceDesc.SetDefaultSource(id);
	else
		m_sourceDesc.ClearSource();

	if (fillTypeDesc)
		RefreshTypeFromSource();
}

////////////////////////////////////////////////////////////////////////////

void ibVariantSource::SetSourceGuid(const ibGuid& guid, bool fillTypeDesc)
{
	SetSource(GetIdByGuid(guid), fillTypeDesc);
}

////////////////////////////////////////////////////////////////////////////

void ibVariantSource::SetSourceTypeDesc(const ibTypeDescription& td)
{
	ResetSource();
	m_attributeSource->SetFromTypeDesc(td);
}

ibTypeDescription& ibVariantSource::GetSourceTypeDesc(bool fillTypeDesc) const
{
	// Refresh INSIDE the getter (mirrors ibVariantAttribute::GetTypeDesc -> DoRefreshTypeDesc): the leaf's
	// type can change in place (a value-table column retyped keeps the same leaf id), so re-resolve through the
	// source explorer on every access. This variant HOLDS the path (m_sourceDesc), so the resolution is correct
	// for the control's own variant AND a picker temp/clone (each carries its own path). WalkSource on a small
	// RAM source is cheap; correctness over the micro-optimisation.
	if (fillTypeDesc)
		RefreshTypeFromSource();
	return m_attributeSource->GetTypeDesc();
}

////////////////////////////////////////////////////////////////////////////

void ibVariantSource::ResetSource()
{
	m_attributeSource->SetFromMetaDesc(ibNOT_FOUND);
	m_sourceDesc.ClearSource();
}

////////////////////////////////////////////////////////////////////////////

bool ibVariantSource::IsPropAllowed() const
{
	// The Type is editable ONLY while NO source is chosen — asked through the SAME source-backend dot
	// (WalkSource) the rest of this variant resolves through. Richer than a raw leaf peek: it also
	// reports a leaf that no longer resolves (a DELETED source) as empty, so the Type frees up again.
	// A resolvable source locks the Type selector (RefreshChildren sets ReadOnly = !IsPropAllowed).
	return IsEmptySource();
}