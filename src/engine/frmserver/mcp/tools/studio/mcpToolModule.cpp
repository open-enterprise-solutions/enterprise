////////////////////////////////////////////////////////////////////////////
//	Description : changing part of a module without rewriting it
////////////////////////////////////////////////////////////////////////////
//
// 🛑 WRITING A WHOLE MODULE TO CHANGE ONE LINE IS NOT A COST, IT IS A HAZARD. `module_write`
// replaces the text with whatever the caller remembers — so anything a PERSON edited in the
// studio since that text was read is gone, silently, and the answer says "written: true".
// Nobody finds out until the change they made is missing.
//
// ⭐ A PATCH CANNOT DO THAT, and that is the whole point: it names the text it expects to replace.
// If the module has moved on, the fragment is not there and the patch REFUSES — the collision that
// a whole-file write cannot even detect becomes an ordinary, readable answer.
//
// ⚠ AND IT REFUSES ON AMBIGUITY TOO. A fragment occurring twice would be an edit to whichever one
// the search happened to reach first, which is a coin toss dressed as an edit. Say more of the
// surrounding text and it becomes a single place.
//
// The compiler still judges the result, exactly as it does for a whole write: a patch that applies
// cleanly and produces code that does not compile is reported with its diagnostics, not stored
// quietly.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"
#include "frmserver/mcp/tools/mcpToolQuery.h"   // ibMcpCheckQuery — a query's text held to the application

#include "backend/backend_mainFrame.h"       // the window, drawn again over what was written
#include "backend/metaCollection/metaIntrospect.h"
#include "backend/compiler/scriptCheck.h"   // ibCheckModule — the verdict the studio's Syntax gives
#include "backend/compiler/compileCode.h"   // ibTranslateCode, in the application's syntax — the words of a text
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/partial/commonObject.h"   // the items a catalog or a chart declares
#include "backend/metaCollection/metaTemplateObject.h"      // a report's composer — the parameters it has
#include "backend/metadataSerialization.h"   // ibDeserializeValue — a declared item's code
#include "backend/metadataApplication.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace {

// A module's text as its words, in the application's syntax: what the two looks below read.
struct ibModuleWords {
	explicit ibModuleWords(const ibString& text) : m_lexem(ibCompileCode::GetCodeStyle())
	{
		m_lexem.SetLexemMode(ibLexemMode::Editing);
		m_lexem.Load(text);
		m_lexem.Translate();
	}
	size_t GetCount() const { return m_lexem.GetLexCount(); }
	const ibLexem& GetAt(size_t at) const { return m_lexem.GetLexAt(at); }
	bool IsSign(size_t at, ibChar sign) const { return at < GetCount() && GetAt(at).m_lexType == DELIMITER && GetAt(at).m_numData == sign; }
	bool IsText(size_t at) const { return at < GetCount() && GetAt(at).m_lexType == CONSTANT && GetAt(at).m_valData.GetType() == ibValueTypes::TYPE_STRING; }
	bool IsKey(size_t at, int key) const { return at < GetCount() && GetAt(at).m_lexType == KEYWORD && GetAt(at).m_numData == key; }
	bool IsName(size_t at, const ibString& name) const { return at < GetCount() && GetAt(at).m_lexType == IDENTIFIER && GetAt(at).m_valData.GetString().IsSameAs(name, false); }
	ibTranslateCode m_lexem;
};

// ⭐ A QUERY LIVES INSIDE A STRING, so a module that names a table nobody has compiled clean, and said so only when the line ran - and
// an assistant loaded the application again to learn it (Max, 2026-12-30). A text written whole, `new Query("SELECT …")` or
// `q.Text = "SELECT …";`, is held to what query_check holds it to; one put together of parts is known when it runs.
std::vector<ibDataValue> GetRefusedQueries(const ibModuleWords& words, const ibMetaData* metaData)
{
	std::vector<ibDataValue> refused;
	for (size_t at = 1; at < words.GetCount(); ++at) {
		const bool made = words.IsName(at, ibT("Query")) && words.IsSign(at + 1, ibT('(')) && words.IsText(at + 2) && words.IsSign(at + 3, ibT(')'));
		const bool set = words.IsName(at, ibT("Text")) && words.IsSign(at - 1, ibT('.')) && words.IsSign(at + 1, ibT('='))
			&& words.IsText(at + 2) && !words.IsSign(at + 3, ibT('+'));
		if (!made && !set)
			continue;
		const ibString text = words.GetAt(at + 2).m_valData.GetString();
		if (!ibString(text).Trim(false).Left(6).IsSameAs(ibT("SELECT"), false))   // a caption set by code, a query of no text yet
			continue;
		ibQueryPackage package;
		const ibMcpQueryRefusal refusal = ibMcpCheckQuery(text, metaData, package);
		if (refusal.m_complaint.IsEmpty())
			continue;
		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
		entry->AddField(ibT("line"), ibDataValue::Int((std::int64_t)words.GetAt(at).GetLine()));
		entry->SetValue(ibT("stage"), refusal.m_stage);
		entry->SetValue(ibT("problem"), refusal.m_complaint);
		refused.push_back(ibDataValue::Child(entry));
	}
	return refused;
}

