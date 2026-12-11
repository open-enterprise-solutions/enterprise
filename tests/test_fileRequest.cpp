// =============================================================================
// A file put where the person keeps it — ibRequestSaveFile, the door SaveFile goes through (#802).
//
// The door puts the bytes into the session's temporary storage and asks the client through the frame's Request:
// request 5 File, with File the id of that file — what the desktop's save dialog and the browser's save take down
// (download) and answer Done. The frame here is the client: it reads the request as a client reads it, takes the file
// down from the storage by the id it was given, and answers as the person would.
//
// Over a live application (appData env + a SQLite pool) with sys_file made, as the job runtime target is; its own
// target for the reason that one is: the bring-up must not perturb the main suite. SKIPS (not fails) if the headless
// environment cannot come up.
// =============================================================================

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/backend_mainFrame.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/fileRequest.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/temp/tempStorage.h"
#include "core/serialize/dataBuilder.h"
#include "protocol/protocol.h"

// sys_file is the application's own table, made when a base opens; an application run in memory never opens one, so
// the test makes it the way the opening does.
// …and a session's files are kept under its guid, which a listed session is given on Connect; the unlisted one here is
// given its own.
struct FileSchemaAccess {
	static void CreateTableFile() { ibApplicationInstance::CreateTableFile(); }
	// A fresh identity, not a copy of the session's: nobody filled the identity of a session the test made, and its
	// run mode has no default (ibSessionIdentity::m_appMode), so a copy would read a value never set.
	static void GiveGuid(ibSession& session) {
		ibSessionIdentity identity;
		identity.m_guid = ibNewUniqueGuid;
		identity.m_appMode = ibRunMode::eFILE_MODE;
		session.SetIdentity(identity);
	}
};

namespace {

// THE CLIENT, as far as a file request goes: what it was asked, the file it took down, and the person's answer.
struct ClientFrame : ibBackendDocFrame {
	explicit ClientFrame(ibSessionHolder&& holder) : ibBackendDocFrame(std::move(holder)) {}
	void SetTitle(const ibString&) override {}
	void SetStatusText(const ibString&, int) override {}
	void RefreshFrame() override {}
	void RaiseFrame() override {}

	bool m_save = true;          // the person saves; false — cancels
	int m_asked = 0;
	ibDataNode m_request;
	ibString m_name;             // the file taken down: its name and its bytes, read by the id the request names
	std::string m_bytes;

protected:
	bool DoRequest(const ibDataNode& request, ibDataNode& response) override {
		++m_asked;
		m_request = request;
		const ibTempFile file(request.GetValue<ibString>(ibProtocol::ibRequest::ibFile::File));
		m_name = file.GetName();
		ibMemoryBuffer part;
		for (int index = 0; file.ReadPart(index, part); ++index)
			m_bytes.append(static_cast<const char*>(part.GetData()), part.GetDataLen());
		if (m_save)
			response.SetValue(ibProtocol::ibRequest::ibFile::Done, true);
		return true;
	}
};

struct FramedSession : ibSession {
	using ibSession::ibSession;
	ibBackendDocFrame* GetFrame() const override { return m_frame; }
	ibBackendDocFrame* m_frame = nullptr;
};

struct FileRequestFix : ::testing::Test {
	wxInitializer                          m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	std::shared_ptr<FramedSession>         session;
	std::unique_ptr<ClientFrame>           frame;
	std::unique_ptr<ibSessionScope>        bound;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
		ibConnectionPool* const pool = ibApplicationInstance::GetConnectionPool();
		if (registry == nullptr || pool == nullptr)
			GTEST_SKIP() << "no session registry or connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		if (!db->Open(wxT(":memory:")))
			GTEST_SKIP() << "in-memory SQLite open failed";
		pool->Init(db, 2, /*minIdle=*/0);

		session = std::make_shared<FramedSession>(ibString(wxT("file-request")), ibSessionKind::Workspace);
		FileSchemaAccess::GiveGuid(*session);
		frame = std::make_unique<ClientFrame>(registry->MintUnlisted(session));
		session->m_frame = frame.get();
		bound = std::make_unique<ibSessionScope>(session.get());
		FileSchemaAccess::CreateTableFile();
	}

	void TearDown() override {
		bound.reset();
		if (session)
			session->m_frame = nullptr;
		frame.reset();
		session.reset();
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	static ibMemoryBuffer Bytes(const std::string& text) {
		return ibMemoryBuffer(text.data(), text.size());
	}
};

} // namespace

// THE FILE GOES DOWN AS IT WAS GIVEN: one request, kind File, naming a file of the session's that holds the bytes under
// the name offered — and the person's Done is the answer.
TEST_F(FileRequestFix, TheFileIsOfferedUnderItsNameAndSaved)
{
	EXPECT_TRUE(ibRequestSaveFile(Bytes("PK\x03\x04 a workbook"), ibT("Invoice 15.xlsx")));

	ASSERT_EQ(1, frame->m_asked);
	EXPECT_EQ(static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::File),
		frame->m_request.GetValue<std::int32_t>(ibProtocol::ibRequest::Kind));
	EXPECT_FALSE(frame->m_request.GetValue<ibString>(ibProtocol::ibRequest::ibFile::Caption).IsEmpty());
	EXPECT_EQ(ibString(ibT("Invoice 15.xlsx")), frame->m_request.GetValue<ibString>(ibProtocol::ibRequest::ibFile::Name))
		<< "the request says the name, so a client offers it without reading the file first";
	EXPECT_EQ(ibString(ibT("Invoice 15.xlsx")), frame->m_name);
	EXPECT_EQ(std::string("PK\x03\x04 a workbook"), frame->m_bytes);
}

// …a file over one part goes down whole, in the parts the storage keeps.
TEST_F(FileRequestFix, AFileLargerThanAPartGoesDownWhole)
{
	std::string large(ibTempStorage::kPartSize * 2 + 17, 'x');
	large[ibTempStorage::kPartSize] = 'y';
	EXPECT_TRUE(ibRequestSaveFile(Bytes(large), ibT("large.pdf")));
	EXPECT_EQ(large, frame->m_bytes);
}

// CANCELLED IS FALSE — answered with no Done.
TEST_F(FileRequestFix, ThePersonCancellingIsFalse)
{
	frame->m_save = false;
	EXPECT_FALSE(ibRequestSaveFile(Bytes("bytes"), ibT("Invoice.pdf")));
	EXPECT_EQ(1, frame->m_asked);
}

// NOBODY TO ASK IS A REFUSAL NAMING THE FILE, not a False the script would take for the person's answer.
TEST_F(FileRequestFix, NoWindowIsRefusedNamingTheFile)
{
	session->m_frame = nullptr;
	try {
		ibRequestSaveFile(Bytes("bytes"), ibT("Invoice.pdf"));
		FAIL() << "a file was offered with no window to offer it through";
	}
	catch (const ibBackendFormException& e) {
		EXPECT_NE(ibString::npos, e.GetErrorDescription().find(ibT("Invoice.pdf")));
	}
	EXPECT_EQ(0, frame->m_asked);
}
