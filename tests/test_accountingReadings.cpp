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

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "frmserver/mcp/mcpTool.h"
#include "core/clsid.h"
#include "core/core_exception.h"   // ibCoreException - a field Select cannot narrow by
#include "core/query/queryParser.h"
#include "core/serialize/dataBuilder.h"
#include "backend/appData.h"
#include "backend/backend_type.h"   // ibBackendMetaDescriptionMemory - a property's value as its node
#include "backend/compiler/compileCode.h"
#include "backend/composition/dataComposer.h"
#include "backend/composition/drivers/tableComposeDriver.h"   // ibGroupingComposeDriver - a report's lines read back
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseMaterializeBuilder.h"   // ibMaterializeSpec - what the totals' trigger names
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/partial/accountingRegister.h"
#include "backend/metaCollection/partial/accountingRegisterEnum.h"
#include "backend/metaCollection/partial/chartOfAccounts.h"
#include "backend/metaCollection/partial/chartOfCharacteristicTypes.h"
#include "backend/metaCollection/partial/document.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/metaCollection/partial/selector/objectSelector.h"   // ibValueSelectorRecordDataObject - what Select answers
#include "backend/metaCollection/resource/metaResourceObject.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/query/queryLowering.h"
#include "backend/query/queryable.h"   // ibSourceMetaDataScope - the application a query's names resolve in
#include "backend/query/provider/database/structure/schemaBuilder.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/restructureInfo.h"
#include "backend/session/session.h"   // a set's module runs in one
#include "backend/system/value/valueMap.h"   // ibValueStructure - a filter of Select
#include "backend/system/value/valuePointInTime.h"   // an entry's moment

#include "activeMetaDataAccess.h"
#include "queryAnswer.h"
#include "queryRoad.h"   // MeasureSent - the statements a reading sent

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
	bool wages = false;            // …and two of the credit side, Wages and Bonuses, by employee
	bool flows = false;            // …and one more account, Cash: by desk, and by flow for turnovers only
	bool ownSides = false;         // …and a figure each side of an entry has its own of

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
		if (ownSides) {
			auto* quantity = dynamic_cast<ibValueMetaObjectResource*>(cfg->CreateMetaObject(g_metaResourceCLSID, reg, false));
			ASSERT_NE(quantity, nullptr);
			quantity->SetName(wxT("Quantity"));
			quantity->GetTypeDesc().SetNumber(15, 3);
		}
		reg->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
			reference_to_clsid(document->GetAppMetaId(), clsid_metaclass(document->GetClassType())));
		ASSERT_TRUE(cfg->RunDatabase());
		ASSERT_EQ(reg->IsCorrespondence(), correspondence);
		if (ownSides) {   // the tick cleared as a person clears it: the two halves of the figure are made by that
			ibDataNode params, result;
			params.SetValue(ibT("id"), (std::int32_t)reg->GetResourceArrayObject().back()->GetMetaId());
			params.SetValue(ibT("property"), ibString(wxT("Balance")));
			params.SetValue(ibT("value"), false);
			ibString why;
			ASSERT_TRUE(ibFindMcpTool(wxT("metadata_set"))->Call(params, result, why)) << why.ToStdString();
		}
		ASSERT_GT(reg->GetAccountDimensionCount(), 0u);

		ASSERT_NO_FATAL_FAILURE(Predefine(analytics, wxT("Counterparty"), wxT("1"), wxT("Type"), wxT("String")));
		auto line = std::make_shared<ibDataNode>();
		line->SetValue(ibT("AccountDimensionKind"), ibString(wxT("Counterparty")));
		auto sections = std::make_shared<ibDataNode>();
		ASSERT_NE(chart->GetAccountDimensionKindsTable(), nullptr);
		sections->AddField(chart->GetAccountDimensionKindsTable()->GetName(), ibDataValue::Array({ ibDataValue::Child(line) }));
		ASSERT_NO_FATAL_FAILURE(Predefine(chart, wxT("Settlements"), wxT("60"), wxT("AccountType"), wxT("ActivePassive"), sections));
		ASSERT_NO_FATAL_FAILURE(Predefine(chart, wxT("Advances"), wxT("62"), wxT("AccountType"), wxT("ActivePassive"), sections));
		if (wages)
			for (const auto& [name, code] : { std::pair(wxT("Wages"), wxT("66")), std::pair(wxT("Bonuses"), wxT("67")) })
				ASSERT_NO_FATAL_FAILURE(Predefine(chart, name, code, wxT("AccountType"), wxT("Passive"), sections));
		if (!flows)
			return;
		ASSERT_NO_FATAL_FAILURE(Predefine(analytics, wxT("Flow"), wxT("2"), wxT("Type"), wxT("String")));
		auto flow = std::make_shared<ibDataNode>();
		flow->SetValue(ibT("AccountDimensionKind"), ibString(wxT("Flow")));
		flow->SetValue(ibT("SummaryOnly"), true);
		auto both = std::make_shared<ibDataNode>();
		both->AddField(chart->GetAccountDimensionKindsTable()->GetName(), ibDataValue::Array({ ibDataValue::Child(line), ibDataValue::Child(flow) }));
		ASSERT_NO_FATAL_FAILURE(Predefine(chart, wxT("Cash"), wxT("30"), wxT("AccountType"), wxT("Active"), both));

		// …and one of both sides whose balance is kept by two things
		ASSERT_NO_FATAL_FAILURE(Predefine(analytics, wxT("Agreement"), wxT("3"), wxT("Type"), wxT("String")));
		auto agreement = std::make_shared<ibDataNode>();
		agreement->SetValue(ibT("AccountDimensionKind"), ibString(wxT("Agreement")));
		auto byAgreement = std::make_shared<ibDataNode>();
		byAgreement->AddField(chart->GetAccountDimensionKindsTable()->GetName(), ibDataValue::Array({ ibDataValue::Child(line), ibDataValue::Child(agreement) }));
		ASSERT_NO_FATAL_FAILURE(Predefine(chart, wxT("Deposits"), wxT("68"), wxT("AccountType"), wxT("ActivePassive"), byAgreement));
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

	ibValue Account(const ibString& name) const
	{
		return Reference(chart, chart->FindPredefinedValue(name)->m_guid);
	}

	// A document written, its row alone: what a recorder's own field is read off.
	ibValue NewDocument(const ibDateTime& when, const ibString& number) const
	{
		const auto* const written = dynamic_cast<const ibValueMetaObjectDocument*>(document);
		const ibValue ref = Reference(document, ibGuid(ibGuid::newGuid()));
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(written->GetQueryable());
		q.SetValue(written->GetDataReference()->GetQueryColumn(), ref);
		q.SetValue(written->GetDocumentDate()->GetQueryColumn(), ibValue(when));
		q.SetValue(written->GetDocumentNumber()->GetQueryColumn(), ibValue(number));
		EXPECT_TRUE(q.Insert());
		return ref;
	}

	// One entry on Settlements, or the account named, by the counterparty.
	void Post(ibAccountingRecordType side, const ibString& counterparty, int amount, const ibString& account = wxT("Settlements"))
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
			Reference(chart, chart->FindPredefinedValue(account)->m_guid));
		q.SetValue(reg->GetAccountDimensionKindSlot(/*creditSide*/ false, 0)->GetQueryColumn(),
			Reference(analytics, analytics->FindPredefinedValue(ibString(wxT("Counterparty")))->m_guid));
		q.SetValue(reg->GetAccountDimensionSlot(/*creditSide*/ false, 0)->GetQueryColumn(), ibValue(counterparty));
		q.SetValue(reg->GetResourceArrayObject().front()->GetQueryColumn(), ibValue(ibNumber(amount)));
		ASSERT_TRUE(q.Insert());
		++lines;
	}

	// One entry on Cash, by its desk and its flow; an empty flow is one nobody named.
	void PostCash(ibAccountingRecordType side, const ibString& desk, const ibString& flow, int amount)
	{
		PostByTwo(wxT("Cash"), side, desk, wxT("Flow"), flow, amount);
	}

	// One entry on an account kept by a counterparty and by one thing more.
	void PostByTwo(const ibString& account, ibAccountingRecordType side, const ibString& counterparty, const ibString& secondKind,
		const ibString& second, int amount)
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
			Reference(chart, chart->FindPredefinedValue(account)->m_guid));
		unsigned int slot = 0;
		for (const auto& [kind, value] : { std::pair(ibString(wxT("Counterparty")), counterparty), std::pair(secondKind, second) }) {
			q.SetValue(reg->GetAccountDimensionKindSlot(/*creditSide*/ false, slot)->GetQueryColumn(),
				Reference(analytics, analytics->FindPredefinedValue(kind)->m_guid));
			q.SetValue(reg->GetAccountDimensionSlot(/*creditSide*/ false, slot++)->GetQueryColumn(), ibValue(value));
		}
		q.SetValue(reg->GetResourceArrayObject().front()->GetQueryColumn(), ibValue(ibNumber(amount)));
		ASSERT_TRUE(q.Insert());
		++lines;
	}

	// One line of a correspondence register: Settlements to Settlements, or the accounts named, from one counterparty to another.
	void PostPair(const ibValue& recorder, const ibDateTime& at, int line, const ibString& debit, const ibString& credit, int amount,
		const ibString& accountDr = wxT("Settlements"), const ibString& accountCr = wxT("Settlements"))
	{
		const ibValue counterparty = Reference(analytics, analytics->FindPredefinedValue(ibString(wxT("Counterparty")))->m_guid);
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(reg->GetQueryable());
		q.SetValue(reg->GetRegisterActive()->GetQueryColumn(), ibValue(true));
		q.SetValue(reg->GetRegisterPeriod()->GetQueryColumn(), ibValue(at));
		q.SetValue(reg->GetRegisterRecorder()->GetQueryColumn(), recorder);
		q.SetValue(reg->GetRegisterLineNumber()->GetQueryColumn(), ibValue(ibNumber(line)));
		q.SetValue(reg->GetRegisterAccount()->GetQueryColumn(), Account(accountDr));
		q.SetValue(reg->GetRegisterAccountCr()->GetQueryColumn(), Account(accountCr));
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

	// The tree of a query's totals, a heading a line - its depth in dots, then `outputs`; NULL and Undefined by their names.
	std::vector<std::string> Tree(const ibString& text, const std::vector<ibString>& outputs, const std::map<ibString, ibValue>& params = {}) const
	{
		const ibSourceMetaDataScope application(cfg.get());
		const std::vector<ibQueryLowering::ibQueryPackageResult> answers =
			ibQueryLowering::ExecutePackage(ibQueryParser().ParsePackage(text), params);
		std::vector<std::string> told;
		const std::function<void(ibSelector&)> walk = [&](ibSelector& headings) {
			while (headings.Next()) {
				ibString line(wxT('.'), static_cast<size_t>(headings.Level()));
				for (const ibString& output : outputs)
					for (const ibQueryLowering::ibQueryOutputColumn& column : answers.back().m_schema)
						if (column.m_name.IsSameAs(output, false)) {
							const ibValue value = headings.GetValue(column.m_col);
							line << wxT(" ") << (value.IsNull() ? ibString(wxT("NULL")) : value.GetType() == ibValueTypes::TYPE_EMPTY ? ibString(wxT("Undefined"))
								: value.GetType() == ibValueTypes::TYPE_DATE ? value.GetDate().Format(wxT("%d")) : value.GetString());
						}
				told.push_back(line.ToStdString());
				ibSelector under = headings.Select(ibSelectKind::ibSelectKind_ByGroups);
				walk(under);
			}
		};
		ibSelector top = answers.back().m_result->Select(ibSelectKind::ibSelectKind_ByGroups);
		walk(top);
		return told;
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

// A SET WRITTEN BY ITS OWN VERB, its module's BeforeWrite run: what the handler makes of the lines is what is stored.
struct AccountingSetWritten : AccountingReadings {
	std::shared_ptr<ibSession> session;

	void TearDown() override
	{
		if (session != nullptr)
			session->ClearRoot();   // its runtime let go before the application closes
		session.reset();
		AccountingReadings::TearDown();
	}

	bool OpenSession(const ibString& moduleOfTheSet)
	{
		const_cast<ibValueMetaObjectModule*>(reg->GetObjectModule())->SetModuleText(moduleOfTheSet);
		session = std::make_shared<ibSession>(wxT("ledger"), ibSessionKind::Workspace);
		ibSessionScope bound(session.get());
		try {
			return session->CreateRoot(cfg.get()) != nullptr && session->CompileRoot();
		}
		catch (const ibBackendException& err) {
			ADD_FAILURE() << err.GetErrorDescription().ToStdString();
			return false;
		}
	}

	// One document's set: Settlements, a debit and a credit of so much, neither saying whose.
	std::string WriteSet(int debit, int credit)
	{
		const ibValuePtr<ibValueRecordSetObject> set = reg->CreateRecordSetObjectValue();
		set->SetKeyValue(reg->GetRegisterRecorder()->GetColumnId(), NewDocument(ibDateTime(2026, 3, 10, 12, 0, 0), wxT("S-1")));
		for (const auto& [side, amount] : { std::pair(eDebit, debit), std::pair(eCredit, credit) }) {
			const ibValuePtr<ibValueModelCursor::ibValueModelReturnLine> line(set->GetRowAt(set->GetItem(set->AppendRow())));
			line->SetValueByMetaId(reg->GetRegisterPeriod()->GetAppMetaId(), ibValue(ibDateTime(2026, 3, 10, 12, 0, 0)));
			line->SetValueByMetaId(reg->GetRegisterRecordType()->GetAppMetaId(), ibValue::CreateEnumObject<ibValueEnumAccountingRegisterRecordType>(side));
			line->SetValueByMetaId(reg->GetRegisterAccount()->GetAppMetaId(), Account(wxT("Settlements")));
			line->SetValueByMetaId(reg->GetResourceArrayObject().front()->GetAppMetaId(), ibValue(ibNumber(amount)));
		}
		try {
			set->WriteRecordSet(/*replace*/ true, /*clearTable*/ false);
		}
		catch (const ibCoreException& err) {
			return err.GetErrorDescription().ToStdString();
		}
		return std::string();
	}
};

// …and one figure more, which the two sides of an entry do not share.
struct AccountingOwnSides : AccountingReadings {
	AccountingOwnSides() { correspondence = true; ownSides = true; }
};

// …and one more account, a breakdown of which keeps turnovers only.
struct AccountingFlows : AccountingReadings {
	AccountingFlows() { flows = true; }
};

// …and accounts of the credit side alone.
struct AccountingWages : AccountingReadings {
	AccountingWages() { wages = true; }
};

ibString Day(const ibValue& period)
{
	return period.GetDate().Format(wxT("%Y-%m-%d"));
}

} // namespace

// AN ENTRY STANDS AT A MOMENT, as any movement does: its period together with the document that wrote it.
TEST_F(AccountingReadings, AnEntryStandsAtItsPeriodAndItsRecorder)
{
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));
	const std::vector<std::map<ibString, ibValue>> entries = Rows(
		wxT("SELECT L.PointInTime AS P, L.Period AS D, L.Recorder AS R FROM AccountingRegister.Ledger AS L ORDER BY L.PointInTime"), { wxT("P"), wxT("D"), wxT("R") });
	ASSERT_EQ(entries.size(), 2u);
	for (const std::map<ibString, ibValue>& entry : entries)
		EXPECT_TRUE(ibValue(new ibValuePointInTime(entry.at(wxT("D")).GetDate(), entry.at(wxT("R")))).CompareValueEQ(entry.at(wxT("P"))));
	EXPECT_LT(entries[0].at(wxT("D")).GetDate(), entries[1].at(wxT("D")).GetDate());
}