// ⭐ AN ITEM CALLED BY ITS CODE IN QUOTES - `FindByCode("631")`, `Account.Code == "23"` - is told of as it is written, with the
// predefined item that has the code where one is declared. An assistant that has this program and nothing else is told here
// or nowhere (Max, 2026-12-30); why, and what to write instead, is the corpus's (`predefined`).
std::vector<ibDataValue> GetQuotedCodes(const ibModuleWords& words, const ibMetaData* metaData)
{
	std::vector<ibDataValue> quoted;
	for (size_t at = 1; at < words.GetCount(); ++at) {
		if (!words.IsSign(at - 1, ibT('.')))
			continue;
		// `==` and `!=` are two signs each; one `=` gives an item its code, which is no comparison
		const bool sought = words.IsName(at, ibT("FindByCode")) && words.IsSign(at + 1, ibT('(')) && words.IsText(at + 2) && words.IsSign(at + 3, ibT(')'));
		const bool compared = words.IsName(at, ibT("Code")) && (words.IsSign(at + 1, ibT('=')) || words.IsSign(at + 1, ibT('!')))
			&& words.IsSign(at + 2, ibT('=')) && words.IsText(at + 3);
		if (!sought && !compared)
			continue;

		const ibString code = words.GetAt(at + (sought ? 2 : 3)).m_valData.GetString();
		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
		entry->AddField(ibT("line"), ibDataValue::Int((std::int64_t)words.GetAt(at).GetLine()));
		entry->SetValue(ibT("code"), code);
		for (const auto owner : metaData->GetRootMetaObject()->GetAnyArrayObject<ibValueMetaObjectRecordDataHierarchyMutableRef>())
			for (const ibPredefinedItemDescription& item : owner->GetPredefinedValueArray())
				if (!item.m_code.IsEmpty() && ibDeserializeValue(item.m_code.m_value, metaData).GetString() == code)
					entry->SetValue(ibT("predefined"), owner->GetFullName() + ibT(".") + item.m_name);
		quoted.push_back(ibDataValue::Child(entry));
	}
	return quoted;
}

// ⭐ A PARAMETER HANDED TO A REPORT THAT HAS NONE OF THAT NAME - `Object.Main.SetParameter("At", Day)` where the composer takes
// `Day` - raises as the report's form opens, and nothing said so while it was written: 21 report of 113 would not open
// (Max, 2026-12-30). The composer is a template of the object the module is of, by the name before the call.
std::vector<ibDataValue> GetStrayParameters(const ibModuleWords& words, const ibValueMetaObject* module)
{
	std::vector<ibDataValue> stray;
	for (size_t at = 2; at < words.GetCount(); ++at) {
		if (!words.IsName(at, ibT("SetParameter")) || !words.IsSign(at - 1, ibT('.')) || !words.IsSign(at + 1, ibT('(')) || !words.IsText(at + 2)
			|| words.GetAt(at - 2).m_lexType != IDENTIFIER)
			continue;
		const ibString composerName = words.GetAt(at - 2).m_valData.GetString();
		const ibString name = words.GetAt(at + 2).m_valData.GetString();
		const ibValueMetaObjectTemplateBase* composer = nullptr;
		for (const ibValueMetaObject* owner = module->GetParent(); owner != nullptr && composer == nullptr; owner = owner->GetParent())
			composer = owner->FindAnyObjectByFilter<ibValueMetaObjectTemplateBase>(composerName);
		if (composer == nullptr || composer->GetTemplateDesc().GetType() != ibTemplateType::Composer)
			continue;
		ibString known;
		bool found = false;
		for (const ibParameterDescription& parameter : composer->GetTemplateDesc().GetCompositionDesc().m_parameters) {
			found = found || parameter.m_name.IsSameAs(name, false);
			known << (known.IsEmpty() ? ibT("") : ibT(", ")) << parameter.m_name;
		}
		if (found)
			continue;
		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
		entry->AddField(ibT("line"), ibDataValue::Int((std::int64_t)words.GetAt(at).GetLine()));
		entry->SetValue(ibT("parameter"), name);
		entry->SetValue(ibT("itHas"), known);
		stray.push_back(ibDataValue::Child(entry));
	}
	return stray;
}

