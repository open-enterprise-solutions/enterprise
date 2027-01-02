# The client protocol

**What.** How a client works with a base: the workspace, the studio, a web server, a webview client, an
assistant. The server holds the session, its forms, its documents and all the code; the client draws what it is
answered and sends what the person did.

**Why.** One platform, many clients. The code runs on the server only, so no client keeps a model of its own in step
with the platform — what differs between clients is how they draw. The desktop one is [the thin client](thin-client.md),
the browser one [the browser client](browser-client.md).

**Where it is written.** Every name and number below is written once, in `src/engine/protocol/protocol.h` — a header
that depends on nothing, included by the server (`frmserver`), the thin client and the web server alike. A number there
is never renumbered. What only the studio speaks — its debugger, its schemas and views, the questions asked while a
application is written — is written beside it, in `protocol/protocolStudio.h`; its numbers stay in `protocol.h`,
one numbering for the wire.

## Transports

| Transport | Where | For |
|---|---|---|
| WebSocket `ws://host:port/<base>/client` (`wss://` over TLS), one OES-RPC packet per binary message | an application server | thin clients, web servers |
| HTTP `POST /<base>/client`, one JSON-RPC request per call — the same tree as JSON | an application server | whatever cannot hold a socket |
| In process: `ibClientHost::Call(method, params, result, refusal, error)` | the client's own process | a file base; the assistant's MCP tool (`client_call`) |

The address is `oes://server[:port]/<base>`, or `oess://` when the server speaks TLS - its `backend.conf` names a
certificate, which the client checks ([listeners.md](listeners.md)); the port is the cluster's, 7373 unless its
`server.conf` says otherwise. A web server's publication is reached by the link a browser shows for it,
`http(s)://server[:port]/<base>/`: the same WebSocket at `/<base>/client`, the same packets; the port left out is the
browser's (80, 443). A file base needs no server: the client opens it itself and makes the same calls in process. A studio's
WebSocket, and a workspace's when `backend.conf` `Resume` is 0, ends its session when it closes. A workspace
with the window on (left out, 120 seconds; 0 is off; never more than 30 minutes) keeps the session that long, and
comes back with `login` `{Token}`.