// ⭐ A MODULE'S QUERIES ARE HELD TO THE APPLICATION AS THE MODULE IS WRITTEN: a text whole in quotes that names what is not there compiled clean
// and failed only when the line ran. One put together of parts, a table given as a parameter and a caption are nobody's to refuse.
TEST_F(AccountingReadings, WritingAModuleNamesItsQueriesTheApplicationRefuses)
{
	if (!ready) return;
	const ibMcpTool* const write = ibFindMcpTool(wxT("module_write"));
	ASSERT_NE(write, nullptr);
	ibDataNode params, result;
	params.SetValue(ibT("id"), (std::int32_t)reg->GetObjectModule()->GetMetaId());
	params.SetValue(ibT("text"), ibString(
		wxT("Function Good(at) {\n")
		wxT("\tq = new Query(\"SELECT B.Account AS Account, B.AmountBalance AS Amount FROM AccountingRegister.Ledger.Balance(&At) AS B\");\n")
		wxT("\tq.Text = \"SELECT G.Item AS Item FROM &Goods AS G\";\n")
		wxT("\tq.Text = \"SELECT B.Nothing\" + \" FROM AccountingRegister.Ledger.Balance(&At) AS B\";\n")
		wxT("\treturn q;\n}\n")
		wxT("Function Bad(at) {\n")
		wxT("\tq = new Query(\"SELECT B.Nothing AS Amount FROM AccountingRegister.Ledger.Balance(&At) AS B\");\n")
		wxT("\tq.Text = \"SELECT L.Amount FROM AccountingRegister.Leger AS L\";\n")
		wxT("\treturn q;\n}\n")));
	ibString why;
	ASSERT_TRUE(write->Call(params, result, why)) << why.ToStdString();
	const auto refused = result.FindField(ibT("queriesRefused"));
	ASSERT_TRUE(refused && refused->Kind() == ibDataKind::Array);
	ASSERT_EQ(refused->AsArray().size(), 2u);
	EXPECT_EQ(refused->AsArray()[0].AsChild()->GetValue<std::int64_t>(ibT("line")), 8);
	EXPECT_EQ(refused->AsArray()[1].AsChild()->GetValue<std::int64_t>(ibT("line")), 9);
}

