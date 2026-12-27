////////////////////////////////////////////////////////////////////////////
//	Description : the assistant as a client of the protocol
////////////////////////////////////////////////////////////////////////////
//
// ⭐ THE PROTOCOL A RENDERER SPEAKS, SPOKEN THROUGH MCP — the same calls a browser or the wx renderer makes
// (ibClientHost::Call), made in memory as a client in the same process makes them: the method and its parameters
// as they are, no envelope. No side door into a form or a frame: what the assistant sees is exactly what a client
// is answered, so it reads the protocol the way a client will, and what it cannot do through it a client cannot
// do either.
//
// ⭐ …AND THE PERSON'S OWN WINDOW, READ THE SAME WAY (client_frame): the running application answers over the debugger
// with the frame its person was last sent. client_call is a window of the assistant's, to work in; client_frame is
// theirs, to look at — the hardest reports are the ones a person cannot phrase ("the list displays wrongly"). It was a
// picture first (screen_capture), and the desktop program that drew it is gone: every client draws from this frame.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"

#include "backend/appData.h"
#include "backend/rpc/rpcMessage.h"   // ibRpcNameTypes — a frame as a client is sent it

#include "frmserver/client/clientHost.h"
#include "frmserver/client/clientOutline.h"
#include "frmserver/mcp/mcpDebugBridge.h"

namespace {
using ibArg = ibMcpTool::ibMcpArgument;

const ibArg& ArgDetail()
{
	static const ibArg a(ibT("detail"), ibArg::Kind::Text,
		ibMcpText("How much of a frame to answer. outline (the default) - `window`: the screen read as lines, a control "
			"each - its type, its id (what an event names it by), its name, \"caption\" = what it shows, [hidden] [off] "
			"[read-only]; a table's columns and rows, a sheet's text, the commands with their ids. whole - the frame itself, "
			"as a client draws from it, every property of every control: a document's form is fifty kilobytes, a start page "
			"two hundred."),
		false, { ibT("outline"), ibT("whole") });
	return a;
}

// The outline is what is asked for - and what a frame alone has: a fetch's answer, a patch, goes as it is.
bool IsOutline(const ibDataNode& params, const ibDataNode& frame)
{
	return !ArgDetail().Text(params).IsSameAs(ibT("whole")) && frame.FindChild(ibProtocol::ibFrame::View);
}

// The frame a tool answers with made its outline, `packet` - the frame as a client is sent it, its types named.
void WriteOutline(const ibDataNode& packet, ibDataNode& frame, const ibClientFrameFetcher& fetcher = ibClientFrameFetcher())
{
	const ibString window = ibClientFrameOutline(packet, fetcher);
	for (const char* told : { ibProtocol::ibFrame::Title, ibProtocol::ibFrame::Status, ibProtocol::ibFrame::Tabs,
			ibProtocol::ibFrame::ActiveTab, ibProtocol::ibFrame::Messages, ibProtocol::ibFrame::Request, ibProtocol::ibFrame::View,
			ibProtocol::ibFrame::Menu, ibProtocol::ibFrame::Schemas, ibProtocol::ibFrame::Templates })
		frame.RemoveField(told);
	frame.SetValue(ibT("window"), window);
}
const ibArg& ArgMethod() { static const ibArg a(ibT("method"), ibArg::Kind::Text, ibMcpText("The protocol's method: connect, login, logout, frame, schema, execute, event, respond, fetch, activate, close, upload, download, open, command."), true); return a; }
const ibArg& ArgParams() { static const ibArg a(ibT("params"), ibArg::Kind::Node, ibMcpText("Its parameters, as the method takes them: {} for connect, {\"Client\":\"...\",\"User\":\"...\",\"Password\":\"...\"} for login, {\"Client\":\"...\"} for frame, ..."), false); return a; }
} // namespace

