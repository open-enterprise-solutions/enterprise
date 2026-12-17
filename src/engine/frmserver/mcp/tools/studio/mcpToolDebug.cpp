////////////////////////////////////////////////////////////////////////////
//	Description : the debugger tools - watching a run that is happening
////////////////////////////////////////////////////////////////////////////
//
// THE LOOP THESE CLOSE. A module that compiles is not a module that works: the
// compiler checks that a call parses, not that the object allows it or takes
// that many arguments. Until now the answer to "did it run" was a person reading
// an error off a screen.
//
// With the journal, a failure comes back by itself - module, line, stack. That
// is enough to READ the code and see what is wrong most of the time. What it
// cannot give is a VALUE: what was actually in that variable at that moment,
// what a reference actually held, why the collection was empty.
//
// So these tools are for the remaining case. Put a breakpoint where the journal
// pointed, ask for the application to be run, and when it stops - which arrives
// as a message, not as something to poll for - read the stack, read the locals,
// and evaluate whatever the code is about to do. The developer's own debugger
// windows keep working throughout: the bridge is a list, and both are on it.
//
// WHAT IS DELIBERATELY NOT HERE. Starting the application. The runtime is the
// developer's process, started from their machine, under their session - asking
// for it is a sentence, and doing it silently would be a second way to launch
// software that already has one.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"

#include "backend/debugger/debugClient.h"
#include "frmserver/mcp/mcpDebugBridge.h"
#include "backend/metaCollection/metaIntrospect.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metadataApplication.h"

namespace {
using ibArg = ibMcpTool::ibMcpArgument;

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgStop()
{
	static const ibArg s_a(ibT("stop"), ibArg::Kind::Flag,
		ibMcpText("Detach AND end the application - the menu's Stop debugging program. Whatever it "
		  "was doing does not finish, so this is not the polite way to close it: it is for a "
		  "runtime that is stuck or that must not go on."));
	return s_a;
}

// ⭐ `id`, LIKE EVERYWHERE ELSE. It was `module` — the same NodeId under a name of its own, in one
// tool out of the eleven that take one — so a caller who had just used metadata_get, module_read or
// section_include had to be told, by a refusal, that this door calls it something different. The
// vocabulary is part of the interface: a name that means NodeId is `id` here as it is there.
//
// (The ANSWER still says `module`, and correctly: there it is the module's NAME. That is the other
// half of the same rule — `id` is a number, a name is a name.)
const ibArg& ArgModule()
{
	static const ibArg s_a(ibT("id"), ibArg::Kind::Whole,
		ibMcpText("The module's NodeId - metadata_tree and metadata_get give it."));
	return s_a;
}

const ibArg& ArgLine()
{
	static const ibArg s_a(ibT("line"), ibArg::Kind::Whole,
		ibMcpText("Line number, 1-based - the number the journal and the editor both show."));
	return s_a;
}

const ibArg& ArgRemove()
{
	static const ibArg s_a(ibT("remove"), ibArg::Kind::Flag,
		ibMcpText("Take the breakpoint off instead of putting it on."));
	return s_a;
}

const ibArg& ArgCondition()
{
	static const ibArg s_a(ibT("condition"), ibArg::Kind::Text,
		ibMcpText("Stop only when this is true - an expression in the module's own dialect, evaluated in "
			  "the frame that reaches the line, with its locals (`Employee.Code = \"0042\"`, `i > 500`). "
			  "Leave it out to stop every time. Setting a breakpoint that is already there gives it the "
			  "new condition. A condition that cannot be evaluated stops, and the reason arrives as a "
			  "message."));
	return s_a;
}

const ibArg& ArgAll()
{
	static const ibArg s_a(ibT("all"), ibArg::Kind::Flag,
		ibMcpText("Clear EVERY breakpoint, in every module - then module and line are not used. "
			  "Breakpoints outlive the run that needed them, and a forgotten one stops somebody "
			  "else's."));
	return s_a;
}

const ibArg& ArgExpression()
{
	static const ibArg s_a(ibT("expression"), ibArg::Kind::Text,
		ibMcpText("The expression, exactly as it would be written in the module."), /*required*/ true);
	return s_a;
}

const ibArg& ArgText()
{
	// ⚠ `text`, NOT `code`, AND THE WORD IS THE WHOLE REASON. Source arrives as `text` everywhere
	// else it arrives — module_write, script_check, a report's query — while `code` in this platform
	// is a BUSINESS FIELD: the Code of a catalog item, which is what predefined_* means by it. Two
	// meanings under one name cost a step every time somebody guesses which one this is.
	static const ibArg s_a(ibT("text"), ibArg::Kind::Text,
		ibMcpText("Whole statements, in the application's own dialect - platform_state says which. "
			  "Everything it writes is rolled back, so read what you need INSIDE it: the last "
			  "value, or `Result`, comes back as the answer - along with `microseconds`, how long "
			  "it took, timed where it ran."), /*required*/ true);
	return s_a;
}

const ibArg& ArgMembers()
{
	static const ibArg s_a(ibT("members"), ibArg::Kind::Flag,
		ibMcpText("Unfold the value into its parts instead of printing it."));
	return s_a;
}

const ibArg& ArgWatch()
{
	static const ibArg s_a(ibT("watch"), ibArg::Kind::Flag,
		ibMcpText("true: keep the expression watched, as a row of the watch window - worked out again at every "
			  "stop and answered in debug_state's `watches`; it needs no stop, one added while the runtime "
			  "runs answers at the next. false: stop watching it."));
	return s_a;
}

const ibArg& ArgAction()
{
	static const ibArg s_a(ibT("action"), ibArg::Kind::Text,
		ibMcpText("What to do with the stopped runtime: continue it, step over the line, step into "
			  "the call, step out to the line after the call that entered this procedure, or pause "
			  "a runtime that is running."),
			/*required*/ true, { ibT("continue"), ibT("over"), ibT("into"), ibT("out"), ibT("pause") });
	return s_a;
}

const ibArg& ArgHost()
{
	static const ibArg s_a(ibT("host"), ibArg::Kind::Text,
		ibMcpText("Which runtime, as debug_sessions reports it. Omit to take every ready one."));
	return s_a;
}

const ibArg& ArgPort()
{
	static const ibArg s_a(ibT("port"), ibArg::Kind::Whole,
		ibMcpText("Its port, as debug_sessions reports it. Required when host is given - a host alone "
			  "does not name a runtime, since two can run on one machine."));
	return s_a;
}

const ibArg& ArgDetach()
{
	static const ibArg s_a(ibT("detach"), ibArg::Kind::Flag,
		ibMcpText("Let it go instead of taking it. The runtime keeps running; it simply stops "
			  "stopping. This is the Debug menu's Stop debugging."));
	return s_a;
}

// Every tool here needs the same two things, and both refuse in words rather
// than in silence: a debugger to talk to, and a bridge that has been listening.
ibMcpDebugBridge* Bridge(ibString& refusal)
{
	if (debugClient == nullptr) {
		refusal = ibMcpText("This process has no debugger client.");
		return nullptr;
	}

	ibMcpDebugBridge* bridge = ibMcpDebug();
	if (bridge == nullptr) {
		refusal = ibMcpText("The assistant is not attached to the debugger.");
		return nullptr;
	}

	return bridge;
}

// A BREAKPOINT IS ADDRESSED BY THE MODULE'S DOC PATH, not by its name. That is
// the same key the editor uses when a developer clicks the margin - the document
// is literally named by it - and it is the one identifier that survives the
// object being renamed.
ibString ModuleDocPath(const ibDataNode& params, ibString& moduleName, ibString& refusal)
{
	if (activeMetaData == nullptr || !activeMetaData->IsOpen()) {
		refusal = ibMcpText("No application is open.");
		return ibEmptyString;
	}

	const ibAppMetaId id(ArgModule().Whole(params));
	if (!id.IsOk()) {
		refusal = ibMcpText("Pass the module's NodeId - metadata_get on the owning object lists it.");
		return ibEmptyString;
	}

	ibValueMetaObject* object = ibFindMetaObjectById(activeMetaData, id);
	if (object == nullptr) {
		refusal = ibString::Format(ibMcpText("Nothing in this application has id %lld."), static_cast<long long>(id));
		return ibEmptyString;
	}

	ibValueMetaObjectModuleBase* module = ibMcpModuleOf(object, refusal);
	if (module == nullptr)
		return ibEmptyString;

	moduleName = module->GetName();
	return module->GetDocPath();
}

ibDataValue MemberEntry(const ibMcpDebugBridge::Local& member)
{
	std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
	node->SetValue(ibT("name"), member.m_name);
	node->SetValue(ibT("value"), member.m_value);
	if (!member.m_type.IsEmpty())
		node->SetValue(ibT("type"), member.m_type);

	// WHETHER IT OPENS FURTHER. Without it a caller cannot tell a value that has
	// no parts from one whose parts were simply not asked for.
	if (member.m_hasAttributes)
		node->AddField(ibT("hasMembers"), ibDataValue::Bool(true));

	return ibDataValue::Child(node);
}


} // namespace

