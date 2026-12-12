// A LAMBDA GIVEN AWAY - made in one module of an application, kept by another and called there after the function
// that made it has returned, the way a form calls the notification it was opened with. The application is a real one
// in memory: the module the lambda calls into has the application outside it, as in a client.
#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include <wx/init.h>

#include "backend/appData.h"
#include "backend/appHost.h"
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/procUnit.h"          // InvokeLambdaWithArg
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaCommandObject.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/moduleManager/moduleManager.h"
#include "backend/session/session.h"
#include "backend/system/value/valueMap.h"         // ibValueStructure - what the command gives away

#include <memory>

namespace {

struct LambdaModules : ::testing::Test {

	void SetUp() override {
		if (m_wxInit.IsOk() && ibApplicationHost::IsEmpty()) {
			ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE);
			m_owns = !ibApplicationHost::IsEmpty();
		}
		ASSERT_TRUE(m_owns);
		m_cfg = std::make_unique<ibMetaDataApplicationFile>();
	}

	void TearDown() override {
		if (m_session != nullptr)
			m_session->ClearRoot();
		m_scope.reset();
		m_session.reset();
		if (m_cfg != nullptr)
			m_cfg->CloseDatabase();
		m_cfg.reset();
		// RunDatabase sets this thread's code style to the application's; the binary runs on in its own.
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (m_owns)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	ibValueMetaObjectSharedModule* AddModule(const ibString& name, const ibString& text) {
		auto* const module = dynamic_cast<ibValueMetaObjectSharedModule*>(
			m_cfg->CreateMetaObject(g_metaSharedModuleCLSID, m_cfg->GetRootMetaObject(), false));
		if (module != nullptr) {
			module->SetName(name);
			module->SetModuleText(text);
		}
		return module;
	}

	// The application as a client has it: run, and its modules up in a session.
	void Run() {
		ASSERT_TRUE(m_cfg->RunDatabase()) << "the application in memory did not run";
		m_session = std::make_shared<ibSession>(wxT("lambda-modules"), ibSessionKind::Workspace);
		m_scope = std::make_unique<ibSessionScope>(m_session.get());
		ASSERT_NE(m_session->CreateRoot(m_cfg.get()), nullptr);
		try {
			ASSERT_TRUE(m_session->CompileRoot());
		}
		catch (const ibBackendException& err) {
			FAIL() << err.GetErrorDescription().ToStdString();
		}
	}

	ibString Call(const ibValueMetaObjectSharedModule* module, const ibString& function) {
		const auto* const unit = m_session->GetManagerModule()->FindSharedModule(module);
		if (unit == nullptr)
			return wxT("(no module)");
		try {
			ibValue answer;
			return unit->ExecAsFunc(function, answer) ? answer.GetString() : ibString(wxT("(no function)"));
		}
		catch (const ibBackendException& err) {
			return err.GetErrorDescription();
		}
	}

	wxInitializer                              m_wxInit;
	bool                                       m_owns = false;
	const short                                m_codeStyle = ibCompileCode::GetCodeStyle();
	std::unique_ptr<ibMetaDataApplicationFile> m_cfg;
	std::shared_ptr<ibSession>                 m_session;
	std::unique_ptr<ibSessionScope>            m_scope;
};

} // namespace

