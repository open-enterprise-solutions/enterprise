#ifndef __QUERY_COLUMN_H__
#define __QUERY_COLUMN_H__

// ibBackendQueryColumn — the column counterpart of ibBackendQueryable: ONE logical,
// typed field of a queryable. It is a PURELY L3 descriptor —
//   name      : the logical column name (the requisite the script names),
//   physical  : the base physical column (db field name) it maps to,
//   type      : its ibTypeDescription (CLSIDs + number / string / date qualifiers).
// That is all L3 needs to reason about a column (projection, validation, virtual
// tables). The physical multi-column split (TYPE / _N / _S / _RRRef) and the value
// binding are LOWERING — derived from (physical, type) below the L3 surface, never
// on this interface. No statement, no cursor, no positions here.
//
// Lives in its OWN light header (only typeDescription.h) so the fundamental
// attribute metaobject can name it without dragging in the full queryable.h (and
// model.h) weight.
//
// ⚠ THE COLUMN OF A QUERY, AND OF NOTHING ELSE — it lives on shared_ptr; a source's column is a facade over a
// runtime value, and the two do not meet (Max, 2026-11-09: "two different worlds"). An attribute is not one of
// these — it HOLDS one, ibValueMetaObjectAttributeBase::ibMetaAttributeColumn, because the attribute lives under
// the runtime's own reference count, and two counts over one object each believe they may destroy it
// (docs/private/ownership-authority.md). Every tier below the L3 door meets a plain ibBackendQueryColumn and
// knows nothing about where it came from.
//
// It answers the questions a person's view asks — a synonym, a picture, availability — ITSELF: an attribute's
// through its bridge, an alias's through the column it stores.

#include "backend/backend.h"                       // BACKEND_API
#include "core/description/typeDescription.h"      // ibTypeDescription (the column's L3 type)
#include "core/description/pictureDescription.h"   // ibPictureDescription — the column's picture, by its number (GetColumnPicture)
#include "core/query/queryBalanceRole.h"            // ibBalanceRole — what a column is in a balance (GetBalanceRole)
#include "backend/databaseLayer/columnType.h"     // ibColumnType — the canonical type a column's field declares

#include <memory>   // shared_ptr — a column is born held and handed out as it is held (see below)
#include <vector>

// The role a physical field plays in a logical column's spread (an L3 layout concept — L2 never sees
// it). Declared HERE, with the column, because it is the column that answers with these
// (ibBackendQueryColumn::DescribeLayout below); the layout tier reads them from this header.
enum class ibColumnRole : uint8_t {
	Raw,             // a raw physical column — its own single field, type carried by the column
	Discriminator,   // _TYPE  — the variant type tag
	Boolean,         // _B
	Number,          // _N
	Date,            // _D
	String,          // _S
	Enum,            // _E
	Guid,            // _G     — an identifier: sixteen bytes, as a reference's key keeps them
	ReferenceType,   // _RTRef — the reference target's clsid (BIGINT)
	ReferenceId,     // _RRRef — the reference value (pure guid blob; type is _RTRef)
	Schedule,        // _SCH   — a JobSchedule, serialised whole (blob); see ibFieldTypes_Schedule
	TypeDescription, // _TD    — a type description, serialised whole (blob). Same reasoning as the
	                 //          schedule: what it carries is a SET OF ADMISSIBLE TYPES with their
	                 //          qualifiers, and nothing filters on it in SQL — so spreading it into
	                 //          columns would buy a predicate nobody writes and cost an ALTER every
	                 //          time the type system grows. It is read to NARROW a value, in memory.
	Value            // _V     — a value as its NODE (blob): the last field of a column that declares no type
	                 //          (a table a script filled, a nested query's untyped output), laid out as the
	                 //          widest composite — it holds what has no field of its own there: an object, a
	                 //          member of an enumeration, a schedule. Like the two above, the base keeps its
	                 //          bytes and nothing else — the codec writes the node and reads it back against
	                 //          the application (its bytes by SetParamBlob and GetResultBlob).
};