// ⭐ A SHARED MODULE'S NAME TAKEN FOR A VARIABLE - `papers = new Array();` beside a module Papers - compiles, and raises as the line runs
// in words about types: the name is the module's wherever nothing of that name is declared. A parameter and a `var` are declared.
std::vector<ibDataValue> GetTakenNames(const ibModuleWords& words, const ibMetaData* metaData)
{
	std::vector<ibDataValue> taken;
	std::set<ibString> declared;
	for (size_t at = 0; at < words.GetCount(); ++at) {
		if (words.IsKey(at, KEY_FUNCTION) || words.IsKey(at, KEY_PROCEDURE)) {
			declared.clear();
			for (++at; at < words.GetCount() && !words.IsSign(at, ibT(')')); ++at)
				if (words.GetAt(at).m_lexType == IDENTIFIER)
					declared.insert(words.GetAt(at).m_valData.GetString().Lower());
			continue;
		}
		if (words.IsKey(at, KEY_VAR)) {
			for (++at; at < words.GetCount() && !words.IsSign(at, ibT(';')) && !words.IsSign(at, ibT('=')); ++at)
				if (words.GetAt(at).m_lexType == IDENTIFIER)
					declared.insert(words.GetAt(at).m_valData.GetString().Lower());
			continue;
		}
		if (words.GetAt(at).m_lexType != IDENTIFIER)
			continue;
		const bool begins = at == 0 || words.IsSign(at - 1, ibT(';')) || words.IsSign(at - 1, ibT('{')) || words.IsSign(at - 1, ibT('}'))
			|| words.IsKey(at - 1, KEY_THEN) || words.IsKey(at - 1, KEY_DO) || words.IsKey(at - 1, KEY_ELSE) || words.IsKey(at - 1, KEY_TRY) || words.IsKey(at - 1, KEY_EXCEPT);
		const bool given = begins && words.IsSign(at + 1, ibT('=')) && !words.IsSign(at + 2, ibT('='));
		const size_t loop = at > 0 && words.IsSign(at - 1, ibT('(')) ? 2 : 1;   // the word that opens a loop, before its bracket
		const bool walked = at >= loop && (words.IsKey(at - loop, KEY_FOREACH) || words.IsKey(at - loop, KEY_FOR));
		if (!given && !walked)
			continue;
		const ibString name = words.GetAt(at).m_valData.GetString();
		if (declared.count(name.Lower()) > 0 || metaData->GetRootMetaObject()->FindAnyObjectByFilter<ibValueMetaObjectSharedModule>(name) == nullptr)
			continue;
		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
		entry->AddField(ibT("line"), ibDataValue::Int((std::int64_t)words.GetAt(at).GetLine()));
		entry->SetValue(ibT("name"), name);
		taken.push_back(ibDataValue::Child(entry));
	}
	return taken;
}

// Whether a query is executed at this word: `….Execute(`, `….ExecuteBatch(`.
bool IsExecuted(const ibModuleWords& words, size_t at)
{
	return at > 0 && words.IsSign(at - 1, ibT('.')) && words.IsSign(at + 1, ibT('('))
		&& (words.IsName(at, ibT("Execute")) || words.IsName(at, ibT("ExecuteBatch")));
}

// The routines of a text that ask the base: those that execute a query, and those that call one of them. One whose answer is
// kept (`Cached`) asks once, and is none of these.
std::set<ibString> GetAskingRoutines(const ibModuleWords& words)
{
	std::map<ibString, std::set<ibString>> calls;
	std::set<ibString> asking, kept;
	ibString routine;
	for (size_t at = 0; at < words.GetCount(); ++at) {
		if (words.IsKey(at, KEY_FUNCTION) || words.IsKey(at, KEY_PROCEDURE)) {
			routine = at + 1 < words.GetCount() ? words.GetAt(at + 1).m_valData.GetString().Lower() : ibString();
			++at;   // its own name is no call
		}
		else if (words.IsKey(at, KEY_CACHED))
			kept.insert(routine);
		else if (IsExecuted(words, at))
			asking.insert(routine);
		else if (words.GetAt(at).m_lexType == IDENTIFIER && words.IsSign(at + 1, ibT('(')) && (at == 0 || !words.IsSign(at - 1, ibT('.'))))
			calls[routine].insert(words.GetAt(at).m_valData.GetString().Lower());
	}
	for (bool grew = true; grew; ) {
		grew = false;
		for (const auto& [name, called] : calls) {
			if (asking.count(name) == 0 && std::any_of(called.begin(), called.end(),
				[&](const ibString& one) { return asking.count(one) > 0 && kept.count(one) == 0; }))
				grew = asking.insert(name).second;
		}
	}
	for (const ibString& name : kept)
		asking.erase(name);
	return asking;
}

// The words a loop repeats, from its opening to its end. Empty for one over what the text itself lists - a count to a number,
// a string split - which does not grow with the data.
std::pair<size_t, size_t> GetLoopBody(const ibModuleWords& words, size_t at)
{
	const bool braces = ibCompileCode::GetCodeStyle() == CODE_CES;
	const auto opens = [&](size_t word) { return braces ? words.IsSign(word, ibT('{')) : words.IsKey(word, KEY_DO); };
	const auto closes = [&](size_t word) { return braces ? words.IsSign(word, ibT('}')) : words.IsKey(word, KEY_ENDDO); };
	size_t from = at + 1;
	bool listed = false;
	for (; from < words.GetCount() && !opens(from); ++from) {
		if (words.IsSign(from, ibT(';')) || closes(from))
			return { 0, 0 };   // a body of one statement
		const bool counted = words.IsKey(from, KEY_TO) && from + 1 < words.GetCount() && words.GetAt(from + 1).m_lexType == CONSTANT
			&& (words.IsSign(from + 2, ibT(')')) || opens(from + 2));
		listed = listed || counted || (words.IsName(from, ibT("StrSplit")) && words.IsText(from + 2));
	}
	size_t to = from;
	for (int depth = 0; to < words.GetCount(); ++to) {
		if (opens(to))
			++depth;
		else if (closes(to) && --depth == 0)
			break;
	}
	return listed ? std::pair<size_t, size_t>(0, 0) : std::pair<size_t, size_t>(from, to);
}

