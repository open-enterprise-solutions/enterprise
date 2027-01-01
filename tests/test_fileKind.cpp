// =============================================================================
// A file's kind, read off its name (core/fileKind.h), and a file handed out over HTTP (core/net/httpServer.h):
//
//   1. a path's extension — without the dot, in lower case, the last one only, none for a name without one;
//   2. the media type by it — the text kinds say UTF-8, an unknown one is bytes;
//   3. an attachment's name — plain in quotes, and as its UTF-8 percent-encoded beside it (RFC 6266).
// =============================================================================

#include <gtest/gtest.h>

#include "core/fileKind.h"
#include "core/net/httpServer.h"

TEST(FileKind, APathsExtensionIsItsLastOneInLowerCase)
{
	EXPECT_EQ(ibFileExtension(ibString(ibT("report.XLSX"))), ibString(ibT("xlsx")));
	EXPECT_EQ(ibFileExtension(ibString(ibT("C:/out/report.orp.bak"))), ibString(ibT("bak")));
	EXPECT_TRUE(ibFileExtension(ibString(ibT("README"))).IsEmpty());

	ibFileKind kind;
	EXPECT_TRUE(ibFileKindOf(ibT("Report.ORP"), kind));
	EXPECT_EQ(kind, ibFileKind::Report);
	EXPECT_FALSE(ibFileKindOf(ibT("report.orp.bak"), kind));
}

TEST(FileKind, AFilesMediaTypeIsItsExtensions)
{
	EXPECT_EQ(ibContentTypeOf(ibT("report.PDF")), "application/pdf");
	EXPECT_EQ(ibContentTypeOf(ibT("report.xlsx")), "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet");
	EXPECT_EQ(ibContentTypeOf(ibT("index.html")), "text/html; charset=utf-8");
	EXPECT_EQ(ibContentTypeOf(ibT("data.bin")), "application/octet-stream");
	EXPECT_EQ(ibContentTypeOf(ibT("noextension")), "application/octet-stream");
}

TEST(FileKind, AnAttachmentNamesItsFileForEveryReader)
{
	ibHttpResponse response;
	// five Cyrillic letters, a space and two quotes
	response.SetAttachment(ibT("Отчёт \"1\".pdf"));
	ASSERT_EQ(response.m_headers.size(), 1u);
	EXPECT_EQ(response.m_headers[0].first, "Content-Disposition");
	EXPECT_EQ(response.m_headers[0].second,
		"attachment; filename=\"__________ _1_.pdf\"; "
		"filename*=UTF-8''%D0%9E%D1%82%D1%87%D1%91%D1%82%20%221%22.pdf");
}

// A title becomes the name of a file: what a disk takes in none is a line below, the rest stays as a person wrote it.
TEST(FileKind, ATitleIsNamedAsAFileOfItsKind)
{
	EXPECT_EQ(ibString(ibT("Sales.ocs")), ibFileName(ibFileKind::Composition, ibT("Sales")));
	EXPECT_EQ(ibString(ibT("Report sales by day.osc")), ibFileName(ibFileKind::Scenario, ibT("Report: sales \"by day\"")));
	EXPECT_EQ(ibString(ibT("Income_outcome.ocs")), ibFileName(ibFileKind::Composition, ibT("Income/outcome")));
	ibFileKind kind = ibFileKind::Application;
	EXPECT_TRUE(ibFileKindOf(ibT("Sales.ocs"), kind));
	EXPECT_EQ(ibFileKind::Composition, kind);
}
