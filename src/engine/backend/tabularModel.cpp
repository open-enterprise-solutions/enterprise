////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : value-model base (shared) + the composer node
////////////////////////////////////////////////////////////////////////////
//
// The SHARED half of the value-model: the ibValueModel base (settings / selection / actions / iteration /
// column collection) + the ibComposerNode out-of-line members. The two paged-fetch realisations live in their
// own translation units — the DB fetch in tabularModelDb.cpp (ibValueModelCursor::RunComposerPage), the in-place RAM
// fetch + composer in tabularModelRam.cpp (ibValueModelStorage::RunComposerPage / ibDataRamComposer).

#include "tabularModel.h"

#include "backend/session/session.h"            // ibSession — the caller a rented run borrows from
#include "backend/job/jobManager.h"             // ibJobManager / ibJobTenancy — the rented run a portion reads on
#include "backend/backend_exception.h"          // ibBackendException — a refusal to rent falls back to inline
#include "backend/appHost.h"                    // ibApplicationInstanceScope — a plain-thread read works for the asker's base
#include "backend/system/value/valueType.h"     // ibValueTypeDescription (a column's Types), ibBackendTypeApplicationFactory (its format)
#include "core/tabular/tabularModelView.h"      // ibDataViewModel / ibDataViewItem — the base view types
#include "backend/composition/dataComposer.h"  // ibDataComposer — IsGroupedModel reads GroupCount() off the composer
#include "backend/uniqueKey.h"                  // ibUniqueKey — GetItemKey return (base default = no key)

#include "backend/system/value/valueArray.h"   // ibValueArray — what UnloadColumn and FindRows answer
#include "backend/system/value/valueMap.h"     // ibValueMap — the filter FindRows reads
#include "backend/value_ptr.h"                 // ibValuePtr — a new array is born held
#include <deque>   // GetCompositionAttrByRow — the values a condition is handed stay put while it is read
#include <unordered_set>   // SortRows — the rows it is given

// (ibValueModelRamTreeBase::PopulateFromTree + its MirrorQueryNodes helper were DELETED with the dead
// RamTreeBase class — the in-memory mirror tree is superseded by hierarchy GROUPING over the composer.)


// ---------------------------------------------------------------------------
// ibComposerNode composer-fetch ctors + SetValue (in-memory source unification). ibComposerNode
// collapsed into the universal row (Max: "collapse …"); these out-of-line members are non-trivial, so they
// live here rather than in the header.

// DETAIL row (a DB-list fetch copy): the L5 driver row's values, taken as they are, + the primary-key row-key as
// the re-fetch selection identity. NO write-back source / backing index any more — a DB grid is READ-ONLY (editing
// is via the object form), and a RAM list edits its LIVE storage rows directly (it never makes these copies).
ibValueModel::ibComposerNode::ibComposerNode(ibRowMetaValues values,
	bool container, std::vector<ibValue> rowKey, std::vector<ibValue> scope)
	: m_valueTable(nullptr), m_groupPath(std::move(scope)), m_rowKey(std::move(rowKey)),
	  m_container(container), m_selfContained(true)
{
	m_nodeValues = std::move(values);
}

// STUB row (FindRowValue selection-restore): only the row-key the caller navigates to.
ibValueModel::ibComposerNode::ibComposerNode(std::vector<ibValue> rowKey)
	: m_valueTable(nullptr), m_rowKey(std::move(rowKey)), m_selfContained(true)
{
}

// GROUP-drill row: the dimension-value path root->this + the drillable container flag.
ibValueModel::ibComposerNode::ibComposerNode(ibRowMetaValues values,
	const std::vector<ibValue>& groupPath, bool container, std::vector<ibValue> subPath)
	: m_valueTable(nullptr), m_groupPath(groupPath), m_subPath(std::move(subPath)), m_heading(true),
	  m_container(container), m_selfContained(true)
{
	m_nodeValues = std::move(values);
}

// THE node mirrors an edited cell into its own value map and notifies the owning model. A RAM list edits its
// LIVE storage rows THROUGH this (m_valueTable set → the storage IS updated + the model refreshes); a DB-list
// COPY node (m_valueTable null, self-contained) just mirrors into the copy for the inline editor (the grid is
// read-only — a real edit goes through the object form). No write-back source / backing index any more.
bool ibValueModel::ibComposerNode::SetValue(ibModelId col, const ibValue& variant, bool notify)
{
	auto iterator = m_nodeValues.find(col);
	if (iterator == m_nodeValues.end())
		return false;
	ibValue& cValue = m_nodeValues.at(col);

	// 🛑 THE VALUE FIRST, THE NEWS AFTER IT. The notification went out while the cell still held the OLD
	// value, and whatever reacts to it — the view recomputing the row, a handler reading the cell — read
	// that. A cell being edited hides it, since its editor shows the chosen value by itself; a NEIGHBOUR
	// emptied by a link did not: the kind changed, the value cell was cleared to `False`, and the grid kept
	// drawing the old blank (2026-09-23: the row held `False` while the screen showed an empty cell).
	const bool changed = cValue != variant;
	cValue = variant;
	if (notify && m_valueTable != nullptr && changed)
		m_valueTable->RowValueChanged(this, col);
	return true;
}


// Out-of-line (declared in tabularModel.h): driving the settings in needs the COMPOSER's complete
// type, which the header has, and the DESCRIPTION's, which it also has — but the call belongs
// beside the rest of the model's behaviour rather than inline in a header everything includes.
ibValueModel::ibValueModel()
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE),
	m_modelProvider(nullptr)
{
	m_modelProvider = new ibDataViewModelProviderImpl(this);
	m_methodHelperReturnLine.Bind(this, &ibValueModel::DescribeReturnLine);
	// …and what a row of ANY model answers, whatever names the model gives it: Owner() (#701).
	m_methodHelperReturnLine.Bind([](ibMemberTable& helper, const ibValue*) {
		helper.AppendFunc(ibT("Owner"), 0, ibT("Owner()"), ibValueModelReturnLine::eMethodOwner, ibNOT_FOUND);
	}, this);

	// (A MODEL DEALS IN SETTINGS, and it asks nobody for them: the COMPOSER holds the one in force,
	//  and the base forwards. The whole schema — query, main table, variants, structure — is what a
	//  LIST is made of and is never seen from here.)

	// (m_composer is POLYMORPHIC + lazily created, by which time the full subclass exists so
	// CreateComposer picks ibDataDBComposer (DB) / ibDataRamComposer (RAM).
	// Subclasses set their source + default sort/grouping STRAIGHT on it in their ctor —
	// GetModelComposer().FromSource(q).Sort(...) — the persistent settings store the fetch reads.)
}

