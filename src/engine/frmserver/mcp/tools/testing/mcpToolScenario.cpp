////////////////////////////////////////////////////////////////////////////
//	Description : THE SCENARIOS ATTACHED TO THE BASE - listed, opened, saved, taken off, run
////////////////////////////////////////////////////////////////////////////
//
// ⭐ THE PERSON'S ROAD, ALL OF IT (ibSchemaScenarios): what the studio's Administration - Testing does to the list these do to it,
// and a run is the testing application's own - a session of its own for the person named, no window, everything taken back. A
// scenario opened is a tab the person sees, and its text is read and written by the module tools, naming it as `metadata`: nothing
// here writes a module its own way.

#include "frmserver/mcp/mcpTool.h"

#include "backend/appData.h"
#include "backend/backend_diagnostic.h"   // ibFailureToCaller - an assistant's mistake goes back to it
#include "backend/backend_exception.h"
#include "backend/backend_mainFrame.h"
#include "backend/compiler/scriptCheck.h"   // ibCheckModule - asked before a save, which would ask the person
#include "backend/metadataApplication.h"
#include "backend/metadataScenario.h"
#include "backend/scenarioInfo.h"
#include "backend/session/session.h"
#include "backend/temp/tempStorage.h"
#include "backend/userInfo.h"
#include "core/fileKind.h"
#include "core/serialize/dataBuilder.h"
#include "core/utils/base64.h"
#include "frmserver/client/scenarioRuns.h"
#include "frmserver/docView/templates/docViewScenarios.h"
#include "frmserver/schema/testing/scenarios.h"
#include "protocol/protocolTesting.h"

