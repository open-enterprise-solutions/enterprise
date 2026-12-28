// =============================================================================
// OES Enterprise — the ACCOUNTING register's readings, over a register an application declares: a chart of accounts, its
// analytics, the register itself, applied as the studio applies them (DiffSnapshots), and queries in the query language.
//
// ⭐ AN EXPANDED BALANCE IS MADE AT THE LEVEL IT IS ASKED AT (#848). One counterparty owes 100, another is owed 40, on
// one account of both sides. Asked by the counterparty, the account stands 100 on the debit and 40 on the credit; asked
// by the account alone, it is one row, 60 on the debit. The rows were cut by the counterparty whether the query named it
// or not, and a trial balance showed both sides.
//
// ⭐ AN EXPANDED PAIR IS THE BALANCE SPLIT BY ITS KEYS, AT ANY LEVEL (#979). The same two counterparties, asked by the
// account alone: `AmountExpandedBalanceDr` / `…Cr` stand 100 and 40 where the folded pair stands 60 and 0 — each
// counterparty on its own side, added up to the account. In `BalanceAndTurnovers` the opening and the closing each have
// their pair, whole and by document: a counterparty that did not move in a document still stands in its row.
//
// ⭐ BY DOCUMENT, THE INTERVAL'S BOUNDARIES ARE ROWS WHERE THEY ARE ASKED FOR (#985). `BalanceAndTurnovers(&From, &To,
// Recorder, MovementsAndBoundaries)` opens with a row at `&From` holding the balance carried in and closes with one at
// `&To` holding the balance carried out, neither with a document or a turnover. The fill method was not read, and a
// report by document had no row to open or to close with.
//
// ⭐ THE CORRESPONDENCE TABLE IS CUT AS IT IS ASKED (#988). Over a register whose line names both accounts,
// `DrCrTurnovers(, , Recorder)` is one row per document and pair, with the document and its date; `Record` one per line,
// with its number; `Month` one per month. The periodicity was read and dropped: the table published neither `Recorder`
// nor `Period`, and folded the interval whole.
//
// ⭐ A CONDITION ON A READING ASKED BY KIND TAKES A COMPUTED VALUE (#1007). The dimension of a kind is another slot per
// account, a CASE; ISNULL of it, and an ISNULL of that, choose the rows as the dimension itself does.
//
// ⭐ A CHART'S `Select(Parent)` GIVES THE ACCOUNTS UNDER THE PARENT (#992). The manager took no argument, and the parent
// given was dropped: every account of the chart came back.
//
// (What the totals table counts is test_accountingTotals.cpp's.)
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <wx/filename.h>
#include <wx/init.h>

#include <map>
#include <string>
#include <vector>

#include "frmserver/mcp/mcpTool.h"
#include "core/clsid.h"
#include "core/core_exception.h"   // ibCoreException - a field Select cannot narrow by
#include "core/query/queryParser.h"
#include "core/serialize/dataBuilder.h"
#include "backend/appData.h"
#include "backend/backend_type.h"   // ibBackendMetaDescriptionMemory - a property's value as its node
#include "backend/compiler/compileCode.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseMaterializeBuilder.h"   // ibMaterializeSpec - what the totals' trigger names
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/partial/accountingRegister.h"
#include "backend/metaCollection/partial/accountingRegisterEnum.h"
#include "backend/metaCollection/partial/chartOfAccounts.h"
#include "backend/metaCollection/partial/chartOfCharacteristicTypes.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/metaCollection/partial/selector/objectSelector.h"   // ibValueSelectorRecordDataObject - what Select answers
#include "backend/metaCollection/resource/metaResourceObject.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/query/queryLowering.h"
#include "backend/query/queryable.h"   // ibSourceMetaDataScope - the application a query's names resolve in
#include "backend/query/provider/database/structure/schemaBuilder.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/restructureInfo.h"
#include "backend/system/value/valueMap.h"   // ibValueStructure - a filter of Select

#include "activeMetaDataAccess.h"
#include "queryAnswer.h"

namespace {

struct Sides {
	ibNumber m_debit;
	ibNumber m_credit;
};

struct AccountingReadings : ::testing::Test {
	wxInitializer m_wxInit;
	// RunDatabase sets this thread's code style to the application's; put back, as the other fixtures that run one do.
	const short m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString dbPath;
	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObject* document = nullptr;
	ibValueMetaObjectChartOfCharacteristicTypes* analytics = nullptr;
	ibValueMetaObjectChartOfAccounts* chart = nullptr;
	ibValueMetaObjectAccountingRegister* reg = nullptr;
	int lines = 0;
	bool ready = false;
	bool correspondence = false;   // a line names one account; the fixture below names both

	void SetUp() override
	{
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		dbPath = wxFileName::CreateTempFileName(wxT("oesledger"));   // a file: a second connection sees the same rows
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/4, /*minIdle=*/0);

		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ASSERT_NO_FATAL_FAILURE(Declare());
		ASSERT_NO_FATAL_FAILURE(Apply());
		ready = true;
	}

	void TearDown() override
	{
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (db) db->Close();
		db.reset();
		for (const char* tail : { "", "-wal", "-shm" })
			if (!dbPath.IsEmpty() && wxFileExists(dbPath + ibString::FromUTF8(tail)))
				wxRemoveFile(dbPath + ibString::FromUTF8(tail));
	}

	// One chart bound to another as a saved application says it: read into the property, and the slots are typed as the
	// application runs. (The studio's door types them at once, off types that exist only in a running one.)
	void Bind(ibValueMetaObject* object, const ibString& property, const ibValueMetaObject* bound)
	{
		ibDataValue value;
		ASSERT_TRUE(ibBackendMetaDescriptionMemory::WriteNode(value, ibMetaDescription(bound->GetAppMetaId()), cfg.get()));
		ASSERT_TRUE(object->GetProperty(property)->SetNodeValue(value));
	}

	void Predefine(const ibValueMetaObject* object, const ibString& name, const ibString& code,
		const ibString& attribute, const ibString& value, const std::shared_ptr<ibDataNode>& sections = nullptr)
	{
		const ibMcpTool* tool = ibFindMcpTool(ibString(wxT("predefined_add")));
		ASSERT_NE(tool, nullptr);
		ibDataNode params, result;
		params.SetValue(ibT("id"), (std::int32_t)object->GetMetaId());
		params.SetValue(ibT("name"), name);
		params.SetValue(ibT("code"), code);
		auto values = std::make_shared<ibDataNode>();
		values->SetValue(attribute, value);
		params.AddField(ibT("values"), ibDataValue::Child(values));
		if (sections)
			params.AddField(ibT("lines"), ibDataValue::Child(sections));
		ibString why;
		ASSERT_TRUE(tool->Call(params, result, why)) << why.ToStdString();
	}

