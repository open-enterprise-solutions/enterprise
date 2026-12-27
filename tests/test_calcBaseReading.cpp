// =============================================================================
// OES Enterprise — `Base<Register>`, the calculation register's base as a table, over a register an application declares
// and applies: who is paid (two employees of two firms), a salary each, and a bonus taking its base from the salaries.
//
// ⭐ A BASE IS SUMMED OF THE RECORDS ITS READER MAY READ. Held to no dimension, the bonus takes the salaries of both; a
// clerk restricted to one firm was shown the sum of both too, though every record of the other was closed to them. And
// the restriction walks a reference (`x.Employee.Firm`), which a table computed in memory refused whole.
//
// …AND A SECTION IS A COLUMN OF ITS OWN: a register taking its base from itself publishes `Employee` and
// `EmployeeSection` side by side; under one physical name the second came back empty.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <wx/filename.h>
#include <wx/init.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "frmserver/mcp/mcpTool.h"
#include "core/clsid.h"
#include "core/query/queryParser.h"
#include "core/serialize/dataBuilder.h"
#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/backend_type.h"   // ibBackendMetaDescriptionMemory - a property's value as its node
#include "backend/compiler/compileCode.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/partial/calculationRegister.h"
#include "backend/metaCollection/partial/chartOfCalculationTypes.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/metaCollection/resource/metaResourceObject.h"
#include "backend/query/columnLayout.h"   // ColumnFieldNames
#include "backend/query/dataQueryBuilder.h"
#include "backend/query/queryLowering.h"
#include "backend/query/queryable.h"   // ibSourceMetaDataScope - the application a query's names resolve in
#include "backend/query/queryableFactory.h"   // ibQueryableSourceDescriptor - the base, found by its name
#include "backend/query/provider/database/structure/schemaBuilder.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/restructureInfo.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/userInfo.h"

#include "activeMetaDataAccess.h"
#include "queryAnswer.h"