// ⭐ A QUERY EXECUTED IN A LOOP asks the base once for every turn of it: a thousand lines are a thousand readings, and a closing
// of a thousand costs took eight seconds where one query took a sixth of one (Max, 2026-12-31). Told of as the module is
// written: the line that executes it, or the call of a routine - of this module, of a shared one - that does.
std::vector<ibDataValue> GetQueriesInLoops(const ibModuleWords& words, const ibMetaData* metaData)
{
	const std::set<ibString> own = GetAskingRoutines(words);
	std::map<ibString, std::set<ibString>> shared;
	const auto isAsking = [&](const ibString& moduleName, const ibString& routine) {
		const ibString key = moduleName.Lower();
		if (shared.count(key) == 0) {
			const ibValueMetaObjectSharedModule* const module =
				metaData->GetRootMetaObject()->FindAnyObjectByFilter<ibValueMetaObjectSharedModule>(moduleName);
			shared[key] = module != nullptr ? GetAskingRoutines(ibModuleWords(module->GetModuleText())) : std::set<ibString>();
		}
		return shared[key].count(routine.Lower()) > 0;
	};

	std::map<size_t, std::pair<size_t, ibString>> found;   // the word that asks: the loop it stands in, and through which routine
	for (size_t at = 0; at < words.GetCount(); ++at) {
		if (!words.IsKey(at, KEY_FOR) && !words.IsKey(at, KEY_FOREACH) && !words.IsKey(at, KEY_WHILE))
			continue;
		const std::pair<size_t, size_t> body = GetLoopBody(words, at);
		for (size_t word = body.first; word < body.second; ++word) {
			if (IsExecuted(words, word)) {
				found.emplace(word, std::make_pair(at, ibString()));
				continue;
			}
			if (words.GetAt(word).m_lexType != IDENTIFIER || !words.IsSign(word + 1, ibT('(')))
				continue;
			const ibString routine = words.GetAt(word).m_valData.GetString();
			if (!words.IsSign(word - 1, ibT('.'))) {
				if (own.count(routine.Lower()) > 0)
					found.emplace(word, std::make_pair(at, routine));
			}
			else if (word >= 2 && words.GetAt(word - 2).m_lexType == IDENTIFIER && !words.IsSign(word - 3, ibT('.'))) {
				const ibString moduleName = words.GetAt(word - 2).m_valData.GetString();
				if (isAsking(moduleName, routine))
					found.emplace(word, std::make_pair(at, moduleName + ibT(".") + routine));
			}
		}
	}

	std::vector<ibDataValue> asked;
	for (const auto& [word, place] : found) {
		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
		entry->AddField(ibT("line"), ibDataValue::Int((std::int64_t)words.GetAt(word).GetLine()));
		entry->AddField(ibT("loop"), ibDataValue::Int((std::int64_t)words.GetAt(place.first).GetLine()));
		if (!place.second.IsEmpty())
			entry->SetValue(ibT("through"), place.second);
		asked.push_back(ibDataValue::Child(entry));
	}
	return asked;
}