// One physical field of a logical column (the layout decomposition unit). Its DEFAULT is not here: it is what the
// column's write puts in the field for the value a fresh row holds (CreateValue), asked where the DDL is written
// (structureBatch.cpp).
struct ibColumnSlot {
	ibString     m_name;                       // physical column name (base + suffix)
	ibColumnRole m_role    = ibColumnRole::Raw;
	ibColumnType m_type;                       // canonical type for DDL (MapType -> dialect SQL)
	bool         m_notNull = false;
	bool         m_severalTypes = false;       // a ReferenceType's: the rows hold references of several types (ColumnSortFields)
};

// ibFieldTypes — the persisted VARIANT TAG stored in a composite column's _TYPE field: which of
// the column's allowed types the row actually holds. The L3 column vocabulary, shared by the
// layout tier, the value codec and the (forwarding) attribute. Moved here out of the heavy
// attribute header so the tier can speak it without dragging the metadata class in.
enum ibFieldTypes {
	ibFieldTypes_Empty = 0,
	ibFieldTypes_Boolean,
	ibFieldTypes_Number,
	ibFieldTypes_Date,
	ibFieldTypes_String,
	ibFieldTypes_Null,
	ibFieldTypes_Enum,
	ibFieldTypes_Reference,
	// A SCHEDULE (JobSchedule) — a value object stored whole, in its own blob field. It is here
	// rather than folded into one of the tags above because it is neither a primitive nor a
	// reference: nothing points at it, it has no row of its own, and it is read back by
	// deserialising the blob. The tag is APPENDED, never inserted — it is persisted in every
	// composite column's _TYPE field, so a renumbering would re-read old rows as another type.
	ibFieldTypes_Schedule,
	// A TYPE DESCRIPTION — the same shape as the schedule: a value object stored whole in its own
	// blob field, neither primitive nor reference. It carries a SET OF ADMISSIBLE TYPES with their
	// qualifiers (a characteristic's own Type) and is read back by deserialising the blob.
	//
	// APPENDED AT THE END for the reason stated above — these values are persisted in every
	// composite column's _TYPE field, so inserting one renumbers every tag after it and old rows
	// start reading as a different type.
	ibFieldTypes_TypeDescription,
	// A VALUE KEPT AS ITS NODE in the _V field of a column that declares no type — one with no field of its own there
	// (ibColumnRole::Value) — or an object no column has a field for (TagForValue). Appended, as above.
	ibFieldTypes_Value,
	// AN IDENTIFIER — a field's own, that no reference points by: sixteen bytes, compared and sorted by the base. Appended, as above.
	ibFieldTypes_Guid,
};

// (ibSQLField — the structured "_TYPE + per-type field" projection — is REMOVED. Its analog is the
//  column-layout tier: DescribeColumnLayout (slots) / ColumnFieldNames / ColumnFieldList. The enum
//  ibFieldTypes above stays — it is the persisted _TYPE discriminator value, used by the codec.)

// ⭐⭐ A COLUMN IS BORN HELD — `std::make_shared` — AND IS HANDED OUT AS IT IS HELD:
// `std::shared_ptr<const ibBackendQueryColumn>`, from the source that publishes it to whatever keeps it.
//
// A raw pointer to it is a holder somebody is missing (Max, 2026-11-16). Eight different owners stood behind one
// `const ibBackendQueryColumn*` — the application, the run, a wrapper, a static cache — and the side doors grew
// for each one that crashed: a source asked "did you mint this, then give me its storage" (ShareColumn), an
// output column carried its owning twin beside the bare one (m_ownedCol), a column kept a weak reference to its
// own control block for whoever had only the bare pointer. With nothing handed out bare, none of them is needed.
// (docs/private/ownership-authority.md § 7)
class BACKEND_API ibBackendQueryColumn
{
public:
	virtual ~ibBackendQueryColumn() = default;

	// Logical identifier — what a script / the L4 parser refers to.
	virtual ibString GetName() const = 0;

	// Display caption. Defaults to the logical name; an attribute's column answers with the attribute's synonym, a
	// view's with the caption it was published with.
	virtual ibString GetSynonym() const { return GetName(); }

	// Tooltip / comment. Empty by default; an attribute's column answers with the attribute's.
	virtual ibString GetComment() const { return ibEmptyString; }

	// Base physical column (db field name). The lowering derives the actual
	// per-type physical columns from this plus the type description.
	virtual ibString GetPhysicalName() const = 0;

