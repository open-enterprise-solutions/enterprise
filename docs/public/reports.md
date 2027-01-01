# Reports and the data composer

**What.** A report is two halves that meet only at the end. The **data** comes from a query, or from a
**composition**: a declared schema - sources, fields, filters, sorts, groupings, resources and named
variants - that the **data composer** renders into ordinary query text. The **presentation** is a
spreadsheet document: cells, areas, outline groups. A report declares its compositions as templates of the
composer kind, and its form shows one with its commands: **Compose**, **Settings**, **Variants**.

**Why.** A schema spoken in the reader's words - *filter*, not `WHERE`; *grouping*, not `TOTALS BY` - is
something a person can change without writing a query, and something an assistant can build. Rendering it
to text, rather than giving it a door of its own, keeps one engine under every report: a composition reads
through the same door as any query, rights and row restrictions included, and any composed report is
reproduced by pasting its text into `New Query`.

## What it guarantees

- **The text is the only seam down.** The composer writes a query and reads its result through the
  ordinary query machinery; it has no execution of its own. What the text cannot carry (parameters, the
  page asked for) travels beside it.
- **Several data sets, one composition.** A composition reads one query or a package. The selections a
  package names with `ONTO` and relates in a `LINK` section are its data sets: the settings stand over what
  the link produces, a field is named by its set (`Sales.Amount`), and statements that fill a temporary
  table with `INTO` prepare them. Without a `LINK`, the last statement is what is read.
- **A parameter may be worked out by the application.** Its expression is the script's: a date, a rate, or a call
  of a function that makes a TABLE the query then reads, `FROM &Goods` with
  `Reports.Sales.GoodsForReport(&From, &To)` - a function of the report's manager module or of a shared one. The
  other parameters are named as in the query, and one nobody declared is declared by being named; one that somebody
  has filled in stays when nothing names it any more, until it is removed. Each expression runs once a report, before
  the query; one that cannot be worked out refuses the report under the parameter's name.
- **A form of its own may ask for one.** Fields above the sheet - a period, an account - hand their values over in their
  handlers, `Object.Main.SetParameter("From", Begins)`, and `Refresh()` composes. The value is the reader's setting, the
  one the settings window shows; a parameter the report works out itself is refused.
- **A report is built from code by the same schema**, and one tree stands on every storey. `New CompositionSchema` is what is
  read and counted: `SetQueryText` reads the query at once - its `Fields` and `Parameters` are there, a query that does not hold
  up is refused on that line - beside `Resources` and `Variants`. A variant, a report and every node of a structure have
  `Settings`, the same object with the same parts: `Structure`, `SelectedFields`, `Filter`, `Sort`, `ConditionalAppearance`,
  `Parameters`, `OutputParameters`. A node is added to a structure, has settings, and those have a structure again. There is no
  second model behind them: a line a script adds is the line the settings window shows, and every part is a set of lines
  that are added, found, walked, changed and deleted.
- **A report composes by one setting whole**: the reader's, or the first variant's while the reader has none. A parameter
  alone is answered by its name - the value the setting in force gives it, else the one the schema declares.
- **What the program fixed stands whatever setting is in force.** `report.FixedSettings` has two parts, `Filter` and
  `Parameters`: another variant chosen, or the settings window accepted, does not take them away; the conditions are asked
  together with the reader's, the values win over theirs, and the report's heading says them. It narrows a report and guards
  nothing: what a person may not see is a matter of rights ([access-rights.md](access-rights.md)).
- **A figure is called and written as its line says**: `margin.Title`, `margin.Appearance.Format` on a line of `Resources`, as
  on a line of `Fields`. The title heads the column on the sheet and in the unloaded table, and names the figure in the
  conditions of the heading.
- **An existing report is run by code**: `Reports.Sales.Create().Main`, a `Variant` put in force, `SetParameter`, a line of
  `Settings.Filter`, `Compose` into a document, the document written as a file and mailed. A setting is kept under a name for
  the person (`SaveSettings`, `RestoreSettings`) or in the base as text, so a mailing may send each report under one of its own.
