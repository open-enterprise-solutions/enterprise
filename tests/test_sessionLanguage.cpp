// The engine speaks to a session in the Locale of the language it reads the application in (ibSession::GetDictionary):
// its own words and the calendar's names. The language's code binds the application's texts, its Locale the platform's
// translation (Max, 2026-12-17): an English user on a Ukrainian machine read «січень» in an English report. A language
// with no Locale is spoken to as before: in the base's, else in the machine's.
#include <gtest/gtest.h>
#include <wx/init.h>
#include <wx/string.h>   // wxT - the engine's headers include no wx
#include <memory>
#include <optional>
#include <thread>
#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/metaLanguageObject.h"
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionHolder.h"
#include "backend/session/sessionRegistry.h"
#include "backend/userInfo.h"
#include "core/fdatetime.h"
#include "core/localization/dictionary.h"
#include "core/localization/numberSeparator.h"

namespace {

struct SessionLanguage : ::testing::Test {
	wxInitializer m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite> m_db;
	bool m_ownsApp = false;
	ibString m_processLanguage;
	ibSessionHolder m_holder;
	std::optional<ibSessionScope> m_scope;
	bool m_letIn = false;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (ibApplicationInstance::Get() == nullptr) {
			if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
				GTEST_SKIP() << "appData env unavailable headless";
			m_ownsApp = true;
		}
		// The application the session reads is a studio's own, made in the base as it is let in: an in-memory SQLite
		// is that base, with the tables a base's opening makes.
		ibConnectionPool* const pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		m_db = std::make_shared<ibDatabaseLayerSQLite>();
		if (!m_db->Open(wxT(":memory:")))
			GTEST_SKIP() << "in-memory SQLite open failed";
		pool->Init(m_db, /*maxSize=*/1, /*minIdle=*/0);
		ibMetaDataApplicationStorage::CreateApplicationTable();
		ibMetaDataApplicationStorage::CreateApplicationSaveTable();
		ibMetaDataApplicationStorage::CreateApplicationSequence();

		// A Ukrainian machine: what a language with no Locale of its own is spoken to in.
		m_processLanguage = ibDictionary::GetProcessLanguage();
		ibDictionary::SetProcessLanguage(ibT("uk"));
		ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
		ASSERT_NE(registry, nullptr);
		m_holder = registry->MintUnlisted(std::make_shared<ibSession>(wxT("session-language"), ibSessionKind::Studio));
		ASSERT_NE(m_holder.Get(), nullptr);
		m_scope.emplace(m_holder.Get());
		registry->NotifyAuthenticated(m_holder.Get());
		m_letIn = true;

		ibMetaDataApplicationBase* const cfg = m_holder.Get()->GetMetaData();
		ASSERT_NE(cfg, nullptr);
		if (cfg->IsOpen())
			ASSERT_TRUE(cfg->CloseDatabase(ibRuntimeRequest(forceCloseFlag)));
		Declare(cfg, wxT("English"), ibT("en"), ibT("en_US"));
		Declare(cfg, wxT("Russian"), ibT("ru"), ibT("ru_RU"));
		Declare(cfg, wxT("German"), ibT("de"), ibString());   // a language the platform is not told to speak
		ASSERT_TRUE(cfg->RunDatabase());
		// The application's languages are the session's as its root is compiled (CompileRoot), as at a login.
		ASSERT_NE(m_holder.Get()->CreateRoot(cfg), nullptr);
		(void)m_holder.Get()->CompileRoot();   // the languages are taken before its main module is compiled
	}

