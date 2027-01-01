#ifndef __TABLE_COMPOSE_DRIVER_H__
#define __TABLE_COMPOSE_DRIVER_H__

// L5-1 — a composition read as DATA rather than drawn. TWO drivers here, because there are two
// shapes and they are not one thing with a flag:
//
//   ibGroupingComposeDriver — rows under headings, columns FIXED by the schema.
//   ibCrossComposeDriver    — rows under headings, columns MADE BY VALUES, resources at the crossing.
//
// ⭐⭐ THREE MECHANISMS, NOT ONE — and only the last two are these drivers' business
// (Max, 2026-09-06):
//
//   * a LIST is a PAGED output with a logic of its own — an envelope in, a page out
//     (ibListFetchDriver). ⚠ NOT A ROAD THESE SERVE, and deliberately: a schema is run HERE as a
//     report, whole, whatever it was read from. Paging is what a window needs to draw a screenful;
//     a reader comparing figures wants the figures. (A list also has no cross shape at all — its
//     columns are laid out by whoever designed the form, so nothing data-derived can appear across
//     it, which is why it leaves OnColumn at the base's do-nothing.)
//   * a REPORT is a DIRECT output, and it will be ASYNCHRONOUS: the output is started, it goes to a
//     broker, the broker gathers, and only then is the result handed over. So nothing here may
//     assume the data has arrived when Run() returns — these are accumulators and say nothing about
//     when they are read.
//   * a TABLE is its own thing — a schema in, values out, worked with directly. That is what these
//     two are for.
//
// ⭐ AND THE COMPOSER ALREADY EXPECTS THE SPLIT. A driver is attached PER OUTPUT
// (`ibDataComposer::Output::m_driver`), not per composition — the field is per output precisely so
// a composition declaring a grouping AND a cross-table can hand each of them the reader it needs.
// The spreadsheet driver takes both because it draws them onto one page; a reader comparing figures
// wants them apart, and one class answering "look at the kind to know what my values line up
// against" is one structure serving two questions.
//
// Neither driver computes anything. The composer has already folded, filtered and ordered; a driver
// is the passive sink of its walk, and one doing arithmetic of its own would be a second road
// obliged to agree with the first (docs/private/query-language-arc.md § 31.4 is the day that cost).
//
//   ibGroupingComposeDriver g; ibCrossComposeDriver x;
//   for (ibDataComposer::Output& o : composer.Outputs())
//       o.m_driver = <this output is a cross-table> ? (ibCompositionDriver*)&x : &g;
//   composer.Run();

#include "backend/composition/drivers/compositionDriver.h"   // a DRIVER needs the contract, not the composer
#include "core/query/queryLexer.h"                           // IsIdentifier — the name a table's column goes by
#include "core/formatString.h"                               // how a column writes its values — ibComposedColumn::m_format

#include <algorithm>
#include <map>
#include <vector>

// ==========================================================================
// What both keep about a node: its place in the fold, its figures, and its ADDRESS.
// ==========================================================================
struct ibComposedNode
{
	int                m_level  = 0;   // which rung of the fold this stands on
	int                m_indent = 0;   // …and how deep inside that rung's own tree
	ibSelectorNodeKind m_kind   = ibSelectorNodeKind::Group;
	// The fold's fact and the output's promise — two questions, kept apart for the reason the base
	// spends a paragraph on (ibCompositionDriver::OnGroupBegin).
	bool m_hasChildren      = false;
	bool m_showsWhatIsUnder = false;
	bool m_isHeading        = false;   // came from OnGroupBegin rather than OnRow

	std::vector<ibValue> m_values;     // the figures this node carries
	std::map<size_t, ibString> m_texts;   // …and what a cell says instead, by its column, where a conditional appearance has
	                                      // it say anything (ibCompositionAttr::TextOf) — most lines have none

	// ⭐⭐ WHERE IT STOOD — the headings open above it, outermost first, each as the values it was
	// opened with. Without this a figure is a number with no address: the walk emits ONE node at a
	// time and carries the position in a cursor of its own (the spreadsheet driver keeps one and
	// draws into it), so a driver that only appended would keep every figure and lose what every
	// figure is ABOUT.
	std::vector<std::vector<ibValue>> m_path;
};

