// A REPORT OVER A TABLE A FUNCTION MAKES - `FROM &Goods`, the parameter worked out by an expression that calls a function
// of the application and names the report's other parameters as the query does. The application is a real one in memory.
#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include <wx/init.h>

#include "backend/appData.h"
#include "backend/appHost.h"
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/scriptCheck.h"       // ibCheckExpression
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/query/queryConstructorModel.h"  // ibQueryParameterTypesOfText
#include "backend/session/session.h"
#include "backend/system/value/valueDataComposition.h"
#include "core/query/queryLexer.h"               // ibQueryLexer::ParamNames
#include "core/serialize/dataBuilder.h"          // ibDataNode - what a box says of itself
#include "core/spreadsheet/spreadsheetObject.h"
#include "framedSession.h"                       // KeyFrame, FramedSession - the frame a form is born against
#include "frmserver/visualView/ctrl/gridBox.h"   // ibValueGridBox - the box a report is shown in

#include <future>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Expressions = std::vector<std::pair<ibString, ibString>>;   // a parameter's name, what it is worked out by

struct ReportParameters : ::testing::Test {

	void SetUp() override {
		if (m_wxInit.IsOk() && ibApplicationHost::IsEmpty()) {
			ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE);
			m_owns = !ibApplicationHost::IsEmpty();
		}
		ASSERT_TRUE(m_owns);
		m_cfg = std::make_unique<ibMetaDataApplicationFile>();
		auto* const module = dynamic_cast<ibValueMetaObjectSharedModule*>(
			m_cfg->CreateMetaObject(g_metaSharedModuleCLSID, m_cfg->GetRootMetaObject(), false));
		ASSERT_NE(module, nullptr);
		module->SetName(wxT("Maker"));
		module->SetModuleText(
			wxT("function Goods(first, last) Public {\n")
			wxT("  var t = New ValueTable; t.Columns.AddColumn(\"Item\"); t.Columns.AddColumn(\"Quantity\");\n")
			wxT("  var i = first; while (i <= last) { Add(t, \"Item \" + String(i), i * 10); i = i + 1; }\n")
			wxT("  return t;\n}\n")
			wxT("procedure Add(t, item, quantity) { var row = t.Add(); row.Item = item; row.Quantity = quantity; }\n")
			wxT("function Cleared() Public { var t = Goods(1, 9); t.Clear(); Add(t, \"one\", 5); return t; }\n")
			wxT("function Caught() Public { var t = Goods(1, 0);\n")
			wxT("  try { Raise(\"no stock\"); } except { Add(t, ErrorDescription(), 1); } return t; }\n")
			wxT("function Broken(x) Public { Raise(\"no goods \" + String(x)); return x; }\n")
			wxT("function Bare() Public { return New ValueTable; }\n"));
		ASSERT_TRUE(m_cfg->RunDatabase()) << "the application in memory did not run";
		m_session = std::make_shared<FramedSession>(wxT("report-parameters"), ibSessionKind::Workspace);
		m_frame = std::make_unique<KeyFrame>(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(m_session));
		m_session->Attach(m_frame.get());
		m_scope = std::make_unique<ibSessionScope>(m_session.get());
		ASSERT_NE(m_session->CreateRoot(m_cfg.get()), nullptr);
		ASSERT_TRUE(m_session->CompileRoot());
	}

	void TearDown() override {
		if (m_session != nullptr)
			m_session->ClearRoot();
		m_scope.reset();
		m_frame.reset();
		m_session.reset();
		if (m_cfg != nullptr)
			m_cfg->CloseDatabase();
		m_cfg.reset();
		// RunDatabase sets this thread's code style to the application's; the binary runs on in its own.
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (m_owns)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	// The report's rows under its header, `a|b` a line - or why there are none.
	ibString Compose(const ibString& query, const Expressions& expressions) {
		ibCompositionDescription description;
		description.m_query = query;
		for (const auto& [name, expression] : expressions) {
			ibParameterDescription& parameter = description.m_parameters.emplace_back();
			parameter.m_name = name;
			parameter.m_expression = expression;
		}
		ibString said;
		try {
			const ibValuePtr<ibValueDataComposition> report(new ibValueDataComposition(description, m_cfg.get()));
			if (!report->Compose())
				return wxT("(not composed)");
			const ibSpreadsheetObject& sheet = *report->GetSpreadsheetDocument();
			for (int row = 0; row < sheet.GetNumberRows(); ++row) {
				ibString line;
				for (int col = 0; col < sheet.GetNumberCols(); ++col) {
					const ibString cell = sheet.GetCellValue(row, col);
					if (!cell.IsEmpty())
						line << (line.IsEmpty() ? wxT("") : wxT("|")) << cell;
				}
				if (!line.IsEmpty())
					said << line << wxT("\n");
			}
		}
		catch (const ibCoreException& error) {
			said = wxT("! ") + error.GetErrorDescription();
		}
		return said;
	}

	wxInitializer                              m_wxInit;
	bool                                       m_owns = false;
	const short                                m_codeStyle = ibCompileCode::GetCodeStyle();
	std::unique_ptr<ibMetaDataApplicationFile> m_cfg;
	std::shared_ptr<FramedSession>             m_session;
	std::unique_ptr<KeyFrame>                  m_frame;
	std::unique_ptr<ibSessionScope>            m_scope;
};

