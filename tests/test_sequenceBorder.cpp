// =============================================================================
// THE BORDER OF A SEQUENCE, MOVED BY THE ENGINE'S OWN RULES — live, on SQLite.
//
// A sequence in an application in memory, its two tables made out of the fields the metaobject itself
// lays out, registrations written the way a posting writes them, and the two doors the write path knocks
// on (ibSequenceBorderWritten / ibSequenceBorderCleared) called after each.
//
// 🛑 WHAT THIS PINS: A RETREAT LANDS ON THE REGISTRATION BEFORE, NOT NOWHERE. `PeriodBefore` projected one
// field - MAX over the period's date - and read it through the column's codec, which reads a TAGGED cell;
// with no `_TYPE` beside it the codec answers "field not in the result set" with the type's EMPTY value, and
// an empty date read as "nothing stands before this document". Every retreat that crossed into an earlier
// period took the border AWAY: a document posted behind the border, a posting undone, and even posting
// again the very document the border stood on. A border that is gone is never wrong - nothing is vouched
// for - but it sends the restoring run over the key's whole history (2026-09-20).
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <algorithm>
#include <set>
#include <vector>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/connectionHolder.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/partial/sequence.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/restructureInfo.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/query/columnLayout.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/query/queryable.h"            // ibSourceMetaDataScope - the application a query resolves its names in
#include "backend/query/provider/database/columnCodec.h"
#include "backend/system/value/valuePointInTime.h"
#include "backend/system/value/valueBoundary.h"
#include "backend/system/value/valueQuery.h"    // ibValueQueryExec - a query's text, run

#include "activeMetaDataAccess.h"

namespace {

struct SequenceBorderFix : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's. The binary runs VES
	// (test_compiler.cpp), so TearDown puts it back, as StyleGuard does.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;

	std::unique_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObject*          document = nullptr;
	ibValueMetaObject*          payment  = nullptr;   // another kind of document, for one instant of two kinds
	ibValueMetaObjectSequence*  seq      = nullptr;
	int                         line     = 0;
	bool                        keyed    = true;   // one dimension, "the warehouse"; off, the sequence is one border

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
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		document = cfg->CreateMetaObject(g_metaDocumentCLSID, root, /*runObject*/ false);
		payment = cfg->CreateMetaObject(g_metaDocumentCLSID, root, /*runObject*/ false);
		seq = dynamic_cast<ibValueMetaObjectSequence*>(cfg->CreateMetaObject(g_metaSequenceCLSID, root, false));
		ASSERT_NE(document, nullptr);
		ASSERT_NE(payment, nullptr);
		seq->SetName(wxT("Timing"));
		ASSERT_NE(seq, nullptr);

		// One dimension - "the warehouse" - held as a string, and the document as the recorder: what binding
		// a document to the sequence does (documentMetadataProperty.cpp), said directly.
		if (keyed) {
			ibValueMetaObject* dimension = cfg->CreateMetaObject(g_metaDimensionCLSID, seq, false);
			ASSERT_NE(dimension, nullptr);
			ASSERT_EQ(seq->GetDimensionArrayObject().size(), 1u);
			dimension->SetName(wxT("House"));
			seq->GetDimensionArrayObject().front()->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		}
		for (ibValueMetaObject* const one : { document, payment })
			seq->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(reference_to_clsid(one->GetAppMetaId(), clsid_metaclass(one->GetClassType())));
		ASSERT_TRUE(seq->HasBorders()) << "the borders' holder is numbered with the sequence";