namespace {

using ibArg = ibMcpTool::ibMcpArgument;
namespace ibScn = ibProtocol::ibSchema::ibScenarios;
using ibCommand = ibProtocol::ibSchema::ibCommand;

const ibArg& ArgScenario()
{
	static const ibArg s_a(ibT("scenario"), ibArg::Kind::Text, ibMcpText("The scenario's name, as scenario_list says it."),
		/*required*/ true);
	return s_a;
}

const ibArg& ArgScenarioRun()
{
	static const ibArg s_a(ibT("scenario"), ibArg::Kind::Text,
		ibMcpText("The scenario's name; absent, and no `text` - every scenario attached, one after another."));
	return s_a;
}

const ibArg& ArgText()
{
	static const ibArg s_a(ibT("text"), ibArg::Kind::Text,
		ibMcpText("Code to run instead of an attached scenario: a scenario's module, attached to nothing. It need not say a test - "
			"what it says by Message() comes back in `messages`."));
	return s_a;
}

const ibArg& ArgDataRun()
{
	static const ibArg s_a(ibT("data"), ibArg::Kind::Text,
		ibMcpText("A scenario's file (.osc) in base64 to run as it is, attached to nothing - as the testing application's File - Open."));
	return s_a;
}

const ibArg& ArgUser()
{
	static const ibArg s_a(ibT("user"), ibArg::Kind::Text,
		ibMcpText("The name of the user it is run as, with their roles; absent - whoever sits here."));
	return s_a;
}

const ibArg& ArgRole()
{
	static const ibArg s_a(ibT("role"), ibArg::Kind::Text,
		ibMcpText("Run under this role alone instead of a user's own - or several together, a comma between: which role lets a thing "
			"through, whoever has it or nobody. A role meant to be given with another is named with it."));
	return s_a;
}

const ibArg& ArgAtOnce()
{
	static const ibArg s_a(ibT("at_once"), ibArg::Kind::Whole,
		ibMcpText("How many run beside each other, each in a session and a transaction of its own; absent - one after another."));
	return s_a;
}

const ibArg& ArgTimes()
{
	static const ibArg s_a(ibT("times"), ibArg::Kind::Whole, ibMcpText("How many times each is run; absent - once."));
	return s_a;
}

const ibArg& ArgWait()
{
	static const ibArg s_a(ibT("wait"), ibArg::Kind::Flag,
		ibMcpText("False - answer as the run begins; scenario_state says how it goes. Absent - answer when all of it has ended."));
	return s_a;
}

const ibArg& ArgStop()
{
	static const ibArg s_a(ibT("stop"), ibArg::Kind::Flag, ibMcpText("True - the run is stopped."));
	return s_a;
}

const ibArg& ArgKnown()
{
	static const ibArg s_a(ibT("known"), ibArg::Kind::Whole,
		ibMcpText("The number of tests already read: only what came after them is told."));
	return s_a;
}

const ibArg& ArgData()
{
	static const ibArg s_a(ibT("data"), ibArg::Kind::Text,
		ibMcpText("A scenario's file (.osc) in base64: it is attached to the base first, in place of the one of its name."));
	return s_a;
}

bool Refused(ibString& refusal)
{
	const ibSession* const session = ibSession::Current();
	if (session == nullptr || session->GetMetaData() == nullptr)
		refusal = ibMcpText("No application is open here.");
	else if (!ibSchemaScenarios().AccessRight(*session))
		refusal = ibMcpText("Scenarios are run by whoever may administer the data: they work as other people, without their passwords.");
	return !refusal.IsEmpty();
}

// The attached one of that name, or the refusal that says there is none.
ibScenarioInfo ReadScenario(const ibString& name, ibString& refusal)
{
	const ibScenarioInfo info = ibScenarioInfo::Read(name);
	if (!info.IsOk())
		refusal = ibString::Format(ibMcpText("There is no scenario '%s' - scenario_list says what is attached."), name);
	return info;
}

// The list's own command, done as the person's.
bool Do(ibCommand what, const ibDataNode& args, ibString& refusal)
{
	ibSession& session = *ibSession::Current();
	ibProtocol::ibRefusal why = ibProtocol::ibRefusal::None;
	const std::function<void()> work = ibSchemaScenarios().Command(session, static_cast<std::int32_t>(what), args, why, refusal);
	if (work == nullptr)
		return false;
	const ibFailureToCaller failureToCaller(&session);
	try {
		work();
	}
	catch (const ibBackendInterruptException&) {
		throw;
	}
	catch (const ibCoreException& thrown) {
		refusal = thrown.GetErrorDescription();
		return false;
	}
	if (ibBackendDocFrame* const frame = session.GetFrame())
		frame->RefreshFrame();
	return true;
}

//---------------------------------------------------------------------------
// scenario_list
//---------------------------------------------------------------------------
class ibMcpToolScenarioList : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("scenario_list"); }
	ibString GetActivity(const ibDataNode&) const override { return ibMcpText("listing the scenarios"); }

	ibString GetDescription() const override
	{
		return ibMcpText("The scenarios attached to this base - the application's tests - by name, and when each was last changed. They "
			"are the base's, kept beside its users: no part of the application, and an update does not touch them.");
	}

	bool Call(const ibDataNode&, ibDataNode& result, ibString& refusal) const override
	{
		if (Refused(refusal))
			return false;
		for (const ibScenarioInfo::Brief& scenario : ibScenarioInfo::ListAll()) {
			ibDataNode& row = result.AddItem(ibT("scenarios"));
			row.SetValue(ibT("name"), scenario.m_strName);
			row.SetValue(ibT("changed"), scenario.m_changed);
		}
		return true;
	}
};