const wxChar* const g_goods = wxT("SELECT T.Item AS Item, T.Quantity AS Quantity FROM &Goods AS T");

bool Says(const ibString& text, const wxChar* what) { return text.Find(what) != wxNOT_FOUND; }

} // namespace

// THE FUNCTION MAKES THE TABLE, THE QUERY READS IT. The query is described before the function is called, by the fields it
// reads of the table; it was refused there, "a source must be <Kind>.<Name>", and no such report could be composed.
TEST_F(ReportParameters, ATableAFunctionMakesIsRead) {
	const ibString said = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Goods(1, 2)") } });
	EXPECT_TRUE(Says(said, wxT("Item 1|10\nItem 2|20\n"))) << said.ToStdString();
}

// …NAMING THE OTHERS AS THE QUERY DOES, whatever order they stand in and though From and To are words of the script. The
// two nobody declared are declared by the expression that names them.
TEST_F(ReportParameters, AnExpressionTakesTheOthers) {
	const ibString said = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Goods(&From, &To)") },
		{ wxT("From"), wxT("&To - 1") }, { wxT("To"), wxT("4") } });
	EXPECT_TRUE(Says(said, wxT("Item 3|30\nItem 4|40\n"))) << said.ToStdString();

	ibCompositionDescription description;
	description.m_query = g_goods;
	ibParameterDescription& goods = description.m_parameters.emplace_back();
	goods.m_name = wxT("Goods");
	goods.m_expression = wxT("Maker.Goods(&From, ?(&From > 0 && &To > 0, &To, 1), \"&Text\")");
	ibSyncParameters(description, ibQueryLexer::ParamNames);
	ASSERT_EQ(description.m_parameters.size(), 3u);
	EXPECT_EQ(description.m_parameters[1].m_name, ibString(wxT("From")));
	EXPECT_EQ(description.m_parameters[2].m_name, ibString(wxT("To")));
	// …and one nobody has filled in goes with what named it: the expression rewritten, To is gone, and From, which has a title,
	// stays as if it had been added by hand - and is the expression's again as soon as it names it (Max, 2026-12-29).
	description.m_parameters[1].m_title = wxT("From the day");
	const auto rewrite = [&description](const wxChar* expression) {
		description.m_parameters.front().m_expression = expression;
		ibSyncParameters(description, ibQueryLexer::ParamNames);
	};
	rewrite(wxT("Maker.Goods(1, 2)"));
	ASSERT_EQ(description.m_parameters.size(), 2u);
	EXPECT_EQ(description.m_parameters[1].m_title, ibString(wxT("From the day")));
	EXPECT_FALSE(description.m_parameters[1].m_fromQuery) << "it can be taken away by hand";
	rewrite(wxT("Maker.Goods(&From, &To)"));
	ASSERT_EQ(description.m_parameters.size(), 3u);
	EXPECT_EQ(description.m_parameters[1].m_title, ibString(wxT("From the day")));
	EXPECT_TRUE(description.m_parameters[1].m_fromQuery);
	// So does one with an expression when the query names it no more, and with it what the expression names.
	description.m_query = wxT("SELECT 1 AS One");
	ibSyncParameters(description, ibQueryLexer::ParamNames);
	ASSERT_EQ(description.m_parameters.size(), 3u);
	EXPECT_FALSE(description.m_parameters[0].m_fromQuery);
	EXPECT_TRUE(description.m_parameters[2].m_fromQuery);
	// …and a type or a value is as much a word of somebody's as a title is.
	ibParameterDescription& to = description.m_parameters[2];
	to.m_value.SetValue(ibT("Value"), ibString(wxT("4")));
	rewrite(wxT("Maker.Goods(1, 2)"));
	ASSERT_EQ(description.m_parameters.size(), 3u);

	const ibString noted = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Goods(1, 1) // one") } });
	EXPECT_TRUE(Says(noted, wxT("Item 1|10"))) << noted.ToStdString();
}