ibValue::ibMemberTable* ibValueModel::ibValueModelReturnLine::DoGetPMethods() const
{
	const ibValueModel* model = GetOwnerModel();
	return model != nullptr ? &model->m_methodHelperReturnLine : nullptr;
}

// The column standing at a place, whatever else the row's names hold (an accounting line's analytics, a tree's Rows).
static ibModelId ibColumnIdAt(const ibValueModel& model, const ibValue& place)
{
	const ibValueModel::ibValueModelColumnCollection* const columns = model.GetColumnCollection();
	const int index = place.GetInteger();
	if (columns == nullptr || index < 0 || index >= static_cast<int>(columns->GetColumnCount()))
		ibBackendRuntimeException::Error(_("Index goes beyond array"));
	return columns->GetColumnInfo(index)->GetColumnId();
}

bool ibValueModel::ibValueModelReturnLine::SetAt(const ibValue& varKeyValue, const ibValue& varValue)
{
	return varKeyValue.GetType() == ibValueTypes::TYPE_NUMBER
		? SetValueByMetaId(ibColumnIdAt(*GetOwnerModel(), varKeyValue), varValue)
		: ibValue::SetAt(varKeyValue, varValue);
}

bool ibValueModel::ibValueModelReturnLine::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	return varKeyValue.GetType() == ibValueTypes::TYPE_NUMBER
		? GetValueByMetaId(ibColumnIdAt(*GetOwnerModel(), varKeyValue), pvarValue)
		: ibValue::GetAt(varKeyValue, pvarValue);
}

bool ibValueModel::ibValueModelReturnLine::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	ibValueModel* const model = GetOwnerModel();
	if (model == nullptr || model->m_methodHelperReturnLine.GetMethodData(lMethodNum) != eMethodOwner)
		return ibValue::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
	pvarRetValue = model;
	return true;
}

// ⭐ A ROW IS AGGREGATED BY THE COLUMN NAMED. An aggregate with no selector hands each element the verb with what it was
// given (ibValueLinqDispatchImpl, procUnitLINQ.cpp) - `q.Sum("Amount")` - and the row answers with that column's cell. A
// query answers with a table, and `(from l in Goods select l.Amount).Sum()` added the rows themselves and answered
// `ValueTableRow` (2026-11-19, the demo base). Unnamed is refused, one column or several: the column is said, not guessed -
// and a column that is not added up (an item) is refused by Sum and Average, said why.
void ibValueModel::ibValueModelReturnLine::DispatchLinqMethod(ibLinqMethod method, ibValue& ret, ibValue** args, long n)
{
	if (method != ibLinqMethod::Sum && method != ibLinqMethod::Min && method != ibLinqMethod::Max
		&& method != ibLinqMethod::Average) {
		ibValue::DispatchLinqMethod(method, ret, args, n);
		return;
	}
	const ibValue* const named = (n >= 1 && args != nullptr) ? args[0] : nullptr;
	if (named == nullptr)
		ibBackendRuntimeException::Error(_("A table's rows are aggregated by a column: name it, as Sum(\"Amount\")"));
	const ibValueModelColumnCollection* const columns = GetOwnerModel()->GetColumnCollection();
	const ibValueModelColumnCollection::ibValueModelColumnInfo* const column =
		columns != nullptr ? columns->GetColumnByName(named->GetString()) : nullptr;
	if (column == nullptr)
		ibBackendRuntimeException::Error(_("The row has no column '%s' to aggregate by"), named->GetString());
	GetValueByMetaId(column->GetColumnId(), ret);
	// Min and Max compare whatever the column holds; Sum and Average add, and an item, a date or a text is not added up.
	if ((method == ibLinqMethod::Sum || method == ibLinqMethod::Average)
		&& !ret.IsEmpty() && ret.GetType() != ibValueTypes::TYPE_NUMBER)
		ibBackendRuntimeException::Error(_("The column '%s' holds %s, which is not added up: Sum and Average take a column of numbers"),
			column->GetColumnName(), ret.GetClassName());
}

void ibValueModel::DescribeReturnLine(ibMemberTable& helper) const
{
	const ibValueModelColumnCollection* columns = GetColumnCollection();
	if (columns == nullptr)
		return;
	for (unsigned int idx = 0; idx < columns->GetColumnCount(); ++idx)
		if (const ibValueModelColumnCollection::ibValueModelColumnInfo* column = columns->GetColumnInfo(idx))
			helper.AppendProp(column->GetColumnName(), column->GetColumnId());
}

ibComposerNode* ibValueModelStorage::NewRow() const
{
	if (m_newRow)
		return new ibComposerNode(*m_newRow);
	std::unique_ptr<ibComposerNode> row(new ibComposerNode());
	if (const ibValueModelColumnCollection* columns = GetColumnCollection())
		for (unsigned int idx = 0; idx < columns->GetColumnCount(); ++idx)
			if (const ibValueModelColumnCollection::ibValueModelColumnInfo* column = columns->GetColumnInfo(idx))
				row->AppendTableValue(column->GetColumnId(), column->CreateValue());
	// …and a tree's two cells, its key and its parent's, which are no columns (SetHierarchy).
	for (const ibModelId cell : { Storage().GetPrimaryKeyColumn(), Storage().GetHierarchyColumn() })
		if (cell != ibNOT_FOUND)
			row->AppendTableValue(cell, ibValue());
	// Copied from here on only when no row can write into a cell of it — a primitive, a reference, an enumeration value,
	// asked of the value's kind. Holding anything else (an array, a structure, a table), every row is filled anew: a row
	// that wrote into a shared one wrote into every row's.
	const ibRowMetaValues& cells = row->GetTableValues();
	if (std::all_of(cells.begin(), cells.end(), [](const auto& cell) {
		const ibClassId clsid = cell.second.GetClassType();
		return ::IsPrimitive(clsid) || ::IsReference(clsid) || ::IsEnum(clsid);   // the clsid kinds, not ibValue's own
	}))
		m_newRow.reset(new ibComposerNode(*row));
	return row.release();
}

