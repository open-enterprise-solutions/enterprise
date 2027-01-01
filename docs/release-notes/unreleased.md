# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

- `LIKE` knows a class of characters: `[0-9]`, `[^A-Z]`. It used to look for the brackets and find nothing.
- `EXISTS` is refused with what to write instead, and not as a text after the query.
- An enumeration is walked by its own name, in the order its values stand in: `foreach (rate In Enumerations.VatRates)`.
- A measurement names the statements that join a table for every kind of a reference (`joins`), and the corpus says what to write instead.
- An assistant that writes a module is told of a shared module's name taken for a variable (`namesTaken`), and which of its lines ask the base inside a loop, through a routine too
  (`queriesInLoops`), and the corpus says how to ask once: `asking-once`, `sets-from-a-query`.

## Forms

- **A context menu comes over a line of a list**, not only beside the lines: in every list of the desktop's windows the right button over a
  line selected it and nothing more.
- **The arrows left and right go along the cells of a row** on the desktop, in a table and in a list. They were taken and did
  nothing: the table asked whether a row has one value by the columns' places and not by their numbers, and heard yes.

## The browser client

## Metadata

- **Several kinds of document can share one number series: a *Document numerator*.** It sits under
  *Documents → Document numerators* and says what a number of the series is (a string or a number, and its
  length), the period it starts again in and whether a number may stand twice. A document that names it in
  its new `Numerator` property takes the next number of the shared series, its `Number` takes the numerator's
  type, and its own *Number periodicity* is not shown; the first number reads every member's table. With
  *Check unique* on (the default), a write whose number another document of the series already has in the
  period is refused, naming that document. A numerator a document names is not deleted. A document that names
  none numbers as before. See [document-numerators.md](../public/document-numerators.md).

## Fixes

- **Two people may set two constants at once in a base where none was set yet.** All of them stand in one row, and the first write made
  it: two at the same moment both tried, and the second was refused over a key. The row comes with the update of the database now.
- **A copy of an object keeps its shared attributes and its options,** as it kept its sections and its roles.
- **A cell with a list is written as soon as it is left**, whatever it is left for. In the query constructor it stood open over the lines, and
  closing later it put back what it had held, over what had been done meanwhile.
- **Two writes of one row say what has happened**: *Somebody else is writing the same data and has not finished yet. Try again*, before the
  server's own words.
- **A refusal to read a JSON or an XML names the place in the text** and no class of the platform: *JSON: malformed at byte 10*.
- **A section offers no Create for a register a document writes** - an information register subordinate to a recorder, a calculation register.
- **A list that shows a field through a reference turns its pages without repeating a row or passing one over.** `T.Recorder.Number`
  beside a sort by the recorder: documents of two kinds and one second were sorted by their keys alone, and the next page was asked for
  by the kind first.
- **A walk through two references of several types finds a field any of them has.** `Batch.Basis.Opened`, both references
  to any document, was refused with "none of the types 'Basis' may hold has it" when the first document that has a `Basis`
  allows no document with `Opened` there, though another does.
- **A reference reached through a reference of several types comes back whichever kind it is.** `Batch.Basis` was read by the
  type of the first document's `Basis`: when that one is narrower than another's, the other's values came back empty in the
  table a query is unloaded to, rows and totals alike, and a report lost its headings without a word.
- **A platform built on a Mac finds a text in a set of texts again.** With the C++ library of the current macOS SDK a set looked its texts
  up in another order than it kept them in and missed some: a query that reads ten fields or more through a join was refused with
  "Column unknown".
- A condition `IN HIERARCHY` is one statement whatever it starts from. Its text was another for every value, and the database
  prepared it anew each time: a month's closing in an accounting application spent a third of its time on it.
- `MAX(CASE WHEN F.Name = P.Name THEN 1 ELSE 0 END)` over a join is answered: a fold of a comparison between two fields was
  refused.
- **An expression walks on from the field it is grouped by.** `SUBSTRING(B.Account.Code, 1, 2)` or a `CASE` over `B.Account.Code` under
  `GROUP BY B.Account` was refused as a field neither grouped nor aggregated, while the walk standing alone was answered.
- `CASE WHEN SUBSTRING(Code, 1, 2) IN ("92", "95") THEN …`: a condition inside a `CASE` takes a computed value on the left of `IN`,
  `LIKE` and `BETWEEN`, as it did on the left of a comparison.
- **A `CASE` holds what its branches give though none of them is a field.** `CASE WHEN … THEN &One ELSE &Two END` over two references
  came back as Null and was equal to neither; a cut text beside a reference came back as a letter of its key, a number beside
  a text as that number's text. Nothing was said. `MAX` and `COUNT(DISTINCT …)` of such a `CASE`, and of an `ISNULL` of references, are right too.
- **A table is walked by portions past the last reference.** `SELECT FIRST 100 … WHERE Ref > &Last ORDER BY Ref` passed over most of the
  rows with nothing said: the sort takes the kind's order, a catalog by its description and a document by its date, and the comparison took the key.
