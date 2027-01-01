////////////////////////////////////////////////////////////////////////////
//	Description : the tool registry
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"

#include "backend/metaCollection/metaIntrospect.h"
#include "backend/metadataApplication.h"
#include "backend/propertyManager/property/propertyString.h"   // ibPropertyTString — the translatable one
#include "backend/propertyManager/property/variant/variantTranslate.h"   // …and the cell it holds them in
#include "backend/propertyManager/property/propertyType.h"     // ibPropertyType — the one with a verb of its own
#include "backend/propertyManager/property/propertyPicture.h"  // ibPropertyPicture — a picture reads in its own shape
#include "core/description/pictureDescription.h"                // ibPictureDescriptionMemory — that shape
#include "backend/propertyManager/property/propertyChoiceLink.h"         // a choice reads in its own shape too
#include "backend/propertyManager/property/variant/variantChoiceLink.h"  // …named as the inspector names it
#include "backend/choiceHolder.h"                                         // …and the fields it may name, found where they live
#include "backend/propertyManager/property/variant/variantMetaDesc.h"    // a set of objects, placed whole
#include "backend/propertyManager/property/propertyCommandSource.h"      // a command binding reads in its own shape too
#include "core/description/commandDescription.h"                        // ibCommandDescriptionMemory — that shape
#include "backend/propertyManager/property/propertyChoices.h"            // a switch's items read in their own shape too
#include "backend/propertyManager/property/variant/variantChoices.h"     // …and placed whole
#include "backend/metadataSerialization.h"                               // an item's value, as a row stores it
#include "backend/metaCollection/partial/reference/reference.h"         // ibValueReferenceDataObject — a type's declared values
#include "backend/system/valuePredefined.h"         // ibValuePredefined — one held as declared
#include "backend/backend_type.h"                                        // the field a switch stands in — its type
#include "backend/backend_exception.h"                                   // ibCoreException — an item of a type gone
#include "backend/system/value/valueType.h"                              // ibValueTypeDescription — a value of a type, read in it
#include "backend/propertyManager/propertyObject.h"            // the whole property list, walked below

#include "backend/backend_localization.h"                      // a caption is an array by language
#include "backend/metaCollection/metaLanguageObject.h"         // …and the languages are the application's own
#include "backend/metaCollection/metaModuleObject.h"           // ibValueMetaObjectModuleBase — the module behind an id
#include "backend/metaCollection/metaRoleObject.h"             // what an account's role is called
#include "backend/metaCollection/metaTemplateObject.h"         // ibValueMetaObjectTemplate — the composer behind an id

#include "core/stringTokenizer.h"   // a query is words, and the finder counts how many of them landed
#include "core/regEx.h"   // …unless it is written as a pattern, which is also a way to ask

#include "core/stringUtils.h"   // names compare case-insensitively here, as everywhere else

#include <algorithm>   // a type named in words — among those a field is offered
#include <map>
#include <memory>
#include <set>      // one link per id — the same object named twice is one fact; a property met once
#include <chrono>
#include <future>   // the session's part of a waiting tool (ibMcpExecuteInSession)

#include "backend/backend_mainFrame.h"            // the studio, asked what is its machine's to do (ibMcpRequestLaunch)
#include "backend/restructureInfo.h"              // the ledger an object complains into
#include "backend/session/session.h"              // who is asking — which tools are there for them
#include "backend/session/workerPool.h"           // …and whose worker does a waiting tool's part (ibMcpExecuteInSession)
#include "frmserver/docView/docView.h"            // ibMetaDataDocument — an external open in the studio, in its tab
#include "protocol/protocolStudio.h"              // ibRequest::ibLaunch

namespace {

// FUNCTION-LOCAL, deliberately. Tools register during STATIC CONSTRUCTION —
// and not all from this binary: the front registers its own (a form's verbs
// belong to the front that owns forms) when it loads. A namespace-scope vector
// would not necessarily be constructed when the first registrar of another
// module runs; a function-local static is built on first use, which is by
// definition before it is written to.
std::vector<const ibMcpTool*>& Store()
{
	static std::vector<const ibMcpTool*> s_tools;
	return s_tools;
}

std::map<const ibMcpTool*, ibMcpToolMode>& ModeStore()
{
	static std::map<const ibMcpTool*, ibMcpToolMode> s_modes;
	return s_modes;
}

} // namespace

namespace {

// The schema's own vocabulary, in one place. Not domain words — the words JSON Schema is written
// in, which every tool used to spell for itself.
const ibString kSchemaType       = ibT("type");
const ibString kSchemaObject     = ibT("object");
const ibString kSchemaProperties = ibT("properties");
const ibString kSchemaRequired   = ibT("required");

ibString SchemaWordFor(ibMcpTool::ibMcpArgument::Kind kind)
{
	switch (kind) {
		case ibMcpTool::ibMcpArgument::Kind::Whole: return ibT("integer");
		case ibMcpTool::ibMcpArgument::Kind::Flag:  return ibT("boolean");
		case ibMcpTool::ibMcpArgument::Kind::Many:  return ibT("array");
		case ibMcpTool::ibMcpArgument::Kind::Node:  return ibT("object");
		// Deliberately EMPTY, and the writer leaves `type` out when it is: JSON Schema reads a
		// missing type as "any type", which is exactly what this argument means. Naming one here
		// would be picking a lie to tell.
		case ibMcpTool::ibMcpArgument::Kind::Any:   return ibString();
		default:                                    return ibT("string");
	}
}
void ibMcpSchemaArgument(ibDataNode& properties, const ibString& name,
	const ibString& type, const ibString& description,
	const std::vector<ibString>& values)
{
	ibDataNode& argument = properties.Child(name);
	// An empty type is Kind::Any — the argument whose type this schema does not decide. Left OUT
	// rather than written blank: JSON Schema reads an absent `type` as "any", and `"type": ""` as
	// a type nobody has.
	if (!type.IsEmpty())
		argument.SetValue(ibT("type"), type);
	argument.SetValue(ibT("description"), description);

	// ⭐ THE WORDS IT ACCEPTS, WHEN THERE IS A FIXED SET OF THEM. A caller that is told the type is
	// "string" and nothing else has to guess the vocabulary and find out by being refused; told
	// the four words, it cannot get it wrong. This is the same argument the platform makes about
	// enumerated PROPERTIES, one layer out.
	if (values.empty())
		return;

	std::vector<ibDataValue> allowed;

	for (const ibString& value : values)
		allowed.push_back(ibDataValue::String(value));

	argument.AddField(ibT("enum"), ibDataValue::Array(allowed));
}


} // namespace

void ibMcpTool::ibMcpArgument::Declare(ibDataNode& schema) const
{
	// (the frame — `type: "object"` — is written by DescribeInput, which owns it: an argument
	//  cannot be the one to say that its tool takes an object, or a tool with no arguments says
	//  nothing at all. See the note there.)

	// 🛑 FOUND-OR-MADE, and it has to be said out loud: ibDataNode::Child ALWAYS MAKES A FRESH ONE.
	// It is the SAVE half of the Child/FindChild pair — "a fresh composite sub-node under `name`,
	// returned for the caller to fill" — so calling it once per argument had each argument replace
	// the `properties` node the one before it had just filled, and a tool published its LAST
	// argument only.
	//
	// It compiled, it answered, and every schema was silently one entry long: `mcp_search` offered
	// `schema` and not `query`, `mcp_call` offered `arguments` and not `tool` — so the
	// undeclared-argument gate then refused the very arguments those tools read. Caught by asking
	// the RUNNING server what it publishes (2026-09-01); nothing in the source says which of the
	// pair a name belongs to.
	ibDataNode* properties = &schema.Child(kSchemaProperties);   // the one there, or a new one

	ibMcpSchemaArgument(*properties, m_name,
		SchemaWordFor(m_kind), m_description, m_values);

	// ⭐ AND WHAT THE STRUCTURE LOOKS LIKE, when there is one — an EMPTY instance, written by
	// whatever writes that thing to a file. A caller reads the example, fills it in and sends it
	// back, and the reading half (ReadNode) is the same pair, so the round trip is closed by
	// construction rather than by two descriptions agreeing.
	if (m_shape) {
		ibDataValue empty;

		// The argument's OWN node, the one ibMcpSchemaArgument just filled — found, not remade, for
		// the same reason as above: Child() here would throw away the type and the description and
		// leave an entry that is nothing but an example.
		if (properties->FindChild(m_name) && m_shape(empty))
			properties->Child(m_name).AddField(ibT("example"), empty);
	}

	if (!m_required)
		return;

	// ⭐ THE REQUIRED LIST CANNOT NAME AN ARGUMENT THAT DOES NOT EXIST, because the same call makes
	// both entries. Written by hand it was a second spelling of the name, three lines further down,
	// and a caller told that `kind` is required while the property is called `type` has been sent
	// looking for something the tool will never read.
	std::vector<ibDataValue> required;

	if (auto already = schema.FindField(kSchemaRequired)) {
		for (const ibDataValue& name : already->AsArray())
			required.push_back(name);
	}

	required.push_back(ibDataValue::String(m_name));
	schema.SetField(kSchemaRequired, ibDataValue::Array(required));
}

// 🛑⭐⭐ BOTH AREAS, WHICH IS WHAT THIS ALWAYS CLAIMED TO DO. A node has two of them — its FIELDS and
// its PROPERTIES — and the JSON reader sorts by shape: a scalar becomes a field, a SUB-NODE becomes a
// property (jsonProvider.cpp). This looked only in the fields, so an argument of Kind::Node was
// invisible to it: every REQUIRED node argument was reported missing, however plainly it had been
// sent, and the refusal named it as not having come.
//
// ⚠ The note beside ibMcpMissingArgument already said "Given() is the same BOTH-AREAS lookup the
// tool's own body uses" — and the body reads a node with FindChild while this read only FindField.
// The description was right about the intention and the code did half of it; nothing compares the
// two, and the half that was missing is the one nobody exercises until a node argument is required.
// (Found 2026-09-06, by a required `value` that had come.)
bool ibMcpTool::ibMcpArgument::Given(const ibDataNode& params) const
{
	return params.Has(m_name);
}

ibString ibMcpTool::ibMcpArgument::Text(const ibDataNode& params) const
{
	return params.GetValue<ibString>(m_name);
}

std::int64_t ibMcpTool::ibMcpArgument::Whole(const ibDataNode& params) const
{
	auto given = params.FindField(m_name);
	return given && given->Kind() == ibDataKind::Number ? given->AsInt() : 0;
}

bool ibMcpTool::ibMcpArgument::Flag(const ibDataNode& params) const
{
	return params.GetValue<bool>(m_name);
}

// The three the shared doors below read. Declared beside their readers, which is what makes the
// names legitimate — see the note in mcpTool.h.
const ibMcpTool::ibMcpArgument& ibMcpIdArgument()
{
	static const ibMcpTool::ibMcpArgument s_id(ibT("id"), ibMcpTool::ibMcpArgument::Kind::Whole,
		ibMcpText("The object, as NodeId - metadata_list and metadata_get give it. It survives a rename, "
		  "which a name does not."), /*required*/ true);
	return s_id;
}

const ibMcpTool::ibMcpArgument& ibMcpValueArgument()
{
	static const ibMcpTool::ibMcpArgument s_value(ibT("value"), ibMcpTool::ibMcpArgument::Kind::Any,
		ibMcpText("What to put there, IN ITS OWN TYPE: true/false for a switch, a number for a number, the "
		  "word for a property with a closed set of them, the NAME or the id of the object for a "
		  "relationship. For a composite one, send back the same shape you were given."));
	return s_value;
}

const ibMcpTool::ibMcpArgument& ibMcpLanguageArgument()
{
	static const ibMcpTool::ibMcpArgument s_language(ibT("language"),
		ibMcpTool::ibMcpArgument::Kind::Text,
		ibMcpText("WHICH LANGUAGE this caption is written in - the two-letter code of a declared Language "
		  "(`en`, `ru`, `uk`). Fills that one and leaves the others alone.\n"
		  "OMITTING IT IS NOT 'ALL LANGUAGES': the value goes into the application's OWN "
		  "language, which in a fresh base is English - so a Russian caption written without this "
		  "is stored as the English one, invisible to a Russian reader and wrong for the next "
		  "developer. Say it every time; metadata_get on Synonym answers the whole set."));
	return s_language;
}

const ibMcpTool::ibMcpArgument& ibMcpMetaDataArgument()
{
	static const ibMcpTool::ibMcpArgument s_metaData(ibT("metadata"), ibMcpTool::ibMcpArgument::Kind::Text,
		ibMcpText("Which metadata to work on: the file name of an external data tool, report or scenario open in the "
		  "studio - the `file` external_data_tool_open / external_report_open / scenario_open answered with. Its NodeIds are its "
		  "own - take them from metadata_tree with the same `metadata`. Omitted, the application."));
	return s_metaData;
}

// A tool that has not been converted declares nothing here and writes its own DescribeInput; the
// empty list is what says so.
const std::vector<ibMcpTool::ibMcpArgument>& ibMcpTool::Arguments() const
{
	static const std::vector<ibMcpArgument> s_none;
	return s_none;
}

void ibMcpTool::DescribeInput(ibDataNode& schema) const
{
	// ⭐ THE FRAME BELONGS TO THE TOOL, NOT TO ITS ARGUMENTS. It used to be written by
	// ibMcpArgument::Declare, which is fine for every tool that HAS an argument and wrong for
	// every tool that does not: with nothing to declare, nothing ran, and the tool published an
	// EMPTY node — not `{"type":"object"}`, but no schema at all. A machine caller reading the
	// tool list is then told the shape of the call by nothing (`chat_take`, CI 2026-09-02).
	//
	// A verb taking no arguments is an ordinary shape and says so: an object schema with no
	// `properties`, which is exactly "an object, and I ask nothing of it". `properties` is
	// deliberately NOT created empty here — its ABSENCE is what the undeclared-argument gate
	// reads as "this tool has no opinion", and an empty one would start refusing arguments a
	// hand-written Call may still read.
	schema.SetField(kSchemaType, ibDataValue::String(kSchemaObject));

	for (const ibMcpArgument& argument : Arguments())
		argument.Declare(schema);
}


ibMcpToolMode ibGetMcpToolMode(const ibMcpTool* tool)
{
	const auto found = ModeStore().find(tool);
	return found != ModeStore().end() ? found->second : ibMcpToolMode::Common;
}

bool ibIsMcpToolOffered(const ibMcpTool* tool)
{
	const ibMcpToolMode mode = ibGetMcpToolMode(tool);
	if (mode == ibMcpToolMode::Common)
		return true;

	if (ibSession::Current() == nullptr)
		return false;
	const bool testing = ibIsMcpInTesting();
	if (mode == ibMcpToolMode::Testing)
		return testing || !ibIsMcpInApplication();
	return !testing && ibIsMcpInApplication() == (mode == ibMcpToolMode::Workspace);
}

bool ibIsMcpInTesting()
{
	const ibSession* const session = ibSession::Current();
	return session != nullptr && session->GetKind() == ibSessionKind::Testing;
}

bool ibIsMcpInApplication()
{
	const ibSession* const session = ibSession::Current();
	return session != nullptr && session->GetKind() != ibSessionKind::Studio;
}

bool ibIsMcpWatched()
{
	const ibSession* const session = ibSession::Current();
	return session == nullptr || (session->GetKind() != ibSessionKind::Assistant && !ibIsMcpInTesting());
}

std::vector<ibString> ibMcpRoleNames(const ibUserInfo& who)
{
	const ibSession* const session = ibSession::Current();
	const ibMetaDataApplicationBase* const metaData = session != nullptr ? session->GetMetaData() : nullptr;

	std::vector<ibString> names;
	for (const ibUserInfo::ibUserRole& role : who.m_roleArray) {
		const ibValueMetaObjectRole* const object = metaData != nullptr
			? metaData->FindAnyObjectByFilter<ibValueMetaObjectRole>(role.m_miRoleId) : nullptr;
		ibString name = object != nullptr ? object->GetName()
			: ibString::Format(ibMcpText("role %lld, no longer in the application"), static_cast<long long>(role.m_miRoleId));
		if (role.m_mode == ibRoleCompositionMode_Intersection)
			name << ibMcpText(" (restricting)");
		names.push_back(std::move(name));
	}
	return names;
}

ibString ibMcpLanguageName(const ibUserInfo& who)
{
	const ibSession* const session = ibSession::Current();
	if (const ibMetaDataApplicationBase* const metaData = session != nullptr ? session->GetMetaData() : nullptr)
		for (const auto object : metaData->GetAnyArrayObject<ibValueMetaObjectLanguage>(g_metaLanguageCLSID))
			if (object->GetDocPath() == who.m_strLanguageGuid)
				return object->GetName();
	return who.m_strLanguageCode;
}

void ibRegisterMcpTool(const ibMcpTool* tool, ibMcpToolMode mode)
{
	if (tool == nullptr)
		return;

	// A NAME IS CLAIMED ONCE. Two tools under one name would make which one
	// answers depend on link order — the kind of difference that shows up as a
	// caller getting a plausible answer from the wrong door.
	const ibString name = tool->GetName();
	for (const ibMcpTool* registered : Store()) {
		if (registered->GetName() == name) {
			ibASSERT_MSG(false, ibT("an MCP tool is registered twice under one name"));
			return;
		}
	}

	Store().push_back(tool);
	ModeStore()[tool] = mode;
}

bool ibMcpRequestLaunch(const ibDataNode& request, ibDataNode& response, ibString& refusal)
{
	struct ibAsked {
		ibDataNode m_request, m_response;
		bool       m_answered = false;
	};
	const std::shared_ptr<ibAsked> asked = std::make_shared<ibAsked>();   // the session may come to it after this call gave up
	asked->m_request = request;
	asked->m_request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::Launch));
	if (!ibMcpExecuteInSession([asked]() {
			ibBackendDocFrame* const frame = ibSession::CurrentFrame();
			asked->m_answered = frame != nullptr && frame->Request(asked->m_request, asked->m_response); }, refusal))
		return false;
	if (!asked->m_answered) {
		refusal = ibMcpText("The studio did not answer: its window is closed, or it was drawing itself. Ask again.");
		return false;
	}
	response = std::move(asked->m_response);
	return true;
}