//---------------------------------------------------------------------------
// debug_breakpoint
//---------------------------------------------------------------------------
class ibMcpToolDebugBreakpoint : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("debug_breakpoint"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		// ⚠ THE SWEEPING CASE SAYS SO. `all` takes every breakpoint out of every module and uses
		// neither module nor line — so the ordinary sentence rendered it as "taking the breakpoint
		// off '' line 0", which names an address nobody touched and hides the one thing worth
		// recording: that all of them are gone. The journal is read to find out what was DONE, and
		// a line that understates it is worse than no line (2026-09-04, read back from the audit).
		if (ArgAll().Flag(params))
			return ibMcpText("taking every breakpoint off, in every module");

		return ibString::Format(ArgRemove().Flag(params)
				? ibMcpText("taking the breakpoint off '%s' line %i")
				: ibMcpText("putting a breakpoint on '%s' line %i"),
			ibMcpNameOf(params, ArgModule().Name()),
			(int)(std::int32_t)ArgLine().Whole(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Put a breakpoint on a line of a module, or take one off - the line where the "
			"program stops, so its variables can be read (debug_evaluate) and stepped on from (debug_run: "
			"over, into, out to the caller). The line is the one the journal reported, counted the way "
			"the editor counts. With `condition` it stops only when that expression is true there - when "
			"a variable has a certain value, on the 500th iteration of a loop (`i = 500`), for one record "
			"(`Employee.Code = \"0042\"`). Set the breakpoints first, then ask for the application to be "
			"run - the stop arrives as a message. A module edited in the studio gets to the running "
			"application only after app_apply and a restart (app_run restart): until then a "
			"breakpoint on an edited line is refused, and says so. "
			"`all: true` with nothing else clears every breakpoint there is, which is the menu's "
			"Remove all breakpoints and the way to leave a base as you found it.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgModule(), ArgLine(), ArgCondition(), ArgRemove(), ArgAll() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (debugClient == nullptr) {
			refusal = ibMcpText("This process has no debugger client.");
			return false;
		}

		// ⭐ THE WHOLE SWEEP FIRST, because it takes neither of the arguments below and asking a
		// module for its id on the way to clearing every module would refuse for the wrong reason.
		if (ArgAll().Flag(params)) {

			debugClient->RemoveAllBreakpoint();

			result.AddField(ibT("done"), ibDataValue::Bool(true));
			result.SetValue(ibT("action"), ibString(ibMcpText("removed all")));
			result.SetValue(ibT("note"),
				ibMcpText("Every breakpoint is gone, in every module. Nothing will stop until one is set "
				  "again."));
			return true;
		}

		ibString moduleName;
		const ibString docPath = ModuleDocPath(params, moduleName, refusal);
		if (docPath.IsEmpty())
			return false;

		const std::int32_t line = (std::int32_t)ArgLine().Whole(params);
		if (line <= 0) {
			refusal = ibMcpText("A line number is 1 or more.");
			return false;
		}

		const bool remove = ArgRemove().Flag(params);
		const ibString condition = ArgCondition().Text(params).Strip(ibString::both);

		// ⭐ THE REASON IS ASKED FOR. Without the out-parameter the engine states it through the
		// window the session owns — right for a person at the studio, useless to a caller on a
		// socket, who then reads a bare "not accepted" and guesses (2026-09-02: the sentence went
		// to a modal box in front of Max, and this tool answered "the debugger did not accept it").
		ibString said;

		// 🛑 THE CLIENT COUNTS LINES FROM 0, as the editor's margin does (LineFromPosition); this tool is
		// told them from 1. It used to pass the number straight on, so every breakpoint set here landed on
		// the line BELOW the one named - and debug_state listed them from 0 (2026-09-11).
		const unsigned int editorLine = (unsigned int)(line - 1);

		const bool done = remove
			? debugClient->RemoveBreakpoint(docPath, editorLine)
			: debugClient->ToggleBreakpoint(docPath, editorLine, &said, condition);

		// WHAT HAPPENED, ALWAYS. A breakpoint that was refused and a breakpoint
		// that was set look identical from outside unless the answer says which.
		result.AddField(ibT("done"), ibDataValue::Bool(done));
		result.SetValue(ibT("module"), moduleName);
		result.AddField(ibT("line"), ibDataValue::Int((std::int64_t)line));
		result.SetValue(ibT("action"), ibString(remove ? ibT("removed") : ibT("set")));
		if (!remove && !condition.IsEmpty())
			result.SetValue(ibT("condition"), condition);

		if (!done)
			result.SetValue(ibT("note"), said.IsEmpty()
				? ibMcpText("The debugger did not accept it. There may be no line there, "
				  "or the module may not be known to a running application yet.")
				: said);

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolDebugBreakpoint);

//---------------------------------------------------------------------------
// debug_state
//---------------------------------------------------------------------------
class ibMcpToolDebugState : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("debug_state"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("looking at where the runtime is stopped");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Where the runtime is right now: whether an application is connected, whether "
			"it is stopped, and if it is - the module and line it stopped on, the whole call "
			"stack, every local variable with its value and type, and the expressions "
			"debug_evaluate {watch} keeps (`watches`). This is the first thing "
			"to ask after being told it stopped.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {  };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMcpDebugBridge* bridge = Bridge(refusal);
		if (bridge == nullptr)
			return false;

		const ibMcpDebugBridge::Stop stop = bridge->GetStop();

		result.AddField(ibT("connected"), ibDataValue::Bool(stop.m_connected));
		result.AddField(ibT("stopped"), ibDataValue::Bool(stop.m_stopped));

		if (!stop.m_message.IsEmpty())
			result.SetValue(ibT("message"), stop.m_message);

		// ⭐⭐ WHAT THE RUN SAID — its output buffer, emptied into this answer. The application's own
		// window has these lines and the studio deliberately does not: a person reading their
		// configurator does not want somebody else's run narrating into it. This is the other
		// reader's copy, and it is handed over on request rather than announced line by line, so
		// "posted 12 documents" never wakes anybody (Max, 2026-09-04).
		//
		// Taken WITH CLEARING: each read answers what happened since the last one, which is the
		// question actually being asked after doing something.
		std::vector<ibDataValue> said;
		for (const ibMcpDebugBridge::Printed& line : bridge->TakeOutput(/*clear*/ true)) {

			std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
			node->SetValue(ibT("text"), line.m_text);
			node->SetValue(ibT("level"), ibString(
				  line.m_level == MessageType_Error   ? ibT("error")
				: line.m_level == MessageType_Warning ? ibT("warning")
				                                      : ibT("info")));
			said.push_back(ibDataValue::Child(node));
		}

		if (!said.empty())
			result.AddField(ibT("output"), ibDataValue::Array(said));

		// ⭐⭐ WHAT IS SET TO STOP IT — reported whether or not anything is stopped right now, because
		// the question it answers ("why did it park HERE?") is asked when something already looks
		// wrong. A breakpoint outlives the run it was set for; the next one it catches belongs to
		// somebody else, and there is nothing on the surface to say so.
		//
		// 🛑 Measured on myself, 2026-09-04: a forgotten breakpoint on line 4 parked a run after its
		// first line, I read that as "only the first message arrives", and built a theory about a
		// lost channel out of it. Every fact needed to dismiss that was already in the debugger.
		if (debugClient != nullptr) {

			std::vector<ibDataValue> set;
			for (const auto& module : debugClient->GetBreakpoints()) {

				std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();

				// ⭐ THE ID IS A REFERENCE TO THE MODULE, not a number to look at. It is the module's
				// stable guid — what the debugger addresses code by — so it is resolved back into
				// the name a person reads, and the guid is kept beside it for anything that has to
				// address the module again.
				node->SetValue(ibT("module"), module.first);

				if (activeMetaData != nullptr && activeMetaData->IsOpen()) {
					// By its guid straight to the object — every package's tree answers a guid (metaData.h).
					const ibValueMetaObject* const object = activeMetaData->FindAnyObjectByFilter(ibGuid(module.first), true);
					if (object != nullptr && object->IsAllowed()) {

						// ⭐ THE WHOLE PATH, not the module's own name. Every document has an
						// `ObjectModule`, so the name alone identifies nothing and costs a
						// lookup to make sense of — which is exactly the errand this field
						// exists to save (Max, 2026-09-04: *"decode it right there, so you do
						// not spend time searching"*).
						ibString path = object->GetName();
						for (const ibValueMetaObject* owner = object->GetParent();
						     owner != nullptr; owner = owner->GetParent()) {

							const ibString step = owner->GetName();
							if (step.IsEmpty())
								break;               // the application root names nothing useful
							path = step + ibT(".") + path;
						}

						node->SetValue(ibT("name"), path);
						node->SetValue(ibT("id"), object->GetAppMetaId());
					}
				}

				// From 1, as the editor shows them and as debug_breakpoint takes them (the client keeps them from 0).
				std::vector<ibDataValue> lines, conditions;
				for (const auto& line : module.second) {
					lines.push_back(ibDataValue::Int((std::int64_t)line.first + 1));
					if (!line.second.IsEmpty()) {
						std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
						entry->AddField(ibT("line"), ibDataValue::Int((std::int64_t)line.first + 1));
						entry->SetValue(ibT("condition"), line.second);
						conditions.push_back(ibDataValue::Child(entry));
					}
				}

				node->AddField(ibT("lines"), ibDataValue::Array(lines));
				if (!conditions.empty())
					node->AddField(ibT("conditions"), ibDataValue::Array(conditions));
				set.push_back(ibDataValue::Child(node));
			}

			if (!set.empty()) {
				result.AddField(ibT("breakpoints"), ibDataValue::Array(set));
				result.SetValue(ibT("breakpointsNote"),
					ibMcpText("These stop the run wherever it reaches them, including runs set going "
					  "for something else entirely. debug_breakpoint with all + remove clears them."));
			}
		}

		if (!stop.m_stopped) {
			// NOT AN ERROR. A running application is an ordinary state, and the
			// answer to "where is it" is "it has not stopped".
			result.SetValue(ibT("note"), stop.m_connected
				? ibMcpText("An application is connected but running. Set a breakpoint and ask for it "
				    "to reach that code.")
				: ibMcpText("No application is connected. Ask for it to be started with debugging on."));
			return true;
		}

		result.SetValue(ibT("module"),
			stop.m_where.IsEmpty() ? stop.m_module : stop.m_where);
		result.AddField(ibT("line"), ibDataValue::Int((std::int64_t)stop.m_line));

		std::vector<ibDataValue> frames;
		for (const ibMcpDebugBridge::Frame& frame : stop.m_stack) {
			std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
			node->SetValue(ibT("module"), frame.m_module);
			node->AddField(ibT("line"), ibDataValue::Int((std::int64_t)frame.m_line));
			frames.push_back(ibDataValue::Child(node));
		}
		result.AddField(ibT("stack"), ibDataValue::Array(frames));

		std::vector<ibDataValue> locals;
		for (const ibMcpDebugBridge::Local& local : stop.m_locals)
			locals.push_back(MemberEntry(local));
		result.AddField(ibT("locals"), ibDataValue::Array(locals));

		// ⭐ THE WATCHES (debug_evaluate {watch}) as this stop worked them out — the watch window's rows, each a value of
		// its own: one that cannot be worked out here says why.
		if (!stop.m_watches.empty()) {
			std::vector<ibDataValue> watches;
			for (const ibMcpDebugBridge::Local& watch : stop.m_watches)
				watches.push_back(MemberEntry(watch));
			result.AddField(ibT("watches"), ibDataValue::Array(watches));
		}

		// The stack and the locals arrive as their own messages just behind the
		// stop. Empty here usually means "ask again in a moment", not "there are
		// none", and saying so costs one line.
		if (frames.empty() && locals.empty())
			result.SetValue(ibT("note"),
				ibMcpText("Stopped, but the stack and locals have not arrived yet. Ask again."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolDebugState);

//---------------------------------------------------------------------------
// debug_evaluate
//---------------------------------------------------------------------------
class ibMcpToolDebugEvaluate : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("debug_evaluate"); }

	// 🛑 NOT AS THE SESSION'S TASK — see ibMcpTool::IsSessionTask. This asks the runtime and WAITS,
	// and the answer comes back through the session's queue: run there and the wait blocks the
	// task that delivers it. Nothing in this verb touches a window; it talks to a socket and
	// a condition variable, both of which are indifferent to where they are called from.
	bool IsSessionTask() const override { return false; }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("working out '%s' in the stopped runtime"),
			ArgExpression().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Work out an expression IN THE STOPPED RUNTIME - anything the code at that "
			"line could have written, in the same scope. Pass members:true to get what the "
			"value is MADE OF rather than what it prints as, which is the only useful answer "
			"for a reference, a record set or a collection. Pass watch:true to keep it "
			"watched - worked out again at every stop, as the watch window's rows are, and "
			"answered in debug_state's `watches`; watch:false lets it go.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgExpression(), ArgMembers(), ArgWatch() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMcpDebugBridge* bridge = Bridge(refusal);
		if (bridge == nullptr)
			return false;

		const ibString expression = ArgExpression().Text(params);
		if (expression.IsEmpty()) {
			refusal = ibMcpText("Nothing to work out - pass an expression.");
			return false;
		}

		result.SetValue(ibT("expression"), expression);

		// ⭐ A WATCH, kept or let go as a row of the watch window — no stop needed: one added while the runtime runs is
		// worked out at the next stop, and every stop after it answers it in debug_state's `watches`.
		if (ArgWatch().Given(params)) {
			if (!ArgWatch().Flag(params)) {
				bridge->RemoveExpression(expression);
				result.AddField(ibT("watched"), ibDataValue::Bool(false));
				return true;
			}
			bridge->AddExpression(expression);
			result.AddField(ibT("watched"), ibDataValue::Bool(true));
			if (!bridge->GetStop().m_stopped) {
				result.SetValue(ibT("note"),
					ibMcpText("Watched. Nothing is stopped now: debug_state answers it in `watches` at the next stop."));
				return true;
			}
		}

		if (!bridge->GetStop().m_stopped) {
			refusal = ibMcpText("The runtime is not stopped. An expression can only be worked out at "
				"a stop, because that is where the variables in it exist.");
			return false;
		}

		if (ArgMembers().Flag(params)) {

			std::vector<ibMcpDebugBridge::Local> members;
			if (!bridge->Unfold(expression, members)) {
				// A TIMEOUT OR A VALUE WITH NO PARTS, and the caller can tell which by looking:
				// this used to be a flat "not supported" because the watch channel identified a
				// request by a pointer into the asking window's own row and nothing without a
				// window could use it. The question now carries who asked, so it can.
				refusal = ibString::Format(
					ibMcpText("'%s' did not answer with its parts. It may have none - debug_state says "
					  "which locals do - or the runtime did not answer in time."), expression);
				return false;
			}

			std::vector<ibDataValue> out;
			for (const ibMcpDebugBridge::Local& member : members)
				out.push_back(MemberEntry(member));

			result.AddField(ibT("members"), ibDataValue::Array(out));

			// A value with no parts is an answer; silence is not.
			if (out.empty())
				result.SetValue(ibT("note"),
					ibMcpText("That value has no parts to show. Ask without members for its printed form."));

			return true;
		}

		ibString answer;
		if (!bridge->Evaluate(expression, answer)) {
			refusal = ibMcpNoAnswer(ibMcpText("The runtime did not answer in time."));
			return false;
		}

		result.SetValue(ibT("value"), answer);
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolDebugEvaluate);

//---------------------------------------------------------------------------
// debug_run
//---------------------------------------------------------------------------
class ibMcpToolDebugRun : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("debug_run"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		const ibString action = ArgAction().Text(params).Lower();
		if (action == ibT("over"))  return ibMcpText("stepping over a line");
		if (action == ibT("into"))  return ibMcpText("stepping into a call");
		if (action == ibT("out"))   return ibMcpText("stepping out to the caller");
		if (action == ibT("pause")) return ibMcpText("pausing the runtime");
		return ibMcpText("letting the runtime carry on");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Let the stopped runtime carry on: continue to the next breakpoint, step over "
			"the current line, step into the call on it, step out of the current procedure to "
			"the caller (from the outermost one it continues), or pause a running one. After "
			"continuing or stepping, ask debug_state again - the next stop arrives as a "
			"message.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgAction() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMcpDebugBridge* bridge = Bridge(refusal);
		if (bridge == nullptr)
			return false;

		const ibString action = ArgAction().Text(params).Lower();
		const bool stopped = bridge->GetStop().m_stopped;

		if (action == ibT("pause")) {
			debugClient->Pause();
			result.SetValue(ibT("action"), ibString(ibT("pause")));
			return true;
		}

		if (!stopped) {
			refusal = ibMcpText("The runtime is not stopped, so there is nothing to carry on from.");
			return false;
		}

		if (action == ibT("continue"))   debugClient->Continue();
		else if (action == ibT("over"))  debugClient->StepOver();
		else if (action == ibT("into"))  debugClient->StepInto();
		else if (action == ibT("out"))   debugClient->StepOut();
		else {
			// An unknown word must not fall through to a default action - a
			// misspelling would then silently do something else.
			refusal = ibMcpText("Unknown action. Use continue, over, into, out or pause.");
			return false;
		}

		// The stop we were on is over the moment the runtime is told to move, and
		// the stack that belonged to it must not read as current.
		bridge->Running();

		result.SetValue(ibT("action"), action);
		result.SetValue(ibT("note"),
			ibMcpText("The runtime is going. Ask debug_state after the next stop is announced."));
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolDebugRun);

//---------------------------------------------------------------------------
// debug_sessions
//---------------------------------------------------------------------------
//
// ⭐ WHAT THE DEBUG DIALOG SHOWS, ASKED INSTEAD OF LOOKED AT. The studio already keeps a live
// list of every runtime it can see - the scanner builds it, ibDialogDebugItem paints it, and
// picking a row calls AttachConnection. Both halves existed; neither had a door.
//
// ⭐ AND THE TYPE IS THE ANSWER, not decoration. A connection is a SCANNER (seen, not attached), a
// WAITER (a runtime holding still until somebody attaches) or a DEBUGGER (attached, stopping on
// breakpoints). Which one it is decides what to do next, so it is reported as a word rather than
// left to be inferred from whether commands work.
//
//---------------------------------------------------------------------------

namespace {

// The word for what a connection currently IS. The enum spells the mechanism; a caller acts on
// the state.
ibString ConnectionWord(ConnectionType type)
{
	switch (type) {
	case ConnectionType_Debugger: return ibT("attached");
	case ConnectionType_Waiter:   return ibT("waiting");
	case ConnectionType_Scanner:  return ibT("seen");
	default:                      return ibT("unknown");
	}
}

} // namespace

class ibMcpToolDebugSessions : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("debug_sessions"); }

	ibString GetActivity(const ibDataNode& /*params*/) const override
	{
		return ibMcpText("looking at what can be debugged");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Every runtime this studio can see, and whether the debugger is attached to it. "
			"A session is 'seen' (found by the scanner), 'waiting' (started with the debugger and "
			"holding still until something attaches) or 'attached' (breakpoints are live). Ask "
			"this before debug_breakpoint: a breakpoint set with nothing attached is set and never "
			"reached, which looks exactly like code that does not run.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {  };
		return s_arguments;
	}

	bool Call(const ibDataNode& /*params*/, ibDataNode& result, ibString& refusal) const override
	{
		if (debugClient == nullptr) {
			refusal = ibMcpText("There is no debugger in this process.");
			return false;
		}

		std::vector<ibDataValue> sessions;
		int attached = 0;

		// ⚠ `auto`, NOT THE TYPE'S NAME. ForEachConnection is public and shows each connection, but
		// the connection class itself is private to ibDebuggerClient - so the name cannot be
		// written here even though the objects can be read. Deducing the type asks nothing of the
		// name, and the alternative was widening a debugger header for a spelling.
		//
		// 🛑 A SESSION IS A RUNTIME THAT ANSWERED, as this application's (ibMcpDebugBridge::GetStop): a scanner's
		// socket dialling a port nobody listens on was listed as one, "seen", with nothing behind it.
		//
		// ⭐ AND THE PORTS ARE LOOKED AT AGAIN FIRST, as the studio's Debug items window does at each refresh
		// (clientDebugger.cpp, Connections). Only app_run started a scan, so a runtime started with the debugger any
		// other way - the launcher, `--debug` by hand - was never found, and this answered "nothing is running" while it
		// waited for a debugger (2026-12-17). A port found now answers by the next ask.
		debugClient->SearchServer();
		debugClient->ForEachConnection([&sessions, &attached](const auto& connection) {

			if (!connection.IsVerifiedConnection())
				return;

			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();

			entry->SetValue(ibT("host"), connection.GetHostName());
			entry->AddField(ibT("port"), ibDataValue::Int((std::int64_t)connection.GetPort()));
			entry->SetValue(ibT("state"), ConnectionWord(connection.GetConnectionType()));

			// WHOSE RUN THIS IS. On one machine it is noise; the moment two developers debug the
			// same base it is the only thing telling their runtimes apart.
			entry->SetValue(ibT("computer"), connection.GetComputerName());
			entry->SetValue(ibT("user"), connection.GetUserName());

			if (connection.GetConnectionType() == ConnectionType_Debugger)
				attached++;

			sessions.push_back(ibDataValue::Child(entry));
		});

		result.AddField(ibT("count"), ibDataValue::Int((std::int64_t)sessions.size()));
		result.AddField(ibT("attached"), ibDataValue::Int((std::int64_t)attached));
		result.AddField(ibT("sessions"), ibDataValue::Array(sessions));

		if (sessions.empty())
			result.SetValue(ibT("note"),
				ibMcpText("Nothing has answered yet. app_run with debug: true starts one; one already started with "
				  "the debugger is being looked for now - ask again in a moment, then debug_attach."));
		else if (attached == 0)
			result.SetValue(ibT("note"),
				ibMcpText("Nothing is attached yet, so breakpoints will not be reached. debug_attach "
				  "takes one of these."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolDebugSessions);

//---------------------------------------------------------------------------
// debug_attach
//---------------------------------------------------------------------------

class ibMcpToolDebugAttach : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("debug_attach"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ArgDetach().Flag(params)
			? ibMcpText("letting a runtime go")
			: ibMcpText("attaching the debugger to a runtime");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Attach the debugger to a running application, or let one go - the same thing as "
			"picking a row in the studio's debug dialog. With no host and port it attaches to "
			"everything that is ready, which is what you want after app_run started exactly one. "
			"Breakpoints only stop a runtime the debugger is attached to.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgHost(), ArgPort(), ArgDetach(), ArgStop() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (debugClient == nullptr) {
			refusal = ibMcpText("There is no debugger in this process.");
			return false;
		}

		const ibString host = ArgHost().Text(params);
		const bool stop = ArgStop().Flag(params);

		// ⭐ STOPPING IS A DETACH THAT ALSO KILLS — one flag downstream, so `stop` cannot be asked
		// for while the connection is somehow left attached.
		const bool detach = stop || ArgDetach().Flag(params);

		auto portGiven = params.FindField(ArgPort().Name());

		// ⚠ HALF AN ADDRESS IS NOT AN ADDRESS. A host with no port would silently match nothing,
		// and the tool would report success over having done exactly nothing.
		if (!host.IsEmpty() && (!portGiven || portGiven->Kind() != ibDataKind::Number)) {
			refusal = ibMcpText("A host needs its port too - debug_sessions reports both. Omit both to "
				"take every ready runtime.");
			return false;
		}

		if (host.IsEmpty()) {

			if (detach) {
				refusal = stop
					? ibMcpText("Say which one to end - host and port, as debug_sessions reports them. "
						"Ending every runtime at once is not something to do by omission.")
					: ibMcpText("Say which one to let go - host and port, as debug_sessions reports "
						"them. Detaching everything at once is not something to do by omission.");
				return false;
			}

			// ⭐ THE ONE THE PLATFORM ALREADY HAS for the spawn-then-attach flow. Not a loop
			// written here: `AttachAllVerified` is what the web debug path uses, and two roads to
			// the same act would drift.
			debugClient->AttachAllVerified();

			result.AddField(ibT("attached"), ibDataValue::Bool(true));
			result.SetValue(ibT("note"),
				ibMcpText("Every ready runtime was taken. debug_sessions says which are now attached - "
				  "one that was not verified yet is simply not among them, and appears once it "
				  "is."));
			return true;
		}

		const unsigned short port = (unsigned short)portGiven->AsInt();

		if (detach)
			debugClient->DetachConnection(host, port, stop);
		else
			debugClient->AttachConnection(host, port);

		result.SetValue(ibT("host"), host);
		result.AddField(ibT("port"), ibDataValue::Int((std::int64_t)port));
		result.AddField(ibT("attached"), ibDataValue::Bool(!detach));

		if (stop)
			result.AddField(ibT("stopped"), ibDataValue::Bool(true));

		// ⚠ ASKED FOR, NOT CONFIRMED. Both of those calls find the connection by address and say
		// nothing when there is none, so this reports the REQUEST and points at the reading that
		// settles it. Claiming a state the call never returned would be the writer without a
		// reader all over again.
		result.SetValue(ibT("note"),
			ibMcpText("Asked. debug_sessions says whether it took - a runtime that had gone, or was not "
			  "verified yet, is not attached and does not say so here."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolDebugAttach);

//---------------------------------------------------------------------------
// debug_sandbox
//---------------------------------------------------------------------------
//
// ⭐⭐ THE DOOR THAT WAS MISSING, AND IT IS NOT "RUN A SCRIPT". Everything built here today was
// built blind: a report can be composed, saved and applied without one number ever being seen,
// because reading data means a running application and writing test data means changing somebody's
// base. Both halves of that are the same missing thing — a place where code may run AND change
// nothing (Max, 2026-09-02: *"an isolated environment; you write test data, take the measurement,
// and it rolls back automatically"*).
//
// ⭐ AND IT RUNS INSIDE THE PERSON'S OWN SESSION, which is the point rather than a compromise. The
// situation to investigate — *"my total does not add up"* — exists in THEIR data, under THEIR
// rights, with THEIR forms open. A copy that behaves nearly the same is what makes a bug
// irreproducible. The rollback is what makes it acceptable to go in there at all: the person is
// insured by the transaction, and told, in their own window, that code is running.
//
// ⛔ AND THERE IS NO STEPPING INSIDE IT, deliberately. A breakpoint in sandbox code would mean a
// second debug loop nested in the parked one — the runtime stopped twice, one channel serving both
// — which is a great deal of machinery for a case where the code is the CALLER'S OWN and can be
// instrumented as freely as they like: `Message` between the lines says more than a step would, and
// it says it to the person watching as well (Max, 2026-09-02, weighing exactly this: *"debugging
// inside debugging… or you can just fill it with messages, and that is that"*).
//
// ⭐⭐ AND THE STOP IS THE INTERLOCK, NOT A LIMITATION. Code needs a session and a frame to run in,
// and both exist at a breakpoint — but the reason to insist on it is the other one: while the
// runtime is parked the PERSON cannot be changing the same data from the other side (Max,
// 2026-09-02: *"you probably have to be in the loop, so the user does not start changing something
// in parallel with you — the loop is the insurance"*). A sandbox running against a base somebody
// is actively typing into measures a moving target and rolls back over their work's shoulder.
class ibMcpToolDebugSandbox : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("debug_sandbox"); }

	// 🛑 NOT AS THE SESSION'S TASK — the same reason debug_evaluate is not: this WAITS for an answer
	// that arrives through the session's queue, and waiting in that queue is a deadlock rather
	// than a slow call.
	bool IsSessionTask() const override { return false; }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("running code in a sandbox - everything it writes is rolled back");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("RUN CODE IN THE STOPPED RUNTIME AND UNDO IT. Whole statements, not an "
			"expression: build a query and set its parameters, walk what it returns, create a "
			"document, post it, read a register back, work out why a total is wrong.\n"
			"NOTE - IT NEEDS A STOP, AND THE STOP IS WHAT IT BUYS: the person's own frame, their locals, "
			"their session - and their session WAITING on you. Wanting to run code without any of "
			"that is `code_run`: it takes a session of its own, keeps nobody waiting, can COMMIT, "
			"and therefore has no frame to look at. Choose by whether anybody may be made to wait; "
			"you cannot have both.\n"
			"The query "
			"language and the global functions are written up in syntax_search and syntax_get, and "
			"the way a query is put together is a pattern of its own (pattern_read 'query-craft'). "
			"HOW TO GET SOMETHING BACK: a block returns no value of its own, so PRINT what you want "
			"- `Message(x)` for a line, `Message(JSONString(x))` for the whole structure of a "
			"selection, a record set or an array. Everything printed comes back in `printed`, and "
			"the person watching sees the same lines as they happen. "
			"SAY WHAT YOU ARE MEASURING, before and as you go: chat_say for what you are about to "
			"try and why, Message() inside the code for the figures as they come out. The person "
			"is watching their own application while somebody else's code runs in it, and a "
			"silent assistant is indistinguishable from a malfunction. "
			"It runs in the person's own session - their data, their rights, their open "
			"forms - INSIDE A TRANSACTION THAT IS ALWAYS ROLLED BACK, so nothing it writes "
			"survives, and code that commits on purpose is undone with the rest. The person at "
			"the application is told that code is running. Use `Result = ...` or return a value "
			"as the last statement to get something back. Needs the runtime stopped at a "
			"breakpoint: debug_state says whether it is.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgText() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMcpDebugBridge* bridge = Bridge(refusal);
		if (bridge == nullptr)
			return false;

		const ibString code = ArgText().Text(params);
		if (code.IsEmpty()) {
			refusal = ibMcpText("Nothing to run - pass the code.");
			return false;
		}

		if (!bridge->GetStop().m_stopped) {
			// ⭐⭐ AND THE WAY IN IS A CONVERSATION, not a sequence of calls. The person starts the
			// debugger knowing why - *"I need to check how this total is worked out; run it with
			// the debugger and I will stop where it is computed"* - and what follows happens in
			// their session with their consent (Max, 2026-09-02). So the refusal says the whole
			// road, including the part that is not a tool call.
			refusal = ibMcpText("The runtime is not stopped, and code can only run at a stop - that is "
				"where the session and the frame it runs in exist, and while it is parked the "
				"person cannot be changing the same data from the other side. Ask them to run the "
				"application with the debugger and say what you need to check; put a breakpoint "
				"where the figure is worked out (debug_breakpoint), have them reach it, and try "
				"again when debug_state says it is stopped.");
			return false;
		}

		bool ran = false;
		ibString answer, json;
		std::vector<ibString> printed;
		long long microseconds = 0;

		if (!bridge->Sandbox(code, ran, answer, json, printed, microseconds)) {
			refusal = ibMcpNoAnswer(ibMcpText("The runtime did not answer in time. Whatever the code did "
				"was still rolled back - the transaction is on the far end and does not depend on this "
				"answer arriving."));
			return false;
		}

		result.AddField(ibT("ran"), ibDataValue::Bool(ran));

		// ⭐⭐ HOW LONG IT TOOK — measured in the process that ran it, not around this call, which
		// would time the socket and the wait as well. This is the platform's only stopwatch: the
		// language's clock is a BUSINESS clock, a date to the second, because that is what the
		// accounting it exists for needs — so code cannot time itself, and a measurement used to
		// mean running the same thing ten times from outside and dividing.
		//
		// Microseconds, because single queries and single postings are the things worth timing and
		// milliseconds report most of them as 0 or 1.
		result.AddField(ibT("microseconds"), ibDataValue::Int((std::int64_t)microseconds));

		if (!answer.IsEmpty())
			result.SetValue(ibT("answer"), answer);

		// ⭐⭐ THE RESULT AS A VALUE, beside the way it prints. `answer` is what a person would read;
		// this is what it is MADE OF — a selection's columns, a structure's fields — written by the
		// language's own JSONString. Both, because they answer different questions and the
		// printed form is the one that fits in a sentence.
		//
		// Absent when the value cannot travel, which is not a failure of the run: plenty of live
		// objects are not transferable by design, and `ran` already said what happened.
		if (!json.IsEmpty())
			result.SetValue(ibT("value"), json);

		// ⭐⭐ WHAT THE CODE PRINTED, WHICH IS HOW A BLOCK HANDS ANYTHING BACK. A block yields no
		// value by construction — the compiler puts no return in one — so `Message` is the way out,
		// and `Message(JSONString(x))` carries a whole structure through it. Collected here as
		// they arrived rather than read from the journal afterwards, where they would be mixed with
		// everything else the runtime said.
		if (!printed.empty()) {

			std::vector<ibDataValue> lines;
			for (const ibString& line : printed)
				lines.push_back(ibDataValue::String(line));

			result.AddField(ibT("printed"), ibDataValue::Array(lines));
		}

		// (⛔ THE FRAME'S LOCALS ARE NOT REPEATED HERE. They arrive with the stop and debug_state
		//  answers them at any time, and the sandbox's OWN variables never land in that frame — so
		//  a snapshot after the run would restate what the caller already has and still not show
		//  what it wants (Max, 2026-09-02). What the code computed and wants seen, it prints.)

		// ⭐ SAID ON EVERY ANSWER, not only the first. A caller that forgets this ran in a sandbox
		// reads an empty register back as a defect in the code it just tested - the write DID
		// happen, and then it was undone, which is the one thing that makes the reading different
		// from every other reading in this server.
		result.SetValue(ibT("rolledBack"),
			ibMcpText("Everything this wrote has been undone. Read anything you need INSIDE the same "
			  "code - a second call starts from the base as it was."));

		if (!ran)
			result.SetValue(ibT("note"),
				ibMcpText("The code did not run to the end - `answer` carries what the platform said "
				  "about it. `printed` has anything it printed before it stopped."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolDebugSandbox);
