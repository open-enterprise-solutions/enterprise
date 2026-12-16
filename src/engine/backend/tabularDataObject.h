#ifndef __TABULAR_DATA_OBJECT_H__
#define __TABULAR_DATA_OBJECT_H__

#include "core/description/typeDescription.h"    // ibTypeDescription — what a column accepts, the table's own answer
#include "core/tabular/tabularModelView.h"       // ibDataViewItem COMPLETE — GetItem below hands one back by value
#include "backend/srcDataObject.h"               // ibSourceDataObject — a table IS a source

// ibTabularDataObject — A SOURCE WITH ROWS. Everything a source is — its metadata, its explorer, what a field says about
// its value, the hop gate — it is as ibSourceDataObject, in the source's own slots. What a table adds is the ROWS: how
// many, the n-th, and the same hop gate per ROW (the item carried alongside the {id, type} hop). The table only STARTS
// a dot-walk off a row (the first hop yields a cell) and TRANSFERS the deeper hops to what that cell holds. Default
// false; concrete table models override. Gateway bool = did the hop RESOLVE.
class BACKEND_API ibTabularDataObject : public ibSourceDataObject {
public:

	// THE ROWS — how many, and the n-th as the item the hops below take. The default is a table that stores no
	// rows, as a database model reads its cursor; one that keeps them answers (ibValueModelStorage).
	virtual long GetRowCount() const { return 0; }
	virtual ibDataViewItem GetItem(long row) const { return ibDataViewItem(); }

	// THE HOP GATE OF A ROW — the source's GetValueBySourceHop / SetValueBySourceHop, read in the row `item`.
	virtual bool GetItemValueBySourceHop(const ibDataViewItem& item, const ibSourceHop& hop, ibValue& out) const { return false; }
	virtual bool SetItemValueBySourceHop(const ibDataViewItem& item, const ibSourceHop& hop, const ibValue& value) { return false; }

	// WHAT THIS COLUMN ACCEPTS — the structure hop's only input. Declared here because the hop below is
	// here; ANSWERED once by ibValueModel, off the model's own column collection, which is already kept in
	// step with whatever the model's columns really are (a section's column info reads the attribute, a
	// list's wraps the queryable column, a value-table's holds the edited type property). Empty default for
	// an id the table does not have — and for any future table that is not a model.
	virtual ibTypeDescription GetColumnTypeById(const ibSourceId& id) const { return ibTypeDescription(); }

	// THE SOURCE'S HOP, ON A TABLE — the STRUCTURE step. A form under construction has no rows, and the walk
	// does not want a datum anyway: it wants something OF THE COLUMN'S TYPE, to go on reading that source's
	// own columns. The table turns the type above into the pinned empty twin (body in tabularDataObject.cpp,
	// which is where the reference machinery may be named — the model layer must not learn about references
	// to answer a question about a column).
	//
	// One body for every table, and the distinction is the point. It used to be one copy per table,
	// written twice on two separate occasions after the same symptom each time — a dotted reference column
	// read back as "<not selected>" though the picker showed it; that is what the shared body ends.
	// But the body is the DEFAULT, not the law: the twin it builds is a reference, which is one PARTICULAR
	// way a column can be stepped into. A table whose own nodes step differently (a value table's fields, a
	// list's setting tables) answers them first and hands the rest here.
	virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const override;

	// THE KIND OF A TABLE — the metaobject it reads, the same in every window: a list its catalog's, a section its
	// table's, a set its register's. A table that reads none (a value table) is its own kind (GetSourceGuid).
	virtual const ibUniqueKey& GetTypeGuid() const override;

	// Walk a whole hop path off THIS table's ROW to the leaf value — the ROW form of the source's GetValueByPath.
	// The table only STARTS the walk: the FIRST hop (path[from]) is a column of the ROW (the row's hop gate above),
	// which yields a SOURCE object; the DEEPER hops are TRANSFERRED to that source object (the shared
	// ibSourceDataObject::ResolvePath). from = the first row-relative hop.
	bool GetItemValueByPath(const ibDataViewItem& item, const std::vector<ibSourceHop>& path, size_t from, ibValue& out) const;
};

#endif // !__TABULAR_DATA_OBJECT_H__
