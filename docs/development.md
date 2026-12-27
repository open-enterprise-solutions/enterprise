# How we work

This is how the platform is actually built, written down so that nobody has to guess. It is the
practice, not an aspiration: every rule below is here because breaking it cost a day somewhere.
Where this file and the code disagree, the code is right and this file is stale; say so in a pull
request.

Two neighbours hold what is not repeated here:
[CONTRIBUTING.md](../CONTRIBUTING.md) (what sending a pull request means legally, and the four
comment markers) and [CLAUDE.md](../CLAUDE.md) (layout, naming table, key decisions, what not to
do). Portability has its own file, [portability.md](portability.md), and so does the build,
[BUILD.md](BUILD.md). How the code itself is written — names, class layout, holders, refusals,
the diff — is the companion of this file, [writing-code.md](writing-code.md).

---

## 1. Branches, commits, pull requests

**`develop` is where work lands; `master` carries release tags only.** Maintainers commit to
`develop` directly. Everyone else sends a pull request into `develop`.

**A pull request is taken whole, with a merge commit.** We do not squash and we do not
cherry-pick: your commits stay yours, and GitHub shows the request as merged. When we want
something changed, we usually add a commit to your branch ourselves (the "allow edits by
maintainers" box) rather than send you a list of changes. The commit message says what changed and why,
and the pull request is then merged as `Merge pull request #N from <you>: <title>`. Requests are
taken one at a time, in the order they build on each other.

**When we decline, we say why.** Most often: the change removes a check instead of fixing what
the check caught (§4), or it builds a second road to something the engine already answers (§3).
A declined request is not a verdict on the person; the reply names what would make it acceptable.

**A pull request brings a need, not a copy.** Its description says what a person could not do and
now can. "Another product does it this way" is not a reason, and a mechanism carried over in part —
its properties without the reading side, its options without the rule behind them — is declined
whole: half of it is a second road the next change has to work around.

**Something new begins with its shape.** Before the code of a new property, member, command, tool or
metatype, write a line to each of these, in the issue or at the top of a draft request. We answer
there, and the code is written once.

1. *Whose is it?* The column's or one cell's, the document's or its view's, the object's or the
   form's, the application's or the person's.
2. *Who says it already?* Name where you looked; [where-it-lives.md](where-it-lives.md) is the map.
3. *Is it kept, and where?* In the form, in the file, in the base, per person, or only while it is open.
4. *What does "not set" mean?*
5. *Is it one answer of a larger question?* If two more flags are easy to imagine beside it, it is a
   choice with a name: "fit to one page wide" is one member of a print scale.
6. *Who else must have it?* The value table, the tree's rows and the tabular section; the desktop
   client and the browser; both kinds of register; a beginning has its end (`BegOfHour`, `EndOfHour`).
7. *What is it called where it already has a name?* One word in the studio, in a script, over MCP and
   on the wire.

**One need, one request.** What occurred to you on the way is a request of its own: it can then be
taken, or not, without holding the first.

**Today's `develop`, twice:** merged before the first line and again before you send, with a look at
`git log -15 develop -- <the files you touch>`. The place you are changing may have changed this week.

**Your first pull request waits for CI.** GitHub holds workflows from first-time contributors
until a maintainer approves the run. A pending check on a first request says nothing about the
change.

**A commit message says what is now true, then why.** The title is a sentence about the result:
*"The accounting register sees ibMetaData whole where it hands one to AdjustValue"*, not
*"fix build"*. The body says what was wrong, what you measured, and what you decided against,
because the diff already shows what changed and nobody can recover the reasons later. Long bodies
are normal. English only. No generated footers or tool attribution lines.

**One commit, one concern.** A mechanical rename or move goes in a commit of its own, so the
commit that changes behaviour stays readable.

**No customer or partner names in the tree.** Code, tests, docs and commit messages describe a
database by what it is: *"a 40 000-employee copy"*, not whose it is.

---

## 2. Code

**Match the code around you.** Naming, file split and comment density are set by the
neighbourhood; the table in [CLAUDE.md](../CLAUDE.md#naming-conventions) is the summary.

**English everywhere in the source**: identifiers, comments, commit messages, documentation. The
user interface is translated; a `_()` message id stays ASCII ([portability.md §1.9a](portability.md)).

**Our own vocabulary.** Name a thing by what it is in this platform. Terms borrowed from other
products do not go into identifiers; a comparison, if a design needs one at all, is a footnote
in its document. The words the engine's own design is spoken in are listed in
[public/vocabulary.md](public/vocabulary.md).

**Header guards are `#ifndef __NAME_H__` / `#define __NAME_H__`.** Every header of ours uses
them, and CI refuses a header that brings `#pragma once`.

**A picture is SVG text, in the source file that reads it; never PNG, never XPM.** It is a string
(`static const ibString s_<name>_svg = ibT("<svg …>")`, `wxString` on the wx side) beside the code that
uses it — the theme's in `deskgui/univ/theme/private/picturePredefined.h`, the engine's own in
`core/picturePredefined.cpp`, a control's or a metatype's in its `_res.cpp`. The string IS the picture's
source and what is kept and sent: an engine picture is `ibPicture::FromSvg(svg)` — the drawing, not pixels — and
whoever shows it draws it at the size it shows it (the core's lunasvg; the browser itself). Letters are paths, not
`<text>` — a font differs from machine to machine, a path does not; and no filters, which the core does not draw. One act has one drawing everywhere it appears: a drawing two sides need is one engine
picture asked for by its id, not two strings. The manner and the palette are in `docs/private/ui-palette.md`.
`node tools/pictures/preview.js` lays every picture of the engine out on the light and the dark grounds.

**The backend stays GUI-free and never shows a modal window.** core, protocol, backend, frmserver and fileserver
include and link no wx, so a window, an image or a font there does not compile; a picture, a
colour and a font are the core's data (`core/graphics`). Its callers include the application server,
the web server, background jobs and an assistant over MCP, and none of them can click a box.
Say it with `ibValueSystemFunction::Message`, or hand the reason back to the caller
(`bool Verb(…, ibString* refusal)`).

**Database access goes through `ibPreparedStatement`.** Never concatenate a value into SQL.

**In `backend/query/`, a metaobject is the provider's.** The folder's root is the engine's face: the door,
the lowering's face, the contracts of a source, a column and a provider. What is inside a floor lives in `lowering/` or
`provider/` — the composer in its root, each provider in a folder of its own. The door reads a source through its queryable, so a metadata header
(`metaData.h`, `metadata*.h`, `metaCollection/…`) is included under `query/provider/` and nowhere else in
the folder. `.github/lint.sh` refuses a new one.

**The providers are the kitchen.** Nothing outside `query/provider/` includes from it: a source is read through its
queryable, a provider through the interface (`query/queryProvider.h`), the composer through the door. Where the face
needs a body that only the kitchen can write, the face declares it and the kitchen defines it. The lowering parses
and links doors: what a provider can do it asks through the interface, and a step no engine can take over the
finished rows is a door over them. The named exceptions: the metadata side (`metaCollection/`, `metaData.cpp`,
`metadataApplication*` — it answers the database provider's questions and holds its structure builder) and the
platform's jobs. `.github/lint.sh` refuses a new include anywhere else, however it is spelled.

---

## 3. Before you add anything: where does it already live?

Most rejected changes were correct in what they did and wrong in where they put it. Before a new
file, class, method, field or flag, look at the map, [where-it-lives.md](where-it-lives.md), and go
through these questions.

**What does the studio do when a person does this by hand?** Look for the road by the act, not by the
word: a search for the name you would give it finds nothing, because the engine gave it another.
Reading a report from a file into an application needs new ids and forms bound to them, and that is
what copy and paste already does.

**Which is the first place that can answer?** Go down the list and stop at the first that knows: the
value's type, the attribute or the column, the table or the tabular section, the metaobject, the door,
the caller. Each step further is one more place that has to remember. A rule about a font belongs to
the font, not to each place that draws one.

**Does a neighbour already hold the place?** State of the interpreter already has a home; a
cell already has a description; a column already has an accessor. Put the new thing there, in
that neighbour's form. A new file beside an existing one that does the same job is the most
common way a feature fails to fit the next one.

**Is the role there already, left empty?** An object often says of itself what you need, under a word you
would not have searched for: one maker fills it in, another never did. Open the class of the thing the
question is about and read every answer it gives before you add one. A nested query's column had to say
which field of the row it is. The first design was a method on the source with four overrides, and a
list kept beside its columns. A temporary table's column had said it all along (`ibTempColumn::StandsFor`:
its picture and its availability come from there), and the nested query was the one maker that left it
empty.

**Are you keeping a list beside a list?** What runs parallel to a list of things is a property of the
thing. On the element it is set once, where the element is made, and nobody has to keep the two in step.

**Is the new name really an overload?** If it does what an existing function does, on a
different input, it takes that function's name and its shape (`GetColumn(prefix, col)` beside
`GetColumn(col)`, `bool` result if the neighbour answers with `bool`). Keep public names when you
rewrite a body. Build new names from the file's own vocabulary, not from general engineering
words (`Frame`, `Slots`, `Lease`, `Pool`).

**One door per class.** Whatever helps the door lives inside it, a local `struct` in the function
body, not as private members and statics in the header. Count the names you added to a header
before you build; more than two is almost always too many.

**Who includes this header?** The cost of an edit is the number of translation units that
include the file, and it is paid again by the revert. `value.h`, `metaObject.h`,
`commonObject.h` and `metaData.h` reach almost the whole tree: changes there are agreed first,
never made in passing. A class needed by one `.cpp` lives in that `.cpp`. An optional new
`virtual` goes at the end of the class.

**Who calls this seam?** Before changing an interface, grep its callers and its overriders
separately. Overriders are many; callers are usually one or two, and they hold the answer.

**Can the existing parts already say it?** Ask whether the need is expressible with what exists
before adding a field, a verb or a step. The number you need often already exists (a meta id, a
row position, a key). The handle you need is often already held by someone; hold it too instead
of building a lifetime around it.

**What does your change make unnecessary?** A new general answer nearly always leaves something behind
it: a special case, a guard, a second function, a conversion. Take it out in the same request and name
it in the description. Nothing removed is worth one more look.

---

## 4. Design rules we keep coming back to

**One state, one road.** When something "works here but not there", do not look for the
condition that separates the cases; look for the second road that reads the same state. Put the
rule where there is only one of it, in the engine, not at each caller. Converging two roads
usually deletes code; if your fix adds a rule, you are probably building a third road. A shared
function with two callers is still two roads if one of them could read through the other.

**A door either does its job or throws.** `Commit` succeeds or throws; `RollBack` rolls back or
throws. A door does not decide on the owner's behalf. Retry, rollback and fallback are the
owner's choice, made in its own `try`/`catch`. A door that quietly acts for the owner leaves the
owner blind.

**One signal, one verb, at the owner.** Stopping work is `ibSession::Cancel()`. The session
passes the same word to its thread, its connection and its tenants, and whoever started the work
catches the interrupt. Two names for one act mean one of them only forwards to the other; delete it.
Put the trigger where every kind passes (`Close`), not in a hook a subclass may override. Before
adding a sender, check the journal: the signal is usually sent already and nobody is listening.

**Each subsystem refuses with its own exception type.** The type says who refused, `Kind` says
what. A caller catches the type it can handle and lets everything else pass; matching on message
text breaks with the first translation.

**One question, one property.** What a button shows (`Representation`), where its picture stands
(`PictureLocation`) and how it is drawn (`View`) are three questions and three properties. A new
mode goes to the property whose question it answers, not into the nearest enumeration as one more
member: a tile is where the picture stands, a hyperlink is how the button is drawn.

**A new choice is a registered enumeration under the stock property.** `ENUM_TYPE_REGISTER` and
`ibPropertyEnum<T>`, nothing more. The studio's inspector picks an editor by the property's
class name, so a subclass of a stock property is a class it has never seen, and the cell shows a
bare number. Compatibility glue in a property subclass is a second road.

**A list is its own collection, not a borrowed Structure or Array.** Users, a kind's jobs, the
managers or the metaobjects of one kind: each is its own class on `ibValueCollection<Element, Binder>`
(`backend/value_collection.h`), registered on its own. The base answers what every list answers:
`Count`, `Get`/`[i]`, `For Each`. The heir says what its element is to a script (`ElementValue`) and
how it is found by a key, if it has one (`FindProp`, `GetAt`). It adds its own methods after the
base's: its binder calls `FillCollection` first and numbers from `enCollectionFuncs`. Two lists that
look alike are still two classes; the base is what they share. A borrowed Structure answers `Insert`
on a list nobody may change, walks out pairs instead of elements, and builds every element on every
read. Objects of one kind found by name derive from `ibValueMetaObjectCollection`.

**Meaning is a type, not bits, branches or lists.** A new category ("any reference") is a
registered type with its own rule, not a pattern in unused bits of an id or a special case in
every consumer. A hand-maintained list of what the system already knows is a defect. Two flags
that are always set together are one state: make it an `enum`.

**What holds knows nothing of the kinds it holds.** A form asks its controls through the virtuals every control
has and never which kind one is: no header of a control in the form, no cast to one, no "is it a page". Whoever
is about to add one there is most likely doing something wrong: the need is a question every control can be
asked, and the one it concerns answers it. Often it answers already. A form that had to bring a page up for
the control on it walked its holders looking for pages; each page brings itself up when it is told it is
picked out (`OnSelected`). The same holds for a table and its columns' kinds, a sheet and its drawings', a
registry and its types.

**Never reach for the active application.** Several applications are open in one process:
the working base, one being compared, one opened from a file, external reports. Whoever reads a
value passes the application it belongs to. Taking the active one gives a silently wrong
answer, not an error. It is legitimate only in the running application and in the main frame.

**A reference is identified by its metadata id, never by its name**, and a value is not done
until it survives serialisation and a restart.

**A value crosses the wire one way:** `ibSerializeValue`, and `ibDeserializeValue(node, metaData)`
with the application passed by whoever knows it. A property, a control or a tool does not parse
protocol ids or build a value from a node by itself.

**An assistant comes in through the same doors.** MCP is a second entrance, not a second engine:
its tools reach the session, the rights and the doors a person's click reaches. A tool that keeps
a list of its own drifts from what the studio offers — `form_bind` once offered a button only
its form's commands while the inspector's picker offered the standard ones too.

**A description holds no live runtime objects.** Descriptions (types, compositions, sources) are
data: copyable, comparable, storable as versions. A live reference inside one comes back as
`Unknown value type`.

**A new value is born owned.** Whatever makes a value answers with its holder, never a bare
pointer: the ctor registry and `ibValue::CreateObject` with an `ibValue`, a creator whose type the
caller needs with an `ibValuePtr<T>`, a source with an `ibSourcePtr<T>`. A bare pointer starts at
reference count zero, and a new object runs code of its own while it is being made (a data
object's module, its `Filling`): anything that takes `ThisObject` and lets it go frees the object
halfway through (#154). Hold it before initialising it. Keep the answer in a holder, never in a
`T*` — the holder converts to one silently, and the pointer dangles once the temporary goes. Where
no type is needed the holder is plain `ibValue`; `ibValuePtr<ibValue>` adds nothing.

**The schema diff is the only authority on DDL.** Nothing reads the database to decide what DDL
to run. A schema change that exists only in code, and not in the declaration, is invisible to
the diff, so the declaration must carry the difference.

**Derived state is a reading of the movements.** Totals, balances and schedules are computed
from what was recorded. When a reading is slow, find what is rare and read less; do not store a
second history.

**A removed check is not a fix.** Classify a change by its text: does it add a check, or remove
a `return false`? A removal has to show what the refusal protected and why that protection is no
longer needed. "It didn't work, now it does" looks the same for a fix and for a bypass.

**Finish the reading side.** A value that is written is not done until something reads it back,
including `WriteData`/`ReadData`, the database, and the copy. The test is a restart.

**A new kind starts from its nearest neighbour.** Before building a new metatype or value kind, list
what its closest neighbour answers (storage, call as function, set key, read surface, save and
load). The defects of a new kind are the answers nobody asked for: no error is raised, the value
is just wrong.

**Ask the one who holds it; do not cast to find out.** The value knows its type, the list knows
what it accepts, the property knows its flags. A `dynamic_cast` or a `const_cast` means a function
lies about its types or a door is missing: redo the function, not the cast
([writing-code.md §4](writing-code.md#4-casts)).

**If it cannot be done with the mouse, the design is wrong.** Every feature has to be usable in
the studio, not only from code or an assistant.

**A stored shape moves with its number.** What the engine stores — a table, a value's bytes, a
tree's nodes — carries a format number (`kBaseFormatVersion`, `kApplicationFormatVersion`,
`core/build.h`) in an `ibFormatStamp`. Changing the shape raises the number, adds the step that
brings the old shape over, and keeps reading and writing the old shape while a base holds it.
Opening a base writes nothing into it; only an update of its application brings it up. A newer
number is refused in words. Renumbering an enumeration or renaming a type that is stored fails
`test_formatFreeze`.

---

## 5. Tests and CI

**The review remarks a script can make, it makes first.** `.github/lint.sh` checks what a change
brings, and CI runs it before any build: a tool attribution line in a commit message, a header
with `#pragma once`, a new XPM file, a `_()` message id that is not ASCII. Each finding lands on
its line with the rule and the fix. Run it before you push:
`bash .github/lint.sh origin/develop`. A rule that keeps coming up in review and needs no
judgement belongs in that script.

**The solution does not build the tests; CMake does.** A green `enterprise.sln` says nothing
about `tests/`. CI builds and runs them on Windows, Linux and macOS, and its verdict is the one
that counts. On `develop` a new push cancels the previous run, so read the latest one.

**Changing a signature means searching `tests/` for it.** Mocks and tests that read sources as
text break silently in a local build and loudly in CI.

**Green on MSVC says nothing about Clang and GCC.** Go through the list in
[portability.md §1](portability.md) before pushing a change to shared headers.

**Name tests `TEST(ClassName, Method_Condition_Expected)`**, and a bug fix brings the test that
would have caught it, or says in the pull request why one is impractical.

**Check the engine against a truth computed outside it.** A test that builds its expected answer
with the machinery under test confirms itself. The reference answer comes from raw records (the
postings, the movements), and synthetic cases are backed by runs over real applications.

**A shape the server must answer asserts its road.** Both roads give the same answer, so a gate that
stops letting a shape through makes a report slow, not wrong, and no check of the answer sees it.
Run the read under `MeasureSent` ([tests/queryRoad.h](../tests/queryRoad.h)) and assert what came
back: the groups, not the rows they fold; one statement, not one per table. The journal's
`query.road` line exists only in a Debug build; what the engine did with the query is in the measurement in
every build (`m_plan`, the profile's *Platform plan*).

---

## 6. Speed

**Debug is the examiner.** Speed is accepted in the Debug build: what a checked build makes
expensive is a real cost it magnifies. Details and the worked example are in
[CLAUDE.md](../CLAUDE.md#what-not-to-do).

**Time each query before optimising.** One journal line per pass shows the culprit; a single
total ("46 s") only invites guesses.

**Measure the user's road.** A benchmark that takes a convenient shortcut (another driver, no
output to a document) measures something nobody waits for.

**Ask one question once.** When many readers ask the same thing with the same key, fold them
into one question before the join, not after.

**Hot paths carry `ibString`.** The engine's own string (`core/fstring.h`) is a shared handle:
copying it copies a reference, not the characters. A name that reaches the runtime is taken as
`const ibString&` — `ibProcUnit::CallAsProc` / `CallAsFunc`, `ibRuntimeModuleDataObject::ExecAsProc` /
`ExecAsFunc` / `ExecAsEvent` / `ExecAsManagerEvent`. `wxString` stays only at the boundary with wx (a
control, a wx out-parameter, `wxConfigBase`). Both conversions are implicit, and each one makes a new
text, so convert at the boundary, once. `ib_clsid_hash(const ibString&)` converts to UTF-8 and allocates
on every call, so hash once per event, not once per handler.

- **A getter of an `ibString` member returns `const ibString&`** — not even the reference count is
  touched. Only when the member IS an `ibString`: over any other type the reference is to a temporary
  (`ibTranslateCode::GetBuffer` over a `std::wstring`, 147 crashing tests, 2026-10-27), which the build
  now refuses (C4172 is an error, see [portability.md](portability.md) §1.9).
- **A `wxString`'s `mb_str()` is not a buffer of its own** — it points into the string it came from. Over
  a temporary (`wxString(text).mb_str(conv)`) it is gone before it is read. Text into bytes goes
  through the converter itself: `conv.cWC2MB(text.wc_str(), wxNO_LEN, &length)` — the wide text's
  own length, which is not `Len()` where `wchar_t` is four bytes ([portability.md](portability.md) §1.5b′).

---

## 7. Finding a defect

**Find who prints the line before changing anything.** If a rerun prints exactly the same
output, the fix went to the wrong place.

**Use the technology journal in a Debug build**, with a line at every step of the road in
question. Release does not write it.

**"It used to work" is a question for `git log`**, not for reasoning.

**Proving absence takes a second method.** "I didn't find it" is not "it isn't there": search
both spellings, both layers (backend and frontend), and the last week of history.

---

## 8. Documentation

**`docs/` is public**: these rules, the build, portability, architecture, the context file for
assistants, release notes. **Design documents anyone may read go in `docs/public/`** — how a
subsystem works, why an interface has its shape, what a mechanism guarantees; its README says
what belongs there. **`docs/private/` is a private submodule** with arcs in progress, plans and
whatever stays inside the organisation; it opens for members and is empty for everyone else.
Links into it from code and from public documents will not open for you. That is expected, and
nothing in the build depends on it.

A document does not go to `private/` because it is unfinished — only because its contents are
ours alone.

**Documents are written in English**, and a document that describes code changes in the same
push as the code.

**A design document states the need, not our status.** "The engine cannot do X yet" goes stale
the day X lands; "a report needs X, because …" stays true.

---

## 9. Working with an assistant

Changes written with an AI assistant follow the same rules and the same review. Its context is
[CLAUDE.md](../CLAUDE.md), and [ai-context.md](ai-context.md) if it generates metadata or
scripts. Give it [where-it-lives.md](where-it-lives.md) before its first edit: it writes a second
road more readily than a person, because the first one is not in front of it. The MCP server inside
the studio lets it build and run an application itself; see
[CLAUDE.md](../CLAUDE.md#running-it--and-the-door-an-assistant-comes-in-through). Check what it
claims by running it, and keep its attribution lines out of commits.