// ⭐ …AND THE QUERIES IT EXECUTES IN A LOOP: the line itself, and the call of a routine that executes one. A loop over what the text
// lists, a query before the loop, and a routine whose answer is kept are none of these.
TEST_F(AccountingReadings, WritingAModuleNamesTheQueriesItExecutesInALoop)
{
	if (!ready) return;
	const ibMcpTool* const write = ibFindMcpTool(wxT("module_write"));
	ASSERT_NE(write, nullptr);
	ibDataNode params, result;
	params.SetValue(ibT("id"), (std::int32_t)reg->GetObjectModule()->GetMetaId());
	params.SetValue(ibT("text"), ibString(
		wxT("Function Stands(at) {\n")
		wxT("\tq = new Query(\"SELECT 1 AS One\");\n")
		wxT("\treturn q.Execute();\n}\n")
		wxT("Function Whole(at) {\n\treturn Stands(at);\n}\n")
		wxT("Function Kept(at) Cached {\n\treturn Stands(at);\n}\n")
		wxT("Procedure Walk(lines) {\n")                              // 11
		wxT("\tq = new Query(\"SELECT 1 AS One\");\n")
		wxT("\tbefore = q.Execute();\n")
		wxT("\tforeach (line In lines) {\n")                         // 14
		wxT("\t\tone = q.Execute();\n")                              // 15 - itself
		wxT("\t\tif (line > 0) {\n")
		wxT("\t\t\ttwo = Whole(line);\n")                            // 17 - through a routine that calls one
		wxT("\t\t}\n")
		wxT("\t\tthree = Kept(line);\n")
		wxT("\t}\n")
		wxT("\tforeach (name In StrSplit(\"a,b\", \",\")) {\n\t\tfour = Stands(name);\n\t}\n")
		wxT("\tfor (n = 1 To 4) {\n\t\tfive = Stands(n);\n\t}\n")
		wxT("}\n")));
	ibString why;
	ASSERT_TRUE(write->Call(params, result, why)) << why.ToStdString();
	const auto asked = result.FindField(ibT("queriesInLoops"));
	ASSERT_TRUE(asked && asked->Kind() == ibDataKind::Array);
	ASSERT_EQ(asked->AsArray().size(), 2u);
	const auto at = [&](size_t idx) { return asked->AsArray()[idx].AsChild(); };
	EXPECT_EQ(at(0)->GetValue<std::int64_t>(ibT("line")), 15);
	EXPECT_EQ(at(0)->GetValue<std::int64_t>(ibT("loop")), 14);
	EXPECT_EQ(at(1)->GetValue<std::int64_t>(ibT("line")), 17);
	EXPECT_EQ(at(1)->GetValue<ibString>(ibT("through")), ibString(ibT("Whole")));
}

// A shared module's name taken for a variable compiles and raises as the line runs: told of as the module is written - given a value or
// walked into, and not where the name is declared.
TEST_F(AccountingReadings, WritingAModuleNamesASharedModuleTakenForAVariable)
{
	if (!ready) return;
	const ibMcpTool* const write = ibFindMcpTool(wxT("module_write"));
	ASSERT_NE(write, nullptr);
	ibValueMetaObject* const papers = cfg->CreateMetaObject(g_metaSharedModuleCLSID, cfg->GetRootMetaObject(), false);
	ASSERT_NE(papers, nullptr);
	papers->SetName(wxT("Papers"));
	ibDataNode params, result;
	params.SetValue(ibT("id"), (std::int32_t)reg->GetObjectModule()->GetMetaId());
	params.SetValue(ibT("text"), ibString(
		wxT("Procedure Lay(lines) {\n")
		wxT("\tpapers = 1;\n")                                // 2
		wxT("\tforeach (papers In lines) {\n\t}\n")          // 3
		wxT("\tif (papers == 1) {\n\t\tother = papers;\n\t}\n}\n")
		wxT("Procedure Take(papers) {\n\tpapers = 2;\n}\n")
		wxT("Procedure Hold() {\n\tvar papers;\n\tpapers = 3;\n}\n")));
	ibString why;
	ASSERT_TRUE(write->Call(params, result, why)) << why.ToStdString();
	const auto taken = result.FindField(ibT("namesTaken"));
	ASSERT_TRUE(taken && taken->Kind() == ibDataKind::Array);
	ASSERT_EQ(taken->AsArray().size(), 2u);
	EXPECT_EQ(taken->AsArray()[0].AsChild()->GetValue<std::int64_t>(ibT("line")), 2);
	EXPECT_EQ(taken->AsArray()[1].AsChild()->GetValue<std::int64_t>(ibT("line")), 3);
}

// ⭐ THE TURNOVERS OF AN ACCOUNT NAMED IN THE BRACKETS ALONE. No account among what is read, and the rows are folded without one: the fold
// asked for what the corresponding side moved, which the rows hold only where a query reads it - "Column unknown" (2026-12-30).
TEST_F(AccountingOwnSides, TurnoversOfAnAccountTheQueryDoesNotNameAreOneRow)
{
	if (!ready) return;
	PostPair(NewDocument(ibDateTime(2026, 3, 10, 12, 0, 0), wxT("O-1")), ibDateTime(2026, 3, 10, 12, 0, 0), 1, wxT("North"), wxT("South"), 100, wxT("Settlements"), wxT("Advances"));
	PostPair(NewDocument(ibDateTime(2026, 4, 10, 12, 0, 0), wxT("O-2")), ibDateTime(2026, 4, 10, 12, 0, 0), 1, wxT("North"), wxT("South"), 30, wxT("Settlements"), wxT("Advances"));
	const auto expect = [this](const ibString& select, const ibString& periodicity, size_t rows, int sum) {
		const std::vector<std::map<ibString, ibValue>> got = Rows(wxT("SELECT ") + select + wxT(" AS Figure FROM AccountingRegister.Ledger.Turnovers(, , ") + periodicity
			+ wxT(", Account = VALUE(ChartOfAccounts.Accounts.Settlements)) AS T"), { wxT("Figure") });
		ASSERT_EQ(got.size(), rows) << select.ToStdString();
		ibNumber whole(0);
		for (const std::map<ibString, ibValue>& row : got)
			whole += row.at(wxT("Figure")).GetNumber();
		EXPECT_EQ(0, whole.Compare(ibNumber(sum))) << select.ToStdString() << ": " << whole.ToString();
	};
	expect(wxT("SUM(T.AmountTurnoverDr)"), wxT(""), 1u, 130);
	expect(wxT("T.AmountTurnoverDr"), wxT(""), 1u, 130);
	expect(wxT("SUM(T.AmountTurnoverDr)"), wxT("Month"), 1u, 130);
	expect(wxT("SUM(T.QuantityCorrTurnover)"), wxT(""), 1u, 0);   // read, it is there
	EXPECT_EQ(Rows(wxT("SELECT T.CorrAccount AS Against, SUM(T.AmountTurnover) AS Figure FROM AccountingRegister.Ledger.Turnovers() AS T GROUP BY T.CorrAccount"),
		{ wxT("Against"), wxT("Figure") }).size(), 2u);
}

// ⭐ WHAT A BeforeWrite HANDLER MAKES OF THE LINES IS COMPLETED AND WEIGHED AS EVERYBODY'S. Both were done before the handler ran: an
// entry it sent to another account kept no kind in the slot - another key than the same empty analytics written by a document -
// and a set it put out of balance was stored (2026-12-30).
TEST_F(AccountingSetWritten, TheLinesAHandlerChangedKeepTheKindsOfTheirAccounts)
{
	if (!ready) return;
	ASSERT_TRUE(OpenSession(
		wxT("Procedure BeforeWrite(Cancel, Replacing)\n{\n")
		wxT("\tforeach (line In ThisObject) {\n\t\tline.AccountDimension.Clear();\n\t\tline.Account = ChartsOfAccounts.Accounts.Advances;\n\t}\n}\n")));
	ibSessionScope bound(session.get());
	ASSERT_EQ(WriteSet(100, 100), std::string());
	const std::vector<std::map<ibString, ibValue>> rows = Rows(
		wxT("SELECT R.Account.Code AS Code, R.AccountDimension1Kind AS Kind FROM AccountingRegister.Ledger.RecordsWithAccountDimensions() AS R"), { wxT("Code"), wxT("Kind") });
	ASSERT_EQ(rows.size(), 2u);
	for (const std::map<ibString, ibValue>& row : rows) {
		EXPECT_EQ(row.at(wxT("Code")).GetString(), wxT("62"));
		EXPECT_FALSE(row.at(wxT("Kind")).IsEmpty()) << "the account's kind stands in its slot, whoever named the account";
	}
}

TEST_F(AccountingSetWritten, ASetAHandlerPutOutOfBalanceIsRefused)
{
	if (!ready) return;
	ASSERT_TRUE(OpenSession(
		wxT("Procedure BeforeWrite(Cancel, Replacing)\n{\n\tThisObject[0].Amount = 200;\n}\n")));
	ibSessionScope bound(session.get());
	EXPECT_NE(WriteSet(100, 100), std::string());
	EXPECT_TRUE(Rows(wxT("SELECT R.Amount AS Amount FROM AccountingRegister.Ledger AS R"), { wxT("Amount") }).empty());
}

// THE INDEX BY AN ANALYTIC KNOWS THE ACCOUNT: the value, the unit, the account, the period. "60 with this counterparty" is asked
// of every slot, one OR the other, and a slot left empty by most accounts sent the engine to the account's own index - every
// counterparty's rows for one's (2026-12-30). A dimension of the register is asked across accounts, and its index has none.
TEST_F(AccountingReadings, TotalsIndexByAnAnalyticNamesTheAccount)
{
	if (!ready) return;
	const ibSchemaSnapshot snapshot = cfg->BuildSchemaSnapshot();
	size_t found = 0;
	for (const ibSchemaTable& table : snapshot.Tables())
		for (const ibSchemaIndex& index : table.m_indexes)
			for (unsigned int slot = 0; slot < reg->GetAccountDimensionCount(); slot++) {
				const std::shared_ptr<const ibBackendQueryColumn> value = reg->GetAccountDimensionSlot(/*creditSide*/ false, slot)->GetQueryColumn();
				if (!index.m_name.Contains(ibT("Totals_CL")) || index.m_columns.front() != value)
					continue;
				found++;
				ASSERT_EQ(index.m_columns.size(), 4u) << index.m_name;
				EXPECT_EQ(index.m_columns[2], reg->GetRegisterAccount()->GetQueryColumn()) << index.m_name;
				EXPECT_EQ(index.m_columns[3]->GetPhysicalName(), table.m_materialize.m_periodColumn) << index.m_name;
			}
	EXPECT_GE(found, reg->GetAccountDimensionCount());
}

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