	// The chart of analytics (one kind, a string), the chart of accounts (Settlements - both sides, by counterparty),
	// the register over it: one-sided, or naming both accounts on a line where the fixture says so.
	void Declare()
	{
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		document = cfg->CreateMetaObject(g_metaDocumentCLSID, root, false);
		ASSERT_NE(document, nullptr);
		document->SetName(wxT("Operation"));
		analytics = dynamic_cast<ibValueMetaObjectChartOfCharacteristicTypes*>(
			cfg->CreateMetaObject(g_metaChartOfCharacteristicTypesCLSID, root, false));
		ASSERT_NE(analytics, nullptr);
		analytics->SetName(wxT("Analytics"));
		chart = dynamic_cast<ibValueMetaObjectChartOfAccounts*>(cfg->CreateMetaObject(g_metaChartOfAccountsCLSID, root, false));
		ASSERT_NE(chart, nullptr);
		chart->SetName(wxT("Accounts"));
		ASSERT_NO_FATAL_FAILURE(Bind(chart, chart->GetChartOfCharacteristicTypes()->GetName(), analytics));

		reg = dynamic_cast<ibValueMetaObjectAccountingRegister*>(cfg->CreateMetaObject(g_metaAccountingRegisterCLSID, root, false));
		ASSERT_NE(reg, nullptr);
		reg->SetName(wxT("Ledger"));
		ASSERT_TRUE(reg->GetProperty(ibT("Correspondence"))->SetNodeValue(ibDataValue::Bool(correspondence)));
		ASSERT_NO_FATAL_FAILURE(Bind(reg, ibString(wxT("ChartOfAccounts")), chart));
		auto* amount = dynamic_cast<ibValueMetaObjectResource*>(cfg->CreateMetaObject(g_metaResourceCLSID, reg, false));
		ASSERT_NE(amount, nullptr);
		amount->SetName(wxT("Amount"));
		amount->GetTypeDesc().SetNumber(15, 2);
		reg->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
			reference_to_clsid(document->GetAppMetaId(), clsid_metaclass(document->GetClassType())));
		ASSERT_TRUE(cfg->RunDatabase());
		ASSERT_EQ(reg->IsCorrespondence(), correspondence);
		ASSERT_GT(reg->GetAccountDimensionCount(), 0u);

		ASSERT_NO_FATAL_FAILURE(Predefine(analytics, wxT("Counterparty"), wxT("1"), wxT("Type"), wxT("String")));
		auto line = std::make_shared<ibDataNode>();
		line->SetValue(ibT("AccountDimensionKind"), ibString(wxT("Counterparty")));
		auto sections = std::make_shared<ibDataNode>();
		ASSERT_NE(chart->GetAccountDimensionKindsTable(), nullptr);
		sections->AddField(chart->GetAccountDimensionKindsTable()->GetName(), ibDataValue::Array({ ibDataValue::Child(line) }));
		ASSERT_NO_FATAL_FAILURE(Predefine(chart, wxT("Settlements"), wxT("60"), wxT("AccountType"), wxT("ActivePassive"), sections));
	}

	void Apply()
	{
		const ibSchemaSnapshot snapshot = cfg->BuildSchemaSnapshot();
		ibRestructureInfo report;
		ASSERT_EQ(DiffSnapshots(nullptr, snapshot, nullptr, &report), 1);
		ASSERT_FALSE(report.HasErrors());
		if (db_query->IsActiveTransaction())
			db_query->Commit();
		ibSchemaBuilder(nullptr).Flush();
		if (db_query->IsActiveTransaction())
			db_query->Commit();

		// The totals' row is known by a hash of its many keys, and SQLite, which runs in tests alone, digests none: its
		// trigger names the keys themselves, and the index it asks for is made here (as AcceptanceAccumulation makes it).
		for (const ibSchemaTable& table : snapshot.Tables()) {
			if (!table.m_derived)
				continue;
			const ibMaterializeSpec render = table.m_materialize.ToRenderSpec(table.m_name);
			ibString keys = render.m_periodColumn;
			if (!render.m_periodUnitColumn.IsEmpty())
				keys += ibT(", ") + render.m_periodUnitColumn;
			for (const ibString& field : render.m_keyColumns)
				keys += ibT(", ") + field;
			db->RunQuery(wxT("%s"), wxT("CREATE UNIQUE INDEX ") + table.m_name + wxT("_KEYS ON ") + table.m_name + wxT(" (") + keys + wxT(")"));
		}
	}

	ibValue Reference(const ibValueMetaObject* object, const ibGuid& guid) const
	{
		return ibValue(ibValueReferenceDataObject::Create(cfg.get(), object->GetAppMetaId(), guid));
	}

	// One entry on Settlements, by the counterparty.
	void Post(ibAccountingRecordType side, const ibString& counterparty, int amount)
	{
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(reg->GetQueryable());
		q.SetValue(reg->GetRegisterActive()->GetQueryColumn(), ibValue(true));
		q.SetValue(reg->GetRegisterPeriod()->GetQueryColumn(), ibValue(ibDateTime(2026, 3, 10 + lines, 12, 0, 0)));
		q.SetValue(reg->GetRegisterRecorder()->GetQueryColumn(), Reference(document, ibGuid(ibGuid::newGuid())));
		q.SetValue(reg->GetRegisterLineNumber()->GetQueryColumn(), ibValue(ibNumber(1)));
		q.SetValue(reg->GetRegisterRecordType()->GetQueryColumn(),
			ibValue::CreateEnumObject<ibValueEnumAccountingRegisterRecordType>(side));
		q.SetValue(reg->GetRegisterAccount()->GetQueryColumn(),
			Reference(chart, chart->FindPredefinedValue(ibString(wxT("Settlements")))->m_guid));
		q.SetValue(reg->GetAccountDimensionKindSlot(/*creditSide*/ false, 0)->GetQueryColumn(),
			Reference(analytics, analytics->FindPredefinedValue(ibString(wxT("Counterparty")))->m_guid));
		q.SetValue(reg->GetAccountDimensionSlot(/*creditSide*/ false, 0)->GetQueryColumn(), ibValue(counterparty));
		q.SetValue(reg->GetResourceArrayObject().front()->GetQueryColumn(), ibValue(ibNumber(amount)));
		ASSERT_TRUE(q.Insert());
		++lines;
	}

	// One line of a correspondence register: Settlements to Settlements, from one counterparty to another.
	void PostPair(const ibValue& recorder, const ibDateTime& at, int line, const ibString& debit, const ibString& credit, int amount)
	{
		const ibValue settlements = Reference(chart, chart->FindPredefinedValue(ibString(wxT("Settlements")))->m_guid);
		const ibValue counterparty = Reference(analytics, analytics->FindPredefinedValue(ibString(wxT("Counterparty")))->m_guid);
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(reg->GetQueryable());
		q.SetValue(reg->GetRegisterActive()->GetQueryColumn(), ibValue(true));
		q.SetValue(reg->GetRegisterPeriod()->GetQueryColumn(), ibValue(at));
		q.SetValue(reg->GetRegisterRecorder()->GetQueryColumn(), recorder);
		q.SetValue(reg->GetRegisterLineNumber()->GetQueryColumn(), ibValue(ibNumber(line)));
		q.SetValue(reg->GetRegisterAccount()->GetQueryColumn(), settlements);
		q.SetValue(reg->GetRegisterAccountCr()->GetQueryColumn(), settlements);
		for (const bool creditSide : { false, true }) {
			q.SetValue(reg->GetAccountDimensionKindSlot(creditSide, 0)->GetQueryColumn(), counterparty);
			q.SetValue(reg->GetAccountDimensionSlot(creditSide, 0)->GetQueryColumn(), ibValue(creditSide ? credit : debit));
		}
		q.SetValue(reg->GetResourceArrayObject().front()->GetQueryColumn(), ibValue(ibNumber(amount)));
		ASSERT_TRUE(q.Insert());
	}

	// The answer of a query, each row as its outputs by name.
	std::vector<std::map<ibString, ibValue>> Rows(const ibString& text, const std::vector<ibString>& outputs,
		const std::map<ibString, ibValue>& params = {}) const
	{
		const ibSourceMetaDataScope application(cfg.get());
		std::vector<std::map<ibString, ibValue>> out;
		const std::vector<ibQueryLowering::ibQueryPackageResult> answers =
			ibQueryLowering::ExecutePackage(ibQueryParser().ParsePackage(text), params);
		if (answers.empty() || answers.back().m_result == nullptr) {
			ADD_FAILURE() << "no answer: " << text.ToStdString();
			return out;
		}
		while (answers.back().m_result->Next()) {
			std::map<ibString, ibValue>& row = out.emplace_back();
			for (const ibString& output : outputs)
				row[output] = AnswerOf(answers.back(), output);
		}
		return out;
	}

	// The rows of a query of three outputs: Who, Dr, Cr.
	std::vector<std::pair<ibString, Sides>> Ask(const ibString& text) const
	{
		const ibSourceMetaDataScope application(cfg.get());
		std::vector<std::pair<ibString, Sides>> out;
		const std::vector<ibQueryLowering::ibQueryPackageResult> answers =
			ibQueryLowering::ExecutePackage(ibQueryParser().ParsePackage(text), {});
		if (answers.empty() || answers.back().m_result == nullptr)
			return out;
		while (answers.back().m_result->Next())
			out.emplace_back(AnswerOf(answers.back(), wxT("Who")).GetString(),
				Sides{ AnswerOf(answers.back(), wxT("Dr")).GetNumber(), AnswerOf(answers.back(), wxT("Cr")).GetNumber() });
		return out;
	}
};

