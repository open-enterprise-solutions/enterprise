////////////////////////////////////////////////////////////////////////////
//	Description : A number through the Firebird driver - a NUMERIC is its digits and its scale; a floating
//	value the server computed is the decimal it stands for, at its type's own digits; a remainder is a number in memory's.
//	A NULL is read whatever Firebird describes the field as.
//	Runs where the Firebird kit is laid out beside the binary (CI's Firebird job); skips elsewhere.
////////////////////////////////////////////////////////////////////////////

#include <gtest/gtest.h>

#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>

#include <chrono>
#include <iterator>   // std::size
#include <memory>

#include "backend/databaseLayer/firebird/firebirdDatabaseLayer.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/databaseResultSet.h"
#include "backend/databaseLayer/preparedStatement.h"

namespace {

class FirebirdNumbers : public ::testing::Test {
protected:
	std::shared_ptr<ibDatabaseLayerFirebird> layer;
	ibString dbPath;

	void SetUp() override {
		const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
		dbPath = wxFileName(wxStandardPaths::Get().GetTempDir(), ibString::Format(wxT("oes_fb_numbers_%s_%lld.fdb"),
			::testing::UnitTest::GetInstance()->current_test_info()->name(), (long long)now)).GetFullPath();
		try {
			layer = std::make_shared<ibDatabaseLayerFirebird>();
			layer->SetUser(wxT("SYSDBA"));
			layer->SetPassword(wxT("masterkey"));
			if (!layer->Open(dbPath))
				layer.reset();
		}
		catch (...) { layer.reset(); }
		if (!layer)
			GTEST_SKIP() << "no Firebird client on this machine (" << dbPath.ToStdString() << ")";
	}
	void TearDown() override {
		if (layer && layer->IsOpen()) layer->Close();
		layer.reset();
		if (wxFileExists(dbPath)) wxRemoveFile(dbPath);
	}
};

} // namespace

// A floating value reads at its type's own digits - fifteen for a DOUBLE PRECISION, six for a FLOAT - as SQLite spells
// its doubles: 0.43, not the double's 0.42999999999999999, and 0.1, not the float's 0.10000000149011612 (2026-11-05).
// A NUMERIC reads exactly, and NULL as zero.
TEST_F(FirebirdNumbers, AFloatingValueReadsAsTheDecimalItStandsFor)
{
	ibDatabaseResultSet* rs = layer->RunQueryWithResults(wxT("SELECT CAST(0.43 AS DOUBLE PRECISION), CAST(0.1 AS FLOAT), CAST(12.345 AS NUMERIC(9,3)), CAST(NULL AS DOUBLE PRECISION) FROM RDB$DATABASE"));
	ASSERT_NE(rs, nullptr);
	ASSERT_TRUE(rs->Next());
	EXPECT_EQ(0, rs->GetResultNumber(1).Compare(ibNumber(ibString(wxT("0.43"))))) << rs->GetResultNumber(1).ToString();
	EXPECT_EQ(0, rs->GetResultNumber(2).Compare(ibNumber(ibString(wxT("0.1"))))) << rs->GetResultNumber(2).ToString();
	EXPECT_EQ(0, rs->GetResultNumber(3).Compare(ibNumber(ibString(wxT("12.345"))))) << rs->GetResultNumber(3).ToString();
	EXPECT_EQ(0, rs->GetResultNumber(4).Compare(ibNumber())) << rs->GetResultNumber(4).ToString();
	layer->CloseResultSet(rs);
}

// ⭐ A NULL BESIDE A NOT NULL COLUMN IS NULL. The parameter takes the column's type whole, and the CASE is described as never
// NULL: read by that, its NULL was 0 and "", and a CASE with no ELSE read as a value (#1007, 2026-12-28).
TEST_F(FirebirdNumbers, ANullBesideANotNullColumnIsRead)
{
	layer->RunQuery(wxT("CREATE TABLE oes_nothing (id INTEGER NOT NULL, name VARCHAR(10) NOT NULL)"));
	layer->Commit();
	layer->RunQuery(wxT("INSERT INTO oes_nothing (id, name) VALUES (1, 'one')"));
	layer->RunQuery(wxT("INSERT INTO oes_nothing (id, name) VALUES (2, 'two')"));
	layer->Commit();

	ibPreparedStatement* statement = layer->PrepareStatement(wxT("SELECT id, CASE WHEN id = 1 THEN id ELSE ? END, "
		"CASE WHEN id = 1 THEN name ELSE ? END FROM oes_nothing ORDER BY id"));
	ASSERT_NE(statement, nullptr);
	statement->SetParamNull(1);
	statement->SetParamNull(2);
	ibDatabaseResultSet* rs = statement->RunQueryWithResults();
	ASSERT_NE(rs, nullptr);
	for (int id = 1; id <= 2; ++id) {
		ASSERT_TRUE(rs->Next());
		EXPECT_FALSE(rs->IsFieldNull(1));
		EXPECT_EQ(rs->IsFieldNull(2), id == 2);
		EXPECT_EQ(rs->IsFieldNull(3), id == 2);
	}
	statement->CloseResultSet(rs);
	layer->CloseStatement(statement);
}