	void TearDown() override {
		if (m_letIn)
			ibApplicationInstance::GetSessionRegistry()->NotifyDisconnect(m_holder.Get());
		m_scope.reset();
		m_holder.Reset();
		ibDictionary::SetProcessLanguage(m_processLanguage);
		if (m_ownsApp && ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	// A fresh application already speaks one language, English (the root makes it): a second of the name is refused, so
	// the one there is taken.
	static void Declare(ibMetaDataApplicationBase* cfg, const wxString& name, const ibString& code, const ibString& locale) {
		ibValueMetaObjectLanguage* language = nullptr;
		for (ibValueMetaObjectLanguage* one : cfg->GetAnyArrayObject<ibValueMetaObjectLanguage>(g_metaLanguageCLSID))
			if (one->GetName() == ibString(name))
				language = one;
		if (language == nullptr) {
			language = dynamic_cast<ibValueMetaObjectLanguage*>(
				cfg->CreateMetaObject(g_metaLanguageCLSID, cfg->GetRootMetaObject(), false));
			ASSERT_NE(language, nullptr);
			ASSERT_TRUE(cfg->RenameMetaObject(language, name));
		}
		language->SetLangCode(code);
		language->SetLangLocale(locale);
	}

	ibValueMetaObjectLanguage* LanguageOf(const ibString& code) const {
		for (ibValueMetaObjectLanguage* language :
				m_holder.Get()->GetMetaData()->GetAnyArrayObject<ibValueMetaObjectLanguage>(g_metaLanguageCLSID))
			if (language->GetLangCode() == code)
				return language;
		return nullptr;
	}

	void LogIn(const ibString& language) {
		ibUserInfo who;
		who.m_strUserName = wxT("Emma");
		who.m_strLanguageCode = language;
		ibApplicationInstance::GetSessionRegistry()->InstallUser(m_holder.Get(), who);
	}
};

} // namespace

TEST_F(SessionLanguage, TheLocaleOfTheUsersLanguageNamesTheMonths)
{
	LogIn(ibT("en"));
	EXPECT_EQ(ibString(ibT("January")), ibDateTime::MonthName(1));
	LogIn(ibT("ru"));
	EXPECT_EQ(ibString(ibT("январь")), ibDateTime::MonthName(1));
}

// …and whatever the other threads work for: one of them taking a session and letting it go leaves this thread's words where
// they were. The first word said after it was in the machine's language - "Ready" under a Ukrainian menu (#956).
TEST_F(SessionLanguage, AnotherThreadsSessionChangesNoWord)
{
	LogIn(ibT("ru"));
	ASSERT_EQ(ibString(ibT("январь")), ibDateTime::MonthName(1));
	std::thread([] { const ibSessionScope another(nullptr); }).join();
	EXPECT_EQ(ibString(ibT("январь")), ibDateTime::MonthName(1));
}

// A NUMBER IS THE BASE'S, and not the person's: one line of a module reads and writes it in one way for everybody - as the
// application's main language does, here English. By the person's, `12,5` was 12.5 for one of them and 125 for another.
TEST_F(SessionLanguage, ANumberIsWrittenAndReadInOneWayForEverybody)
{
	for (const ibChar* const language : { ibT("en"), ibT("ru"), ibT("de") }) {
		LogIn(language);
		EXPECT_EQ(ibString(ibT("1,234.5")), ibVariant(ibNumber(ibT("1234.5"))).GetString()) << ibString(language).ToUTF8();
		ibNumber read;
		EXPECT_TRUE(ibNumberFromString(ibT("1,234.5"), read)) << ibString(language).ToUTF8();
		EXPECT_EQ(ibNumber(ibT("1234.5")), read) << ibString(language).ToUTF8();
	}
	m_holder.Get()->SetLanguageCode(ibT("ru"));   // ...nor the script's choice
	EXPECT_EQ(ibString(ibT("1,234.5")), ibVariant(ibNumber(ibT("1234.5"))).GetString());
}

// ...and as the main language's Locale says, when that is another one; with none, as the base's.
TEST_F(SessionLanguage, TheMainLanguagesLocaleNamesTheNumbers)
{
	ibValueMetaObjectLanguage* const english = LanguageOf(ibT("en"));
	ASSERT_NE(english, nullptr);
	english->SetLangLocale(ibT("de_DE"));
	LogIn(ibT("ru"));
	EXPECT_EQ(ibString(ibT("1.234,5")), ibVariant(ibNumber(ibT("1234.5"))).GetString());
	english->SetLangLocale(ibString());
	LogIn(ibT("ru"));
	const ibString locale = ibApplicationInstance::Get()->GetLocale();
	EXPECT_EQ(ibDecimalSeparator(locale), ibDecimalSeparator()) << locale.ToUTF8();
	EXPECT_EQ(ibGroupSeparator(locale), ibGroupSeparator()) << locale.ToUTF8();
}

// The script's choice of language (CurrentLanguage) is the session's language too: the platform follows it.
TEST_F(SessionLanguage, TheLanguageAScriptChoosesIsSpokenToo)
{
	LogIn(ibT("en"));
	m_holder.Get()->SetLanguageCode(ibT("ru"));
	EXPECT_EQ(ibString(ibT("январь")), ibDateTime::MonthName(1));
}

// The code binds the application's texts only: `de` is a code ICU knows, and a language that names no Locale is still
// spoken to in the machine's.
TEST_F(SessionLanguage, ALanguageWithNoLocaleHearsTheMachines)
{
	LogIn(ibT("de"));
	EXPECT_EQ(ibString(ibT("січень")), ibDateTime::MonthName(1));
}

// A locale the platform has no language for is refused where it is typed, not kept to leave the session silent.
TEST_F(SessionLanguage, ALocaleThePlatformDoesNotKnowIsRefused)
{
	ibValueMetaObjectLanguage* const english = LanguageOf(ibT("en"));
	ASSERT_NE(english, nullptr);
	ibProperty* const locale = english->GetProperty(ibString(ibT("Locale")));
	ASSERT_NE(locale, nullptr);
	EXPECT_FALSE(english->OnPropertyChanging(locale, ibVariant(ibString(ibT("qx_QX")))));
	EXPECT_TRUE(english->OnPropertyChanging(locale, ibVariant(ibString(ibT("uk_UA")))));
}