void ExpectSides(const Sides& got, int debit, int credit, const std::string& where)
{
	EXPECT_EQ(0, got.m_debit.Compare(ibNumber(debit))) << where << ": debit " << got.m_debit.ToString();
	EXPECT_EQ(0, got.m_credit.Compare(ibNumber(credit))) << where << ": credit " << got.m_credit.ToString();
}

// The same application, its register naming both accounts on a line.
struct AccountingCorrespondence : AccountingReadings {
	AccountingCorrespondence() { correspondence = true; }
};

ibString Day(const ibValue& period)
{
	return period.GetDate().Format(wxT("%Y-%m-%d"));
}

} // namespace

TEST_F(AccountingReadings, AnExpandedBalanceIsMadeAtTheLevelItIsAskedAt)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));

	// By the counterparty: each on its own side.
	std::map<ibString, Sides> named;
	for (const auto& row : Ask(wxT("SELECT L.AccountDimension1 AS Who, L.AmountBalanceDr AS Dr, L.AmountBalanceCr AS Cr ")
	                           wxT("FROM AccountingRegister.Ledger.Balance() AS L")))
		named[row.first] = row.second;
	ASSERT_EQ(named.size(), 2u);
	ExpectSides(named[wxT("Owes us")], 100, 0, "the one who owes");
	ExpectSides(named[wxT("We owe")], 0, 40, "the one who is owed");

	// By the account alone: one row, one side — whichever table is asked.
	for (const ibString& text : {
		ibString(wxT("SELECT L.Account.Code AS Who, L.AmountBalanceDr AS Dr, L.AmountBalanceCr AS Cr ")
		         wxT("FROM AccountingRegister.Ledger.Balance() AS L")),
		ibString(wxT("SELECT L.Account.Code AS Who, L.AmountClosingBalanceDr AS Dr, L.AmountClosingBalanceCr AS Cr ")
		         wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers() AS L")) }) {
		const std::vector<std::pair<ibString, Sides>> rows = Ask(text);
		ASSERT_EQ(rows.size(), 1u) << text.ToStdString();
		ExpectSides(rows.front().second, 60, 0, text.ToStdString());
	}

	// A turnover has both sides at any level: nothing is netted.
	const std::vector<std::pair<ibString, Sides>> turnovers = Ask(
		wxT("SELECT L.Account.Code AS Who, L.AmountTurnoverDr AS Dr, L.AmountTurnoverCr AS Cr ")
		wxT("FROM AccountingRegister.Ledger.Turnovers() AS L"));
	ASSERT_EQ(turnovers.size(), 1u);
	ExpectSides(turnovers.front().second, 100, 40, "the turnovers");
}

TEST_F(AccountingReadings, ExpandedBalance_ByTheAccountAlone_SplitsByCounterparty)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));

	// By the account alone: the folded pair nets the two, the expanded one keeps each on its side.
	for (const ibString& text : {
		ibString(wxT("SELECT L.Account.Code AS Who, L.AmountExpandedBalanceDr AS Dr, L.AmountExpandedBalanceCr AS Cr ")
		         wxT("FROM AccountingRegister.Ledger.Balance() AS L")),
		ibString(wxT("SELECT L.Account.Code AS Who, L.AmountClosingExpandedBalanceDr AS Dr, L.AmountClosingExpandedBalanceCr AS Cr ")
		         wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers() AS L")) }) {
		const std::vector<std::pair<ibString, Sides>> rows = Ask(text);
		ASSERT_EQ(rows.size(), 1u) << text.ToStdString();
		ExpectSides(rows.front().second, 100, 40, text.ToStdString());
	}

	// …beside the folded pair of the same row, which stays what it was.
	const std::vector<std::map<ibString, ibValue>> both = Rows(
		wxT("SELECT L.AmountBalanceDr AS Dr, L.AmountBalanceCr AS Cr, L.AmountExpandedBalanceDr AS WideDr, L.AmountExpandedBalanceCr AS WideCr ")
		wxT("FROM AccountingRegister.Ledger.Balance() AS L"), { wxT("Dr"), wxT("Cr"), wxT("WideDr"), wxT("WideCr") });
	ASSERT_EQ(both.size(), 1u);
	EXPECT_EQ(0, both.front().at(wxT("Dr")).GetNumber().Compare(ibNumber(60)));
	EXPECT_EQ(0, both.front().at(wxT("Cr")).GetNumber().Compare(ibNumber(0)));
	EXPECT_EQ(0, both.front().at(wxT("WideDr")).GetNumber().Compare(ibNumber(100)));
	EXPECT_EQ(0, both.front().at(wxT("WideCr")).GetNumber().Compare(ibNumber(40)));

	// By the counterparty a row is one key: the pair is the folded one.
	std::map<ibString, Sides> named;
	for (const auto& row : Ask(wxT("SELECT L.AccountDimension1 AS Who, L.AmountExpandedBalanceDr AS Dr, L.AmountExpandedBalanceCr AS Cr ")
	                           wxT("FROM AccountingRegister.Ledger.Balance() AS L")))
		named[row.first] = row.second;
	ASSERT_EQ(named.size(), 2u);
	ExpectSides(named[wxT("Owes us")], 100, 0, "the one who owes");
	ExpectSides(named[wxT("We owe")], 0, 40, "the one who is owed");
}

TEST_F(AccountingReadings, ExpandedBalance_KeysThatNetToNothing_AreStillARow)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 100));

	// Folded, the account stands at nothing and is no row.
	EXPECT_TRUE(Ask(wxT("SELECT L.Account.Code AS Who, L.AmountBalanceDr AS Dr, L.AmountBalanceCr AS Cr ")
	                wxT("FROM AccountingRegister.Ledger.Balance() AS L")).empty());

	// Expanded, it holds 100 on each side.
	for (const ibString& text : {
		ibString(wxT("SELECT L.Account.Code AS Who, L.AmountExpandedBalanceDr AS Dr, L.AmountExpandedBalanceCr AS Cr ")
		         wxT("FROM AccountingRegister.Ledger.Balance() AS L")),
		ibString(wxT("SELECT L.Account.Code AS Who, L.AmountClosingExpandedBalanceDr AS Dr, L.AmountClosingExpandedBalanceCr AS Cr ")
		         wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, ) AS L")) }) {
		const std::vector<std::map<ibString, ibValue>> rows = Rows(text, { wxT("Who"), wxT("Dr"), wxT("Cr") },
			{ { wxT("From"), ibValue(ibDateTime(2026, 4, 1, 0, 0, 0)) } });
		ASSERT_EQ(rows.size(), 1u) << text.ToStdString();
		EXPECT_EQ(rows.front().at(wxT("Who")).GetString().ToStdString(), "60") << text.ToStdString();
		EXPECT_EQ(0, rows.front().at(wxT("Dr")).GetNumber().Compare(ibNumber(100))) << text.ToStdString();
		EXPECT_EQ(0, rows.front().at(wxT("Cr")).GetNumber().Compare(ibNumber(100))) << text.ToStdString();
	}
}