		// ⭐ RUN IT. A reference read back from a row is created through the application's TYPE registry,
		// and that registry exists only while the application runs: left unrun, a registration's recorder
		// reads back empty and the border is written with nobody standing on it.
		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		// The two tables, made of exactly the fields the metaobject lays out - SQLite asks for no types.
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> registration = {
			seq->GetRegisterActive()->GetQueryColumn(), seq->GetRegisterPeriod()->GetQueryColumn(),
			seq->GetRegisterRecorder()->GetQueryColumn(), seq->GetRegisterLineNumber()->GetQueryColumn() };
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> border = {
			seq->GetRegisterPeriod()->GetQueryColumn(), seq->GetRegisterRecorder()->GetQueryColumn() };
		if (keyed) {
			registration.push_back(Dimension());
			border.insert(border.begin(), Dimension());
		}

		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + seq->GetQueryable()->GetQueryTableName()
			+ wxT(" (") + FieldList(registration, true) + wxT(")"));
		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + seq->GetBordersTableName()
			+ wxT(" (") + FieldList(border, true)
			+ (keyed ? wxT(", UNIQUE (") + FieldList({ Dimension() }) + wxT(")") : ibString()) + wxT(")"));
	}
	void TearDown() override {
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	std::shared_ptr<const ibBackendQueryColumn> Dimension() const {
		return seq->GetDimensionArrayObject().front()->GetQueryColumn();
	}
	static ibString FieldList(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& columns, bool typed = false) {
		ibString list;
		std::set<ibString> seen;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : columns)
			for (const ibString& field : ColumnFieldNames(*column))
				if (seen.insert(field).second)
					list << (list.IsEmpty() ? wxT("") : wxT(", ")) << field << (typed ? SqliteTypeOf(field) : ibString());
		return list;
	}
	// Declared by what each field holds, as the platform's own DDL declares them - a table of untyped
	// columns would be a table no application ever has.
	static ibString SqliteTypeOf(const ibString& field) {
		if (field.EndsWith(wxT("_RRRef"))) return wxT(" BLOB");
		if (field.EndsWith(wxT("_D")) || field.EndsWith(wxT("_S"))) return wxT(" TEXT");
		if (field.EndsWith(wxT("_N"))) return wxT(" NUMERIC");
		return wxT(" INTEGER");   // _TYPE, _RTRef, _B
	}

	// A value said as the fields that hold it - the same codec the rules write the border through.
	void Assign(std::vector<ibDmlAssign>& out, const std::shared_ptr<const ibBackendQueryColumn>& column, const ibValue& value) const {
		const std::vector<ibString> fields = ColumnFieldNames(*column);
		ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
		int position = 1;
		ibColumnCodec::WriteValue(*column, cfg.get(), value, &capture, position);
		const std::vector<ibQueryExprPtr>& consts = capture.CapturedValues();
		for (size_t i = 0; i < fields.size(); ++i)
			out.push_back(ibDmlAssign{ fields[i], (i < consts.size() && consts[i]) ? consts[i] : ibConst(ibValue()) });
	}

	ibValue NewDocument() const { return NewOf(document); }
	ibValue NewOf(const ibValueMetaObject* kind) const {
		return ibValue(ibValueReferenceDataObject::Create(cfg.get(), kind->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
	}
	static ibValue Moment(const ibDateTime& when, const ibValue& recorder) {
		return ibValue(new ibValuePointInTime(when, recorder));
	}

	// What a posting does: the document's registration is written, then the border is told.
	void Post(const ibValue& recorder, const ibDateTime& when, const ibString& warehouse) {
		std::vector<ibDmlAssign> row;
		Assign(row, seq->GetRegisterActive()->GetQueryColumn(), ibValue(true));
		Assign(row, seq->GetRegisterPeriod()->GetQueryColumn(), ibValue(when));
		Assign(row, seq->GetRegisterRecorder()->GetQueryColumn(), recorder);
		Assign(row, seq->GetRegisterLineNumber()->GetQueryColumn(), ibValue(ibNumber(++line)));
		if (keyed)
			Assign(row, Dimension(), ibValue(warehouse));
		ibDatabaseQueryBuilder insert;
		ASSERT_GE(insert.Execute(ibInsert(seq->GetQueryable()->GetQueryTableName(), row)), 0);
		ibSequenceBorderWritten(seq, recorder);
	}
	// …and what posting it AGAIN does first: the border is told, then the rows go.
	void Clear(const ibValue& recorder) {
		ibSequenceBorderCleared(seq, recorder);
		std::vector<ibDmlAssign> key;
		Assign(key, seq->GetRegisterRecorder()->GetQueryColumn(), recorder);
		ibQueryExprPtr where;
		for (const ibDmlAssign& one : key) {
			const ibQueryExprPtr term = ibBinOp(ibQueryBinOp::Eq, ibCol(one.m_column), one.m_value);
			where = where ? ibBinOp(ibQueryBinOp::And, where, term) : term;
		}
		ibDatabaseQueryBuilder drop;
		ASSERT_GE(drop.Execute(ibDelete(seq->GetQueryable()->GetQueryTableName(), where)), 0);
	}

	// How many rows a query's text answers with.
	size_t RowsOf(const ibString& text) const {
		const ibSourceMetaDataScope application(cfg.get());
		const ibValuePtr<ibValueQueryExec> query(new ibValueQueryExec());
		ibValue said(text), result, selected, more;
		ibValue* init[] = { &said };
		EXPECT_TRUE(query->Init(init, 1)) << text;
		EXPECT_TRUE(query->CallAsFunc(query->FindMethod(wxT("Execute")), result, nullptr, 0)) << text;
		ibValueQueryResult* read = nullptr;
		ibValueQuerySelect* rows = nullptr;
		if (!result.ConvertToValue(read) || !read->CallAsFunc(read->FindMethod(wxT("Select")), selected, nullptr, 0) || !selected.ConvertToValue(rows))
			return 0;
		size_t count = 0;
		while (rows->CallAsFunc(rows->FindMethod(wxT("Next")), more, nullptr, 0) && more.GetBoolean()) ++count;
		return count;
	}

	ibValue Border(const ibString& warehouse) const {
		return ibSequenceBorderGet(seq, keyed ? std::vector<ibValue>{ ibValue(warehouse) } : std::vector<ibValue>());
	}
	static bool Same(const ibValue& a, const ibValue& b) {
		return !a.IsEmpty() && !b.IsEmpty() && a == b && b == a;
	}
};

const ibDateTime kDay1(2025, 7, 1, 10, 0, 0);
const ibDateTime kDay1Later(2025, 7, 1, 15, 0, 0);
const ibDateTime kDay2(2025, 7, 2, 10, 0, 0);
const ibDateTime kDay3(2025, 7, 3, 10, 0, 0);

} // namespace