long ibValueModelStorage::IndexOf(const ibValue& row) const
{
	// A row of another model, or of no model any more, is not among these rows: GetRow answers -1 for it.
	ibValueModelReturnLine* line = nullptr;
	return row.ConvertToValue(line) ? GetRow(line->GetLineItem()) : ibNOT_FOUND;
}

namespace {

// The column a verb of the RAM base reads, by its name. A name that is not a column raises: an answer for a typo that
// looks like an answer is the worst a verb can give.
ibModelId ibColumnIdNamed(const ibValueModel& model, const ibString& column)
{
	const ibModelId id = model.GetColumnIdByName(column);
	if (id == ibNOT_FOUND)
		ibBackendRuntimeException::Error(_("Table column '%s' not found"), column);
	return id;
}

// THE CELL of a row a verb reads — as the row holds it, else as the model answers for it: a section's line number lies
// in no row, being its place (#916).
ibValue ibCellOf(const ibValueModel& model, ibValueModel::ibComposerNode* node, ibModelId id)
{
	if (node->HasColumnValue(id))
		return node->GetTableValue(id);
	ibValue cell;
	model.GetValueByMetaId(ibDataViewItem(node), id, cell);
	return cell;
}

// THE TOTAL of a column over `count` rows, the n-th read by `nodeAt(n)` — every row of a model, or a tree's level.
template <class NodeAt>
ibValue ibTotalOver(const ibValueModel& model, ibModelId id, const ibString& column, long count, NodeAt nodeAt)
{
	ibNumber total(0);
	for (long row = 0; row < count; ++row) {
		ibValueModel::ibComposerNode* const node = nodeAt(row);
		if (node == nullptr)
			continue;
		const ibValue cell = ibCellOf(model, node, id);
		if (cell.GetType() == ibValueTypes::TYPE_NUMBER) {
			total += cell.GetNumber();
			continue;
		}
		if (cell.IsEmpty())
			continue;   // nothing there adds nothing
		ibBackendRuntimeException::Error(_("Table column '%s' holds a value that is not a number (row %d); a column added without a type holds text - declare it as a Number"),
			column, static_cast<int>(row + 1));
	}
	return ibValue(total);
}

// THE VALUES of a column over `count` rows, the n-th read by `nodeAt(n)`, as an array in that order.
template <class NodeAt>
ibValue ibColumnOver(const ibValueModel& model, ibModelId id, long count, NodeAt nodeAt)
{
	ibValuePtr<ibValueArray> values(new ibValueArray());   // born held (development.md)
	for (long row = 0; row < count; ++row)
		if (ibValueModel::ibComposerNode* const node = nodeAt(row))
			values->Add(ibCellOf(model, node, id));
	return values;
}

}   // namespace

ibValue ibValueModelStorage::TotalOf(const ibString& column) const
{
	return ibTotalOver(*this, ibColumnIdNamed(*this, column), column, GetRowCount(),
		[this](long row) { return m_storage.GetNode(row); });
}

ibValue ibValueModelStorage::TotalOf(const ibString& column, const std::vector<ibDataViewItem>& rows) const
{
	return ibTotalOver(*this, ibColumnIdNamed(*this, column), column, static_cast<long>(rows.size()),
		[this, &rows](long row) { return GetViewData<ibComposerNode>(rows[static_cast<size_t>(row)]); });
}

ibValue ibValueModelStorage::UnloadColumn(const ibString& column) const
{
	return ibColumnOver(*this, ibColumnIdNamed(*this, column), GetRowCount(),
		[this](long row) { return m_storage.GetNode(row); });
}

ibValue ibValueModelStorage::UnloadColumn(const ibString& column, const std::vector<ibDataViewItem>& rows) const
{
	return ibColumnOver(*this, ibColumnIdNamed(*this, column), static_cast<long>(rows.size()),
		[this, &rows](long row) { return GetViewData<ibComposerNode>(rows[static_cast<size_t>(row)]); });
}

bool ibValueModelStorage::GetListValues(std::vector<ibValue>& out) const
{
	const ibValueModelColumnCollection* const columns = GetColumnCollection();
	if (columns == nullptr || columns->GetColumnCount() != 1)
		ibBackendRuntimeException::Error(_("a list of values is asked for, and a table of several columns is none: name the column, Table.UnloadColumn(\"Name\")"));
	return UnloadColumn(columns->GetColumnInfo(0)->GetColumnName()).GetListValues(out);
}

ibValue ibValueModelStorage::FindRow(const ibValue& value, const ibString& column)
{
	// A Find that named no column searched a column named "" and found nothing, without a word: a walk over a link graph
	// that adds every neighbour Find does not report added them again on every visit, and a document write ran for hours
	// (#709).
	ibDataViewItem item;
	if (!column.IsEmpty()) {
		ibColumnIdNamed(*this, column);   // a name that is not a column raises
		item = FindRowValue(value, column);
	}
	else if (ibValueModelColumnCollection* const columns = GetColumnCollection()) {
		for (long row = 0; row < GetRowCount() && !item.IsOk(); ++row) {
			const ibComposerNode* const node = m_storage.GetNode(row);
			if (node == nullptr)
				continue;
			for (unsigned int i = 0; i < columns->GetColumnCount(); ++i) {
				const ibValueModelColumnCollection::ibValueModelColumnInfo* const colInfo = columns->GetColumnInfo(i);
				if (colInfo != nullptr && value == node->GetTableValue(colInfo->GetColumnId())) {
					item = GetItem(row);
					break;
				}
			}
		}
	}

	ibValue line;
	if (item.IsOk())
		line = GetRowAt(item);
	return line;
}

