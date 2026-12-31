// A document's NumberPeriodicity: readable on the metadata object, kept when the application
// is saved, and the series the next number is taken from. Nonperiodical stays on the bucket every
// number allocated before the setting existed (20000101). Year, quarter, month and day each start
// again when that period of the document's date changes.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/appData.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/partial/document.h"
#include "backend/query/columnLayout.h"
#include "core/serialize/dataBuilder.h"

// After the engine's headers: on Windows wx/init.h brings windows.h, whose GetForm macro would rename
// ibValueRecordDataObject::GetForm in them (GetFormW, unresolved at link).
#include <wx/init.h>

namespace {

ibValueMetaObjectDocument* MakeDocument(ibMetaDataApplicationFile& cfg)
{
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	return dynamic_cast<ibValueMetaObjectDocument*>(
		cfg.CreateMetaObject(g_metaDocumentCLSID, root, /*runObject*/ false));
}

void SetPeriod(ibValueMetaObjectDocument* doc, ibNumberPeriodicity period)
{
	ibProperty* prop = doc->GetProperty(ibT("NumberPeriodicity"));
	ASSERT_NE(prop, nullptr);
	ASSERT_TRUE(prop->SetDataValue(
		ibValue::CreateEnumObject<ibValueEnumNumberPeriodicity>(period)));
}

ibValue ReadPeriod(ibValueMetaObjectDocument* doc)
{
	const long idx = doc->FindProp(wxT("NumberPeriodicity"));
	EXPECT_GE(idx, 0);
	ibValue value;
	EXPECT_TRUE(doc->GetPropVal(idx, value));
	return value;
}

bool SameEnum(const ibValue& value, ibNumberPeriodicity period)
{
	return value.CompareValueEQ(
		ibValue::CreateEnumObject<ibValueEnumNumberPeriodicity>(period));
}

} // namespace

TEST(NumberPeriodicity, TheWordsFoldToTheBucketsAboveTheOldSeries)
{
	const ibDateTime march(2026, 3, 31);
	const ibDateTime april(2026, 4, 1);
	EXPECT_EQ(ibNumberSeriesNonperiodical, ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical, march));
	EXPECT_EQ(ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Year, march),
	          ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Year, april));
	EXPECT_NE(ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Year, march), ibNumberSeriesNonperiodical);
	EXPECT_EQ(ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Quarter, march),
	          ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Quarter, ibDateTime(2026, 1, 1)));
	EXPECT_NE(ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Quarter, march),
	          ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Quarter, april));
	EXPECT_EQ(ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Month, march),
	          ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Month, ibDateTime(2026, 3, 1)));
	EXPECT_NE(ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Month, march),
	          ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Month, april));
	EXPECT_EQ(ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Day, march),
	          ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Day, ibDateTime(2026, 3, 31, 23, 59, 59)));
	EXPECT_NE(ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Day, march),
	          ibDocumentNumberInterval(ibNumberPeriodicity::ibNumberPeriodicity_Day, april));
}

TEST(NumberPeriodicity, ANewDocumentReadsNonperiodical)
{
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectDocument* doc = MakeDocument(cfg);
	ASSERT_NE(doc, nullptr);
	EXPECT_EQ(ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical, doc->GetNumberPeriodicity());
	EXPECT_TRUE(SameEnum(ReadPeriod(doc), ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical));
}

TEST(NumberPeriodicity, TheSettingRoundTrips)
{
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectDocument* doc = MakeDocument(cfg);
	ASSERT_NE(doc, nullptr);
	SetPeriod(doc, ibNumberPeriodicity::ibNumberPeriodicity_Year);

	ibDataNode saved;
	ASSERT_TRUE(doc->SaveNode(saved));
	SetPeriod(doc, ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical);
	ASSERT_TRUE(doc->LoadNode(saved));
	EXPECT_EQ(ibNumberPeriodicity::ibNumberPeriodicity_Year, doc->GetNumberPeriodicity());
	EXPECT_TRUE(SameEnum(ReadPeriod(doc), ibNumberPeriodicity::ibNumberPeriodicity_Year));

	// Absent from an application saved before the setting existed. Loaded into a new document,
	// whose constructor default is nonperiodical: an empty property does not write over that.
	ibDataNode older;
	for (const auto& field : saved.Fields()) {
		if (field.first != wxT("NumberPeriodicity"))
			older.AddField(field.first, field.second);
	}
	ibValueMetaObjectDocument* fresh = MakeDocument(cfg);
	ASSERT_NE(fresh, nullptr);
	ASSERT_TRUE(fresh->LoadNode(older));
	EXPECT_EQ(ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical, fresh->GetNumberPeriodicity());
}