ibMcpStartedApplication ibMcpGetStartedApplication()
{
	namespace ibLaunch = ibProtocol::ibRequest::ibLaunch;

	ibDataNode request, response;
	request.SetValue(ibLaunch::Act, static_cast<std::int32_t>(ibLaunch::ibAct::State));
	ibString refusal;
	ibMcpStartedApplication started;
	if (ibMcpRequestLaunch(request, response, refusal)) {
		started.m_pid = static_cast<long>(response.GetValue<std::int64_t>(ibLaunch::Pid));
		started.m_running = response.GetValue<bool>(ibLaunch::Running);
	}
	return started;
}

ibString ibMcpNoAnswer(const ibString& usual)
{
	const ibMcpStartedApplication started = ibMcpGetStartedApplication();
	if (started.m_pid == 0 || started.m_running)
		return usual;
	return ibString::Format(
		ibMcpText("The application is GONE - its process (%ld, started by app_run) is no longer running, "
			  "so nothing is waiting to answer. If nobody closed it, it crashed while this request was "
			  "in hand: the Windows event log (Application, 'Application Error') names the faulting "
			  "module, and a debugger attached before the repeat gives the stack. Whatever it was "
			  "writing is rolled back with it. app_run starts it again."),
		started.m_pid);
}

bool ibMcpExecuteInSession(const std::function<void()>& work, ibString& refusal)
{
	ibSession* const session = ibSession::Current();
	ibWorkerPool* const pool = session != nullptr ? session->GetWorkerPool() : nullptr;
	if (pool == nullptr) {
		work();
		return true;
	}

	// The same five minutes ibMcpServer::RunTool gives a session's tool, for the same reason: a dialog holds the
	// session until a person clicks, and a call is better refused than wedged behind it.
	std::future<void> done = pool->Submit(session, work);
	if (done.wait_for(std::chrono::minutes(5)) != std::future_status::ready) {
		refusal = ibMcpText("The studio did not get to this within five minutes - it is most likely waiting behind a "
			"dialog. Nothing was started and nothing was sent.");
		return false;
	}
	done.get();
	return true;
}

// ⭐ THE GREETING'S OWN VERBS. Each one is here because the greeting cannot be made without it:
// chat_history to know whether something is already in progress, platform_state and metadata_tree
// to have anything true to SAY about the application, mcp_search to find the verb at all, and
// chat_say to speak. Nothing else — the point is that a person learns somebody is here BEFORE
// their base is read, not after.
const std::vector<ibString>& ibMcpGreetingVerbs()
{
	static const std::vector<ibString> s_verbs = {
		ibT("chat_say"), ibT("chat_history"), ibT("chat_take"),
		ibT("platform_state"), ibT("metadata_tree"), ibT("mcp_search") };

	return s_verbs;
}

bool ibMcpRunsBeforeGreeting(const ibString& toolName)
{
	for (const ibString& verb : ibMcpGreetingVerbs())
		if (verb.IsSameAs(toolName, false))
			return true;

	return false;
}


// THE SAME SHAPE FOR THE CHECKS — a function-local store, filled during static construction by
// whichever DLL is linked. No name to claim here: an audit is not addressed, it is asked.
static std::vector<const ibMcpAudit*>& AuditStore()
{
	static std::vector<const ibMcpAudit*> s_audits;
	return s_audits;
}

void ibRegisterMcpAudit(const ibMcpAudit* audit)
{
	if (audit != nullptr)
		AuditStore().push_back(audit);
}

const std::vector<const ibMcpAudit*>& ibMcpAudits()
{
	return AuditStore();
}

const std::vector<const ibMcpTool*>& ibMcpTools()
{
	return Store();
}

const ibMcpTool* ibFindMcpTool(const ibString& name)
{
	for (const ibMcpTool* tool : Store()) {
		if (tool->GetName() == name)
			return tool;
	}

	return nullptr;
}

ibString ibMcpNameOf(const ibDataNode& params, const ibString& field)
{
	const ibAppMetaId id = params.GetValue<ibAppMetaId>(field);
	if (!id.IsOk())
		return ibEmptyString;

	ibString refusal;
	if (ibMetaData* const metaData = ibMcpMetaDataNamed(params, refusal)) {
		if (ibValueMetaObject* object = ibFindMetaObjectById(metaData, id))
			return object->GetName();
	}

	return ibString::Format(ibT("#%lld"), static_cast<long long>(id));
}

namespace {

// ONE ENTRY IS ENOUGH OF A CACHE. A search runs ONE query over hundreds of texts — every pattern,
// every topic, every tool description — so compiling it per text is the entire cost of searching.
// Compiled once when the query changes, and the failure is remembered too: a query that is not a
// valid pattern must not be re-attempted three hundred times.
const ibRegEx* CompiledQuery(const ibString& query)
{
	// ⚠ PER THREAD. Tools run on the session's worker or on the connection's thread depending on what
	// they need, and a shared cache here would be two searches writing one pointer. A regular
	// expression compiles in microseconds, so a second copy costs nothing worth measuring.
	//
	// ⚠ AND THE OBJECT IS HELD BY VALUE, not through a pointer. A heap block that lives to the end
	// of the process is reported by the CRT as a leak, and a leak line in a test run is a false
	// alarm that never goes away — measured the first time these ran (2026-09-02: 32 bytes,
	// dumped after the last test passed).
	static thread_local ibString s_source;
	static thread_local ibRegEx s_regex;
	static thread_local bool s_tried = false;
	static thread_local bool s_valid = false;

	if (!s_tried || s_source != query) {

		s_source = query;
		s_tried = true;

		// A pattern that does not compile is an ordinary outcome here — the caller wrote words
		// that happen to hold a bracket — so it is an answer, not a line in the log (ibRegEx says none).
		s_valid = s_regex.Compile(query, ibRE_ICASE);
	}

	return s_valid ? &s_regex : nullptr;
}

} // namespace

bool ibMcpIsRegex(const ibString& query)
{
	// ⚠ WHAT MAKES A QUERY A PATTERN is deliberately narrow. Nearly any sentence compiles as a
	// regular expression — "cost adjustment (RAUZ)" compiles, and then matches nothing, because
	// the brackets it happens to contain silently became grouping. Ordinary punctuation therefore
	// does NOT switch modes; only the marks that have no business in prose do.
	static const ibChar* s_marks[] = { ibT("|"), ibT("\\"), ibT("["), ibT("]"),
		ibT(".*"), ibT(".+"), ibT("^"), ibT("$") };

	bool looks = false;
	for (const ibChar* mark : s_marks)
		looks = looks || query.Find(mark) != ibNOT_FOUND;

	return looks && CompiledQuery(query) != nullptr;
}

size_t ibMcpWordsFound(const ibString& haystack, const ibString& query, size_t* asked)
{
	std::vector<bool> present;
	ibMcpWordsPresent(haystack, query, present);

	if (asked != nullptr)
		*asked = present.size();

	size_t found = 0;
	for (const bool met : present)
		found += met ? 1 : 0;
	return found;
}

void ibMcpWordsPresent(const ibString& haystack, const ibString& query, std::vector<bool>& met)
{
	met.clear();

	// ⭐ A PATTERN IS ANSWERED AS A PATTERN. Whoever is on the other end of this server reads code
	// for a living and will reach for `lot|batch|fifo` the moment plain words disappoint — and
	// under a word search that query is one long word that appears nowhere. It costs one branch to
	// mean what it says instead. Matched whole: a pattern either hit or it did not, so it counts
	// as the single thing that was asked and ranks beside the exact word matches.
	if (ibMcpIsRegex(query)) {
		const ibRegEx* compiled = CompiledQuery(query);
		met.push_back(compiled != nullptr && compiled->Matches(haystack));
		return;
	}

	ibStringTokenizer words(query.Lower(), ibT(" \t,"), ibTOKEN_STRTOK);

	const ibString text = haystack.Lower();

	while (words.HasMoreTokens()) {

		const ibString word = words.GetNextToken();

		bool present = false;

		// Shortening the QUERY rather than the text: `bases` reaches "base", `distributing`
		// reaches "distribution", and the corpus needs no keyword list beside it.
		//
		// 🛑 HOW MUCH MAY BE CUT IS PROPORTIONAL TO THE WORD, and the flat floor of four was not.
		// A seven-letter word was allowed down to four letters — so `comment` was tried as `comm`
		// and met `command`, `common` and `commission`: sixteen tools answered a one-word query and
		// the one that was meant was not among them (measured 2026-09-02). An inflection changes an
		// ENDING; it does not eat a third of the word.
		//
		// So a stem keeps two thirds of what was typed, and four is still the absolute floor
		// (three lets `set` reach half of everything, which is noise rather than a match). The cost
		// is honest and small: a word whose form differs by more than a third — `deleting` against
		// "deleted" — is no longer met at the stem. It is met by the OTHER words of the same query,
		// which is what asking in a sentence is for.
		const size_t keep = std::max<size_t>(4, (word.length() * 2 + 2) / 3);

		for (size_t length = word.length(); length >= keep && !present; --length)
			present = text.Find(word.Left(length)) != ibNOT_FOUND;

		if (!present && word.length() < 4)
			present = text.Find(word) != ibNOT_FOUND;

		met.push_back(present);
	}
}

ibString ibMcpMatchingLine(const ibString& body, const ibString& query)
{
	// ⭐ THE LINE IS FOUND BY THE SAME RULE THAT FOUND THE PLACE (ibMcpWordsFound) - stems, and a
	// regular expression when that is what was written. Anything else and the two disagree: the
	// hit is real, the line quoted under it is not the one that matched, and the caller judges the
	// passage by a sentence that has nothing to do with their question.
	size_t at = 0;

	while (at <= body.length()) {

		const size_t end = body.find(ibT('\n'), at);
		const ibString line = body.Mid(at, (end == ibString::npos ? body.length() : end) - at);

		if (ibMcpWordsFound(line, query) > 0) {
			ibString trimmed = line;
			trimmed.Trim(true).Trim(false);
			return trimmed.length() > 200 ? trimmed.Left(197) + ibT("...") : trimmed;
		}

		if (end == ibString::npos)
			break;
		at = end + 1;
	}

	return ibEmptyString;
}

void ibMcpFindInside(const ibString& query, std::vector<ibDataValue>& places)
{
	for (const ibMcpTool* tool : ibMcpTools())
		if (ibIsMcpToolOffered(tool))
			tool->FindInside(query, places);
}

ibValueMetaObjectModuleBase* ibMcpModuleOf(ibValueMetaObject* object, ibString& refusal)
{
	if (object == nullptr) {
		refusal = ibMcpText("No such object.");
		return nullptr;
	}

	// ⭐ THE PLATFORM'S OWN CONVERSION, not a bare cast. `ConvertToValue` is the value's answer to
	// "are you one of these" — it unwraps a REFERENCE first, which a cast cannot, and it answers
	// true/false rather than raising the way ConvertToType does outside the studio. Same door
	// every other value question in the engine goes through.
	ibValueMetaObjectModuleBase* module = nullptr;

	if (!object->ConvertToValue(module)) {
		// ⭐ NAMED, AND WITH THE WAY OUT. A caller lands here holding an id from the tree, and the
		// most common reason is the one the tree itself shows: the modules are CHILDREN of an
		// object (ObjectModule, ManagerModule), not the object.
		refusal = ibString::Format(
			ibMcpText("'%s' is not a module. A module is a child of an object - metadata_tree on it "
			  "lists them (ObjectModule, ManagerModule, RecordSetModule) with the id each takes."),
			object->GetName());
		return nullptr;
	}

	return module;
}

ibString ibMcpMissingArgument(const ibMcpTool* tool, const ibDataNode& arguments)
{
	if (tool == nullptr)
		return ibEmptyString;

	// ⚠ ASKED OF THE ARGUMENTS THEMSELVES, not of the published schema — ibMcpTool::ibMcpArgument
	// is where `required` is stated, and Given() is the same both-areas lookup the tool's own body
	// uses, so "present" means here exactly what it means there.
	for (const ibMcpTool::ibMcpArgument& argument : tool->Arguments()) {
		if (argument.IsRequired() && !argument.Given(arguments))
			return argument.Name();
	}

	return ibEmptyString;
}

ibString ibMcpArgumentFault(const ibMcpTool* tool, const ibDataNode& arguments)
{
	if (tool == nullptr)
		return ibEmptyString;

	// What the caller was TOLD each shape is called, so the refusal speaks the schema's words
	// rather than the enum's.
	const auto shapeWord = [](ibMcpTool::ibMcpArgument::Kind kind) -> ibString {
		switch (kind) {
			case ibMcpTool::ibMcpArgument::Kind::Whole: return ibT("integer");
			case ibMcpTool::ibMcpArgument::Kind::Flag:  return ibT("boolean");
			case ibMcpTool::ibMcpArgument::Kind::Many:  return ibT("array");
			case ibMcpTool::ibMcpArgument::Kind::Node:  return ibT("object");
			default: break;
		}
		return ibT("string");
	};

	const auto arrived = [](const std::optional<ibDataValue>& value, const std::optional<ibDataNode>& child) -> ibString {
		if (child)
			return ibT("an object");
		if (!value)
			return ibT("nothing");
		switch (value->Kind()) {
			case ibDataKind::String: return ibT("a string");
			case ibDataKind::Number: return ibT("a number");
			case ibDataKind::Bool:   return ibT("a boolean");
			case ibDataKind::Array:  return ibT("an array");
			case ibDataKind::Child:  return ibT("an object");
			// …and what JSON's text is read AS: a "base64:<...>" string is bytes, not text. Unnamed here, bytes sent to an
			// external's `data` were refused as "an empty value came" (2026-11-24, MCP run).
			case ibDataKind::Binary: return ibT("bytes (a text written \"base64:<...>\" is read as bytes)");
			case ibDataKind::Date:   return ibT("a date");
			case ibDataKind::Guid:   return ibT("a guid");
			default: break;
		}
		return ibT("an empty value");
	};

	// ⭐⭐ THE FIRST TEXT IN A VALUE THAT CAME ENCODED TWICE, read once — or empty. JSON carries text as UTF-8,
	// once; a script that hands its request BYTES where it means characters (Perl without `use utf8`) has them
	// encoded a second time, and every Cyrillic letter arrives as two Latin ones. Nothing downstream could tell:
	// chat_say showed "Ð¿Ñ…" to the person and module_write would have stored it (2026-10-28).
	//
	// Read as it was meant: every character fits in a byte, and those bytes are UTF-8 with a sequence in them.
	// Text a person typed in Latin-1 is not — a letter like "é" is followed by an ASCII one, and that is no
	// sequence.
	const auto readOnce = [](const ibDataValue& value) -> ibString {
		std::vector<ibDataValue> pending{ value };
		while (!pending.empty()) {
			const ibDataValue at = pending.back();
			pending.pop_back();
			if (at.Kind() == ibDataKind::Array) {
				for (const ibDataValue& item : at.AsArray())
					pending.push_back(item);
			}
			else if (at.Kind() == ibDataKind::Child) {
				if (const std::optional<ibDataNode> node = at.AsChild())
					for (const auto& field : node->Fields())
						pending.push_back(field.second);
			}
			else if (at.Kind() == ibDataKind::String) {
				const ibString text = at.AsString();
				size_t follow = 0;
				bool sequence = false, fits = true;
				for (const ibChar c : text) {
					if (c > 0xFF || (follow > 0) != ((c & 0xC0) == 0x80)) { fits = false; break; }
					if (follow > 0)                   --follow;
					else if (c >= 0xC2 && c <= 0xDF)  follow = 1;
					else if (c >= 0xE0 && c <= 0xEF)  follow = 2;
					else if (c >= 0xF0 && c <= 0xF4)  follow = 3;
					else if (c >= 0x80)               { fits = false; break; }
					sequence = sequence || follow > 0;
				}
				// The bytes only once it is known — a module text runs to megabytes, and nearly all of it is fine.
				if (fits && sequence && follow == 0) {
					std::string bytes;
					for (const ibChar c : text)
						bytes.push_back(static_cast<char>(c));
					return ibString::FromUTF8(bytes);
				}
			}
		}
		return ibEmptyString;
	};

	for (const ibMcpTool::ibMcpArgument& argument : tool->Arguments()) {

		auto value = arguments.FindField(argument.Name());
		auto child = arguments.FindChild(argument.Name());

		// ABSENT IS NOT THIS GATE'S BUSINESS — a required one that never came is answered by
		// ibMcpMissingArgument, in its own words.
		if (!value && !child)
			continue;

		const ibMcpTool::ibMcpArgument::Kind kind = argument.KindOf();
		bool fits = true;

		switch (kind) {
			case ibMcpTool::ibMcpArgument::Kind::Whole:
				fits = !child && value && value->Kind() == ibDataKind::Number;
				break;
			case ibMcpTool::ibMcpArgument::Kind::Flag:
				fits = !child && value && value->Kind() == ibDataKind::Bool;
				break;
			case ibMcpTool::ibMcpArgument::Kind::Many:
				fits = !child && value && value->Kind() == ibDataKind::Array;
				break;
			case ibMcpTool::ibMcpArgument::Kind::Node:
				// A node may arrive either way — as a child, or as a value carrying one.
				fits = child || (value && value->Kind() == ibDataKind::Child);
				break;
			case ibMcpTool::ibMcpArgument::Kind::Any:
				// Whatever came is the right shape, because this gate is not the one that knows.
				// The TOOL checks it against the thing it is for — a property refuses a word it
				// does not have, in its own words, which is a better refusal than "takes string".
				fits = true;
				break;
			default:
				fits = !child && value && value->Kind() == ibDataKind::String;
				break;
		}

		if (!fits) {
			return ibString::Format(
				ibMcpText("'%s' takes %s for '%s', and %s came. Nothing was done."),
				tool->GetName(), shapeWord(kind), argument.Name(), arrived(value, child));
		}

		// …and said ONCE. Before the closed set: a word encoded twice is not in it either, and "not one of the
		// words" would send the caller looking for a spelling instead of at their encoder.
		if (const ibString once = value ? readOnce(*value) : ibEmptyString; !once.IsEmpty()) {
			return ibString::Format(
				ibMcpText("'%s' came to '%s' encoded as UTF-8 TWICE; read once it says \"%s\". Text travels as "
				  "UTF-8 once - hand the request characters, not their bytes (Perl: `use utf8`). Nothing was done."),
				argument.Name(), tool->GetName(), once);
		}

		// ⭐ AND A CLOSED SET IS CLOSED. `enum` is published in the schema, and a word outside it
		// used to reach the tool, where each one decided for itself what to do about it — some
		// refused, some took a default and carried on with a choice nobody made.
		if (argument.Values().empty() || !value || value->Kind() != ibDataKind::String)
			continue;

		const ibString said = value->AsString();
		bool known = false;
		ibString allowed;

		for (const ibString& word : argument.Values()) {
			known = known || word.IsSameAs(said, false);
			allowed += (allowed.IsEmpty() ? ibString() : ibString(ibT(", "))) + word;
		}

		if (!known) {
			return ibString::Format(
				ibMcpText("'%s' is not one of the words '%s' takes for '%s'. It takes: %s. Nothing was done."),
				said, tool->GetName(), argument.Name(), allowed);
		}
	}

	return ibEmptyString;
}