// Posted in their turn, each document takes the border one step forward - and another warehouse's border
// is its own.
TEST_F(SequenceBorderFix, PostedInTurnTheBorderStepsForward) {
	const ibValue r1 = NewDocument(), r2 = NewDocument(), other = NewDocument();
	Post(r1, kDay1, wxT("kitchen"));
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay1, r1)));
	Post(r2, kDay2, wxT("kitchen"));
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay2, r2)));

	Post(other, kDay1, wxT("bar"));
	EXPECT_TRUE(Same(Border(wxT("bar")), Moment(kDay1, other)));
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay2, r2)));
}

// 🛑 THE DEFECT. R1, R2, R3 posted in turn, then a document dated between R1 and R2: everything after it is
// in doubt, R1 is not - the border goes back to R1. It went AWAY.
TEST_F(SequenceBorderFix, ADocumentPostedBehindTheBorderSendsItToTheRegistrationBefore) {
	const ibValue r1 = NewDocument(), r2 = NewDocument(), r3 = NewDocument(), late = NewDocument();
	Post(r1, kDay1, wxT("kitchen"));
	Post(r2, kDay2, wxT("kitchen"));
	Post(r3, kDay3, wxT("kitchen"));
	ASSERT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay3, r3)));

	Post(late, kDay1Later, wxT("kitchen"));
	const ibValue border = Border(wxT("kitchen"));
	ASSERT_FALSE(border.IsEmpty()) << "the border was taken away instead of back";
	EXPECT_TRUE(Same(border, Moment(kDay1, r1)));
}