	// The column's L3 type — CLSIDs + number / string / date qualifiers. The single source of
	// "what this column holds".
	virtual ibTypeDescription& GetTypeDesc() const = 0;

	// WHAT A VALUE HERE MAY BE — what the storage lays out and a dot-walk branches into: a characteristic's chart's
	// own references. The same object for every ordinary column.
	virtual ibTypeDescription& GetTypeValueDesc() const { return GetTypeDesc(); }

	// Is the column THERE — a deleted or access-denied field is not: the schema does not keep it, and nothing lists it.
	virtual bool IsAllowed() const { return true; }

	// Is it AVAILABLE in this base — a feature option's question, and NOT IsAllowed: a column that is not
	// available is read and written like any other, and only what is computed from it is not shown (IsExprAvailable).
	virtual bool IsAvailable() const { return true; }

	// WHAT IT IS IN A BALANCE (ibBalanceRole) — answered by the view that published it; an ordinary column is an
	// ordinary value. And, for a PERIOD, its SENIORITY — the smaller is compared first; a query's own `ROLE PERIOD n`
	// counts first, a source orders its own after those (ibSourcePeriodRank); 0 = unranked.
	virtual ibBalanceRole GetBalanceRole() const { return ibBalanceRole::None; }
	virtual int GetPeriodRank() const { return 0; }

	// …AND THE FIELD IT STANDS FOR, one the application declared (ibTempColumn::StandsFor) — answered by whoever published
	// it too: a nested query's column over a field of the rows it reads. Null (the default): a field itself — or one joined
	// to those rows, walked to or computed. Never told by its name: two readings of one table spell a field alike.
	virtual std::shared_ptr<const ibBackendQueryColumn> GetDeclaredColumn() const { return nullptr; }

	// THE COLUMN'S OWN PICTURE — asked of the column, never deduced by the reader. The default is the plain ATTRIBUTE
	// picture, so a column that stands behind no metaobject (a view's, a temp table's) is dressed too; an attribute's
	// column answers with the attribute's. A NUMBER, NOT AN IMAGE — whoever draws it makes its own image from it.
	// Body in metaAttributeObject_res.cpp, beside the picture it names: this header must not pull the metadata tree in.
	virtual ibPictureDescription GetColumnPicture() const;

	// The column's id WITHIN its source/model — the key its source reads a value by.
	// For a DB / attribute column this IS its application's metaId as a number (a package's
	// attribute added to the application's object is told from the object's own); for a computed / temp column it
	// is the source's own internal unique id ("source id") — whatever the queryable
	// keys its rows by. The point: each column self-describes its read key, so a model
	// (RAM) read is GetValueByMetaId(col->GetColumnId()) with NO attribute resolution —
	// and a non-metaobject temp column fits the same shape. UNIQUE PER COLUMN (a
	// resource's Balance vs Turnover have distinct model ids, though one metaId).
	virtual ibQueryId GetColumnId() const = 0;

	// ⭐⭐ …AND AN ID NOTHING DECLARED IS A NEGATIVE ONE — the sign carries the classification.
	//
	// The id above is an APPLICATION number wherever a metaobject stands behind the column: the
	// metadata tree hands those out, and they are positive and small. A query also needs ids for
	// columns nothing declared — an aggregate's figure, a computed projection, a second reading of one
	// table — and those are minted NEGATIVE, so no query column can ever be mistaken for a declared
	// one. (They are handed out by the DOOR that assembles the query — ibDataQueryBuilder — because
	// minting is a property of building a query, not of being a column. This is the reading side.)
	//
	// 🛑 They used to be carved out of the POSITIVE space in bands (0x4000'0000 aggregates,
	// 0x5000'0000 minted columns, 0x6000'0000 subquery folds, 0x7000'0000 stitch outputs), and that
	// bookkeeping had already failed twice by 2026-09-06: one band held TWO tenants, `ibMetaId` was a
	// signed int so 0x7000'0000 was the last band there is, and I walked into an occupied one adding a
	// fifth. A map of bands has to be READ before every addition, and nothing makes anybody read it.
	// The sign does what the map was trying to do, structurally (Max, 2026-09-06).
	//
	// ⭐⭐ A COLUMN NOBODY DECLARED SAYS SO BY ITS SIGN — and the KIND is stamped on BY THE COLUMN.
	//
	// Whoever makes such a column hands in a plain ordinary number — the id of the column it stands for,
	// a position it is already walking, a running count of its own. The synthetic column then STORES it with
	// its own kind composed onto it, because the class is the thing that knows which kind it is
	// (Max, 2026-09-06: *"the synthetic takes an id in its argument, and when it stores it, it adds
	// its own kind"*). The result is negative, so no minted id can ever be an application number.
	//
	// 🛑 This replaced five hand-carved BANDS in the positive space — one of which already held two
	// tenants, against a ceiling made by the sign bit. A band map has to be READ before every
	// addition and nothing makes anybody read it; I walked into an occupied one adding a sixth.
	//
	// ⚠ Nothing is decoded back out. Where such an id is read, what it stands for is known from where
	// the reader is standing.
	enum class SyntheticKind : unsigned {
		Output = 1,   // an output of the query with no declared column behind it
		Alias,        // a twin — a second reading of one table (ibAliasColumn)
		Stitch,       // made while a result is assembled: a repeated select entry, a computed projection
		Aggregate,    // the slot a fold's figure lands in when it cannot roll into its input's column
		GroupKey,     // a computed GROUP BY key — grouped by an expression, so it has no column
		Subquery,     // what a nested query publishes for its own folds and walks
		Derived,      // a register surface's own column — a figure, a coarser period projection

