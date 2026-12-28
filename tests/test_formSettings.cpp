// What a form keeps for a person between two openings (frmserver/settings/formSettings.h), on SQLite:
//   1. a column's width, saved the moment it is dragged, and nothing of the form beside it;
//   2. the list of what a person may arrange, held to the names the properties have.

#include <gtest/gtest.h>

#include <wx/filename.h>
#include <wx/init.h>

#include <algorithm>
#include <iterator>
#include <memory>

#include "backend/appData.h"
#include "backend/compiler/compileCode.h"   // ibCompileCode — the language the form's module is written in
#include "backend/compiler/procUnit.h"      // …and what its variables hold
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/metaFormObject.h"     // a shared form: what the forms here are made by
#include "backend/metadataApplication.h"
#include "backend/system/value/valueList.h"            // a value with no packed form
#include "frmserver/settings/formSettings.h"
#include "frmserver/visualView/ctrl/formAttribute.h"
#include "frmserver/visualView/ctrl/tableBox.h"

#include "activeMetaDataAccess.h"
#include "framedSession.h"
#include "settingsTable.h"

namespace {

struct FormSettings : ::testing::Test {
	wxInitializer m_wxInit;
	ibString m_file;
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	std::shared_ptr<FramedSession> m_session;
	std::unique_ptr<KeyFrame> m_frame;
	std::unique_ptr<ibSessionScope> m_scope;
	std::shared_ptr<ibMetaDataApplicationFile> m_application;
	ibValueMetaObjectFormBase* m_creator = nullptr;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		m_file = wxFileName::CreateTempFileName(wxT("oes-form-settings"));
		if (m_file.IsEmpty() || !db->Open(m_file))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*poolSize=*/2, /*minIdle=*/0);
		CreateSettingsTable();

		m_session = std::make_shared<FramedSession>(wxT("form-settings"), ibSessionKind::Workspace);
		m_frame = std::make_unique<KeyFrame>(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(m_session));
		m_session->Attach(m_frame.get());
		m_scope = std::make_unique<ibSessionScope>(m_session.get());
		m_application = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(m_application);
		m_creator = dynamic_cast<ibValueMetaObjectFormBase*>(
			m_application->CreateMetaObject(g_metaSharedFormCLSID, m_application->GetRootMetaObject(), false));
		ASSERT_NE(m_creator, nullptr);
	}

	void TearDown() override {
		m_application.reset();
		m_scope.reset();
		m_frame.reset();
		m_session.reset();
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (db) db->Close();
		db.reset();
		if (!m_file.IsEmpty())
			for (const wxChar* tail : { wxT(""), wxT("-wal"), wxT("-shm") })
				if (wxFileExists(m_file + tail)) wxRemoveFile(m_file + tail);
	}

	// The form, made anew each time it is opened.
	ibValuePtr<ibValueForm> Open() {
		return ibValuePtr<ibValueForm>(new ibValueForm(ibFormRequest(), m_creator));
	}

	// A table with one column on the form, and a button beside it.
	static ibValueModelTableBoxColumn* TableOn(const ibValuePtr<ibValueForm>& form) {
		ibValueFrame* const table = form->NewObject(ibString(ibT("Table")), static_cast<ibValueForm*>(form));
		form->NewObject(ibString(ibT("Button")), static_cast<ibValueForm*>(form));
		return table != nullptr ? form->NewObject<ibValueModelTableBoxColumn>(ibString(ibT("TableColumn")), table) : nullptr;
	}
};

} // namespace

// ⭐ A WIDTH IS SAVED AS IT IS DRAGGED (#824), merged into what the person has saved — and nothing of the form goes with it:
// a button the module has hidden this time is no choice of theirs.
TEST_F(FormSettings, AColumnsWidthIsSavedAloneAndComesBack) {
	{
		const ibValuePtr<ibValueForm> form = Open();
		ibValueModelTableBoxColumn* const column = TableOn(form);
		ASSERT_NE(column, nullptr);
		column->SetWidthColumn(240);
		form->GetChild(1)->GetProperty(ibT("Visible"))->SetValue(ibVariant(false));
		EXPECT_EQ(ibSaveFormSettings(form, column, column->GetProperty(ibT("Width"))), ibFormSettingsResult::Ok);
		column->SetWidthColumn(260);
		EXPECT_EQ(ibSaveFormSettings(form, column, column->GetProperty(ibT("Width"))), ibFormSettingsResult::Ok) << "dragged again: the last one is kept";
	}
	const ibValuePtr<ibValueForm> form = Open();
	ibValueModelTableBoxColumn* const column = TableOn(form);
	ASSERT_NE(column, nullptr);
	ibRestoreFormSettings(form);
	EXPECT_EQ(column->GetWidthColumn(), 260);
	ibValue visible;
	form->GetChild(1)->GetProperty(ibT("Visible"))->GetDataValue(visible);
	EXPECT_TRUE(visible.GetBoolean());
}

// 🛑 THE STUDIO HAS THE AUTHOR'S FORM (2026-12-28): opened there it had the column widths of whoever opened it over the
// author's, and saved after an assistant's edit it kept them for everybody.
TEST_F(FormSettings, TheStudioLaysNobodysArrangementOnAForm) {
	{
		const ibValuePtr<ibValueForm> form = Open();
		ibValueModelTableBoxColumn* const column = TableOn(form);
		ASSERT_NE(column, nullptr);
		column->SetWidthColumn(240);
		ASSERT_EQ(ibSaveFormSettings(form, column, column->GetProperty(ibT("Width"))), ibFormSettingsResult::Ok);
	}
	const std::shared_ptr<FramedSession> studio = std::make_shared<FramedSession>(wxT("form-settings-studio"), ibSessionKind::Studio);
	KeyFrame frame(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(studio));
	studio->Attach(&frame);
	{
		ibSessionScope inStudio(studio.get());
		const ibValuePtr<ibValueForm> form = Open();
		ibValueModelTableBoxColumn* const column = TableOn(form);
		ASSERT_NE(column, nullptr);
		const int own = column->GetWidthColumn();
		ibRestoreFormSettings(form);
		EXPECT_EQ(column->GetWidthColumn(), own);
		EXPECT_EQ(ibSaveFormSettings(form, column, column->GetProperty(ibT("Width"))), ibFormSettingsResult::NoAddress) << "nor kept from there";
	}
	const ibValuePtr<ibValueForm> form = Open();
	ibValueModelTableBoxColumn* const column = TableOn(form);
	ASSERT_NE(column, nullptr);
	ibRestoreFormSettings(form);
	EXPECT_EQ(column->GetWidthColumn(), 240) << "their own where they work";
}

// 🛑 A NAME NO CONTROL HAS IS A PROPERTY NOBODY CAN ARRANGE, and nothing says so: the sizes, the colours and the stretch
// stayed in the list under names the properties had once.
TEST_F(FormSettings, EveryPropertyAPersonMayArrangeIsSomeControls) {
	const ibValuePtr<ibValueForm> form = Open();
	ibValueFrame* const column = TableOn(form);
	ASSERT_NE(column, nullptr);
	ibValueFrame* const controls[] = { static_cast<ibValueForm*>(form), form->GetChild(0), form->GetChild(1), column };
	for (const ibString& name : ibValueFrame::GetAllowedUserProperty())
		EXPECT_TRUE(std::any_of(std::begin(controls), std::end(controls),
			[&name](ibValueFrame* control) { return control->GetProperty(name) != nullptr; })) << name.ToStdString();
}