TEST_F(AccountingReadings, ExpandedBalance_OpeningAndClosing_WholeAndByRecorder)
{
	if (!ready) return;
	// 10 March: one is shipped 100. 11 March: another ships us 40. 12 March: we pay that one 70, and now it owes 30.
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("We owe"), 70));

	const std::vector<ibString> outputs = { wxT("OpenDr"), wxT("OpenCr"), wxT("CloseDr"), wxT("CloseCr") };
	const ibString figures =
		wxT("L.AmountOpeningExpandedBalanceDr AS OpenDr, L.AmountOpeningExpandedBalanceCr AS OpenCr, ")
		wxT("L.AmountClosingExpandedBalanceDr AS CloseDr, L.AmountClosingExpandedBalanceCr AS CloseCr ");
	const auto expectRow = [](const std::map<ibString, ibValue>& row, int openDr, int openCr, int closeDr, int closeCr,
		const std::string& where) {
		EXPECT_EQ(0, row.at(wxT("OpenDr")).GetNumber().Compare(ibNumber(openDr))) << where << ": " << row.at(wxT("OpenDr")).GetNumber().ToString();
		EXPECT_EQ(0, row.at(wxT("OpenCr")).GetNumber().Compare(ibNumber(openCr))) << where << ": " << row.at(wxT("OpenCr")).GetNumber().ToString();
		EXPECT_EQ(0, row.at(wxT("CloseDr")).GetNumber().Compare(ibNumber(closeDr))) << where << ": " << row.at(wxT("CloseDr")).GetNumber().ToString();
		EXPECT_EQ(0, row.at(wxT("CloseCr")).GetNumber().Compare(ibNumber(closeCr))) << where << ": " << row.at(wxT("CloseCr")).GetNumber().ToString();
	};

	// The interval whole, from the morning of the 12th: it opens with 100 owed to us and 40 owed by us, and closes
	// with both counterparties on the debit.
	{
		const std::vector<std::map<ibString, ibValue>> rows = Rows(
			wxT("SELECT ") + figures + wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, ) AS L"), outputs,
			{ { wxT("From"), ibValue(ibDateTime(2026, 3, 12, 0, 0, 0)) } });
		ASSERT_EQ(rows.size(), 1u);
		expectRow(rows.front(), 100, 40, 130, 0, "the interval whole");
	}

	// By document: each row opens where the one before it closed, and the counterparty a document did not touch
	// still stands in its row.
	{
		const std::vector<std::map<ibString, ibValue>> rows = Rows(
			wxT("SELECT ") + figures + wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers(, , Recorder) AS L ORDER BY L.Period"),
			outputs);
		ASSERT_EQ(rows.size(), 3u);
		expectRow(rows[0], 0, 0, 100, 0, "the shipment");
		expectRow(rows[1], 100, 0, 100, 40, "the receipt");
		expectRow(rows[2], 100, 40, 130, 0, "the payment");
	}

	// By month, read by the account: one row, the month's own edges.
	{
		const std::vector<std::map<ibString, ibValue>> rows = Rows(
			wxT("SELECT L.Account AS Account, ") + figures
			+ wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, &To, Month) AS L"), outputs,
			{ { wxT("From"), ibValue(ibDateTime(2026, 3, 1, 0, 0, 0)) }, { wxT("To"), ibValue(ibDateTime(2026, 3, 31, 23, 59, 59)) } });
		ASSERT_EQ(rows.size(), 1u);
		expectRow(rows.front(), 0, 0, 130, 0, "March");
	}
}