class ibMcpToolClientCall : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("client_call"); }

	// It waits for a client's session, so it does not run as a task of that session: see ibMcpTool::IsSessionTask.
	bool IsSessionTask() const override { return false; }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("working as a client of the base");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Open a form and work in it AS THE USER does - see its fields, tables and buttons, type, press, click, "
			"read what it shows - in a window of your own. (The window the person is looking at is client_frame.)\n"
			"START HERE, four calls: {method: \"connect\"} -> Client; {method: \"login\", params: {Client, User, Password}} - "
			"both empty in a base with no accounts -> the start page; {method: \"execute\", params: {Client, Command: a metadata "
			"id, Type: 151}} -> its list, Type 150 -> a new one's form; {method: \"event\", params: {Client, Control: an id from "
			"`window`, Event: \"Press\"}} -> a button pressed; Event: \"Change\", Args: {Text} -> typed into a field. Each answers "
			"with `window` - the screen as it is after it - and `todo`, what the controls on it take: read that rather than "
			"the list below. This runs in the application as the base holds it: app_apply first. DONE WITH IT, {method: "
			"\"logout\", params: {Client}}: a client left open holds the base, and app_apply is refused while it does.\n"
			"It is the protocol a browser or the desktop renderer speaks, "
			"one call at a time: method and params; the answer is the method's result, a refusal is an error. "
			"Any call may name the frame it holds (Since: its Frame) and, with detail: \"whole\", is answered with the Patch from it - "
			"what changed, a few hundred bytes. "
			"Methods: connect {Mode: 1 runtime (default), 2 studio} -> Client (the id every other call names), its "
			"session made and nobody in it yet, and Users (the names the login window offers); login {Client, User, "
			"Password} -> the frame: the person let into that client, once - refused, the client is gone, connect again; "
			"logout {Client}; frame {Client}; schema {Client, "
			"Schema: one the frame's Schemas lists - 1 All functions: Groups of the objects this person may open, each "
			"item by its Item; 2 Active users: Sessions and Locks} -> what it shows; schema {Client, Schema, Command, "
			"Args} -> the schema does it, the answer is the frame: All functions' Command 1 Open {Item, Type} opens the "
			"item as the navigation does (Type as execute's); execute {Client, Command: the metadata id of a "
			"catalog, document, report, data tool, shared form or command, Type: 100 what the navigation panel "
			"opens - a catalog's or document's list, a report's or data tool's form, the shared form, the "
			"command's code; 150 Create - a new object's form; 151 List; 152 Select}; "
			"event {Client, Control: a control id from the frame, Event, Args, Form: the Key of the form the control "
			"is in, when it is a start page's cell}; respond {Client, Id: the pending "
			"Request's id, Response}; fetch {Client, Control, Request, Form} - a table's rows {Direction 0/1/-1, Anchor, "
			"Count, Parent} - in a table's Hierarchical view (its ViewMode 1, the default) the level read LAST is the "
			"folder the client stands in, and Add creates the row there; in a Tree view (0) a row goes by the current "
			"row, whichever level was read - or with Direction 2 the folders the Anchor row lies in, from the top, or 3 "
			"the rows handed out so far, nothing read and nothing moved - or a "
			"spreadsheet's rows {Anchor: the first, from 0, Count; none: the whole sheet} -> Sheet, Rows (as many as the "
			"sheet has), Version, ReadOnly; activate / close {Client, Tab}; "
			"upload {Client, Name, Data: the part's bytes written \"base64:<...>\", at most 1 MB} -> File (the id of a "
			"new temporary file of the client), then upload {Client, File, Data} for each next part; download {Client, "
			"File, Part} -> Name, Part, Parts, Data (\"base64:<...>\"); open {Client, File} -> the frame, the file opened as a document of the template its name matches "
			"(the frame's Templates: Title, Mask). A client's files go when its session does. command {Client, Command} "
			"-> the frame: a command of the frame's Menu (1 Undo, 2 Redo, 3 Save, 4 Close) done on the active tab's "
			"document; one not Enabled is refused. The Menu is a tree of items: Separator; Command with Title, "
			"Shortcut (Ctrl/Alt/Shift+key) and Enabled - do it with command; Schema with Title - ask for it with "
			"schema; or a Title with items of its own. "
			"Events, by the word or by the number: 1 Focus, 2 Command {Id[, Member]}, 3 Press [Member], 4 Input, 5 Change {Text}, "
			"6 Select, 7 Open, 8 Clear, 9 Toggle {Checked}, 10 Page {Page}, 11 Move {Position}, 12 Row {Row}, "
			"13 Sort {Column}, 14 Cell {Row, Col}, 15 Resize {Column, Width}, 16 Action {Id} - one of the control's OWN "
			"commands, as its context menu offers them (a table's State.ContextMenu: output list, settings...; an entry of "
			"Kind 2 is a group, its commands its children - Search: Find by the current cell, Advanced search asking "
			"Request Kind 20 Search {Fields: the columns as a list settings window's fields, each with its Value in the current "
				"row, References, Column, How} "
			"-> respond {Column, How: 1 from the start, 2 anywhere, 3 exact, 4 by value; Value: the text, or by value the "
			"value {t, v}}, a value of the server's choosing chosen on the way as a list settings window's (respond {Act 2, "
			"Type, Value, Choice} -> asked again with Chosen), Cancel search; "
			"send 12 Row {Row, Column} first for the cell it acts on); "
			"2 Command is the form's command bar, so a table's own command sent as 2 does nothing; 17 Search {Text} - "
			"typed into the search field at the end of a command bar (its State.CommandBar.Search): the table reads its rows "
			"anew narrowed to it - a field holding the text; a number as a whole (40.000), a column of numbers equal to it; a date "
			"as a date reads (01.01.2025 08:00:00, or its day 01.01.2025), a column of dates at it; a column of references holding "
			"one typing the text into a field finds (its presentation too) - "
			"the frame carrying the new Version without Rows - fetch them; a list form's bar carries its "
			"table's field, so send it to the form; 18 Find {Text, Down, MatchCase, WholeWord} on a table - Edit, Find: the "
			"next cell it shows holding the text - the rest of the current row first, then the rows after it - becomes the "
			"current one (State.CurrentRow, State.CurrentColumn), nothing narrowed; none - a "
			"box says so (Request Kind 1 Message). "
			"A table's cell is a field on a row: "
			"4/5/6/7/8 on a table name the cell {Row, Column[, Text]}; 7 Open with Row alone activates the row "
			"(double-click); 12 Row may carry Column; 11 Move on a table is {Column, Holder, Position}. A table's "
			"State.Edit {Row, Column} is the cell whose editor is open. Every answer but fetch's, a schema's tree, upload's and download's carries the frame: Title, Status, "
			"Schemas, Templates, Menu, "
			"Tabs (a Locked one - the start page - is first and cannot be closed), "
			"Messages, Request (when the person is asked something - Kind 1 Message -> respond {Button: 2 Yes, 8 No, "
			"4 OK, 16 Cancel}, 2 Choice "
			"-> respond {Id}, 3 Help), View (the active tab: a form - its Key and its controls as saved, each with a "
			"State of what it shows now; or the start page - Columns of cells, each with Title, Icon, Height and its "
			"form's View). While a Request is pending only respond is accepted.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgMethod(), ArgParams(), ArgDetail() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibClientHost* const host = appData != nullptr ? ibClientHost::Find(appData) : nullptr;
		if (host == nullptr) {
			refusal = ibMcpText("This process serves no clients of this base - the client protocol is served by the application server.");
			return false;
		}
		// A client in this same process: the call goes to the host as it is, no envelope, and its answer is the result.
		// A refusal says why by its number, as the wire does in the error's code.
		const auto given = params.FindChild(ArgParams().Name());
		ibDataNode call = given ? *given : ibDataNode();

		// …but an event named by its word, as `todo` names it: the wire's is a number.
		const ibDataValue event = call.GetProperty(ibProtocol::ibEvent::Event);
		if (event.Kind() == ibDataKind::String) {
			const auto kind = static_cast<std::int32_t>(ibProtocol::ibEvent::KindFromName(event.AsString().ToUtf8().c_str()));
			if (kind == 0) {
				refusal = ibString::Format(ibMcpText("There is no event '%s'. `todo`, in the answer that showed the window, names the "
					"ones its controls take."), event.AsString());
				return false;
			}
			call.SetField(ibProtocol::ibEvent::Event, ibDataValue::Int(kind));
		}

		ibProtocol::ibRefusal why = ibProtocol::ibRefusal::None;
		ibString error;
		if (host->Call(ibProtocol::MethodFromName(ArgMethod().Text(params).ToUtf8().c_str()), call, result, why, error)) {
			if (IsOutline(params, result)) {
				ibDataNode packet = result;
				ibRpcNameTypes(packet);
				// …with what a client reads apart to draw it: a list's rows, a report's sheet.
				const ibString client = call.GetValue<ibString>(ibProtocol::ibLogin::Client);
				WriteOutline(packet, result, [host, &client](const ibDataNode& asked, ibDataNode& fetched) {
					ibDataNode fetch = asked;
					fetch.SetValue(ibProtocol::ibLogin::Client, client);
					ibProtocol::ibRefusal refused = ibProtocol::ibRefusal::None;
					ibString said;
					return host->Call(ibProtocol::ibMethod::Fetch, fetch, fetched, refused, said);
				});
				result.SetValue(ibT("todo"), ibClientFrameCalls(packet));
			}
			return true;
		}
		refusal = ibString::Format(ibT("refused %d: %s"), static_cast<std::int32_t>(why), error);
		return false;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolClientCall);