ibValue ibValueModelStorage::FindRows(const ibValue& argument)
{
	// ConvertToValue, not ConvertToType: it CHECKS what the argument is, where the raw cast has no way to say
	// "not one of these".
	ibValueMap* filter = nullptr;
	if (!argument.ConvertToValue(filter))
		ibBackendRuntimeException::Error(_("FindRows expects a Structure of column = value"));

	// The filter's columns are resolved FIRST: a name that is not a column is a mistake worth seeing, and
	// "no rows" would be the wrong way to say it.
	ibValueModelColumnCollection* const columns = GetColumnCollection();
	struct Term { ibModelId m_id; ibValue m_value; bool m_indexed; };
	std::vector<Term> terms;
	for (const auto& entry : filter->Values()) {
		const ibModelId id = ibColumnIdNamed(*this, entry.key.GetString());
		const ibValueModelColumnCollection::ibValueModelColumnInfo* const colInfo =
			columns != nullptr ? columns->GetColumnById(id) : nullptr;
		terms.push_back({ id, entry.value, colInfo != nullptr && colInfo->IsColumnIndexed() });
	}

	ibValuePtr<ibValueArray> found(new ibValueArray());   // born held (development.md)

	// A row is taken when EVERY term matches it.
	const auto take = [&](const ibDataViewItem& item) {
		ibComposerNode* const node = GetViewData<ibComposerNode>(item);
		if (node == nullptr)
			return;
		for (const Term& term : terms)
			if (!(term.m_value == ibCellOf(*this, node, term.m_id)))
				return;
		ibValue line;
		line = GetRowAt(item);
		found->Add(line);
	};

	// ⭐ THE INDEX ANSWERS FIRST WHEN A TERM'S COLUMN ASKED FOR ONE, as it does for Find: that term's rows -
	// already in row order - are the only candidates, and the other terms only thin them. With no indexed
	// column in the filter every row is a candidate.
	const Term* byIndex = nullptr;
	for (const Term& term : terms) {
		if (term.m_indexed) {
			byIndex = &term;
			break;
		}
	}

	if (byIndex != nullptr) {
		const std::vector<ibDataViewItem>* const rows =
			GetRowsByValue(static_cast<unsigned int>(byIndex->m_id), byIndex->m_value);
		if (rows != nullptr)
			for (const ibDataViewItem& item : *rows)
				take(item);
	}
	else {
		for (long row = 0; row < GetRowCount(); ++row)
			take(GetItem(row));
	}
	return found;
}

ibValueModel::ibComposerNode* ibValueModelStorage::StorageRowOf(const ibValue& row) const
{
	long at = ibNOT_FOUND;
	ibValueModelReturnLine* line = nullptr;
	if (row.ConvertToValue(line)) {
		at = IndexOf(row);
		if (at < 0)
			ibBackendRuntimeException::Error(_("The row does not stand among these rows"));
	}
	else if (row.GetType() == ibValueTypes::TYPE_NUMBER)
		at = row.GetInteger();
	else
		ibBackendRuntimeException::Error(_("Expected a row or an index"));

	if (at < 0 || at >= GetRowCount())
		ibBackendRuntimeException::Error(_("Index goes beyond array"));
	return m_storage.GetNode(at);
}

void ibValueModelStorage::MoveRow(const ibValue& row, long offset)
{
	ibComposerNode* const node = StorageRowOf(row);
	const long to = m_storage.IndexOf(node) + offset;
	if (to < 0 || to >= GetRowCount())
		ibBackendRuntimeException::Error(_("Index goes beyond array"));
	if (offset != 0)
		Move(node, static_cast<int>(offset), !ibBackendException::IsEvalMode());
}

bool ibValueModelStorage::SortRows(const ibDataViewColumnItem& column, bool ascending)
{
	std::vector<ibDataViewItem> rows;
	rows.reserve(static_cast<size_t>(GetRowCount()));
	for (long row = 0; row < GetRowCount(); ++row)
		rows.push_back(GetItem(row));
	return SortRows(column, ascending, rows);
}

bool ibValueModelStorage::SortRows(const ibDataViewColumnItem& column, bool ascending, const std::vector<ibDataViewItem>& rows)
{
	if (!column.IsOk())
		return false;

	// ⭐⭐ A SORT CHANGES THE DATA — the rows are re-seated, and that is the order the model then IS (Max,
	// 2026-08-29: moving and sorting change the rows physically; a filter, a grouping or a setting is a layer
	// ABOVE them and dies with the window). The composer's own sort is dropped again at the end: the rows now
	// SIT in this order, and a read-order left on top would go on answering over them.
	//
	// L5-2 says WHAT the order is — nothing here compares — and the rows are then placed into it with the
	// storage's own move. Sorting lives on L5, not in a loop.
	m_composer.ClearSorts();
	m_composer.Sort(column.m_name, ascending);
	m_storage.SetColumns(GetColumnCollection());
	const std::vector<long> order = m_composer.ComputeOrder();
	m_composer.ClearSorts();

	// The rows given in their new sequence, taken BEFORE anything moves — every move shifts the indices under it.
	std::unordered_set<const ibComposerNode*> given;
	for (const ibDataViewItem& item : rows)
		if (const ibComposerNode* node = GetViewData<ibComposerNode>(item))
			given.insert(node);
	// …to be seated from where the first of them stands. A row that is not one of them keeps its order among its own:
	// the rows under a tree's row stand under it by its key, wherever they are stored.
	long from = 0;
	while (from < m_storage.RowCount() && given.count(m_storage.GetNode(from)) == 0)
		++from;
	std::vector<ibComposerNode*> seated;
	seated.reserve(given.size());
	for (const long index : order) {
		ibComposerNode* const node = m_storage.GetNode(index);
		if (node != nullptr && given.erase(node) != 0)
			seated.push_back(node);
	}
	// ⚠ Rows a FILTER hides are not in the order, so they come to rest AFTER the sorted ones, keeping their
	// own relative order among themselves. Sorting what is shown cannot avoid saying something about what is not.
	for (const ibDataViewItem& item : rows) {
		ibComposerNode* const node = GetViewData<ibComposerNode>(item);
		if (node != nullptr && given.erase(node) != 0)
			seated.push_back(node);
	}

	for (size_t position = 0; position < seated.size(); ++position) {
		const long target = from + static_cast<long>(position);
		const long current = m_storage.IndexOf(seated[position]);
		if (current >= 0 && current != target)
			m_storage.MoveValue(this, seated[position], static_cast<int>(target - current), /*notify*/ false);
	}

	RefetchAll();   // another order — read from the top, as a heading's sort is
	return true;
}