- **A schema is kept as text, whole**: its query, fields, parameters, resources and variants. `JSONString(schema)` writes it,
  `JSONValue(text)` gives the schema back, and `XMLString` and `XMLValue` do the same; the schema of a report that stands is
  `Reports.Sales.Create().Main.Schema`. Over the schema's window in the studio *Save to file* and *Load from file* keep the same text
  (`.ocs`), so a file made by either opens in the other. What was loaded in the window is an edit like any other. The same two
  buttons stand at the foot of a report's settings in the application: the file holds the whole report, the settings on show its
  default ones, and a report loaded from one is taken by *OK* - until then, and by *Cancel*, nothing has changed.
- **Compose is given an output, and the output what it writes into** - as it is made, or by a verb: `SetDocument(sheet)`, `SetTable(table)`, `SetOutput(array)`. `New CompositionSpreadsheetOutput(sheet)` prints the report onto a
  `SpreadsheetDocument`; `New CompositionTableOutput(target)` writes its figures: into a `ValueTable` - the lowest lines, the
  groupings above a line in its own columns, so a column added up is the report's figure; into a `ValueTree` - all of the lines, by
  groups; into an `Array` - every output of the report. What an array holds, and what `Table` is after `Compose` when none was
  given (`Output`, where the report has several), is as the report is: any grouping makes a `ValueTree`, the detail records alone are a
  `ValueTable`. `Total("Amount")` of the table output is the figure over
  everything. `Compose` answers True when the report ran - False, when it had no output to run - and `IsEmpty()` of an output
  whether nothing was written into it: a report that found nothing still prints its heading, so a mailing asks the output and
  not the sheet's height. A cross table has a column for every value its columns were made of. The report knows nothing of the target, so
  another kind of it is another output and no change to a report.
- **Composing is a read, and it runs like one.** It is rented a background run with a connection of its
  own: the window stays live and says it is busy, and a form that closes cancels it, so a report nobody
  waits for stops holding a connection.
- **The document comes whole.** The report composes into a document of its own and replaces the shown one
  in one step, with every cell's value and its drill-down parameters - a report is never seen half-built.
- **Every figure can be asked where it came from.** A cell keeps the value it was composed from: it opens
  that value, or asks the report's `OnDetailProcessing` for a detail.
- **The reader's settings are a copy.** The settings the application holds are the default of the
  reader's; running a report never writes into the application. A variant is a named setting: choosing
  one sets the reader's setting, and a hand edit after it simply is no longer that variant.
- **A line is switched off, not deleted.** A filter, sort or grouping line, a selected field, a grouping of
  the structure and an output each have a tick: unticked, it stays in the setting and the report is composed
  as if it were not there.
- **A refusal is seen over the report's sheet**, where the wheel turned, in the engine's words. The sheet before it stays
  under it, and it goes when Compose is pressed again.
- **Columns gather by meaning.** The selected fields hang in groups — one title over the columns that belong
  together, side by side, one under another (a record over several lines of the sheet) or in one cell; groups
  nest, the title is written per language. A group shapes what is shown, never what is read: the query is the
  same with or without it.
- **A list's groups stand in their own order**, by the field they are made of; the list's sort orders the rows inside. A report's
  groups follow its sort.
- **A list becomes a report for nothing.** Every list, tabular section and value table can print what is
  on screen, in its order, filter, grouping and column groups, onto a spreadsheet document.
- **A list is arranged by code with the same lines**: `List.Filter.Add("Customer", , Customer)`, `List.Sort`,
  `List.Grouping`, or `List.Settings` whole, kept under a name or handed to another list. It reads its rows again at each
  change.

## Whose a setting is

| Read in code as | Whose | How long it holds |
|---|---|---|
| `schema.DefaultSettings`, `schema.Variants.Find("ByManager").Settings` | the report's author's | as long as the schema |
| `report.Settings` | the reader's - what the settings window shows | until another variant or setting is put in force; `Undefined` gives it up |
| `report.FixedSettings` | the program's | whatever setting is in force |
| `node.Settings` | one grouping's | with the setting it stands in |

## A report from code, start to end

Each manager is sent their own sales of the month: the report is built, narrowed to them, read into a table for the letter's
words and printed into a PDF for its attachment. The module is a shared one, called by a scheduled job for every manager;
`mail` is an `InternetMail` already logged on ([mail.md](mail.md)).