// ⭐ A FIGURE IS READ WITHOUT ITS ACCOUNT, whatever the periodicity, and every field together: the account of the line's other
// side was still asked for where nothing had read it, and by line so was the line's number - the server refused the statement
// (2026-12-30).
TEST_F(AccountingCorrespondence, Turnovers_AFigureAloneOrEveryField_AreRead)
{
	if (!ready) return;
	const ibValue first = Reference(document, ibGuid(ibGuid::newGuid())), second = Reference(document, ibGuid(ibGuid::newGuid()));
	ASSERT_NO_FATAL_FAILURE(PostPair(first,  ibDateTime(2026, 3, 10, 12, 0, 0), 1, wxT("Buyer"), wxT("Seller"), 100));
	ASSERT_NO_FATAL_FAILURE(PostPair(first,  ibDateTime(2026, 3, 10, 12, 0, 0), 2, wxT("Buyer"), wxT("Seller"), 30));
	ASSERT_NO_FATAL_FAILURE(PostPair(second, ibDateTime(2026, 3, 12, 9, 0, 0),  1, wxT("Buyer"), wxT("Seller"), 50));
	using ibLines = std::multiset<std::string>;
	const auto told = [&](const ibString& fields, const ibString& cut, const std::vector<ibString>& outputs) {
		ibLines rows;
		try {
			for (const std::map<ibString, ibValue>& row : Rows(wxT("SELECT ") + fields + wxT(" FROM AccountingRegister.Ledger.Turnovers") + cut + wxT(" AS T"), outputs)) {
				ibString line;
				for (const ibString& output : outputs)
					line << (line.IsEmpty() ? wxT("") : wxT(" ")) << row.at(output).GetString();
				if (!row.at(outputs.back()).GetNumber().IsZero())   // the credit's side of a line, read with every field
					rows.insert(line.ToStdString());
			}
		}
		catch (const ibCoreException& refused) {
			rows.insert(refused.GetErrorDescription().BeforeFirst(wxT('\n')).ToStdString());
		}
		return rows;
	};
	const std::vector<ibString> figure = { wxT("X") };
	EXPECT_EQ(told(wxT("T.AmountTurnoverDr AS X"), wxT("()"), figure), (ibLines{ "180" }));
	EXPECT_EQ(told(wxT("T.AmountTurnoverDr AS X"), wxT("(, , Recorder)"), figure), (ibLines{ "130", "50" }));
	EXPECT_EQ(told(wxT("T.AmountTurnoverDr AS X"), wxT("(, , Record)"), figure), (ibLines{ "100", "30", "50" }));
	EXPECT_EQ(told(wxT("*"), wxT("(, , Record)"), { wxT("LineNumber"), wxT("AmountTurnoverDr") }), (ibLines{ "1 100", "2 30", "1 50" }));
}

// ⭐ BY LINE, AN ACCOUNT'S RUNNING BALANCE IS READ WITH NO MORE THAN THE ACCOUNT: named without an analytic, the line's number was
// asked of rows that do not carry it, and the server refused the statement (2026-12-30).
TEST_F(AccountingCorrespondence, BalanceAndTurnovers_ByRecordWithTheAccountAlone_RunsLineByLine)
{
	if (!ready) return;
	const ibValue first = Reference(document, ibGuid(ibGuid::newGuid())), second = Reference(document, ibGuid(ibGuid::newGuid()));
	ASSERT_NO_FATAL_FAILURE(PostPair(first,  ibDateTime(2026, 3, 10, 12, 0, 0), 1, wxT("Buyer"), wxT("Seller"), 100, wxT("Settlements"), wxT("Advances")));
	ASSERT_NO_FATAL_FAILURE(PostPair(first,  ibDateTime(2026, 3, 10, 12, 0, 0), 2, wxT("Other"), wxT("Seller"), 30, wxT("Settlements"), wxT("Advances")));
	ASSERT_NO_FATAL_FAILURE(PostPair(second, ibDateTime(2026, 3, 12, 9, 0, 0),  1, wxT("Buyer"), wxT("Seller"), 50, wxT("Settlements"), wxT("Advances")));
	std::multiset<std::string> told;
	for (const std::map<ibString, ibValue>& row : Rows(
			wxT("SELECT B.Account AS A, B.AmountClosingBalance AS C FROM AccountingRegister.Ledger.BalanceAndTurnovers(, , Record) AS B"), { wxT("A"), wxT("C") }))
		told.insert(((row.at(wxT("A")).CompareValueEQ(Account(wxT("Settlements"))) ? wxT("Settlements ") : wxT("Advances ")) + row.at(wxT("C")).GetString()).ToStdString());
	EXPECT_EQ(told, (std::multiset<std::string>{ "Advances -100", "Advances -130", "Advances -180", "Settlements 100", "Settlements 130", "Settlements 180" }));
}

// ⭐ AN ACCOUNT NOTHING MOVED IN THE INTERVAL IS A ROW BY DOCUMENT TOO, with what it stands at - whatever the query reads. With its
// account not read it was none: the card of a till with 20 000 in it and no entry of the month was an empty page (2026-12-30).
TEST_F(AccountingCorrespondence, BalanceAndTurnovers_ByRecorder_AnAccountNothingMovedIsARow)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(PostPair(Reference(document, ibGuid(ibGuid::newGuid())), ibDateTime(2026, 3, 10, 12, 0, 0), 1,
		wxT("Buyer"), wxT("Seller"), 100, wxT("Settlements"), wxT("Advances")));
	const std::map<ibString, ibValue> april = { { wxT("From"), ibValue(ibDateTime(2026, 4, 1)) }, { wxT("To"), ibValue(ibDateTime(2026, 4, 30)) },
		{ wxT("Account"), Account(wxT("Settlements")) } };
	for (const wxChar* cut : { wxT("Recorder"), wxT("Record") })
		for (const wxChar* read : { wxT(", B.Account AS A"), wxT("") }) {
			const std::vector<std::map<ibString, ibValue>> rows = Rows(ibString(wxT("SELECT B.AmountOpeningBalance AS O, B.AmountClosingBalance AS C")) + read
				+ wxT(" FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, &To, ") + cut + wxT(", , Account = &Account) AS B"), { wxT("O"), wxT("C") }, april);
			ASSERT_EQ(rows.size(), 1u) << cut << read;
			EXPECT_EQ(rows.front().at(wxT("O")).GetString().ToStdString() + " " + rows.front().at(wxT("C")).GetString().ToStdString(), "100 100") << cut << read;
		}
}

// ⭐ A FIELD IS ITS TABLE'S. A reading computed in memory gives its account under the field the register keeps the debit's by,
// and joined with the register in a nested query - as a report reads its author's - it answered for both: an entry was read as
// debiting the account it credits, its analytic empty (2026-12-30).
TEST_F(AccountingCorrespondence, AReadingJoinedWithItsRegisterInANestedQuery_KeepsEachAccountItsOwn)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(PostPair(Reference(document, ibGuid(ibGuid::newGuid())), ibDateTime(2026, 3, 10, 12, 0, 0), 1,
		wxT("Buyer"), wxT("Seller"), 100, wxT("Settlements"), wxT("Advances")));
	const std::vector<ibString> outputs = { wxT("Mine"), wxT("Dr"), wxT("Who") };
	for (const ibString& tables : {
			ibString(wxT("Balance(, Account IN HIERARCHY (&Account)) AS B INNER JOIN AccountingRegister.Ledger AS R ON R.AccountCr = B.Account")),
			ibString(wxT("BalanceAndTurnovers(, , Record, , Account IN HIERARCHY (&Account)) AS B "
				"INNER JOIN AccountingRegister.Ledger AS R ON R.Recorder = B.Recorder AND R.LineNumber = B.LineNumber")) }) {
		const ibString read = wxT("SELECT B.Account AS Mine, R.AccountDr AS Dr, R.AccountDimensionDr1 AS Who FROM AccountingRegister.Ledger.") + tables;
		for (const ibString& text : { read, wxT("SELECT Mine, Dr, Who FROM (") + read + wxT(") AS Q") }) {
			const std::vector<std::map<ibString, ibValue>> rows = Rows(text, outputs, { { wxT("Account"), Account(wxT("Advances")) } });
			ASSERT_EQ(rows.size(), 1u) << text;
			EXPECT_TRUE(rows.front().at(wxT("Mine")).CompareValueEQ(Account(wxT("Advances")))) << text;
			EXPECT_TRUE(rows.front().at(wxT("Dr")).CompareValueEQ(Account(wxT("Settlements")))) << text;
			EXPECT_EQ(rows.front().at(wxT("Who")).GetString().ToStdString(), "Buyer") << text;
		}
	}
}

