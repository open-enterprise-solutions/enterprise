// A line a predefined item declares takes its place only where nothing stands (Max, 2026-11-02): the section's check
// before the update counts the lines the base holds per owner and refuses where the edited application declares a line
// over one it holds. The count is a GROUP BY the owner, and the owner is what it is read by, so the owner must be
// selected as well as grouped: it was not, and every apply that declared one line more on an item the base already held
// lines of stopped on "Field 'Row_RRRef' not found in the resultset" (2026-11-19, a demo base's chart of accounts).
//
// And what a person changed in a declared item or in its line is not written over by an apply that says nothing about it
// (#859): the apply writes what the edited application declares otherwise than the applied one, and puts back an item
// that is not there.
//
// A base made from an unload is written by the apply first, the declared items and their lines among it, and by the
// unload's rows after: it holds the unload's rows, and no line twice.
//
// Two applications of one shape, the applied and the edited, as the apply reads them (test_codeLengthApply.cpp); the
// lines are the seed's.

#include <gtest/gtest.h>

#include <wx/init.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>

#include <chrono>
#include <string>

#include "backend/appData.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/databaseResultSet.h"
#ifdef OES_USE_FIREBIRD
#include "backend/databaseLayer/firebird/firebirdDatabaseLayer.h"
#endif
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metadataApplication.h"
#include "backend/metadataSerialization.h"   // ibSerializeValue - a declared value, as it is kept
#include "backend/query/columnLayout.h"      // ibOwnerRefField - the column a section's line names its owner by
#include "backend/query/provider/database/structure/dataMover.h"
#include "backend/query/provider/database/structure/schemaBuilder.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/restructureInfo.h"
#include "core/clsid.h"
#include "core/guid.h"
#include "core/memory/memoryStream.h"

namespace {

ibString ScratchPath(const char* engine)
{
	const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
	const char* ext = std::string(engine) == "firebird" ? "fdb" : "db";
	return wxFileName(wxStandardPaths::Get().GetTempDir(),
		ibString::Format(wxT("oes_lines_%s_%lld.%s"), engine, (long long)now, ext)).GetFullPath();
}

std::shared_ptr<ibDatabaseLayer> OpenEngine(const char* engine)
{
	if (std::string(engine) == "sqlite") {
		auto db = std::make_shared<ibDatabaseLayerSQLite>();
		return db->Open(ScratchPath(engine)) ? db : nullptr;
	}
#ifdef OES_USE_FIREBIRD
	try {
		auto db = std::make_shared<ibDatabaseLayerFirebird>();
		db->SetUser(wxT("SYSDBA"));
		db->SetPassword(wxT("masterkey"));
		return db->Open(ScratchPath(engine)) ? db : nullptr;
	}
	catch (...) {
		return nullptr;   // no client on this machine
	}
#else
	return nullptr;
#endif
}

void Settle()
{
	if (db_query->IsActiveTransaction())
		db_query->Commit();
	ibSchemaBuilder(nullptr).Flush();
	if (db_query->IsActiveTransaction())
		db_query->Commit();
}

// A value said as text, as a window types it.
ibPredefinedCellDescription Text(const ibString& text)
{
	ibPredefinedCellDescription cell;
	cell.m_title = text;
	ibSerializeValue(ibValue(text), cell.m_value);
	return cell;
}

struct Shape {
	ibValueMetaObjectRecordDataHierarchyMutableRef* m_firms = nullptr;
	ibValueMetaObject* m_contacts = nullptr;   // the section
	ibValueMetaObject* m_phone = nullptr;      // its column
};

// A catalog with a section of one string column.
Shape Declare(ibMetaDataApplicationFile& cfg)
{
	Shape shape;
	shape.m_firms = dynamic_cast<ibValueMetaObjectRecordDataHierarchyMutableRef*>(
		cfg.CreateMetaObject(g_metaCatalogCLSID, cfg.GetRootMetaObject(), false));
	if (shape.m_firms == nullptr)
		return shape;
	shape.m_firms->SetName(wxT("Firms"));
	shape.m_contacts = cfg.CreateMetaObject(g_metaTableCLSID, shape.m_firms, false);
	if (shape.m_contacts == nullptr)
		return shape;
	shape.m_contacts->SetName(wxT("Contacts"));
	shape.m_phone = cfg.CreateMetaObject(g_metaAttributeCLSID, shape.m_contacts, false);
	if (shape.m_phone != nullptr)
		shape.m_phone->SetName(wxT("Phone"));
	return shape;
}

// The item Main of that guid, declaring a line per phone.
ibPredefinedItemDescription Main(const Shape& shape, const ibGuid& guid, const std::vector<ibString>& phones)
{
	ibPredefinedItemDescription item;
	item.m_guid = guid;
	item.m_name = wxT("Main");
	item.m_code = Text(wxT("000000001"));
	item.m_description = Text(wxT("Main"));
	for (const ibString& phone : phones) {
		ibPredefinedRowDescription line;
		line.emplace(shape.m_phone->GetAppMetaId(), Text(phone));
		item.m_tables[shape.m_contacts->GetAppMetaId()].push_back(line);
	}
	return item;
}

int LinesIn(const ibString& table)
{
	ibDatabaseQueryBuilder query;
	query.From(table);
	query.Project({ { ibCol(ibOwnerRefField()), wxT("owner_") } });
	int count = 0;
	ibQueryResult rows = query.Execute();
	while (rows.Next())
		++count;
	return count;
}

// The one field a string is kept in.
ibString TextField(const ibValueMetaObjectAttributeBase* attribute)
{
	for (const ibColumnSlot& slot : DescribeColumnLayout(*attribute->GetQueryColumn()))
		if (slot.m_role == ibColumnRole::String)
			return slot.m_name;
	return ibEmptyString;
}

// The field in every row of the table, said by a person.
void Write(const ibString& table, const ibString& field, const ibString& text)
{
	ibQueryStatement statement(ibQueryStatement::Kind::Update, table, { field });
	statement.SetParamString(1, text);
	statement.RunQuery();
}

// The field of the table's rows, one after another.
ibString Read(const ibString& table, const ibString& field)
{
	ibDatabaseQueryBuilder query;
	query.From(table);
	query.Project({ { ibCol(field), wxT("text_") } });
	ibString read;
	ibQueryResult rows = query.Execute();
	while (rows.Next())
		read += rows.GetResultString(wxT("text_")) + wxT(";");
	return read;
}

} // namespace

