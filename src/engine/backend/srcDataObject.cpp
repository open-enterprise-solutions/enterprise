////////////////////////////////////////////////////////////////////////////
//	Description : ibSourceDataObject self-description + path walk (extracted from commonObject.cpp)
////////////////////////////////////////////////////////////////////////////

#include "srcDataObject.h"

// 🛑⭐⭐ A SOURCE SAYS ITS OWN FIELDS, AND NO METAOBJECT IS ASKED IN ITS PLACE (Max, 2026-12-14). A form need not stand
// on the metadata at all, and one that does not is built, bound, walked and chosen by the same code: everything that
// reads a source (the form builder, the binding tree, a path, a choice and its parameters) reads GetSourceExplorer and
// its nodes' columns. A field the source leaves out is the source's to add, as an object lists its own Ref now (#877) -
// not a lookup in the metadata beside it. Reaching for a metaobject in a reader of sources means you are doing it wrong.


bool ibSourceDataObject::IsTableSource() const
{
	// The source's OWN explorer answers it — a table source builds its root as a tabular section; a scalar
	// object / reference does not. Self-described, no clsid -> ctor registry round-trip.
	const ibSourceExplorer* explorer = GetSourceExplorer();
	return explorer != nullptr && explorer->IsTableSection();
}

// (ResolvePath — the shared deep-hop — is now an inline static in srcDataObject.h, symmetric with
//  ibBackendCommandSender::ResolveCommandPath: both walks are tiny header-only loops over a self-describing
//  value. The virtual hop inside stays a virtual call either way, so this is symmetry, not a speed change.)

// Walk a whole hop path off THIS source to the leaf value: first hop off this, deeper hops via the shared
// ResolvePath. Steps through the hop array; each step self-describes the next.
bool ibSourceDataObject::GetValueByPath(const std::vector<ibSourceHop>& path, ibValue& pvarMetaVal) const
{
	if (path.empty())
		return false;
	
	ibValue current;
	if (!GetValueBySourceHop(path.front(), current))
		return false;

	return ResolvePath(current, path, 1, pvarMetaVal);
}


// ⭐ A COLUMN THE SECTION STOOD IN HOLDS BEYOND ITS OWNER'S NODE (#785). The owner lays a section's columns out from
// its metadata; the rows of the section a walk stepped into may hold more — columns a form added to them (ibSyntheticKind::
// Added) — and the section answers for those itself, in its own explorer. Asked only on a miss, so every column the
// owner lays out is found where it always was.
static const ibSourceDataObject::ibSourceExplorer* StoodInById(const ibSourceDataObject* standing, const ibSourceId& id)
{
	const ibSourceDataObject::ibSourceExplorer* const own = standing != nullptr ? standing->GetSourceExplorer() : nullptr;
	return own != nullptr ? own->FindById(id) : nullptr;
}

static const ibSourceDataObject::ibSourceExplorer* StoodInByName(const ibSourceDataObject* standing, const ibString& name)
{
	const ibSourceDataObject::ibSourceExplorer* const own = standing != nullptr ? standing->GetSourceExplorer() : nullptr;
	return own != nullptr ? own->FindByName(name) : nullptr;
}

const ibSourceDataObject::ibSourceExplorer* ibSourceDataObject::StepInto(const ibSourceExplorer* node,
	const ibSourceHop& hop, const ibSourceDataObject*& standing, std::vector<ibValue>& held)
{
	if (node->GetHelperCount() > 0) {
		// CONTAINER node (a tabular section) — its columns are CHILDREN in the SAME explorer, and the
		// section itself is a field of its owner, so STEP INTO IT: from here its columns are ITS
		// business, and the source it yields is what the next turns ask.
		ibValue stepped;
		ibSourceDataObject* owner = node->GetOwner();
		if (owner != nullptr && owner->GetValueBySourceHop(hop, stepped)) {
			held.push_back(stepped);            // park it so the source outlives the walk
			stepped.ConvertToValue(standing);
		}
		return node;
	}

	// REFERENCE field — hop into the target. Whoever the walk is STANDING ON answers: the source it
	// stepped into (a table — its column, no row needed), else the node's owner. srcDataObject stays
	// METADATA-FREE either way — the override resolves the id and, for a composite / empty field,
	// hands back the pinned type's empty twin (CoerceHopType lives on the value side, not here).
	const ibSourceDataObject* asked = standing != nullptr ? standing : node->GetOwner();
	ibValue next;
	if (asked == nullptr || !asked->GetValueBySourceHop(hop, next))
		return nullptr;

	ibSourceDataObject* nextSrc = nullptr;
	next.ConvertToValue<ibSourceDataObject>(nextSrc);
	if (nextSrc == nullptr)
		return node;   // a PLAIN value — nothing under it, and its own node (no children) says so
	held.push_back(next);
	standing = nullptr;   // left what it stepped into, standing on what its field referenced
	return nextSrc->GetSourceExplorer();
}