// 🛑 …and the commonest act there is: posting again the very document the border stands on. Its rows are
// cleared (the border steps back to R2) and written again (it steps forward onto R3) - it ends where it was.
TEST_F(SequenceBorderFix, PostingAgainTheDocumentTheBorderStandsOnKeepsTheBorder) {
	const ibValue r1 = NewDocument(), r2 = NewDocument(), r3 = NewDocument();
	Post(r1, kDay1, wxT("kitchen"));
	Post(r2, kDay2, wxT("kitchen"));
	Post(r3, kDay3, wxT("kitchen"));

	Clear(r3);
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay2, r2))) << "cleared: back to the registration before";
	Post(r3, kDay3, wxT("kitchen"));
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay3, r3))) << "written again: forward onto it";
}

// 🛑 DOCUMENTS OF TWO KINDS IN ONE INSTANT HAVE ONE ORDER, whoever is asked: the base that sorts them, the base that is asked for
// those past a moment, one moment's column against another's, two moments in memory - and the border, which walks to the last. The
// kind led in some of them and the key in others, and a border stopped short of the end with nothing said (2026-12-31). It is the
// kind that leads, then the key.
TEST_F(SequenceBorderFix, TwoKindsOfOneInstantStandInOneOrder) {
	for (int round = 0; round < 4; ++round) {   // keys are random: one round could agree by chance
		const ibString house = wxString::Format(wxT("house %d"), round);
		for (int n = 0; n < 3; ++n) {
			Post(NewOf(document), kDay1, house);
			Post(NewOf(payment), kDay1, house);
		}
		const auto read = [&](const ibQueryPredicatePtr& past) {
			ibDataQueryBuilder q;
			q.From(seq->GetQueryable());
			q.Where(Dimension(), ibValue(house));
			if (past) q.Where(past);
			q.OrderBy(seq->GetMomentColumn(), /*ascending*/ true);
			std::vector<ibValue> moments;
			ibDataQueryResult rows = q.Execute(ibReadPageRequest{});
			while (rows.Next()) moments.push_back(rows.GetValue(seq->GetMomentColumn()));
			return moments;
		};
		const std::vector<ibValue> sorted = read(nullptr);
		ASSERT_EQ(sorted.size(), 6u);
		std::vector<ibClassId> kinds;
		for (const ibValue& moment : sorted) {
			ibValuePointInTime* point = nullptr;
			ASSERT_TRUE(moment.ConvertToValue(point));
			kinds.push_back(point->m_reference.GetClassType());
		}
		EXPECT_TRUE(std::is_sorted(kinds.begin(), kinds.end())) << "round " << round;
		for (size_t i = 0; i < sorted.size(); ++i) {
			for (size_t j = 0; j < sorted.size(); ++j)
				EXPECT_EQ(sorted[i].CompareValueLS(sorted[j]) < 0, i < j) << "in memory, round " << round << ": " << i << " and " << j;
			ibQueryCondition past;
			past.m_col = seq->GetMomentColumn();
			past.m_op = ibQueryFilterOp::Greater;
			past.m_value = sorted[i];
			EXPECT_EQ(read(ibQueryPredicate::Leaf(past)).size(), sorted.size() - i - 1) << "past the moment, round " << round << ": " << i;
		}

		// …and posted again in that order they bring the border to the last of them.
		for (const ibValue& moment : sorted) {
			ibValuePointInTime* point = nullptr;
			ASSERT_TRUE(moment.ConvertToValue(point));
			const ibValue recorder = point->m_reference;
			Clear(recorder);
			Post(recorder, kDay1, house);
			EXPECT_TRUE(Same(Border(house), moment)) << "round " << round;
		}

		// …one moment's column against another's: the third posted again, the three after it stand past the border by a join to it.
		ibValuePointInTime* third = nullptr;
		ASSERT_TRUE(sorted[2].ConvertToValue(third));
		const ibValue recorder = third->m_reference;
		Clear(recorder);
		Post(recorder, kDay1, house);
		EXPECT_TRUE(Same(Border(house), sorted[2])) << "round " << round;
		EXPECT_EQ(RowsOf(wxT("SELECT S.Recorder AS R FROM Sequence.Timing AS S INNER JOIN Sequence.Timing.Borders AS B ON B.House = S.House "
			"WHERE S.PointInTime > B.PointInTime AND S.House = \"") + house + wxT("\"")), 3u) << "round " << round;
	}
}