namespace {

// Reaches the protected number generator. A full Write would also build every column of the
// document; the series itself only needs the sequence table and the date/number columns.
class NumberProbe : public ibValueRecordDataObjectDocument {
public:
	explicit NumberProbe(const ibValueMetaObjectDocument* meta)
		: ibValueRecordDataObjectDocument(meta) {}
	void Prepare() { PrepareEmptyObject(); }
	void SetWhen(const ibDateTime& when) {
		SetValueByMetaId(GetMetaObject()->GetDocumentDate()->GetAppMetaId(), ibValue(when));
	}
	ibString TakeNumber(const ibString& prefix) {
		EXPECT_TRUE(GenerateUniqueIdentifier(prefix));
		ibValue number;
		EXPECT_TRUE(GetValueByMetaId(GetMetaObject()->GetDocumentNumber()->GetAppMetaId(), number));
		return number.GetString();
	}
};

struct NumberSeries : ::testing::Test {
	wxInitializer                          m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	std::unique_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectDocument* doc = nullptr;
	ibString numberField;
	ibString dateField;
	ibString table;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		if (!db->Open(wxT(":memory:")))
			GTEST_SKIP() << "in-memory SQLite open failed";
		pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

		cfg = std::make_unique<ibMetaDataApplicationFile>();
		doc = MakeDocument(*cfg);
		ASSERT_NE(doc, nullptr);
		ASSERT_TRUE(cfg->RunDatabase());

		for (const ibColumnSlot& slot : DescribeColumnLayout(*doc->GetDocumentNumber()->GetQueryColumn()))
			if (slot.m_role == ibColumnRole::String) numberField = slot.m_name;
		for (const ibColumnSlot& slot : DescribeColumnLayout(*doc->GetDocumentDate()->GetQueryColumn()))
			if (slot.m_role == ibColumnRole::Date) dateField = slot.m_name;
		ASSERT_FALSE(numberField.IsEmpty());
		ASSERT_FALSE(dateField.IsEmpty());
		table = doc->GetPhysicalTableName();

		db->RunQuery(wxT("%s"), ibString::Format(
			wxT("CREATE TABLE %s (%s TEXT, %s TEXT)"), table, numberField, dateField));
		db->RunQuery(wxT("%s"),
			wxT("CREATE TABLE sys_sequence (interval INTEGER, meta_guid TEXT, prefix TEXT, number INTEGER)"));
		db->RunQuery(wxT("%s"),
			wxT("CREATE UNIQUE INDEX sequence_index ON sys_sequence (interval, meta_guid, prefix)"));
	}
	void TearDown() override {
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	void Use(ibNumberPeriodicity period) { SetPeriod(doc, period); }

	ibString Padded(int n) const {
		const int width = doc->GetDocumentNumber()->GetTypeDesc().GetLength();
		return ibString::Format(wxT("%0*d"), width, n);
	}
	void Plant(const ibDateTime& when, const ibString& number) {
		ibDatabaseQueryBuilder insert;
		ASSERT_GE(insert.Execute(ibInsert(table, {
			{ numberField, ibConst(ibValue(number)) },
			{ dateField,   ibConst(ibValue(when)) },
		})), 1);
	}
	void Plant(const ibDateTime& when, int n) { Plant(when, Padded(n)); }
	ibString Next(const ibDateTime& when, const ibString& prefix = ibEmptyString) {
		NumberProbe probe(doc);
		probe.Prepare();
		probe.SetWhen(when);
		return probe.TakeNumber(prefix);
	}
};

} // namespace

// The row already in this year is seen; the next year starts again, and then continues on its own.
TEST_F(NumberSeries, AYearStartsAgainAndThenContinues)
{
	Use(ibNumberPeriodicity::ibNumberPeriodicity_Year);
	Plant(ibDateTime(2024, 6, 1), 5);
	EXPECT_EQ(Padded(6), Next(ibDateTime(2024, 8, 1)));
	EXPECT_EQ(Padded(7), Next(ibDateTime(2024, 9, 1)));
	EXPECT_EQ(Padded(1), Next(ibDateTime(2025, 1, 15)));
	EXPECT_EQ(Padded(2), Next(ibDateTime(2025, 2, 1)));
}