		// 🛑 AND THAT IS THE LAST ONE. A minted id's lowest octal digit is its kind, and 0 is the floor
		// mark of a chain (and a settings table's, valueComposerSettings.cpp), so the kinds are 1..7 and
		// `Derived` is the seventh. AN EIGHTH COSTS A WIDER DIGIT, and that renumbers every id already
		// composed — nothing persists them, so it is a recompile rather than a migration, but every
		// hardcoded expectation in the tests moves with it. Before adding one, ask whether the thing
		// being numbered is really a new KIND or an existing one over a different body.
	};
	// ⭐⭐ THE VALUE GOES IN AS IT IS — ordinary or already synthetic — AND A NEW ONE COMES OUT
	// (Max, 2026-09-06: *"you take the value, feed it into the kind as it is — synthetic or ordinary —
	// and get a new one"*). Which is what a THIRD reading of one table needs: it wraps the second, the
	// second wraps the first, and each link is a new number without anybody counting anything.
	//
	// ⭐⭐ EXACT WHILE IT FITS — a mixed radix, the kind the LOW digit and the value the high ones. A
	// value already synthetic (negative) grows by one digit; an ordinary one gets a 0 digit first, the
	// FLOOR MARK, since no kind is 0: `[body][0][kind₁][kind₂]…` reads one way only, and two equal
	// numbers mean an equal body AND an equal chain. Without the mark the body's own low digit read as
	// one more stamp — `Alias(Alias(col 2)) == Alias(col 18) == -146`, 2876 such pairs over ids 0..2000
	// at depths 1..4, and a row is a `std::map<ibQueryId, ibValue>` (queryRamTable.h), so the second
	// column simply landed in the first one's cell (Max, 2026-09-09: *"let it understand that this is
	// the second group, and it just adds a third, so that we cannot have repeating numbers"*).
	//
	// ⭐⭐ …A HASH PAST IT (Max, 2026-12-09). Every exact stamp multiplies, so a chain has a ceiling, and a
	// package's id (56 bits) meets it: a register's derived column over it (`owner × 32 + no`, then ×64)
	// would overflow into the positive half, where a number reads as a declared attribute. So a stamp
	// that would reach 2^62 is hashed instead — FNV-1a 64 over the value's eight bytes and the kind, a
	// class id's hash (clsid.h) — into [2^62, 2^63): bit 62 set, which no exact id has. A hash does not
	// grow: any depth, any body. Two numbers meet only there, and only by chance — one in 2^59 a pair of
	// one kind. Either way the kind stays the lowest octal digit, so a settings table's id (a multiple of
	// 8) stands clear of every minted one.
	//
	// ⚠ So `id + 1` is NOT "the next value of this kind" — it is another KIND. Whoever numbers a run
	// of these composes each one (`SyntheticId(kind, i++)`), never increments a composed id.
	static constexpr unsigned kSyntheticKinds = 8;   // the radix: kinds 1..7, plus 0 as the floor mark
	static constexpr ibQueryId SyntheticId(SyntheticKind kind, ibQueryId value) {
		constexpr std::uint64_t hashed = std::uint64_t(1) << 62;   // the exact ids stay below it, the hashed ones above
		const std::uint64_t digit = static_cast<std::uint64_t>(kind);
		const std::uint64_t magnitude = value < 0 ? 0 - static_cast<std::uint64_t>(value) : static_cast<std::uint64_t>(value);
		// already a chain — one more digit on top of it; an ordinary number — the floor mark first, then the kind
		const std::uint64_t scale = value < 0 ? kSyntheticKinds : kSyntheticKinds * kSyntheticKinds;
		if (magnitude <= (hashed - 1 - digit) / scale)
			return -static_cast<ibQueryId>(magnitude * scale + digit);

		std::uint64_t hash = 0xCBF29CE484222325ull;   // FNV-1a 64 — the offset and the prime of ib_clsid_hash
		for (unsigned int i = 0; i < sizeof(value); ++i) {
			hash ^= (static_cast<std::uint64_t>(value) >> (8 * i)) & 0xFFu;
			hash *= 0x100000001B3ull;
		}
		hash ^= digit;
		hash *= 0x100000001B3ull;
		return -static_cast<ibQueryId>(hashed | ((hash >> 5) << 3) | digit);
	}
	static bool IsSyntheticId(ibQueryId id) { return id < 0; }