ibString ibMcpLineNaming(const ibString& text, const ibString& name)
{
	if (text.IsEmpty() || name.IsEmpty())
		return ibEmptyString;

	// A NAME IS A WORD OF THE LANGUAGE, so what may not touch it is what may be part of an
	// identifier. A dot on either side is fine and wanted: `Catalog.Goods.Ref` names Goods.
	const auto partOfAWord = [](ibChar symbol) {
		return ibIsAlnum(symbol) || symbol == ibT('_');
	};

	const ibString wanted = name.Lower();
	size_t at = 0;

	while (at <= text.length()) {

		const size_t end = text.find(ibT('\n'), at);
		const ibString line = text.Mid(at, (end == ibString::npos ? text.length() : end) - at);
		const ibString lower = line.Lower();

		for (size_t found = lower.find(wanted); found != ibString::npos;
			 found = lower.find(wanted, found + 1)) {

			const bool leftClear = found == 0 || !partOfAWord(lower[found - 1]);
			const size_t after = found + wanted.length();
			const bool rightClear = after >= lower.length() || !partOfAWord(lower[after]);

			if (leftClear && rightClear) {
				ibString trimmed = line;
				trimmed.Trim(true).Trim(false);
				return trimmed.length() > 200 ? trimmed.Left(197) + ibT("...") : trimmed;
			}
		}

		if (end == ibString::npos)
			break;
		at = end + 1;
	}

	return ibEmptyString;
}

int ibMcpSayObjectLinks(const ibString& text, ibMetaData* metaData,
	std::vector<ibDataValue>& into, std::set<long long>& seen)
{
	if (metaData == nullptr || text.IsEmpty())
		return 0;

	int wrong = 0;

	// `](oes:<digits>)` is the only place an id is a LINK — the target half of a markdown link.
	// A bare number in prose is a number.
	static const ibString s_marker = ibT("](oes:");

	for (size_t at = 0;;) {

		const size_t open = text.find(s_marker, at);
		if (open == ibString::npos)
			break;

		const size_t first = open + s_marker.length();
		size_t last = first;
		while (last < text.length() && ibIsDigit(text[last]))
			++last;

		at = last;

		if (last == first || last >= text.length() || text[last] != ibT(')'))
			continue;

		long long id = 0;
		if (!text.Mid(first, last - first).ToLongLong(&id))
			continue;

		if (!seen.insert(id).second)
			continue;      // the same object linked twice is one fact, not two

		// The label is what the WRITER believed the id names, and comparing the two is the whole
		// check. Scanned back to the opening bracket, stopping at a newline: a `[` on an earlier
		// line belongs to something else.
		ibString label;
		for (size_t back = open; back-- > 0; ) {
			if (text[back] == ibT('\n'))
				break;
			if (text[back] == ibT('[')) {
				label = text.Mid(back + 1, open - back - 1);
				break;
			}
		}

		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
		entry->AddField(ibT("id"), ibDataValue::Int(id));
		if (!label.IsEmpty())
			entry->SetValue(ibT("label"), label);

		ibValueMetaObject* target = ibFindMetaObjectById(metaData, id);

		if (target == nullptr) {
			entry->AddField(ibT("broken"), ibDataValue::Bool(true));
			++wrong;
		}
		else {
			entry->SetValue(ibT("resolves"), target->GetName());
			entry->SetValue(ibT("kind"), target->GetClassName());

			// 🛑 ONLY A LABEL WRITTEN AS A NAME IS COMPARED WITH THE NAME. A link's visible text is
			// prose and is under no obligation to be an identifier — `[the balance register](oes:…)`
			// is good writing, and comparing that against `GoodsInWarehouses` would report every
			// well-written note as broken. A single word with no space in it, though, IS somebody
			// writing the object's name, and then a disagreement is a disagreement.
			const bool namedRatherThanDescribed =
				!label.IsEmpty() && label.Find(ibT(' ')) == ibNOT_FOUND
				&& label.Find(ibT('\t')) == ibNOT_FOUND;

			if (namedRatherThanDescribed && !stringUtils::IsSameAs(label, target->GetName())) {
				entry->AddField(ibT("agrees"), ibDataValue::Bool(false));
				++wrong;
			}
		}

		into.push_back(ibDataValue::Child(entry));
	}

	return wrong;
}

void ibMcpSayObject(const ibValueMetaObject* object, ibDataNode& node, bool withText)
{
	if (object == nullptr)
		return;

	// Asked of the object, in the object's own words. Nothing here knows a storage key, so a
	// metatype is free to change how it saves itself without changing what a caller reads.
	node.SetValue(ibT("id"), object->GetAppMetaId());   // the application's metaId (core/appMetaId.h)
	node.SetValue(ibT("name"), object->GetName());
	node.SetValue(ibT("kind"), object->GetClassName());

	// Only when there is one. A synonym that equals the name says nothing, and most objects
	// never get one — an empty key per object is a line of noise in every answer.
	const ibString synonym = object->GetSynonym();
	if (!synonym.IsEmpty() && synonym != object->GetName())
		node.SetValue(ibT("synonym"), synonym);

	// ⭐ THE THIRD SURFACE, and it was the one nothing here read. Every metaobject has carried a
	// `Comment` all along — the short line that says WHY this thing exists at all, sitting in the
	// property list where whoever opens the object meets it — and no tool ever answered with it.
	// A field written by one half of the room and invisible to the other is not a surface; it is a
	// place things get written and lost (Max, 2026-09-02: *"they are everywhere, you simply have
	// not connected them yet"*).
	//
	// Said BEFORE the long texts and outside the `withText` gate, because it is one line: a
	// listing that carries it stays a listing.
	const ibString comment = object->GetComment();
	if (!comment.IsEmpty())
		node.SetValue(ibT("comment"), comment);

	if (!withText)
		return;

	const ibString help = object->GetHelpContent();
	if (!help.IsEmpty())
		node.SetValue(ibT("help"), help);

	const ibString note = object->GetNoteContent();
	if (!note.IsEmpty())
		node.SetValue(ibT("note"), note);

	// ⭐⭐ A LINK BY NUMBER GOES STALE WITHOUT BREAKING, and that is the whole reason this is here.
	// Notes address other objects as `[Goods](oes:1005)` — by id, because an id survives a rename.
	// It does NOT survive the id itself moving, and when one moves the link still resolves: to the
	// NEXT object along. Nothing reads as wrong. The reader follows it, opens a different register,
	// and carries on confidently. Measured on this tree 2026-09-09: a root note pointed at 1029 /
	// 1041 / 1068 for objects that are 1017 / 1029 / 1056 — every link landed on its neighbour.
	//
	// So what the links resolve to NOW travels beside the text. The text itself is deliberately
	// NOT rewritten: note_read is also how a caller reads a note in order to edit it, and an
	// annotation added on the way out would be written back as part of it.
	if (ibMetaData* metaData = const_cast<ibMetaData*>(object->GetMetaData())) {

		std::vector<ibDataValue> links;
		std::set<long long> seen;
		int wrong = ibMcpSayObjectLinks(note, metaData, links, seen);
		wrong += ibMcpSayObjectLinks(help, metaData, links, seen);
		wrong += ibMcpSayObjectLinks(comment, metaData, links, seen);

		if (!links.empty()) {
			node.AddField(ibT("links"), ibDataValue::Array(links));
			if (wrong > 0) {
				node.SetValue(ibT("linksNote"),
					ibMcpText("Some links here do not name what they used to. `agrees: false` means the id "
					  "resolves, but to a DIFFERENT object than the link's own text says - following it "
					  "reads the wrong object and looks perfectly normal; `broken: true` means nothing "
					  "carries that id at all. Trust `resolves`, not the text, and correct the note."));
			}
		}
	}
}

namespace {

// What a value IS, in one word, taken from the KIND the value writes itself as rather than from a
// hand-kept table of property classes: a list like that is right until the day somebody adds a class.
ibString KindOf(const ibDataValue& value)
{
	switch (value.Kind()) {
		case ibDataKind::Bool:    return ibT("boolean");
		case ibDataKind::Number:  return ibT("number");
		case ibDataKind::String:  return ibT("string");
		case ibDataKind::Date:    return ibT("date");
		case ibDataKind::Guid:    return ibT("guid");
		case ibDataKind::Binary:  return ibT("binary");
		case ibDataKind::Child:   return ibT("structure");
		case ibDataKind::Array:   return ibT("list");
		default: break;
	}
	return ibT("empty");
}

// ⭐ A PROPERTY THAT HOLDS A METAOBJECT OF ITS OWN — a catalog's Code, Description, Ref, its two modules — writes that
// metaobject whole as its node, and its Id is a field of it. One question, two readers: the walk that says properties
// names such a value rather than unfolding it, and the write does not take one (ibMcpSetProperty).
bool HoldsMetaObject(const ibDataValue& value)
{
	return value.Kind() == ibDataKind::Child && value.AsChild() && value.AsChild()->FindField(ibT("Id"));
}

// WHICH GROUP EACH PROPERTY IS IN — and it is worth knowing exactly how little that means.
//
// ⚠ A CATEGORY IS NOT PART OF THE MODEL. It exists so the object inspector has something to draw
// its tree of headings from (Max, 2026-09-01: *"their job is just to show elements in groups; we
// had to work around it with this category property"*) — a display skeleton, not a classification
// anything may reason about. Nothing here branches on it and nothing should: it is carried as one
// word beside a property, purely so a reader can tell belonging — this one is the caption, these
// are the settings — instead of meeting forty flat names.
//
// It is at least DECLARED rather than guessed: a property is created INTO a category
// (`CreateProperty(m_categoryCommon, …)`), categories nest, and the object holds the root. Walked
// once here into (name, group) pairs, in the order the inspector shows them.
void CollectCategories(const ibPropertyCategory* category,
	std::vector<std::pair<ibString, ibString>>& into)
{
	if (category == nullptr)
		return;

	const ibString label = category->GetLabel();

	for (unsigned int index = 0; index < category->GetPropertyCount(); ++index)
		into.emplace_back(category->GetPropertyName(index), label);

	for (unsigned int index = 0; index < category->GetCategoryCount(); ++index)
		CollectCategories(category->GetCategory(index), into);
}

} // namespace

// ⭐⭐ A CAPTION IS SAID AS ITS CELLS, WHEREVER IT IS SAID. The walk that reads properties and the
// answer to a write are the same fact about the same property, and they were said two different
// ways: the walk unfolded the languages, the write answered with `GetNodeValue`.
//
// 🛑 AND THE NODE VALUE IS THE STORED FORM. Writing a synonym over MCP therefore answered
// `en = 'Storage sites';` to a caller who had sent "Storage sites" — the template handed back as if
// it were the value (measured live, 2026-09-03, minutes after the same confusion was renamed out of
// the property with GetValueAsRawString). One place says a caption now, and both roads call it.
void ibMcpSayCaption(const ibPropertyTString* caption, ibDataNode& into)
{
	if (caption == nullptr)
		return;

	ibDataNode& byLanguage = into.Child(ibT("value"));

	for (const ibLocalizationEntry& cell : caption->GetValueAsTranslate().GetTranslations())
		byLanguage.SetValue(cell.m_code, cell.m_data);
}

// 🛑⭐⭐ NO METAOBJECT IS PUT IN HERE EITHER (Max, 2026-12-15). The choice's words below say and read what a choice
// holds, and every field they name is a column a source lists (choiceHolder.h): a neighbour the form's source's, a
// parameter the source's of what is chosen, a switch's type the field's it stands in; a value is read in a column's type
// (ReadValue). #773 included the attribute metaobject here to ask a parameter its type. If you are about to include a
// metaCollection header for a choice, you are doing it wrong: look at how the sources answer (srcDataObject.h) — the
// answer is there, or is theirs to give.
//
// ⭐ NAMED BY THE INSPECTOR'S OWN WORDS — ibChoiceHolderFieldName for a neighbour, ibChoiceTargetFieldName
// for a field of what is chosen, `<gone>` where the inspector says `<gone>` — so MCP and the studio's line
// cannot spell one field two ways. A field deleted from the application does not reach here: the choice has
// dropped it already (variantChoiceLink.cpp).
void ibMcpSayChoiceLink(const ibPropertyObject* field, const ibChoiceTypeLinkDescription& linkDesc, ibDataNode& into)
{
	into.SetValue(ibT("link"), linkDesc.IsOk() ? ibChoiceHolderFieldName(field, linkDesc.m_source) : ibString());

	const ibMetaData* metaData = field != nullptr ? field->GetMetaData() : nullptr;
	into.SetValue(ibT("governed_type"), linkDesc.m_governedType != 0 && metaData != nullptr
		? metaData->GetNameObjectFromId(linkDesc.m_governedType) : ibString());
}

namespace {

// ⭐ A VALUE IN THE WORDS A CALLER WRITES — a Boolean and a number as JSON says them, any other as it reads (a date, an
// enumeration's member by its name, a text), and one of a type this application no longer has as <gone>. A switch's
// item and a choice parameter's fixed value are said alike (#773). Read raw they were nodes only ibDeserializeValue
// reads, said as {} whatever they held.
void SayValue(const ibDataNode& stored, const ibMetaData* metaData, ibDataNode& into)
{
	try {
		const ibValue value = ibDeserializeValue(stored, metaData);
		switch (value.GetType()) {
		case ibValueTypes::TYPE_BOOLEAN: into.AddField(ibT("value"), ibDataValue::Bool(value.GetBoolean())); break;
		case ibValueTypes::TYPE_NUMBER:  into.AddField(ibT("value"), ibDataValue::Number(value.GetNumber())); break;
		default:
			// The type's empty value is said as nothing, the one way ReadValue takes it back: its text is the declared
			// one in the studio (EnumerationRef.Kinds.EmptyRef), which no member is found by.
			if (value.IsEmpty())
				into.AddField(ibT("value"), ibDataValue());
			else
				into.SetValue(ibT("value"), value.GetString());
			break;
		}
	}
	catch (const ibCoreException&) {
		into.SetValue(ibT("value"), ibString(ibMcpText("<gone>")));   // a type this application no longer has
	}
}

// …AND TAKEN IN THE SAME WORDS, made of the type `typeDesc` describes, as typed text is: a value packed as a row stores it
// taken as it is, a Boolean and a number as they are, a text looked for in the type (an enumeration's member by its name,
// a date read from it) unless the type holds a string. Nothing said — null, or an empty text where the type holds none —
// is the type's own empty value, never looked for (#876). No type (nothing to read it in) — the value as said. `whose`
// names what holds that type, for the refusal. Whether the value is OF the type is the caller's question, asked in its
// words.
bool ReadValue(const ibDataNode& item, const ibTypeDescription* typeDesc, const ibMetaData* metaData,
	const ibString& whose, ibValue& value, ibString& refusal)
{
	try {
		if (const auto packed = item.FindChild(ibT("value")))
			value = ibDeserializeValue(*packed, metaData);
		else if (const auto said = item.FindField(ibT("value"))) {
			switch (said->Kind()) {
			case ibDataKind::Bool:   value = ibValue(said->AsBool());   break;
			case ibDataKind::Number: value = ibValue(said->AsNumber()); break;
			case ibDataKind::Empty:
				if (typeDesc != nullptr)
					value = ibValueTypeDescription::AdjustValue(*typeDesc, metaData);
				break;
			case ibDataKind::String:
				if (typeDesc == nullptr || typeDesc->ContainType(g_valueStringCLSID))
					value = ibValue(said->AsString());
				else if (said->AsString().IsEmpty())
					value = ibValueTypeDescription::AdjustValue(*typeDesc, metaData);
				else {
					const ibValue empty = ibValueTypeDescription::AdjustValue(*typeDesc, metaData);
					std::vector<ibValue> found;
					if (empty.FindValue(said->AsString(), ibChoiceCondition(), found) && !found.empty())
						value = found.front();
					else {
						refusal = ibString::Format(ibMcpText("'%s' is not a %s - %s holds that type."),
							said->AsString(), empty.GetClassName(), whose);
						return false;
					}
				}
				break;
			default: break;
			}
		}
	}
	catch (const ibCoreException& err) {
		refusal = err.GetErrorDescription();   // a packed value of a type the application lacks
		return false;
	}
	return true;
}

} // namespace

