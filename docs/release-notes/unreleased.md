# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

- **A command a role may not use does not run.** The right *Use* of a shared command was declared and asked by nobody: a section
  showed the command and a button ran it, whatever the role said. Now it is refused, by its name, on every road, and a section does
  not list what may not be opened. A role that relied on it has to be given the right.

- **`Compose` of a report takes an output, and not the sheet itself**: `report.Compose(New CompositionSpreadsheetOutput(sheet))`.
  `report.Compose(sheet)` is refused, with the spelling that takes its place.

- **A window is written in the query language's own words.** `SUM(Amount) OVER Buyer`, `OVER (Buyer, Item)`, `OVER OVERALL`,
  `SUM(Amount) OVER (Buyer ORDER BY Date)`; a row's place is `RANK(Amount DESC)` and `RANK(Amount DESC) OVER Buyer`, its number
  `RECORDAUTONUMBER()`. `PARTITION BY`, `ROWS`, `RANGE`, `ROW_NUMBER` and `DENSE_RANK` are not read any more: a query that has them
  is refused on the word, with the spelling that takes its place.
- **A background job is named by its `Guid`**, as every other value of that type: `BackgroundJob.Guid` and `BackgroundJobs.FindByGuid(guid)` stand
  in place of `UUID` and `FindByUUID`, and a filter of `GetBackgroundJobs` by it is written `Guid`.
- **`BeforeDeleteRow` of a table comes before the deletion, from a person's action alone.** It came when the row was gone, for a row deleted
  by code as well, and `Cancel` only kept `OnDeleteRow` from coming. A handler that listened to deletions made by code listens to `OnDeleteRow`.