TEST_F(AccountingReadings, ExpandedBalance_AKeyThatClosesAtNothing_StillOpensTheInterval)
{
	if (!ready) return;
	// 10 March: one is shipped 100. 11 March: it pays the 100. 12 March: another ships us 40.
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));

	// From the morning of the 11th, by the account: the interval opens with the 100 of a key that ends it at zero.
	const std::vector<ibString> outputs = { wxT("OpenDr"), wxT("OpenCr"), wxT("CloseDr"), wxT("CloseCr") };
	const std::vector<std::map<ibString, ibValue>> rows = Rows(
		wxT("SELECT L.Account AS Account, L.AmountOpeningExpandedBalanceDr AS OpenDr, L.AmountOpeningExpandedBalanceCr AS OpenCr, ")
		wxT("L.AmountClosingExpandedBalanceDr AS CloseDr, L.AmountClosingExpandedBalanceCr AS CloseCr ")
		wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, ) AS L"), outputs,
		{ { wxT("From"), ibValue(ibDateTime(2026, 3, 11, 0, 0, 0)) } });
	ASSERT_EQ(rows.size(), 1u);
	EXPECT_EQ(0, rows.front().at(wxT("OpenDr")).GetNumber().Compare(ibNumber(100))) << rows.front().at(wxT("OpenDr")).GetNumber().ToString();
	EXPECT_EQ(0, rows.front().at(wxT("OpenCr")).GetNumber().Compare(ibNumber(0))) << rows.front().at(wxT("OpenCr")).GetNumber().ToString();
	EXPECT_EQ(0, rows.front().at(wxT("CloseDr")).GetNumber().Compare(ibNumber(0))) << rows.front().at(wxT("CloseDr")).GetNumber().ToString();
	EXPECT_EQ(0, rows.front().at(wxT("CloseCr")).GetNumber().Compare(ibNumber(40))) << rows.front().at(wxT("CloseCr")).GetNumber().ToString();
}

TEST_F(AccountingReadings, ExpandedBalance_WithTheWholeKeyNamed_IsTheRowsOwn)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));

	// Every account dimension named, and not every figure: a row is one key and splits its own balance.
	ibString text(wxT("SELECT L.AccountDimension1 AS Who, L.AmountExpandedBalanceDr AS Dr, L.AmountExpandedBalanceCr AS Cr"));
	for (unsigned int no = 2; no <= reg->GetAccountDimensionCount(); no++)
		text += ibString::Format(ibT(", L.AccountDimension%u AS Slot%u"), no, no);
	std::map<ibString, Sides> named;
	for (const auto& row : Ask(text + ibT(" FROM AccountingRegister.Ledger.Balance() AS L")))
		named[row.first] = row.second;
	ASSERT_EQ(named.size(), 2u);
	ExpectSides(named[wxT("Owes us")], 100, 0, "the one who owes");
	ExpectSides(named[wxT("We owe")], 0, 40, "the one who is owed");
}

TEST_F(AccountingReadings, ExpandedBalance_ByRecorderWithBoundaries_CountsADocumentOfTheLastSecond)
{
	if (!ready) return;
	// 10 March: one is shipped 100. 11 March at noon: another ships us 40. 12 March at noon: that one is paid its 40.
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("We owe"), 40));

	// The interval begins and ends in the very seconds of two documents: the beginning stands before the one, the end
	// after the other, though a boundary and its document say one and the same time.
	const ibDateTime from(2026, 3, 11, 12, 0, 0), to(2026, 3, 12, 12, 0, 0);
	const std::vector<std::map<ibString, ibValue>> rows = Rows(
		wxT("SELECT L.Period AS At, L.Recorder AS Doc, L.AmountOpeningExpandedBalanceDr AS OpenDr, L.AmountOpeningExpandedBalanceCr AS OpenCr, ")
		wxT("L.AmountClosingExpandedBalanceDr AS CloseDr, L.AmountClosingExpandedBalanceCr AS CloseCr ")
		wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, &To, Recorder, MovementsAndBoundaries) AS L"),
		{ wxT("At"), wxT("Doc"), wxT("OpenDr"), wxT("OpenCr"), wxT("CloseDr"), wxT("CloseCr") },
		{ { wxT("From"), ibValue(from) }, { wxT("To"), ibValue(to) } });
	ASSERT_EQ(rows.size(), 4u);
	for (const std::map<ibString, ibValue>& row : rows) {
		const bool first = row.at(wxT("At")).GetDate() == from, document = !row.at(wxT("Doc")).IsEmpty();
		const std::string where = std::string(first ? "the first second, " : "the last second, ") + (document ? "the document" : "the boundary");
		const int openCr  = !first && document ? 40 : 0;   // what the document of the last second pays off
		const int closeCr = first && document ? 40 : 0;    // what the document of the first second brings
		EXPECT_EQ(0, row.at(wxT("OpenDr")).GetNumber().Compare(ibNumber(100))) << where << ": " << row.at(wxT("OpenDr")).GetNumber().ToString();
		EXPECT_EQ(0, row.at(wxT("OpenCr")).GetNumber().Compare(ibNumber(openCr))) << where << ": " << row.at(wxT("OpenCr")).GetNumber().ToString();
		EXPECT_EQ(0, row.at(wxT("CloseDr")).GetNumber().Compare(ibNumber(100))) << where << ": " << row.at(wxT("CloseDr")).GetNumber().ToString();
		EXPECT_EQ(0, row.at(wxT("CloseCr")).GetNumber().Compare(ibNumber(closeCr))) << where << ": " << row.at(wxT("CloseCr")).GetNumber().ToString();
	}
}

TEST_F(AccountingReadings, ExpandedBalance_BoundariesOfKeysThatNetToNothing_AreStillRows)
{
	if (!ready) return;
	// 10 and 11 March: 100 on each side. 12 March: 10 more shipped.
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 10));

	const auto ask = [&](const ibString& fill) {
		return Rows(wxT("SELECT L.Recorder AS Doc, L.AmountOpeningExpandedBalanceDr AS OpenDr, L.AmountClosingExpandedBalanceDr AS CloseDr, ")
			wxT("L.AmountClosingExpandedBalanceCr AS CloseCr FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, &To, Recorder, ")
			+ fill + wxT(") AS L ORDER BY L.Period"),
			{ wxT("Doc"), wxT("OpenDr"), wxT("CloseDr"), wxT("CloseCr") },
			{ { wxT("From"), ibValue(ibDateTime(2026, 3, 12, 0, 0, 0)) }, { wxT("To"), ibValue(ibDateTime(2026, 3, 12, 23, 59, 59)) } });
	};
	EXPECT_EQ(ask(wxT("Movements")).size(), 1u);

	// The account enters at nothing folded, and with 100 and 100 expanded: the interval opens with them.
	const std::vector<std::map<ibString, ibValue>> rows = ask(wxT("MovementsAndBoundaries"));
	ASSERT_EQ(rows.size(), 3u);
	const int closing[] = { 100, 110, 110 };
	for (size_t i = 0; i < rows.size(); ++i) {
		EXPECT_EQ(!rows[i].at(wxT("Doc")).IsEmpty(), i == 1) << i;
		EXPECT_EQ(0, rows[i].at(wxT("OpenDr")).GetNumber().Compare(ibNumber(i == 2 ? 110 : 100))) << i << ": " << rows[i].at(wxT("OpenDr")).GetNumber().ToString();
		EXPECT_EQ(0, rows[i].at(wxT("CloseDr")).GetNumber().Compare(ibNumber(closing[i]))) << i << ": " << rows[i].at(wxT("CloseDr")).GetNumber().ToString();
		EXPECT_EQ(0, rows[i].at(wxT("CloseCr")).GetNumber().Compare(ibNumber(100))) << i << ": " << rows[i].at(wxT("CloseCr")).GetNumber().ToString();
	}
}