// The declaration the studio's own window picks, found before any row is (mcpTool.h). The name is the object's own
// member, asked of it as a query's named constant is (ResolveQueryConstant); a name written whole is this type's only
// when it begins with this type's name, either way of writing it.
bool ibMcpReadDeclared(const ibString& said, const ibTypeDescription& typeDesc, const ibMetaData* metaData, ibValue& value)
{
	for (const ibClassId& clsid : typeDesc.GetClsidList()) {
		if (!IsReference(clsid) || metaData == nullptr || !metaData->IsRegisterCtor(clsid))
			continue;
		const ibValue empty = metaData->CreateObject(clsid);
		ibValueReferenceDataObject* reference = nullptr;
		if (!empty.ConvertToValue(reference) || reference == nullptr)
			continue;
		const ibString prefix = empty.GetClassName() + ibT(".");
		ibString member;
		if (!said.StartsWith(prefix, &member) && !said.StartsWith(reference->GetMetaObject()->GetFullName() + ibT("."), &member))
			member = said;
		ibValue live;
		ibValueReferenceDataObject* item = nullptr;
		if (!reference->GetMetaObject()->ResolveQueryConstant(member, live) || !live.ConvertToValue(item) || item == nullptr)
			continue;
		value = ibValue(new ibValuePredefined(clsid_appMetaId(clsid), item->GetGuid(), prefix + member));
		return true;
	}
	if (ibDateTime date; typeDesc.ContainType(g_valueDateCLSID) && !typeDesc.ContainType(g_valueStringCLSID) && date.FromString(said)) {
		value = ibValue(date);
		return true;
	}
	return false;
}

// 🛑 AN UNKNOWN TYPE IS REFUSED HERE, at the caller's door (mcpTool.h). The node's own reader keeps an id nobody knows and
// passes over an entry with none, since an application is read through it before its types are registered. Taken straight
// from a caller, a column with a wrong id came back String, one with a name alone held no type, and form_set answered both
// as done (2026-12-26).
bool ibMcpReadTypeDescription(const ibMetaData* metaData, const ibString& named, const ibDataValue& said,
	const std::vector<ibClassId>* offered, ibTypeDescription& typeDesc, ibString& refusal)
{
	const auto find = [metaData](const auto& type) -> const ibCtorAbstractType* {
		return metaData != nullptr ? metaData->GetAvailableCtor(type) : ibValue::GetAvailableCtor(type);
	};
	const auto holds = [&held = typeDesc.GetClsidList()](const ibClassId& clsid) {
		return std::find(held.begin(), held.end(), clsid) != held.end();
	};

	// One type, found and allowed; null, refused in words.
	const auto read = [&](const ibDataValue& entry) -> const ibCtorAbstractType* {
		const std::optional<ibDataNode> object = entry.Kind() == ibDataKind::Child ? entry.AsChild() : std::nullopt;
		const std::optional<ibDataValue> id = object ? object->FindField(ibT("TypeId")) : std::nullopt;
		const std::optional<ibDataValue> name = object ? object->FindField(ibT("TypeDesc")) : std::optional<ibDataValue>(entry);
		const bool byName = name && name->Kind() == ibDataKind::String;

		const ibCtorAbstractType* type = byName ? find(name->AsString()) : nullptr;
		if (id) {
			// THE ID IS THE IDENTITY: a reference's name has the object's name in it, so one read before a rename names
			// nothing and is passed over. A name of ANOTHER type is a mistake, and which of the two is the caller's to say.
			unsigned long long parsed = 0;
			const ibString digits = id->Kind() == ibDataKind::String ? id->AsString()
				: id->Kind() == ibDataKind::Number ? ibString::Format(ibT("%llu"), static_cast<unsigned long long>(id->AsUInt()))
				: ibString();
			const ibCtorAbstractType* const byId = digits.ToULongLong(&parsed) ? find(static_cast<ibClassId>(parsed)) : nullptr;
			if (byId == nullptr) {
				refusal = ibString::Format(ibMcpText("TypeId '%s' is not a type this application knows. type_list gives the "
					"ids, sent as text; a type's name alone, in TypeDesc, is enough."), digits);
				return nullptr;
			}
			if (type != nullptr && type->GetClassType() != byId->GetClassType()) {
				refusal = ibString::Format(ibMcpText("TypeId '%s' is '%s', and the TypeDesc beside it says '%s' - send the one "
					"that is meant."), digits, byId->GetClassName(), type->GetClassName());
				return nullptr;
			}
			type = byId;
		}
		if (type == nullptr) {
			refusal = byName
				? ibString::Format(ibMcpText("'%s' is not a type this application knows. type_list shows the names."),
					name->AsString())
				: ibMcpText("A type is said by its name (\"Number\", \"CatalogRef.Goods\"), or by the object metadata_get gives "
					"for one, with its TypeId or its TypeDesc.");
			return nullptr;
		}

		if (offered != nullptr && !holds(type->GetClassType())
			&& std::find(offered->begin(), offered->end(), type->GetClassType()) == offered->end()) {
			ibString takes;
			for (const ibClassId& clsid : *offered)
				if (const ibCtorAbstractType* const may = find(clsid))
					takes << (takes.IsEmpty() ? ibT("") : ibT(", ")) << may->GetClassName();
			refusal = ibString::Format(ibMcpText("'%s' cannot hold a '%s'. It takes: %s."), named, type->GetClassName(),
				takes.IsEmpty() ? ibMcpText("nothing") : takes);
			return nullptr;
		}
		return type;
	};

	const std::optional<ibDataNode> shape = said.Kind() == ibDataKind::Child ? said.AsChild() : std::nullopt;
	std::optional<ibDataValue> types;
	if (!shape || shape->Has(ibT("TypeId")) || shape->Has(ibT("TypeDesc")))
		types = ibDataValue::Array(std::vector<ibDataValue>{ said });
	else
		types = shape->FindField(ibT("Types"));

	// A type held already keeps its length and its precision, a new one begins with its kind's.
	ibTypeDescription described = typeDesc;
	if (types) {
		if (types->Kind() != ibDataKind::Array) {
			refusal = ibMcpText("Types is a list - of types' names, or of the objects metadata_get gives for them.");
			return false;
		}
		described.ClearMetaType();
		for (const ibDataValue& entry : types->AsArray()) {
			const ibCtorAbstractType* const type = read(entry);
			if (type == nullptr)
				return false;
			if (holds(type->GetClassType()))
				described.AppendMetaType(type->GetClassType(), typeDesc.GetTypeData());
			else
				described.AppendMetaType(type->GetClassType());
		}
	}

	// …and the qualifiers the shape names, over those, judged by the node's own reader.
	if (shape) {
		ibDataValue written;
		ibTypeDescriptionMemory::WriteNode(written, described);
		const std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>(*written.AsChild());
		for (const auto& [field, value] : shape->Fields())
			if (field != ibT("Types"))
				node->SetField(field, value);
		bool readable = false;
		try { readable = ibTypeDescriptionMemory::ReadNode(ibDataValue::Child(node), described); }
		catch (const ibCoreException&) { readable = false; }   // a value of the wrong kind — refused below, in words
		if (!readable) {
			refusal = ibMcpText("That is not a type description this platform can read. Send back the "
				"shape metadata_get gives, with your changes in it.");
			return false;
		}
	}
	typeDesc = described;
	return true;
}

// A link's value is said where it comes from: a field beside this one, and what becomes of the value on its change.
void ibMcpSayChoiceParameterLinks(const ibPropertyObject* field, const ibChoiceParameterLinksDescription& paramsDesc,
	ibDataNode& into)
{
	for (const ibChoiceParameterLinkDescription& row : paramsDesc.m_rows) {
		auto cell = std::make_shared<ibDataNode>();
		cell->SetValue(ibT("from"), ibChoiceHolderFieldName(field, row.m_source));
		cell->SetValue(ibT("on_change"),
			ibString(row.m_onChange == ibChoiceParameterOnChange::Keep ? ibT("keep") : ibT("clear")));

		const ibString parameter = ibChoiceTargetFieldName(field, row.m_parameter);
		into.AddField(!parameter.IsEmpty() ? parameter : ibMcpText("<gone>"), ibDataValue::Child(cell));
	}
}

// …and a choice parameter by the value it holds (#773), in the words it is written in — `{"Kind": "Goods"}`: a Boolean
// or a number as JSON writes one, anything else as it reads.
void ibMcpSayChoiceParameters(const ibPropertyObject* field, const ibChoiceParametersDescription& paramsDesc,
	ibDataNode& into)
{
	const ibMetaData* metaData = field != nullptr ? field->GetMetaData() : nullptr;
	for (const ibChoiceParameterDescription& row : paramsDesc.m_rows) {
		ibDataNode said;
		SayValue(row.m_value, metaData, said);
		const ibString parameter = ibChoiceTargetFieldName(field, row.m_parameter);
		const auto value = said.FindField(ibT("value"));
		into.AddField(!parameter.IsEmpty() ? parameter : ibMcpText("<gone>"), value ? *value : ibDataValue());
	}
}

namespace {

// The id a name stands for in one of the property's lists, as the list holds it (the application's metaId among them), and every
// name the list offers — for the refusal.
std::int64_t ChoiceNamed(const ibPropertyChoiceList& list, const ibString& asked, ibString& offered)
{
	std::int64_t found = 0;
	for (unsigned int idx = 0; idx < list.GetCount(); idx++) {
		offered << (offered.IsEmpty() ? ibT("") : ibT(", ")) << list.GetName(idx);
		if (list.GetName(idx).IsSameAs(asked, false))
			found = list.GetId(idx);
	}
	return found;
}

// ⭐ A SWITCH'S ITEMS, IN THE WORDS A CALLER WRITES — each its value as JSON says one (a Boolean, a number; any other as it
// reads: a date, an enumeration's member by its name, a text) and its presentation as stored, every language at once
// (empty: the value's own). Read raw they were nodes only ibDeserializeValue reads, said as {} whatever they held.
ibDataValue SayChoices(const ibPropertyChoices* property)
{
	const ibPropertyObject* const holder = property->GetPropertyObject();   // CONST: the non-const GetMetaData wxFAILs
	const ibMetaData* const metaData = holder != nullptr ? holder->GetMetaData() : nullptr;

	std::vector<ibDataValue> items;
	for (const ibChoiceDescription& row : property->GetValueAsChoicesDesc().m_rows) {
		auto item = std::make_shared<ibDataNode>();
		SayValue(row.m_value, metaData, *item);
		item->SetValue(ibT("presentation"), row.m_presentation);
		items.push_back(ibDataValue::Child(item));
	}
	return ibDataValue::Array(std::move(items));
}

// …AND TAKEN IN THE SAME WORDS, each value made of the type of the field the switch stands in, as typed text is: a text
// looked for in it (an enumeration's member by its name, a date read from it), a value packed as a row stores it taken as
// it is. One of another type is refused with the type it should be — never cleared behind the caller's back, as a list
// left from another type is (ibPropertyChoices::SetValue, which holds the rest to the type's qualifiers). NOTHING SAID
// is the type's own empty value - null, and an empty text where the type is not a text: an "All" item's empty reference.
// It is never looked for: every member holds an empty text, and the first of them was taken (#876). A presentation
// is a caption: every language at once where the application declares several (ibMcpCaptionInEveryLanguage); one that is
// the value's own text is kept as none, as a script's (ibPropertyChoices::SetDataValue). Sent raw, a number went in as an
// empty node and every value was lost while the call answered ok (2026-11-24, driving a form over MCP).
bool ReadChoices(const ibPropertyChoices* property, const ibDataValue& given, ibChoicesDescription& choicesDesc,
	ibString& refusal)
{
	const ibPropertyObject* const holder = property->GetPropertyObject();   // CONST: the non-const GetMetaData wxFAILs
	const ibMetaData* const metaData = holder != nullptr ? holder->GetMetaData() : nullptr;

	// The field the switch stands in holds the type — up the attach chain, the switch being its view. None, or no type
	// yet: the values as said.
	const ibBackendTypeFactory* typed = holder != nullptr ? holder->GetAttachOwner<ibBackendTypeFactory>() : nullptr;
	if (typed != nullptr && typed->GetClsidCount() == 0)
		typed = nullptr;

	choicesDesc.Clear();
	if (given.Kind() == ibDataKind::Empty)
		return true;   // none: the switch offers nothing
	if (given.Kind() != ibDataKind::Array) {
		refusal = ibMcpText("A switch's items are a list, in order: [{\"value\": <a value of the field's type>, "
			"\"presentation\": \"<its text; empty for the value's own>\"}]. A null value is the type's empty one, as an \"All\" "
			"item has. An empty list empties it.");
		return false;
	}

	for (const ibDataValue& one : given.AsArray()) {
		const auto item = one.AsChild();
		if (!item) {
			refusal = ibMcpText("Each item is an object, {value, presentation}.");
			return false;
		}

		ibValue value;
		if (!ReadValue(*item, typed != nullptr ? &typed->GetTypeDesc() : nullptr, metaData, ibMcpText("the switch's field"),
				value, refusal))
			return false;

		// (Held to the type's qualifiers where every road ends, ibPropertyChoices::SetValue.)
		if (typed != nullptr && !typed->GetTypeDesc().ContainType(value.GetClassType())) {
			refusal = ibString::Format(ibMcpText("'%s' is a %s - the switch's field holds %s, and every item is of it."),
				value.GetString(), value.GetClassName(), typed->AdjustValue().GetClassName());
			return false;
		}

		ibString presentation;
		if (const auto text = item->FindField(ibT("presentation")); text && text->Kind() != ibDataKind::Empty) {
			if (text->Kind() != ibDataKind::String) {
				refusal = ibMcpText("An item's presentation is a text.");
				return false;
			}
			presentation = text->AsString();
		}
		if (presentation == value.GetString())
			presentation.Clear();
		if (!ibMcpCaptionInEveryLanguage(metaData, presentation,
				ibString::Format(ibMcpText("The presentation of '%s'"), value.GetString()), refusal))
			return false;

		ibChoiceDescription row;
		ibSerializeValue(value, row.m_value);
		row.m_presentation = presentation;
		choicesDesc.m_rows.push_back(std::move(row));
	}
	return true;
}

} // namespace

bool ibMcpReadChoiceParameterLinks(const ibPropertyObject* field,
	const ibString& named, const ibDataNode& rows, ibChoiceParameterLinksDescription& paramsDesc, ibString& refusal)
{
	const ibMetaData* metaData = field != nullptr ? field->GetMetaData() : nullptr;
	if (metaData == nullptr) {
		refusal = ibMcpText("There is no such property.");
		return false;
	}

	// The fields a value may come from — the same for every row, so they are asked once: each the path a row stores and
	// how it is spelled, through the dot for what a control reaches (#616).
	const std::vector<ibChoiceHolderField> sources = ibChoiceHolderFields(field);

	// …and the parameters, which are the TARGET's fields and so depend on which type it is.
	ibPropertyChoiceList targets;
	ibFieldReferenceTypes(field, targets);

	paramsDesc.Clear();

	// ⭐⭐ BOTH HALVES OF THE NODE, because a row may be written either way and the two do not
	// land in the same place: a bare name is a FIELD, while `{from, on_change}` is a PROPERTY
	// holding a child node — which is what ibDataNode::FindChild reads (dataBuilder.cpp).
	//
	// 🛑 THIS WALKED THE FIELDS ALONE, so the short form was written and the long one was
	// DROPPED WITHOUT A WORD: the call came back reporting what was already set, which reads
	// exactly like a call that asked to read. And the long form is the only way to say `keep`,
	// so it could not be set at all — over a tool whose own description
	// offers that spelling (found 2026-09-23, driving the tool over the wire).
	std::vector<ibString> given;
	for (const auto& entry : rows.Fields())
		given.push_back(entry.first);

	for (const ibString& parameter : given) {

		ibChoiceParameterLinkDescription row;

		// The parameter, looked for in every type this field may hold: a composite field refers
		// to more than one thing and they do not have the same fields.
		ibString offeredParameters;
		for (unsigned int type = 0; type < targets.GetCount() && !row.m_parameter.IsOk(); type++) {
			ibPropertyChoiceList fields;
			ibChoiceParameterList(field, ibAppMetaId(targets.GetId(type)), fields);
			ibString ofThisType;
			row.m_parameter = ChoiceNamed(fields, parameter, ofThisType);
			if (!ofThisType.IsEmpty())
				offeredParameters << (offeredParameters.IsEmpty() ? ibT("") : ibT(", ")) << ofThisType;
		}

		if (!row.m_parameter.IsOk()) {
			refusal = offeredParameters.IsEmpty()
				? ibString::Format(ibMcpText("'%s' refers to nothing whose fields could be filtered - a choice "
					"parameter narrows a list of something."), named)
				: ibString::Format(ibMcpText("'%s' is not a field of what '%s' refers to. These are: %s."),
					parameter, named, offeredParameters);
			return false;
		}

		// The value's source, and optionally what becomes of an already chosen value.
		auto cell = rows.FindChild(parameter);
		auto said = cell ? cell->FindField(ibT("from")) : rows.FindField(parameter);
		auto mode = cell ? cell->FindField(ibT("on_change")) : std::optional<ibDataValue>();
		if (mode) {
			const ibString word = mode->AsString();
			if (word.IsSameAs(ibT("keep"), false)) row.m_onChange = ibChoiceParameterOnChange::Keep;
			else if (!word.IsSameAs(ibT("clear"), false)) {
				refusal = ibString::Format(
					ibMcpText("'%s' is not what can become of a value: clear or keep."), word);
				return false;
			}
		}

		// 🛑 A LINK TAKES ITS VALUE FROM A FIELD, NEVER HOLDS ONE. A value written here (`"Closed": false`, or
		// `{"value": …}`) used to read as an empty name, and an empty name removes the row: the call meant to add a
		// condition took one away and answered as if it had done what it was asked. A fixed value is a choice parameter,
		// a table of its own (#773).
		if ((said && said->Kind() != ibDataKind::String && said->Kind() != ibDataKind::Empty)
			|| (cell && (cell->FindField(ibT("value")) || cell->FindChild(ibT("value"))))) {
			refusal = ibString::Format(
				ibMcpText("'%s' is given a value - a link takes its value from a FIELD beside '%s', by name. A fixed value "
					"is a choice parameter: metadata_set_choice {id, values: {\"%s\": <a value of its type>}}, or the "
					"ChoiceParameters property of a form's field."),
				parameter, named, parameter);
			return false;
		}
		const ibString from = said ? said->AsString() : ibString();

		// An empty source removes the row rather than writing a condition over nothing.
		if (from.IsEmpty())
			continue;

		ibString offeredSources;
		const ibChoiceHolderField* source = nullptr;
		for (const ibChoiceHolderField& candidate : sources) {
			offeredSources << (offeredSources.IsEmpty() ? ibT("") : ibT(", ")) << candidate.m_spelled;
			if (source == nullptr && candidate.m_spelled.IsSameAs(from, false))
				source = &candidate;
		}
		// ⭐ …OR A FIELD DEEPER, through a reference by the dot (`Counterparty.Region`), any number of hops: the neighbour
		// the name starts with, and the words after it walked from what it refers to. A word its level has nothing called
		// is refused with what that level offers (Max, 2026-12-16: "through the references we can name a very deep link").
		std::vector<ibValue> walked;
		ibChoiceHolderField deep;
		if (source == nullptr) {
			try {
				deep = ibChoiceHolderFieldNamed(field, from, walked);
			}
			catch (const ibCoreException& err) {
				refusal = err.GetErrorDescription();
				return false;
			}
			if (deep.m_column != nullptr)
				source = &deep;
		}
		if (source == nullptr) {
			refusal = offeredSources.IsEmpty()
				? ibString::Format(ibMcpText("'%s' stands beside no other field to take a value from."), named)
				: ibString::Format(ibMcpText("'%s' is not a field standing beside '%s'. These are: %s."),
					from, named, offeredSources);
			return false;
		}

		// ⭐ …AND A PARAMETER THAT CAN HOLD WHAT IT HOLDS. One that cannot writes a condition no row ever meets — an empty
		// list and nothing saying why; the dialog does not offer such a pair, and this door refuses it with what the field
		// does fill, by the dialog's own question (Max, 2026-11-09, `Parent ← Object.Counterparty` taken without a word).
		std::vector<ibAppMetaId> fits;
		ibChoiceParametersForSource(field, *source, fits);
		if (std::find(fits.begin(), fits.end(), row.m_parameter) == fits.end()) {
			ibString filled;
			for (const ibAppMetaId& fit : fits)
				filled << (filled.IsEmpty() ? ibT("") : ibT(", ")) << ibChoiceTargetFieldName(field, fit);
			refusal = filled.IsEmpty()
				? ibString::Format(ibMcpText("'%s' holds nothing a field of what '%s' refers to can hold, so no parameter "
					"takes its value."), from, named)
				: ibString::Format(ibMcpText("'%s' cannot hold what '%s' holds - the list would never show a value. "
					"'%s' fills: %s."), parameter, from, from, filled);
			return false;
		}

		row.m_source = source->m_path;
		paramsDesc.SetRow(row);
	}

	return true;
}