// ⭐⭐ THE ONE WAY A MODULE IS WRITTEN — store the text, mark the application, compile it WHERE IT
// LIVES, and answer with what came of it.
//
// Both verbs in this file end here: module_write decides the text from an argument, module_patch
// decides it by replacing something inside the old text, and after that there is nothing different
// left to do. A second copy of these fifteen lines would be a second answer shape for one action,
// and the caller would have to learn both.
//
// 🛑 IT WAS CALLED AND NEVER WRITTEN. module_patch has always called `ibMcpWriteModule`, and no such
// function existed anywhere in the tree — which stood only because the file it lives in was never
// listed in backend.vcxproj and therefore never compiled (found 2026-09-01, the same day the file
// was added to the project). Adding it to the build is what asked the question.
bool ibMcpWriteModule(ibValueMetaObjectModuleBase* module, const ibString& text,
	ibDataNode& result, ibString& refusal)
{
	if (module == nullptr) {
		refusal = ibMcpText("There is no module to write to.");
		return false;
	}

	module->SetModuleText(text);
	module->GetMetaData()->Modify(true);
	// …and the tab it may be open in shows it: nobody asked for a frame, so nobody would see it until they asked for another.
	if (ibBackendDocFrame* const frame = ibSession::CurrentFrame())
		frame->RefreshFrame();

	// CHECKED WHERE IT LIVES, not as a loose string: the module sees its owner's attributes and
	// every exported name in the application, so this is the same verdict the studio's Syntax
	// control gives.
	const ibScriptCheckAnswer checked = ibCheckModule(module);

	result.AddField(ibT("written"), ibDataValue::Bool(true));

	// ⭐ HOW MUCH IS ACTUALLY IN THERE, read back from the module rather than counted off the
	// argument. "Checked and clean" is true of an EMPTY module too, so on its own it cannot tell a
	// caller whether their text arrived — this is the field that can, and it costs a getter.
	result.AddField(ibT("characters"),
		ibDataValue::Int((std::int64_t)module->GetModuleText().Length()));

	result.AddField(ibT("checked"),
		ibDataValue::Bool(checked.m_outcome == ibScriptCheckOutcome::Checked));

	// 🛑 `checked: false` IS NOT `diagnostics: []` — AND A BARE FLAG LETS IT BE READ AS ONE. Nothing
	// was compiled: no verdict was reached, and the empty diagnostics list beside it says only that
	// nobody looked. Measured on a live application, four documents answered `true` and the fifth
	// `false`, with no visible difference between them and nothing to act on.
	//
	// ⭐ AND THE REASON IS ALWAYS THE SAME ONE: a module reaches the compile cache in its owner's
	// OnAfterRunMetaObject, so a module that is not in it belongs to an object that has not been
	// RUN. That is a fact about the object, not about the text, and it is what the caller needs to
	// hear — the text IS stored either way.
	if (checked.m_outcome != ibScriptCheckOutcome::Checked)
		result.SetValue(ibT("checkedNote"),
			ibMcpText("The text is written, and NOTHING WAS COMPILED - so the empty `diagnostics` "
			  "means nobody looked, not that the module is clean. A module is compiled where it "
			  "lives, and it gets there when its owner is run; an object created but never run has "
			  "no compile module yet. Re-open the object (or apply the application) and write "
			  "again to get a verdict, and until then treat this module as unverified."));

	std::vector<ibDataValue> diagnostics;
	for (const ibDiagnostic& diagnostic : checked.m_diagnostics) {

		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
		entry->AddField(ibT("line"), ibDataValue::Int((std::int64_t)diagnostic.m_line));
		// Whose line it is: a module compiles with the global modules' text, and a broken one answers here.
		entry->SetValue(ibT("module"), diagnostic.m_moduleName);
		entry->SetValue(ibT("message"), diagnostic.m_message);
		if (!diagnostic.m_codeLine.IsEmpty())
			entry->SetValue(ibT("codeLine"), diagnostic.m_codeLine);

		diagnostics.push_back(ibDataValue::Child(entry));
	}

	result.AddField(ibT("diagnostics"), ibDataValue::Array(diagnostics));

	const ibModuleWords words(module->GetModuleText());
	if (std::vector<ibDataValue> refused = GetRefusedQueries(words, module->GetMetaData()); !refused.empty()) {
		result.AddField(ibT("queriesRefused"), ibDataValue::Array(refused));
		result.SetValue(ibT("queriesRefusedNote"),
			ibMcpText("The module compiles, and each of these lines raises when it runs: the query's text is refused by this application. query_sources and query_fields give the right names."));
	}
	if (std::vector<ibDataValue> stray = GetStrayParameters(words, module); !stray.empty()) {
		result.AddField(ibT("parametersUnknown"), ibDataValue::Array(std::move(stray)));
		result.SetValue(ibT("parametersUnknownNote"),
			ibMcpText("Each of these lines raises when it runs: the composition has no parameter of that name. `itHas` lists those it has."));
	}
	if (std::vector<ibDataValue> taken = GetTakenNames(words, module->GetMetaData()); !taken.empty()) {
		result.AddField(ibT("namesTaken"), ibDataValue::Array(std::move(taken)));
		result.SetValue(ibT("namesTakenNote"),
			ibMcpText("Each of these lines raises when it runs: the name is a shared module's of this application, whatever the case "
			  "of its letters, and what is given goes to the module and not to a variable. Call the variable otherwise."));
	}
	if (std::vector<ibDataValue> quoted = GetQuotedCodes(words, module->GetMetaData()); !quoted.empty()) {
		result.AddField(ibT("namedByCode"), ibDataValue::Array(std::move(quoted)));
		result.SetValue(ibT("namedByCodeNote"),
			ibMcpText("These lines name an item by its code in quotes. A digit mistyped there compiles and quietly finds nothing or "
			  "compares unequal; a predefined item is reached by its name and a name mistyped is refused at once. Write the "
			  "item itself - `ChartsOfAccounts.<chart>.<name>`, `Catalogs.<catalog>.<name>` - in the call, the comparison and "
			  "the function's parameter; where `predefined` is not said, none is declared: predefined_add. A section of accounts "
			  "is asked by hierarchy, not by the first digits. pattern_read {name: \"predefined\"} has the whole of it. Only a "
			  "code a person typed or a file brought is looked up by code."));
	}

	if (std::vector<ibDataValue> asked = GetQueriesInLoops(words, module->GetMetaData()); !asked.empty()) {
		result.AddField(ibT("queriesInLoops"), ibDataValue::Array(std::move(asked)));
		result.SetValue(ibT("queriesInLoopsNote"),
			ibMcpText("Each of these lines asks the base once for every turn of its loop. Ask BEFORE the loop: one query that joins "
			  "what the loop walks, sources of one shape by UNION ALL, several readings as one batch (`ExecuteBatch`) with a "
			  "temporary table they share - and in the loop take the row's part of the result. Where the loop only fills a "
			  "record set, the query can make its rows whole (`Load`). A loop over a handful that does not grow with the data "
			  "may stay. pattern_read {name: \"asking-once\"}."));
	}

	// ⭐ WHAT IT TAKES FOR THE TEXT TO RUN, said where the text was written. An application runs what the
	// base holds and keeps the bytecode it came up with, so a module written here runs nowhere yet — and a
	// restart alone brought the OLD text up with nothing said (measured 2026-09-11). The path is two calls.
	result.SetValue(ibT("toRun"),
		ibMcpText("Written here, not where it runs. An application's module runs after "
		  "app_apply (a module's text needs no single-user mode) and a restart - app_run restart: true. A "
		  "scenario is saved into the base by scenario_save and run by scenario_run. An external's: the bytes external_data_tool_save / external_report_save hands back are what the "
		  "application runs (external_data_tool_open / external_report_open there)."));
	return true;
}