TEST_F(AccountingReadings, BalanceAndTurnovers_AKeySettledBeforeTheInterval_IsNoRow)
{
	if (!ready) return;
	// 10 and 11 March: shipped 100 and paid. 12 March: another ships us 40.
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));

	// April, by the counterparty: the settled one has no balance at either edge and nothing moved.
	const std::map<ibString, ibValue> april = { { wxT("From"), ibValue(ibDateTime(2026, 4, 1, 0, 0, 0)) }, { wxT("To"), ibValue(ibDateTime(2026, 4, 30, 23, 59, 59)) } };
	const std::vector<std::map<ibString, ibValue>> rows = Rows(
		wxT("SELECT L.AccountDimension1 AS Who, L.AmountClosingBalanceCr AS CloseCr ")
		wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, &To) AS L"), { wxT("Who"), wxT("CloseCr") }, april);
	ASSERT_EQ(rows.size(), 1u);
	EXPECT_EQ(rows.front().at(wxT("Who")).GetString().ToStdString(), "We owe");
	EXPECT_EQ(0, rows.front().at(wxT("CloseCr")).GetNumber().Compare(ibNumber(40))) << rows.front().at(wxT("CloseCr")).GetNumber().ToString();
}

TEST_F(AccountingReadings, BalanceAndTurnovers_ByRecorderWithBoundaries_OpensAndClosesTheInterval)
{
	if (!ready) return;
	// 10 March, before the interval: shipped 100. 11 March: 40 received from another. 12 March: that one is paid 70.
	// 13 March, after the interval: 10 more shipped.
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("We owe"), 70));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 10));

	const ibDateTime from(2026, 3, 11, 0, 0, 0), to(2026, 3, 12, 23, 59, 59);
	const std::map<ibString, ibValue> interval = { { wxT("From"), ibValue(from) }, { wxT("To"), ibValue(to) } };
	const std::vector<ibString> outputs = { wxT("At"), wxT("Doc"), wxT("OpenDr"), wxT("TurnDr"), wxT("TurnCr"), wxT("CloseDr") };
	const auto ask = [&](const ibString& fill) {
		return Rows(wxT("SELECT L.Period AS At, L.Recorder AS Doc, L.AmountOpeningBalanceDr AS OpenDr, L.AmountTurnoverDr AS TurnDr, ")
			wxT("L.AmountTurnoverCr AS TurnCr, L.AmountClosingBalanceDr AS CloseDr ")
			wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, &To, Recorder") + fill + wxT(") AS L ORDER BY L.Period"),
			outputs, interval);
	};
	const auto expectRow = [](const std::map<ibString, ibValue>& row, bool document, int openDr, int turnDr, int turnCr, int closeDr,
		const std::string& where) {
		EXPECT_EQ(!row.at(wxT("Doc")).IsEmpty(), document) << where;
		EXPECT_EQ(0, row.at(wxT("OpenDr")).GetNumber().Compare(ibNumber(openDr))) << where << ": opens " << row.at(wxT("OpenDr")).GetNumber().ToString();
		EXPECT_EQ(0, row.at(wxT("TurnDr")).GetNumber().Compare(ibNumber(turnDr))) << where << ": debit " << row.at(wxT("TurnDr")).GetNumber().ToString();
		EXPECT_EQ(0, row.at(wxT("TurnCr")).GetNumber().Compare(ibNumber(turnCr))) << where << ": credit " << row.at(wxT("TurnCr")).GetNumber().ToString();
		EXPECT_EQ(0, row.at(wxT("CloseDr")).GetNumber().Compare(ibNumber(closeDr))) << where << ": closes " << row.at(wxT("CloseDr")).GetNumber().ToString();
	};

	// The movements alone, named or left out: a row a document.
	for (const ibString& fill : { ibString(), ibString(wxT(", Movements")) }) {
		const std::vector<std::map<ibString, ibValue>> rows = ask(fill);
		ASSERT_EQ(rows.size(), 2u) << fill.ToStdString();
		expectRow(rows[0], true, 100, 0, 40, 60, "the receipt");
		expectRow(rows[1], true, 60, 70, 0, 130, "the payment");
	}

	// With the boundaries: the interval opens with what was carried in and closes with what is carried out.
	const std::vector<std::map<ibString, ibValue>> rows = ask(wxT(", MovementsAndBoundaries"));
	ASSERT_EQ(rows.size(), 4u);
	expectRow(rows[0], false, 100, 0, 0, 100, "the beginning");
	EXPECT_TRUE(rows[0].at(wxT("At")).GetDate() == from);
	expectRow(rows[1], true, 100, 0, 40, 60, "the receipt");
	expectRow(rows[2], true, 60, 70, 0, 130, "the payment");
	expectRow(rows[3], false, 130, 0, 0, 130, "the end");
	EXPECT_TRUE(rows[3].at(wxT("At")).GetDate() == to);

	// By month the word changes nothing: one row, March.
	for (const ibString& fill : { ibString(wxT(", Movements")), ibString(wxT(", MovementsAndBoundaries")) }) {
		const std::vector<std::map<ibString, ibValue>> months = Rows(
			wxT("SELECT L.Period AS At, L.AmountClosingBalanceDr AS CloseDr ")
			wxT("FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, &To, Month") + fill + wxT(") AS L"),
			{ wxT("At"), wxT("CloseDr") }, interval);
		ASSERT_EQ(months.size(), 1u) << fill.ToStdString();
		EXPECT_EQ(0, months.front().at(wxT("CloseDr")).GetNumber().Compare(ibNumber(130))) << fill.ToStdString();
	}
}