// ⭐ THE CHOICE PARAMETERS (#773) TAKE THEIR ROWS IN THE SHAPE THEY ARE READ IN — `{"Kind": "Goods", "DeletionMark":
// false}`: a field of what is chosen, found as a link's parameter is, and the value read in that field's type as a
// switch's item is read in its field's. A reference holds a value its application declares — a predefined item by its
// name, `EmptyRef`, an enumeration's member (ibMcpReadDeclared); a catalog item or a document a person enters is no fixed
// value, it is a link's. Null is the field's empty value, a field left out has no row; the rows given replace the table.
bool ibMcpReadChoiceParameters(const ibPropertyObject* field,
	const ibString& named, const ibDataNode& rows, ibChoiceParametersDescription& paramsDesc, ibString& refusal)
{
	const ibMetaData* metaData = field != nullptr ? field->GetMetaData() : nullptr;
	if (metaData == nullptr) {
		refusal = ibMcpText("There is no such property.");
		return false;
	}

	ibPropertyChoiceList targets;
	ibFieldReferenceTypes(field, targets);

	paramsDesc.Clear();
	for (const auto& entry : rows.Fields()) {
		const ibString& parameter = entry.first;

		ibChoiceParameterDescription row;
		ibString offeredParameters;
		for (unsigned int type = 0; type < targets.GetCount() && !row.m_parameter.IsOk(); type++) {
			ibPropertyChoiceList fields;
			ibChoiceParameterList(field, ibAppMetaId(targets.GetId(type)), fields);
			ibString ofThisType;
			row.m_parameter = ChoiceNamed(fields, parameter, ofThisType);
			if (!ofThisType.IsEmpty())
				offeredParameters << (offeredParameters.IsEmpty() ? ibT("") : ibT(", ")) << ofThisType;
		}
		if (!row.m_parameter.IsOk()) {
			refusal = offeredParameters.IsEmpty()
				? ibString::Format(ibMcpText("'%s' refers to nothing whose fields could be filtered - a choice "
					"parameter narrows a list of something."), named)
				: ibString::Format(ibMcpText("'%s' is not a field of what '%s' refers to. These are: %s."),
					parameter, named, offeredParameters);
			return false;
		}

		ibValue held;   // what the parameter's column is read through, for as long as it is read below
		const ibBackendSourceColumn* target = ibChoiceTargetField(field, row.m_parameter, held);
		if (target == nullptr) {   // found among the parameters above, so the field is there to read
			refusal = ibString::Format(ibMcpText("'%s' is not a field of what '%s' refers to."), parameter, named);
			return false;
		}
		const ibTypeDescription& typeDesc = target->GetTypeDesc();
		if (!ibIsChoiceParameterType(typeDesc)) {
			refusal = ibString::Format(ibMcpText("'%s' holds %s - no fixed value is held for it; a fixed value is held for "
				"a Boolean, an enumeration, a number, a string, a date or a reference (a value its application declares). "
				"Narrow '%s' by such a field through a link instead (metadata_set_choice {id, parameters})."),
				parameter, ibValueTypeDescription::AdjustValue(typeDesc, metaData).GetClassName(), named);
			return false;
		}

		ibDataNode item;   // a bare value, or {"value": …} as a packed one is read back
		if (entry.second.Kind() == ibDataKind::Child)
			item = *entry.second.AsChild();
		else
			item.AddField(ibT("value"), entry.second);
		ibValue value;
		if (!(entry.second.Kind() == ibDataKind::String && ibMcpReadDeclared(entry.second.AsString(), typeDesc, metaData, value))
			&& !ReadValue(item, &typeDesc, metaData, ibString::Format(ibT("'%s'"), parameter), value, refusal))
			return false;
		if (!typeDesc.ContainType(ibMaterializePredefinedValue(value, metaData).GetClassType())) {
			refusal = ibString::Format(ibMcpText("'%s' is a %s - '%s' holds %s."), value.GetString(), value.GetClassName(),
				parameter, ibValueTypeDescription::AdjustValue(typeDesc, metaData).GetClassName());
			return false;
		}

		// (Held to the parameter's qualifiers where the table is read, ibVariantChoiceParameters::RefreshParametersDesc.)
		ibSerializeValue(value, row.m_value);
		paramsDesc.SetRow(row);
	}

	return true;
}