using ibArg = ibMcpTool::ibMcpArgument;

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgId()
{
	static const ibArg s_a(ibT("id"), ibArg::Kind::Whole,
		// ⚠ THE MODULE'S, NOT ITS OWNER'S — the one question a caller actually has here, and the
		// sentence used to answer it with "the same one module_write takes", inside module_write.
		// metadata_properties on the object names it: ObjectModule / ManagerModule carry their own id.
		ibMcpText("The MODULE's NodeId - not the object's. metadata_properties on the owner answers with it: "
		  "ObjectModule and ManagerModule each carry an id of their own."), /*required*/ true);
	return s_a;
}

const ibArg& ArgFind()
{
	static const ibArg s_a(ibT("find"), ibArg::Kind::Text,
		ibMcpText("The exact text to replace, whitespace and all. Include enough of the surrounding "
			  "lines to make it occur only once."), /*required*/ true);
	return s_a;
}

const ibArg& ArgReplace()
{
	static const ibArg s_a(ibT("replace"), ibArg::Kind::Text,
		ibMcpText("What to put there. Empty deletes the fragment."));
	return s_a;
}

const ibArg& ArgText()
{
	static const ibArg s_a(ibT("text"), ibArg::Kind::Text,
		ibMcpText("The whole module text - this REPLACES what is there, it does not add to it "
			  "(module_patch edits a part, module_read shows what is there now). Write it in "
			  "the syntax form this application uses - syntax_search answers which one that is."),
		/*required*/ true);
	return s_a;
}

const ibArg& ArgClear()
{
	static const ibArg s_a(ibT("clear"), ibArg::Kind::Flag,
		ibMcpText("Yes, erase this module's code - required when `text` is empty, so that emptying a "
			  "module is something asked for rather than something that happens."));
	return s_a;
}

} // namespace

//---------------------------------------------------------------------------
// module_patch
//---------------------------------------------------------------------------

class ibMcpToolModulePatch : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("module_patch"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("patching the module '%s'"), ibMcpNameOf(params));
	}

	ibString GetDetail(const ibDataNode& params) const override
	{
		// WHAT IS GOING IN, shown the way the whole-write shows its text — a person watching should
		// see the change, not just that one happened.
		return ibMcpFencedExcerpt(ArgReplace().Text(params), ibT("oes"));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Replace ONE exact fragment of a module's text, leaving the rest untouched. Prefer "
			"this to module_write for anything short of a rewrite: a whole-module write silently "
			"discards whatever somebody edited in the studio since you read it, and this cannot "
			"- if the fragment is no longer there, it refuses and tells you. Refuses just as firmly "
			"when the fragment appears more than once, because then there is no single place it "
			"means. The result is compiled and the diagnostics come back, same as module_write.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgId(), ArgFind(), ArgReplace(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibValueMetaObject* object = ibMcpObjectNamed(params, refusal);
		if (object == nullptr)
			return false;

		ibValueMetaObjectModuleBase* module = ibMcpModuleOf(object, refusal);
		if (module == nullptr)
			return false;

		const ibString find = ArgFind().Text(params);

		if (find.IsEmpty()) {
			refusal = ibMcpText("Say what to replace - an empty `find` matches everywhere and nowhere.");
			return false;
		}

		const ibString before = module->GetModuleText();

		// ⭐ COUNTED, NOT JUST FOUND. "Is it there" and "is there exactly one" are different
		// questions, and only the second one licenses an edit.
		size_t occurrences = 0;
		size_t at = before.find(find);
		const size_t first = at;

		while (at != ibString::npos) {
			occurrences++;
			at = before.find(find, at + 1);
		}

		if (occurrences == 0) {
			refusal = ibMcpText("That text is not in the module. It may have been edited since you read "
				"it - read it again rather than writing the whole module over what is there now.");
			return false;
		}

		if (occurrences > 1) {
			refusal = ibString::Format(
				ibMcpText("That text appears %u times, so there is no single place it means. Include more "
				  "of the surrounding lines."), (unsigned)occurrences);
			return false;
		}

		ibString after = before;
		after.replace(first, find.length(), ArgReplace().Text(params));

		// THE SAME DOOR THE WHOLE WRITE USES, so a patched module is compiled, stored and reported
		// exactly like a written one — there is no second road here, only a different way of
		// deciding what the text should be.
		if (!ibMcpWriteModule(module, after, result, refusal))
			return false;

		result.SetValue(ibT("module"), module->GetName());
		result.AddField(ibT("replaced"), ibDataValue::Int(1));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolModulePatch);


