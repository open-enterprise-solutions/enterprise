# The query language

**What.** A query is text in the application's words - `SELECT … FROM Document.Sales.Goods WHERE
Product.Manufacturer = &Maker TOTALS SUM(Amount) BY Product` - with parameters written `&Name`. The text is
read, written and rewritten in the core (`core/query`), so the studio's query constructor and the server
hold the same tree. On the server it is lowered into the one door every read goes through, and from
there into the SQL of the base's DBMS.

**Why.** The author of an application names objects and attributes, not tables and columns: a reference
stored in several columns, a composite type in a tag and a value, a table whose name is an id. The text
says the meaning; the engine knows the storage. And one door under every front-end - this text, LINQ in
a script, a report, a list - is one place for rights, row restrictions, locks and the dialect.

## The language

- **Sources.** Objects and their tabular sections; registers and their readings (`Balance`, `Turnovers`,
  `SliceLast`, … - [registers.md](registers.md)); a temporary table made earlier in the package or held by
  a temporary tables manager (`FROM Goods`); a value table handed in as a parameter (`FROM &Goods`); the
  registration journal's events, `Journal.Events(&BeginOfPeriod, &EndOfPeriod)` - read from the journal's
  own files, joined to the application's tables in memory, by the right that opens the journal. LINQ
  reads any of them by the same name: `Data.From("Journal.Events", Begin, End)`; the platform's own sources
  are also members, `Data.Platform.Journal.Events` (the whole journal). A source's readings and tabular
  sections are its members, with the same arguments: `Data.AccumulationRegisters.Stock.Balance(At)`,
  `Data.Documents.Sale.Goods`.
- **References.** `Product.Manufacturer.Name` follows the reference and joins by itself. `REFS` tests a
  reference's kind; `VALUE(Catalog.Units.Piece)` names a predefined value; `IN HIERARCHY` takes a group
  and everything under it.
- **Expressions.** `CASE`, `CAST` (a narrowing - a composite to one kind, a number to a precision - not
  a conversion), `ISNULL`, `LIKE`, `BETWEEN`, `IN` a list or a subquery; date parts `YEAR` … `SECOND`,
  `BEGINOFPERIOD`, `ENDOFPERIOD`, `DATEADD`, `DATEDIFF`, `DATETIME`; `SUBSTRING`, `VALUETYPE`, `TYPE`,
  `PRESENTATION`, `REFPRESENTATION`.
- **Grouping and windows.** `SUM`, `COUNT`, `MIN`, `MAX`, `AVG`, `GROUP BY`, `HAVING`, `DISTINCT`,
  `FIRST n` (the row limit; `TOP n` is read too); window functions over `OVER (PARTITION BY … ORDER BY … ROWS | RANGE …)`, `ROW_NUMBER`, `RANK`,
  `DENSE_RANK`.
- **Totals.** `TOTALS SUM(Amount) BY Product HIERARCHY, (Partner, Contract), Period PERIODS(Month, &From,
  &To)` turns the result into a tree of subtotals: `OVERALL` for the grand total, a bracketed level keyed
  by several fields, a level that fills its calendar, and `SPLIT` to fold the same rows several ways
  beside the main tree.
- **A package.** Statements separated by `;`. `INTO` makes a temporary table (`INDEX BY` its columns),
  `DROP` releases it, `ONTO` names a result, `LINK` relates named results by joins (a report composes over
  them as its data sets, [reports.md](reports.md)), `LOCK` holds values of
  tables - a step: what is read after it is read under it; its `WHERE` is any condition, its equalities the
  keys - until the transaction ends, or with none open while its query runs. A `TempDataManager` keeps
  temporary tables past one query, never a lock ([record-locks.md](record-locks.md)).
- **`SELECT ALLOWED`** reads rows the user may not see as none, instead of a refusal
  ([access-rights.md](access-rights.md)). It is said once, for the whole query: every query nested in it -
  `FROM (SELECT …)`, a `UNION` branch, `IN (SELECT …)` - reads under it.

## What it guarantees

- **One door.** Text, LINQ, reports, dynamic lists and object reads lower into the same door; rights and
  row restrictions are enforced there, for all of them alike.
- **No SQL is written by hand.** A query becomes a structured description that each DBMS's dictionary
  spells; a value is always bound, never pasted into the text.
- **One answer wherever it is computed.** What the database cannot compute (a reading built in memory, a
  table handed in) is joined and compared in memory by the same rules - `NULL`, comparison and identity
  as SQL defines them - and a computed side's keys are pushed into the database side's read, so only rows
  that can join are fetched.
- **A refusal says where.** A form the language does not take is refused at its position with a sentence
  - `INDEX BY` without `INTO` or over a field the statement does not output, `TOTALS` with `INTO`, a
  hierarchy over a level of several fields - never read as something else.
- **Measured.** Each query's road and the time of each stage go to the technology journal.

## Where it stops

- The keywords are English; the names in a query are the application's.
- A named result is a server-side `WITH` where the DBMS reads one and the select has a server-side form; a
  named result with `TOTALS` or `UNION`, or one over a source computed in memory, is taken as rows.
- A `UNION` branch that reads one table's columns as they are is a derived table of the same statement.
  A branch that groups, limits or computes is computed in memory.
- A dialect is sent only the forms it promised to take. The generic ODBC dialect promises neither window
  functions nor `WITH`; a query that needs them there is computed in memory or refused with a sentence.
- A periodised calendar is built on the server up to 200 periods; past that, in memory.