```
// What is read and counted, and how it is shown: the same for everybody.
Function SalesSchema() {
	schema = New CompositionSchema;
	schema.SetQueryText("SELECT S.Item AS Item, S.Manager AS Manager, S.AmountTurnover AS Amount, "
		+ "S.AmountTurnover - S.CostTurnover AS Profit "
		+ "FROM AccumulationRegister.Sales.Turnovers(&From, &To) AS S");
	schema.Fields.Find("Profit").Title = "Gross profit";
	schema.Resources.Add("Amount");
	schema.Resources.Add("Profit");
	margin = schema.Resources.Add("CASE WHEN SUM(Amount) = 0 THEN 0 ELSE SUM(Profit) * 100 / SUM(Amount) END", , "Margin");
	margin.Title = "Margin, %";
	margin.Appearance.Format = "NFD=1";
	share = schema.Resources.Add("SUM(Amount) * 100 / SUM(Amount) OVER OVERALL", , "Share");   // ...OVER a grouping - of that grouping
	share.Title = "Of all, %";
	share.Appearance.Format = "NFD=1";

	settings = schema.DefaultSettings;
	settings.Structure.Add(CompositionNodeKind.Grouping, "Item");
	settings.SelectedFields.Add("Amount");           // counted and not chosen here, a figure is not printed
	settings.SelectedFields.Add("Profit");
	settings.SelectedFields.Add("Margin");
	settings.SelectedFields.Add("Share");
	settings.Sort.Add("Amount", SortDirection.Descending);
	settings.OutputParameters.Title = "Sales of the month";
	return schema;
}

Procedure SendSales(Manager, Address, mail) Public {
	sales = New DataComposition(SalesSchema());
	sales.SetParameter("From", BegOfMonth(CurrentDate()));
	sales.SetParameter("To", EndOfMonth(CurrentDate()));
	sales.FixedSettings.Filter.Add("Manager", ComparisonKind.Equal, Manager);

	// The figures: a row for an item, in the report's order.
	lines = New ValueTable();
	figures = New CompositionTableOutput(lines);
	sales.Compose(figures);
	if (figures.IsEmpty()) {
		return;   // nothing was sold: no letter
	}
	best = lines[0];
	words = "Sold this month: " + Format(figures.Total("Amount"), "NFD=2") + ". Most of all: " + String(best.Item);

	// The sheet, as a person would print it.
	sheet = New SpreadsheetDocument();
	sales.Compose(New CompositionSpreadsheetOutput(sheet));
	file = GetTempFileName("pdf");
	sheet.Write(file);

	letter = New InternetMailMessage();
	letter.From = "Shop <shop@example.com>";
	letter.To.Add(Address);
	letter.Subject = "Your sales of the month";
	letter.Texts.Add(words);
	letter.Attachments.Add(file, "sales.pdf");
	mail.Send(letter);
}
```

- **The report exists already** - then it is not described a second time: `sales = Reports.Sales.Create().Main`, and
  `sales.Variant = sales.Schema.Variants.Find("ByItem")` in place of the schema. The rest is the same.
- **Groupings one under another**: `manager = settings.Structure.Add(CompositionNodeKind.Grouping, "Manager")`, then
  `manager.Settings.Structure.Add(CompositionNodeKind.Grouping, "Item")`. Two beside each other are two outputs, each added
  to `settings.Structure`: `all = New Array()`, `figures.SetOutput(all)`, `sales.Compose(figures)`, and `all[1]` is the second's tree.
- **Subtotals too**: `figures = New CompositionTableOutput()`, `sales.Compose(figures)`, and `figures.Table` is a tree - a row for each
  grouping and its lines in `row.Rows`.
- **On a form**: an attribute of the type `DataComposition` with a spreadsheet bound to it, `ThisForm.Sales = report`, then
  `ThisForm.Sales.Refresh()`; the person has Compose, Settings and Variants over it.
- **Tried first**: a [scenario](testing.md) calls it and checks the table; the letter is refused there, so the code asks
  `TestingMode()` round `Send`.

Every type, method and property of these is an article of the studio's syntax helper, under *Data composer*.

## Where it stops

- A list has no variants, no structure and no fixed settings: its setting is whatever the reader narrowed it to.
- The composer adds no capability to the query language. What a query cannot express, a composition
  cannot ask for ([query-language.md](query-language.md)).