// ⭐ A BALANCE IS KEPT APART BY ITS OWN TABLE'S KEYS, not by what is read beside it: the recorder's number, a field of the entry
// joined, its analytic - each made an opening a value of it, and the interval opened with their sum (2026-12-30).
TEST_F(AccountingCorrespondence, TotalsOfABalanceByRecorder_AreKeyedByItsOwnTableAlone)
{
	if (!ready) return;
	const ibValue before = NewDocument(ibDateTime(2026, 3, 10, 12, 0, 0), wxT("A-1"));
	const ibValue second = NewDocument(ibDateTime(2026, 3, 11, 12, 0, 0), wxT("A-2"));
	const ibValue third  = NewDocument(ibDateTime(2026, 3, 12, 12, 0, 0), wxT("A-3"));
	ASSERT_NO_FATAL_FAILURE(PostPair(before, ibDateTime(2026, 3, 10, 12, 0, 0), 1, wxT("Buyer"), wxT("Seller"), 100, wxT("Settlements"), wxT("Advances")));
	ASSERT_NO_FATAL_FAILURE(PostPair(second, ibDateTime(2026, 3, 11, 12, 0, 0), 1, wxT("Buyer"), wxT("Seller"), 30, wxT("Settlements"), wxT("Advances")));
	ASSERT_NO_FATAL_FAILURE(PostPair(third,  ibDateTime(2026, 3, 12, 12, 0, 0), 1, wxT("Seller"), wxT("Buyer"), 50, wxT("Advances"), wxT("Settlements")));
	const std::map<ibString, ibValue> interval = { { wxT("From"), ibValue(ibDateTime(2026, 3, 11)) }, { wxT("Account"), Account(wxT("Settlements")) } };
	const ibString line = wxT(" AS R ON R.Recorder = B.Recorder AND R.LineNumber = B.LineNumber");
	const ibString entry = wxT(" LEFT JOIN AccountingRegister.Ledger") + line, byKind = wxT(" LEFT JOIN AccountingRegister.Ledger.RecordsWithAccountDimensions()") + line;
	for (const auto& [beside, cut, joined] : {
			std::tuple(ibString(), ibString(wxT("Recorder")), ibString()), std::tuple(ibString(), ibString(wxT("Record")), ibString()),
			std::tuple(ibString(wxT(", B.Recorder.Number AS Beside")), ibString(wxT("Recorder")), ibString()),
			std::tuple(ibString(wxT(", R.Amount AS Beside")), ibString(wxT("Record")), entry),
			std::tuple(ibString(wxT(", R.AccountDimensionDr1 AS Beside")), ibString(wxT("Record")), byKind),
			std::tuple(ibString(wxT(", B.Account AS Mine, R.AccountDimensionDr1 AS Beside")), ibString(wxT("Record")), byKind) }) {
		const std::vector<std::string> told = Tree(wxT("SELECT B.AmountOpeningBalance AS O, B.AmountClosingBalance AS C, B.Period AS P, B.Recorder AS D") + beside
			+ wxT(" FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, , ") + cut + wxT(", , Account IN HIERARCHY (&Account)) AS B") + joined
			+ wxT(" TOTALS SUM(O), SUM(C) BY OVERALL"), { wxT("O"), wxT("C") }, interval);
		ASSERT_FALSE(told.empty()) << beside;
		EXPECT_EQ(told.front(), " 100 80") << cut << beside;
	}
}

// ONE KEY IS ONE ROW, whatever sides its entries stand on, and one that comes to nothing is none - by the server and in
// memory alike (#711): code that books an entry a row booked one of zero for a counterparty paid in full.
TEST_F(AccountingReadings, Balance_BothSidesOfAKeyAreOneRow)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("Paid"), 2292));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit,  wxT("Paid"), 2292));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit,  wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("Owes us"), 40));
	const std::vector<ibString> outputs = { wxT("AccountDimension1"), wxT("AmountBalance"), wxT("AmountBalanceDr"), wxT("AmountBalanceCr"),
		wxT("AmountGrossBalanceDr"), wxT("AmountGrossBalanceCr") };
	const std::vector<std::string> expected = { "Owes us", "60", "60", "0", "100", "40" };
	const std::vector<std::map<ibString, ibValue>> read = Rows(wxT("SELECT * FROM AccountingRegister.Ledger.Balance() AS L"), outputs);
	ASSERT_EQ(read.size(), 1u);

	const ibSourceMetaDataScope application(cfg.get());
	const auto inMemory = std::make_shared<ibAcctBalanceQueryable>(reg);
	const ibQueryRamTable table = inMemory->ComputeRows({});
	ASSERT_EQ(table.RowCount(), 1);
	for (size_t i = 0; i < outputs.size(); ++i) {
		EXPECT_EQ(read.front().at(outputs[i]).GetString().ToStdString(), expected[i]) << outputs[i];
		EXPECT_EQ(table.GetCell(0, table.ColumnIdByName(outputs[i])).GetString().ToStdString(), expected[i]) << outputs[i];
	}
}

// ⭐ ASKED BY A KIND, an account of both sides folds a row that stands on ALL it is kept by, and keeps the two sides of one that
// does not: a counterparty owed by one agreement and owing by another is both at once. Which accounts are which is asked
// of the chart once a statement (JoinFullAnalytics).
TEST_F(AccountingFlows, Balance_ByOneKind_FoldsOnlyWhatIsKeptByItAlone)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit,  wxT("One"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("One"), 40));
	ASSERT_NO_FATAL_FAILURE(PostByTwo(wxT("Deposits"), ibAccountingRecordType::eDebit,  wxT("One"), wxT("Agreement"), wxT("A"), 300));
	ASSERT_NO_FATAL_FAILURE(PostByTwo(wxT("Deposits"), ibAccountingRecordType::eCredit, wxT("One"), wxT("Agreement"), wxT("B"), 70));
	const std::map<ibString, ibValue> kind = { { ibString(wxT("Kind")),
		Reference(analytics, analytics->FindPredefinedValue(ibString(wxT("Counterparty")))->m_guid) } };
	const std::vector<std::map<ibString, ibValue>> read = Rows(wxT("SELECT L.Account.Code AS Code, L.AmountBalanceDr AS Dr, L.AmountBalanceCr AS Cr ")
		wxT("FROM AccountingRegister.Ledger.Balance(, , &Kind, ) AS L ORDER BY Code"), { wxT("Code"), wxT("Dr"), wxT("Cr") }, kind);
	ASSERT_EQ(read.size(), 2u);
	const std::vector<std::vector<std::string>> expected = { { "60", "60", "0" }, { "68", "300", "70" } };
	for (size_t i = 0; i < read.size(); ++i) {
		EXPECT_EQ(read[i].at(wxT("Code")).GetString().Trim().ToStdString(), expected[i][0]);
		EXPECT_EQ(read[i].at(wxT("Dr")).GetString().ToStdString(), expected[i][1]) << expected[i][0];
		EXPECT_EQ(read[i].at(wxT("Cr")).GetString().ToStdString(), expected[i][2]) << expected[i][0];
	}
}

// …a reversal among them, a negative amount on the credit side, in a register that names both accounts on a line (#711).
TEST_F(AccountingCorrespondence, Balance_AReversalOnTheCreditSideIsOfTheSameRow)
{
	if (!ready) return;
	const ibValue accrual = Reference(document, ibGuid(ibGuid::newGuid())), payment = Reference(document, ibGuid(ibGuid::newGuid()));
	ASSERT_NO_FATAL_FAILURE(PostPair(accrual, ibDateTime(2026, 2, 28, 12, 0, 0), 1, wxT("Cost"), wxT("Ann"), 10000));
	ASSERT_NO_FATAL_FAILURE(PostPair(accrual, ibDateTime(2026, 2, 28, 12, 0, 0), 2, wxT("Cost"), wxT("Ann"), -1800));
	ASSERT_NO_FATAL_FAILURE(PostPair(payment, ibDateTime(2026, 3, 5, 12, 0, 0), 1, wxT("Ann"), wxT("Bank"), 4756));
	ASSERT_NO_FATAL_FAILURE(PostPair(payment, ibDateTime(2026, 3, 5, 12, 0, 0), 2, wxT("Ann"), wxT("Bank"), -116));
	std::multiset<std::string> server, memory;
	for (const std::map<ibString, ibValue>& row : Rows(wxT("SELECT * FROM AccountingRegister.Ledger.Balance() AS L"), { wxT("AccountDimension1"), wxT("AmountBalance") }))
		server.insert((row.at(wxT("AccountDimension1")).GetString() + wxT(" ") + row.at(wxT("AmountBalance")).GetNumber().ToString()).ToStdString());
	const ibSourceMetaDataScope application(cfg.get());
	const auto inMemory = std::make_shared<ibAcctBalanceQueryable>(reg);
	const ibQueryRamTable table = inMemory->ComputeRows({});
	for (long row = 0; row < table.RowCount(); ++row)
		memory.insert((table.GetCell(row, table.ColumnIdByName(wxT("AccountDimension1"))).GetString() + wxT(" ")
			+ table.GetCell(row, table.ColumnIdByName(wxT("AmountBalance"))).GetNumber().ToString()).ToStdString());
	const std::multiset<std::string> expected = { "Ann -3560", "Bank -4640", "Cost 8200" };
	EXPECT_EQ(server, expected);
	EXPECT_EQ(memory, expected);
}