class PredefinedLinesApply : public ::testing::TestWithParam<const char*> {
protected:
	// RunDatabase sets this thread's code style to the application's; put back, as the other fixtures that run one do.
	const short m_codeStyle = ibCompileCode::GetCodeStyle();

	void TearDown() override
	{
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}
};

TEST_P(PredefinedLinesApply, ALineDeclaredPastTheHeldOnesIsWrittenAndOneOverAHeldLineIsRefused)
{
	wxInitializer wx;
	if (!wx.IsOk())
		GTEST_SKIP() << "wxBase init failed";
	if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
		GTEST_SKIP() << "appData env unavailable headless";
	ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
	ASSERT_NE(pool, nullptr);
	std::shared_ptr<ibDatabaseLayer> db = OpenEngine(GetParam());
	if (!db)
		GTEST_SKIP() << GetParam() << " is not available";
	pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

	ibMetaDataApplicationFile applied;
	ibMetaDataApplicationFile edited;
	const Shape was = Declare(applied);
	const Shape now = Declare(edited);
	ASSERT_NE(was.m_phone, nullptr);
	ASSERT_NE(now.m_phone, nullptr);
	ASSERT_EQ(was.m_contacts->GetMetaId(), now.m_contacts->GetMetaId());
	ASSERT_TRUE(applied.RunDatabase());   // run, as a saved one is: its references are typed on the run
	ASSERT_TRUE(edited.RunDatabase());

	const ibGuid main = ibGuid::newGuid();
	was.m_firms->SetPredefinedValue(Main(was, main, { wxT("100") }));
	now.m_firms->SetPredefinedValue(Main(now, main, { wxT("100"), wxT("200") }));

	const ibSchemaSnapshot before = applied.BuildSchemaSnapshot();
	ibRestructureInfo created;
	ASSERT_EQ(DiffSnapshots(nullptr, before, nullptr, &created), 1);
	Settle();
	const ibSchemaTable* section = before.Find(was.m_contacts->GetAppMetaId());
	ASSERT_NE(section, nullptr);
	ASSERT_EQ(LinesIn(section->m_name), 1);

	// One line more than the applied application declared, and the base holds only that one: the check counts the held
	// lines by owner, passes, and the second line is written.
	const ibSchemaSnapshot after = edited.BuildSchemaSnapshot();
	ibRestructureInfo ledger;
	ASSERT_EQ(DiffSnapshots(&before, after, nullptr, &ledger), 1);
	EXPECT_FALSE(ledger.HasErrors()) << (ledger.HasErrors() ? ledger.At(0).descr.ToStdString() : std::string());
	Settle();
	EXPECT_EQ(LinesIn(section->m_name), 2);

	// ⭐ Asked as if nothing had been declared before, the base's two lines stand where the item declares its first: the
	// check refuses, naming the line.
	const ibSchemaTable* lines = after.Find(now.m_contacts->GetAppMetaId());
	ASSERT_NE(lines, nullptr);
	ibRestructureInfo refused;
	EXPECT_FALSE(lines->m_beforeChange(nullptr, &refused));
	ASSERT_TRUE(refused.HasErrors());
	EXPECT_TRUE(refused.At(0).descr.Contains(wxT("Main.Contacts 1"))) << refused.At(0).descr.ToStdString();
}