namespace {

struct CalcBaseReading : ::testing::Test {
	wxInitializer m_wxInit;
	// RunDatabase sets this thread's code style to the application's; put back, as the other fixtures that run one do.
	const short m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString dbPath;
	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObject* document = nullptr;
	ibValueMetaObjectRecordDataHierarchyMutableRef* employees = nullptr;
	ibValueMetaObjectChartOfCalculationTypes* types = nullptr;
	ibValueMetaObjectCalculationRegister* reg = nullptr;
	ibValueMetaObjectDimension* employee = nullptr;
	ibValueMetaObjectRole* role = nullptr;
	std::shared_ptr<ibSession> session;
	int posted = 0;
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
		dbPath = wxFileName::CreateTempFileName(wxT("oescalcbase"));   // a file: a second connection sees the same rows
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/4, /*minIdle=*/0);

		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ASSERT_NO_FATAL_FAILURE(Declare());
		ASSERT_NO_FATAL_FAILURE(Apply());
		ASSERT_NO_FATAL_FAILURE(Post(wxT("Anna"), wxT("Salary"), 100));
		ASSERT_NO_FATAL_FAILURE(Post(wxT("Boris"), wxT("Salary"), 70));
		ASSERT_NO_FATAL_FAILURE(Post(wxT("Anna"), wxT("Bonus"), 0));
		ready = true;
	}

	void TearDown() override
	{
		if (session != nullptr)
			session->ClearRoot();   // its runtime let go before the application closes
		session.reset();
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

	void Call(const ibString& name, const ibDataNode& params)
	{
		const ibMcpTool* tool = ibFindMcpTool(name);
		ASSERT_NE(tool, nullptr) << name.ToStdString();
		ibDataNode result;
		ibString why;
		ASSERT_TRUE(tool->Call(params, result, why)) << name.ToStdString() << ": " << why.ToStdString();
	}

	void Predefine(const ibValueMetaObject* object, const ibString& name, const ibString& code,
		const std::shared_ptr<ibDataNode>& values, const std::shared_ptr<ibDataNode>& lines = nullptr)
	{
		ibDataNode params;
		params.SetValue(ibT("id"), (std::int32_t)object->GetMetaId());
		params.SetValue(ibT("name"), name);
		params.SetValue(ibT("code"), code);
		if (values)
			params.AddField(ibT("values"), ibDataValue::Child(values));
		if (lines)
			params.AddField(ibT("lines"), ibDataValue::Child(lines));
		Call(wxT("predefined_add"), params);
	}

	void Declare()
	{
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		document = cfg->CreateMetaObject(g_metaDocumentCLSID, root, false);
		ASSERT_NE(document, nullptr);
		document->SetName(wxT("Payroll"));
		employees = dynamic_cast<ibValueMetaObjectRecordDataHierarchyMutableRef*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		ASSERT_NE(employees, nullptr);
		employees->SetName(wxT("Employees"));
		auto* firm = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, employees, false));
		ASSERT_NE(firm, nullptr);
		firm->SetName(wxT("Firm"));
		firm->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);

		types = dynamic_cast<ibValueMetaObjectChartOfCalculationTypes*>(cfg->CreateMetaObject(g_metaChartOfCalculationTypesCLSID, root, false));
		ASSERT_NE(types, nullptr);
		types->SetName(wxT("Accruals"));
		ASSERT_TRUE(types->GetProperty(ibT("BaseDependence"))->SetNodeValue(ibDataValue::Int(ibBaseDependence::eBaseByRegistrationPeriod)));

		reg = dynamic_cast<ibValueMetaObjectCalculationRegister*>(cfg->CreateMetaObject(g_metaCalculationRegisterCLSID, root, false));
		ASSERT_NE(reg, nullptr);
		reg->SetName(wxT("Accrual"));
		ibDataValue bound;
		ASSERT_TRUE(ibBackendMetaDescriptionMemory::WriteNode(bound, ibMetaDescription(types->GetAppMetaId()), cfg.get()));
		// As a saved application says it: what follows from the chart is made as the application runs.
		ASSERT_TRUE(reg->GetProperty(ibT("ChartOfCalculationTypes"))->SetNodeValue(bound));
		for (const ibString& period : { ibString(wxT("UseActionPeriod")), ibString(wxT("UseBasePeriod")) })
			ASSERT_TRUE(reg->GetProperty(period)->SetNodeValue(ibDataValue::Bool(false)));   // the base is the month's
		ASSERT_TRUE(reg->GetProperty(ibT("UseRecalculation"))->SetNodeValue(ibDataValue::Bool(true)));
		employee = dynamic_cast<ibValueMetaObjectDimension*>(cfg->CreateMetaObject(g_metaDimensionCLSID, reg, false));
		ASSERT_NE(employee, nullptr);
		employee->SetName(wxT("Employee"));
		employee->GetTypeDesc().SetDefaultMetaType(reference_to_clsid(employees->GetAppMetaId(), clsid_metaclass(employees->GetClassType())));
		auto* result = dynamic_cast<ibValueMetaObjectResource*>(cfg->CreateMetaObject(g_metaResourceCLSID, reg, false));
		ASSERT_NE(result, nullptr);
		result->SetName(wxT("Result"));
		result->GetTypeDesc().SetNumber(15, 2);
		reg->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
			reference_to_clsid(document->GetAppMetaId(), clsid_metaclass(document->GetClassType())));

		role = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_NE(role, nullptr);
		role->SetName(wxT("Clerk"));
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));   // it would filter nothing
		ASSERT_TRUE(cfg->RunDatabase());

		const auto firmOf = [](const ibString& name) {
			auto values = std::make_shared<ibDataNode>();
			values->SetValue(ibT("Firm"), name);
			return values;
		};
		ASSERT_NO_FATAL_FAILURE(Predefine(employees, wxT("Anna"), wxT("1"), firmOf(wxT("Ours"))));
		ASSERT_NO_FATAL_FAILURE(Predefine(employees, wxT("Boris"), wxT("2"), firmOf(wxT("Theirs"))));
		ASSERT_NO_FATAL_FAILURE(Predefine(types, wxT("Salary"), wxT("1"), nullptr));
		ASSERT_NO_FATAL_FAILURE(Predefine(types, wxT("Allowance"), wxT("3"), nullptr));
		ASSERT_NO_FATAL_FAILURE(Predefine(types, wxT("Loan"), wxT("4"), nullptr));   // ...which feeds nobody
		const auto feeds = [](const ibString& type) {
			auto line = std::make_shared<ibDataNode>();
			line->SetValue(ibT("CalculationType"), type);
			return ibDataValue::Child(line);
		};
		auto lines = std::make_shared<ibDataNode>();
		lines->AddField(ibT("Base"), ibDataValue::Array({ feeds(wxT("Salary")), feeds(wxT("Allowance")) }));
		ASSERT_NO_FATAL_FAILURE(Predefine(types, wxT("Bonus"), wxT("2"), nullptr, lines));
	}

	void Apply()
	{
		ibRestructureInfo report;
		ASSERT_EQ(DiffSnapshots(nullptr, cfg->BuildSchemaSnapshot(), nullptr, &report), 1);
		ASSERT_FALSE(report.HasErrors());
		if (db_query->IsActiveTransaction())
			db_query->Commit();
		ibSchemaBuilder(nullptr).Flush();
		if (db_query->IsActiveTransaction())
			db_query->Commit();
	}

	ibValue Reference(const ibValueMetaObject* object, const ibGuid& guid) const
	{
		return ibValue(ibValueReferenceDataObject::Create(cfg.get(), object->GetAppMetaId(), guid));
	}

	// A record of March 2026.
	void Post(const ibString& who, const ibString& type, int amount)
	{
		PostRecord(employees->FindPredefinedValue(who)->m_guid, type, amount);
	}
	void PostRecord(const ibGuid& who, const ibString& type, int amount)
	{
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(reg->GetQueryable());
		q.SetValue(reg->GetRegisterActive()->GetQueryColumn(), ibValue(true));
		q.SetValue(reg->GetRegistrationPeriod()->GetQueryColumn(), ibValue(ibDateTime(2026, 3, 1, 0, 0, 0)));
		q.SetValue(reg->GetRegisterRecorder()->GetQueryColumn(), Reference(document, ibGuid(ibGuid::newGuid())));
		q.SetValue(reg->GetRegisterLineNumber()->GetQueryColumn(), ibValue(ibNumber(++posted)));
		q.SetValue(reg->GetStorno()->GetQueryColumn(), ibValue(false));
		q.SetValue(reg->GetCalculationType()->GetQueryColumn(), Reference(types, types->FindPredefinedValue(type)->m_guid));
		q.SetValue(employee->GetQueryColumn(), Reference(employees, who));
		q.SetValue(reg->GetResourceArrayObject().front()->GetQueryColumn(), ibValue(ibNumber(amount)));
		ASSERT_TRUE(q.Insert());
	}

	// A clerk who reads the records of their own firm, by the employee's.
	bool SessionOfAClerk()
	{
		const_cast<ibValueMetaObjectManagerModule*>(role->GetRoleModule())->SetModuleText(
			wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n")
			wxT("{\n")
			wxT("\tif (Source.Type == Type(\"CalculationRegisterRecordKey.Accrual\")) {\n")
			wxT("\t\tSource = Source.Where(Function(x) { Return x.Employee.Firm == \"Ours\"; });\n")
			wxT("\t}\n")
			wxT("\tAllowed = True;\n")
			wxT("}\n"));
		session = std::make_shared<ibSession>(wxT("payroll-clerk"), ibSessionKind::Workspace);
		ibUserInfo user;
		user.m_strUserGuid = wxT("55555555-5555-5555-5555-555555555555");
		user.m_strUserName = wxT("clerk");
		ibUserInfo::ibUserRole membership;
		membership.m_miRoleId = role->GetAppMetaId();
		membership.m_strRoleName = wxT("Clerk");
		user.m_roleArray.push_back(membership);
		ibSessionRegistry* registry = ibApplicationInstance::GetSessionRegistry();
		if (registry == nullptr)
			return false;
		registry->InstallUser(session.get(), user, wxEmptyString);
		ibSessionScope bound(session.get());
		if (session->CreateRoot(cfg.get()) == nullptr)
			return false;
		try {
			return session->CompileRoot();
		}
		catch (const ibBackendException& err) {
			ADD_FAILURE() << err.GetErrorDescription().ToStdString();
			return false;
		}
	}

	// The rows of a query of two outputs: Who and Figure, the figures of one added up.
	std::map<ibString, ibNumber> Ask(const ibString& text) const
	{
		const ibSourceMetaDataScope application(cfg.get());
		std::map<ibString, ibNumber> out;
		const std::vector<ibQueryLowering::ibQueryPackageResult> answers =
			ibQueryLowering::ExecutePackage(ibQueryParser().ParsePackage(text), {});
		if (answers.empty() || answers.back().m_result == nullptr)
			return out;
		while (answers.back().m_result->Next())
			out[AnswerOf(answers.back(), wxT("Who")).GetString()] += AnswerOf(answers.back(), wxT("Figure")).GetNumber();
		return out;
	}
};