// A retreat with nothing before it is the one case where the border really goes away.
TEST_F(SequenceBorderFix, WithNothingBeforeItTheBorderGoesAway) {
	const ibValue r1 = NewDocument();
	Post(r1, kDay1, wxT("kitchen"));
	ASSERT_FALSE(Border(wxT("kitchen")).IsEmpty());
	Clear(r1);
	EXPECT_TRUE(Border(wxT("kitchen")).IsEmpty());
}

// The restoring run: the documents after the border posted again in their order walk it to the end.
TEST_F(SequenceBorderFix, RepostingInOrderWalksTheBorderToTheEnd) {
	const ibValue r1 = NewDocument(), r2 = NewDocument(), r3 = NewDocument(), late = NewDocument();
	Post(r1, kDay1, wxT("kitchen"));
	Post(r2, kDay2, wxT("kitchen"));
	Post(r3, kDay3, wxT("kitchen"));
	Post(late, kDay1Later, wxT("kitchen"));   // the border is back at R1

	Clear(late); Post(late, kDay1Later, wxT("kitchen"));
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay1Later, late)));
	Clear(r2); Post(r2, kDay2, wxT("kitchen"));
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay2, r2)));
	Clear(r3); Post(r3, kDay3, wxT("kitchen"));
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay3, r3)));
}

// 🛑 …AND A SEQUENCE WITH NO DIMENSIONS, whose one border is the whole table. Its row has no column to be
// matched by, and the move was an upsert matched by nothing - refused, so posting any of its documents
// failed (2026-11-11). It steps forward as a warehouse's does, and stays ONE row.
namespace {
struct SequenceOneBorderFix : SequenceBorderFix {
	SequenceOneBorderFix() { keyed = false; }
	long Rows(const ibString& table) const {
		long n = -1;
		ibDatabaseResultSet* rs = db->RunQueryWithResults(wxT("%s"), wxT("SELECT COUNT(*) FROM ") + table);
		if (rs != nullptr) {
			if (rs->Next()) n = rs->GetResultInt(1);
			db->CloseResultSet(rs);
		}
		return n;
	}
};
} // namespace

TEST_F(SequenceOneBorderFix, PostedInTurnTheOneBorderStepsForward) {
	ASSERT_TRUE(seq->GetDimensionArrayObject().empty());
	const ibValue r1 = NewDocument(), r2 = NewDocument();
	Post(r1, kDay1, ibString());
	EXPECT_TRUE(Same(Border(ibString()), Moment(kDay1, r1)));
	Post(r2, kDay2, ibString());
	EXPECT_TRUE(Same(Border(ibString()), Moment(kDay2, r2)));
	EXPECT_EQ(Rows(seq->GetBordersTableName()), 1);
}

// =============================================================================
// THE RESTORING RUN — what Sequences.<Name>.Restore(boundary, key) posts again, in its order
// (ibSequencePendingRecorders), posted here the way a document's Posting handler does it - its
// registrations cleared, then written again - and where the border lands after it.
//
// The stop at the first failure is the run's own loop around a REAL posting, which an application
// in memory with no document tables cannot carry out: it is checked on the stand.
// =============================================================================

namespace {

struct SequenceRestoreFix : SequenceBorderFix {
	struct Document {
		ibValue    m_ref;
		ibDateTime m_when;
		ibString   m_warehouse;
	};
	std::vector<Document> documents;

	ibValue Register(const ibDateTime& when, const ibString& warehouse) {
		Document one{ NewDocument(), when, warehouse };
		documents.push_back(one);
		Post(one.m_ref, when, warehouse);
		return one.m_ref;
	}