// WHAT CANNOT BE WORKED OUT SAYS SO, under the parameter's name: a circle, a refusal of the function, what is no table.
TEST_F(ReportParameters, WhatCannotBeWorkedOutIsSaid) {
	const ibString circle = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Goods(&From, 3)") },
		{ wxT("From"), wxT("&To") }, { wxT("To"), wxT("&From") } });
	EXPECT_TRUE(Says(circle, wxT("'To'")) && Says(circle, wxT("'&From'"))) << circle.ToStdString();
	const ibString itself = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Goods(&Goods, 3)") } });
	EXPECT_TRUE(Says(itself, wxT("'&Goods'"))) << itself.ToStdString();
	const ibString broken = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Broken(&From)") }, { wxT("From"), wxT("7") } });
	EXPECT_TRUE(Says(broken, wxT("'Goods'")) && Says(broken, wxT("no goods 7")) && Says(broken, wxT("Maker"))) << broken.ToStdString();
	EXPECT_FALSE(ibBackendException::IsErrorOutputProcessing()) << "the failure went to the caller, and only that one";
	const ibString number = Compose(g_goods, { { wxT("Goods"), wxT("5") } });
	EXPECT_TRUE(Says(number, wxT("Goods")) && Says(number, wxT("ValueTable")) && Says(number, wxT("Number"))) << number.ToStdString();
	for (const wxChar* const given : { wxT("Maker.Bare()"), wxT("") }) {
		const ibString said = Compose(g_goods, { { wxT("Goods"), given } });
		EXPECT_TRUE(Says(said, wxT("'&Goods'"))) << said.ToStdString();
	}
	const ibString star = Compose(wxT("SELECT * FROM &Goods AS T"), { { wxT("Goods"), wxT("Maker.Goods(1, 2)") } });
	EXPECT_TRUE(Says(star, wxT("SELECT *"))) << star.ToStdString();
}

// THE FUNCTION RUNS AS ANY CODE OF THE APPLICATION: it clears its table and reads what it caught. An expression was worked
// out as a debugger's watch, where both do nothing and say nothing.
TEST_F(ReportParameters, TheFunctionRunsAsOrdinaryCode) {
	const ibString cleared = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Cleared()") } });
	EXPECT_TRUE(Says(cleared, wxT("one|5"))) << cleared.ToStdString();
	EXPECT_FALSE(Says(cleared, wxT("Item 1"))) << cleared.ToStdString();
	const ibString caught = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Caught()") } });
	EXPECT_TRUE(Says(caught, wxT("no stock"))) << caught.ToStdString();
	// …and two expressions a letter's case apart are two: what is kept compiled is kept by the text as it is written.
	EXPECT_TRUE(Says(Compose(g_goods, { { wxT("Goods"), wxT("Maker.Broken(\"a\")") } }), wxT("no goods a")));
	EXPECT_TRUE(Says(Compose(g_goods, { { wxT("Goods"), wxT("Maker.Broken(\"A\")") } }), wxT("no goods A")));
}

// THE COMPOSE BUTTON'S ROAD: the read is rented and the rented thread has no runtime, so the parameters are worked out before
// it. No expression could be under the button, not `CurrentDate()`, while a schema run whole and a script's Compose answered.
TEST_F(ReportParameters, TheyAreWorkedOutBeforeTheReadIsRented) {
	ibCompositionDescription description;
	description.m_query = g_goods;
	ibParameterDescription& goods = description.m_parameters.emplace_back();
	goods.m_name = wxT("Goods");
	goods.m_expression = wxT("Maker.Goods(1, 2)");
	const ibValuePtr<ibValueDataComposition> report(new ibValueDataComposition(description, m_cfg.get()));

	std::promise<ibString> composed;
	const std::thread::id here = std::this_thread::get_id();
	bool elsewhere = false;
	report->SubmitFetchAsync([&] {
		elsewhere = std::this_thread::get_id() != here;
		try { composed.set_value(report->Compose() ? ibString() : ibString(wxT("(not composed)"))); }
		catch (const ibCoreException& error) { composed.set_value(error.GetErrorDescription()); }
	});
	EXPECT_EQ(composed.get_future().get(), ibString());
	EXPECT_TRUE(elsewhere) << "nothing was rented: the test proves nothing";
	EXPECT_EQ(report->GetSpreadsheetDocument()->GetCellValue(report->GetSpreadsheetDocument()->GetNumberRows() - 1, 1), ibString(wxT("20")));

	// …and what cannot be is refused before anything is rented.
	description.m_parameters.front().m_expression = wxT("Maker.Broken(7)");
	const ibValuePtr<ibValueDataComposition> broken(new ibValueDataComposition(description, m_cfg.get()));
	EXPECT_THROW(broken->SubmitFetchAsync([] { FAIL() << "a read was started"; }), ibCoreException);
}