void ExpectFigure(std::map<ibString, ibNumber> got, const ibString& who, int figure)
{
	EXPECT_EQ(0, got[who].Compare(ibNumber(figure))) << who.ToStdString() << ": " << got[who].ToString();
}

// A bonus' base, broken down by whose salaries it is.
const ibString kBySection =
	wxT("SELECT B.EmployeeSection.Code AS Who, B.ResultBase AS Figure ")
	wxT("FROM CalculationRegister.Accrual.BaseAccrual(, , , , , \"Employee\") AS B WHERE B.ResultBase > 0");
// …and whole, under the record that asks for it.
const ibString kWhole =
	wxT("SELECT B.Employee.Code AS Who, B.ResultBase AS Figure ")
	wxT("FROM CalculationRegister.Accrual.BaseAccrual() AS B WHERE B.ResultBase > 0");

} // namespace

// Two columns of one table under one physical field are one column to whatever copies the rows.
TEST_F(CalcBaseReading, EveryColumnOfTheBaseHasFieldsOfItsOwn)
{
	if (!ready) return;
	const ibQueryableSourceDescriptor* const source = cfg->GetSourceFactory()->FindDescriptor(wxT("CalculationRegister"), wxT("Accrual.BaseAccrual"));
	ASSERT_NE(source, nullptr);
	const std::shared_ptr<const ibBackendQueryable> surface = source->GetConditionScope();
	ASSERT_NE(surface, nullptr);
	std::set<ibString> fields;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : surface->GetQueryColumns())
		for (const ibString& field : ColumnFieldNames(*column))
			EXPECT_TRUE(fields.insert(field).second) << column->GetName().ToStdString() << ": " << field.ToStdString();
}

