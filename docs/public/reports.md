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

## Where it stops

- A list has no variants: its setting is whatever the reader narrowed it to.
- The composer adds no capability to the query language. What a query cannot express, a composition
  cannot ask for ([query-language.md](query-language.md)).