- **Two documents of one second stand in one order: by their kind, then by their key.** The sort of a query, a condition past a
  moment, a balance at a document and a sequence's border each told documents of different kinds apart in their own way. A sequence stopped short of its end, a slice at a
  document left out those of other kinds, and two moments' columns were compared by their dates alone.
- **Of two documents of one kind and one second the one entered first stands first.** They are told apart by their keys, and the
  keys were random: two receipts, both dated the start of a day, were posted in either order. The key of a new
  object is above those of the objects made before it. What a base already holds keeps its keys and its order.
- **A field through an empty reference is `NULL` in a query, whoever reads it.** It was selected as the empty value of its type, `0` or
  `""`, and summed, grouped by and compared as `NULL`: `= 0` and `IS NULL` held of one row at once, `ISNULL` never answered, and the value
  changed when a join was written beside it. The same of an object that is gone and of a kind that has no such field. A module that took
  the `0` writes `ISNULL(Item.Parent.Price, 0)`. In code, `Item.Parent.Price` of an empty reference is as it was. A list
  grouped by such a field shows two headings with nothing on them: the documents whose warehouse is empty, and those that have none.
- **A share of the whole is written where it is read.** `Amount * 100 / SUM(Amount) OVER (PARTITION BY Buyer)`, a `CASE` over
  `RANK() OVER (…)`: a window stands inside a value. It was refused, and the window had to be selected in a nested query first.
- **A value read out of a nested query keeps its decimals.** Beside a whole number - `ISNULL(DaysOver, Volume)`, the branches of a
  `UNION`, a field two kinds of document keep differently - 8137.5 was read as 8138: the first one's precision was taken for all.
- **The end of a day is its last second.** `ENDOFPERIOD` of a field kept without its time gave the day's beginning, and a condition up to
  it lost the day. Such a field stands in a `CASE` or an `ISNULL` beside a date and time as well: Firebird refused the query.
- **`DATEDIFF` of two parameters counted backwards** on PostgreSQL and SQLite: the dates were bound in each other's places.
  `DATEADD` of a constant date was refused on Firebird for the same reason. The empty date moved back is the empty date: one row whose
  date was not filled refused the whole query.
- `CASE WHEN Ref IN (SELECT …) THEN …` among the fields takes a select a `WHERE` takes, a comparison of two walks in it included, and
  `SELECT ALLOWED` reaches it.
- A number is written without the zeros a multiplication leaves: `1.5 * 2` is 3, not 3.0. A format that asks for decimals gives them.
- A constant is taken where a computed value is: `GROUP BY "Goods"`, `&Text LIKE "a%"`, `&Day BETWEEN 1 AND 5`.
- A walk of two steps over a table handed in, or over a reading computed in memory, is answered when every reference of the first step is
  empty: it was refused with "unknown table".
- `WHERE &Any OR Warehouse = &Warehouse` is no mistake while the query is being written: a parameter that stands as a condition by itself was
  told of as "not set" by the constructor and by `module_write`, where nobody could have set it.
- The tables a calculation register publishes follow its options as they are switched: the recalculation marks could not be
  read in the studio, and were called unknown by a check of a module, till the studio was started again.
- **A server is not used up by the people in it.** A session that had once read a register kept a connection to the database
  until its user left, and a reading took a second one beside the one it read on: with a pool of 32, the thirty-third
  person entering waited half a minute and was told "Database connection pool exhausted", with the server idle. A
  connection is a session's only while something runs or lives on it.
- An assistant putting documents into a section is told when several kinds of them stand there with no document journal over
  them, and the article on taking over another program names the journal among what is decided first.
- **A server does not fall as one person leaves and another comes.** The connection of a session that ended was given to the
  next one before what the first had left on it was closed, and the statement closed could be the newcomer's.
- **People waiting for the same rows are let in in the order they came.** A lock let go went to whoever was quickest, and
  of sixteen people posting over the same items one could wait many times longer than the rest.
- **Reading a Firebird base writes to it half as much.** A reading outside a transaction took two transactions that may write,
  one to be prepared in and one to run in, and each is written into the pages the base counts them on. It takes one, that
  only reads and still sees at each run what is committed by then.
- **A long run is not put out of the base as it ends.** A transaction that held many locks let them go one at a time, writing
  the whole lock file for each: 572 documents posted in one took 18 seconds after the commit. Every lock of the base waited,
  the thread that keeps the program's sessions alive among them, and another program took the silent session for a dead
  one: the window stayed open with nobody in it.
- **`NOT … IN HIERARCHY` walks the hierarchy once.** Over a large table it was walked anew for each of its rows: five seconds
  over a ledger of 174 000 lines and a chart of accounts. And a query or a register's records read inside another query are not
  sorted by their keys on the way: nothing asks for an order there.