//---------------------------------------------------------------------------
// scenario_open
//---------------------------------------------------------------------------
class ibMcpToolScenarioOpen : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("scenario_open"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("opening the scenario %s"), ArgScenario().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Open an attached scenario in its tab, as the person does in Administration - Testing: the one of that name, or, "
			"when there is none, a NEW one made and attached under it. Its text is then read and written by module_read, module_write "
			"and the rest, with `metadata`: the `file` this answers and `id`: the `id` it answers. scenario_save puts what was written "
			"into the base; until then scenario_run runs what was there before. With `data` a scenario's file is attached first. "
			"`pattern_read` on `scenarios` says how one is written.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgScenario(), ArgData() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (Refused(refusal))
			return false;
		ibString name = ArgScenario().Text(params).TrimAll();
		if (const ibString data = ArgData().Text(params); !data.IsEmpty()) {
			// The person's upload, and the list's Load of it.
			ibMemoryBuffer bytes;
			ibTempFile file;
			if (!ibBase64::Read(data, bytes) || !file.Create(ibFileName(ibFileKind::Scenario, name)) || !file.Write(bytes.GetData(), bytes.GetDataLen())) {
				refusal = ibMcpText("`data` did not decode as base64, or could not be handed over.");
				return false;
			}
			ibDataNode args;
			args.SetValue(ibScn::File, file.GetId());
			if (!Do(ibCommand::Load, args, refusal))
				return false;
			const std::shared_ptr<ibMetaDataScenario> taken = ibMetaData::MakeShared<ibMetaDataScenario>();
			if (taken->LoadFromTempFile(file.GetId()))
				name = taken->GetScenario()->GetName();   // attached under the name it carries
		}

		ibString guid = ibScenarioInfo::Read(name).m_strScenarioGuid;
		const bool standing = !guid.IsEmpty();
		ibDataNode args;
		if (standing)
			args.SetValue(ibScn::Id, guid);
		else
			args.SetValue(ibScn::Name, name);
		if (!Do(standing ? ibCommand::Open : ibCommand::Create, args, refusal))
			return false;
		if (!standing) {
			result.SetValue(ibT("created"), true);
			guid = ibScenarioInfo::Read(name).m_strScenarioGuid;
		}
		const ibMetaDataDocument* const document = ibScenarioEditDocument::Find(guid);
		if (document == nullptr) {
			refusal = ibString::Format(ibMcpText("The scenario '%s' has no tab - there is no window to open it in."), name);
			return false;
		}
		result.SetValue(ibT("file"), document->GetMetaData()->GetFileName());
		result.SetValue(ibT("id"), document->GetMetaObject()->GetAppMetaId());   // its module, which the module tools name by its own
		result.SetValue(ibT("modified"), document->IsModified());
		return true;
	}
};

//---------------------------------------------------------------------------
// scenario_save
//---------------------------------------------------------------------------
class ibMcpToolScenarioSave : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("scenario_save"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("saving the scenario %s"), ArgScenario().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Put an attached scenario's text, as its tab holds it, into the base - the person's Save - and hand its file back "
			"in `data` (base64), to keep it as a .osc or attach it to another base. One not open is only handed back. A module that "
			"does not compile is not saved, and the answer says where.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgScenario() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (Refused(refusal))
			return false;
		ibScenarioInfo info = ReadScenario(ArgScenario().Text(params), refusal);
		if (!info.IsOk())
			return false;
		if (ibMetaDataDocument* const open = ibScenarioEditDocument::Find(info.m_strScenarioGuid)) {
			for (const ibDiagnostic& diagnostic : ibCheckModule(open->GetMetaObject()).m_diagnostics) {
				refusal = ibString::Format(ibMcpText("It does not compile, and was not saved: line %u, %s"), diagnostic.m_line, diagnostic.m_message);
				return false;
			}
			if (!open->Save()) {
				refusal = ibMcpText("It was not saved - journal_read with `level: error` says why.");
				return false;
			}
			if (ibBackendDocFrame* const frame = ibSession::CurrentFrame())
				frame->RefreshFrame();   // its tab says it is saved
			info = ibScenarioInfo::Read(ibGuid(info.m_strScenarioGuid));
		}
		ibString data;
		ibBase64::Append(data, info.m_data.GetData(), info.m_data.GetDataLen());
		result.SetValue(ibT("data"), data);
		return true;
	}
};

//---------------------------------------------------------------------------
// scenario_remove
//---------------------------------------------------------------------------
class ibMcpToolScenarioRemove : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("scenario_remove"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("removing the scenario %s"), ArgScenario().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Take a scenario off the base's list, its tab closed. It is gone: scenario_save hands its file back first, where "
			"it is to be kept.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgScenario() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (Refused(refusal))
			return false;
		ibDataNode args;
		args.SetValue(ibScn::Id, ReadScenario(ArgScenario().Text(params), refusal).m_strScenarioGuid);
		if (!refusal.IsEmpty() || !Do(ibCommand::Remove, args, refusal))
			return false;
		result.SetValue(ibT("removed"), true);
		return true;
	}
};

