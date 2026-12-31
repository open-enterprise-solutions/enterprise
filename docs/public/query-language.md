# The query language

**What.** A query is text in the application's words - `SELECT … FROM Document.Sales.Goods WHERE
Product.Manufacturer = &Maker TOTALS SUM(Amount) BY Product` - with parameters written `&Name`. The text is
read, written and rewritten in the core (`core/query`), so the studio's query constructor and the server
hold the same tree. On the server it is lowered into the one door every read goes through. What leaves the
door is a structured description of the query, run in one of two places: spelled in the SQL of the base's
DBMS, or executed by the engine's own base in memory over rows it holds.

**Why.** The author of an application names objects and attributes, not tables and columns: a reference
stored in several columns, a composite type in a tag and a value, a table whose name is an id. The text
says the meaning; the engine knows the storage. And one door under every front-end - this text, LINQ in
a script, a report, a list - is one place for rights, row restrictions, locks and the dialect.

## The language

- **Sources.** Objects and their tabular sections; document journals (`DocumentJournal.Trade`, one union of
  its documents); registers and their readings (`Balance`, `Turnovers`, `SliceLast`, … -
  [registers.md](registers.md)); a nested query (`FROM (SELECT …) AS T`); a temporary table made earlier in the package or held by
  a temporary tables manager (`FROM Goods`); a value table handed in as a parameter (`FROM &Goods`), whose
  fields, until it is handed in, are the ones the query names - `SELECT *` names none; the
  registration journal's events, `Journal.Events(&BeginOfPeriod, &EndOfPeriod)` - read from the journal's
  own files, joined to the application's tables in memory, by the right that opens the journal. LINQ
  reads any of them by the same name: `Data.From("Journal.Events", Begin, End)`; the platform's own sources
  are also members, `Data.Platform.Journal.Events` (the whole journal). A source's readings and tabular
  sections are its members, with the same arguments: `Data.AccumulationRegisters.Stock.Balance(At)`,
  `Data.Documents.Sale.Goods`.
- **References.** `Product.Manufacturer.Name` follows the reference and joins by itself. A walk that reaches nothing - an empty
  reference, an object that is gone, a kind with no such field - is `NULL`, selected, compared, folded and grouped alike;
  `ISNULL(Product.Manufacturer.Name, "")` gives it a value. `REFS` tests a
  reference's kind; `VALUE(Catalog.Units.Piece)` names a predefined value; `IN HIERARCHY` takes groups
  - parameters and `VALUE(…)`, one or several - and everything under them. A sort by a reference, its `MIN` and its `MAX` go by its kind's order: a document
  by its moment, an account by its code, a catalog by what it is presented by. `>`, `<` and `BETWEEN` take the same order, so a table is
  walked by portions: `SELECT FIRST 100 … WHERE Ref > &Last ORDER BY Ref`. Documents of one second stand by their kind, and within a kind the one entered first stands first - everywhere alike.
  A dot after a reference joins a table for every kind it may hold: give a field the kinds that can stand there, not "any".
- **Joins.** `INNER`, `LEFT`, `RIGHT`, `FULL`, on any condition; two sources with no condition are
  multiplied. `UNION` and `UNION ALL` stack selects of the same width, the columns named by the first and
  holding the values of every one of them; the `ORDER BY`
  after the last sorts them all, by anything the first selects and by a field of a reference it selects.
- **Expressions.** `CASE`, whose arms may be of different kinds, `NULL` and `UNDEFINED` among them, `CAST` (a narrowing - a composite to one kind, a number to a precision - not
  a conversion), `ISNULL`, `LIKE` (`%` any run, `_` one character, `[0-9]` one of a class, `[^0-9]` one out of it, the case aside), `BETWEEN`, `IN` a list or a subquery, several fields at once too
  (`(Item, Warehouse) IN (SELECT …)`); date parts `YEAR` … `SECOND`,
  `BEGINOFPERIOD`, `ENDOFPERIOD`, `DATEADD` (the empty date moved back stays the empty date), `DATEDIFF`, `DATETIME` - a field kept
  without its time is the moment its day begins, so the end of its day is 23:59:59; `SUBSTRING`, `VALUETYPE`, `TYPE`,
  `PRESENTATION`, `REFPRESENTATION`.
- **Grouping and windows.** `SUM`, `COUNT`, `MIN`, `MAX`, `AVG`, over `DISTINCT` values too; `GROUP BY`;
  `HAVING`, which takes the conditions `WHERE` takes, over the groups' figures (`SUM(A) + SUM(B) <> 0`);
  `DISTINCT`; `FIRST n` (the row limit; `TOP n` is read too); window functions over
  `OVER (PARTITION BY … ORDER BY … ROWS | RANGE)`, `ROW_NUMBER`, `RANK`, `DENSE_RANK`, alone or inside a value:
  `Amount * 100 / SUM(Amount) OVER (PARTITION BY Buyer)` is a row's share of its buyer's whole.
- **Totals.** `TOTALS SUM(Amount) BY Product HIERARCHY, (Partner, Contract), Period PERIODS(Month, &From,
  &To)` turns the result into a tree of subtotals: `OVERALL` for the grand total, a bracketed level keyed
  by several fields, a level that fills its calendar, and `SPLIT` to fold the same rows several ways
  beside the main tree. The groups stand as `ORDER BY` first meets them; a level's field written first there comes first
  (`ORDER BY Product, Period`). A figure may be worked out of figures (`SUM(Accrued) - SUM(Deducted) AS ToPay`) and
  computed over a named level (`SUM(Amount) OVER Product`), a share's denominator.
- **Balances by period.** A period's opening is its first day's and its closing its last day's, never the
  days added up. A register's `BalanceAndTurnovers` says which of its fields is which; over another source the
  select says it: `ROLE PERIOD | DIMENSION | OPENING | CLOSING`.
- **A package.** Statements separated by `;`. `INTO` makes a temporary table (`INDEX BY` its columns),
  `DROP` releases it, `ONTO` names a result, `LINK` relates named results by joins (a report composes over
  them as its data sets, [reports.md](reports.md)), `LOCK` holds values of
  tables - a step: what is read after it is read under it; its `WHERE` is any condition, its equalities the
  keys - until the transaction ends, or with none open while its query runs. A `TempDataManager` keeps
  temporary tables past one query, never a lock ([record-locks.md](record-locks.md)).
- **A period and a periodicity may be parameters.** `Turnovers(&From, &To, &Periodicity)`: an empty value is not there -
  no boundary, the interval read whole, which is what the word `Period` says too. A periodicity and a fill method take
  a word of their list, nothing, or a parameter of their own type (`TurnoverPeriodicity`, `TurnoverFillMethod`);
  anything else is refused. A parameter of a report's query takes the type of its place by itself, and its reader picks
  the value from a list. A period field the value picked does not give comes back empty.
- **`Auto` is the periodicity of the fields read.** `Turnovers(&From, &To, Auto)` offers `PeriodDay`, `PeriodMonth`,
  `Recorder` and the rest, and the table is cut by the finest of those the query - a report's grouping - takes: by
  months where the month is read, by documents where the recorder is, whole where nothing of the period is.
- **A report's filter over a field of a virtual table is that table's condition.** The field is followed to the table it
  comes from; where a `LEFT JOIN` brings the table, every row of the other side stays: every item, and the stock of the
  one warehouse asked for. A `WHERE` written in the query means what it means in SQL.
- **What is read, and where a filter goes, is the engine's.** A field nobody reads is not fetched, a `LEFT JOIN` it
  alone needed is not made; a report's filter on a field is followed to the table it comes from and read there - a
  balance computed for the warehouse asked, not for every one - wherever the answer is provably the same. A report
  asks its author's query for the fields it shows, groups, orders or filters by: a register's table is folded at those.
- **`SELECT ALLOWED`** reads rows the user may not see as none, instead of a refusal
  ([access-rights.md](access-rights.md)). It is said once, for the whole query: every query nested in it -
  `FROM (SELECT …)`, a `UNION` branch, `IN (SELECT …)` - reads under it.

## What it guarantees

- **One door.** Text, LINQ, reports, dynamic lists and object reads lower into the same door; rights and
  row restrictions are enforced there, for all of them alike.
- **No SQL is written by hand.** A query becomes a structured description that each DBMS's dictionary
  spells; a value is always bound, never pasted into the text.
- **One answer wherever it is computed.** When one connection cannot read every source (a reading the engine
  builds itself, a table handed in, another base), each source is copied into the base in memory and the same
  description runs there: the same translation, the same rules of `NULL`, comparison and identity. The keys of
  the side already read are pushed into the other side's read, so only rows that can join are fetched.
- **Only what is read is read.** A nested query is sent without the outputs its reader does not name, and a
  table joined on the left by its key for a field nobody reads is not joined. The rows are the same with and
  without them, so one wide query may serve many readers.
- **A refusal says where.** A form the language does not take is refused at its position with a sentence
  - `INDEX BY` without `INTO` or over a field the statement does not output, `TOTALS` with `INTO`, a
  hierarchy over a level of several fields - never read as something else.
- **Measured.** Each query's road and the time of each stage go to the technology journal.

## Where it stops

- The keywords are English; the names in a query are the application's.
- A named result is a server-side `WITH` where the DBMS reads one and the select has a server-side form; a
  named result that groups, or has `TOTALS` or `UNION`, or reads a source computed in memory, is taken as rows.
- An output over a register's reading is always read, named by the reader or not: what a query takes of a
  reading decides its rows.
- A `UNION` branch that reads one table's columns as they are is a derived table of the same statement.
  A branch that groups, limits or computes is computed in memory.
- A dialect is sent only the forms it promised to take. The generic ODBC dialect promises neither window
  functions nor `WITH`; a query that needs them there is computed in memory or refused with a sentence.
- A periodised calendar is built on the server up to 200 periods; past that, in memory.
