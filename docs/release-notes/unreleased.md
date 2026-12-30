# Unreleased

Since [v2.0.0-preview.1](v2.0.0-preview.1.md).

## License

- **Until the release, commercial use too.** Every pre-release build of the 2.0 line — this preview and the betas
  after it — may now be used commercially as well: run a business on it, implement it for customers, keep real
  records; no warranty. In return: feedback, as issues and pull requests, and changes to the platform itself sent back
  as pull requests. From the day 2.0.0 is published, pre-release builds stay usable commercially for six more months;
  after that, commercial use takes a license ([LICENSE.md](../../LICENSE.md#before-the-release-commercial-use-too)).

## Breaking changes

- **Studio and Workspace no longer open a base on a DBMS themselves.** `--server`, `--dbport`, `--db`, `--user` and
  `--password` are gone: a base on PostgreSQL is an application cluster's, added in its console, and opened by its address
  (`--address=oes://server/<base>`). The DBMS's address, login and password stay with the cluster and are known to nobody's
  machine; the cluster decides whom to let in.
- **The programs take new names.** The designer `designer-thin` is `appstudio` (OES Application Studio), the
  application `enterprise-thin` is `appworkspace` (OES Application Workspace), `codeRunner` is `coderunner` and the
  example plugin is `simple-plugin`. The launcher's buttons say *Workspace (GUI)*, *Workspace (Web)* and *Studio (GUI)*.
  A shortcut or a script that starts a program by its old name: rename it.
- **Kinds, functions, rights and tools take plain English names, one word for each family.** A module, a query or
  an assistant's call that names an old one no longer compiles or is refused: rename it.
  - The configuration is the *application*: `CommonMetadata` → `ApplicationMetadata`, its module
    `ConfigurationModule` → `ApplicationModule`, `ConfigModuleManager` → `ApplicationModuleManager`, the right
    `UpdateDatabaseConfiguration` → `UpdateDatabase`. Over MCP `config_apply`, `config_check`, `config_save`,
    `config_rollback`, `config_export_files`, `config_import_files` → `app_apply`, `app_check`, `app_save`,
    `app_rollback`, `app_export_files`, `app_import_files`.
  - The *Common* branch is *Shared*: `CommonModule`, `CommonForm`, `CommonTemplate`, `CommonCommand`,
    `CommonAttribute`, `CommonAttributeColumn` → `SharedModule`, `SharedForm`, `SharedTemplate`, `SharedCommand`,
    `SharedAttribute`, `SharedAttributeColumn`; `GetCommonForm()`, `ShowCommonForm()`, `GetCommonTemplate()` →
    `GetSharedForm()`, `ShowSharedForm()`, `GetSharedTemplate()`.
  - A data processor is a *data tool*: `DataProcessor` → `DataTool`, `DataProcessors.<Name>` → `DataTools.<Name>`,
    `ExternalDataProcessor` → `ExternalDataTool`, `ExternalDataProcessors` → `ExternalDataTools`. Over MCP
    `external_processor_open` and `external_processor_save` → `external_data_tool_open` and `external_data_tool_save`.
  - A functional option is a *feature option*: `FunctionalOption` → `FeatureOption`, `FunctionalOptions.<Name>` →
    `FeatureOptions.<Name>`.
  - Exclusive mode is *single-user mode*: `ExclusiveMode()` → `SingleUserMode()`, `SetExclusive(on)` →
    `SetSingleUserMode(on)`, the right `ExclusiveMode` → `SingleUserMode`.
  - The value table is `ValueTable` (`New ValueTable()`), not `Table`; its parts: `TableValueRow` → `ValueTableRow`,
    `TableValueColumn` → `ValueTableColumns`, `TableValueColumnInfo` → `ValueTableColumn`; the LINQ verb that makes
    one is `ToValueTable()`, not `ToTable()`.
  - The Visual-Basic-style syntax is stored as `ves`, not `vbs` (`ProgramSyntax.ves`).
  - A form's controls are fewer, each named for what it is, and what one shows is its `View`: `Textctrl`, `Checkbox`,
    `Radiobutton`, `Gauge`, `Slider` → `Field`; `Boxsizer`, `Wrapsizer`, `Gridsizer`, `Staticboxsizer` → `Layout`;
    `Statictext`, `Staticline` → `Static`; `Tablebox`, `TableboxColumn`, `TableboxColumnGroup` → `Table`,
    `TableColumn`, `ColumnLayout`, with `TableboxViewMode`, `TableboxRowSelectionMode`, `TableboxColumnGrouping` →
    `TableViewMode`, `TableRowSelectionMode`, `ColumnLayoutGrouping`; `Notebook`, `NotebookPage` → `Pages`, `Page`;
    `Gridbox` → `Spreadsheet`, `Textbox` → `TextArea`, `Htmlbox` → `Html`, `Chartbox` → `Chart`.
  - A control's place in its layout is `HorizontalStretch` / `VerticalStretch` (`WindowStretch.Auto`, `.No`, `.Yes`);
    `Proportion`, `Stretch`, `BorderSize` and `BorderLeft` / `BorderRight` / `BorderTop` / `BorderBottom` are gone -
    the gaps are the layout's `HorizontalSpacing` / `VerticalSpacing`.
- **A base, an application file or an application folder written before this build is not read.** The stored names
  changed with the ones above, and nothing reads the old ones: make the base again and load the application into it.
- **Each syntax compares and joins conditions in its own spelling.** CES compares with `==` / `!=` and joins with
  `&&` / `||` / `!`; VES with `=` / `<>` and `And` / `Or` / `Not`. A module that mixes them no longer compiles, and
  the message names the spelling to use: *'=' is not a comparison here - comparison is written '=='*.
- **A tabular section's line number is `LineNumber`**, as a register record's is, and both are shown as *No.* (a
  tabular section's was *N*, a register's *Line number*). It was `NumberLine`: rename it in modules and queries (`row.LineNumber`,
  `ORDER BY G.LineNumber`). An application saved before opens with the line number broken, and the next update refuses
  every line a predefined item declares: export its files with the engine it was saved by, rename `NumberLine` to
  `LineNumber` in them, and import them into a new base.

- **In a date pattern `MM` is the month and `mm` the minutes**, as everywhere else they are written;
  the seconds are `ss`. It was the other way round. A stored format such as `DF=dd.mm.yyyy` now
  prints the minutes where the month was, and nothing reports it: change `mm` to `MM` (and `MM` to
  `mm`, `SS` to `ss`) in the formats of attributes, form items and report fields. The built-in
  presets are already written the new way.
- **`SerializeValue` and `DeserializeValue` are now `JSONString` and `JSONValue`**, a pair with
  `XMLString` and `XMLValue`. A module that calls the old names no longer compiles: rename the calls.
- **A guid takes 16 bytes, an id carries its package, and the packet is OES-RPC version 3.** Every guid a
  node holds — a reference's, a metadata object's, a `Guid` value — is its 16 bytes, not its text; XML and
  JSON still show the text. An application, a form or a message written by this build is not read by an
  earlier one, nor theirs by this one (`the packet is OES-RPC version 3, this end reads 1`): update the thin
  clients with the server.
- **The assistant access (MCP) listens on the person's own machine, and each person has their own.**
  Their client opens the port and carries the messages to the base; the server opens none, and
  `McpPort` in `server.conf` is no longer read. Point an assistant that used it at the client's port.
  The settings moved from the base to that machine, one set for the designer on port 7374 and one
  for the application on 7375. Saved ones are not carried over: turn it on again and hand the new key
  to the assistant.
- **The application has the assistant too, as a role says.** Two new rights: *Assistant* gives the
  menu and the schema alone, no record of it; *Data assistant* adds what works with the data, such as
  running a report, with what that person may see and change. Both are off until a role gives them, except
  in a base with no users, which is open access. In the designer neither is asked.
- **The application has the designer's Options.** **Tools → Options…** holds the keys, the editor, the
  fonts and the assistant access, plus a *Debugging* page. Each mode keeps its options apart, so the
  application starts with its own defaults. The assistant's window is at the bottom of **Administration**.
- **An assistant in the application can work in your window.** It can open a report it wrote, as an
  external report in a tab; open a list or a document and put the cursor on a row; add or correct a
  value. All of it under your roles, with the *Data assistant* right. What it writes is really
  written. Nothing is added to the application.
- **An assistant opens external data tools and reports.** In the designer, one it makes or one you
  open opens in a tab you see. Its tree, modules and forms are changed with the same tools as the
  application, and its Save hands the file back to the assistant, as Save hands it to you. In the
  application it runs one under your roles, with the *Data assistant* right. The file stays where the
  assistant keeps it: the base never reads or writes that disk.
- **An assistant watches expressions while debugging.** `debug_evaluate` with `watch: true` keeps an expression as a
  row of the watch window is kept: it is worked out again at every stop, and `debug_state` answers it in `watches`;
  `watch: false` lets it go. An expression unfolded with `members: true` is no longer left behind as a watch worked
  out at every stop after it.
- **An assistant adds submenus to a command bar.** `form_add` with class `CommandBarSubmenu` puts a submenu on a
  table's or the form's bar, and `submenu` puts a command or a submenu inside one, by its name. A name taken on the
  bar is refused, as in the inspector.
- **An assistant changes a command bar through the form verbs (#723).** `bar` names whose bar, a control's id or 0 for
  the form's, and `entry` a command or a submenu on it, by its name - found as the form's code finds it, case not
  counting. `form_set` sets the bar's AutoFill and ShowSearch, or an entry's Caption, Picture, Visible, Checked and the
  rest; `form_bind` binds a command anew; `form_move` moves an entry among its siblings, into a submenu or onto the
  bar; `form_remove` takes one off, a submenu with what it holds. `form_control` reads a bar with every entry put on
  it, hidden ones too; `form_get` says each entry's name, and a table's own bar with the table.
- **Performance measurement.** *Debug → Performance measurement* times every client call and every line of script
  the attached application runs, in every session, until the item is unchecked. A tab then opens with the calls by
  kind — how often, how long, how much of it was not script, the bytes both ways — each with the lines it ran, then
  the lines no call ran, slowest first: the module, the procedure, the line, how often it ran, its own time and its
  share, and its time with what it called. Under each line are the queries it ran — reads, writes and deletes — with how much of their time went to
  the database and how much stayed in memory, and under a query the statements the database got, with their plan
  (Firebird) and the values of the slowest run, so that run can be repeated. Opening a database connection and
  waiting for a free one are rows of their own. What the platform did for no line of yours, such as the register writes of posting, is a row of its
  own. A column's header sorts by it; a double click opens the line. Checks above the tree choose what is drawn —
  calls, lines, queries, SQL, plans, values: a level unchecked hands its rows to the one above, the same statement
  met twice becoming one row, so SQL alone lists every statement of the measurement, the heaviest first. An
  assistant starts and stops the same
  measurement (`profile_start`, `profile_stop`), reads the last one again narrowed to a call, a module, a
  procedure or a query (`profile_read`), and opens it in your window only when it means to show it to you;
  `code_run` with `profile` answers with the measurement of the code it ran.
- **`Execute` and `Evaluate` now do what they say.** They ran as a watch, so what their code wrote was
  silently not written; code that failed said nothing from `Execute` and came back from `Evaluate` as
  the string `<error: …>`. They write now, and a failure raises an error. A module that relied on any
  of this should be checked.
- **An assistant's connection comes back by itself.** After a dropped connection its next call opens a
  new one. The call that was under way is not repeated, and the assistant is told to check its result.
- **An assistant's sandbox and its runs are written in the registration journal**, source `assistant`:
  what ran and how it ended. They are no longer shown in your window's messages.
- **`Container` is now `Map`.** `New Container` no longer makes one: write `New Map`. A map the base
  stored reads back as before.
- **`Catalogs`, `Documents` and the other managers, `Metadata.Catalogs` and `Data.Catalogs` are
  collections.** `For Each` hands out the managers, the objects or the data sources themselves, not
  key-value pairs. `Count()` and `Get(name or position)` answer, and a name is found whatever its case.
- **A manager's create verbs are named by what they create.** A catalog, a chart of characteristic types
  and the parameterized jobs: `CreateItem` (was `CreateElement`). A chart of accounts: `CreateAccount`.
  A chart of calculation types: `CreateCalculationType`. A folder: `CreateFolder` (was `CreateGroup`). A
  module that calls the old names has to be changed.
- **A string becomes a number only when the whole of it is one.** `Number("234,8")` gave 234 and
  `Number("12x")` gave 12; both are now refused with "Cannot convert string to number". Spaces around the
  number are still allowed.
- **A number's text is its presentation, in digit groups.** `String(1234567.5)` is `1 234 567.5`, a no-break space
  between groups of three, and so is a number joined to a string, shown in a field, a list, a report cell or a
  message, and printed by `Format` wherever the format says nothing of groups — `Format(1250.5, "NFD=2")` is
  `1 250.50`. `NG=0` writes none, as a code, a file name or a text another program reads wants; `NGS` names another
  separator. A number read from a text takes the groups back — `Number("1 234")` is 1234, and a figure typed over
  what a field shows reads as it was shown — while a space that splits no group (`1 2`) is still refused. JSON,
  XML, a query's text, an HTTP header's value and a report saved to Excel keep the number's own digits.
- **The value table an accumulation register's `Balance` returns names a resource's column by the resource**:
  `Quantity`, not `QuantityBalance`. A module that reads `QuantityBalance` from it raises "Table column not
  found": read `Quantity`. The query virtual table keeps `QuantityBalance` (#409).
- **A form's controls are no longer members of the form.** What a form module names bare, or after `ThisForm.`, is
  an attribute or a property of the form; a control is reached through `Controls`: `Controls.HelpPane.SetPage(…)`,
  not `ThisForm.HelpPane.SetPage(…)`. A module that names a control bare raises "field not found": put `Controls.`
  before it.
- **A key is matched by `=`.** A Map, a group in LINQ or `GroupBy`, `Distinct`, `Intersect`, `Except` and `FindRows`
  take two values as one key exactly when `=` says True. `Undefined` and `Null` are two keys now, as are a string
  and an enumeration value that reads as it. A module that stored a value under `Undefined` and reads it by `Null`
  (or the other way round) finds nothing: use one of them.
- **A role's `OnAccessRead` / `OnAccessWrite` tells sources apart by type.** `Source.Type` is the type of one row
  of the source — a reference's (`CatalogRef.X`, `DocumentRef.X`), a register's record key's
  (`AccumulationRegisterRecordKey.X`) — and is compared with a type: `if (Source.Type == Type("CatalogRef.Product"))`.
  `Source` compared with its name as a string (`Source == "Catalog.Product"`) now raises, and the query is denied:
  a name written wrong matched nothing and left the source unrestricted. Rewrite the comparison.
- **The lines of an object are read under its rights.** `SELECT … FROM Document.Order.Goods` was answered to a person whose
  roles refuse the document, and gave the lines of the documents a restricting role keeps from them. The table right and
  the restriction of the object are now its tabular sections' too: refused by the object's name, empty under `ALLOWED`.
  A report or a list over lines alone may show fewer rows than it did, or ask for a right on the object.
- **A table's two row events trade places (#883).** `OnActivateRow (Control)` is heard when a row HAS BECOME the
  current one, so `CurrentRow` is already that row: a panel beside the table that shows the row's detail is filled
  there. `Selection (Control, RowSelected, Field, StandardProcessing)` is heard on a double click or Enter, before the
  platform opens, edits or chooses the row: `Field` is the column the cursor stands on, and `StandardProcessing = False`
  leaves the row to the handler — the product's card opened from a document line, not the line. While a form handles
  `Selection`, a double click on a cell that may be edited opens its editor only after the handler, and only when it
  left the row to the platform. Moving to another row can no longer be refused. A handler written for the old
  meanings: move it to the other event.
- **`Filling` runs when an object is entered from another one, and on `Fill`, alone (#413).** It fills FROM
  something, so `FillingData` always holds what: a new object — a person's *Add*, `CreateDocument()`, `CreateItem()`, a
  copy — is no longer filled. Code that made a document and set its fields itself ran a filling it never asked for,
  and failed inside it. Defaults a `Filling` handler gave a new object: a person's go in the form (`BeforeOpen`), code
  sets its own; a list's filter still fills the new object by itself.
- **A balance at a date is the balance BEFORE it.** `Balance(&At)` and the manager's `Balance(at)` leave out what moved at
  that very moment, for a date and a `PointInTime` alike: a document asking at its own moment does not see itself, and a
  balance at the first of the month is the opening one. A balance with that moment in it is asked by
  `new Boundary(at, BoundaryKind.Including)` — code that asked at the end of a day needs it. Turnovers keep both
  their ends, a slice keeps its date.
- **A base by action period is shared by the schedule.** A result lying across the edge of the base period was shared by
  calendar days; where the register is bound to a schedule, it is shared by the days the schedule gives: a salary of
  11 000 for a September of 22 work days, its base from the 8th on, gives 8 500 and gave 8 433.33. A result wholly inside
  the base period counts whole, as it did.
- **What a `BeforeWrite` handler makes of an accounting register's entries is weighed and completed.** The debit against the
  credit, the kinds of the accounts' analytics and the figures an account does not keep were seen to before the handlers
  ran: an entry a handler changed was stored out of balance, and an analytics it left empty was another key than the same
  one of a document. A handler that relied on writing an unbalanced set is refused now.
- **`<Resource>ActionPeriod` of `ScheduleData` is the norm of the month a record is for.** It was the schedule over the
  record's own days, so a salary from the 9th on read 17 beside 17 and the month's 22 were in no column. What was worked
  is `<Resource>ActualActionPeriod`, as it was. A query that took the record's own days from the first column: take them
  from the second.

## Application

- **A calculation register finds its schedule by an attribute too.** The calendar of an employee may stand in an attribute of the
  register: as a dimension it was part of what displacement compares, so a leave under one calendar cut nothing of a salary
  under another.
- **A command on a form's object asks to write it first.** An object changed or not written yet is named - "has changes that are not
  written. Write it and go on?" - and the command runs on what is written: a printed form of a new document failed inside,
  and one of a changed document printed the old one.
- **A console for the application clusters.** `appcluster-console` adds a base to a cluster while it runs — a Firebird one
  in a folder or a PostgreSQL one on its server, made there when there is none — changes it, checks it and takes it out;
  starts and stops its servers, and the cluster itself; shows who works in it and ends a session; adds the cluster's
  administrators and sets its address and port. The cluster opens a base before it keeps it, so one that does not open is refused with the reason and
  never stands in `server.conf`. Clusters of other machines are reached by their address, over TLS, as an administrator:
  the first is added on the cluster's own machine, `appcluster --set-administrator=<name>`. A cluster starts with no base
  now, and makes its `server.conf` itself ([application-cluster.md](../public/application-cluster.md)).
- **A cluster whose window is closed stops in order.** Windows ended it as it stood: its bases were cut off with their
  sessions in hand, and its key stayed behind as if it were running. Every server is stopped first now.
- **An application server is nobody in its base.** It logged in as one of the base's users, named with a password in
  `server.conf`, and stood in Active users as that person. It holds the base without an account now: `IbUser` and
  `IbPassword` are gone, and the lists show people, jobs and requests alone.
- **A base served by several servers takes a new structure and a restored unload.** The other server's own session was
  counted as somebody at work, so single-user mode was never given.
- **Ending the session of a client that dropped ends it at once.** The client was told to go and could not hear it, and
  the session held the base until its time to come back had passed.
- **The launcher reaches a cluster on another machine.** The server is written with its scheme, `oess://server`: it was
  always taken for `oes://`, which does not leave the machine.
- **PostgreSQL opens on Windows again.** The driver looked for its client library under another system's name, `pq.dll`
  instead of `libpq.dll`, and refused every PostgreSQL base there with "Error loading PostgreSQL library".
- **A PostgreSQL database that is not there is refused.** An opening that names it wrongly used to make an empty one under
  that name on the server; and a user with no database of their own name could not connect at all. A database is made only
  where a base is asked to be created, under its name as written, in UTF-8.
- **PostgreSQL answers as Firebird does.** Every "No" was read as "Yes": a document not posted looked posted, a mark for
  deletion stood on every row. A sum computed by the server came as text, so a report's grand total passed it over and
  showed 0. An absent value stood last in an order and stands first now, as everywhere else. A computed number no longer
  shows the zeros the server counted with.
- **About names the base as the person reached it.** Over an application server it showed the DBMS's address; it shows the
  base's own, `oes://server/<base>`, and a browser the page's.
- **MCP: `app_run` starts the application where the studio is.** On a base an application server serves it was started on
  that server, past it and straight to its DBMS, and was refused there. The studio starts it now, over its own address, as
  its Debug menu does; `app_stop` and a restart end it there too.
- **PostgreSQL is asked once for a statement run once.** It was prepared, run and freed in three trips to the server each
  time, and a document's posting is eighty statements.
- **An unload goes into PostgreSQL as fast as into a file base.** The parameters of a statement were counted anew for each
  one set; the unload of a trading base took 82 seconds and takes 13.
- **The section panel shows pictures and captions, pictures only, or captions only** — the person's choice, from the panel's
  own menu, kept on the machine in both clients. A section with no picture keeps its caption.
- **The window says which application and which platform it is.** The application's version and the platform's build stand
  small beside the title. A module reads the application's own name with `Metadata.Name`, `Metadata.Synonym` and
  `Metadata.Version` (its compatibility version, a number).
- **A greeting where there is no start page.** With no tab open the window greets the person by the time of day; the studio
  adds the keys to start from. An application with a start page shows that instead.
- **A report reads a table a function makes.** The query says `FROM &Goods`, and the parameter `Goods` - a value table by
  its place - is worked out by an expression, `Reports.Sales.GoodsForReport(&From, &To)`: a function of the report's
  manager module or of a shared one, called once, before the query. An expression names the other parameters as the query
  does, and one nobody declared is declared by being named. Such a report was refused before its function was called.
  An assistant sets it with `report_parameter`'s `expression`.
- **A report's columns gather in groups by meaning.** A group puts one title over the columns that belong
  together — *Opening balance*, *Turnover* and *Closing balance*, each over its Debit and Credit; a counterparty
  over its details — so a wide report reads in blocks instead of as a row of twenty headers. A group lays its
  columns side by side under its title, one under another (a record then takes several lines of the sheet), or in
  one cell under one header; groups nest, and the title is written per language. In the report's settings the
  selected fields are a tree: a group is added from the toolbar or the context menu, fields are dragged into it and
  out of it with the mouse. A list's *Output list* prints its own column groups the same way. Over MCP
  `report_select` adds, moves, retitles and re-places a group by a row's position (`2`, `2.1`). The browser does
  the same.
- **HTTP services: an application answers an HTTP request.** A new kind, `HTTPService`,
  with `URLTemplate`s (`/Transfer/{id}/reset`, `/*`) and their `HTTPServiceMethod`s (Get, Post, …
  or Any), shown in the tree's new Integration folder, right after Shared. Registered among the base's web addresses, a
  request to `<publication>/es/<RootURL>/…` on the web server is answered by a function of the
  service's own module, given an `HTTPServiceRequest` and returning an `HTTPServiceResponse`. Each
  request is a session of its own, logged in by its `Authorization: Basic`, checked before the session
  is made; the account's roles must give the new *External connection* right, or it is 403. See
  [http-services.md](../public/http-services.md).
- **An assistant from outside works as one of the base's users** - a claude.ai connector, any MCP
  client that signs in. Registered among the base's web addresses, the base's own MCP address `mcp`
  asks who it is by OAuth 2.1: the person signs in on the base's page with their name and password, and
  the client gets tokens for that person (PKCE, the base keeps their digests only). Each grant works in
  a session of its own, of the kind *Assistant*, under the person's roles and row filters, with no
  window and none of the designer's tools; the roles must give *External connection* and *Assistant*,
  and *Data assistant* to read the data. Ending its session in Active Users, a right taken off or the
  account removed stops it. See [web-addresses.md](../public/web-addresses.md#an-assistant-from-outside).
- **An assistant writes an enumeration member or a predefined item by its name.** MCP `value_pack` makes one from
  its name — `{type: "EnumerationRef.WarehouseKinds", value: "Goods"}`, or written whole as it answers it,
  `EnumerationRef.WarehouseKinds.Goods`, or as a query writes it, `Enumeration.WarehouseKinds.Goods`; `EmptyRef` the
  empty reference — so a list's saved filter can compare with one. A name the object does not have is refused instead
  of packed as the empty value. The name is read the one way every tool reads it — a choice parameter's value and
  `report_filter`'s too, which now reads it in the type of the field it filters, so the value it answers with is
  taken back — and a type of several references takes a name any of them declares.
- **An assistant's query check tells the fields as a list tells them.** MCP `query_check` answered `composer: true` for
  a query over which a dynamic list offered no field and said nothing; it checked the names alone. It now asks the
  question a composer and a list ask of the text — what it puts out — and a query whose fields cannot be told is
  answered `composer: false`, with the engine's reason in `composerNote`.
- **An assistant keeps the base's users in the designer.** Over MCP `user_add`, `user_set` and
  `user_remove` add an account, change it - its name, full name, password, roles and language, only
  what is given - and remove it, through the designer's user list and its checks. `user_list` says
  whether an account has a password, never the password.
- **The example base is a demo of trading, accounting, payroll and fixed assets** (`examples/fb_test_buh`, the demo
  server's base of that name), in English, Ukrainian and Russian, English by default. Goods are bought, moved and sold
  by lots (FIFO) over thousands of documents; payroll runs on a calculation register; fixed assets are depreciated; two
  companies keep their books in two ledgers at once - the continental one, where a posting is a pair, and the
  Anglo-Saxon general ledger, where an entry is lines. Six users work in it, each in a role and a workspace of their
  own, and a restricting role keeps each one to their company's rows. Sixteen reports, cross tables among them, and
  print forms. It is kept as its unload (`database.osv`); the nightly makes the base from it.
- **`appstudio --file=<folder> --load-database=<unload>`** makes a base from an unload (Administration → Save) and
  exits, showing nothing - 0 made, 1 not, the journal says why. A base with users is refused: its restore is the
  studio's, in Administration.
- **Saving a base asks where first.** Administration → Save asked where to put the unload only after making it, and
  a person sat through the dump unasked. The place is asked now, then the base is unloaded and taken there.
- **MCP `database_unload {file, confirm}`** writes the base to an unload as Administration → Save does - the applied
  application, every record and the accounts - on the machine the base runs on, and answers its size. Until now an
  assistant could build a base but not hand it over.
- **Unloading, loading and clearing a base take it alone.** None of them took single-user mode: a record written
  halfway through an unload was in one member and not in the other, and a load replaced every table under whoever
  worked in it. Now each takes the mode for its session first and is refused in words while others are in the base -
  from the menu, over MCP and with `--load-database` alike (`ibSingleUserScope`, the one an apply that moves the
  structure takes too). A refused or failed unload leaves no file where it was to go.
- **An unload holds the application the base runs, not the one open in the studio.** Edits saved and not applied yet went
  into the file, and the base made from it had them applied, beside records laid out without them. They stay in the
  studio now: apply them first, or save the application to a file of its own.
- **A query's `LOCK` is held by the transaction, or with none while its query runs.** `UNLOCK`, a lock's name
  (`LOCK <name> FROM`) and a `TempDataManager` holding a lock past the transaction are gone - the language, the
  query constructor's *Unlock data* and its name box. In a transaction a `LOCK` lives to its end; outside one it is
  no longer refused and is let go when its query ends, so the statements after it still read under it. A
  `TempDataManager` keeps temporary tables only. The assistant's corpus (`posting`, `stock-control`,
  `lot-accounting`) now says to lock every check of a balance - stock, lots, a reserve, a credit limit - by the keys it
  reads, in the transaction that writes.
- **A date that begins with a month's or a day's name begins with a capital.** `Format(date, "DF='MMMM yyyy'")` is
  «Січень 2026» and «Январь 2026», as «January 2026» always was; inside a date a name stays as the language writes it
  («15 січня 2026»).
- **A query's row limit is `SELECT FIRST n`.** The query constructor and the rendered text write `FIRST`; `TOP n`
  is still read. `FIRST` is a word only before a number, so a field named `First` stays a field.
- **A language has a Locale, and the engine speaks it.** The Code binds the application's texts; the new **Locale**
  (`en_US`, `uk_UA`, `ru`) binds the platform's: its own words and a date's month and day names (`Format`'s `MMMM`)
  follow the Locale of the language the session reads the application in, else the base's, else the machine's. A
  user with an English language on a Ukrainian machine read «січень» in an English report.
- **Every picture of the platform is drawn anew, in one manner.** The metadata tree, the menus and toolbars, a
  form's command bar, the code editor's margin, the launcher and the splash: flat shapes in one palette, a family's
  colour with white marks on it, a badge for adding, applying and refusing — drawn to read on a dark ground as well
  as on the light one. A picture is SVG in the source, drawn sharp at whatever size a display asks for, and goes to a
  client as it: the browser and the thin client draw it at the size they show it. A drawing the designer and the
  application both showed in two copies is one. A check tree's boxes are the check boxes of a form, and a form's
  title bar in the designer is the one its window shows.
- **The desktop has a dark look.** The application and the designer each take the theme chosen in them (Tools →
  Theme...: light, dark, or as the machine is set — the machine's until one is chosen); another chosen is in force at
  once, and so is the machine's own switch. A program with no theme to choose — the launcher, the code runner, the
  cluster's tray — follows the machine. The code editor is dark in the dark look, as Visual Studio's, and keeps
  the colours chosen for each look apart; a dark table's alternate rows are a faint tint, and a sheet's grid lines a
  light tint of its paper, as Excel's. It is the same
  theme in its dark colours, not a second one: every colour it paints with is the platform style's, which holds a
  light and a dark value for each — the forms', the windows' chrome and the browser's alike. A form's colours follow
  it as the browser's do: the platform's own are the theme's, a colour the author chose keeps its pair.
- **A colour the author chose is carried into the dark look.** It was chosen in the light one, so the dark look turns
  its lightness over and keeps its hue: a white or bright yellow ground becomes a dark one, a dark ink a light one of
  the same colour. A form's, a control's and a table row's colours alike, on the desktop and in the browser; a sheet
  keeps its paper.
- **A form's colour its author picks none for is left empty** — the platform's, painted in the look in force — rather
  than saved as the light look's colour. The property inspector says `<default>` for a colour or a font none was
  picked for, and its × beside the … gives the platform's back. An empty
  background is the control's own: a button its face, a field its well, a caption and a group the surface under them —
  a caption inside a coloured group no longer draws a box of the form's colour. A form saved before holds the light
  colours as its author's: set them empty again.
- **A form's sheet has nothing at its sides.** A spreadsheet on a form — a report's result — is drawn without the
  rows' numbers and the columns' letters round it, in the browser as on the desktop, where *Show headers* in its menu
  brings them back. A document's sheet and a template being edited keep them.
- **A sheet says how it is shown on its own.** `SpreadsheetDocument.GridLines` and `SpreadsheetDocument.Headers`, both
  True until a script says otherwise: a sheet composed to be read as a page — an invoice, a statement — turns them off,
  and the tab `Show()` opens draws it without grid lines and without the rows' and columns' numbers, as its printout
  and its PDF are drawn, in the browser as on the desktop. Each on its own. The document's, as `ReadOnly` is: not saved
  with the sheet.
- **A heading is centred over the columns beside it.** A template's cell has *Across selection* (the inspector's
  *Alignment*; over MCP `sheet_cell`'s `acrossSelection`): its text is aligned across the empty cells after it that
  say the same, not across the cell alone — Excel's *Center Across Selection*. It is a rule of drawing: the cells stay
  as they are, and the text is laid across them in the template editor as soon as the flag is set and in the document
  a template is put into, so a heading written in a narrow first column goes over the whole row, the columns joined to
  it by code among them. The screen, the browser, paper and PDF draw it so; a workbook carries a centred run as
  Excel's own `centerContinuous` both ways and a run to the right as its text in the run's last cell, and a Word file
  as one wide cell. A sheet saved in the platform's own
  format by an earlier build is not opened: save it again.
- **A sheet is saved as PDF.** *Save as* offers *PDF document*, and the MCP sheet tools write one by its name: the
  pages printing lays out — A4, the same margins, bands of rows and of columns, a page break where the sheet asks for
  one and never through a merged cell — with the fills, the text as each cell places it (wrapped, cut with an
  ellipsis, run out over empty neighbours, turned on its side) and the rules. It is written on the server, in the
  server's fonts: the face a cell names, else the one its metrics were copied for — the program ships Liberation
  Sans, Serif and Mono, Arial's, Times New Roman's and Courier New's twins — so lines break where they break on screen.
  The text stays text: a reader finds and copies it.
- **A script writes a sheet to a file and hands a file to the person.** `SpreadsheetDocument.Write(fileName)` writes
  the sheet in the format its name says — `.xlsx`, `.pdf`, `.docx`, `.oxl` — as it is shown and printed, on the
  server too, with no window: a scheduled job can write a PDF and attach it to a letter. A name no format writes, or
  a write that fails, is an error naming the file. `GetTempFileName(extension)` gives a temporary file whose name ends
  with it. `SaveFile(source, name)` — the source `BinaryData` or a server file — puts the file where the person keeps
  it: the desktop's save dialog, the browser's save, and True when saved, False when cancelled; where there is no
  window it is the error printing raises. The desktop's save dialog now offers the file's name, as the browser's did.
- **A sheet holds drawings over its cells.** A drawing is a box of a type — a picture now, PNG or SVG — that stands on
  two corners, each a cell and an offset in pixels inside it; a picture fills its box stretched, proportionally (its
  sides kept, in the middle) or at its own size. A type added later is stepped over by a build that does not know it,
  so the format takes new types as they come. A drawing is stored with the sheet and drawn over the cells on the
  desktop, in the browser, in the printout, in a PDF and in an XLSX (an anchored drawing). A template's area takes the
  drawings whose top left corner stands in it, and `Put` and `Join` place them with its cells, so a print form's
  diagram or logo comes out where the template has it. In a sheet's editor *Spreadsheet → Drawings → Picture...* (or
  *Insert picture...* in a cell's menu) puts an empty box at the current cell at once, picked, its picture then chosen
  in the inspector; a drawing put with no name is named D and the first number free (D1, D2…); an empty one shows a
  dotted frame while the sheet is edited. A click picks a drawing and shows it in the inspector: while the sheet is
  edited, dragging it moves it at its size, its handles size it, *Delete* takes it away; on a sheet only looked at, a
  click picks it and nothing moves or sizes it. The inspector shows the box's name and the line round it, drawn and
  printed where the cells' lines are, and then what its type has, in the type's own order — a picture's picture,
  chosen as a control's picture is (the engine's, the application's or a file, in a template and in a sheet of a file
  alike), and how it fills its box. An application's picture is read anew into its templates when the application is
  run, so the template's editor, a sheet taken from it and MCP show it as the application has it. Over MCP
  `sheet_drawing` puts and takes drawings away, and `sheet_get` lists them.
- **A sheet says how it goes on paper.** A script composing a sheet for paper — an act with forty narrow columns, a
  label, a till roll — says it on the document, and its printout and the PDF a server writes read it:
  `SpreadsheetDocument.PageSize` — the paper by its name (A3, A4, A5, A6, B4, B5, Letter, Legal, Executive, Tabloid;
  A4 until a script says otherwise), or `Custom` with `PageWidth` and `PageHeight` in millimetres; `PageOrientation`;
  `LeftMargin`, `TopMargin`, `RightMargin`, `BottomMargin` in millimetres, 10 each; and `PrintScale` — as it is, its
  columns across one page, its rows down one page, the sheet whole on one page, or at `PrintScalePercent`, a fit only
  ever smaller and not below 10%: a sheet smaller than the page keeps its size, one that does not fit even at 10% goes
  on to the next pages, as a spreadsheet program's does. The document's, as `ReadOnly` is: not saved with the
  sheet. The PDF was always A4 upright with its own margins; it is the document's paper now.
- **One print window.** *Print Preview* opens it: the pages, and on its bar *Print*, *Page Setup* and *Close*. The
  File menu's *Print* prints - the system's printer dialog, and the document on its own paper, as *Page Setup* left
  it. *Page Setup* is a dialog of the paper, its turn, the margins and — for a sheet — the scale (*No
  scaling*, *Fit to one page*, *Fit to page width*, *Fit to page height*, *Percent*), the document's to start with; OK
  lays the pages out again by them. *Print* opens the printer's own dialog — the printer, the copies, the pages — on
  that paper. The File menu's *Page Setup* is gone: a text's paper and margins are the print window's now, and a
  sheet's — which never read them — its document's; the preview's *Fit to page width* checkbox is the scale's *Fit to
  page width*. A script's `Print()` opens the system's printer dialog, `Print(False)` goes straight to the printer,
  both on the document's paper, and the document's `PrinterName` is the printer both use.
- **A text box prints.** A form's text box — and the studio's text tab, which is one — answered *There is nothing here
  to print*: it now holds the desktop's text document and its view, as a table's sheet does, so Print, Find and the
  text's commands are its; saving hands what is typed to the server first.
- **Page Setup is the document's.** OK in the print window's *Page Setup* gives the sheet its paper, turn, margins and
  scale at once, printed or not: a PDF saved after it goes on them.
- **An Excel workbook keeps its paper.** A workbook opened brings its page setup — the paper, its turn, the margins,
  the scale or the fit — and one saved writes the document's back, so Excel prints it the same way.
- **A person's print settings are kept.** `SpreadsheetDocument.PrintParametersKey` names them: assigned, what the
  person set last under that name — the paper, its turn, the margins, the scale — comes back into the
  document; set in the print window, the document takes it and keeps it under the name.
  Each user has their own, in the settings storage. What a script sets before the key is a default, what it sets
  after it wins. A sheet printed from a form or a tab is kept the same way.
- **The code editor goes to a definition.** F12 on the name of a procedure or a function — or *Go to definition* in
  the editor's menu — opens the module it is written in, this one or another (a shared module, an object's, a
  manager's), with its line selected; a method of the platform has nowhere to go. A line opened from the messages or
  the profiler is selected too.
- **What is stored says the format it is written in.** A base, its unload, an application file and an application
  folder carry a format number and the platform that wrote them. A platform older than the format refuses it in one
  sentence that names both; an older format is read as it is. Opening a base writes nothing into it: a base opened by a
  newer platform by mistake opens in the older one again, and only an update of its application brings it up to the
  newer format.
- **The launcher stands on the core alone.** It holds no base - it lists them and starts a client or the web server
  on one - and starts without the engine's library now: a machine that only reaches application servers and web
  publications needs no `backend` for it. It speaks `backend.conf`'s `Locale` as before, settled as a base's process
  settles it, and hands it to the programs it starts.

## Script language

- **A register of balances takes a receipt and an expense by name**: `RegisterRecords.Stock.AddReceipt()` and `AddExpense()` are
  `Add()` with the record's `RecordType` already set. A register of turnovers has no such kind and refuses them.
- **The analytics of a ledger's line are put in as into any map**: `line.AccountDimensionDr.Insert(Kind, Value)`, beside
  `line.AccountDimensionDr[Kind] = Value`.
- **A name that is only read is refused where it is assigned.** Names take no notice of case, so `documents = 1` in a module is the
  managers' `Documents`, and `goods = New Array()` in a document with a section *Goods* is that section: the first went nowhere
  without a word, the second was met only when the line ran. Declare a variable of that name with `Var`, or take another.
- **A refusal names the closest names first**: `Month` offers `GetMonth`.
- **A register's record set takes one record out before it is written.** `Delete(record | index)` on the set of
  every register kind, the shape a value table's `Delete` has: posting code that fills a record as a template and then
  keeps only what it split from it no longer goes through `Unload` and `Load`. `Delete` of a value table, a tabular
  section and a record set takes a row of its own or its place and refuses anything else — a row of another table, a
  place past the end, a value that is no row and no number; each of them removed nothing, or the first row (#710).
- **A row says what it is a row of, and a map reads a missing key as empty.** `Row.Owner()` answers the value table,
  the tree, the tabular section or the record set the row belongs to. `Map[key]` on a key the map does not hold is
  `Undefined`, as `Get` answers it, instead of an error; a `Structure` still refuses a name it does not have (#701).
- **A new object is written under an identifier given.** Every creator of a reference object takes one optional
  argument, a unique identifier (a Guid value or its text) - `CreateItem(id)`, `CreateFolder(id)`, `CreateDocument(id)`,
  `CreateAccount(id)`, `CreateCalculationType(id)` - and `Write()` then inserts the new object under it; a manager's new
  `GetRef(id)` gives the reference of its type with a unique identifier, reading nothing. A load of data that already has
  an identity, an exchange between two bases or a load run again keeps the identifiers and needs no table from theirs to
  new ones. An identifier a row is already written under is refused by the write, text that is no GUID by the creator.
  Without the argument, or with the nil identifier, nothing changes.
- **A load is written as it is given: `DataExchange.Load = True`.** An object or a record set with the flag set before
  `Write()` is stored without a fill check, a code or a number, a date of its own or a check of predefined items; a
  document keeps the posted mark it came with and its posting does not run, and an accounting register's lines are
  neither completed by their accounts nor weighed. Its movements are loaded after it as record sets of their own, so
  the parts of a load can run side by side. `BeforeWrite` and `OnWrite` still run, and read the flag.
- **`AdditionalProperties`** — a Structure on every reference object and record set that lives as long as the object
  and is never stored: a mark the code puts on before `Write()` (`AdditionalProperties.Insert("NoVersion", True)`) is
  read by every handler of that write. A fresh object, and a copy, start with none.
- **A union of plain reads is one statement on the server.** A branch of `UNION` / `UNION ALL` that reads the columns of
  one table as they are goes into the server's statement as a derived table, under its reader's rights - its role's row
  filter inside it, and with `SELECT ALLOWED` a table the user may not read is a branch of no row while the others are
  read. Such branches were copied into a base in memory one by one.
- **A grouped query result unloads as a value tree.** `Unload(QueryResultIteration.ByGroups)` and
  `Unload(QueryResultIteration.ByGroupsHierarchy)` return a `ValueTree` with the query's columns: a row for each group
  of the first level, and under it the groups of the next level and then the records, as deep as the totals go; with
  `BY OVERALL` the overall row stands at the top. They raised "only the Direct traversal can be unloaded". `Unload()`
  and `Unload(QueryResultIteration.Direct)` still return a value table.
- **What follows `new Class(…)` is read on.** `new Array(3).Count()`, `New Query(text).Execute().Select()`
  and `New Structure("A", 1).A` compile, as a statement too. They were refused with "Keyword or
  identifier expected".
- **A tabular section and a register's record set answer `Total`, `UnloadColumn` and `FindRows`** as a value table
  does: `Goods.FindRows(New Structure("Item", Item))` returns the section's own rows, `RecordSet.Total("Amount")` adds
  a column of the movements. A record set answered none of the three and a tabular section only `Total`; asking meant
  copying the rows into a value table with `Unload` first.
- **`Find` with no column looks in every column.** `Table.Find(Document)` on a value table, a tabular section or a
  value tree's rows returns the first row that holds the value in any column, as `FillValues` takes no column for every
  one. It looked in a column named "" and found nothing, without a word, so a walk that adds every neighbour `Find` does
  not report never ended. A name that is not a column raises, in `Find` and `UnloadColumn` alike, as in `Total` and
  `FindRows`; both answered as if the column were empty.
- **A value tree's rows have a table's `Total`, `UnloadColumn` and `Sort`.** `Group.Rows.Total("Amount")` adds the
  rows of that level, the rows under them not counted; `UnloadColumn` gives their values; `Sort("Item")` re-seats them
  by one column, every row keeping the rows under it and every other level its order. A tree's level had to be walked
  by hand for a sum, and could not be ordered at all. And the tree has the table's `Clone`: the same columns and the
  same rows, each under the copy of its parent, nothing shared.
- **A value table and an object's tabular section have `Insert` and `Move`.** `Goods.Insert(Goods.Index(Source) + 1)`
  puts a new row right after `Source`, and `Goods.Move(Row, -1)` moves a row one place up, the row given as itself or
  as its place, as a value list's `Move` takes it; a tabular section's `LineNumber` follows the place. A value tree's
  rows move the same way among the rows of their level (`Group.Rows.Move(Row, -1)`), the rows under one going with it.
  A document that splits a line could only add the new one at the end, and the code that moved it stopped on "'Move'
  is not a member".
- **An item is found by any of its attributes, and a record key is made by its dimensions.**
  `Catalogs.Cards.FindByAttribute("Number", Number)` returns the first item whose attribute holds the value — under a
  parent and of an owner when they are given, on a catalog and on the three charts (a parent only) — and
  `Documents.Invoice.FindByAttribute("Order", Order)` the first such document. An empty value (False, 0) is looked for
  like any other; a name the items do not have, a string of no length, a parent of a flat list and an owner of a
  catalog that has none are refused. `InformationRegisters.Tasks.CreateRecordKey(New Structure("Task", Task))` makes
  the key of that record on every register, and the key's dimensions are read by name: a key made with no argument was
  empty, and none of its properties answered.
- **A form gives its list's query a parameter.** `Substitutes.SetParameter("CurrentItem", Item)` sets `&CurrentItem` of
  the dynamic list's own query and reads the list again; the value is the open form's, not saved with the list. A name
  the query does not mention is refused with the names it does. A list that followed the current line of another
  table, or showed an element's own records, could not be built: nothing could give its query a value.
- **A script puts drawings on a sheet.** `SpreadsheetDocument.Drawings.Add(SpreadsheetDrawingType.Picture)` adds a
  drawing named D and the first free number, standing on the first cell till its `Place(row, col, toRow, toCol)` puts
  it over the cells given, both ends included, counted from 0 as `Area` counts them; `Left`, `Top`, `Width` and
  `Height` read and set its box in the sheet's units, from the sheet's top left corner. `For Each` walks the drawings
  in the drawing order, `Drawings[0]` takes the first, and a named one is a property by its name (`Drawings.Logo`);
  `Get` finds one by its number, its name or itself, `Index` tells its number, `Count` counts them, `Delete` takes one
  away and `Clear` all; a drawing taken stays that drawing when one before it is deleted, and `String(drawing)` is its
  name. `Areas` holds the named drawings beside the named areas, an area keeping its name. A drawing has `Name`, `Type`
  and `Border`, and what its type has: a picture's `Picture` takes a `StoragePicture` — the engine's, the
  application's or a file's — kept in the sheet at its own size, and `PictureSize` (`SpreadsheetPictureSize`) says how
  it fills its box.
- **`SpreadsheetDocument.Area` takes a rectangle of cells and a name.** `Area(row, col, toRow, toCol)` is the cells
  from one to another, both included, counted from 0; what is written goes into each of them, a border along the
  rectangle's outer edge and `Size` into its first cell, and what is read is the first cell's. `Area(name)` takes a
  named area of rows or of columns, `"Rows|Columns"` where two cross (`"Rows|"` the rows alone), a drawing by its
  name, or an address in R1C1 —
  `"R2C5"`, `"R2C2:R3C5"`, whole rows `"R2:R4"`, whole columns `"C4:C5"` — counted from 1 as R1C1 is written.
- **`StrSplit(string, separators, includeBlank = true)`** cuts a string into an Array of its parts. Each
  character of `separators` is a separator; with `includeBlank` false the empty parts are left out.
- **`StrTemplate(template, value1, …)`** puts its values into `%1` … `%N` (`%(N)` where a digit follows, `%%` for a
  percent sign); a place with no value is refused. **`StrConcat(array, separator = "")`** joins an array's values
  as strings. **`StrStartsWith(string, start)`** and **`StrEndsWith(string, end)`** compare in case, as `Find` does.
- **`FillPropertyValues(receiver, source, list, exclude)`** fills the receiver's properties with the source's of the
  same names: a structure, a row, an object alike, and nothing is added to the receiver. With no list, every property
  the source has and the receiver can take; a list, names separated by commas, fills exactly those, and a name either
  side lacks is refused as an assignment would be. `exclude` leaves out what it names.
- **`ValueList`** — a list of values, each item with a presentation, a check and a picture. `Add`, `Insert`, `Get`,
  `Delete`, `FindByValue`, `UnloadValues`, `LoadValues`, `Copy`, `SortByValue`, `SortByPresentation`, `FillChecks`,
  `Move`, `Index`; `For Each` hands out the items. On a form it is a table that shows the value; the presentation,
  the check and the picture can be added. For a query's `IN`, pass `list.UnloadValues()`.
- **`Any` is a type that takes every value.** A value table's column given no type is `Any`, and so is the value
  of a list's item; the type picker offers it first, where it offered Undefined, which takes only itself.
- **A table's `Columns` answer `Find(name)` and `Count()`.** `Find` gives the column of that name, in any case,
  or Undefined when the table has none, so whether a column is there no longer has to be tried by reading it.
- **A column added to a table or a tree that already has rows can be written in those rows.** `Columns.AddColumn`
  gave the rows made before it no cell of the new column: a value written there was lost without a word and read back
  empty, and `Clone` then failed with "ibRowValues::at". A report that adds balance columns to a tree unloaded from a
  query by groups had to make every row again (#688).
- **`Name(…)` calls the procedure or function of that name even where a variable has it.** Names are read
  whatever their case, so `chapterNames = ChapterNames();` called the variable and failed with "value is not a
  callable function". The module's procedure or function, declared above or below, now wins, as a system one
  already did; a function value in a variable is called only when nothing of its name is declared.
- **`SetStatus` in a background job says where the job has got to.** With no window it reached nothing; it is
  now the job's activity, which Active Users and `code_status` show.
- **The module check names a method the manager, object or reference does not have.** `Catalogs.Products.CreateElement()`
  compiled and failed only when it ran, with "Aggregate object field not found". The designer's *Syntax control*, the
  check on save, `module_write` and `app_check` now say "… has no method 'CreateElement'" at its line. A value that
  came out of a call is not asked about, so the check runs no query.
- **A form module adds an attribute to its open form and binds a control to it.**
  `ThisForm.Attributes` lists the form's attributes as `ThisForm.Controls` lists its controls: by index,
  by name and in `Foreach`, each one with its `Name`, `Caption`, `Type` and `FillCheck`.
  `Attributes.Add(name, type)` takes a `TypeDescription` and answers the new attribute; its value is
  `ThisForm.<name>` from then on. It lives as long as the form and is not stored with it.
  `Attributes.Remove(attribute)` removes one the module added, and raises for one the form was
  designed with or one a control still shows. `ThisForm.Commands` lists the form's commands the same
  way. `Control.Source = "Prices"` binds a control by the dotted path it reads,
  `"Goods.Product.Supplier"` across references, the same way `form_bind` does; a path that names
  nothing there raises, saying what that level offers, and a table bound so gets the columns of what it
  shows. A form attribute's name is now matched without regard to case, as a module meets it.
- **`Tstr(text)` without a language reads the user's language.** It read the first language
  written in the text, so every user saw the same one. A language the text does not carry still
  falls back to the first written; a named language is read as before.
- **XML: `XMLReader`, `XMLWriter`, `XMLNamespaceContext`, `XMLNodeType`.** A script reads a document
  node by node and writes one, to a file or to a string, in UTF-8, UTF-16, windows-1251 or cp866.
  The parser is expat, built into the engine; an external entity is refused, not read. A file the
  writer could not write is raised at `Close`. The reader says what `xml:lang` and `xml:space` say
  (`Language`, `Space`, the enumeration `XMLSpace`) and keeps whitespace under
  `xml:space="preserve"`; it hands the declaration and the document type over as nodes, passes
  comments and instructions by, or reads CDATA as text, when told to. The writer puts attributes on
  lines of their own (`IndentAttributes`), indents by `IndentString`, and writes a document type
  (`WriteDocumentType`).
- **`XMLString(value)` and `XMLValue(xml)`: a value as XML and back.** The value is packed the way
  `JSONString` packs it, but the XML keeps each field's kind, so a date or a number comes back
  exactly, as the type the text names. The type is said once, by XML Schema's `xsi:type`, and a
  number, a string, a boolean or a date is the element's text; a date outside the years 1 to 9999 is
  refused. A reference inside a structure or an array does not come back yet. `Guid` and `BinaryData` now pack themselves too; a Guid takes its 16 bytes and is
  written as its text.
- **`Format` spells a date out and pads a number.** A date pattern takes `d`/`dd`, `ddd`/`dddd`
  (the weekday), `M`/`MM`, `MMM`/`MMMM` (the month's name, after a day in the genitive in ru and
  uk), `h`/`hh` and `tt` (a 12-hour clock) and text in single quotes. The names come from the base's
  language; `L=ru` says them in the language it names. New codes: `DLF` (a preset — `D`, `DD`, `T`,
  `DT`, `DDT` — used when there is no `DF`), `L` and `NLZ` (the whole part padded with zeros to
  `ND − NFD` digits).
- **`BegOfHour`, `EndOfHour` and `GetMillisecond`.** The first two are the hour's period, as
  `BegOfDay`/`EndOfDay` are the day's. `GetMillisecond(d)` is the date's own count, milliseconds from
  the empty date, where a date taken as a number is seconds: two of them apart are the time between,
  to the millisecond.
- **An enumeration manager answers `EmptyRef()`**, as a catalog's, a document's and a chart's do.
- **Hashing: `DataHashing` and `HashFunction`.** `New DataHashing(HashFunction.SHA256)` takes strings
  (as UTF-8), `BinaryData` and files and gives `HashSum`, a `BinaryData`; MD5, SHA1, SHA256, SHA384
  and SHA512. A second argument, the key, makes it an HMAC. The sum can be read midway.
- **Bytes from text and back, and as hex.** `New BinaryData(text, encoding [, byteOrderMark])` holds the
  bytes a text spells, `data.GetString(encoding)` reads them back. `HexString(data)` and `HexValue(text)`
  write them as hex and read them, `Base64String(data)` and `Base64Value(text)` as base64. `String(data)`
  and `New BinaryData(text)` stay base64, and now skip line breaks. Text that is not base64 or hex is
  refused, not read as no bytes.
- **ZIP archives: `ZipFileWriter`, `ZipFileReader`, `ZipFileEntry`.** `New ZipFileWriter(file)`, then `Add` a file, a
  folder or a mask (`C:\out\*.pdf`) — keeping the name alone, the path below the folder or the whole path
  (`ZIPStorePathMode`), a folder's folders too when asked (`ZIPSubDirProcessingMode`) — and `Write`. `New
  ZipFileReader(file or BinaryData)` lists `Items` (name, extension, path, size) and writes them out with `Extract` and
  `ExtractAll`. An entry whose name leads out of the folder it is extracted to is refused, not followed. No passwords.
- **Mail: `InternetMailProfile`, `InternetMailMessage`, `InternetMail`.** A profile names the server, the user and the
  password, and a `SecureConnection` for TLS — from the first byte on port 465, STARTTLS on any other, refused when the
  server does not offer it. A message has `From`, `To`, `Cc`, `Bcc` (arrays of addresses), `Subject`,
  `Texts.Add(text, InternetMailTextType)` and `Attachments.Add(BinaryData or a file, name)`. `Logon`, `Send`, `Logoff`
  send it over SMTP as MIME in UTF-8: to every recipient or, when the server refuses one, to none. Sending only.
  An address's name may hold quotes, as a company's does: `Acme "Best" <a@b.c>`, or the quoted string
  `"Acme \"Best\"" <a@b.c>`; both name `Acme "Best"`.
- **`COMObject` compiles everywhere and is complete on Windows.** `New COMObject(progId)` compiles on
  macOS and Linux too, and is refused there when it runs ("COM objects are available on Windows only").
  On Windows it works on the application server's threads as well as in the client; arrays (an `Array` with
  rows of one length as one table of as many dimensions), `BinaryData` as bytes, CY and DECIMAL numbers (a
  fraction longer than a double keeps goes as DECIMAL), by-reference arguments — every one, as VBScript passes
  them, to an object that does not describe its members — and omitted ones cross over; `For Each` walks a COM
  collection; `obj.AddEventHandler(name, function or procedure name)` receives the object's events. A failed
  call names the object and the member. `obj <> Undefined` is True for a COM object; it was False.
- **`COMSafeArray` — an array as COM holds it.** `New COMSafeArray("VT_I4", 2, 3)`, or from an `Array` with an
  element type and sizes; `GetValue` / `SetValue` by the array's own indices, `GetLength`, `GetLowerBound`,
  `GetUpperBound`, `Resize`, `Unload()` to an `Array`. An array a COM object returns is always one — a
  spreadsheet's `Range.Value` keeps its bounds from 1 — and one goes to a method with its own element type.
- **A procedure a value does not carry out is refused.** A call such as `Obj.Lock()` went through without a word
  when the value had not done it; now it raises "The procedure '…' was not carried out by this value". The
  calls that had been silently lost now work: `Lock()` and `Unlock()` of catalog, document, chart and job
  objects, and an export procedure of an object's module called from outside it.
- **A function value keeps only the variables it refers to.** It kept every variable of the procedure it
  was written in, for as long as it lived; one stored in a variable of that same procedure kept them
  until the application closed. A COM application among them did not exit after `Quit`. Now the variables it
  does not name are released when the procedure ends.
- **A function value written inside another one passed to `Where`, `Select` or `SelectMany` sees that one's
  parameter.** `a.SelectMany(Function(x) { return b.Select(Function(y) { return x + y; }); }).ToArray()`
  closed the application, or answered with `Undefined` for `x`.
- **A function value calls the functions of its module.** One written inside another function, and calling a
  function of the same module by name, gave it the wrong variables: the call failed with "Outer frame not bound", or
  read and changed a captured variable in place of the module's own with nothing said. It ran so from a form it was
  handed to, from another module, and in `Select` and `Where` (#821).
- **A function value a command gives to a form can be called.** A command that opened a form and handed it a function
  to call on close left it nothing to call: "value is not a callable function" when the form did. It is called now,
  with the command module's functions. A command's module is a manager module, compiled with the session's
  modules, as a scheduled job's is: it holds procedures and functions only, and a variable declared at its top is
  refused. One whose form or object is gone is refused, and the message says so (#837).
- **An assignment lets go of what the expression made.** `x = New COMObject(…)` or `x = Obj.Member` left a
  second hold on the value until the procedure ended, so `x = Undefined` released nothing: an Excel stayed
  running after `Quit`. Now it is released at once, and so is an object taken on the way — `Excel.Workbooks`
  in `Excel.Workbooks.Count`.
- **`First`, `Last`, `Min`, `Max`, `Single` and `ElementAt` in a loop answer for this pass.** With a function
  passed to `Where` or `Select` before them, a pass that found nothing answered with the previous pass's
  value, and `Max` of a group was compared with the group before.
- **An encoding is a member of `TextEncoding` or a code page by its name.** `TextReader`, `TextWriter`,
  `BinaryData` and the HTTP bodies take `"UTF-8"`, `"UTF-16"`, `"windows-1251"` and `"cp866"` in any case
  (also `cp1251`, `IBM866`), read by the table XML uses, the same on every machine: a 1251 file reads right
  where the system's own page is not 1251. Any other string and another enumeration's member are refused;
  `TextReader` and `TextWriter` took them without a word.
- **`Sequences.<Name>.Restore(boundary, key)`.** It posts again, in sequence order and each in its own
  transaction, every registered document after its key's border, up to the boundary (a date, a moment
  or a `Boundary`; all when left out) and for the dimension values the structure names (every key when
  left out); the border follows each one. The first failure stops the run, keeps the border before that
  document and raises its error with the document's name. A sequence's list has a *Restore* command.
- **The registration journal is a query source.** `SELECT … FROM Journal.Events(&BeginOfPeriod, &EndOfPeriod)`
  reads its events — `Date`, `Level` (`info`, `warn`, `error`, `audit`), `Session`, `User`, `Host`, `Source`,
  `Event`, `Message`, `Object` (a reference of the application), `Details` (the value written with the event) —
  and joins them to the application's tables like any other: `JOIN Catalog.Goods AS G ON E.Object = G.Ref`. Both
  moments are inclusive and either may be left out. It is read by the right that opens the journal window, and
  `SELECT ALLOWED` reads a refusal as no rows.
- **`Data.From(sourceName, arguments…)`** gives LINQ any source a query can name, with its arguments:
  `from e in Data.From("Journal.Events", Begin, End) select e`, or a register's
  `"AccumulationRegister.Stock.Turnovers"`. `Data.From(valueTable)` is as before.
- **A source in `Data` holds the tables that live in it.** A register's virtual tables are read through the dot —
  `Data.AccumulationRegisters.Sales.Balance` whole, `Data.AccumulationRegisters.Sales.Turnovers(Begin, End)` with the
  arguments a query gives them — and so are a document's tabular sections, `Data.Documents.Sale.Goods`. The LINQ
  constructor shows them under their table.
- **`Data.Platform`** holds the sources the platform declares in every application — `Data.Platform.Journal.Events`,
  the whole registration journal — so the LINQ constructor's tree shows the journal. The query constructor shows it
  under the same heading, *Platform*, after the application's kinds; the query still writes `Journal.Events`.
- **A query over the turnovers, or the balance and turnovers, of an accumulation or accounting register by
  `Recorder` or `Record` runs in the database.** They were read into memory, and with them everything the query
  does above them: the joins, the grouping and the totals. They are now one statement where the register's totals
  are kept (not over ODBC). Each movement opens at the balance the one before it closed at, and a key that carried a
  balance in and did not move is one row at the beginning of the interval, as before. An accounting register whose
  chart keeps an account dimension by turnovers only still reads the balance and turnovers in memory.
- **Totals over several levels add up in the database on every engine.** `TOTALS … BY Group, Product` read every
  row into memory on Firebird, which has no `ROLLUP`, and wherever the query was ordered by a figure. One `GROUP BY`
  over the levels' fields now returns the bottom groups, and the groups above and the grand total add up from them,
  in the order the rows put them in. A sum, a count, a minimum or a maximum; an average, a distinct count or a
  `HAVING` over several levels still folds in memory.
- **A query sends only what is read.** A nested query — the source of every composed report is one — goes to the
  database without the outputs its reader does not name, and a catalog joined on the left by its reference for a field
  nobody reads is not joined. The rows are the same. One wide query can serve every variant of a report: a field nobody
  picked costs nothing. A field of a register's reading is still read whether it is picked or not, since naming it
  decides the reading's rows.
- **`HAVING` takes the conditions `WHERE` takes, over the groups' figures** (#873): `SUM(A) + SUM(B) <> 0`,
  `SUM(ISNULL(A, 0)) <> 0`, `SUM(A) > SUM(B)`, an `OR`, `IS NULL`, `BETWEEN`, `IN`. Only `AGG(field) <op> value` was
  taken. With no `GROUP BY` the whole result is one group; a field beside it that is neither grouped nor folded is
  refused. The query constructor's *Conditions* tab lists the query's aggregate fields above the tables: a condition
  added on one compares the aggregate (`SUM(Products.Price) = &Total`) and goes into `HAVING`.
- **A script names a picture by its name**: `PictureLib.<Name>` is the platform's (`Marker = PictureLib.Error;`),
  `PictureApplicationLib.<Name>` the application's own Picture objects (`Logo = PictureApplicationLib.Logo;`) — one
  added to the application is a name at once, in the code and in the editor's completion. Both are the application's
  globals, as `Metadata` and `Data` are; a picture reads as `Picture`.
- **`NumberInWords(number, format, subject)` spells a number as its language does**, by ICU's rules, in every language
  ICU knows: `L=` in the format names it, the user's language when it names none. The subject names the noun
  counted by its form after each plural category the language has, the same keys in every language —
  `"one=рубль; few=рубля; many=рублей; gender=m"` in Russian, `"one=dollar; other=dollars"` in English — and the
  fraction's (`fractionOne=копейка; …`, `digits=2`), written as digits: `NumberInWords(123.45, "L=ru", …)` is
  *Сто двадцать три рубля 45 копеек*. `FS` in the format writes the fraction in words (in `fractionGender`), `AU`
  the verbose form a language has (*one hundred and twenty-three*). `digits=0` is a currency with no fraction (the
  yen): the amount rounded and said whole — *One thousand two hundred thirty-five yen*. A category given no form, a
  gender the language has not, a key the subject has not, a fraction's forms with `digits=0` are refused.
- **A date's names and `DLF`'s presets are the language's, as CLDR has them.** A month and a weekday come from ICU's
  data, not the translation catalogs, in every language it knows — a short one as the language shortens it (*окт.*,
  *вт*). A preset is written as the language writes it: `DLF=D` is *13.10.2026* in Russian and *10/13/2026* in
  English, `T` *15:30:45* and *3:30:45 PM*, `DD` *13 октября 2026 г.* and *October 13, 2026*; a date and a time a
  space apart. A thread that speaks no language writes English; a language ICU has no data for is refused where a
  name or a preset is asked of it.
- **A letter is any alphabet's, and its case is the same on every system.** A name may hold *Ё*, *Ґ*, *Ї* or a
  letter of any other alphabet — the designer refused them; a synonym is split at such a capital and lowers it
  (*МояЁлка* is *Моя ёлка*); the language reads such a name, and matches it without case, whatever locale the
  server runs in — in a container's "C" it read no letter past Latin and raised none.
- **`Format`'s `L=` gives a number its language's separators**, as CLDR has them: `L=ru` prints *1 234 567,5*,
  `L=de` *1.234.567,5*, `L=en` *1,234,567.5*; `NDS` and `NGS` written beside it win. A date's `tt` is the half of
  the day as the language names it.
- **The process's language is any language ICU has**, named as POSIX, BCP 47 or in English names it (`ru_RU`,
  `sr-Latn-RS`, `Russian`); one named alone takes the region CLDR finds most likely for it — `en` is set as `en_US`,
  where it was `en_GB`.
- **Strings are ordered as Unicode orders words, whatever languages one list holds** — a string's own order, so
  `Sort`, `SortByValue`, `SortByPresentation`, a value table's column heading, a LINQ `orderby` over a collection,
  `<` and `>`, `Min` and `Max` all put every alphabet in its own order and a capital beside its small letter —
  *apple, Banana, арбуз, ґанок, Ёж, яблоко, 中文* — where the characters' numbers put *Banana* before *apple* and *Ё*
  before *а*. `=` is the same characters, as before.
- **…and a base keeps its strings in the same order**: a string field is created `COLLATE UNICODE` on Firebird and
  `COLLATE "und-x-icu"` on PostgreSQL, so a list the base sorts shows its rows as a value table sorted in memory does,
  and a query's `ORDER BY`, a filter's `>` and a group's `Min` agree with the same done in memory. A base created
  before keeps the characters' numbers — create it again. On Firebird a string's `=` in a query is ICU's too: *é* written
  as one character and as two are one value there. An index over string fields takes more room on Firebird (6 bytes a
  character), so a new Firebird base is created with 32 KB pages, twice the room for a key: an indexed string field of
  up to 1076 characters, three string dimensions of a register up to 357 each (175 on a base created before, with 16 KB
  pages). The base is a little larger for it — the demo base 69 MB against 59 — and grows with its rows as before.
  A totals table's key past that moves to the hashed field; a register's own key or an indexed field too long is refused
  when it is applied, naming the fields to shorten — before, a key just under the estimate failed in the middle of the
  apply.
- **A time zone's rules are the same on every system**: the IANA database as ICU carries it, inside the core. A Linux
  or macOS server needs no `tzdata` package, and summer time holds past 2037 in every zone — Jerusalem, Nuuk and Gaza
  stopped there on Linux and macOS. The rules move with the ICU release.

## Forms

- **A document's sets of records are walked**: `For Each Records In Object.RegisterRecords`. They were reached by the register's name
  alone, so what shows any document's movements had to name every register.
- **Leading: what is kept about an object stands beside it and goes with it.** A dimension of an information register, or an attribute of
  a data tool or a report, that refers to an object may be *Leading*. The register, the tool or the report is then a page beside
  that object's form, in its own tab, in both clients, with nothing drawn and nothing written: an item's prices show that item's
  rows alone and a row added there has the item; a tool opens with the object in the attribute. A subordinate catalog is a page beside
  its owner with nothing to set. A field of any reference puts its page beside every object. A page is opened when it is first
  picked, stays open beside the form and closes with it; an object not written yet has its pages greyed, and what a person may not
  read is no page for them. A register's records are deleted together with the object they are about - they used to stay, pointing
  at nothing - and a leading dimension is indexed. Over MCP `form_get` says the pages.
- **A form reads its data again.** When a write met a newer version ("data was changed by another user. Please reload")
  or something else wrote the object, the form kept what it had read when it opened, and only closing it and opening the
  object again showed the database. A document, a catalog item and a chart's item have the command *Read again*: the
  object is read from the database with its tabular sections and the version the next write compares with, and so are the
  lists beside it, in place of what was changed and not written; the command asks first, and an object not written yet has
  nothing to read. In code `ThisForm.Read()` reads everything the form holds, a register's record and a constant among it,
  and asks nobody (#946).
- **A form's code shows a page.** `Pages.SetActivePage(page)` shows a page of these pages as the person's click on its
  tab does - a form that remembers the page left open shows it again, a panel without tabs switches its page; it does
  not raise `OnPageChanged`, which is the person's. A page of other pages, a value that is no page and a page that is
  not shown are refused, named. Until now `ActivePage()` only read, and a panel's page could not be switched at all
  (#881).
- **A form's control by its name in a variable.** `Controls[Name]` takes a name, as `Documents[Name]` does, and so do the
  form's `Attributes` and `Commands` and a control's `Events`; a name there is none of is refused, named. A name was read
  as a number, which is 0 for a word: the first control of the form answered for any.
- **Open works on any value.** What a field, a table's cell or a report's cell holds is opened: a reference in its form,
  as before; a number, a text or a date, which has none, in a small window that says what it is. Until now Open on
  those did nothing. A password's field tells nothing. `ButtonOpen` is on by default for a new field and column; a form
  saved before keeps its own.
- **A table has `ReadOnly` of its own.** A cell of it is entered as a field only viewed: its text is
  read whole and copied, what it refers to opened, nothing in it changed. Add, Copy, Edit, Delete and moving a row are
  greyed on its bar and in its menu; the rest of the form is edited as before. For rows the program fills
  itself: it was set on every column one by one, and the buttons stayed live over it.
- **Several rows of a table at once.** A table's new `SelectionMode`, `TableSelectionMode.MultiRow`, lets a person pick out
  several rows: Ctrl and a click add a row or let it go, Shift takes the rows between, the same on the desktop and in the
  browser. `Controls.List.SelectedRows` gives them to the code as an array; the table's own commands that delete, mark,
  post or unpost a row do it to all of them, marked alike by the current one; and Select of a choice form answers with an
  array of the values picked out, of one when one is. A field takes the one, and of several asks which; the `ChoiceData` of
  `TextEditEnd` and `AutoComplete` takes an array beside a value list. A command that marks or deletes a record asks before it does. A table takes one row
  until its own `SelectionMode` says otherwise, on a form the platform draws itself too.
- **A module binds a button to a command.** `Button.Command` and a bar command's `BoundCommand` read as the command's path,
  `"Form.Close"`, and are written by it, as `Control.Source` is: a form command by its name, a standard action by its path,
  a command of the application. An empty string unbinds, and a name nobody carries raises, saying what there is. MCP
  `form_bind` writes through the same door; its answer names the binding alike for a field and for a command: `path`, and
  `binding` as the form stores it (`source` and `wiring` before).
- **A form says which form it is.** A form's new `FormName`, read only, is its full name in the metadata, the one its
  module shows in a call stack (`Catalog.Goods.Form.ItemForm`); a form made in code answers an empty string. A module
  that is handed a form - the one a value was chosen in, the one that owns this one - tells which it is by that name.
- **A sheet a form's code makes read-only or editable changes at once.** `ReadOnly` set on a spreadsheet document on
  show turned the sheet's editing neither off nor on until the sheet was replaced; now each client follows it with the
  sheet it holds, nothing read again.
- **A spreadsheet document filled by code is shown.** Code that wrote into a sheet already on show — on a form, or in
  a tab of its own opened by `Show()` — cleared it, put areas into it, set a parameter: both clients kept the sheet they
  had read before, and a report the module filled stayed blank. The sheet now tells whatever shows it, and the client
  reads it again (#862).
- **A form's code reaches its command bar.** The form's new `CommandBar` names every item and submenu of its bar by
  name, at any depth - `CommandBar.Print.Visible = False`, `CommandBar.Post.Caption = "Post and close"` - and a table's
  bar is reached through the table (`Controls.List.CommandBar`): `Name`, `Caption`, `Tooltip`, `Visible`, `Enabled` and
  the rest of what the inspector shows, a taken name refused as there. A form's command (`ThisForm.Commands`), read
  only until now, is written the same way. A form that hides, disables or retitles a bar entry by name no longer fails
  to open.
- **A control's property refuses a value it cannot take.** `Controls.Logo.Picture = Undefined`, or any value a property
  does not read as its own, changed nothing and said nothing; now the script stops there, saying which property would
  not take it.
- **A command on a bar drawn pressed.** A command bar item's new `Checked` draws it pressed on the bar and ticked in a
  menu, in both clients: a command that turns a mode on and off - goods only, show analogues, view only - shows that the
  mode is on. It is set in the designer's inspector for how the form opens, and by the form's code when the mode
  changes (`CommandBar.ViewOnly.Checked = True`); a press only runs the command.
- **A table without its grid lines.** A table's new `HorizontalLines` and `VerticalLines`, both on as before, switch
  off the line between two rows and the line between two columns, each by itself: a list of names reads as a list, a
  table of one or two columns stands unboxed. The header and the footer keep their own lines, the current row and cell
  their highlight, a row its height; both clients draw it alike.
- **A switch in columns.** A switch field's new `ColumnsCount` puts its items in that many columns, filled row by row as a
  layout's grid fills, each column as wide as its widest item: ten choices stand in two even columns instead of a row
  that runs off the form or a column ten lines tall. 0, the default, is one row; 1, one under another. It takes the
  place of the switch's `Orient`: a switch saved vertical stands in a row until its `ColumnsCount` is set to 1. It is
  set in the designer's inspector under *Switch*, or as any property over the assistant access; both clients draw it
  alike.
- **A sheet's click hands its handler the value of the cell.** `OnDetailProcessing` gains `Details`, before
  `StandardProcessing`: the value the cell was composed from (its details parameter's), Undefined for a cell with none.
  A handler opens it, or a report filtered by it, without rebuilding the cell from its row and column. A handler
  written before takes `Details` in its fourth parameter: add it before `StandardProcessing`. The handler a form
  names now stays with it: until now it was dropped each time the form was saved, and a click never reached it.
- **A table column can be read-only, and its title can have a colour of its own.** A column's new `ReadOnly` shows its
  cells as an input would but opens no editor on them: nothing is typed, chosen or cleared, and the column stays an
  input. Its new `HeaderColour` colours its title in the header; both clients draw it alike.
- **The conditional appearance marks negatives, hides a value and locks a cell.** Three parameters join its list,
  each said Yes or No: `Mark negative` writes a negative number in the style's colour for negatives, `Visible` set to
  No shows nothing of the value, `Read only` keeps a table's cell from being edited — a report, which edits nothing,
  passes it by. A rule says them as it says a colour: when its condition holds, on the fields it names or on the
  whole row; the appearance windows of both clients and `report_conditional_appearance` (`markNegative`, `visible`,
  `readOnly`) set them.
- **A list's filter, sort and grouping as tables on its form.** A dynamic list and a value table offer `Filter`,
  `Sort` and `Grouping` among their fields: placed on the form from the attribute's "+", each is a table, and what a
  person changes in it changes the list at once. Their commands are the settings window's - a new item or group,
  copy, delete, up and down, group and ungroup conditions - with its keys. A field is chosen in the settings window's
  field tree, a reference opened on the way; a filter's value is of the type of the field across it. *Output list*
  on one of them prints its lines, a group's under it. The tables are `DynamicListFilter`, `DynamicListSort`,
  `DynamicListGrouping` and `ValueTableFilter`, `ValueTableSort`, `ValueTableGrouping`; a tabular section's are not
  offered yet. The protocol's request 22 `FieldChoice` is the field tree alone.
- **An open form hears its object's write and deletion.** Right after the object's `BeforeWrite`, `OnWrite`,
  `BeforeDelete` and `OnDelete`, the procedure of the same name in the module of the form that shows that object runs,
  with the same arguments: its `Cancel` stops the write or rolls it back as the object's does. Once the write is
  durable, the form's `AfterWrite` runs — the form's alone: the object has no event after its write. In the
  designer a form's *Procedures and functions* offer its own events and, over them, those its main attribute's object
  declares for the form — asked of the form being edited, so a main attribute just changed is the one answered (#770).
- **The designer's *Procedures and functions* window** shows every row with the picture of a procedure or a function —
  those the module has in bold, the handlers not written yet in grey — fills its column without a horizontal
  scrollbar, and resizes. *Sort* no longer fails, and OK after it opens or writes the row picked rather than the one
  that stood there before the sort.
- **Where a button's picture stands, a button as a tile, a button as a hyperlink.** A button's new `PictureLocation`
  puts its picture on the left (`Auto`, `Left`) or the right of its caption, or makes it a tile (`Tile`): the picture
  large over the caption and the new `Note` under them - a price, a count, a state - the button filling what its
  sizer gives it: a button for a finger, in both clients. Tiles in a grid sizer make a panel of them. Its new `View`
  draws it as a button or as a hyperlink - no face and no frame, its caption underlined - pressed the same way. What
  the button shows is still its `Representation`. The protocol is 8. A form saved with them and opened by an earlier
  designer shows a button with its picture on the left, and saved there it loses its location, its view and its note.
- **A report on the start page, a cell's detail and a report an assistant shows build themselves as they open.**
  Whether to compose at once is said by whoever opens the form, not by the grid: the grid's `ComposeOnOpen`
  property is gone, and a form that had it set now waits for Compose.
- **Background jobs: a key, a description, and `BackgroundJobs`.** `RunBackground(method, parameters, key,
  description)` refuses a second job of the same method under a key that is still running.
  `BackgroundJobs.GetBackgroundJobs(filter)` and `FindByUUID(id)` find every run the application started —
  a background job or a pass of a scheduled one — while it runs and among the last 256 after it ended. A `BackgroundJob`
  says `State` (`BackgroundJobState`: `Active`, `Completed`, `Failed`, `Cancelled`), `Begin`, `End`,
  `Key`, `Description`, `MethodName` and `UUID`. `Cancel()` did nothing when called as a statement; it
  cancels now.
  The assistant's `code_status` and `code_cancel` answer from the same list, and their help says so: a code
  run is answered while it runs and among the last 256 that ended, and as unknown after that.
- **A scheduled job's last pass.** A row of `ScheduledJobs.Predefined` has `LastJob`, and a parameterized
  job's manager `LastJob(job)`: the `BackgroundJob` of its last pass here, `Undefined` if none ran. A
  predefined job the base has no settings for reads as declared; it read as switched on, hourly.
- **A table column with no width set takes the width its type needs**, on the desktop and in the browser: a code, a
  line number, a date or a flag narrow, a description wide, at least as wide as its caption and at most 50
  characters; the table shares its width in proportion to them. A column's `Width` is 0 by default (it was 80) and
  so is a value table's `Columns.Add` width; a width set in the designer, by a module or by dragging the column
  still wins. A form saved with 80 keeps 80 until its width is set to 0. A width is the room for the value: the
  first column also gets the room the expander and the row's picture take before it.
- **A field is one control, and what it is for is its `View`.** `FieldView.Input` (the default), `Flag` - a check box
  for a Boolean, `Label` - the value shown, `Switch` - the value picked from its `Choices`, `Gauge` - a bar filled to
  its `Range`, `Slider` - between `MinValue` and `MaxValue`. A view brings its own properties and events; one the
  source's type does not allow is not taken, and a field whose source changes to such a type becomes an Input at
  once. A switch's `Choices` are values of the field's type, each with its presentation, held to the field's
  qualifiers; a list holding a value of another type is emptied. The field's `ReadOnly` shows the value - it can be
  selected and copied, not changed - in every view. Over MCP `form_set {property: "Choices", value: [{"value": 7,
  "presentation": "Week"}]}`, the shape `form_get` reads them in.
- **A layout is one control, `Layout`: its `Grouping` says how it lays its controls out, its `Accent` how it stands
  out**: `LayoutGrouping.Vertical` (the default), `Horizontal`, `HorizontalWrap` - a row that wraps, `Grid` - in `Cols`
  columns; `LayoutAccent.None` (the default) - its title alone, as plain text, `Weak` - its title over a line, `Strong` -
  a frame with its title on it, `Fill` - its title on a ground of its own. A decoration is a `Static`: `StaticView.Text`, its title, or `StaticView.Line`. A table column's `View` is
  `ColumnView.Input`, `Flag` - a check box for a Boolean, or `Label` - shown, not edited.
- **A control's place is said by the form's axes, and the gaps are its layout's.** `HorizontalStretch` and
  `VerticalStretch` say whether it takes the width and the height there is; left Auto, a table, a sheet, a text area,
  an HTML view, a chart and pages do, a line runs along its direction, a layout fills across and stretches along
  where something in it does. A layout's `HorizontalSpacing` / `VerticalSpacing` (`None`, `Half`, `Single`,
  `Double`; Auto - `Single`, the form's ordinary gap) set the gaps between what it holds. Titles line up one under another through
  the groups: in a row only the first control's title joins the column, the ones after it keep their own width, and
  columns side by side line up each their own - `ThroughAlign` on a layout says otherwise. The desktop and the
  browser lay a form out the same way: the server decides what each control takes and sends it to both. On the
  desktop a table comes up showing a few rows, and a window squeezed takes the rows before its frame.
- **The desktop's calendar, date and time fields speak the client's language.** A month's and a weekday's names, the
  short date a date field, a table's date column and the property inspector write and read (*13.10.2026* in Russian,
  *10/13/2026* in English), the day a week starts on (Monday in Russian, Sunday in English), and AM or PM where the
  language keeps a twelve-hour clock - all as CLDR has them. They were English, the month before the day, in every
  language. A table cell's date held as text in another form is read as a script's `Date("…")` reads it, a month
  named in the language included.
- **The desktop's own number fields write and read the language's decimal separator** - a spin field, a table
  cell's number, the property inspector: *1234,5* in Russian, *1234.5* in English. It was a point in every language.
- **A list the desktop sorts itself is in Unicode's order**, as strings in the language are: a sorted list box, the
  property inspector's alphabetical view, a sorted tree, the fonts' names, a module's functions in the designer's
  search, the code editor's completion list, the designer's metadata tree sorted by name, the choice of a document
  type.
- **A form field says how its value is chosen, over what its attribute says.** A text field and a
  table column have `QuickChoice` (Auto — as the type says, Use, Don't use) and `ChoiceFoldersAndItems`
  (Auto — as the attribute's Select says, Items, Folders, Folders and items), and in the `Choice`
  category the attribute's own three: `TypeLink`, `ChoiceParameterLinks` and `ChoiceParameters`. A form's
  attribute has none: one reached through the dot cannot be edited, so the control is the one place a link on a form
  is set. A field's name the form's paths — its attributes and the fields of what each holds, through any of them,
  read in the form; a table column's name the cells of its row and the header above it, read where it stands. The
  field's rows narrow the list over the bound field's: a row for the same parameter replaces that
  one, the others are added. A value written into the field is narrowed by its link by type. A value
  typed or chosen into a field or a cell empties the fields whose links name it, unless the row says
  Keep — the cell of a column in the row being edited, and a column linked to a header field in every row; a module
  writing the attribute empties nothing. MCP:
  `form_set {control, property: "ChoiceParameterLinks", value: {"Owner": "Counterparty"}}`, in the shape
  `metadata_set_choice` takes; a name it does not know is refused with the control's name and the fields it may take.
- **MCP: `form_add` puts a command on a command bar**, as a drop onto the bar in the editor does - until now only
  the editor could. `{class: "CommandBarItem", parent: <table>, path: "PrintInvoice"}` adds it to that table's bar,
  without `parent` to the form's; the command is named as `form_bind` names a button's, and the item walks it before
  the form is stored.
- **Choice parameters: a list narrowed by a fixed value.** An attribute, a form's field and a table column have
  *Choice parameters* (`ChoiceParameters`) beside the links, now *Choice parameter links* (`ChoiceParameterLinks`):
  a row is a field of what is chosen and the value it must hold — only warehouses of one kind, only what is not marked
  for deletion — with no form attribute set from code to hold the constant. A value is held for a Boolean, an
  enumeration member, a number, a string, a date, or a reference — one its application declares: an empty
  reference or a predefined item, kept as the declaration and made a value where the list is narrowed. A link of the
  same field wins where its field is filled, the fixed value stands where it is empty; a field's own row replaces its
  attribute's row of the same parameter and the others stand, as with links. The value is kept to the field's type
  and qualifiers, and the row goes once the field no longer holds it (retyped, say). The studio's window is laid out
  as a filter's: the available fields on the left
  (a composite field's types as nodes), carried over by a double-click, a drag or *Add*; on the right the field and
  its *Value*, chosen as a filter's value is — a field of more than one type asks which first, a reference in the
  studio's window of declared values.
  MCP: `metadata_set_choice {id, values: {"Kind": "Goods", "DeletionMark": false, "Parent": "Services"}}` (a
  predefined item by its name), `form_set` of `ChoiceParameters` in the same shape, read back so, `null` the field's
  empty value. Links stored in a base under the old name are read as choice parameters and dropped: set them again
  as links.
  An attribute's links and parameters are offered the fields of the record it stands in, as the record lists them:
  its reference (*Ref*) among them, and from a tabular section's column the row's cells first, the header's spelled
  `Ref.<Field>`. A catalog made subordinate no longer gets an Owner link by itself: add it in the window.
  A link may take its value from a field any number of hops deep, through a reference beside the field: MCP takes
  the name by the dot (`Counterparty.Region`), and the window shows such a row under that name. A field changed clears
  the links read through it as well. A hop deleted on the way drops the row; an empty reference on the way narrows the
  list by the empty value, as a direct link does.
  The script help has `Field.ChoiceParameterLinks` and `TableColumn.ChoiceParameterLinks` (the links' parameter
  names), and `ChoiceParameters` there is the fixed values (`Kind (Goods)`); the assistant's `choice-links` pattern
  and `metadata_set_choice` name the three properties and say how a form's field sets its own.
- **An attribute says which form its choice opens.** An attribute referring to one type has *Choice form*
  (`ChoiceForm`) in its `Choice` category: one of that type's forms, opened wherever a value is chosen into the
  attribute — every input field and table column bound to it, unless the control names a choice form of its own.
  Empty: the type's default choice form. A form left over from a type the attribute no longer has opens nothing of
  its own. MCP sets it by the form's name and clears it with an empty value, as the inspector clears it by empty text
  — so any list property that may hold none; an enumeration still refuses an empty value. The attribute, a field and
  a column offer the forms the same way and show the property only where they refer to exactly one type — a field
  bound to nothing by the type it holds itself.
- **A document's movements go on its form as tables.** `Object` has two fields more, `RegisterRecords` and `Sequences`,
  the ones a script reaches, and under each a table per register the document writes, its columns as the register lists
  them; a table box bound to `Object.RegisterRecords.Stock` shows the set the document holds, and its rows are edited as
  a tabular section's. A line's number is its place in the set, 1 to n top down - the number the write gives it. A form
  made from the document does not lay them out - they are placed by hand. The set a form shows is read when the form
  opens, by its recorder - the stored document's movements; a module reads its own
  (`Object.RegisterRecords.Stock.Read()`). A set changed by hand is written with the document - by a write without
  posting too, as a correction of register records is never posted and stores its movements all the same - and replaces
  the movements stored; a posting writes it with what the handler adds to it. A written set keeps its lines: the form
  still shows what went to the base. A posting empties every set nobody read or changed before its handler; one a form
  shows - read when it opened, or written - stays as it is, so the lines typed and written are not lost at the next
  posting, and a handler that fills the same register clears it to replace it. With *Register records deletion*
  Automatically the emptied ones lose what they stored as well - for a document written but not yet posted too, as a
  posting again does. A new document keeps its sets through its first write, so what was put in them before it goes in
  with it. A document's form has **Save** for that write, between *Post and close* and *Post*: a document not posted is
  written, a posted one is posted again. A posting undone empties the sets its form shows as it deletes their
  movements, so the form shows none at once rather than after it is opened again. Every open list of a register reads
  its movements again when a document writes them - each window of it, as a list opened twice is two windows; a table's
  saved settings are kept by what it lists, as before.
- **A register's record set is a type a form attribute can hold.** Where a table may be chosen, the record sets of the
  application's registers are offered beside the value table, each register's own, and in the list of every type the
  record sets of a kind of register as well (any information register's, any accumulation register's).

## The browser client

- **A dialog is sized by its bottom right corner**, as a window on a desktop is — every dialog of the page, the grip
  drawn there. It is never made smaller than it came up nor past the window's edge, and the list or the table it holds
  grows with it.
- **A grid sizer's cells are one size, as in the thin client.** Every column takes an equal share of
  the width rather than the width of its widest content, and every row is as tall as the tallest. An
  item that does not stretch keeps its own width at the start of its cell, as there; given `Rows`,
  the grid keeps that many rows, and with no `Cols` counts its columns from them. A column is never
  narrower than what it holds: a form too narrow for them all widens that one and scrolls.
- **A dark theme.** Tools → Theme... in both applications: light, dark, or as the machine is set — the client's own,
  kept in the browser (the server keeps none). The browser paints itself with it from the first screen on, the
  splash too, and follows the machine as it changes when the system's is chosen; the thin client switches at once as
  well (Application, above). A colour a form names
  for itself is kept, and a control's pair with it is the light theme's - so yellow keeps its dark ink in the dark; a
  cell's fill named with no ink is read with dark ink. A printout is light.
- **The start**: the thin client's splash, with arrows and the stage of the start under it, is up from the first paint;
  a login asked takes its place, and it stays until the first window has its rows. The window's title has the OES logo
  beside the application's name.
- **The start page**: the forms the application places on it, live, in its columns, with sashes to drag between them.
- **A form comes whole**: one just opened is shown once it has its rows and its fields can be seen, the one before staying up
  meanwhile, and it replaces that one in a single frame, its tab with it. The splash stays until the first window has its
  rows, however long they take. The tabs are no longer drawn anew by every answer.
- **A table's columns fold into their row only in a narrow window**; anywhere else those that do not fit scroll sideways.
- **A text too long loses its middle**, in a table's cell and its header, as the thin client's cell: the first letters and the
  last stay.
- **Denser on a mouse**: a field, a row, a tool, the window's title and a table's header take about two thirds of the height
  they took. A touch screen keeps its targets.
- **A table's three view modes**: List, Hierarchy with the folders it stands in frozen over the rows, and Tree with
  expanders. View mode on the bar asks which.
- **A table's selection mode**: the row, or the cell with its row tinted.
- **A table takes the thin client's keys and clicks**: the arrows, Page Up and Down, Home and End, Tab, F2, Space and Enter, and
  in a tree the arrows sideways and + - *. A second click on the cursor's cell opens its editor, and the table takes the focus
  as its form opens.
- **A table draws its rows as the thin client does**: the row's picture and the expander in the first column, a group's caption
  across the whole line, a flag as a tick, the header and the footer in as many lines as the table says. A column is dragged by
  its header.
- **A cell's editor is a field's**, in look and in buttons, and a column that takes no typing still opens for its buttons.
- **Active users are there**: the users and the locks, each on its tab, read again every second, as in the desktop client.
- **One table everywhere.** A list's and a report's settings, the active users and the event log are drawn and edited by
  the form's table - a list, a hierarchy or a tree: the same rows, keys and widths, and a cell's field with its buttons
  (choose, clear, open).
- **Windows wear the desktop's frame**, their caption set off from what is under it; a form's pages stand behind the strip
  the open documents have, a window's behind tabs with their pictures.
- **A spreadsheet scrolled fast no longer flashes white.** The rows on the screen stay until those scrolled to are
  drawn.
- **In the browser a spreadsheet is worked on as on the desktop**: its menu and tools, cells merged and bordered, rows grouped,
  the panes frozen, drawings, a cell's properties, widths by the mouse, the zoom, Undo.
- **In the browser a report is printed on its document's paper** - its size, turn, margins and scale, set in *Page Setup* - and a
  wide one goes on to further pages instead of being squeezed.
- **Messages in the browser have their place at the window's bottom**, as on the desktop: a tab that opens with a message and
  folds. Who is logged in is said beside the menu.
- **In the browser a setting's field is chosen through references too** - an item's supplier's region - from the same tree
  the desktop shows.
- **The browser opens a list faster, and goes between tabs twice as fast**: a list's rows are drawn once as it opens - they were
  drawn three times - and not again when its tab is gone back to or the window gets lower.
- **Escape shuts an open menu and nothing else, on the desktop**: it closed the form under it too, and where the form had the
  menu - a report's sheet - the program ended. Over a field or a table the menu now hears the arrows, Enter and Escape: they
  went to the control under it.
- **An unset date in a list's filter is empty on the desktop**; it was shown as 01.01.0001 00:00:00.
- **A form begins where the person types** - in its first field or table - on the desktop and in the browser: a new card
  opened with the focus nowhere, or in a table in the middle of it. In the browser the control a form's code names as it
  opens is taken, and a tab gone back to has the focus where it was.
- **A date is chosen from a calendar in the browser**, as on the desktop: the month, the year, the days, the time.
- **The browser's menu says the keys, and they work in any keyboard layout**: Ctrl+S, Ctrl+Z and Ctrl+Y went by the letter, and
  a Ukrainian layout has another on that key. Ctrl+F is the program's Find - the browser's sees only the rows drawn - and
  the browser's when pressed over it.
- **The browser's look follows the desktop's further**: the login is a window of the theme, a sheet is in the desktop's font, the
  field typed into is told by its frame, a table's cursor is lighter while the keys go elsewhere, a message keeps its lines
  and wears the program's name.
- **A list scrolled in the browser is never empty**: read on by a slow line, it let go of the rows above and stood over the room they
  had left - blank, until it was scrolled back.
- **Columns are as wide in the browser as on the desktop**: the room over is shared among them all in proportion, where the last took it,
  and a border goes with the pointer - the columns after it give or take the room, one can be made narrower than it asked, and they
  stay so when it is let go of. A stack of columns made narrower stays narrower when its form is opened again, on the desktop too.
- **A long report shows its first rows at once**, in the browser and on the desktop, how far the rest has come beside them: forty
  thousand rows were read to the last one before any was seen. Turned far, a sheet draws what is seen first and the rest after it - three times sooner.
- **A cell typed into sends its row and nothing else**: in a document of hundreds of lines every value typed had a page of
  them read, sent and drawn again - a hundred kilobytes a number.
- **The browser client opens three times sooner over a network**: a release's files are kept by the browser and asked for no
  more - two hundred and fifty questions a start - and go in gzip, the server's answers deflated, as the desktop client asks for
  them; the dictionary is read once. The first visit takes a megabyte where it took four.
- **A long list scrolls smoothly in the browser**: rows on view stay as they are when a page of others is read, where the table drew
  itself three times over, and the rows a scroll comes to are made and measured together, not one by one.
- **A control looks and does the same in the browser and on the desktop**: a framed group's title stands on its frame, a gauge is
  filled in the theme's colour, an empty picture shows its place, a slider is as wide as the other fields and a press on its track moves
  it by a tenth, a text of several lines has its buttons in the browser too, an Html page stands on white in the window's font.
- **A word typed into a list's search is looked for once**, a moment after its last letter - Enter at once; every letter was a search of
  its own, and the word waited for them all.
- **On a narrow screen a list of one column is shown** - the window of all operations was empty there - and a picture keeps its size.
- **All operations can be searched on the desktop** as in the browser, and a kind with nothing in it is not listed.
- **A form's own command can stand first on its bar**: with the bar's *Auto fill location* on the right, the commands added by hand come
  first - a settings window's *Save* - and the standard ones after them.
- **A form that counts a table's lines counts them right after one is deleted**: a deleted line was told of before it was gone, and the
  count was one too many.
- **A printed form comes up whole on the desktop**: the places of its scrollbars were black for a quarter of a second.
- **Insert begins a line at once**: the first cell of the line *Add* or *Copy* makes that takes typing is open in it.
- **Tab in a table's cell takes what was typed and opens the next one**, past the row's last the next row's first; Shift+Tab goes back.
- **A form opens faster**: each control's view was made twice, and the names of properties nobody sees at work were translated each time.
- **On a phone a list folds the right columns**: a sort pressed left the first ones under the row and the last past the edge. What
  is folded under a row is pressed as the row.
- **Change form shows what is arranged as it opens**, on the desktop: the properties stood empty until a control was picked, and
  half their room was the help's.
- **Escape closes a desktop window that has no buttons**, as its cross does: the active users, all functions.
- **A total shown as a text is whole when it grows**, on the desktop: it was cut at the width of the figure before it.
- **The tab just opened is seen** when the desktop's strip of tabs is full: it was cut off at the strip's end.
- **A script's failure in the browser is answered as on the desktop**: close the window, go to the studio, close the program.
- **What is being typed on a notebook page outlives the server's answer (browser client).** Every answer took the
  notebook's tabs and pages out and put them back, so the focus inside a page was lost: a cell opened in a table on it
  closed its editor the moment the server answered, before a letter was typed. A page that stands in its place is left
  there now.
- **A table on a notebook page opens with its rows (browser client).** The rows come with the form, and the grid took
  them while the page was out of sight, with no height to draw a row in; a page shown before the grid first looked at
  it stood with its header and no rows, as a document with no goods. They are drawn once the table has a height.
- **A list is searched by typing (browser client).** The first letter narrowed the list and changed its commands, and
  the command bar was drawn anew with its search field taken off the page and put back: the field lost the focus, and
  the letters after the first were lost with it - only a text pasted whole was searched. The field stays where it
  stands now.
- **A hidden column in a group drawn as one is not drawn**, and such a group keeps its columns' footers.
- **A dialog moves by its title**, as a window on a desktop.
- **Escape closes what stands on top**: a cell's editor, a menu, a dialog, then the active tab, asking first about what is left
  to save.
- **Help → About** is drawn: the build, the base, the application, the user, the locale, the plugins.
- **Output list works**: the columns are asked as in the thin client, each ticked or not, with OK and Cancel, and the list
  opens in a tab as a spreadsheet. A question that picks one of a list offers its items to choose, then OK.

- **A base can answer more than its clients on a web server.** Its *web addresses* are a list kept in the base:
  each a path under the publication and the code that answers there. Every web server that publishes the base
  mounts them within seconds and hands each request to the base; **Administration → Web addresses...** in the
  designer edits the list, and over MCP `address_list`, `address_register` and `address_unregister`. Three
  kinds answer there: an application's HTTP service, a person's assistant from the browser, and an assistant
  from outside at `mcp`. `web.conf` bounds the requests: `ServiceWorkers`, `ServiceCalls` (503 past it),
  `ServiceWait` (504 past it).
- **The web server runs as a service of the system.** `webserver --install [--dir=…]` (an administrator's) makes it
  the Windows service `webserver`, started with the system, `--uninstall` removes it; under systemd a unit runs
  `webserver --service --dir=…`. It serves as it does by hand: every publication of `web.conf` - the file bases it
  opens itself, an application server's it reaches - from the start, and the service manager's stop closes them.
- **An assistant works with the browser's session.** **Tools → Options…** in the browser is the thin client's
  assistant access page: *Let an assistant reach this session* starts it by itself at login, **Start now** and
  **Stop now** act at once. Running, the session answers MCP at an address beside the page,
  `<publication>/mcp/<…>`, published on the web server for as long as it runs, with a key of its own; the page
  shows the configuration block and the Claude Code command to copy. The browser keeps the setting, the address
  and the key for that person, so a connected assistant stays connected. The assistant window is in the
  browser too. Requests are POSTs: no event stream.
- **A column group inside another keeps its own grouping.** An in-cell group under a column of a vertical group is
  one line of it, its columns side by side, in the header, the rows and the footer — as the desktop draws it. They were
  each a line of their own. A titled side-by-side group inside a group drawn as one is drawn side by side in its line,
  its title a line of the header over its columns'; its columns were dropped. An in-cell group's header is its own
  caption, one cell whether its title is shown or not, as on the desktop; it was its columns' captions, and with its
  title shown the caption stood over them as well.
- **The columns of a group drawn as one stand in a grid**, as on the desktop. The lines of a vertical group whose lines are
  side by side put their columns under each other: the second column of every line one width, the widths shared in
  proportion to what the columns ask, the last column of a shorter line taking what is left. Each column has a header
  cell of its own over it, its footer under it, and a rule between it and the next, none inside an in-cell group. They
  stood one after another, each as wide as its text, under one header of their captions joined.

## Metadata

- **The attributes every object of a kind has are a group of their own.** *Predefined attributes*, under *Context*,
  holds Ref, Code, Description, Number, Date, Parent, Owner, Period, Recorder and the rest; they stood under *Common*
  among the name, synonym and comment. An object with none does not show the group.
- **A catalog's and a chart's code and description, and a document's number, take their type and length.** The
  *Predefined attributes* group of the properties shows each as a type: a code or a number is a string or a number,
  a description a string, each with its length. A tabular section's line number takes its length the same way, a
  number alone; it was Number(6). They were String(8),
  String(150) and String(11) and could not be changed. A new code or number is generated in that type and length;
  a predefined item's code and description are values of that type — a number code takes a number in the designer
  and over MCP (`0042` is 42), a description is cut to its length — and are written as a type chosen later holds them.
  A code or a description made shorter than the base holds it, or a code turned between a string and
  a number, refuses the apply.
  Over MCP `metadata_get` shows each under the owner's property as a type, with the id `metadata_set_type` takes it
  by.
- **A length or a precision a field cannot hold is refused, not cut.** `metadata_set_type` placed a length of 70000 as
  4464 and 300 digits as 44; it now refuses past the designer's bound (1024 characters, 32 digits) and a scale above
  the precision, given in words or as a whole description. A type description read from a node refuses a length or a
  number of digits it would cut (past 65535 characters or 255 digits).
- **A string can have no limit.** Its length 0 — *Unlimited length* in the properties, *Unlimited* in the type dialog —
  stores text of any size, never indexed. A query compares, orders and groups it only cast to a length:
  `CAST(Comment AS String(100))`, cut by the database. Made unlimited, a field keeps its values; given a length back,
  each keeps its first characters, and the apply says how many it cuts.
- **A refusal of a name in ORDER BY, TOTALS BY or INDEX BY says where the name is**, as everywhere else in a query.
  `INDEX BY` over a field the statement does not output is refused; before, it built no index and said nothing.
  `VALUE(...)` naming a metaobject or a member the application does not have is refused by the check too, not only
  when the query runs.
  Over MCP, `query_check` and `report_query` no longer call every refusal a missing name: a rule of the language
  (a field not grouped, a string of no limit compared bare) is reported as the refusal it is.
- **A constant can be picked in the query constructor again.** It offers its `Value` field, `SELECT *` reads it, and
  `SELECT Value FROM Constant.Rate` parses - a bare `Value` was taken for `VALUE(...)`.
- **A query finds by name what the source lists, and nothing else.** One list answers `SELECT *`, the query
  constructor and a field named in the text, for every source: a table, a reading of a register, a tabular section,
  a temporary table, a nested query. What follows from it:
  - a document's `PointInTime` reads under an alias — selected beside a joined table or out of a nested query it came
    back empty;
  - a register's `Balance` and `BalanceAndTurnovers` give in `SELECT *` the fields the constructor offers;
  - a register dimension whose name starts with `Period` (`PeriodKind`) stays in every reading; it was taken for the
    period at a granularity and left out of the ones that fold it;
  - a field of an accounting register kept per side is named by its sides, `QuantityDr` and `QuantityCr`, as the
    list shows it; the bare `Quantity` is refused;
  - a field of a temporary table or a nested query is found whatever the case of its name, as a table's is.
- **A string's allowed length and a number's sign are set beside the length.** *Allowed length* (Variable or Fixed —
  a fixed string is padded with spaces) and *Non-negative* in the properties and the type dialog. A non-negative number
  takes no value below zero: one written is 0, and the apply makes the stored ones 0 and says how many. A number is kept
  within its digits (`Number(5, 2)` holds 999.99), and the scale never passes the precision. Over MCP
  `metadata_set_type` takes `allowedLength`, `nonNegative` and `dateFraction`; what a call does not give, the field keeps.
- **A report's composer is a template of the *Data composer* kind.** A template added to any object asks
  what it holds, a spreadsheet document or a data composer, the way a new form asks its kind; a shared
  template is a spreadsheet. The kind is chosen once; the template's row in the properties reads it and
  opens its editor. The report's *Composers* group is gone: its composers are among its
  templates, and `GetTemplate(name)` returns a composer's composition, a new one each time. Over MCP
  `metadata_create` with the kind `Composer` still makes one.
- **A predefined item declares what it is, not only what it is called.** A predefined characteristic
  of a chart of characteristic types declares its value `Type`; a predefined account declares its
  `AccountType`, whether it is `OffBalance`, the chart's accounting flags and its analytics — the rows
  of its `AccountDimensionKinds` section, each naming a predefined characteristic. They are kept in
  the application with the item and written by the apply, as its parent is: set only as data, they
  did not travel with the application. The analytics are unfolded into the account's kind columns
  as saving an account does, and an account that declares none keeps the rows its data holds. Over
  MCP: `predefined_add` takes `values` and `lines`, `predefined_set` changes them on an item already
  declared (`lines: {Section: null}` stops declaring a section), `predefined_get` shows one item whole and
  what it may declare — each attribute and column with the types or values it `takes`. In the designer a
  type, a reference and an enumeration are picked through "...": a characteristic's `Type` among its
  chart's types of characteristics, a declared value in the designer's window for one.
- **The apply refuses a predefined item that does not say what it must**, before a statement, naming
  the item in the ledger: an item with no code or description (whichever the object is presented
  by), a characteristic with no `Type` or with one its chart's types of characteristics do not take (a
  type deleted since included), an account with more analytics than its chart takes or a line
  naming a kind its chart of characteristic types no longer declares, a calculation type whose
  `Displacing`, `Base` or `Leading` line names no type the section may name, a new declared line
  where the base already holds one (remove the lines held there first). A line the application
  stops declaring stays, an ordinary line.
- **An assistant arranges the start page.** Over MCP `home_page` reads it - the template, each column's forms and
  every form it can show - and sets a column or the template, as the designer's start-page dialog does.
- **Document journals.** A `DocumentJournal` lists the documents named in its `RegisteredDocuments` in one list, a
  row per written document: `Ref`, `Date`, `Number`, `DocumentType` (the row's document, a `Type`), `Posted`, `DeletionMark`.
  The journal has a `Read` right of its own - who may open it is said on it, as on any list in the interface. Its rows
  are read on the server, one `UNION ALL` over the documents, each document under its own rights: one the user may not
  read is left out, the rest is shown, and a role's row filter on a document holds in the journal. A query
  reads it as `DocumentJournal.<Name>`, and `DocumentJournals.<Name>.Select(From, To)` walks it over a period as a
  document's selection does - `Next()`, the row's columns, `GetObject()` its document's object; the manager has
  `GetForm`, `GetListForm` and `GetTemplate` too.
  Its list is a document's list: the same commands, each run by the row's document, the same row pictures, and Add
  asks which document to create when it lists several. A journal of no document is not saved. In the designer it
  stands right under the documents.

## Fixes

- **A heading of a report is hidden and marked by what it has**: its keys, the keys of the levels above and the resources, a formula among
  them by its name. A field of the records under it answered as an empty one: a level filtered by such a field being filled lost every
  heading, and a conditional appearance on one being not filled painted them all, the grand total too. The settings window offers
  a grouping's filter these fields alone, `report_filter` refuses another and says what to do; one already set hides nothing, and the
  report's audit names it.
- **The audit names a currency kept as one value for both accounts of a ledger's line.** A dimension of an accounting kind with `Balance`
  on is a key of an account that does not keep the kind, and its expanded balance shows two sides that undo each other: keep it per side.
- **A posting that reads balances is forty per cent faster on Firebird.** The engine kept two megabytes of the statements it had compiled, for
  each connection, and a posting asks a dozen different ones between two of the same: the balance of an account was compiled anew for
  every document. It keeps thirty-two now (`MaxStatementCacheSize` in
  `_fb/firebird.conf`): a fifth less processor time over eight on a whole set of books, for some forty megabytes; each connection has its own.
- **An account's balance with one contract does not grow with the other contracts.** The totals were read for the whole account and the
  contract picked out of them; the index by an analytic knows the account now, and the server reads the contract's own rows - 68 pages for
  7237 on an account of two hundred contracts. A base created by this release has the index; one created before keeps its own.
- **A query is sent with the columns it reads.** A register's reading works out every figure it has - a balance has fifteen - and each
  level of it handed all of them to the next; what nobody reads is not written into the statement now, for any source on any database.
- **An account's balance by its analytics is read twice as fast.** A chart that lets an account keep up to three kinds had the server
  ask again, for every record and every kind, whether the account keeps it; the accounts are joined once now. A balance by one
  contract took 190 ms and takes 94 on a debug build, and the query is a third shorter.
- **A contract keeps to its own counterparty.** A field narrowed by another was emptied whenever that other one changed, so a
  document filled by code - the contract first, then the counterparty it is of - was written without the contract, and nothing said
  so. It is emptied when it belongs to somebody else, and left when it is the new one's own.
- **A nested query that joins a register's reading with the register gives each account its own.** `FROM (SELECT B.Account AS Mine, R.AccountDr
  AS Dr FROM …Ledger.Balance(, Account IN HIERARCHY (&Account)) AS B INNER JOIN …Ledger AS R ON …)` answered the balance's account under both
  names, with nothing said; a report's query is always nested.
- **A ledger's readings are answered whatever is asked of them.** `Turnovers()` with neither account named and `BalanceAndTurnovers(, , Record)`
  without an analytic were refused by the database: "Column unknown". A dimension of the register that is a string, a number or a date
  was left out of the key the same way.
- **The studio runs and stops the application of its own base alone.** A copy of a base is the same application, and a studio open on
  the test copy took the working base's application beside it for its own: what an assistant ran, committed or stopped went there.
- **A report's form gives it a parameter by code**: `Object.Main.SetParameter("From", Begins)`, the verb a dynamic list has. The value is
  the reader's setting, the one the settings window shows; a parameter the report works out itself is refused.
- **`Any`, `Count`, `First`, `Last` and `Single` take a condition**: `lines.Any(l => l.Quantity > 5)` is `Where` and the verb, on every
  collection. A LINQ block that selects nothing answers a table with its columns; a sum leaves out what is empty of a type;
  `where` takes a choice (`? :`) and a minus to the base.
- **An array, a list or a table of one column is the `IN` of a condition alike**, in a query and in LINQ; a table of several columns is refused.
- **An `INNER JOIN` takes any condition**: with an `OR` in it the two sources were refused, or joined by nothing.
- **A balance read through queries of queries stays by what keeps it apart.** The keys of a balance came up one level only, so a report
  over a nested reading added the balances of two warehouses as if they were moments of one.
- **A statement the server refuses is shown where it broke**: the text around the place it names, and the whole of a long one in the
  journal. An assistant's `app_apply` names the modules that do not compile.
- **An assistant writes a date as text wherever a value is asked for**: a report's filter and its parameters, `compose_run`, `value_pack`, a
  choice parameter. A filter took the text as a string, compared the date with it and showed nothing. A measurement's long statements
  are said by their beginning, and whole by `profile_read` for a procedure or a query.
- **A LINQ block's `where` goes to the base whatever its value is.** A condition that named the application's
  `Enumerations.Kind.Sale`, `ChartsOfAccounts` or a variable of the module was worked out here, row by row, and the table read
  whole for it, with nothing said; a value of the procedure's own went to the base. `lock` refused such a condition.
- **A field takes no name another field of the object has**: an attribute, a standard attribute and a tabular section are all
  `Object.Name`, and two of one name left a query and a module reading one of them.
- **A change of a module alone does not ask for the base to itself**: the types of a family were compared in the order they were
  read, so an application with a characteristic's many types looked changed when nothing was.
- **The reference's `Raise` is written as the compiler reads it**: `Raise("text")`. Its own example did not compile.
- **A form's idle handler takes its interval with the fraction, and says why it was not attached.** `AttachIdleHandler("Check",
  0.5, true)` read the interval as a whole number, so 0.5 was 0, nothing was attached and nobody was told. It is seconds with
  the fraction now; the server looks for what is due once a second, so it runs at the first look after that. An interval not
  above zero is refused by the procedure's name, and so is a procedure asked of a form with no module. A handler that stood
  first in the form's module was never attached at all, whatever its interval (#928).
- **A join to a nested query finds a column it renamed, over a table in memory too.** `FROM &Goods AS A INNER JOIN (SELECT
  X.Item AS Name FROM &Others AS X) AS B ON A.Item = B.Name` was refused: "Column unknown: Item_TYPE".
- **An expression is told from another by the case of its letters.** In a watch and in a report's parameter `Goods("a")`
  answered with what `Goods("A")` had been compiled to.
- **A report's parameter with an expression is worked out under the Compose button.** The report is read in the background, where
  there is nothing to work an expression out by, and the button answered "there is no runtime in this process" - for
  `CurrentDate()` too. The parameters are worked out first, then the read goes to the background.
- **A function called from a report's parameter runs like any other code.** It ran as a debugger's watch: `Clear()` of its own
  table did nothing, `ErrorDescription()` was empty and a message was not shown, with nothing said. One that fails refuses the
  report in its own words, with the module and the line.
- **A report's parameter somebody has filled in is not lost with the text that named it.** The query or an expression rewritten without
  `&From` took the parameter away with its value, its type and its title, and named again it came back bare. It stays now, as one
  added by hand; a parameter that is nothing but a name still goes.
- **A parameter's expression is checked as a module is**: a function the report's manager module or a shared module has not got is
  said as the expression is written, not when the report is composed. *Syntax control* says it of a shared module's too, in every
  module: `Prices.Taday()` was found only as it ran.
- **A group's commands wear their pictures in a browser too**, in a bar's menu and in a button's.
- **What is typed while the server answers is not lost in a browser.** Keys pressed after an Enter, an Insert or a button went where the
  form stood before the answer: a code scanned after another was added to the first and neither was found, and the first letters of
  a good typed into a new line were lost, so that another good was picked. They are kept and pressed in their order once the answer is
  on the page, as the desktop client does. The field gone on to is typed into at once. Escape lets them go, and so does a question.
- **A field's sizes in a browser are the desktop's.** A text of several lines kept its own few lines and stood in the middle of the
  height its form gave it; a picture kept the ordinary width while the line of its name took the one it was given, over the column
  beside it. A field's buttons stand in the desktop's order: Select, Clear, Open.
- **Why a report was not composed is said over its sheet**, where the wheel turns while it is, and not in a window over the whole
  program; so is why a list was not output. The sheet before it stays, and the word goes when Compose is pressed again. An assistant reads it in the frame.
- **A list over a query that groups shows each group once.** The rows of a query that groups (`GROUP BY`) hold no key
  of the list's table, and they were stamped with it all the same - one empty value each, so every row was the same
  row. A page read on from the last one came back the first one, and read by portions a list of a few groups showed
  each of them over and over; after a refresh the row stood on was taken for the first. Such a row is now told by its
  values, and a read that holds no key is read whole and handed out a page at a time, as a sort no key follows already
  was.
- **A column renamed out of a nested query does not change places with another.** `SELECT P.A AS B, SUM(P.N) AS A FROM (…) AS
  P` gave `B` the values of `A` and `A` those of `B`, with nothing said; one level down the same query was refused by the
  base ("column specified multiple times"). What a nested query gives is now called by names of its own in the statement.
- **Totals by a reference with its hierarchy keep every row of a grouped query.** `GROUP BY Item, Document … TOTALS BY Item
  HIERARCHY` kept one document of each item and lost the rest. What tells one row of a nested query from another is
  answered in one place, whether the server reads it or it is read in memory.
- **A nested `UNION` keeps the values of every branch.** Where the branches gave a column values of different kinds - a number,
  then a reference - the outer query read the first kind alone, and the others came back empty. A `CASE` whose arms are
  of different kinds is typed by all of them as well.
- **`UNDEFINED` in a query comes back as Undefined** - as a column, beside a `GROUP BY` and in a branch of a union as well, and as an
  arm of a `CASE` beside a reference, a number or a text. It came back as NULL, or as an empty reference of the other arm's type.
- **A constant, a parameter, `SUBSTRING` and `PRESENTATION` give a column wide enough for their value.** Put into a table, a
  nested query or a union, a text was cut to ten characters and `1.75` read as `2`.
- **A large number in a query comes back as it is on Firebird.** A constant or a parameter of ten trillion and more, and a figure
  computed with one, came back negative with nothing said, and digits past the sixth decimal were cut. A number that does not
  fit the field it is written to is refused.
- **An empty reference is compared with its type.** In a field of several types "any sale" is not "any receipt": a query took
  one for the other, and a record of an information register written for the one replaced the record of the other. A script told
  them apart already.
- **A link finds what its field holds.** A field of any document (`DocumentRef`) met no document in a `JOIN` written straight; `ON
  G.Ref = CAST(T.Recorder AS Document.Sale).Good` compared something other than the good; a condition on a `CAST` of a constant
  inside a `CASE` never held.
- **`SELECT *` stands beside a walk through a reference** in the same query's `WHERE` or `JOIN`: it was refused, or showed a column of
  the engine's own.
- **`IN HIERARCHY` takes a `VALUE(…)` and several values**: `Item IN HIERARCHY (VALUE(Catalog.Goods.Drinks), &Other)`.
- **`HAVING` stands beside a group by a text cut to a length through a reference**, `GROUP BY CAST(Item.FullName AS
  String(100))`: the server forms the groups.
- **`ISNULL` of a time or a date alone takes a date constant on Firebird.**
- **Balances summed by document stay balances in totals.** A nested `SUM` of an opening or a closing balance by document was added
  up over the documents; and where the document was read without its period, the closing balance was that of the
  document whose reference sorted last. Totals take the first opening and the last closing, by date.
- **A table of an accounting register read without its account is folded across accounts.** A counterparty with a debt on one
  account and an advance on another came as two rows of one value; he is one row, his net on the side it stands on.
- **A document's point in time is kept by a temporary table and by a nested query read in memory.** It came back empty under a
  name of its own, and taken beside the document's date the query was refused ("Column … is ambiguous").
- **`SELECT DISTINCT` over a join gives every column**, one reached through a reference and one selected under two names
  included: the query was refused.
- **`PRESENTATION` and `CAST` stand in a condition of a `CASE`**, and `DATETIME(…)` takes a zero: `DATETIME(1, 1, 1, 0, 0, 0)`.
- **A balance by document counts entries that name no value of a breakdown kept for turnovers only.** A cash desk whose cash flow
  item was left empty on one entry closed the period at that entry alone.
- **A breakdown kept for turnovers only gives no group of its own to the balance.** In totals by a cash desk and a cash flow item the
  balance stood in one more group with an empty item and every document of the period under it. It is the desk's, and the desk
  shows it.
- **A report's balances are of the fields it shows.** An analytics its author's query selects and the setting does not use split
  the balance under it, and the report added up both sides.
- **A heading over a sheet's fixed columns is read whole in the browser.** A text going on over the empty cells beside it was
  covered by those of them that stay in view: a report's heading showed its first letters and its end.
- **A server speaks the language its `backend.conf` names, though the machine has no locale of it.** A Linux server
  with only `C.utf8` and `en_US` generated, told `Locale = uk_UA`, spoke English to every user: a form's stock
  commands, the menus, the page's own words. The platform's words are its catalogs and ICU's, and never asked the C
  library; now the process speaks the language named whenever ICU knows it, and the C library alone falls back. Nor is
  a base refused any more on a machine that has none of the locales tried, as a small container has not. The
  catalogs also have the 67 messages the engine gained since they were last filled, in Ukrainian and Russian.
- **A button on a table's command bar no longer opens a cell for editing.** The numbers a bar gives its own entries carried the
  mark of *Edit*, so any command the author put on the bar opened the current row's editor before it ran.
- **A form's idle handler no longer piles up.** A handler that ran longer than its interval was due again at once, and the
  server handed the session one pass a second whether or not the last had ended: a till asking a service that was down
  answered a click in two and a half minutes. A pass waits for the one before it, and the interval is counted from the
  end of a run.
- **A choice opens on the row chosen already, inside its folder.** With a choice parameter a folder does not satisfy - goods
  of one type - the tree opened closed and stood on nothing.
- **A field of a form holding a reference may be filled by whoever only reads that catalog.** It was closed to a role with no
  right to change the catalog itself.
- **MCP: an assistant sees the window a person has open, and works in one of its own by reading it.** `client_frame`
  answers the frame the running application last sent its person, over the debugger, stopped or going: the tabs, the
  open form with its fields, tables and buttons, a report's sheet, the question waiting. `client_call` answers the same
  way for a window of the assistant's: `window` — the screen as lines, each control with its id and what it shows — and
  `todo`, what those controls take, by words (`Press`, `Change {Text}`, `Open {Row}`); `detail: "whole"` gives the frame
  itself, which was the answer before. `screen_capture` is gone: it drew the desktop program that went with the old
  front, answered nothing since, and wrote into the journal that the person had refused.
- **MCP: a type nobody knows is refused, wherever one is said.** A form's value table took a column's type with a wrong
  `TypeId` as String, and one with `TypeDesc` alone as no type, and `form_set` answered both as done. A type is read one way now —
  a property's, a column's, `metadata_set_type`'s, a predefined item's, a report parameter's: by its name, by `TypeId` or `TypeDesc`,
  or as a whole description, and a type the field may not hold is refused in a description too, a code's and a number's by
  the types they take. A length or a precision not
  said stays as it was: it became no limit.
- **An object looked for by its name and kind is of that kind.** The search passed over a namesake of another kind and then
  took it from inside: the rights an assistant granted to a role called `Accountant` were written to an attribute of that
  name, the role was left with every right unset, that is granted, and `role_rights` read them back from the attribute.
  `role_grant` refuses a right the object does not declare, and names the ones it has.
- **What the application opens as it starts stays in front.** The start page was drawn after `OnStart` and came over the
  window `OnStart` had opened - a cashier's till; it takes its place among the tabs now and leaves that window active.
- **A total shown as a label is no link.** A field shown as `Label` was drawn as a link whatever it held; now only an object
  that opens is, or a value whose `Opening` the form handles.
- **A document's number is read whole in its list.** A column with no width of its own is as wide as its type's characters, and
  a character was a digit: a number with a letter prefix lost its last digits for a pixel.
- **A line of a form is one height.** A flag, a text and a switch are as high as a field, so two columns side by side stand
  line against line; each was as high as its own words, and the lines drifted apart. A form with flags and texts is a little
  longer for it. The desktop and the browser alike.
- **A row of a form is lined up by its middle**, its captions level to the pixel. A flag and a text beside fields stood at the top
  of the row, above the fields' words; beside a group or a table each stands at the top, as before. And `HorizontalSpacing` / `VerticalSpacing` hold
  between groups that draw nothing of their own: `None`, `Half` and `Double` between two columns of a header left the ordinary
  gap. A row that wraps stands level with the rows round it, and `VerticalSpacing` is the gap between its lines; in a frame
  its lines break at the width inside it. The desktop and the browser alike.
- **MCP: `compose_run` answers each figure as the report's sheet writes it.** `text` was the value's own spelling, so a format on
  a field, the kopecks of a sum and what a conditional appearance has a cell say could be seen in a file alone. The number, the date
  and the flag travel beside it whole, as before.
- **Folders keep their names in a list with a filter.** A hierarchical list filtered by a field of the items — the choice of
  an item for a sale, "Item type = Goods" — showed the folders of what it found with no code and no name, and so did a
  report and a query's `TOTALS BY Ref HIERARCHY`: a folder does not fit such a filter itself, and it is there by what lies
  under it. Its own fields are read now, with the reader's rights; what the query joins to a row or works out stays empty
  for it.
- **`ISNULL` and `CASE` answer with a reference inside a nested query too.** `SELECT X.N FROM (SELECT ISNULL(Warehouse,
  Invoice.Warehouse) AS N FROM Document.GoodsSale) AS X` read nothing, or the bytes of the key, and a grouping by it had an
  empty group for every value; nothing was said. A list over a query of its own nests it, so its column stood empty.
- **A document journal's list may read a query of its own.** The journal's fields lost themselves under one: their columns
  went blank, their captions turned into names, and a double click on a row opened nothing. They stay as they are now,
  and the query adds what a journal has not - whom the document is with, its sum.
- **A journal's Add does not offer a document whose feature option is off.** What was written of it stays listed.
- **MCP: the pattern corpus has `document-journals`** - when to make a journal, the calls that make it, its columns, and the
  query that shows whom a document is with and its sum.
- **An object dragged in the application tree lands only among its own kind.** A document let go over another document's
  Templates made an empty template there, and nothing said so. The studio now refuses and names both; a tabular section
  still goes from a document to a data tool. Copy and Paste makes an object of another kind, as before.
- **The studio answers while an application is being built in it.** Every step of the assistant's work told the window to
  ask for its frame, and the window waited for each on its own thread, one after another, until that work ended: 7.9
  seconds of 8 it answered nothing. The frame is read beside the window now, and drawn once it is here. With a report's
  composer open, its query was parsed anew for every frame, whatever was edited; its fields are worked out once a change.
- **A caption changed by code no longer moves the form.** A hint beside a table, set as a row is chosen, had every field's
  title lined up anew: each field moved to its own width and back, the form laid out once for each column of titles and
  painted whole - half a second and a flicker at every row of a form of fifty controls. It is laid out once, as it
  stands; what keeps its place is neither moved nor painted, and the titles are lined up only when they are out of line.
  The titles on a form's pages are in line from its opening: they were measured before the pages had their place.
- **A form closed by its code and by the person at one moment is closed.** The person was told "no tab 3" in a box, and the
  window waited for it to be pressed.
- **A question outlives the form it is asked over.** "Save the changes?" stood over a form as its code closed it, went with
  the form, and the desktop client ended with a broken heap; it stands on over the next window and is answered.
- **A form opens with fewer layouts.** The desktop client laid it out once for each column of titles and at every group
  while it was made - about half of the time it took to draw a document of fifty controls; now it is laid out once it is
  made, and once more with its titles in line.
- **What a person did is painted before the server is asked.** A page turned or a row chosen stood half painted, pieces of
  the page before under the new tab, until the server's answer came: the window waits for it on the thread it paints on.
- **A page turned does not ask the server when nothing there runs on it** - no `OnPageChanged` handler, no `RefreshDisplay`
  in the form's module: it is told with the next call, as a control in focus is. It asked at every tab, and the form was
  drawn whole. A handler that brings the person back to the page before is seen now; the page stayed turned.
- **MCP: the corpus names what the platform has.** The pattern of what must hold for every object described a subscription and
  never said there is one: `cross-cutting-hooks` gives `EventHandler` now, with a number's prefix said once for every document,
  ready to paste. `FeatureOption`, `Sequence`, `PredefinedJob`, `ScheduledJob`, `Section` and `DocumentJournal` are named where they are
  the answer.
- **MCP: the corpus says how a printed form's blocks each keep widths of their own** - the parties, the goods and the signatures on
  one grid of narrow columns, every cell spanned between its own edges (`form-to-areas`, with an invoice worked through).
- **MCP: the corpus has `form-sizes`** - how wide each field, column and table of a form is, so that it reads well on a laptop and
  on a wide screen: what stretches and what never does, the header's columns row against row, the total seen in any window.
- **MCP: the corpus has `form-pages`** - a form divided into pages, goods on one and services on another: what earns a page,
  what stays outside them, the pages drawn in one `form_layout`, the count on a tab, a page shown or hidden by code.
- **Another language's word for `Public` is answered with `Public`.** `Procedure Fill() Export {` was refused "Symbol
  expected '='", the word taken for the procedure's body; it says "Keyword expected Public".
- **`Join` puts an area on the line last put.** It stood at the top of the sheet, past its widest line, so an area joined
  to the second line of a table was printed beside the first (`SpreadsheetDocument.Join`).
- **`Parameters.Fill` takes a structure's fields**, and any value's by name: from a structure nothing was filled and
  nothing said, and of a wider value only as many first fields as the sheet has parameters.
- **A format in quotes is a format.** `DF='MMMM yyyy'` on a report's field, a column or an attribute was read as a
  translation into a language called DF, and the date was shown as its type shows it.
- **A report's formula is written in the format set on it.** `SUM(Margin) * 100 / SUM(Revenue) AS MarginPercent` with
  `NFD=1` on `MarginPercent` printed every digit: the format was looked for under the formula. Over MCP `report_field` gives
  a formula its format as well as its title.
- **A report's parameter has a title** — what its reader sees on the settings page and in the report's heading, in every
  language: the *Title* column of the composer's parameters, `report_parameter {title}` over MCP. Without one it is its
  name read out loud, as before.
- **MCP: a form is drawn in one call.** `form_layout {form, parent, items}` takes the tree of what stands in what - groups,
  pages, fields, tables, buttons, each with its binding, its properties and its events, or a control already on the form
  taken to its place - and stores the form once. Refused anywhere, it names the item and leaves the form as it was.
- **A report's totals are switched off where they say nothing** — a price list adds up to nothing, down or across. Two
  more lines on the *Other settings* page, `Auto` / `Show` / `Do not show`: *Show grand total*, the line under an output,
  and *Show row totals*, the last column of a table; `report_other_settings {showGrandTotal, showRowTotals}` over MCP.
- **A field of a subordinate catalog is narrowed to its owner by itself.** Its type set beside one field that holds such
  an owner, it takes the choice parameter link `Owner ← that field`; with two such fields, or none, the author says.
- **An object's own command may belong to a feature option**, as a shared one could.
- **`GeneralLanguage()` answers the language in force.** It was empty for a user with no language of their own, and in a
  base with no users.
- **A table's frozen rows and columns are `FreezeRow` and `FreezeCol`**, in a script and in a saved form. They were
  `FrezeeRow` and `FrezeeCol`: rename them in modules; a form saved with the old names opens with nothing frozen.
- **The syntax check finds a property that is not there**, as it found a method: `Goods.CurrentRow` said of a document's
  section, a misspelled attribute of an object or a reference, a value an enumeration has not got - read or written. It
  was found as the form opened. Judged only where the members are all known: a control's are not.
- **A call of a procedure named by a word of the language is refused by that name.** `Take(1)` was answered
  "Unexpected program code termination"; it says that `Take` is a word of the language, as its declaration does.
- **The browser client: a table on a page takes the height the page has**, and a tick in a crowded row is no longer drawn
  over the next field's caption.
- **`--mcp-port`** turns the assistant's access on at that port for one run of the studio or the application: a second
  studio beside the first wanted the same port, the settings being one for every base.
- **MCP: `app_run` answers once somebody is in the application** (`ready`), so code sent right after it runs; and the web
  server's page is waited for as long as the server is coming up. The studio's window works meanwhile: `app_run` and
  `app_stop` waited in its session, and it stood until the application had come up or gone.
- **The turnovers between accounts are cut by the periodicity the query gives them.** `DrCrTurnovers(&Start, &End,
  Recorder)` is a row per document and pair of accounts, with the document and its date (`Recorder`, `Period`);
  `Record` a row per line, with `LineNumber`; `Month` and the other calendar units a row per period. The periodicity
  was read and dropped: the table had neither `Recorder` nor `Period` and folded the interval whole (#988).
- **A call over parameters is a comparison value.** `WHERE T.Period > DATEADD(&To, Month, -1)`, the same in a
  `CASE WHEN` of the WHERE, and `BEGINOFPERIOD(&At, Month)` or `ENDOFPERIOD(&At, Month)` as the value were refused:
  "expected a literal or a parameter as the comparison value". The value is now worked out before the rows are read, as
  `DATETIME(…)` is, whatever the call: `YEAR(T.Period) = YEAR(&At)`, `DATEDIFF`, `SUBSTRING` (#964).
- **A lambda may call the function it is written in.** A call of `Outer` written in a lambda inside `Outer` was
  given the frame `Outer` had at that point of its compilation, which held nothing: the process died, or the call saw
  its parameters empty. It is now resolved once `Outer` is compiled, as a function calling itself already was.
- **`ORDER BY` a reference of a temporary table works over a join**, and gives the order the same statement has without it: a
  catalog by its presentation, a document by its date. Joined to the register the table was made of, it was refused with
  "Column unknown: fldN_S"; a document of several kinds, joined to anything, as a walk (#967).
- **A form bound to none of its owner's objects - a dialog of parameters a document asks before it prints - is made by an
  assistant.** `metadata_create` takes `FormType: -1`, and neither it nor `metadata_set` stops at the
  window that asks a form's kind: only the person whose New made the form is asked (#823).
- **Every subsection of a section has a block of its own on the page, to any depth**, headed by the way to it: *Operations /
  Receipts*. A subsection that only groups others was left out with everything under it, and those items opened only from
  *All functions*; what stood deeper lay in the block above it, its own heading lost. In the browser and in the desktop client
  alike (#968).
- **Turnovers by record joined to their own register on the line are read on Firebird.** The line number came into the
  joined read twice, as the turnovers' field and as the key's, under one name, and Firebird refused the query: "column …
  was specified multiple times for derived table". The second reading of a column now has a name of its own (#963).
- **"Ready" is said in the person's language.** A client's status line read "Ready" in the server process's language
  while the commands above it were in the person's: a Ukrainian application published by a server that speaks English
  drew Зберегти and Провести over an English "Ready". The word is now said once the person has logged in, as the
  menus are. And no word of the platform falls back to the base's language any more because another session of the server
  began or ended just before it (#956). The kinds of document in File, New and File, Open are named in the person's language
  too.
- **A list over a query that compares what it joined opens its rows.** A dynamic list whose query compared a joined
  column with a column — `CASE WHEN S.Paid > S.Amount`, with `ISNULL(...)` or with another `CASE` — showed its rows,
  but a click made no row current and a double click opened nothing: such a query is read one level down, and its
  outputs, the main table's reference too, came back as columns of the nested query, so every row had the same empty
  key. The fields it names are now the main table's fields again. A form saved over such a list before has its
  columns of those fields to be bound anew in the studio (#936).
- **A join's ON known true before a row is read is a cross join.** `LEFT JOIN G ON (TRUE = TRUE)` and `ON &All` with
  `&All` true were taken for a link condition comparing no two sides, and an outer join was refused; only a bare
  `ON TRUE` was a cross join. The ON is now asked the question a WHERE is asked. On Firebird every join on TRUE was
  refused, a bare `ON TRUE` too — `ON (? = ?)`, "Data type unknown": the two constants it is written with are typed.
- **A window in the browser comes up drawn.** Settings, About, a question, Change form and the other windows were put
  on the page before the components in them were loaded: the first frame showed them raw, without their tab and at
  another height, laid out a moment later. A window is now shown once what it holds has drawn itself — two seconds at
  most.
- **A choice form's own settings open in the browser.** A choice form opened for a setting's value — a filter's — is
  a list with settings of its own. Asked for them, the settings window waiting behind it took the question and stayed
  aside, and the windows came up one after another only once Change form was pressed. Each window open through its
  acts now takes its own questions only, the newest over the others.
- **A table on a form scrolls by the strip a step uncovers.** The window holding a form's controls was drawn
  composited, and Windows then painted it whole, with every control in it, for any part of it asked for: each wheel
  step through a list painted the whole table again, 16 to 25 ms a step in the debug build. It is no longer
  composited. A table draws the rows a step uncovered, measures a cell's text once with the context it draws with,
  clips a column once rather than each cell, and copies out of its buffer only what it painted.
- **A table's header scrolls with its rows.** The rows moved at once, and the column titles and the footer were painted
  a moment later, so on a scroll they trailed. All the parts of a table are now moved together.
- **A spreadsheet is shown one whole picture at a time.** Its cells, labels, frozen rows and columns and group strips
  are windows of their own, and each came to the screen by itself: a scroll, a zoom or a column dragged wider was seen
  being drawn. They are painted into one buffer again, on a form and in the editor.
- **A spreadsheet zoomed in or out scrolls lighter.** At any zoom but 100 % each cell drawn made its Windows font anew
  and compared it with the last by its face name, over a third of the scroll. The sheet now makes each font once a zoom.
- **A spreadsheet with empty cells between its texts scrolls lighter.** To tell whether a text runs on over the empty
  cells beside it, its width was measured again each time the cell was drawn. It is now measured once. Nor does each line
  and background drawn any longer ask Windows how far the sheet has been drawn, which nobody read, and the picture of
  the cells is copied to the screen once, not twice.
- **An inner join's ON may filter one of its tables by its own fields.** `INNER JOIN G ON G.Ref = S.Ref AND G.Number =
  G.Number` was refused with "an arithmetic / CASE expression over a JOIN … SELECT * keeps them where they are", in a
  query with neither, while the same term written in WHERE ran. On an inner join the two say the same, and the term
  now takes the WHERE's road; an outer join's ON stays its own.
- **MCP's `metadata_set` no longer empties a catalog's codes.** `metadata_get` says a catalog's `Code` as the type it
  holds, with the attribute's id beside it; sent back through `metadata_set`, that type replaced the attribute whole,
  and the next `app_apply` dropped the column and added it anew, every code empty. A property that holds a metadata
  object of its own is refused now, with the verb that sets it: `metadata_set_type` on that id for its type,
  `metadata_set` on that id for the rest.
- **A value list reads as its items.** `String(list)`, `Message(list)` and a string joined with a list gave the word
  `ValueList` — a label's shelf cell printed it. It is the items' presentations now, in the list's order, by "; "; an
  item with none reads as its value, and an empty list is an empty text (#826).
- **A register's record set is always filled.** `ValueIsFilled` said False of a set holding rows added in code and
  never read, and True once it was cleared: a helper taking "the value or a default" got the default in place of a
  posting's set (#712).
- **The keys of a structure written over several lines are found.** A key list of `New Structure` written over the
  lines of a multi-line string kept the line break and the tabs before a key, and `S.C` read Undefined; every
  whitespace around a key is trimmed now, as spaces were (#706).
- **`GetArea` refuses a name the template does not have**, in either half, the name said: a missing row area answered
  Undefined and the error came later, and a missing column block gave the whole row band, so a form that tried a block
  printed its row twice. A column block alone (`"|Money"`) is an area (#729).
- **A page set without tabs in the browser sits flush.** The tab panel kept its padding, 52px of nothing under each
  such block of one row (#786).
- **A date field that stops holding the time is applied on Firebird.** A field whose date was made a date alone — a
  register resource given a characteristic's type whose date has no time — failed the apply with "conversion error
  from string "0001-01-01 00:00:00"", rows or none: Firebird kept the column's old default through the change and could
  not read it as a date. The column is now given the new type's default in the same statement.
- **A reference handed to a query and selected is the reference.** `SELECT &Article AS Article` — the fixed article
  of a UNION's branch in a report — came back empty, and the row had no name; `CAST(&Article AS …)` was needed. A
  parameter or a `VALUE(…)` that is a reference, an enumeration member or any other object is now answered as it is.
- **A fold over a value cast to a type folds the values cast.** `SUM(CAST(T.Quantity AS Number(15, 2)))` — and MAX,
  MIN, AVG, COUNT, a cast to a string — was sent to the base as `SUM()`, which Firebird refused; over a nested query with
  a UNION ALL the column came back empty in every row. A cast is answered over the row and the fold by the statement,
  so the fold had nothing to send. The value is now cast over the rows one level down, and the fold folds it over
  them, in the selection and in HAVING alike.
- **MAX and MIN of a reference are references.** `MAX(H.Partner)` — a field the same in every record of a group, taken
  without grouping by it — came back Undefined in every group. The least and the greatest are the ones the
  reference's order puts first and last, as an `ORDER BY` by it sorts them: a document by its moment, a catalog by its
  description, then the reference; a reference whose kind has no order of its own is folded by its key. A field that
  holds references of several kinds is folded by the order a sort by it takes - the order its kinds share, a
  document's moment, else its key - and the type comes from the same record as the key (#995); only one reached
  through a walk of several kinds is refused with a sentence. On
  PostgreSQL a base is made with the MIN and MAX of a reference's key, which the engine has not, and those of a guid
  pass over an empty value: they answered nothing in every group.
- **ISNULL of a field of several types compared with a reference compares the reference.**
  `ISNULL(B.Slot, VALUE(Catalog.Staff.EmptyRef)) = VALUE(Catalog.Staff.EmptyRef)` - in WHERE or in a CASE's WHEN -
  compared the field's first stored part with the reference: Firebird refused the statement ("Datatypes are not
  comparable in expression CASE") and SQLite matched no record. It is compared as the field compared with the value
  is, part by part (#996).
- **LIKE over a field of several types compares its string.** `I.Value LIKE &Text` over a characteristic's value
  compared the value's Boolean, and Firebird refused every pattern not in Latin letters. A record whose value is a
  string is compared, one holding a number or a reference does not match; a field whose types hold no string is refused
  with a sentence.
- **A nested query joined to a nested query over a register's slice is read.** `FROM (SELECT …) AS A LEFT JOIN (SELECT
  … FROM InformationRegister.Prices.SliceLast(&Date) AS S) AS T` — the current prices or the current owner joined to a
  list — was refused with "Table unknown Q_SUB0": the left query was read on its own without the declaration its name
  stood for. It is now read with it.
- **REFS through a reference of several kinds is answered.** `WHERE T.Doc.Contract REFS Catalog.Contracts`, with `Doc`
  an invoice or a receipt, failed as an unknown exception; each kind's field is now asked its own type.
- **A field of a reference of several kinds is grouped and filtered by over a JOIN.** `GROUP BY O.Doc.Number`, `WHERE
  O.Doc.Number = "A-1"` and `O.Doc.Ref REFS Document.Invoice` in a query that joins another table were refused as "must
  be a single-target reference", while the same walk was selected; they are read as over the one table.
- **A join's condition walks through a reference.** `LEFT JOIN Document.Sale AS Other ON A.Ref.Number = Other.Number`
  — a join on a field of the document a row refers to — was refused, as an ON reads only the tables' own fields. The
  table it walks from is now read one level down with the field it walks to, and the join compares that.
- **A parameter standing as a condition says what it lacks.** `WHERE &OnlyActive` with no value given was refused as
  "unsupported WHERE expression"; it now says the parameter stands as a condition and is not set, or which type it
  holds instead of True or False.
- **A join holding joins of its own is read.** `A INNER JOIN B LEFT JOIN C ON B.Ref = C.Item ON A.Item = B.Ref` — the
  standard's joined table on the right of a join, as queries carried over from other systems write it — was a syntax
  error at the second JOIN. It reads as the row of joins it means: under an INNER join whose ON reads no nested table
  but the first, and under a LEFT join whose nested joins are LEFT and each compare a field of a table before them.
  Any other nesting is refused with the form that says it, a nested query.
- **A union of turnovers by recorder adds up its second branch.** `SELECT T.Recorder, T.QuantityExpense … Turnovers(, ,
  Recorder) UNION ALL SELECT T.Recorder, T.QuantityReceipt …` gave Null in every resource of the second branch, and a
  branch over the register itself was refused as one column more than the first; `IN (SELECT S.Recorder … Turnovers(,
  , Recorder))` was refused as a select of two columns. The period a select of the recorder carried along for a query
  over it now goes only where it is read by name.
- **A heading of TOTALS holds what its key fixes.** `SELECT R.Recorder AS Recorder, R.Recorder.Date AS DocDate … TOTALS
  SUM(S) BY Recorder` held NULL in `DocDate` on the document's heading, so a report that recalculates a document's
  amounts there, from its date and its currency, skipped every document. A field that walks on from a level's key holds
  its value in the level's heading and in every heading under it; a field that walks from no key stays NULL there.
- **A query without TOTALS unloads by groups with its values.** `Execute().Unload(QueryResultIteration.ByGroups)` gave
  a tree with a row per record and every field of it empty, and `Select(ByGroups)` read the same nothing: with no totals
  there is nothing to group, and the walk now reads the records as `Unload()` does — a flat tree, a row per record.
- **A table handed to a query is let go with the query.** `FROM &Goods` kept the last table bound under each name for as
  long as the thread lived: the table stayed in memory after its query, and a web server being stopped let its
  references go after the application was gone and crashed. The query that reads the table now holds it, and nothing
  else.
- **A register record read and written again is kept.** Saving a record opened in its form, or writing again a record
  manager that read one, removed the record and stored nothing, without an error: the old row's delete emptied the very
  set that held the record's line. The old row now goes out within the write, and the record stays with what it holds.
- **A spreadsheet document scrolls without making a cell's look over and over.** A paint asks for a cell's look for its
  size, its text and its borders, and for the cells beside it, and the sheet made it afresh each time — with a new
  Windows font, then compared with the last by its face name. The borders were drawn up to three times a paint: each
  cell's own, and again as the neighbour of the cell to its right and of the one below. Now a sheet makes each of its
  fonts once, a paint makes each cell's look once, and a border is drawn again only for a neighbour the paint did not
  draw.
- **A person without the right to the studio is told so.** The studio checked the right as its application came up
  and, refused, swallowed its own refusal: the login answered only that the start was refused, and the studio closed
  without a word. Now the refusal reaches the login window's answer: "Could not log in: Not enough access rights for
  this user!".
- **A slice of an information register subordinate to a recorder carries the whole record.** `SliceLast` and
  `SliceFirst` read the period, the dimensions and the resources only: the recorder, the line number and the register's
  own attributes came back empty, and the engine raised on each of them for every row. On an engine without window
  functions the resources were lost as well.
- **Asking an assistant's `metadata_accepts` twice under a register no longer closes the studio.** The sample it builds
  stood among the register's columns after it was taken out, and the next question read it.
- **A script's failure in a module already gone is said, not fatal.** When an object's module failed and the object was
  released on the way out, the report read the failing line from the released module and the server fell. A running
  module holds its code now, and so does the failure until it is said.
- **A new object whose `Filling` writes a field opens beside a choice link.** Reading a field's links in a running
  application checked them against a new object of the same kind, whose `Filling` wrote the field again, until the
  stack ran out. Links are checked against their neighbours where the application is edited.
- **A workbook saved under a comma-separating language opens with its widths.** The columns' widths went into the
  file with the system language's decimal separator (`10,00`), which neither a spreadsheet program nor ours reads -
  every workbook saved from a Russian or Ukrainian desktop came back with its default widths. A point now, whatever
  the language.
- **A field's and a column's own choice form opens.** *Choice form* on an input field or a table column was kept and
  written, but the type's default form opened instead: the form was looked up among the application's top-level
  objects, where a form never stands. It opens now, before the bound attribute's.
- **MCP: `choice_preview` fills a neighbour in the row.** On a tabular section's column, or on a register's field kept
  in a record set, a neighbour standing in the same row was refused even of its own type (`'Kind' did not take …`): in
  the studio a row's cell took no write and read its column's empty value, a rule kept for the studio's shape of a
  row, which has no data. A row added in the studio is read and written as a row now; the shape answers as before.
- **A register's field added in the studio is seen by its record.** The studio asks a register's questions of one
  record set it keeps for the register, and that set knew its fields as they stood when it was made: a dimension or a
  resource added since was neither listed among the neighbours a link may name nor read, so `choice_preview` on it
  gave no parameters at all, and every record asked about left one more line in it. The set starts as its register
  stands each time it is made anew - its fields read again, no lines kept.
- **Single-user mode refused in time is not kept by the one that asked.** When the session registry took longer
  than five seconds to answer - as it does while it makes sure a program closed a moment ago is really gone - the
  apply was refused, and the registry then granted the mode anyway, to nobody waiting. The studio kept it until it
  closed: every later login, an assistant's `client_call` among them, was refused with "single-user mode is held by
  another session (user '')" while the studio was alone in the base. A grant that comes after the wait is given back.
- **A read made for a user is read under that user's rights.** A list's next page and a report composed over MCP
  are read on a connection of their own, and that read had no user: no user under no role is full access, so an
  assistant's `compose_run` saw every row, past the rights and the role's row restriction alike. It now answers the
  user of the session it reads for.
- **A register's readings are read under the register's rights.** `Balance`, `Turnovers`, `BalanceAndTurnovers`, a
  slice, an accounting register's totals and a calculation register's readings were asked for no right and passed by
  every role's row restriction: a role refused the register read its balance whole. Each is now read under its
  register's `Read` right and restriction - `Source.Type` is the register's record key - and a restriction on a
  field the reading does not carry (a recorder, a line) refuses it.
- **A method of an HTTP service created and then named is answered by the function of its name.** Created over MCP
  with a name, it kept the handler of the name it was born with (`EchoHTTPServiceMethod1`); renamed while its handler
  is still the one made from its name, the handler follows.
- **`app_apply` and `database_diff` say what an apply removes and what a module or a right changes.** An object
  deleted in the application was listed as changed, or not at all (a role); it is `removed`. A change of a module's
  text alone, or of an object's rights alone, counted no change; it counts its module, or its object.
- **A web server or an application server takes an application another process published.** Published from the
  studio, a file base's new application reached the web server on the same base only when it was started again. Every
  process now hears a publication as the next one comes in, or within a few seconds, and reads it once — the first
  login after it waits for the read: whoever is working stays in the application they came in with, whoever comes in
  after works in the published one. Scheduled jobs and the debugger go on.
- **The studio draws its frame in one pass (#682).** Each row of a context menu in the application tree copied the
  whole frame drawn so far, so a frame cost the square of the application: about half a second at 900 metadata
  objects, paid on every click in the studio and on every call of an assistant through MCP - each call waited for the
  frame the call before had asked for, and a form of a few hundred controls rebuilt through MCP took from forty
  minutes to hours. A row is written where it lies now, as are the rows of the property inspector's lists and of the
  role, interface, option and shared attribute editors, which were written the same way.
- **A picture read from a file, or an application's, goes at its own size.** The server made a file's picture and an
  application's anew at an icon's 16 x 16 before it was drawn or sent: a control's picture given as
  `New StoragePicture(file)` reached the client shrunk, and `PictureApplicationLib.Seal` put into a sheet printed as a
  blur of an icon. Each is its bytes as they are now; a window draws it at the size it shows it, an icon's place - a
  menu, a bar, a tab - at 16.
- **A script aligns and turns a sheet's text.** `Area(…).AlignHorizontal = SpreadsheetHorizontalAlignment.Center`,
  `AlignVertical` and `TextOrient` were refused: the cell took none of the enumerations' own members. They read and
  write as the rest of a cell does.
- **A table bound to what is no table shows nothing.** A table whose binding led to something else - an object, a
  string - took it for its table and called it as one, and the designer closed when it read such a form. It takes what
  its binding gives only if it is a table now, as it takes any value; anything else leaves it empty (#787).
- **A command pressed in a list runs on the row the list stands on.** A command whose Parameter type is a reference
  got its `CommandParameter` from an object form, the object's reference, but from a list form nothing. It runs on
  what the place it is pressed in stands on now: in a table's command bar that table's current row - its reference,
  the value Select would return - however many tables the form holds; in the form's bar or on a button the form's
  object, or a list form's list's current row. With no row it is not run at all - pressed, it does nothing, where its
  handler was handed Undefined. Nor does it take the value of whichever field of the form holds its type any more: a
  command typed for another catalog is not run there (#795). The designer offers such a command where it gets its
  parameter: on a form of its object's type, and on any form with a table whose rows are of its type - no longer on a
  form that only has a field of that type.
- **A failure a script's Try takes is not reported.** A function without a Try of its own reported its failure at
  once - a dialog in the desktop client, Error and a line in the messages in the browser - and only then passed it to
  the caller whose Try took it: the script went on as written, behind a failure shown to the person. A failure is
  reported now as it leaves the run, from where it happened, and not at all when a Try on the way takes it (#794).
  What `ErrorDescription()` answers in the Try is the failure's own text, as for one raised in the Try itself: the
  module and the line it was reported at no longer come in front of it. Any failure is reported so, with the module
  and the line the script met it at, whatever refused - the script's own code, or a refusal from below it (rights, a
  lock, a query, a read that could not go on, a write a handler cancelled, a base that is not open).
- **A bold caption is bold in the desktop client too.** A control's font that names a weight, a style or underlining
  but no size of its own - "the same, but bold" - was dropped whole by the desktop client, and the control took its
  parent's font. Such a font is a font now, its size the usual one: a control takes what the text names with its
  parent's size, as the browser client does; a cell of a spreadsheet, in the screen, the PDF and the other formats, the
  sheet's size. The inspector and a script keep it - written back, it was emptied. A size of -1 in the text reads as
  none.
- **The login speaks the base's language.** The browser's login and the thin client's login window spoke the browser's
  or the machine's language, then the base's once the person was in. The base names its language before the login now:
  `connect` answers `Locale` beside the names.
- **A login is a ticket used once, and a person at the login window is no longer cut off.** A client connects first -
  its session made, nobody's yet, and the names the login window offers read in it - and a person is let into it once:
  a login refused ends the client and its session, the next try connects again, and a client nobody logs into goes
  after ten minutes. An application server closed a connection that had not logged in within fifteen seconds, so a
  person still typing at the thin client's login window was cut off; a connected client keeps it now. Over the client
  protocol (version 11) `connect` takes `users`' place and `login` names the `Client` it made; see
  [client-protocol.md](../public/client-protocol.md).
- **A file base made on Windows reads its strings on Linux and macOS.** A base keeps its strings' Unicode order under the
  ICU that registered it - 63.1, the one Firebird carries on Windows - and Firebird refuses that order under another.
  The Linux package's Firebird carried none and took the system's, the macOS one carried 71.1, so there every query
  over a string of such a base failed with "COLLATION UNICODE for CHARACTER SET UTF8 is not installed". Both carry ICU
  63.1 in `_fb/lib` now, and a base made on any of the three reads on the others. A base made on a Mac before this
  registered 71.1 and is refused now: make it anew. The nightly refuses an example base its own Firebird does not read
  the strings of.
- **The browser says why a start failed, rather than asking for a name.** A login refused for anything but the name
  and the password opened the login window with the refusal in small print under the password - a base that could not
  start read as a wrong password. It is said in the window's place now, as the thin client says it at its start, and
  a login window asks only for a name or a password refused. And the server says what refused it: a resume token
  the base would not store answered 409 "the token could not be stored" - a refusal to try again - whatever the base
  had said; the base's own words come back now, and only a row held by another write asks to try again.
- **A client of another build is told so, never asked for a password.** One refusal number, 401, meant both "wrong
  name or password" and "no session", and a connection closed under a call is "no session": a client newer than its
  server - the server closing the socket on the call it did not know - showed the login window after every try, and so
  did a base whose users could not be read. 401 is the name or the password alone now; no session is 410. A person's
  login has three answers: let in, the name or the password (the login window asks again), and anything else in words
  (500), which the thin client and the browser say as one thing - "Could not log in:" and why. A client and its server
  compare the platform's version with its build at `connect`, and another build is refused there, both versions said;
  a client below protocol 11 is refused with both protocol versions, and a server that does not take `connect` is said
  to be of another build. See [client-protocol.md](../public/client-protocol.md).
- **A Firebird without the kit's ICU opens a base as before, and says so; one older than 5 is refused.** A Firebird
  that lacks the ICU a base registered its Unicode order under refused every statement comparing a string, and nobody
  could sign in (#790). The base is asked that order once it is opened; where it is not read, strings are compared in
  the base's own order, as before the kit carried ICU, and the journal says what is missing. A Firebird server older
  than 5 is refused at the open with its version. A login whose user could not be read says the base's words in the
  audit (`reason=user_list_unreadable`) rather than `reason=unknown`, and the session sweep says a refusal it used to
  swallow.
- **References sort as they read.** A table, a tabular section or an array sorted by a reference column came out in
  an order nobody chose - the references' guids. Catalogs come first now, then the charts, then documents, and
  enumerations last; within one kind a catalog orders by its description (or its code, where it is presented by it),
  a document by its moment and an enumeration by its own order.
- **A list keeps its current row through a new setting.** A grouping, a sort or a filter changed - in the settings
  window, from a table of the setting or by a script - the list reads from the top and stands on the row it stood on,
  opening the groups it lies in; a row the new filter takes out leaves the list standing on its first row, not on an
  empty group. A register's list too: its row was looked for by its record key, which names the recorder's whole set,
  and a register list regrouped stood on its first group, then, the grouping taken off, on no row at all. A group
  heading stood on when its grouping goes leaves the list on its first row. A cell edited, a row moved or a line of a
  setting ticked keeps the reader in the group they are in.
- **A check box in a tree's Hierarchical view takes the click**, and an editor opens over its own cell, not over the
  expander's slot.
- **The property grid's «…» button stands inside its row**, not a pixel over the grid's lines.
- **A nested query is read under its reader's rights.** A query declared inside another - `FROM (SELECT …) AS x`, and
  the source of every report a data composer builds - was written into the statement without the user's access
  policy: a role's row filter did not apply inside it, and a table the user may not read was read. It is folded in
  where the query is declared now; with `SELECT ALLOWED` such a table reads as no rows.
- **`SELECT ALLOWED` covers the queries nested in it.** Each nested query read its own word, so
  `SELECT ALLOWED … WHERE x IN (SELECT … FROM T)`, with `T` closed to the user, was refused whole, and so was a
  `FROM (SELECT …)` over it. Said once, the word now holds for every query inside.
- **A user name is one account, in whatever case it is typed.** `Admin`, `admin` and ` ADMIN ` sign in the same
  account, kept as it was named; a second account of a name already held is refused - *A user named "Admin" already
  exists* - and so is a name of only spaces. A second `admin` beside `Admin` was another account, and a login by that
  name took whichever the base read first.
- **A new password, or a deleted account, ends the account's sessions.** Set in the designer's user list, it ends
  every session signed in under the account's name - on the desktop, in the browser, in every process of the base -
  as *Active users* ends one; the administrator's own stays, and so does a job started under the name. A session
  went on with the old password, or with no account, until its person left.
- **The user list keeps somebody to administer the base.** Deleting the last account with a role that gives both
  administration rights is refused while other accounts stay - *After the removal, no user would keep a role with
  admin rights* - as saving one without it already was. It went, and nobody left could change the users. The last
  account of all may still go: a base with none opens to anyone.
- **A list leaves the group it stood in when its settings change.** A grouping taken off in *List settings*, or
  settings restored, left the list inside the group it had been entered: the flat rows under the old group's line,
  and a step into a folder answered "The folder is no longer in the list". The list goes back to its top, on the
  desktop and in the browser.
- **A control's binding read over one it holds replaces it.** The path was appended to the one already there - a
  field bound to `Text`, given `Text` again as a node (the property inspector, MCP), was bound to `Text.Text`, a path
  nothing writes through.
- **A shared attribute stays on its objects when the application is opened again.** After a load its copy in an
  object was read as deleted, so it was never bound to its declaration: the object had no such field, a query refused
  the name, and the next apply in the designer dropped the column with its data.
- **An external data tool's or report's reference attribute takes choice parameters.** Over a reference to the
  application's catalog or document its *Choice parameters* said "This field refers to nothing": the external looked
  the type up in itself only, and now asks its application as well.
- **MCP: an argument that arrived as bytes is named so in a refusal.** A text written `"base64:<...>"` is read as
  bytes, and a tool that takes a plain text refused it without saying what it got.
- **A choice form opened on a value in a folder stands on it.** In the thin client and the browser the list opened
  at its top with the folders closed and no row current: the row was looked for at the top. The tree now opens the
  folders the value lies in, and the hierarchical view enters its folder, as the desktop client did.
- **The thin client lets go of a table's rows.** Every row a table read stayed in memory until the client closed.
- **The completion after a shared module's name offers that module.** In a document's object module `Common.` listed
  the record set's registers: a name was looked up by its cell number in every module up the chain, and the nearest
  one holding that number answered. It is now looked up in the one module the compiler resolved it in.
- **A value chosen into a table's cell stays.** In the thin client a flag picked *True* from the cell's list came back
  *False*: the cell's editor kept the text it opened with and sent it back when it closed. The value the server writes
  into the cell - a choice, a clear - now goes into its open editor. A flag typed as anything but *True* or *False* is
  refused; it was read as *False*.
- **A catalog folder is written on Firebird.** Every folder was refused: *Incorrect values within SQLDA structure -
  empty pointer to data*. A folder's deletion mark was left empty, and the driver sent an empty value without
  saying it may be empty.
- **`||` works in CES.** Its second bar was read as the start of a continued string: *Constant string expected*.
- **A manager's `GetForm` opens the object's own form.** `Reports.Sales.GetForm()` opened an empty tab with no
  title: every manager made its `GetForm` through one generic road, without the object behind it, so the default
  form was never asked and a form laid out by the platform had nothing to lay out. Each now goes through its own
  door — the object form of a catalog, a document, a report, a data tool; the list of a register or an enumeration;
  an information register's record.
- **Two temporary tables join in one statement.** `SELECT … FROM A LEFT JOIN B ON …`, both made by `INTO` earlier in
  the package, was refused: *'' could not be copied into a base in memory*. The second table is read as a second
  reading of its own (the tables number their columns alike), and its rows came back under the first one's numbers,
  so the copy found none of its columns - and a plain condition on it was dropped as naming a column it does not have.
- **A query's `select` of one expression answers with the values, as in C#.** `from x in nums select x` answered a
  table, so `foreach (v in q) Message(v)` printed `ValueTableRow` for every number, and `select x * x` read back as
  `v.Field1`. Only `select { Name = … }` and `group` name columns and answer a table now; `select x`, `select p.Name`,
  `select x * x` and a query with no `select` answer an Array of the values, or a table of their properties when they
  are rows or objects (`from r in t select r` reads `e.Revenue` as before). `ToValueTable` still makes its `Value`
  column when asked.
- **A field the query constructor names is `Field1` in every language.** The name it gives a field with no natural
  one went through the interface's translation, so a Russian or Ukrainian studio wrote `AS Поле1` into the query
  text. It is an identifier of the query, not a caption.
- **An aggregate over a table's rows names its column.** Over a value table, `t.Sum()` added the rows themselves and
  answered `TableRow`. Rows are now aggregated by the column the call
  names - `q.Sum("Amount")`, as `Min`, `Max` and `Average` - or by a selector, `Sum(r => r.Amount)`; with neither, and
  over a column that is not added up (an item, a text), the call is refused and says why.
- **`skip` and `take` after `orderby` cut the order.** `from s in Stock orderby s.Quantity descending take 3` kept
  the first three rows read and then ordered them, so the answer was three rows from the middle. Modules are compiled
  again on first run (the bytecode format moved to 39).
- **The compiler says which word it expected.** Where a name was missing it said *Constant boolean expected*.
- **The compiler names what was meant.** A word of the language used as a name - `in = 5`, a parameter `from` - is
  refused as such; it was *Identifier expected*, or *Unexpected program code termination* two lines on. A loop
  written `for (i = 0; i < n; i++)` is told that a for counts with `To`. A call of a function that is not there names
  the global functions spelled similar to it: *StrFind - a global function with a similar name: Find*.
- **A committing run that caught a refused write names that write.** Its commit was refused with *rolled back at an
  inner level* and nothing more; the refusal it caught is now part of the sentence.
- **A register's Period says what it wants.** A record a document writes keeps its moment in every register, with
  periodicity or without, and the refusal of an empty one now says so: usually the document's Date.
- **A member a value does not have is refused naming the value's type**, and the members it has spelled similar to the
  one asked for: *'Amout' is not a member of Structure - a member with a similar name: Amount*. It was *Aggregate
  object field not found 'Amout'*, which said neither.
- **A lock refusal says what is locked, who holds it and since when**, and what frees it: *Goods receipt is open for
  editing by Application Workspace on OFFICE-7 since 19.11.2026 18:40:12. It is free when it is closed there or that
  session ends.* It named the object by an internal identifier, and a holder without a user as *another session*.
- **`code_run` says how a run answers** when its statements end in `Return`: the compiler refuses a `Return` outside a
  procedure, and the run's answer is what it assigns to `Result`.
- **Declaring one more line on a predefined item that already has lines in the base is applied.** The update stopped
  on *Field 'Row_RRRef' not found in the resultset*: the check that a declared line lands only where nothing stands
  counted the base's lines per item without reading which item they were.
- **What `Correspondence` chooses is said where it is chosen.** On, the continental books: a posting is a pair. Off,
  the Anglo-Saxon general ledger: an entry is lines, one account and one side each, balancing per recorder. Both are
  double entry; the description called the second one a special case.
- **An object is no longer reported as reordered after the database is updated.** `database_diff` kept listing it
  while the update had nothing left to do. The order compared is the author's: children of one kind among
  themselves, the built-in fields left out.
- **A template put into a document that names no language reads in your language.** `Put` and `Join` laid a
  template's captions down in the language written first for every user unless a script had set the document's
  `LanguageCode`; a document without one now takes the session's (#680). And an area taken from a template carries
  the template's `LanguageCode`, as the help always said: it was left behind, and setting it on the template changed
  nothing.
- **A tab shows `*` as soon as an assistant changes what it holds**, and drops it when the assistant saves. The
  mark came only with the next thing you did in the designer, so a saved external report could still show `*`.
- **A sequence with no dimensions moves its border.** Posting a document registered in it was refused: "an upsert
  into '…_Borders' names no key columns". Its one border is one row, replaced as the documents are posted.
- **Deleting a register no longer leaves its tables behind in the list of sources.** An accounting register with
  correspondence, or an accumulation register with balances, deleted and applied, kept `.DrCrTurnovers` (or
  `.Balance` and `.BalanceAndTurnovers`) in the query constructor's list; the next time the list was read, the
  designer closed.
- **One palette for every window.** Dialogs and panels are the theme's light surface, controls its powder; windows
  that set colours of their own (user lists, authorization, the designer's panels and lists, the code editor's
  margin) take the theme's instead, and no longer stand out.
- **The property inspector, the date and time pickers and the calendar are drawn by the theme**, as the other
  controls are: their colours, borders, expanders and check boxes, and a drop-down placed where it fits on the
  screen.
- **Ctrl+V, Ctrl+C, Ctrl+X and Ctrl+A in a field go to the field.** In the Watch window's name field the paste went
  to the module open beside it.
- **A spreadsheet with a row or column area keeps its scroll bars.** The cells were laid over them. The lines
  between the outline, the area and the labels are drawn, and a report with frozen rows keeps adding rows as it is
  scrolled down.
- **A tree's expander sits in its slot**, not on the edge of the cell.
- **In the type dialog a click on a type's name selects it; the box checks it.** A type could not be looked at — what
  it holds, its length — without being checked. The dialog is never narrower than the length, precision or date row,
  and a disabled drop-down no longer opens.
- **A field's caret stays in the field once the messages have opened.** The messages pane, opening as the first
  message came, gave the focus to its tabs while its editor was taking it; the editor went on believing it held the
  focus and moved the caret of whatever field was being typed in onto its own place — under the field's title.
- **A field reached by Tab has its text selected, and so has the value a rename dialog offers**, as in any Windows
  field: typing replaces it, an arrow keeps it. The caret stood at the start.
- **An event handler typed in the thin designer's inspector is kept.** The procedure was written into the module,
  but the event — a form command's Action, a control's event — went to the server with its old, empty handler ahead
  of the new one, and the server kept the empty one.
- **An accumulation register's `Balance` takes the dimensions and the resources** as its third and fourth
  arguments, comma lists: `Balance(, Filter, "", "Quantity")` is one line with the whole balance. A name that
  is not the register's refuses, naming it. It took two arguments and refused a third (#409).
- **A grouped query sorts by a field of a key of several reference types.** `GROUP BY T.Doc ORDER BY T.Doc.Date`, where
  `Doc` may hold one of several document types, came back in whatever order the server liked: a sort that walked on
  from a group key was not grouped by, and the statement dropped it without a word. The walk is now a key of the
  statement as well — the groups stay the same, since the key fixes everything it walks into (#410).
- **A field of a reference of several types is sorted by and aggregated in a grouped query.** With `Doc` holding one
  of several document types, `GROUP BY T.Doc.Date ORDER BY T.Doc.Date` and `MAX(T.Doc.Date)` were refused with "a
  dot-walk GROUP BY / aggregate path did not resolve its reference join", while the same field selected, or folded
  over a subquery that selected it, was read (#696).
- **A walk through a field that holds a date, a number or a text beside its references reaches the row.** An
  accounting register's account dimension is such a field: `AccountDimension1.Description` over `Turnovers` failed on
  the server with "conversion error from string", and on SQLite every value came back empty. The walk joined the
  referenced table on the field's first value, the date, instead of the reference (#904).
- **A grouped walk through a reference of several kinds can be sorted by.** `GROUP BY T.Recorder.Number ORDER BY N`
  over a register recorded by several document types was refused on the server: "Invalid expression in the ORDER BY
  clause".
- **A tabular section's `Ref` selected under a name is the document.** `D.Ref IN (SELECT L.Ref FROM <section> …)`
  matched nothing, a nested query gave it empty, and beside a JOIN it came back as its bytes spelled as text.
- **A thin designer in an application server gets single-user mode.** The server's own login counted as another
  session, so an apply was refused with "other sessions are connected" when nobody else was. A job
  running at that moment still refuses, and now says so: it ends by itself, and the request can be made again.
- **An apply that changes the structure asks for single-user mode before it starts**, not at its
  first table change tens of seconds in. With another session connected the apply is refused at once, and nobody
  can come in while it runs. An apply of modules and forms only still asks nothing (#404). Deleting
  an object the base holds counts as a change of structure from the start too: before the application was
  written, the deleted object's table was still counted.
- **A document's number and an attribute are not narrowed, as a catalog's code is not.** A number made shorter -
  bound to the numerator of a shorter number (#661) - and an attribute of a catalog or a document, its own or a
  tabular section's, given a shorter string or fewer whole or fractional digits (`Number(10,0)` to `Number(10,2)`)
  reached the base as an in-place type change, which Firebird refuses, and the apply failed on a physical column
  name. They are refused before the apply now, naming the object, the section and the field (#414).
- **A tabular section and a document's `RegisterRecords` keep their object while they are held.**
  `Ref.GetObject().Goods.Add()` crashed: the object was gone once `.Goods` was read. A function can now return
  `Obj.Goods` or `Obj.RegisterRecords` of an object of its own, and the caller can use it (#645).
- **Typing a number code finds the item wherever it stands.** A catalog whose code is a number was searched among
  its first hundred items only; `12` now finds 12, 120 to 129, 1200 to 1299 and so on, through the code's index.
- **Typing into a reference field reads the found items once.** They were read a second time for their names, and
  each name was built anew at every comparison of the sort; the same 400 typed inputs now cost the studio less than
  half the work.
- **`T.*` selects every field of one source, in its order.** `SELECT Items.* FROM Items INNER JOIN Catalog.Goods AS
  Goods ON …` keeps one side of a join, a temporary table's fields included; it was a syntax error (#707).
- **A Boolean parameter or constant is a condition on its own.** `WHERE &UseFilter OR T.Item = &Item` and `WHERE
  TRUE` were refused (#691).
- **`(a, b) IN (SELECT …)` reads a temporary table and narrows a virtual table.** It was answered on the server over
  one plain table only, and refused anywhere else (#692).
- **A catalog's `Select(Parent, Owner, Filter)` and a document's `Select(From, To, Filter)` narrow what they
  select.** The arguments were taken and dropped, and every item came back; `Select(, Owner)`, the first argument left
  out, closed the application (#698).
- **An accounting register's balance by account dimension kinds shows the dimension.** `Balance(moment, account,
  kinds)` came back with the dimension empty and the rows of every value of the kind folded into one; it now gives a
  row per value (#705).
- **An accounting register's balance has no row for a key that nets to zero.** A key debited and credited by the same
  amount came back as a row of zeros, and code that walks the balance booked an entry of 0 for it (#711).
- **`Execute()` of a package returns its last result.** `SELECT … INTO Temp; SELECT … FROM Temp` answered with the
  number of rows put into `Temp`; it now answers with the rows of the second statement. A `DROP` has no result, so a
  package that ends by dropping its tables answers with the statement before. `ExecuteBatch()` still returns every
  result by position (#694).
- **A query's selection has `Count()`.** `Selection.Count()` answered "Value is not iterable"; it now returns the
  number of rows the walk would give, and the walk stays where it is. A plain selection reads its rows into memory on
  the first `Count()`; a grouped one already holds them (#690).
- **`DISTINCT` over a grouped query keeps its values.** `SELECT DISTINCT G.Ref, SUM(a) + SUM(b) AS Q … GROUP BY G.Ref`
  returned the right number of rows with every field empty and `Q` zero. The same held for an `ORDER BY` or a
  `GROUP BY` over an output the server cannot compute, such as `PRESENTATION(x)` (#693).
- **A nested selection of a tabular section is refused in words.** `SELECT T.Section.(LineNumber, Item) FROM …` said
  "expected a name after '.'"; it now says the construct is not supported and that the section is read as a source of
  its own, joined by `Ref` (#292).
- **`TOP n … INTO T … ORDER BY` is accepted.** The order picks the rows that go into the table. Without `TOP` it is
  still refused (#739).
- **`T.Item.Presentation` in a query is `PRESENTATION(T.Item)`**, in the selection, a condition and a sort. It said
  "unknown attribute 'Presentation'" (#743).
- **A `CASE` branch may be a condition**, and a `CASE` may stand as one: `WHERE CASE WHEN &C = … THEN TRUE ELSE
  T.Company = &C END` said "expected END" (#740).
- **A negative number is a comparison value**, and so is arithmetic over constants: `WHERE T.Quantity > -1` said
  "expected a literal or a parameter as the comparison value".
- **A `TOTALS` figure may be a `CASE` over aggregates**, so a ratio can guard a zero denominator:
  `TOTALS CASE WHEN SUM(a) = 0 THEN 0 ELSE SUM(b) / SUM(a) END AS X` said "expected a column" (#736).
- **`CAST(x AS Document.Y).Field` reads the document's field** when another source of the query has a field of that
  name. It was "ambiguous" (#734).
- **Over a `JOIN`**, a `CASE` comparing `ISNULL(…)` is no longer refused (#750), a reference walk inside a `CASE` on
  the joined side no longer fails with "Column unknown" (#742), and a walk through a reference of several types reads
  what it reads without the join (#733).
- **A `CASE` whose branches give values of different types holds each as it is**: `CASE WHEN … THEN "no folder" ELSE
  G.Parent END` reads the string as the string and the reference as the reference, selected and grouped by. The
  reference came back as the bytes of its key (#750).
- **A grouped query sorted by a walk from a grouped key** runs beside a key computed through a walk. It was refused
  with a name the author never wrote, `q_carried2` (#741).
- **`TOTALS BY <a catalog's reference> HIERARCHY` runs**, `HIERARCHYONLY` too. It failed with "Column unknown" (#744).
- **A union's column that the first branch leaves `NULL` takes the type of the branch that fills it.** A report
  grouped by it put every row into one empty group (#738).
- **A report's figures are headed by their own fields.** A figure column took the title and the drill-down path of
  another resource when a resource declared before it was not selected (#732). A named figure takes the title set on
  it, and a figure named like a field of the query shows the figure on headings and the field on detail rows (#737).
- **A report with no structure over a query with its own `TOTALS` shows the query's tree**: a heading per key it
  totals by and the records under them, as `compose_run` with `query` answers. It showed the grand total alone.
- **A list grouped by a field with its hierarchy, read anew on one of the value's folders, shows the folder under the
  heading above it.** The folder came back at the top, its heading gone.
- **A sort or a filter keeps the folder a list is in and its current row.** The list went back to the top, and its row
  came back without the folders it lies in. Only another grouping, a flat list or a search leaves the folder.
- **A list switched between a tree, a hierarchical view and a flat list keeps its current row.** The row lost its place,
  and the next command put the cursor on a copy of it; a row inside the folders of a grouping by hierarchy was not found
  at all.
- **Output list names a column by its header**, the field's synonym, not by the field's name.
- **A document list grouped by *Point in time* shows its rows.** It showed nothing, and the server said
  "Invalid field type".
- **An accumulation register's turnovers, and balance and turnovers, by `Recorder` or `Record` leave out the lines
  that are not active.** They counted them, as no other reading of the register does.
- **The lock sweep does not wait for a key somebody is taking.** A client starting while the designer swept the lock
  keys held the sweep behind its module compile, and the sweep gave up the rest of the keys with "update conflicts
  with concurrent update". A key held at that moment is left for the next pass, and the others are swept.
- **On Firebird, a statement that fails with no transaction open says what Firebird said.** A duplicate in a
  unique index, for example, was refused with an empty description and a code of 0. And when one of several
  statements run together failed before the last one, the transaction they ran in was left open.
- **A column whose choice parameters take a value from a header field is emptied in every row when that field
  changes.** A contract column filtered by the header's counterparty kept its contracts when the counterparty
  changed, in a form and from a module alike; a row marked *Keep* still keeps its value.
- **A field on an item's form can be chosen among what belongs to that item.** The *Choice parameters* of a form's field
  offer the reference of the object the form edits, `Object.Ref`, beside its other fields: a company's default account
  is picked among the accounts of that company. A company not written yet has none, and the list is empty. The same row
  on the attribute itself already took `Ref` (#877).
- **Text typed into a field finds no more than its choice form shows.** The choice parameters — the attribute's
  and the field's own — narrowed the choice form but not the search by typed text or the quick choice, so a
  contract of another counterparty could be typed in.
- **`ChoiceDataGetProcessing` is told what the field narrows the choice by.** `Parameters.Filter` holds the field's
  choice parameters, so a procedure that fills the list itself offers only what the field admits. It was told the
  typed text alone.
- **The designer's choice parameter links dialog shows the parameter picked in a row, and the form wizard opens with a
  kind checked.** A drop-down list showed its first item without choosing it, and a group of radio buttons came up
  with none on.
- **MCP: `form_set` of `ChoiceParameterLinks` refuses a row the designer's dialog would not offer**, and names the
  parameters it would.

- **`Events.<Name>` gives back a function written into it.** It answered Undefined, though the handler ran:
  only a procedure's name was looked at.
- **`ThisForm.<attribute> = value` writes into the attribute.** It overwrote the attribute's own entry,
  and the attribute kept its old value.
- **A form's attribute is its member through the dot when the form has a module.** `ThisForm.Debt` in the form's
  module, and `Form.Debt` in a module the form is handed to, said `Debt` was not a member of the form; they read and
  write the attribute now, the cell the module's bare `Debt` is. A procedure of the module's own that is not public no
  longer hides the form's method of its name from the dot either: `Form.IsShown()` is the form's.
- **A scheduled job switched off stays off.** Its `Active = False` was written to the base and read back
  as on, so the job came back on its schedule at the next start.
- **A breakpoint in an external data tool's or report's module stops the run in the designer.** It was
  refused as a line the running application does not have.
- **Breakpoints moved by an edit are all kept when the module is saved.** Of two breakpoints moved by
  lines inserted above them, the base kept one.
- **Save in a module of an external data tool or report writes its file.** It saved nothing to the
  file. The module is checked first, as an application's module is.

- **A module nobody has compiled yet is compiled once.** Sessions entering a base together, with the
  bytecode cache empty, each compiled the same modules. The first now holds a lock in the database,
  the others wait and read what it saved; if it fails, the next one compiles.

- **Sessions logging in together no longer bring the web server down.** Each visitor rewrote the MCP
  server's settings as if it owned the process.

- **A reference's quick choice drops under the field again**, in the thin client and in the browser, where it
  came up as a window of its own. The same goes for the list offered for text typed into a field. A choice closed
  without one picked no longer picks the first item, such as «Select data type».

- **The process has a memory limit.** `MemoryLimit` in `backend.conf`, in megabytes; 0 is none but the
  operating system's. At 80% no new client or window is let in, at 90% nothing is done but closing a
  window and logging out, and the person is told the server is full. On Windows the system refuses
  past the limit. On Linux only the refusals stand: set `MemoryMax` on the service.

- **A Firebird connection caches 4 MB of pages, not 32.** Most of the memory of a busy server was this
  cache, committed at connect and hardly touched.

- **A person at the server weighs half of what they did.** Ten people with a list and a document open took 148 MB
  over the server's own. They take 95, and 72 once they have been quiet for half a minute. A compiled module is one for
  every session, a shared module starts at its first call, and the frames kept of a quiet client are packed. The
  bytecode cache is made anew at the first start.

- **A report on show takes half the memory.** A sheet of 80 thousand cells took 100 MB, and takes 47. Its cells share
  the look they have in common, and each holds what a press on it opens, where the sheet kept a parameter for every one.

- **A server gives memory back after a busy hour, on Windows.** After 800 visits it held 413 MB, and holds 278. The
  application server and the web server use the segment heap, which Windows has since 10, version 2004.

- **A password can no longer be guessed at full speed.** After a failed login, the next one for that
  name from that address waits 1 second, then 2, 4, up to a minute; one address may try 30 times, then
  once a second. The person is told how long to wait, and the audit event is `login_throttled`. Behind
  a proxy that hides the client's address only the wait per name applies.

- **The syntax helper finds the platform's types and enumerations.** A search for `Array`, `Structure`,
  `AccumulationRecordType` or `QueryResult` came back empty. The server's registry is now asked: the
  designer's pane lists them in Index and Search and shows what one offers, `syntax_search` answers with
  `types`, and `syntax_get` takes such a name. One that has an article still shows the article.

- **The syntax helper describes the form.** `ThisForm`, its `Controls`, `Attributes`, `Commands` and `Events`, and the
  values a control's properties take (`Representation`, `TitleLocation`, `WindowStretch` and seven more) had no article,
  though the controls' articles led to them. In Ukrainian the spreadsheet's areas, borders, drawings and page settings
  are described now as well.

- **The syntax helper finds a function by its job.** "replace substring" found nothing and "split string" did
  not find `StrSplit`: a word said only inside a name, `StrReplace`, was not indexed, and an entry had to carry
  every word asked. The words a name is made of are indexed now, and when no entry has all the words, those with
  the most of them answer. `mcp_search` with a tool's name for a query answers that tool, as `name` does;
  `code_run` was not among the verbs found for it.

- **MCP: `app_stop` ends the application started from here**, with the debugger or without it, at a breakpoint
  or running. Only `app_run`'s restart could end it, so an application stopped at a breakpoint held the base and
  `app_apply` waited behind it; its refusal now names `app_stop`.

- **MCP: `app_close` closes the designer itself**, as when its window is closed: it asks whether to save a changed
  application and each unsaved tab, and the person answers; `force: true` asks nothing. Behind it, a session closed
  without force — a script's `EndJob(False)` as well — now closes the thin client and the browser as the person's
  [X] does, questions and all; it used to take the client off the server without asking. Such a close — and one
  from the taskbar — now waits while a dialog of the client's own is up: with the LINQ constructor open on a module,
  the designer closed the module's tab under it and fell.

- **MCP: a search of the pattern corpus is a fifth faster.** Its entries are cut into topics once, when the corpus
  is built, rather than on every search - `pattern_read` with a query, `mcp_search`, and the first call of each tool
  family, whose reminder searches the corpus.

- **MCP and the form editor: a form step no longer rebuilds the whole form.** Saving a form threw away the designer's
  built copy of it, so the next `form_set`, `form_add`, `form_bind` or `form_remove` - or the next call of any kind
  that looked the form up - read the whole form back from what had just been stored. A form saved from the copy the
  designer holds now stays held; one saved from another copy is read back as before. Rebuilding a form of a few hundred
  controls through MCP, with the draws collapsed (#682), takes a few seconds instead of a quarter of a minute.

- **MCP: a search's regular expression ignores case in every alphabet**, whatever locale the server runs in:
  `склад` finds *СКЛАДЕ*, `ґанок` *Ґанок*, and `\p{L}` is a letter of any alphabet. The expression is ICU's.

- **MCP: the reminder on a family's first call points only where the word was found.** A word met only in the
  application's notes sent the caller to `syntax_search`, which knew nothing of it.

- **MCP: `metadata_create` names the pattern entries about what it made**, as `patterns` - up to three, the ones
  most about its name (`Contracts` - `settlements`; `Salary` - `metadata-craft`, `payroll`). A search of the corpus
  (`pattern_read` with a query, `mcp_search`) lists the entries most about the words first: it kept the corpus's
  order and cut at two dozen, so a search for contracts lost `settlements`.

- **MCP: of an entry named for the words, a search gives first the topics that speak of them.** An entry whose name
  or summary meets the words handed in every topic it has, in its order, and the two dozen places went to its
  paragraphs about something else: a search for contract never reached the contract of the reference-data map, and
  one for currency left the `currency` entry two places. Inside an entry a topic headed by the words now comes first,
  and a topic of another entry headed by them comes before what a named entry brought: progress reaches the progress
  bar of `long-operations`, item the item's family in `metadata-craft`.

- **MCP: a search for a list filtered by its owner reaches `choice-links`.** The entry said "narrowed" and never
  "filter"; its summary now names choice parameters and the filter by owner.

- **MCP: the corpus says how a report over several data sets is built, and where a filter over them lands.** In
  `report-shapes`: selections named with `ONTO` and related in a `LINK` section, the left set saying which rows exist;
  a setting's filter on a field of a LEFT JOIN's right-hand set drops the rows with nothing there (351 rows, 226 under
  such a filter), so a narrowing for that set alone goes inside it; and that a filter by owner on a form is a choice
  parameter link. `report_query` says the same where the query is set.

- **MCP: the pattern corpus has a map of reference data, `reference-data`.** Item, counterparty, contract,
  organisation, warehouse, employee, currency, price type: what each usually brings with it - the item its kind,
  units, variants, series and quality; the counterparty its contracts, bank accounts and the way its debts are kept;
  the organisation its accounting policy and departments - the question behind each, and the entry that shapes it.
  A search by any of those words reaches it.

- **MCP: the corpus says where a printed cell's text stands, and how an amount is said in words.** In `printing`: a
  cell left unset stands its text flush left, and each kind has its settled place - the title centred across the table,
  the heading centred and wrapped, money and quantities right, line numbers and codes centred, names left; and the
  amount in words is `NumberInWords` with the language and the currency's own forms, kept on the currency. `sheet_cell`'s
  `align` says the same where a cell is laid out.

- **MCP: eight pattern-corpus entries speak as patterns rather than orders.** `allocation`, `object-history`,
  `pricing`, `intake`, `traceability`, `data-exchange`, `long-operations` and `extensions` said "must", "never" and
  "do" where a pattern says what holds, what it costs and which question decides it; a STOP is left where a trap
  is real. The headings and the topics a search finds are the same.

- **MCP: what the person types in the assistant window reaches an assistant at work.** It arrives as `chat` in the
  answer to the assistant's next call, whatever the tool, and the window shows it collected. It waited for `chat_take`, which an
  assistant busy with something else does not call, and assistants that take no `sampling` were never rung.

- **MCP speaks the 2026-07-28 revision beside the earlier three.** A request that names it in `_meta` is served by
  its rules - no handshake, `server/discover`, a result that says `resultType`, a list that says how long it may be
  kept; a client that opens with `initialize` is answered as before. The assistant window names the revision a
  client settled on: *Claude Code has connected (2026-07-28).*

- **MCP: an assistant reads all of what it is told on connecting.** A client keeps the first 2048 characters of it
  (Claude Code), and the studio's ran to 14 500: how work goes, the notes, running what was built never arrived. It
  now fits, and names where the rest is - `pattern_read` `where-to-start` and `platform_state`.

- **Linux: a file whose name is not in Latin letters no longer stops the work.** Reading such a name - a
  file's properties, a folder walked, an archive packed, a font, a journal - raised "Cannot convert character
  sequence" on Linux.

- **A value read from JSON no longer gains a `type` field.** The type's name the JSON view writes
  beside a value's type came back as a field, one more on each round.

- **A selection reads a row's standard attributes.** `Catalogs.X.Select()` and the selections of the
  charts published only `Ref` and the attributes a person added, so reading `Code`, `Description`,
  `DeletionMark` or `IsFolder` from a row was "field not found".

- **`app_check` names a register that the save would refuse**: a register with nothing in it, or one
  written by a recorder that no document posts into, sequences included. The save refuses the whole
  application over one of them, so every other change made in a session waited behind it, and the
  first sign of it was that refusal. The check asks the question the save asks and reports it in the
  same words, before anything is saved. A sequence with no dimensions has one border and is saved;
  it is not reported.

- **A register or sequence a document is set to write to in the designer's properties takes it as its
  recorder.** The list changed in place, so the document was never added, and the save refused the
  sequence: "no recorder".

- **A refused save says why in Messages.** The designer showed "Failed to save the configuration." and
  nothing else; each object the save refuses, such as an enumeration with no values or a register with no
  recorder, is now a line there.

- **A list filtered by «contains» finds the rows that contain the value.** On a list read from the
  base the condition reached the database as `LIKE 'value'`, an exact match, so "Comment contains
  Оплат" showed nothing and only "%Оплат%" worked. The value is now wrapped as `%value%`, as the
  same condition already was in memory; a `%` or `_` typed into the value is still a wildcard. The
  query language's own `LIKE` is unchanged and takes its pattern as written.
- **A floating-point column read from PostgreSQL does not depend on the machine's locale.** The server
  writes such a number with a dot, and it was parsed by the locale's rules, where the separator may be a comma.
- **A server whose base and `backend.conf` name no language speaks US English**, not the language of
  the machine it runs on, so the same server answers the same words everywhere. A language named
  and not installed on the machine falls back to US English too.
- **A table read anew with no row to read around is placed by the server** — a client's first page, a
  list read again from its top: from the top when the table stands on no row, else around the row it
  stands on, with as many rows ahead of that row as the page, the page saying whether it is the top (`Begin`).
  The browser client took such a page for the top: a table standing on its last row came back to a
  resumed session as that one row, with no way to the rows above it. The thin client puts the row it
  was read around mid-view and reads the rows above the ones that came when there are more.
- **The browser client's table reads nothing while it has no height** (a notebook page behind another),
  where every page fell short of the window and the whole list was read; and when the rows held fall
  short of the window with nothing after them, it reads back, not on.
- **A folder opened in the hierarchical view shows the element just added to it.** A list read anew
  inside a folder (an element added, the list refreshed) showed the folder empty, and the next element
  went to the top: the server read the top for that frame and lost the folder the client stood in. In a
  folder the client now reads its own level, and the server keeps the folder.
- **A list in the List view is flat.** A folder in it could be opened, and showed the whole list again,
  the folder among it. A folder opens only where the tree is read.
- **A custom list (one with a query of its own) shows its tree level by level.** Its query is computed in
  memory, and that road read the whole list for every folder, so a folder opened into itself without end.
  Every page was the whole list too, so the rows came twice, the ones above a page turned round. It now
  reads one level and one page from where the last ended, as a list read from the base does.
- **Switching the view mode reads the list at once**, where the rows came in the new mode only after the
  next click.
- **A read the server could not do is said in the thin client**, where the list or the sheet showed
  nothing: a folder opened, a list scrolled or read anew. The engine's exception is refused with a code
  of its own, 520, its words in `message` (500 stays "the server could not do it"); the thin client raises
  it as its own, the list keeping the rows it had. A folder the server no longer holds is said too.
- **An Excel workbook with a part that does not parse is refused, the part named**, where it was read
  with that part left out: shared strings that did not parse left every string cell of the book empty,
  and nobody was told. The workbook's XML is read by the engine's own parser, no longer by wx's.
- **The thin designer's composer names its types and chooses its values.** Every Type cell read `<any>`, and the
  "..." of a parameter's type, of its value and of a condition's value opened nothing. The cells name the
  application's types, and the "..." opens the type picker and the declared-value window, as the desktop's did.
  A condition's value chosen there is the reference chosen, a predefined element too; the desktop's made every one
  of them the empty reference. A parameter's expression is checked again, as the desktop checked it: `1 + (` or a
  name nobody declares is said when the editor or the window is closed, where it went into the cell without a word.
- **A value declared in the designer reads as it was chosen when the composition is opened again**, where a
  parameter set to `CatalogRef.Goods.EmptyRef` or to a predefined element read as a number: its text was written
  under the name the value's type is written under, and the type was read in its place.
- **The thin designer does what the desktop did in these places**:
  - A row dragged onto another in the application tree is copied there.
  - Clear database closes the open tabs first. A modified tab asks to be saved, and a tab that stays leaves the
    base as it was.
  - A data tool or a report replaced from its file keeps its place in the tree.
  - Tools → Options takes effect in the editors already open and in the output window.
  - A picture's System list offers the class icons too.
  - A control's Source window names fields by their synonyms.
  - A web client started from the designer runs in the base's language.
  - On macOS, Start without debugging starts the thin client. The designer looked for a plain file and missed the
    client's bundle.
  - A composer has no "Composition data" row in the inspector.
- **MCP: a shared picture takes its image through `picture_set`** — `data` (base64 PNG) or `svg`, with a
  `name`. A `Picture` object could be declared with `metadata_create` and never given anything to show:
  `picture_set` refused it as having no picture of its own, and `metadata_set` on its `Picture` asked for
  a structure. The image is kept in the application, the picture is listed under `picture_list` →
  `application`, and `metadata_set` on that property now names `picture_set`.
- **A fold that opens on a module's first line has its marker**, in the designer's code editor and in the code
  runner's. The editors wrote the fold levels from the second line on.
- **`ExternalDataTools.Create` and `ExternalReports.Create` no longer hand back a freed object.** A data
  tool with no form, or a report with neither a form nor a composer, unloaded at the end of its own start,
  and the call returned what was left of it; it now returns nothing.
- **MCP: `form_set` refuses a name for a button's `Command`** and names `form_bind`, which binds a command by its
  name. Sent `{name: …}`, it answered with a binding nobody asked for: the button kept the command it had and its
  item type became a number no type carries. A command binding now reads only the shape it is written in, `hops`
  and `commandType`, and replaces what it held.
- **A data tool or a report read from its file into an application keeps its forms' bindings.** Its objects
  were given new ids, but its forms still held the file's: a button named the command of the object the file was
  saved from, a field its attribute. Read into the application it came from, the copy's form ran the original's
  command. The file is now read on its own and pasted in, as a copy made in the designer is pasted. And a pasted
  button names the pasted object's command — in the designer's copy and paste too, where it kept the original's.
- **On macOS a text field shows every letter typed whole.** The left edge of each new letter stayed unpainted, in
  the launcher's fields and in every other text field of the desktop programs.
- **On macOS a window and a dialog of the desktop programs have their title bar and frame.** The launcher's window
  and its connection dialog showed neither, and the dialog merged with the window behind it — it could only be
  left by saving the connection. The title bar's buttons now work there too.
- **On macOS the window's buttons do what a Mac's do.** The red one on the program's window puts it away and
  the program stays in the Dock — its icon brings the window back, Cmd+Q quits; the yellow one sends the window
  to the Dock; the green one takes it full screen and back, with Option it fits the window to the screen. On
  every system the three buttons are drawn smooth.
- **On macOS closing a dialog no longer crashes the program** when the focus is in an empty field with a hint.
- **On macOS menu icons stand level with their items' text.** On a Retina screen each icon sat half a line above
  its label, and the first one was cut by the menu's edge.
- **MCP: `app_apply` says what it applied.** Its `changes` counted the structure work, so an apply of data
  tools, reports, modules or forms, which live in no table, answered `changes: 0` with an empty ledger
  while it applied them. `changes` and `objects` are now the objects the apply carried, in `database_diff`'s
  words; the structure work stays in `ledger`, `structureChanges` long.
- **MCP: `code_run` says it needs the debugger.** It reaches an application only over the debugger's connection,
  and an application started with `app_run {debug: false}` was refused as "no application is attached - app_run
  starts one", so a second application was started beside the first. The refusal now says that the running one has
  no debugger and names `app_run` with `restart: true`; `app_run`'s `debug` says which verbs need it. And `app_run`
  no longer starts a second application beside one it started without the debugger: it asks for `restart: true`,
  as it did beside a debug session.
- **MCP: `compose_run` and `code_run` act for the person in the running application.** Not
  stopped at a breakpoint, the application had nobody for them: a parameter given as an `expression` was refused as
  "there is no runtime in this process to evaluate against", and `code_run` ran its code as no user. They act for the session stopped at a breakpoint,
  else the server's own, else the one person working in the application; with several working, they say to stop
  the one meant.
- **MCP: an object created and deleted before the application is written leaves no trace in `database_diff`.**
  Its parents read "changed" and the change read as structural until the application was written; the same
  count was in `app_apply`'s `changes`.
- **A missing property named like a global function is reported as a missing property.** `Doc.Date` or `P.Type`
  on a value that has no such property said "'Date' is a global function - it is not a member of this value",
  which read as `.Date` being taken for a call of `Date()`. That sentence is now kept for a method call such as
  `x.ValueIsFilled()`; a read or a write says the field is not found.
- **A line in Messages opens its module again.** Double-clicked, an error from a module opens that module at its
  line, an external data tool's or report's too, a new one not yet saved included. The thin designer did not; the
  desktop's did not for a file never saved.
- **A watch expression that fails says why.** Its row read `<error>` and nothing more: it now reads
  `<error: …>` with the reason, and a breakpoint's condition that fails is reported with it.
- **A read no longer takes a second connection to ask what the base can do.** A `NOT IN` over a subquery, «in
  hierarchy», a register's balances and its slice asked the driver through a connection of their own: under a session,
  which holds one already, every such read took a second from the pool, and with a pool of one it waited thirty
  seconds and was refused. They ask the connection the session holds.
- **A report on the home page is saved as a file.** *Save as* on the home page offered nothing — the page holds
  several forms and none counted as its own — so a sheet a report drew there could not be saved at all. The form
  clicked last is the page's now: *Save as* writes its sheet, named after the report, not "Home page", and
  `ActiveWindow()` and the Edit commands answer for it too.
- **The code editor's text grows on every zoom step.** A step of Ctrl+wheel, or of Ctrl+keypad plus or minus, was
  one point, which is less than a pixel of a character's width or a line's height. So a step grew one of them and left
  the other: the text widened without getting taller, or got taller without widening. Now a step lasts until both
  have grown, so the text keeps its proportions.
- **A sheet's selection is readable in the dark theme.** The sheet stays white in either theme, but its selection was
  taken from the dark theme: a salmon tint with light-grey text on it. It is the light theme's selection now, the same
  tint, text and frame in either theme.
- **A dash or an ellipsis in a message reads right on Windows.** A source file with no BOM was compiled in the
  machine's code page, so the web server's word on a publication's address said «oess://вЂ¦». Every source is
  compiled as UTF-8 now.
- **A switch can have an *All* item over MCP and in the designer.** An item with a `null` or an empty `value` in
  `form_set {property: "Choices"}` is the empty value of the field's type - an enumeration's empty reference, which
  turns a filter off. `null` had the whole list refused, and an empty text was taken as one of the members. In the
  designer the *Choices* window offers *<empty>* after an enumeration's members; *Fill* does not add it (#876). The
  values of the neighbouring fields `choice_preview` is given read the same way. `form_get` and `form_control` say
  such an item as `null`, so the items they say are written back as they are.
- **A large report is shown in the browser, and scrolls.** A sheet of more than about 124 000 cells was not drawn: its
  end was counted by handing every cell to one call, which the browser refuses past that many, and the sheet stayed
  under *Composing...* for good. Read a part at a time, each part made every cell before it again - a second for a
  hundred parts. Scrolled to its end, where it grows on with empty rows, it indexed every cell for the selection and
  measured every text again at each step - most of a second a step at 5 000 rows - and its first scroll down filled it
  out across with half a frame of empty columns in every row. And the browser laid out every row of the sheet at each
  change: 20 000 rows took seven seconds to be shown. Now the end is counted cell by cell, a part is joined to the cells
  before it as they are, and only the rows the sheet's frame shows are drawn, with those it is scrolled to drawn as it
  goes: 20 000 rows are shown in a tenth of a second and scroll at the screen's pace. Selecting, summing, copying and
  Find read the whole sheet, the rows not drawn too; Find scrolls to the cell it finds; printing draws every row.
- **A document is written in the mode its `BeforeWrite` leaves.** The handler takes `WriteMode` and `PostingMode`, and a
  mode it set was lost: an order its module turns from a posting into a plain write until the order is closed was posted
  with its movements. Now the write goes on in the mode left there, as it does with `Cancel` — an event handler's too.
  What a posting meets is asked of that mode: a document marked for deletion is not posted, and a posting in real time
  takes its date after `BeforeWrite`, so a posting turned into a write keeps the date. A load is written as it is given.
- **A constant's `BeforeWrite` meets the value being written.** `Value` in the handler held the value already stored, so
  a module that refused a value refused every write after that value was stored, and what the handler left in `Value`
  was overwritten by the one passed. Now `Value` is the value being written, and what the handler leaves there is
  written. A write refused — by the handler, the fill check or the database — no longer leaves the refused value in the
  constant's open form.
- **A constant is read on one connection.** Its read held one connection from the pool and asked another for the value,
  so on a busy base, the pool full, it waited half a minute and answered empty: an empty value where one was stored.
  It now reads on the session's connection, as its write does, and a read that fails is written to the journal.
- **The debugger evaluates a module's own variables.** A watch or a tooltip on a variable of the module that is not
  public — `hidden`, a form's attribute such as `Log`, a constant's `Value` — said "cannot be evaluated here", and the
  language's `Evaluate` and `Execute` said the variable was not found. An expression runs inside the module it is
  evaluated in, and now sees the module's own variables as the module's lines do. An expression evaluated inside an
  expression — `Evaluate("Value")` in a watch, an `Evaluate` inside an `Execute` — runs inside the same module: it
  found neither the procedure's variables nor the module's.
- **The debugger keeps its connection on a step through an executed text.** A step into a lambda made by `Execute`
  closed the debugger's connection with "a frame of … bytes could not be read": the call stack was sent with the count
  of the run's frames and without the expressions' own, which it leaves out. And a step stops on a module's line: it
  stopped inside the executed text, which no module holds, and the studio said "nothing open is the module
  00000000-…"; it now goes through the text to the next line of a module.
- **A watch that cannot be evaluated says why.** It showed the value of the watch above it beside `<error>`.
- **"Select data type" names an object by its title.** A field of several types asks which one first, and the list read
  `CatalogRef.Garages`, `DocumentRef.Repair` - the developer's names. An object's reference is offered by the object's
  title, and its picture says whether it is a catalog or a document, as in the window of what is generated; a string,
  a number or a date is named in the user's language.
- **A field of several types that holds a date is typed through the date's mask.** The mask came from the type the
  field declares, and a type of several gives none: a date in such a field took any text after it. It comes from the
  type of the value the field holds now, with the length and the date's parts the field declares.
- **The studio's form editor follows the metadata.** A field bound to an attribute kept the type the attribute had when
  the form was opened - on the form, in the properties, in the attributes' tree - until the form was opened again. The
  form's tab remembers the application's version it was drawn at and is drawn again, as it is shown, when that version
  has moved; the attributes' tree is built anew with it, so a row opened to a catalog's fields closes when the
  attribute is no longer a reference, and a field of that catalog shows its new type when it is opened again.
- **A form's event that fails goes to whoever raised it.** A form opened by a script whose `beforeOpen` failed opened
  nothing and said nothing: the form took the event's failure as its answer, and the run around it had nothing to
  report. The failure now reaches the script: its `Try` takes it, or the run stops and reports it with the module and
  the line.
- **A form is asked once whether it closes.** `BeforeClose` and `OnClose` ran a second time as the form's tab was taken
  down, and a question or an error there hung the client: its call was never answered. Both now run once, before the
  form goes. The forms that close with their owner are asked together with it, and one that sets `Cancel` keeps the
  owner open; `OnClose` runs when all have agreed. A form whose changes could not be written stays open. A form on the
  home page does not close, so *Write and close* no longer runs either handler there.
- **A form opened in its owner's `OnOpen` closes with the owner.** It was left open when the owner closed: the owner
  becomes one of the client's documents only after its `OnOpen` has run, so the form opened there had none to belong to.
  The owner now takes it as its own when it opens.
- **A file closed over MCP is closed for the next call.** `external_data_tool_open` right after
  `external_data_tool_close` answered that the file was open already, and its tab then went; a second close said it had
  closed it again. Reports the same.
- **A password field shows an asterisk for each character typed.** It showed eight whatever the length, a moment after
  the typing stopped: an empty field looked filled in, and the asterisks jumped. Its selection is drawn now too.
- **An enumeration's member is found by its name before the application is applied.** A member added in the studio
  was looked for among the enumeration's rows in the database, which hold the members of the application last
  applied, so MCP refused it by name (`'Goods' is not a ...`) and a switch over the enumeration listed none of it.
  Members are found among the ones declared: the name written first, then what each reads as; a list of them comes
  in the order they are written in.
- **The studio takes the passwords on stdin, as the application does.** Started by a script, it no longer needs
  `--ibpwd`, a password every process of the machine can read; when `--pwd` or `--ibpwd` is on its command line, the
  journal says so. Both programs derive from one base (`ibAppClient`, `frmclient/app.h`) that reads their command
  line, so the options are the same in each. A program the studio starts beside itself (Start debugging, Start without
  debugging) is handed its passwords on stdin too, no longer as `--password` / `--ibpwd`.
- **An assistant can hand a person the report itself.** `compose_run` takes `file` (`report.xlsx`, `.docx`, `.pdf`,
  `.oxl` — the extension decides the format): the report is laid out as its form shows it — heading, parameters,
  conditions, every output — and written in that format, with no rows coming back. Through the base's assistant
  address (claude.ai) the answer carries a link, `<address>/files/<id>`, that the person's browser opens: the file is
  kept for a day and its random id is the link's only pass. On the person's own machine the file travels inside the
  answer. The report's form and the file share one door (`ibComposeSpreadsheet`), so they cannot be laid out apart.
- One table of media types (`ibContentTypeOf`, `core/fileKind.h`) announces every file the platform hands out — the
  web server's, a mail's attachment, a picture or a file an assistant hands over; the copies in the web server and the
  mail client are gone.
- **A long list scrolls in the browser without stopping.** A page read on a scroll lets go of the rows the window has
  left, and the table drew itself anew after each of them, every row on view measured again: the browser stood for a
  second and a half on every page, longer on the first. It draws once after them now — on the demo's sales list from
  1.5 s to 0.1 s a page, down and back up. A tree's folder closes the same way.
- **A value is picked from a list in the browser's settings windows.** The list a parameter's `…` asked for - a
  periodicity, a kind - was drawn over the window and took no click; Escape closes it alone. A value the report's author
  set is shown there too.
- **"For user" ticked on a parameter of a report is kept.** In the studio the tick, and an expression typed in its cell,
  reached the report only with the next change of another kind.
- **The browser's composer settings say a field by its title in the session's language.** The fields, a grouping and
  the selected fields showed the title as it is kept, every language at once (`en = 'Contract'; ru = …`); so did the
  condition a report's detail adds on the cell it was opened from.
- **A report composes in the browser with one spinner, and scrolls with its rows already drawn.** The window's spinner
  turned beside the sheet's own while a report composed; the sheet's now stands alone. A quick scroll ran past the
  rows drawn before the page heard of it, and they came in under the reader's eyes; the sheet keeps a frame and a
  half drawn above and below what is seen now — on the demo's sales report no blank frame in a fast scroll, where
  two in three had blank bands.
- **A sheet's grid lines in the browser are a tint of its paper, as on the desktop.** They took the window's table
  line, which the dark look rules near black, so a printed form on its white paper was lined in black everywhere.
- **The outline strip of a sheet in the browser runs down the whole frame**, as the desktop's margin does: past the
  sheet's last row, and beside rows a fast scroll has not drawn yet.
- **Applying the application keeps what users changed in predefined items.** Every apply wrote the declared code,
  description, deletion mark and other values over the data, even when it said nothing about them; now it writes only
  the values whose declaration changed, and creates an item the base does not have, with the lines it declares (#859).
- **Two type descriptions are equal when their qualifiers are too.** A string of 10 compared equal to a string of 50.
- **A virtual table is grouped by the fields the query takes from it.** `Balance`, `Turnovers`, `BalanceAndTurnovers`
  and `DrCrTurnovers` were cut by every dimension of the register, so an expanded balance came out per account dimension
  nobody asked for and a running balance kept a separate run for each. A dimension the query does not name splits
  nothing now, and a role's row restriction is applied before the sums, whether or not the query names its field (#848).
  **Check the stock controls of your application:** `WHERE QuantityBalance < 0` without the warehouse in the query now
  judges the item over all warehouses, so a shortage in one is covered by the stock of another. Name every dimension the
  balance may not go negative by. `COUNT(*)` over such a table counts fewer rows as well. LINQ and a script reading the
  table directly still get every dimension.
- **An accounting register's balance has an expanded pair.** `<Resource>ExpandedBalanceDr` / `Cr` in `Balance`, and the
  opening and closing pairs `<Resource>OpeningExpandedBalanceDr` / `Cr`, `<Resource>ClosingExpandedBalanceDr` / `Cr` in
  `BalanceAndTurnovers`: each key of the balance on the side it stands on, added up to the rows the query reads. An
  account whose sub-ledgers stand on both sides shows both in a trial balance, where the folded pair shows their
  difference; keys that net to nothing are still a row when the pair is asked for (#979). The database splits and adds
  them up, so a trial balance with the pair costs what one without it does; by document it is made in memory.
- **A trial balance by analytics has no lines of zeros.** An accounting register's `BalanceAndTurnovers` over a whole
  interval kept a row for every key settled before it: no balance at either end and no turnover between.
- **A Firebird result's column is found by its whole name.** The driver read 31 characters of a name, so a longer one was
  "not found in the resultset" and what it held was read as nothing.
- **A format with a `;` after an unquoted code is read.** `NFD=2;` and `NFD=2; DF='yyyy.MM'` were taken for a text in
  several languages and read as no format.
- **A column the database did not return is a refusal, not an empty value.** A read whose statement lacked a column gave
  that column's empty value on every row - a zero, a blank date - and said nothing; it now stops and names the column. A
  single stored value its column cannot hold still reads as empty, with the rest of the row as it is.
- **An accounting register's `BalanceAndTurnovers` by document has the interval's boundaries.** The fill method was
  not read. With `Recorder` or `Record`, `MovementsAndBoundaries` now adds a row of every key at the beginning of the
  interval and at its end, with the balance it enters and leaves with and no turnovers, so a report by document opens
  and closes with a balance. The default, `Movements`, and a calendar periodicity answer as before (#985).
- **A role that restricts a register through another table restricts its readings too.** A `Join` in the restriction was
  refused inside a virtual table's condition.
- **A calculation register's base sums only the records its reader may read.** `Base<Register>` narrowed the records it
  answers for, not the ones it added up, so a base held to no dimension showed a restricted user the sum of everybody's.
  It asks for the `Read` right on the base register as well; without it the query is refused, and under
  `SELECT ALLOWED` the base is zero. `GetBase` in a script counts every record, as before.
- **A table joined to itself is restricted in both readings.** `Catalog.Warehouses AS A JOIN Catalog.Warehouses AS B`
  applied the role to `A` alone, and `B` showed the rows it keeps out.
- **A LEFT JOIN keeps its rows when a role restricts the joined table.** The restriction was asked of the joined row, so a
  company none of whose warehouses the user may see disappeared with them; it is asked of the joined table now. Under
  `SELECT ALLOWED` a joined table the user has no right to is empty, where it emptied the whole answer.
- **A base is read of a register that keeps no action period.** Such a register - deductions, as a rule - has no action
  period fields, and `Base<Register>` and the manager's `GetBase` asked the database for them: `no such column`. They
  are published, and offered as a section or in a condition, only where the register keeps them.
- **A role may restrict a calculation register's tables through a reference.** With a condition such as
  `s.Employee.Company == company` the role was refused `ActualActionPeriod`, `ScheduleData` and `Base<Register>` whole.
- **The base's sections are filled.** `EmployeeSection` and its like came back empty, and grouping by one could end in
  `Column unknown`.
- **A report's filter is read where the rows are made.** A filter by a warehouse stood over the finished answer of the
  report's query, so a balance was computed for every warehouse and then one was kept. It now goes down to the table the
  field comes from: through nested queries, a union's branches and a join's condition, and into the report's temporary
  tables and named results. A field nobody picked, and a catalog joined only for it, is not read. The answer is the same.
- **A report composed again reads its temporary tables again.** A report whose query makes a table with `INTO` could show
  the rows of its first run after its period was changed.
- **A periodicity is picked from a list.** A parameter that stands for a register table's periodicity or fill method is of
  the type `TurnoverPeriodicity` or `TurnoverFillMethod`, picked in the report's settings in the reader's language; a
  string, or a word the table does not know, is refused where it used to be read as nothing given. An empty one is the
  whole interval, and so is an empty bound of the period.
- **The periodicity `Period` is the period asked for, whole** - one figure, as an empty one gives. It gave a row for each
  period the register keeps, days for most: write `Day`, or `Auto` and take the field.
- **`Auto` cuts a table by the period fields a report takes** - the month, the day, the document. It offered them all and
  read the interval whole.
- **A parameter written into a report's query appears on its Parameters page**, of the type its place asks for. The
  desktop studio did not add it until the report was opened anew.
- **A report's filter over a field of a virtual table is that table's condition.** Every item, and the stock of the one
  warehouse picked: over a `LEFT JOIN` the filter used to drop the items without stock.
- **A dynamic list over a query with a join is read page by page under a filter or a sort.** The page after the first
  came back the first again, without end. Such a list also opens with the filter, the sort and the groups saved with it;
  they applied only once it was refreshed.
- **A temporary table made by a `UNION` knows its columns' types.** `T.Item.Code` and `T.Item IN HIERARCHY (…)` over it
  were refused.
- **A document posted twice from one window no longer doubles its movements.** The lines its posting handler had written
  passed for lines a person had typed, stayed for the next posting, and the handler added its own to them. A set the last
  posting filled is given to the handler empty again; one that was read or changed by hand still stays.
- **A posting refused leaves the document's record sets as they were.** What a cancelled handler had put in them was
  added to by the next attempt, and a set corrected by hand, written before another register refused, was not written again.
- **A record set written with `Write()` keeps its lines.** It came back empty, so lines added after it and written
  replaced the first ones. `Write(False)`, which adds, still gives its lines up.
- **Documents posted at the same time no longer refuse each other on a register's totals.** Of eight at once now and then
  one was refused with a duplicate key of the totals table.
- **A base made from an unload holds the lines of its predefined items once.** Every line of their tabular sections - an
  account's dimension kinds, a currency's words - came out of a load twice. A base restored earlier is to be restored anew.
- **A nightly job missed while the program was closed runs at the next start**, as documented. Over a base open only by day
  the weekly backup never ran.
- **The weekly backup of a file base runs once a week.** It ran at every start of a program between two and five in the
  morning, and a schedule or a switch set for it was forgotten at each start.
- **A server no longer stands still while it closes a connection nobody uses.** Every other request waited for it.
- **People post documents into a file base on Windows about 1.6 times faster.** Firebird flushed the whole file at the end of
  nearly every long posting while the others waited; now the system writes it, within seconds. A crash of the program loses
  nothing; a power cut can lose the last records, or damage the base. Where the power is not to be relied on, delete the two
  `MaxUnflushed…` lines in `_fb/firebird.conf`.
- **A condition through a reference inside a virtual table's parameters is read as fast as in the WHERE**:
  `Balance(, Employee.Department = &Department)` over 40 000 people took 6.5 s and takes 0.14.
- **A slice of an information register is read by the server**, joined to the rest of the query there, and a register is
  found by its dimensions: a record written on a date of 40 000 others takes 5 ms instead of 219. A register made
  before this build has to be made anew to get the index.
- **The base of a calculation register costs the month it is asked for, not the history.** The base of 800 people for one month
  took 5 s over seven years of records and takes 0.2-0.4, by several calculation types under 0.8. A register made before this
  build keeps its old index: unload the base and load it again.
- **A grouped list scrolls without waiting, and its groups stand in their own order** - by name, or the way the list is sorted by the
  grouping field itself; any other sort orders the rows inside a group. They stood by the first date inside each, and every page of
  them counted the whole register: 5 seconds a page over 1.7 million records. Groups with an empty or a deleted object stand last.
- **A list's waiting ring no longer leaves its picture over the rows** when the list is scrolled, nor does the plate over a sheet.
- **A long sheet comes to the window in the time of its length, not of its square.** Every 200 rows read walked the whole sheet, in the
  server and in the window: 160 000 rows took 13 s and take 1.1.
- **A form with many fields is edited faster in the studio.** An element added to a form of 180 took 35 ms and takes 24, an attribute 47
  and takes 42: a field with no choice form still asked what it refers to.
- **A form with many fields opens a third faster.** Lining the fields' titles up measured every title over and over: a form of 80 elements
  opened in 3.5 s and opens in 2.3 (a Debug build).
- **Output list does not hold the window.** Its tab opens at once under the wheel, the sheet comes when it is composed, and the other lists
  and tabs work meanwhile; the tab closed, the work stops. Composed inside the press, 42 000 rows held the window and every list of the
  session for 12 seconds. Its references are read many at a time: 12 seconds of composing are 7 (a Debug build).
- **A long sheet with merged cells comes up at once.** The window stood still while the sheet's merges were set to the grid one by one:
  15 seconds for a list of 42 000 rows whose columns stand in groups (a Debug build). A merge is read from the sheet as its cell is
  drawn, as its text and its look are.
- **An answer that changed nothing on a tab no longer paints the tab anew**, in the application and in the studio. Every answer of the
  server did, and a tab with many fields stood still for it.
- **The studio draws its trees only when what they show changed** - the application's, an external report's, a data tool's. They were made
  anew for every answer, an element added to a form among them.
- **Attributes put in another order stand in it at once wherever they are chosen.** A form's list of fields kept the old order.
- **The studio no longer falls when an object is removed under an open form.** A register removed from the tree and an attribute of its
  document clicked; a form's main attribute switched off and then removed; the LINQ constructor opened over either.
- **A server gives back the memory of a studio that left.** Each visit kept some ten megabytes, past a gigabyte after a hundred of them.
- **A folder moved into the one that lay in it no longer hangs the list that shows both.**
- **A text cut in the middle of an emoji is written and searched for.** A field's length or a paste can leave half a character; the base
  refused it (*Malformed string*). It is kept as the replacement character now.
- **A list with *Dynamic data read* off is grouped again.** The grouping a person set was lost, and the rows came flat.
- **A report over a temporary table opens in its form.** A query of several statements (`SELECT … INTO Due …; SELECT … FROM Due`)
  was refused there - *unexpected text after the query* - though the same report was composed for an assistant. A dynamic list
  over such a query offers its fields too.
- **A performance measurement shows what the platform did with a query.** Under the query stands the *Platform plan*: the filter that
  went into a table, the join not made, the fields not read, what came into memory. Before, a Debug build's journal alone said it.
- **A measurement on PostgreSQL shows the plan of each statement**, as one on Firebird does: which index was read, which table
  was read whole.
- **A filter by a field of a reference is as fast over a join as over one table**: `WHERE E.Department.Code = "7"` beside three
  joined registers read them whole.
- **A nested query joined to another table reads only the rows the other table asks for**, and one that came back empty for
  it under a list of keys no longer does.
- **Dividing is twice as fast**, and so is other arithmetic whose fraction does not end; `Format` works a pattern out once,
  not at every call.
- **Firebird keeps the statistics of its indexes**: a nightly job, `firebird.statistics`, counts them; they stood at zero in
  every base, and the server chose how to read without them. The tables of a new base are counted within five minutes of their
  first rows (`firebird.statistics.uncounted`), not on the first night.
- **`Write(False)` of a register's record set adds its lines after those stored.** It gave the first of them the number of
  the last one stored: the write was refused as a duplicate, or, in a set read before, that line was lost.
- **`FindRows`, `Find`, `Total` and `UnloadColumn` of a tabular section take `LineNumber`** as they take its columns: it is a field
  of every row, and naming it was refused as a column that is not there (#916).
- **In the browser, a field that may not be written draws Select and Clear out of reach**, as the desktop does; Open stays (#914).
- **In the browser, a label field given a `MaximumSize` width is cut there**, the whole text its tooltip. It wrapped, and the row
  grew as tall as the wrapped text; one given a `MinimumSize` height wraps as before (#913).
- **In the browser, a `MaximumSize` height holds what pages and a table show**: it scrolls inside. A page was drawn over what stands
  below it, and a table kept to 15 rem whatever was asked (#915).
- **A form's button in the browser is drawn as a dialog's**: the panel's white in a frame, dark in the dark theme. It was black in the
  light theme and white in the dark one (#920).
- **A form command says whether it changes data** — `ModifiesData`, as an application's command does, both off by default. On, its button
  is greyed in a form open only for viewing; one that changes nothing stays live there: show and hide a part of the form, copy a
  value, open a report (#919). *Clone* stays live there as well for a person who may write such an object: it makes a new one.
- **A standard command is left out of a form's command bar by adding it there and setting `Visible` off.** The bar does not fill in
  beside it a command its author put on it, and one added by hand is no longer there twice (#918).
- **`ValueList.ChooseFromMenu()`** shows the items as a popup menu at the cursor and returns the one picked, or `Undefined`: what can be
  done with a value of a read-only table, on its `Selection` (#917).
- **A form's control answers `Parent`**: the layout, page or table it stands in, the form for one at the top. Code handed a control —
  an event's `Control` passed on to a shared module — walks up to its form through it. So does what stands on a command
  bar: a command answers its submenu or its bar, a bar its table or its form. The form has none: who opened it is its
  `FormOwner` (#922).
- **A title merged wider than the page leaves no blank page before it**, in print and in a PDF alike: a merged block moves a page
  break to its start only when it fits a page. A narrow margin column before such a title was a first page of its own (#808).
- **A button of a form has `Checked` and `Default`**, as a command bar's entry: drawn pressed while the form's code says so - a mode
  it turns on and off - and drawn as the main one. Enter in a one-line field presses the main button, what was typed said first;
  a bar's default command is not run by it (#810, #784).
- **A table hears a value handed back to it**: its `ChoiceProcessing(Control, ValueSelected)` runs when a form opened with the table
  as its owner hands a value back — items picked into a document's lines, one by one. The value reached no handler (#759).
- **`ValueList.ValueType`** says what the list's values are meant to be - a `TypeDescription` of primitives and references, a String until
  it is set: a table over the list picks values of that type. Set from code, or in the studio on a form's attribute that holds a list,
  and saved with the form.
  `Add`, `Insert` and `LoadValues` go on taking any (#852).
- **A form answers a typed text before it is read as a value** — `TextEditEnd(Control, Text, ChoiceData, StandardProcessing)` on a field
  and on a table's column: a `ValueList` put into `ChoiceData` sets its one value or lets the person pick, and standard processing
  off keeps the text from being read (#757).
- **…and offers values while it is typed** — `AutoComplete(Control, Text, ChoiceData, Wait, StandardProcessing)`: a list under the text,
  walked by the arrows and picked by Enter, the focus staying in the text. With nothing in `ChoiceData` a reference field offers what
  it finds by the text. A field without the handler offers nothing, as before (#758).
- **A cell opened and left as it was changes nothing**: the desktop client committed its text all the same, and the column's
  `OnChange` ran for a cell nobody had changed.
- **A column stays as wide as the person has made it**: a width dragged is kept at once, for them, and *Change form → restore the
  default* drops it with the rest (#824).
- **Change form offers a control's sizes, colours and stretch again.** They were looked for by names the properties no longer had, so
  they were neither shown nor kept.
- **A line and a rectangle over a sheet's cells** — *Spreadsheet → Drawings*, a cell's menu, `Drawings.Add(SpreadsheetDrawingType.Line)`
  and MCP `sheet_drawing`: the pen is the drawing's `Border`, a line goes down or up (`Rising`), a rectangle has a ground
  (`BackgroundColour`) or lets the cells show through. On screen, on paper, in a PDF, an XLSX and the browser (#813). Every drawing's
  line has a width in the inspector.
- **`New StoragePicture` takes a `BinaryData`** as well as a file: a logo out of a record goes into a template's empty picture with
  `Area.Drawings.Logo.Picture = New StoragePicture(Data)` before `Put` (#815).
- **A `UNION` is sorted by whatever its first select takes, as the first select writes it** — `… UNION ALL … ORDER BY
  T.Recorder.Counterparty` — by a field of a reference it takes, and by an expression. Only an output's bare name was known (#836).
- **`ORDER BY` goes on from a name the selection gave** — `SELECT T.Unit AS U … ORDER BY U.Description` — and **a window function folds,
  partitions and orders by a field of a reference** (#836).
- **A sort by a name the selection gave is by that field**, also when a nested query calls another of its fields the same: `SELECT N.A AS
  B, N.B AS A … ORDER BY A` was sorted by the nested query's `A`.
- **A condition on a field of a reference inside a register's table is asked once**, not in every part of it, and conditions on the same
  field are asked together. Over a dimension of any document `Batch.Date >= &From AND Batch.Date <= &To` passed the 256 tables
  Firebird lets a statement read (#872).
- **A type sent over MCP in a shape that names no type leaves the type as it stands.** `form_set` and `metadata_set` took any
  object for the property *Type* and left the attribute with no type at all, without a word.
- **A value tree's rows are found at any depth**: `Tree.Rows.FindRows(New Structure("Item", Item), True)` returns every match below, a
  row before the rows under it. Without the second argument the search stays in its level (#976).
- **Strings are ordered as words in a query read in memory too** — a capital beside its small letter, `-` before `"`: the order of
  the base's `ORDER BY` and of a value table's `Sort`. A query whose `TOTALS` fold its `GROUP BY` listed its rows by the
  characters' numbers, and `MIN`, `MAX` and a comparison of strings in memory read the same order (#989).
- **`TOTALS … BY OVERALL` over a query that finds nothing gives no rows.** The grand total stood as one row of zeros with
  nothing under it, in `Select` and `Unload` by groups alike; with rows it stands as before (#990).
- **A chart of accounts' `Select(Parent, Filter)` gives the accounts directly under the parent** — and the accounts with the
  fields of the filter, as a catalog's `Select` does; the same for a chart of characteristic types, a chart of calculation
  types and a scheduled job. The manager took no argument, and every account of the chart came back (#992).
- **A register's `Select(From, To, Filter)`** gives the records dated from the one bound to the other, both included, with the
  fields of the filter, as a document's does: an information, an accumulation, an accounting register, a sequence, and a
  calculation register by its registration period. A document journal's `Select` takes the filter too. Until now a register took
  no argument and gave every record. A bound given to a register that keeps no period is refused.
- **Barcodes and QR codes are the platform's.** `New Barcode(BarcodeType.EAN13, "482000000001")` makes a code of a text -
  EAN, UPC, ITF-14, GS1, Code 128, 93 and 39, Codabar, QR, Data Matrix, PDF417, Aztec, twenty types - and `GetPicture()` hands
  it over as a picture for a sheet's drawing, a PDF, a form. A goods' number gets its check digit (`Text`); `ShowText`,
  `ErrorCorrection` and `Rotation` say how it is drawn; a text the type does not carry is refused in words. The codes are laid
  by zint 2.16.0 (BSD), taken as released.
- **A picture stretched over its box on a sheet is stretched when it is an SVG too.** A PNG filled the box, a drawing was
  fitted into its corner with its own sides kept - on the screen, on paper, in a PDF, a workbook and a browser. On paper and
  in a PDF a drawing is now four times as fine as on the screen: a printed barcode was too blurred for a scanner.
- **`ThisForm.CurrentItem` can be set**: the cursor goes into that element, its page shown. It could only be read, and a
  window for a scanner could not put the cursor back into the field of the code.
- **A field bound to a Boolean is a flag, whoever binds it** - a script, the inspector or an assistant; it was one only when
  dropped by hand, and otherwise read `False`. A view chosen by the author stays.
- **A text that is no number is named**: `'12x' is not a number`, not "Cannot convert string to number!".
- **An option added in the studio and not applied yet is no error**: a report run there wrote one, with a memory dump, for
  every such option.
- **`x in (list)` asks the list's elements.** An array in the brackets was compared whole: `in` was false of everything, and
  `Not (x in (list))` true of everything - in code, and in a role's rule, where the first hid every row and the second showed
  every one. An array, a list of values, a query stand in the brackets beside plain values.
- **A value that does not fit is refused before it is written, and by name**: `'object' holds '…', and a value of type '…'
  does not fit it`. A form's module could put another document into the form's own object: names are read without case, and a
  local `object` is the attribute `Object`.
- **A tabular section's `Ref` keeps its document in a `UNION` and a `CASE`**, and a union inside a union keeps the references
  of every branch; both came out empty.
- **An option and a constant the platform asks for itself are read without the person's right to them**: a form opened as if
  the option were off.
- **A refusal in a background run names its module and line** when the platform refused, not only when the script did.
- **A list form's own filter, order and conditional appearance are in force.** What the author set on the form's list was
  covered whole by the order the list is opened with. The author's settings stand first now; the conditions of the opening
  stand beside them, and the default order where the author said none.
- **An assistant sets a list's filter, order and what stands out** with the report's verbs: `report_filter`, `report_order` and
  `report_conditional_appearance` take a form and its attribute in place of a report.
- **A refusal by right names the object**: "deleting a record of 'Lots order'", not "deleting a record"; a record that is kept
  out by a role's restriction is told apart from a right that is not there.
- **A person's file comes into the application.** `LoadFile("Pictures|*.png;*.jpg")` asks them for one with their own open dialog, on the
  desktop and in a browser, and hands its bytes over: the pair of `SaveFile`. A photo, a price list to load and a bank's statement had
  no way in but a path on the server.
- **An attribute can hold a file.** `BinaryData` is offered among an attribute's types: the bytes and the file's name in one field
  (`BinaryData.Name`), carried by an unload and a restructuring like any other.
- **A field shows a file as the picture it is.** A field bound to `BinaryData` has a view of its own, `Picture`: the photo over its name,
  with buttons to choose another, take it out and save it where the person keeps it - on the desktop and in a browser. A file that is no
  picture is said by its name.
- **A picture on a form with no data behind it**: a Static's view `Picture` - a logo, a sign, one of the engine's, the application's or its
  own, whole in the size it is given.
- **A picture may be a photo**: JPEG, GIF and BMP are read wherever a PNG and an SVG were - a sheet's drawing, paper, a PDF, a workbook, a
  form - and a phone's photo stands the way it was held.
- **The start page shows only the forms that open.** One that was deleted or refused to open leaves no box: the others take its
  place.
- **`Raise` with nothing after it sends on what its handler caught**, with the module and the line it happened at. It raised whatever the
  thread had failed with last: a handler that rolled a transaction back first sent up another error, under its own line.
  `ErrorDescription()` answers the same, and as often as it is asked.
- **What a condition picks is read on**: `?(isWork, works, materials).Add()`. It took no dot and no bracket after it.
- **A command for any reference stands only where there is one.** Its parameter `AnyRef`, it stood on a data tool's and a report's form
  too, to run with nothing.
- **`New Array("a", "b")` says what an array takes** instead of "Error initializing object 'Array'".
- **A query's result says whether it is empty.** `Query.Execute().IsEmpty()` answers it without reading the rows away:
  `Select()` and `Unload()` after it give every one.
- **A new object nobody has touched is not a changed one.** A new document closed as it was opened asked whether to save it, the defaults its
  form fills in included. A copy, and one entered on the basis of another, still ask.
- **A session that cannot start names the module in full**: `Catalog.Banks.ManagerModule`, not `ManagerModule`.
- **A refusal to walk what has no rows says so**: "'x' is asked of rows, and a value of type 'Number' has none", not "Value is not iterable".
- **An assistant reads how a service of somebody's is called** (`web-services`) and how files are kept with things (`attached-files`).
- **A Label shows its value through a format, as an input does**: its own `Format`, else the attribute's, else what the type gives. An empty
  date stood as "01.01.0001 00:00:00", a day carried its hours and a sum lost its hundredths.
- **A section's page uses its width**: what is created, reported and served stands one under another while it fits, and a block that does not
  begins a column of its own - on the desktop and in a browser. A long section scrolled with half its page empty.
- **The desktop's choice of a type is one list going down.** Its names went on in a second
  column to the right, past the window's edge.
- **`ISNULL` of a computed value answers right** (#1007): a condition over `ISNULL` of an account's dimension asked by its kind
  dropped every row, by `=` and by `<>`, with nothing said; a `CASE` inside a `CASE` lost its reference. `ISNULL(ISNULL(a, b), c)` and
  `ISNULL(CASE … END, x)` were refused as "not a field", and are computed where they stand.
- **A `CASE` with no `ELSE` is NULL where it says nothing**, whatever it is of. Of a reference, a text, a date it was that type's
  empty value, so `IS NULL` and `ISNULL` over it missed those rows (#1007).
- **What may be entered on an object's basis is the button's own menu**, in both clients: *Generate* drops the documents its
  metaobject names, those the person may write, and a window asked for one before. The object's list has the same menu, for the row the cursor is on
  (a journal of documents has not). Nothing to enter - no button; an object
  not written yet - a greyed one.
- **A button of yours greys with its command**: one bound to a standard action - *Read again* of an object not written yet,
  *Cancel search* - is greyed when the action is, as the platform's own button always was.
- **A bar between two tables**: a table, a spreadsheet, pages and a group that holds one of them, standing one beside or under
  another, have a bar between them, in both clients: drag it to give the one what the other loses. It is placed by itself,
  nothing to switch on in the form. A form opens with the room shared evenly, and the bar stays where
  it is left as long as the form is open.
- **A filter compares with a list, and says no**: *In list*, *In group from list* and their denials *Not in list*, *Not in group*,
  *Not in group from list*, in a list's and a report's settings, in both clients. The values of a list are edited in a window of
  their own, a line a value, each chosen or typed as the field is; a choice that gives several gives a line to each. A list is kept as a
  value list, each value with how it reads; an array a script gives becomes one. Over MCP a list is an array in `value`. *In* and *In hierarchy* read *In list* and *In group*; settings kept with them stand as they were.
- **An object entered on another's basis has its own module's methods while it is filled.** *Filling* that hands `ThisObject` to a shared
  module, which calls a public method of it, was refused — "'FillDefaults' is not in DocumentObject"; *OnCopy* the same.
- **An object found in the Studio's tree stays selected** when the search is cleared, the way to it open; the cursor went to the root.
- **An empty value in a condition's list is found by a report as by the server**: read over rows in memory, a list lost its empty ones.
- **Escape in the code editor's *Go to line* leaves the text where it is**, and Enter goes to the line. Closed by Escape or by its
  cross, the window sent the text to its last line.
- **Escape puts a section's page away.** On the desktop it closed the form under the page, and the page stayed.
- **A restriction by a join stands beside a fold**: a list whose query joins a grouped nested query answered "Table unknown" to whoever a
  role keeps to rows found through another table - their own warehouses, say.
- **A deletion mark is taken off where it was put on**: *Mark as delete* pressed on a marked row of a list clears the mark. It could only be set.
- **A column of a row is never narrower than what it holds, in a browser either**: too many side by side, their fields stood over the next
  column's captions. The form scrolls, as on the desktop.
- **A new register record nobody has touched is not a changed one**: it opened marked as changed and asked whether to save it.
- **A constant is read by itself.** Each reading of one took every constant and option of the application, after asking the base whether their
  table is there: fifty readings while a sale was posted, a third of its time.
- **A list joined to a sum of lines, or to a balance by item, is read by the server**, a page at a time. A nested query that groups took the
  whole table it is joined to into memory for every page; so did a document's list for its moment. On two thousand goods and four hundred
  sales the goods open six times faster, the sales four.
- **A `UNION` is one statement of the server's**, nested or not: a report of what is in stock and what is promised of it is worked out six
  times faster. Its branches are still stacked in memory where they keep a column differently - a `0` beside an attribute, a `NULL` -
  or one of them is computed there.
- **A script speaks to a device**: `TCPConnection` to a payment terminal or a scale on the network, `SerialPort` to one on a port of the
  computer. Lines end with what the device ends them with (`LineSeparator`), bytes go as they are, and silence within the time allowed raises
  while the connection stands.
- **A module that does not compile holds nobody else up**: while its refusal stood on one person's screen, every other session that opened
  waited half a minute for that module.
- **The help is read when it is first opened**: every program parsed all of it as it started, a server and an application too, where nobody
  asks for it.
- **A level of several fields is sorted by each of them**: grouped by the server, a report by item and variant gave an item's variants in no order
  a person could see.
- **A report sorted by names reads the names**: where its rows are held in memory, each catalog it is sorted by was copied beside them with
  every attribute it has.
- **`IN` over a long list of values is quick where rows are read in memory**: the values are found, not walked for every row. A thousand
  conditions joined by `OR` are worked out there too: they ran out of the stack, and the program ended.
- **The least and the greatest of dates come back from a nested query on SQLite**, where they were read as an empty date, and a whole number
  computed there is shown without its `.0`.
- **An update of the application is quick where the tables did not change**: every register's totals had their triggers taken down
  and put back by any update, a changed line of a module among them. They are now touched only where a register's own columns change.
- **A report's columns an assistant added print across at once**, and the application stops counting as changed: the output stayed a
  grouping until it was read from the base again, and every update found the report changed over nothing.
- **A new document has its date as it is made**, by a person from a list, a section or a form and by code alike. Its field stood
  empty until the document was written. Its `Filling` still sees the date empty and may set its own, the basis' one. One posted in
  real time still takes the moment of its posting.
- **A server stops cleanly right after a background read**: its session could be let go a moment after its base, and the stop ended in
  an access violation, about once in two hundred.
- **A sheet says how far it is filled**: `SpreadsheetDocument.TableHeight` and `TableWidth`.
- **An event handler of a constant sees what is being written**: `Source.Value`. After a dot the record had no value at all.
- **An object just made is answered with what the corpus says of its kind**, whatever it is called: a register - with its own modules, an event
  handler - with the rules of many objects at once. Two entries are new: a register's own module, and a value reckoned once a session.
- **An assistant is told of a parameter a report does not have** as it writes the module that hands it over.
- **A page of many links or fields scrolls without a hitch on Windows**: a section's page and a form longer than its window moved
  every link and field by itself and painted each anew at every notch of the wheel.
- **A field that would hold less is refused by name everywhere** - of a constant, a section, a register, an object - and the changes
  of a tabular section are listed under its owner: `Invoice.Goods`, not `Goods`.
- **A list coloured by its rules opens faster**: what a rule compares with is read once for the list, not once a row - a list of two
  thousand goods with a rule by their type spent a third of its opening on it.
- **A condition computed through a reference over a grouped nested query compares the field it names.** `WHERE CASE WHEN T.Document.Date > &From
  … END IN (…)` over a balance summed by document compared the summed figure with the dates: refused by Firebird, a wrong answer elsewhere.
- **`LIKE` stands in a `CASE` over a field reached through a reference**: `CASE WHEN L.AccountDr.Code LIKE "3%" THEN L.Amount ELSE 0 END`,
  inside a `SUM` too. It was refused as a field that holds no string.
- **A condition round a nested query's `CAST` of a figure is answered**: `FROM (SELECT …, CAST(SUM(L.Amount) AS Number(15, 2)) AS Total …) AS N
  WHERE N.Total > 100`. It was moved into the nested query, where nothing computes it, and refused with the advice to write it outside.
- **A `For` that does not count is told how each loop is written**, whatever stands in place of its `=`: `for (row in rows)` as well as
  `for each row in rows`.
- **A nested query grouped by a `CAST` or another value worked out over its rows may take a recorder without its period.** It was
  refused: "no column 'q_moment0'".
- **A figure a statement computes and a constant written with a CAST are stacked by a union as the figures they are.** Over grouped nested
  queries, `SELECT …, T.Stock, CAST(0 AS Number) … UNION ALL SELECT …, 0, R.Reserve …` came back with both figures of the second branch empty.
- **The result of a query with totals is read as many times as a script asks.** `Result.Unload(QueryResultIteration.ByGroups)` followed by
  `Result.Unload()` was refused over Firebird with "request synchronization error"; both now read the same rows.
- **A field that is a date in one kind of document and a date and time in another is read through a reference to either.**
  Firebird refused the query: "Datatypes are not comparable in expression COALESCE". The date is read as the moment its day begins.
- **A field read through two references of many types reads each table once.** `Batch.Basis.Counterparty`, where the basis is
  any of thirty kinds of document, joined every table again for each kind that led to it: a thousand joins, and Firebird
  answered "Too many Contexts of Relation/Procedure/Views. Maximum allowed is 256". The tables of each step add up now
  instead of multiplying.
- **A balance over passive accounts is a credit though the query does not name the account**, and over active ones a debit, below
  zero where it stands the other way. It was put on the side of its net: read by employee over the accounts of wages, one
  overpaid stood on the debit, and the credit the query read lost him.