ibValueModel::~ibValueModel()
{
	// A READ MUST NOT OUTLIVE WHAT IT IS READING. The rented run walks this model
	// from a worker, and nothing else keeps the model alive: the control's alive
	// token answers for the CONTROL, and dropping a form (or AssociateModel) frees
	// the model outright. So the last read is waited out here — the same promise
	// the base door keeps by joining its thread.
	//
	// Cheap in the ordinary case: by the time a form closes its portion has long
	// since landed, and a run that has finished returns from Wait immediately.
	//
	// ⚠ AND HERE IS TOO LATE FOR WHAT A SUBCLASS OWNS: a base destructor runs after the derived
	// parts are gone, so a model whose read walks its own members waits in its OWN destructor
	// (ibValueDynamicList, ibValueDataComposition). This one is the last line for the rest.
	CancelFetch();

	// The RAM node storage (ibRamValueStorage) is a member of ibValueModelStorage — its dtor DecRefs the nodes; the
	// base just drops the view provider. (A DB model has no node storage.)
	m_modelProvider->DecRef();
}

// ⭐ SAY STOP OUT LOUD. The destructor has always done this, but a form CLOSING is not the same moment
// as the model dying: a report still composing holds references of its own, so the window goes and the
// read carries on against a session nobody is watching. A control that starts a read is the one that
// tells it to stop when its window is going away (Max, 2026-08-19: "it has to understand it must break
// off, forcibly").
//
// Cooperative and blocking, in that order: raise the cancel flag, then wait the run out — a read stops
// at its next row, and returning before it did would let the worker walk a model the caller is about to
// release.
void ibValueModel::CancelFetch()
{
	if (!m_fetchRun)
		return;
	m_fetchRun->Cancel();   // cooperative — heard at the read's next row
	m_fetchRun->Wait();
	m_fetchRun.reset();
}

// (Header-click sort lives on the FRONT — ibValueModelTableBox::OnColumnClick pokes this model's composer
//  directly (ClearSorts + Sort by the column's own bound field name) + RefetchAll. No SortBy on the model.)

// (GetSortModels DELETED — ibSortModel is gone. The sort is L5 (the composer, by field NAME); the few
//  consumers that needed a {col-id, asc} pair — the keyset anchor + the frontend header arrows — now read
//  m_composer.GetSortAt + GetColumnIdByName inline, each at the point of use. Max: "ibSortModel is either part
//  of L5, or removed entirely" — L5 is name-based, so it was removed.)

void ibDataViewModelProvider::SubmitFetchAsync(std::function<void()> work)
{
	if (!work)
		return;

	ibApplicationInstance* const applicationInstance = ibApplicationInstance::Get(false);
	ibDataViewModel::SubmitFetchAsync([work = std::move(work), applicationInstance]() {
		ibApplicationInstanceScope working(applicationInstance);
		work();
	});
}

void ibValueModel::SubmitFetchAsync(std::function<void()> work)
{
	if (!work)
		return;

	// Under the door's own lock — one portion at a time. The lock lives on the view
	// side of this model (its provider bridge IS the ibDataViewModel), which is the
	// one object both halves of a table share.
	auto locked = GetDataViewModel()->GuardFetch(std::move(work));

	// The rented run — see the header for what is borrowed and what is not. The
	// try/catch IS the fallback: StartBackground refuses out loud (no session to
	// rent from, no free connection within the tenant's short wait, the manager
	// stopping), and a refusal here means "read it here instead", never "no data".
	if (ibJobManager* const jobs = ibApplicationInstance::GetJobManager()) {
		try {
			// The handle is KEPT, not dropped: it is what the destructor waits on so
			// a read cannot outlive this model. One at a time by construction — the
			// door's lock already serialises them — so one slot is enough.
			m_fetchRun = jobs->StartBackground(
				[locked](ibSession*) -> ibValue { locked(); return ibValue(); },
				_("reading table data"),
				ibJobTenancy::Tenant);
			return;
		}
		catch (const ibCoreException&) {
			// Nothing to rent — fall through.
		}
	}

	locked();
}

namespace {
// Cursor-paginated iteration over any flat paged model. Drives the
// model's GetFirstFetch / GetNextFetch surface in fixed-size batches
// and wraps each item via GetRowAt — the same factory the GUI uses to
// turn an ibDataViewItem into a script-visible ReturnLine. RAM-paged
// children pick up filter+sort consistency for free (their Get*Fetch
// slices BuildVisibleView). DB-paged lists become script-iterable
// without any per-class override.
//
// ⭐ EVERY ROW, NOT ONE LEVEL — the pages are asked with the flat-scan sentinel, as a List view asks: a walk over a
// list is its rows in the current order, and the empty parent a Tree view asks with is the TOP level of a source
// that knows its rows' parent (a catalog's tree, a value tree) — the rows under the first one would never be met.
class ibValueModelPagedIteratorState : public ibValueIteratorState {
public:
	explicit ibValueModelPagedIteratorState(ibValueModel* model, int batchSize = 64)
		: m_model(model), m_batchSize(batchSize),
		  m_pos(0), m_started(false), m_exhausted(false) {}