	// (The column's value-field split — a composite / variant / reference column expands to several
	// physical fields — is NOT a column method: it is the tier free function ColumnValueFields(col)
	// over DescribeColumnLayout (columnLayout.h), metadata-free, asked only by the DB provider. The
	// column stays a pure descriptor; value materialization / binding stays on the queryable.
	// docs/private/query-language-arc.md §22.4b)

	// (No per-column primary-key flag: a source's uniqueness key is owned by the QUERYABLE —
	// ibBackendQueryable::GetPrimaryKeyColumns is the ONE authority for both the write UPSERT
	// match AND the auto-join self-reference key (a record's data-reference); the uuid read keyset
	// is GetPrimaryKeyColumns. The column stays a pure typed descriptor. docs/private/query-language-arc.md §22.1)

	// Is this a RAW (direct) physical column — addressed by its concrete field name with NO
	// metadata translation (no TYPE/_N/_S/_RRRef expansion, no SetValueAttribute decomposition)?
	// A metadata attribute returns false (it IS translated); ibBackendColumnRawDB returns true. The
	// provider uses this to decide: bind the value straight (raw) vs decompose it (attribute).
	// (docs/private/query-language-arc.md §22)
	// ⭐⭐ WHAT KIND OF COLUMN THIS IS — one question, one answer.
	//
	// It used to be a bit (`IsRawColumn`), and a second bit was about to be added beside it. Two bits
	// admit a combination that means nothing (raw AND assembled), and every reader would have had to
	// know which to ask first. A column is one of these and cannot be two:
	//
	//   Composite — a metadata column: `_TYPE` plus a field per admissible type, spread and reassembled
	//               by the codec. The ordinary case, and the default;
	//   Raw       — ONE physical field carrying its own declared type, no tag (a row key, a tabular
	//               section's owner reference); it reads and binds itself;
	//   Computed  — an output that exists only in a result: an aggregate, an expression, a dot-walk
	//               leaf minted under an alias. Nothing stores it and nothing declares it — it is read
	//               back BY NAME from the cursor;
	//   Synthetic — NO field of its own: it is MADE of other columns, and THEY write its fields. A
	//               document's MOMENT is the date plus the reference. It is never projected and never
	//               published — writing those fields again puts one alias in a select list twice
	//               (`-104 … specified multiple times`), and declaring it names a field nothing wrote
	//               (`-206 Column unknown`); we hit both in one day. It still HAS a layout, because a
	//               sort and a comparison are built from it, and it reads itself out of those fields.
	enum class Kind { Composite, Raw, Computed, Synthetic };
	virtual Kind GetColumnKind() const { return Kind::Composite; }

	bool IsRawColumn()       const { return GetColumnKind() == Kind::Raw; }
	bool IsSyntheticColumn() const { return GetColumnKind() == Kind::Synthetic; }