namespace {
const ibArg& ArgReason()
{
	static const ibArg a(ibT("reason"), ibArg::Kind::Text,
		ibMcpText("What you are trying to see, in words the PERSON will read - a shipped build shows it to them in the "
			"question, and the journal keeps it. \"To see why the goods list shows no rows\" is a reason; \"debugging\" is not."), true);
	return a;
}

const ibArg& ArgControl()
{
	static const ibArg a(ibT("control"), ibArg::Kind::Whole,
		ibMcpText("One control by its id from `window` - answered whole in `control`: every property it was saved with, its "
			"State, its rows or its sheet."));
	return a;
}

const ibArg& ArgForm()
{
	static const ibArg a(ibT("form"), ibArg::Kind::Text,
		ibMcpText("With `control`: the key of the form it is in, as `window` gives it - a start page holds several forms, and "
			"their controls' ids meet."));
	return a;
}
} // namespace

class ibMcpToolClientFrame : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("client_frame"); }

	// 🛑 The question goes down the socket and the answer comes back through this session's queue, so waiting for it IN
	// that queue is waiting for a task behind this one: see ibMcpTool::IsSessionTask.
	bool IsSessionTask() const override { return false; }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("looking at the window you have open");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("See the screen the PERSON is looking at - a screenshot in words, what the user sees: the form open in the running application, its fields, "
			"tables, buttons and what they show, as text. The running application answers with what it last sent their "
			"browser or desktop: the tabs, the active form, the rows of its lists, the sheet of its report, the question "
			"waiting for them.\n"
			"Use it when what is wrong is SEEN: a list showing nothing, a column in the wrong place, a total that looks odd, "
			"\"the numbers do not add up\" from somebody who cannot say which form or which column. It says WHAT they see; "
			"WHY a figure is what it is, debug_sandbox and compose_run say.\n"
			"The application has to be running with the debugger attached (app_run); stopped at a breakpoint or going is all "
			"one. It is theirs, so it is only read: to press and type, open a window of your own with client_call. A shipped "
			"build asks the person first and they may say no; either way the asking is written into the registration "
			"journal, because a screen holds their business and not yours. Messages are not in it - they are the "
			"run's output (debug_state).");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgReason(), ArgDetail(), ArgControl(), ArgForm() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMcpDebugBridge* const bridge = ibMcpDebug();
		if (bridge == nullptr) {
			refusal = ibMcpText("The assistant is not attached to the debugger.");
			return false;
		}

		ibDataNode frame;
		bool captured = false;
		if (!bridge->CaptureFrame(ArgReason().Text(params), frame, captured, refusal)) {
			refusal = ibMcpText("No answer from the running application. It has to be running with the debugger attached - "
				"app_run starts it - and in a shipped build somebody has to be at it to answer the question.");
			return false;
		}
		if (!captured)
			return false;

		if (ArgControl().Given(params)) {
			const std::optional<ibDataNode> control = ibClientFrameFindControl(frame, ArgForm().Text(params), ArgControl().Whole(params));
			if (!control) {
				refusal = ibMcpText("No control of that id is on the screen. `window`, answered without `control`, lists them.");
				return false;
			}
			result.Child(ibT("control")) = *control;
			return true;
		}

		result = frame;
		if (IsOutline(params, frame)) {
			ibRpcNameTypes(frame);
			WriteOutline(frame, result);
		}
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolClientFrame);