TEST_F(AccountingReadings, ByKind_AConditionOverIsNullOfTheDimension_KeepsItsRows)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT(""), 10));   // nobody named

	const std::map<ibString, ibValue> kind = { { wxT("Kind"),
		Reference(analytics, analytics->FindPredefinedValue(ibString(wxT("Counterparty")))->m_guid) } };
	for (const ibString& dimension : { ibString(wxT("ISNULL(L.AccountDimension1, \"\")")),
	                                   ibString(wxT("ISNULL(ISNULL(L.AccountDimension1, L.AccountDimension1), \"\")")) }) {
		SCOPED_TRACE(dimension.ToStdString());
		const ibString text = wxT("SELECT L.AccountDimension1 AS Who FROM AccountingRegister.Ledger.Balance(, , &Kind, ) AS L WHERE ") + dimension;
		EXPECT_EQ(Rows(text + wxT(" = \"\""), { wxT("Who") }, kind).size(), 1u);
		EXPECT_EQ(Rows(text + wxT(" <> \"\""), { wxT("Who") }, kind).size(), 2u);
	}
}

TEST_F(AccountingCorrespondence, DrCrTurnovers_ByRecorderRecordAndMonth_CutAsAsked)
{
	if (!ready) return;
	const ibValue first  = Reference(document, ibGuid(ibGuid::newGuid()));
	const ibValue second = Reference(document, ibGuid(ibGuid::newGuid()));
	const ibValue third  = Reference(document, ibGuid(ibGuid::newGuid()));
	ASSERT_NO_FATAL_FAILURE(PostPair(first,  ibDateTime(2026, 3, 10, 12, 0, 0), 1, wxT("Buyer"), wxT("Seller"), 100));
	ASSERT_NO_FATAL_FAILURE(PostPair(first,  ibDateTime(2026, 3, 10, 12, 0, 0), 2, wxT("Buyer"), wxT("Seller"), 30));
	ASSERT_NO_FATAL_FAILURE(PostPair(second, ibDateTime(2026, 3, 12, 9, 0, 0),  1, wxT("Buyer"), wxT("Seller"), 50));
	ASSERT_NO_FATAL_FAILURE(PostPair(third,  ibDateTime(2026, 4, 2, 15, 0, 0),  1, wxT("Buyer"), wxT("Seller"), 20));

	const auto expectRow = [](const std::map<ibString, ibValue>& row, const ibValue& recorder, const ibString& day, int amount,
		const std::string& where) {
		EXPECT_TRUE(row.at(wxT("Doc")).CompareValueEQ(recorder)) << where << ": another document";
		EXPECT_EQ(Day(row.at(wxT("At"))).ToStdString(), day.ToStdString()) << where;
		EXPECT_EQ(0, row.at(wxT("Amount")).GetNumber().Compare(ibNumber(amount))) << where << ": " << row.at(wxT("Amount")).GetNumber().ToString();
	};

	// A row per document: the two lines of the first are one row, dated as the document is.
	{
		std::vector<std::map<ibString, ibValue>> rows = Rows(
			wxT("SELECT T.Recorder AS Doc, T.Period AS At, T.AmountTurnover AS Amount ")
			wxT("FROM AccountingRegister.Ledger.DrCrTurnovers(, , Recorder) AS T ORDER BY T.Period"),
			{ wxT("Doc"), wxT("At"), wxT("Amount") });
		ASSERT_EQ(rows.size(), 3u);
		expectRow(rows[0], first,  wxT("2026-03-10"), 130, "the first document");
		expectRow(rows[1], second, wxT("2026-03-12"), 50,  "the second document");
		expectRow(rows[2], third,  wxT("2026-04-02"), 20,  "the third document");
	}

	// …and grouped over it by the query, the document is a key like any other.
	{
		const std::vector<std::map<ibString, ibValue>> rows = Rows(
			wxT("SELECT T.Recorder AS Doc, SUM(T.AmountTurnover) AS Amount ")
			wxT("FROM AccountingRegister.Ledger.DrCrTurnovers(, , Recorder) AS T GROUP BY T.Recorder"),
			{ wxT("Doc"), wxT("Amount") });
		ASSERT_EQ(rows.size(), 3u);
		int matched = 0;
		for (const auto& row : rows)
			if (row.at(wxT("Doc")).CompareValueEQ(first)) {
				EXPECT_EQ(0, row.at(wxT("Amount")).GetNumber().Compare(ibNumber(130)));
				++matched;
			}
		EXPECT_EQ(matched, 1);
	}

	// A row per line, with its number.
	{
		const std::vector<std::map<ibString, ibValue>> rows = Rows(
			wxT("SELECT T.Recorder AS Doc, T.Period AS At, T.LineNumber AS Line, T.AmountTurnover AS Amount ")
			wxT("FROM AccountingRegister.Ledger.DrCrTurnovers(, , Record) AS T ORDER BY T.Period, T.LineNumber"),
			{ wxT("Doc"), wxT("At"), wxT("Line"), wxT("Amount") });
		ASSERT_EQ(rows.size(), 4u);
		expectRow(rows[0], first, wxT("2026-03-10"), 100, "the first line");
		expectRow(rows[1], first, wxT("2026-03-10"), 30,  "the second line");
		EXPECT_EQ(0, rows[0].at(wxT("Line")).GetNumber().Compare(ibNumber(1)));
		EXPECT_EQ(0, rows[1].at(wxT("Line")).GetNumber().Compare(ibNumber(2)));
	}

	// A row per month and pair.
	{
		const std::vector<std::map<ibString, ibValue>> rows = Rows(
			wxT("SELECT T.Period AS At, T.AmountTurnover AS Amount ")
			wxT("FROM AccountingRegister.Ledger.DrCrTurnovers(, , Month) AS T ORDER BY T.Period"),
			{ wxT("At"), wxT("Amount") });
		ASSERT_EQ(rows.size(), 2u);
		EXPECT_EQ(Day(rows[0].at(wxT("At"))).ToStdString(), "2026-03-01");
		EXPECT_EQ(0, rows[0].at(wxT("Amount")).GetNumber().Compare(ibNumber(180)));
		EXPECT_EQ(Day(rows[1].at(wxT("At"))).ToStdString(), "2026-04-01");
		EXPECT_EQ(0, rows[1].at(wxT("Amount")).GetNumber().Compare(ibNumber(20)));
	}

	// The breakdown asked BY KIND is still chosen per slot by the kind filed there, a row per document.
	{
		const ibValue counterparty = Reference(analytics, analytics->FindPredefinedValue(ibString(wxT("Counterparty")))->m_guid);
		const std::vector<std::map<ibString, ibValue>> rows = Rows(
			wxT("SELECT T.Recorder AS Doc, T.AccountDimensionDr1 AS Dr, T.AccountDimensionCr1 AS Cr, T.AmountTurnover AS Amount ")
			wxT("FROM AccountingRegister.Ledger.DrCrTurnovers(, , Recorder, , &Kind, , &Kind) AS T ORDER BY T.Period"),
			{ wxT("Doc"), wxT("Dr"), wxT("Cr"), wxT("Amount") }, { { wxT("Kind"), counterparty } });
		ASSERT_EQ(rows.size(), 3u);
		EXPECT_TRUE(rows[0].at(wxT("Doc")).CompareValueEQ(first));
		EXPECT_EQ(rows[0].at(wxT("Dr")).GetString().ToStdString(), "Buyer");
		EXPECT_EQ(rows[0].at(wxT("Cr")).GetString().ToStdString(), "Seller");
		EXPECT_EQ(0, rows[0].at(wxT("Amount")).GetNumber().Compare(ibNumber(130)));
	}

	// Without a periodicity the interval is one row, and has no date.
	EXPECT_EQ(Rows(wxT("SELECT T.AmountTurnover AS Amount FROM AccountingRegister.Ledger.DrCrTurnovers() AS T"),
		{ wxT("Amount") }).size(), 1u);
}