void ibMcpSayProperties(const ibPropertyObject* object, ibDataNode& node,
	const ibString& only, bool editableOnly)
{
	if (object == nullptr)
		return;

	// ⭐ WALKED AS THE INSPECTOR WALKS IT (propertyInspector.cpp, AppendCategory) — the category tree from
	// the object's root, each name asked of the object, a name met before not met again. The root lists an
	// attached object's categories as its own and GetProperty(name) routes to the object holding it, so a
	// form attribute's Settings — they live on the list it holds — come with it. The walk by index was a
	// road of its own, and it reached only the object's own properties: a form attribute read back empty.
	std::vector<std::pair<ibString, ibString>> named;
	CollectCategories(object->GetCategory(), named);

	std::vector<ibDataValue> out;
	std::set<ibString> met;

	for (const auto& [name, group] : named) {

		if (!met.insert(name).second)
			continue;
		ibProperty* property = object->GetProperty(name);
		if (property == nullptr)
			continue;

		if (!only.IsEmpty() && !name.IsSameAs(only, false))
			continue;

		const bool editable = property->IsEditable();
		if (editableOnly && !editable)
			continue;

		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
		entry->SetValue(ibT("name"), name);

		// The label is what a person reads and the name is what a tool writes; kept apart for the
		// same reason a query field keeps them apart.
		const ibString label = property->GetLabel();
		if (!label.IsEmpty() && label != name)
			entry->SetValue(ibT("title"), label);

		if (!property->GetHelp().IsEmpty())
			entry->SetValue(ibT("help"), property->GetHelp());

		if (!group.IsEmpty())
			entry->SetValue(ibT("group"), group);

		// SAID EVEN WHEN TRUE IS THE DULL CASE. A property that cannot be changed is the commonest
		// reason a write does nothing, and finding that out from a silent no-op costs a round trip.
		entry->AddField(ibT("editable"), ibDataValue::Bool(editable));

		// ⚠ WRITTEN ONCE. A node APPENDS named fields rather than replacing them, so writing "kind"
		// for the storage and then again for the enumeration put BOTH into the answer — one key
		// twice, with the reader left to decide which was meant. So the classification is settled
		// first, and only then written.
		//
		// ⭐ A CLOSED SET ANSWERS WITH ITS MEMBERS. The property holds a number, is named by a word,
		// and only it knows which words. Asked here, so a caller never has to find the enumeration
		// type by guessing at its name — and asked of GetValueList, which an enumeration, a list and
		// a relationship all answer, rather than of a cast that reached only the first of the three.
		ibPropertyChoiceList choices;
		const ibPropertyChoiceMode mode = property->GetValueList(choices);

		if (mode != ibPropertyChoiceMode::None) {

			const ibVariant held = property->GetValue();

			// ⭐⭐ THE WHOLE ENTRY, NOT ONLY ITS LABEL. A label is a reading — translated, and with
			// two vocabularies for one value. The ID is what the property stores, so a caller that
			// read this back can point at an entry by number and be right whatever it is called.
			std::vector<ibDataValue> words;
			ibString current;

			// ⚠ A WIDE READ DOES NOT INLINE THEM ALL, and this is now the heaviest thing in an
			// answer about an object. A RELATIONSHIP's choices are every metaobject that may fill
			// it, so `ListOwner` and `ListGeneration` each carry the application's whole
			// catalogue list — twice in one answer, about one object, growing with the BASE rather
			// than with the question. Measured while driving this server (2026-09-03): once the
			// stored node became opt-in, those two were most of what was left.
			//
			// ⭐ NARROWING TO THE PROPERTY GIVES THEM ALL — and that is the call a caller makes
			// anyway, right before setting one. The same trade `places` makes in mcp_search: the
			// first few, and the count, and where to ask for the rest.
			const bool everyChoice = !only.IsEmpty();
			const size_t inlineLimit = 8;

			for (unsigned int choice = 0; choice < choices.GetCount(); ++choice) {

				if (everyChoice || words.size() < inlineLimit) {

					auto item = std::make_shared<ibDataNode>();
					item->SetValue(ibT("id"), choices.GetId(choice));   // 64 bits: the application's metaId among them
					item->SetValue(ibT("name"), choices.GetName(choice));
					if (!choices.GetSynonym(choice).IsEmpty())
						item->SetValue(ibT("synonym"), choices.GetSynonym(choice));
					// …and its kind, where its data names a class (a metaobject's): what the class is registered as.
					if (const std::uint64_t data = choices.GetData(choice)) {
						if (const ibCtorAbstractType* const kind = ibValue::GetAvailableCtor(data))
							item->SetValue(ibT("kind"), kind->GetClassName());
					}
					words.push_back(ibDataValue::Child(item));
				}

				// WHICH ONE IS CURRENT — variant against variant, whatever they hold. The old test
				// compared a member number against the property's integer, a reading only an
				// enumeration has.
				//
				// ⚠ ASKED OF EVERY CHOICE, INLINED OR NOT: the current value is not more likely to
				// be among the first eight, and answering "nothing is set" because the match sat
				// ninth would be a wrong answer rather than a short one.
				const ibVariant& carried = choices.GetValue(choice);

				if (held == carried)
					current = choices.GetLabel(choice);
			}

			entry->SetValue(ibT("kind"), ibString(ibT("enumerated")));
			entry->AddField(ibT("choices"), ibDataValue::Array(words));

			if (choices.GetCount() > words.size()) {

				entry->AddField(ibT("choiceCount"), ibDataValue::Int((std::int64_t)choices.GetCount()));
				entry->SetValue(ibT("choicesNote"), ibString::Format(
					ibMcpText("The first %u of %u. Ask for this property by name - "
					  "metadata_get {id, property: \"%s\"} - for all of them."),
					(unsigned int)words.size(), (unsigned int)choices.GetCount(), name));
			}

			// ⭐ AND HOW MANY OF THEM AT ONCE — the caller's next decision is whether writing one
			// REPLACES what is there or joins it. `single`, `single_or_none` and `multiple` are the property's
			// own answer, not a guess from the shape of the value — the middle one says an empty value is a
			// choice too, and clears it (a field's choice form), where `single` refuses it (an enumeration).
			entry->SetValue(ibT("select"), ibString(
				mode == ibPropertyChoiceMode::Mult           ? ibT("multiple")
				: mode == ibPropertyChoiceMode::SingleOrNone ? ibT("single_or_none")
				:                                              ibT("single")));

			// 🛑⭐⭐ A SET IS NEVER EQUAL TO ONE CANDIDATE. The loop above compares the held value
			// against each choice in turn, which answers for a property that holds ONE of them and
			// cannot answer for a property whose value IS the set: `current` stayed empty for every
			// relationship in the application, so a document posting to two registers and a
			// document posting to none read exactly alike (measured over this server, 2026-09-07,
			// while wiring a shipment to the settlements register — the only way to see the binding
			// was metadata_bind, and nothing here said so).
			//
			// ⭐ THE TWO HALVES ARE ASKED OF THE TWO THINGS THAT HOLD THEM: what it IS, of the
			// VALUE — the variant renders the whole relationship itself, which is the same string
			// the studio's property sheet shows; what it ACCEPTS, of the LIST, which is already
			// beside it. Nothing here takes the value apart, and nothing resolves an id against the
			// application: the value can say itself and the list is already the vocabulary.
			entry->SetValue(ibT("value"),
				mode == ibPropertyChoiceMode::Mult ? held.GetString() : current);
		}
		else if (const ibPropertyTString* caption =
					dynamic_cast<const ibPropertyTString*>(property)) {

			// ⭐ A CAPTION IS AN ARRAY BY LANGUAGE, so it is said as one. The stored string is the
			// cells folded together, and reading it whole is how a caller ends up believing the
			// object has one caption when it has four.
			//
			// This is what `metadata_synonym` existed for — a verb of its own, because the walk
			// could not say this and the setter could not reach it. The setter learned `language`;
			// this is the reading half, and with it the special verb has nothing left to do.
			entry->SetValue(ibT("kind"), ibString(ibT("caption")));

			// …AND THE CELLS ARE ASKED OF THE CAPTION THE CONDITION ALREADY OBTAINED. The property
			// HOLDS them (ibTranslateString), so there is nothing here to recognise or take apart —
			// which is what used to make a caption typed without a language read back as {} while
			// `stored` plainly said "Storage warehouse" (measured 2026-09-03).
			ibMcpSayCaption(caption, *entry);
		}
		else if (const ibPropertyType* typed = dynamic_cast<const ibPropertyType*>(property)) {

			// 🛑 A TYPE IS NOT A NESTED METAOBJECT, AND THE BRANCH BELOW TREATED IT AS ONE. It is a
			// Child like a catalog's `Code` is, so it fell into "a structure is NAMED, not
			// unfolded" — and a type description has neither a Name nor an Id, so every attribute
			// in this application reported its type as `{"name": ""}`. Set through
			// metadata_set_type, which answered with the type in full; read back through here,
			// which said nothing. Checking your own work was impossible, and that is the one thing
			// a reading side exists for (found while building a delivery note over this server,
			// 2026-09-05).
			//
			// ⭐ SAID BY THE SAME ROAD THE SETTER USES — ibTypeDescriptionMemory::WriteNode — so the
			// shape a caller reads is the shape metadata_set_type takes back, and a type can be
			// read from one attribute and placed on another without translating anything.
			entry->SetValue(ibT("kind"), ibString(ibT("type")));

			// The metadata is asked of the object itself — ibPropertyObject declares GetMetaData and
			// a metaobject answers it, so there is nothing here to recognise first. A reference
			// type's name is resolved against it.
			ibDataValue described;
			if (ibTypeDescriptionMemory::WriteNode(described, typed->GetValueAsTypeDesc()))
				entry->AddField(ibT("value"), described);
			else
				// ⚠ AND A TYPE THAT CANNOT SAY ITSELF SAYS THAT, rather than coming back as an
				// empty one - which is what "no type" looks like, and is a different fact.
				entry->SetValue(ibT("value"), ibString(ibMcpText("<the type could not be read>")));
		}
		else if (const ibPropertyPicture* picture = dynamic_cast<const ibPropertyPicture*>(property)) {

			// 🛑 THE SAME TRAP AS THE TYPE ABOVE, ONE BRANCH DOWN. A picture is a Child too, so it fell into
			// "a structure is named" - and a picture description has no Name either, so every picture, set or
			// not, read back as {"name": ""}. The Print group's printer, placed by picture_set a moment
			// before, read as nothing (measured 2026-09-22): a caller checking its work is told to do it again.
			//
			// ⭐ SAID IN THE PICTURE'S OWN SHAPE — ibPictureDescriptionMemory, the pair the property itself reads
			// and writes with — so what is read here is what `value` takes back, like a type is. And the shape is
			// EXPLAINED beside it, the one fact a caller cannot see in it: what each Type holds, and that an image
			// of its own travels as its PNG bytes in base64.
			entry->SetValue(ibT("kind"), ibString(ibT("picture")));

			ibDataValue described;
			if (ibPictureDescriptionMemory::WriteNode(described, picture->GetValueAsPictureDesc())) {
				ibMcpPictureIdAsText(described);   // the id crosses this door as digits — see the header
				entry->AddField(ibT("value"), described);
			}
			entry->SetValue(ibT("shape"), ibMcpText(
				"Send it back in this shape through `value`. Type 1: one of the engine's pictures, `ClassId` as "
				"picture_list gives it - its DIGITS, as a string, because sixty-four bits do not survive a JSON "
				"number; a number is read too, and a rounded one is refused rather than drawn blank. "
				"Type 2: one the application declares, by its `Guid`. Type 3: an image of "
				"its own - `Image` {Name, Buffer, Width, Height}, where Buffer is the PNG file's bytes in base64 "
				"written \"base64:<...>\", and Width and Height are its size in pixels (0 x 0 is the empty picture). "
				"To work in SVG instead: picture_to_svg says any picture as SVG, picture_from_svg draws SVG into "
				"this shape."));
		}
		else if (const ibPropertyExternalPicture* image = dynamic_cast<const ibPropertyExternalPicture*>(property)) {

			// 🛑 AND THE SAME TRAP ONCE MORE, for the image an application's Picture object holds. Its node writes
			// Name as a FIELD, and the branch below looks for a name among the PROPERTIES - so the picture read as
			// {"name": ""} before it was set and after (measured 2026-09-22: an image placed through `value`, then
			// metadata_get). The application's own pictures could be made and never seen.
			entry->SetValue(ibT("kind"), ibString(ibT("image")));

			ibDataValue described;
			if (ibExternalPictureDescriptionMemory::WriteNode(described, image->GetValueAsPictureDesc()))
				entry->AddField(ibT("value"), described);
			entry->SetValue(ibT("shape"), ibMcpText(
				"Send it back in this shape through `value`: {Name, Buffer, Width, Height}, where Buffer is the PNG "
				"file's bytes in base64 written \"base64:<...>\" and Width and Height are its size in pixels. To work "
				"in SVG: picture_to_svg says it as SVG, and picture_from_svg draws SVG - the `Image` of its answer is "
				"what goes here."));
		}
		else if (const ibPropertyChoices* items = dynamic_cast<const ibPropertyChoices*>(property)) {

			// 🛑 THE SAME TRAP ONCE MORE: a switch's items are a Child, read raw below — each value a node only
			// ibDeserializeValue reads, said as {} whatever it held; and a number sent back went in as an empty node while
			// the call answered ok (2026-11-24, driving a form over MCP). Said in the words form_set takes back.
			entry->SetValue(ibT("kind"), ibString(ibT("choices")));
			entry->AddField(ibT("value"), SayChoices(items));
			entry->SetValue(ibT("shape"), ibMcpText(
				"Set in this shape through form_set {control, property: Choices, value}: a list of {value, presentation}, "
				"in order, which replaces the items; an empty list empties them. A value is of the field's type - a "
				"Boolean or a number as JSON writes one, a text, a date or an enumeration's member as it reads; one of "
				"another type is refused. A presentation is the item's text, every language at once (`en = '...'; "
				"ru = '...';`) where the application declares several; empty, the value's own."));
		}
		else if (const ibPropertyChoiceParameterLinks* rows = dynamic_cast<const ibPropertyChoiceParameterLinks*>(property)) {

			// 🛑 THE SAME TRAP A FOURTH TIME: the parameters are a Child, have no Name, and read back as
			// {"name": ""} — set through metadata_set_choice, unseen through here, and a row naming a deleted
			// field looked exactly like no row (2026-09-24). Said in the shape the setter takes. (The link by
			// type does not come here: it answers GetValueList, and reads above as the neighbours it may name.)
			entry->SetValue(ibT("kind"), ibString(ibT("choice")));
			ibMcpSayChoiceParameterLinks(rows->GetPropertyObject(), rows->GetValueAsParameterLinksDesc(), entry->Child(ibT("value")));
			entry->SetValue(ibT("shape"), ibMcpText(
				"Set in this shape - through metadata_set_choice {id, parameters} on an attribute, through form_set "
				"{control, property: ChoiceParameterLinks, value} on a text field or a table column, whose values come from what the form reaches. "
				"The rows given replace the table. A fixed value is not a link: it is a choice parameter (ChoiceParameters). "
				"A row whose field was deleted is dropped by itself; `<gone>` is a field this one can no "
				"longer name, and leaving it out of the rows sent removes it."));
		}
		else if (const ibVariantChoiceParameters* fixed = nullptr; property->GetValue().ConvertToValue(fixed)) {

			// …and the choice parameters (#773), asked of the value the property holds — `{"Kind": "Goods"}`.
			entry->SetValue(ibT("kind"), ibString(ibT("choice")));
			ibMcpSayChoiceParameters(fixed->GetOwnerProperty(), fixed->GetParametersDesc(), entry->Child(ibT("value")));
			entry->SetValue(ibT("shape"), ibMcpText(
				"Set in this shape - through metadata_set_choice {id, values} on an attribute, through form_set "
				"{control, property: ChoiceParameters, value} on a text field or a table column: {\"<field of what is "
				"chosen>\": <a value of its type>}, a Boolean or a number as JSON writes one, a text, a date or an "
				"enumeration's member as it reads, null the field's empty value. The rows given replace the table: a "
				"field left out has no row."));
		}
		else if (const ibPropertyCommandSource* wiring = dynamic_cast<const ibPropertyCommandSource*>(property)) {

			// 🛑 THE SAME TRAP A FIFTH TIME: a command binding (a Button's Command, a bar item's) is a
			// Child too — a hop path, not a Name/Id pair — so it fell into "a structure is named" and
			// read back as {"name": ""} whether nothing was bound, a command was bound and working, or
			// a bound command's hops no longer resolved to anything (a merged-in button whose command
			// kept its old, now-foreign id: the studio's own property cell shows "<not found>" for
			// exactly this, form_control showed nothing at all - right up to the moment a caller would
			// have trusted the blank and never looked again).
			//
			// ⭐ SAID THE WAY THE CELL IS: GetValueAsString() walks the binding through the control
			// that owns it (WalkCommand, the same call form_bind judges a new one by) and answers
			// "<not selected>" with nothing bound, "<not found>" for a path that no longer resolves,
			// or the command's live name - never blank regardless of which is true. The binding as it is stored
			// rides beside it, `binding` as in form_bind's own answer, so a caller comparing
			// the two needs no second lookup.
			entry->SetValue(ibT("kind"), ibString(ibT("structure")));
			entry->SetValue(ibT("value"), wiring->GetValueAsString());

			ibDataValue described;
			if (ibCommandDescriptionMemory::WriteNode(described, wiring->GetValueAsCommandDesc()))
				entry->AddField(ibT("binding"), described);

			entry->SetValue(ibT("shape"), ibMcpText(
				"Bound through form_bind {form, control, property, path}, not through this verb - a command is "
				"a chain of hops too, the same as a field binding, and form_bind resolves either kind by name."));
		}
		else {
			const ibDataValue value = property->GetNodeValue();
			const bool metaObject = HoldsMetaObject(value);

			// ⭐ A METAOBJECT THAT HOLDS A TYPE IS SAID AS THE TYPE. A code's, a description's, a number's type is chosen on
			// the owner and written into the attribute's node (ibPropertyPredefinedType, #646), so it was named below and
			// not unfolded, {"name": "Code", "id": …}: the type metadata_set_type had just placed read back as nothing, and
			// its own "read one, change it, send it back" could not be followed (2026-11-05). Asked of the node, as
			// metadata_set_type finds the holder - a node with no type in it is a structure - and said as a type property
			// says one, with the attribute's id beside it: what metadata_set_type takes.
			ibTypeDescription held;
			const bool typed = metaObject && ibTypeDescriptionMemory::ReadNode(value, held) && held.GetClsidCount() > 0;
			entry->SetValue(ibT("kind"), typed ? ibString(ibT("type")) : KindOf(value));

			// ⚠ A STRUCTURE IS NAMED, NOT UNFOLDED. A property whose value is a nested metaobject —
			// a catalog's Code, Description, Ref, its two modules — writes ITSELF whole when asked
			// for its node: guid, id, flags, and three base64 blobs of interface, roles and
			// composition. Twenty-three properties of that put six hundred lines of storage into an
			// answer about one object, and none of it is anything a caller can act on or send back.
			//
			// So the value says WHICH one it is and stops. Its whole contents are one metadata_get
			// away, addressed by the id printed here — which is the thing a caller actually needs.
			//
			// 🛑 …AND ONLY A METAOBJECT IS ONE, which its node says itself: its Id is a FIELD (see below).
			// Every structure was taken for a metaobject, so every other one read back as {"name": ""} —
			// a caption, a type, a picture, a command binding, a field binding, a list's whole Settings —
			// and each was rescued by a cast of its own above, the property's class named here one at a
			// time (2026-10-28). Anything else is said as the property writes it: the shape that goes back.
			if (typed) {
				ibDataValue described;
				ibTypeDescriptionMemory::WriteNode(described, held);
				entry->AddField(ibT("value"), described);
				if (auto id = value.AsChild()->FindField(ibT("Id")))
					entry->AddField(ibT("id"), *id);
			}
			else if (metaObject) {

				const ibDataNode held = *value.AsChild();
				ibDataNode& shown = entry->Child(ibT("value"));

				shown.SetValue(ibT("name"), held.GetValue<ibString>(ibT("Name")));
				if (auto id = held.FindField(ibT("Id")))
					shown.AddField(ibT("id"), *id);
			}
			else {
				entry->AddField(ibT("value"), value);
				// …and a structure beside it as it READS, the inspector's presentation of the same cell: a binding's
				// hops are ids, its path is words.
				if (value.Kind() == ibDataKind::Child)
					if (const ibString presentation = property->GetValue().GetString(); !presentation.IsEmpty())
						entry->SetValue(ibT("presentation"), presentation);
			}
		}

		out.push_back(ibDataValue::Child(entry));
	}

	node.AddField(ibT("count"), ibDataValue::Int((std::int64_t)out.size()));
	node.AddField(ibT("properties"), ibDataValue::Array(out));
}

ibValueMetaObject* ibMcpObjectNamed(const ibDataNode& params, ibString& refusal,
	const ibString& field)
{
	ibMetaData* const metaData = ibMcpMetaDataNamed(params, refusal);
	if (metaData == nullptr)
		return nullptr;

	// ⚠ ASKED WHETHER IT WAS GIVEN, not just what it is. GetValue answers 0 for an argument that
	// was never sent, and 0 is a perfectly good number to go looking for — which is how "you
	// forgot the id" turned into "no object has id 0" at the callsites that skipped the guard.
	auto given = params.FindField(field);

	if (!given || given->Kind() != ibDataKind::Number) {
		refusal = ibString::Format(
			ibMcpText("Pass the object's NodeId as `%s` - metadata_list and metadata_get give it."),
			field);
		return nullptr;
	}

	const ibAppMetaId id(given->AsInt());

	if (!id.IsOk()) {
		refusal = ibString::Format(
			ibMcpText("`%s` must be a NodeId, and ids start at 1."), field);
		return nullptr;
	}

	ibValueMetaObject* object = ibFindMetaObjectById(metaData, id);

	if (object == nullptr) {
		const ibString external = params.GetValue<ibString>(ibMcpMetaDataArgument().Name());
		refusal = external.IsEmpty()
			? ibString::Format(ibMcpText("Nothing in this application has id %lld."), static_cast<long long>(id))
			: ibString::Format(ibMcpText("Nothing in '%s' has id %lld - metadata_tree with the same `metadata` lists "
				  "its own."), external, static_cast<long long>(id));
		return nullptr;
	}

	return object;
}

ibValueMetaObjectTemplate* ibMcpComposerNamed(const ibDataNode& params, ibString& refusal,
	const ibString& field)
{
	ibValueMetaObject* object = ibMcpObjectNamed(params, refusal, field);
	if (object == nullptr)
		return nullptr;

	ibValueMetaObjectTemplate* composer = object->ConvertToType<ibValueMetaObjectTemplate>();
	if (composer == nullptr || composer->GetTemplateDesc().GetType() != ibTemplateType::Composer) {
		refusal = ibString::Format(
			ibMcpText("'%s' is not a composer - a template of the composer kind is, under a report or any other "
				  "object; metadata_get on its owner lists it among its children."), object->GetName());
		return nullptr;
	}

	return composer;
}

ibMetaData* ibMcpMetaDataNamed(const ibDataNode& params, ibString& refusal)
{
	const ibString external = params.GetValue<ibString>(ibMcpMetaDataArgument().Name());
	if (external.IsEmpty()) {
		if (activeMetaData == nullptr || !activeMetaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return nullptr;
		}
		return activeMetaData;
	}

	// ⭐ ONLY WHAT IS OPEN IN THE STUDIO, where the person sees it — a file is never read behind its tab. Closed, it is
	// gone with what was not saved, and that is said rather than the file read again as it was.
	ibMetaDataDocument* const document = ibMcpExternalNamed(external);
	if (document == nullptr || document->GetMetaData() == nullptr) {
		refusal = ibString::Format(ibMcpText("'%s' is not open in the studio - external_data_tool_open or "
			"external_report_open opens it, and scenario_open a scenario. A tab closed takes with it what was not saved."), external);
		return nullptr;
	}
	return document->GetMetaData();
}

ibMetaDataDocument* ibMcpExternalNamed(const ibString& file)
{
	ibDocManager* const manager = docManager;
	return manager != nullptr ? manager->FindMetaDataDocument(file) : nullptr;
}

// ⭐ WHAT THE CALL CARRIED, WHEN THE TOOL HAS NOTHING BETTER TO SHOW.
//
// The person watching sees a headline per call — "listing what it can do", "looking at the Catalog
// objects" — and three identical headlines in a row tell them nothing about WHICH object or WHICH
// kind, even though the call said so explicitly. That answer was sitting in the arguments the whole
// time; nothing was asking for it.
//
// It quotes rather than interprets: every argument, by its own name, in the order the caller wrote
// them. A tool that knows one of its arguments is the SUBSTANCE (a module's text, a note) overrides
// and renders that instead — but no tool has to, and that is the point. The old default returned
// nothing, so a tool only had a detail if somebody remembered to write one, and sixty-seven of
// seventy nobody did.
//
// ⚠ A LONG VALUE IS CUT, not dropped. An argument that is a whole module would make one line of a
// running log taller than the window; showing its head still says which module and what is at the
// top of it.
ibString ibMcpTool::GetDetail(const ibDataNode& params) const
{
	ibString out;

	for (const auto& field : params.Fields()) {

		const ibDataValue& value = field.second;
		ibString           shown;

		switch (value.Kind()) {
			case ibDataKind::String: shown = value.AsString(); break;
			case ibDataKind::Bool:   shown = value.AsBool() ? ibT("yes") : ibT("no"); break;
			case ibDataKind::Number: shown = value.AsNumber().ToString(); break;
			case ibDataKind::Array:  shown = ibString::Format(ibMcpText("%d items"), (int)value.AsArray().size()); break;

			// EMPTY / Binary / Child / Date have no short reading that is worth a line here: an
			// argument nobody passed, an opaque block, a nested structure. Naming them without a
			// value would be noise in the one place that exists to remove it.
			default: continue;
		}

		if (shown.IsEmpty())
			continue;

		// One line each, and a long one folded so the log stays a log. The head of a module still
		// identifies it; the whole of it belongs in the editor.
		if (shown.length() > 200)
			shown = shown.Left(200) + ibT("...");

		shown.Replace(ibT("\n"), ibT(" "));
		shown.Replace(ibT("\r"), ibEmptyString);

		out << ibT(" ") << field.first << ibT(": ") << shown << ibT("\n");
	}

	return out;
}

// ⚠ ANY VALUE COMES HERE, NOT ONLY A SHAPE — the setter answers every property it wrote through these two. A
// scalar is no picture and is left as it is; AsChild on one raises (`wrong value kind (expected 6, got 2)`), and
// it did, after the write had succeeded: a number, a Boolean or a plain string was set and then refused in
// the answer (#100, 2026-10-01).
void ibMcpPictureIdAsText(ibDataValue& shape)
{
	if (shape.Kind() != ibDataKind::Child)
		return;
	// The node read out is a copy of its bytes: written, it goes back as the value.
	auto node = shape.AsChild();
	if (!node)
		return;

	auto id = node->FindField(ibT("ClassId"));
	if (!id || id->Kind() != ibDataKind::Number)
		return;

	node->SetField(ibT("ClassId"), ibDataValue::String(
		ibString::Format(ibT("%llu"), (unsigned long long)id->AsUInt())));
	shape = ibDataValue::Child(std::make_shared<ibDataNode>(std::move(*node)));
}

void ibMcpPictureIdAsNumber(ibDataValue& shape)
{
	if (shape.Kind() != ibDataKind::Child)
		return;
	// The node read out is a copy of its bytes: written, it goes back as the value.
	auto node = shape.AsChild();
	if (!node)
		return;

	auto id = node->FindField(ibT("ClassId"));
	if (!id || id->Kind() != ibDataKind::String)
		return;

	// Parsed into wx's own type first: ToULongLong writes through an `unsigned long long*` and std::uint64_t is
	// uint64_t — the same WIDTH but a different TYPE on LP64, so its address does not fit the
	// parameter (MSVC takes it, GCC refuses; valueSerialization.cpp says the same in ibReadNodeType).
	// And the field is replaced only when the text really was a number: writing 0 over an unparseable
	// id would hand on a picture id that names nothing, in the shape of one that does.
	unsigned long long parsed = 0;
	if (!id->AsString().ToULongLong(&parsed))
		return;
	node->SetField(ibT("ClassId"), ibDataValue::UInt(static_cast<std::uint64_t>(parsed)));
	shape = ibDataValue::Child(std::make_shared<ibDataNode>(std::move(*node)));
}

