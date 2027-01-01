////////////////////////////////////////////////////////////////////////////
//	Description : ibCheckScript / ibCheckModule — compile and report
////////////////////////////////////////////////////////////////////////////

#include "backend/compiler/scriptCheck.h"

#include "backend/backend_exception.h"
#include "backend/compiler/compileModule.h"     // ibCompileModule — the contextual compile
#include "backend/compiler/scriptComplete.h"    // ibCheckMembers — the walk asked about each member
#include "backend/metaData.h"                   // ibCompileValueCache::FindCompileModule
#include "backend/metaCollection/metaObject.h"  // ibValueMetaObject::GetMetaData
#include "backend/moduleInfo.h"                 // ibRuntimeModuleDataObject::CreateCompiler
#include "backend/moduleManager/moduleManager.h" // ibValueModuleManager — the context a snippet parents to
#include "backend/session/session.h"            // ibSession::EditModuleManagerFor
#include "core/query/queryLexer.h"               // ibQueryLexer — the parameters an expression names

namespace {

// ONE INSTANCE PER CALL, never a shared one: these doors are called from
// several threads at once (a language service answering an editor while a
// build step asks its own question), and a single collector would mix their
// answers. The TYPE is shared; the instance is a local.
class ibDiagnosticCollector : public ibDiagnosticSink {
public:
	void OnDiagnostic(const ibDiagnostic& diagnostic) override { m_found.push_back(diagnostic); }
	std::vector<ibDiagnostic> m_found;
};

// The compiler reports by publishing a diagnostic and THEN throwing, so the
// record is already in the collector by the time we are here — there is
// nothing to add in the handlers, and nothing to rethrow: the refusal is the
// answer, not a failure of the caller.
template <typename Compile>
std::vector<ibDiagnostic> CollectFrom(Compile compile)
{
	// ⭐⭐ THE ANSWER GOES TO WHOEVER ASKED, AND NOWHERE ELSE. A compile failure normally travels to
	// the studio's message pane as well (ibBackendException::ProcessError → ibFrontendMainFrame::
	// BackendError), which is right for code somebody is EDITING and wrong for a text somebody
	// ASKED ABOUT: checking a snippet filled the person's own window with the assistant's failed
	// attempts — *"{module(3)}: Procedure or function not detected (NoSuchFunction)"* about a text
	// they never wrote (Max, 2026-09-01: *"I do not particularly need to know what did not work out
	// for you — that is information for you"*).
	//
	// ⚠ THE MECHANISM ALREADY EXISTED, for the same reason and one road over: an EVALUATION — a
	// watch row, a debugger tooltip — is compile-and-discard too, and ProcessError skips the pane
	// while `isEvalMode` holds. A check is the same kind of act, so it says so the same way instead
	// of growing a second switch beside it.
	const ibBackendException::ibEvalModeScope quiet;

	ibDiagnosticCollector collector;
	ibDiagnostics::Subscribe(&collector);

	try {
		compile();
	}
	catch (const ibCoreException&) {
		// Already in the collector — see above.
	}
	catch (...) {
		// The compiler failed in a way it does not describe. An empty answer
		// beats taking the caller down: this runs on a plugin's thread and on
		// the MCP server's alike.
	}

	ibDiagnostics::Unsubscribe(&collector);
	return std::move(collector.m_found);
}

// ⭐ …BUT NOT IN A VACUUM, when an application was named. The module manager this application compiles against IS the
// context every module of it is parented to — the globals among them — so a text judged without it is judged against a
// language that has no Message, no Query and no ValueTable. See the note in the header.
//
// ⚠ NULL IS ORDINARY: a plugin checking a text with no application open gets the old behaviour, which is the most that
// can honestly be said about a text with no home.
//
// What comes back is the parent the compiler now stands under: the caller holds it for as long as it compiles and reads.
std::unique_ptr<ibCompileModule> ParentToModuleManager(ibCompileCode& compiler, const ibMetaData* metaData)
{
	if (metaData == nullptr)
		return nullptr;
	ibValueModuleManager* const manager = ibSession::EditModuleManagerFor(metaData);
	std::unique_ptr<ibCompileModule> context = manager != nullptr ? manager->CreateCompiler() : nullptr;
	if (context == nullptr)
		return nullptr;

	// 🛑 …AND IT HAS TO HAVE BEEN COMPILED. A manager nobody compiled carries an EMPTY bytecode, so parenting to it buys
	// nothing: `CurrentDate()` comes back as "procedure or function not detected" — a true statement about an empty
	// world. The desktop's composer window learned this the hard way and did exactly this as it opened, before it checked
	// anything; Max pointed here: *"that is where we hunted a bug for a very long time"*.
	//
	// ⚠ SWALLOWED. An application whose own modules do not compile is not this checker's complaint to make — it was
	// asked about the TEXT. The reason is written down instead, because "the check knows fewer names than it should" is
	// invisible otherwise.
	try { context->Compile(); }
	catch ([[maybe_unused]] const ibCoreException& error) {
		ibJournalInfo(ibT("compiler"),
			ibT("script check: the module manager did not compile - %s"),
			error.GetErrorDescription());
	}

	compiler.SetParent(context.get());
	return context;
}

} // namespace