// ⭐ A TABLE READ WITHOUT ITS ACCOUNT HAS NO ROW AN ACCOUNT (#991): it is folded at what the query reads. A counterparty who
// owes on one account what is owed to him on another owes nothing, and the folded pair is his net on the side it stands
// on; the turnovers are added up, and the expanded pair keeps each account's side. By document the balance is walked
// through the documents of every account, one no document moved among them.
TEST_F(AccountingReadings, ATableReadWithoutItsAccountIsFoldedAcrossAccounts)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit,  wxT("Even"), 100));                      // 10 March
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("Even"), 100, wxT("Advances")));     // 11
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit,  wxT("Owes us"), 30));                    // 12
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("Owes us"), 10, wxT("Advances")));   // 13
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit,  wxT("Owes us"), 5));                     // 14
	const auto told = [&](const ibString& text, const std::vector<ibString>& outputs, const std::map<ibString, ibValue>& params = {}) {
		std::multiset<std::string> rows;
		for (const std::map<ibString, ibValue>& row : Rows(text, outputs, params)) {
			ibString line;
			for (const ibString& output : outputs) {
				const ibValue value = row.at(output);
				line << (line.IsEmpty() ? wxT("") : wxT(" ")) << (value.GetType() == ibValueTypes::TYPE_DATE ? value.GetDate().Format(wxT("%d")) : value.GetString());
			}
			rows.insert(line.ToStdString());
		}
		return rows;
	};
	using ibLines = std::multiset<std::string>;
	const std::vector<ibString> four = { wxT("Who"), wxT("B"), wxT("Dr"), wxT("Cr") }, three = { wxT("Who"), wxT("Dr"), wxT("Cr") };
	EXPECT_EQ(told(wxT("SELECT L.AccountDimension1 AS Who, L.AmountBalance AS B, L.AmountBalanceDr AS Dr, L.AmountBalanceCr AS Cr FROM AccountingRegister.Ledger.Balance() AS L"), four),
		(ibLines{ "Owes us 25 25 0" }));
	EXPECT_EQ(told(wxT("SELECT L.AccountDimension1 AS Who, L.AmountExpandedBalanceDr AS Dr, L.AmountExpandedBalanceCr AS Cr FROM AccountingRegister.Ledger.Balance() AS L"), three),
		(ibLines{ "Even 100 100", "Owes us 35 10" }));
	EXPECT_EQ(told(wxT("SELECT L.AccountDimension1 AS Who, L.AmountTurnoverDr AS Dr, L.AmountTurnoverCr AS Cr FROM AccountingRegister.Ledger.Turnovers() AS L"), three),
		(ibLines{ "Even 100 100", "Owes us 35 10" }));
	EXPECT_EQ(told(wxT("SELECT L.AccountDimension1 AS Who, L.AmountClosingBalanceDr AS Dr, L.AmountTurnoverCr AS Cr FROM AccountingRegister.Ledger.BalanceAndTurnovers() AS L"), three),
		(ibLines{ "Even 0 100", "Owes us 25 10" }));
	// …the account named, a row for each, as ever; and named by the condition alone, none.
	EXPECT_EQ(told(wxT("SELECT L.AccountDimension1 AS Who, L.AmountBalance AS Dr, L.Account.Code AS Cr FROM AccountingRegister.Ledger.Balance() AS L"), three),
		(ibLines{ "Even -100 62", "Even 100 60", "Owes us -10 62", "Owes us 35 60" }));
	EXPECT_EQ(told(wxT("SELECT L.AccountDimension1 AS Who, L.AmountBalance AS Dr, L.AmountBalanceCr AS Cr FROM AccountingRegister.Ledger.Balance(, "
		"Account = VALUE(ChartOfAccounts.Accounts.Advances)) AS L"), three), (ibLines{ "Even -100 100", "Owes us -10 10" }));

	// By document, from the 12th at midnight: what stood on the other account before it stands at every document after.
	const std::map<ibString, ibValue> from = { { wxT("From"), ibValue(ibDateTime(2026, 3, 12)) } };
	const std::vector<ibString> moments = { wxT("Who"), wxT("P"), wxT("O"), wxT("C") };
	EXPECT_EQ(told(wxT("SELECT L.AccountDimension1 AS Who, L.Period AS P, L.AmountOpeningBalance AS O, L.AmountClosingBalance AS C, L.Recorder AS R "
		"FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, , Recorder) AS L"), moments, from),
		(ibLines{ "Owes us 12 0 30", "Owes us 13 30 20", "Owes us 14 20 25" }));
	const std::map<ibString, ibValue> late = { { wxT("From"), ibValue(ibDateTime(2026, 3, 14)) } };
	EXPECT_EQ(told(wxT("SELECT L.AccountDimension1 AS Who, L.Period AS P, L.AmountOpeningBalance AS O, L.AmountClosingBalance AS C, L.Recorder AS R "
		"FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, , Recorder) AS L"), moments, late), (ibLines{ "Owes us 14 20 25" }));
	EXPECT_EQ(told(wxT("SELECT L.AccountDimension1 AS Who, L.Period AS P, L.AmountOpeningBalance AS O, L.AmountClosingBalance AS C "
		"FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, , Day) AS L"), moments, from),
		(ibLines{ "Owes us 12 0 30", "Owes us 13 30 20", "Owes us 14 20 25" }));
}

// ⭐ A REPORT ASKS ITS AUTHOR'S QUERY FOR THE FIELDS IT PICKS (#986): an analytics it does not show splits no balance under
// it, so the figures are of the level the report stands on. A person's own nested query is read as written.
TEST_F(AccountingReadings, AReportsBalanceIsOfTheFieldsItPicks)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit,  wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));
	const ibString authors = wxT("SELECT L.Account AS Account, L.AccountDimension1 AS Who, L.AmountBalanceDr AS Dr, L.AmountBalanceCr AS Cr "
		"FROM AccountingRegister.Ledger.Balance() AS L");
	const auto sides = [&](const ibString& fields, bool picked) {
		const ibSourceMetaDataScope application(cfg.get());
		const ibQueryPackage package = ibQueryParser().ParsePackage(wxT("SELECT ") + fields + wxT(" FROM (") + authors + wxT(") AS T"));
		package.m_statements.front().m_select->m_from.m_subquery->m_picked = picked;
		const std::vector<ibQueryLowering::ibQueryPackageResult> answers = ibQueryLowering::ExecutePackage(package, {});
		std::multiset<std::string> told;
		while (answers.back().m_result->Next())
			told.insert((AnswerOf(answers.back(), wxT("Dr")).GetString() + wxT("/") + AnswerOf(answers.back(), wxT("Cr")).GetString()).ToStdString());
		return told;
	};
	using ibLines = std::multiset<std::string>;
	EXPECT_EQ(sides(wxT("T.Dr AS Dr, T.Cr AS Cr"), true), (ibLines{ "60/0" }));
	EXPECT_EQ(sides(wxT("T.Who AS Who, T.Dr AS Dr, T.Cr AS Cr"), true), (ibLines{ "0/40", "100/0" }));
	EXPECT_EQ(sides(wxT("T.Dr AS Dr, T.Cr AS Cr"), false), (ibLines{ "0/40", "100/0" }));
}

// ⭐ A LEVEL'S FILTER HIDES A HEADING BY WHAT THE HEADING HAS - its key, the key above, a resource -, and what is hidden still
// counts above. By a field of the records it hides nothing: "is filled" on one hid every heading of the level (2026-12-30).
TEST_F(AccountingReadings, AReportsLevelIsFilteredByWhatItsHeadingsHave)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT(""), 40));
	// The headings by the counterparty that are written, each with its balance; the account's own among them.
	const auto headings = [&](const std::vector<ibString>& keys, const ibString& path, ibComparisonKind comparison, const ibValue& value = ibValue()) {
		const ibSourceMetaDataScope application(cfg.get());
		ibDataDBComposer composer;
		composer.SetMetaData(cfg.get());
		composer.FromText(wxT("SELECT L.Account AS Account, L.AccountDimension1Kind AS Kind, L.AccountDimension1 AS Who, L.AmountBalance AS B "
			"FROM AccountingRegister.Ledger.Balance() AS L"));
		composer.Resource(wxT("SUM"), wxT("B"));
		composer.Resource({ ibString(), wxT("SUM(B) * 2"), wxT("Twice") });
		composer.CommonSelected() = { ibSelectedFieldDescription::Field(wxT("B")) };
		ibLevelDescription account, counterparty;
		account.m_settings.m_group.Append(wxT("Account"));
		for (const ibString& key : keys)
			counterparty.m_settings.m_group.Append(key);
		counterparty.m_settings.m_filter.Append(path, comparison, ibStoreValue(value));
		ibDataComposer::Output& output = composer.Outputs().front();
		output.m_rowGroups = { account, counterparty };
		ibGroupingComposeDriver lines;
		output.m_driver = &lines;
		EXPECT_TRUE(composer.Run());
		std::multiset<std::string> told;
		const auto cell = [&lines](const ibComposedNode& line, const ibString& name) {
			for (size_t i = 0; i < lines.Columns().size(); ++i)
				if (lines.Columns()[i].m_name.IsSameAs(name, false))
					return line.m_values[i].GetString();
			return ibString();
		};
		for (const ibComposedNode& line : lines.Lines())
			if (line.m_level > 0)
				told.insert(((line.m_level == 1 ? ibString(wxT("the account")) : cell(line, wxT("Who"))) + wxT(" ") + cell(line, wxT("B"))).ToStdString());
		return told;
	};
	using ibLines = std::multiset<std::string>;
	const ibLines both = { "the account 140", "Owes us 100", " 40" }, one = { "the account 140", "Owes us 100" };
	const std::vector<ibString> who = { wxT("Who") }, whoByKind = { wxT("Kind"), wxT("Who") };
	EXPECT_EQ(headings(who, wxT("Who"), ibComparisonKind_Filled), one) << "its key";
	EXPECT_EQ(headings(who, wxT("B"), ibComparisonKind_Greater, ibValue(50)), one) << "a resource";
	EXPECT_EQ(headings(who, wxT("Twice"), ibComparisonKind_Greater, ibValue(100)), one) << "a resource over a formula, by its name";
	EXPECT_EQ(headings(who, wxT("Account"), ibComparisonKind_Filled), both) << "the key above";
	EXPECT_EQ(headings(who, wxT("Account"), ibComparisonKind_NotFilled), (ibLines{ "the account 140" })) << "...which hides as well";
	EXPECT_EQ(headings(who, wxT("Kind"), ibComparisonKind_Filled), both) << "a field of the records";
	EXPECT_EQ(headings(whoByKind, wxT("Kind"), ibComparisonKind_Filled), both) << "...made a key";
	EXPECT_EQ(headings(whoByKind, wxT("Kind"), ibComparisonKind_NotFilled), (ibLines{ "the account 140" }));
}