// How the run goes, or came out.
void TellRun(const ibScenarioRuns& runs, size_t known, ibDataNode& result)
{
	using ibResult = ibScenarioLine::ibResult;
	for (const ibScenarioLine& line : runs.GetLines(known)) {
		ibDataNode& row = result.AddItem(line.m_result == ibResult::Message ? ibT("messages") : ibT("tests"));
		row.SetValue(ibT("scenario"), line.m_scenario);
		row.SetValue(ibT("as"), line.m_person);
		if (line.m_result == ibResult::Message) {
			row.SetValue(ibT("said"), line.m_output);
			continue;
		}
		if (!line.m_test.IsEmpty())
			row.SetValue(ibT("test"), line.m_test);
		row.SetValue(ibT("result"), ibString(line.m_result == ibResult::Passed ? ibT("passed") : line.m_result == ibResult::Failed ? ibT("failed")
			: line.m_result == ibResult::Skipped ? ibT("skipped") : ibT("stopped")));
		if (!line.m_said.IsEmpty())
			row.SetValue(ibT("said"), line.m_said);
		if (!line.m_output.IsEmpty())
			row.SetValue(ibT("output"), line.m_output);
		row.SetValue(ibT("ms"), line.m_milliseconds);
	}
	for (const ibScenarioRuns::ibRunning& one : runs.GetRunning()) {
		ibDataNode& row = result.AddItem(ibT("running"));
		row.SetValue(ibT("scenario"), one.m_scenario);
		row.SetValue(ibT("as"), one.m_person);
		if (!one.m_test.IsEmpty())
			row.SetValue(ibT("test"), one.m_test);
		row.SetValue(ibT("ms"), one.GetMilliseconds());
	}
	result.SetValue(ibT("ended"), !runs.IsActive());
	result.SetValue(ibT("waiting"), static_cast<std::int32_t>(runs.GetLeft()));
	const ibScenarioRuns::ibCounts counts = runs.GetCounts();
	result.SetValue(ibT("passed"), counts.m_passed);
	result.SetValue(ibT("failed"), counts.m_failed);
	result.SetValue(ibT("skipped"), counts.m_skipped);
}

//---------------------------------------------------------------------------
// scenario_state
//---------------------------------------------------------------------------
class ibMcpToolScenarioState : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("scenario_state"); }

	ibString GetActivity(const ibDataNode&) const override { return ibMcpText("reading how the scenarios go"); }

	ibString GetDescription() const override
	{
		return ibMcpText("How the run of scenarios goes, or how the last one came out - the person's as well as yours, it is one run and one window: "
			"`running` - what runs now, as whom, the test it is at and for how long; `waiting` - how many have not begun; the tests that came "
			"out, in the order they did; `ended`. Asked with `stop`, nothing more is begun and what runs is stopped.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgKnown(), ArgStop() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (Refused(refusal))
			return false;
		const std::shared_ptr<ibScenarioRuns> runs = ibScenarioRuns::Current();
		if (ArgStop().Flag(params))
			runs->Stop();
		TellRun(*runs, static_cast<size_t>(std::max<std::int64_t>(0, ArgKnown().Whole(params))), result);
		return true;
	}
};

