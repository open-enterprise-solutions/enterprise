#ifndef __RESULT_SOURCE_H__
#define __RESULT_SOURCE_H__

// ibDataResultSource — the polymorphic BACKING of an ibDataQueryResult selection: a physical
// DB cursor OR a computed RAM table, NEVER mixed. The selection forwards to it and never
// branches on which. The two implementations live in their own TUs — ibDbResultSource (the DB
// cursor materialisation) in dbTableProvider.cpp, ibRamTableResultSource (the composed / computed
// RAM table) in queryResult.cpp — so this tiny shared header is the only thing both need. It
// names no L2 / metaobject type: pure abstraction over columns + values. (docs §22.4d)

#include "queryable.h"       // ibBackendQueryColumn (Value param) + ibValue / wxString
#include "queryRamTable.h"   // ibQueryRamTable — what a backing that is a table shows and hands over

#include <functional>
#include <stdexcept>

class ibDataResultSource {
public:
	virtual ~ibDataResultSource() = default;
	virtual bool     Next()                                       = 0;
	// A column of the current row. The row-key (uuid) is no special case — it is read as a RAW
	// column here too (the DB source reads it straight off the cursor by RawType; a RAM source
	// has no row-key, so it yields empty). No separate GuidString accessor. (docs §22.4d)
	virtual ibValue  Value(const std::shared_ptr<const ibBackendQueryColumn>& col) const = 0;
	// ⭐⭐ AN OUTPUT BY ITS NAME — ONE DOOR, AND THE COLUMN SAYS HOW IT WAS PUT THERE. `col` null means the
	// output is one scalar field (an aggregate, an arithmetic); `col` given means it was projected as that
	// column's FIELD SPREAD under this name as a prefix (`<name>_TYPE` / `_RTRef` / `_RRRef` / …), because a
	// reference or an enum cannot ride one field, and the value is reassembled from them.
	//
	// 🛑 IT WAS TWO DOORS, AND THE SECOND HAD A DEFAULT — "read it by the prefix as a plain name", which is
	// true of a backing whose values are already reassembled and FALSE of a cursor's fields. So a source
	// could implement one and inherit the other, and the inherited answer was silence: the same query read
	// a value on one road and an empty cell on the other, with nothing anywhere to say which road it took
	// (measured 2026-09-24, a CASE over a reference). One door, no default, and every backing has to say
	// what it does about both shapes.
	virtual ibValue  Column(const ibString& name, const std::shared_ptr<const ibBackendQueryColumn>& col = nullptr) const = 0;
	// ⭐ A BACKING THAT ALREADY IS A TABLE shows the table, and hands it over to a caller that was about to copy
	// every row of it cell by cell into a table of its own: on a backing let go of (`std::move(source).Table()`)
	// the rows move out. Only before the first Next(); null — a cursor's answer, and the default — means the
	// rows are read one by one, and there is nothing to take.
	virtual const ibQueryRamTable* Table() const & { return nullptr; }
	virtual ibQueryRamTable        Table() && {
		throw std::logic_error("ibDataResultSource::Table: this result is read row by row - there is no table to take");
	}
};

// A column computed over a result's row — by the one evaluator the RAM road uses (queryComposer.cpp), the row
// answering its own outputs. Asked by the selection for the columns it answers itself (queryResult.cpp).
ibValue EvalOverResultRow(const ibQueryColumnSelect& c, const ibDataResultSource& src);
// …and an expression that reads no column at all, a constant spelled as a call — the lowering's (EvalValue).
ibValue EvalOverNoRow(const ibQueryColumnExprPtr& e);
namespace ibProvider {
// EVERY COLUMN AN EXPRESSION READS, a CASE's conditions with its arms: what a row has to hold for the evaluator to answer.
void GatherColumnExprColumns(const ibQueryColumnExprPtr& e, const std::function<void(const std::shared_ptr<const ibBackendQueryColumn>&)>& add);
// …and whether any expression of the tree is one `asked` says yes of, a CASE's conditions among them.
bool AnyExpr(const ibQueryColumnExprPtr& e, const std::function<bool(const ibQueryColumnExpr&)>& asked);
// Whether a condition asks something of the value — PRESENTATION, a CAST — that no engine is asked (ExprIsAnsweredHere).
bool PredicateAsksTheValue(const ibQueryPredicatePtr& p);
}
// THE COLUMN WHOSE FIELDS A COMPUTED VALUE LIES IN, when one field cannot hold it — a CASE or an ISNULL that answers with
// a reference; null, one field. Asked by whoever writes the value into a statement, reads it back (Column, above) or
// publishes it from a nested query, so the three name the same fields (dbTableProvider.cpp).
std::shared_ptr<const ibBackendQueryColumn> ExprSpreadColumn(const ibQueryColumnExprPtr& e);
// THE TYPE THAT HOLDS A VALUE, its qualifiers as wide as the value asks (queryLowering.cpp).
namespace ibLowering {
ibTypeDescription TypeOfValue(const ibValue& value);
}
// THE ONE COLUMN A SOURCE'S ROW IS KNOWN BY; null, none is: a key of several is no column (dbTableProvider.cpp).
std::shared_ptr<const ibBackendQueryColumn> RowKeyColumn(const std::shared_ptr<const ibBackendQueryable>& queryable);

#endif // __RESULT_SOURCE_H__