A packet is the node the server builds, as its bytes lie (`src/engine/core/serialize/dataBuilder.h`): `OES1`, the
version (3, the only one read), the flags (0), the length, a free word (0) — a packet that sets the flags or the word
is refused — then the root — `id`, `method` and `params`, or `id` and `result` or `error`, and `types`, the
names of the types its nodes carry. Text is UTF-16LE; bytes (a picture, a file's part) are a `Binary`, never
text; a guid is a `Guid`, its 16 bytes (the browser shows it as its text). A WebSocket opened with `?compress=deflate` gets every answer of 1 KB and more raw-deflated (RFC 1951 — a
browser's `DecompressionStream("deflate-raw")`); a packet begins `OES1`, a deflated one never does.

## Methods

| Method | Parameters | Answer |
|---|---|---|
| `connect` | `Mode` (1 workspace — the default, 2 studio, 3 testing — the application's scenarios, run; nothing its session writes is kept), `Protocol` (the newest version the client speaks, 1 if absent), `Platform` (the platform's version with its build, `2.0.0.3164`; the browser's page names its web server's) — no `Client` | `Client` — the client made, its session anonymous: nobody is in it until the login lets a person in; `Protocol` (the version both speak), `Platform` (the server's), `Users` — the names the login window offers, read in that session, `Locale` — the base's language, the one the login window speaks; to a workspace, where the application has them: `Logo` — the picture it starts with in place of the platform's, `Icon` — the one its window or its tab stands under, each its bytes (an SVG or a PNG) |
| `login` | `Client` (the one `connect` made), `User`, `Password`, `Features` (what this client accepts; `resume` opts into the slot below), `Read` (the schemas the client reads right after its start, each `{Schema}`) | `Client`, `Protocol` (the version both speak), `Features` (what the server offers; `resume` when a dropped workspace is kept), `Token` (that workspace only, once), `Locale` (the base's language: the client's own words are said in it, [translations.md](translations.md)), `FullName` (the person the session is, as the client greets them: the user's full name, else their name; empty in a base with no users), `Read` (each schema of the login's `Read` the server built, as `schema` answers it, with its `Schema`), and the frame |
| `login` | `Token` and no `User`, only while that client is detached | the same `Client`, `Protocol`, `Features`, and no frame and no new `Token`. The next `frame` `{Since}` is the patch |
| `logout` | `Client` | — |
| `frame` | `Client` | the frame |
| `schema` | `Client`, `Schema`, `Args` (what of it, when the schema takes it) | what the schema shows |
| `schema` | `Client`, `Schema`, `Command`, `Args` | the frame — the schema did it |
| `execute` | `Client`, `Command` (an object's metadata id), `Type` (100 default, 150 create, 151 list, 152 select) | the frame — the object opened as the navigation opens it |
| `event` | `Client`, `Control`, `Event`, `Args`, `Form` — or `Tab` for a tab's view that is no form | the frame |
| `respond` | `Client`, `Id`, `Response` | the frame |
| `fetch` | `Client`, `Control`, `Request`, `Form` — or `Tab` for a tab's view that is no form; `Command` (protocol 9) | a table's rows, a spreadsheet's sheet — beside the client's calls, never the frame — [A view's reads](#a-views-reads) |
| `activate`, `close` | `Client`, `Tab` (the tab's id) | the frame; a tab closed since is no refusal - the frame shows it gone |
| `upload` | `Client`, `Name`, `Data` — then `Client`, `File`, `Data` for each next part | `File` |
| `download` | `Client`, `File`, `Part` | `Name`, `Part`, `Parts`, `Data` |
| `open` | `Client`, `File` or `Extension` | the frame — the file opened as a document; without a file, a new document of the template that opens `Extension` (File → New) |
| `command` | `Client`, `Command` | the frame — the command done on the active tab's document |
| `presentation` | `Client`, `Value`, `Format` | `Text` — the value as a person reads it, formatted by the server (`Format`: the codes `Format()` takes) |
| `picture` | `Client`, `Pictures` — the ids: an engine picture's number, an application picture's `<guid>#<version>` (read by the guid) | `Pictures` — each `Id`, `Picture` (a `Binary`: an engine picture's SVG, UTF-8 — the client draws it at its size; an application's, its PNG; the bytes tell which; empty when there is none of that id) |
| `debug` | `Client`, `Command` and its fields (protocol 6) | at once, never the frame — [The debugger](#the-debugger) |
| `mcp` | `Client`, `Command` and its fields (protocol 7) | never the frame — [The assistant](#the-assistant) |
| `addresses` | — (no `Client`) | `Addresses` — the base's web addresses, each `Id`, `Path`; the connection is told each change — [Web addresses](#web-addresses) |
| `serve` | `Address` (an entry's `Id`), `Prefix`, `Method`, `Path`, `Query`, `Headers`, `Body` (no `Client`) | `Status`, `Headers`, `Body` — never the frame — [Web addresses](#web-addresses) |

**A login is two calls (protocol 11, whatever version a client speaks).** `connect` makes the client and its session,
anonymous; the client is asked nothing but its `login` and its `logout` until a person is let in — any other call naming
it is 410. A person is let into it once: a `login` refused — the name, the password, a start that refused, anything
but let in — ends the client and its session, and the next try connects again; a `login` naming a client already let in
is refused, and the client goes on as it was. A client nobody logs into goes after 10 minutes, whatever its connection.
A base with users and no name given shows the login window at once; a base with none logs in with an empty name.

**A person's login has three answers**, at `connect` and at `login` alike: let in; 401 — the name or the password, the
only answer that shows the login window; and 500 for whatever else kept the person out, in words — another build, a
client gone or let in already, a full server, a base that let nobody in. A client says the last as one thing: it could
not log in, and why. (403, a start that refused, has said itself.) A token's `login` is no person's: it takes a session
back, and one gone is 410.

**Two builds meet at `connect`.** A client names its `Platform` — the platform's version with its build — and the server
refuses another, saying both; the server names its own, and the client compares it the same, so a server older than the
check, which names none, is refused by the client. The browser's page names its web server's — the page is its, served
as `src/platform.js` — so a web server and an application server of different builds are told apart too; a client that
names none is compared by nobody. A client below 11
logs in without `connect` and is refused, saying both protocol versions. A server below 11 answers `connect` as no such
method or closes the socket: the client says the server is of another build.

`login`'s `Read` saves the start's own reads: the studio names the debugger's store (`Schema` 15), which was a
call of its own at every start. A schema the server does not know, the person has no right to, or that could not be
built is left out of the answer, and so is everything while the start waits on a question; an older server answers no
`Read` at all. Either way the client reads what is missing with `schema`, as before — no protocol version is needed.

A method name is never changed; a new method takes a new name. Every number below is the protocol's: never
renumbered, a new one takes the next. A field a side does not know is skipped; an absent field is its default — so
the protocol grows by new fields, methods and numbers, never by a new format.

## The frame

Every answer that is a frame is numbered: `Frame`. A call may name the frame the client holds — `Since`, the number
it was last answered with — and is then answered with `Patch`, what turns that frame into the one drawn now, instead
of the whole. A call without `Since`, or naming another number, gets the frame whole. The events — `Messages`,
`Clear` — come beside either: they are what happened, not what the frame is.

A patch is a node of the frame's shape carrying only what changed. A client applies it to its copy:

- `NodeRemoved` names the entries gone, taken out first; then an entry it carries is set — merged into the copy's
  own when both are nodes;
- children with ids (`NodeId`: a form's controls, the tabs): one the copy has is merged into it, one it has not is
  inserted whole; `NodeRemovedIds` names those gone, taken out first; `NodeOrder` gives the order of all of them
  whenever it changed or something was inserted;
- children without ids come whole when anything among them changed: `NodeChildrenWhole`.

From protocol 2 a patch's `View` is taken from the view the client was last sent for the tab active now — back on a
tab it gets what changed there, not the whole form. A client keeps each tab's view, puts the one of the tab the patch
makes active in place (keeping the view it holds when it has none for that tab), applies the patch's `View` to it,
and begins the store again with a frame sent whole.

A field's text a `Change` committed (`Args.Text`) is taken as what the window shows: when the frame drawn after it
shows the field otherwise — a reference not found, a value refused — the patch names the field's `State.Text` even
if the frame before held the same text, so the window puts the server's back at once. Neither side's copy of the frame
is changed for it.

A tab's `Kind` says what its view shows when it is no form (2 a text, 3 a spreadsheet, 4 the registration journal,
16 the start page — its `Columns`, each cell's form a `View` as a tab's, named by its `Key`).
A text's `View` is a textbox's node, its `State` the `Text` and `ReadOnly`; help is such a tab, read-only. The
journal's rows are fetched by the tab, newest first: `fetch {Tab, Request}` with the filter `From`, `To` (ms since the
epoch, 0 — no bound), `Level`, `User`, `Session`, `Source`, `Event`, `Ref`, `Search` (a part of the message), `Offset`,
`Count`; each row `Time`, `Level`, `Session`, `User`, `Host`, `Source`, `Event`, `Message`, `Ref`, `RefMeta`. A row's
object is opened by event `Open {Ref, RefMeta}`. A spreadsheet document's
`View` is a gridbox's node — its `State` with `GridLines` and `Headers` as the document says, `ReadOnly` when it takes no
edits now and `PrintParameters` — how it goes on paper: the page in millimetres, its turn, the margins and the scale, a
node of only what differs from A4 upright at 10 mm as it is (the desktop's printout starts with it) — said in
every frame, so a sheet a module makes read-only or editable while it is on show turns so with
the sheet the client holds, nothing fetched again (a form's gridbox and a template being edited the same): drawn with its grid lines
where `GridLines` is set, and with the labels round it where `Headers` is (a template being edited sets both); a form's
gridbox sets neither and is drawn with nothing at its sides — and its sheet is fetched by the
tab (`fetch {Tab}`);
its `Version` moves as a form's gridbox's does — whenever the sheet on show is written to or replaced. A gridbox's `fetch` gives the sheet, `Sheet`, in the form a template is
stored in — `styles` (a look each: font, colours, alignment, borders, fit — once for all its cells), `cells` (`row`,
`col` from 0, `value` as shown, `style` — its look's place in `styles`), `rows` and `cols` (`areas`, `breaks`, `sizes`,
`groups`), `drawings` over the cells (each a box: `from` and `to` — `row`, `col`, `rowOffset`, `colOffset`; `name`;
`border` — the line round it, as a cell's edge; `type` — what it shows, none or 0 a picture, 1 a line, 2 a rectangle;
`content` — the type's: a picture's `size`, 0 stretched, 1 proportional, 2 its own, its `picture`, a PNG's or an SVG's
bytes, and its `source`, where it comes from as a picture property stores it, a file's without its bytes; a line's
`rising` — from the bottom left corner up, else from the top left one down, in the pen of its `border`, and no line
round the box; a rectangle's `background`, none when absent; a type a client does not know is drawn as its box alone), `freeze` — its `Rows`, on to its drawings' corners, and the `Version` it was read at; the first part of a
template's, or of a sheet being edited, adds `Pictures` and `ClassPictures`, what a picture of it is chosen from, as a
picture property's row; a cell
or a field absent is the default. Whole, or the part of its rows `{Anchor, Count}` asks for (`Anchor` from 0; no
`Count` — to the end): the cells, heights and breaks in those rows and the areas, groups and pictures that start in them, with
the sheet's end (its largest break), the columns' bands and `freeze` whatever the rows. A sheet edited on the client
goes back in the same form, whole — event `Change {Sheet}` — or a part of its rows, `Change {Sheet, Anchor, Count}`,
which takes the place of those rows. A
report's gridbox says in `ComposeState` what its sheet is to the report: 0 composed (or nothing composed yet), 1
composing — the sheet on show stays until the new one is delivered, 2 outdated — the setting changed since the sheet was
built, and it is composed again when the person says so (Compose), 3 refused — the last compose gave no sheet, `Error` says
why, and the one on show is the one before it. The sheet is never in the frame: a new `Version` is
fetched, off the thread the window draws on, and not while `ComposeState` is composing — that `Version` is about to be
replaced, and the frame the delivery sends names the new one. The clients read it a part after another (200 rows a
part) and show it whole when the last lands — a part that comes at another `Version` ends the read; till then they say
composing over the one on show.

In the studio an application file opened with File → Open (`.oap`) is a tab of `Kind` 15. Its `View` holds
`MetaData` — the application's tree, as an external data tool's does (Kind 5) — browsed read-only. Schema
`MetaData` commands for that tab carry its `Tab`.

A data tool's or a report's row in the tree, and their group's, carry `Menu` items `Load` / `Unload` with
`Extension` — the file the object is kept in apart. Schema `MetaData` `Load {Type, Parent, File}` reads one in from that
uploaded file, `Load {Id, File}` replaces that object by the one read, `Unload {Id, File}` writes it into the file
(uploaded empty). A property row whose cell is a link (a module, a form, a template) carries `Object` — the metaobject
the link opens, by its id.

In the studio a report's composer is a tab of `Kind` 14. Its `View` holds `State` (`ReadOnly`), `Composition` —
the composer's description in its node form — and `Fields`, `References`, `Error` — what its query offers, as the
ComposerSettings question has them — `ParameterTypes`, rows `{Name, Type}`: the type a parameter's place in the query
gives it (a period, a periodicity) — and `Classes`, rows `{Type, Name, Picture}`: the classes its type cells name.
The client edits the description itself and sends it back whole: event
`Change {Composition}`; the application is modified, and the answer's `View` carries the fields of the query the
composition now has. The fields of another text are fetched by the tab: `fetch {Tab, Request: {Kind: 21, Text}}` —
`Fields`, `References`, `Error`, `Classes`; the fields of a reference's targets — `fetch {Tab, Request: {Kind: 22,
Targets}}` — `Expanded` and `References`, as a ListSettings window asked again has them; the types a parameter may be
given — `fetch {Tab, Request: {Kind: 28}}` — `Types` (class ids) and `Classes`; what is wrong with a parameter's
expression — `fetch {Tab, Request: {Kind: 29, Text}}` — `Error`, none when it compiles. A cell's "..." is a ListSettings
window's `Act Choose` said to the tab: event `Select {Type, Value, Choice}`; the value chosen comes back in the view's
`State` as `Chosen`, as the window's question carries it.
A form designer tab answers the same two requests for an attribute of type DataComposition: its inspector row
`ibPropertyDataComposition` carries the composition as its `Value`, the client opens the settings window over it,
asks the form's tab for the fields (`Kind` 21, 22) and sends the edited composition back through the attribute's `Set`.
An attribute of type DynamicList is edited the same way: its `ibPropertyDynamicList` row opens the list settings
window (filter, sort, grouping, conditional appearance, its query) over the list's composition. The window asks the
form's tab `Kind` 23 (Source) `{Id, Text}`: the fields of the list's main table (`Id`, its table id; omitted: none) and
those its query text adds (`Text`, optional), answered as `Kind` 21 answers (`Fields`, `References`, `Error`); a
reference opened is `Kind` 22. Its `ibPropertyDynamicSource` row carries the sources the application registers as
choices (`Id` the table id, `Title` namespace.name); picking one is the row's `Set`, after which the list is rebuilt over
that table. A list with no source keeps no settings in the form, as in the desktop designer.
A scheduled job's `ibPropertySchedule` row carries the schedule node as its `Value` (`IntervalSeconds`,
`StartMinute`, `EndMinute`, `StopAfterMinute`, `DaysOfWeek`, `DaysOfMonth`, `DaysOfMonthFromEnd`, `Months`,
`WeekdayOrdinal`, `EveryNWeeks`, `EveryNMonths`, `PeriodAnchor`, `ActiveFrom`, `ActiveTo`) and the sentence as its
`Presentation`. The client opens the schedule window over it and sends the edited node back through the row's `Set`;
a cancelled window, or one closed with nothing changed, sends nothing. The dates travel as JSON writes a date, `yyyy-mm-dd hh:mm:ss`, the empty date as
`""`, and either side reads them as text or as a date.
A calculation register's `ibPropertyCalcSchedule` row carries, besides the registers it may name as its choices, the
lists its sub-rows choose from for the register bound now as an optional node `Schedule`: children with `Kind` 1 (a
resource that may be the value), 2 (a dimension that may be the date) and 3 (a dimension to link, its own children the
fields of the calculation register that may answer for it), each with `Id` and `Title`. The edited description goes
back through the row's `Set`, and the rows of the answer carry the lists for the register and date now bound. A client
that reads no `Schedule` shows the row read-only; a server that writes none leaves it so.
A command source's `ibPropertyCommandSource` row (a button's, a command bar item's Command) carries the commands of
its form it may name as an optional node `CommandTree`, in the shape of the form editor's command tree: the three
sections, each with a row per sub-group and per command (`Name`, `Picture`, `CommandPath` with children `Id`, `Kind`).
The client's picker lists them; the chosen command's path goes back through the row's `Set`, and a cancelled picker, or
the command bound already, sends nothing. Making a new form command is the form editor's command tree's own door.
A picture's `ibPropertyPicture` row carries the application's pictures it may be loaded from (the picture
metaobjects of the owner's application, or of the one it extends) as an optional node `Pictures`: children with
`Name`, `Guid` and `Id` (the id it is drawn by). They are named rather than sent as a `Picture`; the cell asks for them
in one `picture` call. Picking one is the row's `Set` with the value `{Type 2, Guid}`. Beside them, as an optional
node `ClassPictures`, come the engine's class icons, a metadata class's and a control's: children with `Name` and `Id`,
the class id the icon is drawn and stored by. The core's own pictures are not among them; the client has those. Picking
one is `{Type 1, Id}`.
An application picture's version is a guid new with each picture its object is given; it is not stored. A client
keeps a picture by its guid with the id it came by, and asks again when an answer names another version.
A field's `ibPropertyChoiceLink` (link by type), `ibPropertyChoiceParameterLinks` (its choice parameter links — a
parameter given by a field beside it) and `ibPropertyChoiceParameters` (its choice parameters — a parameter given by a
fixed value) rows carry what their windows ask of the application, as optional nodes. `Targets`, on all three: the
field's reference types, each `Id` (its metaobject), `Title`, `Type` (the class its reference is registered under, as a
link keeps it) and `Picture`; on the links' and the parameters' rows each has as children the fields a parameter may
fill (`Id`, `Title`, `Picture`). `Sources`, on the link's and the links' rows: `Title` the object or tabular section the
field stands in, and as children the fields beside it that may supply a value (`Id`, `Title`, `Picture`, `Value` — the
field's path) — for a link by type those that may decide a type. On the links' row each has as children (`Id`) the
parameters it could fill, the likeliest first, and `Default` the one that is obvious (absent: a real choice), and after
them stands every field a row of the links reaches through a reference (`Counterparty.Region`). The edited description
goes back through the row's `Set`. A client that reads none opens the link's window without the question of which type
it decides and does not open the links' and the parameters' windows. A description's `path` is read whether it arrives
as a field (as written) or as a property (an object read from JSON).
A switch's `ibPropertyChoices` row carries its items as its `Value` (`rows`, each `value` — the item's value as a value
is written — and `presentation`, its text in every language) and, as optional fields, the field's `Type` and `Values` —
the values a finite type has (a Boolean, an enumeration), each `Value` as a row stores it and `Presentation` — and
`EmptyValue`, the type's empty value as a row stores it, where none of `Values` is it (an enumeration's: what an "All"
item writes). The client's window offers those to pick and reads any other value as typed; the edited items go back
through the row's `Set`.
A control's `ibPropertySource` row (its Data source) carries what its source window may offer as optional fields:
`SourceDataType` — an `ibSourceDataType`, the server's: `Table` 0, `TableColumn` 1 (of the table its table box is
bound to), `Attribute` 2 — and `Sources`, the window's tree, already filtered by it. The tree's rows are the attribute
tree's (`Name`, `Path`, `Targets`, `HasComposition`, `TableSection`, `Picture`); a row without a `Path` groups rows and is
not chosen. A reference's deeper rows come from the form editor's Composition. While bound, the row's `Value` carries
`SourceType` beside the path: the type the binding holds (`Value` as a type is written, `Presentation`, and `Multiple`
when it may be composite). `Classes` lists what its Type window offers (`Type`, `Name`, `Picture`). The chosen path
goes back through the row's `Set`; a cancelled window, or the binding already set, sends nothing. A client that reads
no `SourceDataType` treats the row as an attribute.

A picture is named by its id everywhere — in the view, a tab's `Icon`, a schema, a request, a list of choices: a
backend picture's number, as a decimal (a class's own: its class id), or an application picture's guid. No answer
carries the picture itself:

- the platform's own pictures are compiled into the client — it never asks for them;
- any other it asks for with `picture`, the ids of a whole list in one call, and keeps for the session — an id there
  is none of too, so it is not asked again. Before it draws an answer, the client asks for every picture the answer
  names at once (its `Picture`, `Icon` and `…Picture` fields): the studio's start is one `picture` call, not one for
  the templates and another for the tree;
- only a picture with no id (one held as a file's bytes) comes as itself: the field holds its PNG, a `Binary`.

A field's `State` carries `Text`, as shown, and `Value`, the value with its type: `{"t": <type id>, "type": <name>,
"v": <text>}`, a reference `{"t", "m", "g"}`. An `event` that changes a field (`Change`) gives either: `Value` is
taken as it is, `Text` is parsed by the field's type.

A field that takes typing through an input mask carries `Mask` in its `State` — the mask in effect, the server's
resolved, as written (`mask[;literals[;blank]]`; absent: none) — and `EditText` where the shown `Text` is not the
text the mask is typed over (a long date, digit groups). The client lets in only what the mask takes and sends the
masked text as it stands; the server reads the value back out of it. A table column carries its `Mask` the same way,
and a cell `EditText` beside its `Text`.

A table's `fetch` gives rows, each with `Container`, `Group` (a group's caption), `Picture`, and its cells as children
by column id: `Text`, `Checked` for a flag, `Number`, `Value` when the cell takes an edit, `ReadOnly` when its
field is opened to be read alone (a read-only table's: no `Input` is sent, Select and Clear are off), `EditText` in a masked
column; its look, when the server's
model set one — `TextColour`, `BackgroundColour` (a colour's text, `r,g,b`, as a form's colours; a form's colour sent empty is the
platform's, painted in the client's look), `Bold`, `Italic`,
`Strikethrough`, `Underlined`, `Face`, `Size`, `Align` (`Left`, `Center`, `Right`). In the studio (`login` `Mode` 2)
a table reads no rows — its `fetch` is refused, and a studio's client does not ask. A read that fails is refused
`Exception` in the base's own words, and the frame carries the same message for the person; a `Parent` the table no
longer holds is refused `Exception` too.

A column's `State` carries `EditText` once, in the frame after the server wrote a value into its cell (a choice, a
clear): the text the cell's open editor is to hold, so that the `Change` its end sends is the new value's. With no
editor open on the column it is passed over.

From protocol 4 a fetch from the start (`Direction` 0) may name `Before`, the rows wanted ahead of the row it starts
at; the answer gives those rows first and says in `Before` how many came. A server before protocol 4 gives none: the
page comes alone. A fetch from the start that names no `Anchor` is read where the server's table stands: from the top
when it stands on no row, else around its current row — with as many rows ahead of that row as `Count`, or `Before`
when that is more. A page at the top of its level says `Begin`, as one at the bottom says `End`: the client takes the
top from it, not from how many rows came.

`Direction` 3 (Shown) answers the rows handed out so far, in the order they are shown, a folder's under it — each with
its `Parent` below the top. Nothing is read and nothing moves: neither the cursor, nor the folder the client stands in,
nor the rows it holds. It is how a window is looked at from beside, not how one is drawn.

A table's node says how many rows are picked out at a time: `SelectionMode` 1 is several, absent or 0 one. In a table of
several the client's `Row` carries `Rows` too: the handles of the rows picked out, in the order they stand, sent again
whenever they change, the cursor's own row not moving included. Without `Rows` the row of the cursor is the only one.
They hold while the rows are those of the `Version` they were said in: a client that reads the rows anew keeps none but
the current row, and so does the server.

From protocol 5 a table's `State` may carry `Rows` with a new `Version` — the first page, the same shape as `fetch`
(rows as children, `Begin`, `End`, `Before`, `Pictures`) — so the client need not fetch to draw the tab; a server that
does not put `Rows` in the state is answered with `fetch`, as before. The first page is read as a fetch from the start
with no `Anchor` is: from the top, or — when the table stands on a row (a choice form opened on a value) — around that
row, as many rows ahead of it as `Count`; the page names the row `CurrentRow`.

A later `Version` (a cell's `Change`, a row added, a refresh) may carry `Rows` too, read around the server's current row:
`Anchor` that row, `Count` the rows from it, `Before` how many came ahead of it, `Begin` when they reached the top. A
page read from the top says `Begin` and no `Anchor`; one read around a row the client was never given (the first
page's, a row just added) names no `Anchor` either. The client answers its own read anew from it when the read names
the same `Anchor` and asks no more, or — when the page is the whole level, `Begin` and `End` — around any row of it,
cut out as the server would read it. Any other read is a `fetch`, as before. The fields are those of a `fetch` answer,
so a client that does not look at them takes the page only for a read that matches it. A hierarchical view whose last
level read named a `Parent` is given no `Rows`: the page would be of the top, and the client reads its own level.
When the server leaves that level itself — the list's settings replaced, its groups another arrangement's — the
table's `State` carries `Parent` 0, once, in the frame whose `Rows` are the top's: the client leaves its crumbs and
stands at the top. A client that does not look at it asks for its old level and is refused, as for any `Parent` the
table no longer holds.

From protocol 12 a value that changes and moves no row — a cell's `Change`, what a script made of it in that row — is told
by the row alone: `Version` stays, and the table's `State` carries `Changed`, the rows written again since the client was
told that `Version`, each a child by its handle, shaped as a `fetch` hands one out. The client draws those rows and reads
none. They are said with every frame until `Version` moves, so a client that missed one has it from the next; a patch
carries those that differ alone. Where the rows are sorted, filtered, grouped or searched, a value changed moves `Version`
as before. A client below 12 does not see such a change until it reads the row again.

A studio's module tab (its `View` `State`: `Syntax`, `Module`, `Modified`, `ReadOnly`) carries the module's `Text`
in the frame that opens the tab, once; the client draws it without a `fetch`. A server that puts no `Text` there is
asked with `fetch`, as before. A form's tab reads its module's text as it did.
A module tab's `fetch` with `Request {Kind: 4 Linq, Text, Position}` is what the LINQ constructor asks the compiler,
each part by its field, answered together: `Open` (true) — the window opening at `Position`: `Query {From}` (the
innermost query the caret stands in), `Anchor` (where the block will stand), `Names` (rows `Name`: the values visible
there), `Values` for each of them and for `Data`, and `Kinds` (rows `Name`, `Picture`: each of `Data`'s sections and
its class's picture); `Probes` (a list of statements, each asked at its end after `Text` up to the start of the line
the block stands on — the opening's `Anchor`, else `Position`) and `Deep` (those of them whose names are asked too, as
the probe followed by `<name>.`) → `Values`; `Verdict` (true) — `Text` is the module with the block in it and
`Position` where the block starts → `Read {Bindings (rows Name, Origin, Offers), Columns (rows Name)}`, none when no
query is read there. `Values` are rows `Text` (the probe as asked, without the module before it; the opening's are
`linqProbe = <name>.`), `Resolved`, `Type`, `Names` (rows `Name`). A server that does not know the kind answers
nothing; the window then lists nothing and says so, as before.

A table's column dragged in its header is `Move {Column, Holder, Position}`: `Holder` the group it now stands in, 0 the
table. The client moves the column in its own copy of the form at once; the server's form follows.

A notebook's tabs stand where `OrientPage` says; its `State` names the page selected, `ActivePage` (a page's control
id). A page picked is event `Page {Page}`, a page's tab dragged `Move {Position}`. A page shown in the notebook carries
its `Title` and `Picture`; a hidden one is out of it. A form's `State` may name a control its code took the person into:
`ActiveControl` (a control's id) with `ActiveVersion`, another number each time - the client puts the focus there when the
number is not the one it saw last. A static text's `State` has its `Caption` alone; an HTML box's
the `Page` it shows. A chart box is
drawn empty.

From protocol 10 the server decides a control's place in its layout: its `State` carries `Stretch`, the axes it takes
the room along — 4 across, 8 down, 12 both, 0 its own size. The client lays it out by that and works out nothing.
One that takes it both ways says `Resizable` as well. Between two such, in a row or a column that does not wrap, the client
puts a bar the person moves: the one gains what the other loses. They open with even shares; the shares are the client's own,
kept as long as the form is open, and the server is told nothing of them.

A command bar's entry (a form's, a table's) says in `Checked` whether it is drawn pressed — the mode its command turns
on and off is on. A press still only sends the command: the form's code sets the entry's `Checked`, and the next frame
says it. A client draws it pressed on the bar and ticked in a menu.

A field (`Field`) is one control; its `View` says what it is for, and the client draws it with a widget of its own:

| `View` | `State` | Sends |
|---|---|---|
| 0 Input | `Text`, `EditText`, `Mask`, `ReadOnly` — a text field's | `Input`, `Change {Text}`, `Select`, `Open`, `Clear` |
| 1 Flag | `Checked`, `ReadOnly` | `Toggle {Checked}` |
| 2 Label | `Text`, `Link` when bound; unbound, its `Caption` is the text | `Open` (on the link) |
| 3 Switch | `Choices` — an item each: `Caption`, `Selected` on the one the value stands on; `ReadOnly` | `Change {Member}` (the item's place, from 0) |
| 4 Gauge | `Position` — the value, from 0 to the node's `Range` | — |
| 5 Slider | `Position` — the value, between the node's `MinValue` and `MaxValue`; `ReadOnly` | `Change {Position}` (where it was let go) |
| 6 Picture | `Text` — the file's name, none: it holds no file; `Picture` — the file's own bytes when they are a picture's (PNG, JPEG, GIF, BMP, SVG); `ReadOnly` | `Select` (another chosen — the server asks for it with a `File` request), `Clear`, `Open` (saved by the person) |

`Caption` and `TitleLocation` (1 Left, 2 Right, 3 None — no caption: `Caption` empty, no label column) are the
field's in every view; a view's own properties (`PasswordMode`, the buttons,
`ColumnsCount` — the columns a switch's items fill row by row, 0: all in one row, `Orient` of a gauge or a slider) stand in
the node beside them. A new `View` is a new control: the client draws the field
anew, and what was typed into it is let go uncommitted. A client that does not know `Field` draws its placeholder.

| Field | Holds |
|---|---|
| `Title`, `Status` | the client's window |
| `Language` | the code of the language the session reads the application's texts in: a text written in several (`uk = '…'; en = '…';`) is read in it |
| `NumberLocale` | the Locale numbers are written and typed in (`uk_UA`) — the base's, one for everybody in it, and not the person's: a mask, a calculator and a cell's editor draw its decimal separator |
| `Schemas` | the schemas its application offers |
| `Templates` | the documents it opens from a file and makes anew — the client offers these and no others: `Title`, `Mask`, `Extension` (`open` without a file names it), `Picture` (by its id), `OnlyOpen` (it makes no new one) |
| `Menu` | the application's menus, as a tree — beside the client's own File and Edit |
| `Tabs`, `ActiveTab` | the tabs, each by its id (`NodeId`, given when it opens, never another tab's): `Title` (a modified document's ends with `*`), `Icon`, `Locked` (the start page — first, never closed), `Commands` (the commands its document takes now), `Formats` (what its document saves as: `Title`, `Mask`), `File` (its document's file, once it has one), `Parent` (the tab whose document owns this one's — raised under it, closed with it), `Pages` (what stands beside an object's form in its tab, the form itself first: `Title`, `Page` — none for the form, `Enabled`), `Page` (this tab is that page of its `Parent`: shown in its place, not among the tabs); the active one by its id. A page picked — `event {Tab, Event: 10, Args {Page}}` on the form's tab, no `Page` for the form itself: the server opens it, or brings it up |
| `Messages`, `Clear` | messages to the person since the last answer — events, never in a patch |
| `Exit` | the client is to go: Exit done, every tab closed — an event, never in a patch |
| `Properties` | the inspector's rows (as `Schema` 10 shows them) of each object a door acted on since the last answer, each by its `NodeId` and `Tab` (the tab whose tree holds it; absent: the application's) — an event, never in a patch |
| `Request` | a question to the person, while one is pending |
| `View` | the active tab drawn: a form — its `Key` and its controls as the studio saved them, each with a `State` of what it shows now; or the start page |

A studio's form editor tab is opened by the frame that opens it: its view's `State` carries `Opening` once —
what the tab's `fetch` with `Request {Kind: Text}` answers (the form, the classes, the module's text). The client
makes the editor from it without a `fetch`; a frame without `Opening` (an older server, a tab opened before) is read
with `fetch`, as before.

## Events held until the next call

From protocol 3. A **state event** says where the person is: `Focus` (1), `Input` (4), `Page` (10), `Move` (11),
`Row` (12), `Resize` (15). Every other event is something done and goes at once — among them `PageSetup` (19): a control's sheet
set up in the print window's Page Setup, `PrintParameters` how it goes on paper now, which the server's document takes,
printed or not.

- A control's `State` may carry `Subscribed`: the events the server is subscribed to on it, by number — something
  there runs on them. A state event listed goes at once.
- `AutoComplete` (20) goes only where `Subscribed` lists it: the text as it stands while it is typed (`Text`), after a pause. The
  `State` answers with `AutoComplete` — the `Text` it is said of, `Wait`, and a child for each value offered, its `Caption`; one
  picked is a `Change` with its place there (`Member`).
- Any other state event is held by the client: the latest per control and event (`Move` and `Resize` per column), in
  the order last done.
- A table is always subscribed to `Row`. It subscribes to `Input` on a cell when an `OnActivateRow` handler is hung on
  it — the cell's `Input` moves the current row. Without one, a cell's `Input` is held and rides with the `Change` that
  commits the edit.
- `Pages` is subscribed to `Page` while something runs on a page turned: its `OnPageChanged` handler, or the form's
  `RefreshDisplay`. Without either the page picked is held. The page the server shows instead of the one picked - code chose
  another, the one picked was hidden - is told by `ActivePage` with another `Version`: a client takes `ActivePage` when either
  changes, and keeps the person's page otherwise.
- An event done that is listed is the server's to answer before the client acts on it. A table lists `Open` while a
  `Selection` handler is hung on it: a double click or Enter on a row opens no cell editor of the client's own — the
  client sends `Open` and waits, and the server's answer names the cell to edit (`Edit`) when the handler left the row
  to the platform. A client that does not read it opens its editor first, as before.
- A tab's text handed back — a module's `Change {Text}`, as the focus leaves the editor or before Save, a syntax
  check, a close — is held too, the latest per tab: what reads the text on the server is a call, and carries it.
- A form designer's form handed back (`Change {Form}`) is held the same way, apart from the text of the same tab.
- Every call but `login` and `logout` carries what is held as `Pending`, a list of `{Control, Event, Args, Form | Tab}`,
  and the client clears it. The server applies `Pending` in order before the call itself.

```
event {Client, Control: 12, Event: 3,
       Pending: [{Control: 7, Event: 12, Args: {Row: 841}}, {Control: 9, Event: 1}]}
```

So a walk down a list with the arrow keys is one record, and the code a press runs reads the row the cursor stands
on. A client that holds nothing stays correct, only chattier; a server below 3 never gets `Pending`.

## Schemas

A schema is a dialog of the desktop held as data: the client shows it however it likes.

| Schema | In | Shows | Commands | Right |
|---|---|---|---|---|
| 1 All functions | the workspace | the objects the person may open, grouped by kind, each by its `Item` | 1 Open `{Item, Type}` | the mode of all functions |
| 2 Active users | both | `Sessions` and `Locks` | the studio's: 5 Kick `{Session}`, 6 Reload `{Session}`, 7 Release `{Lock}` | active users |
| 3 Sections | the workspace | the section panel: `Sections` with their `Blocks` of items | 1 Open `{Item, Type}` | — |
| 4 About | both | `Version` (the platform's), `Build`, `Picture`, `Database` (a file base's folder; any other base's client shows the address it came by, and a DBMS's is said to nobody), `Program`, `User`, `UserLocale`, `Locale`, `Plugins` (`Name`, `Version`); and what the application says of itself, each only when it is filled: `Application` (its caption), `BriefInformation`, `DetailedInformation`, `Copyright`, `VendorInformationAddress`, `ApplicationInformationAddress` - a link when http or https, a text otherwise | — | — |
| 5 Registration journal | both | nothing | 1 Open — opens its tab (`Kind` 4) | active users |
| 6 Debugging | the workspace | `Debugging` — the session's process listens for the studio; `Allowed` — it may be switched now (not on an application server, not while a start waits for the studio) | 2 Start, 3 Stop | — |
| 7 Assistant access | both, in the application as the roles say | `Allowed`; the settings lie on the person's machine | — | — |
| 8 Users | the studio | `Users` (`Guid`, `Name`, `FullName`), and what a record is chosen from: `Roles` (`Guid`, `Name`, `Title`, `Mode`), `Languages` (`Guid`, `Title`, `Code`, and `Default` on the application's own language); with `Args {Guid}` — that one's `User` (`Guid`, `Name`, `FullName`, `Password` — whether one is stored, `Language`, `Roles`) | 4 Save `{Guid, Name, FullName, Language, Roles[, Password]}` — the password hashed by the server, absent: kept; 8 Remove `{Guid}` | data administration |
| 18 ApplicationCompare | the studio | with `Args {Mode, File, File2}` (`Mode` 1 the application and a file, 2 and the base's, 3 two files): `Records` — the walk of the two; a side that cannot be read is refused | 13 Merge `{Mode, File, File2, Pull, Ops}` — Add/Delete/Replace; what was applied and what was not, said to the person by the server | administration |
| 19 Types | the studio | the language's types, for the syntax helper: with `Args {Query}` — `Types` (`Name`), whose names match; with `Args {Name}` — what that one offers: `Methods` (`Name`, `Signature`) and `Properties` (`Name`), or `Note`, why it cannot be asked | — | — |
| 20 Style | both | no schema: the theme is the client's own, kept on its machine — the server places the item in Tools, enabled, and a call of it is refused | — | — |
| 23 Scenarios | the studio, the testing application | `Scenarios` (`Id`, `Name`, `Changed`), `Users` (`User`, `Name`, `Title`, `Current`), `Roles` (`Name`, `Title`); of the last run `Outcomes` (`Name`, `Result` 0 passed, 1 failed, 2 skipped, `Said`, `Milliseconds`), `Messages` (`Said`) and `Stopped` — what kept it from its end; with `Args {Tab}` — the scenario from a file that tab holds, alone | 1 Open `{[Id]}`, 2 Start `{Id, User, First}` or `{Id, Roles, First}` — one scenario as one person, the schema asked again for how it came out, 4 Save `{Id, File}`, 8 Remove `{Id}`, 9 Create `{Name}`, 10 Set `{Id, Name}`, 11 Load `{File}`, 100 Report — the runs as a sheet in a tab | data administration |

A schema the client's application does not have, or the person has no right to, is refused.

What a schema shows is read once for what the person does: a dialog opened by a schema's menu item is drawn from that
item's answer, and the client asks again only after one of the schema's commands changed what it shows (assistant
access: Options is one exchange; Start now is the command and one read of the token and endpoint it settled on).
The inspector's rows of an object a door acted on come as the event `Properties` (above), and the client takes them in
for that object instead of reading them with `schema`: after the inspector's Save (`Schema` 10, `Command` 4 — an edit
is one exchange), after the application tree's Create (`Schema` 9, `Command` 2 — the new object) and Remove
(`Command` 3, which takes `Select`: the id the tree selects after it), and when a form editor tab opens over a form of
the application. When the work waits on a question (a form's type), they ride the answer to the `respond` that lets
it finish. A server that sends none is read with `schema`, as before.

A row's choices are its children, flat: `Id`, `Title`, `Picture`, and `Data` when the choice has any — a u64 as a
decimal; a metaobject's is its class. The classes the choices' `Data` names come once, as an optional node `Classes`
(`Type`, `Name`, `Picture`): the client registers them and groups the metaobjects of an owner's, a register's or a
sequence's row, and of what a document is entered on, under them, as the desktop's dialogs did. A type's row offers
types (`Type` — a class id as text, `Title`, `Picture`). A row's `Value` is the property's stored value — an inner
module's is the module's node, its `Id` the module the row's link opens.

A schema read changes nothing and moves no frame number, so the client keeps the inspector's rows it received or read
while the number stays: clicking an object again, or walking back to it, before anything else was done is not a call.

## Questions to the person

| Kind | Asks | `respond` with |
|---|---|---|
| 1 Message | `Text`, `Caption`, `Style` | `Button`: 2 Yes, 8 No, 4 OK, 16 Cancel |
| 2 Choice | `Caption` and items: `Id`, `Caption`, `Picture`, `Selected`; `Quick` — dropped under the field pressed, not a window | `Id` — one of those offered |
| 4 Edit | `Command` (7–11): done to the field under the client's focus | nothing |
| 5 File | `Caption` and items: `Title`, `Mask` — a file of the person's chosen and uploaded; with `File` — that file of the session's, taken down (`download`) where the person chooses, offered under `Name`; with `Name` alone — the place a file still to be made goes to, asked before it is made (a database dump); with `File` and `Place` — that file taken down there, no dialog | `File` — its id; with `File` asked, `Done`; with `Name` alone, `Place` — the client's own id for the place, good once (one it did not hand out takes nothing down); none — cancelled |
| 7 ViewMode | `Picture`, `Mode` (0 tree, 1 hierarchical, 2 list) — the one in force | `Mode` — the one chosen; none — cancelled |
| 9 Menu | items: `Id`, `Caption`, `Checked`, `Enabled` (false — greyed) and their own items — a submenu; a popup menu where the mouse is | `Id` — the item picked; none — dismissed |
| 8 SavedSettings | `Mode` (0 save, 1 restore), `Key`, `Default` and items: `Id`, `Caption` — the person's saved settings | `Act` (1 save, 2 restore, 3 default, 4 rename, 5 remove), `Id`, `Name`; none — closed |
| 10 FormEditor | the active tab's form, as the frame has it: `Picture`, `HasSetting`, `Result` (the act before's: 0 done, 1 no storage, 2 no address, 3 refused), `Classes` (`Name`, `Picture`) | `Act` (1 apply — with `Controls`: each `Control`, its `Position`, the properties a person may arrange; 2 save; 3 reset); none — closed |
| 11 ListSettings | a table's settings: `Settings` (the setting in force, in the node form the settings schema writes), `Fields` (`Name`, `Presentation`, `Id`, `Type`, `Available`, `Picture` — the column's, by its id, where the source describes itself; none — the attribute picture), `References` (`Type` — a class id as text, `Targets` — the metaobjects it points at, `Value` — its empty value as a value is written, read as the server reads it: `CatalogRef.Goods.EmptyRef` in the studio; none for a family), `Error` | `Settings` — the setting edited; none — cancelled |
| 12 SimpleChoice | `Value` — a field's number or date, with its type | `Value` — the one chosen; none — dismissed |
| 13 ComposerSettings | a report's settings: `Settings` (the setting in force), `Composition` (what the report arranges, in its node form), `Fields` and `References` as ListSettings has them — the fields its query offers, no `Id`; `Error` | `Settings` — the setting edited; none — cancelled |
| 14 Error | a script's failure: `Picture`, `Text` — the error with its call stack | `Act`: 1 close the window, 2 and send it to the studio debugging the base, 3 and close the client — each does the one before it too; none — 1 |
| 15 Print | a script's sheet: `Sheet`, as a gridbox's `fetch` gives it, `PrintParameters` — how it goes on paper, as a gridbox's `State` says it, `ShowPrintDlg` — the system's printer dialog first, or straight to the printer, and `PrinterName` — the document's printer, empty for the machine's own | `Done` — printed; false — the printer dialog cancelled, or the printer failed |
| 16 Schedule | a form's schedule: `Schedule`, in its stored form | `Schedule` — the one edited, and the form is modified; none — cancelled |
| 17 ApplyChange | the restructure's ledger: `Picture` and items `Level`, `Text` | `Done` — applied; none — cancelled, rolled back |
| 18 ObjectKind | a form or a template just made: `Caption` (the window's), `Name`, `Synonym`, `Comment` and items `Id`, `Caption`, `Name` — the kinds it is offered | `Id`, `Name`, `Synonym`, `Comment` — the kind chosen; none — cancelled, the object taken away |
| 19 PredefinedSelector | the studio's declared values of a reference, its type asked before it as a Choice: `Types` — a branch per admitted reference (`Title`), its values as children (`Name`, `Id`), each with what is declared under it | `Id` — the value chosen; none — closed |
| 20 Search | a table's advanced search, a settings window over one condition: `Picture`, `Fields` and `References` as ListSettings has them — the columns it may look in (`Id` — the column), `Column` — the cursor's, `Value` — its cell's value with its `Presentation`, `How` | `Column`, `How`: 1 from the start, 2 anywhere, 3 the whole field, 4 by value; `Value` — the text looked for, or by value the value (none — nothing); none — closed. A value of the server's choosing is chosen on the way as a ListSettings window's (`Act` 2 Choose) |
| 21 TypeSelector | a field holding a type description (a characteristic's Type): `Value` — the description in its stored form (`Types` — `TypeId` each, a class id as text; `Precision`, `Scale`, `NonNegative`, `DateFraction`, `Length`, `AllowedLength`), `Classes` — the types it may take (`Type` — a class id as text, `Name`, `Picture`) | `Value` — the description edited; none — cancelled |
| 22 FieldChoice | a cell holding a field (a settings table's — a list's filter, sort, grouping): the settings window's field tree alone — `Fields` and `References` as a ListSettings window's, `Path` — the field held now; a reference opened on the way is `Act` 1 (Expand), asked again with `Expanded` | `Value` — the field chosen; none — closed |
| 23 Launch | no window — what the studio's assistant wants of the studio's machine: `Act` 1 State, 2 Start (`Program` beside the studio — 3 the testing application, with the `Scenario` it runs as it comes up and the `Person` it is run as, by their guids; `User` and `Password` — none: whoever the studio let in, `Debug`), 3 Stop, 4 Kill — about the program started so last | `Pid`, `Running`; to a Start also `Debug` — a debugger finds it there, and `Page` — the web server's |

A SavedSettings window stays open through its acts: each act is a `respond`, done by the server, which asks again with
the shelf as it now stands and `Done` — how the act went — until the window answers with no `Act`. A FormEditor window
does the same: each act is done and asked again with `Result`.

A ListSettings window asks on the way too: `Act` 1 Expand with `Targets` — a reference field opened — is asked again
with `Expanded`, the fields of those targets (one per name, its type the union of theirs; shaped as `Fields`,
`Presentation` the synonym), and their `References`. The setting answered is read against the application and
checked: one refused is asked again as it was given, with `Error`; one taken becomes the table's user setting, and its
rows are read again. `Act` 2 Choose — a condition's value of a type of the server's (`Type`, `Value` held, `Choice` —
the client's number for it): the server opens its quick choice, or its choice form — a tab like any other; in the
studio, its declared values (PredefinedSelector). The value chosen comes back in the window's question, asked again
or said anew, as `Chosen` (`Choice`, `Value` with its `Presentation`).

A ComposerSettings window acts the same way. The setting taken becomes the report's user setting; the report is not
composed again — its gridbox says `ComposeState` 2 until the person composes it.

A SimpleChoice is a number's calculator or a date's calendar, dropped under the field pressed. The server asks it from
the field's Select, after the field's choice event — the event runs on the server, the client only draws. A Choice
asked `Quick` drops the same way: a reference's items on its Select, or those that match the text typed into it. A
client that does not know `Quick` asks it in a window.

The server's code waits for the answer where it asked. A call made while a question is pending runs inside that
wait; which calls a person can make meanwhile is the client's to say.

## What the server says unasked

A client's frame may change without a call of its: a report composed in the background is delivered, an idle handler
runs, work nobody called asks the person something. The server then sends the client's connection a
notification — a request with no id, which nothing answers:

| Method | Params | The client |
|---|---|---|
| `changed` | `Client` | asks for its frame (`frame`, with `Since`) |
| `addresses` | `Addresses` | the base's web addresses, whole — sent to a connection that called `addresses` |

A connection that stays open (a WebSocket, a file base in the client's process) is told; an HTTP request is not — it
asks.

What a call's own work changes is not told: its answer carries it. A question the work asks while the call is
answered — a confirmation answered No — comes in that answer, with no `changed` and no empty frame after it; a change
made after the answer's frame was drawn (a report composed in the background) is told as before.

A login's start is such work too: what changes after its frame was drawn can be told before the login's answer has
given the client its `Client`. The client asks for its frame once that answer is in — never with no `Client`, which is
refused (410).

A notification begins `{"jsonrpc":"2.0","method":` — where an answer has its `id` — and a client tells the two apart
by that, whatever the length.

From protocol 8 a button's node says where its picture stands, `PictureLocation`: 0 where the button puts it (on the
left), 1 left, 2 right of its `Caption`, 3 a tile — its picture large over its `Caption`, and `Note` (a line under them
— a price, a count) beside them in the state; a tile fills what its sizer item gives it. Its `View` says how it is
drawn: 0 a button, 1 a hyperlink — no face and no frame, its caption underlined. A client before 8 draws a button
with its picture on the left, and the note is not shown.

## Web addresses

What a base answers on a web server beside its clients ([web-addresses.md](web-addresses.md)). Both methods name no
`Client`: they are the web server's, which carries requests a person did not log in for, and what a request may do is
the kind's that answers it.

- `addresses` answers the list, each entry its `Id` and `Path` (under the publication, no slash at either end). A
  connection that stays open is told the whole list again each time it changes, as the notification `addresses`.
- `serve` hands one request to an entry: `Address` its `Id`, `Prefix` the address up to and with the entry's path
  (`/trade/es/desk`), `Method`, `Path` and `Query` as written, `Headers` a child each with `Name` and `Value`, `Body`.
  The answer is the HTTP answer: `Status`, `Headers`, `Body`. Everything but `Address` and `Prefix` is binary — the
  bytes as they were written, never read as text on the way.

## The debugger

From protocol 6 a studio debugs through the server's debugger — the one connected to the runtimes. The client's
windows listen to it, as the assistant does. It goes on a second connection of the same client, so a step is not
queued behind a call waiting on the stop it would let go:

1. `debug {Client, Command: 1}` on the client's connection → `Channel`, a key for one use.
2. A second connection to the same place (a WebSocket; a file base's second connection in process):
   `debug {Client, Command: 2, Channel}` on it binds it.

From then on that connection takes the commands, each answered at once and never with a frame, and is sent the news,
`debug {Client, Event, …}`. Its closing ends nothing: the client is no longer told.

| Command | Params | Answer |
|---|---|---|
| 3 Search | — | — the runtimes of the server's machine looked for; a debug run just started is waited for |
| 4 Connections | — | `Rows` — `Host`, `Port`, `Type`, `Verified`, `Connected`, `User`, `Computer` |
| 5 Attach, 6 Detach | `Host`, `Port`; Detach `Kill` | — |
| 7 Continue, 8 Step over, 9 Step into, 10 Step out, 11 Pause | — | — |
| 12 Stop | `Kill` — the runtime ended too | — |
| 13 ToolTip | `File`, `Module`, `Expression` | — news 6 |
| 14 Add expression, 15 Expand expression | `Expression`, `Item`, `Asker` | — news 9, 10 |
| 16 Remove expression | `Item` | — |
| 17 Stack | `Level` | — the locals of that call, news 8 |

## The assistant

From protocol 7 MCP rides the protocol: the client opens a port on its own machine and carries what it hears to the
server, which answers in the client's session, with that person's rights. It goes on a connection of its own, bound as
the debugger's is, so a tool working does not hold the window up and each person's assistant works beside the others:

1. `mcp {Client, Command: 1}` on the client's connection → `Channel`, a key for one use.
2. A second connection to the same place: `mcp {Client, Command: 2, Channel}` on it binds it.
3. `mcp {Client, Command: 3, Message, ProtocolVersion, Method, Name}` on it → `Message`, `Status`: the MCP JSON as it
   is, the HTTP headers MCP mirrors it into, and the status to carry the answer with. An empty `Message` asks the
   headers alone.

What the server says unasked comes as `mcp {Client, Message}`. Its closing ends nothing: nothing listens any more, and
the client opens another before its next message, by a new key. A message it took with it is not sent again: it may
have been carried out. A person whose roles do not give the assistant is refused 403. Tools they are not given are not
listed and not found.

A browser has no port of its own. Its session is answered at a [web address](#web-addresses) instead:

4. `mcp {Client, Command: 4, Path, Token}` on the client's connection → `Path`, `Token`. The session's entry among
   the base's web addresses, of the kind `MCP`, answered on every web server that publishes the base. A request is
   `POST <publication>/<Path>` with `Authorization: Bearer <Token>` and the MCP JSON, answered as `Message` and
   `Status` above. A GET is 405: there is no event stream. A page from another site is 403. A path or token not
   given is drawn; given again at the next login, the address stays the same. A second registration replaces the
   first. While it is registered the person's server runs, as with the port: the assistant window is there, and
   schema 7 answers `Running`.
5. `mcp {Client, Command: 5}` takes it off and stops the server. The session's end does too.

| Event | Fields |
|---|---|
| 1 Session start, 2 Session end | `Connected` — a runtime still attached |
| 3 Enter loop, 4 Leave loop | `Session`, `File`, `Module`, `Line` |
| 5 Message | the same, `Text` |
| 6 ToolTip | `Session`, `File`, `Module`, `Expression`, `Text` |
| 7 Stack | `Rows` — `Module`, `Name` — the call, `Line` |
| 8 Locals | `Rows` — `Name`, `Value`, `Type`, `Attributes` |
| 9 Variable, 10 Expanded | `Item`, `Asker`, `Rows` — `Item`, `Name`, `Value`, `Type`, `Attributes` |

- Lines are the committed ones. What the editor's unapplied edits moved is the client's to count.
- Breakpoints are the debugger's store, schema 15 (Debugger).
- `Item` is the asker's own number, said back. `Asker` is who asked: an answer is the asker's only.

## A view's reads

From protocol 9 `fetch` is answered beside the client's calls: a list's rows or a report's part read in the background
never hold the window's next call up. A client reads on a connection of its own, bound as the debugger's is:

1. `fetch {Client, Command: 1}` on the client's connection → `Channel`, a key for one use.
2. A second connection to the same place: `fetch {Client, Command: 2, Channel}` on it binds it.

- A `fetch` with no `Command` is a read — on that connection or the client's own, never with a frame.
- What the client held (`Pending`) goes with it and is done first.
- Its closing ends nothing: the client opens another before its next read. A read it took with it is not sent again.

## Files

A file the client hands over is kept in the session's temporary storage, in parts of at most 1 MB, and named by an
id. `open` opens it by the template its name matches, as the desktop opened a file from disk; a document saved goes
back to the same id, and `download` takes it. The files are the session's: another session never sees them, and they
go when the session does.

## Menu and commands

The menu is a tree. An item is a separator; a command (`Command`, `Title`, `Shortcut`, `Picture`, `Enabled`) —
done with `command`; a schema (`Schema`, `Title`, `Picture`, `Enabled`) — asked for with `schema`; or a submenu.

**The routine is the client's, the document is the server's.** File, Edit and the toolbars are the client's own — the
desktop's doc/view on the thin client: it enables them by a tab's `Commands` and asks nothing for that, keeps the
files opened last, shows the file dialogs and the print preview. What is done to a document goes to the server: Undo,
Redo, Save with `command`, a tab closed with `close`, a file opened with `upload` and `open`. Cut, Copy, Paste, Delete
and Select all are done by the field under the client's focus. Closing the client's window is Exit.

| Command | Default key | Done |
|---|---|---|
| 1 Undo | Ctrl+Z | the active document |
| 2 Redo | Ctrl+Y | the active document |
| 3 Save | Ctrl+S | the active document |
| 4 Close | — | the active tab |
| 5 Open | — | a File request, the file opened by its template |
| 6 Exit | — | every tab closed, then the `Exit` event |
| 7 Cut, 8 Copy, 9 Paste, 10 Delete, 11 Select all | Ctrl+X, C, V, —, A | an Edit request |
| 12 Save as | — | the active document saved as a file of `Name`, written as the name says — the tab's `File`, taken down with `download` |

An item's `Picture` is an engine picture's id, asked for with `picture` like any other. A command's is the stock
picture the desktop draws for it — Undo, Redo, Save, Save as, Open, Close, Quit, Cut, Copy, Paste, Delete — one copy,
in the engine, for every client; Close All and Select all have none.

The stock pictures' ids are fixed (`picture_to_clsid` of their keys): a client that draws its own File, Edit and toolbar
asks for them by these.

| Picture | Id | Picture | Id |
|---|---|---|---|
| New | 645455583498007629 | Undo | 647948470173557467 |
| Open | 579522350370119469 | Redo | 621101660022122845 |
| Close (CloseForm) | 578857960503685103 | Cut | 618972745364732263 |
| Save | 639324940303605204 | Copy (ClipboardCopy) | 644734463845928663 |
| Save as | 607107136740286132 | Paste | 620234044208301452 |
| Print | 645234176492903564 | Delete | 600229403872771988 |
| Quit | 633285250358207106 | Find | 623288159307697294 |
| Folder | 608023497926863201 | List (ListView) | 647982456668080016 |
| File | 621525642168053511 | Up a level (GoDirUp) | 624911103543382491 |
| Move up | 580464331787922412 | Move down | 638193090289842971 |
| Filter | 633899338782397502 | Sort | 640880749445706509 |
| Grouping | 623175413002468635 | Parameters | 578107799852808535 |
| Selected fields | 605978993548429283 | Conditional appearance (FormatConstructor) | 588334168269291107 |
| Advanced | 642406480252963255 | A value, a field with no picture of its own (Value) | 641393234826830222 |
| A resource, a field a report sums (Resource) | 619445805232706145 | | |
| A field's Select (SelectButton) | 617745967297002885 | A field's Open (OpenButton) | 633805067821305535 |
| A field's Clear (ClearButton) | 630791783177183604 | The output's tab (Message) | 618628109576914808 |
| Cells made one (MergeCells) | 596578174774574843 | The grid's lines (ShowCells) | 635720699616508042 |
| The labels round a sheet (ShowHeaders) | 600558066599937652 | Rows and columns kept in view (Freeze) | 594670353952316222 |

**A key from the server is a default.** The keys a person presses are theirs, kept by the client in their own
directory and put over the defaults; the server keeps none. A key is written `Ctrl`/`Alt`/`Shift` + key; the client
maps it to its platform (Ctrl to Cmd on a Mac). `Enabled` and
a tab's `Commands` answer the question a call is refused by: the active document for a command — that tab's document
for its `Commands` — the person's right for a schema.

## Sessions

A client's session is the workspace's or the studio's, whatever process hosts it.
Active users shows both columns: the application (Application Workspace, Application Studio, …) and the kind (Client,
Job, HTTP request, Assistant). The application server itself is nobody in the base and is not among them. A thin client whose socket has dropped stays in the list for the resume window, and its
activity says `detached until HH:MM:SS` — the moment the window ends — so an administrator can end it.

## A dropped connection

`backend.conf` key `Resume`, seconds. Absent is 120. 0 is off: the drop ends the session, its locks and its seat at
once. A value above 30 minutes is 30 minutes. The window is a workspace that logged in on a WebSocket. A studio,
an HTTP client, and `Resume` 0 get no `Token` and no `resume` feature.

While the window is armed, a call that names `Client` is 410. An HTTP client is the login that arrived with no
connection; a null connection on a client that had a socket is the drop, and it does not admit another socket.
`login` `{Token}` binds the new socket and returns the
same `Client` and no frame. The next `frame` `{Since}` is the patch. A token presented while the client is still
attached is 410 and does not move the session. An unknown, malformed or expired token is 410. While attached, a
WebSocket call whose connection is not the one that logged in is 410, including one that repeats the last id.

`Token` is 32 bytes from a CSPRNG, returned once, on the password `login`. The server stores SHA-256 of it and
compares that digest in constant time. The answer of `login` `{Token}` does not carry a new token.

A server of the application cluster hands it out as `<hex>.<route>`: which of the base's servers holds the session.
The client keeps the token as given. The cluster reads the first message of a socket and carries `login` `{Token}`
to that server; the debugger's `Channel` key ends in the route the same way.

### The slot

Only a client that named `resume` in `login`'s `Features`, and only when the server offers the window.

- **Stored:** the JSON-RPC id, SHA-256 of the method and the params, and the response text (a result or a refusal).
  One slot on that client. Not written to the base. Not replaced by `login` `{Token}`.
- **Keyed by** the client and that id.
- **Cleared** when a newer id is answered (the slot then holds that call), and when the session ends. A detached
  410 is not stored.
- **Same id, same method and params:** the stored text is returned and the call is not run.
- **Same id, different method or params:** 400, not run, and the stored text stays.
- **An id lower than the last one answered:** 400, not run.
- **A notification** (no id) is never deduplicated.
- A client has one outstanding call. Ids are unique and increasing across reconnects; the counter is not put back
  to 0. The lost call is sent again under its original id, after `login` `{Token}` under a newer id.

## Refusals

A refused call is a JSON-RPC error: `code` says why — a client branches on it — and `message` says it to a person.
The code is in the body, never an HTTP status: a WebSocket's messages and a call in process have none. The numbers
are HTTP's by meaning; where two reasons share one, the method tells them apart.

| Code | Why |
|---|---|
| 400 | a parameter missing or malformed |
| 401 | `login`: the user or the password, or too many wrong ones in a row — and nothing else; the one refusal that shows the login window |
| 403 | no right to it; `login`: the application refused to start |
| 404 | no such schema, command, item, tab, file, part or request |
| 409 | not now: the active document does not take the command |
| 410 | no such client, a session that is gone, a client nobody is let into yet, a detached client, a connection that is not the one logged in, a token that is unknown, expired or presented while the client is still attached, or the connection closed under the call — connect and log in anew |
| 500 | the server could not do it; `connect` and a person's `login`: whatever kept the person out that is not the name or the password — another platform build, a client below 11, a client gone or let in already, a full server, a base that let nobody in (its users unreadable, its registry down) — in words |
| 520 | the engine raised an exception doing it: `message` is its words, for the person — a read that failed. A client raises it as its own |

An HTTP status answers only what comes before the protocol: no base at the address (404), a notification (204).

A message that cannot be read as a request — not a packet (over HTTP, not JSON), nesting more than 256 nodes and
lists (the outermost counted), or no `method` in it — is answered with JSON-RPC's own parse error, `-32700`, and an
empty `id` (`null` in JSON), over a WebSocket and over HTTP alike. It is refused before anything else is looked at, the client and its
session included.

## What it guarantees

- **Code never runs on the client.**
- **One call of a client at a time.** It is answered once its work settles: done, or a question to the person pending.
- **A refusal changes nothing.** An unknown schema, command, item or file, a command the active document does not take
  now, a part over 1 MB — refused before any work is done, with the reason.
- **What a menu offers is what a call lets through** — both ask the same question, a tab's `Commands` too.

## Where it stops

- A call is answered once. A client that did not name `resume` in `login`'s `Features`, and a session with no
  window, runs a repeated call again. A dropped socket with the window off, or a studio's, ends its session.
- HTTP `POST` is not bound to a connection. The `Client` id remains its bearer. The window and the token are not
  offered there.
- Over HTTP `POST` — JSON — bytes travel as `"base64:<...>"`.
- The debugger reaches the runtimes on the server's own machine. An application server brings up no debug server, so
  its clients are not debugged.
- The platform's own captions come in the session's language as far as its Locale names one the platform has;
  otherwise in the base's ([translations.md](translations.md)).