// ⭐ …AND A RULE MARKS A HEADING BY THE SAME: "is not filled" on a field of the records marked every heading and the grand total
// (2026-12-30). By the output's ladder, and by the reader's grouping where it stands in the ladder's place.
TEST_F(AccountingReadings, AReportsRuleMarksAHeadingByWhatItHas)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT(""), 40));
	// The rungs of the headings a rule marks, the grand total's 0.
	const auto marked = [&](const ibString& path, ibComparisonKind comparison, bool byReader) {
		const ibSourceMetaDataScope application(cfg.get());
		ibDataDBComposer composer;
		composer.SetMetaData(cfg.get());
		composer.FromText(wxT("SELECT L.Account AS Account, L.AccountDimension1Kind AS Kind, L.AccountDimension1 AS Who, L.AmountBalance AS B "
			"FROM AccountingRegister.Ledger.Balance() AS L"));
		composer.Resource(wxT("SUM"), wxT("B"));
		composer.CommonSelected() = { ibSelectedFieldDescription::Field(wxT("B")) };
		ibDataComposer::Output& output = composer.Outputs().front();
		for (const wxChar* key : { wxT("Account"), wxT("Who") }) {
			if (byReader)
				composer.UserSettings().m_group.Append(key);
			else
				output.m_rowGroups.emplace_back().m_settings.m_group.Append(key);
		}
		if (byReader)
			composer.UserSettings().m_selected = composer.CommonSelected();   // a reader's setting is a whole one
		ibConditionalAppearanceRuleDescription rule;
		rule.m_condition.Append(path, comparison, ibDataNode());
		rule.m_appearance.Say(ibAppearanceParameter::Text, true, ibStoreValue(ibValue(ibString(wxT("marked")))));
		output.m_settings.m_conditionalAppearance.m_rules.push_back(rule);
		ibGroupingComposeDriver lines;
		output.m_driver = &lines;
		EXPECT_TRUE(composer.Run());
		std::multiset<int> rungs;
		for (const ibComposedNode& line : lines.Lines())
			if (line.m_isHeading && !line.m_texts.empty())
				rungs.insert(line.m_level);
		return rungs;
	};
	for (const bool byReader : { false, true }) {
		EXPECT_EQ(marked(wxT("Kind"), ibComparisonKind_NotFilled, byReader), std::multiset<int>()) << byReader;
		EXPECT_EQ(marked(wxT("Who"), ibComparisonKind_NotFilled, byReader), (std::multiset<int>{ 2 })) << byReader << ": the one with no name";
		EXPECT_EQ(marked(wxT("Account"), ibComparisonKind_Filled, byReader), (std::multiset<int>{ 1, 2, 2 })) << byReader;
		EXPECT_EQ(marked(wxT("B"), ibComparisonKind_Filled, byReader), (std::multiset<int>{ 0, 1, 2, 2 })) << byReader;
	}
}

// ⭐ A BREAKDOWN KEPT FOR TURNOVERS ONLY: its values report turnovers and no balance, "no flow named" among them, and the
// balance stands in rows with no value of it. By document those are read in memory, and an entry with no flow named was
// taken there for a balance's own: a desk that ended at 75 closed at 5 (2026-12-29).
TEST_F(AccountingFlows, ABalanceStandsBesideABreakdownOfTurnoversOnly)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(PostCash(ibAccountingRecordType::eDebit,  wxT("Main"), wxT("Sales"), 100));   // 10 March
	ASSERT_NO_FATAL_FAILURE(PostCash(ibAccountingRecordType::eCredit, wxT("Main"), wxT("Wages"), 30));    // 11
	ASSERT_NO_FATAL_FAILURE(PostCash(ibAccountingRecordType::eDebit,  wxT("Main"), wxT(""), 5));          // 12
	const std::map<ibString, ibValue> interval = {
		{ wxT("From"), ibValue(ibDateTime(2026, 3, 1)) }, { wxT("To"), ibValue(ibDateTime(2026, 3, 31)) } };
	const std::vector<ibString> figures = { wxT("F"), wxT("O"), wxT("D"), wxT("K"), wxT("C") };
	const auto rows = [&](const ibString& table) {
		std::multiset<std::string> told;
		for (const std::map<ibString, ibValue>& row : Rows(wxT("SELECT L.AccountDimension2 AS F, L.AmountOpeningBalance AS O, L.AmountTurnoverDr AS D, "
				"L.AmountTurnoverCr AS K, L.AmountClosingBalance AS C, L.AccountDimension1 AS A FROM AccountingRegister.Ledger.BalanceAndTurnovers") + table + wxT(" AS L"), figures, interval)) {
			ibString line;
			for (const ibString& figure : figures)
				line << (line.IsEmpty() ? wxT("") : wxT(" ")) << (row.at(figure).IsNull() ? ibString(wxT("NULL")) : row.at(figure).GetString().IsEmpty() ? ibString(wxT("-")) : row.at(figure).GetString());
			told.insert(line.ToStdString());
		}
		return told;
	};
	using ibLines = std::multiset<std::string>;
	const ibLines whole = { "Sales NULL 100 0 NULL", "Wages NULL 0 30 NULL", "- NULL 5 0 NULL", "NULL 0 0 0 75" };
	EXPECT_EQ(rows(wxT("(&From, &To)")), whole);
	EXPECT_EQ(rows(wxT("(&From, &To, Month)")), whole);
	EXPECT_EQ(rows(wxT("(&From, &To, Recorder)")), (ibLines{ "Sales NULL 100 0 NULL", "Wages NULL 0 30 NULL", "- NULL 5 0 NULL",
		"NULL 0 0 0 100", "NULL 100 0 0 70", "NULL 70 0 0 75" }));
}

// ⭐ …AND ITS BALANCE HAS NO GROUP OF ITS OWN (#980): grouped by the flow, a desk shows its flows, "none named" as one of
// them, and the balance on the desk. A desk nothing moved, an account with no such breakdown and a row an outer join met
// nothing for keep the group they had.
TEST_F(AccountingFlows, ABalanceKeptAlongNoValueIsTheParentsInTotals)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(PostCash(ibAccountingRecordType::eDebit,  wxT("Till"), wxT("Sales"), 40));    // 10 March, before the interval
	ASSERT_NO_FATAL_FAILURE(PostCash(ibAccountingRecordType::eDebit,  wxT("Main"), wxT("Sales"), 100));   // 11
	ASSERT_NO_FATAL_FAILURE(PostCash(ibAccountingRecordType::eCredit, wxT("Main"), wxT("Wages"), 30));    // 12
	ASSERT_NO_FATAL_FAILURE(PostCash(ibAccountingRecordType::eDebit,  wxT("Main"), wxT(""), 5));          // 13
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Acme"), 7));                        // 14
	const std::map<ibString, ibValue> interval = {
		{ wxT("From"), ibValue(ibDateTime(2026, 3, 11)) }, { wxT("To"), ibValue(ibDateTime(2026, 3, 31)) } };
	// The headings of the two levels, in order; the records under them are not looked at.
	const auto headings = [&](const ibString& text) {
		std::set<std::string> told;
		for (const std::string& line : Tree(text, { wxT("A"), wxT("F"), wxT("D"), wxT("C") }, interval))
			if (line.rfind("...", 0) != 0)
				told.insert(line);
		return told;
	};
	using ibHeadings = std::set<std::string>;
	const ibString by = wxT(" TOTALS SUM(D), SUM(C) BY A, F");
	const ibString byRecorder = wxT(" FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, &To, Recorder");
	const ibString table = byRecorder + wxT(", MovementsAndBoundaries) AS L");
	const ibString read = wxT("SELECT L.AccountDimension1 AS A, L.AccountDimension2 AS F, L.Recorder AS R, L.AmountTurnoverDr AS D, L.AmountClosingBalance AS C") + table;
	const ibHeadings expected = { ". Acme NULL 7 7", ". Main NULL 105 75", ". Till NULL 0 40",
		".. Acme  7 7", ".. Main  5 NULL", ".. Main Sales 100 NULL", ".. Main Wages 0 NULL", ".. Till NULL 0 40" };
	EXPECT_EQ(headings(read + by), expected);
	EXPECT_EQ(headings(wxT("SELECT T.A AS A, T.F AS F, T.R AS R, T.D AS D, T.C AS C FROM (") + read + wxT(") AS T") + by), expected);
	EXPECT_EQ(headings(read + wxT(" TOTALS SUM(D), SUM(C) BY A HIERARCHY, F")), expected) << "the snapshot's road";
	// ...by months and whole, where no moment is read: the balance is added up, and is one by what its field is.
	for (const wxChar* cut : { wxT("(&From, &To, Month)"), wxT("(&From, &To)") })
		EXPECT_EQ(headings(wxT("SELECT L.AccountDimension1 AS A, L.AccountDimension2 AS F, L.AmountTurnoverDr AS D, L.AmountClosingBalance AS C "
			"FROM AccountingRegister.Ledger.BalanceAndTurnovers") + ibString(cut) + wxT(" AS L") + by), expected) << ibString(cut);
	EXPECT_EQ(headings(wxT("SELECT L.AccountDimension1 AS A, L.AccountDimension2 AS F, L.Recorder AS R, SUM(L.AmountTurnoverDr) AS D, SUM(L.AmountClosingBalance) AS C")
		+ byRecorder + wxT(") AS L GROUP BY L.AccountDimension1, L.AccountDimension2, L.Recorder") + by),
		expected) << "a desk nothing moved is a row by document too, with what it stands at";

	EXPECT_EQ(headings(wxT("SELECT 1 AS A, T.Who AS F, 0 AS D, B.AmountClosingBalance AS C, B.Period AS P, B.AccountDimension1 AS Desk "
		"FROM AccountingRegister.Ledger.BalanceAndTurnovers(&From, &To, Month) AS B LEFT JOIN "
		"(SELECT M.AccountDimension1 AS Who FROM AccountingRegister.Ledger.Turnovers(&From, &To) AS M WHERE M.AccountDimension2 = \"Wages\") AS T "
		"ON T.Who = B.AccountDimension1") + by),
		(ibHeadings{ ". 1 NULL 0 122", ".. 1 Main 0 75", ".. 1 NULL 0 47" }));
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