	// What the run does to each, in the order given: the document posted again.
	void Repost(const std::vector<ibValue>& recorders) {
		for (const ibValue& recorder : recorders) {
			const auto one = std::find_if(documents.begin(), documents.end(),
				[&recorder](const Document& d) { return d.m_ref == recorder; });
			ASSERT_NE(one, documents.end()) << "the run posts a recorder nobody registered";
			Clear(recorder);
			Post(recorder, one->m_when, one->m_warehouse);
		}
	}

	ibSequenceKeyFilter Warehouse(const ibString& warehouse) const {
		return { { seq->GetDimensionArrayObject().front(), ibValue(warehouse) } };
	}

	static bool SameOrder(const std::vector<ibValue>& got, const std::vector<ibValue>& expected) {
		if (got.size() != expected.size())
			return false;
		for (size_t at = 0; at < got.size(); ++at)
			if (got[at].CompareValueLS(expected[at]) != 0)
				return false;
		return true;
	}
};

} // namespace

// R1, R2, R3 in turn, then a document dated behind R2: the border is back at R1. Restored with nothing
// narrowed, the three after it are posted again IN THEIR ORDER, and the border ends on the last one.
TEST_F(SequenceRestoreFix, EverythingAfterTheBorderIsPostedAgainInOrder) {
	const ibValue r1 = Register(kDay1, wxT("kitchen"));
	const ibValue r2 = Register(kDay2, wxT("kitchen"));
	const ibValue r3 = Register(kDay3, wxT("kitchen"));
	const ibValue late = Register(kDay1Later, wxT("kitchen"));
	ASSERT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay1, r1)));

	const std::vector<ibValue> pending = ibSequencePendingRecorders(seq, ibValue(), ibSequenceKeyFilter());
	EXPECT_TRUE(SameOrder(pending, { late, r2, r3 })) << "R1 is behind the border and is not touched";
	Repost(pending);
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay3, r3)));

	EXPECT_TRUE(ibSequencePendingRecorders(seq, ibValue(), ibSequenceKeyFilter()).empty()) << "a restored sequence has nothing to do";
}

// Up to a boundary: a moment includes its own document, a date the whole of that instant, a Boundary
// Excluding stops just before it.
TEST_F(SequenceRestoreFix, TheRunStopsAtTheBoundary) {
	Register(kDay1, wxT("kitchen"));
	const ibValue r2 = Register(kDay2, wxT("kitchen"));
	const ibValue r3 = Register(kDay3, wxT("kitchen"));
	const ibValue late = Register(kDay1Later, wxT("kitchen"));

	std::vector<ibValue> pending = ibSequencePendingRecorders(seq,
		ibValue(new ibValueBoundary(Moment(kDay2, r2), ibBoundaryKind_Excluding)), ibSequenceKeyFilter());
	EXPECT_TRUE(SameOrder(pending, { late }));
	Repost(pending);
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay1Later, late)));

	pending = ibSequencePendingRecorders(seq, ibValue(kDay2), ibSequenceKeyFilter());
	EXPECT_TRUE(SameOrder(pending, { r2 })) << "a date reaches the document standing at it";
	Repost(pending);
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay2, r2)));

	pending = ibSequencePendingRecorders(seq, Moment(kDay3, r3), ibSequenceKeyFilter());
	EXPECT_TRUE(SameOrder(pending, { r3 })) << "a moment includes its own document";
	Repost(pending);
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay3, r3)));
}

// By key: the kitchen is restored, the bar - broken the same way - is left exactly as it was.
TEST_F(SequenceRestoreFix, AKeyRestoresOnlyItsOwnDocuments) {
	Register(kDay1, wxT("kitchen"));
	const ibValue k2 = Register(kDay2, wxT("kitchen"));
	const ibValue kLate = Register(kDay1Later, wxT("kitchen"));
	const ibValue b1 = Register(kDay1, wxT("bar"));
	const ibValue b2 = Register(kDay2, wxT("bar"));
	const ibValue bLate = Register(kDay1Later, wxT("bar"));
	ASSERT_TRUE(Same(Border(wxT("bar")), Moment(kDay1, b1)));

	std::vector<ibValue> pending = ibSequencePendingRecorders(seq, ibValue(), Warehouse(wxT("kitchen")));
	EXPECT_TRUE(SameOrder(pending, { kLate, k2 }));
	Repost(pending);
	EXPECT_TRUE(Same(Border(wxT("kitchen")), Moment(kDay2, k2)));
	EXPECT_TRUE(Same(Border(wxT("bar")), Moment(kDay1, b1))) << "the bar was not asked for";

	pending = ibSequencePendingRecorders(seq, ibValue(), Warehouse(wxT("bar")));
	EXPECT_TRUE(SameOrder(pending, { bLate, b2 }));
	Repost(pending);
	EXPECT_TRUE(Same(Border(wxT("bar")), Moment(kDay2, b2)));
}