// THE structure-resolve hop — the design-time twin of ResolvePath. Walks the path through the source
// EXPLORER TREE: a node with CHILDREN (a tabular SECTION) descends into them in the SAME explorer (the
// section's columns live under the section node, and StepInto asks the section stepped into for the hops after
// it); a leaf REFERENCE node hops into the referenced source's OWN explorer
// (its value is an empty-but-typed reference at design time). Collects the leaf column + dotted name.
// Gateway boolean: true iff every hop resolved. The whole `this` explorer is built ONCE and never refilled
// here, so the nested node refs stay valid across the walk; leaf = GetColumn() points into the owning
// metaobject (stable regardless).
bool ibSourceDataObject::WalkColumns(const std::vector<ibSourceHop>& path, size_t from, const ibBackendSourceColumn*& leaf,
	ibString* outText, bool* outLeafIsTable, bool* outContainerIsTable, bool* outAvailable) const
{
	leaf = nullptr;
	if (outAvailable != nullptr) *outAvailable = true;
	const ibSourceExplorer* explorer = GetSourceExplorer();
	// A reference hop's design-time value is an empty typed reference-as-source; park them so the
	// explorers they vend (which the next node aliases) outlive each step.
	std::vector<ibValue> refHolders;
	// THE SOURCE WE ARE STANDING IN, once the walk has stepped into one (a section). Its columns are asked of IT
	// from there on — the step is a real one, through the object the previous hop yielded, instead of keeping
	// the root owner and asking it for a field that belongs to somebody else's rows.
	const ibSourceDataObject* standing = nullptr;
	for (size_t i = from; i < path.size(); ++i) {
		if (explorer == nullptr)
			return false;   // the previous hop no longer resolves
		const ibSourceExplorer* node = explorer->FindById(path[i].m_id);
		if (node == nullptr)
			node = StoodInById(standing, path[i].m_id);   // …a column the section's rows hold beyond its owner's node
		if (node == nullptr)
			return false;   // not a column at this level (a plain value has none) -> broken binding
		if (outText != nullptr) { *outText += ibT("."); *outText += node->GetSourceName(); }
		leaf = node->GetColumn();
		if (outAvailable != nullptr && leaf != nullptr && !leaf->IsAvailable()) *outAvailable = false;
		if (i + 1 >= path.size()) {
			// Leaf reached — the control-class facts: is the leaf itself a table (a tabular section drops as a
			// tablebox), and is its container a table (then the leaf is a per-row COLUMN, bindable only INTO
			// that table). The source root itself flags table (the value-table / list invariant), so one
			// IsTableSection() answers the container uniformly at root and mid-path.
			if (outLeafIsTable != nullptr) *outLeafIsTable = node->IsTableSection();
			if (outContainerIsTable != nullptr) *outContainerIsTable = explorer->IsTableSection() && !node->IsField();
			break;
		}
		explorer = StepInto(node, path[i], standing, refHolders);
	}
	return true;
}

// …AND THE LEVEL IT STANDS ON past the last hop — a section's columns (StepInto answers a section with the
// section itself), the fields of what a reference points at — kept alive in the caller's `held`.
const ibSourceDataObject::ibSourceExplorer* ibSourceDataObject::WalkColumns(const std::vector<ibSourceHop>& path,
	size_t from, std::vector<ibValue>& held) const
{
	const ibSourceExplorer* explorer = GetSourceExplorer();
	const ibSourceDataObject* standing = nullptr;
	for (size_t i = from; i < path.size() && explorer != nullptr; ++i) {
		const ibSourceExplorer* node = explorer->FindById(path[i].m_id);
		if (node == nullptr)
			node = StoodInById(standing, path[i].m_id);
		if (node == nullptr)
			return nullptr;   // the hop no longer resolves
		const ibSourceExplorer* const next = StepInto(node, path[i], standing, held);
		// …and the LAST hop's node stands when its value cannot be read here — a table's field (a column's total) a
		// form under construction has no rows to add up for: it is there all the same, and nothing unfolds from it.
		explorer = next != nullptr || i + 1 < path.size() ? next : node;
	}
	return explorer;
}

#include "backend/backend_exception.h"   // a name that names nothing raises
#include "core/stringTokenizer.h"

