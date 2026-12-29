#ifndef _IB_SCRIPT_COMPLETE_H_
#define _IB_SCRIPT_COMPLETE_H_

////////////////////////////////////////////////////////////////////////////
//	Description : the VALUE an expression has arrived at, at a caret
////////////////////////////////////////////////////////////////////////////
//
// WHAT THE EDITOR IS ACTUALLY ASKING after a dot. Not "what type is this" and not "what does the
// grammar allow here" — it holds a VALUE and asks that value what it offers, which is why a type a
// plugin registered answers exactly as well as a built-in one.
//
// ⭐⭐ AND IT IS THE SAME COMPILER, NOT A SECOND READER. The text is compiled — tolerantly, so a
// refusal ends its declaration rather than the module — and the walk then steps over the
// INSTRUCTIONS that compile produced. `Catalogs.Goods.` emits "read the scope member Catalogs" and
// "get the attribute Goods" before the trailing dot refuses, so what the caret stands on is already
// there to be read. Nothing re-reads the text, and nothing re-implements the language: this is the
// arc's whole point — one place to fix, and the editor cannot drift from the compiler because it IS
// the compiler (compiler-ast-arc.md § Update 2026-09-07).
//
// ⚠ IT MAY EXECUTE, AND THE LINE IS DRAWN IN ONE SENTENCE: a method on a value that is already in
// hand may be called; a BARE NAME call is a user function and is never run. That is the rule the
// reverted arc arrived at too, and it is a rule rather than a list of opcodes because a list has to
// be kept in step with the language and a rule does not. Arguments are passed as empty slots — the
// methods this reaches (Select, Get, CreateItem …) answer with their SHAPE regardless, and
// evaluating an argument would mean running arbitrary code for a question the editor asked
// speculatively.
//
// 🛑 A PLATFORM FUNCTION IS NOT RUN IN THE STUDIO, and that is a wall somebody built on purpose,
// not a gap here: `ibValueSystemFunction::CallAsFunc` opens with `if (!appData->StudioMode())`,
// because the studio has no runtime. So a chain that passes through `CurrentDate()`,
// `String(x)` or `GetSharedTemplate(…)` ends there while designing, and the same walk answers it
// where a runtime exists. Measured 2026-09-07: this accounts for most of what still refuses in real
// modules — and the walk reaches the call correctly, resolves the receiver (SystemManager), finds
// the method and its arity; the dispatcher declines. Do not look for the defect in the walk.
//
// ⭐⭐ …BUT A USER FUNCTION IS STILL WALKED THROUGH, and the difference is the whole point: running
// it and READING it are not the same act. `v = B(); v.` is answered by stepping into B's
// instructions, finding what B returns and resolving THAT — one level down, in B's own frame, with
// nothing executed. So `A calls B, and I have B's value` holds all the way down a chain of calls
// (Max, 2026-09-07: *"that way I can literally compute the whole cycle"*), while the rule above
// still stands: nothing user-written is ever run.
//
////////////////////////////////////////////////////////////////////////////

#include "backend/compiler/value.h"   // a branch HOLDS its value, and holding it is owning it
#include "backend/backend_diagnostic.h"   // ibDiagnostic - what ibCheckMembers answers with

#include <vector>

class ibValueMetaObject;

// ⭐⭐ WHERE A NAME CAME FROM — and it is READ, not stamped. Every distinction below is already two
// facts the bytecode carries: the entry's KIND (ibVarKind / ibFnKind — local, export, external,
// context, a context's property) and WHICH module of the chain held it. The precompiler carried an
// enum of its own, set by hand at fourteen injection sites; that enum said the same thing a second
// time, and a second saying is a thing to keep in step.
//
// WHY IT IS ANSWERED AT ALL: most of these names are identical at every caret in every module of
// every application. The few that make THIS place different are what somebody is looking for, and
// without the origin they sit in the middle of the alphabet indistinguishable from `Chars`.
enum class ibNameOrigin {
	Declared = 0,   // written in this text — a `var`, a function, a parameter
	Platform,       // the manager's context: Catalogs / Documents / Enumerations, and the system functions
	Global,         // the manager's extern map: global constants, shared modules reachable by name
	Context,        // a context bind on this module's descriptor: ThisObject / ThisForm
	Bound,          // an export or local bind: RegisterRecords / Filter / DataSource / a constant's Value
	Member,         // the object's own surface: its attributes and tabular sections
	Inherited,      // exported by a module ABOVE this one in the descriptor chain