	bool MoveNext(ibValue& current) override {
		if (!m_started) {
			m_started = true;
			m_model->GetFirstFetch(s_constIgnoreParent, ibDataViewItem(),
				m_batchSize, m_batch);
			m_pos = 0;
			if (m_batch.size() < static_cast<size_t>(m_batchSize))
				m_exhausted = true;
		} else {
			++m_pos;
			if (m_pos >= m_batch.size()) {
				if (m_exhausted) return false;
				ibDataViewItem anchor = m_batch.empty()
					? ibDataViewItem()
					: m_batch[m_batch.size() - 1];
				ibDataViewItemArray nextBatch;
				m_model->GetNextFetch(s_constIgnoreParent, anchor,
					m_batchSize, nextBatch);
				if (nextBatch.empty()) {
					m_exhausted = true;
					m_batch.Clear();
					return false;
				}
				if (nextBatch.size() < static_cast<size_t>(m_batchSize))
					m_exhausted = true;
				m_batch = std::move(nextBatch);
				m_pos = 0;
			}
		}
		if (m_pos >= m_batch.size()) return false;

		auto* line = m_model->GetRowAt(m_batch[m_pos]);
		if (line == nullptr) {
			current = ibValue();
		} else {
			current = ibValue(static_cast<ibValue*>(line));
		}
		return true;
	}

	void Reset() override {
		m_batch.Clear();
		m_pos = 0;
		m_started = false;
		m_exhausted = false;
	}

	bool PeekSample(ibValue& current) const override {
		current = m_model->GetEmptyRow();
		// Default GetEmptyRow returns ibValue() (TYPE_EMPTY).
		// Concrete model children override with a typed ReturnLine
		// wrapped as TYPE_REFFER.
		return current.m_typeClass != ibValueTypes::TYPE_EMPTY;
	}

private:
	ibValueModel* m_model;
	int m_batchSize;
	ibDataViewItemArray m_batch;
	size_t m_pos;
	bool m_started;
	bool m_exhausted;
};

// ⭐⭐ A TABLE NOBODY HAS FILTERED, SORTED OR GROUPED IS WALKED IN PLACE — the display order IS the
// storage order, so there is nothing to compute and nothing to look for.
//
// The paged state above exists because a list is a WINDOW onto something arranged: filtered, sorted,
// possibly grouped, possibly a database away. Every batch of it asks the composer for the order of
// the whole table (ComputeOrder), finds the anchor by scanning the rows for it, then scans the order
// for that index — three passes over everything, once per 64 rows. Over a table that arrangement
// does not apply to, all of it computes the sequence 0, 1, 2, …
//
// Measured on this base, 2026-09-08: a 20 000-row answer took ELEVEN SECONDS to count and twelve to
// walk, while building it took under one. That is the quadratic reading a query pays for its own
// answer, and script `foreach` over any plain value table paid it too.
class ibValueModelRowWalk : public ibValueIteratorState {
public:
	explicit ibValueModelRowWalk(ibValueModel* model) : m_model(model) {}

	bool MoveNext(ibValue& current) override {
		if (m_model == nullptr || m_pos >= m_model->GetRowCount())
			return false;
		const ibDataViewItem item = m_model->GetItem(m_pos++);
		auto* const line = m_model->GetRowAt(item);
		current = (line != nullptr) ? ibValue(static_cast<ibValue*>(line)) : ibValue();
		return true;
	}

	void Reset() override { m_pos = 0; }

	bool PeekSample(ibValue& current) const override {
		current = m_model->GetEmptyRow();
		return current.m_typeClass != ibValueTypes::TYPE_EMPTY;
	}

	long Remaining() const override {
		const long rows = m_model != nullptr ? (long)m_model->GetRowCount() : 0;
		return rows > m_pos ? rows - m_pos : 0;
	}

private:
	ibValueModel* m_model;
	long          m_pos = 0;
};

} // namespace

// ⭐ DOES THIS ROW HAVE A CONDITIONAL APPEARANCE AT ALL — the one question asked before anything is built for it:
// the node carries what the walk drew it with, or — for a row the walk never read — the model's setting declares a
// rule. Neither — nothing to count, nothing made (Max, 2026-09-30: "no conditional appearance must cost nothing").
// A row the walk read and found no rule for is the same "neither": it is not asked again.
bool ibValueModel::HasAttrByRow(const ibDataViewItem& row) const
{
	const ibComposerNode* node = GetViewData<ibComposerNode>(row);
	return node != nullptr
		&& (node->HasCompositionAttr()
			|| (!node->IsCompositionAttrKnown() && !GetModelComposer().GetCurrentConditionalAppearanceDesc().IsEmpty()));
}