// The driver itself, asked directly. A whole number a double cannot carry - a kind-typed class id is sixty bits -
// goes in as an integer and comes back whole. A whole number a double DOES carry goes in the way it always
// did, as a real: bound as an INTEGER it would turn `10 / ?` into SQLite's integer division and answer 2.
TEST(SqliteNumberBinding, OnlyANumberADoubleCannotCarryIsBoundAsAnInteger) {
	auto db = std::make_shared<ibDatabaseLayerSQLite>();
	ASSERT_TRUE(db->Open(wxT(":memory:")));

	const long long sixtyBits = 1152921504606846977LL;   // 2^60 + 1: the +1 is what a double drops
	ibPreparedStatement* statement = db->PrepareStatement(wxT("SELECT 10 / ?, ?"));
	ASSERT_NE(statement, nullptr);
	statement->SetParamNumber(1, ibNumber(4LL));
	statement->SetParamNumber(2, ibNumber(sixtyBits));
	ibDatabaseResultSet* rs = statement->RunQueryWithResults();
	ASSERT_NE(rs, nullptr);
	ASSERT_TRUE(rs->Next());
	EXPECT_DOUBLE_EQ(rs->GetResultDouble(1), 2.5);
	EXPECT_EQ(rs->GetResultLong(2), sixtyBits);
	statement->CloseResultSet(rs);
	db->CloseStatement(statement);
}

// ...and a number reads back as the decimal it was written as, the way SQLite spells it. Read through the double, 0.43
// came back 0.42999999999999999 and a register's movements summed in memory missed the server's SUM (#646, 2026-11-05);
// the sixty bits came back with the +1 dropped. A sum the server made of doubles reads at fifteen digits too, and NULL
// as zero.
TEST(SqliteNumberBinding, ANumberReadsBackAsTheDecimalItWasWrittenAs) {
	auto db = std::make_shared<ibDatabaseLayerSQLite>();
	ASSERT_TRUE(db->Open(wxT(":memory:")));

	const ibNumber fraction(ibString(wxT("0.43")));
	const long long sixtyBits = 1152921504606846977LL;
	ibPreparedStatement* statement = db->PrepareStatement(wxT("SELECT ?, ?, 10.01 + 23.42, NULL"));
	ASSERT_NE(statement, nullptr);
	statement->SetParamNumber(1, fraction);
	statement->SetParamNumber(2, ibNumber(sixtyBits));
	ibDatabaseResultSet* rs = statement->RunQueryWithResults();
	ASSERT_NE(rs, nullptr);
	ASSERT_TRUE(rs->Next());
	EXPECT_EQ(0, rs->GetResultNumber(1).Compare(fraction)) << rs->GetResultNumber(1).ToString();
	EXPECT_EQ(0, rs->GetResultNumber(2).Compare(ibNumber(sixtyBits))) << rs->GetResultNumber(2).ToString();
	EXPECT_EQ(0, rs->GetResultNumber(3).Compare(ibNumber(ibString(wxT("33.43"))))) << rs->GetResultNumber(3).ToString();
	EXPECT_EQ(0, rs->GetResultNumber(4).Compare(ibNumber())) << rs->GetResultNumber(4).ToString();
	statement->CloseResultSet(rs);
	db->CloseStatement(statement);
}