// THE LAMBDA CALLS A FUNCTION OF ITS MODULE BY NAME (#821). The callee is a named function: outside it stands its
// module, then the application - never what the lambda took. It was given the lambda's layers, and looked for the
// application's names in its module: "Outer frame not bound at depth 2".
TEST_F(LambdaModules, AFunctionOfItsModuleIsCalledByName) {
	ASSERT_NE(AddModule(wxT("Maker"),
		wxT("function Line(text) { return TrimAll(text) + StrLen(text); }\n")
		// a lambda of the callee's own, made while a lambda runs
		wxT("function Lines(text) { var f = Function(x) { return Line(x) + StrLen(text); }; return f(text); }\n")
		wxT("function Plain() Public { return Function(x) { return Line(x); }; }\n")
		wxT("function Taking(kind) Public { var own = kind + \":\"; return Function(x) { return Line(own + x); }; }\n")
		wxT("function Nested(kind) Public { var own = kind + \":\"; return Function(x) { return Lines(own + x) + own; }; }\n")
		wxT("function Each(kind) Public { var own = kind + \":\"; var a = New Array; a.Add(\"a\");\n")
		wxT("  return a.Select(Function(x) { return Line(own + x); }).First(); }\n")), nullptr);
	const ibValueMetaObjectSharedModule* const keeper = AddModule(wxT("Keeper"),
		wxT("function Plain() Public { var f = Maker.Plain(); return f(\"x \"); }\n")
		wxT("function Taking() Public { var f = Maker.Taking(\"k\"); return f(\"x \"); }\n")
		wxT("function Nested() Public { var f = Maker.Nested(\"k\"); return f(\"x \"); }\n")
		wxT("function Each() Public { return Maker.Each(\"k\"); }\n"));
	ASSERT_NE(keeper, nullptr);
	Run();
	if (HasFatalFailure())
		return;

	EXPECT_EQ(Call(keeper, wxT("Plain")), ibString(wxT("x2")));
	EXPECT_EQ(Call(keeper, wxT("Taking")), ibString(wxT("k:x4")));
	EXPECT_EQ(Call(keeper, wxT("Nested")), ibString(wxT("k:x44k:")));
	EXPECT_EQ(Call(keeper, wxT("Each")), ibString(wxT("k:a3")));
}

// A COMMAND GIVES A LAMBDA AWAY (#837): its handler opens a form, hands it what to call on close, and returns - and with
// it goes the module, made for that one call. The lambda is called later, with its module's code, its variables and its
// functions: "value is not a callable function" was the module already freed.
TEST_F(LambdaModules, ACommandsLambdaOutlivesTheCommand) {
	auto* const command = dynamic_cast<ibValueMetaObjectCommand*>(
		m_cfg->CreateMetaObject(g_metaSharedCommandCLSID, m_cfg->GetRootMetaObject(), false));
	ASSERT_NE(command, nullptr);
	const_cast<ibValueMetaObjectModule*>(command->GetCommandModule())->SetModuleText(
		wxT("var count;\n")
		wxT("function Line(text) { count = count + 1; return TrimAll(text) + count; }\n")
		wxT("procedure CommandProcessing(CommandParameter, ExecuteParameters) {\n")
		wxT("  var own = \"k:\"; count = 0;\n")
		wxT("  CommandParameter.Insert(\"Plain\", Function(x) { return x + \"!\"; });\n")
		wxT("  CommandParameter.Insert(\"Taking\", Function(x) { return Line(own + x); });\n")
		wxT("}\n"));
	Run();
	if (HasFatalFailure())
		return;

	const ibValuePtr<ibValueStructure> form(new ibValueStructure());
	ibValue parameter(static_cast<ibValue*>(static_cast<ibValueStructure*>(form)));
	ASSERT_TRUE(command->Execute(ibInterfaceCommandType::ibInterfaceCommandType_Default, nullptr, &parameter));
	// Another run of it stands where the first one stood.
	ibValue other(static_cast<ibValue*>(new ibValueStructure()));
	ASSERT_TRUE(command->Execute(ibInterfaceCommandType::ibInterfaceCommandType_Default, nullptr, &other));

	const auto call = [&](const wxChar* name) -> ibString {
		ibValue lambda, answer, argument(ibString(wxT("x ")));
		try {
			if (!form->GetAt(ibValue(ibString(name)), lambda) || !InvokeLambdaWithArg(lambda, argument, answer))
				return wxT("(not a function)");
		}
		catch (const ibBackendException& err) {
			return err.GetErrorDescription();
		}
		return answer.GetString();
	};
	EXPECT_EQ(call(wxT("Plain")), ibString(wxT("x !")));
	EXPECT_EQ(call(wxT("Taking")), ibString(wxT("k:x1")));
	EXPECT_EQ(call(wxT("Taking")), ibString(wxT("k:x2"))) << "its module's variable is the one it had";
}