// A column the schema declares. Three different things, and not interchangeable: the TITLE is what a
// person reads, the NAME is what a script says, the ID is what a value is keyed by — and only some
// have the last one, since an aggregate or a dot-walk is read back by its ALIAS with no source
// column behind it.
struct ibComposedColumn
{
	ibString m_title;
	ibString m_name;
	ibString m_alias;
	ibQueryId m_id   = 0;
	bool     m_hasId = false;   // …because 0 is a value
	ibFormatString m_format;    // how its values are written (ibCompositionOutputInfo::FormatOf)
	ibString m_field;           // what a row of the output's table reads it by (ibComposedTable): a name of its own there
	ibTypeDescription m_type;   // what it holds; empty - anything
	ibQueryLowering::ibColumnRole m_role = ibQueryLowering::ibColumnRole::Detail;   // a field, the key of a level or a figure
	bool     m_across = false;  // the key of a level that reads across: its values are columns
};

// THE OUTPUT AS ONE TABLE - its columns, and its lines in the order the report prints them, each line's values standing under the
// columns one for one. The keys of the levels above a line are in it: a line says whom it is about by itself.
struct ibComposedTable
{
	std::vector<ibComposedColumn> m_columns;
	std::vector<ibComposedNode>   m_lines;
	bool                          m_figuresAlone = false;   // ibIsFiguresAlone

	// The line over everything, which says again what the others do.
	bool IsTotal(const ibComposedNode& line) const { return line.m_isHeading && line.m_level == 0 && !m_figuresAlone; }
};

// FIGURES ALONE ARE SHOWN, no field and no key — the line over everything is then the report itself. Of any other it says again what the
// lines under it do, and stands over none of them as well: it is no line of its own, in a table and on a sheet alike.
BACKEND_API bool ibIsFiguresAlone(const ibCompositionOutputInfo& info);

// The shared beginning: an output opens, its schema is recorded, open headings are tracked.
class BACKEND_API ibComposedDriverBase : public ibCompositionDriver
{
public:
	// ⭐ THE GRAND TOTAL IS WANTED. A reader checking whether a report adds up is asking about
	// exactly that row, and a driver that declines it gets a tree with no root.
	bool WantsGrandTotal() const override { return true; }

	// Each shape lays its own table.
	virtual ibComposedTable GetTable() const = 0;

	const ibString&                      Name()    const { return m_name; }
	const std::vector<ibComposedColumn>& Columns() const { return m_columns; }
	bool                                 Totals()  const { return m_totals; }
	// Was it read at all: an output that declares nothing is passed over by the run.
	bool                                 HasBegun() const { return m_begun; }

	// WHAT A VALUE SAYS IN ITS COLUMN, and what a node's cell does — as the report's sheet writes them
	// (ibSpreadsheetComposeDriver::ColumnText).
	ibString ColumnText(size_t column, const ibValue& value) const {
		return column < m_columns.size() ? m_columns[column].m_format.Apply(value) : value.GetString();
	}
	ibString ColumnText(size_t column, const ibComposedNode& node) const {
		const auto said = node.m_texts.find(column);
		return said != node.m_texts.end() ? said->second : ColumnText(column, node.m_values[column]);
	}

