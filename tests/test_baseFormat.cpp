// THE STAMP every stored thing carries (ibFormatStamp, core/build.h), and the base's own — sys_format. Read at the
// base's opening before anything else of it, and nothing written (ibApplicationInstance::ReadFormat): a new base
// is born in the format this platform writes, an older one is read as it is, a newer platform's is refused and left as
// it was. Brought up by an update of its application (UpgradeFormat), which says this platform updated it.

#include <gtest/gtest.h>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "core/build.h"
#include "core/memory/memoryStream.h"

// A base's format row is made as the base is; the test makes it, then reads it as the opening does (ReadFormat) and
// brings it up as the update does (UpgradeFormat).
struct FormatSchemaAccess {
	static void CreateTableFormat(const ibFormatStamp& created) { ibApplicationInstance::CreateTableFormat(created); }
};

// ---- the stamp -----------------------------------------------------------------------------------------------------

// What is written reads back: the format and the platform that wrote it.
TEST(FormatStamp, WriteRead_GivesTheFormatAndThePlatform)
{
	ibWriterMemory writer;
	ibFormatStamp(kApplicationFormatVersion).Write(writer);
	ibReaderMemory reader(writer.buffer());
	const ibFormatStamp read = ibFormatStamp::Read(reader);
	EXPECT_EQ(read.GetVersion(), kApplicationFormatVersion);
	EXPECT_EQ(read.GetPlatform(), FormatVersion(GetBuildVersion()));
	EXPECT_TRUE(reader.eof());
}

// A carrier written before it said its format holds none: the first format, the platform unknown.
TEST(FormatStamp, Read_NothingWritten_IsTheFirstFormat)
{
	ibWriterMemory writer;
	ibReaderMemory reader(writer.buffer());
	const ibFormatStamp read = ibFormatStamp::Read(reader);
	EXPECT_EQ(read.GetVersion(), 1u);
	EXPECT_TRUE(read.GetPlatform().IsEmpty());
}

// ⭐ AN OLDER OR THE SAME FORMAT IS READ, A NEWER ONE IS REFUSED — its owner brings an older one up.
TEST(FormatStamp, Check_OlderAndSameRead_NewerRefused)
{
	EXPECT_NO_THROW(ibFormatStamp(1, ibT("2.0.0.1")).Check(2));
	EXPECT_NO_THROW(ibFormatStamp(2, ibT("2.0.0.1")).Check(2));
	EXPECT_THROW(ibFormatStamp(3, ibT("9.9.9.9999")).Check(2), ibCoreException);
}

// ---- the base's ----------------------------------------------------------------------------------------------------

namespace {

struct ibFormatRow {
	unsigned int formatVersion = 0;
	ibString createdPlatform;
	ibString updatedPlatform;
};

ibFormatRow ReadRow()
{
	ibDatabaseQueryBuilder q;
	ibQueryResult result = q.ExecuteIR(ibQueryIR(ibProject(ibScan(format_table), {
		{ ibCol(ibT("formatVersion")),   ibEmptyString },
		{ ibCol(ibT("createdPlatform")), ibEmptyString },
		{ ibCol(ibT("updatedPlatform")), ibEmptyString },
	})));
	ibFormatRow row;
	if (result.Next()) {
		row.formatVersion = static_cast<unsigned int>(result.GetResultInt(ibT("formatVersion")));
		row.createdPlatform = result.GetResultString(ibT("createdPlatform"));
		row.updatedPlatform = result.GetResultString(ibT("updatedPlatform"));
	}
	return row;
}

struct BaseFormat : ::testing::Test {
	wxInitializer                          m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite> db;

	void SetUp() override
	{
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		if (!db->Open(wxT(":memory:")))
			GTEST_SKIP() << "in-memory SQLite open failed";
		pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);
	}

	void TearDown() override
	{
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}
};

} // namespace