TEST_F(NumberSeries, AQuarterStartsAgainInApril)
{
	Use(ibNumberPeriodicity::ibNumberPeriodicity_Quarter);
	Plant(ibDateTime(2026, 3, 15), 4);
	EXPECT_EQ(Padded(5), Next(ibDateTime(2026, 3, 20)));
	EXPECT_EQ(Padded(1), Next(ibDateTime(2026, 4, 1)));
}

// No period: a later year continues the same series, including a number already stored.
TEST_F(NumberSeries, NonperiodicalKeepsOneSeriesAcrossYears)
{
	Use(ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical);
	Plant(ibDateTime(2024, 6, 1), 5);
	EXPECT_EQ(Padded(6), Next(ibDateTime(2026, 1, 1)));
	EXPECT_EQ(Padded(7), Next(ibDateTime(2024, 1, 1)));
}

// Periodic and back. The year's series numbered rows the one series' counter never saw, so that
// counter would hand out a number a row already has; it is set to where the rows are instead.
TEST_F(NumberSeries, BackToOneSeriesSkipsTheNumbersTheYearTook)
{
	Use(ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical);
	Plant(ibDateTime(2026, 1, 10), 1);
	EXPECT_EQ(Padded(2), Next(ibDateTime(2026, 1, 20)));
	Plant(ibDateTime(2026, 1, 20), 2);

	Use(ibNumberPeriodicity::ibNumberPeriodicity_Year);
	EXPECT_EQ(Padded(3), Next(ibDateTime(2026, 2, 1)));
	Plant(ibDateTime(2026, 2, 1), 3);
	EXPECT_EQ(Padded(4), Next(ibDateTime(2026, 3, 1)));
	Plant(ibDateTime(2026, 3, 1), 4);

	Use(ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical);
	EXPECT_EQ(Padded(5), Next(ibDateTime(2026, 4, 1)));
	Plant(ibDateTime(2026, 4, 1), 5);
	EXPECT_EQ(Padded(6), Next(ibDateTime(2026, 5, 1)));
}

// Rows brought in from elsewhere are padded to a width of their own, and as text the shorter of two codes may
// stand above the longer. The series goes on from the greatest NUMBER, whether its counter is made anew…
TEST_F(NumberSeries, ANewCounterGoesOnFromTheGreatestNumberNotTheGreatestText)
{
	const ibDateTime day(2026, 3, 1);
	const int width = doc->GetDocumentNumber()->GetTypeDesc().GetLength();
	const auto code = [&](int n) { return ibT("A-") + ibString::Format(wxT("%0*d"), width - 2, n); };
	Plant(day, ibString::Format(wxT("A-%0*d"), width - 3, 67));   // one digit narrower than this document writes
	Plant(day, code(68));
	Plant(day, code(69));
	EXPECT_EQ(code(70), Next(day, ibT("A-")));
}

// …or has fallen behind its rows: it is set right once, and does not come back to a number already taken.
TEST_F(NumberSeries, ACounterBehindCodesOfAnotherWidthIsSetRightOnce)
{
	const ibDateTime day(2026, 3, 1);
	const int width = doc->GetDocumentNumber()->GetTypeDesc().GetLength();
	const auto code = [&](int n) { return ibT("A-") + ibString::Format(wxT("%0*d"), width - 2, n); };
	Plant(day, ibString::Format(wxT("A-%0*d"), width - 3, 67));
	EXPECT_EQ(code(68), Next(day, ibT("A-")));
	Plant(day, code(68));
	Plant(day, code(69));   // typed by hand, past the counter
	Plant(day, code(70));
	EXPECT_EQ(code(71), Next(day, ibT("A-")));
	Plant(day, code(71));
	EXPECT_EQ(code(72), Next(day, ibT("A-")));
}

// A longer prefix, and a code that is no number, belong to no count of the shorter prefix.
TEST_F(NumberSeries, CodesOfALongerPrefixAreNotCounted)
{
	const ibDateTime day(2026, 3, 1);
	const int width = doc->GetDocumentNumber()->GetTypeDesc().GetLength();
	Plant(day, 5);
	Plant(day, ibT("A-") + ibString::Format(wxT("%0*d"), width - 2, 900));
	Plant(day, ibT("copy"));
	EXPECT_EQ(Padded(6), Next(day));
}