// A sequence with nothing but its documents is one border. The register save used to refuse that
// shape ("Doesn't have any dimension, resource or attribute") and the refusal aborted the whole
// application. An information register with the same empty body is still refused: that table
// really would have no column of its own.
TEST(SequenceWithoutDimensions, SavesAndKeepsOneBorderWhileAnEmptyRegisterDoesNot) {
	wxInitializer wx;
	if (!wx.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";
	if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
		GTEST_SKIP() << "appData env unavailable headless";

	std::shared_ptr<ibMetaDataApplicationFile> cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
	ActiveMetaDataAccess::Replace(cfg);
	struct Release {
		~Release() {
			// The active application is this test's file application. Destroying the base drops
			// that reference; ReplaceActiveMetaData does not accept an empty one.
			ibApplicationInstance::DestroyAppDataEnv();
		}
	} release;

	ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
	ASSERT_NE(root, nullptr);

	ibValueMetaObject* document = cfg->CreateMetaObject(g_metaDocumentCLSID, root, false);
	ibValueMetaObjectSequence* seq = dynamic_cast<ibValueMetaObjectSequence*>(
		cfg->CreateMetaObject(g_metaSequenceCLSID, root, false));
	ASSERT_NE(document, nullptr);
	ASSERT_NE(seq, nullptr);
	ASSERT_TRUE(seq->GetDimensionArrayObject().empty());
	ASSERT_TRUE(seq->GetResourceArrayObject().empty());
	ASSERT_TRUE(seq->GetAttributeArrayObject().empty());
	ASSERT_TRUE(seq->HasBorders());

	// The table is the recorder, the period and the line number. No dimensions does not mean no columns,
	// and the borders table is the same moment with no key in front of it.
	ibSchemaSnapshot snapshot;
	seq->ContributeTables(snapshot);
	const ibSchemaTable* registrations = nullptr;
	const ibSchemaTable* borders = nullptr;
	for (const ibSchemaTable& table : snapshot.Tables()) {
		if (table.m_name == seq->GetQueryable()->GetQueryTableName())
			registrations = &table;
		if (table.m_name == seq->GetBordersTableName())
			borders = &table;
	}
	ASSERT_NE(registrations, nullptr);
	ASSERT_NE(borders, nullptr);
	EXPECT_GE(registrations->m_columns.size(), 4u);
	EXPECT_FALSE(borders->m_columns.empty());

	ibRestructureInfo& ledger = ibMetaDataApplicationBase::GetRestructureInfo();
	ledger.Clear();

	// No document bound yet: still a sequence, and the refusal names the recorder, not an empty body.
	EXPECT_FALSE(seq->OnSaveMetaObject(0));
	bool namedTheBody = false;
	bool namedTheRecorder = false;
	for (const ibRestructureInfo::Entry& entry : ledger) {
		if (entry.type != ibRestructure::error)
			continue;
		if (entry.descr.Contains(wxT("Doesn't have any dimension")))
			namedTheBody = true;
		if (entry.descr.Contains(wxT("no recorder")))
			namedTheRecorder = true;
	}
	EXPECT_FALSE(namedTheBody);
	EXPECT_TRUE(namedTheRecorder);

	seq->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
		reference_to_clsid(document->GetAppMetaId(), clsid_metaclass(document->GetClassType())));
	ledger.Clear();
	EXPECT_TRUE(seq->OnSaveMetaObject(0)) << "a sequence with a recorder and no dimensions is one border";
	EXPECT_FALSE(ledger.HasErrors());

	// The same empty body on an information register is still not a register.
	ibValueMetaObject* info = cfg->CreateMetaObject(g_metaInformationRegisterCLSID, root, false);
	ASSERT_NE(info, nullptr);
	ledger.Clear();
	EXPECT_FALSE(info->OnSaveMetaObject(0));
	namedTheBody = false;
	for (const ibRestructureInfo::Entry& entry : ledger)
		if (entry.type == ibRestructure::error && entry.descr.Contains(wxT("Doesn't have any dimension")))
			namedTheBody = true;
	EXPECT_TRUE(namedTheBody);
}
