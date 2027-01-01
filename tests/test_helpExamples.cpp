// =============================================================================
// OES Enterprise — the syntax-helper corpus: its examples are read by the language
//
// An article shows what to write, and nothing read what it showed: `Raise "text"`, `For Each`, `from = …`, a LOCK
// with a name - thirty examples taught what the compiler refuses, each until somebody copied it (2026-12-30). So
// every `example` compiles in braces and every `example_ves` in words, in each language the reference is shipped in,
// and a query is read by the query's parser.
//
// What an example NAMES is not asked: its goods, its form, its document are the reader's, and stand here as any value.
// A function called by its bare name and a class made with New are the platform's - or the reader's, listed below.
// =============================================================================

#include <gtest/gtest.h>

#include "backend/backend_diagnostic.h"     // ibDiagnosticSink - which refusal it was
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/system/systemManager.h"   // ibValueSystemFunction - the platform's functions
#include "core/query/queryParser.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

namespace {

// What an example calls and the platform has not: the reader's own functions, and those of the object whose module the
// example stands in - a form's, a document's, a manager's.
const ibChar* const kReadersFunctions =
	ibT("Function AddGoods(Code) Public { return 0; }\n")
	ibT("Function ComputeDefault() Public { return 0; }\n")
	ibT("Function Connect(User, Password) Public { return 0; }\n")
	ibT("Function EnableAdminMenu() Public { return 0; }\n")
	ibT("Function HideAdminMenu() Public { return 0; }\n")
	ibT("Function ParseNumber(Text) Public { return 0; }\n")
	ibT("Function PrintOne(Sheet, Ref) Public { return 0; }\n")
	ibT("Function ReadSettingsFromDatabase() Public { return 0; }\n")
	ibT("Function ShowAdminPanel() Public { return 0; }\n")
	ibT("Function ShowLoginForm() Public { return 0; }\n")
	ibT("Function Walk(Selection, Indent = 0) Public { return 0; }\n")
	ibT("Function AttachIdleHandler(Name, Interval, Once = False) Public { return 0; }\n")
	ibT("Function DetachIdleHandler(Name) Public { return 0; }\n")
	ibT("Function CheckFilling() Public { return True; }\n")
	ibT("Function PointInTime() Public { return 0; }\n")
	ibT("Function FindByAttribute(Name, Value) Public { return 0; }\n")
	// …and a scenario's own words, which its root module has and no other.
	ibT("Function Test(Name, Body, Roles = \"\") Public { return 0; }\n")
	ibT("Function SkipTest(Reason) Public { return 0; }\n")
	ibT("Function AllowRequests(Host) Public { return 0; }\n")
	ibT("Function ExpectEqual(Actual, Expected, Text = \"\") Public { return 0; }\n")
	ibT("Function ExpectTrue(Condition, Text = \"\") Public { return 0; }\n")
	ibT("Function ExpectError(Body, Word = \"\") Public { return 0; }\n")
	ibT("Function Press(Control, Command = \"\") Public { return 0; }\n")
	ibT("Function Enter(Control, Value) Public { return 0; }\n");

// Their SQL is the DBMS's own, handed to its driver as it is (DatabaseLayer): no query of the language.
const std::set<ibString> kSqlArticles = { ibT("cls.DatabasePreparedStatement"), ibT("cls.DatabaseResultSet") };

class HelpExamples : public ::testing::Test, private ibDiagnosticSink {
protected:

	virtual void SetUp() override {
		ibCompileCode::SetCodeStyle(CODE_CES);
		m_scope.AddContextVariable(ibT("System"), m_functions, true);
		ASSERT_TRUE(m_scope.Compile(kReadersFunctions));
		ibDiagnostics::Subscribe(this);
	}
	virtual void TearDown() override {
		ibDiagnostics::Unsubscribe(this);
		ibCompileCode::SetCodeStyle(m_savedStyle);
	}

	// What the language says against the article's example, or nothing. Most examples are one text in every language, and
	// what was said of it is said again.
	ibString GetRefusal(const ibString& article, const ibString& example, short codeStyle) {
		const auto [said, isNew] = m_refusals.try_emplace({ example, codeStyle });
		if (isNew)
			said->second = ReadExample(article, example, codeStyle);
		return said->second;
	}

private:

	virtual void OnDiagnostic(const ibDiagnostic& diagnostic) override { m_refused = diagnostic; }

	ibString ReadExample(const ibString& article, const ibString& example, short codeStyle) {
		ibCompileCode::SetCodeStyle(codeStyle);
		try {
			if (IsQuery(example))
				ReadQueries(example);
			else
				Compile(article, example);
		}
		catch (const ibCoreException& refused) {
			// A `return` stands in a procedure's body, and an example may be a piece of one.
			try {
				Compile(article, codeStyle == CODE_CES
					? ibT("Procedure Body() {\n") + example + ibT("\n}")
					: ibT("Procedure Body()\n") + example + ibT("\nEndProcedure"));
			}
			catch (const ibCoreException&) {
				return refused.GetErrorDescription();
			}
		}
		return ibString();
	}