// ⭐ A BALANCE OVER ACCOUNTS OF ONE SIDE STANDS ON THAT SIDE, the account named or not: an employee overpaid is a credit
// below zero among the wages owed. It went to the debit, on the side of its net, and the wages lost him.
TEST_F(AccountingWages, ABalanceOverPassiveAccountsIsACredit)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("Owed"), 100, wxT("Wages")));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("Owed"), 30, wxT("Bonuses")));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Overpaid"), 45, wxT("Wages")));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Settled"), 20, wxT("Wages")));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("Settled"), 20, wxT("Bonuses")));

	const ibString both = wxT("Account IN (VALUE(ChartOfAccounts.Accounts.Wages), VALUE(ChartOfAccounts.Accounts.Bonuses))");
	const auto sides = [&](const ibString& debit, const ibString& credit, const ibString& reading) {
		SCOPED_TRACE(reading.ToStdString());
		std::map<ibString, Sides> named;
		for (const auto& row : Ask(wxT("SELECT L.AccountDimension1 AS Who, L.") + debit + wxT(" AS Dr, L.") + credit
			+ wxT(" AS Cr FROM AccountingRegister.Ledger.") + reading + wxT(" AS L")))
			named[row.first] = row.second;
		EXPECT_EQ(named.size(), 2u) << "Settled comes to nothing over the two";
		ExpectSides(named[wxT("Owed")], 0, 130, "the one owed");
		ExpectSides(named[wxT("Overpaid")], 0, -45, "the one overpaid");
	};
	sides(wxT("AmountBalanceDr"), wxT("AmountBalanceCr"), wxT("Balance(, ") + both + wxT(")"));

	// …by document, worked out in memory.
	std::vector<std::string> told;
	for (const std::map<ibString, ibValue>& row : Rows(wxT("SELECT L.AccountDimension1 AS Who, L.Recorder AS R, L.AmountClosingBalanceDr AS Dr, "
		"L.AmountClosingBalanceCr AS Cr FROM AccountingRegister.Ledger.BalanceAndTurnovers(, , Recorder, , ") + both + wxT(") AS L"),
		{ wxT("Who"), wxT("Dr"), wxT("Cr") }))
		if (row.at(wxT("Who")).GetString() == wxT("Overpaid"))
			told.push_back((row.at(wxT("Dr")).GetString() + wxT(" ") + row.at(wxT("Cr")).GetString()).ToStdString());
	EXPECT_EQ(told, std::vector<std::string>{ "0 -45" });

	// An account of both sides among them, and no side is theirs: the net's own.
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Overpaid"), 5));
	for (const auto& row : Ask(wxT("SELECT L.AccountDimension1 AS Who, L.AmountBalanceDr AS Dr, L.AmountBalanceCr AS Cr FROM AccountingRegister.Ledger.Balance() AS L")))
		if (row.first == wxT("Overpaid"))
			ExpectSides(row.second, 50, 0, "over accounts of different sides");
}

// ⭐ WHETHER A ROW HAS ITS WHOLE BREAKDOWN IS ASKED ONCE A READING. Written out in every balance the reading folds, the
// question stood in the statement a hundred times over, each a read of the chart's kinds: beside another read of the
// register it passed the 256 tables Firebird lets a statement read.
TEST_F(AccountingReadings, ByKind_WhetherTheBreakdownIsWhole_IsAskedOnce)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("Owes us"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("We owe"), 40));
	const std::map<ibString, ibValue> kind = { { wxT("Kind"),
		Reference(analytics, analytics->FindPredefinedValue(ibString(wxT("Counterparty")))->m_guid) } };
	const ibString kindsTable = chart->GetAccountDimensionKindsTable()->GetQueryable()->GetQueryTableName();

	for (const auto& [figures, reading] : {
		std::pair(ibString(wxT("L.AmountBalanceDr AS Dr, L.AmountBalanceCr AS Cr, L.AmountBalance AS Net")), ibString(wxT("Balance(, , &Kind, )"))),
		std::pair(ibString(wxT("L.AmountClosingBalanceDr AS Dr, L.AmountClosingBalanceCr AS Cr, L.AmountOpeningBalance AS Net")),
		          ibString(wxT("BalanceAndTurnovers(, , , , , &Kind)"))) }) {
		SCOPED_TRACE(reading.ToStdString());
		std::vector<std::map<ibString, ibValue>> rows;
		const SentToDatabase sent = MeasureSent([&] { rows = Rows(wxT("SELECT L.Account.Code AS Code, L.AccountDimension1 AS Who, ") + figures
			+ wxT(" FROM AccountingRegister.Ledger.") + reading + wxT(" AS L ORDER BY Who"), { wxT("Who"), wxT("Dr"), wxT("Cr") }, kind); });
		ASSERT_EQ(rows.size(), 2u);
		ExpectSides({ rows[0].at(wxT("Dr")).GetNumber(), rows[0].at(wxT("Cr")).GetNumber() }, 100, 0, "the one who owes");
		ExpectSides({ rows[1].at(wxT("Dr")).GetNumber(), rows[1].at(wxT("Cr")).GetNumber() }, 0, 40, "the one who is owed");
		EXPECT_GT(Mentions(sent, kindsTable), 0u) << sent;
		EXPECT_LE(Mentions(sent, kindsTable), 4u) << sent;
	}
}

// ⭐ TURNOVERS OF A QUERY THAT NAMES NEITHER THE ACCOUNT NOR THE CORRESPONDENT ARE ONE ROW A KEY: folded over the reading
// by account, they were grouped by a correspondent that reading leaves out, and the database refused the column.
TEST_F(AccountingCorrespondence, Turnovers_NeitherAccountNamed_FoldWithoutTheCorrespondent)
{
	if (!ready) return;
	const ibValue first = Reference(document, ibGuid(ibGuid::newGuid()));
	ASSERT_NO_FATAL_FAILURE(PostPair(first, ibDateTime(2026, 3, 10), 1, wxT("A"), wxT("B"), 100));
	ASSERT_NO_FATAL_FAILURE(PostPair(first, ibDateTime(2026, 3, 10), 2, wxT("A"), wxT("C"), 40));

	const std::vector<std::map<ibString, ibValue>> whole = Rows(
		wxT("SELECT T.AmountTurnoverDr AS Dr, T.AmountTurnoverCr AS Cr FROM AccountingRegister.Ledger.Turnovers() AS T"), { wxT("Dr"), wxT("Cr") });
	ASSERT_EQ(whole.size(), 1u);
	ExpectSides({ whole[0].at(wxT("Dr")).GetNumber(), whole[0].at(wxT("Cr")).GetNumber() }, 140, 140, "whole");
	const std::vector<std::map<ibString, ibValue>> named = Rows(
		wxT("SELECT T.AccountDimension1 AS Who, T.AmountTurnoverDr AS Dr, T.AmountTurnoverCr AS Cr FROM AccountingRegister.Ledger.Turnovers() AS T ORDER BY Who"),
		{ wxT("Who"), wxT("Dr"), wxT("Cr") });
	ASSERT_EQ(named.size(), 3u);
	ExpectSides({ named[0].at(wxT("Dr")).GetNumber(), named[0].at(wxT("Cr")).GetNumber() }, 140, 0, "A");
	ExpectSides({ named[2].at(wxT("Dr")).GetNumber(), named[2].at(wxT("Cr")).GetNumber() }, 0, 40, "C");
}

// ⭐ A TEMPORARY TABLE KEEPS WHAT AN ANALYTIC HOLDS, not what it declares: a characteristic is a class no value carries, and a
// column typed by it had no field a link could compare ("Column unknown: oes_copy_1.F", 2026-12-31).
TEST_F(AccountingReadings, AnAnalyticKeptInATemporaryTableIsLinkedByItsValue)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("A"), 100));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eDebit, wxT("A"), 10));
	ASSERT_NO_FATAL_FAILURE(Post(ibAccountingRecordType::eCredit, wxT("B"), 40));

	const ibString kept = wxT("SELECT R.AccountDimension1 AS F INTO Kept FROM AccountingRegister.Ledger AS R; ");
	const auto count = [this](const ibString& text) {
		const std::vector<std::map<ibString, ibValue>> rows = Rows(text, { wxT("N") });
		return rows.size() == 1u ? rows[0].at(wxT("N")).GetInteger() : -1;
	};
	EXPECT_EQ(count(wxT("SELECT COUNT(*) AS N FROM AccountingRegister.Ledger AS A INNER JOIN AccountingRegister.Ledger AS B ON A.AccountDimension1 = B.AccountDimension1")), 5);
	EXPECT_EQ(count(kept + wxT("SELECT COUNT(*) AS N FROM Kept AS A INNER JOIN Kept AS B ON A.F = B.F")), 5);
	EXPECT_EQ(count(kept + wxT("SELECT COUNT(*) AS N FROM Kept AS A INNER JOIN AccountingRegister.Ledger AS B ON A.F = B.AccountDimension1")), 5);
	EXPECT_EQ(count(kept + wxT("SELECT COUNT(*) AS N FROM Kept AS A WHERE A.F = A.F")), 3);
}
