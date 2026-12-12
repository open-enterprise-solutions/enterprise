////////////////////////////////////////////////////////////////////////////
//	Description : A new Firebird base is created at the page the layer asks for, 32 KB - the page bounds an index key.
//	Runs where the Firebird kit is laid out beside the binary (CI's Firebird job); skips elsewhere.
////////////////////////////////////////////////////////////////////////////

#include <gtest/gtest.h>

#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>

#include <chrono>
#include <memory>

#include "backend/databaseLayer/firebird/firebirdDatabaseLayer.h"
#include "backend/databaseLayer/databaseResultSet.h"

// ⭐ 32768 written in two bytes of the page-size item reads as a negative short: the engine took it for "none" and
// created every base at its 8192 default, where an index key ends near 1.9 KB - a register with a 250-character string
// dimension beside three references was refused on apply (2026-12-12). Four bytes carry it.
TEST(FirebirdPageSize, ANewBaseHasTheThirtyTwoKilobytePageAndTheKeyItBounds)
{
	const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
	const ibString path = wxFileName(wxStandardPaths::Get().GetTempDir(),
		ibString::Format(wxT("oes_fb_page_%lld.fdb"), (long long)now)).GetFullPath();
	std::shared_ptr<ibDatabaseLayerFirebird> layer;
	try {
		layer = std::make_shared<ibDatabaseLayerFirebird>();
		layer->SetUser(wxT("SYSDBA"));
		layer->SetPassword(wxT("masterkey"));
		if (!layer->Open(path))
			layer.reset();
	}
	catch (...) { layer.reset(); }
	if (!layer)
		GTEST_SKIP() << "no Firebird client on this machine (" << path.ToStdString() << ")";

	ibDatabaseResultSet* rs = layer->RunQueryWithResults(wxT("SELECT MON$PAGE_SIZE FROM MON$DATABASE"));
	ASSERT_NE(rs, nullptr);
	ASSERT_TRUE(rs->Next());
	EXPECT_EQ(32768, rs->GetResultInt(1));
	layer->CloseResultSet(rs);
	EXPECT_EQ(32768u / 4 - 96, layer->GetMaxIndexKeyBytes());

	layer->Close();
	layer.reset();
	if (wxFileExists(path))
		wxRemoveFile(path);
}
