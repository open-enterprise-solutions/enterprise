////////////////////////////////////////////////////////////////////////////
//	Description : ibDbTableProvider — the BIG DB provider's implementation: the
//	              real-table read / cached / aggregate / write engine, the name-
//	              substitution lowering (ibMetaIRBuilder -> physical L2-1 ibQueryIR),
//	              and the static GET / WRITE value templates (GetValueAttribute /
//	              SetValueAttribute). The ONLY place L2-1 and the attribute field-
//	              machinery meet for a physical table. Split out of queryProvider.cpp
//	              (which keeps the composer / computed provider / result sources).
//	              See docs/private/query-language-arc.md §18, §22.
////////////////////////////////////////////////////////////////////////////

#include "dbTableProvider.h"                // ibDbTableProvider + ibRenderedPageCache (+ queryProvider.h / databaseQueryBuilder.h / metaAttributeObject.h)
#include "backend/query/provider/queryComposer.h" // ibQueryComposer::FinishLevels / OverComposite — the server's tree ends as ours does
#include "backend/query/provider/queryProviderInternal.h" // AggSlotId — where a figure lands on a node, as the folds in memory write it
#include "backend/query/provider/composedQueryable.h" // ibComposedQueryable — its relation is written here
#include "backend/query/queryable.h"        // ibAliasColumn — a CAST's narrowed field answers as the field it stands for
#include "backend/query/queryLowering.h"    // CastTarget / WalkEnters — a walk a CAST narrowed, read where the walk is written
#include "backend/query/dataQueryBuilder.h" // ibDataQueryBuilder::EffectiveSort / ibDataQueryResult / ibReadPageRequest / ibDataQuerySpec / ibDotWalkColumn
#include "backend/query/resultSource.h"     // ibDataResultSource — the selection backing ibDbResultSource derives
#include "backend/query/columnLayout.h"     // the column-layout tier: DescribeColumnLayout
#include "backend/query/tempColumn.h"       // ibTempColumn — a CASE's composite, of the types its arms give (ExprSpreadColumn)
#include "backend/query/provider/database/columnCodec.h" // ibColumnCodec (value codec) + HasReference; BindWriteValue is defined here
#include "backend/query/provider/database/columnSpread.h" // ibColumnSpread::TagForValue — which of a tagged column's fields a value fills
#include "backend/query/provider/database/tempTableManager.h" // ibTempTableManager — the copies a composite holds, complete where the exported composite is compiled
#include "backend/query/queryProfiler.h"    // ibQueryProfiler::AddPlanStep — a page of groups read off the table they point into
#include "backend/query/queryException.h"   // ibBackendQueryException — L3-L5 varieties (it used to arrive through the DB header)
#include "backend/query/queryHierarchy.h"   // ibQueryHierarchyScope — «in hierarchy» read here where the server cannot walk it
#include "backend/databaseLayer/connectionScope.h"   // ibConnectionScope — a read's holder asked what its driver can do
#include "backend/appData.h"                         // db_query — the driver in hand, where no read's holder is
#include "backend/session/sessionException.h"        // ibBackendSessionException — no base open to read
#include "backend/lock/lockManager.h"                // ExecuteLock — the base's lock manager holds a LOCK's keys
#include "backend/lock/lockException.h"              // ibBackendLockException — no lock manager to hold them

#include "backend/databaseLayer/databaseLayer.h"
#include "backend/databaseLayer/databaseLayerException.h"   // ibBackendDatabaseException — a LOCK with no transaction to hold it
#include "backend/valueInfo.h"                                    // ibReference (physical reference blob, GetQueryTableId source)
#include "core/fnumber.h"                                      // ibNumber — the _RTRef type (clsid) keyset tiebreak const
#include "backend/metaData.h"                                     // ibMetaData (threaded through reads/writes)
#include "backend/objCtor.h"                                      // ibCtorMetaValueType::GetQueryable — reference-target resolution (clsid -> ctor -> queryable, no cast)
#include "backend/system/value/valueType.h"                      // ibValueTypeDescription::AdjustValue — a value of a column's type
#include "backend/system/value/valueGuid.h"                      // ibValueGuid — a raw row key reads back AS a guid
#include "backend/metaCollection/partial/reference/reference.h"  // ibValueReferenceDataObject::ReadBatch — this base's references, read once the rows are in
#include "backend/metaCollection/genericData.h"                  // ResolveQueryConstant + ibRefMember — a table's constants and its empty reference
#include "backend/query/queryableFactory.h"                      // GetSourceFactory / ReferenceTargetsOf — declared for the query engine, answered here
#include "backend/metaCollection/metaGroups.h"                   // ibMetaGroupOrder — an application's sources in the order it is read

#include <deque>          // ibDbResultSource — the field names it has found, where they stay put
#include <map>            // dot-walk join dedup
#include <set>            // a held write's keys, one each (ibHoldWrite)
#include <unordered_map>  // ROLLUP node index — keyed by the group values themselves
#include <unordered_set>  // ibArrivedReferences — one entry per reference object; an id bound once (DecomposeIn)
#include <string>         // …keyed by its bytes
#include <vector>
#include <algorithm>    // std::find / std::remove — column-list housekeeping; std::stable_sort / std::any_of — an application's sources in order (the ROLLUP rows are no longer sorted here: the server orders them)
#include <stdexcept>    // std::logic_error — a walk that did not resolve its join
#include <optional>     // a page of groups read off its target, where it is one (GroupsOfTarget)
#include <functional>   // std::function — the recursive dot-walk predicate-tree lowering in BuildPageIR
#include <cstring>      // memcmp — two references agree on their table, byte for byte (DecomposeIn)

// ==========================================================================
// Name-substitution primitives (ibMetaIRBuilder) — query-native conditions /
// sorts (columns) -> physical query IR. Emits IR, not SQL text; the dialect fork
// and manual binding are gone. See docs/private/query-language-arc.md §18.
// ==========================================================================

namespace {

// First physical SQL field of a query COLUMN, derived from (physical name, type) —
// the L3 lowering of queryColumn.h, independent of any concrete metaobject attribute
// (an L3 source may be a temp table whose columns are not attributes). It probes the
// primitive types in the SAME FIXED ORDER as GetSQLFieldData (B, N, D, S, E, then
// Reference), so for an attribute column the result is BYTE-IDENTICAL to the former
// attribute-bound FirstSqlField it replaced — load-bearing because the keyset anchor
// must match the FIRST ORDER BY field, which BuildSortKeys emits in exactly this order
// (a composite attribute's declaration order is NOT this order). No primitive present
// => the column is a reference and yields its _RRRef (pure guid) blob.
// The column's first VALUE field — the one a scalar comparison / sort / anchor rides. It is the
// layout tier's answer verbatim: this used to walk the clsid list and spell the suffix itself, a
// second copy of the B/N/D/S/E/RRRef ordering that only agreed with the codec's bind order for as
// long as nobody edited one of the two. Ask the slot; a caller that needs to know WHAT the field is
// reads the role beside it rather than the tail of the name.
ibColumnSlot FirstValueSlotOf(const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	ibColumnSlot slot = FirstValueSlot(*col);
	if (slot.m_name.IsEmpty())
		slot.m_name = col->GetPhysicalName();   // a column that spreads to nothing IS its own field
	return slot;
}

ibString FirstSqlFieldOfColumn(const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	return FirstValueSlotOf(col).m_name;
}

// ⭐ …AND THE ONE AN EXPRESSION TAKES A VALUE OF ONE KIND FROM: that kind's field, where the column keeps one, else the
// first, as above. A composite keeps a field per kind and the first of them leads by the layout's order, not by what is
// asked: `SUM(x)` over a column of no type summed its `_B`, `Qty * Price` multiplied two of them. TYPE_EMPTY asks no kind.
ibString FirstSqlFieldOfColumn(const std::shared_ptr<const ibBackendQueryColumn>& col, ibValueTypes kind)
{
	if (kind == ibValueTypes::TYPE_BOOLEAN || kind == ibValueTypes::TYPE_NUMBER
	    || kind == ibValueTypes::TYPE_DATE || kind == ibValueTypes::TYPE_STRING) {
		const int tag = ibColumnSpread::TagForValueType(kind);
		for (const ibColumnSlot& slot : DescribeColumnLayout(*col))
			if (ibPersistedTypeTag(slot.m_role) == tag)
				return slot.m_name;
	}
	return FirstSqlFieldOfColumn(col);
}

// Whether the column's value is a REFERENCE — its identity is (guid, type), so an ordering or an
// anchor over it needs the _RTRef clsid as a tiebreak.
bool IsReferenceValued(const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	return FirstValueSlotOf(col).m_role == ibColumnRole::ReferenceId;
}

ibString RowKeyField(const std::shared_ptr<const ibBackendQueryable>& queryable)
{
	std::shared_ptr<const ibBackendQueryColumn> key = RowKeyColumn(queryable);
	return key == nullptr ? ibString() : FirstSqlFieldOfColumn(key);
}

// ⭐⭐ A VALUE COMPARED AGAINST A COLUMN IS SPELLED IN THAT COLUMN'S FORM.
//
// A guid reaches this layer as TEXT — that is how a script writes it and how the runtime carries it
// — while the column stores sixteen bytes. Handed over as text it would compare 36 characters
// against a binary key and match NOTHING: not an error, not an empty result with a reason, just a
// row that is there and is never found. So the const is built FOR THE COLUMN, in one helper every
// comparison goes through, rather than at each site remembering which columns are keys.
//
// The reference twin of this is ReferenceKeyBlob further down; both produce the same storage byte
// order, which is what makes `uuid = <ref>_RRRef` a real binary compare.
// Encode a REFERENCE value into its physical _RRRef blob for a keyset compare — SELF-CONTAINED, no metadata:
// the target metaId is the clsid BODY (dynamic reference clsid = kind|metaId), the guid comes off the value's
// own reference object, laid out + byte-swapped EXACTLY as the stored _RRRef (mirrors BuildParentRefPredicate).
// So `_RRRef OP <blob>` is a real BINARY compare — same bytes the column stores, same order ORDER BY _RRRef
// sorts. Returns nullptr when v is not a reference (a scalar rides inline).
ibQueryExprPtr ReferenceKeyBlob(const ibValue& v)
{
	ibValueReferenceDataObject* refObj = nullptr;
	if (!v.ConvertToValue(refObj) || refObj == nullptr)
		return nullptr;
	// The _RRRef blob is the PURE guid (type is the _RTRef column, compared separately if a query needs it —
	// but a globally-unique guid identifies the object on its own). Write the guid in the field-normalized
	// storage byte order so `_RRRef OP blob` agrees byte-for-byte with the server's ORDER BY _RRRef.
	ibReference ref{ ibGuidImpl{} };
	const auto& be = refObj->GetGuid().GetGuid().bytes();
	auto* p = reinterpret_cast<unsigned char*>(&ref.m_guid);
	p[0] = be[3]; p[1] = be[2]; p[2] = be[1]; p[3] = be[0];
	p[4] = be[5]; p[5] = be[4];
	p[6] = be[7]; p[7] = be[6];
	for (int i = 8; i < 16; ++i) p[i] = be[i];
	return ibConstBlob(&ref, sizeof(ibReference));
}

// ⭐ DOES THIS COLUMN HOLD SIXTEEN BYTES OF IDENTITY? A raw key / reference column says so by its
// declared RawType; a metadata REFERENCE ATTRIBUTE says so by its first value slot being the
// reference id - and both are then compared as bytes, never as text.
//
// The attribute case matters since a reference object is identified BY ITS REFERENCE rather than
// by a row-key scaffold beside it: the key lookup then names an attribute here, and answering it
// with the guid's text compared 36 characters against a sixteen-byte field - no error, no empty
// result with a reason, just a row that is there and is never found.
//
// ⚠ A FACT ABOUT THE COLUMN, asked once for however many values are spelled for it: it lays the column
// out to find its first value slot, and a list of five hundred keys asked it five hundred times — a
// statement's worth of layouts built and formatted per batch of references (2026-09-12, Debug).
bool ColumnHoldsIdentity(const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	if (col == nullptr)
		return false;
	const ibBackendColumnRawDB* const rawCol = col->AsRawColumn();   // asked of the column — see queryColumn.h
	return rawCol != nullptr
		? (rawCol->GetRawType() == ibBackendColumnRawDB::RawType::Guid
			|| rawCol->GetRawType() == ibBackendColumnRawDB::RawType::Reference)
		: IsReferenceValued(col);
}

// A value spelled as the sixteen bytes a column of identity holds. It may arrive either way: a
// reference (a script wrote `WHERE Section.Ref = doc`) or a guid handed round on its own; both spell
// the same key.
ibQueryExprPtr IdentityConst(const ibValue& v)
{
	if (ibQueryExprPtr fromReference = ReferenceKeyBlob(v))
		return fromReference;

	const ibReference key{ GuidOf(v) };
	return ibConstBlob(&key, sizeof(ibReference));
}

ibQueryExprPtr ColumnConst(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibValue& v)
{
	return ColumnHoldsIdentity(col) ? IdentityConst(v) : ibConst(v);
}

// The dot-walk self-reference field — the Reference-typed (_RRRef pure guid blob) physical field
// of a queryable's reference key (its data-reference, vended through GetPrimaryKeyColumns). A
// dot-walk binds source.<ref>_RRRef = target.<this>_RRRef, byte-identical. Empty when the source is
// not a reference target (register / constant). Replaces GetReferenceKeyColumn — same type-specific
// field search, now off the one key authority.
ibString ReferenceFieldOf(const std::shared_ptr<const ibBackendQueryColumn>& refKeyColumn)
{
	// The reference's _RRRef field = the ReferenceId slot in the column's physical layout.
	for (const ibColumnSlot& slot : DescribeColumnLayout(*refKeyColumn))
		if (slot.m_role == ibColumnRole::ReferenceId)
			return slot.m_name;
	return ibString();
}

// ⭐ …AND THE FIELD A WALK LEAVES A COLUMN BY: its reference key where the column keeps one beside its other fields, and
// its one field where that field is the key whole — a section's `Ref`, a raw reference, has no slot of the key's role.
// Never the first value field of a column of several kinds: one that holds a date or a number beside its references
// leads with that field, and the walk joined the target on the date (#904).
ibString WalkFieldOf(const std::shared_ptr<const ibBackendQueryColumn>& refColumn)
{
	const ibString key = ReferenceFieldOf(refColumn);
	return key.IsEmpty() ? FirstSqlFieldOfColumn(refColumn) : key;
}

// The self-reference _RRRef field of a dot-walk TARGET queryable — its reference key (the
// data-reference, vended as the front of GetPrimaryKeyColumns for a record) reduced to its
// Reference field. Empty when the source is not a reference target (register / constant). This is
// what GetReferenceKeyColumn used to return, now derived from the single key authority.
ibString SelfReferenceField(const std::shared_ptr<const ibBackendQueryable>& queryable)
{
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys = queryable->GetPrimaryKeyColumns();
	return keys.empty() ? ibString() : ReferenceFieldOf(keys.front());
}

// ⭐ THE PARENT COLUMN AS THE SOURCE BEING READ NAMES IT. A page carries the list's own — its main table's; a list over
// an arbitrary query reads the QUERY, whose columns are its outputs, and the table's field is not one of them (`-206
// Column unknown FLD1013_RRREF` under `FROM q_sub0`, 2026-10-28). Found by name, as the list's sort already is; a query
// that does not select it is refused in the author's words — the query is theirs, `q_sub0` is the wrapper's.
static std::shared_ptr<const ibBackendQueryColumn> HierarchyColumnOf(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                                     const std::shared_ptr<const ibBackendQueryColumn>& listed)
{
	if (listed == nullptr || queryable->ContainColumn(listed))
		return listed;
	if (const std::shared_ptr<const ibBackendQueryColumn> read = queryable->ResolveColumnByName(listed->GetName()))
		return read;
	ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
		ibString::Format(_("the list's query does not select '%s', and a hierarchical view needs it"), listed->GetName()));
}

// (The "does this column admit a reference value" check moved to the column-layout tier —
//  ibColumnCodec::HasReference, query/provider/database/columnCodec.h. Callers here use it directly.)

// (WriteFieldsOf removed — it was byte-identical to ColumnFieldNames (columnLayout.h): both are the
//  column's physical field names off the one layout authority, DescribeColumnLayout. Callers use
//  ColumnFieldNames directly so there is a single field-name path, not two.)

// ibCol with an optional table qualifier — bare when `qualifier` is empty (the
// no-join path), qualified (table.col) when a dot-walk join is present.
ibQueryExprPtr ibColQ(const ibString& qualifier, const ibString& name)
{
	return qualifier.empty() ? ibCol(name) : ibCol(qualifier, name);
}

// The tag a primitive is stored under — the PERSISTED vocabulary (ibFieldTypes), the same the codec writes. Empty for a
// type no tag is kept for.
ibFieldTypes StoredTagOf(ibClassId target)
{
	return target == g_valueBooleanCLSID ? ibFieldTypes_Boolean
	     : target == g_valueNumberCLSID  ? ibFieldTypes_Number
	     : target == g_valueDateCLSID    ? ibFieldTypes_Date
	     : target == g_valueStringCLSID  ? ibFieldTypes_String
	     : target == g_valueNullCLSID    ? ibFieldTypes_Null
	                                     : ibFieldTypes_Empty;
}

// ⭐⭐ WHICH FIELD ANSWERS "IS THIS VALUE OF TYPE T" — and it is not always the same field.
//
// A composite column stores a TAG (`_TYPE`) saying which of its admissible types the row actually
// holds, and — when that type is a reference — a `_RTRef` naming WHICH table it points at. So the
// test is written against one field or the other depending on the type ASKED ABOUT, not on the
// column: `VALUETYPE(x) = TYPE(Catalog.Goods)` is a question about `_RTRef`, and
// `VALUETYPE(x) = TYPE(Number)` is a question about `_TYPE`. Answered here, once, for both roads
// (the single-source WHERE and the co-located one), so a type test cannot come to mean two things.
//
// Returns the predicate, or NULL when the type asked about is one this column can never hold — the
// caller then answers the whole test with a constant, which is what "it is not of that type" is.
ibQueryExprPtr TypeTagTest(const std::shared_ptr<const ibBackendQueryColumn>& col, ibClassId target, const ibString& qual)
{
	if (col == nullptr || target == 0)
		return nullptr;
	const ibString base = col->GetPhysicalName();
	if (IsReference(target)) {
		// …kept by a column that holds a reference among its types, whatever its first field is: a Number-or-reference
		// spread keeps `_RTRef` beside its `_N` (asked as the layout asks it, HasReference).
		if (!ibColumnCodec::HasReference(*col))
			return nullptr;   // this column holds no reference at all — no row of it is of that type
		const ibQueryExprPtr referenceType = ibColQ(qual, base + ibFieldSuffix(ibColumnRole::ReferenceType));
		// ⭐ THE IDS A TYPE ADMITS ARE ONE RANGE (clsid.h), and the server compares it here. A barrier —
		// `TYPE(CatalogRef)`, `TYPE(AnyRef)` — runs from its own id, which no row carries, to the last its members
		// can have; a single type is a range of one, an equality. The RAM road asks the same bounds (clsid_admits).
		const ibClassId last = clsid_admitted_max(target);
		if (last != target)
			return ibBinOp(ibQueryBinOp::And,
				ibBinOp(ibQueryBinOp::Ge, referenceType, ibConst(ibValue(ibNumber(static_cast<unsigned long long>(target))))),
				ibBinOp(ibQueryBinOp::Le, referenceType, ibConst(ibValue(ibNumber(static_cast<unsigned long long>(last))))));
		return ibBinOp(ibQueryBinOp::Eq, referenceType,
			ibConst(ibValue(ibNumber(static_cast<unsigned long long>(target)))));
	}
	// A PRIMITIVE is answered by the stored tag — a reading of what was written, not a second spelling of it.
	const ibFieldTypes tag = StoredTagOf(target);
	if (tag == ibFieldTypes_Empty)
		return nullptr;   // a type this tier stores no tag for — no row here carries a value of it
	return ibBinOp(ibQueryBinOp::Eq,
		ibColQ(qual, base + ibFieldSuffix(ibColumnRole::Discriminator)),
		ibConst(ibValue(ibNumber(static_cast<int>(tag)))));
}

// A field of the day alone, kept without its time.
bool IsDayAlone(const ibColumnType& type)
{
	return type.m_kind == ibCanonicalKind::Date && type.m_datePrec == ibDatePrec::Date;
}

// The physical field of `col` in the given role, or empty.
ibString FieldInRole(const ibBackendQueryColumn& col, ibColumnRole role)
{
	for (const ibColumnSlot& slot : DescribeColumnLayout(col))
		if (slot.m_role == role)
			return slot.m_name;
	return ibString();
}

// WHAT `col` GIVES THE FIELD OF THIS ROLE — its own field of the role. A reference kept as its key alone gives the key, and says
// the tag and the class as constants: they are the same in every row, but one that is not there (a left join's), which has none.
// Null when it has nothing for the role.
ibQueryExprPtr FieldInRole(const ibBackendQueryColumn& col, const ibString& qual, const ibColumnSlot& slot)
{
	for (const ibColumnSlot& own : DescribeColumnLayout(col))
		if (own.m_role == slot.m_role)
			return IsDayAlone(own.m_type) && !IsDayAlone(slot.m_type) ? ibCast(ibColQ(qual, own.m_name), slot.m_type) : ibColQ(qual, own.m_name);
	if (!col.IsRawColumn() || !ibIsTaggedColumn(col))
		return nullptr;
	const ibQueryExprPtr key = ibColQ(qual, col.GetPhysicalName());
	const auto ofEveryRow = [&](const ibNumber& said) {
		return ibCase({ { ibIsNull(key), ibCast(ibConst(ibValue()), slot.m_type) } }, ibCast(ibConst(ibValue(said)), slot.m_type));
	};
	switch (slot.m_role) {
	case ibColumnRole::Discriminator: return ofEveryRow(ibNumber(static_cast<int>(ibFieldTypes_Reference)));
	case ibColumnRole::ReferenceType: return ofEveryRow(ibNumber(static_cast<unsigned long long>(col.GetTypeDesc().GetFirstClsid())));
	case ibColumnRole::ReferenceId:   return key;
	default:                          return nullptr;
	}
}

// ⭐ …AND WHAT IT GIVES A COLUMN KEPT THE OTHER WAY: one field, a figure a statement computed, beside a tag and a value, or the
// value under its tag beside one field. A union stacks both under one name - `SUM(…)` in one branch, `CAST(0 AS Number)` in the
// other - and by role alone neither found the other's: the value came back empty with no word. `of` is what the slot is a field of.
// Null for a value of more types than a field can say, and where both are kept alike.
ibQueryExprPtr FieldAcrossTheTag(const ibBackendQueryColumn& col, const ibString& qual, const ibBackendQueryColumn& of, const ibColumnSlot& slot)
{
	const bool tagged = ibIsTaggedColumn(col);
	const ibBackendQueryColumn& oneField = tagged ? of : col;   // the one whose type is said by no field
	if (tagged == ibIsTaggedColumn(of) || oneField.GetTypeValueDesc().GetClsidCount() != 1)
		return nullptr;
	const ibFieldTypes tag = StoredTagOf(oneField.GetTypeValueDesc().GetFirstClsid());
	const ibColumnRole role = tag == ibFieldTypes_Boolean ? ibColumnRole::Boolean
	                        : tag == ibFieldTypes_Number  ? ibColumnRole::Number
	                        : tag == ibFieldTypes_Date    ? ibColumnRole::Date
	                        : tag == ibFieldTypes_String  ? ibColumnRole::String : ibColumnRole::Raw;
	if (role == ibColumnRole::Raw)
		return nullptr;
	const std::vector<ibColumnSlot> own = DescribeColumnLayout(col);
	const auto fieldOf = [&own, &qual](ibColumnRole asked) -> ibQueryExprPtr {
		const auto found = std::find_if(own.begin(), own.end(), [asked](const ibColumnSlot& s) { return s.m_role == asked; });
		return found != own.end() ? ibColQ(qual, found->m_name) : nullptr;
	};
	const ibQueryExprPtr said = ibConst(ibValue(ibNumber(static_cast<int>(tag))));
	if (tagged) {
		const ibQueryExprPtr value = fieldOf(role), type = fieldOf(ibColumnRole::Discriminator);
		return slot.m_role == ibColumnRole::Raw && value != nullptr && type != nullptr
			? ibCase({ { ibBinOp(ibQueryBinOp::Eq, type, said), value } }) : nullptr;
	}
	const ibQueryExprPtr field = fieldOf(ibColumnRole::Raw);
	if (field == nullptr)
		return nullptr;
	return slot.m_role == role ? field
		: slot.m_role == ibColumnRole::Discriminator
			? ibCase({ { ibIsNull(field), ibCast(ibConst(ibValue()), slot.m_type) } }, ibCast(said, slot.m_type)) : nullptr;
}

// ⭐⭐ THE ROW KEY, AS THE INDEX HOLDS IT. A reference object's key is its Ref column — stored as `_TYPE` (the
// variant tag), `_RTRef` (the reference's class) and `_RRRef` (the guid), and indexed in that order (`_REF_UQ`,
// commonObjectSchema.cpp). A lookup by the row's own key compared `_RRRef` alone — the LAST field of the index —
// so it reached the index by nothing and read the table whole: 25 ms an object at forty thousand employees, and
// a report naming each of them read the catalog forty thousand times (MEASURED 2026-09-11, Release, Firebird
// trace: `PLAN SORT (CATALOG1460 NATURAL)`). The other two fields are the same in every row of the table — the
// tag a reference is written with, and the table's own class — so they are said as constants, and the three
// together are the index's own key: the same predicate `WHERE Ref = &X` has always been lowered to
// (DecomposeEquality). Null for a key that is not a single-target reference — a tabular line's raw uuid, a
// register's composite key — where there is nothing to add.
ibQueryExprPtr RowKeyIndexPrefix(const std::shared_ptr<const ibBackendQueryColumn>& key, const ibString& qual)
{
	if (key == nullptr || key->IsRawColumn())
		return nullptr;
	// (Held to a family's id, a link over a field of any document met no row at all, #941.)
	if (!ibIsOneReferenceType(key->GetTypeDesc()))
		return nullptr;
	ibString tagField, classField;
	for (const ibColumnSlot& slot : DescribeColumnLayout(*key)) {
		if (slot.m_role == ibColumnRole::Discriminator)      tagField   = slot.m_name;
		else if (slot.m_role == ibColumnRole::ReferenceType) classField = slot.m_name;
	}
	if (tagField.IsEmpty() || classField.IsEmpty())
		return nullptr;
	return ibBinOp(ibQueryBinOp::And,
		ibBinOp(ibQueryBinOp::Eq, ibColQ(qual, tagField),
			ibConst(ibValue(ibNumber(static_cast<int>(ibFieldTypes_Reference))))),
		ibBinOp(ibQueryBinOp::Eq, ibColQ(qual, classField),
			ibConst(ibValue(ibNumber(static_cast<unsigned long long>(key->GetTypeDesc().GetFirstClsid()))))));
}

// ⭐ A WHOLE TEST ANSWERED WITHOUT LOOKING AT THE ROW — "every row" or "no row" — SAID ABOUT A FIELD.
//
// 🛑 Two spellings were tried and both were refused by the engine, for the same underlying reason:
// this tier BINDS its values rather than writing them into the text. A bare boolean constant is a
// lone bound parameter standing where a condition belongs ("no room can be made for a parameter of
// SQL type 32764"), and `? = ?` gives the engine two parameters and no type to infer from
// ("Dynamic SQL Error"). Both measured 2026-09-06, asking a NUMBER column whether it holds a
// reference — a well-formed question with a knowable answer.
//
// ⭐ The house already had the spelling: an EMPTY `IN ( )` is encoded as `col IS NULL AND col IS NOT
// NULL` (queryLowering). A contradiction over a FIELD needs no constant at all, types itself from the
// column, and every dialect folds it away. The tautology is the same sentence with OR — true for
// every row, NULL ones included.
ibQueryExprPtr AlwaysPredicate(bool holds, const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& qual)
{
	if (col == nullptr)
		return nullptr;   // nothing to say it about — the caller drops the branch
	const ibQueryExprPtr isNull    = ibIsNull(ibColQ(qual, FirstSqlFieldOfColumn(col)), false);
	const ibQueryExprPtr isNotNull = ibIsNull(ibColQ(qual, FirstSqlFieldOfColumn(col)), true);
	return ibBinOp(holds ? ibQueryBinOp::Or : ibQueryBinOp::And, isNull, isNotNull);
}

ibQueryExprPtr AndFold(ibQueryExprPtr a, ibQueryExprPtr b)
{
	if (!a) return b;
	if (!b) return a;
	return ibBinOp(ibQueryBinOp::And, a, b);
}

ibQueryExprPtr OrFold(ibQueryExprPtr a, ibQueryExprPtr b)
{
	if (!a) return b;
	if (!b) return a;
	return ibBinOp(ibQueryBinOp::Or, a, b);
}

// ⭐⭐ …AND THE SAME KEY WHEN A WALK ARRIVES AT THE ROW. A dot-walk reaches its target on the target's own
// reference, and it compared `_RRRef` alone — so the join found each target row by reading the target's
// table whole, once for every row it came from. The payroll sheet of one month (86 thousand accrual lines,
// forty thousand employees) stood for minutes inside the server, and all of it was this join (MEASURED
// 2026-09-12, Firebird plan `SORT (JOIN (CALCULATIONREGISTER1574 NATURAL, DW0 NATURAL))`). Said with the
// prefix, the plan is `JOIN (… NATURAL, DW0 INDEX (CATALOG1460_REF_UQ))` and the same join counts in 0.8 s.
//
// The prefix is said about the TARGET alone — its two constants hold for every row of the target's table —
// and never about the column the walk comes from, whose rows may be empty or hold another type. So the join
// matches exactly the rows it matched before (86 280 of 86 280 either way); it only reaches them by the index.
ibQueryExprPtr SelfReferenceMatch(const std::shared_ptr<const ibBackendQueryable>& target, const ibString& alias, const ibQueryExprPtr& value)
{
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys = target->GetPrimaryKeyColumns();
	return AndFold(RowKeyIndexPrefix(keys.empty() ? nullptr : keys.front(), alias),
		ibBinOp(ibQueryBinOp::Eq, value, ibColQ(alias, SelfReferenceField(target))));
}

// Decompose a COLUMN equality into per-physical-field terms, REUSING the write decomposition: the
// COLUMN spreads the value across its own fields (BindWriteValue — the one bind door), and a
// capture-only statement records each as a Const node. A multi-field key (composite / variant /
// reference dimension) thus filters on ALL its fields, AND-folded. The statement is never run — a
// pure value sink.
//
// ⚠ ASKED OF THE COLUMN, NOT OF THE CODEC. The codec is the DEFAULT answer and not the only one: a
// column that knows better overrides it, and the MOMENT does — it has no value tag for the codec to
// drive off, so going straight there bound NULL into every field and the filter matched nothing.
// (Same rule as the write path, which has gone through this door all along.)
// ⭐⭐ A COMPUTED OUTPUT IS ONE FIELD HOLDING THE VALUE ITSELF — `34 AS YTFDS`, `a * b AS y`. Nothing
// declares a `_TYPE` beside it (DescribeColumnLayout emits the single Raw slot, queryColumn.cpp), so it
// is compared as that field against the value. Spread through the write, it was compared against a tag:
// the write spread opened with the discriminator and the tag landed in the value's own field — `YTFDS = 2`,
// where 2 is the tag of a number — and the filter never matched, on a column a person is perfectly
// entitled to filter by (Max, 2026-08-28, live). The write binds the one field too now (ibColumnCodec::WriteValue).
bool IsComputedColumn(const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	return col != nullptr && col->GetColumnKind() == ibBackendQueryColumn::Kind::Computed;
}

// ⭐⭐ A TAGGED VALUE IS EQUAL ON ITS TAG AND ITS OWN FIELDS — the rest of the spread says nothing. A column
// that may hold several kinds of value keeps one field per kind beside the tag, and a value fills only
// its own; the others hold the codec's placeholders (false, 0, an empty date, "", a 0 type and a NULL
// key) — or NULL outright in a row older than the field, which a restructuring adds without touching
// the rows. Compared on all of them, `PropertyValue = True` asked `_RRRef = NULL` of every row and
// matched none (2026-09-24: a chart of characteristic types had just gained a catalog, and its register
// filtered by a boolean came up empty).
//
// Only a column whose layout STARTS with the discriminator is spread by kind; any other (a raw key, a
// moment) is compared on everything it is made of, as before. A field that carries no kind of its own
// (the tag, a raw slot) is always compared.
std::vector<bool> ComparedFields(const std::vector<ibColumnSlot>& layout, const ibValue& value)
{
	std::vector<bool> compared(layout.size(), true);
	if (layout.empty() || layout.front().m_role != ibColumnRole::Discriminator)
		return compared;

	const int tag = ibColumnSpread::TagForValue(value);
	for (size_t i = 1; i < layout.size(); ++i) {
		const int fieldTag = ibPersistedTypeTag(layout[i].m_role);
		compared[i] = fieldTag == ibFieldTypes_Empty || fieldTag == tag;
	}
	return compared;
}

// ⭐ A COLUMN'S EQUALITY WITH A VALUE, OVER FIELDS THAT STAND WHERE THE CALLER SAYS — `at`, one expression per field of
// `col`'s layout, in its order: the column's own fields in a row (DecomposeEquality), or a CASE once per field of the
// composite it answers with (ExprSpreadFields). The rules below are the column's, whoever's fields they are.
ibQueryExprPtr EqualityOfFields(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibMetaData* metaData, const ibValue& value,
                                const std::vector<ibQueryExprPtr>& at)
{
	std::vector<ibString> fields = ColumnFieldNames(*col);
	if (at.size() != fields.size())
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure, ibBackendQueryException::Format(
			_("An equality was given %d fields for a column declaring %d"), static_cast<int>(at.size()), static_cast<int>(fields.size())));
	ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
	int position = 1;
	BindWriteValue(capture, *col, metaData, value, position);
	const std::vector<ibQueryExprPtr>& consts = capture.CapturedValues();

	// ⭐⭐ AN EMPTY REFERENCE IS THE ZERO KEY — one spelling, what every write of one stores (the codec, and the
	// DEFAULT of a field a row leaves out: structureBatch.cpp). It had a second, SQL NULL in a row whose field was
	// never written (a column added by a restructuring, a row older than the column), and equality took both, as
	// the ROOT of a hierarchy did (`BuildParentRefPredicate`): `NULL = <blob>` is UNKNOWN, not false. A NULL key
	// now is no empty reference — an outer join that met no row, which the codec reads as NULL (2026-11-18).
	//
	// 🛑 IT WAS TRUE ONE FUNCTION ABOVE AND FALSE HERE, and the same fault came back wearing another
	// name: a list grouped by a reference attribute made a "not set" group, and opening it scoped the
	// read with `Attribute3 = <empty>` and found nothing at all — the rows exist, they are in the
	// group, and the drill into it is empty (Max, 2026-08-30: *"the value gets torn at that moment and
	// does not land where it should — the engine itself must handle this"*).
	//
	// Said HERE, in the one place a metadata-column equality is built, so nobody above has to know that
	// "empty" is spelled two ways — no `IN HIERARCHY` dodge in a widget, no special case in a fetch.
	// ⚠ AND "EMPTY" ARRIVES IN A THIRD SPELLING TOO — an UNDEFINED value, carrying no reference at all.
	// A fold names its "not set" node with one (`ibValue()`), a script writes `= Undefined`, and both
	// mean the rows whose reference is unset. Read only as "is this an empty reference" the test missed
	// them, so a list drilled into its own "not set" group and found nothing while a real folder worked
	// (Max, 2026-08-30: *"the problem is exactly the empty element — it gets lost somewhere"*). Asked of
	// the COLUMN: on a reference-valued column an undefined value can only mean unset.
	// ⭐ ASKED THROUGH THE VALUE'S OWN PREDICATE, ONCE. "Not filled" already means all three spellings —
	// `ibValueSystemFunction::ValueIsFilled` is written as `!IsEmpty()` and says so: Undefined, NULL, and
	// an EMPTY reference (type chosen, no guid). So there is nothing to convert and no second reading to
	// keep in step; the column says the question is about a reference, the value answers it.
	// ⭐⭐ `UNDEFINED` IS THE TAG, AND ONLY THE TAG. In a stored row it is exactly what a discriminator of 0
	// says: the column's type slot is unset, nothing was chosen (Max, 2026-09-24: "Undefined equals the value
	// where 0 is written, where nothing was chosen — it is the tag 0 in a composite"). So it is asked of the
	// DISCRIMINATOR and of nothing else — not of the key, which is the question an EMPTY REFERENCE asks below.
	//
	// 🛑 THE TWO ARE NOT ONE QUESTION, though both answer IsEmpty. An empty reference is a value OF A TYPE
	// — "a Catalogue.Goods, but no particular one" — and it names that type in the row; `UNDEFINED` names
	// none. Asked together, as they were until this word existed, a query could not tell them apart at all.
	//
	// ⚠ ASKED OF THE VALUE'S KIND, AND OF THE COLUMN'S OWN READ. Undefined has a class — its own,
	// g_valueUndefinedCLSID — and this asked for 0, so it never ran: Undefined took the key's question below,
	// whose `IS NULL OR` caught the rows that hold it (the codec wrote it as the tag 0 and a NULL key). With that
	// gone, a ledger grouped by its dimensions opened the heading of an unused one and found nothing (Max,
	// 2026-11-19). And a tag 0 reads back as the column's TYPED EMPTY (columnCodec.cpp) — a reference where the
	// column has one type, Undefined only where it has several or none — so it is the tag where the read says
	// Undefined, and on a column of one type "not set" is that type's empty reference, asked below.
	if (value.GetType() == ibValueTypes::TYPE_EMPTY
		&& ibValueTypeDescription::AdjustValue(col->GetTypeDesc(), metaData).GetType() == ibValueTypes::TYPE_EMPTY) {
		const std::vector<ibColumnSlot> tagLayout = DescribeColumnLayout(*col);
		if (!fields.empty() && !tagLayout.empty() && tagLayout.front().m_role == ibColumnRole::Discriminator) {
			// (A NULL tag is no value of the row's: a field holds the tag of a fresh value from the moment it is made —
			// its DEFAULT, structureBatch.cpp — and a NULL comes from an outer join that met no row.)
			return ibBinOp(ibQueryBinOp::Eq, at.front(), ibConst(ibValue(static_cast<int>(ibFieldTypes_Empty))));
		}
	}

	const bool emptyReference = IsReferenceValued(col) && value.IsEmpty();

	// ⭐⭐⭐ "NOT FILLED" IS A FACT ABOUT THE IDENTITY, NOT ABOUT THE TYPE. A reference spreads over
	// several physical fields — the type discriminators and the key — and an equality over ALL of them
	// cannot ask this question: a typed-but-unset attribute keeps its TYPE in the row while the value
	// being compared has none, so the type field alone makes the whole `AND` false and the row is never
	// found (Max, 2026-08-30: *"an empty reference simply does not match by type"*, and, on the node
	// that stays empty: *"here the empty value is torn"*).
	//
	// So it asks the one thing it means: the KEY is the zero guid, the one spelling of an empty reference (see
	// the head of this function). The identity field is taken from the column's own LAYOUT, by role, never by
	// name. The same predicate `BuildParentRefPredicate` uses for the ROOT of a hierarchy.
	const std::vector<ibColumnSlot> layout = DescribeColumnLayout(*col);
	if (emptyReference) {
		// ⭐ …AND OF ITS TYPE, WHERE THE ROWS HOLD SEVERAL AND THE VALUE NAMES ONE: "any sale" is not "any receipt", to a script
		// and to a GROUP BY alike. Asked of the key alone, a register's record for the one was taken for the record of the
		// other, and written over it (#687).
		const bool typed = IsReference(value.GetClassType()) && !ibIsOneReferenceType(col->GetTypeDesc());
		const ibReference emptyKey{ ibGuidImpl{} };
		ibQueryExprPtr unset;
		for (size_t i = 0; i < layout.size() && i < at.size(); ++i)
			if (layout[i].m_role == ibColumnRole::ReferenceId)
				unset = AndFold(unset, ibBinOp(ibQueryBinOp::Eq, at[i], ibConstBlob(&emptyKey, sizeof(ibReference))));
			else if (typed && layout[i].m_role == ibColumnRole::ReferenceType)
				unset = AndFold(unset, ibBinOp(ibQueryBinOp::Eq, at[i], consts[i]));
		if (unset != nullptr)
			return unset;
	}

	const std::vector<bool> compared = ComparedFields(layout, value);
	ibQueryExprPtr pred;
	for (size_t i = 0; i < fields.size(); ++i) {
		if (i < compared.size() && !compared[i])
			continue;
		ibQueryExprPtr c = (i < consts.size() && consts[i]) ? consts[i] : ibConst(ibValue());
		pred = AndFold(pred, ibBinOp(ibQueryBinOp::Eq, at[i], c));
	}

	// (THE EMPTY VALUE IS MATCHED AS IT IS WRITTEN. A row whose field held no type — NULL in a field that came
	// without a default, an untagged one a type change left — read as the column's empty value and was taken
	// as equal to it: `Export = False` found 2 contracts of 18 on 2026-09-24, the rest older than the flag.
	// Neither is written any more: a field holds its DEFAULT, a type change writes the empty value (ClearRows,
	// structureBatch.cpp), so the equality above is the whole answer — the GROUP BY of a level asks the same.)
	return pred;
}

// …OF A COLUMN WHERE A ROW HOLDS IT — its fields qualified by `mainQual`.
ibQueryExprPtr DecomposeEquality(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibMetaData* metaData, const ibValue& value,
                                 const ibString& mainQual = ibEmptyString)
{
	// …so it is compared as what it is: one field against the value. ColumnConst rather than a bare
	// const, because the general encoding still applies — an identity-valued expression is bytes.
	if (IsComputedColumn(col))
		return ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, FirstSqlFieldOfColumn(col)), ColumnConst(col, value));
	std::vector<ibQueryExprPtr> at;
	for (const ibString& field : ColumnFieldNames(*col))
		at.push_back(ibColQ(mainQual, field));
	return EqualityOfFields(col, metaData, value, at);
}

// ⭐ A SET OF VALUES OF ONE COLUMN — one IN wherever it can be. A column of a single primitive type is two fields,
// its type tag and its value; values of one kind all spell the tag alike, so it is said once and the values go into
// the engine's own IN, which Firebird evaluates by a sorted lookup. The OR of pairs it evaluated a branch at a time:
// every row weighed against as many branches as there were values — 500 line numbers a statement over a payroll
// document's 72 234 lines took 3.7 s each (MEASURED 2026-09-14). Anything else — a reference, a variant, values of
// several kinds — goes pair by pair, each value's equality as it says itself.
ibQueryExprPtr DecomposeIn(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibMetaData* metaData, const std::vector<ibValue>& values,
                           const ibString& mainQual)
{
	const std::vector<ibString> fields = ColumnFieldNames(*col);
	const std::vector<ibColumnSlot> layout = DescribeColumnLayout(*col);
	const bool primitive = !IsComputedColumn(col) && fields.size() == 2 && layout.size() == 2
		&& layout[0].m_role == ibColumnRole::Discriminator
		&& (layout[1].m_role == ibColumnRole::Boolean || layout[1].m_role == ibColumnRole::Number
			|| layout[1].m_role == ibColumnRole::Date || layout[1].m_role == ibColumnRole::String || layout[1].m_role == ibColumnRole::Guid);
	const bool oneKind = std::all_of(values.begin(), values.end(),
		[&values](const ibValue& v) { return v.GetType() == values.front().GetType(); });
	// ⭐ REFERENCES OF ONE TABLE ARE THE SAME CASE ONE FIELD WIDER. A reference is its type tag, its table
	// and its id; a list of items of one catalog spells the first two alike, so they are said once and
	// the ids go into the engine's IN. (An empty reference among them falls through to the pairwise road
	// below, as before.)
	// ⭐ …AND REFERENCES OF SEVERAL TABLES ARE ONE SUCH IN PER TABLE, ORed — a register's recorder of two kinds of
	// document. Pair by pair, every row was weighed against as many branches as there were values.
	// 🛑 AN EMPTY VALUE NEVER TAKES THIS ROAD. Its equality is its own (DecomposeEquality): an empty reference
	// is the zero key whatever table it names — an IN of one table's ids would narrow it to that table — and
	// UNDEFINED is the tag alone.
	const bool anyEmpty = std::any_of(values.begin(), values.end(), [](const ibValue& v) { return v.IsEmpty(); });
	// 🛑 …AND ONLY REFERENCES, INTO THE FIELD THAT HOLDS A REFERENCE'S KEY. The last field of a column is its key only
	// where the column ends with one, and only a reference has its key there: numbers of a column of no type put their
	// `_V` — NULL for a number — into the IN, and `_V IN (NULL)` found no row (2026-11-19).
	const bool references = !layout.empty() && layout.back().m_role == ibColumnRole::ReferenceId
		&& std::all_of(values.begin(), values.end(), [](const ibValue& v) { return IsReference(v.GetClassType()); });
	if (references && !anyEmpty && !IsComputedColumn(col) && fields.size() >= 2 && values.size() > 1) {
		const auto isConst   = [](const ibQueryExprPtr& a) { return a && a->m_kind == ibQueryExprKind::Const; };
		const auto sameConst = [&isConst](const ibQueryExprPtr& a, const ibQueryExprPtr& b) {
			return isConst(a) && isConst(b)
				&& a->m_blob.GetDataLen() == b->m_blob.GetDataLen()
				&& (a->m_blob.GetDataLen() == 0
					? (a->m_const.GetType() == b->m_const.GetType() && a->m_const.CompareValueEQ(b->m_const))
					: memcmp(a->m_blob.GetData(), b->m_blob.GetData(), a->m_blob.GetDataLen()) == 0);
		};
		// …and an id already in its table's list is not bound a second time: IN does not count repeats, the engine
		// counts every value it binds (ibDialectDictionary::m_maxParameters).
		struct Table { std::vector<ibQueryExprPtr> m_leading, m_ids; const ibValue* m_first; std::unordered_set<std::string> m_seen; };
		std::vector<Table> tables;
		bool spelled = true;
		for (const ibValue& v : values) {
			ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
			int position = 1;
			BindWriteValue(capture, *col, metaData, v, position);
			const std::vector<ibQueryExprPtr>& consts = capture.CapturedValues();
			if (consts.size() != fields.size() || !consts.back()) { spelled = false; break; }
			auto table = std::find_if(tables.begin(), tables.end(), [&](const Table& t) {
				for (size_t i = 0; i + 1 < consts.size(); ++i)
					if (!sameConst(t.m_leading[i], consts[i]))
						return false;
				return true;
			});
			if (table == tables.end()) {
				if (!std::all_of(consts.begin(), consts.end() - 1, isConst)) { spelled = false; break; }
				table = tables.insert(tables.end(),
					Table{ std::vector<ibQueryExprPtr>(consts.begin(), consts.end() - 1), {}, &v, {} });
			}
			const ibQueryExprPtr& id = consts.back();
			if (id->m_blob.GetDataLen() > 0
			    && !table->m_seen.insert(std::string(static_cast<const char*>(id->m_blob.GetData()), id->m_blob.GetDataLen())).second)
				continue;
			table->m_ids.push_back(id);
		}
		if (spelled) {
			ibQueryExprPtr any;
			for (Table& t : tables) {
				// The values of one table agree on their kind, so its first says which fields are compared (ComparedFields).
				const std::vector<bool> compared = ComparedFields(layout, *t.m_first);
				ibQueryExprPtr pred;
				for (size_t i = 0; i < t.m_leading.size(); ++i)
					if (i >= compared.size() || compared[i])
						pred = AndFold(pred, ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, fields[i]), t.m_leading[i]));
				any = OrFold(any, AndFold(pred, ibIn(ibColQ(mainQual, fields.back()), std::move(t.m_ids))));
			}
			return any;
		}
	}

	if (!primitive || !oneKind) {
		// Halved rather than chained: `pred = OrFold(pred, …)` is a tree as deep as the set is large,
		// and the renderer walks it recursively (see the IN lowering in queryLowering.cpp, where the
		// same chain took a client down at some 155 references).
		std::vector<ibQueryExprPtr> level;
		level.reserve(values.size());
		for (const ibValue& v : values)
			if (ibQueryExprPtr one = DecomposeEquality(col, metaData, v, mainQual))
				level.push_back(one);
		while (level.size() > 1) {
			std::vector<ibQueryExprPtr> next;
			next.reserve((level.size() + 1) / 2);
			for (size_t i = 0; i < level.size(); i += 2)
				next.push_back(i + 1 < level.size() ? OrFold(level[i], level[i + 1]) : level[i]);
			level.swap(next);
		}
		return level.empty() ? nullptr : level.front();
	}

	ibQueryExprPtr tag;
	std::vector<ibQueryExprPtr> spelled;
	for (const ibValue& v : values) {
		ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
		int position = 1;
		BindWriteValue(capture, *col, metaData, v, position);
		const std::vector<ibQueryExprPtr>& consts = capture.CapturedValues();
		if (!tag)
			tag = consts.size() > 0 && consts[0] ? consts[0] : ibConst(ibValue());
		spelled.push_back(consts.size() > 1 && consts[1] ? consts[1] : ibConst(ibValue()));
	}
	return AndFold(ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, fields[0]), tag),
		ibIn(ibColQ(mainQual, fields[1]), std::move(spelled)));
}

// ⭐⭐ «IN HIERARCHY» SAID TO THE SERVER. The values arrive AS NAMED (ibQueryCondition::m_unfold), and the
// server walks the subtree under them itself — a recursive named query built here as an ordinary relation:
//
//   q_t… AS ( SELECT key AS k FROM T WHERE key IN (roots)                      — the roots
//             UNION [ALL]
//             SELECT t.key AS k FROM T AS t INNER JOIN q_t… AS w ON t.parent = w.k )   — every row under one
//
// («hierarchy only» starts from the rows whose PARENT is a root). The column's tag and table are compared once,
// as DecomposeIn compares them for references of one table, and its id is tested `IN (SELECT k FROM q_t…)`;
// the condition hands the declaration along (ibQueryExpr::m_with) and the renderer puts it in the WITH.
//
// It replaces reading the WHOLE target table into memory on every run and sending the subtree back as a
// list — a group of five thousand goods went out as five thousand parameters (measured 2026-09-29).
//
// ⭐ A REFERENCE THAT MAY POINT AT SEVERAL TABLES is walked in each table a named value belongs to — the value
// names its own table (its class, the same road ResolveReferenceTarget takes) — and the walks are ORed, each
// under its own tag and table. A table that records no parent is a FLAT list, and «in hierarchy» over a flat
// list IS the list («hierarchy only» over it is nothing), exactly as ibQueryHierarchyScope answers.
//
// The leaf may stand at the end of a reference walk (`Doc.Item IN HIERARCHY`): the reading's join chain hands it
// over already on the table it reached, under that table's alias, and the write path's EXISTS the same way — so
// the column and the qualifier here are the ones to compare, whichever road asked.
//
// Null when it cannot be said here, and the caller reads the subtree instead, as before: the driver walks no
// trees, a named value names no table of a query, the table is not a plain one, or two values of one table are
// spelled differently.
ibQueryExprPtr BuildSubtreeIn(const std::shared_ptr<const ibBackendQueryable>& queryable, const ibQueryCondition& c, const ibString& mainQual)
{
	if (queryable == nullptr || c.m_col == nullptr || c.m_col->IsRawColumn() || c.m_expr || c.m_values.empty()
	    || queryable->GetMetaData() == nullptr)
		return nullptr;
	if (!ibCanWalkTree(db_query))
		return nullptr;
	// UNION where the dialect allows it in the recursive part: a looped chain ends
	const bool dropsRepeats = db_query->GetDialect().m_features.m_recursiveCteUnion;
	const std::vector<ibString> fields = ColumnFieldNames(*c.m_col);
	if (fields.size() < 2)
		return nullptr;

	// Each named value spelled as the column stores it, and filed under the table it names: the leading fields
	// (tag, table) must agree inside one table, and the last is the id a walk starts from. The parameter may be
	// one value or an array of them; an EMPTY one names no subtree and is passed over, as ibQueryHierarchyScope
	// passes it over.
	struct Tree
	{
		std::shared_ptr<const ibBackendQueryable> m_target;
		std::vector<ibQueryExprPtr>               m_leading, m_roots;
		const ibValue*                            m_first = nullptr;
	};
	std::vector<Tree> trees;
	for (const ibValue& v : c.m_values) {
		if (v.IsEmpty())
			continue;
		const ibCtorMetaValueType* ctor = queryable->GetMetaData()->GetTypeCtor(v.GetClassType());
		std::shared_ptr<const ibBackendQueryable> target = ctor != nullptr ? ctor->GetQueryable() : nullptr;
		if (target == nullptr)
			return nullptr;
		ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
		int position = 1;
		BindWriteValue(capture, *c.m_col, queryable->GetMetaData(), v, position);
		const std::vector<ibQueryExprPtr>& consts = capture.CapturedValues();
		if (consts.size() != fields.size() || !consts.back())
			return nullptr;
		auto tree = std::find_if(trees.begin(), trees.end(), [target](const Tree& t) { return t.m_target == target; });
		if (tree == trees.end()) {
			trees.push_back(Tree{ target, std::vector<ibQueryExprPtr>(consts.begin(), consts.end() - 1), {}, &v });
			tree = trees.end() - 1;
		}
		for (size_t i = 0; i + 1 < consts.size(); ++i) {
			const ibQueryExprPtr& a = tree->m_leading[i];
			const ibQueryExprPtr& b = consts[i];
			const bool same = a && b && a->m_kind == ibQueryExprKind::Const && b->m_kind == ibQueryExprKind::Const
				&& a->m_blob.GetDataLen() == b->m_blob.GetDataLen()
				&& (a->m_blob.GetDataLen() == 0
					? (a->m_const.GetType() == b->m_const.GetType() && a->m_const.CompareValueEQ(b->m_const))
					: memcmp(a->m_blob.GetData(), b->m_blob.GetData(), a->m_blob.GetDataLen()) == 0);
			if (!same)
				return nullptr;
		}
		tree->m_roots.push_back(consts.back());
	}
	if (trees.empty())
		return nullptr;   // nothing named: the caller's empty IN matches nothing, as it always did

	const bool belowOnly = c.m_unfold == ibQueryDimUnfold::HierarchyOnly;
	const std::vector<ibColumnSlot> layout = DescribeColumnLayout(*c.m_col);
	ibQueryExprPtr any;
	for (Tree& tree : trees) {
		std::shared_ptr<const ibBackendQueryable> target = tree.m_target;
		std::shared_ptr<const ibBackendQueryColumn> rowKey = RowKeyColumn(target);
		if (target->GetSourceRelation(ibString()) != nullptr || target->GetQueryTableName().IsEmpty() || rowKey == nullptr)
			return nullptr;
		std::shared_ptr<const ibBackendQueryColumn> parentCol = target->GetHierarchyColumn();

		ibQueryExprPtr pred;
		const std::vector<bool> compared = ComparedFields(layout, *tree.m_first);
		for (size_t i = 0; i < tree.m_leading.size(); ++i)
			if (i >= compared.size() || compared[i])
				pred = AndFold(pred, ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, fields[i]), tree.m_leading[i]));

		if (parentCol == nullptr) {
			if (belowOnly)
				continue;   // nothing stands under anything in a flat list
			any = OrFold(any, AndFold(pred, ibIn(ibColQ(mainQual, fields.back()), std::move(tree.m_roots))));
			continue;
		}

		const std::vector<ibString> keyFields = ColumnFieldNames(*rowKey);
		const std::vector<ibString> parentFields = ColumnFieldNames(*parentCol);
		if (keyFields.empty() || parentFields.empty())
			return nullptr;
		const ibString table  = target->GetQueryTableName();
		const ibString key    = keyFields.back();
		const ibString parent = parentFields.back();

		// THE NAME SAYS WHICH WALK IT IS — the table, the kind of walk and the roots' own bytes — so two
		// conditions asking for the same walk share one declaration, and two that start elsewhere never meet
		// under one name.
		std::uint64_t h = ibHashCombine(kIbHashBasis, belowOnly ? 2 : 1);
		for (const ibChar ch : table)
			h = ibHashCombine(h, static_cast<std::uint64_t>(ch));
		for (const ibQueryExprPtr& root : tree.m_roots) {
			const unsigned char* bytes = static_cast<const unsigned char*>(root->m_blob.GetData());
			for (size_t i = 0; i < root->m_blob.GetDataLen(); ++i)
				h = ibHashCombine(h, bytes[i]);
			h = ibHashCombine(h, root->m_const.GetValueHash());
		}
		const ibString name = ibString::Format(ibT("q_t%016llx"), static_cast<unsigned long long>(h));

		const ibQueryRelPtr start = ibProject(
			ibFilter(ibScan(table), ibIn(ibCol(belowOnly ? parent : key), std::move(tree.m_roots))),
			{ ibQueryProjItem{ ibCol(key), ibT("k") } });
		const ibQueryRelPtr step = ibProject(
			ibJoin(ibScan(table, ibT("t")), ibScan(name, ibT("w")),
				ibBinOp(ibQueryBinOp::Eq, ibCol(ibT("t"), parent), ibCol(ibT("w"), ibT("k")))),
			{ ibQueryProjItem{ ibCol(ibT("t"), key), ibT("k") } });
		auto walk = std::make_shared<ibQueryCte>();
		walk->m_name      = name;
		walk->m_query     = dropsRepeats ? ibUnion(start, step) : ibUnionAll(start, step);
		walk->m_recursive = true;

		ibQueryExprPtr in = ibInQuery(ibColQ(mainQual, fields.back()),
			ibProject(ibScan(name), { ibQueryProjItem{ ibCol(ibT("k")), ibEmptyString } }));
		in->m_with = walk;
		any = OrFold(any, AndFold(pred, in));
	}
	// Every table named was flat and «hierarchy only» was asked: nothing stands under anything — no row.
	return any ? any : ibIn(ibColQ(mainQual, fields.back()), {});
}

// ⭐ NOT OF A CONDITION, whichever road built it — the walks in it (BuildSubtreeIn) TAKEN FIRST AND THEIR ROWS NAMED, where they
// are few. `IN (SELECT …)` an engine joins as a set; NOT of it Firebird asks anew of every row, and the walk is made anew with
// it: "came from anywhere but the money" over a ledger of 174 000 lines was as many walks of a chart of accounts, 5 seconds
// of them (2026-12-31). The condition is this statement's own, just built, so it is changed in place.
ibQueryExprPtr BuildNot(const ibQueryExprPtr& positive)
{
	constexpr long kNamedAtMost = 500;
	const std::function<void(const ibQueryExprPtr&)> nameWalks = [&](const ibQueryExprPtr& e) {
		if (!e)
			return;
		if (e->m_kind != ibQueryExprKind::In) {
			nameWalks(e->m_lhs);
			nameWalks(e->m_rhs);
			return;
		}
		if (!e->m_subquery || !e->m_with || !e->m_with->m_recursive)
			return;
		ibQueryIR walk(ibLimit(e->m_subquery, kNamedAtMost + 1));
		walk.m_with.push_back(*e->m_with);
		std::vector<ibQueryExprPtr> keys;
		ibDatabaseQueryBuilder q;
		ibQueryResult rows = q.ExecuteIR(walk);
		while (rows.Next()) {
			ibMemoryBuffer key;
			rows.GetResultBlob(ibT("k"), key);
			keys.push_back(ibConstBlob(key.GetData(), key.GetDataLen()));
		}
		if (keys.size() > static_cast<std::size_t>(kNamedAtMost))
			return;
		e->m_args = std::move(keys);
		e->m_subquery.reset();
		e->m_with.reset();
	};
	nameWalks(positive);
	return positive ? ibNot(positive) : nullptr;
}

// Decompose a COLUMN ordered compare (>=, <=, >, <) LEXICOGRAPHICALLY over its physical fields, reusing the
// SAME write-spread as DecomposeEquality so the constants are the column's real stored bytes (a reference's
// _RRRef blob, correctly encoded — NOT a mis-rendered ibConst). A single-field key (a plain reference = one
// _RRRef field) is just `field OP const`; a multi-field key compares strict on the leading fields and OP on
// the last. Ordering references this way is consistent with an ORDER BY on the SAME field(s) — the keyset the
// paged cursor needs. Matches the runtime's ibValue reference ordering (same metaObject -> by guid). L3/DB half.
//
// ⭐⭐ AND THIS IS WHAT `WHERE Moment <= &Point` IS. The moment is a date and the record standing at it, so
// "up to this document" is exactly a lexicographic compare over the date's field and the reference's pair —
// which its layout already names, in that order. Nothing here knows about moments: a column said what it is
// made of and what its halves are worth, and the general rule read like the special one.
// The date, the document's type, its key: the order the column is sorted in as well (ColumnSortFields).
ibQueryExprPtr DecomposeOrdered(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibMetaData* metaData, const ibValue& value,
                                ibQueryBinOp op, const ibString& mainQual = ibEmptyString)
{
	// ONE FIELD, ONE COMPARISON — see the note over DecomposeEquality. There is no lexicographic
	// order to walk when a column has a single field, and the discriminator that would have led it
	// does not exist.
	if (IsComputedColumn(col))
		return ibBinOp(op, ibColQ(mainQual, FirstSqlFieldOfColumn(col)), ColumnConst(col, value));

	std::vector<ibString> fields = ColumnFieldNames(*col);
	ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
	int position = 1;
	BindWriteValue(capture, *col, metaData, value, position);
	const std::vector<ibQueryExprPtr>& consts = capture.CapturedValues();

	auto constAt = [&](size_t i) -> ibQueryExprPtr {
		return (i < consts.size() && consts[i]) ? consts[i] : ibConst(ibValue());
	};

	// ⭐⭐ A PRIMITIVE IS COMPARED WITHIN ITS OWN KIND. A column of one primitive type is a tag and one value
	// field (the layout DecomposeIn tells apart the same way), and walked lexicographically the TAG leads: a
	// row whose tag is another kind's — an empty value, a folder's attribute kept for items only — came out
	// "greater than 500" or "less than 500" by the order of the tags rather than by any figure. `WHERE Price
	// > 500` returned a goods folder with no price (measured 2026-09-17: 16 rows against 15). A value of
	// another kind is neither greater nor less — as a NULL is not, in SQL and in a filter on the RAM floor
	// (LINQ_THREE_VALUED_NULL, core/compiler/codeDef.h), so the three roads now answer alike.
	// A key of several fields (a reference, a moment) keeps its lexicographic order — that IS what it means.
	const std::vector<ibColumnSlot> layout = DescribeColumnLayout(*col);
	const bool primitive = fields.size() == 2 && layout.size() == 2
		&& layout[0].m_role == ibColumnRole::Discriminator
		&& (layout[1].m_role == ibColumnRole::Boolean || layout[1].m_role == ibColumnRole::Number
			|| layout[1].m_role == ibColumnRole::Date || layout[1].m_role == ibColumnRole::String || layout[1].m_role == ibColumnRole::Guid);
	if (primitive)
		return AndFold(ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, fields[0]), constAt(0)),
			ibBinOp(op, ibColQ(mainQual, fields[1]), constAt(1)));
	// …AND A PRIMITIVE VALUE ON A COLUMN OF SEVERAL KINDS, the same rule: its tag and its own field. Walked
	// lexicographically, a composite — a column of no type above all — found a string greater than 5 by the order
	// of the tags (Max, 2026-11-18).
	const int tag = ibColumnSpread::TagForValue(value);
	if ((tag == ibFieldTypes_Boolean || tag == ibFieldTypes_Number || tag == ibFieldTypes_Date || tag == ibFieldTypes_String || tag == ibFieldTypes_Guid)
	    && !layout.empty() && layout.front().m_role == ibColumnRole::Discriminator && fields.size() == layout.size())
		for (size_t i = 1; i < layout.size(); ++i)
			if (ibPersistedTypeTag(layout[i].m_role) == tag)
				return AndFold(ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, fields[0]), constAt(0)),
					ibBinOp(op, ibColQ(mainQual, fields[i]), constAt(i)));
	const ibQueryBinOp strictOp =
		(op == ibQueryBinOp::Ge || op == ibQueryBinOp::Gt) ? ibQueryBinOp::Gt : ibQueryBinOp::Lt;

	ibQueryExprPtr pred;
	for (size_t i = 0; i < fields.size(); ++i) {
		const bool isLast = (i + 1 == fields.size());
		ibQueryExprPtr eq;
		for (size_t j = 0; j < i; ++j)
			eq = AndFold(eq, ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, fields[j]), constAt(j)));
		pred = OrFold(pred, AndFold(eq, ibBinOp(isLast ? op : strictOp, ibColQ(mainQual, fields[i]), constAt(i))));
	}
	return pred;
}

// The kinds a column keeps a field for, as their tags: a tagged column's primitives, enumeration and reference pair
// (once); a column of one field, the kind its type gives it — none when it gives none, or several.
std::vector<int> KindsOf(const ibBackendQueryColumn& col, const std::vector<ibColumnSlot>& layout)
{
	std::vector<int> kinds;
	if (!layout.empty() && layout.front().m_role == ibColumnRole::Discriminator) {
		for (const ibColumnSlot& slot : layout) {
			const int tag = ibPersistedTypeTag(slot.m_role);
			if (slot.m_role != ibColumnRole::ReferenceType
			    && (tag == ibFieldTypes_Boolean || tag == ibFieldTypes_Number || tag == ibFieldTypes_Date
			        || tag == ibFieldTypes_String || tag == ibFieldTypes_Enum || tag == ibFieldTypes_Guid || tag == ibFieldTypes_Reference))
				kinds.push_back(tag);
		}
		return kinds;
	}
	if (const ibBackendColumnRawDB* raw = col.AsRawColumn()) {
		switch (raw->GetRawType()) {
		case ibBackendColumnRawDB::RawType::Boolean:   kinds.push_back(ibFieldTypes_Boolean);   break;
		case ibBackendColumnRawDB::RawType::Number:    kinds.push_back(ibFieldTypes_Number);    break;
		case ibBackendColumnRawDB::RawType::Date:      kinds.push_back(ibFieldTypes_Date);      break;
		case ibBackendColumnRawDB::RawType::String:    kinds.push_back(ibFieldTypes_String);    break;
		case ibBackendColumnRawDB::RawType::Guid:
		case ibBackendColumnRawDB::RawType::Reference: kinds.push_back(ibFieldTypes_Reference); break;
		case ibBackendColumnRawDB::RawType::Blob:                                               break;
		}
		return kinds;
	}
	const ibTypeDescription& td = col.GetTypeDesc();
	if (td.GetClsidCount() == 1) {
		const ibClassId clsid = td.GetFirstClsid();
		kinds.push_back(IsReference(clsid) ? ibFieldTypes_Reference
		              : IsEnum(clsid)      ? ibFieldTypes_Enum
		                                   : ibColumnSpread::TagForValueType(ibValue::GetVTById(clsid)));
	}
	return kinds;
}

// Is a value of the column its ONE field? One of several kinds lies in as many, and a reference of several types is its type
// beside its key.
bool IsOneField(const ibBackendQueryColumn& col, const std::vector<ibColumnSlot>& layout)
{
	return KindsOf(col, layout).size() <= 1 && std::none_of(layout.begin(), layout.end(),
		[](const ibColumnSlot& slot) { return slot.m_role == ibColumnRole::ReferenceType && slot.m_severalTypes; });
}

// ⭐ TWO COLUMNS ARE COMPARED WITHIN A KIND — the rule a column and a value follow (DecomposeOrdered, ComparedFields),
// with a column on either side. A column of SEVERAL kinds keeps a field per kind beside its tag, the others holding
// placeholders, and its first field leads by the layout's order: `ON a.x = b.y` over two columns of no type compared
// their `_B`s — every row met every row, and under `>` none met any (Max, 2026-11-18). Such a column is compared per
// kind the other side has: the tag says the kind, the kind's fields compare — a reference by its pair, the type, then
// the key. A column of ONE kind is its one field, compared as it always was - but a moment, whose one kind lies in three,
// and a reference of several types: by its key alone an empty one of any type was equal to the empty one of another.
ibQueryExprPtr DecomposeColumnCompare(ibQueryBinOp op,
                                      const std::shared_ptr<const ibBackendQueryColumn>& lhs, const ibString& lhsQual,
                                      const std::shared_ptr<const ibBackendQueryColumn>& rhs, const ibString& rhsQual)
{
	const std::vector<ibColumnSlot> lLayout = DescribeColumnLayout(*lhs);
	const std::vector<ibColumnSlot> rLayout = DescribeColumnLayout(*rhs);
	const std::vector<int> lKinds = KindsOf(*lhs, lLayout);
	const std::vector<int> rKinds = KindsOf(*rhs, rLayout);
	const ibQueryExprPtr asWritten = ibBinOp(op, ibColQ(lhsQual, FirstSqlFieldOfColumn(lhs)), ibColQ(rhsQual, FirstSqlFieldOfColumn(rhs)));
	const bool moments = lhs->GetTypeValueDesc().ContainType(g_valuePointInTimeCLSID) && rhs->GetTypeValueDesc().ContainType(g_valuePointInTimeCLSID);
	if (!moments && IsOneField(*lhs, lLayout) && IsOneField(*rhs, rLayout))
		return asWritten;
	if (op == ibQueryBinOp::Ne)
		return ibNot(DecomposeColumnCompare(ibQueryBinOp::Eq, lhs, lhsQual, rhs, rhsQual));

	// Pairs of fields one after another: the first that differs decides, and the values are equal where all are.
	const ibQueryBinOp strictOp = (op == ibQueryBinOp::Ge || op == ibQueryBinOp::Gt) ? ibQueryBinOp::Gt : ibQueryBinOp::Lt;
	const auto inTurn = [op, strictOp](const std::vector<std::pair<ibQueryExprPtr, ibQueryExprPtr>>& pairs) -> ibQueryExprPtr {
		ibQueryExprPtr decided, same;
		for (size_t i = 0; i < pairs.size(); ++i) {
			const auto& [l, r] = pairs[i];
			decided = OrFold(decided, AndFold(same, ibBinOp(i + 1 == pairs.size() ? op : strictOp, l, r)));
			same = AndFold(same, ibBinOp(ibQueryBinOp::Eq, l, r));
		}
		return op == ibQueryBinOp::Eq ? same : decided;
	};

	// ⭐ TWO MOMENTS: the date, then the document at it. Compared by the date alone, two documents of one instant were neither before
	// nor after each other, and a border joined to what stands past it (`S.PointInTime > B.PointInTime`) missed them (2026-12-31).
	if (moments) {
		std::vector<std::pair<ibQueryExprPtr, ibQueryExprPtr>> pairs;
		for (const ibColumnRole role : { ibColumnRole::Date, ibColumnRole::ReferenceType, ibColumnRole::ReferenceId }) {
			const ibString l = FieldInRole(*lhs, role), r = FieldInRole(*rhs, role);
			if (l.IsEmpty() || r.IsEmpty())
				return asWritten;
			pairs.push_back({ ibColQ(lhsQual, l), ibColQ(rhsQual, r) });
		}
		return inTurn(pairs);
	}

	// ⭐ REFERENCES AND NOTHING ELSE ON BOTH SIDES: the type, then the key, with no word of the tag. UNDEFINED is among them — no
	// type and the zero key (BindAbsent) — so an equality stays one, with no OR beside it, and a base hashes it. A side whose
	// field is the key whole (a section's `Ref`) says its type nowhere, and the keys decide.
	const auto referencesAlone = [](const std::vector<ibColumnSlot>& layout, const std::vector<int>& kinds) {
		return kinds.size() == 1 && kinds.front() == ibFieldTypes_Reference
			&& (layout.empty() || layout.front().m_role != ibColumnRole::Discriminator || layout.size() == 3);
	};
	if (referencesAlone(lLayout, lKinds) && referencesAlone(rLayout, rKinds)) {
		const ibString lType = FieldInRole(*lhs, ibColumnRole::ReferenceType), rType = FieldInRole(*rhs, ibColumnRole::ReferenceType);
		if (lType.IsEmpty() || rType.IsEmpty())
			return asWritten;
		return inTurn({ { ibColQ(lhsQual, lType), ibColQ(rhsQual, rType) },
			{ ibColQ(lhsQual, FirstSqlFieldOfColumn(lhs)), ibColQ(rhsQual, FirstSqlFieldOfColumn(rhs)) } });
	}

	// One side's field of a kind, and the test that its row holds that kind — none for a column of one field.
	struct Side { const std::vector<ibColumnSlot>& layout; const ibString& qual; const std::shared_ptr<const ibBackendQueryColumn>& col; };
	const auto fieldOf = [](const Side& side, ibColumnRole role) -> ibQueryExprPtr {
		if (side.layout.empty() || side.layout.front().m_role != ibColumnRole::Discriminator)
			return role == ibColumnRole::ReferenceType ? nullptr : ibColQ(side.qual, FirstSqlFieldOfColumn(side.col));
		for (const ibColumnSlot& slot : side.layout)
			if (slot.m_role == role)
				return ibColQ(side.qual, slot.m_name);
		return nullptr;
	};
	const auto holds = [](const Side& side, int kind) -> ibQueryExprPtr {
		if (side.layout.empty() || side.layout.front().m_role != ibColumnRole::Discriminator)
			return nullptr;
		return ibBinOp(ibQueryBinOp::Eq, ibColQ(side.qual, side.layout.front().m_name), ibConst(ibValue(ibNumber(kind))));
	};
	const Side l{ lLayout, lhsQual, lhs };
	const Side r{ rLayout, rhsQual, rhs };

	ibQueryExprPtr any;
	for (const int kind : lKinds) {
		if (std::find(rKinds.begin(), rKinds.end(), kind) == rKinds.end())
			continue;
		ibQueryExprPtr compared;
		if (kind == ibFieldTypes_Reference) {
			const ibQueryExprPtr lKey = fieldOf(l, ibColumnRole::ReferenceId), rKey = fieldOf(r, ibColumnRole::ReferenceId);
			const ibQueryExprPtr lType = fieldOf(l, ibColumnRole::ReferenceType), rType = fieldOf(r, ibColumnRole::ReferenceType);
			if (lKey == nullptr || rKey == nullptr)
				continue;
			// A key of one field (a raw row key) stands for its own type: the key alone is compared.
			compared = lType == nullptr || rType == nullptr ? ibBinOp(op, lKey, rKey) : inTurn({ { lType, rType }, { lKey, rKey } });
		}
		else {
			const ibColumnRole role = kind == ibFieldTypes_Boolean ? ibColumnRole::Boolean
			                        : kind == ibFieldTypes_Number  ? ibColumnRole::Number
			                        : kind == ibFieldTypes_Date    ? ibColumnRole::Date
			                        : kind == ibFieldTypes_String  ? ibColumnRole::String
			                        : kind == ibFieldTypes_Guid    ? ibColumnRole::Guid
			                                                       : ibColumnRole::Enum;
			const ibQueryExprPtr lField = fieldOf(l, role), rField = fieldOf(r, role);
			if (lField == nullptr || rField == nullptr)
				continue;
			compared = ibBinOp(op, lField, rField);
		}
		any = OrFold(any, AndFold(AndFold(holds(l, kind), holds(r, kind)), compared));
	}
	// …and UNDEFINED, a kind of its own that keeps no field: its tag on both sides, where both may hold it.
	const ibQueryExprPtr lNothing = lhs->GetTypeValueDesc().GetClsidCount() != 1 ? holds(l, ibFieldTypes_Empty) : nullptr;
	const ibQueryExprPtr rNothing = rhs->GetTypeValueDesc().GetClsidCount() != 1 ? holds(r, ibFieldTypes_Empty) : nullptr;
	if (any != nullptr && lNothing != nullptr && rNothing != nullptr && op != strictOp)
		any = OrFold(any, AndFold(lNothing, rNothing));
	return any != nullptr ? any : asWritten;
}

// L3 filter op -> IR binary operator. Now the ONE op enum (Equal/NotEqual folded in from the retired
// ibComparisonType), so this maps the full set — no separate Eq/Ne path needed.
ibQueryBinOp FilterOpToBinOp(ibQueryFilterOp op)
{
	switch (op) {
	case ibQueryFilterOp::Equal:        return ibQueryBinOp::Eq;
	case ibQueryFilterOp::NotEqual:     return ibQueryBinOp::Ne;
	case ibQueryFilterOp::Like:         return ibQueryBinOp::Like;
	case ibQueryFilterOp::Less:         return ibQueryBinOp::Lt;
	case ibQueryFilterOp::LessEqual:    return ibQueryBinOp::Le;
	case ibQueryFilterOp::Greater:      return ibQueryBinOp::Gt;
	case ibQueryFilterOp::GreaterEqual: return ibQueryBinOp::Ge;
	// `In` is SET-valued and has no binary counterpart — BuildConditionExpr branches on it BEFORE calling
	// this, so the mapping is unreachable there. Listed only to keep the switch exhaustive (the Eq answer
	// would be wrong for a caller that skipped that branch, which is why no such caller may exist: the
	// dot-walk condOp path below is the only other user and the producer never emits a dot-walk `In`).
	case ibQueryFilterOp::In:           return ibQueryBinOp::Eq;
	}
	return ibQueryBinOp::Eq;
}

// L3 join-ON compare op -> IR binary op (1:1 — both enums list Eq/Ne/Lt/Le/Gt/Ge in the same order). Lets a
// co-located column-to-column THETA join render its real operator server-side instead of the forced Eq.
ibQueryBinOp JoinOpToBinOp(ibJoinCompareOp op)
{
	switch (op) {
	case ibJoinCompareOp::Eq: return ibQueryBinOp::Eq;
	case ibJoinCompareOp::Ne: return ibQueryBinOp::Ne;
	case ibJoinCompareOp::Lt: return ibQueryBinOp::Lt;
	case ibJoinCompareOp::Le: return ibQueryBinOp::Le;
	case ibJoinCompareOp::Gt: return ibQueryBinOp::Gt;
	case ibJoinCompareOp::Ge: return ibQueryBinOp::Ge;
	}
	return ibQueryBinOp::Eq;
}

// Aggregate function -> SQL name.
// …and the same job for a WINDOW's call, which has three more members than the folds — the ranking
// functions. One table, in the tier that owns SQL spelling.
ibString WindowFnName(ibQueryWindowFn fn)
{
	switch (fn) {
	case ibQueryWindowFn::Sum:       return ibT("SUM");
	case ibQueryWindowFn::Count:     return ibT("COUNT");
	case ibQueryWindowFn::Min:       return ibT("MIN");
	case ibQueryWindowFn::Max:       return ibT("MAX");
	case ibQueryWindowFn::Avg:       return ibT("AVG");
	case ibQueryWindowFn::RowNumber: return ibT("ROW_NUMBER");
	case ibQueryWindowFn::Rank:      return ibT("RANK");
	}
	return ibT("SUM");
}

ibString AggregateFnName(ibDataQueryBuilder::AggregateFn fn)
{
	switch (fn) {
	case ibDataQueryBuilder::AggregateFn::Sum:   return ibT("SUM");
	case ibDataQueryBuilder::AggregateFn::Count: return ibT("COUNT");
	case ibDataQueryBuilder::AggregateFn::Min:   return ibT("MIN");
	case ibDataQueryBuilder::AggregateFn::Max:   return ibT("MAX");
	case ibDataQueryBuilder::AggregateFn::Avg:   return ibT("AVG");
	}
	return ibT("SUM");
}

// ⭐ THE LEAST OR THE GREATEST OF A REFERENCE — `MAX(H.Partner)`, a field the same in every record of a group, taken
// without grouping by it. A figure is folded as one field; a reference is its type and its key, so it is folded FIELD BY
// FIELD, under the output's name and each role's suffix, and read back as the column it folds (ReadComputedOutputs). Of
// one kind, the key alone decides: the type beside it is that kind in every row. Folded as a figure it was one field
// read as a reference, and came back Undefined in every group (#868). A field that holds a reference among other types
// has no one order its fields could each be folded by — BuildAggregateQuery refuses it.
bool FoldsAReference(const ibDataQueryBuilder::AggregateItem& a)
{
	return (a.m_fn == ibDataQueryBuilder::AggregateFn::Min || a.m_fn == ibDataQueryBuilder::AggregateFn::Max)
		&& a.m_expr == nullptr && a.m_col != nullptr && a.m_col->GetTypeValueDesc().ContainKind(ibClassKind_Reference);
}

// ⭐⭐ WHAT THE FOLD OF THE STATEMENT BEING WRITTEN PUBLISHES, BY NAME — the provider's half of the lowering's aggregate
// sink (queryLowering.cpp, ibAggregateSink). A condition on the groups reads a fold by the name it is published under
// (ibQueryColumnExpr::OutputRef), and no engine but SQLite takes an output's name in a HAVING — so there the fold is
// written itself, the very call the projection writes for that name (#873: `HAVING SUM(A) + SUM(B) <> 0`).
//
// Armed around ONE HAVING's lowering, so a nested lowering cannot inherit it. Anywhere else an OutputRef names a column of
// a result that does not exist yet when SQL is written, and has none (BuildColumnExpr: nullptr).
static thread_local const std::map<ibString, ibQueryExprPtr>* t_aggregateOutputs = nullptr;

struct ibAggregateOutputsScope {
	explicit ibAggregateOutputsScope(const std::map<ibString, ibQueryExprPtr>* now)
		: m_prev(t_aggregateOutputs) { t_aggregateOutputs = now; }
	~ibAggregateOutputsScope() { t_aggregateOutputs = m_prev; }
	const std::map<ibString, ibQueryExprPtr>* m_prev;
};

// ibMetaIRBuilder — the GENERIC name-substitution primitives that turn query-native
// conditions / sorts (columns) into physical L2-1 ibQueryIR fragments. Per-family
// knowledge arrives through ibBackendQueryable, so catalog and register share ONE
// keyset with no fork. `mainQual` (default empty) qualifies the MAIN table's columns
// when a dot-walk join is present. (Declared here, before the co-located helpers that call it.)
class ibMetaIRBuilder {
public:
	// pathAsExists (WRITE path only): a dot-walk condition (m_path) becomes a correlated EXISTS instead of
	// being skipped. Reads pre-resolve the path to a JOIN in BuildPageIR, so they leave it false.
	static ibQueryExprPtr BuildFilterPredicate(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                           const std::vector<ibQueryCondition>& conditions,
	                                           const ibString& mainQual = ibEmptyString,
	                                           bool pathAsExists = false);
	// One door condition -> L2-1 expr (the per-leaf body shared by the AND-fold above and the tree below).
	static ibQueryExprPtr BuildConditionExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                         const ibQueryCondition& c,
	                                         const ibString& mainQual = ibEmptyString,
	                                         bool pathAsExists = false);
	// The full boolean WHERE TREE -> L2-1 expr (And/Or/Not/IsNull; leaves via BuildConditionExpr).
	static ibQueryExprPtr BuildPredicateExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                         const ibQueryPredicatePtr& predicate,
	                                         const ibString& mainQual = ibEmptyString,
	                                         bool pathAsExists = false);
	// A dot-walk RLS condition on the WRITE path -> a CORRELATED EXISTS (a write cannot JOIN). Scans the
	// reference-target chain, correlates the first hop back to the outer write row, and folds the leaf.
	// `negated`: the condition is asked NOT to hold of the row the walk reaches — which still requires that row.
	static ibQueryExprPtr BuildDotWalkExists(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                         const ibQueryCondition& c,
	                                         const ibString& mainQual,
	                                         bool negated = false);
	// NOT of a condition tree whose walks are EXISTS — pushed down to the walks, so the answer is SQL's own: a
	// field reached through a reference that reaches nothing is NULL, and neither it nor its negation holds.
	static ibQueryExprPtr BuildNegatedExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                       const ibQueryPredicatePtr& predicate,
	                                       const ibString& mainQual,
	                                       bool pathAsExists);
	// The terms of an AND or an OR as one expression — `negated`, as NOT makes them (De Morgan). The conditions put to
	// one field reached by one walk are asked of the row it reaches together.
	static ibQueryExprPtr BuildFoldExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                    const ibQueryPredicatePtr& predicate,
	                                    const ibString& mainQual,
	                                    bool pathAsExists, bool negated);
	// The condition a walk carries, put to the row the walk reached.
	static ibQueryExprPtr BuildReachedExpr(const std::shared_ptr<const ibBackendQueryable>& reached,
	                                       const ibQueryCondition& c,
	                                       const ibString& alias, bool negated);
	// The walk under it, for any test of the row the path ends at (IS NULL and REFS take it too): `test`
	// is handed that row's queryable and alias.
	static ibQueryExprPtr BuildPathExists(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                      const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
	                                      const ibString& mainQual,
	                                      const std::function<ibQueryExprPtr(const std::shared_ptr<const ibBackendQueryable>&, const ibString&)>& test);
	// An RLS `restrict … join …` SEMI-JOIN -> a CORRELATED EXISTS over the inner permission source: the outer
	// row passes iff a permitting row exists. `EXISTS(SELECT * FROM <inner> sj WHERE <inner Where over sj>
	// AND sj.<innerKey> <op> outer.<outerKey>)`. The inner's own conditions (incl. inner dot-walk -> nested
	// EXISTS via pathAsExists) ride along; `outerQual` qualifies the main-source correlation column, and `queryable`
	// is that source — a NOT IN on a server with no anti-join reads its keys (ibSqlFeatures::m_antiJoin).
	static ibQueryExprPtr BuildSemiJoinExists(const std::shared_ptr<const ibBackendQueryable>& queryable, const ibSemiJoinExists& sj,
	                                          const ibString& outerQual);
	// A COMPUTED-COLUMN expression (arithmetic / CASE) -> L2-1 expr (ibBinOp / ibCase; columns qualified
	// by mainQual, WHEN predicates via BuildPredicateExpr). For a projected computed column.
	static ibQueryExprPtr BuildColumnExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                      const ibQueryColumnExprPtr& expr,
	                                      const ibString& mainQual = ibEmptyString);
	// …as the operand of what takes a value of one kind (`kind`): a composite column in it is read by that kind's
	// field (FirstSqlFieldOfColumn), and the operator says the kind of its own operands. TYPE_EMPTY — of any kind.
	static ibQueryExprPtr BuildColumnExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                      const ibQueryColumnExprPtr& expr,
	                                      const ibString& mainQual, ibValueTypes kind);
	// conditions AND predicate-tree, AND-folded — the one WHERE a provider site builds from a spec.
	static ibQueryExprPtr BuildWhere(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                 const std::vector<ibQueryCondition>& conditions,
	                                 const ibQueryPredicatePtr& predicate,
	                                 const ibString& mainQual = ibEmptyString,
	                                 bool pathAsExists = false);
	static std::vector<ibQuerySortKey> BuildSortKeys(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                                 const std::vector<ibQuerySortItem>& sorts,
	                                                 bool reverse,
	                                                 const ibString& mainQual = ibEmptyString);
	static ibQueryExprPtr BuildAnchorPredicate(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                           const std::vector<ibQuerySortItem>& sorts,
	                                           const std::vector<ibValue>& values,
	                                           ibFetchDirection direction,
	                                           const ibString& mainQual = ibEmptyString);
	// …over the ORDER BY's own keys, each beside the anchor's value for it (`operands`, one per key, in the keys'
	// order and with their direction as asked — not as a backward walk flips it): what the one above folds its
	// columns into, and what a page ordered by a figure (a group's least value) is cut by.
	static ibQueryExprPtr BuildAnchorPredicate(const std::vector<ibQuerySortKey>& keys,
	                                           const std::vector<ibQueryExprPtr>& operands,
	                                           ibFetchDirection direction);
	static ibQueryExprPtr BuildParentRefPredicate(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                              const ibString& refDataField,
	                                              const ibValue& parentKey,
	                                              bool isTopLevel,
	                                              const ibString& mainQual = ibEmptyString);
	static ibQueryExprPtr BuildKeyInPredicate(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                          const std::vector<ibValue>& keyValues,
	                                          const ibString& mainQual = ibEmptyString);
};

// Read a SCALAR output column of a folded row off the L2-1 cursor by its projection ALIAS
// (SELECT qual.field AS alias). A single projected field, no _TYPE/_RRRef spread, so this covers
// primitive + raw columns only (a reference / enum key is read through its spread, RunRollupTotals).
//
// ⭐ A RAW COLUMN IS ASKED, NOT DECODED HERE. It reads itself by its declared type, and the switch
// that used to stand in this function was that same one written a second time — with a difference
// nobody could see from the callsite: a GUID key came back as a STRING here while the column writes
// and reads it as sixteen bytes, so an identity read through this door was not the identity the same
// column had bound. The alias IS the field name to the cursor, which is exactly what ReadValue takes.
//
// The primitive branch below stays, and stays here: a metadata column projected by the fold is ONE
// field under the alias, so asking the column would send it through the codec's full
// spread and look for `<alias>_TYPE` fields the projection never wrote.
ibValue ReadScalarByAlias(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias,
                          const ibMetaData* metaData, ibQueryResult& cursor)
{
	ibValue v;
	// ⭐⭐ NOTHING THERE IS *NULL*, and it has to be asked before it is read. A field projected under
	// an alias carries no `_TYPE` beside it, so absence has no spelling in the value itself: read as a
	// date, a NULL is the empty date (and before the date was the engine's own, an invalid wxDateTime
	// that stopped the program); read as a number it is a silent zero. The fold in memory answers this case with a real NULL (ibAggAcc::Result) — the
	// server road owes the same answer, or one query means two things by where it ran.
	if (cursor.IsResultNull(alias)) {
		v.SetType(ibValueTypes::TYPE_NULL);
		return v;
	}
	if (col->IsRawColumn()) {
		col->ReadValue(alias, metaData, v, cursor);
		return v;
	}
	const ibTypeDescription& td = col->GetTypeDesc();
	if      (td.ContainType(ibValueTypes::TYPE_NUMBER))  v = cursor.GetResultNumber(alias);
	else if (td.ContainType(ibValueTypes::TYPE_DATE))    v = cursor.GetResultDate(alias);
	else if (td.ContainType(ibValueTypes::TYPE_BOOLEAN)) v = cursor.GetResultBool(alias);
	else                                                 v = cursor.GetResultString(alias);
	return v;
}

// --- a composite's join: its leaves, their owners, its FROM ------------------------------------

// ⛔ THE AUTO-JOIN KEY DERIVATION STOOD HERE, and it is gone with the thing that fed it.
//
// It answered the question "these two tables were joined with no ON — which columns did the author
// mean?" by looking for a column on one side whose reference resolves to the other. That question no
// longer exists: a JOIN in this language always carries its ON, and two tables with nothing said
// between them are a PRODUCT written with a comma. The only producer of a keyless, non-cross join
// node was `ibDataQueryBuilder::Join(queryable, kind, alias)`, removed with it.
//
// Worth remembering WHY it went rather than just that it did: the derivation made the same query text
// mean different things depending on what the metadata happened to hold — add a reference between two
// catalogs and a query that multiplied them yesterday joins them today, silently.

// ONE join node's keys — explicit on-columns, and nothing else. False when they are not both there
// (a cross join, or a computed ON — then a side is its expression, BuildColocatedFrom).
bool ResolveNodeKeys(const std::shared_ptr<ibQueryNode>& node, std::shared_ptr<const ibBackendQueryColumn>& onL, std::shared_ptr<const ibBackendQueryColumn>& onR)
{
	onL = node->m_on.m_colL; onR = node->m_on.m_colR;
	return onL != nullptr && onR != nullptr;
}

using ColocatedLeaves = std::vector<std::shared_ptr<const ibBackendQueryable>>;

// Collect the Source-leaf queryables of a JOIN tree (DFS). False if any leaf is non-Source (a Union
// subtree) or null — a composite's join sides are sources or joins (ibComposedQueryable).
bool CollectColocatedLeaves(const std::shared_ptr<ibQueryNode>& node, ColocatedLeaves& out)
{
	if (node == nullptr) return false;
	if (node->m_kind == ibQueryNode::Kind::Source) {
		if (node->m_queryable == nullptr) return false;
		out.push_back(node->m_queryable);
		return true;
	}
	if (node->m_kind == ibQueryNode::Kind::Join)
		return CollectColocatedLeaves(node->m_left, out) && CollectColocatedLeaves(node->m_right, out);
	return false;
}

// The leaf owning a column (by name); null if none. Leaves are distinctly QUALIFIED, so ownership is
// unambiguous for qualification.
std::shared_ptr<const ibBackendQueryable> ColocatedOwner(const ColocatedLeaves& leaves, const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	// 🛑⭐⭐ TWO LEAVES CAN BOTH CLAIM ONE COLUMN, AND THIS LOOP GIVES IT TO THE FIRST. A real defect,
	// left standing on purpose after two attempts to fix it here were measured and reverted — the
	// reasoning is kept so the third attempt starts further along than the first two did.
	//
	// `ContainColumn` decides by MODEL-ID, on a premise written over it: *"the model-id (attribute
	// metaId) is application-unique, so each column belongs to exactly one"*. True of attributes, and
	// FALSE of the sources that REPUBLISH them. A register's derived surfaces (Balance, Turnovers,
	// the totals bundle) publish the register's attributes AS THEMSELVES, metaId included — and
	// deliberately so, because that id is the contract a composed `Value(dimension)` read arrives by
	// (registerQueryLowering.h says it in as many words). Two surfaces in one query therefore each
	// answer yes about the other's column.
	//
	// MEASURED 2026-09-09, and it is the silent kind:
	//     SELECT B.Goods, B.QuantityBalance, T.Goods, T.QuantityTurnover
	//     FROM …GoodsInWarehouses.Balance(, ) AS B
	//     LEFT JOIN …GoodsInWarehouses.Turnovers(&from, &to, , ) AS T ON T.Goods = B.Goods
	// over a period with NO movements (the same Turnovers read ALONE returns 0 rows) renders as
	//     …Balance.fld1067 AS ocol0, …Balance.fld1067 AS ocol2
	// so `T.Goods` — written with its alias, and resolved correctly against T — is projected off B.
	// The unmatched side of an outer join shows the matched side's item, the figures beside it are
	// right, and nothing looks wrong.
	//
	// ⚠ WHAT WAS TRIED, AND WHY IT IS NOT ENOUGH. Answering by the exact column OBJECT first (the
	// column handed in here came from the source the author NAMED, so its identity is already exact)
	// does fix the SQL: `ocol2` then reads Turnovers. It is still not the cure — the reference cells
	// come back EMPTY on both sides, with the figures still right, so the routing is only one half of
	// what a reference needs. Preferring an owner that carries metadata does not change that either.
	// Both were built, measured on a live base and reverted the same evening.
	//
	// 🛑 AND THE OBVIOUS CURE IS CLOSED: renumbering a surface's republished attributes would break
	// the contract above. Whoever takes this next should start from what a REFERENCE is assembled
	// from after the routing is right — three fields, a type table and a presentation — rather than
	// from ownership again; ownership is where it shows, not where it lives.
	// ⭐⭐ THE EXACT OBJECT FIRST, and only then the question that has to reason.
	//
	// `ContainColumn` decides by MODEL-ID, on a premise written over it: *"the model-id (attribute
	// metaId) is application-unique, so each column belongs to exactly one"*. True of attributes, and
	// FALSE of the sources that REPUBLISH them — a register's derived surfaces (Balance, Turnovers,
	// the totals bundle) publish the register's attributes AS THEMSELVES, metaId included, because
	// that id is the contract a composed `Value(dimension)` read arrives by. Two surfaces in one
	// query therefore each answer yes about the other's column, and a first-match loop hands it to
	// whichever came first.
	//
	// The column arriving here came from the source the author NAMED — ResolveColumnSingle asks that
	// source by alias — so its identity is already exact. It only had to be asked for.
	//
	// MEASURED with a probe on this very decision (2026-09-09), which is what settled it after three
	// rebuilds spent on hypotheses:
	//     col 'Goods' id=1067 -> | Balance [by-id] meta=yes | Turnovers [object] meta=yes   (T.Goods)
	//     col 'Goods' id=1067 -> | Balance [object] meta=yes | Turnovers [by-id] meta=yes   (B.Goods)
	// Both claim it; the OBJECT answers correctly in both directions; and `meta=yes` everywhere,
	// which retired a second hypothesis in the same line.
	//
	// The id road stays underneath for the callers that legitimately pass an equivalent column
	// rather than the object itself (a locally-made twin — derivedStateBuilder).
	for (const std::shared_ptr<const ibBackendQueryable>& q : leaves)
		if (q != nullptr)
			for (const std::shared_ptr<const ibBackendQueryColumn>& c : q->GetQueryColumns())
				if (c == col) return q;

	for (const std::shared_ptr<const ibBackendQueryable>& q : leaves)
		if (q != nullptr && q->ContainColumn(col)) return q;

	return nullptr;
}

// ⭐⭐ WHAT QUALIFIES THIS SOURCE'S COLUMNS IN SQL — one answer, given here, taken by every road.
//
// It used to be `GetQueryTableName()` written out at a dozen call sites, which was right only while
// no table could appear twice. A SECOND READING of one table cannot be qualified by the table name —
// both readings answer to it — so it is scanned as `T AS b` and its columns say `b`. The source knows
// which it is (GetQueryTableAlias); nobody else has to.
ibString ColocatedQualOf(const std::shared_ptr<const ibBackendQueryable>& q)
{
	if (q == nullptr)
		return ibString();
	const ibString alias = q->GetQueryTableAlias();
	return alias.IsEmpty() ? q->GetQueryTableName() : alias;
}

// A column reads back as ONE scalar field (primitive / raw) — no _TYPE/_RRRef spread, so no
// reference / enum (those are reassembled from their spread).
bool ScalarReadable(const std::shared_ptr<const ibBackendQueryColumn>& col, const ColocatedLeaves& leaves)
{
	if (col == nullptr)     return false;
	if (col->IsRawColumn()) return true;
	// A column that lies in fields and has no value field among them — a journal's document type, in its reference's
	// type field — is made by its own read out of them, as a reference is.
	if (!DescribeColumnLayout(*col).empty() && ColumnValueSlots(*col).empty()) return false;
	if (ibColumnCodec::HasReference(*col))                            return false;   // reference -> rehydration needed
	if (col->GetTypeDesc().ContainType(ibValueTypes::TYPE_ENUM))     return false;   // enum -> variant reconstruction
	return true;
}

// A column's qualifier = that of the leaf which owns it (leaves distinctly qualified -> unambiguous).
ibString ColocatedQual(const ColocatedLeaves& leaves, const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	return ColocatedQualOf(ColocatedOwner(leaves, col));
}

// ⭐⭐ WHAT A SOURCE IS READ FROM — asked of the SOURCE, in one place, by every road in this file.
//
// A source is not always a table. A register's Balance or BalanceAndTurnovers is a READING over the
// totals surface — an aggregate whose as-of date no view can hold — and it answers with a derived
// table. Its `GetQueryTableName()` is the name of the SHAPE it publishes, which for
// `…_BalanceAndTurnovers` is a name the schema deliberately never creates: it exists to key a
// column-set cache, not to be selected from.
//
// 🛑 THE QUESTION WAS ASKED ON ONE ROAD OUT OF FOUR. The rollup path learnt it on 2026-08-22
// ("built ibScan(name) unconditionally … the engine was right; the statement was ours"), and the
// three beside it went on scanning the name. What that cost, measured live on 2026-09-02: reading
// the stock balance of a warehouse application produced
// `SELECT * FROM …_Balance ORDER BY fld1043_D` — a scan of the balance surface, ordered by a period
// column that surface deliberately does not have, and Firebird refused it; the neighbouring reading
// asked for `…_BalanceAndTurnovers` and was told there is no such table. Turnovers worked, because
// its shape happens to be a real view with those columns in it.
//
// One question, one answer, four callers. A road that cannot ask is a road that will be wrong the
// first time a source stops being a table.
//
// A source read under an alias of its own (`T AS b`) is asked by the alias, which is what its columns are qualified
// by, and scanned under it. That reading was answered beside this door and scanned by the name alone: a
// BalanceAndTurnovers joined on the right met the table no schema creates (#832).
ibQueryRelPtr SourceRelationOf(const std::shared_ptr<const ibBackendQueryable>& queryable, const ibString& table,
	const ibString& alias = ibEmptyString)
{
	if (queryable != nullptr)
		if (ibQueryRelPtr rel = queryable->GetSourceRelation(alias.IsEmpty() ? table : alias))
			return rel;
	return ibScan(table, alias);
}

// Build the L2-1 FROM tree (nested ibJoin) from the L3 join node — RECURSIVE, any depth. A Source ->
// ibScan(table); a Join -> its two children joined on the node's resolved keys, qualified by the
// owning leaf's table. Every join kind per node. The FROM a composite's join is read over (ibComposedQueryable).
ibQueryRelPtr BuildColocatedFrom(const std::shared_ptr<ibQueryNode>& node, const ColocatedLeaves& leaves)
{
	if (node->m_kind == ibQueryNode::Kind::Source) {
		// ⭐ A SECOND READING OF ONE TABLE IS SCANNED UNDER ITS OWN NAME — `T AS b`, which is what its
		// columns are then qualified by (ColocatedQualOf). L2-1 has taken an alias on a scan all
		// along; what was missing was anyone to give it one.
		// A source may BE a derived table rather than a table — a register's balance is an
		// aggregate over its totals view, parameterised by a date that no view can hold. Asking
		// keeps the join in SQL; assuming a table name would force the whole thing into RAM first.
		// One door for both: a reading under an alias is asked as one without it is (#832).
		const ibQueryRelPtr source = SourceRelationOf(node->m_queryable, node->m_queryable->GetQueryTableName(),
			node->m_queryable->GetQueryTableAlias());
		// …and one with a restriction of its own as the rows that meet it, under the same name (ibQueryNode::m_restriction).
		if (!node->m_restriction)
			return source;
		const ibString qual = ColocatedQualOf(node->m_queryable);
		const ibQueryExprPtr where = ibDbTableProvider::BuildPredicateIR(node->m_queryable, node->m_restriction, qual);
		if (where == nullptr)
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
				_("a restriction of access names a field no source of the reading has"));
		return ibSubquery(ibFilter(source, where), qual);
	}

	ibQueryRelPtr left  = BuildColocatedFrom(node->m_left,  leaves);
	ibQueryRelPtr right = BuildColocatedFrom(node->m_right, leaves);

	std::shared_ptr<const ibBackendQueryColumn> onL, onR;
	ResolveNodeKeys(node, onL, onR);
	// ⭐ EVERY KIND THE LANGUAGE WRITES — a composite is a source now (ibComposedQueryable), and the gate that kept RIGHT,
	// FULL and CROSS to the stitch in memory went with the three roads it guarded. L2-1 has had all four all along.
	ibQueryJoinType jt = ibQueryJoinType::Inner;
	switch (node->m_joinKind) {
	case ibQueryJoinKind::Inner: jt = ibQueryJoinType::Inner; break;
	case ibQueryJoinKind::Left:  jt = ibQueryJoinType::Left;  break;
	case ibQueryJoinKind::Right: jt = ibQueryJoinType::Right; break;
	case ibQueryJoinKind::Full:  jt = ibQueryJoinType::Full;  break;
	}
	// The ON operator is the join's real compare op — Eq (the common case) OR a theta (a.x > b.y), each side a column
	// or an expression.
	// ⭐⭐ EACH SIDE IS QUALIFIED BY ITS OWN SIDE OF THE NODE, not by whoever owns the column.
	//
	// `ColocatedOwner` answers "which leaf has this column" — and that question has NO single answer
	// when both sides read the SAME register through different virtual tables: `Balance` and
	// `Turnovers` publish the very same column objects (the register's Goods, its Warehouse), so the
	// search finds whichever leaf comes first and uses it for BOTH sides.
	//
	// 🛑 The statement then reads `ON (Balance.fld1067_RRRef = Balance.fld1067_RRRef)` — X = X, true
	// for every pair — and a stock statement joining balances to turnovers came back as a product:
	// 49 rows where 7 were asked for, each balance against every turnover (measured 2026-09-04).
	// The tables were distinct, which is what the co-location gate checks; the COLUMNS were not.
	//
	// The node knows what the owner search cannot: which subtree each key belongs to.
	auto qualOfSide = [&leaves](const std::shared_ptr<ibQueryNode>& side, const std::shared_ptr<const ibBackendQueryColumn>& col) -> ibString {
		ColocatedLeaves sideLeaves;
		if (side != nullptr && CollectColocatedLeaves(side, sideLeaves))
			for (const std::shared_ptr<const ibBackendQueryable>& q : sideLeaves)
				if (q != nullptr && q->ContainColumn(col))
					return ColocatedQualOf(q);
		return ColocatedQual(leaves, col);   // single-sided key: the old answer is the only one
	};

	// …AND A SIDE THAT IS AN EXPRESSION (`ON a.x + 1 = b.y`) is lowered over the leaf it reads, qualified by that leaf —
	// a column of its side's subtree names it; one with no column at all is the side's first leaf's.
	auto exprOfSide = [](const std::shared_ptr<ibQueryNode>& side, const ibQueryColumnExprPtr& expr) -> ibQueryExprPtr {
		ColocatedLeaves sideLeaves;
		if (expr == nullptr || side == nullptr || !CollectColocatedLeaves(side, sideLeaves) || sideLeaves.empty())
			return nullptr;
		std::shared_ptr<const ibBackendQueryColumn> column;
		ibProvider::GatherColumnExprColumns(expr, [&column](const std::shared_ptr<const ibBackendQueryColumn>& read) {
			if (column == nullptr)
				column = read; });
		std::shared_ptr<const ibBackendQueryable> owner = sideLeaves.front();
		if (column != nullptr)
			for (const std::shared_ptr<const ibBackendQueryable>& q : sideLeaves)
				if (q != nullptr && q->ContainColumn(column)) { owner = q; break; }
		return ibMetaIRBuilder::BuildColumnExpr(owner, expr, ColocatedQualOf(owner));
	};
	auto sideOf = [&](const std::shared_ptr<ibQueryNode>& side, const std::shared_ptr<const ibBackendQueryColumn>& col,
	                  const ibQueryColumnExprPtr& expr) -> ibQueryExprPtr {
		if (col != nullptr)
			return ibCol(qualOfSide(side, col), FirstSqlFieldOfColumn(col));
		return exprOfSide(side, expr);
	};
	// 🛑 A PART OF THE ON THAT CANNOT BE WRITTEN IS REFUSED, never left out: dropped, it widens the join to rows nobody
	// asked to meet.
	auto refuse = []() {
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
			_("a join condition names neither a column nor an expression on one of its sides"));
	};

	// CROSS JOIN, or ON TRUE — every pair; L2-1 has no join without an ON, so it says one that holds for all. Its left
	// side is a number of one digit: two constants face no column, and Firebird typed neither `?` — `ON (? = ?)` was
	// refused, SQL -804 "Data type unknown", for every join on TRUE (2026-12-21).
	if (node->m_on.m_cross)
		return ibJoin(left, right, ibBinOp(ibQueryBinOp::Eq, ibCast(ibConst(ibValue(ibNumber(1))), ibTypeNumber(1, 0)),
			ibConst(ibValue(ibNumber(1)))), jt);

	// A column against a column is compared within a kind (DecomposeColumnCompare); a side that is an expression, as written.
	auto compareSides = [&](ibQueryBinOp op, const std::shared_ptr<const ibBackendQueryColumn>& colL, const ibQueryColumnExprPtr& exprL,
	                        const std::shared_ptr<const ibBackendQueryColumn>& colR, const ibQueryColumnExprPtr& exprR) -> ibQueryExprPtr {
		if (colL != nullptr && colR != nullptr)
			return DecomposeColumnCompare(op, colL, qualOfSide(node->m_left, colL), colR, qualOfSide(node->m_right, colR));
		const ibQueryExprPtr lhs = sideOf(node->m_left,  colL, exprL);
		const ibQueryExprPtr rhs = sideOf(node->m_right, colR, exprR);
		if (lhs == nullptr || rhs == nullptr)
			refuse();
		return ibBinOp(op, lhs, rhs);
	};
	// …after the pairs that decide before it (ibJoinKeyPart::m_before), each where all the ones before it are equal.
	auto inTurn = [&](const ibJoinKeyPart& part, ibQueryExprPtr compared) -> ibQueryExprPtr {
		const ibQueryBinOp op = JoinOpToBinOp(part.m_op);
		const ibQueryBinOp strictOp = op == ibQueryBinOp::Ge || op == ibQueryBinOp::Gt ? ibQueryBinOp::Gt : ibQueryBinOp::Lt;
		for (auto by = part.m_before.rbegin(); by != part.m_before.rend(); ++by)
			compared = OrFold(compareSides(strictOp, by->m_colL, by->m_exprL, by->m_colR, by->m_exprR),
				AndFold(compareSides(ibQueryBinOp::Eq, by->m_colL, by->m_exprL, by->m_colR, by->m_exprR), compared));
		return compared;
	};
	ibQueryExprPtr on = inTurn(node->m_on, compareSides(JoinOpToBinOp(node->m_on.m_op), onL, node->m_on.m_exprL, onR, node->m_on.m_exprR));

	// ⭐ A SIDE THAT IS ITS OWN TABLE'S KEY IS SAID WHOLE, as the index holds it — the reason and the
	// constants of SelfReferenceMatch. `JOIN Catalog.Employees AS E ON E.Ref = A.Employee` compared the guid
	// alone and read the catalog through once per row of the other side. Only for an EQUALITY, and only
	// where a side IS such a key: the constants hold for every row of THAT table and filter nothing, while
	// the same two fields of an ordinary reference column may be empty in a row the join must still match.
	//
	// ⭐ THE SIDE THAT FACES THE KEY SAYS ITS OWN TWO WITH IT. A row's key is never empty, so whatever equals it is a
	// reference of that class and the constants hold for every row that matches — and they stand in the index of the facing
	// side between the guid and what follows it (a register's `_KIX`, a totals' `_CL`: the guid, the class, the unit, the
	// period). Without them that index was entered by the guid alone, and Firebird put the period's own index beside it: a
	// department's rates walked every record up to the date once a person, 5 s for 800 (measured 2026-12-23).
	if (JoinOpToBinOp(node->m_on.m_op) == ibQueryBinOp::Eq && onL != nullptr && onR != nullptr) {
		auto keyPrefixOfSide = [](const std::shared_ptr<ibQueryNode>& side, const std::shared_ptr<const ibBackendQueryColumn>& col) -> ibQueryExprPtr {
			ColocatedLeaves sideLeaves;
			if (side != nullptr && CollectColocatedLeaves(side, sideLeaves))
				for (const std::shared_ptr<const ibBackendQueryable>& q : sideLeaves)
					if (q != nullptr && q->ContainColumn(col))
						return RowKeyColumn(q) == col ? RowKeyIndexPrefix(col, ColocatedQualOf(q)) : nullptr;
			return nullptr;
		};
		ibQueryExprPtr keyL = keyPrefixOfSide(node->m_left, onL), keyR = keyPrefixOfSide(node->m_right, onR);
		if (keyL != nullptr && keyR == nullptr)
			keyR = RowKeyIndexPrefix(onR, qualOfSide(node->m_right, onR));
		else if (keyR != nullptr && keyL == nullptr)
			keyL = RowKeyIndexPrefix(onL, qualOfSide(node->m_left, onL));
		on = AndFold(AndFold(keyL, keyR), on);
	}

	// …AND THE REST OF A COMPOSITE KEY, ANDed into the same ON. Two readings of one register meet on
	// the item AND the warehouse; written to the server that is one `ON a = b AND c = d`, which every
	// dialect renders. Each side keeps ITS OWN leaf's qualification, exactly as the first pair does.
	for (const auto& part : node->m_on.m_alsoOn) {
		// …WITH ITS OWN COMPARISON. `ON B.Currency = A.Currency AND B.Period > A.Period` is one ON
		// with two parts that say different things; rendering the second as an equality would answer
		// a question nobody asked, and silently.
		on = ibBinOp(ibQueryBinOp::And, on,
			inTurn(part, compareSides(JoinOpToBinOp(part.m_op), part.m_colL, part.m_exprL, part.m_colR, part.m_exprR)));
	}
	return ibJoin(left, right, on, jt);
}

// The type of an expression that is ONE field holding values of one primitive type; empty where it is not, or none can say.
static ibTypeDescription ScalarTypeOf(const ibQueryColumnExpr& e)
{
	switch (e.m_kind) {
	case ibQueryColumnExprKind::Column: {
		const ibTypeDescription type = e.m_col != nullptr && e.m_field.IsEmpty() && !ibIsTaggedColumn(*e.m_col)
			? e.m_col->GetTypeValueDesc() : ibTypeDescription();
		return ibIsPlainScalarType(type) ? type : ibTypeDescription();
	}
	case ibQueryColumnExprKind::Arith:
		return e.m_arith != ibQueryColumnArithOp::Concat ? ibTypeDescription(g_valueNumberCLSID, ibTypeDescription::ibTypeData(0, 0))
			: ibTypeDescription(g_valueStringCLSID, ibTypeDescription::ibTypeData(static_cast<unsigned short>(0)));
	case ibQueryColumnExprKind::DateDiff:
	case ibQueryColumnExprKind::DatePart:
		return ibTypeDescription(g_valueNumberCLSID, ibTypeDescription::ibTypeData(0, 0));
	case ibQueryColumnExprKind::Substring:
		return ibTypeDescription(g_valueStringCLSID, ibTypeDescription::ibTypeData(static_cast<unsigned short>(0)));
	default:
		return ibTypeDescription();
	}
}
} // namespace

// ⭐⭐ THE ROW KEY IS THE PRIMARY KEY, ASKED FOR AS ONE.
//
// This used to read the LAST item of the identity sort and call it the key — "the identity's tail is
// the unique tiebreaker, so for a catalog it IS the uuid column". True while that sort ended with the
// key, and silently false the moment a source gained an ordering of its own: an enumeration sorts by
// Order first and by its reference second, so the tail became a NUMBER, and everything that took a
// key from here took a number instead. The same guess stood in six manager reads and cost a day.
//
// The primary key is the authority on what identifies a row, it is asked by name, and no rearranged
// sort can move it. A source with a COMPOSITE key (a register: recorder + line + period) has no single
// row-key column, and answering nullptr is correct — those paths (row-key condition, key-IN) are
// single-key by construction and a register never takes them.
std::shared_ptr<const ibBackendQueryColumn> RowKeyColumn(const std::shared_ptr<const ibBackendQueryable>& queryable)
{
	if (queryable == nullptr)
		return nullptr;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys = queryable->GetPrimaryKeyColumns();
	return keys.size() == 1 ? keys.front() : nullptr;
}

// ⭐⭐ A COMPUTED OUTPUT THAT ANSWERS WITH A COMPOSITE VALUE, RECOGNISED BY ITS SHAPE. A `CASE` whose arms
// are all the SAME composite column — and, where an arm says nothing at all, a NULL, which
// abstains — answers with a value of that column's type. Such an output cannot ride ONE field: a reference
// is a tag, a target type and a key, and reduced to its first value field it is the bytes of a guid with
// nothing beside them to rebuild it from (technology journal, 2026-09-24: `THEN Acc.fld1115_RRRef … AS
// out_A`). It is projected as the SPREAD instead, and the result is told so — the two sites ask THIS, so
// what is projected and what is read back cannot drift apart.
//
// ⭐ …AND ONE WHOSE ARMS ANSWER WITH VALUES OF DIFFERENT TYPES — a placeholder for the joined value that is missing,
// `CASE WHEN … THEN "no folder" ELSE G.Parent END` — is a composite of them all: a column of every type an arm gives,
// laid out as any such column is, the tag first. Reduced to one field, the string and the reference's key shared it,
// and the reference came back as the bytes of its key (#750, checked live 2026-12-04). An arm that is a value is one
// of the types too, written into the spread as a write of that column writes it (ExprSpreadFields); every column arm
// carries its own tag, or there is nothing to say which type a row holds.
//
// ⭐ …AND AN ARM THAT IS A CASE ANSWERS WITH ITS OWN ARMS, so they are this one's: `ISNULL(ISNULL(a, b), c)`, an ISNULL of
// an account's dimension asked by kind (the CASE over the slots, ConditionExprOnPass). Taken for one scalar, the outer
// CASE compared a reference's key with a number: every row of the balance was dropped, by `=` and by `<>`, with nothing
// said; selected, the reference came back as nothing (#1007).
//
// ⭐ …AND UNDEFINED IS A VALUE OF ITS OWN TYPE, an arm's or the whole output's: a column that may hold it says so, and its
// tag reads back as Undefined. Beside it an arm of one scalar field — a number computed, a field with no tag — is one of
// the types as well (ScalarTypeOf). Taken for an arm that abstains, it was written as the unset value of the other arms' type,
// and `CASE WHEN … THEN R.Kind ELSE UNDEFINED END` came back as an empty reference; standing alone, as Null (#1021).
//
// ⭐ …AND NO ARM NEEDS TO BE A COLUMN: the types the arms give are the types it holds, whatever gives them. Asked only where a
// column stood among them, `CASE WHEN … THEN &One ELSE &Two END` over two references came back as Null and was equal to
// neither, a cut text beside a reference as a letter of its key, and a number beside a text as that number's text (2026-12-31).
//
// Null for anything else, and then the single-field road stands exactly as before: arms of one primitive type, an
// arithmetic, a window. Nothing this walk does not fully understand is half-served.
//
// Asked by the lowering too, of what a nested query publishes (resultSource.h), so it is not this file's alone.
std::shared_ptr<const ibBackendQueryColumn> ExprSpreadColumn(const ibQueryColumnExprPtr& e)
{
	if (e == nullptr || (e->m_kind != ibQueryColumnExprKind::Case
			&& !(e->m_kind == ibQueryColumnExprKind::Const && e->m_const.GetType() == ibValueTypes::TYPE_EMPTY)))
		return nullptr;

	std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns;
	std::vector<ibValue> values;
	std::vector<ibTypeDescription> scalars;
	bool agree = true, undefined = false;
	const std::function<bool(const ibQueryColumnExprPtr&)> arm = [&](const ibQueryColumnExprPtr& a) -> bool {
		if (!a)
			return true;   // no ELSE at all — nothing to disagree with
		if (a->m_kind == ibQueryColumnExprKind::Case)
			return std::all_of(a->m_cases.begin(), a->m_cases.end(), [&arm](const auto& wt) { return arm(wt.second); })
				&& arm(a->m_else);
		if (a->m_kind == ibQueryColumnExprKind::Const) {
			const ibValueTypes vt = a->m_const.GetType();
			if (vt == ibValueTypes::TYPE_EMPTY)
				undefined = true;
			else if (vt != ibValueTypes::TYPE_NULL)
				values.push_back(a->m_const);
			return true;
		}
		if (const ibTypeDescription scalar = ScalarTypeOf(*a); scalar.IsOk()) {
			scalars.push_back(scalar);   // one scalar field — the ordinary projection is already right for it, unless UNDEFINED stands beside
			return true;
		}
		if (a->m_kind != ibQueryColumnExprKind::Column || a->m_col == nullptr || !a->m_field.IsEmpty())
			return false;
		if ((a->m_col->IsRawColumn() || a->m_col->GetColumnKind() == ibBackendQueryColumn::Kind::Computed) && !ibIsTaggedColumn(*a->m_col))
			return false;
		// Two arms of different spreads are two shapes, and a column is one — of different widths too: the first would read the
		// other's value to its own decimals.
		if (!columns.empty())
			agree = agree && columns.front()->IsRawColumn() == a->m_col->IsRawColumn()
				&& columns.front()->GetTypeValueDesc() == a->m_col->GetTypeValueDesc();
		columns.push_back(a->m_col);
		return true;
	};

	if (!arm(e))
		return nullptr;
	if (agree && !columns.empty() && values.empty() && scalars.empty() && !undefined)
		return columns.front();

	// The composite: the type that holds every value an arm may give — a column's, a computed field's, a constant's.
	ibTypeDescription type;
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : columns) {
		if (!ibIsTaggedColumn(*col))
			return nullptr;   // no tag of its own — a moment, a field of another column's
		const ibTypeDescription& td = col->GetTypeValueDesc();
		if (td.GetClsidCount() == 0)
			return nullptr;   // a column of no type is the widest composite already, and laid out as no other
		type = type.IsOk() ? type.Union(td) : td;
	}
	for (const ibTypeDescription& scalar : scalars)
		type = type.IsOk() ? type.Union(scalar) : scalar;
	for (const ibValue& value : values) {
		const int tag = ibColumnSpread::TagForValue(value);
		if (tag != ibFieldTypes_Boolean && tag != ibFieldTypes_Number && tag != ibFieldTypes_Date && tag != ibFieldTypes_String
		    && tag != ibFieldTypes_Enum && tag != ibFieldTypes_Reference)
			return nullptr;   // an object no field of a column holds
		type = type.IsOk() ? type.Union(ibLowering::TypeOfValue(value)) : ibLowering::TypeOfValue(value);
	}
	if (undefined)
		type.AppendMetaType(g_valueUndefinedCLSID);
	else if (type.GetClsidCount() == 0 || ibIsPlainScalarType(type))
		return nullptr;   // one type after all — a string beside a string is the field it is
	return std::make_shared<ibTempColumn>(ibT("Case"), type, 0, columns.empty() ? nullptr : columns.front()->GetMetaData());
}
namespace {

// …AND ITS FIELDS: the expression once per field of the spread, by ROLE, in the spread's order — what a projection
// writes under the output's label and the role's suffix, and what a GROUP BY groups by. Each arm gives its field of
// that role; a role its column has not, as a write of a value of another type leaves it.
//
// ⭐ THE ARM THAT SAYS NOTHING — no ELSE, a NULL — IS NULL IN EVERY FIELD, the tag among them: the row an outer join did not
// find, which the codec reads as NULL. Bound as an unset value of the column it was that type's empty: a CASE of a text
// with no ELSE read as "", and IS NULL one level up found none of them, while a CASE of a constant read as NULL (#1007).
//
// 🛑 AN ARM THAT IS A VALUE IS BOUND, NOT INVENTED (UNDEFINED is one, alone too). Written by hand it puts a VALUE where SQL needs a
// bare NULL, the CASE mixes a blob arm with a numeric one, and the driver refuses WHOLE reads — "Error retrieving Next
// record" in a live application, not one wrong cell. Its fields come from the same bind door every write of this column
// goes through. (Spelled as the arm's name and the tail past the spread's, an arm whose fields are another column's named
// one the row does not have.)
//
// ⚠ A FIELD NO COLUMN ARM HAS IS PARAMETERS ON EVERY ARM — the string of `THEN "no folder" ELSE G.Parent` — and a server
// types a CASE by its arms: Firebird could type none of them. Each is said as the field's type, which the spread's layout
// gives (a CAST). A field a column arm has is typed by that column, as it always was; an arm that is a CASE has typed its own.
std::vector<std::pair<ibColumnRole, ibQueryExprPtr>> ExprSpreadFields(const ibQueryColumnExprPtr& e,
	const std::shared_ptr<const ibBackendQueryColumn>& spread, const std::shared_ptr<const ibBackendQueryable>& queryable,
	const ibString& qual)
{
	const ibMetaData*               meta   = queryable != nullptr ? queryable->GetMetaData() : nullptr;
	const std::vector<ibColumnSlot> slots  = DescribeColumnLayout(*spread);
	const std::vector<ibString>     fields = ColumnFieldNames(*spread);

	const auto bound = [&](const ibValue& value) {
		ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
		int position = 1;
		BindWriteValue(capture, *spread, meta, value, position);
		return capture.CapturedValues();
	};
	const std::vector<ibQueryExprPtr> absent = bound(ibValue());

	// Each arm as the spread's fields, in its order: a column's own by role, a value's as written, nothing's NULL.
	std::vector<ibQueryColumnExprPtr> arms;
	for (const std::pair<ibQueryPredicatePtr, ibQueryColumnExprPtr>& wt : e->m_cases)
		arms.push_back(wt.second);
	arms.push_back(e->m_kind == ibQueryColumnExprKind::Case ? e->m_else : e);
	std::vector<std::vector<ibQueryExprPtr>> armFields;
	std::vector<bool> typed(slots.size(), false);   // some arm gives the field its type: a column, a CASE of its own
	for (const ibQueryColumnExprPtr& a : arms) {
		std::vector<ibQueryExprPtr> armField(slots.size());
		if (a && a->m_kind == ibQueryColumnExprKind::Case) {
			std::vector<std::pair<ibColumnRole, ibQueryExprPtr>> own = ExprSpreadFields(a, spread, queryable, qual);
			for (size_t fi = 0; fi < slots.size(); ++fi)
				armField[fi] = std::move(own[fi].second);
			typed.assign(slots.size(), true);
			armFields.push_back(std::move(armField));
			continue;
		}
		if (const ibTypeDescription scalar = a ? ScalarTypeOf(*a) : ibTypeDescription(); scalar.IsOk()) {
			// One field: its value under the type's role, and the tag by hand — none where there is no value.
			const ibFieldTypes   tag   = ibColumnSpread::TagForValueType(ibValue::GetVTById(scalar.GetFirstClsid()));
			const ibQueryExprPtr held  = ibMetaIRBuilder::BuildColumnExpr(queryable, a, qual);
			for (size_t fi = 0; fi < slots.size(); ++fi) {
				if (slots[fi].m_role == ibColumnRole::Discriminator)
					armField[fi] = ibCase({ { ibIsNull(held, true), ibCast(ibConst(ibValue(static_cast<int>(tag))), slots[fi].m_type) } },
						ibConst(ibValue()));
				else if (ibPersistedTypeTag(slots[fi].m_role) == tag)
					armField[fi] = held;
				else
					armField[fi] = fi < absent.size() && absent[fi] ? ibCast(absent[fi], slots[fi].m_type) : ibConst(ibValue());
			}
			typed.assign(slots.size(), true);
			armFields.push_back(std::move(armField));
			continue;
		}
		const bool nothing = !a || (a->m_kind == ibQueryColumnExprKind::Const && a->m_const.GetType() == ibValueTypes::TYPE_NULL);
		const bool column = a && a->m_kind == ibQueryColumnExprKind::Column && a->m_col != nullptr;
		const bool value  = a && a->m_kind == ibQueryColumnExprKind::Const && a->m_const.GetType() != ibValueTypes::TYPE_NULL
		                    && a->m_const.GetType() != ibValueTypes::TYPE_EMPTY;
		const std::vector<ibQueryExprPtr> written = value ? bound(a->m_const) : std::vector<ibQueryExprPtr>();
		const std::vector<ibQueryExprPtr>& given  = value ? written : absent;
		for (size_t fi = 0; fi < slots.size(); ++fi) {
			if (column && (armField[fi] = FieldInRole(*a->m_col, qual, slots[fi])) != nullptr)
				typed[fi] = true;
			if (armField[fi] == nullptr)
				armField[fi] = (!nothing && fi < given.size() && given[fi]) ? given[fi] : ibConst(ibValue());
		}
		armFields.push_back(std::move(armField));
	}

	std::vector<std::pair<ibColumnRole, ibQueryExprPtr>> out;
	for (size_t fi = 0; fi < slots.size(); ++fi) {
		const auto armOf = [&](size_t at) {
			return typed[fi] ? armFields[at][fi] : ibCast(armFields[at][fi], slots[fi].m_type);
		};
		std::vector<std::pair<ibQueryExprPtr, ibQueryExprPtr>> cases;
		for (size_t at = 0; at < e->m_cases.size(); ++at)
			cases.emplace_back(ibMetaIRBuilder::BuildPredicateExpr(queryable, e->m_cases[at].first, qual), armOf(at));
		const ibQueryExprPtr otherwise = armOf(e->m_cases.size());
		out.emplace_back(slots[fi].m_role, cases.empty() ? otherwise : ibCase(std::move(cases), otherwise));
	}
	return out;
}

// ⭐ …AND ONE THAT ANSWERS WITH A BOOLEAN, recognised the same way. A server hands a Boolean back as the
// number its dialect keeps it in, and a computed output has no column of its own to say how its field is
// read — so `TRUE AS Flag`, `CASE … THEN TRUE ELSE FALSE END` and every condition asked for its value came
// back as 1 and 0, while a stored Boolean attribute, which reads itself (RawType::Boolean), came back as a
// Boolean (compose_run, 2026-09-28). Told this, the result reads the field the way the attribute does.
bool ExprAnswersBoolean(const ibQueryColumnExprPtr& e)
{
	if (e == nullptr)
		return false;
	switch (e->m_kind) {
	case ibQueryColumnExprKind::Const:
		return e->m_const.GetType() == ibValueTypes::TYPE_BOOLEAN;
	case ibQueryColumnExprKind::Column:
		return e->m_col != nullptr && e->m_field.IsEmpty()
			&& e->m_col->GetTypeDesc().GetClsidCount() == 1
			&& e->m_col->GetTypeDesc().ContainType(ibValueTypes::TYPE_BOOLEAN);
	case ibQueryColumnExprKind::Case: {
		bool any = false;
		const auto arm = [&any](const ibQueryColumnExprPtr& a) {
			if (!a)
				return true;   // no ELSE — nothing to disagree with
			if (a->m_kind == ibQueryColumnExprKind::Const) {
				const ibValueTypes vt = a->m_const.GetType();
				if (vt == ibValueTypes::TYPE_NULL || vt == ibValueTypes::TYPE_EMPTY)
					return true;   // abstains, as it does for a spread
			}
			if (!ExprAnswersBoolean(a))
				return false;
			any = true;
			return true;
		};
		for (const std::pair<ibQueryPredicatePtr, ibQueryColumnExprPtr>& wt : e->m_cases)
			if (!arm(wt.second))
				return false;
		return arm(e->m_else) && any;
	}
	default:
		return false;
	}
}

// The one reader a Boolean output goes through: a raw Boolean column, which takes the field's name from
// whoever asks, so a single one serves every alias.
std::shared_ptr<const ibBackendQueryColumn> BooleanOutputReader()
{
	static const std::shared_ptr<const ibBackendColumnRawDB> s_reader = ibBackendColumnRawDB::Boolean(ibString());
	return s_reader;
}

// ⭐ ONE COMPUTED OUTPUT AS A STATEMENT WRITES IT, whichever statement: under its alias, or, where its value is several fields
// (ExprSpreadColumn), as those fields with the alias for a prefix. A read that groups wrote it as one field always, and
// `UNDEFINED` beside a GROUP BY came back as NULL (#1021).
void AppendComputedOutput(std::vector<ibQueryProjItem>& projection, const std::shared_ptr<const ibBackendQueryable>& queryable,
	const ibQueryColumnSelect& sc, const ibString& qual)
{
	const ibString alias = ibSqlAliasOf(sc.m_alias);
	const std::shared_ptr<const ibBackendQueryColumn> spread = ExprSpreadColumn(sc.m_expr);
	if (spread == nullptr) {
		projection.push_back(ibQueryProjItem{ ibMetaIRBuilder::BuildColumnExpr(queryable, sc.m_expr, qual), alias });
		return;
	}
	for (const auto& [role, field] : ExprSpreadFields(sc.m_expr, spread, queryable, qual))
		projection.push_back(ibQueryProjItem{ field, alias + ibFieldSuffix(role) });
}

// What each computed output of a statement is READ THROUGH when its one field cannot say it — a composite
// reassembled from its spread (ExprSpreadColumn), a Boolean read as one (ExprAnswersBoolean).
std::vector<ibDataQueryResult::ibComputedSpread> ComputedReadsOf(const std::vector<ibQueryColumnSelect>& exprs)
{
	std::vector<ibDataQueryResult::ibComputedSpread> reads;
	for (const ibQueryColumnSelect& sc : exprs) {
		// ⚠ THE PREFIX IS THE AUTHOR'S NAME, NOT THE STATEMENT'S. The reader spells the statement's alias
		// itself (`ibSqlAliasOf(prefix)`, the cursor source below), so handing it one already spelled
		// would spell it twice and find nothing.
		if (std::shared_ptr<const ibBackendQueryColumn> col = ExprSpreadColumn(sc.m_expr))
			reads.push_back({ sc.m_alias, sc.m_alias, col });
		else if (ExprAnswersBoolean(sc.m_expr))
			reads.push_back({ sc.m_alias, sc.m_alias, BooleanOutputReader() });
	}
	return reads;
}

// …told to the result, wherever a result is made from a statement that projected them.
void ReadComputedOutputs(ibDataQueryResult& result, const ibDataQuerySpec& spec)
{
	std::vector<ibDataQueryResult::ibComputedSpread> reads = ComputedReadsOf(spec.m_selectExprs);
	// …and a SELECTED COLUMN the statement calls by its output's name — a composite's output (composedQueryable.h). Of
	// several fields (a string with its tag, an object, a union's output of several types, a column of no type) it is its
	// fields under that name as a prefix; read by the name alone it was one field the statement never had, and came back
	// empty (2026-11-19).
	// …and one computed below as a date or a Boolean: its one field may not say what it is (below).
	const auto isDateOrBoolean = [](const ibTypeDescription& type) {
		return type.GetClsidCount() == 1 && (type.ContainType(ibValueTypes::TYPE_DATE) || type.ContainType(ibValueTypes::TYPE_BOOLEAN));
	};
	for (const std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibString>& sc : spec.m_selectCols)
		if (sc.first != nullptr && !sc.second.IsEmpty() && sc.first->GetPhysicalName() == ibSqlAliasOf(sc.second)
		    && (ColumnFieldNames(*sc.first).size() > 1
		        || (sc.first->GetColumnKind() == ibBackendQueryColumn::Kind::Computed && isDateOrBoolean(sc.first->GetTypeDesc()))))
			reads.push_back({ sc.second, sc.second, sc.first });
	// …and a computed GROUP KEY, which an aggregate query publishes under its alias the same way — a composite one as
	// its spread, whatever the road (BuildAggregateQuery spreads it always).
	for (size_t i = 0; i < spec.m_groupExprs.size() && i < spec.m_groupAliases.size(); ++i) {
		const ibString& alias = spec.m_groupAliases[i];
		if (alias.IsEmpty())
			continue;
		if (std::shared_ptr<const ibBackendQueryColumn> col = ExprSpreadColumn(spec.m_groupExprs[i]))
			reads.push_back({ alias, alias, col });
		else if (ExprAnswersBoolean(spec.m_groupExprs[i]))
			reads.push_back({ alias, alias, BooleanOutputReader() });
	}
	// …and the least or greatest of a reference, folded field by field under its name (FoldsAReference); of a date or a
	// Boolean, one field the base may not say the type of: SQLite gives a date computed as the text it is kept in, and the
	// last date of a nested query came back empty where its rows are read here (2026-12-27).
	for (const ibDataQueryBuilder::AggregateItem& a : spec.m_aggregates)
		if (FoldsAReference(a))
			reads.push_back({ a.m_alias, a.m_alias, a.m_col });
		else if ((a.m_fn == ibDataQueryBuilder::AggregateFn::Min || a.m_fn == ibDataQueryBuilder::AggregateFn::Max)
		         && a.m_expr == nullptr && a.m_col != nullptr && isDateOrBoolean(a.m_col->GetTypeDesc()))
			reads.push_back({ a.m_alias, a.m_alias, std::make_shared<ibTempColumn>(a.m_alias, a.m_alias, a.m_col->GetTypeDesc(),
				a.m_col->GetColumnId(), a.m_col->GetMetaData(), ibEmptyString, ibBackendQueryColumn::Kind::Computed) });
	if (!reads.empty())
		result.SetComputedSpreads(std::move(reads));
}

// Does the predicate tree carry a reference dot-walk LEAF (a Compare/LIKE/BETWEEN leaf with m_path)?
// Such a tree needs the dot-walk join machinery (BuildPageIR), not the plain mainQual lowering.
bool PredicateHasPath(const ibQueryPredicatePtr& p)
{
	if (!p) return false;
	if (p->m_kind == ibQueryPredicateKind::Leaf)   return !p->m_leaf.m_path.empty();
	// IsNull and RefType both carry the walk in the same field, and both need the join built before
	// they can be rendered — one question, asked of the pair rather than of one of them.
	if (p->m_kind == ibQueryPredicateKind::IsNull ||
	    p->m_kind == ibQueryPredicateKind::RefType) return !p->m_path.empty();
	for (const ibQueryPredicatePtr& c : p->m_children)
		if (PredicateHasPath(c)) return true;
	return false;
}

} // namespace

// ⭐⭐ A COMPOSITE'S RELATION — its leaves joined or stacked, every twin's fields under the twin's name
// (composedQueryable.h). Written here because what a leaf is read from, how a key is compared and which fields a
// column spreads into are this file's; the composite only holds the twins.
//
// A JOIN projects each twin off its own leaf. A UNION projects each twin off every branch, the branch's own column of
// the name taking the fields of the same suffix — the merge MergedSpread makes for a walk through several kinds, the
// twin laid out for every type its branches give it (ibComposedQueryColumn) — and a field the branch's column lacks is a NULL
// of the field's type, which every engine stacks under the first branch's.
// The composer hands a tree whose union branches are sources and whose join sides are sources or joins (a deeper
// union or join is a composite of its own, a source here).
ibQueryRelPtr ibComposedQueryable::GetSourceRelation(const ibString& alias) const
{
	const std::shared_ptr<ibQueryNode>& root = Root();
	const ColocatedLeaves leaves(Leaves().begin(), Leaves().end());

	// A join, or one source — a source's copy in a base in memory, held by the composite read over it.
	if (root->m_kind != ibQueryNode::Kind::Union) {
		std::vector<ibQueryProjItem> projection;
		for (const std::shared_ptr<ibComposedQueryColumn>& twin : Twins()) {
			const ibString                  qual = ColocatedQualOf(twin->Leaf());
			const std::vector<ibColumnSlot> from = twin->Origin()->DescribeLayout();
			const std::vector<ibColumnSlot> to   = twin->DescribeLayout();
			for (size_t i = 0; i < from.size() && i < to.size(); ++i)
				projection.push_back(ibQueryProjItem{ ibCol(qual, from[i].m_name), to[i].m_name });
		}
		return ibSubquery(ibProject(BuildColocatedFrom(root, leaves), std::move(projection)), alias);
	}

	if (root->m_parts.empty())
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
			_("a composite union has a branch at least"));

	ibQueryRelPtr stacked;
	for (size_t b = 0; b < root->m_parts.size(); ++b) {
		const std::shared_ptr<ibQueryNode>& part = root->m_parts[b];
		if (part == nullptr || part->m_kind != ibQueryNode::Kind::Source || part->m_queryable == nullptr)
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
				_("a branch of a composite union is a source"));
		const std::shared_ptr<const ibBackendQueryable>& branch = part->m_queryable;
		const ibString qual = ColocatedQualOf(branch);

		std::vector<ibQueryProjItem> projection;
		for (const std::shared_ptr<ibComposedQueryColumn>& twin : Twins()) {
			const std::shared_ptr<const ibBackendQueryColumn>& origin = twin->Origin();
			const std::shared_ptr<const ibBackendQueryColumn>  own    = b == 0 ? origin : branch->ResolveColumnByName(origin->GetName());
			// The branch's field for each of the twin's: the one of the same ROLE — a twin keeps its origin's slots and their
			// roles. Paired by the tail past each one's name, a column whose fields are another's (a moment, an order, a
			// journal's document type) had no tail to pair and went by place.
			for (const ibColumnSlot& slot : twin->DescribeLayout()) {
				ibQueryExprPtr field = own != nullptr ? FieldInRole(*own, qual, slot) : nullptr;
				if (field == nullptr && own != nullptr)
					field = FieldAcrossTheTag(*own, qual, *twin, slot);
				projection.push_back(ibQueryProjItem{ field != nullptr ? field : ibCast(ibConst(ibValue()), slot.m_type), slot.m_name });
			}
		}

		ibQueryRelPtr rel = ibProject(BuildColocatedFrom(part, leaves), std::move(projection));
		const bool keepRepeats = b < root->m_partAll.size() && root->m_partAll[b];
		stacked = stacked == nullptr ? rel : keepRepeats ? ibUnionAll(stacked, rel) : ibUnion(stacked, rel);
	}
	return ibSubquery(stacked, alias);
}

// ⭐ A NESTED QUERY THE SERVER READS IS THE READ IT IS — its own door's relation, under that door's policy (BuildRelation
// folds it: a role's row filter stands inside it, a source the reader may not read is refused, or read as no row where the
// query reads AS ALLOWED), as a derived table under the name it is qualified by. Its published columns are its source's
// own (ReadsOnServer), so the read's fields are theirs, as the branch of a union takes them by role.
ibQueryRelPtr ibSubqueryQueryable::GetSourceRelation(const ibString& alias) const
{
	if (!ReadsOnServer())
		return nullptr;
	const ibQueryRelPtr rows = m_inner->BuildRelation();
	return rows != nullptr ? ibSubquery(rows, alias) : nullptr;
}

// A TYPE AS A VALUE — the doors declared in dbTableProvider.h. Implemented in this file because this
// is the tier already permitted to name a runtime value class; see the note there for why.
//
// ⚠ OUTSIDE the anonymous namespace above — they are declared with external linkage and callers in
// other translation units link against them. Put inside it they compile as something else entirely
// with the same name, which is what happened when I first wrote them (2026-09-06).
ibValue ibTypeValueOf(const ibClassId& clsid)
{
	if (clsid == 0)
		return ibValue();
	ibValuePtr<ibValueType> type(new ibValueType(clsid));
	return ibValue(type);
}

ibValue ibTypeValueByName(const ibString& typeName)
{
	if (typeName.IsEmpty())
		return ibValue();
	ibValuePtr<ibValueType> type(new ibValueType(typeName));
	// A name nothing answers to yields NOTHING rather than a type with no class: the caller then says
	// "that is not a type" in its own words, at the position the name was written.
	return type->GetOwnerTypeClass() != 0 ? ibValue(type) : ibValue();
}

bool ibTypeValueClsid(const ibValue& value, ibClassId& outClsid)
{
	const ibValueType* const type = CastValue<ibValueType>(value);
	if (type == nullptr || type->GetOwnerTypeClass() == 0)
		return false;
	outClsid = type->GetOwnerTypeClass();
	return true;
}

ibValue ibValueAsType(const ibValue& value, const ibTypeDescription& type)
{
	if (type.GetClsidCount() == 1 && ibValue::GetVTById(type.GetFirstClsid()) < ibValueTypes::TYPE_REFFER) {
		// A number cast to a string is its digits, as the database's CAST gives them — not its presentation.
		if (ibValue::GetVTById(type.GetFirstClsid()) == ibValueTypes::TYPE_STRING && value.GetType() == ibValueTypes::TYPE_NUMBER)
			return ibValueTypeDescription::AdjustValue(type, ibValue(value.GetPString()));
		return ibValueTypeDescription::AdjustValue(type, value);
	}
	if (type.ContainType(value.GetClassType()))
		return value;
	ibValue absent; absent.SetType(ibValueTypes::TYPE_NULL);
	return absent;
}

std::shared_ptr<const ibBackendQueryColumn> ibTypeTestOf(const ibQueryCondition& c, ibClassId& type)
{
	const ibQueryColumnExprPtr& asked = c.m_expr;
	if (asked == nullptr || asked->m_kind != ibQueryColumnExprKind::ValueAsk || asked->m_valueAsk != ibQueryValueAsk::ValueType
		|| asked->m_lhs == nullptr || asked->m_lhs->m_kind != ibQueryColumnExprKind::Column || c.m_valueExpr != nullptr
		|| (c.m_op != ibQueryFilterOp::Equal && c.m_op != ibQueryFilterOp::NotEqual) || !ibTypeValueClsid(c.m_value, type))
		return nullptr;
	// …of the fields of a spread, whose tag says which type a row holds and whose `_RTRef` which reference (TypeTagTest). A
	// type no field answers for — an enumeration, a value object — or a column of one field is answered by the value.
	const std::shared_ptr<const ibBackendQueryColumn>& col = asked->m_lhs->m_col;
	if (col == nullptr || (!IsReference(type) && StoredTagOf(type) == ibFieldTypes_Empty))
		return nullptr;
	const std::vector<ibColumnSlot> layout = DescribeColumnLayout(*col);
	return !layout.empty() && layout.front().m_role == ibColumnRole::Discriminator ? col : nullptr;
}

// Is the condition a walk through a reference asked as EXISTS — one of a write, or one marked for it (m_asExists)?
static bool IsWalkedAsExists(const ibQueryCondition& c, bool pathAsExists)
{
	return (pathAsExists || c.m_asExists) && !c.m_path.empty() && !c.m_semiJoin;
}

ibQueryExprPtr ibMetaIRBuilder::BuildConditionExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                   const ibQueryCondition& c,
                                                   const ibString& mainQual,
                                                   bool pathAsExists)
{
	// RLS `restrict … join …` SEMI-JOIN payload — this condition IS a correlated EXISTS over the inner
	// permission source (m_col / m_value / m_path unused). Checked FIRST, so it renders on EVERY WHERE path
	// (read single / co-located / write / aggregate all reach BuildConditionExpr) — no missed site can leave a
	// write or a join-query unrestricted. The OUTER correlation column must be QUALIFIED (an empty mainQual —
	// the single-table write path — would bind ambiguously INSIDE the EXISTS subquery), so fall back to the
	// source's own table name, exactly as BuildDotWalkExists does for writes.
	if (c.m_semiJoin)
		return BuildSemiJoinExists(queryable, *c.m_semiJoin,
			!mainQual.IsEmpty() ? mainQual : (queryable != nullptr ? queryable->GetQueryTableName() : ibString()));

	// SEMI-JOIN dot-walk: a condition through a reference path (s.Ref.Field) rides as a CORRELATED EXISTS
	// instead of a JOIN — mandatory on WRITES (a DELETE/UPDATE/INSERT WHERE cannot JOIN), and now also on
	// READS for an RLS-folded condition (c.m_asExists), so the policy FILTERS without multiplying. A user's
	// own read dot-walk stays a JOIN (pathAsExists false, m_asExists false): pre-resolved in BuildPageIR,
	// the already-qualified leaf reaches here as a plain column.
	if (IsWalkedAsExists(c, pathAsExists))
		return BuildDotWalkExists(queryable, c, mainQual);

	// SET-valued `In` (the semi-join key reduction) — reads m_values, not m_value, so it MUST branch before
	// FilterOpToBinOp below, which would answer Eq and then compare against an unset m_value.
	if (c.m_op == ibQueryFilterOp::In) {
		// ⭐ «IN HIERARCHY» — the values AS NAMED. Walked by the server where it can (BuildSubtreeIn); read
		// here otherwise, and tested as the list it always was. Never compared as named: that answers the
		// question without its subordinates, with a total that looks entirely right.
		if (c.m_unfold != ibQueryDimUnfold::Elements) {
			if (ibQueryExprPtr walked = BuildSubtreeIn(queryable, c, mainQual))
				return walked;
			ibQueryCondition expanded = c;
			expanded.m_values = ibQueryHierarchyScope(queryable, c.m_col, c.m_values, c.m_unfold).Accepted();
			expanded.m_unfold = ibQueryDimUnfold::Elements;
			return BuildConditionExpr(queryable, expanded, mainQual, pathAsExists);
		}
		// A METADATA column takes the route Eq does, through the write spread (DecomposeIn). Not because the
		// field name would be wrong — FirstSqlFieldOfColumn already skips the _TYPE discriminator and picks the
		// first primitive slot, which is right for a single-primitive column. It is because of the other two
		// things the spread carries: the _TYPE discriminator (a VARIANT column would otherwise match rows of
		// the wrong variant, since a native IN compares one primitive field and ignores the tag), and the
		// correctly-encoded value (a REFERENCE needs its write-spread _RRRef blob, NOT a bare ibConst — the
		// same trap the Ne branch below spells out). Guarded on non-empty: an empty OR-fold comes back null,
		// i.e. NO predicate — which matches EVERYTHING, the exact opposite of the empty-set meaning.
		if (c.m_col != nullptr && !c.m_col->IsRawColumn() && !c.m_values.empty())
			return DecomposeIn(c.m_col, queryable->GetMetaData(), c.m_values, mainQual);
		// Single-field lhs: the row's own key when m_col is null (same shape BuildKeyInPredicate renders for
		// .WhereKeyIn(), one IN instead of an OR-chain), else the column's first physical field. An EMPTY set
		// falls through here ON PURPOSE — L2-1 already renders `x IN ()` as `1 = 0`
		// (QueryRenderer.In_EmptyListIsConstantFalse), so "matches nothing" stays decided in ONE place.
		std::shared_ptr<const ibBackendQueryColumn> inCol = c.m_col != nullptr ? c.m_col : RowKeyColumn(queryable);
		std::vector<ibQueryExprPtr> vals;
		vals.reserve(c.m_values.size());
		for (const ibValue& v : c.m_values)
			vals.push_back(ColumnConst(inCol, v));
		return ibIn(ibColQ(mainQual, c.m_col == nullptr ? RowKeyField(queryable) : FirstSqlFieldOfColumn(c.m_col)),
		            std::move(vals));
	}

	const ibQueryBinOp op = FilterOpToBinOp(c.m_op);   // ONE op (m_comparison + m_explicitOp collapsed into m_op)

	if (c.m_expr) {
		// ⭐ `VALUETYPE(x) = TYPE(T)` IS A QUESTION ABOUT A STORED FIELD — the tag, or `_RTRef` for a reference
		// (TypeTagTest) — so, put to a field of the row, it is asked where the field is, as `x REFS T` is. Any other
		// question put to a value has no SQL (below).
		ibClassId type = 0;
		const std::shared_ptr<const ibBackendQueryColumn> tested = ibTypeTestOf(c, type);
		if (tested != nullptr && queryable->ContainColumn(tested)) {
			const ibQueryExprPtr test = TypeTagTest(tested, type, mainQual);
			if (test == nullptr)
				return AlwaysPredicate(op == ibQueryBinOp::Ne, tested, mainQual);   // a type it never holds
			return op == ibQueryBinOp::Ne ? ibNot(test) : test;
		}
		// ⭐ TWO COLUMNS ARE COMPARED HERE AS A LINK COMPARES THEM, each by the whole of itself (DecomposeColumnCompare). By one field a
		// side, `WHERE S.PointInTime > B.PointInTime` compared the dates and `ON` the moments (2026-12-31).
		const auto isColumn = [](const ibQueryColumnExprPtr& e) {
			return e != nullptr && e->m_kind == ibQueryColumnExprKind::Column && e->m_col != nullptr && e->m_field.IsEmpty();
		};
		if (isColumn(c.m_expr) && isColumn(c.m_valueExpr))
			return DecomposeColumnCompare(op, c.m_expr->m_col, mainQual, c.m_valueExpr->m_col, mainQual);
		// COMPUTED left-hand side (WHERE Qty * Price > value) — lower the expression tree and
		// compare to the value, or to the other expression when the right side names a field too.
		// Checked BEFORE the null-column branch: an expr condition carries m_col == null but is NOT
		// a row-key lookup.
		// ⭐ EACH SIDE IS READ IN THE KIND THE OTHER GIVES. A bare field of a composite keeps a field per kind and, asked
		// for none, answers with the layout's first: `Qty > Price * 20` over columns of no type compared `Qty`'s `_B` with a
		// number (2026-11-19). What a side evidently gives: a value or a constant its own kind, arithmetic a number (a
		// concatenation a string); anything else asks no kind, as before.
		const auto kindOf = [](const ibQueryColumnExprPtr& e, const ibValue& value) {
			if (!e)
				return value.GetType();
			if (e->m_kind == ibQueryColumnExprKind::Const)
				return e->m_const.GetType();
			if (e->m_kind == ibQueryColumnExprKind::Arith)
				return e->m_arith == ibQueryColumnArithOp::Concat ? ibValueTypes::TYPE_STRING : ibValueTypes::TYPE_NUMBER;
			return ibValueTypes::TYPE_EMPTY;
		};
		// ⭐ A CASE THAT ANSWERS WITH A COMPOSITE (ExprSpreadColumn) — what `ISNULL(T.Slot, VALUE(Catalog.Staff.EmptyRef))`
		// is — compared with a value by `=` or `<>` is compared as a column of that composite is (EqualityOfFields): the
		// CASE once per field of its spread, the value as a write of that column spells it. Reduced to one field it was
		// the layout's first, a date, against the reference cast to a number: Firebird refused the statement ("Datatypes
		// are not comparable in expression CASE") and SQLite matched no row (#996).
		if (op == ibQueryBinOp::Eq || op == ibQueryBinOp::Ne) {
			const auto valueOf = [&c](const ibQueryColumnExprPtr& e, ibValue& value) {
				if (e == nullptr)
					value = c.m_value;
				else if (e->m_kind == ibQueryColumnExprKind::Const)
					value = e->m_const;
				else
					return false;
				return value.GetType() != ibValueTypes::TYPE_NULL;
			};
			ibValue value;
			const ibQueryColumnExprPtr composite = valueOf(c.m_valueExpr, value) ? c.m_expr
				: (valueOf(c.m_expr, value) ? c.m_valueExpr : nullptr);
			if (const std::shared_ptr<const ibBackendQueryColumn> spread = ExprSpreadColumn(composite)) {
				std::vector<ibQueryExprPtr> at;
				for (std::pair<ibColumnRole, ibQueryExprPtr>& field : ExprSpreadFields(composite, spread, queryable, mainQual))
					at.push_back(std::move(field.second));
				const ibQueryExprPtr eq = EqualityOfFields(spread, queryable->GetMetaData(), value, at);
				return op == ibQueryBinOp::Ne ? ibNot(eq) : eq;
			}
		}
		const ibQueryExprPtr lhs = BuildColumnExpr(queryable, c.m_expr, mainQual, kindOf(c.m_valueExpr, c.m_value));
		const ibQueryExprPtr rhs = c.m_valueExpr
			? BuildColumnExpr(queryable, c.m_valueExpr, mainQual, kindOf(c.m_expr, ibValue())) : ibConst(c.m_value);
		// ⚠ A VALUE ANSWERED OVER THE ROW HAS NO SQL — `PRESENTATION(x)`, `CAST(x AS Number(15, 2))` (ValueAsk): the
		// server cannot be asked for it, and a comparison with nothing on one side is not a statement.
		if (lhs == nullptr || rhs == nullptr)
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
				_("a condition over PRESENTATION, VALUETYPE or a CAST cannot be sent to the database: select the value, and filter in a query around it"));
		return ibBinOp(op, lhs, rhs);
	}
	if (c.m_col == nullptr) {
		// Row-key condition — a lookup by the row's own key (uuid, the identity tail), never
		// LIKE. No GetRowKeyColumn: the key field comes off the PRIMARY KEY like any column.
		std::shared_ptr<const ibBackendQueryColumn> key = RowKeyColumn(queryable);
		const ibQueryExprPtr byKey = ibBinOp(op, ibColQ(mainQual, RowKeyField(queryable)), ColumnConst(key, c.m_value));
		// …and an EQUALITY says the whole key the index holds, or the object is read by a scan
		// (RowKeyIndexPrefix). An ordered compare is a keyset step over the guid order — left as it was.
		if (op == ibQueryBinOp::Eq)
			if (const ibQueryExprPtr prefix = RowKeyIndexPrefix(key, mainQual))
				return AndFold(prefix, byKey);
		return byKey;
	}
	if (op == ibQueryBinOp::Eq && !c.m_col->IsRawColumn()) {
		// METADATA-column equality — decompose across ALL the column's physical fields (composite
		// / variant safe) via the value-spread. Guarded by !IsRawColumn: a RAW column (e.g. the
		// tabular parent uuid filter) has a single field and falls to the single-field branch
		// below. Column-based: the spread comes off the column + metadata, no attribute cast.
		return DecomposeEquality(c.m_col, queryable->GetMetaData(), c.m_value, mainQual);
	}
	if (op == ibQueryBinOp::Ne && !c.m_col->IsRawColumn()) {
		// METADATA-column inequality = NOT of the composite equality. A reference / variant / composite key
		// spreads across SEVERAL physical fields (and even a single-field reference needs the correctly-encoded
		// write-spread, NOT a bare ibConst). "Not equal" means NOT(all fields equal) — a naive first-field
		// `<>` would ignore the other fields AND mis-encode the value, so the filter would drop nothing.
		// Mirror the Eq branch, negated (De Morgan: differs when ANY field differs).
		ibQueryExprPtr eq = DecomposeEquality(c.m_col, queryable->GetMetaData(), c.m_value, mainQual);
		return eq ? ibNot(eq) : nullptr;
	}
	if ((op == ibQueryBinOp::Ge || op == ibQueryBinOp::Le || op == ibQueryBinOp::Gt || op == ibQueryBinOp::Lt)
	    && !c.m_col->IsRawColumn()) {
		// METADATA-column ORDERED compare (a reference / composite key with >=, <=, >, <) — decompose
		// LEXICOGRAPHICALLY over its physical fields with the SAME correctly-encoded write-spread as the
		// equality path. A plain reference is one _RRRef field, so this is `_RRRef OP <blob>` — the guid
		// order the paged anchor cursor needs (and the runtime's ibValue reference order mirrors it).
		return DecomposeOrdered(c.m_col, queryable->GetMetaData(), c.m_value, op, mainQual);
	}
	// ⭐ LIKE COMPARES A STRING — of a column of several types, its string field, in a row whose tag says it holds a
	// string; a row holding a number or a reference does not match. It compared the layout's first field, the Boolean of
	// a characteristic's value, and Firebird refused any pattern not in Latin letters (#869). A column of several types
	// none of which is a string has nothing LIKE could compare, and is refused; a column of one type is its one field, as
	// it always was. Asked of every column, not only of one of several kinds: a characteristic's value whose types are
	// all references is one kind, and its pattern was then read as a reference ("is neither a reference nor a GUID"). A computed
	// output is one field that says no kind, compared as it is: `CASE WHEN L.Account.Code LIKE "3%"` was refused (2026-12-30).
	if (op == ibQueryBinOp::Like && !c.m_col->IsRawColumn() && !IsComputedColumn(c.m_col)) {
		const std::vector<ibColumnSlot> layout = DescribeColumnLayout(*c.m_col);
		const auto text = std::find_if(layout.begin(), layout.end(),
			[](const ibColumnSlot& slot) { return slot.m_role == ibColumnRole::String; });
		if (text == layout.end())
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure, ibString::Format(
				_("LIKE compares a string, and '%s' holds no string among its types"), c.m_col->GetName()));
		if (KindsOf(*c.m_col, layout).size() > 1)
			return AndFold(ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, layout.front().m_name), ibConst(ibValue(ibNumber(ibFieldTypes_String)))),
			               ibBinOp(op, ibColQ(mainQual, text->m_name), ibConst(c.m_value)));
	}
	// RAW column (direct single physical field) OR ordered / inequality / LIKE compare —
	// the field name derives from the column itself (physical, type), no attribute needed.
	return ibBinOp(op, ibColQ(mainQual, FirstSqlFieldOfColumn(c.m_col)), ColumnConst(c.m_col, c.m_value));
}

ibQueryExprPtr ibMetaIRBuilder::BuildFilterPredicate(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                     const std::vector<ibQueryCondition>& conditions,
                                                     const ibString& mainQual,
                                                     bool pathAsExists)
{
	ibQueryExprPtr pred;
	for (const ibQueryCondition& c : conditions) {
		// A user's read dot-walk is skipped here (BuildPageIR builds it as a JOIN alias). A WRITE (pathAsExists)
		// or an RLS-flagged (m_asExists) dot-walk is NOT skipped — it lowers to an EXISTS via BuildConditionExpr.
		if (!c.m_path.empty() && !pathAsExists && !c.m_asExists) continue;
		pred = AndFold(pred, BuildConditionExpr(queryable, c, mainQual, pathAsExists));
	}
	return pred;
}

ibQueryExprPtr ibMetaIRBuilder::BuildPredicateExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                   const ibQueryPredicatePtr& predicate,
                                                   const ibString& mainQual,
                                                   bool pathAsExists)
{
	if (!predicate)
		return nullptr;

	switch (predicate->m_kind) {
	case ibQueryPredicateKind::Leaf:
		return BuildConditionExpr(queryable, predicate->m_leaf, mainQual, pathAsExists);

	case ibQueryPredicateKind::And:
	case ibQueryPredicateKind::Or:
		return BuildFoldExpr(queryable, predicate, mainQual, pathAsExists, /*negated*/ false);
	case ibQueryPredicateKind::Not:
		return predicate->m_children.empty()
			? nullptr : BuildNegatedExpr(queryable, predicate->m_children.front(), mainQual, pathAsExists);
	case ibQueryPredicateKind::IsNull: {
		// ⭐ THROUGH A REFERENCE, ASKED OF THE TARGET ROW. `Ref.Field IS NULL` holds when the reference
		// reaches no row OR the row it reaches holds nothing — which is exactly "no target row holds a
		// value": NOT EXISTS over the path. Asked of the outer row's own fields instead, it tested the
		// wrong table and matched on whatever the reference itself held.
		if (pathAsExists && predicate->m_path.size() > 1) {
			const ibQueryExprPtr held = BuildPathExists(queryable, predicate->m_path, mainQual,
				[&predicate](const std::shared_ptr<const ibBackendQueryable>& owner, const ibString& alias) -> ibQueryExprPtr {
					std::shared_ptr<const ibBackendQueryColumn> col = owner->ResolveColumnByName(predicate->m_col->GetName());
					if (col == nullptr)
						return nullptr;
					ibQueryExprPtr allNull;
					for (const ibString& f : ColumnValueFields(*col))
						allNull = AndFold(allNull, ibIsNull(ibColQ(alias, f), false));
					return allNull ? ibNot(allNull) : nullptr;
				});
			return predicate->m_negated ? held : ibNot(held);
		}
		// ⭐ …AND OF AN EXPRESSION (NullExpr) — a fold the groups publish, in a HAVING: `SUM(x) IS NULL`. Not asked, the
		// test had no column and fell to "no constraint" below, which keeps every group. One that answers with a composite
		// (ExprSpreadColumn) is asked as a column of it is, of its value fields, all of them — or of its tag, which a row an
		// outer join did not find has not, where an arm of one type leaves the other types' fields as written.
		if (predicate->m_expr) {
			if (const std::shared_ptr<const ibBackendQueryColumn> spread = ExprSpreadColumn(predicate->m_expr)) {
				ibQueryExprPtr allNull, noTag;
				for (const auto& [role, field] : ExprSpreadFields(predicate->m_expr, spread, queryable, mainQual)) {
					if (ibIsValueRole(role))
						allNull = AndFold(allNull, ibIsNull(field, false));
					else if (role == ibColumnRole::Discriminator)
						noTag = ibIsNull(field, false);
				}
				const ibQueryExprPtr isNull = OrFold(noTag, allNull);
				return predicate->m_negated ? ibNot(isNull) : isNull;
			}
			const ibQueryExprPtr tested = BuildColumnExpr(queryable, predicate->m_expr, mainQual);
			if (tested == nullptr)
				ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
					_("a condition over PRESENTATION, VALUETYPE or a CAST cannot be sent to the database: select the value, and filter in a query around it"));
			return ibIsNull(tested, predicate->m_negated);
		}
		// A metadata reference / composite column spans several physical fields; IS NULL holds only when
		// they are ALL null (AND-fold), IS NOT NULL when ANY is set (NOT of that). For a raw / single-field
		// column this collapses to one ibIsNull. Column-based: fields come off the column, no attribute.
		std::shared_ptr<const ibBackendQueryColumn> col = predicate->m_col;
		ibQueryExprPtr allNull;
		if (col != nullptr) {
			for (const ibString& f : ColumnValueFields(*col))
				allNull = AndFold(allNull, ibIsNull(ibColQ(mainQual, f), false));
		}
		if (!allNull)   // defensive: a column with no physical fields — no constraint
			return nullptr;
		return predicate->m_negated ? ibNot(allNull) : allNull;
	}
	// ⭐ `x REFS Document.Order` — THE TYPE TAG, COMPARED. A composite reference stores which table it
	// points at in its own `_RTRef` field (the clsid), beside the `_RRRef` that says which row. So the
	// test is one comparison on that field — no join, no narrowing, nothing read from the target.
	//
	// A column with no reference pair (a plain number, a string) can never point anywhere, and says so
	// as FALSE rather than as an error: `WHERE Code REFS Catalog.Goods` is a question with an answer.
	case ibQueryPredicateKind::RefType: {
		// …and through a reference, the tag of the column the walk ends at — on the target row.
		// NOT REFS is asked inside too: the row the walk reaches has to be there for its tag to be anything.
		if (pathAsExists && predicate->m_path.size() > 1) {
			return BuildPathExists(queryable, predicate->m_path, mainQual,
				[&predicate](const std::shared_ptr<const ibBackendQueryable>& owner, const ibString& alias) -> ibQueryExprPtr {
					std::shared_ptr<const ibBackendQueryColumn> col = owner->ResolveColumnByName(predicate->m_col->GetName());
					if (col == nullptr)
						return nullptr;
					const ibQueryExprPtr test = TypeTagTest(col, predicate->m_refTypeClsid, alias);
					if (!test)
						return AlwaysPredicate(predicate->m_negated, col, alias);
					return predicate->m_negated ? ibNot(test) : test;
				});
		}
		const ibQueryExprPtr test = TypeTagTest(predicate->m_col, predicate->m_refTypeClsid, mainQual);
		if (!test)
			return AlwaysPredicate(predicate->m_negated, predicate->m_col, mainQual);   // a type this column can never hold
		return predicate->m_negated ? ibNot(test) : test;
	}
	}
	return nullptr;
}

// ⭐⭐ NOT, PUSHED DOWN TO THE WALKS. A walk lowered as EXISTS answers FALSE where the reference reaches nothing,
// and NOT of that is TRUE — while the same condition written through a join reads the field as NULL, and NOT of
// NULL keeps nothing. One condition, two answers, and it showed as one row: `NOT AccountDr.Code = "28"` kept the
// off-balance line whose debit side names no account when put inside a reading, and dropped it in the WHERE
// (2026-09-17). So NOT goes down by De Morgan until it meets a walk, and there it is asked INSIDE the EXISTS —
// the reached row has to be there, and the condition must not hold of it. A leaf that does not walk is NOT of
// itself, as it always was.
ibQueryExprPtr ibMetaIRBuilder::BuildNegatedExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                 const ibQueryPredicatePtr& predicate,
                                                 const ibString& mainQual,
                                                 bool pathAsExists)
{
	if (!predicate)
		return nullptr;
	const auto plainNot = [&]() -> ibQueryExprPtr {
		return BuildNot(BuildPredicateExpr(queryable, predicate, mainQual, pathAsExists));
	};

	switch (predicate->m_kind) {
	case ibQueryPredicateKind::And:
	case ibQueryPredicateKind::Or:
		return BuildFoldExpr(queryable, predicate, mainQual, pathAsExists, /*negated*/ true);
	case ibQueryPredicateKind::Not:
		return predicate->m_children.empty()
			? nullptr : BuildPredicateExpr(queryable, predicate->m_children.front(), mainQual, pathAsExists);
	case ibQueryPredicateKind::Leaf:
		return IsWalkedAsExists(predicate->m_leaf, pathAsExists)
			? BuildDotWalkExists(queryable, predicate->m_leaf, mainQual, /*negated*/ true) : plainNot();
	case ibQueryPredicateKind::IsNull:
	case ibQueryPredicateKind::RefType: {
		// Both carry their own negation; flipped, they are built the way they would have been written.
		auto flipped = std::make_shared<ibQueryPredicate>(*predicate);
		flipped->m_negated = !predicate->m_negated;
		return BuildPredicateExpr(queryable, flipped, mainQual, pathAsExists);
	}
	}
	return plainNot();
}

ibQueryExprPtr ibDbTableProvider::BuildPredicateIR(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                   const ibQueryPredicatePtr& predicate,
                                                   const ibString& qualifier)
{
	return ibMetaIRBuilder::BuildPredicateExpr(queryable, predicate, qualifier, /*pathAsExists*/ true);
}

ibQueryExprPtr ibDbTableProvider::BuildColumnExprIR(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                    const ibQueryColumnExprPtr& expr,
                                                    const ibString& qualifier)
{
	return ibMetaIRBuilder::BuildColumnExpr(queryable, expr, qualifier);
}

ibQueryExprPtr ibMetaIRBuilder::BuildWhere(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                           const std::vector<ibQueryCondition>& conditions,
                                           const ibQueryPredicatePtr& predicate,
                                           const ibString& mainQual,
                                           bool pathAsExists)
{
	return AndFold(BuildFilterPredicate(queryable, conditions, mainQual, pathAsExists),
	               BuildPredicateExpr(queryable, predicate, mainQual, pathAsExists));
}

// Do two paths walk the same way? Hop by hop they go by the field's name and by the type a CAST names (BuildPathExists),
// so these two are what the way is.
static bool IsSameWalk(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& a,
                       const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& b)
{
	return std::equal(a.begin(), a.end(), b.begin(), b.end(),
		[](const std::shared_ptr<const ibBackendQueryColumn>& x, const std::shared_ptr<const ibBackendQueryColumn>& y) {
			return x->GetName().IsSameAs(y->GetName(), false) && CastTarget(x) == CastTarget(y);
		});
}

// ⭐ ONE WALK, HOWEVER MANY CONDITIONS STAND ON ITS END. A reference reaches one row, so `Batch.Date >= &From AND
// Batch.Date <= &To` is one question put to that row — and asked as two it was two nested queries for every type the
// reference may hold: over a dimension that holds any document they passed the 256 tables Firebird lets a statement
// read (#872). The same of an OR, and of either under a NOT.
ibQueryExprPtr ibMetaIRBuilder::BuildFoldExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                              const ibQueryPredicatePtr& predicate,
                                              const ibString& mainQual,
                                              bool pathAsExists, bool negated)
{
	// `a AND b AND c` is a pair within a pair: its terms are one list.
	std::vector<ibQueryPredicatePtr> terms;
	const std::function<void(const ibQueryPredicatePtr&)> gather = [&](const ibQueryPredicatePtr& term) {
		if (term && term->m_kind == predicate->m_kind)
			std::for_each(term->m_children.begin(), term->m_children.end(), gather);
		else if (term)
			terms.push_back(term);
	};
	gather(predicate);

	const auto fold = (predicate->m_kind == ibQueryPredicateKind::And) != negated ? &AndFold : &OrFold;
	const auto isWalk = [pathAsExists](const ibQueryPredicatePtr& term) {
		return term->m_kind == ibQueryPredicateKind::Leaf && IsWalkedAsExists(term->m_leaf, pathAsExists);
	};

	ibQueryExprPtr folded;
	for (auto term = terms.begin(); term != terms.end(); ) {
		if (!isWalk(*term)) {
			folded = fold(folded, negated ? BuildNegatedExpr(queryable, *term, mainQual, pathAsExists)
			                              : BuildPredicateExpr(queryable, *term, mainQual, pathAsExists));
			++term;
			continue;
		}
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path = (*term)->m_leaf.m_path;
		const auto next = std::stable_partition(term, terms.end(), [&](const ibQueryPredicatePtr& other) {
			return isWalk(other) && IsSameWalk(other->m_leaf.m_path, path);
		});
		folded = fold(folded, BuildPathExists(queryable, path, mainQual,
			[&](const std::shared_ptr<const ibBackendQueryable>& reached, const ibString& alias) {
				ibQueryExprPtr asked;
				for (auto same = term; same != next; ++same)
					asked = fold(asked, BuildReachedExpr(reached, (*same)->m_leaf, alias, negated));
				return asked;
			}));
		term = next;
	}
	return folded;
}

// A dot-walk RLS condition on the WRITE path -> a CORRELATED EXISTS (a write cannot JOIN). c.m_path is the
// reference chain [ref0, ref1, …, leafCol]: ref0 is a reference column on the outer (write) source, each
// further segment a reference on the prior target, and the last element the leaf attribute being compared.
//   EXISTS ( SELECT 1 FROM <t0> ex0 [JOIN <t1> ex1 ON ex0.<ref1> = ex1.<selfref> …]
//            WHERE ex0.<selfref> = <outer>.<ref0>            -- correlation back to the write row
//              AND <leaf condition on the last target> )
// Single-hop (s.Ref.Field) is the common case: one Scan, one correlation, the leaf. A path that cannot
// resolve a reference target / self-reference field THROWS (dropping it would widen the filter -> wrong rows).
ibQueryExprPtr ibMetaIRBuilder::BuildDotWalkExists(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                   const ibQueryCondition& c,
                                                   const ibString& mainQual, bool negated)
{
	return BuildPathExists(queryable, c.m_path, mainQual,
		[&c, negated](const std::shared_ptr<const ibBackendQueryable>& reached, const ibString& alias) {
			return BuildReachedExpr(reached, c, alias, negated);
		});
}

// The condition is qualified by the reached row's alias and FLAT: the walk is the caller's, so the copy carries neither
// the path nor the tag that asks for it. Handed over with them, one marked m_asExists came straight back to the walk, and
// back again. Its column is found again on the row reached: a composite reference reaches several tables, and each spells
// the field its own way.
ibQueryExprPtr ibMetaIRBuilder::BuildReachedExpr(const std::shared_ptr<const ibBackendQueryable>& reached,
                                                 const ibQueryCondition& c,
                                                 const ibString& alias, bool negated)
{
	ibQueryCondition flat = c;
	flat.m_path.clear();
	flat.m_asExists = false;
	flat.m_col = c.m_col != nullptr ? reached->ResolveColumnByName(c.m_col->GetName()) : nullptr;
	if (c.m_col != nullptr && flat.m_col == nullptr)
		return nullptr;
	const ibQueryExprPtr asked = BuildConditionExpr(reached, flat, alias, /*pathAsExists*/ false);
	return negated && asked ? ibNot(asked) : asked;
}

// The walk itself, for any test put to the row it ends at — a comparison (above), IS NULL, REFS.
ibQueryExprPtr ibMetaIRBuilder::BuildPathExists(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
                                                const ibString& mainQual,
                                                const std::function<ibQueryExprPtr(const std::shared_ptr<const ibBackendQueryable>&, const ibString&)>& test)
{
	if (path.size() < 2)
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
			_("a walk through a reference needs the reference and the field it reaches"));

	// Correlation back to the OUTER row: <target>.<selfref> = <outer>.<ref field>. The outer is the table itself
	// (DELETE / UPDATE, a single-table read — mainQual empty) or the alias the statement gave it. A bare name
	// would bind INSIDE the subquery, so the outer column is qualified explicitly.
	const ibString outerQual = mainQual.IsEmpty() ? queryable->GetQueryTableName() : mainQual;

	// ⭐ HOP BY HOP, EVERY TABLE A HOP CAN REACH. A reference that may point at several tables (an analytics slot:
	// a counterparty, an item, a contract) is walked into each of them that has the next field, and the walks
	// are ORed — each correlated by the reference's row key, the way the read's own composite walk joins them
	// (CompositeLeaf). Nested EXISTS rather than a join chain inside one subquery: a hop is one row at most, so
	// the two say the same, and nesting is what lets every hop fan out on its own.
	int aliases = 0;
	std::function<ibQueryExprPtr(const std::shared_ptr<const ibBackendQueryable>&, const ibString&, size_t)> hop =
		[&](const std::shared_ptr<const ibBackendQueryable>& owner, const ibString& ownerQual, size_t seg) -> ibQueryExprPtr {
			std::shared_ptr<const ibBackendQueryColumn> ref = owner->ResolveColumnByName(path[seg]->GetName());
			if (ref == nullptr)
				return nullptr;
			std::vector<std::shared_ptr<const ibBackendQueryable>> targets;
			if (const std::shared_ptr<const ibBackendQueryable> single = owner->GetProvider().ResolveReferenceTarget(owner, ref))
				targets.push_back(single);
			else
				targets = owner->GetProvider().ResolveReferenceTargets(owner, ref);

			ibQueryExprPtr any;
			for (const std::shared_ptr<const ibBackendQueryable>& target : targets) {
				if (target == nullptr || SelfReferenceField(target).empty()
				    || target->ResolveColumnByName(path[seg + 1]->GetName()) == nullptr
				    || !WalkEnters(target, path[seg + 1]))   // a CAST names the one type the walk goes into
					continue;
				const ibString alias = ibString::Format(ibT("ex%d"), aliases++);
				const ibQueryExprPtr inner = seg + 2 == path.size() ? test(target, alias) : hop(target, alias, seg + 1);
				if (!inner)
					continue;
				const ibQueryExprPtr correlation = SelfReferenceMatch(target, alias, ibColQ(ownerQual, WalkFieldOf(ref)));
				// EXISTS only tests row presence -> SELECT * (a bare ibFilter renders as SELECT *; no projected
				// const, which sidesteps FB's untyped-placeholder -804).
				any = OrFold(any, ibExists(ibFilter(ibScan(target->GetQueryTableName(), alias), AndFold(correlation, inner))));
			}
			return any;
		};

	const ibQueryExprPtr walked = hop(queryable, outerQual, 0);
	// No table the reference reaches has the field — a condition that can hold for no row. Refused rather than
	// answered FALSE: a walk that resolves nowhere is a name the author got wrong, and silence would hide it.
	if (!walked)
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
			ibString::Format(_("'%s' cannot be walked to: no table '%s' refers to has that field"),
				path.back()->GetName(), path.front()->GetName()));
	return walked;
}

ibQueryExprPtr ibMetaIRBuilder::BuildSemiJoinExists(const std::shared_ptr<const ibBackendQueryable>& queryable, const ibSemiJoinExists& sj,
                                                    const ibString& outerQual)
{
	// 🛑 WITH NOTHING TO COMPARE BY IT IS REFUSED, NOT LEFT OUT: this is how a role's restriction by another table is asked, and a
	// condition answered with none lets every row through (found in the review of 2026-12-27; nobody had met it).
	const auto lacksAKey = [](const auto& part) { return part.m_outerKey == nullptr || part.m_innerKey == nullptr; };
	if (sj.m_inner == nullptr || lacksAKey(sj) || std::any_of(sj.m_alsoKeys.begin(), sj.m_alsoKeys.end(), lacksAKey))
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
			ibString::Format(_("the rows of '%s' cannot be chosen by another table: the field they are compared by is not known"),
				queryable != nullptr ? queryable->GetQueryName() : ibString()));

	// One inside another — a line's document that a permission lets through — has a name of its own, or it would read itself.
	const ibString sjAlias = outerQual.StartsWith(ibT("sj")) ? outerQual + ibT("i") : ibString(ibT("sj"));

	// The inner's OWN conditions over the subquery alias — an inner dot-walk lowers to a NESTED EXISTS
	// (pathAsExists = true), so the inner's full richness (Where + dot-walk + captured runtime Params) rides
	// along, still never multiplying. Null predicate = the semi-join is presence-by-correlation only.
	ibQueryExprPtr innerWhere = BuildPredicateExpr(sj.m_inner, sj.m_where, sjAlias, /*pathAsExists*/ true);

	// Correlation: sj.<innerKey> <op> outer.<outerKey>. A reference key compares on its _RRRef field
	// (byte-identical), a scalar on its physical field — FirstSqlFieldOfColumn picks the single field either way;
	// a key of several kinds, within a kind (DecomposeColumnCompare). An EMPTY key meets an empty one by that
	// equality as well: an empty value of a kind a semi-join compares is written as one value — the zero key, the
	// type's own empty value (DecomposeEquality, 2026-11-18).
	ibQueryExprPtr correlation = DecomposeColumnCompare(FilterOpToBinOp(sj.m_op), sj.m_innerKey, sjAlias, sj.m_outerKey, outerQual);
	// …and the rest of a row, `(a, b) IN (SELECT x, y …)`: each pair one more equality, ANDed in.
	for (const ibSemiJoinExists::ibSemiJoinKeyPart& part : sj.m_alsoKeys) {
		correlation = AndFold(correlation, DecomposeColumnCompare(ibQueryBinOp::Eq, part.m_innerKey, sjAlias, part.m_outerKey, outerQual));
	}

	// ⭐⭐ NOT IN WHERE THE SERVER HAS NO ANTI-JOIN — the row's key among the outer's keys MINUS the select's, a POSITIVE
	// EXISTS. IN is the keys of both sides intersected and NOT IN their difference; Firebird hashes the first and probes
	// the inner per outer row for NOT EXISTS (minutes on 45 389 rows against 5, 2026-11-14). The difference is one fold —
	// both key sets laid under each other, tagged by side, the keys no select row joined kept (`HAVING MAX(side) = 0`;
	// Firebird has no EXCEPT) — and an EXISTS over it is a hash semi-join again: 1.6 s. The outer's keys are its whole
	// table's, a superset of the rows asked: a key is in the difference iff no select row has it, whoever else has it.
	// ⚠ A KEY HERE IS ONE FIELD, NEVER NULL — a NULL would group with the select's NULLs and drop a row NOT EXISTS keeps.
	// A key of one kind is: a row's own key never is NULL, and a value of one kind is written whole, its empty value as
	// one value (2026-11-18). A key of several kinds (a policy's recorder), another comparison, a source that is not a
	// plain table of this provider — NOT EXISTS.
	if (sj.m_negated && sj.m_op == ibQueryFilterOp::Equal && queryable != nullptr
	    && queryable->GetProvider().CanJoinOn(nullptr /* the base's statement, being written */)
	    && queryable->GetSourceRelation(ibString()) == nullptr && !queryable->GetQueryTableName().IsEmpty()) {
		// No driver to ask: the form that is right everywhere
		const std::shared_ptr<ibDatabaseLayer> driver = db_query;
		const bool antiJoin = driver == nullptr || driver->GetDialect().m_features.m_antiJoin;
		const ibString outerAlias = sjAlias + ibT("_o"), unionAlias = sjAlias + ibT("_u"), keysAlias = sjAlias + ibT("_k");
		std::vector<ibQueryExprPtr> outerSide, innerSide, rowSide;   // per pair: the key among the outer's, the select's, the row's
		bool sayable = !antiJoin;
		const auto oneKind = [](const std::shared_ptr<const ibBackendQueryColumn>& col) {
			return IsOneField(*col, DescribeColumnLayout(*col));   // compared as that field (DecomposeColumnCompare)
		};
		const auto take = [&](const std::shared_ptr<const ibBackendQueryColumn>& outerKey,
		                      const std::shared_ptr<const ibBackendQueryColumn>& innerKey) {
			sayable = sayable && oneKind(outerKey) && oneKind(innerKey);
			outerSide.push_back(ibColQ(outerAlias, FirstSqlFieldOfColumn(outerKey)));
			innerSide.push_back(ibColQ(sjAlias, FirstSqlFieldOfColumn(innerKey)));
			rowSide.push_back(ibColQ(outerQual, FirstSqlFieldOfColumn(outerKey)));
		};
		take(sj.m_outerKey, sj.m_innerKey);
		for (const ibSemiJoinExists::ibSemiJoinKeyPart& part : sj.m_alsoKeys)
			take(part.m_outerKey, part.m_innerKey);
		if (sayable) {
			const auto side = [](int which) { return ibCast(ibConst(ibValue(which)), ibTypeNumber(1, 0)); };   // typed: a bare one is -804
			std::vector<ibQueryProjItem> outerKeys, innerKeys, keys;
			std::vector<ibQueryExprPtr> byKey;
			ibQueryExprPtr matched;
			for (size_t i = 0; i < rowSide.size(); ++i) {
				const ibString name = ibString::Format(ibT("k%u"), static_cast<unsigned>(i));
				outerKeys.push_back({ outerSide[i], name });
				innerKeys.push_back({ innerSide[i], name });
				keys.push_back({ ibColQ(unionAlias, name), name });
				byKey.push_back(ibColQ(unionAlias, name));
				matched = AndFold(matched, ibBinOp(ibQueryBinOp::Eq, ibColQ(keysAlias, name), rowSide[i]));
			}
			outerKeys.push_back({ side(0), ibT("s") });
			innerKeys.push_back({ side(1), ibT("s") });
			const ibQueryRelPtr innerRows = ibScan(sj.m_inner->GetQueryTableName(), sjAlias);
			const ibQueryRelPtr both = ibUnionAll(
				ibDistinct(ibProject(ibScan(queryable->GetQueryTableName(), outerAlias), std::move(outerKeys))),
				ibDistinct(ibProject(innerWhere ? ibFilter(innerRows, innerWhere) : innerRows, std::move(innerKeys))));
			const ibQueryRelPtr missing = ibAggregate(ibSubquery(both, unionAlias), std::move(keys), std::move(byKey),
				ibBinOp(ibQueryBinOp::Eq, ibFunc(ibT("MAX"), { ibColQ(unionAlias, ibT("s")) }), ibConst(ibValue(0))));
			return ibExists(ibFilter(ibSubquery(missing, keysAlias), matched));
		}
	}

	// SELECT * (a bare ibFilter → SELECT *); inner Where AND the correlation as the subquery WHERE.
	return ibExists(ibFilter(ibScan(sj.m_inner->GetQueryTableName(), sjAlias), AndFold(innerWhere, correlation)),
	                sj.m_negated);
}

// A bare constant projected into a SELECT list (or a CASE branch) reaches the DB as an UNTYPED
// placeholder (SELECT ? AS x) — Firebird and other strict engines cannot infer its type and reject the
// statement (FB -804 "Data type unknown"). Pin the type with a CAST derived from the value. The target is
// a CANONICAL ibColumnType, NOT a SQL string: the L2-1 renderer spells it per-DBMS through the dialect
// TYPE-MAP (ibQueryRenderer::MapType), so the SQLite date-affinity (TEXT), boolean (INTEGER) and the
// FB narrow-DECIMAL forks are all closed at render time — the one place that owns the dialect.
static ibColumnType CastTypeForConst(const ibValue& v)
{
	switch (v.GetType()) {
	case ibValueTypes::TYPE_STRING: {
		const size_t n = v.GetString().length();
		return ibTypeString(static_cast<int>(n > 0 ? n : 1));
	}
	case ibValueTypes::TYPE_DATE:    return ibTypeDate();          // dialect: TIMESTAMP (FB / PG) / TEXT (SQLite)
	case ibValueTypes::TYPE_BOOLEAN: return ibTypeBoolean();       // dialect: BOOLEAN (FB / PG) / INTEGER (SQLite)
	default: {
		// Eighteen digits, six of them decimals, and more where the value has more: 12345678901234 went to Firebird as a
		// NUMERIC(18, 6), sixty-four bits it does not fit in, and came back negative (2026-12-29).
		const ibQualifierNumber held = ibLowering::TypeOfValue(v).GetNumberQualifier();
		const int scale = std::max(6, static_cast<int>(held.m_scale));
		return ibTypeNumber(held.m_precision == 0 ? ibQualifierNumber::kMaxPrecision
			: std::clamp(held.m_precision - held.m_scale + scale, 18, static_cast<int>(ibQualifierNumber::kMaxPrecision)), scale);
	}
	}
}

ibQueryExprPtr ibMetaIRBuilder::BuildColumnExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                const ibQueryColumnExprPtr& expr,
                                                const ibString& mainQual)
{
	return BuildColumnExpr(queryable, expr, mainQual, ibValueTypes::TYPE_EMPTY);
}

ibQueryExprPtr ibMetaIRBuilder::BuildColumnExpr(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                const ibQueryColumnExprPtr& expr,
                                                const ibString& mainQual, ibValueTypes kind)
{
	if (!expr)
		return nullptr;
	switch (expr->m_kind) {
	case ibQueryColumnExprKind::Column: {
		// A NAMED field wins over the first one: a composite column read field by field is the only way
		// a value spread across several of them survives an expression (see ibQueryColumnExpr::ColField).
		if (expr->m_col == nullptr)
			return nullptr;
		const ibString field = expr->m_field.IsEmpty() ? FirstSqlFieldOfColumn(expr->m_col, kind) : expr->m_field;
		// ⭐ A DAY IN AN EXPRESSION IS THE MOMENT IT BEGINS. Kept as the server's DATE it stood in no CASE beside a date and time
		// ("Datatypes are not comparable in expression CASE" — an ISNULL of a dismissal day), and the end of its day came out as
		// its beginning, so a condition up to it lost the day whole (2026-12-31).
		const ibTypeDescription type = expr->m_col->GetTypeValueDesc();
		if (type.ContainType(ibValueTypes::TYPE_DATE)) {
			// …of a nested query too, whose one field is laid out with no type: the column's own says it.
			const bool computedDay = IsComputedColumn(expr->m_col) && ibIsPlainScalarType(type)
				&& type.GetDateFraction() == ibDateFractions::ibDateFractions_Date;
			for (const ibColumnSlot& slot : DescribeColumnLayout(*expr->m_col))
				if (slot.m_name == field && (computedDay || IsDayAlone(slot.m_type)))
					return ibCast(ibColQ(mainQual, field), ibTypeDate());
		}
		return ibColQ(mainQual, field);
	}

	case ibQueryColumnExprKind::Const:
		// CAST the placeholder so a bare projected constant carries a type (FB -804 otherwise). Harmless
		// inside arithmetic / CASE, where the type was already inferable.
		return ibCast(ibConst(expr->m_const), CastTypeForConst(expr->m_const));

	case ibQueryColumnExprKind::Arith: {
		const ibQueryBinOp op =
			expr->m_arith == ibQueryColumnArithOp::Add ? ibQueryBinOp::Add
			: expr->m_arith == ibQueryColumnArithOp::Concat ? ibQueryBinOp::Concat
			: expr->m_arith == ibQueryColumnArithOp::Sub ? ibQueryBinOp::Sub
			: expr->m_arith == ibQueryColumnArithOp::Mul ? ibQueryBinOp::Mul
			: expr->m_arith == ibQueryColumnArithOp::Div ? ibQueryBinOp::Div
			                                             : ibQueryBinOp::Mod;
		// Concatenation takes strings, the rest numbers.
		const ibValueTypes operand = op == ibQueryBinOp::Concat ? ibValueTypes::TYPE_STRING : ibValueTypes::TYPE_NUMBER;
		return ibBinOp(op, BuildColumnExpr(queryable, expr->m_lhs, mainQual, operand),
		                   BuildColumnExpr(queryable, expr->m_rhs, mainQual, operand));
	}

	case ibQueryColumnExprKind::Case: {
		// ⭐ A CONSTANT DATE BESIDE A FIELD OF THE TIME ALONE is said as that field is, when the field can hold it: a TIME and
		// a TIMESTAMP are no arms of one CASE to Firebird, and `ISNULL(Start, DATETIME(1, 1, 1))` of a time field was refused
		// whole (#981). (A field of the day alone is read as a moment above.)
		const ibBackendQueryColumn* dated = nullptr;
		const auto holdsADate = [&dated](const ibQueryColumnExprPtr& arm) {
			if (arm && arm->m_kind == ibQueryColumnExprKind::Column && arm->m_col != nullptr && dated == nullptr
			    && arm->m_col->GetTypeValueDesc().ContainType(ibValueTypes::TYPE_DATE))
				dated = arm->m_col.get();
		};
		for (const auto& wt : expr->m_cases)
			holdsADate(wt.second);
		holdsADate(expr->m_else);
		// Its arms are what it answers with: of the kind it is asked for.
		const auto arm = [&](const ibQueryColumnExprPtr& e) {
			if (dated != nullptr && e->m_kind == ibQueryColumnExprKind::Const && e->m_const.GetType() == ibValueTypes::TYPE_DATE
			    && dated->GetTypeValueDesc().GetDateQualifier().Adjust(e->m_const.GetDate()) == e->m_const.GetDate())
				for (const ibColumnSlot& slot : DescribeColumnLayout(*dated))
					if (slot.m_role == ibColumnRole::Date && !IsDayAlone(slot.m_type))
						return ibCast(ibConst(e->m_const), slot.m_type);
			return BuildColumnExpr(queryable, e, mainQual, kind);
		};
		std::vector<std::pair<ibQueryExprPtr, ibQueryExprPtr>> cases;
		for (const auto& wt : expr->m_cases)
			cases.emplace_back(BuildPredicateExpr(queryable, wt.first, mainQual), wt.second ? arm(wt.second) : nullptr);
		return ibCase(std::move(cases), expr->m_else ? arm(expr->m_else) : nullptr);
	}

	case ibQueryColumnExprKind::PeriodTrunc:
		// Straight through to the L2-1 node of the same name — the dialect's truncation map does the
		// spelling. Nothing engine-specific reaches this far up, which is the point: a totals rebuild
		// groups the movements by the very expression the maintenance trigger keys rows with.
		return ibPeriodTrunc(BuildColumnExpr(queryable, expr->m_lhs, mainQual, ibValueTypes::TYPE_DATE), expr->m_periodUnit);

	// The calendar's other four, each straight through to the L2-1 node of the same name. They carry
	// no spelling and no arithmetic of their own — the dictionaries do that — so this is a mapping
	// and stays one.
	case ibQueryColumnExprKind::PeriodEnd:
		return ibPeriodEnd(BuildColumnExpr(queryable, expr->m_lhs, mainQual, ibValueTypes::TYPE_DATE), expr->m_periodUnit);

	case ibQueryColumnExprKind::DateAdd:
		return ibDateAdd(BuildColumnExpr(queryable, expr->m_lhs, mainQual, ibValueTypes::TYPE_DATE), expr->m_periodUnit,
			expr->m_args.empty() ? nullptr : BuildColumnExpr(queryable, expr->m_args.front(), mainQual, ibValueTypes::TYPE_NUMBER));

	case ibQueryColumnExprKind::DateDiff:
		return ibDateDiff(BuildColumnExpr(queryable, expr->m_lhs, mainQual, ibValueTypes::TYPE_DATE),
		                  BuildColumnExpr(queryable, expr->m_rhs, mainQual, ibValueTypes::TYPE_DATE), expr->m_periodUnit);

	case ibQueryColumnExprKind::DatePart:
		return ibDatePartOf(BuildColumnExpr(queryable, expr->m_lhs, mainQual, ibValueTypes::TYPE_DATE), expr->m_datePart);

	case ibQueryColumnExprKind::Substring: {
		// A position goes as the number it is, and the renderer writes it as that integer (ibQueryRenderer, Substring):
		// cast as a projected constant is, NUMERIC(18,6), it is no position PostgreSQL's substring takes.
		const auto position = [&](size_t i) -> ibQueryExprPtr {
			if (expr->m_args.size() <= i || !expr->m_args[i])
				return nullptr;
			const ibQueryColumnExprPtr& arg = expr->m_args[i];
			return arg->m_kind == ibQueryColumnExprKind::Const ? ibConst(arg->m_const)
			                                                    : BuildColumnExpr(queryable, arg, mainQual, ibValueTypes::TYPE_NUMBER);
		};
		const ibQueryExprPtr cut = ibSubstring(BuildColumnExpr(queryable, expr->m_lhs, mainQual, ibValueTypes::TYPE_STRING),
			position(0), position(1));
		// ⭐ …AND A CONSTANT LENGTH IS THE STRING'S. `SUBSTRING(Comment, 1, 100)` and `CAST(Comment AS String(100))` are one
		// reading, a string of 100 — and so a string of no limit, which an engine keeps as a text it cannot order or group
		// by (a BLOB on Firebird), comes back as one it can. Past the longest string a field declares it stays as it was.
		const ibQueryColumnExprPtr length = expr->m_args.size() > 1 ? expr->m_args[1] : nullptr;
		if (length != nullptr && length->m_kind == ibQueryColumnExprKind::Const
		    && length->m_const.GetType() == ibValueTypes::TYPE_NUMBER) {
			const long n = static_cast<long>(length->m_const.GetNumber().ToInt());
			if (n > 0 && n <= MAX_LENGTH_STRING)
				return ibCast(cut, ibTypeString(static_cast<int>(n)));
		}
		return cut;
	}

	case ibQueryColumnExprKind::WindowAgg: {
		// ⭐⭐ THE ONE FIGURE OF A REPORT THE SERVER CAN COMPUTE WITHOUT A PUSH-DOWN OF THE FOLD.
		// `SUM(x) OVER (PARTITION BY <levels above it>)` returns a value per ROW, so no ROLLUP and no
		// GROUPING SETS are involved — and the clause is spelled by the one renderer every driver
		// already shares (ibRenderOverClause). An EMPTY partition is `OVER ()`: the whole result,
		// which is what a share of the report is measured against.
		// ⚠ A RANKING CALL TAKES NO ARGUMENT — `ROW_NUMBER()`, `RANK()`, `DENSE_RANK()` — and that is
		// carried by the absence of one rather than by a flag: an expression with nothing to fold
		// simply has no input, and the same code writes both families.
		// What it folds is a figure, as an aggregate's argument is; the keys below are of any kind.
		std::vector<ibQueryExprPtr> args;
		if (const ibQueryExprPtr arg = BuildColumnExpr(queryable, expr->m_lhs, mainQual, ibValueTypes::TYPE_NUMBER))
			args.push_back(arg);
		// ⭐ A KEY THAT IS A FIELD IS KEPT APART AND SORTED BY ALL IT LIES IN — as a GROUP BY and an ORDER BY of it are. By the first of
		// its fields alone, a value of several types was kept apart by whether it is True, and a moment sorted by its date (2026-12-31).
		const auto fieldsOf = [&](const ibQueryColumnExprPtr& key, bool sorted) {
			std::vector<ibQueryExprPtr> fields;
			if (key && key->m_kind == ibQueryColumnExprKind::Column && key->m_col != nullptr && key->m_field.IsEmpty()
				&& DescribeColumnLayout(*key->m_col).size() > 1)
				for (const ibString& field : sorted ? ColumnSortFields(*key->m_col) : ColumnFieldNames(*key->m_col))
					fields.push_back(ibColQ(mainQual, field));
			else if (const ibQueryExprPtr k = BuildColumnExpr(queryable, key, mainQual))
				fields.push_back(k);
			return fields;
		};
		ibQueryWindow window;
		for (const ibQueryColumnExprPtr& key : expr->m_partition)
			for (const ibQueryExprPtr& k : fieldsOf(key, /*sorted*/false))
				window.m_partitionBy.push_back(k);
		for (const auto& key : expr->m_windowOrder)
			for (const ibQueryExprPtr& k : fieldsOf(key.first, /*sorted*/true))
				window.m_orderBy.push_back(ibQuerySortKey{ k, key.second ? ibQuerySortDir::Asc
				                                                         : ibQuerySortDir::Desc });
		// ⭐ THE CONCEPT IS SPELLED HERE, and nowhere above. L3 names the call and the frame in its own
		// words; what they are written as belongs to this tier, exactly as a period truncation does.
		window.m_frame = expr->m_windowFrame == ibQueryWindowFrame::Range ? ibQueryFrame::RangeThroughPeers
		                                                                  : ibQueryFrame::NoFrame;
		return ibWindowed(ibFunc(WindowFnName(expr->m_windowFn), std::move(args)), std::move(window));
	}

	// A finished result's column, and a question put to a value, have no SQL. PRESENTATION, VALUETYPE
	// and a CAST are answered over the row after it comes back; an OutputRef names a column of that
	// result, not of this table. nullptr is what the condition path already refuses to send.
	// ⭐ …EXCEPT IN THE HAVING OF THE FOLD THAT PUBLISHES IT: there the name is the fold, written as the projection
	// writes it (ibAggregateOutputsScope).
	case ibQueryColumnExprKind::OutputRef:
		if (t_aggregateOutputs != nullptr) {
			const auto published = t_aggregateOutputs->find(expr->m_outputName);
			if (published != t_aggregateOutputs->end())
				return published->second;
		}
		return nullptr;
	case ibQueryColumnExprKind::ValueAsk:
		return nullptr;
	}
	return nullptr;
}

// ⭐ WHAT A COLUMN IS SORTED ON, standing where `qual` says — the fields of its layout that carry a value, in
// order: one for a scalar, the date and the reference for a moment, the kind's fields and its reference for an
// order column (ibBackendColumnSortOrder). One answer for the column read on the main scan (BuildSortKeys) and
// for the same column reached through a join (a walk's leaf), which took its FIRST field only and so sorted a
// moment by the date alone.
//
// A reference's identity is (guid, type). ColumnValueFields gives the _RRRef guid; the _RTRef type follows as the
// tiebreak where the column holds one type, and stands before the guid where it holds several — in lockstep with
// BuildAnchorPredicate and CompareValueLS (reference clsids order by metaId). The fields are ColumnSortFields — the same an index is
// built over (ibStructureBatch::CreateIndex), so the engine can walk the index instead of sorting.
static std::vector<ibQueryExprPtr> SortFieldsOf(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& qual)
{
	std::vector<ibQueryExprPtr> fields;
	for (const ibString& name : ColumnSortFields(*col))
		fields.push_back(ibColQ(qual, name));
	return fields;
}

std::vector<ibQuerySortKey> ibMetaIRBuilder::BuildSortKeys(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                           const std::vector<ibQuerySortItem>& sorts,
                                                           bool reverse,
                                                           const ibString& mainQual)
{
	std::vector<ibQuerySortKey> keys;

	// Every identity / user sort is a REAL column now (catalog's uuid included — no null
	// sentinel, no row-key special pass). Each column self-describes its physical fields
	// (GetValueFields), so no ResolveAttribute: an attribute column returns its authoritative
	// field list, a temp / raw column its bare field. One uniform pass.
	for (const ibQuerySortItem& s : sorts) {
		if (s.m_expr) {   // ORDER BY <expression> (CASE / arithmetic / value) — lower the L3 expr to L2-1, sort on it
			ibQuerySortKey k;
			k.m_expr = BuildColumnExpr(queryable, s.m_expr, mainQual);
			k.m_dir  = (reverse ? !s.m_ascending : s.m_ascending) ? ibQuerySortDir::Asc : ibQuerySortDir::Desc;
			keys.push_back(std::move(k));
			continue;
		}
		if (s.m_col == nullptr) continue;
		if (!s.m_path.empty()) continue;   // dot-walk sort — emitted inline by BuildPageIR (qualified by its join alias)
		const bool asc = reverse ? !s.m_ascending : s.m_ascending;
		for (ibQueryExprPtr& field : SortFieldsOf(s.m_col, mainQual)) {
			ibQuerySortKey k;
			k.m_expr = std::move(field);
			k.m_dir  = asc ? ibQuerySortDir::Asc : ibQuerySortDir::Desc;
			keys.push_back(std::move(k));
		}
	}

	return keys;
}

ibQueryExprPtr ibMetaIRBuilder::BuildAnchorPredicate(const std::shared_ptr<const ibBackendQueryable>& /*queryable*/,
                                                     const std::vector<ibQuerySortItem>& sorts,
                                                     const std::vector<ibValue>& values,
                                                     ibFetchDirection direction,
                                                     const ibString& mainQual)
{
	// The keyset compares on the SAME fields BuildSortKeys drives the ORDER BY with, so keyset and sort agree
	// (a divergent field set re-reads the page head = duplicates). A REFERENCE contributes TWO fields — its _RRRef
	// guid and its _RTRef type, in the order the column is sorted in (ColumnSortFields) — so the anchor value (a
	// reference) encodes to its guid BLOB (ReferenceKeyBlob — a true binary reference compare) and its clsid; a
	// scalar rides inline as ibConst.
	auto valueAt = [&](size_t i) -> ibValue { return i < values.size() ? values[i] : ibValue(); };
	auto operand = [&](const std::shared_ptr<const ibBackendQueryColumn>& col, const ibValue& v) -> ibQueryExprPtr {
		if (ibQueryExprPtr blob = ReferenceKeyBlob(v)) return blob;   // reference -> real _RRRef binary blob
		return ColumnConst(col, v);                                   // the raw uuid key -> its bytes; else inline
	};

	// Flatten each sort column into its comparison KEYS: a scalar is one key; a REFERENCE is two, matching
	// BuildSortKeys' ORDER BY and CompareValueLS (reference clsids order by metaId). Both keys read the SAME
	// anchor reference value.
	std::vector<ibQuerySortKey> keys;
	std::vector<ibQueryExprPtr> operands;
	size_t i = 0;
	for (const ibQuerySortItem& s : sorts) {
		if (s.m_col == nullptr) continue;
		if (!s.m_path.empty()) continue;   // dot-walk sort is not a keyset anchor key (joined column, not on the main scan)
		const std::shared_ptr<const ibBackendQueryColumn>& col = s.m_col;
		const ibQuerySortDir dir = s.m_ascending ? ibQuerySortDir::Asc : ibQuerySortDir::Desc;
		const ibValue v = valueAt(i++);
		// …the field of the anchor's own kind: a column of several kinds keeps one per kind, and its first leads by the
		// layout, not by the value — a page past `k = 2` over a column of no type compared its `_B` and found no row
		// (2026-11-19).
		keys.push_back({ ibColQ(mainQual, FirstSqlFieldOfColumn(col, v.GetType())), dir });
		operands.push_back(operand(col, v));
		if (IsReferenceValued(col)) {
			ibValueReferenceDataObject* refObj = nullptr;
			const ibClassId clsid = (v.ConvertToValue(refObj) && refObj != nullptr) ? refObj->GetClassType() : 0;
			const ibString type = col->GetPhysicalName() + ibFieldSuffix(ibColumnRole::ReferenceType);
			const size_t past = ColumnSortFields(*col).front() == type ? 1 : 0;   // the type before the key just put down, or after it
			keys.insert(keys.end() - past, { ibColQ(mainQual, type), dir });
			operands.insert(operands.end() - past, ibConst(ibValue(ibNumber(clsid))));
		}
	}
	return BuildAnchorPredicate(keys, operands, direction);
}

ibQueryExprPtr ibMetaIRBuilder::BuildAnchorPredicate(const std::vector<ibQuerySortKey>& keys,
                                                     const std::vector<ibQueryExprPtr>& operands,
                                                     ibFetchDirection direction)
{
	const bool forward = (direction == ibFetchDirection::Forward) ||
	                     (direction == ibFetchDirection::Reset);
	const bool inclusiveTail = (direction == ibFetchDirection::Reset);

	auto ascending   = [&](size_t i) { return keys[i].m_dir == ibQuerySortDir::Asc; };
	auto strictOp    = [&](size_t i) { return (forward == ascending(i)) ? ibQueryBinOp::Gt : ibQueryBinOp::Lt; };
	auto inclusiveOp = [&](size_t i) { return (forward == ascending(i)) ? ibQueryBinOp::Ge : ibQueryBinOp::Le; };

	auto eqUpTo = [&](size_t kExclusive) -> ibQueryExprPtr {
		ibQueryExprPtr eq;
		for (size_t j = 0; j < kExclusive; ++j)
			eq = AndFold(eq, ibBinOp(ibQueryBinOp::Eq, keys[j].m_expr, operands[j]));
		return eq;
	};

	const size_t count = std::min(keys.size(), operands.size());
	ibQueryExprPtr predicate;
	for (size_t i = 0; i < count; ++i) {
		const bool isLast = (i + 1 == count);
		const ibQueryBinOp op = (inclusiveTail && isLast) ? inclusiveOp(i) : strictOp(i);
		ibQueryExprPtr clause = AndFold(eqUpTo(i), ibBinOp(op, keys[i].m_expr, operands[i]));
		predicate = OrFold(predicate, clause);
	}

	// ⭐ …AND THE FIRST FIELD'S BOUND IN FRONT OF IT. Every clause above holds the first field past or at the
	// anchor, so the bound says nothing new about the rows — it says where the index walk STARTS. Without it
	// the engine walks the list's index from its first entry and tests each against the OR, so a page near
	// the end of a million movements cost the whole walk up to it.
	if (count > 1)
		predicate = AndFold(ibBinOp(inclusiveOp(0), keys[0].m_expr, operands[0]), predicate);

	return predicate;
}

ibQueryExprPtr ibMetaIRBuilder::BuildParentRefPredicate(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                        const ibString& refDataField,
                                                        const ibValue& parentKey,
                                                        bool isTopLevel,
                                                        const ibString& mainQual)
{
	// Non-root: compare the hierarchy column against the parent KEY value itself. A reference encodes to its own
	// _RRRef blob (ReferenceKeyBlob — the pure guid; a globally-unique guid identifies the parent within the
	// table); a non-reference key rides inline (ibConst). This is the SAME encoding the keyset anchor uses.
	if (!isTopLevel) {
		if (ibQueryExprPtr blob = ReferenceKeyBlob(parentKey))
			return ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, refDataField), blob);
		return ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, refDataField), ibConst(parentKey));
	}
	// Root level: the row has NO PARENT — the zero-guid key, the one spelling of an empty reference: what a
	// write stores, what a row a seed fills in part holds (the field's DEFAULT, structureBatch.cpp), what a
	// deleted folder leaves its children (DeleteData writes the empty value).
	//
	// ⚠⚠ IT HAD A SECOND SPELLING, SQL NULL in a row whose field was never written (a column added by a
	// restructuring to rows that already existed), and the sentinel alone — `NULL = <blob>` is UNKNOWN, not
	// true — dropped every such row out of the ROOT level: flat, the list showed everything, and lost part of
	// itself the moment it became a tree ("as soon as the hierarchy appears, some elements disappear"). The
	// root took both until a field was made holding its DEFAULT (2026-11-18); a base older than that is refilled.
	//
	// All rows of this single hierarchy table share the type (the _RTRef column), so the _RRRef test
	// alone identifies the roots. (A non-reference hierarchy's roots would compare inline; none exist.)
	ibReference ref{ ibGuidImpl{} };
	ibQueryExprPtr rootTest = ibBinOp(ibQueryBinOp::Eq, ibColQ(mainQual, refDataField), ibConstBlob(&ref, sizeof(ibReference)));

	// ⚠ A THIRD SPELLING EXISTS IN OLD BASES, AND IT IS NOT THIS PREDICATE'S JOB TO ABSORB IT.
	//
	// Rows were found whose parent field holds neither NULL nor the sentinel this builds. Measured,
	// not guessed: in a base created before `sizeof(ibReference)` went 20 → 16 (the metaId moved out
	// to the _RTRef column), the column is still 20 bytes wide and every value written back then
	// carries the metaId in its tail — an EMPTY parent reads `00…00 ec030000`, a real one
	// `<guid> ec030000`. Today's code binds 16 bytes, the server pads with zeroes, and the compare
	// matches rows written since and none written before. Those rows are invisible in the tree,
	// unwritable (the rewrite keys on the same column) and yet readable and deletable.
	//
	// It was tempting to widen the ROOT test until they fell into it — the first attempt did exactly
	// that with `OR NOT EXISTS (SELECT … FROM <same table> WHERE key = <main>.<parent>)`, emptied the
	// list completely and was reverted (the outer scan carries no alias here, so the correlated
	// reference bound to the subquery's own table). It would also have been the wrong cure: the
	// parent is not dangling, it is EMPTY in an older layout, and a per-row existence subquery on
	// every page forever is a heavy price for a defect that belongs to a moment in the past.
	//
	// The two real answers, both elsewhere:
	//   * a genuine dangling parent — a folder that was deleted — no longer happens: deleting an
	//     object clears the reference to itself in its children, in the same transaction
	//     (ibValueRecordDataObjectRef::DeleteData);
	//   * old-layout rows are a MIGRATION, which is what the declared compatibility version exists
	//     for (docs/private/compatibility-version.md). A change to a physical constant with data already in
	//     the field needs a rung and a branch — not a predicate that carries the past forever.
	return rootTest;
}

ibQueryExprPtr ibMetaIRBuilder::BuildKeyInPredicate(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                    const std::vector<ibValue>& keyValues,
                                                    const ibString& mainQual)
{
	// ⭐⭐ THE PREFIX ONCE, THE KEYS AS ONE LIST — `_TYPE = … AND _RTRef = … AND _RRRef IN (…)`. It was an
	// OR of whole-key equalities, one per value; both reach the index, but the OR plans a branch per key:
	// five hundred employees counted in 44 ms that way and in 4 ms this way (MEASURED 2026-09-12, Firebird,
	// `INDEX (CATALOG1460_REF_UQ)` once instead of five hundred times).
	//
	// 🛑 AND EACH KEY IS SPELLED IN THE COLUMN'S FORM (ColumnConst). It went in as `ibConst(v)` — the guid as
	// TEXT against a sixteen-byte field, which matches nothing and says nothing (see ColumnConst). Nobody
	// called WhereKeyIn, so nobody saw it; reading references together is its first caller.
	//
	// An empty set stays an answer: `x IN ()` renders `1 = 0` (QueryRenderer.In_EmptyListIsConstantFalse).
	std::shared_ptr<const ibBackendQueryColumn> key = RowKeyColumn(queryable);
	const bool identity = ColumnHoldsIdentity(key);   // once for the list — see ColumnHoldsIdentity
	std::vector<ibQueryExprPtr> vals;
	vals.reserve(keyValues.size());
	for (const ibValue& v : keyValues)
		vals.push_back(identity ? IdentityConst(v) : ibConst(v));
	return AndFold(RowKeyIndexPrefix(key, mainQual),
		ibIn(ibColQ(mainQual, RowKeyField(queryable)), std::move(vals)));
}

// ==========================================================================

// (Why it raises — registerQueryLowering.h.) Asked of the base, not of the session's channel: that one takes a connection to
// answer.
void ibRequireOpenBase()
{
	const std::shared_ptr<ibDatabaseLayer> base = db_query;
	if (base == nullptr || !base->IsOpen())
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection, _("Database is not open!"));
}

// ⭐ ONE SOURCE, OR NOTHING IS READ. A join or a union reaches this provider as the composite it is
// (ibQueryComposer::OverComposite); handed one as a tree, the statement would read its primary source alone and
// answer for the whole of it without a word — so it is refused in words instead.
static void RequireOneSource(const ibDataQuerySpec& spec)
{
	if (spec.m_root != nullptr && spec.m_root->m_kind != ibQueryNode::Kind::Source)
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
			_("a join or a union is read as the source it composes, never handed to a table's read as a tree"));
}

// ⭐⭐ WHAT A READ OR A WRITE ASKED TO HOLD (the door's WithLock), held by the transaction its statement runs in — the
// caller says how, the machinery is ExecuteLock (beside ExecuteWrite). A key names a row's fields as a query names
// them, so a write and a `LOCK … WHERE Item = &I` meet on the same words; a column no query names (a raw row key) keys
// nothing, which only makes a key coarser. Outside a transaction nothing is held — a statement is whole by itself —
// nor where the open transaction is the lock itself (SQLite): both asked of the connection the statement runs on.
static constexpr size_t kLockRows = 1000;   // past it, one key: the fields every row agrees on — a record set's filter

static bool ibHoldsForTransaction(const ibDataQuerySpec& spec)
{
	ibConnectionScope scope(spec.m_holder);
	return scope && scope->IsActiveTransaction() && !scope->GetDialect().m_rowLockSuffix.IsEmpty();
}

static bool ibIsLockField(const ibBackendQueryable& queryable, const std::shared_ptr<const ibBackendQueryColumn>& column)
{
	return column != nullptr && queryable.ResolveColumnByName(column->GetName()) != nullptr;
}

static void ibHoldKeys(ibDbTableProvider& provider, const ibDataQuerySpec& spec, std::vector<ibLockItem> keys)
{
	if (keys.size() > kLockRows) {
		ibLockItem common = ibLockItem::ForNamespace(ibEmptyString, *spec.m_lock);
		for (const auto& field : keys.front().keyFields) {
			const bool agreed = std::all_of(keys.begin(), keys.end(), [&field](const ibLockItem& key) {
				return std::any_of(key.keyFields.begin(), key.keyFields.end(), [&field](const auto& other) {
					return other.first == field.first && other.second.CompareValueEQ(field.second);
				});
			});
			if (agreed)
				common.keyFields.push_back(field);
		}
		keys = { std::move(common) };
	}
	provider.ExecuteLock(spec, keys);   // the spec's WithLock: the provider gives the hold to the transaction itself
}

// A read: the values its conditions tie a field to. None tie one — the whole table.
static void ibHoldRead(ibDbTableProvider& provider, const ibDataQuerySpec& spec)
{
	// A read held exclusively is held for a change (a record set's LockForUpdate): outside a transaction nothing would
	// hold it, and it is refused rather than read unheld.
	if (*spec.m_lock == ibLockMode::Exclusive)
		if (ibConnectionScope scope(spec.m_holder); !scope || !scope->IsActiveTransaction())
			ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::NoTransaction,
				_("LockForUpdate holds the set until the transaction ends, and no transaction is open: begin one before Read"));
	if (!ibHoldsForTransaction(spec))
		return;
	ibLockItem key = ibLockItem::ForNamespace(ibEmptyString, *spec.m_lock);
	for (const ibQueryCondition& condition : spec.m_conditions)
		if (condition.m_op == ibQueryFilterOp::Equal && condition.m_path.empty()
			&& ibIsLockField(*spec.m_queryable, condition.m_col))
			key.keyFields.emplace_back(condition.m_col->GetName(), condition.m_value);
	ibHoldKeys(provider, spec, { std::move(key) });
}

// A write: each row it writes, by the fields it writes. A delete: each row it deletes, read first — past kLockRows of
// them, what its conditions tie (a record set's filter), as a read holds.
static void ibHoldWrite(ibDbTableProvider& provider, const ibDataQuerySpec& spec, ibDataQueryBuilder::WriteKind kind)
{
	if (!ibHoldsForTransaction(spec))
		return;
	const ibLockMode mode = *spec.m_lock;
	std::vector<ibLockItem> keys;
	std::set<ibString> taken;   // one key once, however many rows share it
	// ⭐ PAST kLockRows A KEY'S TEXT IS NOT ASKED FOR: ibHoldKeys holds what they all share then, and finds it by the values.
	// Written for every row, it was a third of writing a set of 40 000 (sampler, 2026-12-23).
	const auto take = [&keys, &taken](ibLockItem key) {
		if (keys.size() > kLockRows || taken.insert(key.KeyData()).second)
			keys.push_back(std::move(key));
	};

	if (kind == ibDataQueryBuilder::WriteKind::Delete) {
		ibDataQuerySpec rows = spec;
		rows.m_lock.reset();   // the read only finds the rows: its own hold would be the coarse one
		ibReadPageRequest page;
		page.m_count = 0;      // every matching row
		ibDataQueryResult selection = provider.ExecuteRead(rows, page);
		const auto columns = spec.m_queryable->GetQueryColumns();
		size_t read = 0;
		while (selection.Next()) {
			if (++read > kLockRows) {
				ibHoldRead(provider, spec);
				return;
			}
			ibLockItem key = ibLockItem::ForNamespace(ibEmptyString, mode);
			for (const std::shared_ptr<const ibBackendQueryColumn>& column : columns)
				if (column != nullptr)
					key.keyFields.emplace_back(column->GetName(), selection.GetValue(column));
			take(std::move(key));
		}
	}
	else {
		// ⭐ A COLUMN IS ASKED OF THE SOURCE ONCE A WRITE, not once a row: the rows name the same columns, and a register
		// builds its whole list for every question. Asked per field of every row, it was 58% of a held write over a
		// year of postings (sampler, 2026-12-17).
		std::map<ibString, bool> keying;   // a column's name → whether it keys
		for (const ibWriteRow& row : spec.m_writeRows) {
			ibLockItem key = ibLockItem::ForNamespace(ibEmptyString, mode);
			for (const auto& [column, value] : row) {
				if (column == nullptr)
					continue;
				auto [known, first] = keying.try_emplace(column->GetName());
				if (first)
					known->second = ibIsLockField(*spec.m_queryable, column);
				if (known->second)
					key.keyFields.emplace_back(column->GetName(), value);
			}
			take(std::move(key));
		}
	}
	if (!keys.empty())
		ibHoldKeys(provider, spec, std::move(keys));
}

// ==========================================================================
// ibDbTableProvider — the real-table engine. STATELESS: every method reads the
// ibDataQuerySpec the door hands it. It owns the name-substitution lowering and runs
// it through L2-1. A single static instance serves every DB queryable (GetProvider).
// ==========================================================================
ibDataQueryResult ibDbTableProvider::ExecuteRead(const ibDataQuerySpec& spec, const ibReadPageRequest& req)
	{
		RequireOneSource(spec);
		if (spec.m_lock)
			ibHoldRead(*this, spec);   // what the caller asked to hold — before the rows are read
		const std::vector<ibQuerySortItem> effective =
			ibDataQueryBuilder::EffectiveSort(spec.m_queryable, spec.m_sorts);
		const std::vector<ibValue> external = BuildExternal(req, effective);
		ibDatabaseQueryBuilder q(spec.m_holder);

		// ⭐ A SET OF KEYS LONGER THAN ONE STATEMENT CARRIES — a few hundred keys to a statement, one index
		// lookup each and a bound on the list any driver is handed. Cut into parts of ONE size, the last
		// filled out with a key it already asks for (a repeat in IN changes no row), so every part renders to
		// one text: one statement, prepared once and run once per part, read as one cursor
		// (ibDatabaseQueryBuilder::ExecuteIR over runs). A whole read only — a page is counted per statement.
		constexpr std::size_t kKeysPerStatement = 500;
		const std::vector<ibValue>& keys = spec.m_keyIn;
		// …and only where the answer does not depend on one statement seeing every row: an order asked for, a
		// DISTINCT or a TOP would each hold inside a part and come back wrong for the whole, without a word (audit
		// 2026-09-12). Those read as one statement — a list too long for it is a refusal the database says out
		// loud, never a quietly wrong answer.
		const bool partsAnswerAsOne = spec.m_sorts.empty()
			&& !spec.m_distinct && spec.m_topCount == 0;
		if (keys.size() > kKeysPerStatement && req.m_count == 0 && partsAnswerAsOne) {
			const size_t parts = (keys.size() + kKeysPerStatement - 1) / kKeysPerStatement;
			const size_t size  = (keys.size() + parts - 1) / parts;
			ibDataQuerySpec partSpec = spec;
			std::vector<ibValue>& part = partSpec.m_keyIn;
			std::vector<ibQueryIR> runs;
			runs.reserve(parts);
			for (size_t at = 0; at < keys.size(); at += size) {
				part.assign(keys.begin() + at, keys.begin() + std::min(keys.size(), at + size));
				const ibValue last = part.back();
				part.resize(size, last);
				runs.push_back(BuildPageIR(partSpec, req, effective));
			}
			ibDataQueryResult parted(q.ExecuteIR(runs, external), spec.m_queryable);
			ReadComputedOutputs(parted, spec);   // the same projection, read the same way
			return parted;
		}

		const ibQueryIR ir = BuildPageIR(spec, req, effective);
		ibDataQueryResult result(q.ExecuteIR(ir, external), spec.m_queryable);

		// …and where a computed output came back as a field SPREAD, or answers with a Boolean, the result is
		// told so, from the same question the projection asked (ExprSpreadColumn) and with the same prefix it
		// used. Asked twice rather than carried: the alias is all that travels between them, and a map
		// threaded through the L2 IR would put an L3 column pointer in a tier that has no business holding one.
		ReadComputedOutputs(result, spec);
		return result;
	}

// ⭐⭐ THE READ, AS A RELATION — the projection twin of BuildAggregateRelation.
//
// `BuildPageIR` already builds and does not run, so this is the same lowering with the page taken
// off: an UNBOUNDED request. That is not an omission, it is the point — paging belongs to whoever
// composes with this relation, and a LIMIT baked in here would silently cap a join's input to one
// screenful of rows, which reads as "the register has 40 movements".
//
// ⭐ NOR HAS IT A SORT: rows read into another statement stand in no order, and with no page nothing asks for the first of
// them. Written with the read's own — the keys, where the author named none — it was a sort of every row before the
// outer query took any: a ledger's 174 000 lines, forty fields each, in 5 seconds of a 6-second reading (2026-12-31).
//
// ⭐ A JOIN OR A UNION IS THE COMPOSITE IT IS — read as one source, as a declared query's body is (AttachNamedQueries),
// when one statement of this base reads every source of it; otherwise there is no relation, and the caller reads rows.
// Read through its first source alone, a union handed back its first branch without a word.
ibQueryRelPtr ibDbTableProvider::BuildReadRelation(const ibDataQuerySpec& given)
	{
		if (given.m_root != nullptr && given.m_root->m_kind != ibQueryNode::Kind::Source
			&& !ibCanJoinOn(given.m_root, given.m_holder))
			return nullptr;
		const ibDataQuerySpec spec = ibQueryComposer::OverComposite(given);

		ibReadPageRequest whole;
		whole.m_count     = 0;                          // 0 = unbounded — the composer pages, not this
		whole.m_direction = ibFetchDirection::Reset;    // no anchor: there is no cursor being continued
		whole.m_flatScan  = true;
		whole.m_isTopLevel = true;

		return BuildPageIR(spec, whole, {}).m_root;
	}

// Factory for the opaque build-once cache (dataQueryBuilder.h) — made here, where its layout is complete and
// ExecuteReadCached below fills it; the list model owns the result via shared_ptr.
std::shared_ptr<ibRenderedPageCache> ibDataQueryBuilder::NewPageCache()
{
	return std::make_shared<ibRenderedPageCache>();
}

ibDataQueryResult ibDbTableProvider::ExecuteReadCached(const ibDataQuerySpec& spec, const ibReadPageRequest& req,
	                                    ibRenderedPageCache& cache, const ibPageSignature& signature)
	{
		if (!cache.m_valid || cache.m_sig != signature) {
			cache.m_effectiveSort = ibDataQueryBuilder::EffectiveSort(spec.m_queryable, spec.m_sorts);
			const ibQueryIR ir = BuildPageIR(spec, req, cache.m_effectiveSort);
			ibDatabaseQueryBuilder qr(spec.m_holder);
			cache.m_rendered = qr.Render(ir);          // borrows only for the dialect
			cache.m_sig      = signature;
			cache.m_valid    = true;
		}

		const std::vector<ibValue> external = BuildExternal(req, cache.m_effectiveSort);

		ibDatabaseQueryBuilder q(spec.m_holder);
		ibDataQueryResult result(q.ExecuteRendered(cache.m_rendered, external), spec.m_queryable);
		ReadComputedOutputs(result, spec);   // the page's own projection, cached
		return result;
	}

// Builds (and dedups) the reference dot-walk LEFT-join chain on a FROM tree: a path's prefix joined once
// is reused. Shared by the read (BuildPageIR) and the single-source aggregate (ExecuteAggregate) so both
// resolve `Producer.Region` to the joined target the SAME way — no per-path duplication. The leaf
// qualifies by the returned alias; a plain column by the root table. (docs/private/query-language-arc.md §22.4b)
//
// ⭐⭐ …AND THE FILTER THAT WALKS IS LOWERED HERE TOO (PathConditions, Predicate). It was the read's
// alone, inside BuildPageIR, while the aggregate beside it joined its GROUP BY keys through this very chain
// and lowered its WHERE by BuildWhere — which skips a condition with a path. So the lowering refused a walk
// in the WHERE of a grouped read outright, rather than let the filter fall away: the payroll statement of
// one store (`WHERE A.Employee.Department = &Department … GROUP BY A.Employee`) could not be printed at all
// (2026-09-11). One lowering, over the chain both reads build, and the refusal goes.
class ibRefJoinChain
{
public:
	// ⭐ THE ROOT IS ASKED WHAT IT IS READ FROM — the FIFTH caller of that one question. The four
	// SourceRelationOf names above were the roads a source WITHOUT a dot-walk takes; this is the one
	// it takes WITH one, and it scanned the table name unconditionally. So `Balance(&AsOf)` answered
	// correctly until somebody wrote `B.Goods.Description` in the select list, at which point the
	// date silently disappeared and the balance surface was read whole (measured 2026-09-05: as of
	// 2020 the same rows came back as as of today), and `BalanceAndTurnovers` — a name the schema
	// deliberately never creates — asked Firebird for a table that does not exist.
	// `rootRelation`, when given, stands where the root's own relation would — under the same name, so every
	// join and every column qualified by `rootTable` reads it unchanged (BuildPageIR's windowed root).
	ibRefJoinChain(const std::shared_ptr<const ibBackendQueryable>& root, const ibString& rootTable, ibQueryRelPtr rootRelation = nullptr)
		: m_root(root), m_rootTable(rootTable), m_from(std::move(rootRelation)) {}

	// Resolve a reference path to its LEAF's join alias + target queryable, appending (deduped) joins.
	// Returns false if a segment is not a single-target reference (an unresolvable / composite edge).
	bool Resolve(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
	             ibString& outAlias, std::shared_ptr<const ibBackendQueryable>& outTarget)
	{
		std::shared_ptr<const ibBackendQueryable> curQ = m_root;
		ibString curQual = m_rootTable;
		for (size_t i = 0; i + 1 < path.size(); ++i) {
			std::shared_ptr<const ibBackendQueryColumn> refCol = path[i];
			std::shared_ptr<const ibBackendQueryable> tgtQ = (curQ != nullptr) ? curQ->GetProvider().ResolveReferenceTarget(curQ, refCol) : nullptr;
			if (tgtQ == nullptr)
				tgtQ = CastTarget(path[i + 1]);   // a reference with several types, narrowed to one by a CAST
			const ibString tgtRefField = (tgtQ != nullptr) ? SelfReferenceField(tgtQ) : ibString();
			if (tgtQ == nullptr || tgtRefField.empty()) return false;
			curQual = AddLeftJoin(tgtQ, curQual, refCol);   // a prefix joined once — see there
			curQ = tgtQ;
		}
		outAlias = curQual; outTarget = curQ;
		return true;
	}

	// Append one LEFT join to a reference TARGET, on its own reference as the index holds it
	// (SelfReferenceMatch), from the walked column's key (WalkFieldOf); returns its alias.
	//
	// ⭐ ONE JOIN IS JOINED ONCE. It matches at most one row of the target, so the same target on the same field is the
	// same row however many walks ask for it — and every walk through a composite hop asked again: a page filtered by
	// `Recorder.Warehouse` and `Recorder.Counterparty` joined both recorder kinds twice, four joins over every register
	// row where two say the same (2026-10-05). Keyed by what the join IS — the target and the field it hangs on.
	ibString AddLeftJoin(const std::shared_ptr<const ibBackendQueryable>& target, const ibString& leftQual,
	                     const std::shared_ptr<const ibBackendQueryColumn>& leftCol)
	{
		return AddLeftJoin(target, { WalkedFrom(leftQual, leftCol) });
	}

	// …and from SEVERAL tables of which a row reached at most one (LeafOccurrences): the key it is matched by is
	// whichever of them holds one.
	//
	// ⭐ A REFERENCE OF SEVERAL KINDS SAYS ITS KIND WITH ITS KEY. A row holds one kind of them, and a join asked by the key alone
	// looked every table through for it: a ledger of 107 kinds of recorder sorted by its recorder was 107 lookups an entry, all but
	// one of them for nothing - 10.5 s for 6 271 entries. The kind is the walked row's own, so it is settled before the target is
	// entered: 0.05 s (measured 2026-12-31, Firebird).
	struct WalkedFrom {
		ibString m_qual, m_field, m_kind;   // m_kind - the field that says which kind it is; empty, where there is one
		WalkedFrom(const ibString& qual, const std::shared_ptr<const ibBackendQueryColumn>& ref)
			: m_qual(qual), m_field(WalkFieldOf(ref)),
			  m_kind(ibIsOneReferenceType(ref->GetTypeDesc()) ? ibString() : FieldInRole(*ref, ibColumnRole::ReferenceType)) {}
	};
	ibString AddLeftJoin(const std::shared_ptr<const ibBackendQueryable>& target, const std::vector<WalkedFrom>& from)
	{
		ibString key = target->GetQueryTableName();
		std::vector<ibQueryExprPtr> held;
		held.reserve(from.size());
		const ibTypeDescription& kind = target->GetPrimaryKeyColumns().front()->GetTypeDesc();
		ibQueryExprPtr ofItsKind;
		for (const WalkedFrom& f : from) {
			key += ibT("|") + f.m_qual + ibT("|") + f.m_field;
			held.push_back(ibCol(f.m_qual, f.m_field));
			if (!f.m_kind.IsEmpty())
				ofItsKind = OrFold(ofItsKind, ibBinOp(ibQueryBinOp::Eq, ibCol(f.m_qual, f.m_kind),
					ibConst(ibValue(ibNumber(static_cast<unsigned long long>(kind.GetFirstClsid()))))));
		}
		if (!ibIsOneReferenceType(kind) || std::any_of(from.begin(), from.end(), [](const WalkedFrom& f) { return f.m_kind.IsEmpty(); }))
			ofItsKind = nullptr;   // no kind to say, or one of the tables leads here alone
		const auto it = m_joinAlias.find(key);
		if (it != m_joinAlias.end())
			return it->second;
		const ibString alias = ibString::Format(ibT("dw%d"), m_aliasSeq++);
		m_joins.emplace_back(ibScan(target->GetQueryTableName(), alias), AndFold(ofItsKind,
			SelfReferenceMatch(target, alias, held.size() == 1 ? held.front() : ibFunc(ibT("COALESCE"), held))));
		m_joinAlias[key] = alias;
		return alias;
	}

	// What the statement stands on: the root, and the joins made. The root is asked for its relation HERE and once - a register's
	// reading builds a tree of its own, and a chain made only to see where a walk leads (WalkReaches) paid for one, and a
	// grouped read with no walk for two (2026-12-29: a fifth of a balance's time).
	ibQueryRelPtr From()
	{
		if (m_from == nullptr)
			m_from = SourceRelationOf(m_root, m_rootTable);
		ibQueryRelPtr from = m_from;
		for (const auto& [target, on] : m_joins)
			from = ibJoin(from, target, on, ibQueryJoinType::Left);
		return from;
	}
	bool          Empty() const { return m_aliasSeq == 0; }

	// ⭐⭐ WHERE A WALK'S LEAF STANDS, IN EVERY TABLE IT REACHES — the one walker the composite forms ask.
	//
	// Hop by hop from the root: a SINGLE-target reference → one LEFT JOIN, continue; a COMPOSITE reference → one
	// LEFT JOIN per target type that has the next segment (a REGISTER's Recorder is a composite of MANY document
	// types, and a field pulled through it often exists on one — no point in fifteen joins for it). Each segment is
	// re-resolved BY NAME per table: the path columns were resolved against the representative type at lowering.
	// `sawComposite` says whether the walk forked at all.
	//
	// ⭐ A TABLE IS JOINED ONCE A HOP, however many tables of the hop before lead to it: a row stands in one of them at
	// most, so the reference it holds is the one that is there (AddLeftJoin). Joined for each of them apart, the tables
	// of two composite hops MULTIPLIED — `Batch.Basis.Counterparty` over thirty kinds of document was a thousand joins,
	// and Firebird refuses a statement of more than 256 tables. Now they add up.
	//
	// It stood written out twice — the scalar leaf below and the object leaf of a read's projection — and a third
	// reader (a sort by a leaf of several fields) was about to copy it again.
	struct LeafOccurrence { ibString m_alias; std::shared_ptr<const ibBackendQueryColumn> m_col; std::shared_ptr<const ibBackendQueryable> m_q; };
	std::vector<LeafOccurrence> LeafOccurrences(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, bool& sawComposite)
	{
		sawComposite = false;
		std::vector<LeafOccurrence> out;
		if (path.empty() || m_root == nullptr) return out;

		struct Reached { ibString m_alias; std::shared_ptr<const ibBackendQueryable> m_q; };
		struct Hop     { std::shared_ptr<const ibBackendQueryable> m_target; std::vector<WalkedFrom> m_from; };
		std::vector<Reached> reached{ Reached{ m_rootTable, m_root } };
		for (size_t seg = 0; seg + 1 < path.size(); ++seg) {
			std::vector<Hop> hops;   // in the order the tables are first met
			for (const Reached& at : reached) {
				const std::shared_ptr<const ibBackendQueryColumn> col = at.m_q->ResolveColumnByName(path[seg]->GetName());
				if (col == nullptr) continue;                     // this table lacks the attribute — skip
				std::vector<std::shared_ptr<const ibBackendQueryable>> targets;
				if (const std::shared_ptr<const ibBackendQueryable> single = at.m_q->GetProvider().ResolveReferenceTarget(at.m_q, col))
					targets.push_back(single);
				else {
					sawComposite = true;
					for (const std::shared_ptr<const ibBackendQueryable>& tq : at.m_q->GetProvider().ResolveReferenceTargets(at.m_q, col))
						if (tq->ResolveColumnByName(path[seg + 1]->GetName()) != nullptr
						    && WalkEnters(tq, path[seg + 1]))     // a CAST names the one type the walk goes into
							targets.push_back(tq);
				}
				for (const std::shared_ptr<const ibBackendQueryable>& target : targets) {
					if (SelfReferenceField(target).empty()) continue;
					auto hop = std::find_if(hops.begin(), hops.end(), [&target](const Hop& h) {
						return h.m_target->GetQueryTableName() == target->GetQueryTableName(); });
					if (hop == hops.end())
						hop = hops.insert(hops.end(), Hop{ target, {} });
					hop->m_from.emplace_back(at.m_alias, col);
				}
			}
			reached.clear();
			for (const Hop& hop : hops)
				reached.push_back(Reached{ AddLeftJoin(hop.m_target, hop.m_from), hop.m_target });
		}
		for (const Reached& at : reached)                         // LEAF (NULL on a non-matching join)
			if (std::shared_ptr<const ibBackendQueryColumn> col = at.m_q->ResolveColumnByName(path.back()->GetName()))
				out.push_back(LeafOccurrence{ at.m_alias, col, at.m_q });
		return out;
	}

	// A dot-walk path with a COMPOSITE (multi-type) reference at ANY segment, as ONE scalar SQL expression.
	// The walk is LeafOccurrences'. Each table it reaches contributes its RAW leaf field (NULL on
	// a non-matching join); the whole is COALESCE(branch1, …) so a row reads its one matched branch's value.
	// Each segment is re-resolved BY NAME per branch (the path columns were resolved against the representative
	// type at lowering). Returns nullptr for a PURE single-target path (the caller keeps the qualified-alias
	// road, Resolve). (docs/private/query-language-arc.md §22.4b)
	//
	// ⭐⭐ A WALK THAT REACHED NOTHING IS NULL, WHOEVER READS IT (Max, 2026-12-31): an empty reference, an object that is gone,
	// a kind that has no such field — while an EMPTY value means it reached and the field is blank. A projection padded it
	// with the leaf's empty value and a condition, a sum and a group took the NULL: one field was `= 0` and `IS NULL` at
	// once, ISNULL of it never answered, and a query changed its answer when a join was written beside it.
	//
	// A SCALAR leaf, where the value itself is wanted — projected, compared, grouped or sorted by. A reference's is its
	// fields: compared through its target (CompositeCondition), read as its spread (MergedSpread).
	ibQueryExprPtr CompositeScalar(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path)
	{
		return !path.empty() && ibIsPlainScalarType(path.back()->GetTypeDesc()) ? CompositeLeaf(path) : nullptr;
	}

	// ⭐ …AND A LEAF OF SEVERAL FIELDS (a reference, an enum) IS COMPARED WHERE EACH BRANCH HOLDS IT — every branch
	// through its own target, the way a single-target walk is compared (BuildConditionExpr), and the branches OR'ed:
	// a row takes at most one. A row no branch reached has no value to compare: IS NULL is what finds it.
	// It was a refusal, and a list grouped by `Recorder.Counterparty` could not open a single heading (2026-09-29).
	// Null when the path has no composite hop.
	ibQueryExprPtr CompositeCondition(const ibQueryCondition& c)
	{
		bool sawComposite = false;
		const std::vector<LeafOccurrence> occs = LeafOccurrences(c.m_path, sawComposite);
		if (!sawComposite || occs.empty())
			return nullptr;
		ibQueryExprPtr any;
		for (const LeafOccurrence& o : occs) {
			ibQueryCondition branch = c;
			branch.m_col = o.m_col;
			any = OrFold(any, ibMetaIRBuilder::BuildConditionExpr(o.m_q, branch, o.m_alias));
		}
		return any;
	}

	// One field out of every table the walk reached: whichever the row stands in holds it, the others are NULL.
	//
	// ⭐ A DAY MEETS A MOMENT AS THE MOMENT IT BEGINS. Two kinds may keep a field of one name differently, one a date alone
	// and the other a date and time, and a DATE and a TIMESTAMP are no arguments of one COALESCE to Firebird: the query was
	// refused whole, "Datatypes are not comparable in expression COALESCE".
	struct HeldField { ibString m_alias; ibColumnSlot m_slot; };
	static ibQueryExprPtr WhicheverHeld(const std::vector<HeldField>& held)
	{
		const bool moments = std::any_of(held.begin(), held.end(), [](const HeldField& f) {
			return f.m_slot.m_type.m_kind == ibCanonicalKind::Date && f.m_slot.m_type.m_datePrec == ibDatePrec::DateTime; });
		std::vector<ibQueryExprPtr> args;
		args.reserve(held.size());
		for (const HeldField& field : held) {
			const ibQueryExprPtr value = ibCol(field.m_alias, field.m_slot.m_name);
			args.push_back(moments && IsDayAlone(field.m_slot.m_type) ? ibCast(value, ibTypeDate()) : value);
		}
		return args.size() == 1 ? args.front() : ibFunc(ibT("COALESCE"), args);
	}

	// …and of any leaf, its first field: whether the walk reached anything (`Recorder.Organisation IS NULL`).
	ibQueryExprPtr CompositeLeaf(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path)
	{
		if (path.size() < 2) return nullptr;
		bool sawComposite = false;
		std::vector<HeldField> held;
		for (const LeafOccurrence& at : LeafOccurrences(path, sawComposite)) {   // each branch's raw scalar field
			ibColumnSlot field;
			field.m_name = FirstSqlFieldOfColumn(at.m_col);
			for (const ibColumnSlot& slot : DescribeColumnLayout(*at.m_col))
				if (slot.m_name == field.m_name) { field = slot; break; }
			held.push_back(HeldField{ at.m_alias, std::move(field) });
		}
		if (!sawComposite || held.empty()) return nullptr;           // pure single-target — caller's path
		return WhicheverHeld(held);
	}

	// ⭐⭐ …AND A LEAF OF SEVERAL FIELDS, READ BACK AS ITSELF. Each kind's leaf brings its FULL field spread, and the
	// spreads merge PER SUFFIX with COALESCE:
	// a row matches at most one kind, so exactly one of them is non-null. The merged spread reads back under a
	// prefix like any other (ReadValue). A kind whose leaf lacks a suffix contributes nothing to it.
	//
	// ONE MERGE FOR WHAT A WALK PROJECTS AND WHAT A FOLD GROUPS BY, so the key a heading is filed under is the
	// value the list reads. The fold had only the single-target road (Resolve) and refused the rest, so a list
	// grouped by `Recorder.Warehouse` read a million rows into memory to group them (2026-10-05). Empty for a
	// path with no composite hop — the caller's Resolve.
	struct SpreadField { ibColumnRole m_role; ibQueryExprPtr m_expr; };
	std::vector<SpreadField> MergedSpread(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path)
	{
		bool sawComposite = false;
		const std::vector<LeafOccurrence> occs = LeafOccurrences(path, sawComposite);
		if (!sawComposite || occs.empty())
			return {};

		// Per-occurrence layouts, cached; the first drives the list. Each kind's field of a ROLE meets the others' of it,
		// under that role's suffix — what a read names after a prefix. (Paired by the tail past each one's name, a field
		// a column lies in that is another's had none.)
		std::vector<std::vector<ibColumnSlot>> occSlots;
		occSlots.reserve(occs.size());
		for (const LeafOccurrence& o : occs)
			occSlots.push_back(DescribeColumnLayout(*o.m_col));

		// Every role any kind has, the first kind's first: what the leaf is read back by holds the types of them all (WalkLeaf).
		std::vector<ibColumnRole> roles;
		for (const std::vector<ibColumnSlot>& slots : occSlots)
			for (const ibColumnSlot& s : slots)
				if (std::find(roles.begin(), roles.end(), s.m_role) == roles.end())
					roles.push_back(s.m_role);

		std::vector<SpreadField> merged;
		for (const ibColumnRole& role : roles) {
			std::vector<HeldField> held;
			for (size_t oi = 0; oi < occs.size(); ++oi)
				for (const ibColumnSlot& s : occSlots[oi])
					if (s.m_role == role) { held.push_back(HeldField{ occs[oi].m_alias, s }); break; }
			merged.push_back(SpreadField{ role, WhicheverHeld(held) });
		}
		return merged;
	}

	// ⭐⭐ …AND A LEAF OF SEVERAL FIELDS, SORTED BY THROUGH A REFERENCE OF SEVERAL KINDS — a kind's ORDER
	// (ibBackendColumnSortOrder), a moment through a register's recorder. Each kind brings its own leaf, and their
	// fields meet BY ROLE: every date in one COALESCE, every text in another, the reference's type and key last — so a
	// document sorts among the documents by its date, a catalog among the catalogs by its description, and a row
	// whose kind has no field of a role is NULL there, which keeps the kinds apart. Empty for a single-target walk
	// (the caller's Resolve).
	std::vector<ibQueryExprPtr> CompositeSortFields(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path)
	{
		std::vector<ibQueryExprPtr> fields;
		for (const RoleField& f : CompositeRoleFields(path))
			fields.push_back(f.m_expr);
		return fields;
	}

	// …the same meeting, every field of the leaf: its value roles in the order they first stand, then the
	// reference's type and id — each with the name the FIRST kind gives that field (empty where it has none),
	// which is the name the leaf column reads its value back by. What a GROUP BY through such a walk groups by and
	// projects (BuildAggregateQuery), and what the sort above is by. Empty for a single-target walk.
	struct RoleField { ibColumnRole m_role; ibString m_name; ibQueryExprPtr m_expr; };
	std::vector<RoleField> CompositeRoleFields(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path)
	{
		bool sawComposite = false;
		const std::vector<LeafOccurrence> leaves = LeafOccurrences(path, sawComposite);
		if (!sawComposite || leaves.empty()) return {};
		const auto slotsOf = [](const std::shared_ptr<const ibBackendQueryColumn>& col) {
			std::vector<ibColumnSlot> slots;
			for (const ibColumnSlot& slot : DescribeColumnLayout(*col))
				if (slot.m_role != ibColumnRole::Discriminator) slots.push_back(slot);
			return slots;
		};
		std::vector<ibColumnRole> roles;   // in the order they first stand — the reference's last
		const auto note = [&roles](ibColumnRole role) {
			if (std::find(roles.begin(), roles.end(), role) == roles.end()) roles.push_back(role);
		};
		for (const LeafOccurrence& at : leaves)
			for (const ibColumnSlot& slot : slotsOf(at.m_col))
				if (slot.m_role != ibColumnRole::ReferenceType && slot.m_role != ibColumnRole::ReferenceId)
					note(slot.m_role);
		note(ibColumnRole::ReferenceType);
		note(ibColumnRole::ReferenceId);
		std::vector<RoleField> fields;
		for (const ibColumnRole role : roles) {
			RoleField field{ role, ibString(), nullptr };
			std::vector<HeldField> held;
			for (const LeafOccurrence& at : leaves)
				for (const ibColumnSlot& slot : slotsOf(at.m_col))
					if (slot.m_role == role) {
						if (&at == &leaves.front()) field.m_name = slot.m_name;
						held.push_back(HeldField{ at.m_alias, slot });
						break;
					}
			if (held.empty()) continue;
			field.m_expr = WhicheverHeld(held);
			fields.push_back(std::move(field));
		}
		return fields;
	}

	// The flat path CONDITIONS — qualified by the leaf's join alias; BuildConditionExpr on the TARGET
	// queryable (composite / reference-safe via DecomposeEquality), the alias standing in for mainQual. An
	// unresolvable path (a composite segment with a NON-scalar leaf in the condition) THROWS — silently
	// dropping the condition would widen the filter (wrong rows). The plain conditions are not here: they
	// are BuildFilterPredicate's, which skips exactly these.
	ibQueryExprPtr PathConditions(const std::vector<ibQueryCondition>& conditions, const ibString& mainQual)
	{
		ibQueryExprPtr where;
		for (const ibQueryCondition& c : conditions) {
			if (c.m_path.empty()) continue;
			if (c.m_asExists) {   // RLS semi-join: a correlated EXISTS (filters once/zero per row) — NOT a JOIN alias, so it cannot multiply
				where = AndFold(where, ibMetaIRBuilder::BuildConditionExpr(m_root, c, mainQual));
				continue;
			}
			if (ibQueryExprPtr lhs = CompositeScalar(c.m_path)) {   // composite scalar leaf -> COALESCE <op> value
				where = AndFold(where, ibBinOp(FilterOpToBinOp(c.m_op), lhs, ibConst(c.m_value)));
				continue;
			}
			ibString a; std::shared_ptr<const ibBackendQueryable> tq;
			if (Resolve(c.m_path, a, tq) && tq != nullptr) {
				where = AndFold(where, ibMetaIRBuilder::BuildConditionExpr(tq, c, a));
				continue;
			}
			ibQueryExprPtr branches = CompositeCondition(c);   // composite non-scalar leaf -> per branch, OR'ed
			if (!branches)
				throw std::logic_error("a dot-walk WHERE did not resolve its join");
			where = AndFold(where, branches);
		}
		return where;
	}

	// Does this tree hold a walk asked as EXISTS?
	static bool HasExistsWalk(const ibQueryPredicatePtr& p)
	{
		if (!p) return false;
		if (p->m_kind == ibQueryPredicateKind::Leaf)
			return p->m_leaf.m_asExists && !p->m_leaf.m_path.empty();
		for (const ibQueryPredicatePtr& c : p->m_children)
			if (HasExistsWalk(c)) return true;
		return false;
	}

	// NOT of a tree that holds such a walk, pushed down by De Morgan until it meets one — null when the tree
	// holds none, and the plain NOT stands.
	ibQueryExprPtr NegatedWalks(const ibQueryPredicatePtr& p, const ibString& mainQual)
	{
		if (!HasExistsWalk(p))
			return nullptr;
		switch (p->m_kind) {
		case ibQueryPredicateKind::Leaf:
			return ibMetaIRBuilder::BuildDotWalkExists(m_root, p->m_leaf, mainQual, /*negated*/ true);
		case ibQueryPredicateKind::And:
		case ibQueryPredicateKind::Or: {
			ibQueryExprPtr acc;
			for (const ibQueryPredicatePtr& c : p->m_children) {
				ibQueryExprPtr one = NegatedWalks(c, mainQual);
				if (!one)
					one = BuildNot(Predicate(c, mainQual));
				acc = p->m_kind == ibQueryPredicateKind::And ? OrFold(acc, one) : AndFold(acc, one);
			}
			return acc;
		}
		case ibQueryPredicateKind::Not:
			return p->m_children.empty() ? nullptr : Predicate(p->m_children.front(), mainQual);
		default:
			return nullptr;
		}
	}

	// The boolean predicate TREE, path-aware — a dot-walk leaf joins via Resolve and qualifies by its join
	// alias (BuildConditionExpr on the target); a plain leaf by mainQual. Mirrors BuildPredicateExpr. An
	// unresolvable path leaf THROWS (never drop — a dropped OR branch would widen the filter, wrong rows).
	ibQueryExprPtr Predicate(const ibQueryPredicatePtr& p, const ibString& mainQual)
	{
		if (!p) return nullptr;
		switch (p->m_kind) {
		case ibQueryPredicateKind::Leaf: {
			if (!p->m_leaf.m_path.empty()) {
				if (p->m_leaf.m_asExists)   // RLS semi-join: correlated EXISTS (filters, no multiply) — NOT a JOIN alias
					return ibMetaIRBuilder::BuildConditionExpr(m_root, p->m_leaf, mainQual);
				if (ibQueryExprPtr lhs = CompositeScalar(p->m_leaf.m_path))   // composite scalar leaf
					return ibBinOp(FilterOpToBinOp(p->m_leaf.m_op), lhs, ibConst(p->m_leaf.m_value));
				ibString a; std::shared_ptr<const ibBackendQueryable> tq;
				if (Resolve(p->m_leaf.m_path, a, tq) && tq != nullptr)
					return ibMetaIRBuilder::BuildConditionExpr(tq, p->m_leaf, a);
				if (ibQueryExprPtr branches = CompositeCondition(p->m_leaf))   // composite non-scalar leaf
					return branches;
				throw std::logic_error("a dot-walk WHERE-tree leaf did not resolve its join");
			}
			return ibMetaIRBuilder::BuildConditionExpr(m_root, p->m_leaf, mainQual);
		}
		case ibQueryPredicateKind::And: {
			ibQueryExprPtr acc;
			for (const ibQueryPredicatePtr& c : p->m_children) acc = AndFold(acc, Predicate(c, mainQual));
			return acc;
		}
		case ibQueryPredicateKind::Or: {
			ibQueryExprPtr acc;
			for (const ibQueryPredicatePtr& c : p->m_children) acc = OrFold(acc, Predicate(c, mainQual));
			return acc;
		}
		case ibQueryPredicateKind::Not: {
			// A walk asked as EXISTS takes its negation inside (ibMetaIRBuilder::BuildNegatedExpr says why).
			if (!p->m_children.empty())
				if (ibQueryExprPtr pushed = NegatedWalks(p->m_children.front(), mainQual))
					return pushed;
			return p->m_children.empty() ? nullptr : BuildNot(Predicate(p->m_children.front(), mainQual));
		}
		case ibQueryPredicateKind::IsNull: {
			if (p->m_expr)
				return ibMetaIRBuilder::BuildPredicateExpr(m_root, p, mainQual);   // computed over the root's own row
			// ⭐⭐ A COMPOSITE LEAF IS AN EXPRESSION, NOT AN ALIAS — the same first step the WHERE conditions
			// and the ORDER BY keys already take. A dot-walk through a composite reference has no ONE join to
			// qualify by: it is a COALESCE over the branches, and asking THAT whether it is null is the whole
			// question. Without this the path fell straight to Resolve, which cannot resolve a composite, and
			// the failure left as a raw std::logic_error — reaching the caller as "unknown exception" with
			// nothing in the journal either. `WHERE Recorder.Date IS NULL` is the everyday shape, and it is
			// the condition that ADMITS the null a composite walk produces.
			if (!p->m_path.empty()) {
				if (ibQueryExprPtr composite = CompositeLeaf(p->m_path)) {
					const ibQueryExprPtr isNull = ibIsNull(composite, false);
					return p->m_negated ? ibNot(isNull) : isNull;
				}
			}

			ibString qual = mainQual;   // a dot-walk IS NULL qualifies by its join alias, else main table
			if (!p->m_path.empty()) {
				ibString a; std::shared_ptr<const ibBackendQueryable> tq;
				if (!Resolve(p->m_path, a, tq) || tq == nullptr)
					throw std::logic_error("a dot-walk IS NULL on a composite non-scalar leaf is not yet supported");
				qual = a;
			}
			ibQueryExprPtr allNull;
			if (p->m_col != nullptr)
				for (const ibString& f : ColumnValueFields(*p->m_col))
					allNull = AndFold(allNull, ibIsNull(ibColQ(qual, f), false));
			if (!allNull) return nullptr;
			return p->m_negated ? ibNot(allNull) : allNull;
		}
		// `x REFS Document.Order` — the type tag of the column the walk ends at, qualified the way IS NULL is
		// (it carries its walk in the same field; PredicateHasPath asks of the pair). It had no case here, and
		// a read that walked anywhere dropped it: every type passed.
		case ibQueryPredicateKind::RefType: {
			// ⭐ …AND THROUGH A REFERENCE OF SEVERAL KINDS each kind's leaf is asked its own tag — `Doc.Contract REFS
			// Catalog.Contracts`: a row reached one kind, so one test answers and the others are NULL by their join. It
			// left as the raw std::logic_error below (#366).
			//
			// 🛑 A KIND THE ROW DID NOT REACH ANSWERS FALSE, NOT NULL: its test is asked where it stands (`AND` the leaf is
			// there — NULL AND FALSE is FALSE). Left NULL, `NOT (NULL OR FALSE)` was NULL again, and NOT REFS kept no row
			// at all (CI 2026-12-21). NOT REFS is then asked as REFS through one reference is: the row reached something,
			// and it is not of the type.
			if (!p->m_path.empty()) {
				bool sawComposite = false;
				const std::vector<LeafOccurrence> leaves = LeafOccurrences(p->m_path, sawComposite);
				if (sawComposite && !leaves.empty()) {
					ibQueryExprPtr any, reached;
					for (const LeafOccurrence& at : leaves) {
						ibQueryExprPtr absent;
						for (const ibString& f : ColumnValueFields(*at.m_col))
							absent = AndFold(absent, ibIsNull(ibColQ(at.m_alias, f), false));
						const ibQueryExprPtr there = absent ? ibNot(absent) : nullptr;
						reached = there ? OrFold(reached, there) : reached;
						const ibQueryExprPtr test = TypeTagTest(at.m_col, p->m_refTypeClsid, at.m_alias);
						if (test)
							any = OrFold(any, there ? AndFold(test, there) : test);
					}
					if (!any)
						return AlwaysPredicate(p->m_negated, leaves.front().m_col, leaves.front().m_alias);
					if (!p->m_negated)
						return any;
					return reached ? AndFold(reached, ibNot(any)) : ibNot(any);
				}
			}
			ibString qual = mainQual;
			if (!p->m_path.empty()) {
				ibString a; std::shared_ptr<const ibBackendQueryable> tq;
				if (!Resolve(p->m_path, a, tq) || tq == nullptr)
					throw std::logic_error("a dot-walk REFS through a composite reference is not yet supported");
				qual = a;
			}
			const ibQueryExprPtr test = TypeTagTest(p->m_col, p->m_refTypeClsid, qual);
			if (!test)
				return AlwaysPredicate(p->m_negated, p->m_col, qual);   // a type this column can never hold
			return p->m_negated ? ibNot(test) : test;
		}
		}
		return nullptr;
	}

private:
	std::shared_ptr<const ibBackendQueryable> m_root;
	ibString                                  m_rootTable;
	ibQueryRelPtr                             m_from;          // the root's relation, once asked for
	std::vector<std::pair<ibQueryRelPtr, ibQueryExprPtr>> m_joins;   // each a scan of what is walked to, and what it matches by
	std::map<ibString, ibString>              m_joinAlias;     // target|left qualifier|left field -> join alias (AddLeftJoin)
	int                                       m_aliasSeq = 0;
};

// Does a walk reach its leaf in at least one table — through single-target hops and through a reference of several
// kinds alike? Asked of the chain's one walker over a scratch chain, so a gate and the statement it admits cannot
// disagree about which walks there are. Metadata only, no database.
static bool WalkReaches(const std::shared_ptr<const ibBackendQueryable>& root, const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path)
{
	if (root == nullptr)
		return false;
	ibRefJoinChain probe(root, root->GetQueryTableName());
	bool sawComposite = false;
	return !probe.LeafOccurrences(path, sawComposite).empty();
}

// The field of a leaf's spread merged across the kinds (ibRefJoinChain::MergedSpread) that an expression takes a value
// of one kind from — the one FirstSqlFieldOfColumn names on the leaf: a scalar walked through several kinds gives its
// merged VALUE field, not the type tag its spread opens with. The fold of the totals and a grouped read's aggregate
// ask it alike.
static ibQueryExprPtr MergedFieldOf(const std::vector<ibRefJoinChain::SpreadField>& spread,
                                    const std::shared_ptr<const ibBackendQueryColumn>& leaf, ibValueTypes kind)
{
	const ibString valueField = FirstSqlFieldOfColumn(leaf, kind);
	for (const ibColumnSlot& slot : DescribeColumnLayout(*leaf))
		if (slot.m_name == valueField)
			for (const ibRefJoinChain::SpreadField& sf : spread)
				if (sf.m_role == slot.m_role) return sf.m_expr;
	return spread.back().m_expr;
}

	// Aggregated read (totals) — a physical GROUP BY built from the spec. The
	// AggregateItem and the HAVING tree are public on the door, so the provider lowers them.
void ibDbTableProvider::BuildAggregateQuery(const ibDataQuerySpec& spec, ibDatabaseQueryBuilder& q)
	{
		std::shared_ptr<const ibBackendQueryable> queryable = spec.m_queryable;
		const ibString mainTable = queryable->GetQueryTableName();

		// Reference dot-walk in a GROUP BY key (Producer.Region) or an aggregate input (SUM(Producer.Weight))
		// rides the SAME join chain as the read path. With joins present, a PLAIN key / input qualifies by the
		// main table (disambiguation) and a dot-walk leaf by its join alias.
		const std::vector<std::vector<std::shared_ptr<const ibBackendQueryColumn>>>& groupPaths = spec.m_groupPaths;
		bool hasDotWalk = false;
		for (const auto& p : groupPaths)            if (!p.empty())        { hasDotWalk = true; break; }
		if (!hasDotWalk)   // …an input's walk, or the walk to what a reference folded by its order is ordered by
			for (const auto& a : spec.m_aggregates) if (!a.m_path.empty() || a.m_orderPath.size() > 1) { hasDotWalk = true; break; }
		// …and the FILTER's walks — `WHERE A.Employee.Department = &Department` over a grouped read.
		if (!hasDotWalk)
			for (const ibQueryCondition& c : spec.m_conditions) if (!c.m_path.empty()) { hasDotWalk = true; break; }
		if (!hasDotWalk)
			hasDotWalk = PredicateHasPath(spec.m_predicate);
		const ibString mainQual = hasDotWalk ? mainTable : ibString();

		ibRefJoinChain chain(queryable, mainTable);
		auto joinLeaf = [&](const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path) -> ibString {
			ibString a; std::shared_ptr<const ibBackendQueryable> tq;
			if (!chain.Resolve(path, a, tq) || tq == nullptr)
				ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
					_("a dot-walk GROUP BY / aggregate path did not resolve its reference join"));
			return a;
		};
		auto qualCol = [](const ibString& qual, const ibString& field) {
			return qual.empty() ? ibCol(field) : ibCol(qual, field);
		};

		// WHERE — the read's own combination (BuildPageIR): the plain conditions, the predicate tree and the
		// path conditions, the walks joined through the chain the GROUP BY keys ride. The two walks are taken
		// in the read's order, one statement each — the order of a call's arguments is not C++'s to promise,
		// and the joins are named in the order they are made. Nothing walks: BuildWhere, as ever.
		ibQueryExprPtr where;
		if (hasDotWalk) {
			const ibQueryExprPtr paths = chain.PathConditions(spec.m_conditions, mainQual);
			const ibQueryExprPtr tree  = chain.Predicate(spec.m_predicate, mainQual);
			where = AndFold(AndFold(ibMetaIRBuilder::BuildFilterPredicate(queryable, spec.m_conditions, mainQual), tree), paths);
		}
		else
			where = ibMetaIRBuilder::BuildWhere(queryable, spec.m_conditions, spec.m_predicate, mainQual);
		if (where)
			q.Where(where);

		std::vector<ibQueryProjItem> projection;
		// ⭐⭐ WHAT THIS STATEMENT ACTUALLY WRITES UNDER AN OUTPUT NAME. Collected as the projection is
		// built, and read by the ORDER BY below — because "sort by the name the projection published"
		// is only true of names the projection published, and nothing was checking.
		std::vector<ibString> projectedAliases;
		// A walk grouped by through a reference of several kinds -> the fields it is sorted on (see below).
		std::map<std::vector<std::shared_ptr<const ibBackendQueryColumn>>, std::vector<ibQueryExprPtr>> compositeSorts;
		for (size_t gi = 0; gi < spec.m_groupBy.size(); ++gi) {
			// A COMPUTED key (GroupByExpr) occupies the same slot with a null column: lower the tree
			// and project it under its alias.
			if (gi < spec.m_groupExprs.size() && spec.m_groupExprs[gi]) {
				// ⭐ …AND ONE THAT ANSWERS WITH A COMPOSITE VALUE (ExprSpreadColumn) is grouped by and projected as
				// its spread, field by field under the alias's label, as the read projects one (ExprSpreadFields).
				// As one item it was hashed whole under `alias_TYPE` by the caller that spread it by hand — the
				// accounting register's breakdown by kind — and a reader asking for the alias's label and the
				// field's suffix found nothing: every value read empty, and the rows of a kind folded into one
				// (#705, since the labels became hashes, #294). The label alone names no field of the select, so it
				// is not among the projected names an ORDER BY may write.
				if (const std::shared_ptr<const ibBackendQueryColumn> spread = ExprSpreadColumn(spec.m_groupExprs[gi])) {
					const ibString alias = ibSqlAliasOf(spec.m_groupAliases[gi]);
					for (const auto& [role, field] : ExprSpreadFields(spec.m_groupExprs[gi], spread, queryable, mainQual)) {
						q.GroupBy(field);
						projection.push_back(ibQueryProjItem{ field, alias + ibFieldSuffix(role) });
					}
					continue;
				}
				const ibQueryExprPtr gexpr =
					ibMetaIRBuilder::BuildColumnExpr(queryable, spec.m_groupExprs[gi], mainQual);
				q.GroupBy(gexpr);
				// …UNDER THE STATEMENT'S SPELLING, the one every other output here is written with
				// (ibSqlAliasOf, the same call the aggregates beside it use). Written raw, the key
				// went out as `M2` while the reader asked the cursor for the prefixed name — the
				// figures came back and the key they were grouped by came back empty, which reads as
				// "the month is missing" rather than as a naming mismatch (measured 2026-09-05:
				// `GROUP BY MONTH(Period)` returned five correct sums against five blank months).
				projection.push_back(ibQueryProjItem{ gexpr, ibSqlAliasOf(spec.m_groupAliases[gi]) });
				projectedAliases.push_back(ibSqlAliasOf(spec.m_groupAliases[gi]));
				continue;
			}
			std::shared_ptr<const ibBackendQueryColumn> gcol = spec.m_groupBy[gi];
			if (gcol == nullptr)
				continue;   // a null column with no expression is an empty slot — nothing to group by
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path = (gi < groupPaths.size()) ? groupPaths[gi]
			                                                      : std::vector<std::shared_ptr<const ibBackendQueryColumn>>{};
			// ⭐ A WALK THAT HAS A NAME OF ITS OWN IS PROJECTED UNDER IT — the way the flat read projects the same
			// walk (a scalar leaf AS the alias, an object leaf as its spread under the alias prefix), and read back
			// by that name. Under the leaf's own field names, `AccountDr.Code` and `AccountCr.Code` were both
			// `fld1092_S`: the second read the first, and the groups were formed by the debit code twice
			// (measured 2026-09-16 — `63 / 63 222 000` where the lines say `63 / 31`).
			const ibString keyAlias = (!path.empty() && gi < spec.m_groupAliases.size())
				? spec.m_groupAliases[gi] : ibString();
			ibString qual = mainQual;   // dot-walk leaf -> join alias
			if (!path.empty()) {
				std::shared_ptr<const ibBackendQueryable> tq;
				if (!chain.Resolve(path, qual, tq) || tq == nullptr) {
					// ⭐ …AND A WALK THROUGH A REFERENCE OF SEVERAL KINDS — a register's recorder grouped by, sorted by
					// its kind's order (ibDataQueryBuilder::OrderBy) — groups by each field of its leaf met across the
					// kinds, projected under the FIRST kind's names: the ones the leaf column reads its value back by
					// (ibRefJoinChain::CompositeRoleFields).
					// ⭐ …AND ONE THE AUTHOR NAMED is projected under the name, as a single-target walk is below: the
					// leaf's spread merged across the kinds (MergedSpread) with the name as its prefix, a scalar leaf as
					// one value. It was refused outright — `GROUP BY R.Recorder.Warehouse AS W` (2026-10-05).
					if (!keyAlias.IsEmpty()) {
						const ibString sqlAlias = ibSqlAliasOf(keyAlias);
						if (ibReadsBackAsItself(gcol->GetTypeDesc())) {
							if (ibQueryExprPtr value = chain.CompositeScalar(path)) {
								q.GroupBy(value);
								projection.push_back(ibQueryProjItem{ value, sqlAlias });
								projectedAliases.push_back(sqlAlias);
								compositeSorts[path] = { value };   // a sort by this walk is by the value grouped by (below)
								continue;
							}
						}
						else {
							const std::vector<ibRefJoinChain::SpreadField> spread = chain.MergedSpread(path);
							if (!spread.empty()) {
								std::vector<ibQueryExprPtr>& sorted = compositeSorts[path];   // its value fields, as unnamed (below)
								for (const ibRefJoinChain::SpreadField& sf : spread) {
									q.GroupBy(sf.m_expr);
									projection.push_back(ibQueryProjItem{ sf.m_expr, sqlAlias + ibFieldSuffix(sf.m_role) });
									if (ibIsValueRole(sf.m_role))
										sorted.push_back(sf.m_expr);
								}
								projectedAliases.push_back(sqlAlias);
								continue;
							}
						}
					}
					const std::vector<ibRefJoinChain::RoleField> fields =
						keyAlias.IsEmpty() ? chain.CompositeRoleFields(path) : std::vector<ibRefJoinChain::RoleField>{};
					if (fields.empty())
						ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
							_("a dot-walk GROUP BY / aggregate path did not resolve its reference join"));
					std::vector<ibQueryExprPtr>& sorted = compositeSorts[path];
					for (const ibRefJoinChain::RoleField& f : fields) {
						q.GroupBy(f.m_expr);
						if (!f.m_name.IsEmpty())
							projection.push_back(ibQueryProjItem{ f.m_expr, f.m_name });
						if (ibIsValueRole(f.m_role))
							sorted.push_back(f.m_expr);
					}
					continue;
				}
			}
			if (!keyAlias.IsEmpty()) {
				const ibString sqlAlias = ibSqlAliasOf(keyAlias);
				// A SCALAR leaf is one field under the alias — the flat read's test (ibReadsBackAsItself), so the
				// lowering's by-alias read and this projection cannot disagree about what a scalar is. Any other
				// is its fields under the alias, each by its role's suffix — what the read names after it.
				const bool scalar = ibReadsBackAsItself(gcol->GetTypeDesc());
				for (const ibColumnSlot& slot : DescribeColumnLayout(*gcol)) {
					const ibQueryExprPtr gexpr = qualCol(qual, slot.m_name);
					q.GroupBy(gexpr);
					if (!scalar)
						projection.push_back(ibQueryProjItem{ gexpr, sqlAlias + ibFieldSuffix(slot.m_role) });
				}
				if (scalar)
					projection.push_back(ibQueryProjItem{ qualCol(qual, FirstSqlFieldOfColumn(gcol)), sqlAlias });
				projectedAliases.push_back(sqlAlias);
				continue;
			}
			// The group key GROUPs + projects by its FULL spread (ColumnFieldNames): a reference / variant key
			// carries its TYPE + _RTRef + _RRRef fields so the read side reconstructs the value via GetValue; a
			// plain scalar's spread IS its one field, so this is uniform. The reference-typing stays HERE in the
			// provider — the reader just calls GetValue, blind to whether the key is a reference.
			for (const ibString& field : ColumnFieldNames(*gcol)) {   // tier derives its fields — no ResolveAttribute
				const ibQueryExprPtr gexpr = qualCol(qual, field);
				q.GroupBy(gexpr);
				projection.push_back(ibQueryProjItem{ gexpr, field });   // AS its physname -> GetValue(gcol) reads it back
			}
		}
		std::map<ibString, ibQueryExprPtr> folds;   // each aggregate's call, by the name it is published under
		for (const ibDataQueryBuilder::AggregateItem& a : spec.m_aggregates) {
			// 🛑 A BALANCE (a key's first or last moment) AND A FIGURE OVER AN AREA ARE NO AGGREGATE OF SQL'S: they come with
			// the detail rows to the result's fold (BuildTotalsTree, query-one-road.md §7 decision 4) — written here they
			// would be a plain SUM, and a wrong figure in silence.
			if (a.m_balance != ibBalanceRole::None || a.m_scopeDepth >= 0)
				ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
					_("a balance or a figure over an area is folded over the detail rows, not by a GROUP BY"));
			// ⭐ …AND AN INPUT REACHED THROUGH A REFERENCE OF SEVERAL KINDS — MAX(T.Document.Date) — folds the leaf's
			// spread merged across the kinds, by the field the fold of the totals takes (MergedFieldOf): a row matches
			// one kind, so exactly one branch is not null. It was refused, while the same walk grouped by and selected
			// was read (#696).
			ibString qual = mainQual;   // dot-walk leaf -> join alias
			std::vector<ibRefJoinChain::SpreadField> spread;
			if (!a.m_path.empty()) {
				std::shared_ptr<const ibBackendQueryable> tq;
				if (!chain.Resolve(a.m_path, qual, tq) || tq == nullptr) {
					spread = chain.MergedSpread(a.m_path);
					if (spread.empty())
						ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
							_("a dot-walk GROUP BY / aggregate path did not resolve its reference join"));
				}
			}
			// A reference: each field folded under the output's name and its role (FoldsAReference).
			if (FoldsAReference(a)) {
				// A field of several types folded field by field would take the type of one row and the key of another:
				// it is folded by its order, below, a row at a time. Through a walk of several kinds the leaf's fields are
				// merged across them, and a fold of those has no such order.
				const bool severalTypes = a.m_col->GetTypeValueDesc().GetClsidCount() > 1;
				if (severalTypes && !spread.empty())
					ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure, ibString::Format(
						_("%s(%s) - a field that holds a reference among other types has no one order to fold it by; "
						  "fold a field of one type, or group by it"), AggregateFnName(a.m_fn), a.m_alias));
				const ibString sqlAlias = ibSqlAliasOf(a.m_alias);
				if (!spread.empty()) {   // through several kinds: the leaf's fields merged across them (above)
					for (const ibRefJoinChain::SpreadField& sf : spread)
						projection.push_back(ibQueryProjItem{ ibFunc(AggregateFnName(a.m_fn), { sf.m_expr }, a.m_distinct),
							sqlAlias + ibFieldSuffix(sf.m_role) });
				}
				else if (a.m_orderPath.empty() && !severalTypes) {   // a kind with no order of its own: the reference is its identity
					for (const ibColumnSlot& slot : DescribeColumnLayout(*a.m_col))
						projection.push_back(ibQueryProjItem{ ibFunc(AggregateFnName(a.m_fn), { qualCol(qual, slot.m_name) }, a.m_distinct),
							sqlAlias + ibFieldSuffix(slot.m_role) });
				}
				else {
					// ⭐ THE ONE ITS ORDER PUTS FIRST — or last, for MAX: the reference a sort by it would put there, a
					// document by its moment, a catalog by its description, each then by its reference (m_orderPath).
					// Folded by its key, MIN(S.Ref) was the smallest guid, which no order of the language knows, and
					// matched a sort by the reference by chance (#868). The group's rows are numbered by that order and
					// the fields of the first are taken; a window inside a fold is ranked a level down (Build).
					// ⭐ …AND A FIELD OF SEVERAL TYPES BY THE ORDER A SORT BY IT TAKES: the order column its kinds share,
					// met across them as a sort by the walk meets it (MergedSpread), or else its own fields, the key
					// with the type after it (SortFieldsOf). It was refused for having no one order (#995) — while the
					// sort by it had one.
					std::vector<ibQueryExprPtr> order;
					if (a.m_orderPath.empty())
						order = SortFieldsOf(a.m_col, qual);
					else {
						ibString at = mainQual;   // where the order lies: in the source's own row, or past the reference
						std::shared_ptr<const ibBackendQueryable> tq;
						if (a.m_orderPath.size() == 1 || (chain.Resolve(a.m_orderPath, at, tq) && tq != nullptr))
							order = SortFieldsOf(a.m_orderPath.back(), at);
						else
							for (const ibRefJoinChain::SpreadField& sf : chain.MergedSpread(a.m_orderPath))
								if (ibIsValueRole(sf.m_role))
									order.push_back(sf.m_expr);
						if (order.empty())
							ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
								_("a dot-walk GROUP BY / aggregate path did not resolve its reference join"));
					}
					ibQueryWindow window;
					for (ibQueryExprPtr& field : order)
						window.m_orderBy.push_back(ibQuerySortKey{ std::move(field),
							a.m_fn == ibDataQueryBuilder::AggregateFn::Max ? ibQuerySortDir::Desc : ibQuerySortDir::Asc });
					const ibQueryExprPtr first = ibBinOp(ibQueryBinOp::Eq,
						ibWindowed(ibFunc(ibT("ROW_NUMBER")), std::move(window)), ibConst(ibValue(ibNumber(1))));
					for (const ibColumnSlot& slot : DescribeColumnLayout(*a.m_col))
						projection.push_back(ibQueryProjItem{ ibFunc(AggregateFnName(a.m_fn),
							{ ibCase({ { first, qualCol(qual, slot.m_name) } }) }, a.m_distinct), sqlAlias + ibFieldSuffix(slot.m_role) });
				}
				projectedAliases.push_back(sqlAlias);
				continue;
			}
			// What is folded is a figure: a composite column gives its number field (FirstSqlFieldOfColumn).
			std::vector<ibQueryExprPtr> args;
			if (a.m_expr)                                  // COMPUTED input — SUM(Qty * Price): lower the tree
				args.push_back(ibMetaIRBuilder::BuildColumnExpr(queryable, a.m_expr, mainQual, ibValueTypes::TYPE_NUMBER));
			else if (!spread.empty())                      // through several kinds: the merged field (above)
				args.push_back(MergedFieldOf(spread, a.m_col, ibValueTypes::TYPE_NUMBER));
			else
				args.push_back(a.m_col != nullptr ? qualCol(qual, FirstSqlFieldOfColumn(a.m_col, ibValueTypes::TYPE_NUMBER))
				                                  : ibCol(ibT("*")));
			const ibQueryExprPtr fold = ibFunc(AggregateFnName(a.m_fn), std::move(args), a.m_distinct);
			projection.push_back(ibQueryProjItem{ fold,
				ibSqlAliasOf(a.m_alias) });   // the STATEMENT's spelling — the author's name may be SQL's word
			projectedAliases.push_back(ibSqlAliasOf(a.m_alias));
			folds[a.m_alias] = fold;   // what the HAVING reads by this name (below)
		}
		// ⭐⭐ …AND WHAT IS COMPUTED BESIDE THE GROUPS — a constant (`7 AS Seven`), a window over them
		// (`RANK() OVER (ORDER BY key)`). The lowering hands them over as selected expressions, as it does on
		// the read road, and the reader takes them by alias (ReadComputedOutputs). Left out here, the read
		// found no such column and the output came back EMPTY, without a word: a constant and a window beside
		// a GROUP BY were blank columns (2026-10-01, found through PR #219's window queries). A window whose
		// argument is not grouped is now refused by the server, out loud, instead of answering nothing.
		for (const ibQueryColumnSelect& sc : spec.m_selectExprs) {
			AppendComputedOutput(projection, queryable, sc, mainQual);
			if (ExprSpreadColumn(sc.m_expr) == nullptr)   // …one of several fields has no field of that name to sort by
				projectedAliases.push_back(ibSqlAliasOf(sc.m_alias));
		}
		q.Project(std::move(projection));

		// HAVING — WHERE's tree over the groups: a fold in it is the call projected above under its name.
		if (spec.m_having) {
			const ibAggregateOutputsScope armed(&folds);
			if (const ibQueryExprPtr having = ibMetaIRBuilder::BuildPredicateExpr(queryable, spec.m_having, mainQual))
				q.Having(having);
		}

		// ⭐ THE SORTS IN THE ORDER THEY WERE ASKED FOR — one pass, whatever each one names. The output names had
		// a pass of their own after the columns, so `ORDER BY Total DESC, Item` was written `ORDER BY Item, Total
		// DESC`: the groups came back by the item, the total only breaking ties no two items have (2026-12-03, met
		// ordering a list's groups by the least value of a field — `MIN(x)`, then the dimension).
		for (const ibQuerySortItem& s : spec.m_sorts) {
			// ⭐ …AND THE SORTS THAT NAME AN OUTPUT, which BuildSortKeys cannot see: it lowers COLUMNS of the
			// source, and an aggregate is not one. `ORDER BY SUM(Qty) DESC` sorts by the name the projection
			// published (ibSqlAliasOf, the same spelling this statement wrote it under), which is how every
			// engine sorts by a folded value.
			if (!s.m_outputAlias.IsEmpty()) {
				// 🛑⭐⭐ …ONLY IF THIS STATEMENT WROTE THAT NAME. The sentence above is true of an
				// AGGREGATE, which is what this branch was written for — and it was taken on trust for
				// every other output. A field reached THROUGH A JOIN (`Goods.Unit`) is a sort key with an
				// output alias and no projection of its own, so this wrote `ORDER BY out_Unit_RRRef`
				// against a select list that carries `fld*` names and nothing else: `-206 Column unknown
				// OUT_UNIT_RRREF`, on an ordinary report the moment somebody grouped by the unit
				// (measured 2026-09-06, reproduced through compose_run).
				//
				// ⚠ THE LEVEL IS LEFT UNSORTED RATHER THAN THE QUERY REFUSED. Sorting is the weakest of
				// the promises here — the figures are right either way — and a report that composes with
				// its groups in an unspecified order is worth far more than one that will not compose.
				// The journal says which key was dropped, because silence about a missing sort is how a
				// person ends up believing the engine ignores their ordering.
				if (std::find(projectedAliases.begin(), projectedAliases.end(),
						ibSqlAliasOf(s.m_outputAlias)) == projectedAliases.end()) {
					ibJournalInfo(ibT("query.order"),
						ibT("sort by output '%s' dropped: this statement projects no such name (a field "
						    "reached through a join is not written into the select list)"),
						s.m_outputAlias);
					continue;
				}
				ibQuerySortKey key;
				key.m_expr = ibCol(ibSqlAliasOf(s.m_outputAlias));
				key.m_dir  = s.m_ascending ? ibQuerySortDir::Asc : ibQuerySortDir::Desc;
				q.AddSortKey(std::move(key));
				continue;
			}
			// ⭐ …AND A WALK THIS STATEMENT GROUPS BY IS SORTED BY THROUGH THE JOIN ITS KEY RODE — the fields GROUP BY
			// names are the ones ORDER BY may, so `GROUP BY Item ORDER BY Item` sorts by the goods' order column
			// (ibDataQueryBuilder::OrderBy groups by that walk too). BuildSortKeys lowers columns of the main scan
			// and passes a walk by; a walk nothing grouped by stays unsorted, as it did.
			const bool grouped = !s.m_path.empty() && s.m_expr == nullptr
				&& std::find(groupPaths.begin(), groupPaths.end(), s.m_path) != groupPaths.end();
			if (!grouped) {
				for (const ibQuerySortKey& key : ibMetaIRBuilder::BuildSortKeys(queryable, { s }, /*reverse*/ false))
					q.AddSortKey(key);
				continue;
			}
			// (through several kinds: the very fields its key grouped by, met across them — above)
			const auto composite = compositeSorts.find(s.m_path);
			for (ibQueryExprPtr& field : composite != compositeSorts.end() ? composite->second
			                                                                : SortFieldsOf(s.m_col, joinLeaf(s.m_path))) {
				ibQuerySortKey k;
				k.m_expr = field;
				k.m_dir  = s.m_ascending ? ibQuerySortDir::Asc : ibQuerySortDir::Desc;
				q.AddSortKey(std::move(k));
			}
		}

		if (spec.m_topCount > 0)
			q.Limit(spec.m_topCount);   // SELECT TOP n + GROUP BY — the dialect LIMIT caps the groups

		q.From(chain.From());   // …the source alone where nothing walks, and it may be a READING, not a table
	}

// ⭐⭐ RUN WHAT WAS ASSEMBLED FROM **THIS SPEC** — the statement, and the declarations it stands on.
//
// `q.Execute()` renders the fluent state alone, and a spec's `WITH` list is not part of it: the door
// holds the named queries, the IR carries them, and the fluent builder never sees either. Every
// terminal that ran the fluent state directly therefore dropped them — which nothing noticed while
// the only declared source was a package's named result, read by the page road. It stops being
// invisible the moment an ordinary nested source is declared instead (queryLowering ResolveFrom): the
// engine is handed `FROM q_sub0` with nothing declaring `q_sub0`, and answers "table unknown".
//
// One door rather than the same three lines in five terminals: build the IR, attach what the spec
// declared, run that. A terminal keeps saying what it assembles; this says how a spec is run.
static ibQueryResult RunSpecStatement(const ibDataQuerySpec& spec, ibDatabaseQueryBuilder& q)
{
	ibQueryIR ir = q.Build();

	// ⭐ DISTINCT BELONGS TO THE STATEMENT, so it is applied where every statement is assembled —
	// once, rather than in each road that assembles one. These roads DO project (a composite's join
	// names `ocol<i>`, a union names `u<i>`), so the word compares the OUTPUT here, which is what it
	// asks for; the plain paged read has no projection and builds its own in BuildPageIR.
	//
	// 🛑 The co-located join road simply never applied it: `SELECT DISTINCT Warehouse FROM … JOIN …`
	// rendered a perfectly projected SELECT with no DISTINCT in it and returned every duplicate
	// (journal, 2026-09-04). One word, two roads, and only one of them was carrying it.
	if (spec.m_distinct)
		ir.m_root = ibDistinct(ir.m_root);

	ibDbTableProvider::AttachNamedQueries(spec, ir);
	return q.ExecuteIR(ir);
}

ibDataQueryResult ibDbTableProvider::ExecuteAggregate(const ibDataQuerySpec& spec)
	{
		RequireOneSource(spec);
		ibDatabaseQueryBuilder q(spec.m_holder);
		BuildAggregateQuery(spec, q);
		ibDataQueryResult result(RunSpecStatement(spec, q), spec.m_queryable);
		// A Boolean output is read as one here too. A composite is left as it was: this road's projection
		// has not been checked to spread one, and telling the reader it did would lose the value.
		ReadComputedOutputs(result, spec);
		return result;
	}

// ⭐⭐ THE SAME ASSEMBLY, STOPPED ONE STEP EARLIER. `Build()` renders nothing and touches no
// connection — it hands back the relation tree the execute path would have rendered — so a reading
// that answers `GetSourceRelation` with this puts its whole GROUP BY inside somebody else's FROM
// instead of materialising rows first.
//
// ⚠ The alias is NOT applied here. Whoever asked owns the name it goes under (the provider wraps a
// source relation as `FROM (<this>) AS <alias>`), and stamping one in the middle would be a second
// place deciding what this table is called.
ibQueryRelPtr ibDbTableProvider::BuildAggregateRelation(const ibDataQuerySpec& spec)
	{
		ibDatabaseQueryBuilder q(spec.m_holder);
		BuildAggregateQuery(spec, q);
		return q.Build().m_root;
	}

// ⭐⭐ WHETHER THE SOURCE'S ROW ANSWERS AN EXPRESSION ALONE — every column of it the source's, whole; no window, which is computed
// over other rows, and no question put to the finished value. A figure over such a projection is written beside that row:
// `SUM(Qty * Price)`, `SUM(CASE WHEN Balance > 0 THEN Balance ELSE 0 END)`. Anything else keeps the result's fold.
static bool RowAnswers(const ibQueryColumnExprPtr& e, const ibBackendQueryable& source)
{
	bool answers = !ExprIsAnsweredHere(e)
		&& !ibProvider::AnyExpr(e, [](const ibQueryColumnExpr& at) { return at.m_kind == ibQueryColumnExprKind::WindowAgg || !at.m_field.IsEmpty(); });
	ibProvider::GatherColumnExprColumns(e, [&](const std::shared_ptr<const ibBackendQueryColumn>& column) {
		answers = answers && (column == nullptr || source.ContainColumn(column)); });
	return answers;
}

// ==========================================================================
// Totals push-down — GROUP BY ROLLUP (docs/private/query-language-arc.md §22.1b). The DBMS computes every
// subtotal level (each from raw detail -> correct for COUNT/AVG) + the grand total in ONE pass; we
// read the result + the GROUPING(key) flags and assemble the ibSelectorTree node tree the runtime
// already consumes. Only the aggregated subtotal rows transit — no raw detail.
// ==========================================================================
// ⭐ THE LEVELS THIS SPEC FOLDS BY — asked in ONE place, because the two lists are filled by
// DIFFERENT verbs and every gate here needs the same answer. A door that folds hierarchical totals
// fills `m_totals` (TotalByLevel) and leaves `m_groupBy` empty; a hand-built spec (and the plain
// GROUP BY aggregate) fills `m_groupBy` and knows nothing of levels. Reading only the second is what
// made this whole tier unreachable from the composer: for `SELECT … TOTALS SUM(x) BY Warehouse` the
// list the gate looked at IS empty.
//
// A flat group key reads as a ONE-FIELD level, which is exactly what it is.
static std::vector<ibTotalLevel> RollupLevelsOf(const ibDataQuerySpec& spec)
{
	if (!spec.m_totals.empty())
		return spec.m_totals;

	std::vector<ibTotalLevel> levels;
	for (const std::shared_ptr<const ibBackendQueryColumn>& g : spec.m_groupBy)
		levels.push_back(ibTotalLevel::One(g, ibDimensionKind::Elements));
	return levels;
}

// …AND WHAT THEY ROLL. Same split, same reason: `Totals()` diverts the aggregates into
// `m_totalAggregates`, so a totals door's `m_aggregates` is empty and a fold reading it would
// project no figures at all.
static const std::vector<ibDataQueryBuilder::AggregateItem>& RollupAggregatesOf(const ibDataQuerySpec& spec)
{
	if (!spec.m_totalAggregates.empty())
		return spec.m_totalAggregates;
	return spec.m_aggregates;
}

// …AND WHAT ONE OF THEM FOLDS, WHEN THE LOWERING PROJECTED IT — a second fold over one column, a computed field, an
// expression written in place: each is projected under a name of its own and folded through a handle named by that
// projection in the statement's spelling (ProjectionHandle, queryLowering.cpp). Null for a column of the source.
static const ibQueryColumnSelect* SelectExprOf(const ibDataQuerySpec& spec, const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	if (col == nullptr || !ibBackendQueryColumn::IsSyntheticId(col->GetColumnId()))
		return nullptr;
	for (const ibQueryColumnSelect& sc : spec.m_selectExprs)
		if (ibSqlAliasOf(sc.m_alias) == col->GetPhysicalName())
			return &sc;
	return nullptr;
}

// ⭐⭐ THE PHANTOM LEVEL — what a DETAIL level becomes on the way to the server.
//
// "A detail record is an empty grouping": the composition declares a level with no fields and the
// RAM fold answers with one node per row. A `GROUP BY` cannot answer that — it folds the rows away,
// which is exactly why the server road used to refuse a report that asked for its rows.
//
// Unless the grouping is by the ROW ITSELF. Group by a key that is unique per row and every group
// holds exactly one row, so the deepest set of ROLLUP(dimensions…, <row identity>) IS the detail —
// headings, subtotals, grand total and rows come back from ONE pass, and nothing is materialised
// here to produce them (Max: "they cannot be materialised, they have to come in pages, and that is
// what ROLLUP(dimensions…, key) is").
//
// The identity is the primary key PLUS everything the row prints: the projected columns are
// functionally dependent on the key, so adding them to the group changes no row and no figure, and
// it is what lets them be READ (a column not grouped and not aggregated cannot be projected at all).
// Which is also why a source with no primary key has no phantom level — the gate keeps it on the RAM
// road, where a row is a row because it was read as one.
//
// Asked BY THE GATE as well as by the fold, and that is deliberate: "can this report go to the
// server" and "what does its detail level group by" are the same question read twice.
static ibTotalLevel PhantomLevel(const ibDataQuerySpec& spec)
{
	ibTotalLevel level;
	auto add = [&level](const std::shared_ptr<const ibBackendQueryColumn>& col) {
		if (col == nullptr)
			return;
		for (const ibTotalField& have : level.m_fields)
			if (have.m_col == col)
				return;
		level.m_fields.push_back(ibTotalField{ col, ibDimensionKind::Elements });
	};

	if (spec.m_queryable != nullptr)
		for (const std::shared_ptr<const ibBackendQueryColumn>& key : spec.m_queryable->GetPrimaryKeyColumns())
			add(key);
	for (const auto& sel : spec.m_selectCols)
		add(sel.first);
	return level;
}

// ⭐⭐ A REFUSAL THAT SAYS ITS OWN NAME. This gate answers a bare `false` about a dozen different
// things, and a caller reading it learns only that the report will be slower — never why, and never
// whether the reason is one it could fix (a sort it did not need) or one nothing can (an engine with
// no ROLLUP). Written at the point the refusal is BORN, each one is a sentence.
//
// Takes a FORMAT AND ITS ARGUMENTS, like every other line in this codebase: the fact that names a
// refusal (the column, the source, the level) is usually right there, and a door that took only a
// finished string made each callsite build one first. The prefix stays here — one place decides how
// a refusal reads — and the callsite writes only what is particular to it.
//
// ⚠ THE PREFIX IS GLUED TO THE FORMAT, not printed through it. Adjacent literals are one literal to
// the compiler, so there is ONE format string and ONE pass — a `wxString::Format` fed into a `%s`
// would be a format rendered by a format, which costs a string, drops the compile-time check on the
// arguments and reads like an accident.
//
// Debug only, arguments included: in Release the journal call is `((void)0)` and this is `return
// false` — which is what the gate was before.
#define RollupDecline(fmt, ...) \
	do { ibJournalInfo(ibT("query.road"), ibT("server fold declined: ") fmt, ##__VA_ARGS__); \
	     return false; } while (false)

// Which of this level's fields a sort names — the field itself, or the same walk to it — or -1.
static int LevelKeySortedBy(const ibTotalLevel& level, const ibQuerySortItem& s)
{
	if (s.m_expr != nullptr)
		return -1;
	for (size_t i = 0; i < level.m_fields.size(); ++i) {
		const ibTotalField& f = level.m_fields[i];
		if (!s.m_path.empty() ? (s.m_path == f.m_path) : (f.m_path.empty() && s.m_col != nullptr && s.m_col == f.m_col))
			return static_cast<int>(i);
	}
	return -1;
}

// …or a walk ON FROM the key — `Recorder.Warehouse` sorted by its kind's order is `[Recorder, Warehouse, SortOrder]`
// (ibDataQueryBuilder::OrderBy). Whatever it reaches is one value per group, since the group IS one key. Which of the
// level's fields it goes on from, or -1.
static int LevelKeyWalkedOnFrom(const ibTotalLevel& level, const ibQuerySortItem& s)
{
	if (s.m_expr != nullptr || s.m_path.empty())
		return -1;
	for (size_t i = 0; i < level.m_fields.size(); ++i) {
		const ibTotalField& f = level.m_fields[i];
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> key = f.m_path.empty()
			? std::vector<std::shared_ptr<const ibBackendQueryColumn>>{ f.m_col } : f.m_path;
		if (s.m_path.size() > key.size() && std::equal(key.begin(), key.end(), s.m_path.begin()))
			return static_cast<int>(i);
	}
	return -1;
}

// The one table a level key's reference points into — asked of the key's leaf in every table the key's walk reaches,
// through each kind of a composite hop — or null when it points into several, or into none that can be joined.
static std::shared_ptr<const ibBackendQueryable> LevelKeyTarget(const std::shared_ptr<const ibBackendQueryable>& q, const ibTotalField& f)
{
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> key = f.m_path.empty()
		? std::vector<std::shared_ptr<const ibBackendQueryColumn>>{ f.m_col } : f.m_path;
	ibRefJoinChain probe(q, q->GetQueryTableName());
	bool sawComposite = false;
	std::shared_ptr<const ibBackendQueryable> target;
	for (const ibRefJoinChain::LeafOccurrence& at : probe.LeafOccurrences(key, sawComposite)) {
		std::shared_ptr<const ibBackendQueryable> t = at.m_q->GetProvider().ResolveReferenceTarget(at.m_q, at.m_col);
		if (t == nullptr || (target != nullptr && t != target))
			return nullptr;
		target = t;
	}
	return target != nullptr && !SelfReferenceField(target).empty() ? target : nullptr;
}

// ONE LEVEL: how a sort that walks on from the level's key orders the groups. What a walk past the key's own target
// reaches is joined to every row before the grouping (`walked`); the key's own target — the one a kind's order asks
// for — is looked up over the groups instead, once per group (`target`), on the key the group already holds.
struct GroupOrderWalk {
	std::vector<ibQueryExprPtr>                 walked;              // over the rows — the order takes MIN / MAX of each
	size_t                                      keyField = 0;        // …or: the level field the walk goes on from,
	std::shared_ptr<const ibBackendQueryable>   target;              // the one table its reference points into,
	std::shared_ptr<const ibBackendQueryColumn> column;              // and that table's column the sort names
};

// The STRUCTURAL half of a fold on the server, for both of its roads: ROLLUP over a ladder (`rollup`), and a plain
// GROUP BY over the levels' fields, which needs no ROLLUP and orders its groups itself (see the sorts below).
static bool TotalsShapeFoldable(const ibDataQuerySpec& spec, bool rollup)
	{
		// Single-source DB queryable — a join or a union comes as the composite it is (ibQueryComposer::OverComposite).
		if (spec.m_root != nullptr && spec.m_root->m_kind != ibQueryNode::Kind::Source)
			RollupDecline(ibT("more than one source, not composed"));
		std::shared_ptr<const ibBackendQueryable> q = spec.m_queryable;
		if (q == nullptr)                                         RollupDecline(ibT("no source"));

		const std::vector<ibTotalLevel> levels = RollupLevelsOf(spec);
		if (levels.empty())                                       RollupDecline(ibT("no totals levels"));

		// 🛑 A BALANCE IS NO SUM. It takes each key's rows at the key's first or last moment and adds those up — a
		// grouping that adds every row of the group answers a total of turnovers under the balance's name. The
		// result's fold reads the detail and takes the moments (query-one-road.md §7, decision 4).
		for (const ibDataQueryBuilder::AggregateItem& a : RollupAggregatesOf(spec))
			if (a.m_balance != ibBalanceRole::None)
				RollupDecline(ibT("'%s' is a balance, taken at each key's first or last moment"), a.m_alias);
		// …AND THE LEAST OR GREATEST OF A REFERENCE is its fields folded each (FoldsAReference), which the ladder below
		// folds as one figure. The result's fold takes it whole.
		for (const ibDataQueryBuilder::AggregateItem& a : RollupAggregatesOf(spec))
			if (FoldsAReference(a))
				RollupDecline(ibT("'%s' is the least or greatest of a reference, folded field by field"), a.m_alias);

		// A HAVING reads the folds the GROUP BY declares, by their names (OutputRef) — and a fold of the TOTALS' own set
		// publishes none of them: written here it would name a figure this statement does not have.
		if (spec.m_having != nullptr && !spec.m_totalAggregates.empty())
			RollupDecline(ibT("a HAVING over the groups beside the totals' own figures"));

		// 🛑⭐ BRANCHES ARE NOT A LADDER, AND `ROLLUP` ONLY KNOWS LADDERS. `ROLLUP(a, b, c)` is the
		// prefixes of ONE list; a `SPLIT` asks for several lists that share a head — which SQL spells
		// `GROUPING SETS`, not `ROLLUP`. Handed to ROLLUP as the flat list it is stored as, the
		// branches would come back as levels NESTED inside one another: a report that runs, prints
		// headings in an order nobody asked for, and reconciles to nothing.
		//
		// So this refuses, loudly and by name, and the RAM fold answers — where a branch is a fork
		// and the shape is right. ⏭ AND THIS IS THE PLACE THE PUSH-DOWN GOES: the sets are exactly
		// "the common prefix + each branch's own prefixes", which `GROUPING SETS` states directly.
		// Engines are already asked whether they have it (ibSqlFeatures::m_grouping), and Firebird —
		// which has neither it nor ROLLUP — keeps the RAM road either way.
		for (const ibTotalLevel& level : levels)
			if (level.m_branch != nullptr)
				RollupDecline(ibT("the totals fork (SPLIT) - ROLLUP states one ladder, and branches need GROUPING SETS"));

		// 🛑 …AND A LADDER HAS NO TABLE'S BOTTOM LINE. A level that reads ACROSS the page is totalled under
		// the ROOT as well — what each column adds up to over every row (the RAM folds' FoldAcross) — and no
		// prefix of a ladder groups by a column's key alone. Folded here, a table came back with its bottom
		// line empty: `0 key total(s)` in the journal, the word «Total» over nothing (2026-11-15). The RAM
		// fold answers; the sets are again `GROUPING SETS` — the prefixes plus the column keys alone.
		for (const ibTotalLevel& level : levels)
			if (level.m_axis == ibTotalsAxis::Columns)
				RollupDecline(ibT("a level reads across the page - its column totals stand under the root, which no ladder groups by"));

		// ⚠ A DERIVED SOURCE AND A DOT-WALK CANNOT BOTH BE HONOURED. A source that is not a table puts
		// its own relation in the FROM (GetDerivedRelation), and the reference JOIN chain a dot-walked
		// key rides is built over the main TABLE — there is none to hang it on. Both are fine alone;
		// together they keep the RAM fold, which reads either.
		if (q->GetSourceRelation(q->GetQueryTableName()) != nullptr) {
			if (!spec.m_dimWalks.empty())
				RollupDecline(ibT("a derived source cannot also carry a dot-walked dimension"));
			for (const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& gp : spec.m_groupPaths)
				if (!gp.empty())
					RollupDecline(ibT("a derived source cannot also carry a dot-walked group key"));
			for (const ibTotalLevel& level : levels)
				for (const ibTotalField& f : level.m_fields)
					if (!f.m_path.empty())
						RollupDecline(ibT("a derived source cannot also carry a dot-walked level field"));
		}

		// ⚠ THREE REFUSALS THAT COULD NOT BE STATED BEFORE, because a flat column list does not carry
		// what they ask about. Each is a SILENT wrong answer if it is missed, not a slow one:
		for (size_t li = 0; li < levels.size(); ++li) {
			const ibTotalLevel& level = levels[li];
			// ⭐ DETAIL RECORDS — a level with no fields — travel as the PHANTOM LEVEL: the row's own
			// identity as the deepest group key, so ROLLUP returns the rows along with the headings
			// instead of folding them away. Two things have to hold, and each says its own name.
			if (level.m_fields.empty()) {
				// The rows are the BOTTOM. A grouping below a detail level would be a grouping of
				// rows by something they were already split by — the composition does not produce it,
				// and the phantom level could not express it.
				if (li + 1 != levels.size())
					RollupDecline(ibT("a level with no fields that is not the last - detail records are the bottom"));
				// …AND THERE HAS TO BE AN IDENTITY TO GROUP BY. Without a primary key (a register, a
				// temp table) grouping by "the row" would fold equal rows into one, silently losing
				// the duplicates — so those stay on the RAM road, where a row is a row because it was
				// read as one.
				if (PhantomLevel(spec).m_fields.empty())
					RollupDecline(ibT("detail records over '%s', which has no row identity to group by"),
					              q->GetQueryName());
				// …AND EVERY PRINTED COLUMN HAS TO BE GROUPABLE. A COMPUTED projection (Qty * Price)
				// is not part of the row's identity and cannot ride in the GROUP BY, so the detail
				// rows would come back missing exactly the column the author computed. The RAM fold
				// evaluates it per row and prints it, so that is where such a report belongs.
				if (!spec.m_selectExprs.empty())
					RollupDecline(ibT("detail records beside a computed projection"));
				continue;   // its fields are the phantom's, checked as they are built
			}
			for (const ibTotalField& f : level.m_fields) {
				if (f.m_col == nullptr)                           RollupDecline(ibT("a level field with no column"));
				// ⚠ A KEY SQL CANNOT COMPARE IS NO KEY OF A GROUP BY (ibIsComparableType) — the moment is stored
				// nowhere, a schedule or a type description is one blob. Grouped by its first field, a list's moment
				// came back as the document's date and was read as a moment: "Invalid field type", and the list
				// showed nothing (#646, 2026-11-04). The RAM fold groups the values themselves.
				if (!ibIsComparableType(f.m_col->GetTypeDesc()))
					RollupDecline(ibT("level '%s' is not a value SQL compares"), f.m_col->GetName());
				// BY PERIODS groups by a TRUNCATION of the field, and a truncation is a scalar
				// expression over a scalar column — there is no truncating a reference's spread.
				// The RAM fold answers such a level by reading the value and truncating it there.
				if (f.ByPeriods()) {
					ColocatedLeaves one; one.push_back(q);
					if (!f.m_path.empty())
						RollupDecline(ibT("a dot-walked field read BY PERIODS"));
					if (!f.m_col->IsRawColumn() && !ScalarReadable(f.m_col, one))
						RollupDecline(ibT("field '%s' is read BY PERIODS but is not a scalar column"), f.m_col->GetName());
				}
				// A HIERARCHY UNFOLD walks the reference's parent chain — the RAM fold's
				// AttachDimValue does that, and no GROUP BY can. Folded here it would come back as a
				// plain grouping under a word that asked for something else.
				if (f.m_dim != ibDimensionKind::Elements)
					RollupDecline(ibT("level '%s' asks for a HIERARCHY unfold"), f.m_col->GetName());
				// A DOT-WALKED DIMENSION (`Producer.Region`, `Recorder.Warehouse`) rides a reference JOIN chain,
				// the same one a walked output rides — a hop through a reference of several kinds included, the
				// key merged across them the way the output merges it (ibRefJoinChain::MergedSpread). Asked of
				// the chain's walker, so only a walk that reaches no table keeps the RAM fold.
				if (!f.m_path.empty() && !WalkReaches(q, f.m_path))
					RollupDecline(ibT("dot-walked dimension '%s' reaches no table"), f.m_col->GetName());
			}
		}

		// ⚠ AND THE ORDER HAS TO BE SAYABLE OVER THE FOLDED RESULT. A grouped query may only order by
		// what it grouped by (or by an aggregate); a sort naming an ordinary field would be rejected by
		// the engine — an error where there used to be a slower but correct answer. In this model the
		// sort names the very fields the groupings run over, so the ordinary report passes; anything
		// else keeps the RAM fold, which orders the rows and then groups them in first-seen order.
		for (const ibQuerySortItem& s : spec.m_sorts) {
			// ⭐ A PLAIN GROUP BY ORDERS ITS GROUPS ITSELF (RunRollupTotals): by a level's key a sort names, by what
			// a walk on from a level's key reaches (one value per group — the order of the key's own table is such a
			// walk, and every sort by a reference takes it first), and by an ordinary field's first (MIN) or last
			// (MAX) value — the order the groups are first met in when the rows are read sorted by that field, which
			// is the order the RAM fold shows. A row-key sort has no group to speak of and is left to the keys.
			// Anything else cannot be said over groups.
			if (!rollup) {
				if (std::any_of(levels.begin(), levels.end(), [&](const ibTotalLevel& l) { return LevelKeySortedBy(l, s) >= 0; })
					|| (std::any_of(levels.begin(), levels.end(), [&](const ibTotalLevel& l) { return LevelKeyWalkedOnFrom(l, s) >= 0; })
					    && WalkReaches(q, s.m_path))
					|| (s.m_expr == nullptr && s.m_path.empty() && s.m_col == nullptr))
					continue;
				if (s.m_expr != nullptr || !s.m_path.empty())
					RollupDecline(ibT("by GROUP BY: a computed sort, or a walk that does not go on from a level's key"));
				ColocatedLeaves one; one.push_back(q);
				if (!ScalarReadable(s.m_col, one))
					RollupDecline(ibT("by GROUP BY: sort by '%s', which is neither a level's key nor a scalar to order the groups by"),
					              s.m_col->GetName());
				continue;
			}
			if (s.m_expr != nullptr || !s.m_path.empty())
				RollupDecline(ibT("a computed / dot-walked sort over a folded result"));
			if (s.m_col == nullptr)
				RollupDecline(ibT("a row-key sort - there is no such thing over groups"));
			bool isLevelField = false;
			for (const ibTotalLevel& level : levels)
				for (const ibTotalField& f : level.m_fields)
					if (f.m_col == s.m_col) { isLevelField = true; break; }
			if (!isLevelField)
				RollupDecline(ibT("sort by '%s', which no level groups by"), s.m_col->GetName());
		}

		if (!spec.m_dotWalks.empty())                            RollupDecline(ibT("a dot-walked projection"));
		if (!spec.m_keyIn.empty())                               RollupDecline(ibT("a row-key IN set"));
		// ⚠ A FILTER THAT WALKS KEEPS THE RAM FOLD. This road lowers its WHERE by BuildWhere, which skips a
		// condition with a path — it would fold the unfiltered rows. The fold reads through the page road,
		// whose WHERE walks (ibRefJoinChain::PathConditions). An RLS semi-join is an EXISTS, not a walk.
		for (const ibQueryCondition& c : spec.m_conditions)
			if (!c.m_path.empty() && !c.m_asExists)             RollupDecline(ibT("a dot-walked filter"));
		if (PredicateHasPath(spec.m_predicate))                   RollupDecline(ibT("a dot-walked filter"));

		// A dot-walk GROUP key rides a reference JOIN chain (ExecuteRollupTotals builds it) — the same walk and the
		// same merge across the kinds of a composite hop as a dimension above.
		for (const auto& gp : spec.m_groupPaths)
			if (!gp.empty() && !WalkReaches(q, gp))
				RollupDecline(ibT("a dot-walked group key reaches no table"));
		// Group keys: SCALAR or a REFERENCE / variant (a reference groups by its full spread as ONE composite
		// ROLLUP element, reassembled on read — RunRollupTotals handles it). Aggregate inputs stay SCALAR;
		// the null-column check for the keys is made above, where the levels are walked.
		ColocatedLeaves one; one.push_back(q);
		for (const ibDataQueryBuilder::AggregateItem& a : RollupAggregatesOf(spec)) {
			if (a.m_col != nullptr && !ScalarReadable(a.m_col, one))
				RollupDecline(ibT("aggregate input '%s' is not a scalar column"), a.m_col->GetName());
			// A fold of an expression written in place — a HAVING's `SUM(ISNULL(A, 0))` — has no column here to be read off
			// (RunRollupTotals folds columns): left in, it was `SUM(*)`, a count under the figure's name.
			if (a.m_expr != nullptr)
				RollupDecline(ibT("'%s' folds an expression written in place"), a.m_alias);
			// ⭐ A FIGURE OVER A PROJECTION folds the expression the projection holds, written beside the source's row
			// (FoldSingleSource) — as long as that row alone answers it (RowAnswers).
			if (const ibQueryColumnSelect* projected = SelectExprOf(spec, a.m_col)) {
				if (!RowAnswers(projected->m_expr, *q))
					RollupDecline(ibT("'%s' folds '%s', which the source's row does not answer alone"),
					              a.m_alias, projected->m_alias);
			}
			// A BALANCE is a reading at a key's first or last moment — ROLLUP only adds rows up.
			if (a.m_balance != ibBalanceRole::None)
				RollupDecline(ibT("'%s' is a balance, taken at a moment rather than added up"), a.m_alias);
		}
		return true;
	}

bool ibDbTableProvider::CanRollupTotalsShape(const ibDataQuerySpec& spec)
	{
		return TotalsShapeFoldable(spec, /*rollup*/ true);
	}

// ⭐⭐ A LADDER NEEDS NO ROLLUP. A list grouped by a field asks for exactly one level of headings, and a plain
// GROUP BY — which every engine has — answers it. Firebird has no ROLLUP at all (ibSqlFeatures::m_rollup), so a
// grouped list there read every row into memory to make its few headings: a million register rows for five
// warehouses, fifty seconds per read (2026-10-05).
//
// …AND NEITHER DOES A LADDER OF THEM. The same GROUP BY over every level's fields returns the bottom groups, and the
// ones above are made as they are first met and add up from them. A report by product group and product read every
// turnover row into memory to fold 1615 headings: 99 291 rows, 4 s of the 6.5 s a run took (2026-11-05).
//
// The groups above and the grand total are what the groups below add up to, so only a figure that adds up may ride
// here: a sum, a count, a minimum, a maximum. An average or a count of DISTINCT values over the groups is not the
// one over the rows.
bool ibDbTableProvider::CanFoldGroupByTotals(const ibDataQuerySpec& spec)
	{
		const std::vector<ibTotalLevel> levels = RollupLevelsOf(spec);
		if (levels.empty())
			return false;
		for (const ibTotalLevel& level : levels)
			if (level.m_fields.empty())
				return false;   // detail records under the headings — the ROLLUP road's question, asked next
		for (const ibDataQueryBuilder::AggregateItem& a : RollupAggregatesOf(spec)) {
			if (a.m_fn == ibDataQueryBuilder::AggregateFn::Avg)
				RollupDecline(ibT("by GROUP BY: '%s' is an average, which the groups do not add up to"), a.m_alias);
			if (a.m_distinct)
				RollupDecline(ibT("by GROUP BY: '%s' counts distinct values, which the groups do not add up to"), a.m_alias);
		}
		// A condition on the groups cuts the bottom ones — and the ones above would add up only what it left.
		if (levels.size() > 1 && spec.m_having != nullptr)
			RollupDecline(ibT("by GROUP BY over %u levels: HAVING would cut the bottom groups before the ones above add them up"),
			              static_cast<unsigned>(levels.size()));
		return TotalsShapeFoldable(spec, /*rollup*/ false);
	}

bool ibDbTableProvider::CanPushRollupTotals(const ibDataQuerySpec& spec)
	{
		if (!CanRollupTotalsShape(spec)) return false;   // the shape said why, where it decided
		// The connected driver must be able to fold the levels itself (PG; NOT Firebird through 5.0,
		// NOT SQLite -> RAM). Asked of L2 rather than read off its dictionary: what a driver CAN DO is
		// a question, and this tier has no business knowing which field carries the answer.
		ibConnectionScope scope(spec.m_holder);
		if (!scope)                        RollupDecline(ibT("no connection to ask whether it folds"));
		if (!ibCanPushRollup(scope.shared())) RollupDecline(ibT("this engine has no GROUP BY ROLLUP"));
		return true;
	}

// Shared ROLLUP-totals core: SELECT g<i>, GROUPING(g<i>) AS grp<i>, <agg> AS alias FROM <from>
// GROUP BY ROLLUP(keys) [HAVING …], run it, and assemble the ibSelectorTree from the GROUPING levels.
// `from` is the ALREADY-filtered source relation; `colExpr` maps a group / aggregate column to its SQL
// reference — UNqualified for a single table, table-qualified where a walk joins its targets — by the field of
// the kind asked (FirstSqlFieldOfColumn: a figure folded is a number, a key of any kind). Both folds
// (ExecuteRollupTotals, ExecuteGroupByTotals) funnel here, so the row-read + tree-assembly lives in ONE place.
// Per group-key rendering plan for a ROLLUP totals: a SCALAR key is one field (colExpr); a REFERENCE / variant
// key is its FULL SPREAD grouped as ONE composite ROLLUP element ((f0,f1,…)) so the whole reference is a single
// level, projected under a prefix, and reassembled on read via ibColumnCodec::ReadValue. The caller supplies the
// per-column plan (scalar? + qualifier for the spread fields + the metaData for reassembly). A key walked through a
// reference of several kinds brings its fields already merged (`spread`, ibRefJoinChain::MergedSpread) — there is no
// one qualifier for them.
struct RollupGroupKey { bool scalar; ibString qualifier; const ibMetaData* meta;
                        std::vector<ibRefJoinChain::SpreadField> spread; };

// A NODE THAT HAS CHILDREN SAYS SO. The flag is what every reader folds by — a report tints and
// bolds a heading, a grid draws the expander, the walk asks HasChildren() — and a tree assembled
// from ROLLUP rows had nobody to set it: parents are found through the key map, not by descending,
// so nothing ever looked at its own children. Left false, a server-folded report printed its
// headings as ordinary rows. The RAM fold sets it as it descends (FoldDimLevel); this is the same
// statement made once the shape is complete.
static void MarkRollupFolders(ibSelectorTree::Node& node)
{
	node.m_hasChildren = !node.m_children.empty();
	for (const std::unique_ptr<ibSelectorTree::Node>& child : node.m_children)
		if (child != nullptr)
			MarkRollupFolders(*child);
}

// A part added into what the groups add up to: a sum or a count adds, a minimum or a maximum compares.
static void AddUp(ibDataQueryBuilder::AggregateFn fn, ibValue& total, const ibValue& part)
{
	using Fn = ibDataQueryBuilder::AggregateFn;
	if (fn == Fn::Min)      { if (part.CompareValueLS(total) < 0) total = part; }
	else if (fn == Fn::Max) { if (part.CompareValueLS(total) > 0) total = part; }
	else                      total = ibValue(total.GetNumber() + part.GetNumber());
}

// ⭐⭐ A PAGE OF GROUPS BY A REFERENCE, READ OFF THE TABLE IT POINTS INTO. The groups of a level that shows nothing but its key
// are the target's rows the source has a row for, and the level's order is the target's own: so a page of them is a page
// of the target, each row asked whether anything names it - 10 ms where folding every record of a register to learn which
// 42 employees come next took 4.8 s (1.7 million records, 2026-12-23). Whether to walk the target by its order or the source
// whole is the DBMS's to weigh: the question is put to it plainly, as an EXISTS.
//
// ⭐ …AND THE GROUPS THAT LEAD NOWHERE - an empty reference, an object that is gone - STAND LAST, whichever way the level is
// ordered: no row of the target says them, so they are folded out of the source, and only by the page that reaches them.
struct GroupsOfTarget {
	std::shared_ptr<const ibBackendQueryable>   target;
	std::vector<ibQuerySortItem>                order;       // by the target's columns, its own reference the last
	ibQueryRelPtr                               rows;        // the source's rows the level is of, and what filters them
	ibQueryExprPtr                              where;
	std::shared_ptr<const ibBackendQueryColumn> key;         // the source's reference, and what its fields are qualified by
	ibString                                    keyQual;
};

// The reads a page of them is made of, in turn: each is asked for the rows the ones before it left the page short of. Their
// outputs are the key's fields under `prefix`, as a folded group's are.
static std::vector<std::function<ibQueryRelPtr(int)>> PageOfTarget(const ibDataQuerySpec& spec, const GroupsOfTarget& of,
	const ibString& prefix, const ibReadPageRequest& page)
{
	const ibString row = ibT("q_row"), groups = ibT("q_groups");
	const std::shared_ptr<const ibBackendQueryColumn> self = of.target->GetPrimaryKeyColumns().front();

	// The order, field by field, each once.
	std::vector<ibString>       names;
	std::vector<ibQuerySortKey> keys;
	for (const ibQuerySortItem& by : of.order)
		for (const ibString& name : ColumnSortFields(*by.m_col))
			if (std::find(names.begin(), names.end(), name) == names.end()) {
				names.push_back(name);
				keys.push_back(ibQuerySortKey{ ibCol(row, name), by.m_ascending ? ibQuerySortDir::Asc : ibQuerySortDir::Desc });
			}

	// Where the anchor group stands: what its row holds in those fields, read by its key — or nowhere, and then it is one of
	// the last.
	const bool anchored = page.m_hasAnchor && !page.m_anchorSortValues.empty();
	std::vector<ibQueryExprPtr> anchor;
	if (anchored) {
		ibQueryCondition isAnchor;
		isAnchor.m_col   = self;
		isAnchor.m_value = page.m_anchorSortValues.front();
		ibQueryIR ir(ibProject(ibFilter(ibScan(of.target->GetQueryTableName(), row), ibMetaIRBuilder::BuildConditionExpr(of.target, isAnchor, row)),
			{ ibQueryProjItem{ ibCol(row, ibT("*")), ibString() } }));
		ibDatabaseQueryBuilder qb(spec.m_holder);
		ibQueryResult at = qb.ExecuteIR(ir);
		if (at.Next())
			for (const ibString& name : names)
				anchor.push_back(name.IsSameAs(SelfReferenceField(of.target), false)
					? ReferenceKeyBlob(page.m_anchorSortValues.front()) : ibConst(at.GetValue(name)));
	}
	const bool amongLast = anchored && anchor.empty();

	const ibQueryExprPtr past = anchor.empty() ? nullptr : ibMetaIRBuilder::BuildAnchorPredicate(keys, anchor, page.m_direction);
	if (page.m_reverseSort)   // the same order walked from its other end; the cut is said in the order as asked
		for (ibQuerySortKey& key : keys)
			key.m_dir = key.m_dir == ibQuerySortDir::Asc ? ibQuerySortDir::Desc : ibQuerySortDir::Asc;

	const auto ofTarget = [of, prefix, row, self, past, keys](int count) -> ibQueryRelPtr {
		const ibString keyId = FieldInRole(*of.key, ibColumnRole::ReferenceId);
		// (A bare filter — SELECT * — as the walks above: a constant projected is a placeholder Firebird cannot type.)
		ibQueryExprPtr where = ibExists(ibFilter(of.rows, AndFold(of.where, SelfReferenceMatch(of.target, row, ibColQ(of.keyQual, keyId)))));
		where = AndFold(past, where);
		std::vector<ibQueryProjItem> fields;
		for (const ibColumnSlot& slot : DescribeColumnLayout(*of.key))
			fields.push_back(ibQueryProjItem{ ibCol(row, FieldInRole(*self, slot.m_role)), prefix + ibFieldSuffix(slot.m_role) });
		return ibLimit(ibSort(ibProject(ibFilter(ibScan(of.target->GetQueryTableName(), row), where), std::move(fields)), keys), count);
	};
	const auto leadingNowhere = [&spec, of, prefix, page, row, groups, amongLast](int count) -> ibQueryRelPtr {
		std::vector<ibQueryProjItem> inside, fields;
		std::vector<ibQueryExprPtr>  by;
		for (const ibColumnSlot& slot : DescribeColumnLayout(*of.key)) {
			const ibQueryExprPtr field = ibColQ(of.keyQual, slot.m_name);
			by.push_back(field);
			inside.push_back(ibQueryProjItem{ field, slot.m_name });
			fields.push_back(ibQueryProjItem{ ibCol(groups, slot.m_name), prefix + ibFieldSuffix(slot.m_role) });
		}
		const ibQueryRelPtr rows = of.where ? ibFilter(of.rows, of.where) : of.rows;
		const ibQueryRelPtr beside = ibJoin(ibSubquery(ibAggregate(rows, std::move(inside), std::move(by)), groups),
			ibScan(of.target->GetQueryTableName(), row),
			SelfReferenceMatch(of.target, row, ibCol(groups, FieldInRole(*of.key, ibColumnRole::ReferenceId))), ibQueryJoinType::Left);
		ibQueryExprPtr where = ibIsNull(ibCol(row, SelfReferenceField(of.target)));
		ibQuerySortItem byKey;
		byKey.m_col       = of.key;
		byKey.m_ascending = true;
		if (amongLast)
			where = AndFold(where, ibMetaIRBuilder::BuildAnchorPredicate(spec.m_queryable, { byKey }, page.m_anchorSortValues, page.m_direction, groups));
		return ibLimit(ibSort(ibProject(ibFilter(beside, where), std::move(fields)),
			ibMetaIRBuilder::BuildSortKeys(spec.m_queryable, { byKey }, page.m_reverseSort, groups)), count);
	};

	if (page.m_reverseSort) {   // from the end: the last ones first, unless the anchor stands before them
		if (anchored && !amongLast)
			return { ofTarget };
		return { leadingNowhere, ofTarget };
	}
	if (amongLast)
		return { leadingNowhere };
	return { ofTarget, leadingNowhere };
}

// `rollup` false = a plain GROUP BY over the levels' fields (ibDbTableProvider::CanFoldGroupByTotals): every row is a
// bottom group, the groups are ordered here (the query's sorts said over groups), and the groups above and the grand
// total are made as they are first met and added up from the ones below.
// ⭐ …AND ONE LEVEL A PAGE AT A TIME (`page.m_count` > 0, a plain GROUP BY only): the groups past the anchor group in that
// same order, `m_count` of them — the anchor group's own place read off its rows (`anchorRows`: the rows `from` reads,
// only the anchor group's; null = from the top), so its keys never leave the server.
static ibSelectorTree RunRollupTotals(const ibDataQuerySpec& spec, ibQueryRelPtr from,
	const std::function<ibQueryExprPtr(const std::shared_ptr<const ibBackendQueryColumn>&, ibValueTypes)>& colExpr,
	const ibString& mainQual,   // what a plain column of the source is qualified by in `from` — a HAVING's group key

	const std::function<RollupGroupKey(const std::shared_ptr<const ibBackendQueryColumn>&)>& keyInfo,
	std::vector<ibQuerySortKey> orderKeys, bool rollup = true,
	const std::vector<GroupOrderWalk>& sortWalks = {},   // one level: per sort, a walk on from the key
	const std::vector<ibQueryExprPtr>& partials = {},    // one level over rows folded by a hop first: each aggregate's part
	const ibReadPageRequest& page = ibReadPageRequest{}, ibQueryRelPtr anchorRows = nullptr,
	const std::optional<GroupsOfTarget>& ofTarget = std::nullopt)   // a page of groups read off the table they point into
{
	const bool paging = !rollup && page.m_count > 0;
	// Build the IR: SELECT <field | spread>, GROUPING(<level's first field>) AS grp<L>, <agg> AS alias
	//               FROM <from> GROUP BY ROLLUP(<level 0>, <level 1>, …)
	//
	// ⭐⭐ ONE ROLLUP ELEMENT PER **LEVEL**, NOT PER COLUMN. A level may group by SEVERAL fields
	// together — `BY (Partner, Contract)` is one heading whose key is the tuple — so the element is
	// all of its fields, and the flat "one column, one level" reading would have turned one heading
	// into two nested ones and silently changed the report. A reference field spreads into its own
	// fields inside that element, so a tuple of references is simply a longer element.
	//
	// A lone scalar field stays a BARE expression, exactly as it rendered before: `ROLLUP(a, b)`, not
	// `ROLLUP((a), (b))`. The parenthesised form is legal SQL, but the common shape has no business
	// changing spelling because a rarer one was made expressible.
	// Does this engine have GROUPING()? Asked ONCE, of L2, the same way "can it fold at all" is asked
	// — the two are separate facts (Firebird 5 has the fold and not the function).
	// (A plain GROUP BY has no levels to tell apart — every row it returns is a heading.)
	bool hasGrouping = false;
	if (rollup) {
		ibConnectionScope scope(spec.m_holder);
		hasGrouping = ibCanUseGrouping(scope.shared());
	}

	// `refAlias` — a reference field's id under the name the statement wrote it (one level looks its target up by it).
	// `keys` — what it groups by: itself, or its spread; a plain GROUP BY orders its groups by them.
	struct FieldPlan { std::shared_ptr<const ibBackendQueryColumn> col; bool scalar; ibString tag; const ibMetaData* meta; ibString refAlias;
	                   std::vector<ibQueryExprPtr> keys; };
	// ⭐ …AND THE ALIAS OF THE LEVEL'S FIRST PROJECTED FIELD. It is what says whether this row is AT
	// this level, on an engine with no GROUPING(): a level that the rollup folded away comes back
	// SQL NULL in its own keys. Exact here — OES attributes hold typed empties and never SQL NULL, so
	// a NULL in a result can only have come from the fold (see ibSqlFeatures::m_grouping).
	// The EXPRESSION for that same field rides along, because the ORDER BY below says the same thing
	// to the server and an ORDER BY cannot lean on a projection alias inside an expression.
	struct LevelPlan { std::vector<FieldPlan> fields; ibString firstAlias; ibQueryExprPtr firstExpr; };
	std::vector<ibTotalLevel> levels = RollupLevelsOf(spec);

	// A DETAIL level (no fields) is lowered to the phantom level — the row's own identity as a group
	// key. Its nodes are stamped Detail when the tree is assembled: they are rows, and only the node
	// knows which of the two a visit is. (The gate guarantees there is an identity to group by.)
	int detailLevel = -1;
	for (size_t i = 0; i < levels.size(); ++i)
		if (levels[i].m_fields.empty()) {
			levels[i]   = PhantomLevel(spec);
			detailLevel = static_cast<int>(i);
			ibJournalInfo(ibT("query.road"), ibT("SERVER: detail records lowered to the phantom level (%u identity fields)"),
			              static_cast<unsigned>(levels[i].m_fields.size()));
		}
	// ⭐ …AND WHAT A LEVEL'S KEY FIXES BESIDE IT (ibTotalLevel::m_carried) is grouped by in the key's element: the groups
	// are the same, and the heading reads it back as it reads the key — a field of its element.
	for (ibTotalLevel& level : levels)
		for (const std::shared_ptr<const ibBackendQueryColumn>& carried : level.m_carried)
			level.m_fields.push_back(ibTotalField{ carried, ibDimensionKind::Elements });

	std::vector<LevelPlan>       levelPlans;
	std::vector<ibQueryProjItem> projection;
	std::vector<ibQueryExprPtr>  groupKeys;
	std::vector<ibString>        groupingAliases;
	int li = 0;
	for (const ibTotalLevel& level : levels) {
		const ibString grpalias = ibString::Format(ibT("grp%d"), li);
		LevelPlan                   plan;
		std::vector<ibQueryExprPtr> element;      // every field of this level, in order
		ibQueryExprPtr              firstField;   // GROUPING is asked of ONE of them — they share the flag

		int fi = 0;
		for (const ibTotalField& field : level.m_fields) {
			// ⭐ TWO COLUMNS, ONE FIELD. A dot-walked dimension groups by a SYNTHETIC column — the id
			// the tree keys on, and the one the reader asks `GetValue(col)` for — while the SQL has to
			// name the JOINED LEAF, which is where the value physically lives. For a plain field the
			// two are the same column and nothing below notices the difference.
			std::shared_ptr<const ibBackendQueryColumn> g  = field.SqlCol();   // what the STATEMENT names
			const RollupGroupKey        ki = keyInfo(g);
			auto fieldCol = [&](const ibString& f) { return ki.qualifier.empty() ? ibCol(f) : ibCol(ki.qualifier, f); };

			if (ki.scalar) {
				const ibString       galias = ibString::Format(ibT("g%d_%d"), li, fi);
				// ⭐ BY PERIODS — the key is the START OF THE PERIOD containing the value, so the
				// element grouped by and the field projected are both the truncation. The dialect
				// spells PeriodTrunc its own way, and `ibDateTime::BeginOfPeriod` is the RAM twin of the
				// very same definition — which is what lets a row land in the same bucket whichever
				// road read it.
				auto keyExpr = [&](void) {
					const ibQueryExprPtr raw = colExpr(g, ibValueTypes::TYPE_EMPTY);
					return field.ByPeriods() ? ibPeriodTrunc(raw, field.m_periods->m_unit) : raw;
				};
				const ibQueryExprPtr gexpr  = keyExpr();
				if (!firstField) firstField = keyExpr();
				element.push_back(gexpr);
				projection.push_back(ibQueryProjItem{ gexpr, galias });
				if (plan.firstAlias.IsEmpty()) plan.firstAlias = galias;
				plan.fields.push_back({ g, true, galias, ki.meta, ibString(), { gexpr } });
			}
			else {
				// REFERENCE / variant field: its FULL SPREAD joins this level's element, projected under a
				// prefix and reassembled on read (ibColumnCodec::ReadValue) — merged across the kinds when the
				// walk went through a reference of several (the projection's own merge, ki.spread).
				const ibString prefix = ibString::Format(ibT("gcol%d_%d"), li, fi);
				std::vector<ibQueryExprPtr> keys;
				const auto add = [&](const ibQueryExprPtr& fexpr, const ibString& suffix) {
					if (!firstField) firstField = fexpr;
					element.push_back(fexpr);
					keys.push_back(fexpr);
					const ibString falias = prefix + suffix;
					projection.push_back(ibQueryProjItem{ fexpr, falias });
					if (plan.firstAlias.IsEmpty()) plan.firstAlias = falias;
				};
				if (!ki.spread.empty())
					for (const ibRefJoinChain::SpreadField& sf : ki.spread)
						add(sf.m_expr, ibFieldSuffix(sf.m_role));
				else {
					// Each field under its ROLE's suffix — what the column's read puts after the prefix. Cut off the
					// field's name, it was the tail past the column's own name, and a field the column lies in that is
					// another's (a journal's document type, in the reference's type field) has no such tail.
					for (const ibColumnSlot& slot : DescribeColumnLayout(*g))
						add(fieldCol(slot.m_name), ibFieldSuffix(slot.m_role));
				}
				ibString refAlias;
				for (const ibColumnSlot& slot : DescribeColumnLayout(*g))
					if (slot.m_role == ibColumnRole::ReferenceId)
						refAlias = prefix + ibFieldSuffix(slot.m_role);
				plan.fields.push_back({ g, false, prefix, ki.meta, refAlias, std::move(keys) });
			}
			++fi;
		}

		// One field, scalar: the bare expression (the shape that was always rendered). Anything else is
		// a composite element — an empty-name Func renders as "(f0, f1, …)". A plain GROUP BY takes the
		// fields one by one: it has no elements to keep together, and not every engine reads that spelling.
		if (!rollup)                  groupKeys.insert(groupKeys.end(), element.begin(), element.end());
		else if (element.size() == 1) groupKeys.push_back(element.front());
		else                          groupKeys.push_back(ibFunc(ibT(""), std::move(element)));

		// ⭐ THE LEVEL FLAG, ONLY WHERE THE ENGINE HAS THE FUNCTION. Without GROUPING the same fact is
		// read off the keys themselves (the row comes back NULL in the level the fold rolled away), so
		// projecting a call the engine does not know would fail the whole statement for a label.
		if (hasGrouping)
			projection.push_back(ibQueryProjItem{ ibFunc(ibT("GROUPING"), { firstField }), grpalias });
		groupingAliases.push_back(grpalias);
		plan.firstExpr = firstField;
		levelPlans.push_back(std::move(plan));
		++li;
	}
	const std::vector<ibDataQueryBuilder::AggregateItem>& aggregates = RollupAggregatesOf(spec);
	std::map<ibString, ibQueryExprPtr> folds;   // each aggregate's call, by the name it is published under
	for (size_t ai = 0; ai < aggregates.size(); ++ai) {
		const ibDataQueryBuilder::AggregateItem& a = aggregates[ai];
		// Over rows already folded by a hop (FoldSingleSource) the parts add up: a sum of sums, a minimum of minima — and
		// a count of counts is their SUM.
		if (ai < partials.size()) {
			const ibString fn = a.m_fn == ibDataQueryBuilder::AggregateFn::Count ? ibString(ibT("SUM")) : AggregateFnName(a.m_fn);
			const ibQueryExprPtr fold = ibFunc(fn, { partials[ai] });
			projection.push_back(ibQueryProjItem{ fold, ibSqlAliasOf(a.m_alias) });
			folds[a.m_alias] = fold;
			continue;
		}
		std::vector<ibQueryExprPtr> args;
		args.push_back(a.m_col != nullptr ? colExpr(a.m_col, ibValueTypes::TYPE_NUMBER) : ibCol(ibT("*")));
		const ibQueryExprPtr fold = ibFunc(AggregateFnName(a.m_fn), std::move(args), a.m_distinct);
		projection.push_back(ibQueryProjItem{ fold, ibSqlAliasOf(a.m_alias) });
		folds[a.m_alias] = fold;
	}

	// HAVING — WHERE's tree over the groups: a fold in it is the call projected above under its name (the gate let in
	// only a HAVING over these: TotalsShapeFoldable).
	ibQueryExprPtr having;
	if (spec.m_having) {
		const ibAggregateOutputsScope armed(&folds);
		having = ibMetaIRBuilder::BuildPredicateExpr(spec.m_queryable, spec.m_having, mainQual);
	}

	// THE ORDER IS THE QUERY'S, and it is stated ONCE — where the composition states it. The fold does
	// not decide anything about order and does not derive a second one from the levels: it carries
	// what it was handed (empty = the query asked for no order, and then neither does the fold).
	//
	// ⭐⭐ WHAT IT DOES ASK FOR IS PARENTS BEFORE CHILDREN — which is not an order over the DATA but
	// over the LEVELS, and the difference is why it can be said here without contradicting the line
	// above. A ROLLUP result is levels interleaved: the grand total, the subtotals, the leaves, in
	// whatever order the engine happened to emit them. The tree needs each node's parent to exist by
	// the time the node arrives, and that used to be arranged by BUFFERING EVERY FOLDED ROW and
	// stable_sorting it by level here — the one place a server-side fold still held its whole answer.
	//
	// Said as a sort key, it costs nothing and the buffer goes away: a level the rollup folded away
	// comes back NULL in its own key, so `CASE WHEN <key> IS NULL THEN 0 ELSE 1 END` ascending puts
	// every folded level ahead of the level below it. It is the SAME fact the row reader below uses
	// to work out a row's level, and it is spelled without GROUPING() so that an engine which folds
	// but has no GROUPING() gets the same guarantee. The query's own keys follow, deciding the order
	// WITHIN a level exactly as before.
	std::vector<ibQuerySortKey> parentsFirst;
	// ONE LEVEL, A KEY'S TARGET LOOKED UP OVER THE GROUPS (GroupOrderWalk::target): the fold becomes `q_groups`, each
	// target joins it on the key's id, and whatever else the order says over the groups — a key, a MIN — is written
	// inside under a name of its own (`q_order<n>`) and read outside by it, since outside there are no rows to take a MIN of.
	// ⭐ …AND A PAGE IS READ THAT WAY ROUND TOO: cut outside, past the anchor group's keys — the group folded beside the
	// page as its groups are (`q_anchor`), each key read off it under the same name, a target looked up for it as well
	// (`anchorAlias`). `anchorKeys` keeps step with the order's keys.
	struct GroupLookup { std::shared_ptr<const ibBackendQueryable> target; ibString alias; ibString keyRef; ibString anchorAlias; };
	const ibString               groups = ibT("q_groups");
	const ibString               anchorGroup = ibT("q_anchor");
	std::vector<GroupLookup>     lookups;
	std::vector<ibQueryProjItem> orderedInside;
	std::vector<ibQueryExprPtr>  anchorKeys;
	const bool overGroups = paging || (!rollup && std::any_of(sortWalks.begin(), sortWalks.end(),
		[](const GroupOrderWalk& w) { return w.target != nullptr; }));
	const auto overFolded = [&](ibQueryExprPtr e) -> ibQueryExprPtr {
		if (!overGroups)
			return e;
		const ibString alias = ibString::Format(ibT("q_order%u"), static_cast<unsigned>(orderedInside.size()));
		orderedInside.push_back(ibQueryProjItem{ std::move(e), alias });
		anchorKeys.push_back(ibCol(anchorGroup, alias));
		return ibCol(groups, alias);
	};
	if (rollup) {
		for (const LevelPlan& plan : levelPlans)
			if (plan.firstExpr)
				parentsFirst.push_back(ibQuerySortKey{
					ibCase({ { ibIsNull(plan.firstExpr), ibConst(ibValue(ibNumber(0L))) } }, ibConst(ibValue(ibNumber(1L)))),
					ibQuerySortDir::Asc });
		for (ibQuerySortKey& key : orderKeys)
			parentsFirst.push_back(std::move(key));
	}
	else {
		// ⭐ THE GROUPS ARE ORDERED HERE (the gate's note, TotalsShapeFoldable) — the bottom ones, which are all this
		// statement returns; the ones above are made as they are first met (the read below), so they follow. By a
		// level's key a sort names, by what a walk on from a level's key reaches (`sortWalks`, one value per group, so
		// MIN is that value — looked up over the groups by the key of the level it goes on from), by an ordinary
		// field's first (MIN) or last (MAX) value — the order the groups are met in when the rows are read sorted by
		// it, which is what the RAM fold shows — and by the keys last, level by level, for the groups that tie and for
		// a read that named no order at all, unless a sort has named that key already. A level of several fields is sorted
		// field by field: named by its first one, all of them were its order, and a report by (Item, Variant) gave an item's
		// variants in the order of their identifiers (2026-12-27).
		std::vector<const FieldPlan*> named;
		for (size_t k = 0; k < spec.m_sorts.size(); ++k) {
			const ibQuerySortItem& s   = spec.m_sorts[k];
			const ibQuerySortDir   dir = s.m_ascending ? ibQuerySortDir::Asc : ibQuerySortDir::Desc;
			const ibString         fn  = s.m_ascending ? ibT("MIN") : ibT("MAX");
			const auto level = std::find_if(levels.begin(), levels.end(),
				[&](const ibTotalLevel& l) { return LevelKeySortedBy(l, s) >= 0; });
			if (level != levels.end()) {
				const FieldPlan& field = levelPlans[static_cast<size_t>(level - levels.begin())].fields[static_cast<size_t>(LevelKeySortedBy(*level, s))];
				for (const ibQueryExprPtr& key : field.keys)
					parentsFirst.push_back(ibQuerySortKey{ overFolded(key), dir });
				named.push_back(&field);
				continue;
			}
			const GroupOrderWalk* walk = k < sortWalks.size() ? &sortWalks[k] : nullptr;
			if (walk != nullptr && walk->target != nullptr) {
				const auto walkedFrom = std::find_if(levels.begin(), levels.end(),
					[&](const ibTotalLevel& level) { return LevelKeyWalkedOnFrom(level, s) >= 0; });
				const LevelPlan* const onFrom = walkedFrom != levels.end()
					? &levelPlans[static_cast<size_t>(walkedFrom - levels.begin())] : nullptr;
				const ibString keyRef = onFrom != nullptr && walk->keyField < onFrom->fields.size()
					? onFrom->fields[walk->keyField].refAlias : ibString();
				if (keyRef.IsEmpty())
					throw std::logic_error("RunRollupTotals: a level key looked up over the groups wrote no reference id");
				const ibString alias = ibString::Format(ibT("gl%u"), static_cast<unsigned>(k));
				const ibString anchorAlias = ibString::Format(ibT("al%u"), static_cast<unsigned>(k));
				lookups.push_back(GroupLookup{ walk->target, alias, keyRef, anchorAlias });
				for (ibQueryExprPtr& field : SortFieldsOf(walk->column, alias))
					parentsFirst.push_back(ibQuerySortKey{ std::move(field), dir });
				for (ibQueryExprPtr& field : SortFieldsOf(walk->column, anchorAlias))
					anchorKeys.push_back(std::move(field));
				continue;
			}
			if (walk != nullptr && !walk->walked.empty()) {
				for (const ibQueryExprPtr& field : walk->walked)
					parentsFirst.push_back(ibQuerySortKey{ overFolded(ibFunc(fn, { field })), dir });
				continue;
			}
			if (s.m_expr == nullptr && s.m_path.empty() && s.m_col != nullptr)
				parentsFirst.push_back(ibQuerySortKey{ overFolded(ibFunc(fn, { colExpr(s.m_col, ibValueTypes::TYPE_EMPTY) })), dir });
		}
		for (const LevelPlan& plan : levelPlans)
			for (const FieldPlan& field : plan.fields)
				if (std::find(named.begin(), named.end(), &field) == named.end())
					for (const ibQueryExprPtr& key : field.keys)
						parentsFirst.push_back(ibQuerySortKey{ overFolded(key), ibQuerySortDir::Asc });
		projection.insert(projection.end(), orderedInside.begin(), orderedInside.end());
	}

	// The anchor group folded as the page's groups are — its rows only, so it is the one group.
	const ibQueryRelPtr anchorFolded = paging && anchorRows != nullptr
		? ibAggregate(anchorRows, projection, groupKeys, having, false) : nullptr;
	ibQueryRelPtr folded = ibAggregate(from, std::move(projection), std::move(groupKeys), having, rollup);
	if (overGroups) {
		ibQueryRelPtr over = ibSubquery(folded, groups);
		for (const GroupLookup& l : lookups)
			over = ibJoin(over, ibScan(l.target->GetQueryTableName(), l.alias),
				SelfReferenceMatch(l.target, l.alias, ibCol(groups, l.keyRef)), ibQueryJoinType::Left);
		// ⭐ PAST THE ANCHOR GROUP: it stands beside every group, joined on its own key compared with itself — true
		// whenever it is there (a join on constants alone is a statement Firebird cannot type). A group gone since the
		// page before is not there, and the level is read from its top, as a detail page whose anchor is gone is.
		if (anchorFolded != nullptr) {
			const ibQueryExprPtr anchorKey = ibCol(anchorGroup, levelPlans.front().firstAlias);
			over = ibJoin(over, ibSubquery(anchorFolded, anchorGroup), ibBinOp(ibQueryBinOp::Eq, anchorKey, anchorKey),
				ibQueryJoinType::Left);
			for (const GroupLookup& l : lookups)
				over = ibJoin(over, ibScan(l.target->GetQueryTableName(), l.anchorAlias),
					SelfReferenceMatch(l.target, l.anchorAlias, ibCol(anchorGroup, l.keyRef)), ibQueryJoinType::Left);
			over = ibFilter(over, OrFold(ibIsNull(anchorKey),
				ibMetaIRBuilder::BuildAnchorPredicate(parentsFirst, anchorKeys, page.m_direction)));
		}
		folded = ibProject(over, { ibQueryProjItem{ ibCol(groups, ibT("*")), ibString() } });
	}
	if (!parentsFirst.empty()) {
		// …a page read backwards is the same order walked from its other end (the cut above is said in the order as asked).
		if (paging && page.m_reverseSort)
			for (ibQuerySortKey& key : parentsFirst)
				key.m_dir = key.m_dir == ibQuerySortDir::Asc ? ibQuerySortDir::Desc : ibQuerySortDir::Asc;
		folded = ibSort(folded, std::move(parentsFirst));
	}
	if (paging)
		folded = ibLimit(folded, page.m_count);
	// What the level is read by: the fold, or — a page of groups by a reference — its reads in turn (PageOfTarget).
	const std::vector<std::function<ibQueryRelPtr(int)>> reads = ofTarget.has_value()
		? PageOfTarget(spec, *ofTarget, levelPlans.front().fields.front().tag, page)
		: std::vector<std::function<ibQueryRelPtr(int)>>{ [folded](int) { return folded; } };

	// Assemble the tree AS THE ROWS ARRIVE. Columns = group cols + aggregates IN-PLACE in their own
	// source columns.
	ibSelectorTree tree;
	for (const ibTotalLevel& level : levels)
		for (const ibTotalField& field : level.m_fields)
			if (field.m_col != nullptr)
				tree.AddColumn(field.m_col->GetColumnId(), field.m_col->GetName(), field.m_col->GetTypeDesc());
	for (const ibDataQueryBuilder::AggregateItem& a : aggregates)
		if (a.m_col != nullptr) tree.AddColumn(a.m_col->GetColumnId(), a.m_col->GetName(), a.m_col->GetTypeDesc());
	ibProvider::AddSyntheticAggColumns(tree, aggregates);

	// KEYED BY THE VALUES, NOT BY A STRING BUILT FROM THEM.
	//
	// This used to fold each level through GetHashKey() and glue the results with \x1f: per row, per
	// level, a text conversion (a number goes through ToString, a reference through
	// wxString::Format) plus the concatenation — and twice over, since the parent key is the same
	// prefix built again. The std::map then compared those strings character by character.
	//
	// A group key IS a sequence of values, so it is one here: ibValueSeqHash / ibValueSeqEqual
	// (value.h) hash and compare the values themselves, the same policy the LINQ join and group-by
	// indexes use. The parent key stops being a second string and becomes the prefix it always was —
	// the key minus its last element.
	//
	// ⭐ A LEVEL CONTRIBUTES AS MANY VALUES AS IT HAS FIELDS, so the parent key is the key minus the
	// LAST LEVEL, not minus one value. With a tuple level, "minus one" would have pointed at a key
	// that belongs to nobody, and every node under it would have been re-parented onto the root.
	//
	// ⭐ …AND ONLY GROUPS GO IN IT. The map is what the fold holds, so what it holds is a function of
	// the GROUPS. A ROLLUP's row at the deepest level is nobody's parent — with the phantom level below
	// the dimensions those rows ARE the detail records, and keeping them here would put the whole detail
	// back in memory to answer a question nobody asks. A plain GROUP BY's bottom rows are groups (its gate
	// lets no level of records in), and a group met again is found here.
	std::unordered_map<std::vector<ibValue>, ibSelectorTree::Node*,
	                   ibValueSeqHash, ibValueSeqEqual> nodes;
	nodes[std::vector<ibValue>()] = &tree.Root();

	// Read every ROLLUP row: the values of each LEVEL's fields, its aggregate values, and its LEVEL
	// depth (= count of GROUPING=0 elements — for ROLLUP they are always a prefix). The server was
	// asked for parents-before-children (see the sort keys above), so a row's parent is always
	// already in the map by the time the row is read.
	struct RRow { std::vector<std::vector<ibValue>> levelValues; std::vector<ibValue> aggs; int level; };
	// A node holds the keys of every level down to its own.
	const auto keysInto = [&levels](ibSelectorTree::Node& node, const RRow& rr, size_t depth) {
		for (size_t i = 0; i < depth && i < levels.size(); ++i)
			for (size_t f = 0; f < levels[i].m_fields.size() && f < rr.levelValues[i].size(); ++f)
				if (std::shared_ptr<const ibBackendQueryColumn> gc = levels[i].m_fields[f].m_col)
					node.m_values[gc->GetColumnId()] = rr.levelValues[i][f];
	};
	// A plain GROUP BY returns only the bottom groups: the ones above and the grand total are what they add up to (the
	// gate let in only figures that do — CanFoldGroupByTotals), added up as the rows go by.
	struct AddedUp { std::vector<ibValue> values; std::vector<bool> seen; };
	std::unordered_map<ibSelectorTree::Node*, AddedUp> above;
	const auto addedUpOf = [&](ibSelectorTree::Node* node) -> AddedUp& {
		AddedUp& sums = above[node];
		if (sums.seen.empty()) {
			sums.values.resize(aggregates.size());
			sums.seen.assign(aggregates.size(), false);
		}
		return sums;
	};
	// The figures' names as the statement spells them, once and not a row: a hash and a format string each.
	std::vector<ibString> aggAliases;
	aggAliases.reserve(aggregates.size());
	for (const ibDataQueryBuilder::AggregateItem& a : aggregates)
		aggAliases.push_back(ibSqlAliasOf(a.m_alias));
	const auto take = [&](ibQueryResult& cursor) {
		RRow rr; rr.level = 0;
		for (size_t i = 0; i < levelPlans.size(); ++i) {
			std::vector<ibValue> values;
			for (const FieldPlan& fp : levelPlans[i].fields) {
				ibValue v;
				if (fp.scalar) v = ReadScalarByAlias(fp.col, fp.tag, fp.meta, cursor);
				else           fp.col->ReadValue(fp.tag, fp.meta, v, cursor);   // reference / variant reassembly
				values.push_back(v);
			}
			rr.levelValues.push_back(std::move(values));

			// ⭐ IS THIS ROW AT THIS LEVEL — asked of GROUPING where the engine has it, and of the KEY
			// ITSELF where it does not. A level the fold rolled away comes back SQL NULL in its own
			// columns, and in this storage that is unambiguous: attributes hold typed empties and
			// never SQL NULL, so a NULL here cannot have come from the data. Read as an ibValue,
			// which carries TYPE_NULL from the driver — the codec would have turned it into a typed
			// empty and lost exactly the distinction being made.
			const bool atThisLevel = !rollup || (hasGrouping
				? (cursor.GetResultInt(groupingAliases[i]) == 0)
				: !cursor.GetValue(levelPlans[i].firstAlias).IsNull());
			if (atThisLevel) ++rr.level;
		}
		for (size_t i = 0; i < aggregates.size(); ++i) {
			using Fn = ibDataQueryBuilder::AggregateFn;
			const ibDataQueryBuilder::AggregateItem& a = aggregates[i];
			const ibString& aggAlias = aggAliases[i];   // …off the cursor by what was written
			ibValue av;
			if (a.m_fn == Fn::Min || a.m_fn == Fn::Max)
				av = ReadScalarByAlias(a.m_col, aggAlias, spec.m_queryable->GetMetaData(), cursor);
			else if (a.m_fn == Fn::Avg && cursor.IsResultNull(aggAlias))
				av.SetType(ibValueTypes::TYPE_NULL);   // an average of nothing — see the note in the aggregate read
			else
				av = ibValue(cursor.GetResultNumber(aggAlias));
			rr.aggs.push_back(av);
		}

		// --- this row becomes its node, here, while the cursor stands on it ---------------------
		const size_t level = static_cast<size_t>(rr.level);
		std::vector<ibValue> key;
		for (size_t i = 0; i < level && i < rr.levelValues.size(); ++i)
			key.insert(key.end(), rr.levelValues[i].begin(), rr.levelValues[i].end());

		ibSelectorTree::Node* node = nullptr;
		bool met = false;                          // a plain GROUP BY: this row's group was met before (see below)
		std::vector<ibSelectorTree::Node*> over;   // a plain GROUP BY: the nodes this row adds up into, the root first
		if (rr.level == 0) {
			node = &tree.Root();          // grand total
		}
		else {
			ibSelectorTree::Node* parent = &tree.Root();
			if (rollup) {
				const size_t lastLevelWidth = rr.levelValues[level - 1].size();
				const std::vector<ibValue> parentKey(key.begin(), key.end() - static_cast<long>(lastLevelWidth));
				const auto pit = nodes.find(parentKey);
				if (pit != nodes.end())
					parent = pit->second;
			}
			else {
				// ⭐ …AND A PLAIN GROUP BY RETURNS ONLY THE BOTTOM GROUPS: the ones above are made here, as they are
				// first met — in the order the bottom was sorted by, which is the order the RAM fold meets them in.
				// (What a page's groups add up to is no figure of the level: a page leaves the grand total unsaid.)
				if (!paging)
					over.push_back(parent);
				std::vector<ibValue> prefix;
				for (size_t i = 0; i + 1 < level; ++i) {
					prefix.insert(prefix.end(), rr.levelValues[i].begin(), rr.levelValues[i].end());
					const auto [at, made] = nodes.try_emplace(prefix, nullptr);
					if (made) {
						at->second = parent->AddChild(static_cast<int>(i + 1));
						keysInto(*at->second, rr, i + 1);
					}
					parent = at->second;
					over.push_back(parent);
				}
			}
			// ⭐ …AND THE BOTTOM GROUP OF A PLAIN GROUP BY IS KEYED AS THE ONES ABOVE IT — by what its fields read, as
			// the RAM fold keys every level (ibLevelKey). Two of the statement's groups whose keys read as one value
			// are one heading, and the second adds its figures up into it (the gate let in only figures that do). A
			// level asked alone — a list drilling down — is all bottom: one value spelled two ways in the rows was two
			// headings, each holding the rows of both, while a report over the same rows printed one (2026-11-18). A
			// ROLLUP's headings are the server's own, with figures that may not add up (an average): there a value
			// is one group because it has one spelling in a row (ClearRows, structureBatch.cpp).
			if (!rollup) {
				const auto [at, made] = nodes.try_emplace(key, nullptr);
				if (made)
					at->second = parent->AddChild(rr.level);
				node = at->second;
				met  = !made;
			}
			else
				node = parent->AddChild(rr.level);
			// A ROW OR A HEADING — said by the node, because only the node knows. The phantom level's
			// nodes are the detail records the composition asked for.
			if (detailLevel >= 0 && rr.level == detailLevel + 1)
				node->m_kind = ibSelectorNodeKind::Detail;
			if (!met)
				keysInto(*node, rr, level);
			// Only a node that can still have children is worth remembering — see the map's note.
			if (rollup && level < levels.size())
				nodes[std::move(key)] = node;
		}
		for (ibSelectorTree::Node* up : over) {
			AddedUp& sums = addedUpOf(up);
			for (size_t i = 0; i < rr.aggs.size() && i < aggregates.size(); ++i) {
				if (rr.aggs[i].IsNull())
					continue;
				if (!sums.seen[i]) { sums.values[i] = rr.aggs[i]; sums.seen[i] = true; }
				else                 AddUp(aggregates[i].m_fn, sums.values[i], rr.aggs[i]);
			}
		}
		for (size_t i = 0; i < rr.aggs.size() && i < aggregates.size(); ++i) {
			const ibQueryId slot = ibProvider::AggSlotId(aggregates, i);
			// ⚠ AND NOTHING IS ROLLED OVER A DETAIL ROW THAT ALREADY HOLDS ITS VALUE. The figure
			// column carries two things — the subtotal at a heading, the row's own value on a row —
			// and on the phantom level the row's value is right there, read as part of its identity.
			// Overwriting it with the aggregate OF THAT ONE ROW is invisible for SUM (a sum of one
			// row is the row) and wrong for every other function: COUNT(Number) would print a 1
			// where the document's number belongs. Same rule the RAM fold states, same reason.
			if (node->m_kind == ibSelectorNodeKind::Detail && node->m_values.find(slot) != node->m_values.end())
				continue;
			ibValue& figure = node->m_values[slot];
			if (!met || figure.IsNull())
				figure = rr.aggs[i];
			else if (!rr.aggs[i].IsNull())
				AddUp(aggregates[i].m_fn, figure, rr.aggs[i]);      // …a group met again adds up, as the ones above do
		}
	};
	int taken = 0;
	for (const std::function<ibQueryRelPtr(int)>& read : reads) {
		if (paging && taken >= page.m_count)
			break;
		ibQueryIR ir(read(page.m_count - taken));
		// ⭐ …AND WHATEVER THIS STATEMENT DECLARED COMES WITH IT. The fold assembles its own IR out of the
		// spec rather than going through BuildPageIR, so the `WITH` list had nobody to attach it: a source
		// that is a DECLARED name (ibCteQueryable — an author's query the server reads itself) rendered as
		// a bare `FROM q_sub0` and the engine answered "table unknown". The FROM and the declaration are
		// one statement; whichever door writes the first writes the second.
		ibDbTableProvider::AttachNamedQueries(spec, ir);
		ibDatabaseQueryBuilder qb(spec.m_holder);
		ibQueryResult cursor = qb.ExecuteIR(ir);
		for (; cursor.Next(); ++taken)
			take(cursor);
	}
	// What a plain GROUP BY's groups add up to — the ones above and the grand total, added up above, the grand total
	// said even over no groups: a sum or a count of none is a zero, as it is on every other road (a minimum of
	// nothing stays unsaid). Not of a page (above).
	if (!rollup) {
		if (!paging)
			addedUpOf(&tree.Root());
		for (const auto& [up, sums] : above)
			for (size_t i = 0; i < aggregates.size(); ++i) {
				using Fn = ibDataQueryBuilder::AggregateFn;
				const ibQueryId slot = ibProvider::AggSlotId(aggregates, i);
				if (sums.seen[i])
					up->m_values[slot] = sums.values[i];
				else if (aggregates[i].m_fn == Fn::Sum || aggregates[i].m_fn == Fn::Count)
					up->m_values[slot] = ibValue(ibNumber(0L));
			}
	}
	MarkRollupFolders(tree.Root());
	// …AND THE PERIODS THE SERVER HAD NOTHING TO REPORT FOR. A `GROUP BY` returns the periods that
	// have rows; the quiet month is missing by construction, on this road exactly as on the RAM one.
	// One statement of what padding means, applied to whichever tree came out.
	ibQueryComposer::FinishLevels(tree, levels, aggregates);
	return tree;
}

// ⭐⭐ ONE LEVEL BY A FIELD BEHIND A REFERENCE IS FOLDED BY THE REFERENCE FIRST. `Recorder.Warehouse` over a register
// joined every movement to its document to read the key — 900 000 rows, two joins each, 3.7 s (2026-10-05) — while the
// documents are a few dozen. Grouped by the reference itself (the source's own fields, no join) the rows come down to
// one per document, the walk joins THOSE, and the level is folded over them: the parts add up (RunRollupTotals'
// `partials`). The hop it folds by, or null: taken when the one level's one field is a walk of one hop, every aggregate
// is read off the source's own column (a sum, a count, a minimum, a maximum — the one-level gate lets in no other),
// nothing is asked of the groups (HAVING), no flat key says otherwise, and each plain sort names its column once.
static std::shared_ptr<const ibBackendQueryColumn> HopToFoldFirst(const ibDataQuerySpec& spec)
{
	const std::vector<ibTotalLevel> levels = RollupLevelsOf(spec);
	// (A level that carries what its key fixes reads it off the source's rows, which a fold by the hop does not keep.)
	if (levels.size() != 1 || levels.front().m_fields.size() != 1 || !levels.front().m_carried.empty())
		return nullptr;
	const ibTotalField& field = levels.front().m_fields.front();
	if (field.m_path.size() != 2 || field.m_path.front() == nullptr || field.ByPeriods())
		return nullptr;
	if (spec.m_having != nullptr)
		return nullptr;
	using Fn = ibDataQueryBuilder::AggregateFn;
	for (const ibDataQueryBuilder::AggregateItem& a : RollupAggregatesOf(spec))
		if (!a.m_path.empty() || a.m_distinct
		    || (a.m_fn != Fn::Sum && a.m_fn != Fn::Count && a.m_fn != Fn::Min && a.m_fn != Fn::Max))
			return nullptr;
	for (size_t i = 0; i < spec.m_groupBy.size(); ++i)
		if (i >= spec.m_groupPaths.size() || spec.m_groupPaths[i] != field.m_path)
			return nullptr;
	if (!spec.m_sorts.empty()) {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> sorted;
		for (const ibQuerySortItem& s : spec.m_sorts) {
			if (s.m_expr != nullptr || !s.m_path.empty() || s.m_col == nullptr || LevelKeySortedBy(levels.front(), s) >= 0)
				continue;
			if (std::find(sorted.begin(), sorted.end(), s.m_col) != sorted.end())
				return nullptr;
			sorted.push_back(s.m_col);
		}
	}
	return field.m_path.front();
}

// Single-source fold on the server — SELECT … GROUP BY [ROLLUP] over ONE source; `rollup` false = the plain GROUP BY
// over the levels' fields (ibDbTableProvider::CanFoldGroupByTotals), which reads `page` of one level's groups where it
// can (`paged`).
static ibSelectorTree FoldSingleSource(const ibDataQuerySpec& spec, bool rollup, const ibReadPageRequest& page, bool& paged)
	{
		paged = false;
		std::shared_ptr<const ibBackendQueryable> q = spec.m_queryable;
		const ibString mainTable = q->GetQueryTableName();

		// ONE LEVEL BY A FIELD BEHIND A REFERENCE (HopToFoldFirst): the source folded by the reference first, filtered
		// inside, under a name of its own — its rows one per referenced object, its columns the reference's own fields
		// (under their own names, so the walk reads them as it would the source's), each aggregate's part and each plain
		// sort's. The chain below walks it like any root (BuildPageIR's windowed root is the same move).
		std::shared_ptr<const ibBackendQueryColumn> hop = rollup ? nullptr : HopToFoldFirst(spec);
		const ibString rootTable = hop != nullptr ? ibString(ibT("q_hops")) : mainTable;
		const ibQueryExprPtr where = ibMetaIRBuilder::BuildWhere(q, spec.m_conditions, spec.m_predicate);

		// ⭐ A FIGURE OVER A PROJECTION READS IT OFF THE SOURCE'S ROW, written out under the source's own name with each
		// projection a figure folds beside it and the filter inside — BuildPageIR's windowed root, and the name keeps every
		// column, join and key below qualified as it was. Folded over the bare source, the handle (SelectExprOf) named a
		// column the source does not have: "Column unknown OUT_C3CC2289" for `100 * SUM(GrossProfit) / SUM(Amount)` beside
		// `SUM(Amount)`, by GROUP BY on Firebird (2026-11-05). The gate lets through only what that row answers alone.
		ibQueryRelPtr projectedRows;
		{
			std::vector<ibQueryProjItem>             row{ ibQueryProjItem{ ibCol(mainTable, ibT("*")), ibString() } };
			std::vector<std::shared_ptr<const ibBackendQueryColumn>> handles;
			for (const ibDataQueryBuilder::AggregateItem& a : RollupAggregatesOf(spec))
				if (const ibQueryColumnSelect* projected = SelectExprOf(spec, a.m_col))
					if (std::find(handles.begin(), handles.end(), a.m_col) == handles.end()) {
						handles.push_back(a.m_col);
						row.push_back(ibQueryProjItem{ ibMetaIRBuilder::BuildColumnExpr(q, projected->m_expr, mainTable),
							a.m_col->GetPhysicalName() });
					}
			if (!handles.empty()) {
				ibQueryRelPtr source = SourceRelationOf(q, mainTable);
				if (where) source = ibFilter(source, where);
				projectedRows = ibSubquery(ibProject(source, std::move(row)), mainTable);
			}
		}

		std::vector<ibQueryExprPtr> partials;                         // each aggregate's part, as the level adds it up
		std::map<std::shared_ptr<const ibBackendQueryColumn>, ibString> sortParts;   // a plain sort's column -> its part's name
		ibQueryRelPtr hopsRelation;
		if (hop != nullptr) {
			std::vector<ibQueryProjItem> inner;
			std::vector<ibQueryExprPtr>  byHop;
			for (const ibString& field : ColumnFieldNames(*hop)) {
				inner.push_back(ibQueryProjItem{ ibCol(field), field });
				byHop.push_back(ibCol(field));
			}
			const std::vector<ibDataQueryBuilder::AggregateItem>& aggregates = RollupAggregatesOf(spec);
			for (size_t i = 0; i < aggregates.size(); ++i) {
				const ibDataQueryBuilder::AggregateItem& a = aggregates[i];
				const ibString part = ibString::Format(ibT("q_part%u"), static_cast<unsigned>(i));
				inner.push_back(ibQueryProjItem{ ibFunc(AggregateFnName(a.m_fn),
					{ a.m_col != nullptr ? ibCol(FirstSqlFieldOfColumn(a.m_col, ibValueTypes::TYPE_NUMBER)) : ibCol(ibT("*")) }), part });
				partials.push_back(ibCol(rootTable, part));
			}
			if (!spec.m_sorts.empty()) {
				const std::vector<ibTotalLevel> levels = RollupLevelsOf(spec);
				for (size_t k = 0; k < spec.m_sorts.size(); ++k) {
					const ibQuerySortItem& s = spec.m_sorts[k];
					if (s.m_expr != nullptr || !s.m_path.empty() || s.m_col == nullptr || LevelKeySortedBy(levels.front(), s) >= 0)
						continue;
					const ibString part = ibString::Format(ibT("q_spart%u"), static_cast<unsigned>(k));
					inner.push_back(ibQueryProjItem{ ibFunc(s.m_ascending ? ibT("MIN") : ibT("MAX"),
						{ ibCol(FirstSqlFieldOfColumn(s.m_col)) }), part });
					sortParts[s.m_col] = part;
				}
			}
			ibQueryRelPtr source = projectedRows;
			if (!source) {
				source = SourceRelationOf(q, mainTable);
				if (where) source = ibFilter(source, where);
			}
			hopsRelation = ibSubquery(ibAggregate(source, std::move(inner), std::move(byHop)), rootTable);
			ibJournalInfo(ibT("query.road"), ibT("SERVER: one level folded by '%s' first - the walk joins its groups, not every row"),
				hop->GetName());
		}

		// DOT-WALK group keys / aggregate inputs (Producer.Region) ride a reference JOIN chain, exactly like the
		// non-ROLLUP aggregate: resolve each path to a join alias + its JOINED source (whose leaf-set / metaData
		// drive the leaf's scalar test + a reference leaf's spread reassembly). A plain column keeps the main table.
		ibRefJoinChain chain(q, rootTable, hop != nullptr ? hopsRelation : projectedRows);
		std::map<std::shared_ptr<const ibBackendQueryColumn>, std::pair<ibString, std::shared_ptr<const ibBackendQueryable>>> dw;   // col -> (alias, joined source)
		// …and a walk through a reference of several kinds (`Recorder.Warehouse`) has no one alias: its leaf is the
		// spread merged across the kinds, the one a walked output projects (ibRefJoinChain::MergedSpread).
		std::map<std::shared_ptr<const ibBackendQueryColumn>, std::vector<ibRefJoinChain::SpreadField>> merged;
		bool hasDotWalk = false;
		auto resolveDot = [&](const std::shared_ptr<const ibBackendQueryColumn>& col, const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path) {
			if (col == nullptr || path.empty()) return;
			ibString a; std::shared_ptr<const ibBackendQueryable> tq;
			if (chain.Resolve(path, a, tq) && tq != nullptr) { dw[col] = { a, tq }; hasDotWalk = true; return; }
			std::vector<ibRefJoinChain::SpreadField> spread = chain.MergedSpread(path);   // the gate saw the walk reach (WalkReaches)
			if (!spread.empty()) { merged[col] = std::move(spread); hasDotWalk = true; }
		};
		// The flat group keys and THEIR paths (parallel lists) — the plain GROUP BY road.
		for (size_t i = 0; i < spec.m_groupBy.size(); ++i)
			resolveDot(spec.m_groupBy[i], i < spec.m_groupPaths.size() ? spec.m_groupPaths[i]
			                                                               : std::vector<std::shared_ptr<const ibBackendQueryColumn>>{});
		// …AND THE TOTALS LEVELS' OWN FIELDS, which carry their paths themselves (ibTotalField). A
		// dot-walked DIMENSION rides the very same reference JOIN chain a dot-walked flat key rides —
		// it was refused outright only because nothing walked it through here. Keyed by the LEAF,
		// which is what colExpr / keyInfo will ask about.
		for (const ibTotalLevel& level : RollupLevelsOf(spec))
			for (const ibTotalField& f : level.m_fields)
				resolveDot(f.SqlCol(), f.m_path);
		for (const ibDataQueryBuilder::AggregateItem& a : RollupAggregatesOf(spec))
			resolveDot(a.m_col, a.m_path);

		// A PLAIN GROUP BY: what a sort's walk on from a level's key reaches, to order the groups by (RunRollupTotals,
		// GroupOrderWalk). One step past the key — its target's own field, a kind's order, which every sort by a reference
		// takes first (ibDataQueryBuilder::OrderBy) — is looked up over the groups, on the key they hold: a thousand items,
		// not every register row joined to the catalog (2026-10-05). The bottom groups hold every level's key, so a level
		// above is looked up the same way. A longer walk takes the fields the page read sorts it on (BuildPageIR's path
		// ORDER BY, the same three ways), joined here with the rest of the chain, because the FROM is taken next.
		std::vector<GroupOrderWalk> sortWalks;
		const std::vector<ibTotalLevel> levels = RollupLevelsOf(spec);
		if (!rollup) {
			for (const ibQuerySortItem& s : spec.m_sorts) {
				GroupOrderWalk walk;
				const auto walkedFrom = std::find_if(levels.begin(), levels.end(),
					[&](const ibTotalLevel& level) { return LevelKeyWalkedOnFrom(level, s) >= 0; });
				const int fi = walkedFrom != levels.end() ? LevelKeyWalkedOnFrom(*walkedFrom, s) : -1;
				if (fi >= 0) {
					const ibTotalField& f = walkedFrom->m_fields[static_cast<size_t>(fi)];
					const size_t keyLength = f.m_path.empty() ? 1 : f.m_path.size();
					if (s.m_path.size() == keyLength + 1)
						if (const std::shared_ptr<const ibBackendQueryable> target = LevelKeyTarget(q, f))
							if (std::shared_ptr<const ibBackendQueryColumn> col = target->ResolveColumnByName(s.m_path.back()->GetName()))
								if (!ColumnSortFields(*col).empty())
									walk = GroupOrderWalk{ {}, static_cast<size_t>(fi), target, col };
					if (walk.target == nullptr) {
						ibString a; std::shared_ptr<const ibBackendQueryable> tq;
						if (ibQueryExprPtr e = chain.CompositeScalar(s.m_path)) walk.walked = { e };
						else if (chain.Resolve(s.m_path, a, tq))                walk.walked = SortFieldsOf(s.m_col, a);
						else                                                    walk.walked = chain.CompositeSortFields(s.m_path);
						if (walk.walked.empty())   // the gate asked WalkReaches — a dropped key would mis-order the groups
							throw std::logic_error("FoldSingleSource: a walk the groups are ordered by did not resolve its path");
						hasDotWalk = true;
					}
				}
				sortWalks.push_back(std::move(walk));
			}
		}

		// ⭐ A SOURCE THAT IS NOT A PLAIN TABLE PUTS ITSELF IN THE FROM. `GetSourceRelation(alias)` is
		// the queryable's own answer to "what am I read from" — null for an ordinary table (scan its
		// name), a derived table for the ones that cannot be a view: a register's Balance / Turnover
		// "as of a date" is an aggregate whose date lives in that subquery. The flat read asks it
		// (BuildSourceTree does, with the table name as the alias); this path did not, and built
		// `ibScan(name)` unconditionally — so a totals push-down over such a source rendered
		// `FROM  GROUP BY ROLLUP(…)`, with nothing at all between FROM and GROUP. Firebird said
		// exactly that: "Token unknown - line 1, column 219: GROUP" (2026-08-22, with the road forced
		// open). The engine was right; the statement was ours.
		const bool chained = hasDotWalk || hop != nullptr;   // folded by a hop first, the chain's root IS the FROM
		ibQueryRelPtr from = chain.From();
		if (hop == nullptr && projectedRows == nullptr && where)   // …else its rows were filtered inside
			from = ibFilter(from, where);

		// A plain column qualifies by the main table WHEN joins are present (disambiguation), else UNqualified.
		const ibString mainQual = chained ? rootTable : ibString();
		auto qualOf = [dw, mainQual](const std::shared_ptr<const ibBackendQueryColumn>& c) {
			const auto it = dw.find(c); return it != dw.end() ? it->second.first : mainQual;
		};

		// ⭐ ONE LEVEL A PAGE AT A TIME — a list drilling its level (docs: group-level paging). The anchor group is named by
		// the value of the level's one field, compared over the rows the level is grouped from as a filter compares it (a
		// reference by its fields), where that field stands — the source's own or the table a walk joined. A key merged
		// across the kinds of a reference stands in no one table, and a level by periods is padded with the quiet ones
		// around what it read: both are read whole.
		ibQueryRelPtr anchorRows;
		std::optional<GroupsOfTarget> ofTarget;
		if (!rollup && page.m_count > 0 && levels.size() == 1 && levels.front().m_fields.size() == 1
		    && !levels.front().m_fields.front().ByPeriods()
		    && merged.find(levels.front().m_fields.front().SqlCol()) == merged.end()) {
			paged = true;
			if (page.m_hasAnchor && !page.m_anchorSortValues.empty()) {
				ibQueryCondition atAnchor;
				atAnchor.m_col   = levels.front().m_fields.front().SqlCol();
				atAnchor.m_value = page.m_anchorSortValues.front();
				const auto joined = dw.find(atAnchor.m_col);
				const ibQueryExprPtr isAnchor = joined != dw.end()
					? ibMetaIRBuilder::BuildConditionExpr(joined->second.second, atAnchor, joined->second.first)
					: ibMetaIRBuilder::BuildConditionExpr(q, atAnchor, mainQual);
				// …over the rows `from` reads, filtered as it is filtered (inside, where its rows were folded or projected first).
				anchorRows = ibFilter(chain.From(), hop == nullptr && projectedRows == nullptr ? AndFold(where, isAnchor) : isAnchor);
			}
			ibJournalInfo(ibT("query.road"), ibT("SERVER: a page of %d group(s) of the level, %s"), page.m_count,
				anchorRows != nullptr ? ibT("past the anchor group") : ibT("from its top"));

			// …AND WHERE THE LEVEL SHOWS NOTHING BUT A REFERENCE INTO ONE TABLE, IN THAT TABLE'S ORDER, it is read off it
			// (GroupsOfTarget): no figure to fold, nothing carried beside the key, no condition over the groups, the key a field
			// of the source's own, and every sort the key or a field of what it points to.
			const ibTotalField& field = levels.front().m_fields.front();
			const std::shared_ptr<const ibBackendQueryable> target = field.m_path.empty() && field.m_col != nullptr
				&& levels.front().m_carried.empty() && RollupAggregatesOf(spec).empty() && spec.m_having == nullptr
				&& hop == nullptr && projectedRows == nullptr && !hasDotWalk ? LevelKeyTarget(q, field) : nullptr;
			if (target != nullptr) {
				GroupsOfTarget of;
				of.target  = target;
				of.rows    = chain.From();
				of.where   = where;
				of.key     = field.SqlCol();
				of.keyQual = mainTable;
				const std::shared_ptr<const ibBackendQueryColumn> self = target->GetPrimaryKeyColumns().front();
				bool byTarget = target->GetSourceRelation(ibT("q_row")) == nullptr;   // a table, not a reading of one
				bool toKey = false;   // the key tells every group apart: what is sorted after it orders nothing
				for (size_t k = 0; k < spec.m_sorts.size() && byTarget && !toKey; ++k) {
					const ibQuerySortItem& asked = spec.m_sorts[k];
					ibQuerySortItem by;
					by.m_ascending = asked.m_ascending;
					toKey = LevelKeySortedBy(levels.front(), asked) >= 0;
					by.m_col = toKey ? self : k < sortWalks.size() && sortWalks[k].target == target ? sortWalks[k].column : nullptr;
					byTarget = by.m_col != nullptr;
					of.order.push_back(by);
				}
				if (!toKey) {
					ibQuerySortItem by;
					by.m_col       = self;
					by.m_ascending = true;
					of.order.push_back(by);
				}
				for (const ibColumnSlot& slot : DescribeColumnLayout(*of.key))   // the row says every field a group's key has
					byTarget = byTarget && !FieldInRole(*self, slot.m_role).IsEmpty();
				if (byTarget) {
					ofTarget = std::move(of);
					ibQueryProfiler::AddPlanStep(ibString::Format(_("The groups by %s are read off the table it points into, each asked whether it has rows"),
						field.m_col->GetName()));
				}
			}
		}
		ibSelectorTree level = RunRollupTotals(spec, from,
			[qualOf, merged, sortParts, rootTable](const std::shared_ptr<const ibBackendQueryColumn>& c, ibValueTypes kind) -> ibQueryExprPtr {
				// Folded by a hop first, a plain sort's column is read off its part.
				const auto p = sortParts.find(c);
				if (p != sortParts.end())
					return ibCol(rootTable, p->second);
				// A scalar walked through several kinds: its merged VALUE field, not the type tag its spread opens with.
				const auto m = merged.find(c);
				if (m != merged.end())
					return MergedFieldOf(m->second, c, kind);
				const ibString ql = qualOf(c);
				return ql.empty() ? ibCol(FirstSqlFieldOfColumn(c, kind)) : ibCol(ql, FirstSqlFieldOfColumn(c, kind));
			},
			mainQual,
			[dw, merged, qualOf, q](const std::shared_ptr<const ibBackendQueryColumn>& g) -> RollupGroupKey {
				// scalar key -> one field; a reference / variant key -> its spread (composite ROLLUP element). A
				// dot-walk key qualifies by its join alias + tests scalar / reassembles against the JOINED source;
				// one through several kinds brings its spread merged.
				const auto m = merged.find(g);
				if (m != merged.end()) {
					ColocatedLeaves ls; ls.push_back(q);
					return { g->IsRawColumn() || ScalarReadable(g, ls), ibString(), q->GetMetaData(), m->second };
				}
				const auto it = dw.find(g);
				std::shared_ptr<const ibBackendQueryable> owner = (it != dw.end()) ? it->second.second : q;
				ColocatedLeaves ls; ls.push_back(owner);
				return { g->IsRawColumn() || ScalarReadable(g, ls), qualOf(g), owner->GetMetaData() };
			},
			// ⭐ THE QUERY'S OWN ORDER, HANDED OVER — not a second one derived from the levels. The
			// composition sorts the data the groupings run over and says so ONCE; the fold reflects it.
			// (The RAM fold gets the same thing for free: it groups in first-seen order over that read.)
			// One level orders its groups itself (RunRollupTotals) — a sort over rows says nothing there.
			rollup ? ibMetaIRBuilder::BuildSortKeys(q, spec.m_sorts, /*reverse*/ false, mainQual)
			       : std::vector<ibQuerySortKey>{},
			rollup, sortWalks, partials, paged ? page : ibReadPageRequest{}, anchorRows, ofTarget);
		// A page from the top that came short is the level whole, and is said to be: its reader keeps it, and asks no more.
		if (paged && !page.m_hasAnchor && !page.m_reverseSort && level.Root().m_children.size() < static_cast<size_t>(page.m_count))
			paged = false;
		return level;
	}

ibSelectorTree ibDbTableProvider::ExecuteRollupTotals(const ibDataQuerySpec& spec)
	{
		bool paged = false;   // a ladder of ROLLUP is read whole
		return FoldSingleSource(spec, /*rollup*/ true, ibReadPageRequest{}, paged);
	}

ibSelectorTree ibDbTableProvider::ExecuteGroupByTotals(const ibDataQuerySpec& spec, const ibReadPageRequest& page, bool& paged)
	{
		return FoldSingleSource(spec, /*rollup*/ false, page, paged);
	}

#undef RollupDecline   // the gate's own word — it ends with the gate

// ⭐ THE THREE FOLDS, each gate asked once, in the order the folds are preferred: a ladder by plain GROUP BY first (it
// needs no ROLLUP and orders its groups itself), ROLLUP where the figures do not add up the ladder.
//
// ⭐ SAID ON EVERY ROAD, and that is the whole value of it: a journal that speaks only when something goes to RAM
// cannot tell "the fold ran on the server" from "nobody journalled it". A right-looking report is consistent with
// either, which is exactly how the server fold once went a whole arc without executing once.
// A page of one level's groups is the plain GROUP BY's alone; ROLLUP reads its ladder whole.
bool ibDbTableProvider::TryFoldTotalsInDbms(const ibDataQuerySpec& spec, const ibReadPageRequest& page,
                                            ibSelectorTree& out, bool& paged)
	{
		paged = false;
		if (CanFoldGroupByTotals(spec)) {
			ibJournalInfo(ibT("query.road"), ibT("SERVER: %u level(s) folded by GROUP BY (single source)"),
			              static_cast<unsigned>(spec.m_totals.size()));
			out = ExecuteGroupByTotals(spec, page, paged);
			return true;
		}
		if (CanPushRollupTotals(spec)) {
			ibJournalInfo(ibT("query.road"), ibT("SERVER: totals folded by GROUP BY ROLLUP (single source)"));
			out = ExecuteRollupTotals(spec);
			return true;
		}
		return false;
	}

// Bind a write column's value positionally: a RAW column straight by its declared RawType (no
// translation — the uuid guid just goes in as a string); a metadata column via the TYPE-tagged
// SetValueColumn decomposition (over the column's type descriptor + the metadata context). The
// ONLY place SetValueColumn is called.
void BindWriteValue(ibQueryStatement& stmt, const ibBackendQueryColumn& col, const ibMetaData* metaData, const ibValue& v, int& pos)
{
	// The column decides — a raw one binds itself (ibBackendColumnRawDB::BindValue, below), everything
	// else is the codec's decomposition. This door stays because callers hold a column and a statement
	// and should not have to know which of the two applies.
	col.BindValue(stmt, metaData, v, pos);
}

// (A RAW COLUMN'S OWN READ AND BIND live in queryColumn.cpp, beside the defaults they override — what
//  a column DOES is one file, and this one stays the provider.)

// ⭐ A LOCK OVER A TABLE OF THE BASE — the keys in the base's lock manager, in the namespace of the metaobject behind
// the source (its guid, GetDocPath: where a LOCK of the table, its record set's write and an object's own lock meet),
// a refusal naming its synonym; a key another session holds is waited out for kLockWaitMs. A source no metaobject
// stands behind (a session's temporary table on the server) holds nothing another session writes: null.
//
// A base whose transaction IS the lock (SQLite: one writer at a time, its open transaction holds the whole base — the
// dialect has no row-lock clause) holds them by that transaction while one is open: the lock table, written on a
// connection of its own, would wait for this transaction's own write until it timed out. With none open — a
// TempDataManager holding a LOCK — the lock manager holds them there too. Asked for the transaction to keep (the
// door's WithLock), the provider gives it the hold itself and refuses when none is open — before a key is waited for.
// All of it asked of the connection the spec's statements run on, as a write's hold asks it (ibHoldsForTransaction):
// the session's, where a script's transaction is.
bool ibDbTableProvider::CanLock(const std::shared_ptr<const ibBackendQueryable>& queryable) const
{
	return queryable != nullptr && queryable->GetSourceMetaObject() != nullptr;
}

std::shared_ptr<void> ibDbTableProvider::ExecuteLock(const ibDataQuerySpec& spec, const std::vector<ibLockItem>& keys)
{
	const std::shared_ptr<const ibBackendQueryable>& queryable = spec.m_queryable;
	if (!CanLock(queryable))
		return nullptr;
	const ibValueMetaObjectGenericData* const meta = queryable->GetSourceMetaObject();
	// Asked, and the connection let go, before any wait: a key waited out holds none of the pool.
	bool inTransaction = false, transactionIsTheLock = false;
	if (ibConnectionScope scope(spec.m_holder); scope) {
		inTransaction        = scope->IsActiveTransaction();
		transactionIsTheLock = inTransaction && scope->GetDialect().m_rowLockSuffix.IsEmpty();
	}
	// ⭐ OUTSIDE A TRANSACTION A LOCK IS THE CALLER'S, held while its query runs (Max, 2026-12-17: "no transaction —
	// you lock while that query runs"); inside one it is the transaction's too, to its end. It was refused outside one.
	if (transactionIsTheLock)
		return std::make_shared<ibLockHandle>();   // holds nothing: the transaction does
	ibLockManager* const manager = ibApplicationInstance::GetLockManager();
	if (manager == nullptr)
		ibBackendLockException::Throw(ibBackendLockException::Kind::NoManager, _("Lock manager not initialised"));

	std::vector<ibLockItem> items = keys;
	const ibString path = meta->GetDocPath();
	const ibString synonym = meta->GetSynonym();
	std::map<ibString, std::shared_ptr<const ibBackendQueryColumn>> fields;   // a key's field, asked of the source once for every key
	for (ibLockItem& item : items) {
		item.namespaceName = path;
		item.objectName    = synonym;
		// ⭐ A KEY IS THE VALUE AS ITS FIELD HOLDS IT — brought to the field's type as a written value is when it is set
		// (a number rounded to the field's scale): a LOCK's `Price = &P` with more digits than the field, or of another
		// kind, keyed apart from the row a writer of it holds. A field no column of the table is named by keys as given.
		// A range's bounds stay as written: one rounded inward (`> 1.006` to `> 1.01`) leaves out a value it holds.
		for (auto& [name, value] : item.keyFields) {
			auto [known, first] = fields.try_emplace(name);
			if (first)
				known->second = queryable->ResolveColumnByName(name);
			if (known->second != nullptr)
				value = ibValueTypeDescription::AdjustValue(known->second->GetTypeDesc(), std::move(value), queryable->GetMetaData());
		}
	}
	ibLockOptions options;
	options.timeoutMs = kLockWaitMs;
	const std::shared_ptr<ibTransactionTicket> ticket = std::make_shared<ibLockHandle>(manager->Acquire(items, options));
	if (spec.m_lock && inTransaction)
		ibConnectionScope(spec.m_holder)->AddTicket(ticket);
	return ticket;
}

// The L2-1 write CORE — buried in the provider. Identity is the WHERE section (spec conditions):
// each condition column (a RAW uuid column, or a register's primary-key attribute) = value.
// The SetValue() data rides ONLY for INSERT / UPSERT; DELETE is WHERE-only. INSERT/UPSERT write
// every assignment column; UPSERT matches on the IsPrimaryKey ones (the raw uuid reports
// IsPrimaryKey, so it both inserts and matches; a register's composite key is several columns).
// Each column expands + binds through WriteFieldsOf / BindWriteValue (raw direct vs attribute
// decomposition). One ibQueryStatement, run once.
long ibDbTableProvider::ExecuteWrite(const ibDataQuerySpec& spec, ibDataQueryBuilder::WriteKind kind)
	{
		using WriteKind = ibDataQueryBuilder::WriteKind;
		const ibString table     = spec.m_queryable->GetQueryTableName();
		const ibMetaData* metaData = spec.m_queryable->GetMetaData();   // context for the column-based field spread / bind

		if (spec.m_lock)
			ibHoldWrite(*this, spec, kind);   // what the caller asked to hold — before the rows change

		if (kind == WriteKind::Delete) {
			// DELETE ... WHERE <row-key conditions> AND <folded RLS predicate>. BuildWhere lowers BOTH
			// m_conditions (the row-key — a null-col condition maps to RowKeyField) AND m_predicate (where
			// the RLS Where folds). The flat loop we used before read only m_conditions and IGNORED
			// m_predicate, so the restriction never reached the DELETE and was silently unenforced.
			// Unqualified columns (single-table DELETE, no alias).
			ibQueryExprPtr where = ibMetaIRBuilder::BuildWhere(spec.m_queryable, spec.m_conditions,
			                                                   spec.m_predicate, ibEmptyString, /*pathAsExists*/ true);
			ibDatabaseQueryBuilder q(spec.m_holder);
			try { return q.Execute(ibDelete(table, where)); }   // rows deleted; 0 under a policy = no accessible row
			catch (const ibCoreException&) { throw; }        // the DB's own reason — see the note at the INSERT below
			catch (...) { return -1; }
		}

		// INSERT / UPSERT — columns = every SetValue() assignment; UPSERT matches the IsPrimaryKey ones.
		const ibQueryStatement::Kind l2kind =
			(kind == WriteKind::Upsert) ? ibQueryStatement::Kind::Upsert : ibQueryStatement::Kind::Insert;

		// THE COLUMNS ARE THE STATEMENT'S, NOT THE ROW'S — so they are read off the first row and
		// every other row must agree with it. A row naming different columns, or the same ones in a
		// different order, would have its values written into somebody else's fields: the bind is
		// POSITIONAL once the statement exists, and nothing downstream can notice the mismatch.
		// Refused here, where the two lists are still side by side.
		const std::vector<ibWriteRow>& writeRows = spec.m_writeRows;   // never empty — one row is the degenerate set
		const ibWriteRow&              firstRow  = writeRows.front();

		// ⭐ EACH COLUMN LAID OUT ONCE. A column's physical fields are the column's own (DescribeColumnLayout),
		// and every row names the same columns — so they are asked here, a column at a time, and every row
		// below reads them rather than asking again. Asked per cell, twice a cell (the check and the values),
		// the layout was the largest single cost of writing a register's rows: some nine of the 25 samples
		// the rows write took in a 40-thousand-employee posting (2026-09-12, Debug).
		std::vector<std::vector<ibString>> fieldsOf;
		fieldsOf.reserve(firstRow.size());
		std::vector<ibString> columns;
		for (const auto& wv : firstRow) {
			const auto& fields = fieldsOf.emplace_back(ColumnFieldNames(*wv.first));
			columns.insert(columns.end(), fields.begin(), fields.end());
		}

		if (writeRows.size() > 1) {
			// Only a plain INSERT batches. An UPSERT needs the dialect's own match form and
			// Firebird's UPDATE OR INSERT takes no SELECT source; UPDATE and DELETE address rows by
			// key. Saying so is better than writing the first row and reporting success for N.
			if (kind != WriteKind::Insert)
				ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
					_("Only an insert can write several rows in one statement"));

			// COMPARED BY FIELD NAME WHERE THE POINTER CANNOT SAY.
			//
			// A raw column (ibBackendColumnRawDB — the parent row key a tabular section puts on every line)
			// is handed to SetValue BY VALUE, and the door owns a COPY of each one. So the same
			// logical column staged on two rows is two objects at two addresses, and a pointer
			// comparison alone calls them different — which would refuse every tabular section with more
			// than one line. The names are what the positional bind actually rides on, so they are
			// what is checked; the same column object is the same fields, and only a different one is
			// laid out to be compared.
			for (const ibWriteRow& row : writeRows) {
				if (row.size() != firstRow.size())
					ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
						_("A batched write has rows with different column counts"));
				for (std::size_t c = 0; c < row.size(); ++c) {
					if (row[c].first == firstRow[c].first)
						continue;
					if (ColumnFieldNames(*row[c].first) != fieldsOf[c])
						ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
							_("A batched write has rows naming different columns"));
				}
			}
		}

		// UPSERT match keys = the source's uniqueness key, OWNED by the queryable through
		// GetPrimaryKeyColumns: a record's data-reference (_RTRef+_RRRef — _RTRef is constant for
		// a monomorphic self-reference, so the match is effectively on the unique _RRRef blob), a
		// register's recorder+line+period / period+dimensions. NOT the uuid (that stays the read
		// keyset / DELETE key, a second link key until cleaned). The conflict target needs a unique
		// index on these fields — see CreateAndUpdateTableDB. Not scanned off the values.
		// ⭐ THE QUERYABLE ANSWERS. Every table says what makes a row of it the same row, the derived
		// (totals) table included — it is handed the key it was declared with. Nothing above needs a
		// channel to tell the door what it is writing into.
		std::vector<ibString> matchKeys;
		if (kind == WriteKind::Upsert || kind == WriteKind::Update) {

			for (const std::shared_ptr<const ibBackendQueryColumn>& col : spec.m_queryable->GetPrimaryKeyColumns()) {

				// ⭐ AN UPDATE MATCHES ONLY ON WHAT IT WRITES. The match key becomes the statement's
				// WHERE, and its values come from the assignment list — so naming a column the caller
				// never set is a bind with nothing behind it. A partial rewrite addresses its row by
				// the door's own .Where() instead, which is applied either way, and that is exactly
				// how the shard fold reaches ONE physical row of a split key while writing only the
				// accumulating columns.
				//
				// An UPSERT is the other case: it has no WHERE at all, so it needs the whole key, and
				// a writer that does not set every key column is producing a row it cannot identify.
				if (kind == WriteKind::Update && !firstRow.empty()) {
					bool written = false;
					for (const auto& wv : firstRow)
						if (wv.first == col) { written = true; break; }
					if (!written)
						continue;
				}

				for (const ibString& f : ColumnFieldNames(*col)) matchKeys.push_back(f);
			}
		}

		// ONE ROW'S VALUES AS IR EXPRESSIONS, in ColumnFieldNames order — the same capture-statement
		// trick the temp-table manager uses (DecomposeCell): a write-only ibQueryStatement records
		// each SetParam* as an IR node, so the bytes are exactly the ones the column codec produces
		// for a bound parameter. Nothing here knows any SQL.
		//
		// ⭐ THROUGH BindWriteValue, THE SAME DOOR THE SINGLE-ROW PATH USES — not through
		// ibColumnCodec::WriteValue underneath it. A RAW column (the parent row key on every
		// tabular-section line) has its own branch in that door: one field, bound straight by its
		// declared RawType. The codec below the door serves METADATA columns, and its first act is
		// always a `_TYPE` discriminator — so a raw key captured through it yielded the TAG as its
		// first value, and the loop below, seeing the column has one field, took that tag AS THE KEY.
		// A number went to a CHAR(16) key column, the driver refused the bind, and because that
		// refusal was only logged the write reported success and wrote nothing: a tabular section
		// that saved cleanly and came back empty — but only from the SECOND row on, since one row
		// never reaches this path.
		auto rowAsValues = [&](const ibWriteRow& row) -> std::vector<ibQueryExprPtr> {
			std::vector<ibQueryExprPtr> out;
			out.reserve(columns.size());
			for (std::size_t c = 0; c < row.size(); ++c) {
				const auto& wv = row[c];
				const std::vector<ibString>& fields = fieldsOf[c];   // the column's layout, laid out once above
				ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
				int cp = 1;
				wv.first->BindValue(capture, metaData, wv.second, cp);
				const std::vector<ibQueryExprPtr>& consts = capture.CapturedValues();

				// ONE VALUE PER FIELD, EXACTLY — the bind is positional, so a column that produced a
				// different number of values than it declares fields does not misplace ITS OWN value,
				// it shifts every value after it into somebody else's column. This loop used to pad
				// and truncate silently, which is how the raw-key defect above stayed invisible: the
				// key column produced a tag plus a key, the loop kept the first of the two, and the
				// statement went out looking perfectly well-formed. Counted by the positions the bind CONSUMED:
				// the capture is laid out by the fields, so its own size says nothing about what was bound.
				if (cp - 1 != static_cast<int>(fields.size()))
					ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure, ibBackendQueryException::Format(
						_("A batched write captured %d values for a column declaring %d fields"),
						cp - 1, static_cast<int>(fields.size())));
				for (size_t i = 0; i < fields.size(); ++i)
					out.push_back(consts[i] ? consts[i] : ibConst(ibValue()));
			}
			return out;
		};

		// WITH CHECK on CREATE — a restricted INSERT, ONE row. The folded RLS predicate rides on a derived
		// ONE-ROW relation of this row's own values: INSERT INTO t (cols) SELECT * FROM (SELECT val AS f, …
		// [FROM dual]) src WHERE <rls over src>. The row is inserted IFF it satisfies the restriction; 0
		// rows -> the new row is outside this role's scope -> the builder denies. One statement, entirely in
		// the DB; the src alias qualifies the predicate.
		//
		// ⚠ EVERY VALUE TYPED AS ITS FIELD. Here the row is a SELECT list, and a SELECT list types itself:
		// a bare placeholder in it has nothing to take a type from (it is VALUES that types a placeholder by
		// the column it goes into). Firebird refuses to prepare it ("Data type unknown"), PostgreSQL takes it
		// as text — and every create under a write restriction failed so on Firebird (2026-12-14, a live run;
		// SQLite, where the tests write, needs no type). So each value is cast to the type its field was
		// created with: the slot's, which the DDL spells the column by.
		const auto insertChecked = [&](const ibWriteRow& row) -> long {
			const std::vector<ibQueryExprPtr> vals = rowAsValues(row);
			std::vector<ibQueryProjItem> projItems;
			for (const auto& wv : row)
				for (const ibColumnSlot& slot : DescribeColumnLayout(*wv.first)) {
					const std::size_t i = projItems.size();
					projItems.push_back(ibQueryProjItem{ ibCast(i < vals.size() ? vals[i] : ibConst(ibValue()), slot.m_type), slot.m_name });   // this row's value AS <field>
				}
			ibQueryRelPtr valuesRow = ibProject(nullptr, std::move(projItems));               // SELECT val AS f… [FROM dual]
			ibQueryExprPtr rls = ibMetaIRBuilder::BuildPredicateExpr(spec.m_queryable, spec.m_predicate, ibT("src"), /*pathAsExists*/ true);
			ibQueryRelPtr checked = ibFilter(ibSubquery(valuesRow, ibT("src")), rls);          // SELECT * FROM (…) src WHERE rls
			ibDatabaseQueryBuilder q(spec.m_holder);
			return q.Execute(ibInsertSelect(table, columns, checked));                         // 0 inserted -> WITH CHECK denied
		};

		if (kind == WriteKind::Update) {
			// REWRITE — ONE guarded UPDATE: SET the columns, WHERE the primary key AND the folded RLS
			// predicate. 0 rows affected under a policy -> the builder denies (the row filter excluded this
			// row). This is what enforces a write Restrict on the object main row; a plain UPSERT has no
			// WHERE and would ignore the folded predicate. One statement, the row count is the answer.
			ibQueryStatement upd(ibQueryStatement::Kind::Update, table, columns, matchKeys, spec.m_holder);
			int p = 1;
			for (size_t idx = 0; idx < firstRow.size(); idx++) {
				const auto& wv = firstRow[idx];
				const bool additive = !spec.m_writeAdditive.empty()
					&& idx < spec.m_writeAdditive.front().size()
					&& spec.m_writeAdditive.front()[idx];

				// ACCUMULATE (AddValue) — `col = col + <delta>`, computed by the DB. A statement's
				// values ARE IR expressions, so this occupies exactly the slot a bound Const would:
				// no L2 change and no raw-SQL hatch. It matters because a read-modify-write on the
				// client silently discards whatever landed between the read and the write, while an
				// in-statement addition composes with it — the same property that lets a totals
				// trigger accumulate without coordinating with anyone.
				if (additive) {
					const std::vector<ibString> fields = ColumnFieldNames(*wv.first);
					// Arithmetic has no meaning on a spread column (a reference is two fields), so
					// this is single-field only. Falls through to a plain assignment rather than
					// emitting something wrong if that is ever violated.
					ibASSERT_MSG(fields.size() == 1, ibT("AddValue: additive write needs a single-field numeric column"));
					if (fields.size() == 1) {
						upd.SetParamAccumulate(p++, wv.second.GetNumber());
						continue;
					}
				}
				wv.first->BindValue(upd, metaData, wv.second, p);   // asked of the COLUMN — the codec is its default
			}
			// WHERE = the folded RLS predicate AND the door's OWN .Where() conditions. The conditions
			// were dropped here before, which made `.Where(...).Update()` update by primary key alone
			// — a caller narrowing to a subset silently hit every row the key matched. DELETE has
			// always folded both through BuildWhere; UPDATE now agrees with it.
			if (ibQueryExprPtr where = ibMetaIRBuilder::BuildWhere(spec.m_queryable, spec.m_conditions,
			                                                       spec.m_predicate, ibEmptyString, /*pathAsExists*/ true))
				upd.SetWherePredicate(where);
			const long affected = upd.RunQuery();

			// ⭐ …AND THE ROW IT LEAVES IS STILL ONE THIS ROLE MAY WRITE. The WHERE asks the restriction of the row as
			// it WAS; what the statement made of it was asked nothing, so a role that may write only Apples turned an
			// Apples sale into a Pears one — and could not touch it again (2026-12-14, a live run). So the row is read
			// back by its key, in the same transaction, through the same restriction: not found is a row this rewrite
			// took out of the role's reach, answered as the WHERE answers one that was outside it from the start —
			// nothing written. The door refuses that, and the caller's transaction takes the rewrite back.
			//
			// Only where a restriction was folded — a write nobody restricts pays nothing — and only for a rewrite
			// addressed by its key: the row it names is the row read back. A rewrite of a set by the door's own
			// .Where() (a parent cleared on its children) names no row to read, and its conditions may be the very
			// columns it writes.
			if (affected > 0 && spec.m_predicate && !matchKeys.empty()) {
				const std::vector<ibQueryExprPtr> vals = rowAsValues(firstRow);
				ibDatabaseQueryBuilder reread(spec.m_holder);
				reread.From(table).Select({ matchKeys.front() });
				for (const ibString& key : matchKeys) {
					const auto at = std::find(columns.begin(), columns.end(), key);
					if (at != columns.end())
						reread.Where(ibBinOp(ibQueryBinOp::Eq, ibCol(key), vals[at - columns.begin()]));
				}
				reread.Where(ibMetaIRBuilder::BuildWhere(spec.m_queryable, {}, spec.m_predicate, ibEmptyString, /*pathAsExists*/ true));
				if (!reread.Execute().Next())
					return 0;
			}
			return affected;
		}

		// BATCHED INSERT — N rows, in the caller's own transaction.
		//
		// A thousand register lines used to be a thousand doors, a thousand renders and a thousand
		// round trips. Now each row is bound through its columns' own door (BindValue) into the batch L2
		// carries (ibBatchInsert), and L2 decides the statements: one prepared INSERT run again per row
		// where the engine is fast at that, a multi-row statement per chunk elsewhere.
		if (kind == WriteKind::Insert && writeRows.size() > 1) {
			// UNDER A ROW POLICY, STAY ONE ROW AT A TIME. The WITH CHECK below decides per row and
			// answers with a count; folded into a batch, "3 of 1000 were refused" and "1000 were
			// written" become the same number and the denial disappears. Correctness first: a batch
			// is an optimisation, and an optimisation may not change who may write what.
			if (spec.m_predicate) {
				long total = 0;
				for (const ibWriteRow& row : writeRows) {
					try {
						const long n = insertChecked(row);
						if (n < 0) return -1;         // a refused row stops the set — the caller's TX rolls back
						total += n;
					}
					catch (const ibCoreException&) { throw; }
					catch (...) { return -1; }
				}
				return total;
			}

			try {
				ibBatchInsert batch(table, columns, spec.m_holder);
				long total = 0;
				for (const ibWriteRow& row : writeRows) {
					int position = 1;
					for (std::size_t c = 0; c < row.size(); ++c) {
						const int first = position;
						row[c].first->BindValue(batch, metaData, row[c].second, position);
						// ONE VALUE PER FIELD, EXACTLY — the rule rowAsValues above keeps, for the reason written there.
						if (position - first != static_cast<int>(fieldsOf[c].size()))
							ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure, ibBackendQueryException::Format(
								_("A batched write captured %d values for a column declaring %d fields"),
								position - first, static_cast<int>(fieldsOf[c].size())));
					}
					const long n = batch.RunQuery();
					if (n < 0) return -1;   // a refused row stops the set — the caller's TX rolls back
					total += n;
				}
				const long n = batch.Flush();
				if (n < 0) return -1;
				return total + n;
			}
			catch (const ibCoreException&) { throw; }   // the DB's own reason travels up intact
			catch (...) { return -1; }
		}

		// WITH CHECK on CREATE, one row — the same statement a batch under a policy writes per row (above).
		if (kind == WriteKind::Insert && spec.m_predicate) {
			try { return insertChecked(firstRow); }
			catch (const ibCoreException&) { throw; }
			catch (...) { return -1; }
		}

		// The single-row path — one row staged, or an UPSERT (which does not batch).
		ibQueryStatement statement(l2kind, table, columns, matchKeys, spec.m_holder);
		int position = 1;
		for (const auto& wv : firstRow)
			wv.first->BindValue(statement, metaData, wv.second, position);

		// A FAILED WRITE MUST SAY WHY. `catch (...) -> -1` turned every driver error — no such table, no such
		// column, a constraint — into a bare "false" that the object's SaveData reported as "failed to save the
		// object data". The one thing the user needed (WHICH table, WHICH column) was thrown away at the exact
		// moment something decided to stop. An ibBackendException carries that text, so it goes up; anything
		// else still degrades to -1 rather than crossing the door as an unknown type.
		try { return statement.RunQuery(); }        // rows inserted / upserted
		catch (const ibCoreException&) { throw; }
		catch (...) { return -1; }
	}

// ⭐ WHAT A DISTINCT STATEMENT SORTS ON, IT SELECTS — the server's rule (PostgreSQL refuses anything else), and
// kept by projecting the sort's own expression beside the outputs. Only a value that FOLLOWS from the columns the
// statement distinguishes by, so the rows it keeps stay the rows it keeps: a walk out of one of them (a reference
// sorted by its kind's order — `Item` by its description), or a field of the row when the row's own key is one of
// them (a document by its date). A sort on anything else is the author's, and is left for the server to answer.
static bool SortFollowsFromDistinct(const ibDataQuerySpec& spec, const ibQuerySortItem& s)
{
	if (!spec.m_distinct || s.m_col == nullptr || s.m_expr)
		return false;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& by = spec.m_distinctBy;
	const auto distinguishes = [&by](const std::shared_ptr<const ibBackendQueryColumn>& c) {
		return std::find(by.begin(), by.end(), c) != by.end();
	};
	std::shared_ptr<const ibBackendQueryColumn> head = s.m_path.empty() ? s.m_col : s.m_path.front();
	if (distinguishes(head))
		return !s.m_path.empty();   // a distinguished column itself is selected already
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys = spec.m_queryable->GetPrimaryKeyColumns();
	return spec.m_queryable->ContainColumn(head) && !keys.empty() && std::all_of(keys.begin(), keys.end(), distinguishes);
}

// ⭐ DOES THIS READ STAND ON A JOIN CHAIN — a reference walk in a projected path (SelectPath), a FILTER
// (Where(path,…)), a SORT (OrderBy(path,…)) or a grouping dimension, or a computed output, which is lowered
// over the qualified main table. Then the main table is not alone in the FROM — a walk through the row's own
// reference joins that very table a second time — and every field of it is spelled with its name.
//
// Asked by the read (BuildPageIR) AND by a declaration's own select list (AttachNamedQueries), which has to
// spell the fields the way the body it wraps does. It wrote them bare for a single source, and a chart of
// accounts list with a filter through `Ref.Parent`, grouped, answered -204 "ambiguous field name between
// table CHARTOFACCOUNTS1060 and table CHARTOFACCOUNTS1060" (2026-09-29).
static bool ReadWalks(const ibDataQuerySpec& spec, const std::vector<ibQuerySortItem>& effective)
{
	const auto anyPath = [](const auto& items) {
		for (const auto& it : items) if (!it.m_path.empty()) return true;
		return false;
	};
	return !spec.m_dotWalks.empty() || anyPath(spec.m_conditions) || anyPath(effective)
		|| PredicateHasPath(spec.m_predicate)
		|| !spec.m_selectExprs.empty()
		|| !spec.m_dimWalks.empty();
}

// Does an expression compute a window anywhere in it?
static bool ExprHasWindow(const ibQueryColumnExprPtr& e)
{
	return ibProvider::AnyExpr(e, [](const ibQueryColumnExpr& at) { return at.m_kind == ibQueryColumnExprKind::WindowAgg; });
}

// ⭐ A WINDOW IS COMPUTED OVER THE SOURCE, NOT OVER THE JOIN. A read whose outputs hold a window and whose
// outputs or order walk a reference is answered with the window computed in a derived table over the source
// alone, under the source's own name, and the joins and the order outside it (BuildPageIR).
//
// MEASURED 2026-10-01 — a million movements of a stock register, a running total per item, ordered by the
// item (its presentation, so a join): the window beside the join and the order took 37 s with an ample sort
// cache and 47 s with the default; the same window in a derived table, joined and ordered outside, 8 s and
// 22 s. The window alone, with no join and in its own order, 3.8 s.
//
// The rows are the same either way: a walk is a LEFT join to the one row a key names, and the read's own
// filter goes inside with the window, which counts the rows the read keeps. What has to filter THROUGH a
// join — a walked condition — keeps the read as it was; so does DISTINCT, which projects its own list, a
// read by keys, a grouping's walked dimension, a lock, and an order computed through a window.
static bool WindowBeforeJoin(const ibDataQuerySpec& spec, const ibReadPageRequest& req,
	const std::vector<ibQuerySortItem>& effective)
{
	if (spec.m_distinct || !spec.m_keyIn.empty() || req.m_lockForUpdate
		|| !spec.m_dimWalks.empty())
		return false;
	if (std::none_of(spec.m_selectExprs.begin(), spec.m_selectExprs.end(),
			[](const ibQueryColumnSelect& sc) { return ExprHasWindow(sc.m_expr); }))
		return false;
	for (const ibQueryCondition& c : spec.m_conditions)
		if (!c.m_path.empty()) return false;
	if (PredicateHasPath(spec.m_predicate))
		return false;
	bool joins = !spec.m_dotWalks.empty();
	for (const ibQuerySortItem& s : effective) {
		if (s.m_expr && ExprHasWindow(s.m_expr))
			return false;
		joins = joins || !s.m_path.empty();
	}
	return joins;
}

// Generate L2-1 by substituting names — all read from the spec; Build() is connection-free.
// The dot-walk join-tree + projection, the parent/tree filter, the user conditions, the
// key-in set, the keyset anchor, the sort keys, the limit.
ibQueryIR ibDbTableProvider::BuildPageIR(const ibDataQuerySpec& spec, const ibReadPageRequest& req,
	                             const std::vector<ibQuerySortItem>& effective)
	{
		std::shared_ptr<const ibBackendQueryable> queryable = spec.m_queryable;
		const bool hasAnchor  = req.m_hasAnchor && !effective.empty();
		const ibString mainTable = queryable->GetQueryTableName();

		// A reference dot-walk join is needed for a projected path, a path filter or a path sort — one join
		// chain serves all three (ReadWalks).
		const bool hasComputed = !spec.m_selectExprs.empty();
		const bool hasDimWalk  = !spec.m_dimWalks.empty();
		const bool hasDotWalk  = ReadWalks(spec, effective);
		const ibString mainQual = hasDotWalk ? mainTable : ibString();
		const bool windowFirst = WindowBeforeJoin(spec, req, effective);   // implies hasDotWalk

		ibDatabaseQueryBuilder q(spec.m_holder);

		ibQueryExprPtr dotWalkWhere;                          // flat path-condition predicate (qualified by join alias)
		ibQueryExprPtr treeWhere;                             // boolean predicate tree (dot-walk leaves qualified by join alias)
		std::map<const ibQuerySortItem*, std::vector<ibQueryExprPtr>> sortFields; // path-sort -> what it sorts on

		if (hasDotWalk) {
			// The reference dot-walk join chain — shared by the projection, the path filters, and the path
			// sorts (a prefix joined once is reused). MUST run before q.From() (it mutates the from-tree).
			//
			// The windowed root (WindowBeforeJoin): the source with its own filter, its whole row and the computed
			// outputs written once — the ones a spread does not carry — as a derived table under the source's name.
			// Every join, column and sort below reads it as it would the source; the outputs ride its star.
			ibQueryRelPtr windowedRoot;
			if (windowFirst) {
				std::vector<ibQueryProjItem> inner{ ibQueryProjItem{ ibCol(mainTable, ibT("*")), ibString() } };
				for (const ibQueryColumnSelect& sc : spec.m_selectExprs)
					if (ExprSpreadColumn(sc.m_expr) == nullptr)
						inner.push_back(ibQueryProjItem{ ibMetaIRBuilder::BuildColumnExpr(queryable, sc.m_expr, mainTable),
							ibSqlAliasOf(sc.m_alias) });
				ibQueryExprPtr innerWhere = ibMetaIRBuilder::BuildFilterPredicate(queryable, spec.m_conditions, mainTable);
				innerWhere = AndFold(innerWhere, ibMetaIRBuilder::BuildPredicateExpr(queryable, spec.m_predicate, mainTable));
				if (req.m_hierarchyFilter && !req.m_flatScan)
					innerWhere = AndFold(innerWhere, ibMetaIRBuilder::BuildParentRefPredicate(queryable,
						ReferenceFieldOf(HierarchyColumnOf(queryable, req.m_hierarchyCol)), req.m_hierarchyKey, req.m_isTopLevel, mainTable));
				ibQueryRelPtr source = SourceRelationOf(queryable, mainTable);
				if (innerWhere)
					source = ibFilter(source, innerWhere);
				windowedRoot = ibSubquery(ibProject(source, std::move(inner)), mainTable);
			}
			ibRefJoinChain chain(queryable, mainTable, windowedRoot);
			auto resolvePath = [&chain](const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
			                            ibString& outAlias, std::shared_ptr<const ibBackendQueryable>& outTarget) {
				return chain.Resolve(path, outAlias, outTarget);
			};
			std::vector<ibQueryProjItem> projection;

			// 🛑⭐⭐ THE MAIN TABLE'S STAR IS WHAT A READ IS FOR — AND IT IS WHAT DISTINCT CANNOT HAVE.
			// The result picks the source's own columns out of the row afterwards, so an ordinary
			// projected read carries `Document1265.*` beside the walked leaves. Under DISTINCT that
			// is fatal in the quiet way: the row's KEY rides in the star, a key never repeats, and
			// every duplicate comes back looking like data. MEASURED 2026-09-07:
			// `SELECT DISTINCT Currency.Description FROM Document.Payment` answered 209 rows where
			// the same column under GROUP BY answered 4.
			//
			// So a DISTINCT statement projects the SELECTED columns and nothing else: the walked
			// leaves are appended below under their own aliases, and the main table's own selected
			// fields are named here — qualified by the main alias, which is where they do live.
			if (!spec.m_distinct)
				projection.push_back(ibQueryProjItem{ ibCol(mainTable, ibT("*")), ibString() });
			else {
				std::vector<ibString> written;
				for (const std::shared_ptr<const ibBackendQueryColumn>& col : spec.m_distinctBy) {
					if (col == nullptr || col->IsSyntheticColumn())
						continue;   // its parts are somebody else's fields — they project themselves
					if (!queryable->ContainColumn(col))
						continue;   // a walked leaf — appended below, qualified by its join alias
					for (const ibString& field : ColumnFieldNames(*col)) {
						if (std::find(written.begin(), written.end(), field) != written.end())
							continue;
						written.push_back(field);
						projection.push_back(ibQueryProjItem{ ibCol(mainTable, field), field });
					}
				}
				// …and a field of the row it sorts on, where the row's key is distinguished (SortFollowsFromDistinct)
				for (const ibQuerySortItem& s : effective) {
					if (!s.m_path.empty() || !SortFollowsFromDistinct(spec, s))
						continue;
					for (const ibString& field : ColumnFieldNames(*s.m_col)) {
						if (std::find(written.begin(), written.end(), field) != written.end())
							continue;
						written.push_back(field);
						projection.push_back(ibQueryProjItem{ ibCol(mainTable, field), field });
					}
				}
			}
			// COMPOSITE reference anywhere in the path + a leaf of SEVERAL fields (reference / enum / composite): the
			// merged spread under the alias prefix (ibRefJoinChain::MergedSpread), reassembled by the reader
			// (GetColumn(prefix, col)) exactly like a single-target full-spread projection. A path with no composite
			// hop projects nothing.
			//
			// ⭐ ONE PROJECTION FOR BOTH WALKS — a projected path and a grouping's dimension. The dimension had only
			// the single-target road and skipped the rest, so a list grouped by `Recorder.Counterparty` folded rows
			// it could not read the key of (`out_dim0_TYPE not found`, 82 times per read — journal, 2026-09-29)
			// and every heading came out empty.
			auto projectCompositeSpread = [&](const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& fp, const ibString& alias) {
				for (const ibRefJoinChain::SpreadField& f : chain.MergedSpread(fp))
					projection.push_back(ibQueryProjItem{ f.m_expr, alias + ibFieldSuffix(f.m_role) });
			};
			for (const ibDotWalkColumn& dw : spec.m_dotWalks) {
				const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& fp = dw.m_path;
				if (fp.size() < 2) continue;
				std::shared_ptr<const ibBackendQueryColumn> leaf = fp.back();

				// The statement's own spelling of this output — the author's word stays the author's
				// (dw.m_alias is what the query and the composition call it); this is what goes into the
				// SQL, and what the read below asks the result set for. See ibSqlAliasOf.
				const ibString alias = ibSqlAliasOf(dw.m_alias);

				// COMPOSITE reference ANYWHERE in the path + a SCALAR leaf -> ONE COALESCE expression. THIS is
				// the register Recorder case: a recorder is a composite of MANY document types (15+) and the
				// pulled field exists on only one — the walk joins ONLY the types that have it and COALESCEs.
				// nullptr for a pure single-target path or a non-scalar leaf (handled below).
				// (A leaf its one field would not hand back as itself — a boolean — takes the spread below.)
				const bool readsBack = ibReadsBackAsItself(leaf->GetTypeDesc());
				if (ibQueryExprPtr e = readsBack ? chain.CompositeScalar(fp) : nullptr) {
					projection.push_back(ibQueryProjItem{ e, alias });
					continue;
				}

				// PURE single-target path: a scalar leaf, its one field, OR a reference / enum leaf
				// (project its FULL field spread under the alias prefix, reassembled via GetValueColumn).
				{
					ibString a; std::shared_ptr<const ibBackendQueryable> tq;
					if (resolvePath(fp, a, tq) && tq != nullptr) {
						if (readsBack)
							projection.push_back(ibQueryProjItem{ ibCol(a, FirstSqlFieldOfColumn(leaf)), alias });
						else {
							for (const ibColumnSlot& slot : DescribeColumnLayout(*leaf))   // …each by its role's suffix
								projection.push_back(ibQueryProjItem{ ibCol(a, slot.m_name), alias + ibFieldSuffix(slot.m_role) });
						}
						continue;
					}
				}

				// COMPOSITE reference anywhere in the path + a NON-scalar leaf — the merged spread; an unresolvable
				// path projects nothing (the read yields the empty value).
				projectCompositeSpread(fp, alias);
			}
			// computed columns (arithmetic / CASE) — lower the L3 expression tree, project AS its alias.
			//
			// ⭐⭐ …AND ONE THAT ANSWERS WITH A COMPOSITE VALUE IS PROJECTED AS THE SPREAD IT IS: the same
			// expression once per physical field, under the alias as a PREFIX — the road every object
			// output already travels, and the one the dot-walk dimension below spells out. As a single
			// expression it reduced to the column's first VALUE field, which for a reference is the bytes
			// of its key with no tag and no target type beside them (technology journal, 2026-09-24).
			if (hasComputed)
				for (const ibQueryColumnSelect& sc : spec.m_selectExprs)
					if (!windowFirst || ExprSpreadColumn(sc.m_expr) != nullptr)   // …else computed in the windowed root, and read out of its star
						AppendComputedOutput(projection, queryable, sc, mainQual);

			// dot-walk TOTALS dimensions — join the path, project the leaf's SCALAR value under the dimension's
			// DISTINCT alias (dw.m_alias), so it never clashes with the main table's same-named field on a
			// self-reference (Parent.Code). A synthetic dimension column (physname == alias) reads it, and the
			// fold groups by that column's own unique id. Scalar leaves only (the lowering rejects others).
			if (hasDimWalk)
				for (const ibDotWalkColumn& dw : spec.m_dimWalks) {
					std::shared_ptr<const ibBackendQueryColumn> leaf = dw.m_path.back();
					const ibString alias = ibSqlAliasOf(dw.m_alias);   // the statement's spelling — see above

					// A composite hop (`Recorder.Counterparty`, a recorder of several document kinds) — the merged
					// spread, the same projection a walked output gets.
					ibString a; std::shared_ptr<const ibBackendQueryable> tq;
					if (!resolvePath(dw.m_path, a, tq) || tq == nullptr) {
						if (!leaf->IsRawColumn())
							projectCompositeSpread(dw.m_path, alias);
						continue;
					}

					// ⭐ A NON-SCALAR LEAF IS NOT ONE FIELD. A reference / enum / composite dimension
					// (group by Parent, by Ref.Ref) is stored as a SPREAD, so it is projected the way
					// every other object output is: each physical field under the dimension's alias as
					// a prefix, reassembled on the read (Column(prefix, col)). Projecting only its first field
					// gave the fold a key it could not read — every row landed in one empty group.
					if (!leaf->IsRawColumn()) {
						for (const ibColumnSlot& slot : DescribeColumnLayout(*leaf))   // …each by its role's suffix
							projection.push_back(ibQueryProjItem{ ibCol(a, slot.m_name), alias + ibFieldSuffix(slot.m_role) });
						continue;
					}

					projection.push_back(ibQueryProjItem{ ibCol(a, FirstSqlFieldOfColumn(leaf)), alias });
				}

			// path WHERE — over the chain (ibRefJoinChain::PathConditions), the same lowering the aggregate uses.
			dotWalkWhere = chain.PathConditions(spec.m_conditions, mainQual);

			// path ORDER BY — pre-build the joins now; the expressions are consumed (in effective order) below.
			// A composite walk to a scalar -> one COALESCE; a single-target walk -> every field its leaf sorts on,
			// qualified by the join alias (SortFieldsOf — a moment's date AND reference, a kind's order column); a
			// composite walk to a leaf of several fields -> a COALESCE per role (CompositeSortFields). A path none of
			// them resolves THROWS — a silently dropped sort key would return mis-ordered rows.
			for (const ibQuerySortItem& s : effective) {
				if (s.m_path.empty()) continue;
				if (ibQueryExprPtr e = chain.CompositeScalar(s.m_path)) { sortFields[&s] = { e }; continue; }
				ibString a; std::shared_ptr<const ibBackendQueryable> tq;
				if (resolvePath(s.m_path, a, tq)) { sortFields[&s] = SortFieldsOf(s.m_col, a); continue; }
				std::vector<ibQueryExprPtr> fields = chain.CompositeSortFields(s.m_path);
				if (fields.empty())
					throw std::logic_error("BuildPageIR: a dot-walk ORDER BY did not resolve its path");
				sortFields[&s] = std::move(fields);
			}
			// …a walk it sorts on out of a distinguished reference is selected as those very expressions
			// (SortFollowsFromDistinct), under names of their own that no output has.
			int sortedWalks = 0;
			for (const ibQuerySortItem& s : effective) {
				if (s.m_path.empty() || !SortFollowsFromDistinct(spec, s))
					continue;
				const auto it = sortFields.find(&s);
				if (it != sortFields.end())
					for (const ibQueryExprPtr& e : it->second)
						projection.push_back(ibQueryProjItem{ e, ibString::Format(ibT("q_sorted%d"), sortedWalks++) });
			}

			// boolean predicate TREE — lowered HERE (before From) so a dot-walk leaf joins through the chain
			// (ibRefJoinChain::Predicate), the same lowering the aggregate uses.
			if (!windowFirst)   // …the windowed root carries it inside
				treeWhere = chain.Predicate(spec.m_predicate, mainQual);

			q.From(chain.From());
			q.Project(std::move(projection));
		}
		else {
			q.From(SourceRelationOf(queryable, mainTable));
			// ⭐ A READ BY KEYS THAT NAMES ITS COLUMNS READS THOSE AND NO OTHERS. The batch of a report's
			// references asks forty thousand rows for the two fields their kind is said by, and `SELECT *`
			// brought every column of every one. Projected the way DISTINCT projects its columns below —
			// each one's own physical fields under their own names — so GetValue(col) finds them where it
			// always did. Only a read BY KEYS: that is "fetch these rows" and nothing else, where an
			// ordinary read has readers beyond its select list (a fold's inputs, a condition applied in
			// RAM) that the whole row still feeds.
			if (!spec.m_keyIn.empty() && !spec.m_distinct && !spec.m_selectCols.empty()) {
				std::vector<ibQueryProjItem> projection;
				std::vector<ibString> written;
				for (const auto& sc : spec.m_selectCols) {
					if (sc.first == nullptr)
						continue;
					// ⚠ A COLUMN MADE OF OTHERS IS PROJECTED TOO — a document's moment, a kind's order: it lies in
					// fields of this very row, which its layout names, and its read asks for them by those names. It
					// was skipped as "its parts project themselves", which holds only while the parts are selected
					// beside it; a walk reading a kind's order selects the order alone (MaterialiseLeafToRam).
					for (const ibString& field : ColumnFieldNames(*sc.first)) {
						if (std::find(written.begin(), written.end(), field) != written.end())
							continue;   // one field, one place in the list
						written.push_back(field);
						projection.push_back(ibQueryProjItem{ ibCol(field), field });
					}
				}
				if (!projection.empty())
					q.Project(std::move(projection));
			}
		}

		// (A windowed root has its parent filter and its conditions inside, where the window counts them.)
		if (req.m_hierarchyFilter && !req.m_flatScan && !windowFirst) {
			// The envelope carries the parent COLUMN; the physical field derives HERE
			// — the field machinery is the provider's job, not the consumer's.
			const ibString parentField = ReferenceFieldOf(HierarchyColumnOf(queryable, req.m_hierarchyCol));
			q.Where(ibMetaIRBuilder::BuildParentRefPredicate(
				queryable, parentField, req.m_hierarchyKey, req.m_isTopLevel, mainQual));
		}

		// WHERE = flat plain conditions  AND  the boolean tree  AND  the flat dot-walk conditions.
		// hasDotWalk: the tree was lowered above (path-aware, treeWhere). Else: lower it here by mainQual.
		ibQueryExprPtr where = windowFirst ? ibQueryExprPtr()
			: ibMetaIRBuilder::BuildFilterPredicate(queryable, spec.m_conditions, mainQual);
		where = AndFold(where, hasDotWalk ? treeWhere
		                                  : ibMetaIRBuilder::BuildPredicateExpr(queryable, spec.m_predicate, mainQual));
		where = AndFold(where, dotWalkWhere);
		// (An RLS semi-join rides as a payload CONDITION in spec.m_conditions → BuildFilterPredicate above →
		//  BuildConditionExpr renders it as a correlated EXISTS. No per-site append — it covers every WHERE path.)
		if (where)
			q.Where(where);

		if (!spec.m_keyIn.empty())
			if (auto keyPred = ibMetaIRBuilder::BuildKeyInPredicate(queryable, spec.m_keyIn, mainQual))
				q.Where(keyPred);

		if (hasAnchor)
			q.Where(ibMetaIRBuilder::BuildAnchorPredicate(queryable, effective, req.m_anchorSortValues, req.m_direction, mainQual));

		// The keys in their order: a walk's are what its path was resolved to above, every other's are BuildSortKeys' - the fields the
		// anchor is compared on. (A read that walked spelled its own out of the value fields, without a reference's type: documents of
		// two kinds and one instant stood by their keys alone, and the next page was asked for by the type first, 2027-01-01.)
		for (const ibQuerySortItem& s : effective) {
			const auto walked = sortFields.find(&s);
			if (walked == sortFields.end()) {
				for (const ibQuerySortKey& key : ibMetaIRBuilder::BuildSortKeys(queryable, { s }, req.m_reverseSort, mainQual))
					q.AddSortKey(key);
				continue;
			}
			for (const ibQueryExprPtr& field : walked->second) {
				ibQuerySortKey key;
				key.m_expr = field;
				key.m_dir  = s.m_ascending != req.m_reverseSort ? ibQuerySortDir::Asc : ibQuerySortDir::Desc;
				q.AddSortKey(std::move(key));
			}
		}

		if (req.m_count > 0) q.Limit(req.m_count);   // count <= 0 = unbounded (full scan, e.g. FindValue)

		ibQueryIR ir = q.Build();

		// ⭐⭐ DISTINCT IS OVER WHAT THE QUERY SELECTED, AND AN ORDINARY READ SELECTS EVERYTHING.
		//
		// A plain read never projects: it renders `SELECT *` and the RESULT picks the columns apart
		// afterwards (see AttachNamedQueries on why a declaration cannot do that). Put `DISTINCT` on
		// top of `SELECT *` and it dedupes by every physical field of the row — including the row's
		// own KEY, which is unique by definition. So the word was written, the statement carried it,
		// and it removed exactly nothing.
		//
		// 🛑 SILENTLY, which is what makes it worth the projection: `SELECT DISTINCT Goods` came back
		// with 20 rows where `GROUP BY Goods` over the same column came back with 4 — the duplicates
		// arrive looking like data (measured 2026-09-04). Both RAM roads had it right all along
		// (they dedupe by the SELECTED columns); only the physical read was asking the wrong question.
		//
		// The projection is the selected columns' own PHYSICAL fields under their own names — no
		// aliases — so the read side is untouched: GetValue(col) goes on finding `fld<metaId>…`
		// exactly where it did. A reference dedupes by its type+id pair, which IS its identity.
		if (spec.m_distinct) {
			// 🛑⭐⭐ AND ONLY WHEN THE STATEMENT DOES NOT ALREADY PROJECT. The paragraph above is about
			// the PLAIN read — `SELECT *`, where DISTINCT compares the whole physical row and so
			// removes nothing. A statement with a dot-walk, a computed column or a walked dimension
			// took the other road a few hundred lines up and has ALREADY projected exactly the
			// selected columns, each qualified by the alias it actually lives on (`dw0.fld…`).
			// Building a second projection over that one re-derives the list from bare columns, and
			// a bare column does not know which table it came from — so every field was qualified
			// with the MAIN one:
			//
			//     SELECT DISTINCT Document1265.CurrencyDescription … LEFT JOIN Catalog1234 AS dw0 …
			//
			// which Firebird refuses with -206, column unknown. MEASURED 2026-09-07:
			// `SELECT DISTINCT Currency.Description FROM Document.Payment` failed while the same
			// projection without DISTINCT answered 209 rows and the same one under GROUP BY answered
			// 4. Deduplicating over what is already selected is what DISTINCT means; there is
			// nothing left to narrow.
			const bool alreadyProjected = hasDotWalk;

			std::vector<ibQueryProjItem> distinctProj;
			std::vector<ibString> written;
			if (!alreadyProjected)
				for (const std::shared_ptr<const ibBackendQueryColumn>& col : spec.m_distinctBy) {
					if (col == nullptr || col->IsSyntheticColumn())
						continue;   // its parts are somebody else's fields — they project themselves
					for (const ibString& field : ColumnFieldNames(*col)) {
						if (std::find(written.begin(), written.end(), field) != written.end())
							continue;   // one field, one place in the list (two outputs may share a column)
						written.push_back(field);
						distinctProj.push_back(ibQueryProjItem{
							mainQual.empty() ? ibCol(field) : ibCol(mainQual, field), field });
					}
				}
			// …and a field of the row it sorts on, where the row's key is distinguished (SortFollowsFromDistinct)
			if (!alreadyProjected && !distinctProj.empty())
				for (const ibQuerySortItem& s : effective) {
					if (!s.m_path.empty() || !SortFollowsFromDistinct(spec, s))
						continue;
					for (const ibString& field : ColumnFieldNames(*s.m_col)) {
						if (std::find(written.begin(), written.end(), field) != written.end())
							continue;
						written.push_back(field);
						distinctProj.push_back(ibQueryProjItem{
							mainQual.empty() ? ibCol(field) : ibCol(mainQual, field), field });
					}
				}
			// Nothing named = the read really is over the whole row (SELECT *), and DISTINCT there
			// means what it says. Only a stated selection narrows it.
			if (!distinctProj.empty())
				ir.m_root = ibProject(ir.m_root, std::move(distinctProj));
			ir.m_root = ibDistinct(ir.m_root);
		}
		ir.m_lockForUpdate = req.m_lockForUpdate;   // pessimistic register set lock — dialect appends the clause
		AttachNamedQueries(spec, ir);               // WITH … — the queries this statement declared
		return ir;
	}

// ⭐ CAN THE CONNECTED ENGINE READ A NAMED QUERY AT ALL — asked of the driver through L2's own question, never of its
// dictionary; an engine that cannot sends the nested query back to the rows road.
bool ibDbTableProvider::CanDeclareNamedQuery(ibDatabaseConnectionHolder* holder) const
{
	ibConnectionScope scope(holder);
	return ibCanUseCte(scope.shared());
}

// Whether a spec folds its rows into groups, or into one.
static bool IsFold(const ibDataQuerySpec& spec)
{
	return !spec.m_groupBy.empty() || !spec.m_aggregates.empty() || spec.m_having != nullptr;
}

// ⭐ A FOLD A DECLARATION CAN PUBLISH — grouped by fields of its one source, each under its own name, or walked to through
// references of one kind, under the name the walk is grouped by; with figures beside them, each one field under its alias. A key
// computed or walked to through several kinds, a reference folded, a constant or a window beside the groups are written under
// spellings a declaration does not publish: that fold is read by its own statement and joined in memory.
static bool CanDeclareFold(const ibDataQuerySpec& spec)
{
	const auto isOfOneKind = [](const std::shared_ptr<const ibBackendQueryColumn>& hop) {
		return hop != nullptr && hop->GetTypeDesc().GetClsidCount() == 1 && hop->GetTypeDesc().ContainKind(ibClassKind_Reference); };
	for (size_t i = 0; i < spec.m_groupPaths.size(); ++i)
		if (const auto& path = spec.m_groupPaths[i]; !path.empty()
		    && (i >= spec.m_groupAliases.size() || spec.m_groupAliases[i].IsEmpty() || !std::all_of(path.begin(), path.end() - 1, isOfOneKind)))
			return false;
	return !spec.m_distinct && spec.m_topCount == 0 && spec.m_totals.empty() && spec.m_selectExprs.empty() && spec.m_dotWalks.empty()
		&& std::none_of(spec.m_groupExprs.begin(), spec.m_groupExprs.end(), [](const ibQueryColumnExprPtr& e) { return e != nullptr; })
		&& std::all_of(spec.m_groupBy.begin(), spec.m_groupBy.end(), [](const std::shared_ptr<const ibBackendQueryColumn>& key) {
			return key != nullptr && !key->IsSyntheticColumn(); })
		&& std::all_of(spec.m_aggregates.begin(), spec.m_aggregates.end(), [](const ibDataQueryBuilder::AggregateItem& a) {
			return !FoldsAReference(a) && a.m_balance == ibBalanceRole::None && a.m_scopeDepth < 0; });
}

// ⭐⭐ WOULD THIS DECLARATION RENDER — the question AttachNamedQueries below meets, asked one step earlier. The
// lowering has to know BEFORE it declares a query whether the declaration will render — because after it has
// declared one there is no road back, and the statement would name a table its own text never wrote (`-206`).
//
// A single source always renders: that is the page read, unchanged. A join or a union renders as the composite it is
// (ibQueryComposer::OverComposite) when every source of it is one this statement's base joins — the question the read
// asks of the same tree (ibCanJoinOn), so the two cannot drift.
bool ibDbTableProvider::CanDeclareAsNamedQuery(const ibDataQueryBuilder& inner) const
	{
		const ibDataQuerySpec& spec = inner.m_spec;
		if (spec.m_queryable == nullptr)
			return false;
		const bool single = spec.m_root == nullptr || spec.m_root->m_kind == ibQueryNode::Kind::Source;
		if (IsFold(spec))
			return single && CanDeclareFold(spec);
		return single || ibCanJoinOn(spec.m_root, spec.m_holder);   // one source — the ordinary declared read
	}

// A declared query as the statement carries it: its outputs called as whoever reads them calls them (ibCteQueryable), whatever
// orders, limits or distinguishes the rows of its select. One that lists nothing gives its fields under their own names.
static ibQueryCte DeclaredQuery(const ibString& name, const ibQueryRelPtr& query)
{
	ibQueryCte declared{ name, query };
	const ibQueryRel* select = query.get();
	while (select != nullptr && select->m_projection.empty() && select->m_input != nullptr
		&& (select->m_kind == ibQueryRelKind::Sort || select->m_kind == ibQueryRelKind::Limit || select->m_kind == ibQueryRelKind::Distinct))
		select = select->m_input.get();
	if (select != nullptr)
		for (const ibQueryProjItem& item : select->m_projection)
			declared.m_columns.push_back(ibSqlAliasOf(name, item.m_alias));
	return declared;
}

// ⭐ THE NAMED QUERIES THIS STATEMENT DECLARED, into the SAME IR — `WITH a AS (…) SELECT …`.
//
// Each is an ordinary door, so it is lowered by the ordinary road: its own spec through this very
// function, and what comes back is a RELATION — the same tree a FROM subquery would hold. That is
// the whole implementation, and it is why nothing about building a query had to change: a CTE is a
// query that ended up written in a different PLACE.
//
// Recursion is the inner query's own business: a named query that itself declares one arrives here
// with its own list and is handed back whole. (A cycle is a query the engine refuses, and refusing
// it there rather than counting hops here keeps one opinion about what a valid query is.)
void ibDbTableProvider::AttachNamedQueries(const ibDataQuerySpec& spec, ibQueryIR& ir)
	{
		if (spec.m_with.empty())
			return;
		for (const ibNamedQuery& named : spec.m_with) {
			if (named.m_name.IsEmpty() || !named.m_inner)
				continue;
			if (named.m_inner->m_spec.m_queryable == nullptr)
				continue;   // nothing to read — a declaration of nothing declares nothing
			// ⭐ A JOINED OR UNITED DECLARATION IS THE COMPOSITE IT IS — one source, read by the page read like any other:
			// its outputs are twins named as the statement spells them (`out_<alias>`), which is the spelling the
			// declaration publishes for an output read by its alias (CanDeclareAsNamedQuery asked first).
			const ibDataQuerySpec innerSpec = ibQueryComposer::OverComposite(named.m_inner->m_spec);
			// ⭐ …AND A FOLD IS THE STATEMENT AN AGGREGATE IS READ BY, its keys under their own fields and its figures under
			// their aliases: the names the declaration publishes (CanDeclareFold let through no other). Its order is nobody's.
			if (IsFold(innerSpec)) {
				ibDataQuerySpec fold = innerSpec;
				fold.m_sorts.clear();
				ibQueryIR foldIR;
				foldIR.m_root = fold.m_queryable->GetProvider().BuildAggregateRelation(fold);
				AttachNamedQueries(fold, foldIR);
				ir.m_with.insert(ir.m_with.end(), foldIR.m_with.begin(), foldIR.m_with.end());
				ir.m_with.push_back(DeclaredQuery(named.m_name, foldIR.m_root));
				continue;
			}
			// ⭐ A DECLARED QUERY IS A SET THE READER ORDERS — on both branches below. An order inside it decides
			// something only together with its limit (WHICH ten rows); without one it decided nothing and still cost a
			// sort of every row before the reader's own: 900 000 register rows in identity order under a list grouped
			// by one field, then grouped (2026-10-05).
			const std::vector<ibQuerySortItem> innerSort = innerSpec.m_topCount > 0
				? ibDataQueryBuilder::EffectiveSort(innerSpec.m_queryable, innerSpec.m_sorts)
				: std::vector<ibQuerySortItem>{};

			// The inner query is read WHOLE — a page request belongs to the reader, not to what it
			// reads: limiting the named query would silently narrow every mention of it.
			// ⭐ AND ITS OWN LIMIT TRAVELS WITH IT. `SELECT TOP 10 … INTO x` declares ten rows, not the
			// table: an empty page request rendered the body unbounded, which is why a declaration was
			// refused outright for carrying a TOP ("whose limit a declaration would drop" — it did).
			// The limit belongs to the declared query, so it is written inside the WITH, where every
			// engine that has WITH accepts it; nothing outside has to know the declaration was capped.
			ibReadPageRequest innerPage;
			innerPage.m_count = innerSpec.m_topCount;   // 0 = unbounded, as before
			ibQueryIR innerIR = BuildPageIR(innerSpec, innerPage, innerSort);

			// ⭐⭐ A DECLARED QUERY PUBLISHES NAMES, SO ITS SELECT HAS TO SPELL THEM.
			//
			// An ordinary read never projects: BuildPageIR renders `SELECT *` and the RESULT picks the
			// columns apart afterwards, by column object. That is fine when the reader holds the source's
			// own columns — and wrong for a CTE, whose reader holds ibCteQueryable's columns and writes
			// their names into SQL. Unprojected, the declaration published `Ref` while the statement
			// inside it published `fld1021_RRRef`, and Firebird answered `-206 Column unknown REF_RRREF`
			// (measured 2026-08-23, the first report that ever took this road).
			//
			// The spread is the same one every projected read uses: a raw column is one field under its
			// alias; a metadata column is its FULL physical spread under the alias as PREFIX
			// (`fld1021_RRRef AS Ref_RRRef`), which is exactly what the outer query asks for when it
			// spreads the CTE's own column of that name. One rule, both sides of the declaration.
			//
			// 🛑⭐ AND THE OUTPUTS LIVE IN **TWO** LISTS. A door records a plain read in `m_selectCols`
			// and a computed one in `m_selectExprs` — two lists because they are written differently,
			// and this loop knew only the first. So `34 AS YTFDS` was PUBLISHED (the publisher walks the
			// output SCHEMA, where both kinds stand side by side) and never WRITTEN: ten fields declared,
			// nine spelled. The reader then asked for a name the statement had not written — first
			// silently, as `Field 'YTFDS_TYPE' not found` per row, and then out loud the moment a person
			// sorted by it: `-206 Column unknown YTFDS_N` (Max, 2026-08-24).
			//
			// The two halves of a declaration must agree about WHAT EXISTS, and agreeing means walking
			// the same outputs — not the same-looking list.
			const bool hasExprs = !innerSpec.m_selectExprs.empty();
			// ⚠ …AND A SINGLE SOURCE THAT WALKS IS NOT ALONE IN ITS FROM (ReadWalks): its fields and its computed
			// outputs are spelled with its own name, the one BuildPageIR's chain spells them with. Bare, a walk
			// through the row's own reference made them ambiguous (-204, 2026-09-29). Empty otherwise — the
			// unqualified read it was.
			const ibString innerQual = ReadWalks(innerSpec, innerSort)
				? innerSpec.m_queryable->GetQueryTableName() : ibString();
			if (!innerSpec.m_selectCols.empty() || hasExprs || !innerSpec.m_dotWalks.empty()) {
				std::vector<ibQueryProjItem> proj;
				std::vector<std::shared_ptr<const ibBackendQueryColumn>> projected;      // …once each — see below
				std::vector<ibString>                    projectedNames;  // …under each NAME once — see below
				for (const auto& sc : innerSpec.m_selectCols) {
					std::shared_ptr<const ibBackendQueryColumn> col = sc.first;
					if (sc.second.IsEmpty())
						continue;   // an output with no name cannot be read by one

					// ⭐⭐ A COMPUTED OUTPUT IS SELECTED BY ITS NAME. `34 AS YTFDS`, `Amount * Rate AS X`,
					// anything the author wrote as an expression: it has no COLUMN behind it, and the
					// relation this projection wraps has ALREADY computed it under that very alias — so
					// the way to keep it is to name it, not to rebuild it.
					//
					// 🛑 IT WAS DROPPED HERE while the declaration went on PUBLISHING it (the publisher's
					// guards all pass for a null column), so the two halves disagreed about what exists —
					// the one thing both of their comments swear cannot happen. The reader then looked
					// for a name the statement never wrote: *"Field 'YTFDS_TYPE' not found in the
					// resultset"*, eight times per compose (measured 2026-08-24).
					if (col == nullptr) {
						proj.push_back(ibQueryProjItem{ ibColQ(ibString(), sc.second), sc.second });
						continue;
					}
					// ⚠ WHAT HAS NO FIELDS CANNOT BE PROJECTED. Asked as "what does the layout say this
					// column is made of" rather than as a question about its type: a column with slots
					// projects them, a column with none has nothing to write into a SELECT and is left
					// out (DeclareNamedResultAsCte leaves it out of the published set in the same
					// breath, so the two sides agree on what exists). This is what the `-206` was: a
					// name in the statement that no table had a field for.
					//
					// The alias is the column's PHYSICAL name plus the slot's ROLE — `fld1672_D`, not
					// `PointInTime_D`. Two reasons, and the second is why it is not the output name:
					//   * the role, because a COMPUTED column's fields belong to OTHER columns and
					//     share no base with it (the moment's date field is the DATE column's), so
					//     cutting a base off the field name would cut the wrong string;
					//   * the physical name, because it is `fld<metaId>` — unique per metatype. Two
					//     sources both publishing `Ref` (or `PointInTime`) would otherwise write the
					//     same alias twice, and the engine refuses the statement outright.
					// The reader spells the same pair, since the declared column carries that physical
					// name (ibCteQueryable::Field), so the two agree by construction.
					// ⚠ A COLUMN WHOSE FIELDS ARE SOMEBODY ELSE'S IS NOT PROJECTED — it says so itself.
					// The MOMENT lays out as the date's field and the reference's pair, and those two
					// project themselves under those very names; writing them again would put one alias
					// in the select list twice (`-104 … specified multiple times`, 2026-08-23). It needs
					// no projection: the read assembles it from the two the statement already carries.
					//
					// ⭐ …BUT IT IS STILL PUBLISHED. Not projected and not published are two different
					// answers, and giving the second one here is what made a declared moment vanish:
					// `unknown attribute 'PointInTime' on source 'q_sub0'`. DeclareNamedResultAsCte
					// publishes the COLUMN ITSELF once its parts are in this select list — so the outer
					// query may name it, and reading it lands on these very fields.
					// (A joined one is a composite's twin and lies in fields of its own: ibComposedQueryColumn::GetColumnKind.)
					if (col->IsSyntheticColumn())
						continue;

					// ⚠ …AND A COLUMN PROJECTED ONCE IS NOT PROJECTED AGAIN. The select list is a list of
					// OUTPUTS, and two outputs may stand over ONE column — the same field asked for twice,
					// under two names. Their aliases are built from the column's PHYSICAL name, so both
					// spell `fld<metaId>_TYPE` and the engine refuses the statement:
					// `-104 … column FLD1667_TYPE was specified multiple times for derived table Q_SUB0`
					// (measured 2026-08-24, a report that would not compose).
					//
					// The published set is deduped by the same rule (DeclareNamedResultAsCte), so the two
					// sides go on agreeing about what exists — which is the whole reason the synthetic
					// test above is written in both places.
					// ⭐ …AND "AGAIN" MEANS UNDER THE SAME NAME. One column may legitimately be projected
					// TWICE under two aliases (`Attribute2`, and `Attribute2 AS Attribute21`) — those are
					// two outputs, and the outer query may fold by either. What must not happen is the
					// same output written twice, which is the `-104` this guard was added for.
					//
					// 🛑 IT DEDUPED BY THE COLUMN ALONE, so the second alias was silently dropped from
					// the select list — and from the published set by its twin — while the outer query
					// went on naming it: *"unknown attribute 'Attribute21' on source 'q_sub0'"*, a report
					// that would not compose (measured 2026-08-24).
					const bool repeated = std::find(projected.begin(), projected.end(), col) != projected.end();
					if (repeated && std::find(projectedNames.begin(), projectedNames.end(), sc.second) != projectedNames.end())
						continue;
					projected.push_back(col);
					projectedNames.push_back(sc.second);

					// …and QUALIFIED by `innerQual` — the source's own name when it walks, empty otherwise. A join is
					// one source here too, the composite, whose twins cannot collide.
					//
					// ⭐ A REPEATED COLUMN SPELLS ITS ALIAS FROM THE OUTPUT NAME, not from `fld<metaId>`:
					// the physical name is already taken by the first projection of it, and two items of
					// one name is the very refusal above. The publisher declares the same spelling for it,
					// so the two sides keep agreeing.
					// 🛑⭐⭐ AND THE SPELLING IS THE ONE THE DECLARATION PUBLISHES — asked here the same way
					// it is asked there (DeclareNamedResultAsCte's `spelledByAlias`), because these two
					// are the halves that must agree about a name.
					//
					// `fld<metaId>` was chosen as "unique per metatype", and that is true of ONE table.
					// A declaration over a JOIN may read two tables of the SAME metatype — a sequence
					// beside its own borders, a register beside its totals — and then both sides write
					// `fld1563_D` into one select list: `-104 … column FLD1563_D was specified multiple
					// times for derived table Q_SUB0`. Give the alias instead and the collision cannot
					// happen: an author cannot name two outputs alike.
					//
					// ⚠ AND THE OUTER QUERY ALREADY ASKS BY THAT NAME. The publisher spells an
					// alias-read output `out_<alias>`, so a sort or a grouping over it wrote
					// `ORDER BY out_Warehouse_RRRef` against a select list carrying `fld1570_RRRef` —
					// `-206 Column unknown OUT_WAREHOUSE_RRREF`, on any joined report with a grouping
					// (measured 2026-09-18, the sequence's border beside its documents).
					//
					// The ROLE still names the field (`base + ibFieldSuffix`), never a cut of the
					// column's own field name — that is what a computed column's borrowed fields need,
					// and it is why this is a change of BASE and nothing else.
					//
					// Single-source declarations keep the physical spelling, which is what their reader
					// asks for (the lowering leaves such an output on its COLUMN, not on an alias) — a raw one too
					// (ProjectPlainColumn, 2026-12-21). A composite's output twin is called by the alias already
					// (`out_<alias>`) — its physical name IS that spelling.
					const bool spelledByAlias = repeated;
					const ibString base = spelledByAlias ? ibSqlAliasOf(sc.second) : col->GetPhysicalName();
					for (const ibColumnSlot& slot : DescribeColumnLayout(*col))
						proj.push_back(ibQueryProjItem{ ibColQ(innerQual, slot.m_name),
							slot.m_role == ibColumnRole::Raw ? base
							                                 : base + ibFieldSuffix(slot.m_role) });
				}

				// …AND THE COMPUTED OUTPUTS ARE **EVALUATED** HERE, not named.
				//
				// 🛑 Naming them was the first attempt and it refused one layer deeper: `-206 Column
				// unknown YTFDS` INSIDE the declaration (measured 2026-08-25). The premise was wrong —
				// the relation this wraps has not computed anything, because an ordinary read renders
				// `SELECT *` and the computed columns only ever enter a projection that someone writes.
				// This IS that projection, so it owes the expression itself.
				//
				// Lowered exactly as the ordinary projected read lowers it (BuildColumnExpr AS the
				// alias) — one way of writing a computed column, wherever it is written.
				// ⚠ …EXCEPT WHERE THE BODY HAS COMPUTED IT: a windowed root (WindowBeforeJoin) writes the
				// outputs inside itself, and evaluating them again here would compute the window twice. Asked
				// the way the body asked it, so the two agree.
				const bool computedInBody = WindowBeforeJoin(innerSpec, ibReadPageRequest(), innerSort);
				if (hasExprs) {
					for (const ibQueryColumnSelect& se : innerSpec.m_selectExprs) {
						if (se.m_alias.IsEmpty())
							continue;   // an output with no name cannot be read by one
						if (std::find(projectedNames.begin(), projectedNames.end(), se.m_alias) != projectedNames.end())
							continue;
						projectedNames.push_back(se.m_alias);
						// ⭐ A VALUE THAT IS SEVERAL FIELDS IS WRITTEN AS THEM, as the ordinary read writes it — and published
						// as them, by the same question (DeclareNamedResultAsCte). As one field, `ISNULL(Warehouse, …)` left
						// the declaration as the bytes of its key: garbage in a cell, or nothing (2026-12-26).
						if (computedInBody && ExprSpreadColumn(se.m_expr) == nullptr)
							proj.push_back(ibQueryProjItem{ ibColQ(innerQual, ibSqlAliasOf(se.m_alias)), ibSqlAliasOf(se.m_alias) });
						else
							AppendComputedOutput(proj, innerSpec.m_queryable, se, innerQual);
					}
				}

				// …AND THE OUTPUTS LIVE IN **THREE** LISTS, NOT TWO.
				//
				// 🛑 The note above records finding the second (`m_selectExprs`) after a computed output
				// was published and never written. There is a third — `m_dotWalks`, where SelectPath
				// records `Product.Parent AS ProductGroup` — and this loop did not know it either. So a
				// declaration over a query with dot-walk outputs published them and wrote NONE of them:
				// the relation joined `Catalog1005 AS dw2` for the walk and the SELECT list carried
				// four of the query's eight outputs. Sorting by one answered
				// `-206 Column unknown FLD1012_RRREF` (measured 2026-08-31); the rest — Date, Partner,
				// Warehouse — were simply absent, which nothing raised.
				//
				// ⭐ AND THEY ARE **LIFTED**, NOT RE-DERIVED — because BuildPageIR has already written
				// them, correctly, a few hundred lines up (the `resolvePath` projection): a walked field
				// is `dw2.fld1012_RRRef AS ProductGroup_RRRef` — qualified by the join the walk made,
				// spread over a reference leaf, one COALESCE where the reference is of several kinds. None of
				// that can be reconstructed from the alias alone.
				//
				// 🛑 I RE-DERIVED IT FIRST, and it refused exactly as the note above says it must:
				// `Date_TYPE AS Date_TYPE` names a column no table has, `-206 Column unknown DATE_TYPE`
				// (measured 2026-08-31) — the same shape as the `YTFDS` refusal recorded there six days
				// earlier, for the same reason. This projection owes the EXPRESSION; naming works only
				// for a column of the relation itself, which a walked field is not.
				//
				// ⚠ SO PROJECT OVER ITS **SOURCE**, not over it. Two stacked projections render as one
				// SELECT — the outer list wins and the inner is dropped — which is how the walked fields
				// went missing to begin with. Taking the items out and then reading from underneath says
				// the same thing the renderer would do, in the open.
				// 🛑⭐⭐ …AND THE PROJECTION IS NOT ALWAYS THE ROOT. This looked at `m_root` alone, so
				// it found the projection only when nothing stood above it — and BuildPageIR puts a
				// SORT on top the moment the body has an ORDER BY, which a declared read of a
				// register balance always does (its keyset order). The walked items were then sitting
				// one level down, untouched, while the list rebuilt below replaced them.
				//
				// MEASURED 2026-09-06 after three wrong fixes, by asking the three conditions
				// directly: `lift? dotWalks=1 root=3 isProject=0` — the walk was there, the root was a
				// Sort. That one line is what ended a long chase, and it should have been the first
				// move rather than the fourth.
				//
				// ⭐ SO THE WRAPPERS ARE WALKED THROUGH — Sort, Limit, Distinct all pass rows along
				// unchanged, and a projection under any of them is still this body's projection. The
				// slot is held by pointer so splicing it out relinks whoever owned it, rather than
				// only ever the root.
				std::shared_ptr<ibQueryRel>* slot = &innerIR.m_root;
				while (*slot != nullptr && (*slot)->m_kind != ibQueryRelKind::Project
					&& ((*slot)->m_kind == ibQueryRelKind::Sort
						|| (*slot)->m_kind == ibQueryRelKind::Limit
						|| (*slot)->m_kind == ibQueryRelKind::Distinct))
					slot = &(*slot)->m_input;

				if (!innerSpec.m_dotWalks.empty()
					&& *slot != nullptr && (*slot)->m_kind == ibQueryRelKind::Project) {

					const auto belongsToWalk = [&](const ibString& alias) {
						return std::any_of(innerSpec.m_dotWalks.begin(), innerSpec.m_dotWalks.end(),
							[&](const ibDotWalkColumn& dw) {
								// …matched against the SQL spelling, because that is the name the item
								// that was written carries (ibSqlAliasOf).
								const ibString sqlAlias = ibSqlAliasOf(dw.m_alias);
								return !sqlAlias.IsEmpty()
									&& (alias.IsSameAs(sqlAlias, false)
										|| alias.StartsWith(sqlAlias + ibT("_")));
							});
					};

					std::vector<ibQueryProjItem> lifted;
					for (const ibQueryProjItem& item : (*slot)->m_projection) {
						// The `*` item carries no alias — this projection enumerates instead of it.
						if (item.m_alias.IsEmpty() || !belongsToWalk(item.m_alias))
							continue;
						if (std::find(projectedNames.begin(), projectedNames.end(), item.m_alias) != projectedNames.end())
							continue;
						projectedNames.push_back(item.m_alias);
						lifted.push_back(item);
					}

					if (!lifted.empty()) {
						proj.insert(proj.end(), lifted.begin(), lifted.end());
						*slot = (*slot)->m_input;   // read from under the projection we just emptied
					}
				}

				if (!proj.empty())
					innerIR.m_root = ibProject(innerIR.m_root, std::move(proj));
			}

			ir.m_with.push_back(DeclaredQuery(named.m_name, innerIR.m_root));
			// …and anything IT declared travels with it, ahead of it: an engine reads the list top to
			// bottom, and a name must be declared before the query that mentions it.
			ir.m_with.insert(ir.m_with.end() - 1, innerIR.m_with.begin(), innerIR.m_with.end());
		}
	}

// External binds — EMPTY. The anchor keyset EMBEDS its values (ibConst for scalars, ibConstBlob for a reference
// key's real _RRRef blob) so a reference compares by BINARY, not a stringified param. Nothing rides a positional
// external param; the page is anchored entirely by the embedded predicate.
std::vector<ibValue> ibDbTableProvider::BuildExternal(const ibReadPageRequest& /*req*/,
	                                          const std::vector<ibQuerySortItem>& /*effective*/)
	{
		return std::vector<ibValue>();
	}

// --- attribute convenience adapters — the attribute IS a column, metaData is its own. The value
//     codec lives on the column-layout tier (ibColumnCodec); these adapters just supply the
//     attribute's own metaData. The plain SetValueColumn / GetValueColumn forwarders were inlined
//     to ibColumnCodec::WriteValue / ReadValue at their call sites — no second name for the tier.
void ibDbTableProvider::SetValueAttribute(const ibValueMetaObjectAttributeBase* attr, const ibValue& cValue, ibQueryStatement* statement, int& position)
{
	ibColumnCodec::WriteValue(*attr->GetQueryColumn(), attr->GetMetaData(), cValue, statement, position);
}

bool ibDbTableProvider::GetValueAttribute(const ibValueMetaObjectAttributeBase* attr, ibValue& retValue, ibQueryResult& result, bool createData)
{
	return attr->GetQueryColumn()->ReadValue(attr->GetPhysicalName(), attr->GetMetaData(), retValue, result, createData);
}

bool ibDbTableProvider::GetValueAttribute(const ibString& fieldName, ibFieldTypes fieldType,
	const ibValueMetaObjectAttributeBase* attr, ibValue& retValue, ibQueryResult& result, bool createData)
{
	return ibColumnCodec::ReadField(fieldName, static_cast<int>(fieldType), *attr->GetQueryColumn(), attr->GetMetaData(), retValue, result, createData);
}

// ==========================================================================
// Reference dot-walk target resolution — THE metadata home in the provider layer (moved here from
// ibRecordQueryable so the query-provider layer names no metadata). A single-target reference COLUMN
// resolves off `queryable`'s metadata context: the clsid KIND (bit-check, no metadata lookup) says
// reference, then metaData->GetTypeCtor vends the reference ctor and ctor->GetQueryable() the target
// queryable by VIRTUAL dispatch — NO cast, no RTTI on this dot-walk hot path. The base provider's default
// asks here (ibDbTableProviderInstance), so every provider answers alike. (docs/private/query-language-arc.md
// §22 dot-walk; kind-typing)
// ==========================================================================
std::shared_ptr<const ibBackendQueryable> ibDbTableProvider::ResolveReferenceTarget(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                                                    const std::shared_ptr<const ibBackendQueryColumn>& refColumn) const
{
	if (queryable == nullptr || refColumn == nullptr)
		return nullptr;
	// What the column HOLDS, not what it declares (GetTypeValueDesc): see ResolveReferenceTargets.
	const ibTypeDescription& td = refColumn->GetTypeValueDesc();
	if (td.GetClsidCount() != 1 || !td.ContainKind(ibClassKind_Reference))
		return nullptr;                                  // polymorphic / non-typed -> use ResolveReferenceTargets
	const ibMetaData* metaData = queryable->GetMetaData();
	if (metaData == nullptr)
		return nullptr;                                  // a temp / metadata-free source has no reference reconstruction
	const ibCtorMetaValueType* ctor = metaData->GetTypeCtor(td.GetFirstClsid());
	return ctor != nullptr ? ctor->GetQueryable() : nullptr;   // reference ctor -> target queryable (virtual dispatch, no cast)
}

// ALL reference targets of a COLUMN — one queryable per reference type in the column's (possibly
// composite) type. Loops the whole CLSID list: a composite "Catalog.A or Catalog.B" yields both
// queryables; a non-reference alternative (bit-check) and a target vending no queryable are skipped.
//
// ⚠ THE TYPES A VALUE HERE MAY BE, NOT THE DECLARATION (GetTypeValueDesc). They differ for a
// characteristic — an accounting register's analytics slot declares ONE class, the chart's
// characteristic, which is no reference and which no value carries. Asked by the declaration, every walk
// through the stored register's analytics was refused ("'AccountDimensionDr1' is not a single-target
// reference") while the same walk over its virtual tables, whose columns are typed by what they hold,
// answered (2026-09-17).
std::vector<std::shared_ptr<const ibBackendQueryable>> ibDbTableProvider::ResolveReferenceTargets(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                                                                  const std::shared_ptr<const ibBackendQueryColumn>& refColumn) const
{
	if (queryable == nullptr || refColumn == nullptr)
		return std::vector<std::shared_ptr<const ibBackendQueryable>>();
	return ReferenceTargetsOf(queryable->GetMetaData(), refColumn->GetTypeValueDesc());
}

// …the same answer for a TYPE a holder of fields already has in hand, with no column behind it (queryableFactory.h).
std::vector<std::shared_ptr<const ibBackendQueryable>> ReferenceTargetsOf(const ibMetaData* metaData, const ibTypeDescription& type)
{
	std::vector<std::shared_ptr<const ibBackendQueryable>> targets;
	if (metaData == nullptr)
		return targets;
	// ⭐ AN "ANY" — `CatalogRef`, `AnyRef` — names no table: it is every reference it admits, walked as the composite of
	// them all — the type with its barriers opened (ibOpenBarriers).
	for (const ibClassId& clsid : ibOpenBarriers(type, metaData).GetClsidList()) {
		if (!IsReference(clsid))
			continue;                                    // a non-reference alternative of the composite type
		// An application's reference has its own table.
		if (const ibCtorMetaValueType* ctor = metaData->GetTypeCtor(clsid))
			if (const std::shared_ptr<const ibBackendQueryable> q = ctor->GetQueryable())
				if (std::find(targets.begin(), targets.end(), q) == targets.end())
					targets.push_back(q);
	}
	return targets;
}

// The factory a query written on behalf of `metaData` resolves its sources through (queryableFactory.h) — asked
// here, where the application may be named, so the lowering and the constructor hold one and never its header.
ibQueryableFactory* GetSourceFactory(const ibMetaData* metaData)
{
	return metaData != nullptr ? metaData->GetSourceFactory() : nullptr;
}

// AN APPLICATION'S SOURCES AS ITS APPLICATION IS READ (queryableFactory.h) — the kinds in its tree's order
// (ibMetaGroupOrder: the charts before the registers), a kind's tables by name; a kind no metatype stands behind after
// them all. A namespace IS its metatype's name (ibMetaQueryDescriptor::GetNamespace); asked without raising. The
// platform's — made for this application, registered beside them — come apart, in the order they were made.
std::vector<ibQueryableSourceDescriptor*> ibMetaQueryableFactory::GetDescriptors(ibQueryableSourceKind kind) const
{
	const auto isPlatform = [this](const ibQueryableSourceDescriptor* descriptor) {
		return std::any_of(m_platformSources.begin(), m_platformSources.end(),
			[descriptor](const std::unique_ptr<ibQueryableSourceDescriptor>& source) { return source.get() == descriptor; });
	};

	std::vector<ibQueryableSourceDescriptor*> descriptors;
	if (kind != ibQueryableSourceKind::Platform) {
		struct ibKeyed {
			int                          m_order;
			ibString                     m_namespace;
			ibString                     m_name;
			ibQueryableSourceDescriptor* m_descriptor;
		};
		std::vector<ibKeyed> keyed;
		for (ibQueryableSourceDescriptor* descriptor : ibQueryableFactory::GetDescriptors(ibQueryableSourceKind::Application)) {
			if (isPlatform(descriptor))
				continue;
			const ibString ns = descriptor->GetNamespace();
			const ibCtorAbstractType* const metaType = ibValue::GetAvailableCtor(ns);
			keyed.push_back({ ibMetaGroupOrder(metaType != nullptr ? metaType->GetClassType() : 0), ns, descriptor->GetName(),
				descriptor });
		}
		std::stable_sort(keyed.begin(), keyed.end(), [](const ibKeyed& a, const ibKeyed& b) {
			if (a.m_order != b.m_order)
				return a.m_order < b.m_order;
			const int kinds = a.m_namespace.CmpNoCase(b.m_namespace);
			return kinds != 0 ? kinds < 0 : a.m_name.CmpNoCase(b.m_name) < 0;
		});
		for (const ibKeyed& one : keyed)
			descriptors.push_back(one.m_descriptor);
	}
	if (kind != ibQueryableSourceKind::Application) {
		for (const std::unique_ptr<ibQueryableSourceDescriptor>& source : m_platformSources)
			descriptors.push_back(source.get());
	}
	return descriptors;
}

// What a reference TO this table is — the class of its own empty reference. The empty reference is a word of the
// metaobject behind the source (ibRefMember), so this provider says it and nobody above has to.
ibClassId ibDbTableProvider::ResolveReferenceType(const std::shared_ptr<const ibBackendQueryable>& queryable) const
{
	ibValue emptyRef;
	return ResolveQueryConstant(queryable, ibRefMember::EmptyRef, emptyRef) ? emptyRef.GetClassType() : 0;
}

// `VALUE(Catalog.Goods.<member>)` — answered by the metaobject behind the source; a source with none has no constants.
bool ibDbTableProvider::ResolveQueryConstant(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                             const ibString& member, ibValue& out) const
{
	const ibValueMetaObjectGenericData* const meta = queryable != nullptr ? queryable->GetSourceMetaObject() : nullptr;
	return meta != nullptr && meta->ResolveQueryConstant(member, out);
}

size_t ibDbTableProvider::ParametersOneStatementTakes() const
{
	const std::shared_ptr<ibDatabaseLayer> driver = db_query;
	return driver != nullptr ? driver->GetDialect().m_maxParameters : 0;
}

// ⭐⭐ THE FLAT LIST IS IN HAND, AND ITS REFERENCES ARE TOLD WHAT THEY SAY. A reference leaves a row RAW —
// this table, this key, no row behind it — and travels raw through whatever the list goes into next.
// Whoever shows it asks it what it is, and asked one at a time each goes back for its own row: the
// payroll sheet of one month did that 40 053 times after its read had long finished (MEASURED
// 2026-09-12). Told here in one batch per table, every later copy of the value — the stitch, the fold,
// the sort, the printer — is the same object, already knowing what it says.
//
// ⚠ NOT BY WALKING THE LIST. The references are in the session's register already, filed as they were
// made, and the register answers which of them are still raw (ReadBatch). The list was scanned cell by
// cell for them before — three times for one sheet (read, stitched, sorted), some 300 ms a time.
void ibDbTableProvider::ReadReferences() const
{
	ibValueReferenceDataObject::ReadBatch();
}

// The one database provider, as the face names it (queryable.h): the default engine of a source, and whom the
// interface's defaults ask what only metadata knows. Stateless — the spec carries every per-query value.
ibBackendQueryProvider& ibDbTableProviderInstance()
{
	static ibDbTableProvider s_dbProvider;
	return s_dbProvider;
}

// ==========================================================================
// ibDbResultSource — the DB cursor MATERIALISATION: walk the L2-1 result, lift each column up
// through the provider's read rule. This is the DB provider's read side, so it lives here
// (moved out of queryProvider.cpp with the rest of ibDbTableProvider). (docs §22.4d)
// ==========================================================================
namespace {

// The default DB provider's column READ RULE — COLUMN-BASED: assemble the value off the column's
// type descriptor + the metadata context (a reference column rebuilds its object from the (clsid,
// blob) fields, an enum its variant), with NO static_cast to the attribute. A balances / hierarchy
// provider OVERRIDES this rule for its derived columns. (It was a free function beside this class;
// it is Value() below now, which also remembers each column's field name.)

// Physical scan — walks the L2-1 cursor; each column is lifted via the column-based read rule. It
// holds the metadata context (from the source's queryable) so a reference / enum column can
// reconstruct its value without the attribute. The materialisation lives here, over the L2-1 result.
class ibDbResultSource : public ibDataResultSource {
public:
	ibDbResultSource(ibQueryResult&& cursor, const std::shared_ptr<const ibBackendQueryable>& queryable)
		: m_source(queryable), m_cursor(std::move(cursor))
		, m_metaData(queryable != nullptr ? queryable->GetMetaData() : nullptr) {}

	bool Next() override { return m_cursor.Next(); }

	ibValue Value(const std::shared_ptr<const ibBackendQueryColumn>& col) const override {
		if (col == nullptr)
			return ibValue();
		// ONE ROAD FOR EVERY KIND — the column reads itself. This used to open with
		// `if (col->IsRawColumn())` and repeat the raw switch (guid out of sixteen bytes, a
		// single-target reference through its target) beside the same switch in the bind and in a
		// second reader; each copy had to remember the same facts. A raw column now carries that
		// itself (queryColumn.cpp), so this asks and does not test.
		//
		// ⚠ ITS NAME IS ASKED ONCE PER COLUMN, not once per cell. An attribute spells its field from its
		// number every time it is asked (`fld` + digits — a string made and freed), and a batch of
		// references asks it for every attribute of every row it reads (2026-09-12). The columns of one
		// result are a handful, so they are found by walking what is already known.
		ibValue v;
		col->ReadValue(PhysicalNameOf(col), m_metaData, v, m_cursor);
		return v;
	}

	// ⭐⭐ ASKED OF THE CURSOR, SO ASKED BY THE STATEMENT'S SPELLING.
	//
	// An output is named by its author (`AmountTurnoverDr`) and written under the projection's own
	// namespace (`out_AmountTurnoverDr`, see ibSqlAliasOf). This reader talks to the DATABASE, so it
	// must use the second; the RAM-backed twin (queryComposer.cpp) holds columns under the author's
	// name and correctly uses the first. One name each, decided by who is being asked.
	//
	// 🛑 THIS IS THE READER THE PREFIX FORGOT, and the failure was the silent kind it was introduced
	// to make loud: an accounting turnovers read got its row from the cursor, asked for the figure by
	// the author's name, received EMPTY, and the row — now carrying no figures at all — was dropped.
	// The report composed, with no error anywhere, and showed nothing (measured 2026-08-31 against a
	// base where Firebird returns the row for that very statement).
	//
	// ⚠ FOUND ONCE PER ALIAS — spelled, then looked up — and read by its index on every row after that.
	// ⭐ ONE DOOR, TWO SHAPES — and a CURSOR is where they really differ: a scalar output is one field read
	// by its index, a composite one is the SPREAD below reassembled from `<alias>_TYPE` / `_RTRef` / … .
	// Which it is, is what `col` says; nothing here guesses.
	ibValue Column(const ibString& alias, const std::shared_ptr<const ibBackendQueryColumn>& col = nullptr) const override {
		if (col != nullptr)
			return Spread(alias, col);

		for (size_t i = 0; i < m_aliasColumns.size(); ++i)   // by index — see PhysicalNameOf
			if (m_aliasColumns[i].first == alias)
				return m_aliasColumns[i].second > 0 ? m_cursor.GetValue(m_aliasColumns[i].second) : ibValue();
		const auto column = m_aliasColumns.emplace_back(alias, m_cursor.ColumnIndex(ibSqlAliasOf(alias))).second;
		return column > 0 ? m_cursor.GetValue(column) : ibValue();
	}

	// A dot-walk leaf that is a reference / enum / composite is projected as its FULL field spread under
	// `prefix` (<prefix>_TYPE/_RTRef/_RRRef/…) — reassemble the object value off those fields, exactly as a
	// normal metadata column reads. A non-matching join (empty / broken ref) leaves the fields null, so the
	// reassembly yields the type's empty value on its own.
	ibValue Spread(const ibString& prefix, const std::shared_ptr<const ibBackendQueryColumn>& col) const {
		if (col == nullptr)
			return ibValue();
		ibValue v;
		// …and the PREFIX is the statement's too, for the same reason as Column() above: the fields
		// being reassembled were written as `<sql alias>_TYPE / _RTRef / _RRRef`, so asking the cursor
		// under the author's prefix finds none of them and reassembles an empty value in silence.
		//
		// Spelled once per prefix, not once per cell: a reader asks for the same dot-walk on every row,
		// and building the alias each time stood in the stack samples of a report's read (2026-09-12).
		// ⚠ ONCE PER PREFIX, not once per the LAST prefix: a row of several composites asks them in turn, and
		// one remembered spelling was spelled again for every cell — 14.5 % of query 9 read back out of the
		// memory space (2026-11-18).
		col->ReadValue(SpellingOf(prefix), m_metaData, v, m_cursor);
		return v;
	}

private:
	// The statement's spelling of a dot-walk prefix — walked by index from the one after the last, as PhysicalNameOf
	// below: a row asks its prefixes in the same order every time.
	const ibString& SpellingOf(const ibString& prefix) const {
		const size_t count = m_spellings.size();
		if (count > 0) {
			const size_t next = m_lastSpelling + 1 < count ? m_lastSpelling + 1 : 0;
			if (m_spellings[next].first == prefix)
				return m_spellings[m_lastSpelling = next].second;
			for (size_t i = 0; i < count; ++i)
				if (m_spellings[i].first == prefix)
					return m_spellings[m_lastSpelling = i].second;
		}
		m_spellings.emplace_back(prefix, ibSqlAliasOf(prefix));
		m_lastSpelling = m_spellings.size() - 1;
		return m_spellings.back().second;
	}

	// Walked BY INDEX, and from the one after the last: a batch reads the same columns in the same order
	// row after row, and a range-for makes two iterators per call — a lock each, in a checked build.
	const ibString& PhysicalNameOf(const std::shared_ptr<const ibBackendQueryColumn>& col) const {
		const size_t count = m_physicalNames.size();
		if (count > 0) {
			const size_t next = m_lastPhysical + 1 < count ? m_lastPhysical + 1 : 0;
			if (m_physicalNames[next].first == col)
				return m_physicalNames[m_lastPhysical = next].second;
			for (size_t i = 0; i < count; ++i)
				if (m_physicalNames[i].first == col)
					return m_physicalNames[m_lastPhysical = i].second;
		}
		// ⭐ THE SOURCE NAMES THE COLUMN — a caller holds the columns it built its query from, and a composite projected a
		// leaf's fields under its twin's name; the codec reads `<name><suffix>` for whatever name it is handed.
		m_physicalNames.emplace_back(col, m_source != nullptr ? m_source->GetPhysicalName(col) : col->GetPhysicalName());
		m_lastPhysical = m_physicalNames.size() - 1;
		return m_physicalNames.back().second;
	}

	// The source — which names a column's fields (GetPhysicalName), and, a composite over copies, holds the space of the
	// base in memory the read runs in: declared BEFORE the cursor, so the cursor lets the space's connection go first.
	std::shared_ptr<const ibBackendQueryable> m_source;
	mutable ibQueryResult m_cursor;   // mutable: ibQueryResult::GetValue is non-const (observational read)
	const ibMetaData*     m_metaData; // the source's metadata context (reference / enum reconstruction)
	// Each dot-walk prefix asked for and its SQL spelling — a DEQUE, so a spelling handed out stays where it is.
	mutable std::deque<std::pair<ibString, ibString>> m_spellings;
	mutable size_t                                    m_lastSpelling = 0;
	// What each column this result was asked for is called in the statement — and, for an aliased
	// output, where the statement put it. A DEQUE, so a name handed out stays where it is while the
	// next column is added.
	mutable std::deque<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibString>> m_physicalNames;
	mutable size_t                                                                       m_lastPhysical = 0;
	mutable std::vector<std::pair<ibString, int>>                                        m_aliasColumns;
};

} // namespace

// ibDataQueryResult — the DB-cursor backing ctor (the RAM ctor + dtor / move / accessors live in
// queryComposer.cpp, where the RAM source is). The selection hides which backing it holds.
ibDataQueryResult::ibDataQueryResult(ibQueryResult&& cursor, const std::shared_ptr<const ibBackendQueryable>& queryable)
	: m_source(std::make_shared<ibDbResultSource>(std::move(cursor), queryable))
{
}