TEST_F(BaseFormat, ReadFormat_NewBase_IsTheFormatItWasBornIn)
{
	FormatSchemaAccess::CreateTableFormat(ibFormatStamp(kBaseFormatVersion));

	const ibFormatStamp format = ibApplicationInstance::ReadFormat();
	EXPECT_EQ(format.GetVersion(), kBaseFormatVersion);
	EXPECT_EQ(format.GetPlatform(), FormatVersion(GetBuildVersion()));
	EXPECT_EQ(ReadRow().createdPlatform, FormatVersion(GetBuildVersion()));
}

// ⭐ OPENING A BASE WRITES NOTHING INTO IT — an older one is worked in as it is, and the platform that wrote it opens it
// still.
TEST_F(BaseFormat, ReadFormat_OlderBase_IsReadAndLeftAsItWas)
{
	ibDatabaseQueryBuilder q;
	ASSERT_FALSE(q.TableExists(format_table));

	EXPECT_EQ(ibApplicationInstance::ReadFormat().GetVersion(), 0u) << "a base made before it said its format";
	EXPECT_FALSE(q.TableExists(format_table)) << "the opening made the base's format row";
}

TEST_F(BaseFormat, ReadFormat_BaseOfAnotherPlatform_SaysWhoUpdatedIt)
{
	FormatSchemaAccess::CreateTableFormat(ibFormatStamp(kBaseFormatVersion, ibT("2.0.0.1")));

	const ibFormatStamp format = ibApplicationInstance::ReadFormat();
	EXPECT_EQ(format.GetVersion(), kBaseFormatVersion);
	EXPECT_EQ(format.GetPlatform(), ibT("2.0.0.1"));
	EXPECT_NO_THROW(format.Check(kBaseFormatVersion));
}

TEST_F(BaseFormat, ReadFormat_BaseOfANewerPlatform_IsRefusedAndLeftAsItWas)
{
	FormatSchemaAccess::CreateTableFormat(ibFormatStamp(kBaseFormatVersion + 1, ibT("9.9.9.9999")));

	EXPECT_THROW(ibApplicationInstance::ReadFormat().Check(kBaseFormatVersion), ibCoreException);
	EXPECT_THROW(ibApplicationInstance::UpgradeFormat(), ibCoreException);

	const ibFormatRow row = ReadRow();
	EXPECT_EQ(row.formatVersion, kBaseFormatVersion + 1);
	EXPECT_EQ(row.updatedPlatform, ibT("9.9.9.9999"));
}

// ⭐ THE UPDATE BRINGS IT UP — and the next one says who did: the table one update makes is not written in it (Firebird
// cannot write a table in the transaction that made it).
TEST_F(BaseFormat, UpgradeFormat_BaseThatSaysNoFormat_IsBroughtUpAndStamped)
{
	EXPECT_EQ(ibApplicationInstance::UpgradeFormat(), 0u) << "the format the base was in";

	ibDatabaseQueryBuilder q;
	ASSERT_TRUE(q.TableExists(format_table));
	EXPECT_EQ(ibApplicationInstance::ReadFormat().GetVersion(), kBaseFormatVersion) << "the empty table is the format its step brought";

	EXPECT_EQ(ibApplicationInstance::UpgradeFormat(), kBaseFormatVersion);
	const ibFormatRow row = ReadRow();
	EXPECT_TRUE(row.createdPlatform.IsEmpty()) << "who made a base before it said its format, nobody can say";
	EXPECT_EQ(row.updatedPlatform, FormatVersion(GetBuildVersion()));
}

TEST_F(BaseFormat, UpgradeFormat_BaseOfAnotherPlatform_SaysThisOneUpdatedIt)
{
	FormatSchemaAccess::CreateTableFormat(ibFormatStamp(kBaseFormatVersion, ibT("2.0.0.1")));

	EXPECT_EQ(ibApplicationInstance::UpgradeFormat(), kBaseFormatVersion);

	const ibFormatRow row = ReadRow();
	EXPECT_EQ(row.formatVersion, kBaseFormatVersion);
	EXPECT_EQ(row.createdPlatform, ibT("2.0.0.1"));
	EXPECT_EQ(row.updatedPlatform, FormatVersion(GetBuildVersion()));
}