// ⭐ WHAT A ROW'S CONDITIONAL APPEARANCE DRAWS A CELL WITH, in the composition's own structure — what the node carries
// (moved in from the fetch as it is), or, for a row that carries none while the setting declares rules (a table in
// memory, a heading folded in memory), the rules asked of the row now. The grid's attribute and the cell's text are
// both read off it.
bool ibValueModel::GetCompositionAttrByRow(const ibDataViewItem& row, ibModelId col, ibCompositionAttr& attr) const
{
	const ibComposerNode* node = GetViewData<ibComposerNode>(row);
	if (node == nullptr)
		return false;
	if (const ibCompositionAttr* kept = node->GetCompositionAttr(col)) {
		attr = *kept;
		return !attr.IsDefault();
	}
	if (node->IsCompositionAttrKnown())
		return false;   // the walk read it and no rule held — that is the answer, not a question left open

	// A ROW THE WALK NEVER READ — asked now, of the row in memory, by the walk's own reading (compositionCondition.h):
	// the setting's rules made ready for the cell asked (a list asks for what fits on its screen, and can afford it),
	// a field found among the model's columns by its name, a subtree by the composer that feeds this model.
	const ibDataComposer& composer = GetModelComposer();
	const std::vector<ibCompositionRule> rules = ibCompositionRulesOf(composer.GetCurrentConditionalAppearanceDesc(), composer.GetMetaData());
	std::deque<ibValue> read;   // what the engine is handed stays where it is while the condition is read
	const ibCompositionValueOf valueOf = [this, node, &read](const ibString& path) -> const ibValue* {
		const ibModelId id = GetColumnIdByName(path);
		ibValue value;
		if (id == ibNOT_FOUND || !node->GetValue(id, value))
			return nullptr;
		return &read.emplace_back(value);
	};
	attr = ibCompositionAttr();
	ibCompositionAttr own;
	const bool held = ibCompositionSayRules(rules, valueOf, composer.SubtreeOf(), attr,
		[this, col, &own](const ibString& field, const ibCompositionAttr& said) {
			if (GetColumnIdByName(field) == col)
				own.Say(said);
		});
	attr.Say(own);   // the column's own over the line's, as the walk lays them
	// …and a negative it marks is a colour, as the walk makes it one (ibDataComposer::ConditionalAppearance::AttrFor).
	ibValue value;
	if (attr.m_markNegative && node->GetValue(col, value) && attr.MarksNegative(value))
		attr.m_textColour = ibCompositionAttr::NegativeColour();
	return held && !attr.IsDefault();
}

namespace {
// ⭐ THE CONVERTER — the grid's widget attribute made from the composition's structure, value for value (Max,
// 2026-09-30: "for lists just make a converter — they never hold more than fits on the screen"). The one place a list
// speaks the widget's word, and only as the grid asks, cell by visible cell. (The text is not the widget's: GetValue
// reads it off the composition's structure.)
ibDataViewItemAttr ibWidgetAttrOf(const ibCompositionAttr& drawn)
{
	ibDataViewItemAttr attr;
	if (drawn.m_backgroundColour.IsOk())
		attr.SetBackgroundColour(drawn.m_backgroundColour);
	if (drawn.m_textColour.IsOk())
		attr.SetColour(drawn.m_textColour);
	// …the font PART BY PART, over the row's own — the grid's flags where it has them.
	const ibCompositionFont& font = drawn.m_font;
	if (font.IsBold())
		attr.SetBold(true);
	if (font.IsItalic())
		attr.SetItalic(true);
	if (font.m_strikethrough)
		attr.SetStrikethrough(true);
	if (font.m_underlined)
		attr.SetUnderlined(true);
	if (font.m_pointSize > 0)
		attr.SetPointSize(font.m_pointSize);
	if (!font.m_face.IsEmpty())
		attr.SetFaceName(font.m_face);
	if (drawn.m_horizontalAlignment != ibAlignment_Default)
		attr.SetAlignment(drawn.m_horizontalAlignment);
	return attr;
}
} // namespace

// ⭐ A ROW'S CONDITIONAL APPEARANCE, as the grid's attribute — see the header.
bool ibValueModel::GetAttrByRow(const ibDataViewItem& row, ibModelId col, ibDataViewItemAttr& attr) const
{
	if (!HasAttrByRow(row))
		return false;   // no conditional appearance — nothing made to ask
	ibCompositionAttr drawn;
	if (!GetCompositionAttrByRow(row, col, drawn))
		return false;
	attr = ibWidgetAttrOf(drawn);
	return !attr.IsDefault();
}

bool ibValueModel::EditableLine(const ibDataViewItem& item, ibModelId col) const
{
	if (IsContainer(item))
		return false;
	ibCompositionAttr drawn;
	return !(HasAttrByRow(item) && GetCompositionAttrByRow(item, col, drawn) && drawn.IsReadOnly());
}

void ibValueModel::GetValue(ibVariant& variant, const ibDataViewItem& item, ibModelId col) const
{
	GetValueByRow(variant, item, col);
	if (!HasAttrByRow(item))
		return;   // no conditional appearance — the value as it is, nothing made to ask
	// …and what its conditional appearance has the cell say instead — its Text, or its value in its Format.
	ibCompositionAttr drawn;
	if (!GetCompositionAttrByRow(item, col, drawn))
		return;
	ibValue value;
	if (const ibComposerNode* node = GetViewData<ibComposerNode>(item))
		node->GetValue(col, value);
	ibString text;
	if (drawn.TextOf(value, text))
		variant = ibValue(text);
}

// RAM-backed models have NO source primary key (RunComposerPage stamps an EMPTY row-key for them) → restore by
// index; a DB list / register has a PK → restore by key. Replaces the retired RamFetch flag, derived from source.
bool ibValueModel::HasKeyedRows() const
{
	const std::shared_ptr<const ibBackendQueryable> q = GetSourceQueryable();
	return q != nullptr && !q->GetPrimaryKeyColumns().empty();
}

// Grouped when the composer carries at least one grouping dimension (the display is then a tree). The control
// uses this to route a grouped model's row mutations through the re-fetch + selection-restore path.
bool ibValueModel::IsGroupedModel() const
{
	return GetModelComposer().GroupCount() > 0;
}

// Base default: no key. A RAM / in-memory model has no DB identity; the DB cursor + register subclasses override
// to build the row's reference (guid) or dimensions (composite) from the item.
ibUniqueKey ibValueModel::GetItemKey(const ibDataViewItem& /*item*/) const
{
	return ibUniqueKey();
}

// (GetSortArrows DELETED — the header arrow is set on the FRONT: OnColumnClick sets it on the clicked column,
//  and each tablebox column re-reads the composer's active sort on rebuild (OnUpdated), matching by its OWN
//  bound field name. No {col-id, asc} bridge on the model.)