// A FORM'S OWN FIELD GIVES A PARAMETER ITS VALUE: the reader's setting, so the settings window shows it, and the author's
// declaration stays as it was. One the report works out itself is refused - the expression would win, with nothing said.
TEST_F(ReportParameters, AFormGivesOneItsValue) {
	ibCompositionDescription description;
	description.m_query = g_goods;
	ibParameterDescription& goods = description.m_parameters.emplace_back();
	goods.m_name = wxT("Goods");
	goods.m_expression = wxT("Maker.Goods(1, &To)");
	ibParameterDescription& to = description.m_parameters.emplace_back();
	to.m_name = wxT("To");
	ibStoreValue(to.m_value, ibValue(1));
	const ibValuePtr<ibValueDataComposition> report(new ibValueDataComposition(description, m_cfg.get()));
	const auto last = [&report] {
		const ibSpreadsheetObject& sheet = *report->GetSpreadsheetDocument();
		return sheet.GetCellValue(sheet.GetNumberRows() - 1, 1);
	};
	ASSERT_TRUE(report->Compose());
	EXPECT_EQ(last(), ibString(wxT("10")));

	report->SetParameter(wxT("to"), ibValue(3));
	ASSERT_TRUE(report->Compose());
	EXPECT_EQ(last(), ibString(wxT("30")));
	const std::vector<ibParameterDescription> given = report->GetModelComposer().GetCurrentSettingsDesc().m_parameters;
	ASSERT_EQ(given.size(), 1u);
	EXPECT_EQ(given.front().m_name, ibString(wxT("To")));
	EXPECT_EQ(ibStoredValue(report->GetCompositionDesc().m_parameters.back().m_value, m_cfg.get()), ibValue(1));

	report->SetParameter(wxT("To"), ibValue(2));   // …and again: the same one, not a second
	EXPECT_EQ(report->GetModelComposer().GetCurrentSettingsDesc().m_parameters.size(), 1u);
	EXPECT_THROW(report->SetParameter(wxT("Goods"), ibValue(1)), ibCoreException);
	EXPECT_THROW(report->SetParameter(wxT("Till"), ibValue(1)), ibCoreException);
}

// WHY IT WAS NOT COMPOSED IS SAID BY THE BOX THAT SHOWS IT, over the sheet before it, and no longer than it is so.
TEST_F(ReportParameters, TheBoxSaysWhyItWasNotComposed) {
	const ibValuePtr<ibValueForm> form(new ibValueForm());
	ibValueGridBox* const box = dynamic_cast<ibValueGridBox*>(form->NewObject(g_controlGridBoxCLSID, form));
	ASSERT_NE(box, nullptr);
	namespace sheet = ibProtocol::ibForm::ibSpreadsheet;
	const auto said = [box](ibString& error) {
		ibDataNode state;
		box->OnUpdate(state, nullptr);
		error = state.GetValue<ibString>(sheet::Error);
		return static_cast<sheet::ibComposeState>(state.GetValue<std::int32_t>(sheet::ComposeState));
	};
	const auto report = [this](const wxChar* expression) {
		ibCompositionDescription description;
		description.m_query = g_goods;
		ibParameterDescription& goods = description.m_parameters.emplace_back();
		goods.m_name = wxT("Goods");
		goods.m_expression = expression;
		return ibValue(new ibValueDataComposition(description, m_cfg.get()));
	};

	ibString error;
	ASSERT_TRUE(box->SetControlValue(report(wxT("Maker.Broken(7)"))));
	EXPECT_EQ(said(error), sheet::ibComposeState::Composed) << "nothing was composed yet, and nothing refused";
	box->CallAsAction(ibSpreadsheetModelCommand_Compose, nullptr);
	EXPECT_EQ(said(error), sheet::ibComposeState::Refused);
	EXPECT_TRUE(Says(error, wxT("no goods 7"))) << error.ToStdString();
	EXPECT_TRUE(m_frame->m_message.IsEmpty()) << "a window over the whole program: " << m_frame->m_message.ToStdString();

	ASSERT_TRUE(box->SetControlValue(report(wxT("Maker.Goods(1, 2)"))));
	EXPECT_EQ(said(error), sheet::ibComposeState::Composed) << "another report: the refusal was the one before's";
	EXPECT_TRUE(error.IsEmpty()) << error.ToStdString();
}