	void OnOutputBegin(const ibCompositionOutputInfo& info) override
	{
		m_name = info.m_name;
		m_begun = true;
		m_figuresAlone = ibIsFiguresAlone(info);
		m_shown = info.m_shown;
		m_columns.clear();
		m_columns.reserve(info.m_schema.size());
		for (size_t i = 0; i < info.m_schema.size(); ++i) {
			// ⭐ ONLY WHAT IS SHOWN, as the sheet lays it out (ibCompositionOutputInfo::m_shown): a field the read
			// fetched for a filter, a sort or a conditional appearance takes no column here either. Laid out, it
			// stood beside the chosen ones, headed and empty — a rule on `Goods.Unit` grew a `GoodsUnit` column the
			// person's sheet does not have (2026-10-28). The lines drop its value to match (ShownValues).
			if (!info.ShowsColumn(i))
				continue;
			const ibQueryLowering::ibQueryOutputColumn& oc = info.m_schema[i];
			ibComposedColumn c;
			c.m_title = info.TitleOf(i);   // the output's own wording, falling back to the name
			// …and the NAME of the field it reads, where the composition knows one: a level's column is read one
			// level down under a name nobody wrote (`q_carried0`, WithSelectOneLevelDown), and that is what a
			// caller was handed to address a column by (2026-09-29).
			c.m_name  = !info.PathOf(i).IsEmpty() ? info.PathOf(i) : oc.m_name;
			c.m_alias = oc.m_alias;
			if (oc.m_col != nullptr) { c.m_id = oc.m_col->GetColumnId(); c.m_hasId = true; }
			c.m_format = info.FormatOf(i);
			c.m_type   = oc.GetTypeDesc();
			c.m_role   = oc.m_role;
			c.m_across = info.AxisOf(oc) == ibCompositionAxis::Columns;
			// A figure is read by the name the query gives it - the resource's, or its field's; a formula has no other. A field, by
			// its path in one word, as an author would write it.
			c.m_field  = c.m_name;
			c.m_field.Replace(ibT("."), ibString());
			if (oc.m_role == ibQueryLowering::ibColumnRole::Measure || !ibQueryLexer::IsIdentifier(c.m_field))
				c.m_field = oc.m_name;
			if (std::any_of(m_columns.begin(), m_columns.end(), [&c](const ibComposedColumn& other) { return other.m_field.IsSameAs(c.m_field, false); }))
				c.m_field << m_columns.size() + 1;
			m_columns.push_back(std::move(c));
		}
		m_open.clear();
	}

	void OnOutputEnd(bool totals) override { m_totals = totals; m_open.clear(); }

protected:

	ibComposedNode Node(const ibCompositionLine& line, const std::vector<ibValue>& values,
	                    bool heading) const
	{
		ibComposedNode n;
		n.m_level            = line.m_level;
		n.m_indent           = line.m_indent;
		n.m_kind             = line.m_kind;
		n.m_hasChildren      = line.m_hasChildren;
		n.m_showsWhatIsUnder = line.m_showsWhatIsUnder;
		n.m_isHeading        = heading;
		n.m_values           = ShownValues(values);
		if (line.m_attr != nullptr) {
			size_t column = 0;
			for (size_t i = 0; i < values.size(); ++i) {
				if (!IsShown(i))
					continue;
				ibString text;
				if (line.m_attr->AttrOf(i).TextOf(values[i], text))
					n.m_texts.emplace(column, std::move(text));
				++column;
			}
		}
		n.m_path             = m_open;   // the address, snapshotted as it stood
		return n;
	}

	bool IsFiguresAlone() const { return m_figuresAlone; }

	void Push(const std::vector<ibValue>& values) { m_open.push_back(ShownValues(values)); }
	// Guarded: a walk closing more than it opened would take the stack negative and every address
	// after it would be wrong — silently, which is the failure worth spending a branch on.
	void Pop() { if (!m_open.empty()) m_open.pop_back(); }

private:
	bool IsShown(size_t i) const { return i >= m_shown.size() || m_shown[i]; }

	// A line arrives with the whole schema's values; it keeps those of the shown columns, so they line up
	// with Columns() positionally — the address of a heading as much as its figures.
	std::vector<ibValue> ShownValues(const std::vector<ibValue>& values) const
	{
		std::vector<ibValue> shown;
		shown.reserve(values.size());
		for (size_t i = 0; i < values.size(); ++i)
			if (IsShown(i))
				shown.push_back(values[i]);
		return shown;
	}

	ibString                          m_name;
	bool                              m_begun = false;
	bool                              m_figuresAlone = false;
	std::vector<bool>                 m_shown;   // per schema column (ibCompositionOutputInfo::m_shown)
	std::vector<ibComposedColumn>     m_columns;
	bool                              m_totals = false;
	std::vector<std::vector<ibValue>> m_open;   // the walk's cursor, kept because the walk hands none
};

// ==========================================================================
// A GROUPING output — the row dimension makes the groups, and the schema's columns ARE the columns:
// a line's values line up with Columns() positionally. Nothing reads across, so OnColumn stays at
// the base's do-nothing; a grouping has no column axis to lose.
// ==========================================================================
class BACKEND_API ibGroupingComposeDriver : public ibComposedDriverBase
{
public:
	const std::vector<ibComposedNode>& Lines() const { return m_lines; }