	void Compile(const ibString& article, const ibString& text) {
		ibCompileCode code(article, ibT("memory"), false);
		code.SetParent(&m_scope);
		std::set<ibString> given;
		for (bool compiled = false; !compiled;) {
			m_refused = ibDiagnostic();
			try {
				compiled = code.Compile(text);
			}
			catch (const ibCoreException&) {
				// A name nobody declared is given, once, and the text read again. It is the refusal's, in its brackets.
				const ibString name = m_refused.m_message.AfterLast(ibT('(')).BeforeFirst(ibT(')'));
				if (m_refused.m_code != ibScriptError_VarNotFound || !given.insert(name).second)
					throw;
				code.AddContextVariable(name, m_given);
			}
		}

		// …and the queries it writes, each a string or several joined.
		const ibTranslateCode& read = code.m_translateCode;
		ibString query;
		for (size_t i = 0; i < read.GetLexCount(); ++i) {
			const ibLexem& lex = read.GetLexAt(i);
			if (lex.m_lexType == CONSTANT && lex.m_valData.GetType() == ibValueTypes::TYPE_STRING)
				query += lex.m_valData.GetString();
			else if (lex.m_lexType != DELIMITER || lex.m_numData != '+') {
				if (IsQuery(query) && !kSqlArticles.contains(article))
					ReadQueries(query);
				query.Clear();
			}
		}
	}

	// Under its comments, in an article on the query language.
	static bool IsQuery(ibString text) {
		while (text.StartsWith(ibT("//")))
			text = text.AfterFirst(ibT('\n'));
		return text.StartsWith(ibT("SELECT")) || text.StartsWith(ibT("LOCK"));
	}

	// Two queries of one article stand a line apart.
	static void ReadQueries(const ibString& text) {
		for (size_t at = 0, end; at < text.length(); at = end + 2) {
			end = std::min(text.find(ibT("\n\n"), at), text.length());
			ibQueryParser().ParsePackage(text.Mid(at, end - at));
		}
	}

	const short m_savedStyle = ibCompileCode::GetCodeStyle();
	const ibValuePtr<ibValueSystemFunction> m_functions{ new ibValueSystemFunction() };
	const ibValue m_given;
	ibCompileCode m_scope{ ibT("application"), ibT("memory"), false };
	ibDiagnostic m_refused;
	std::map<std::pair<ibString, short>, ibString> m_refusals;
};

} // namespace

TEST_F(HelpExamples, EveryExampleIsReadInItsStyle)
{
	const std::filesystem::path shipped = std::filesystem::path(__FILE__).parent_path().parent_path() / "syntaxHelper";
	for (const char* const language : { "en", "ru", "uk" }) {
		size_t read = 0;
		for (const auto& bucket : std::filesystem::directory_iterator(shipped / language)) {
			std::ifstream file(bucket.path(), std::ios::binary);
			for (const nlohmann::json& entry : nlohmann::json::parse(file).value("entries", nlohmann::json::array())) {
				// An article on a word of one style (Then, EndDo) is written in that style.
				const bool wordsOnly = entry.value("modes", nlohmann::json::array()) == nlohmann::json::array({ "ves" });
				for (const auto& [field, codeStyle] : {
					std::pair("example", wordsOnly ? CODE_VES : CODE_CES), std::pair("example_ves", CODE_VES) }) {
					const ibString example = ibString::FromUTF8(entry.value(field, std::string()));
					if (example.IsEmpty())
						continue;
					const ibString article = ibString::FromUTF8(entry.value("id", std::string()));
					const ibString refusal = GetRefusal(article, example, codeStyle);
					EXPECT_TRUE(refusal.IsEmpty()) << language << ' ' << article << ", " << field << ": " << refusal;
					++read;
				}
			}
		}
		EXPECT_GT(read, 1000u) << language;
	}
}

// A reader that took every text would be as green.
TEST_F(HelpExamples, AWrongExampleIsRefused)
{
	const ibString article = ibT("cls.Wrong");
	EXPECT_FALSE(GetRefusal(article, ibT("if (Amount < 0) { Raise \"negative\"; }"), CODE_CES).IsEmpty());
	EXPECT_FALSE(GetRefusal(article, ibT("If Amount < 0 Then\n    Return;\nEndIf;"), CODE_CES).IsEmpty()) << "words where braces stand";
	EXPECT_FALSE(GetRefusal(article, ibT("Position = StrFind(Text, \"a\");"), CODE_CES).IsEmpty()) << "a function there is not";
	EXPECT_FALSE(GetRefusal(article, ibT("Rows = New Table();"), CODE_CES).IsEmpty()) << "a class there is not";
	EXPECT_FALSE(GetRefusal(article, ibT("q = New Query(\"LOCK Held FROM Catalog.Goods\");"), CODE_CES).IsEmpty());
	EXPECT_TRUE(GetRefusal(article, ibT("If Amount < 0 Then\n    Return;\nEndIf;"), CODE_VES).IsEmpty());
}