TEST_P(PredefinedLinesApply, WhatAPersonChangedStaysUntilTheApplicationSaysOtherwise)
{
	wxInitializer wx;
	if (!wx.IsOk())
		GTEST_SKIP() << "wxBase init failed";
	if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
		GTEST_SKIP() << "appData env unavailable headless";
	ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
	ASSERT_NE(pool, nullptr);
	std::shared_ptr<ibDatabaseLayer> db = OpenEngine(GetParam());
	if (!db)
		GTEST_SKIP() << GetParam() << " is not available";
	pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

	ibMetaDataApplicationFile applied;
	ibMetaDataApplicationFile edited;
	const Shape was = Declare(applied);
	const Shape now = Declare(edited);
	ASSERT_NE(was.m_phone, nullptr);
	ASSERT_NE(now.m_phone, nullptr);
	ASSERT_TRUE(applied.RunDatabase());
	ASSERT_TRUE(edited.RunDatabase());

	const ibGuid guid = ibGuid::newGuid();
	was.m_firms->SetPredefinedValue(Main(was, guid, { wxT("100") }));
	now.m_firms->SetPredefinedValue(Main(now, guid, { wxT("100") }));

	const ibSchemaSnapshot before = applied.BuildSchemaSnapshot();
	ibRestructureInfo created;
	ASSERT_EQ(DiffSnapshots(nullptr, before, nullptr, &created), 1);
	Settle();

	const ibString firms = was.m_firms->GetPhysicalTableName();
	const ibString code = TextField(was.m_firms->GetDataCode());
	const ibString description = TextField(was.m_firms->GetDataDescription());
	const ibSchemaTable* section = before.Find(was.m_contacts->GetAppMetaId());
	ASSERT_NE(section, nullptr);
	const auto* phoneAttribute = dynamic_cast<const ibValueMetaObjectAttributeBase*>(was.m_phone);
	ASSERT_NE(phoneAttribute, nullptr);
	const ibString phone = TextField(phoneAttribute);
	const ibString declared = Read(firms, code);   // as the code's field holds it
	ASSERT_FALSE(declared.IsEmpty());
	ASSERT_EQ(Read(section->m_name, phone), wxT("100;"));

	// A person's own code, description and phone; the application says nothing new.
	Write(firms, code, wxT("5"));
	Write(firms, description, wxT("Head office"));
	Write(section->m_name, phone, wxT("555"));
	Settle();
	const ibSchemaSnapshot same = edited.BuildSchemaSnapshot();
	ibRestructureInfo silent;
	ASSERT_EQ(DiffSnapshots(&before, same, nullptr, &silent), 1);
	Settle();
	EXPECT_EQ(Read(firms, code), wxT("5;"));
	EXPECT_EQ(Read(firms, description), wxT("Head office;"));
	EXPECT_EQ(Read(section->m_name, phone), wxT("555;"));

	// The application says another description: it is written, and the person's code stays.
	ibPredefinedItemDescription renamed = Main(now, guid, { wxT("100") });
	renamed.m_description = Text(wxT("Headquarters"));
	now.m_firms->SetPredefinedValue(renamed);
	const ibSchemaSnapshot after = edited.BuildSchemaSnapshot();
	ibRestructureInfo ledger;
	ASSERT_EQ(DiffSnapshots(&same, after, nullptr, &ledger), 1);
	Settle();
	EXPECT_EQ(Read(firms, description), wxT("Headquarters;"));
	EXPECT_EQ(Read(firms, code), wxT("5;"));

	const auto applySilently = [&] {
		ibRestructureInfo report;
		ASSERT_EQ(DiffSnapshots(&after, edited.BuildSchemaSnapshot(), nullptr, &report), 1);
		Settle();
	};

	// The item is gone from the base, its line left behind: an apply that says nothing about it puts it back, as
	// declared, and the line that stands is not doubled.
	ibDatabaseQueryBuilder().Execute(ibDelete(firms, nullptr));
	Settle();
	ASSERT_EQ(Read(firms, code), wxT(""));
	ASSERT_NO_FATAL_FAILURE(applySilently());
	EXPECT_EQ(Read(firms, code), declared);
	EXPECT_EQ(Read(firms, description), wxT("Headquarters;"));
	EXPECT_EQ(Read(section->m_name, phone), wxT("555;"));

	// A line a person took out of an item that stands stays out.
	ibDatabaseQueryBuilder().Execute(ibDelete(section->m_name, nullptr));
	Settle();
	ASSERT_NO_FATAL_FAILURE(applySilently());
	EXPECT_EQ(Read(section->m_name, phone), wxT(""));

	// Gone with its lines, the item comes back with them.
	ibDatabaseQueryBuilder().Execute(ibDelete(firms, nullptr));
	Settle();
	ASSERT_NO_FATAL_FAILURE(applySilently());
	EXPECT_EQ(Read(firms, code), declared);
	EXPECT_EQ(Read(section->m_name, phone), wxT("100;"));
}

