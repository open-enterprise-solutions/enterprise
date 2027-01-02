////////////////////////////////////////////////////////////////////////////
//	Description : WORKING IN THE PERSON'S WINDOW - window_run, document_records. Code run in
//	              the application's session, as their own work under their roles.
////////////////////////////////////////////////////////////////////////////
//
// ⭐ ONE VERB, BECAUSE THE LANGUAGE ALREADY SAYS ALL OF IT (Max, 2026-10-31: open it for me, put the cursor on the row
// as a finger would, add a value, correct one - only within this person). A form opens, a row is stood on and an
// object is written from script, and the doors those go through ask the person's roles themselves. So the text is
// compiled under the root and run in a frame of its own, and nothing here decides what is allowed.
//
// ⚠ code_run IS NOT THIS. It is a background job: a session of its own, no window, and a token to ask after.

#include "frmserver/mcp/mcpTool.h"

#include "backend/backend_diagnostic.h"   // ibFailureToCaller — an assistant's mistake goes back to it
#include "backend/backend_exception.h"
#include "backend/backend_mainFrame.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/compileModule.h"
#include "backend/compiler/procUnit.h"
#include "backend/moduleInfo.h"                                  // GetByteCode - how the root is asked for
#include "backend/moduleManager/moduleManager.h"
#include "backend/session/session.h"
#include "core/stringUtils.h"

namespace {

using ibArg = ibMcpTool::ibMcpArgument;

const ibArg& ArgCode()
{
	static const ibArg s_a(ibT("code"), ibArg::Kind::Text,
		ibMcpText("The statements, in this application's script dialect (`platform_state` says which). What they "
			"assign to `Result` comes back as text - `Result = someValue;` - or why they did not run. To read "
			"the data, use compose_run."),
		/*required*/ true);
	return s_a;
}

const ibArg& ArgSaid()
{
	static const ibArg s_a(ibT("said"), ibArg::Kind::Text,
		ibMcpText("What this does, in one line of the person's language. It is on their screen while it runs."),
		/*required*/ true);
	return s_a;
}

// CODE RUN IN THE PERSON'S SESSION, under their roles - the one road of the tools here. `answer` is what it left in `Result`.
bool RunInSession(const ibString& code, ibString& answer, ibString& refusal)
{
	ibSession* const session = ibSession::Current();
	ibValueModuleManagerRuntimeApplication* const manager = session != nullptr ? session->GetManagerModule() : nullptr;
	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (!ibIsMcpInApplication() || manager == nullptr || frame == nullptr) {
		refusal = ibMcpText("This runs in the application, in the window of the person using it.");
		return false;
	}

	try {
		const ibFailureToCaller failureToCaller(session);

		// No code is running here, so there is no frame to stand in: the run gets its own, under the root, as a
		// background job's does (jobRunByteCode.cpp says why each of these lines is needed).
		const ibByteCodeConstPtr root = manager->GetByteCode();
		const std::shared_ptr<ibProcUnit> rootUnit = manager->GetProcUnit();

		ibCompileCode compiler(ibT("WindowCode"), ibT("WindowCode"));
		compiler.SetParent(root);
		if (!compiler.Compile(code)) {
			refusal = ibMcpText("The code did not compile.");
			return false;
		}

		const std::shared_ptr<ibProcUnit> runner = std::make_shared<ibProcUnit>();
		runner->SetParent(rootUnit.get());
		runner->Execute(compiler.m_cByteCode, /*delta*/ true);

		// What it came out with: the variable `Result`, the word code_run and the sandbox answer with.
		for (const auto& declared : compiler.m_cByteCode->m_listVar) {
			if ((!declared.IsLocal() && !declared.IsExport()) || !stringUtils::IsSameAs(ibT("Result"), declared.m_strRealName))
				continue;
			ibValue produced;
			if (runner->GetPropVal((long)declared, produced))
				answer = produced.GetString();
			break;
		}
	}
	catch (const ibBackendInterruptException&) {
		throw;
	}
	catch (const ibCoreException& thrown) {
		refusal = thrown.GetErrorDescription();
		return false;
	}
	return true;
}

//---------------------------------------------------------------------------
// window_run
//---------------------------------------------------------------------------
class ibMcpToolWindowRun : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("window_run"); }

	bool IsDataAssistant() const override { return true; }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("in your window: %s"), ArgSaid().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("WORK IN THE PERSON'S WINDOW - run code in their session, as if they did it themselves. "
			"Open a list or a document for them, put the cursor on the row they should look at, add a value, "
			"correct one.\n"
			"\n"
			"POINT AT A ROW, as a finger would:\n"
			"  form = Documents.GoodsReceipt.GetListForm();\n"
			"  form.Show();\n"
			"  form.Controls.FindControl(\"DynamicList\").CurrentRow = reference;\n"
			"`form.List` is the form's attribute, the data; the table is a control, and the form names it: walking "
			"`form.Controls` gives each control's `Key` (`DynamicList` on a usual list form). `CurrentRow` takes a reference, "
			"and the window moves there; read back, it is the row, and the list's columns are its fields (a list on a query has "
			"what that query selects, so read anything else through `row.Ref`). "
			"`ActiveWindow()` is the form in front of them now.\n"
			"\n"
			"IT REALLY HAPPENS. What this writes is written, with no undo and no trial run: say what you are about to "
			"change and get their yes first. Their roles decide: writing what they may not write is refused, and "
			"the refusal comes back to you.\n"
			"\n"
			"The names are this application's and the language is its own: `metadata_tree`, `syntax_search` and "
			"`type_members` before guessing. ONLY IN THE APPLICATION.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgCode(), ArgSaid() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibString answer;
		const bool ran = RunInSession(ArgCode().Text(params), answer, refusal);

		// Whatever it got done before it stopped is in front of the person: the client asks for its frame when it is
		// told, and this came by the assistant's channel.
		if (ibBackendDocFrame* const frame = ibSession::CurrentFrame())
			frame->RefreshFrame();
		if (!ran)
			return false;

		result.SetValue(ibT("done"), true);
		if (!answer.IsEmpty())
			result.SetValue(ibT("result"), answer);
		return true;
	}
};