std::vector<ibDiagnostic> ibCheckScript(const ibString& text, const ibString& moduleName,
	const ibMetaData* metaData)
{
	return CollectFrom([&] {
		// COMPILED AND DISCARDED. The compiler is constructed here and dies
		// here: nothing is registered, no module is replaced, the open
		// application never learns this happened.
		ibCompileCode compiler(moduleName, ibT("check"), false);

		// ⚠ AND IT COMPILES THE ORDINARY WAY — the first refusal ends it, exactly as the studio's
		// own Syntax button behaves. The tolerant mode is NOT for this: it exists so a reader
		// working out what is at a caret can go on reading, and it says nothing to anybody
		// (compileCode.cpp, DoRefuse). A check that used it would come back silent.
		//
		// So one refusal is what a check answers with. Listing every one of them would mean a
		// compile that both reports AND continues, and continuing is precisely what a raise cannot
		// do: it leaves the loop that has to keep going (Max, 2026-09-07: *"any publication is an
		// exception — an exit from the loop, and you need to continue it"*).
		const std::unique_ptr<ibCompileModule> context = ParentToModuleManager(compiler, metaData);

		compiler.Compile(text);
	});
}

// ⚠ THE AMPERSAND IS THE QUERY'S, so its lexer says where a parameter stands: a string, a date and `&&` are none. And a
// parameter is free to be called what the script reserves — From and To are its words, and every report's period.
ibString ibExpressionToFunction(const ibString& expression, const ibString& name)
{
	ibString body = expression, parameters;
	const std::vector<ibString> names = ibQueryLexer::ParamNames(expression);
	if (!names.empty()) {
		const std::vector<ibQueryToken> tokens = ibQueryLexer().Tokenize(expression);
		for (auto token = tokens.rbegin(); token != tokens.rend(); ++token)   // from the end: the places before stay where they are
			if (token->m_kind == ibQueryTokenKind::Param)
				body.replace(token->m_col, 1, ibT("_"));
		for (const ibString& parameter : names)
			parameters << (parameters.IsEmpty() ? ibT("_") : ibT(", _")) << parameter;
	}
	// (The end on a line of its own: an expression may end in a comment.)
	return ibCompileCode::GetCodeStyle() == CODE_CES
		? ibT("function ") + name + ibT("(") + parameters + ibT(") { return ") + body + ibT("\n; }")
		: ibT("Function ") + name + ibT("(") + parameters + ibT(") Return ") + body + ibT("\n; EndFunction");
}