	// ⭐⭐ A WORD OF THE LANGUAGE ITSELF, which is not a name of anything and so had no origin to
	// come from. It is here because a query can be written entirely in keywords — `from o in X where
	// … select …` — and a reader who is only ever offered NAMES has to already know the clause it is
	// about to type. Max, 2026-09-08: *"so that every LINQ keyword can be used simply as a keyword"*
	// — the keyword form is the intended way to write a query, not a sugar coating over the
	// methods, so the completion has to know it as a first-class answer.
	//
	// ⚠ It says WHAT the entry is, in the same field that says where every other entry came from,
	// because to a reader both answer one question: "may I write this here, and what is it?" The
	// alternative — a second boolean beside the origin — would make every consumer ask twice.
	Keyword,
};

// One name in scope. `m_local` is deliberately NOT an origin: origin says where the name came FROM,
// local says it belongs to the body the caret stands in rather than to the module. Folding one into
// the other would make a frame position look like a source.
//
// ⭐ ACCESS RIDES BESIDE THE ORIGIN FOR THE SAME REASON. Exported and protected say WHO MAY WRITE
// this name, not where it came from — a protected function of the module above and an exported one
// arrive from the same place and differ only in how far they reach. Both are read off the entry's
// kind (ibVarKind / ibFnKind), so neither is a second saying of anything.
struct ibCaretName {
	ibString     m_name;
	ibString     m_signature;              // callables only — the call form, built from the declared parameters
	ibNameOrigin m_origin = ibNameOrigin::Declared;
	bool         m_callable = false;
	bool         m_returnsValue = false;   // a procedure where a value is wanted is a compile error
	bool         m_exported = false;
	bool         m_protected = false;      // visible to the modules below, not to the application
	bool         m_local = false;
};

// ⭐⭐ ONE BRANCH OF THE ANSWER: what the path arrived at, and BY WHICH ROAD — in the same words the
// name list uses, because it is the same question asked one hop further along.
//
// The origin is READ OFF THE STEP that produced the value, never decided afterwards by looking at
// what came out: the step is the only place that still knows. `Documents.GoodsIssue` and a form's
// `ThisForm` and a document's own `Warehouse` all arrive as values that describe themselves
// identically — a manager, a form, a reference — while the difference a reader wants is WHOSE they
// are: the platform's, this module's binding, or the application object's own data.
//
//   Member   — the METADATA declares this field on the owner (an attribute, a dimension, a resource)
//   Bound    — the module's own: an export or a native bind (ThisObject.RegisterRecords, Filter)
//   Context  — a context handle of the module the caret stands in (ThisObject / ThisForm)
//   Platform — the value's built-in surface, identical in every application
//
// 🛑 A BRANCH IS BUILT WHERE IT WILL LIVE. A copy of an ibValue that holds an object points AT THE
// SOURCE and takes a reference on it (value.cpp, Copy) — so a branch assembled in a local and then
// pushed would point at a stack slot. The owning constructor is here for exactly that reason: the
// value is made IN the element, from the pointer, and never travels.
struct ibCaretValue {
	ibCaretValue() = default;
	ibCaretValue(ibValue* owned, ibNameOrigin origin)
		: m_value(owned), m_origin(origin) {}

	ibValue      m_value;
	ibNameOrigin m_origin = ibNameOrigin::Platform;
};