// ⭐ A NUMBER IS WRITTEN WHOLE OR REFUSED. A NUMERIC(18, 6) lies in sixty-four bits, and 12345678901234 with six decimals is one
// bit more: written as a BIGINT's bits are - a class id with its top bit set - it came back as -6101065172475 (2026-12-29).
TEST_F(FirebirdNumbers, ANumberIsWrittenWholeOrRefused)
{
	const auto read = [this](const ibString& type, const ibNumber& value) {
		ibPreparedStatement* statement = layer->PrepareStatement(wxT("SELECT CAST(? AS %s) FROM RDB$DATABASE"), type);
		ibNumber back;
		try {
			statement->SetParamNumber(1, value);
			ibDatabaseResultSet* rs = statement->RunQueryWithResults();
			if (rs != nullptr && rs->Next())
				back = rs->GetResultNumber(1);
			statement->CloseResultSet(rs);
		}
		catch (...) {
			layer->CloseStatement(statement);
			throw;
		}
		layer->CloseStatement(statement);
		return back;
	};
	const ibNumber large(ibString(wxT("12345678901234"))), fits(ibString(wxT("-9223372036854.5")));
	EXPECT_THROW(read(wxT("NUMERIC(18, 6)"), large), ibBackendDatabaseException);
	EXPECT_EQ(0, read(wxT("NUMERIC(18, 6)"), fits).Compare(fits));
	EXPECT_EQ(0, read(wxT("NUMERIC(20, 6)"), large).Compare(large));
	EXPECT_EQ(0, read(wxT("BIGINT"), ibNumber(ibString(wxT("18446744073709551615")))).Compare(ibNumber(-1))) << "sixty-four bits, no number";
}

// ⭐ A REMAINDER IS THE ONE A NUMBER IN MEMORY GIVES (ibDialectDictionary::m_modulo): its dividend's sign, its fraction
// kept. The renderer wrote `%`, which Firebird has not got - the statement was refused - and Firebird's MOD() rounds a
// fraction first, 7.5 MOD 2 = 0. Two columns, and a column and a constant fraction.
TEST_F(FirebirdNumbers, ARemainderIsTheOneANumberInMemoryGives)
{
	layer->RunQuery(wxT("CREATE TABLE oes_remainder (id INTEGER, a NUMERIC(15,3), b NUMERIC(15,3))"));
	layer->Commit();
	const wxChar* const rows[][2] = {
		{ wxT("7"), wxT("3") }, { wxT("7.5"), wxT("2") }, { wxT("-7.5"), wxT("2") }, { wxT("10.25"), wxT("-3") },
		{ wxT("0.3"), wxT("0.1") }, { wxT("123456789.125"), wxT("0.25") },
	};
	for (size_t r = 0; r < std::size(rows); ++r)
		layer->RunQuery(wxT("INSERT INTO oes_remainder (id, a, b) VALUES (%d, %s, %s)"),
			(int)r, ibString(rows[r][0]), ibString(rows[r][1]));
	layer->Commit();

	const ibNumber byConstant(ibString(wxT("2.5")));
	const ibQueryIR ir(ibProject(ibScan(wxT("oes_remainder")), {
		{ ibCol(wxT("id")), wxT("id") },
		{ ibBinOp(ibQueryBinOp::Mod, ibCol(wxT("a")), ibCol(wxT("b"))), wxT("v") },
		{ ibBinOp(ibQueryBinOp::Mod, ibCol(wxT("a")), ibConst(ibValue(byConstant))), wxT("w") },
	}));
	const ibRenderedQuery rendered = ibQueryRenderer(ibDatabaseLayerFirebird::Dialect()).Render(ir);
	ibPreparedStatement* statement = layer->PrepareStatement(wxT("%s"), rendered.m_sql);
	ASSERT_NE(statement, nullptr) << rendered.m_sql.ToStdString();
	for (size_t i = 0; i < rendered.m_params.size(); ++i)
		statement->SetParamNumber((int)i + 1, rendered.m_params[i].m_value.GetNumber());
	ibDatabaseResultSet* rs = statement->RunQueryWithResults();
	ASSERT_NE(rs, nullptr) << rendered.m_sql.ToStdString();
	size_t read = 0;
	while (rs->Next()) {
		const int id = rs->GetResultInt(1);
		ASSERT_TRUE(id >= 0 && id < (int)std::size(rows));
		const ibString aText(rows[id][0]), bText(rows[id][1]);
		const ibNumber a(aText), b(bText);
		EXPECT_EQ(0, rs->GetResultNumber(2).Compare(a % b)) << aText.ToStdString() << " % " << bText.ToStdString()
			<< " = " << rs->GetResultNumber(2).ToString().ToStdString() << ", not " << (a % b).ToString().ToStdString();
		EXPECT_EQ(0, rs->GetResultNumber(3).Compare(a % byConstant)) << aText.ToStdString() << " % 2.5 = "
			<< rs->GetResultNumber(3).ToString().ToStdString() << ", not " << (a % byConstant).ToString().ToStdString();
		++read;
	}
	EXPECT_EQ(read, std::size(rows));
	statement->CloseResultSet(rs);
	layer->CloseStatement(statement);
}