const ibSourceDataObject::ibSourceExplorer* ibSourceDataObject::WalkColumns(const ibString& text, const ibString& walked,
	ibSourceDescription& path, std::vector<ibValue>& held) const
{
	const ibSourceExplorer* explorer = GetSourceExplorer();
	const ibSourceDataObject* standing = nullptr;
	ibString written = walked;

	ibStringTokenizer segments(text, ibT("."));
	while (segments.HasMoreTokens()) {

		const ibString segment = segments.GetNextToken();
		const ibSourceExplorer* node = explorer != nullptr ? explorer->FindByName(segment) : nullptr;
		if (node == nullptr)
			node = StoodInByName(standing, segment);

		if (node == nullptr) {
			// A MISS IS A REFUSAL WITH THE ALTERNATIVES — the caller's next move is to pick one of them, and a
			// plain value has none to pick.
			ibString offered;
			for (unsigned int index = 0; explorer != nullptr && index < explorer->GetHelperCount(); ++index) {
				if (const ibSourceExplorer* field = explorer->GetHelper(index))
					offered << (offered.IsEmpty() ? ibT("") : ibT(", ")) << field->GetSourceName();
			}
			const ibString at = !written.IsEmpty() ? written
				: explorer != nullptr ? explorer->GetSourceName() : ibString();
			if (offered.IsEmpty())
				ibBackendRuntimeException::Error(_("'%s' holds a value - nothing unfolds from it, so '%s' cannot follow"),
					at, segment);
			ibBackendRuntimeException::Error(_("'%s' has no field called '%s'. It offers: %s"), at, segment, offered);
		}

		// A REFERENCE IS STEPPED INTO BY ITS TYPE: a table has no row to answer with, and steps into its column by that
		// type alone (CoerceHopType). The path keeps the type only where it goes on through, as the picker pins the
		// branch it opened; a reference the path ends on is written as the picker leaves it.
		const ibClassId type = node->GetTypeDesc().GetFirstClsid();
		const ibSourceHop hop = { node->GetSourceId(), ::IsReference(type) ? type : g_valueUndefinedCLSID };
		path.AppendSource(hop.m_id, segments.HasMoreTokens() ? hop.m_type : g_valueUndefinedCLSID);
		written = written.IsEmpty() ? segment : written + ibT(".") + segment;
		explorer = StepInto(node, hop, standing, held);
	}
	return explorer;
}

#include "core/description/choiceLinkDescription.h"
#include "backend/backend_localization.h"

// A field this source does not answer for says nothing: no link, no narrowing, no format, items, and the
// value as it is. The object behind the source answers for its own fields.
const ibChoiceTypeLinkDescription& ibSourceDataObject::GetTypeLink(const ibSourceId& /*id*/) const
{
	static const ibChoiceTypeLinkDescription s_none;
	return s_none;
}

const ibChoiceParameterLinksDescription& ibSourceDataObject::GetChoiceParameterLinks(const ibSourceId& /*id*/) const
{
	static const ibChoiceParameterLinksDescription s_none;
	return s_none;
}

const ibChoiceParametersDescription& ibSourceDataObject::GetChoiceParameters(const ibSourceId& /*id*/) const
{
	static const ibChoiceParametersDescription s_none;
	return s_none;
}

const ibTranslateString& ibSourceDataObject::GetFormat(const ibSourceId& /*id*/) const
{
	static const ibTranslateString s_none;
	return s_none;
}

ibString ibSourceDataObject::GetMask(const ibSourceId& /*id*/) const
{
	return ibString();
}

ibSelectMode ibSourceDataObject::GetSelectMode(const ibSourceId& /*id*/) const
{
	return ibSelectMode::ibSelectMode_Items;
}

ibAppMetaId ibSourceDataObject::GetChoiceForm(const ibSourceId& /*id*/) const
{
	return ibAppMetaId();   // none — the chosen type's own choice form opens
}

ibValue ibSourceDataObject::AdjustValue(const ibSourceId& /*id*/, const ibValue& value) const
{
	return value;
}

#include "backend/choiceHolder.h"   // ibChoiceHolder — what GetChoiceHolder hands out, a table among its shapes

ibChoiceHolder ibSourceDataObject::GetChoiceHolderByPath(const ibSourceDescription& path)
{
	ibChoiceHolder holder(this);
	holder.m_path = path;   // where the field itself stands: its neighbours are told from it by this
	if (path.GetHopCount() < 2)
		return holder;

	std::vector<ibSourceHop> above = path.GetPath();
	above.pop_back();   // every hop but the leaf
	ibValue level;
	ibTabularDataObject* table = nullptr;
	ibSourceDataObject* standing = nullptr;
	if (!GetValueByPath(above, level))
		return holder;
	if (level.ConvertToValue(table))
		holder.m_table = table;   // a column of a table: its row is the caller's to name, and this source the header above it
	else if (level.ConvertToValue(standing))
		holder.m_source = standing;
	else
		return holder;
	holder.m_held = level;   // a source made on the way lives as long as the holder
	return holder;
}

#include "backend/choiceLinkResolver.h"   // IsLinked — the rule a linked field is judged by

// The fields the explorer lists, each judged by what this source says governs it. A table node is not a
// field: its rows are the table's to answer.
std::vector<ibSourceId> ibSourceDataObject::GetLinked(const ibSourceId& edited) const
{
	std::vector<ibSourceId> linked;
	const ibSourceExplorer* fields = GetSourceExplorer();
	if (fields == nullptr)
		return linked;
	const ibSourceDescription changed(edited);
	for (unsigned int idx = 0; idx < fields->GetHelperCount(); ++idx) {
		const ibSourceExplorer* node = fields->GetHelper(idx);
		if (node == nullptr || node->IsTableSection())
			continue;
		const ibSourceId field = node->GetSourceId();
		if (field != edited && ibChoiceLinkResolver::IsLinked(GetTypeLink(field), GetChoiceParameterLinks(field), changed))
			linked.push_back(field);
	}
	return linked;
}

#include "backend/metaCollection/genericData.h"   // GenericData is a CompositeData — what the default below hands back

const ibValueMetaObjectCompositeData* ibSourceDataObject::GetSourceMetaObject() const
{
	return GetSourceGenericObject();
}