// The value the expression at `caret` arrived at, or false when the caret stands on nothing that
// resolves — an empty module, a name the application does not know, a step the walk refuses.
//
// `moduleObject` is the module the text LIVES IN, and it is PASSED rather than reached for: several
// applications can be open and the active one is not necessarily the caller's. It is the whole
// context — its own bindings (ThisObject, the object's own names) and, through its parent chain,
// the shared modules and the globals. A caller with no module in mind emulates one carrying the
// text (ibScratchModule, mcpToolComplete.cpp); null answers about the bare language, which is the
// most that can honestly be said about a text with no home.
// ⭐⭐ AND THE BREAK COMES BACK. `outRefusal` is what the compile refused, one line per refusal with a
// position on each — enough to see roughly where the chain stopped. A refusal used to travel on an
// exception and reach the caller that way; a tolerant compile raises nothing, so it is handed back
// instead (Max, 2026-09-07: *"only the break you must return back to yourself"*).
//
// An EMPTY string with a false return is itself an answer: the text compiled and the WALK stopped,
// which is a different fault from a text that would not compile.
// ⭐⭐ AND IT IS A LIST, BECAUSE A PATH CAN ARRIVE AT MORE THAN ONE THING. A field declared with a
// COMPOSITE type is one name in the text and several things to walk into, so the branches are
// computed SIDE BY SIDE and all of them come back (Max, 2026-09-08: *"there you have to compute in
// parallel"*). The set WIDENS at such a field and NARROWS at every field after it — a branch that
// has not got the next one drops out, which is what makes the end of a long path unambiguous again:
//
//     value(composite) . field1(both have it) . field2(also) . field3(only one, so one remains)
//
// Two references are two answers; two dates are two dates. A dropdown merges them and a caller that
// means to step further picks one — but neither is made to guess which branch it was given.
//
// Empty with a false return means nothing resolved; one entry is the ordinary case.
BACKEND_API bool ibValueAtCaret(const ibString& text, unsigned int caret,
	const ibValueMetaObject* moduleObject, std::vector<ibCaretValue>& outValues,
	ibString* outRefusal = nullptr);

// ONE DECLARED TYPE OF A FIELD: the class the metadata registered, and the name a script writes for
// it. Both, because the two readers want different halves and neither can recover the other's — a
// caller listing names cannot turn a class id into `CatalogRef.Counterparties` without the same
// lookup, and the walk cannot make a value out of a name.
//
// 🛑 THE NAME IS ASKED OF WHOEVER REGISTERED THE TYPE. `ibValue::GetNameObjectFromId` goes through
// the PLATFORM registry, which does not know application types at all — and it does not answer
// "no", it THROWS (`Object with id '…' is not exist`, valueFactory.cpp). Measured 2026-09-08: it
// took out every chain whose object had a reference attribute.
struct ibFieldType {
	ibClassId m_class = 0;
	ibString  m_name;
};

// ⭐⭐ WHAT A FIELD IS DECLARED AS — and it is the SAME question the walk asks when it widens, so it
// is asked in one place. A reader listing what an object offers wants the type beside each name;
// the walk wants the types to make a branch out of each. Two callers, one lookup: a composite field
// answers with several types here and becomes several branches there, and neither can drift.
//
// 🛑 ASKED OF THE METADATA, NEVER OF THE VALUE. A live object builds its source explorer on demand
// and that reaches the DATABASE — for an object with no record yet it throws and leaves the object
// half-built, so the next question about it throws too, outside any guard (measured 2026-09-08: it
// cost three working chains and a wrong revert). The declaration was never the instance's to hold.
//
// False when the owner is not a thing with fields of its own, or has no such field — a platform
// property rather than a declared one. `moduleObject` is the door to the metadata, as above.
BACKEND_API bool ibFieldTypesOf(const ibValueMetaObject* moduleObject, const ibValue& owner,
	const ibString& field, std::vector<ibFieldType>& outTypes);