// The people, the type, and then a DATE: without one in the index a month's base read every record its people ever had.
TEST_F(CalcBaseReading, TheLookupIndexEndsWithTheDayTheRecordsAreAskedBy)
{
	if (!ready) return;
	const auto closing = [this]() -> std::shared_ptr<const ibBackendQueryColumn> {
		ibSchemaSnapshot snapshot;
		reg->ContributeTables(snapshot);
		for (const ibSchemaTable& table : snapshot.Tables())
			for (const ibSchemaIndex& index : table.m_indexes)
				if (index.m_name.EndsWith(wxT("_DIX")) && index.m_columns.size() == 3u && index.m_columns.front() == employee->GetQueryColumn())
					return index.m_columns.back();
		return nullptr;
	};
	EXPECT_EQ(closing(), reg->GetRegistrationPeriod()->GetQueryColumn()) << "no action period is kept - the month of registration";

	ASSERT_TRUE(reg->GetProperty(ibT("UseActionPeriod"))->SetNodeValue(ibDataValue::Bool(true)));
	EXPECT_EQ(closing(), reg->GetActionPeriodEnd()->GetQueryColumn());
	ASSERT_TRUE(reg->GetProperty(ibT("UseActionPeriod"))->SetNodeValue(ibDataValue::Bool(false)));
}

TEST_F(CalcBaseReading, ABaseHeldToNoDimensionIsOfEveryRecordAndASectionSaysWhose)
{
	if (!ready) return;
	const std::map<ibString, ibNumber> whole = Ask(kWhole);
	ASSERT_EQ(whole.size(), 1u);
	ExpectFigure(whole, whole.begin()->first, 170);

	const std::map<ibString, ibNumber> sections = Ask(kBySection);
	ASSERT_EQ(sections.size(), 2u) << "a section says whose records it is of, not whose base";
	int salaries = 0;
	for (const auto& [who, figure] : sections) {
		EXPECT_FALSE(who.IsEmpty());
		salaries += figure.Compare(ibNumber(100)) == 0 ? 100 : figure.Compare(ibNumber(70)) == 0 ? 70 : 0;
	}
	EXPECT_EQ(salaries, 170);
}

TEST_F(CalcBaseReading, ABaseIsSummedOfTheRecordsItsReaderMayRead)
{
	if (!ready) return;
	ASSERT_TRUE(SessionOfAClerk());
	ibSessionScope bound(session.get());

	const std::map<ibString, ibNumber> whole = Ask(kWhole);   // refused whole, before a role's walk was read in memory
	ASSERT_EQ(whole.size(), 1u);
	ExpectFigure(whole, whole.begin()->first, 100);
	EXPECT_EQ(Ask(kBySection).size(), 1u) << "the other firm's employee is named by nobody";
}

