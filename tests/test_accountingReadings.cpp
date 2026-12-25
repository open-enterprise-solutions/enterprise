// =============================================================================
// OES Enterprise — the ACCOUNTING register's readings, over a register an application declares: a chart of accounts, its
// analytics, the register itself, applied as the studio applies them (DiffSnapshots), and queries in the query language.
//
// ⭐ AN EXPANDED BALANCE IS MADE AT THE LEVEL IT IS ASKED AT (#848). One counterparty owes 100, another is owed 40, on
// one account of both sides. Asked by the counterparty, the account stands 100 on the debit and 40 on the credit; asked
// by the account alone, it is one row, 60 on the debit. The rows were cut by the counterparty whether the query named it
// or not, and a trial balance showed both sides.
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
	// the one-sided register over it.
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
		ASSERT_TRUE(reg->GetProperty(ibT("Correspondence"))->SetNodeValue(ibDataValue::Bool(false)));   // a line, one account
		ASSERT_NO_FATAL_FAILURE(Bind(reg, ibString(wxT("ChartOfAccounts")), chart));
		auto* amount = dynamic_cast<ibValueMetaObjectResource*>(cfg->CreateMetaObject(g_metaResourceCLSID, reg, false));
		ASSERT_NE(amount, nullptr);
		amount->SetName(wxT("Amount"));
		amount->GetTypeDesc().SetNumber(15, 2);
		reg->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
			reference_to_clsid(document->GetAppMetaId(), clsid_metaclass(document->GetClassType())));
		ASSERT_TRUE(cfg->RunDatabase());
		ASSERT_FALSE(reg->IsCorrespondence());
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