// ⭐ THE OTHER HALF OF THE SAME QUESTION, off the same compile: what may be written HERE when the
// caret is not after a dot — every name in scope at that point. The two doors differ in what they
// read out of one artefact, not in how they read the text: a PATH is walked over the instructions,
// a LIST is read off the symbol tables of the same bytecode and of the modules above it.
//
// The declaration gate needs no rule of its own: every named local carries the source position of
// its declarator, so "written below the caret" is a comparison rather than a second bookkeeping
// pass. `moduleObject` means what it means above.
//
// ⭐⭐ AND THE LIST IS WHAT THE RUNTIME ITSELF SEES — asked the way the runtime asks it. Reaching a
// module above the caret is a CROSS-BYTECODE lookup, and `ibByteCode::FindVariable` settles that in
// one line (`if (v.IsLocal()) return false;`, and `FindFunction` the same for calls): a parent's
// own PRIVATE local is not a name that can be written here, while its exports and its PROTECTED
// are — protected exists precisely to be visible to the modules below. So the answer is locals,
// globals, the parent's exports and its protected, which is the ladder as the language draws it
// (Max, 2026-09-07). Listing more than that would offer names that cannot compile, and a completion
// list that suggests an error is worse than one that says nothing.
BACKEND_API bool ibNamesAtCaret(const ibString& text, unsigned int caret,
	const ibValueMetaObject* moduleObject, std::vector<ibCaretName>& outNames);

// WHERE A NAME IS DECLARED — the place "go to definition" sends a person to, in the three fields a diagnostic names a
// place by (backend_diagnostic.h), and counted as it counts.
struct ibCaretDefinition {
	ibString     m_docPath;    // the module's guid, what the studio opens a module by; empty for a text with no module
	ibString     m_fileName;   // the external file (an external report or data tool); empty for the application's own
	unsigned int m_line = 0;   // 1-based, as a message's line
};

// ⭐ THE TWO DOORS ABOVE, ASKED FOR ONE NAME: the procedure or function the caret stands on (anywhere in the name),
// and where it is declared. A NAME is looked for where its call finds it — up the ladder ibNamesAtCaret walks, nearest
// first; a name AFTER A DOT is the value's, so it is looked for in the module that value's procedures come from (an
// object's, a form's, a shared module's; a manager's manager module).
//
// False when there is nowhere to go: the platform's own (a system function, a method of ThisObject), a name nothing
// declares, a variable. `moduleObject` means what it means above.
BACKEND_API bool ibDefinitionAtCaret(const ibString& text, unsigned int caret,
	const ibValueMetaObject* moduleObject, ibCaretDefinition& outDefinition);

// ⭐⭐ WHAT THE COMPILER UNDERSTOOD ABOUT A QUERY — the third question off the same artefact.
//
// A LINQ query is not a call a reader can look up; it is a SHAPE: which names it binds and where
// they came from, which columns the answer will have, whether it groups, whether it orders. All of
// that is what the compiler works out while it reads the query, and since 2026-09-08 it KEEPS it —
// the tree lives in the compiler's own bytecode (byteCodeLINQ.h) and is not part of the base type
// the runtime and the AOT cache hold.
//
// Max, on why it is handed out: *"you can now build a LINQ query in context — build along it as
// along a tree, you have everything now"*, and *"a model of access, so that we can write a query
// constructor in LINQ later"*. Writing a query becomes READING what is already bound instead of
// guessing at it.
//
// ⭐ IT LIVES HERE AND NOT BESIDE THE SYNTAX CHECK, because the half that makes it worth having is
// the walk over the instructions that is already in this file. A binding is a cell of the tape; ask
// the walk what fills that cell and the answer is a SAMPLE of the row — which is exactly what the
// caret's own question asks one hop further along. Two doors, one machine, and neither can drift.
struct ibQueryOutlineBinding {
	ibString m_name;          // as the person wrote it
	ibString m_origin;        // "from" · "let" · "join" · "group" · "restrict"
	// The frame cell the row lives in — the same number the instructions carry. Declared as the
	// operand's own width (`wxLongLong_t`, byteCode.h) rather than a `long`, so the number that
	// travels is the number that was written.
	long long m_rowCell = 0;