// A mark names whose record is to be calculated anew: it is read as the record is, and was read by anybody (2026-12-27).
TEST_F(CalcBaseReading, AMarkOfRecalculationIsReadUnderTheRightsOfItsRegister)
{
	if (!ready) return;
	for (const ibString& who : { ibString(wxT("Anna")), ibString(wxT("Boris")) }) {
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(reg->GetRecalculationQueryable());
		q.SetValue(reg->GetCalculationType()->GetQueryColumn(), Reference(types, types->FindPredefinedValue(wxT("Bonus"))->m_guid));
		q.SetValue(employee->GetQueryColumn(), Reference(employees, employees->FindPredefinedValue(who)->m_guid));
		ASSERT_TRUE(q.Insert());
	}
	const ibString marks = wxT("SELECT R.Employee.Code AS Who, 1 AS Figure FROM CalculationRegister.Accrual.Recalculation AS R");
	ASSERT_EQ(Ask(marks).size(), 2u);
	{
		ASSERT_TRUE(SessionOfAClerk());
		ibSessionScope bound(session.get());
		EXPECT_EQ(Ask(marks).size(), 1u) << "the mark of the other firm's employee is seen";
		session->ClearRoot();
	}
	ASSERT_TRUE(reg->SetRight(wxT("Read"), role->GetAppMetaId(), false));
	ASSERT_TRUE(SessionOfAClerk());
	ibSessionScope bound(session.get());
	EXPECT_THROW(Ask(marks), ibBackendAccessException);
}

// Each type a bonus is taken of is an entrance of its own into the records: all of them are summed, another type is not.
TEST_F(CalcBaseReading, ABaseIsOfEveryTypeThatFeedsItAndOfNoOther)
{
	if (!ready) return;
	ASSERT_NO_FATAL_FAILURE(Post(wxT("Anna"), wxT("Allowance"), 20));
	ASSERT_NO_FATAL_FAILURE(Post(wxT("Anna"), wxT("Loan"), 500));
	const std::map<ibString, ibNumber> own = Ask(
		wxT("SELECT B.Employee.Code AS Who, B.ResultBase AS Figure ")
		wxT("FROM CalculationRegister.Accrual.BaseAccrual(, , , \"Employee\", \"Employee\") AS B WHERE B.ResultBase > 0"));
	ASSERT_EQ(own.size(), 1u) << "the bonus is Anna's alone";
	ExpectFigure(own, own.begin()->first, 120);
}

// ⭐ A BASE HELD TO A DIMENSION IS READ IN PORTIONS OF ITS VALUES (kPortion of them a statement): every record finds its own
// whichever portion it stands in, and a type that feeds nobody adds nothing.
TEST_F(CalcBaseReading, EveryRecordOfManyPortionsFindsItsOwnBase)
{
	if (!ready) return;
	constexpr int people = 1100;   // three portions
	db_query->BeginTransaction();
	for (int i = 1; i <= people; ++i) {
		const ibGuid who = i == 700 ? ibGuid(ibNullGuid) : ibGuid(ibGuid::newGuid());   // …and one record names nobody
		ASSERT_NO_FATAL_FAILURE(PostRecord(who, wxT("Salary"), i));
		ASSERT_NO_FATAL_FAILURE(PostRecord(who, wxT("Bonus"), i));   // a bonus holds what its base must be
	}
	db_query->Commit();

	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<ibQueryLowering::ibQueryPackageResult> answers = ibQueryLowering::ExecutePackage(ibQueryParser().ParsePackage(
		wxT("SELECT B.Result AS Who, B.ResultBase AS Figure ")
		wxT("FROM CalculationRegister.Accrual.BaseAccrual(, , , \"Employee\", \"Employee\") AS B WHERE B.ResultBase > 0")), {});
	ASSERT_FALSE(answers.empty());
	ASSERT_NE(answers.back().m_result, nullptr);
	int rows = 0, own = 0;
	while (answers.back().m_result->Next()) {
		++rows;
		if (AnswerOf(answers.back(), wxT("Who")).GetNumber() == AnswerOf(answers.back(), wxT("Figure")).GetNumber())
			++own;
	}
	EXPECT_EQ(rows, people + 1) << "each of the bonuses, and Anna's";
	EXPECT_EQ(own, people) << "Anna's holds 0 of a base of 100; every other holds its own";
}