ibString ibMcpFencedExcerpt(const ibString& text, const ibString& language, size_t maxLines)
{
	if (text.IsEmpty())
		return ibEmptyString;

	ibString shown;
	size_t   lines = 0;
	size_t   total = 0;

	// COUNTED WHILE CUTTING, so the sentence below can say how much was left out rather than
	// "more" — a reader deciding whether to open the editor needs the size, not a hint.
	for (const ibString& line : ibSplit(text, ibT('\n'), ibT('\0'))) {

		total++;

		if (lines < maxLines) {
			shown << line << ibT("\n");
			lines++;
		}
	}

	// 🛑 NO FENCE. The transcript is a styled text control with a markdown lexer — it COLOURS the
	// markup and never hides it, so ```markdown``` arrived on screen as three backticks, the word,
	// and three more backticks around the text it was supposed to frame. A fence that is visible
	// is not a frame, it is litter; the language name was information for a renderer that does not
	// exist here.
	//
	// Indented instead, which is what actually sets a block apart in a plain view — and stays
	// readable if the transcript ever does learn to render.
	ibString out;

	for (const ibString& line : ibSplit(shown, ibT('\n'), ibT('\0')))
		out << ibT(" ") << line << ibT("\n");

	// ⚠ SAID WHEN IT IS TRUE, and only then. A reader who is shown everything must not be told
	// anything was hidden, or they will go looking for what is already in front of them.
	if (total > lines)
		out << ibString::Format(
			ibMcpText(" ... first %u of %u lines - the rest is in the editor\n"),
			(unsigned)lines, (unsigned)total);

	return out;
}

std::vector<ibString> ibMcpComplaints(ibValueMetaObject* object)
{
	std::vector<ibString> found;
	if (object == nullptr)
		return found;

	// ⚠ The ledger is process-wide, so it is emptied before the question and
	// after it. In a studio session nothing else is writing to it at that
	// moment; a batch apply would want its own, which is a reason not to ask this
	// during one.
	ibRestructureInfo& ledger = ibMetaDataApplicationBase::GetRestructureInfo();
	ledger.Clear();

	// ⭐ AND THE OTHER HALF IS NOT HERE. Some metatypes complain into this ledger;
	// others say it through the message pane (a chart of accounts with no chart of
	// characteristic types does), and that road ends in the frame of the session
	// this runs in — the person's studio window. Nothing on this side keeps it:
	// messages_read, which read the desktop window's record, went with the desktop
	// front (2026-10-27), and a second collector in the backend would say the same
	// thing twice.
	//
	// The probe below therefore FILLS BOTH: the ledger is read here, and whatever
	// it says through the pane is shown to the person at the studio.
	try {
		object->OnSaveMetaObject(0);
	}
	catch (...) {
		// A refusal that throws is still a refusal; whatever was said before it
		// threw is what we came for.
	}

	for (const ibRestructureInfo::Entry& entry : ledger) {
		if (entry.type == ibRestructure::error || entry.type == ibRestructure::warning)
			found.push_back(entry.descr);
	}

	ledger.Clear();
	return found;
}

void ibMcpReportComplaints(ibDataNode& result, ibValueMetaObject* object)
{
	const std::vector<ibString> complaints = ibMcpComplaints(object);
	if (complaints.empty())
		return;

	std::vector<ibDataValue> out;
	for (const ibString& complaint : complaints)
		out.push_back(ibDataValue::String(complaint));

	result.AddField(ibT("incomplete"), ibDataValue::Array(out));

	// WHAT IT MEANS, once, rather than a caller inferring it from the wording:
	// the object stands, and the application will not save while it says this.
	result.SetValue(ibT("incompleteNote"),
		ibMcpText("The change was made. The object still reports this, and the application cannot "
		  "be saved to the database until it stops. Some objects complain through the "
		  "message pane instead - those reach the studio's window, not this answer."));
}

// ⭐⭐ THE SAME DOOR A MOUSE CLICK USES — and it is the platform's, not this server's.
//
// This function WAS the four-step sequence, copied out of ibObjectInspector::ModifyProperty because
// a server has no inspector to call. That is precisely the seam worth removing: the sequence is a
// property-system fact, so it moved to ibPropertyGate::SetValue (propertyObject.h) and the inspector
// now calls it too. One home, two callers, no copy to drift.
//
// What stays here is the translation of "no object" into words a caller can read — the gate answers
// with a sentence when asked, and this hands it the one thing it cannot know: nothing.
bool ibMcpApplyByHand(ibProperty* property, const ibVariant& newValue, ibString& refusal)
{
	return ibPropertyGate::SetValue(property->GetPropertyObject(), property, newValue, &refusal);
}

// (The event twin lived here too and is gone the same way: ibPropertyGate::SetEvent; and the closing half alone, for a
// value arriving as a node, is the gate's too — ibPropertyGate::SetValue takes the node.)

namespace {

// WHICH LANGUAGE CODES THIS CONTAINER DECLARES, listed once. Both roads that write a caption ask it —
// one cell by name, or every cell of a map — and a rule kept in two places is a rule the second road
// is written without.
//
// 🛑 ASKED OF THE METADATA THE PROPERTY BELONGS TO, NOT OF THE ACTIVE ONE. Several containers are
// open at a time — the application, and every external report or data tool beside it — and
// each declares its own languages. Reaching for `activeMetaData` here would validate a caption of an
// external report against the APPLICATION's list: a code the report declares would be refused, and
// one it does not would be accepted and stored where nothing will ever read it. Neither shows up as
// an error; the translation simply belongs to the wrong container.
bool ibMcpLanguageDeclared(const ibMetaData* owner, const ibString& code, ibString& available)
{
	bool declared = false;
	available.clear();

	if (owner == nullptr)
		return false;

	// ⭐ THE OBJECTS, NOT THEIR NAMES — a language's CODE is what matters here and only the object
	// carries it, so listing names and looking each one up again was a second walk for nothing.
	for (const ibValueMetaObject* found : ibListMetaObjects(owner, ibT("Language"))) {

		const ibValueMetaObjectLanguage* lang =
			found != nullptr ? found->ConvertToType<ibValueMetaObjectLanguage>() : nullptr;
		if (lang == nullptr)
			continue;

		const ibString declaredCode = lang->GetLangCode();
		available << (available.IsEmpty() ? ibT("") : ibT(", ")) << declaredCode;

		if (declaredCode.IsSameAs(code, false))
			declared = true;
	}

	return declared;
}

} // namespace

bool ibMcpCaptionInEveryLanguage(const ibMetaData* owner, const ibString& text, const ibString& what,
	ibString& refusal)
{
	if (text.IsEmpty() || ibLocalization::IsLocalizationString(text))
		return true;   // nothing to write, or it already carries its languages
	ibString declared;
	ibMcpLanguageDeclared(owner, ibEmptyString, declared);   // asked only for the list
	if (!declared.Contains(ibT(",")))
		return true;   // one language or none: a plain text IS every language there is
	refusal = ibString::Format(
		ibMcpText("%s is a caption, and this application declares %s. A text sent without a language "
			  "fills only the application's own one and leaves the others BLANK for everybody who reads "
			  "in them - a Russian word written this way is stored as the English caption. Send every "
			  "language in one string: `en = '...'; ru = '...'; uk = '...';` - the form a synonym, a "
			  "template cell and Tstr all read; an apostrophe inside a text is written doubled "
			  "(`en = 'the document''s date';`) - or, for a correction of one, name it with `language`."),
		what, declared);
	return false;
}