	// ⭐⭐ HOW THIS COLUMN LIES IN THE DATABASE — the physical fields it occupies, in bind order.
	//
	// The default derives them from (physical name, type): `<name>_TYPE`, then a slot per primitive
	// the type admits, then the reference pair. That is where every field spelling comes from — the
	// DDL, the projection, the sort keys, the keyset anchor and the codec all read this one answer.
	//
	// A column whose data lies in OTHER columns overrides it: a document's MOMENT is the date
	// followed by the reference, so it answers with their layouts, one after the other, and sorting
	// by it is sorting by the date and then by the identifier — through the very machinery that
	// already sorts a reference by its own two fields. Nothing new is taught to anybody.
	virtual std::vector<ibColumnSlot> DescribeLayout() const;

	// ⭐⭐ HOW THIS COLUMN IS READ OUT OF A RESULT — asked OF THE COLUMN, answered by the codec.
	//
	// The default is what every ordinary column has always done: the value codec reads the `_TYPE`
	// tag and takes the field for it (ibColumnCodec::ReadValue, body in provider/database/columnCodec.cpp). Nothing
	// about that changes, and there is one such branch, not one per caller.
	//
	// What changes is WHO IS ASKED. A caller no longer names the codec; it asks the column, and a
	// column that is not stored the ordinary way overrides this and reads itself — a synthetic column
	// has no tag of its own and assembles its value from the columns it is made of. The default stays
	// the default, so nothing that reads a stored column pays for the possibility.
	virtual bool ReadValue(const ibString& fieldName, const class ibMetaData* metaData,
	                       class ibValue& retValue, class ibQueryResult& result, bool createData = false) const;

	// …AND THE WRITE, THE SAME WAY. The pair belongs together: a value bound by the default lands in
	// exactly the fields the default read takes it back out of, so a column that changes one and not
	// the other would be storing what it cannot read. The default is the codec (BindWriteValue); a
	// column with nothing of its own to store overrides it and binds nothing — a moment is READ out of
	// the date and the reference and WRITTEN by writing those, which is what already happens.
	// Into an L2 statement — a template (ibQueryStatement) or the rows of a batch (ibBatchInsert is one).
	virtual void BindValue(class ibQueryStatement& statement, const class ibMetaData* metaData,
	                       const class ibValue& value, int& position) const;

	// ⭐⭐ THE RAW DB COLUMN THIS ONE *IS*, or null — asked instead of casting on IsRawColumn().
	//
	// `GetColumnKind() == Raw` says what a column is LIKE; five places read it as "so it is an
	// ibBackendColumnRawDB" and static_cast on the strength of that. The two are not the same
	// statement, and the day they parted was the day a column began STANDING FOR another one: an
	// aliased reading of a table forwards every question about the data to the column it aliases —
	// including this one — while being a different class entirely. The cast would then read a
	// RawType out of an object that has none, silently.
	//
	// So the question is asked OF THE COLUMN and answered by whoever can: the raw column with itself,
	// a forwarding one with what it stands for, everybody else with null. A cast cannot be wrong when
	// there is no cast.
	virtual const class ibBackendColumnRawDB* AsRawColumn() const { return nullptr; }

	// ⭐ A VALUE OF THIS COLUMN — the type factory's pair, repeated (ibBackendTypeApplicationFactory): of its type
	// (GetTypeValueDesc), made by its application (GetMetaData). A column over an attribute answers as its attribute
	// does, through the bridge (ibValueMetaObjectAttributeBase::CreateValue — a feature option's initial value); one
	// that stands for another, as that one. What a fresh row holds is what a field nobody wrote is created holding: its
	// DEFAULT, the column's own write of this value (structureBatch.cpp).
	//
	// ⚠ LAST IN THE CLASS ON PURPOSE — a virtual inserted among the others renumbers every slot after
	// it. New optional virtuals go here.
	virtual class ibValue CreateValue() const;                                // a fresh value, as a new row holds it
	virtual class ibValue AdjustValue() const;                                // the type's empty
	virtual class ibValue AdjustValue(const class ibValue& varValue) const;   // a value narrowed to the type

	// …and the application it is a column of — what makes its type's values. Every column says whose it is: an
	// attribute's, its attribute's; one that stands for another, that one's; one the engine makes, the one it was made with.
	virtual const class ibMetaData* GetMetaData() const = 0;
};