// The demo made from its unload held every account's dimension kinds and every currency's words twice (2026-12-23).
TEST_P(PredefinedLinesApply, ALoadPutsTheUnloadsLinesInPlaceOfTheDeclaredOnes)
{
	wxInitializer wx;
	if (!wx.IsOk())
		GTEST_SKIP() << "wxBase init failed";
	if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
		GTEST_SKIP() << "appData env unavailable headless";
	ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
	ASSERT_NE(pool, nullptr);
	std::shared_ptr<ibDatabaseLayer> db = OpenEngine(GetParam());
	if (!db)
		GTEST_SKIP() << GetParam() << " is not available";
	pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

	ibMetaDataApplicationFile applied;
	const Shape shape = Declare(applied);
	ASSERT_NE(shape.m_phone, nullptr);
	ASSERT_TRUE(applied.RunDatabase());
	shape.m_firms->SetPredefinedValue(Main(shape, ibGuid::newGuid(), { wxT("100") }));
	const ibSchemaSnapshot snapshot = applied.BuildSchemaSnapshot();
	ibRestructureInfo created;
	ASSERT_EQ(DiffSnapshots(nullptr, snapshot, nullptr, &created), 1);
	Settle();

	const ibSchemaTable* firms = snapshot.Find(shape.m_firms->GetAppMetaId());
	const ibSchemaTable* section = snapshot.Find(shape.m_contacts->GetAppMetaId());
	ASSERT_NE(firms, nullptr);
	ASSERT_NE(section, nullptr);
	const auto* phoneAttribute = dynamic_cast<const ibValueMetaObjectAttributeBase*>(shape.m_phone);
	ASSERT_NE(phoneAttribute, nullptr);
	const ibString phone = TextField(phoneAttribute);
	const ibString description = TextField(shape.m_firms->GetDataDescription());

	// The base unloaded holds what a person wrote.
	Write(section->m_name, phone, wxT("555"));
	Write(firms->m_name, description, wxT("Head office"));
	Settle();
	ibWriterMemory unloadedFirms, unloadedLines;
	ASSERT_TRUE(ibDataMover::Dump(*firms, unloadedFirms));
	ASSERT_TRUE(ibDataMover::Dump(*section, unloadedLines));

	// The base loaded holds what the apply wrote: the item and its line, as declared.
	Write(section->m_name, phone, wxT("100"));
	Write(firms->m_name, description, wxT("Main"));
	Settle();
	ASSERT_TRUE(ibDataMover::Restore(*firms, ibReaderMemory(unloadedFirms.buffer())));
	ASSERT_TRUE(ibDataMover::Restore(*section, ibReaderMemory(unloadedLines.buffer())));
	Settle();
	EXPECT_EQ(Read(firms->m_name, description), wxT("Head office;"));
	EXPECT_EQ(Read(section->m_name, phone), wxT("555;"));
}

INSTANTIATE_TEST_SUITE_P(Engines, PredefinedLinesApply, ::testing::Values("sqlite", "firebird"));