- **A number is written and read with the separators of the base's language.** A field, a column, a report, a message, `String()` and
  `Format()` write `1 234,50` in a Ukrainian or a Russian base and `1,234.50` in an English one; they wrote `1 234.50` in every one.
  The language is that of the base's regional setting, else the application's main one - of its Locale - and one for everybody in the
  base, whatever language they read the application in. `Number()` reads a text the same way, or as a literal with a point:
  `Number("12,5")` is 12.5 in a Ukrainian base and 125 in an English one, where a comma divides the digits and was refused; a plain space
  between the digits, `"1 234"`, is no number now. A search reads as `Number()` does, a field passes spaces over; an input mask and the
  calculator show the same point, and a report's figures go to Excel as numbers. What a format names - `NDS`, `NGS`, `L` - wins. **A
  text another program reads** - a file, a URL - is `Format(number, "NDS=.; NG=0")`: with `NG=0` alone it has the language's decimal
  separator (#955).

## Application

- **An application says whose it is.** Its root has *Brief information*, *Detailed information*, *Copyright*, *Vendor information
  address* and *Application information address*, each in every language of the application. The window About shows them, on the
  desktop and in the browser, over the facts of the session; what is empty is not shown, and an address is a link when it is one
  of the web. A module reads them by the same names: `Metadata.Copyright`.
- **An application starts under its own logo and stands under its own icon.** The root has two pictures more, *Logo* and *Icon*:
  the first is shown while the application starts, in place of the platform's, the second is in the window's title, on the taskbar
  and on the browser's tab. An SVG is drawn sharp at every size. Empty, the platform's stay.

- **An application has tests of its own.** A *scenario* is a module that says its tests - `Test("A sale takes the goods off the shelf",
  function () { … })` - and in each what it expects: `ExpectEqual`, `ExpectTrue`, `ExpectError`; `Press` and `Enter` work in an open form
  as a person does. Each test is a transaction rolled back at its end, the numbers given out with it, and begins from what `OnStart`
  prepares for it. It is run as each user chosen, under their roles; a test for a role is skipped for whoever has none of them.
  Scenarios are attached to the base (*Administration → Testing* in the studio), kept beside its users and moved as `.osc` files; the
  new program `apptesting` runs them - one after another, or several beside each other, each a session of its own, so that they meet at the
  same rows as people do; what runs now is seen in its window. Code sent by the assistant as a trial runs in the same sandbox now: a letter, a request or a
  background job is refused there. `apptesting --run` runs them with no window - those of a folder's files with `--folder` -, writes the
  outcomes into a sheet (`--report`) and answers by its exit code. An update names the attached scenarios that do not compile any more.
  An exchange with another system is tested against that system's test server: `AllowRequests("sandbox.example.com")` lets a
  scenario's requests there out of the sandbox, and there alone. In the studio a scenario, attached or opened from a file, is run from the
  bar of its own text. See [testing.md](../public/testing.md).

- **Checking a password costs half.** The two blocks the key makes are hashed once, not at each of the 600 000 rounds.
  A request to an HTTP service signs in each time, so it is answered sooner by as much. Stored passwords are read as before.

## Script language

- **An object is written as text and read back.** `JSONString(document)` and `XMLString(document)` write a document, an item of a
  catalog, any object of the base, with its tabular sections; `JSONValue(text)` answers the object of the same identity - the one that
  stands in the base, with what the text says over it, or a new one - and `Write()` keeps it. An object of the metadata is written by the
  same functions, as its file is.

- **A report is built and arranged from code**, whole. `New CompositionSchema` takes the query by `SetQueryText`, which reads its fields
  and its parameters at once and refuses one that does not hold up; its `Fields`, `Parameters`, `Resources` (a field folded, or a
  formula over folds) and `Variants` are lines that are added, found, walked and changed. A variant, a report and every node of a
  structure have `Settings` - Structure, SelectedFields, Filter, Sort, ConditionalAppearance, Parameters, OutputParameters - and
  what stands under a node is the Structure of its Settings. What a thing is, is said by an enumeration: CompositionNodeKind,
  GroupPeriod, AggregateKind, FilterNodeKind, SelectedFieldKind, BalanceRole, ShowMode beside those there were. Until now code could
  compose a report as it stood and give it parameters.
- **A report is composed to an output, and the output is given the target**: `report.Compose(New CompositionTableOutput(table))`
  fills a value table with the figures the sheet would print - a value tree with all of its lines by groups, an array with every
  output. Given none it makes one, `Table`, as the report is: any grouping makes a tree, the detail records alone are a table.
  `Compose` answers whether the report ran, and `IsEmpty()` of the output whether anything was found. A cross table
  has a column for every value. For a mailing's own text, a check, a further calculation.
- **What the program fixed in a report stands whatever setting is in force**: `report.FixedSettings.Filter` and
  `report.FixedSettings.Parameters`. A condition code added to `Settings` went away with the next variant the reader picked.
- **A refused reading of a register's balance, turnovers or slice names the register**, as people know it; it named the table in the base,
  `AccumulationRegister1435_Balance`.
- **The testing application has an assistant's port of its own**, 7376, and a key of its own, beside the studio's 7374 and the workspace's
  7375: an assistant may be at all three at once.
- **The testing application shows the active users**, the runs of scenarios among them, and the locks they hold.
- **A cell's details open on the reader's parameters.** They opened on the author's: the details of a figure of March, the period
  having been given by the reader, showed the default period and did not add up to it.
- **A search in a table whose filter is joined by "or" narrows it** - what was searched for was one more alternative, and rows that did not
  match stayed.
- **A resource has a title and an appearance in code**, on its own line: `margin.Title`, `margin.Appearance.Format`. A formula could be
  headed by nothing but its name, and printed every digit it had.
- **A report's heading calls a field what its columns call it**: a condition set from code was headed by the field's name in the query.
- **A list is arranged from code** by the same lines - `Filter`, `Sort` and `Grouping`, or `Settings`, which holds them - and reads its
  rows again at each change.
- **`Abs(number)`** - the number without its sign.
- **A setting is a value**: `Settings` of a report or a list, taken whole and given back, and `Schema` of a report. `SaveSettings(name,
  value)` keeps any value for the person under a name, `RestoreSettings(name)` answers it.
- **An object tells a module what it consists of.** `Metadata.Documents.Sale.Attributes`, `.PredefinedAttributes` and
  `.TabularSections`, a register's `.Dimensions` and `.Resources`, an enumeration's `.Values`: each a list walked with Foreach, read by
  name and asked with `Find(name)`, which answers Undefined for a name that is not there. A field says its `Type`, and every object its
  `FullName`, the name a query's `FROM` takes, a section's too. `Metadata.FindByType(TypeOf(value))` and
  `Metadata.FindByFullName("Document.Sale.Goods")` find an object. Until now an object told only its own properties.
- `LIKE` knows a class of characters: `[0-9]`, `[^A-Z]`. It used to look for the brackets and find nothing.
- `EXISTS` is refused with what to write instead, and not as a text after the query.
- An enumeration is walked by its own name, in the order its values stand in: `foreach (rate In Enumerations.VatRates)`.
- A measurement names the statements that join a table for every kind of a reference (`joins`), and the corpus says what to write instead.
- An assistant that writes a module is told of a shared module's name taken for a variable (`namesTaken`), and which of its lines ask the base inside a loop, through a routine too
  (`queriesInLoops`), and the corpus says how to ask once: `asking-once`, `sets-from-a-query`.

- **`RECORDAUTONUMBER()` numbers the rows of a query as they are shown**, by its own `ORDER BY`; `RECORDAUTONUMBER(Date, Number) OVER
  Buyer` by fields of its own, within each buyer. The word was read before and ran nowhere.
- **The place of a group, and its share, are asked of the query that groups**: `RANK(SUM(Amount) DESC)` and
  `SUM(Amount) * 100 / SUM(SUM(Amount)) OVER OVERALL` beside `GROUP BY Buyer`. They were refused, and the groups had to be a nested
  query.
- **One query groups the same rows several ways**: `GROUP BY GROUPING SETS ((Item, Warehouse), (Item), ())` is the details, the
  subtotal by item and the total one under another, on every database. A field a set goes without is `NULL` there, and
  `GROUPING(Warehouse)` says 1 of such a row.
- **A call the query language does not have is refused by its name**; it was read as a field, and the complaint was about the bracket.

- **A register's record has its moment.** `PointInTime` of a movement and of an entry - its period together with the document that wrote
  it - is read, compared and sorted by in a query, as a document's and a sequence's are.

## Forms

- **A table asks its form before a person adds or deletes a row**, on the bar, in the context menu and by a key. `BeforeAddRow (Control, Cancel,
  Clone, Folder)` was never raised: a form can open a picker in place of an empty line now, or take no line at all. `BeforeDeleteRow` can keep the
  row, and its `CurrentRow` is the row to be deleted and not the one after it. Code adds and deletes rows without being asked. (#1068)
- **A context menu comes over a line of a list**, not only beside the lines: in every list of the desktop's windows the right button over a
  line selected it and nothing more.
- **The arrows left and right go along the cells of a row** on the desktop, in a table and in a list. They were taken and did
  nothing: the table asked whether a row has one value by the columns' places and not by their numbers, and heard yes.
- **A cell that takes no editor opens none.** A double click, Enter or F2 on it opened the row's first cell that takes one and took the
  cursor there. A row picked whole and the Edit command still open its first.

## The browser client

- **On a phone a card shows the fields that hold something**: an empty one took a line, and two documents filled the screen. The sign-in page no
  longer scrolls past its window.

## Studio

- **A query's groupings are one tree in the constructor**, and are made with the mouse: one grouping is its fields, several are nodes, each with its
  own, and the one with none is the grand total. A field is dragged onto the grouping it goes into, or carried from one to another.
  Saying what a figure is *computed over* leaves the groupings as they stand.
- **A qualifier of a `TypeDescription` is taken by its kind, wherever it stands**: `New TypeDescription("String", New QualifierString(20))` is a
  string of twenty. Read by its place, it was lost without a word, and the 64-bit build fell. What is no qualifier, or a second one of its kind, is
  refused by the number of the argument (#1064).
- **The query's check reads a name of `TOTALS` as the run does**: a total over a field selected under another name ran, and the constructor stood
  red over it.
- **A base is published on the web with the mouse**: Administration → Web addresses has its name, its port, *Publish*, *Stop*, *Open in the
  browser*, and below every address it may answer at - an HTTP service of the application, the assistant - whole, and switched by a tick. The
  web server reads and writes `web.conf` by one class with the studio, and a run started for one base serves that base alone.
- **Several sessions stopped in the debugger are shown one after another.** Scenarios run beside each other come to a breakpoint at once: the
  studio showed the last of them, and the others stood for good. The next is shown as the one before it goes on; a step is the session's that was
  told to make it; and a stopped session hears the end of its run - *Stop*, Active Users, the program closed.
- **A scenario made with File → New is saved into its file.**
- **Everything at once**: beside each single arrow of the constructors stands a double one, which carries over all there is or takes all of it
  away.
- **A sum is offered where there is something to add**: a reference to one of several documents was offered `SUM` first, as a number is, and the
  DBMS was the one to refuse it.
- **An open module shows what somebody else has written in it** - an assistant, another window. The tab kept the text it was opened with, and the
  next key handed that one back over theirs.
- **The query's check says what the run says** of a window in a condition, and a word of another dialect is told what it is called here: `LIMIT`,
  `ROLLUP`, `ROW_NUMBER`, `COALESCE`.
- **Several people develop one application** through a git repository, from a pane of the studio, *Application → Group development*:
  a shared folder or an address, and then two lists - what I have changed, with one button that puts it into the repository, and what the
  others have, with one that takes it. Whose stays is asked where both changed one place, and nowhere else. Git and the working copy are
  the developer's own, on the computer the studio runs on, with their own access; a folder on the office network does for a repository
  ([application files](../public/application-files.md)).
- **The query constructor works a grouping out itself.** A function chosen for one field groups by the others, a field added later joins
  them, one taken out of the query leaves them: a query that folds is no longer refused for a field nobody grouped. *Add a grouping*
  asks the same rows several ways. Beside a figure stand *Computed over* and *By order*: a share, a running total, a place and a row's
  number are picked with the mouse. In an expression a function picked from the list leaves the caret inside its brackets, so the field
  picked next is its argument; the words of a window are in the list as well, and a share in per cent is written from it.
- **A report's schema is kept in a file**: *Save to file* and *Load from file* over the schema's window in the studio. It is the text
  `JSONString(schema)` writes, so a file made by either opens in the other.

## Metadata

- **An attribute may be an identifier.** The type `Guid` stands in the list of types beside the string and the date: an attribute, a
  dimension, a characteristic holds an identifier another system or a device gave. It is kept as sixteen bytes, found, linked,
  sorted and grouped by the base; a field lets it be typed through a mask of its five groups; an empty one is empty, and
  `New Guid` makes one.

## Fixes

- **Two people may set two constants at once in a base where none was set yet.** All of them stand in one row, and the first write made
  it: two at the same moment both tried, and the second was refused over a key. The row comes with the update of the database now.
- **Code run by `Execute` inside a scenario's test stays inside it.** A text run that way was ordinary work again: a letter sent by it
  would have gone.
- **A window ordered by a reference goes by its kind's order.** `SUM(Amount) OVER (ORDER BY Document)` walked the documents in the order they were
  entered, while `ORDER BY Document` of a query sorts them by date: a running total over lots came out wrong, with nothing said, once a
  document was entered with an earlier date.
- **A window keeps rows apart, and sorts them, by the whole of a field**: a field of several types was kept apart by the first of them
  alone, and a point in time was sorted by its date without the document.
- **A column a window computed is a number wherever it is read.** In a temporary table it had no type, and arithmetic over it in an `ON`
  found no rows at all.
- **Two references are compared in the order a sort puts them.** `B.Ref < A.Ref` between two fields compared the bare keys, which
  stand in no order: of the pairs of documents dated one before the other it gave about half, with nothing said. It goes by the
  date and then by the reference now, items by their description, an empty reference before every other — in a `WHERE`, a `CASE`,
  a link and an outer join alike, as `ORDER BY`, a window and a comparison with a parameter already did.
- **A copy of an object keeps its shared attributes and its options,** as it kept its sections and its roles.
- **A merge with an application from a file takes what was chosen,** its forms with what is in them. The window closed, and nothing had changed.
- **The folder selection form chosen for a catalog by default is kept:** it was forgotten with the next opening of the application.
- **A report or a data tool that is a page of an object is not told it stands in no section.**
- **An application kept as files is a sixth of the files it was.** Every object wrote four empty binary files beside itself — its
  sections, roles, shared attributes and options, naming nothing. A set that names nothing is not written; an application of a
  hundred documents is 7 676 files instead of 47 769. An export into a folder that already holds one writes what differs and
  leaves the rest, so Git sees the files that changed.
- **UNDEFINED in a field of several types is equal to itself between two columns.** `= UNDEFINED` found such a row and a `UNION` laid
  two of them into one, while a join by the field, `IN` a subquery and a register's condition by it lost the row: its key was written
  as `NULL`. It is written as an empty key now, so `IS NULL` does not find it any more, and the empty references of two types are not
  equal to each other in a join. Rows written before keep their `NULL` until they are written again.
- **An analytic kept in a temporary table is linked by its value.** A field that takes its types from a chart of characteristic
  types — an account dimension, a payment's analytic — went into a temporary table typed by the chart rather than by what it
  holds, and a join by it, or a comparison with another field, was refused with *Column unknown*.
- **A walk through a reference of several kinds looks one table through, not each.** A register's recorder may be any of its documents, and a
  sort by it, or a field through it, joined them all by the key alone: 6 271 entries of a ledger with 107 kinds of document took 10.5
  seconds to sort, and take a tenth of one.
- **A value table and a value tree are written down with their rows**, as an array is: given to a report's parameter, copied for `Val`, sent to a
  background job, turned into JSON. Each of those was refused, and a report took the table and failed as it was composed.
- **A report whose parameter is worked out by an expression is composed by the code of a module**, as it is from its window. In a form's
  code, a background job or a mailing it was refused: *Outer frame not bound*.
- **A condition added by code compares with 0, `False` and `""`.** `Filter.Add("Amount", ComparisonKind.Greater, 0)` took the zero for a value
  not given.
- **A share in a report's resource is a share.** In `SUM(Amount) * 100 / SUM(Amount) OVER Product` the level was the whole figure's, and every
  line showed 100. `OVER` belongs to the call it stands after, as in a selection; a whole figure takes a level after brackets round it:
  `(SUM(Accrued) - SUM(Deducted)) OVER Employee` (an older text without them means something else now). `OVER OVERALL` is the whole report:
  the constructor and the composer offer it in *Computed over*.
- **A resource computed over a level is folded by the database** with the report's other figures. A share, a level's total beside each line
  (*Computed over*) brought every record to the application: over two million accruals a report took 2.3 seconds without a share and 22 with
  one, and takes 2.3 with it now.
- **A resource is computed over a level whose field is not selected.** The report was refused: "no such grouping". A share in per cent was
  divided by zero on the report's own line.
- **Two figures over one field agree about what is not there.** `COUNT(Amount)` beside `SUM(Amount)` counted the records without an
  amount, and the least of them was 0.
- **A report nothing was found for is an empty report.** With a share among its resources (`SUM(Profit) * 100 / SUM(Amount)`) it was refused as
  a division by zero.
- **A query is sorted by what it computes, under the name it gave it**: `SELECT ISNULL(S.Kind, 0) AS K, COUNT(*) … GROUP BY ISNULL(S.Kind, 0)
  ORDER BY K` ended in an error of the database, and beside a join every such sort was refused.
- **A fold through a reference of several kinds stands beside a join**: `SUM(S.Recorder.Amount)` grouped by a field of the joined table was
  refused.
- **A table unloaded from a query is read back by its columns' own types.** `T.Name + "!"` over such a table, handed to the next query as a
  parameter, answered 0.
- **A window inside an expression counts the rows the whole `WHERE` kept.** `RECORDAUTONUMBER(Date) + 1` beside a condition over two tables
  (`WHERE A.Amount + B.Amount > 100`), or one over a presentation, numbered the rows before that condition, with nothing said.
- **A condition over a presentation inside a nested query no longer takes seconds.** `SELECT T.R, RECORDAUTONUMBER(T.Date) … FROM (SELECT …
  WHERE PRESENTATION(S.Ref) > "K") AS T` thought for 14 seconds over 36 rows: the query was described round and round until the stack ran out.
- **A cell with a list is written as soon as it is left**, whatever it is left for. In the query constructor it stood open over the lines, and
  closing later it put back what it had held, over what had been done meanwhile.
- **Two writes of one row say what has happened**: *Somebody else is writing the same data and has not finished yet. Try again*, before the
  server's own words.
- **Scenarios run beside each other wait their turn for a row** one of them writes, such as the constants', instead of being refused after
  30 seconds.
- **A refusal to read a JSON or an XML names the place in the text** and no class of the platform: *JSON: malformed at byte 10*.
- **A query is sorted by a window**: `SELECT …, RANK(Amount DESC) AS N … ORDER BY N` was refused.
- **A condition of an `INNER JOIN` over fields of both tables is asked.** `ON X.N = Y.N AND X.A + Y.B > 1` was refused in words about
  `SELECT *` and references the query had neither of, while the same condition ran in `WHERE`.
- **A report composed by code is shown.** `Object.Main.Refresh()` from the form's own module composed the report, and the window went on
  showing the sheet before it.
- **A report's heading says a group of conditions**, `(this Or that)` in one line; it named the conditions standing alone, and a report run
  by a group was headed as one with no condition.
- **The first variant's own values of the parameters are in force** as soon as the report is opened, not once somebody has picked the variant.
- **A section offers no Create for a register a document writes** - an information register subordinate to a recorder, a calculation register.
- **The syntax helper names a type's members** with its article (`syntax_get`), a line each: `Array` said what an array is and not that an
  element is taken out by `Remove`.
- **What a privileged module read does not open to the rest of the session.** A reference it had read answered its fields to any
  code after it, and a source it had handed out (`Data.Catalogs.Goods`) was read later without a question. A reference is read again
  under the rights of whoever asks, and a source under the rights of whoever runs it.
- **A number series goes on from its greatest number**, not from the code that sorts last. Records loaded with
  codes of another width (`A-000067` beside `A-0000068`) sent the series back to a number already taken, and a
  document with unique numbers was refused on every write; codes of a longer prefix no longer count either.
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
- **A list that shows a field through a reference turns its pages without repeating a row or passing one over.** `T.Recorder.Number`
  beside a sort by the recorder: documents of two kinds and one second were sorted by their keys alone, and the next page was asked for
  by the kind first.
- **Of two documents of one kind and one second the one entered first stands first.** They are told apart by their keys, and the
  keys were random: two receipts, both dated the start of a day, were posted in either order. The key of a new
  object is above those of the objects made before it. What a base already holds keeps its keys and its order.
- **A field through an empty reference is `NULL` in a query, whoever reads it.** It was selected as the empty value of its type, `0` or
  `""`, and summed, grouped by and compared as `NULL`: `= 0` and `IS NULL` held of one row at once, `ISNULL` never answered, and the value
  changed when a join was written beside it. The same of an object that is gone and of a kind that has no such field. A module that took
  the `0` writes `ISNULL(Item.Parent.Price, 0)`. In code, `Item.Parent.Price` of an empty reference is as it was. A list
  grouped by such a field shows two headings with nothing on them: the documents whose warehouse is empty, and those that have none.
- **A share of the whole is written where it is read.** `Amount * 100 / SUM(Amount) OVER Buyer`, a `CASE` over
  `RANK(Amount DESC)`: a window stands inside a value. It was refused, and the window had to be selected in a nested query first.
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
- **A copy of a document is not posted, and a copy is not marked for deletion.** Both marks came over with the rest: a copy of a
  posted document, written plainly, stood in the base as posted with no movements behind it. A plain write of a posted document
  still leaves it posted, its movements as they were.
- **The studio does not fall while a cross-table of a report is being written in a module.** Checking and completing
  `matrix.Rows.Add(…)` asked a part of the report for settings it did not have yet.
- **The code of an object sees every row of its tabular section, whatever its form shows.** With a filter set in *Configure
  list*, `foreach` over the section and `Count()` met only the rows shown, so a document could be added up and posted by a part
  of its rows. `LineNumber` in code is the row's place in the section, rows come in the order they are stored, and `Sort` orders
  the hidden ones with the rest. The same for a table of values and a record set; the form shows and numbers what it did, so
  under a filter the number on the screen is not the one in code (#1071).
- **A document that writes a calculation register is posted again** - a payroll, a sick leave. Since a register's record has its moment
  the register read it from a period its records do not keep, and was refused with "Field ... not found in the resultset".
- **A report's column may be called by a word of the query language** - `Left`, `Over`, `Rank`. A query took such a name after `AS`
  in a column and not in TOTALS, which the report writes itself, and the report was refused with "expected an alias name after AS".
- **An empty cell of a column of several types is typed into** - an entry's analytics, a characteristic's value. Its editor did not open,
  and Edit opened the first column of the row instead. The type is asked first, among those the column takes, then the value.
- **An entry's analytics are typed by its account.** A link by type may name the kinds of an account's analytics, each by its place -
  `AccountDr.AccountDimensionKind1` for the first - beside the fields standing next to it: the account is chosen, and the choice
  opens the catalog its first analytics is kept by, in a row written before the link as well. A kind of several types -
  bank accounts and cash desks - is asked between them alone. No account, or none in that place: the type is asked, as without a link.
- **A value linked by type is kept while its type is the same.** The field that governs it changed, it was emptied whatever came: a
  counterparty chosen under one account was lost under the next, kept by counterparties too. It is emptied where the type is another
  one, and where nothing gives a type - the account cleared.
- **A form's attribute holding a characteristic is dragged onto the form** - and one of several simple types, a number or a string. The
  studio asked what such an attribute declares and not what its value may be, and the drag did not begin.
- **A characteristic does not open in a form's trees.** The tree of attributes had a plus beside it and the window a source is chosen
  in had none; no binding goes on through a characteristic, and now neither offers it. A query, a report and a list's settings open
  it, as they did: they join every type it may hold.
- **The assistant is told of an account's analytics, and of a table too wide to be seen whole.** A document's attribute typed by a chart
  of accounts answers that the accounts of a sale are its scheme's and those of stocks a rule's, and for any other how many analytics
  fields belong beside it, of which type and how each is tied to the account; a table of more
  than ten columns side by side, that columns of one meaning are stacked in a group. The pattern corpus says both
  (`accounts-by-rule`, `form-sizes`).
- **What a document wrote into the registers is read as text:** `document_records`, a tool of the running application - every entry
  with its accounts, their analytics and the sum, under the roles of the person whose session it is. The studio has none: it holds
  an application and not what its people keep.
- **The mouse may leave a menu past its open submenu.** Taken from there to another menu of the bar it stopped the desktop client with
  "where is our open submenu?"; the item whose submenu is open stays marked now.
- **A report's own form composes it when a parameter is worked out by a shared module.** It was refused, "Outer frame not bound at depth
  4": composed by any other module, or by the window's button, the same report came out.
- **`foreach` over a dynamic list gives its rows when it has no filter and no sort.** It gave none. It reads them from the base to the
  end, page by page: over a large table a query is the better way.