std::vector<ibDiagnostic> ibCheckExpression(const ibString& expression, const ibMetaData* metaData)
{
	if (expression.IsEmpty())
		return {};   // no expression is not an error

	// Named once: the wrapper is written with it and its locals are read back by it.
	static const ibString kCheckFunctionName = ibT("__checkExpression");
	static const ibString kModuleName = ibT("expression");

	ibString unknown;
	std::vector<ibDiagnostic> found = CollectFrom([&] {
		ibCompileCode compiler(kModuleName, ibT("check"), false);
		const std::unique_ptr<ibCompileModule> context = ParentToModuleManager(compiler, metaData);
		compiler.Compile(ibExpressionToFunction(expression, kCheckFunctionName));

		// ⭐⭐ COMPILING IS NOT ENOUGH — the function declares nothing, so EVERY named local in it past its parameters is a
		// name that resolved to nothing. Temps never reach this list (byteCode.h: "Temps are filtered out at the mirror
		// site"), so the list is exactly the unknown names.
		for (const auto& function : compiler.m_cByteCode->m_listFunc) {
			if (!function.m_strRealName.IsSameAs(kCheckFunctionName, false))
				continue;
			for (const ibByteCode::ibByteCodeVarInfo& local : function.m_listLocals) {
				const bool parameter = std::any_of(function.m_listParam.begin(), function.m_listParam.end(),
					[&local](const ibByteCode::ibByteParam& given) { return given.m_strName.IsSameAs(local.m_strRealName, false); });
				if (local.IsLocal() && !parameter) {
					unknown = local.m_strRealName;
					return;
				}
			}
		}
	});

	if (found.empty() && !unknown.IsEmpty()) {
		ibDiagnostic diagnostic;
		diagnostic.m_kind = ibDiagnosticKind::Compile;
		diagnostic.m_moduleName = kModuleName;
		diagnostic.m_message = ibString::Format(_("Unknown name: %s"), unknown);
		found.push_back(std::move(diagnostic));
	}

	// …AND A MEMBER THAT IS NOT THERE, asked as a module's own check asks it (ibCheckModule): it is looked up by name when it
	// runs, so `Reports.Sales.GoodsForReports()` compiled, and the report was refused only as it was composed (2026-12-29).
	// The expression stands where the application's own module does: those names are all it has.
	if (const ibValueModuleManager* const manager = found.empty() && metaData != nullptr ? ibSession::EditModuleManagerFor(metaData) : nullptr)
		found = ibCheckMembers(ibExpressionToFunction(expression, kCheckFunctionName), manager->GetMetaObject());
	return found;
}

ibScriptCheckAnswer ibCheckModule(const ibValueMetaObject* metaObject)
{
	ibScriptCheckAnswer answer;

	if (metaObject == nullptr)
		return answer;

	const ibMetaData* metaData = metaObject->GetMetaData();
	if (metaData == nullptr)
		return answer;

	// The cache exists only where the application supports studio editing,
	// which is the same test the rest of the tree spells as
	// `if (auto* cc = metaData->GetCompileCache())` rather than by asking what
	// mode we are in.
	ibCompileValueCache* cache = metaData->GetCompileCache();
	if (cache == nullptr)
		return answer;

	ibRuntimeModuleDataObject* dataRef = nullptr;
	if (!cache->FindCompileModule(metaObject, dataRef) || dataRef == nullptr)
		return answer;

	const std::unique_ptr<ibCompileModule> compileModule = dataRef->CreateCompiler();
	if (compileModule == nullptr)
		return answer;

	// THE BUTTON'S OWN ROAD — the studio's Syntax control asks exactly this,
	// so the module is checked against the metaobject that owns it and every
	// name it can legitimately see resolves.
	answer.m_diagnostics = CollectFrom([&] { compileModule->Compile(); });
	answer.m_outcome = ibScriptCheckOutcome::Checked;

	// ⭐ …AND THE TEXT THAT COMPILED IS ASKED ABOUT THE MEMBERS IT NAMES, which the compile cannot judge: a member is looked
	// up by name when it runs (scriptComplete.h, ibCheckMembers; #646).
	if (answer.m_diagnostics.empty())
		answer.m_diagnostics = ibCheckMembers(compileModule->m_translateCode.GetBuffer(), metaObject);
	return answer;
}

// ⚠ THE THIRD DOOR MOVED. `ibOutlineScriptQueries` — the same compile asked what it UNDERSTOOD
// about a query — is implemented in scriptComplete.cpp, where the walk over the instructions lives:
// telling a caller what each bound name offers means asking that walk for a sample of the row, and
// a door is better placed beside the machine it needs than beside the compile it shares.