// WHICH FIELDS THE TABLE HAS IS WHAT THE QUERY READS OF IT: folded, computed, nested, joined - a bare name of a join the
// table's where the source beside it has no such field - and put into a temporary table first.
TEST_F(ReportParameters, TheTableIsDescribedByWhatIsReadOfIt) {
	const Expressions goods = { { wxT("Goods"), wxT("Maker.Goods(1, 3)") }, { wxT("Others"), wxT("Maker.Goods(3, 5)") } };
	for (const wxChar* const query : {
		wxT("SELECT T.Item AS Item, SUM(T.Quantity) AS Quantity FROM &Goods AS T WHERE T.Quantity > 20 GROUP BY T.Item"),
		wxT("SELECT Item, Quantity FROM &Goods WHERE Quantity > 20"),
		wxT("SELECT Item, Quantity FROM &goods WHERE Quantity > 20"),
		wxT("SELECT N.Item AS Item, N.Quantity AS Quantity FROM (SELECT T.Item AS Item, T.Quantity AS Quantity FROM &Goods AS T WHERE T.Quantity > 20) AS N"),
		wxT("SELECT A.Item AS Item, B.Quantity AS Quantity FROM &Goods AS A INNER JOIN &Others AS B ON A.Item = B.Item"),
		wxT("SELECT A.Item AS Item, Quantity FROM &Goods AS A INNER JOIN (SELECT X.Item AS Name FROM &Others AS X) AS B ON A.Item = B.Name"),
		wxT("SELECT A.Item AS Item, Total FROM &Goods AS A INNER JOIN (SELECT X.Item AS Name, SUM(X.Quantity) AS Total FROM &Others AS X GROUP BY X.Item) AS B ON A.Item = B.Name"),
		wxT("SELECT A.Item AS Item, Total FROM &Goods AS A INNER JOIN (SELECT * FROM (SELECT X.Item AS Name, SUM(X.Quantity) AS Total FROM &Others AS X GROUP BY X.Item) AS Y) AS B ON A.Item = B.Name"),
		wxT("SELECT N.*, A.Quantity AS Quantity FROM &Goods AS A INNER JOIN (SELECT X.Item AS Item FROM &Others AS X) AS N ON A.Item = N.Item"),
		wxT("SELECT T.Item AS Item, T.Quantity AS Quantity INTO Made FROM &Goods AS T WHERE T.Quantity > 20; SELECT M.Item AS Item, M.Quantity AS Quantity FROM Made AS M"),
		wxT("SELECT CAST(T.Item AS String(50)) AS Item, CAST(T.Quantity AS Number(15, 2)) AS Quantity FROM &Goods AS T WHERE T.Quantity > 20") }) {
		const ibString said = Compose(query, goods);
		EXPECT_TRUE(Says(said, wxT("Item 3|30"))) << ibString(query).ToStdString() << "\n" << said.ToStdString();
		EXPECT_FALSE(Says(said, wxT("Item 1")) || Says(said, wxT("Item 5"))) << said.ToStdString();
	}
}

// THE PLACE SAYS THE TYPE, and the check reads an expression as the run does.
TEST_F(ReportParameters, ThePlaceSaysTheTypeAndTheCheckKnowsTheNames) {
	const auto types = ibQueryParameterTypesOfText(g_goods, m_cfg.get());
	ASSERT_EQ(types.count(wxT("Goods")), 1u);
	EXPECT_TRUE(types.at(wxT("Goods")).ContainType(g_valueTableCLSID));
	ibParameterDescription goods;
	goods.m_name = wxT("Goods");
	goods.m_type.AppendMetaType(ibValueTypes::TYPE_STRING);
	EXPECT_TRUE(ibParameterTypeOf(goods, types).ContainType(g_valueTableCLSID)) << "nothing else is read there";

	EXPECT_TRUE(ibCheckExpression(wxT("BegOfMonth(&From)"), m_cfg.get()).empty());
	EXPECT_FALSE(ibCheckExpression(wxT("BegOfMonth(&From) + Froom"), m_cfg.get()).empty());
	EXPECT_FALSE(ibCheckExpression(wxT("BegOfMonth(&From"), m_cfg.get()).empty());
}