MCP_TOOL_REGISTER_WORKSPACE(ibMcpToolWindowRun);

const ibArg& ArgDocument()
{
	static const ibArg s_a(ibT("document"), ibArg::Kind::Text, ibMcpText("The kind of document, by its name: GoodsReceipt."), /*required*/ true);
	return s_a;
}

const ibArg& ArgNumber()
{
	static const ibArg s_a(ibT("number"), ibArg::Kind::Text, ibMcpText("Its number, as it is written in the document, its zeros too."), /*required*/ true);
	return s_a;
}

const ibArg& ArgDay()
{
	static const ibArg s_a(ibT("day"), ibArg::Kind::Text,
		ibMcpText("The day it is of, YYYYMMDD, where numbers begin anew each year. Without it - the latest of that number."));
	return s_a;
}

//---------------------------------------------------------------------------
// document_records
//---------------------------------------------------------------------------
//
// ⭐ IN THE APPLICATION AND NOT IN THE STUDIO (Max, 2027-01-02): the studio holds an application and knows nothing of what
// its people keep; the data is read where they let the assistant in, in their session and under their roles.
//
// The document hands its sets over and each names its register, so nothing here knows a kind of one.
class ibMcpToolDocumentRecords : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("document_records"); }

	bool IsDataAssistant() const override { return true; }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("what %s %s wrote"), ArgDocument().Text(params), ArgNumber().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("WHAT A DOCUMENT WROTE INTO THE REGISTERS, as text: every entry of a ledger with its accounts, their "
			"analytics and the sum, every record of the other registers. Ask this in place of a query a register, and of a "
			"picture of the screen. An empty field is left out; a document not posted says so.\n"
			"It only reads, under the person's roles. ONLY IN THE APPLICATION.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgDocument(), ArgNumber(), ArgDay() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const auto quoted = [](ibString text) {
			text.Replace(ibT("\""), ibT("\"\""));
			return ibT("\"") + text + ibT("\"");
		};
		const ibString day = ArgDay().Text(params);
		ibString code = ibT("q = new Query(") + quoted(ibT("SELECT FIRST 1 D.Ref AS Ref FROM Document.") + ArgDocument().Text(params) +
			ibT(" AS D WHERE D.Number = &Number") + (day.IsEmpty() ? ibString() : ibString(ibT(" AND D.Date BETWEEN &First AND &Last"))) +
			ibT(" ORDER BY D.Date DESC")) + ibT(");\nq.SetParameter(\"Number\", ") + quoted(ArgNumber().Text(params)) + ibT(");\n");
		if (!day.IsEmpty())
			code << ibT("q.SetParameter(\"First\", BegOfDay(Date(") << quoted(day) << ibT(")));\nq.SetParameter(\"Last\", EndOfDay(Date(") << quoted(day) << ibT(")));\n");
		code << s_walk;

		ibString answer;
		if (!RunInSession(code, answer, refusal))
			return false;
		if (answer.IsEmpty()) {
			refusal = ibString::Format(ibMcpText("There is no '%s' by the number '%s'."), ArgDocument().Text(params), ArgNumber().Text(params));
			return false;
		}
		result.SetValue(ibT("records"), answer);
		return true;
	}

private:

	static constexpr const ibChar* s_walk = ibT(
		"Result = \"\";\n"
		"foreach (row In q.Execute().Unload()) {\n"
		"	document = row.Ref;\n"
		"	Result = \"\" + document + ?(document.Posted, \"\", \" - not posted\") + Chars.LF;\n"
		"	foreach (records In document.GetObject().RegisterRecords) {\n"
		"		register = records.GetMetadata().FullName;\n"
		"		of = new Query(\"SELECT * FROM \" + register + \" AS R WHERE R.Recorder = &Document ORDER BY R.LineNumber\");\n"
		"		of.SetParameter(\"Document\", document);\n"
		"		lines = of.Execute().Unload();\n"
		"		if (lines.Count() == 0) {\n"
		"			continue;\n"
		"		}\n"
		"		Result = Result + register + \": \" + lines.Count() + Chars.LF;\n"
		"		foreach (line In lines) {\n"
		"			said = \"\";\n"
		"			foreach (column In lines.Columns) {\n"
		"				name = column.Name;\n"
		"				kind = Find(name, \"AccountDimension\") == 1 && Right(name, 4) == \"Kind\";\n"
		"				if (kind || name == \"Recorder\" || name == \"Active\" || !ValueIsFilled(line[name])) {\n"
		"					continue;\n"
		"				}\n"
		"				said = said + ?(said == \"\", \"  \", \"; \") + name + \" = \" + line[name];\n"
		"			}\n"
		"			Result = Result + said + Chars.LF;\n"
		"		}\n"
		"	}\n"
		"}\n");
};

MCP_TOOL_REGISTER_WORKSPACE(ibMcpToolDocumentRecords);

} // namespace