// ==========================================================================
// ibBackendColumnRawDB — a DIRECT physical column: a concrete db field named AS-IS, no metadata
// behind it and no translation. Lets the door address a real column straight (the row-key
// uuid; a balance's computed qty_balance) through the SAME ibBackendQueryColumn interface as
// a metadata attribute. The PHYSICAL TYPE is carried by the column itself (its RawType), so
// the provider binds it with no value-type guessing — use the typed factories below, which make
// it held, as every column is born.
// The uniqueness key is the queryable's concern, not the column's. (docs §22)
// ==========================================================================
class BACKEND_API ibBackendColumnRawDB : public ibBackendQueryColumn
{
public:
	// How the provider binds the raw value — fixed by the concrete factory, not the value.
	// Reference is the FIXED reference-key binary (_RRRef = pure [guid 16], indexable; type is the _RTRef column); Blob is a
	// VARIABLE-length blob (a register's rowData). Guid / Blob / Reference are the schema-scaffold types
	// so the structure builder can create those columns through this same column interface, no ibDdlColumn.
	enum class RawType { String, Number, Reference, Date, Boolean, Guid, Blob };

	// `modelId` gives the column an IDENTITY. Zero (the default) means "scaffold": a field created
	// with its table and never migrated — a row key, a blob of packed data. A non-zero id makes it
	// a column the schema differ can track, so it can be ADDED to or DROPPED from an existing
	// table. A derived table's accumulating columns need that: they appear and disappear as the
	// metaobject gains and loses resources, and without an identity the differ cannot see either.
	ibBackendColumnRawDB(const ibString& field, RawType type, ibQueryId modelId = 0)
		: m_field(field), m_type(type), m_modelId(modelId) {}

	// ⭐ TWO NAMES WHERE THEY DIFFER, one where they do not. A scaffold column is its own field and
	// says so under one name. A column PUBLISHED to a query is a different case: `Ref` is what an
	// author writes, `uuid` is what the table keeps, and handing the storage spelling out as the
	// name puts the physical schema into the field tree — the exact mistake the register's view
	// columns were fixed for.
	ibString              GetName()         const override { return m_name.IsEmpty() ? m_field : m_name; }
	ibString              GetPhysicalName() const override { return m_field; }
	ibTypeDescription&    GetTypeDesc()     const override { return m_typeDesc; }   // interface returns a non-const ref
	ibQueryId              GetColumnId()      const override { return m_modelId; }   // 0 = scaffold, never diffed
	Kind                  GetColumnKind()   const override { return Kind::Raw; }
	// …and it IS one, which is the whole of the answer nobody else can give.
	const ibBackendColumnRawDB* AsRawColumn() const override { return this; }
	// Whose type it holds: a reference's (Reference), the application it was made with; a primitive's, none — the
	// value registry makes one by itself (ibValueTypeDescription::AdjustValue).
	const ibMetaData*     GetMetaData()     const override { return m_metaData; }

	RawType               GetRawType()      const { return m_type; }   // the provider's bind selector
	// The declared width: a string's length, a number's PRECISION. 0 = "no reason to say", and the
	// layout tier then answers with its default.
	unsigned int          GetRawLength()    const { return m_length; }
	unsigned int          GetRawScale()     const { return m_scale; }

