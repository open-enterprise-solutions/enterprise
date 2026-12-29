# The browser client

**What.** The client a browser runs: the page the [web server](../ARCHITECTURE.md#the-web-server-webserverexe-srcenginewebserver)
serves at `/<publication>/`, talking to the base through the [client protocol](client-protocol.md) over the socket
beside it, `/<publication>/client`. Like [the thin client](thin-client.md), it runs nothing of the application.

**Why.** A person with a browser alone — another machine, a phone — works in the same base with the same forms. The
thin client is its reference: what the thin client does with a frame, the page does the same.

**No build.** The browser loads the modules as they are: no Node, no package manager, no bundler — one toolchain less
to keep beside the platform's own. Types are JSDoc, checked by the editor (`jsconfig.json`, `checkJs`). What the page
is built on lies in `vendor/<library>/<version>/` with its licence, MIT only: Web Awesome (the standard controls),
Tabulator (the grid). The controls are plain custom elements, `<oes-…>`; no framework keeps a second copy of the
server's tree.

**Where.** `src/engine/webserver/www/`. The web server serves it from `Root` (a folder: edit and reload), a release
from its pack `web/www.wpk` — under a folder named by what is in it, which the browser keeps and never asks for again; the
page alone is asked for at each start and names that folder (`<base>` in `index.html`). So a module names a file of the page by
`import.meta.url`, and only the base's own — the socket — by `location`.

**`index.html` only includes.** The stylesheets, the modules, the splash's markup, `#client` — nothing of its own: no
inline script, no inline style. What the page does is in `src/`, how it looks in `styles/`.

**One table.** Whatever shows rows — a form's table, a report's structure, a list's settings, the active users — is
`src/table/table.js`; a window with rows of its own gives them to it through `rowsTable.js`. What a table learns, it
learns once, for all of them.

## Parts

| Folder | Holds |
|---|---|
| `src/protocol/` | the socket (OES-RPC packets — `packet.js` reads and writes them — deflated answers), the session — login, one call at a time, the frame and its patches, coming back after a drop — and the pictures |
| `src/window/` | the window: login, the section panel, the tabs, the menus, the messages, the questions, All operations |
| `src/settings/`, `src/properties/` | a list's and a report's settings — filter, sort, grouping, conditional appearance, output parameters, variants — and the property cells they and the form editor are edited in |
| `src/localization.js` | the page's own words: the engine's catalogue for the person's language |
| `src/docView/` | a tab's document, as the thin client's: each registered for its tab's Kind by the module that defines it (`defineDocument`, as a control is), made by that Kind (`createDocument`); it draws the tab's view and names it in its controls' calls — a form by its `Key`, a sheet by its tab; it takes the tab's commands — undo, redo, save as its `Commands` say — and puts its view on paper; the start page's is beside the page |
| `src/controls/` | a form's controls, one file each, each its own element; the layout; the label column |
| `src/table/` | the table: the grid fed with the server's pages — and with the page's own rows (`rowsTable.js`), so the settings, the active users and the event log are the same table, a list, a hierarchy or a tree |
| `src/spreadsheet/` | the spreadsheet, drawn as a table |
| `styles/` | the palette, the splash, the window, the form — and the form folded for a narrow screen |
| `tests/web/` (the repository's) | the page's tests: its own modules in a real browser, the server a fake in the page. Python and Playwright, no Node; `python -m unittest discover -s tests/web` |

## Starting it

`webserver` publishes one base; the studio starts one itself for a debug run in the browser.

| Option | Meaning |
|---|---|
| `--file=<folder>` / `--server=oes://host[:port]/<base>` | what to publish: a file base, or a base of an application server (`oess://` over TLS, `--trusted=<pem>` names the authorities) |
| `--name=<word>` | the publication's name in the address; the base's folder or name without it |
| `--dir=<folder>` | the web folder: `web.conf` and the page's files; `web` beside the program without it |
| `--host`, `--port`, `--https-port` | over `web.conf`'s `Host`, `HttpPort`, `HttpsPort`. 127.0.0.1 and 8080 by default; HTTPS needs `Certificate` and `PrivateKey` there; port 0 — the system's choice |
| `--manifest=<file>` | write the page's address to this file once the port is open |
| `--owner=<process id>` | stop when that process ends |
| `--install`, `--uninstall`, `--service` | as a service of the system |

## Who does what

The form lives on the server. The page draws the frame's tree, applies its patches and sends what the person did; the
caret, the typed echo, the scroll, the keys and the measuring of the label column are the browser's. A control updated
by a patch is updated in place, so the focus and the caret stay where they were.

## What it guarantees

- **The start.** The thin client's splash is on the screen before the big stylesheets have come, the arrows and the stage
  of the start under it. A login asked takes its place; then it is up again until the first window has its rows.
- **A form comes whole.** A tab just opened is drawn out of sight, the one on show staying up until it has its rows and
  the components it is drawn with have come and drawn themselves, for a second at most; then it replaces the other in one
  frame, and its tab comes in that frame too. The first window has as long as its rows take, the splash being up. A tab
  gone back to comes at once. What did not change is not drawn again.
- **The start page is a container of forms.** Its columns stand side by side and the cells of each one under the other, in
  the shares the application gives, with a sash between them to drag. Each cell is a strip with its title over a form
  that works as a tab's does and goes back to the server by its own `Key`; a form that would not open is said in its cell.
- **As dense as a desktop form on a mouse**, the root's 13 px; a finger keeps 16 px and targets of 44 px.
- **The thin client's rules.** The login first goes in with no name — a base with no users lets it in. A refused call
  is said in a box with the server's words; a session that ended closes the window. A dropped socket is opened again and
  the session taken back with `login {Token}` while the server keeps it; the call the drop left unanswered is sent again
  under its own id.
- **Keys typed while the server answers wait for the answer** and are pressed in their order once it is on the page, as the
  desktop client's window keeps them: a code scanned after another, the letters after Insert. A field gone on to by Tab is
  typed into at once. A question come up lets what was typed go, and so does Escape; a kept key presses no button.
- **A dialog moves by its title**, as a window on a desktop, and stays inside the window.
- **A question is never left standing.** The server's code waits where it asked; a question the page does not draw is
  answered as cancelled, and the person is told so.
- **A choice form opens as a tab**, as any form. Asked from a modal dialog — a report's settings — it opens over that
  dialog: the dialog blocks the form, so a tab beneath it could not be seen.
- **A form's command bar stays on top**; the controls under it fill the tab while they fit, what grows sharing what is
  left, and scroll under the bar when they do not — the thin client's layout. A table or a sheet takes the height the
  form gives it and scrolls its rows inside itself; columns that do not fit scroll sideways, and fold into their row only
  in a narrow window. A cell's text and a header's caption that do not fit lose their middle, the first letters and the
  last staying. A command bar keeps one line; what does not fit is under its ».
- **A sheet's cells are taken as in a spreadsheet program**: a click, a drag, Shift and Ctrl with a click, the arrows,
  Ctrl+A. Ctrl+C copies them as cells — a figure as a number — and the figures taken are summed in the sheet's corner:
  average, count, sum. A row folded away is neither summed nor copied.
- **A sheet scrolled faster than it is drawn keeps its last rows on the screen**, never blank paper, until the rows
  scrolled to are drawn: where it is scrolled to and its rows are one picture, as on the desktop.
- **A window over the page wears the desktop's frame**: its caption in the theme's colour, its × in it. Tabs come
  in the desktop's two looks: the strip on its shelf - the open documents, a form's pages, the output - and a window's framed
  ones.
- **A form comes up with the focus in it**: in the control its code named, else in its first field or table that takes it (a
  table alone on a finger's screen, where a field would bring the keyboard up); a tab gone back to has it where it was.
- **The table** keeps its place: a list read again is read around its top visible row, paged both ways, a stale page
  dropped. A cell keeps the server's text; its editor is a field's (`controls/textEditor.js`), with the column's buttons
  (… ▷ ×).
- **A table shows its rows three ways**, the person's to switch: every row flat (List); one level, a folder activated
  entered and the folders it stands in frozen over its rows, one of them activated gone back out of (Hierarchy); or the
  hierarchy in place, a folder opened by its expander and read whole (Tree). Read again, a tree keeps its folders open.
- **The cursor stands on a row or on a cell**, as the table's selection mode says: a cell is marked, its row tinted. The
  keys are the thin client's: the arrows, Page Up and Down, Home and End among the rows held, Tab along the columns, F2 and
  Space edit, Enter activates, and in a tree the arrows sideways and + - * open and close a folder. A second click on the
  cursor's cell opens its editor. A column that takes no typing still opens, for its buttons.
- **The first column's cell is the row's too**, in every view: the step in, the place of the expander, the row's picture,
  then the value. A row with a group's caption is that caption, across the whole line. A table has its footer and its
  column groups: side by side under a title, one under the other, in one cell — a group drawn as one column lays its
  columns in a grid of its own, a header cell over each, as the desktop's layout does; its header and footer take the
  lines it says. A column is dragged by its header where the columns are a plain row.
- **A table holds a window of rows, not the list** — the thin client's: a page is as many rows as the window shows,
  read when fewer than five are left past its edge, and the side left behind is let go, so a list scrolled to its end
  holds about two windows. Its scrollbar says only whether there are rows before and after (at the top, in the middle,
  at the bottom); the thumb let go at the very top reads the list from its first row.
- **The menu's keys are the desktop's** where a page may have them - Ctrl+S, Z, Y and F, by the key and not the letter a layout
  has on it. Ctrl+F opens the program's Find, which asks the server for the row; over its window it is the browser's.
- **A narrow screen** (under 40 rem): the sizers fold into a column, fields take the full width, touch targets are
  44 px and more, nothing is reached by hover alone, a table scrolls sideways inside itself — never the page.
- **A number's … opens a calculator, a date's a calendar**, dropped under the field, as the thin client's: the
  calendar's week begins as the language has it, its days go by the arrows and its months by Page Up and Down; the
  calculator counts in exact decimals (0.1 + 0.2 is 0.3), keys typed work as keys pressed.
- **A sheet and a text are printed alone, on paper of their own**, by the page's Print and by the browser's (Ctrl+P): the
  paper, its turn, the margins and the scale are the document's (`PrintParameters`), set in File → Page Setup and kept by the
  server. Columns past a page's width go on to pages of their own, as on the desktop; a sheet's frozen rows repeat on
  every page, a row's print break ends its page. The one printed is the one the person was in, else the first of the view; a
  view with neither is printed as it stands, without the window around it.
- **A sheet has its menu and its tools in the window**, as the desktop's: rows and columns kept in view, print breaks, borders,
  drawings, groups, cells merged, the grid's lines and the labels shown or not, the zoom (Ctrl with the wheel too); a menu under
  the pointer with a row's or a column's size and the cells' properties. A line's edge is dragged on its label, a drawing by
  the mouse. Each change is undone by Edit → Undo. What changes the sheet is on while the document takes edits.
- **The output stands under its tab at the window's bottom**: a message opens it and leaves the focus where the person works;
  the tab folds it. The status line says where an assistant connects while one can, the header who is logged in.
- **A form's tables give way as the window gets lower**, down to their header and a couple of rows, and the form scrolls only
  past that; a form that comes up as a window of its own keeps the rows' room.
- **A field of a setting is chosen from the tree of them**, through the references too, in a window of its own.
- **Busy and offline are shown**: a call unanswered for 800 ms shows a spinner, a dropped connection a strip.
- **Escape closes what stands on top**, one thing a press: a cell's editor, a menu, a dialog, then the active tab. The tab
  is closed as its × closes it: the text typed is sent first, and the server asks about what is left to save.
- **File, Edit and Window are the client's own**, as the thin client's, around the server's menu: File — New, Open,
  Close, Save, Save as, Page Setup, Print, Quit; Edit — Undo, Redo, Cut, Copy, Paste, Delete, Select all, Find; Window — Close,
  Close all, Next, Previous, before Help. Done on the active tab's document and enabled as its tab's `Commands` say.
  Ctrl+S, Ctrl+Z and Ctrl+Y are their keys — the text typed is sent first; Undo and Redo pressed in a text field are the
  field's own. Quit is the thin client's Exit: the server closes the tabs, asking, and the session ends.
- **The page speaks the person's language**: its own words from the engine's catalogue (`lang/`, served beside it), a
  stock word as the thin client takes it — with its mnemonic, so «OK» is the same word in both; the server's come
  translated.
- **Files go both ways**: a file asked for is chosen by the masks offered and put in the session's temporary storage; a
  file the server hands — Save as among them — is saved where the person says.

## Where it stops

- Every question the application asks is drawn; the studio's three — a change applied, an object's kind, a
  predefined selector — are answered as cancelled.
- A tree's rows opened stay held: only its top level is paged, and a folder is read whole.
- A column under a group is not dragged.
- A printed sheet is answered as printed: the browser does not say whether its print dialog was cancelled.
- A number goes back from the calculator exact to 15 digits.