std::shared_ptr<ibValueIteratorState> ibValueModel::CreateIterator()
{
	// Every ibValueModel is paged (fetch is uniform through RunComposerPage), so iteration drives the Get*Fetch
	// cursor — UNLESS the composer currently GROUPS, in which case it is shaped as a TREE (ANY list with grouping
	// is a tree — Max) and the flat iterator would walk only one level.
	const ibDataComposer& composer = GetModelComposer();

	// ⭐ NOTHING IS ARRANGED — so walk the rows where they are. No filter (the form's included), no sort, no grouping means
	// the paged fetch would compute the order of the whole table per batch and hand back exactly the
	// rows in storage order; this is that answer, at the price it should cost. Any arrangement at
	// all, and the question goes back to the composer, which is the only thing that can answer it.
	if (!composer.IsArranged())
		return std::make_shared<ibValueModelRowWalk>(this);

	if (composer.GroupCount() == 0)
		return std::make_shared<ibValueModelPagedIteratorState>(this);
	return ibValue::CreateIterator();
}

#include "core/picturePredefined.h"   // g_pic*CLSID — the standard command icons

///////////////////////////////////////////////////////////////////////////////////////

void ibValueModel::ibValueModelColumnCollection::FillColumnMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Count"), ibT("Count()"));
	helper.AppendFunc(ibT("Find"), 1, ibT("Find(name : string)"));
}

bool ibValueModel::ibValueModelColumnCollection::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enColumnCount:
		pvarRetValue = GetColumnCount();
		return true;
	case enColumnFind:
	{
		// A forgotten name is refused by name: the slot would be handed over empty, and Undefined is this
		// method's word for "no such column".
		if (lSizeArray < 1 || paParams == nullptr)
			ibBackendRuntimeException::Error(_("Find: the column name to look for is not given"));
		if (ibValueModelColumnInfo* const colInfo = GetColumnByName(paParams[0]->GetString()))
			pvarRetValue = colInfo;
		else
			pvarRetValue = ibValue();
		return true;
	}
	}

	return ibValueDynamicMembers::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}

///////////////////////////////////////////////////////////////////////////////////////

ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo::ibValueModelColumnInfo() :
	ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true)
{
	m_members.Bind(this, &ibValueModelColumnInfo::FillMembers);
}

ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo::~ibValueModelColumnInfo()
{
}

enum Prop {
	enColumnName,
	enColumnTypes,
	enColumnCaption,
	enColumnWidth,
	enColumnIndexing
};

void ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo::FillMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Name"));
	helper.AppendProp(ibT("Types"));
	helper.AppendProp(ibT("Caption"));
	helper.AppendProp(ibT("Width"));
	helper.AppendProp(ibT("Indexing"));
}

bool ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum)
	{
	case enColumnName:
		pvarPropVal = GetColumnName();
		return true;
	case enColumnTypes:
		pvarPropVal = new ibValueTypeDescription(GetColumnType());
		return true;
	case enColumnCaption:
		pvarPropVal = GetColumnCaption();
		return true;
	case enColumnWidth:
		pvarPropVal = GetColumnWidth();
		return true;
	case enColumnIndexing:
		pvarPropVal = IsColumnIndexed();
		return true;
	}

	return false;
}

// The only WRITABLE one so far, and it is written from script rather than only from the inspector:
// asking for an index is a decision about how this table will be used, and that is known where the
// table is filled, not in a form designer.
bool ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	if (lPropNum == enColumnIndexing) {
		SetColumnIndexed(varPropVal.GetBoolean());
		return true;
	}

	return false;
}

#include "backend/backend_localization.h"   // ibTranslateString — a column here has no format written on it
#include "core/formatString.h"           // ibFormatString — what GetColumnFormat answers with

const ibFormatString& ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo::GetColumnFormat() const
{
	static const ibTranslateString s_none;
	return ibBackendTypeApplicationFactory::GetFormatFromColumn(s_none, GetColumnType());
}

ibValue ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo::CreateValue() const
{
	return ibValueTypeDescription::AdjustValue(GetColumnType());
}

const ibFormatString& ibValueModel::ibValueModelColumnCollection::GetColumnFormat(ibModelId col) const
{
	static const ibFormatString s_none;
	const ibValueModelColumnInfo* column = GetColumnById(col);
	return column != nullptr ? column->GetColumnFormat() : s_none;
}

ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* ibValueModel::ibValueModelColumnCollection::GetColumnById(ibModelId col) const
{
	for (unsigned int idx = 0; idx < GetColumnCount(); idx++) {
		ibValueModelColumnInfo* columnInfo = GetColumnInfo(idx);
		ibASSERT(columnInfo);
		if (col == columnInfo->GetColumnId())
			return columnInfo;
	}

	return nullptr;
}

ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* ibValueModel::ibValueModelColumnCollection::GetColumnByName(const ibString& colName) const
{
	for (unsigned int idx = 0; idx < GetColumnCount(); idx++) {
		ibValueModelColumnInfo* columnInfo = GetColumnInfo(idx);
		ibASSERT(columnInfo);
		if (stringUtils::IsSameAs(colName, columnInfo->GetColumnName()))
			return columnInfo;
	}

	return nullptr;
}

#include "backend/choiceLinkResolver.h"   // IsLinked — the rule a linked column is judged by

// The columns the collection holds, each judged by what this table says governs it: the table behind answers
// for its own (a section and a record set, by their attributes), and a value table's columns say nothing.
std::vector<ibSourceId> ibValueModel::GetLinked(const ibSourceId& edited) const
{
	std::vector<ibModelId> linked;
	ibValueModelColumnCollection* colCollection = GetColumnCollection();
	if (colCollection == nullptr)
		return linked;
	const ibSourceDescription changed(edited);
	for (unsigned int idx = 0; idx < colCollection->GetColumnCount(); ++idx) {
		const ibValueModelColumnCollection::ibValueModelColumnInfo* columnInfo = colCollection->GetColumnInfo(idx);
		if (columnInfo == nullptr)
			continue;
		const ibModelId column = columnInfo->GetColumnId();
		if (column != edited && ibChoiceLinkResolver::IsLinked(GetTypeLink(column), GetChoiceParameterLinks(column), changed))
			linked.push_back(column);
	}
	return linked;
}