	// Convenience makers — read cleaner than naming the enum at the call site, with no extra
	// type to maintain (these are static factories, not subclasses). One per RawType.
	// ⭐ A WIDTH, WHERE THE COLUMN HAS A REASON TO NAME ONE. Zero = the default (255), which is right
	// for a scaffold column nobody indexes. It is NOT right for a column an INDEX stands on: Firebird
	// sizes an index key from the DECLARED length times the charset's bytes-per-character, so a
	// VARCHAR(255) in UTF8 is 1020 bytes and passes the key-size ceiling (≈ page_size / 4) on its own —
	// "key size exceeds implementation restriction", with nothing wrong but the declaration.
	static std::shared_ptr<const ibBackendColumnRawDB> String(const ibString& field, ibQueryId id = 0, unsigned int length = 0) {
		const std::shared_ptr<ibBackendColumnRawDB> col = std::make_shared<ibBackendColumnRawDB>(field, RawType::String, id);
		col->m_length = length;
		return col;
	}
	// The same for a number: a totals column has to carry the RESOURCE's own precision and scale, or a
	// figure with kopecks is stored in a column that has none and the fraction is lost on the way in.
	static std::shared_ptr<const ibBackendColumnRawDB> Number(const ibString& field, ibQueryId id = 0,
	                                                          unsigned int precision = 0, unsigned int scale = 0) {
		const std::shared_ptr<ibBackendColumnRawDB> col = std::make_shared<ibBackendColumnRawDB>(field, RawType::Number, id);
		col->m_length = precision;
		col->m_scale  = scale;
		return col;
	}
	// ⭐ A REFERENCE STORED AS ONE FIELD, WITH A CONSTANT TARGET.
	//
	// The ordinary reference column is a PAIR — `_RTRef` (which type) beside `_RRRef` (which row) —
	// because the value may point at several kinds. This one cannot: a tabular section belongs to
	// exactly one owner, so the type is known from the metadata and storing it per row would be a
	// column repeating one constant a million times. The target rides on the column instead, and the
	// codec reads a real reference out of the sixteen bytes it finds. `metaData` — the application the target is
	// a type of (GetMetaData).
	static std::shared_ptr<const ibBackendColumnRawDB> Reference(const ibString& field, const ibClassId& target,
	                                                             const ibMetaData* metaData,
	                                                             const ibString& name = ibEmptyString, ibQueryId modelId = 0)
	{
		const std::shared_ptr<ibBackendColumnRawDB> col = std::make_shared<ibBackendColumnRawDB>(field, RawType::Reference, modelId);
		col->m_name     = name;
		col->m_metaData = metaData;
		if (target != 0)
			col->m_typeDesc.SetDefaultMetaType(target);
		return col;
	}

	// What this column points at — 0 when it is not a single-target reference.
	ibClassId GetRawTarget() const { const auto& list = m_typeDesc.GetClsidList(); return list.empty() ? 0 : list.front(); }

	// ⭐⭐ AND IT READS AND WRITES ITSELF — one field, its own declared type, no `_TYPE` tag to consult.
	//
	// This is what the column always did; what changes is where it is written down. The rule used to
	// live as `if (col->IsRawColumn())` at the head of the codec's bind and again at every reader that
	// projects one — the same switch over RawType in three places, each of which had to remember that
	// a raw guid is sixteen bytes and not thirty-six characters. Now the column answers, and a caller
	// asks nobody what kind of column it holds. (Bodies in dbTableProvider.cpp, beside the reference
	// assembly a single-target raw reference needs.)
	bool ReadValue(const ibString& fieldName, const class ibMetaData* metaData,
	               class ibValue& retValue, class ibQueryResult& result, bool createData = false) const override;
	void BindValue(class ibQueryStatement& statement, const class ibMetaData* metaData,
	               const class ibValue& value, int& position) const override;
	static std::shared_ptr<const ibBackendColumnRawDB> Date   (const ibString& field, ibQueryId id = 0) { return std::make_shared<ibBackendColumnRawDB>(field, RawType::Date, id); }
	static std::shared_ptr<const ibBackendColumnRawDB> Boolean(const ibString& field) { return std::make_shared<ibBackendColumnRawDB>(field, RawType::Boolean); }
	static std::shared_ptr<const ibBackendColumnRawDB> Guid   (const ibString& field) { return std::make_shared<ibBackendColumnRawDB>(field, RawType::Guid); }
	static std::shared_ptr<const ibBackendColumnRawDB> Blob   (const ibString& field) { return std::make_shared<ibBackendColumnRawDB>(field, RawType::Blob); }

private:
	ibString                  m_field;
	ibString                  m_name;    // what a QUERY writes; empty = the field is its own name
	RawType                   m_type;
	unsigned int              m_length = 0;   // string length / number precision; 0 = the tier's default
	unsigned int              m_scale  = 0;   // number scale — the fraction a figure is stored with
	ibQueryId                  m_modelId;   // 0 = scaffold: created with its table, never migrated
	mutable ibTypeDescription m_typeDesc;   // mutable: GetTypeDesc() is const but returns a non-const ref
	const ibMetaData*         m_metaData = nullptr;   // a reference's — see GetMetaData
};

#endif