	// ⭐⭐ WHAT THIS NAME OFFERS — the row's own fields, read by asking the source for a sample of
	// what it yields, exactly as a `foreach` variable is answered after a dot. Empty when the source
	// is not resolvable while designing (a platform call in the way, no application open), which
	// is a smaller answer rather than a wrong one.
	//
	// ⚠ ALWAYS EMPTY FOR A `restrict`, and for a structural reason rather than a missing feature: a
	// restriction's names are LAMBDA PARAMETERS — one set per clause — with no cell of the frame to
	// resolve, and what fills them is decided by the pipeline verb that receives the lambda. The
	// names, their origins and the text are what a restriction has to give, and it gives them.
	std::vector<ibString> m_offers;
};

struct ibQueryOutline {
	std::vector<ibQueryOutlineBinding> m_bindings;
	std::vector<ibString>              m_columns;    // what the answer's table will be made of

	// WHICH OF THE TWO THINGS THIS IS — a query, or a `restrict` that narrows one. Said outright
	// rather than left to be inferred from "it has no columns", which is also true of a query the
	// compiler stopped reading halfway.
	bool     m_isRestrict      = false;

	bool     m_groups          = false;
	ibString m_groupInto;                            // empty unless `group … into <name>`
	bool     m_orders          = false;
	// One per ordering key, in the order written: whether that key runs descending. Each key has its own
	// way (`orderby a, b descending, c`), so one flag for the query could only have said one of them.
	std::vector<bool> m_orderKeysDescending;

	// ⭐⭐ AND THE QUERY ITSELF, as it was written — the exact stretch of text the compiler read to
	// arrive at everything above, with the two character positions that bracket it.
	//
	// Structure alone cannot be written back out: "it filters" is not "it filters by this". So the
	// text is not regenerated from the structure, it is HANDED BACK — the compiler noted where the
	// query began and where it ended (byteCodeLINQ.h), and those numbers are what make editing a
	// query and re-reading its shape one loop rather than two representations to keep in step.
	ibString     m_text;
	unsigned int m_textFrom = 0;
	unsigned int m_textTo   = 0;
};

// The text is compiled and thrown away, the same way the two doors above compile it, and it is
// compiled TOLERANTLY: somebody writing a query is mid-text by definition, and the queries read
// before a refusal are still what the compiler understood.
//
// `metaData` is the application the snippet is judged inside — passed, never reached for, since
// several can be open. Null answers about the bare language.
BACKEND_API std::vector<ibQueryOutline> ibOutlineScriptQueries(const ibString& text,
	const ibString& moduleName = ibT("module"),
	const class ibMetaData* metaData = nullptr);

// ⭐⭐ A MEMBER THE RECEIVER HAS NOT GOT — a method called, a property read or written: the fourth question off the same
// compile, and the one a compile cannot ask, for a member is looked up by name when it RUNS. So
// `Catalogs.Products.CreateElement()` compiled and failed only at run time (#646), and `Goods.CurrentRow` — a table's
// word said of a document's section — as its form opened (2026-12-25). The walk knows the receiver, so it is asked.
//
// 🛑 ONLY WHERE THE ANSWER IS SURE, because a check that refuses good code is worse than none:
//   - the receiver is READ AS A MEMBER (`Catalogs.Products.`, `ThisObject.Ref.`), is the object the module is of
//     (`ThisObject.`), or a shared module by its name — one that came out of a call is passed by, so the check never runs a query to find out what a method returned;
//   - it is an application's own value — a manager, an object, a reference, a tabular section, a shared module — whose members are all
//     known while designing, its module's exports included (read off the text, moduleInfo.h). A form's control is not
//     one: a field's view brings properties of its own, and a script may give the field another view;
//   - the call is not a bare platform one (`Write()` in an object module), whose receiver slot nobody wrote.
// The text is the module's, `moduleObject` the module it lives in — as for ibValueAtCaret. Empty means nothing to
// say, which includes a text that does not compile: that is the compiler's to report.
BACKEND_API std::vector<ibDiagnostic> ibCheckMembers(const ibString& text,
	const ibValueMetaObject* moduleObject);

#endif