bool ibMcpSetProperty(ibProperty* property, const ibDataNode& params,
	ibDataNode& result, ibString& refusal, const ibString& named)
{
	if (property == nullptr) {
		refusal = ibMcpText("There is no such property.");
		return false;
	}

	const ibString name = property->GetName();

	// ⚠ WHICH CONTAINER THIS PROPERTY BELONGS TO — the door is HANDED the object, and everything
	// asked about it is asked of the metadata that owns it. See ibMcpLanguageDeclared.
	const ibPropertyObject* holder = property->GetPropertyObject();
	const ibMetaData* owner = holder != nullptr ? holder->GetMetaData() : nullptr;

	// 🛑 A METAOBJECT HELD BY ANOTHER IS NOT WRITTEN WHOLE. A catalog's Code is said by metadata_get as the type it holds,
	// with its own id beside it; sent back here, that type was taken for the attribute's whole node — the node came back
	// with no Id and no Guid, and the next apply dropped the column and added it anew: every code of the catalog empty
	// (2026-12-21, a demo copy over MCP). What such a value holds is the metaobject's own: its type through
	// metadata_set_type, its properties through this verb on its id.
	if (const ibDataValue held = property->GetNodeValue(); HoldsMetaObject(held)) {
		const auto id = held.AsChild()->FindField(ibT("Id"));
		const long long heldId = id ? static_cast<long long>(id->AsInt()) : 0;
		ibTypeDescription type;
		refusal = ibTypeDescriptionMemory::ReadNode(held, type) && type.GetClsidCount() > 0
			? ibString::Format(ibMcpText("'%s' is an attribute of its own, id %lld: its type is set with metadata_set_type "
			    "{id: %lld, type, length...}, its other properties with metadata_set on that id."), name, heldId, heldId)
			: ibString::Format(ibMcpText("'%s' is a metadata object of its own, id %lld: its properties are set with "
			    "metadata_set on that id."), name, heldId);
		return false;
	}

	// ⭐⭐ THE SHAPE A CAPTION IS ANSWERED IN IS THE SHAPE IT TAKES BACK — every language at once.
	//
	// 🛑 IT WAS ANSWERED AS A MAP AND COULD ONLY BE WRITTEN A CELL AT A TIME. Reading a synonym gave
	// `{en: …, ru: …, uk: …}`; sending that same object back fell through to the ordinary write,
	// which reads `value` as a STRING — so the platform raised its own type mismatch, `wrong value
	// kind (expected 4, got 6)`, at a caller who had returned exactly what it was handed. Naming
	// every object of an application in three languages meant three calls per object, and the one
	// obvious shortcut was answered with an internal error rather than a sentence.
	//
	// ⚠ A MAP MEANS THE CELLS IT NAMES, AND ONLY THOSE. A language the map leaves out keeps what it
	// had — the same promise the single-cell road makes, so the two agree instead of one of them
	// being the safe one.
	//
	// 🛑 AND ONLY A CAPTION IS READ AS ONE. Any other property sent a structure goes on to the road below that
	// places a SHAPE — a picture in its own form (Type / ClassId / Guid / Image), sent back as it was read. This
	// used to refuse every one of them as "not a caption", which closed that road to every composite property
	// there is: a picture could be read here and not written back (found 2026-09-22 giving the Print group its
	// printer; the way round built for it that day was the wrong fix, and this is the right one).
	// ⭐ A CHOICE PARAMETERS TABLE TAKES ITS ROWS IN THE SHAPE IT IS READ IN — `{"Owner": "Counterparty"}` —
	// through the one reading metadata_set_choice uses, whoever holds it: an attribute of the application, or a text
	// field or a table column of a form (#616). An empty value empties the table. A refusal names the FIELD the caller
	// asked about (`named`), not this property.
	const ibString& field = named.IsEmpty() ? name : named;
	if (ibPropertyChoiceParameterLinks* asParameters = dynamic_cast<ibPropertyChoiceParameterLinks*>(property)) {
		ibChoiceParameterLinksDescription paramsDesc;
		if (auto rows = params.FindChild(ibMcpValueArgument().Name())) {
			if (!ibMcpReadChoiceParameterLinks(asParameters->GetPropertyObject(), field, *rows, paramsDesc, refusal))
				return false;
		}
		else if (auto said = params.FindField(ibMcpValueArgument().Name());
			said && said->Kind() != ibDataKind::Empty && !said->AsString().IsEmpty()) {
			refusal = ibMcpText("Choice parameter links are rows, not a text: {\"<field of what is chosen>\": \"<field beside "
				"this one>\"}, or {\"<field>\": {\"from\": \"<field>\", \"on_change\": \"keep\"}}. An empty value empties them.");
			return false;
		}

		if (!ibMcpApplyByHand(property, ibVariant(new ibVariantChoiceParameterLinks(holder, paramsDesc)), refusal))
			return false;

		result.SetValue(ibT("property"), name);
		ibMcpSayChoiceParameterLinks(asParameters->GetPropertyObject(), asParameters->GetValueAsParameterLinksDesc(), result.Child(ibT("value")));
		return true;
	}

	// …AND THE CHOICE PARAMETERS (#773) IN THEIRS — `{"Kind": "Goods"}`, asked of the value the property holds.
	if (const ibVariantChoiceParameters* fixed = nullptr; property->GetValue().ConvertToValue(fixed)) {
		ibChoiceParametersDescription paramsDesc;
		if (auto rows = params.FindChild(ibMcpValueArgument().Name())) {
			if (!ibMcpReadChoiceParameters(holder, field, *rows, paramsDesc, refusal))
				return false;
		}
		else if (auto said = params.FindField(ibMcpValueArgument().Name());
			said && said->Kind() != ibDataKind::Empty && !said->AsString().IsEmpty()) {
			refusal = ibMcpText("Choice parameters are rows, not a text: {\"<field of what is chosen>\": <a value of its "
				"type>}. An empty value empties them.");
			return false;
		}

		if (!ibMcpApplyByHand(property, ibVariant(new ibVariantChoiceParameters(holder, paramsDesc)), refusal))
			return false;

		result.SetValue(ibT("property"), name);
		const ibVariantChoiceParameters* written = nullptr;
		if (property->GetValue().ConvertToValue(written))
			ibMcpSayChoiceParameters(holder, written->GetParametersDesc(), result.Child(ibT("value")));
		return true;
	}

	// ⭐ A SWITCH'S ITEMS TAKE THE SHAPE THEY ARE READ IN — [{value, presentation}] (ReadChoices); an object sent instead
	// is refused there with the shape, not read as no items.
	if (ibPropertyChoices* asChoices = dynamic_cast<ibPropertyChoices*>(property)) {
		ibDataValue given;
		if (const auto said = params.FindField(ibMcpValueArgument().Name()))
			given = *said;
		else if (const auto object = params.FindChild(ibMcpValueArgument().Name()))
			given = ibDataValue::Child(std::make_shared<ibDataNode>(*object));

		ibChoicesDescription choicesDesc;
		if (!ReadChoices(asChoices, given, choicesDesc, refusal))
			return false;
		if (!ibMcpApplyByHand(property, ibVariant(new ibVariantChoices(holder, choicesDesc)), refusal))
			return false;

		result.SetValue(ibT("property"), name);
		result.AddField(ibT("value"), SayChoices(asChoices));
		return true;
	}

	const ibPropertyTString* asCaption = dynamic_cast<const ibPropertyTString*>(property);
	if (auto byLanguage = asCaption != nullptr ? params.FindChild(ibMcpValueArgument().Name()) : std::nullopt) {

		ibTranslateString edited = asCaption->GetValueAsTranslate();
		int written = 0;

		for (const auto& cell : byLanguage->Fields()) {

			ibString available;
			if (!ibMcpLanguageDeclared(owner, cell.first, available)) {
				refusal = available.IsEmpty()
					? ibMcpText("This application declares no languages. Create one first: "
					    "metadata_create kind=Language.")
					: ibString::Format(
						ibMcpText("'%s' is not a language this application declares. It has: %s."),
						cell.first, available);
				return false;
			}

			edited.SetTranslate(cell.first, cell.second.AsString());
			++written;
		}

		if (written == 0) {
			refusal = ibMcpText("That caption names no languages - send the shape metadata_get "
				"answers with, {en: '...', ru: '...'}.");
			return false;
		}

		// ⚠ EVERY CELL FIRST, THEN ONE WRITE. Applying them one at a time would announce a change
		// per language and leave a watcher redrawing a caption that is half translated.
		if (!ibMcpApplyByHand(property, ibVariant(new ibVariantTranslate(edited)), refusal))
			return false;

		result.SetValue(ibT("property"), name);
		ibMcpSayCaption(asCaption, result);
		return true;
	}

	// ⭐⭐ A CAPTION IS TRANSLATABLE WHEREVER IT LIVES — and it lives on both trees.
	//
	// A metaobject has a Synonym; a control has a Title and a Tooltip; a command
	// has both. All of them are the same class of property, holding an ARRAY BY
	// LANGUAGE folded into one value, and a plain write flattens that array to a
	// single string — losing every other language silently.
	//
	// So the language belongs HERE, in the one place that decides how a property
	// takes a value, rather than in a verb of its own on each tree. Passing no
	// language keeps the old behaviour (write the value as it stands), which is
	// what a caller working in one language wants.
	if (auto language = params.FindField(ibMcpLanguageArgument().Name())) {

		// ⭐ THE TYPE SAYS WHETHER IT CARRIES LANGUAGES. `ibPropertyTString` IS the translatable
		// string — that is what the class is for, declared once where the property is created — so
		// the question goes to the property, not to the text it happens to be holding.
		//
		// 🛑 IT ASKED THE VALUE FOR A WHILE (ibLocalization::IsLocalizationString), and that
		// is a heuristic wearing a check's clothes: an EMPTY caption carries no cells yet, so it
		// does not look like one, and the first translation of a fresh object could not be written
		// at all. A property that has never been filled in is exactly when this is used.
		const ibPropertyTString* caption = dynamic_cast<const ibPropertyTString*>(property);

		if (caption == nullptr) {
			refusal = ibString::Format(
				ibMcpText("'%s' is not a caption, so it has no languages."), name);
			return false;
		}

		const ibString code = language->AsString();

		// ⚠ AGAINST THE APPLICATION'S OWN LANGUAGES. A code nobody declared stores a translation
		// nothing will ever read — silently, which is the worst way to be wrong.
		//
		// ⭐ HERE, not in the one verb that had it. This check lived in `metadata_synonym`, which
		// existed because the setter could not reach a caption at all; the setter can now, so
		// every road that writes a translation has to pass this and not just the road somebody
		// remembered to put it on.
		ibString available;

		if (!ibMcpLanguageDeclared(owner, code, available)) {
			refusal = available.IsEmpty()
				? ibMcpText("This application declares no languages. Create one first: "
				    "metadata_create kind=Language.")
				: ibString::Format(
					ibMcpText("'%s' is not a language this application declares. It has: %s."),
					code, available);
			return false;
		}

		// ⚠ THE CELL IS NAMED, so THAT cell is written and no other language moves. A write naming no
		// language means the one in force, which is right for an ordinary write and wrong here.
		//
		// Edited on a COPY and handed to the same door a mouse click uses: the gate needs an old
		// value and a new one to offer the owner, and editing in place leaves it holding one.
		ibTranslateString edited = caption->GetValueAsTranslate();
		edited.SetTranslate(code, ibMcpValueArgument().Text(params));

		if (!ibMcpApplyByHand(property, ibVariant(new ibVariantTranslate(edited)), refusal))
			return false;

		// SAID AS THE CELLS, like every other answer about a caption — and it is worth more here
		// than an echo: the whole point of naming a language is that the OTHERS stay, and this is
		// where a caller sees that they did.
		result.SetValue(ibT("property"), name);
		result.SetValue(ibT("language"), code);
		ibMcpSayCaption(caption, result);
		return true;
	}

	// ⭐⭐ ASK THE PROPERTY WHAT IT MAY BE SET TO, AND THE ANSWER SAYS WHETHER IT IS THIS KIND AT ALL.
	//
	// 🛑 This used to be two `dynamic_cast`s — an enumeration whose choices are fixed by its type, a
	// list whose choices are filled by the metaobject that owns it. Two classes, one idea, and the
	// gate had to know both names to ask one question. It therefore knew only those two: a
	// RELATIONSHIP (which chart of characteristic types supplies an account's dimension kinds) has
	// choices exactly like the other two, was not in the pair, and fell through to the generic write
	// — which answered `wrong value kind (expected 7, got 4)`, a sentence about a serialised shape
	// that tells the caller nothing about what it did wrong.
	//
	// ⭐ `None` IS THE ANSWER "not chosen from a list", so there is nothing to test for beforehand.
	// One call decides both whether this road applies and how many values it may carry.
	ibPropertyChoiceList choices;

	if (const ibPropertyChoiceMode mode = property->GetValueList(choices);
		mode != ibPropertyChoiceMode::None) {

		// ⭐ THE NUMBER IS THE STEADY WAY TO NAME A CHOICE. Words are two vocabularies and a
		// translation away from each other; the id is what the property actually stores and what
		// the front compares against (advpropList's ValueToString does exactly this). A caller that
		// read the list back can point at an entry by its id and be right whatever it is called.
		auto asked = params.FindField(ibMcpValueArgument().Name());
		const bool byNumber = asked && asked->Kind() == ibDataKind::Number;
		const std::int64_t askedId = byNumber ? asked->AsInt() : 0;   // 64 bits, as a choice's id is

		// …and the WORD only when a word came. Read as text unconditionally, a number was refused
		// here as `ibDataValue: wrong value kind (expected 4, got 2)` before the id was ever looked
		// at — so the steady way above was promised and could not be taken (measured 2026-09-22,
		// setting a command's Group by the id metadata_get had just listed). An ARRAY was refused the
		// same way (`expected 4, got 7`) before the set below was reached: promised in form_set's
		// description, and never once taken (measured 2026-09-28, putting a column under an option).
		const bool bySet = asked && asked->Kind() == ibDataKind::Array;
		// …AND ANY OTHER KIND IS NO WORD AT ALL. A `true` sent to a property of Auto / No / Yes was read as text the
		// same way and came back as `ibDataValue: wrong value kind (expected 4, got 1)` (measured 2026-12-17, a
		// field's HorizontalStretch). Not read as one, it matches nothing and is refused below with the list.
		const bool byWord = asked && (asked->Kind() == ibDataKind::String || asked->Kind() == ibDataKind::Empty);
		const ibString word = byWord ? ibMcpValueArgument().Text(params) : ibString();

		// TWO VOCABULARIES FOR ONE VALUE — the inspector reads "Within second",
		// the language writes `WithinSecond`, and type_members answers with the
		// second. Compared with the spaces removed, so both are accepted without a
		// mapping table that would be wrong for the first value added after it.
		auto same = [](const ibString& a, const ibString& b) {
			ibString l(a), r(b);
			l.Replace(ibT(" "), ibEmptyString);
			r.Replace(ibT(" "), ibEmptyString);
			return l.IsSameAs(r, false);
		};

		// ⭐ A SET IS SENT AS A SET. A property that holds several (`select: multiple`) takes them as an
		// array — every member at once, each by id or by name, and an empty array clears it. One word
		// keeps meaning "this one alone", as it always did; joining one to what is there is metadata_bind.
		//
		// ⚠ CARRIED IN A CHOICE'S OWN VARIANT — built while listing, owned by nobody — and never in the
		// one the property holds: editing that edits the old value and the new one at once
		// (mcpToolBind.cpp says how that lost the second end of a binding).
		if (mode == ibPropertyChoiceMode::Mult && bySet) {

			if (choices.GetCount() == 0) {
				refusal = ibString::Format(ibMcpText("'%s' is chosen from the application, and there is "
					"nothing of that kind in it yet."), name);
				return false;
			}

			ibMetaDescription set;

			for (const ibDataValue& member : asked->AsArray()) {

				const bool memberByNumber = member.Kind() == ibDataKind::Number;
				if (!memberByNumber && member.Kind() != ibDataKind::String) {
					refusal = ibString::Format(ibMcpText("'%s' takes its members by name or by id."), name);
					return false;
				}

				const std::int64_t memberId = memberByNumber ? member.AsInt() : 0;
				const ibString memberWord = memberByNumber ? ibString() : member.AsString();

				unsigned int index = 0;
				for (; index < choices.GetCount(); ++index) {
					if (memberByNumber ? choices.GetId(index) == memberId
						: same(choices.GetName(index), memberWord) || same(choices.GetLabel(index), memberWord))
						break;
				}

				if (index == choices.GetCount()) {
					refusal = ibString::Format(ibMcpText("'%s' has no choice '%s'."), name,
						memberByNumber ? ibString::Format(ibT("%lld"), static_cast<long long>(memberId)) : memberWord);
					return false;
				}

				const ibAppMetaId chosen(choices.GetId(index));
				if (!set.ContainMetaType(chosen))
					set.AppendMetaType(chosen);
			}

			ibVariant placing = choices.GetValue(0);
			ibVariantMetaDesc* carried = property->find_cell_variant<ibVariantMetaDesc>(placing);
			if (carried == nullptr) {
				refusal = ibString::Format(ibMcpText("'%s' holds several values, but not as a set of "
					"application objects; send one at a time."), name);
				return false;
			}

			carried->GetMetaDesc() = set;

			if (!ibMcpApplyByHand(property, placing, refusal))
				return false;

			result.SetValue(ibT("property"), name);
			result.SetValue(ibT("value"), ibString(property->GetValue().GetString()));
			return true;
		}

		// ⭐ NOTHING CHOSEN, WHERE THE PROPERTY HAS THAT TO SET (SingleOrNone) — an empty value clears it, with the node
		// the inspector sends for its emptied text: no id. A list that has no "none" (an enumeration, Single) is refused
		// below as any word it does not know is.
		if (mode == ibPropertyChoiceMode::SingleOrNone && byWord && word.IsEmpty()) {

			if (!ibPropertyGate::SetValue(property->GetPropertyObject(), property, ibDataValue::Int(ibNOT_FOUND), &refusal))
				return false;

			result.SetValue(ibT("property"), name);
			result.SetValue(ibT("value"), ibString());
			return true;
		}

		for (unsigned int index = 0; index < choices.GetCount(); ++index) {

			// BY ID WHEN A NUMBER CAME, otherwise by name or by label — the name is what a script
			// writes, the label is what the studio shows, and a caller should not have to know
			// which vocabulary this property speaks.
			const bool matches = byNumber
				? choices.GetId(index) == askedId
				: same(choices.GetName(index), word) || same(choices.GetLabel(index), word);

			if (!matches)
				continue;

			// ⭐ THE CHOICE IS ITS OWN VALUE. An enumeration's holds a member id, a relationship's a
			// metadescription, a composer's a path or the composer itself. The gate places what it
			// was handed and never learns which — that is the whole reason a choice carries a
			// variant rather than a number.
			if (!ibMcpApplyByHand(property, choices.GetValue(index), refusal))
				return false;

			result.SetValue(ibT("property"), name);
			result.SetValue(ibT("value"), choices.GetLabel(index));
			return true;
		}

		// ⭐ THE NAME FIRST, THE LABEL BESIDE IT. The label is in the studio's language, and a caller that met
		// "Неперіодичний, У межах дня" could not tell what to send back from a studio of another language: the name
		// (WithinDay) is the same in every one (2026-12-17, the demo's exchange rates).
		ibString allowed;
		for (unsigned int index = 0; index < choices.GetCount(); ++index) {
			const ibString choiceName = choices.GetName(index), choiceLabel = choices.GetLabel(index);
			allowed << (allowed.IsEmpty() ? ibT("") : ibT(", ")) << (choiceName.IsEmpty() ? choiceLabel : choiceName);
			if (!choiceName.IsEmpty() && !choiceLabel.IsEmpty() && !same(choiceName, choiceLabel))
				allowed << ibT(" (") << choiceLabel << ibT(")");
		}

		// AND WHEN THERE IS NOTHING TO OFFER, SAY THAT INSTEAD. An empty list means the
		// application holds nothing of the kind yet — "takes one of: " with nothing after the
		// colon reads like a defect in the tool rather than an empty tree.
		refusal = allowed.IsEmpty()
			? ibString::Format(ibMcpText("'%s' is chosen from the application, and there is nothing of "
			                     "that kind in it yet."), name)
			: ibString::Format(ibMcpText("'%s' takes one of: %s."), name, allowed);
		return false;
	}

	// A VALUE IS EITHER A SCALAR OR A SHAPE — one field either way: a node's fields and its children are one set, a
	// child a field of its own kind (dataBuilder.h, FindChild).
	ibDataValue value;
	if (auto given = params.FindField(ibMcpValueArgument().Name()))
		value = *given;
	// …and a picture's id comes back as the digits this door sent out — turned into a number here, because the property
	// stores one (mcpTool.h, ibMcpPictureIdAsText). Asked of a shape found as a child alone, it was asked of none since
	// the two sets became one: a picture of the engine's was refused in the shape form_control gives it (2026-11-02).
	ibMcpPictureIdAsNumber(value);

	// 🛑⭐⭐ A CAPTION IN ONE LANGUAGE, WHERE THE APPLICATION DECLARES SEVERAL, IS REFUSED — every
	// session meets this door, which is the only way every session knows the rule (Max, 2026-09-10:
	// *"I should not have to remind you — you should know it yourself, in every session"*). Measured the
	// evening it was written: a payroll demo's synonyms and template texts went in Russian without a
	// language, landed in the English cells of an application whose own language is English, and the
	// Russian cells stayed empty — "you broke the translation".
	if (dynamic_cast<const ibPropertyTString*>(property) != nullptr && value.Kind() == ibDataKind::String
	    && !ibMcpCaptionInEveryLanguage(owner, value.AsString(), ibString::Format(ibT("'%s'"), name), refusal))
		return false;

	// ⭐ A TYPE — by its name or as a description — is read here into the node the property takes, and goes in by the same
	// gate: a type the application knows (an external data tool's falls through to its host's), and one the field's picker
	// offers or it holds already (GetProtocolValue's list).
	const ibPropertyType* const asType = dynamic_cast<const ibPropertyType*>(property);
	if (asType != nullptr && (value.Kind() == ibDataKind::String || value.Kind() == ibDataKind::Child)) {
		std::vector<ibClassId> offered;
		ibBackendTypeApplicationFactory::GetTypesByFilter(asType->GetFilterDataType(), owner, offered);
		ibTypeDescription described = asType->GetValueAsTypeDesc();
		if (!ibMcpReadTypeDescription(owner, name, value, &offered, described, refusal))
			return false;
		ibTypeDescriptionMemory::WriteNode(value, described);
	}

	// ⭐ THE PROPERTY JUDGES, AND THE REFUSAL CARRIES THE SHAPE. Nothing here decides whether a
	// value is legal — the gate hands the node to the property, the only place that knows, and puts
	// what it read before its owner (ibPropertyGate::SetValue, the node's door — the studio's
	// inspector comes by it too). But "would not take that value" on its own leaves a caller guessing
	// at the difference, and the answer was in reach the whole time: the property can be asked what
	// it holds NOW, and its kind is the shape a value has to arrive in.
	ibString refused;
	if (!ibPropertyGate::SetValue(nullptr, property, value, &refused)) {

		// ⭐⭐ WHERE THERE IS A VERB FOR IT, THE REFUSAL NAMES THE VERB. "It holds a structure - send
		// one of that shape" is true and leaves the caller to assemble a type description by hand
		// from what they read back; `metadata_set_type` takes it in WORDS (String with a length,
		// CatalogRef.Goods) and is the road every other caller uses. A refusal that names the
		// symptom and not the cure costs a round trip at best and a hand-built shape at worst —
		// which is the lesson of the day this was written (2026-09-03), applied to itself.
		//
		// ⭐ CAST ONCE, CHECKED, THEN USED. The name obtained for the test is the one the message
		// reads from — saying what the property holds NOW turns "you used the wrong verb" into a
		// sentence an author can act on without a second call.
		if (asType != nullptr) {

			// ⚠ NAMED THROUGH THE ONE RESOLVER, which knows BOTH kinds of id. A REFERENCE type is
			// constructive — its clsid's body is the metaId of the object it points at — and only
			// the metadata can name it; a PRIMITIVE is registered with the value types and only the
			// value registry can. `ibMetaTypeResolver` asks them in that order and raises for
			// neither, which is why the rendering already uses it (metaIntrospect.h).
			//
			// 🛑 BOTH HALVES WERE GOT WRONG IN TURN, in the same hour: first the value registry
			// alone (a reference would have come out unnamed), then the metadata alone — and that
			// one was measured saying "It holds nothing now" about an attribute holding String.
			const auto named = ibMetaTypeResolver(owner);

			ibString holds;
			for (const ibClassId& clsid : asType->GetValueAsTypeDesc().GetClsidList()) {
				const ibString word = named(clsid);
				if (word.IsEmpty())
					continue;
				holds << (holds.IsEmpty() ? ibT("") : ibT(", ")) << word;
			}

			refusal = ibString::Format(
				ibMcpText("'%s' is a TYPE: it takes one by its name - String, Number, Date, Boolean, CatalogRef.Goods, "
				  "DynamicList, as type_list names them - when a field of its kind may hold it. A length, a "
				  "precision and scale, a composite: metadata_set_type. It holds %s now."),
				name, holds.IsEmpty() ? ibMcpText("nothing") : holds);
			return false;
		}

		// ⭐ AND THE IMAGE AN APPLICATION'S PICTURE OBJECT HOLDS has a verb too: picture_set takes it as base64
		// PNG bytes or as SVG, and measures it itself - the {Name, Buffer, Width, Height} it reads back in is not
		// a shape to assemble by hand (#190).
		if (dynamic_cast<const ibPropertyExternalPicture*>(property) != nullptr) {
			refusal = refused + ibT(' ') + ibString::Format(
				ibMcpText("'%s' is the image itself: picture_set takes it - `property` says it is this one - with "
				  "`data` (base64 PNG bytes) or `svg`, and a `name`."), name);
			return false;
		}

		// …and WHAT A BUTTON RUNS is bound by form_bind, which takes the command by its name and asks the button
		// whether it can run it (#579). A name sent here is not the shape this property reads, and it refuses it.
		if (dynamic_cast<const ibPropertyCommandSource*>(property) != nullptr) {
			refusal = refused + ibT(' ') + ibString::Format(
				ibMcpText("'%s' is a command binding: form_bind {control, property: \"%s\", path: \"<command>\"} "
				  "binds it by the command's name, as form_control lists them."), name, name);
			return false;
		}

		// …and only the OTHER road needs to know what shape it holds.
		const ibDataValue held = property->GetNodeValue();

		refusal = refused + ibT(' ') + ibString::Format(
			ibMcpText("It holds a %s - send one of that shape, or read metadata_properties for what it "
			  "has now."), KindOf(held));
		return false;
	}

	// ANSWERED WITH WHAT IT NOW HOLDS, read back through the property rather than
	// echoed from the request: what was asked for and what was taken are different
	// facts, and only the second one is true.
	//
	// ⚠ AND A CAPTION IS SAID AS ITS CELLS, not as its node — the node is the stored template, and
	// answering with it hands the caller the format they were spared everywhere else.
	result.SetValue(ibT("property"), name);

	if (const ibPropertyTString* caption = dynamic_cast<const ibPropertyTString*>(property)) {
		ibMcpSayCaption(caption, result);
	}
	else {
		// …and a picture's id leaves as digits HERE TOO. Answered as a number, the value a caller had
		// just sent as text came back in the one shape they cannot send back (2026-09-22).
		ibDataValue held = property->GetNodeValue();
		ibMcpPictureIdAsText(held);
		result.AddField(ibT("value"), held);
	}
	return true;
}