//---------------------------------------------------------------------------
// scenario_run
//---------------------------------------------------------------------------
class ibMcpToolScenarioRun : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("scenario_run"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		if (!ArgText().Text(params).IsEmpty())
			return ibMcpText("trying code out - nothing it writes is kept");
		const ibString named = ArgScenarioRun().Text(params), person = ArgUser().Text(params);
		const ibString what = named.IsEmpty() ? ibString(ibMcpText("testing: every scenario"))
			: ibString::Format(ibMcpText("testing: the scenario %s"), named);
		return person.IsEmpty() ? what : ibString::Format(ibMcpText("%s, as %s"), what, person);
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Run the application's tests - the scenarios attached to the base, all or one, a scenario's file in `data`, or the code in `text` - and say how each test "
			"came out: passed, failed with the line and what was expected, or skipped and why. NOTHING WRITTEN IS KEPT: documents are "
			"posted, numbers given, forms opened and pressed for real, in a transaction taken back at each test's end; a letter, a "
			"request over the network, a background job is refused, since it would stay. Run as a user, it is run under that user's "
			"roles.\n"
			"\n"
			"SEVERAL AT ONCE (`at_once`) is how people really work: each is a session with a transaction of its own, so they meet at the same "
			"rows and wait for each other. What one wrote another does not see - it is not kept; what they have to tell each other goes by "
			"`Environment`, a scenario's own word. A long run is begun with `wait` False and read by scenario_state.\n"
			"\n"
			"IT RUNS THE APPLICATION THE BASE HOLDS, not what is being edited: `app_apply` first, and scenario_save for a scenario open "
			"in its tab. To stop at a breakpoint or measure where the time goes, `app_run` with program `apptesting` and `scenario`.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgScenarioRun(), ArgDataRun(), ArgText(), ArgUser(), ArgRole(),
			ArgAtOnce(), ArgTimes(), ArgWait() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (Refused(refusal))
			return false;
		const ibString named = ArgScenarioRun().Text(params), text = ArgText().Text(params), user = ArgUser().Text(params),
			data = ArgDataRun().Text(params);
		const ibString role = ArgRole().Text(params);
		if (!user.IsEmpty() && !role.IsEmpty()) {
			refusal = ibMcpText("Either `user` or `role`: a user is run with their own roles.");
			return false;
		}
		const ibUserInfo found = user.IsEmpty() ? ibUserInfo() : ibUserInfo::Read(user);
		if (!user.IsEmpty() && !found.IsOk()) {
			refusal = ibString::Format(ibMcpText("There is no user '%s'."), user);
			return false;
		}
		const ibScenarioPerson person = found.IsOk() ? ibScenarioPerson::FromUser(found) : ibScenarioPerson::FromRoles(role);

		std::vector<ibScenarioInfo> scenarios;
		if (!text.IsEmpty()) {
			const std::shared_ptr<ibMetaDataScenario> made = ibMetaData::MakeShared<ibMetaDataScenario>();
			ibScenarioInfo& code = scenarios.emplace_back();
			made->GetScenario()->SetName(code.m_strName = ibT("Code"));
			made->GetScenario()->GetScenarioModule()->SetModuleText(text);
			made->SaveToBuffer(code.m_data);
		}
		else if (!data.IsEmpty()) {
			const std::shared_ptr<ibMetaDataScenario> read = ibMetaData::MakeShared<ibMetaDataScenario>();
			ibScenarioInfo& file = scenarios.emplace_back();
			if (!ibBase64::Read(data, file.m_data) || !read->LoadFromBuffer(file.m_data, ibString())) {
				refusal = ibMcpText("`data` is no scenario's file in base64 that this build reads.");
				return false;
			}
			file.m_strName = read->GetScenario()->GetName();
		}
		else if (!named.IsEmpty()) {
			scenarios.push_back(ReadScenario(named, refusal));
			if (!scenarios.back().IsOk())
				return false;
		}
		else {
			for (const ibScenarioInfo::Brief& scenario : ibScenarioInfo::ListAll())
				scenarios.push_back(ibScenarioInfo::Read(ibGuid(scenario.m_strScenarioGuid)));
			if (scenarios.empty()) {
				refusal = ibMcpText("No scenario is attached to this base - scenario_open in the studio makes one, and `text` runs code as "
					"it is.");
				return false;
			}
		}

		const std::shared_ptr<ibScenarioRuns> runs = ibScenarioRuns::Current();
		if (!runs->Prepare(scenarios, { person }, static_cast<int>(ArgAtOnce().Whole(params)), static_cast<int>(ArgTimes().Whole(params)))) {
			refusal = ibMcpText("Scenarios are run already: scenario_state says how they go, and stops them.");
			return false;
		}
		runs->Start();
		if (!ArgWait().Given(params) || ArgWait().Flag(params))
			runs->Wait();
		TellRun(*runs, 0, result);
		return true;
	}
};

// A scenario is written apart from the application: one that names what it has no more is found by nobody until it is run.
class ibMcpAuditScenarios : public ibMcpAudit {
public:
	void Check(ibMetaData* metaData, const ibComplain& complain) const override
	{
		if (metaData == nullptr || metaData != activeMetaData)
			return;   // the base's scenarios test its own application
		for (const ibDiagnostic& one : ibMetaDataScenario::CheckAttached())
			complain(metaData->GetRootMetaObject(), ibString::Format(ibMcpText("the attached scenario '%s' does not compile: line %u, %s"),
				one.m_moduleName, one.m_line, one.m_message));
	}
};

MCP_AUDIT_REGISTER(ibMcpAuditScenarios);

MCP_TOOL_REGISTER_TESTING(ibMcpToolScenarioList);
MCP_TOOL_REGISTER_TESTING(ibMcpToolScenarioRun);
MCP_TOOL_REGISTER_TESTING(ibMcpToolScenarioState);
MCP_TOOL_REGISTER_STUDIO(ibMcpToolScenarioOpen);
MCP_TOOL_REGISTER_STUDIO(ibMcpToolScenarioSave);
MCP_TOOL_REGISTER_STUDIO(ibMcpToolScenarioRemove);

} // namespace