//---------------------------------------------------------------------------
// module_read
//---------------------------------------------------------------------------
//
// 🛑⭐⭐ THE VERB THAT WAS MISSING, AND ITS ABSENCE COST A MODULE. There was a way to WRITE a module
// and a way to PATCH one, and no way to simply look at it: `module_outline` takes a TEXT, not an
// id, so "let me see what is in this module" lands on the only verb that takes an id and deals in
// module text — the writer. With an empty text a legitimate write, one call wipes it.
//
// It happened here, on 2026-09-02, to the assistant that wrote these tools: reaching for
// module_write to READ a document's posting module. Nothing was lost — the module was already
// empty, which is why the documents posted nothing — but that was luck, not design.
//
// ⭐ A WRITE WITH NO READING SIBLING INVITES EXACTLY THIS. A caller does not choose a verb out of a
// list; they reach for the one that names the thing they are holding. If the only verb that names
// a module is the one that replaces it, that is the verb they will reach for.
class ibMcpToolModuleRead : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("module_read"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("reading the module '%s'"), ibMcpNameOf(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("The text of a module, as it stands - an object module, a manager module, a "
			"shared module. Line numbers are the ones the editor and debug_breakpoint count "
			"by, so a line read here is the line a breakpoint goes on. Read before writing: "
			"module_write REPLACES the whole text, and module_patch is the one that edits a "
			"part of it.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgId(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibValueMetaObject* object = ibMcpObjectNamed(params, refusal);
		if (object == nullptr)
			return false;

		const ibValueMetaObjectModuleBase* module = nullptr;
		if (!object->ConvertToValue(module)) {
			refusal = ibString::Format(ibMcpText("'%s' is not a module."), object->GetName());
			return false;
		}

		const ibString text = module->GetModuleText();

		ibMcpSayObject(object, result);
		result.SetValue(ibT("text"), text);
		result.AddField(ibT("lines"), ibDataValue::Int(
			(std::int64_t)(text.IsEmpty() ? 0 : text.Freq('\n') + 1)));

		// 🛑⭐ WHAT THE PLATFORM WILL CALL IN HERE, which it has always known and never said. A
		// module is not a free-form file: the platform calls handlers in it BY NAME, with a fixed
		// argument list, and a handler spelled any other way is simply never reached - written,
		// saved, correct and dead. The studio's editor pre-fills them from exactly this table,
		// so a person gets the skeleton for free and a caller writing through this door got
		// nothing at all.
		//
		// It cost a whole detour on 2026-09-09: a command module was written, saved and applied
		// before its handler's name (`CommandProcessing`) was found by reading the ENGINE'S OWN
		// SOURCE - which is not a road a caller of this door has.
		//
		// ⭐ AND IT IS THE SAME TABLE FOR EVERY KIND. A form's BeforeOpen / OnOpen / ChoiceProcessing,
		// the application module's BeforeStart, a command's CommandProcessing: one reader, so a
		// kind that grows a handler tomorrow answers here without this verb being touched.
		std::vector<ibDataValue> handlers;

		ibStandartProcedureList procedures;
		module->GetStandartProcedures(procedures);
		for (const ibStandartProcedure& procedure : procedures) {

			const ibString& name = procedure.m_name;
			if (name.IsEmpty())
				continue;

			const std::vector<ibString>& args = procedure.m_args;
			const bool isFunction = procedure.m_contentType == ibContentHelper::eFunctionHelper;

			// The CALL FORM, not the name alone: the argument list is part of the contract, and a
			// handler declared with the wrong arity is as unreachable as one misnamed.
			ibString signature = name + ibT("(");
			for (size_t argIdx = 0; argIdx < args.size(); ++argIdx) {
				if (argIdx > 0)
					signature += ibT(", ");
				signature += args[argIdx];
			}
			signature += ibT(")");

			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			entry->SetValue(ibT("name"), name);
			entry->SetValue(ibT("declare"),
				(isFunction ? ibT("Function ") : ibT("Procedure ")) + signature);
			entry->AddField(ibT("returnsValue"), ibDataValue::Bool(isFunction));

			handlers.push_back(ibDataValue::Child(entry));
		}

		if (!handlers.empty()) {
			result.AddField(ibT("handlers"), ibDataValue::Array(handlers));
			result.SetValue(ibT("handlersNote"),
				ibMcpText("The platform calls these in this module, by these names and with these "
				  "arguments. A handler spelled otherwise is never reached - it is not an error, "
				  "it simply never runs. Declaring one is optional; declaring it wrongly is the "
				  "failure that leaves no trace."));
		}

		// ⭐ AN EMPTY MODULE IS AN ANSWER, and one worth spelling out: it looks exactly like a
		// module whose code failed to arrive, and the difference decides what to do next.
		if (text.IsEmpty())
			result.SetValue(ibT("note"),
				ibMcpText("This module is empty - it has no code at all. If something was expected to "
				  "happen here (a document posting, a form event), that is why it does not."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolModuleRead);

//---------------------------------------------------------------------------
// module_write
//---------------------------------------------------------------------------
class ibMcpToolModuleWrite : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("module_write"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		// ⭐ HOW MUCH CODE, not just which module. "Writing the module 'ObjectModule'" is the same
		// sentence for a one-line fix and for a rewrite of the whole thing — and those are the two
		// cases a person watching most wants to tell apart. The text is right here in the
		// arguments, so the size costs nothing to say.
		const ibString text = ArgText().Text(params);

		if (text.IsEmpty())
			return ibString::Format(ibMcpText("emptying the module '%s'"), ibMcpNameOf(params));

		return ibString::Format(ibMcpText("writing %u lines into the module '%s'"),
			(unsigned)(text.Freq('\n') + 1), ibMcpNameOf(params));
	}

	// THE CODE ITSELF, under that headline. This is the one a developer most wants to see without
	// going to the editor: what was actually put in their module, in their own language.
	ibString GetDetail(const ibDataNode& params) const override
	{
		return ibMcpFencedExcerpt(ArgText().Text(params), ibT("oes"));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("REPLACE the text of a module - a document's object module, a shared module, a "
			"manager module. The whole text, not an addition: module_patch edits a part and "
			"module_read shows what is there now. Compiled afterwards IN ITS OWN CONTEXT and "
			"the diagnostics come back, so a mistake is known immediately. The text is kept "
			"either way, exactly as it would be if a person typed it.\n"
			"WHAT OTHER CODE MAY CALL IS WHAT SAYS `Public`. A procedure or "
			"function without it is reachable from inside its own module and NOWHERE ELSE - the "
			"call from outside is answered 'field not found', which reads like a misspelling "
			"rather than a visibility rule. It compiles cleanly either way, so nothing warns "
			"you: this is the one thing about a module that a clean compile does not tell you.\n"
			"AND THE HANDLERS THE PLATFORM ITSELF CALLS ARE THE EXCEPTION - Posting, OnOpen, "
			"CommandProcessing and the rest are reached by the platform whether or not they say "
			"it. module_read lists them for the module you are about to write, by name and with "
			"their arguments; a handler spelled otherwise is never reached at all.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgId(), ArgText(), ArgClear(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		// The shared door, as module_patch beside it uses — one lookup, one refusal, and the
		// open-application test comes with it.
		ibValueMetaObject* object = ibMcpObjectNamed(params, refusal);
		if (object == nullptr)
			return false;

		ibValueMetaObjectModuleBase* module = ibMcpModuleOf(object, refusal);
		if (module == nullptr)
			return false;

		// ⚠ A TEXT THAT IS NOT A STRING IS A REFUSAL, NOT AN EMPTY MODULE.
		//
		// GetValue<wxString> answers empty for anything that is not a String, so a caller who sent
		// an object — `"text": {"value": "Procedure …"}`, which is what a PowerShell object
		// serialises to when it was meant to be a plain string — had the module CLEARED and was
		// told `"written": true, "checked": true, diagnostics: []`. An empty module compiles
		// cleanly, so the success looked like the module's own: the same silence as `checked:
		// false`, wearing the other flag (2026-08-31, an evening lost to it).
		//
		// Emptiness itself stays legal — clearing a module is a real thing to ask for. The KIND is
		// what is checked, which is the same rule ibMcpSetProperty already applies to properties.
		auto incoming = params.FindField(ArgText().Name());

		if (!incoming || incoming->Kind() != ibDataKind::String) {
			refusal = ibMcpText("'text' must be a string holding the module's source. Nothing was written.");
			return false;
		}

		// 🛑⭐ AND AN EMPTY TEXT IS NOW ASKED FOR OUT LOUD. Clearing a module stays a real thing to
		// want - but it is not what somebody means when they arrive at this verb wanting to LOOK at
		// the module, which is where a caller with no reading verb ends up (module_read now exists
		// beside this one, and did not on the day this was written). The cost of the two is not
		// symmetric: a refused clear is one more call, a mistaken one is somebody's code.
		if (incoming->AsString().IsEmpty() && !ArgClear().Flag(params)) {
			refusal = ibMcpText("An empty text would erase this module's code. If that is what you mean, "
				"pass clear:true; if you wanted to SEE what is in it, module_read answers that. "
				"Nothing was written.");
			return false;
		}

		return ibMcpWriteModule(module, incoming->AsString(), result, refusal);
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolModuleWrite);