// The script's door reads the same call (ibAcctParseCall) and the same companion, ended as rows rather than as a relation.
TEST_F(AccountingCorrespondence, DrCrTurnovers_ComputedRowsByRecorder_OneRowPerDocument)
{
	if (!ready) return;
	const ibValue first  = Reference(document, ibGuid(ibGuid::newGuid()));
	const ibValue second = Reference(document, ibGuid(ibGuid::newGuid()));
	ASSERT_NO_FATAL_FAILURE(PostPair(first,  ibDateTime(2026, 3, 10, 12, 0, 0), 1, wxT("Buyer"), wxT("Seller"), 100));
	ASSERT_NO_FATAL_FAILURE(PostPair(first,  ibDateTime(2026, 3, 10, 12, 0, 0), 2, wxT("Buyer"), wxT("Seller"), 30));
	ASSERT_NO_FATAL_FAILURE(PostPair(second, ibDateTime(2026, 3, 12, 9, 0, 0),  1, wxT("Buyer"), wxT("Seller"), 50));

	const ibSourceMetaDataScope application(cfg.get());
	ibRegFold fold;
	fold.m_kind = ibRegGranularity::Recorder;
	const auto companion = std::make_shared<ibAcctDrCrTurnoverQueryable>(reg, ibRegBound(), ibRegBound(), nullptr, nullptr,
		std::vector<ibValue>{}, std::vector<ibValue>{}, nullptr, fold);
	const std::shared_ptr<const ibBackendQueryColumn> recorder = companion->ResolveColumnByName(reg->GetRegisterRecorder()->GetName());
	const std::shared_ptr<const ibBackendQueryColumn> period   = companion->ResolveColumnByName(reg->GetRegisterPeriod()->GetName());
	ASSERT_NE(recorder, nullptr) << "the table publishes no Recorder";
	ASSERT_NE(period, nullptr) << "the table publishes no Period";

	const ibQueryRamTable table = companion->ComputeRows({});
	std::map<ibString, int> amountOn;
	for (long row = 0; row < table.RowCount(); ++row) {
		const ibValue doc = table.GetCell(row, recorder->GetColumnId());
		const ibValue amount = table.GetCell(row, companion->ResolveColumnByName(wxT("AmountTurnover"))->GetColumnId());
		amountOn[Day(table.GetCell(row, period->GetColumnId()))] += static_cast<int>(amount.GetNumber().ToDouble());
		EXPECT_TRUE(doc.CompareValueEQ(Day(table.GetCell(row, period->GetColumnId())) == wxT("2026-03-10") ? first : second));
	}
	EXPECT_EQ(table.RowCount(), 2);
	EXPECT_EQ(amountOn[wxT("2026-03-10")], 130);
	EXPECT_EQ(amountOn[wxT("2026-03-12")], 50);
}

// The manager's `Select(Parent, Filter)`, as a script calls it: the accounts directly under the parent, not those under
// them; nothing given, every account; a field of the filter beside the parent. A field the accounts do not have is
// refused.
TEST_F(AccountingReadings, AChartsSelectGivesTheAccountsUnderTheParent)
{
	if (!ready) return;
	const auto account = [&](const ibString& code, const ibValue& parent) {
		const ibValue self = Reference(chart, ibGuid(ibGuid::newGuid()));
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(chart->GetQueryable());
		q.SetValue(chart->GetDataReference()->GetQueryColumn(), self);
		q.SetValue(chart->GetDataCode()->GetQueryColumn(), ibValue(code));
		q.SetValue(chart->GetDataDescription()->GetQueryColumn(), ibValue(code));
		q.SetValue(chart->GetDataParent()->GetQueryColumn(), parent);
		EXPECT_TRUE(q.Insert()) << code.ToStdString();
		return self;
	};
	const ibValue top = Reference(chart, ibGuid());
	const ibValue assets = account(wxT("01"), top);
	const ibValue buildings = account(wxT("01.1"), assets);
	account(wxT("01.2"), assets);
	account(wxT("01.1.1"), buildings);
	account(wxT("02"), top);

	const auto select = [&](std::vector<ibValue> args) {
		const ibCtorMetaValueType* managerType = chart->GetTypeCtor(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
		EXPECT_NE(managerType, nullptr);
		ibValue manager = managerType->CreateObject(), selection;
		std::vector<ibValue*> params;
		for (ibValue& arg : args)
			params.push_back(&arg);
		EXPECT_TRUE(manager.CallAsFunc(manager.FindMethod(wxT("Select")), selection, params.data(), static_cast<long>(params.size())));
		ibValueSelectorRecordDataObject* selector = nullptr;
		if (!selection.ConvertToValue(selector) || selector == nullptr)
			return -1;
		int count = 0;
		while (selector->Next())
			++count;
		return count;
	};
	const auto fieldIs = [](const ibString& name, const ibValue& value) {
		const ibValuePtr<ibValueStructure> filter(new ibValueStructure());
		filter->Insert(ibValue(name), value);
		return ibValue(filter);
	};

	EXPECT_EQ(select({ assets }), 2) << "the accounts directly under the parent";
	EXPECT_EQ(select({ buildings }), 1);
	const int all = select({});
	EXPECT_GE(all, 5) << "nothing given, every account";
	EXPECT_EQ(select({ ibValue() }), all) << "Undefined narrows nothing";
	EXPECT_EQ(select({ assets, fieldIs(chart->GetDataCode()->GetName(), ibValue(ibString(wxT("01.2")))) }), 1);
	EXPECT_EQ(select({ ibValue(), fieldIs(chart->GetDataCode()->GetName(), ibValue(ibString(wxT("01.1.1")))) }), 1);

	EXPECT_THROW(select({ ibValue(), fieldIs(wxT("NoSuchField"), ibValue(ibNumber(1))) }), ibCoreException);
}