	ibComposedTable GetTable() const override { return { Columns(), m_lines, IsFiguresAlone() }; }

	void OnOutputBegin(const ibCompositionOutputInfo& info) override
	{
		ibComposedDriverBase::OnOutputBegin(info);
		m_lines.clear();
	}
	void OnGroupBegin(const ibCompositionLine& line, const std::vector<ibValue>& values) override
	{
		m_lines.push_back(Node(line, values, /*heading*/ true));
		Push(values);
	}
	void OnRow(const ibCompositionLine& line, const std::vector<ibValue>& values) override
	{
		m_lines.push_back(Node(line, values, /*heading*/ false));
	}
	void OnGroupEnd(const ibCompositionLine& /*line*/, const std::vector<ibValue>& /*values*/) override
	{
		Pop();
	}

private:
	std::vector<ibComposedNode> m_lines;
};

// ==========================================================================
// A CROSS-TABLE — the row dimension makes the groups, the COLUMN dimension makes NEW COLUMNS, one
// per value it meets, and the resources sit at the crossing. So the column set is declared nowhere:
// it GROWS with the data, which is the whole difference from the grouping above. `Columns()` (the
// schema's) still names the resources; the AXIS is what a reader lays the table out by.
//
// ⭐⭐ THE COLUMN AXIS IS SETTLED BEFORE THE FIRST ROW. The cells of the ROOT heading arrive first,
// so by the time any row is written every column it can land in already exists, IN THIS ORDER —
// which is why a printed cross-table carries its total column leftmost, ahead of the values. Kept in
// arrival order: the fold sends a grouping's values in the grouping's order, and the order IS the axis.
// ==========================================================================
class BACKEND_API ibCrossComposeDriver : public ibComposedDriverBase
{
public:
	const std::vector<ibComposedNode>& Rows() const { return m_rows; }
	const std::vector<ibComposedNode>& Axis() const { return m_axis; }

	// How many of Axis() stand under the first `rows` of Rows(), the root heading's included. A cell comes under the
	// row whose heading came before it, so a reader that keeps only the first rows keeps exactly these: a cell is the
	// crossing of a row and a column, and cutting the axis by its own count cut the rows' cells off in the middle.
	std::size_t AxisUnder(std::size_t rows) const
	{
		return static_cast<std::size_t>(std::upper_bound(m_axisRows.begin(), m_axisRows.end(), rows) - m_axisRows.begin());
	}

	// The rows, and after their own figures - what each adds up to - a column for every value the columns were made of.
	ibComposedTable GetTable() const override;

	void OnOutputBegin(const ibCompositionOutputInfo& info) override
	{
		ibComposedDriverBase::OnOutputBegin(info);
		m_rows.clear();
		m_axis.clear();
		m_axisRows.clear();
	}
	void OnGroupBegin(const ibCompositionLine& line, const std::vector<ibValue>& values) override
	{
		m_rows.push_back(Node(line, values, /*heading*/ true));
		Push(values);
	}
	void OnRow(const ibCompositionLine& line, const std::vector<ibValue>& values) override
	{
		m_rows.push_back(Node(line, values, /*heading*/ false));
	}
	void OnGroupEnd(const ibCompositionLine& /*line*/, const std::vector<ibValue>& /*values*/) override
	{
		Pop();
	}

	// ⭐ A COLUMN HEADING AND A COLUMN'S CELL COME THROUGH THE SAME DOOR, and only the kind tells them
	// apart — the spreadsheet driver branches on exactly this (`Detail` -> a cell, otherwise a
	// heading). Recorded rather than resolved: which of the two a reader wants depends on the
	// question, and deciding here would throw one of them away.
	void OnColumn(const ibCompositionLine& line, const std::vector<ibValue>& values) override
	{
		m_axis.push_back(Node(line, values, /*heading*/ line.m_kind != ibSelectorNodeKind::Detail));
		m_axisRows.push_back(m_rows.size());
	}

private:
	std::vector<ibComposedNode> m_rows;
	std::vector<ibComposedNode> m_axis;
	std::vector<std::size_t>    m_axisRows;   // m_axis[i] came when Rows() held this many
};

#endif
