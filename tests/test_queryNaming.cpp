// What the 2026-08-07 pass landed, pinned. Pure: no database, no session, no window.
//
// Everything here was verified by RUNNING the constructor and nothing else, which is exactly the
// state in which a quiet regression is found from a screenshot weeks later. Each test below stands
// for a defect that was actually shipped and actually reported:
//
//   * a walk named by its leaf, so `PredefinedName` and `Reference.PredefinedName` collided;
//   * a name computed and then not written down, so everything downstream used the old one;
//   * a composer that REFUSED settings over an author's query;
//   * `SELECT * INTO Tmp` yielding a temp table with no fields;
//   * settings left pointing at a field the source no longer has.

#include <algorithm>
#include <map>
#include <set>
#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include "core/query/queryRefusal.h"   // ibQueryRefusal — what the core parser gives back for a text that does not read

#include "core/query/queryAST.h"
#include "core/query/queryParser.h"
#include "core/query/queryRender.h"
#include "core/query/queryRewrite.h"
#include "backend/query/queryLowering.h"
#include "core/query/queryAggregates.h"         // ibQueryAggregatesFor — which folds a type admits
#include "backend/query/queryConstructorModel.h"
#include "backend/composition/dataComposer.h"
#include "backend/composition/drivers/tableComposeDriver.h"   // ibCrossComposeDriver — a cross-table's rows and axis, kept
#include "backend/query/queryableFactory.h"        // ibQueryableSourceDescriptor — a virtual table that consumes its condition
#include "backend/query/tempTableQueryable.h"      // ibTempTableQueryable — its columns, from a table in memory
#include "backend/metadataApplication.h"           // ibMetaDataApplicationFile — the open application it registers in
#include "backend/query/dataQueryBuilder.h"       // ibDataQueryResult — what a composer's run hands back
#include "backend/query/querySelector.h"           // ibSelector — its totals, read at the root

namespace {

ibQuerySelectPtr Parse(const ibString& text)
{
	ibQueryParser parser;
	return parser.Parse(text);
}

// The projection a constructor would ADD: a column path, no alias — the state every naming rule is
// about, because a projection that already carries an alias is not the engine's business.
ibQueryProjection Column(const ibString& dottedPath)
{
	ibQueryProjection projection;
	projection.m_expr = ibQueryColumnFromPath(dottedPath);
	return projection;
}

} // namespace

// ===========================================================================
//  The name a new column is given
// ===========================================================================

TEST(QueryNaming, AWalkIsNamedByItsWholePathWithTheDotsTakenOut)
{
	// THE DEFECT: every step of a walk ends in the same word. Named by the leaf, `Parent.Parent`
	// and `Parent` both asked to be called `Parent` — which the engine refuses as duplicate output
	// names, and which the constructor numbered into names saying nothing about which walk they are.
	const ibQuerySelectPtr select = Parse(wxT("SELECT Code FROM Catalog.Products AS Products"));
	ASSERT_NE(nullptr, select);

	EXPECT_EQ(wxT("ParentParentParent"),
		ibQueryProposedName(*select, Column(wxT("Parent.Parent.Parent"))));
	EXPECT_EQ(wxT("ReferencePredefinedName"),
		ibQueryProposedName(*select, Column(wxT("Products.Reference.PredefinedName"))));
}

TEST(QueryNaming, ALeadingSourceNameIsNotPartOfTheName)
{
	// The qualifier says WHICH TABLE — a fact about where the column is read from, not about what
	// it is. Gluing it in would put the table's name in front of every single column.
	const ibQuerySelectPtr select = Parse(wxT("SELECT Code FROM Catalog.Products AS Products"));
	ASSERT_NE(nullptr, select);

	EXPECT_EQ(wxT("Code"), ibQueryProposedName(*select, Column(wxT("Products.Code"))));
	// …and a first segment that is NOT a source is the first hop of a walk, so it stays.
	EXPECT_EQ(wxT("OwnerCode"), ibQueryProposedName(*select, Column(wxT("Owner.Code"))));
}

TEST(QueryNaming, AnAuthorsAliasIsNeverOverridden)
{
	const ibQuerySelectPtr select = Parse(wxT("SELECT Code FROM Catalog.Products AS Products"));
	ASSERT_NE(nullptr, select);

	ibQueryProjection projection = Column(wxT("Products.Reference.PredefinedName"));
	projection.m_alias = wxT("Supplier");
	EXPECT_EQ(wxT("Supplier"), ibQueryProposedName(*select, projection));
}

TEST(QueryNaming, ANameThatIsNotTheNaturalOneIsWrittenDown)
{
	// ⚠ THE DEFECT, exactly: the name was computed and not stored. EnsureUniqueName only assigned
	// an alias on a COLLISION, and "the right name differs from the natural one" is not a collision
	// — so the text kept `Products.Reference.PredefinedName` with no AS, and the field map, the
	// check and the result all went on calling it `PredefinedName`.
	const ibQuerySelectPtr select = Parse(wxT("SELECT Code FROM Catalog.Products AS Products"));
	ASSERT_NE(nullptr, select);

	ibQueryProjection projection = Column(wxT("Products.Reference.PredefinedName"));
	ibQueryEnsureUniqueName(*select, projection);
	EXPECT_EQ(wxT("ReferencePredefinedName"), projection.m_alias);

	// A plain column's proposed name IS its natural one, so it needs no alias — writing one there
	// would fill every query with `AS` clauses that say nothing.
	ibQueryProjection plain = Column(wxT("Products.Description"));
	ibQueryEnsureUniqueName(*select, plain);
	EXPECT_TRUE(plain.m_alias.IsEmpty());
}

TEST(QueryNaming, ADuplicateIsNumberedAndTheProjectionIsNotItsOwnRival)
{
	ibQuerySelectPtr select = Parse(wxT("SELECT Code FROM Catalog.Products AS Products"));
	ASSERT_NE(nullptr, select);
	select->m_projections.clear();
	select->m_projections.push_back(Column(wxT("Products.Code")));
	select->m_projections.push_back(Column(wxT("Products.Code")));

	ibQueryEnsureUniqueName(*select, select->m_projections[1]);
	EXPECT_EQ(wxT("Code1"), select->m_projections[1].m_alias);

	// ⚠ Called again on a projection ALREADY in the list, a plain scan finds the projection itself,
	// decides its own name is taken and renumbers it — every time. It must not.
	ibQueryEnsureUniqueName(*select, select->m_projections[1]);
	EXPECT_EQ(wxT("Code1"), select->m_projections[1].m_alias);
}

TEST(QueryNaming, ASourceAnswersToItsAliasElseTheLastSegmentOfItsPath)
{
	// The rule that was written out eight times before it had a home. Everything qualified is
	// written against this, and the alias numbering compares against it.
	const ibQuerySelectPtr aliased = Parse(wxT("SELECT Code FROM Catalog.Products AS p"));
	ASSERT_NE(nullptr, aliased);
	EXPECT_EQ(wxT("p"), ibQuerySourceName(aliased->m_from));

	const ibQuerySelectPtr bare = Parse(wxT("SELECT Code FROM Catalog.Products"));
	ASSERT_NE(nullptr, bare);
	EXPECT_EQ(wxT("Products"), ibQuerySourceName(bare->m_from));
}

// ===========================================================================
//  Settings over an author's query
// ===========================================================================

TEST(QueryComposerAuthorText, AnAuthorsQueryWithNothingAskedOfItIsVerbatim)
{
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Code FROM Catalog.Products"));
	EXPECT_EQ(wxT("SELECT Code FROM Catalog.Products"), composer.RenderText());
}

TEST(QueryComposerAuthorText, SettingsWrapItRatherThanEditingIt)
{
	// ⚠ THE DEFECT: this used to RAISE — "settings over an author's query text are not supported
	// yet" — so a filter, a sort or a grouping over an arbitrary query failed outright.
	//
	// The author's text is not edited, because a WHERE injected INTO it would run before their own
	// aggregates, their DISTINCT and their TOP, and would answer a different question than the one
	// typed into the filter.
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Code, Name FROM Catalog.Products"));
	composer.Sort(wxT("Code"));

	const ibString text = composer.RenderText();
	EXPECT_TRUE(text.Contains(wxT("(SELECT Code, Name FROM Catalog.Products)")))
		<< "the author's query must appear whole, as a nested source: " << text;
	EXPECT_TRUE(text.Contains(ibDataDBComposer::AuthorQuerySourceName()));
	EXPECT_TRUE(text.Contains(wxT("ORDER BY")));

	// AND WHAT IT WRITES, THE PARSER READS — the same contract as everything else in this language.
	const ibQuerySelectPtr wrapped = Parse(text);
	ASSERT_NE(nullptr, wrapped);
	ASSERT_NE(nullptr, wrapped->m_from.m_subquery) << "the wrap must be a nested SOURCE";
	EXPECT_EQ(1u, wrapped->m_orderBy.size());
}

TEST(QueryComposerAuthorText, ThePlainWrapFlattensBackIntoOneSelect)
{
	// The cost argument, pinned: rule 2 of the optimizer folds a plain nested projection back into
	// its source, so a simple author query with a filter costs what it did before there was a
	// filter. Without this the wrap would be a real extra materialisation on every list.
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Code, Name FROM Catalog.Products"));
	composer.Sort(wxT("Code"));

	const ibQuerySelectPtr wrapped = Parse(composer.RenderText());
	ASSERT_NE(nullptr, wrapped);

	const ibQuerySelectPtr flat = ibQueryRewrite::Rewrite(*wrapped);
	ASSERT_NE(nullptr, flat);
	EXPECT_EQ(nullptr, flat->m_from.m_subquery) << "the nested source should have been flattened away";
	ASSERT_EQ(2u, flat->m_from.m_name.size());
	EXPECT_EQ(wxT("Products"), flat->m_from.m_name.back());
}

// ===========================================================================
//  The schema without the read
// ===========================================================================

TEST(QueryDescribeOutput, ASourcelessQueryIsDescribedByItsProjectionsAlone)
{
	const ibQuerySelectPtr select = Parse(wxT("SELECT 1 AS One, 2 AS Two"));
	ASSERT_NE(nullptr, select);

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	ibQueryLowering::DescribeOutput(*select, {}, schema);

	ASSERT_EQ(2u, schema.size());
	EXPECT_EQ(wxT("One"), schema[0].m_name);
	EXPECT_EQ(wxT("Two"), schema[1].m_name);
	// The synthetic column is HELD by the schema — it has to outlive the door that made it, because
	// nothing here reads rows and the columns are only being named.
	EXPECT_NE(nullptr, schema[0].m_col);
}

TEST(QueryDescribeOutput, AColumnWithNoTableToReadItFromIsRefusedWithTheReason)
{
	// Not "unknown attribute": the name is not unknown, there is nowhere to read it FROM. Describing
	// must give the same verdict Execute would, in the same words.
	const ibQuerySelectPtr select = Parse(wxT("SELECT Code"));
	ASSERT_NE(nullptr, select);

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	EXPECT_THROW(ibQueryLowering::DescribeOutput(*select, {}, schema), ibBackendException);
}

// ===========================================================================
//  Describing is not running — a parameter has no value yet
// ===========================================================================

namespace {

// A table in memory with these columns, untyped — a source's columns and nothing else.
ibValue TableWith(std::initializer_list<const wxChar*> names)
{
	ibValueModelTable* const table = new ibValueModelTable();
	const ibValue held(table);
	for (const wxChar* name : names)
		table->GetColumnCollection()->AddColumn(name, ibTypeDescription(), name);
	return held;
}

// A register's balance, reduced to what the describing doors touch: a moment, and a condition the
// table CONSUMES ITSELF — the argument that evaluated its parameter while being described.
class ConsumingBalance : public ibQueryableSourceDescriptor
{
public:
	ConsumingBalance()
		: m_rows(std::make_shared<ibTempTableQueryable>(TableWith({ wxT("Item"), wxT("QuantityBalance"), wxT("Warehouse") })))
		, m_scope(std::make_shared<ibTempTableQueryable>(TableWith({ wxT("Warehouse") }))) {}

	ibString GetNamespace() const override { return wxT("AccumulationRegister"); }
	ibString GetName() const override { return wxT("Stock.Balance"); }
	std::shared_ptr<const ibBackendQueryable> CreateQueryable(ibValue**, long, const std::vector<ibQueryPredicatePtr>&,
		const ibQueryReadColumns&) override { return m_rows; }
	std::shared_ptr<const ibBackendQueryable> GetConditionScope() const override { return m_scope; }
	void DescribeParameters(std::vector<ibQuerySourceParameter>& out) const override {
		ibQuerySourceParameter moment;
		moment.m_name = wxT("Period");
		out.push_back(moment);
		ibQuerySourceParameter condition;
		condition.m_name = wxT("Condition");
		condition.m_condition = true;
		condition.m_consumedBySource = true;
		out.push_back(condition);
	}

private:
	std::shared_ptr<ibTempTableQueryable> m_rows;
	std::shared_ptr<ibTempTableQueryable> m_scope;
};

class WindowSales : public ibQueryableSourceDescriptor
{
public:
	WindowSales() : m_rows(std::make_shared<ibTempTableQueryable>(TableWith({ wxT("Region"), wxT("Period"), wxT("Amount") }))) {}

	ibString GetNamespace() const override { return wxT("Document"); }
	ibString GetName() const override { return wxT("Sales"); }
	std::shared_ptr<const ibBackendQueryable> CreateQueryable(ibValue**, long, const std::vector<ibQueryPredicatePtr>&,
		const ibQueryReadColumns&) override { return m_rows; }

private:
	std::shared_ptr<ibTempTableQueryable> m_rows;
};

// An OPEN application — only an open one has a source factory to register into.
struct OpenApplication : ibMetaDataApplicationFile
{
	LoadGuard m_open{ this };
};

} // namespace

TEST(QueryDescribing, AnUnsetParameterInAConditionTheTableConsumesIsNotAMistake)
{
	// The query constructor would not open this query: "parameter '&Warehouse' is not set". The
	// parameters of a query being WRITTEN are set by the code that later runs it, never here.
	ConsumingBalance balance;   // before the application: its factory goes first, and never outlives what it holds
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&balance);
	const ibSourceMetaDataScope scope(&cfg);

	ibQueryParser parser;
	const ibQueryPackage package = parser.ParsePackage(
		wxT("SELECT B.Item AS Item, B.QuantityBalance AS Quantity ")
		wxT("FROM AccumulationRegister.Stock.Balance(&At, Warehouse = &Warehouse) AS B"));
	EXPECT_NO_THROW(ibQueryLowering::CheckNames(package, {}));

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	ASSERT_NO_THROW(ibQueryLowering::DescribeOutput(*package.SingleSelect(), {}, schema));
	ASSERT_EQ(2u, schema.size());
	EXPECT_EQ(wxT("Item"), schema[0].m_name);
	EXPECT_EQ(wxT("Quantity"), schema[1].m_name);

	// …and a NAME is still checked. The parameter is excused because it has no value yet; a column
	// the table does not have is a mistake the author can fix, and the check must still say so.
	const ibQueryPackage wrong = parser.ParsePackage(
		wxT("SELECT B.Item AS Item FROM AccumulationRegister.Stock.Balance(&At, Nowhere = &Warehouse) AS B"));
	EXPECT_THROW(ibQueryLowering::CheckNames(wrong, {}), ibBackendException);
}

// A parameter that stands as a condition by itself is a switch, and nobody has set it while the query is being written: the other
// side of it is the whole condition, and is still checked.
TEST(QueryDescribing, ASwitchNobodyHasSetLeavesTheOtherSide)
{
	ConsumingBalance balance;
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&balance);
	const ibSourceMetaDataScope scope(&cfg);
	ibQueryParser parser;
	const ibString from = wxT("SELECT B.Item AS Item FROM AccumulationRegister.Stock.Balance(&At, ");
	for (const wxChar* rest : { wxT("&Any OR Warehouse = &Warehouse) AS B"), wxT("Warehouse = &Warehouse) AS B WHERE &Any OR B.Item = &Item"),
			wxT("Warehouse = &Warehouse) AS B WHERE NOT &Any AND B.Item = &Item"), wxT("Warehouse = &Warehouse) AS B WHERE &Any") })
		EXPECT_NO_THROW(ibQueryLowering::CheckNames(parser.ParsePackage(from + rest), {})) << ibString(rest);
	for (const wxChar* rest : { wxT("Warehouse = &Warehouse) AS B WHERE &Any OR B.Nowhere = &Item"), wxT("Warehouse = &Warehouse) AS B WHERE &Any AND B.Nowhere = &Item") })
		EXPECT_THROW(ibQueryLowering::CheckNames(parser.ParsePackage(from + rest), {}), ibBackendException) << ibString(rest);
}

TEST(QueryDescribing, AConditionAskedForItsValueIsABooleanOutput)
{
	// The language reads a condition where a value stands; the run refused it in three places —
	// the selection, a CASE branch and one side of a comparison. It is a Boolean output now.
	ConsumingBalance balance;
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&balance);
	const ibSourceMetaDataScope scope(&cfg);

	ibQueryParser parser;
	const ibQueryPackage package = parser.ParsePackage(
		wxT("SELECT B.Item AS Item, B.QuantityBalance > 0 AS InStock, ")
		wxT("CASE WHEN B.Item IS NULL THEN FALSE ELSE (B.QuantityBalance > 100) END AS Plenty ")
		wxT("FROM AccumulationRegister.Stock.Balance(&At) AS B WHERE (B.QuantityBalance > 0) = TRUE"));
	EXPECT_NO_THROW(ibQueryLowering::CheckNames(package, {}));

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	ASSERT_NO_THROW(ibQueryLowering::DescribeOutput(*package.SingleSelect(), {}, schema));
	ASSERT_EQ(3u, schema.size());
	EXPECT_EQ(wxT("InStock"), schema[1].m_name);
	EXPECT_TRUE(schema[1].m_type.ContainType(ibValueTypes::TYPE_BOOLEAN)) << "a condition answers with a Boolean";
	EXPECT_TRUE(schema[2].m_type.ContainType(ibValueTypes::TYPE_BOOLEAN)) << "so does a CASE whose arms are conditions";
}

// ===========================================================================
//  A temp table's fields
// ===========================================================================

TEST(QueryConstructorModelTempFields, SelectStarIntoATempTableIsNotAnEmptyTable)
{
	// ⚠ THE DEFECT: "no projections, therefore no fields". A `SELECT * INTO Tmp` produced a temp
	// table the next statement could name and could not select a single column from.
	ibQueryParser parser;
	const ibQueryPackage package = parser.ParsePackage(
		wxT("SELECT * INTO Tmp FROM (SELECT Code, Name FROM Catalog.Products) AS src;")
		wxT("SELECT Code FROM Tmp"));
	ASSERT_EQ(2u, package.m_statements.size());
	ASSERT_TRUE(package.m_statements[1].m_select != nullptr);

	ibQueryConstructorModel model(nullptr);
	const std::vector<ibQueryConstructorField> fields =
		model.GetFields(package.m_statements[1].m_select->m_from, package, 1);

	ASSERT_EQ(2u, fields.size()) << "the temp table's columns are the making select's";
	EXPECT_EQ(wxT("Code"), fields[0].m_name);
	EXPECT_EQ(wxT("Name"), fields[1].m_name);
}

TEST(QueryConstructorModelTempFields, ATempTableIsNamedByTheEnginesOwnAnswer)
{
	// The constructor and the runtime must not call one column two things: the field list is built
	// from ibQueryOutputName, not from a second reading of the path.
	ibQueryParser parser;
	const ibQueryPackage package = parser.ParsePackage(
		wxT("SELECT src.Code AS Article INTO Tmp FROM (SELECT Code FROM Catalog.Products) AS src;")
		wxT("SELECT Article FROM Tmp"));
	ASSERT_EQ(2u, package.m_statements.size());

	ibQueryConstructorModel model(nullptr);
	const std::vector<ibQueryConstructorField> fields =
		model.GetFields(package.m_statements[1].m_select->m_from, package, 1);

	ASSERT_EQ(1u, fields.size());
	EXPECT_EQ(wxT("Article"), fields[0].m_name);
}

// ===========================================================================
//  Settings dropped by RESOLUTION
// ===========================================================================

TEST(QueryComposerPrune, ASettingWhoseFieldIsGoneIsDropped)
{
	// Taking the arbitrary query away takes its columns with it, and a filter over one of those is
	// left pointing at nothing. Same rule for a table removed, an attribute renamed, a metaobject
	// deleted — one question, asked again, instead of a cleanup per event.
	ibDataDBComposer composer;
	composer.FromSource(wxT("Catalog"), wxT("Products"));
	composer.Filter(wxT("Code"), wxT("="), ibValue(ibT("A-1")));
	composer.Filter(wxT("QueryOnlyField"), wxT("="), ibValue(ibT("x")));
	composer.Sort(wxT("QueryOnlyField"));
	composer.Sort(wxT("Code"));
	composer.TotalBy(wxT("QueryOnlyField"));

	const int dropped = composer.PruneUnresolvedSettings([](const ibString& path) {
		return path == wxT("Code");
	});

	EXPECT_EQ(3, dropped);
	// ⭐ READ THROUGH THE SETTING IN FORCE. `Filter()` and `Sort()` write the READER's section since
	// 2026-08-24 — the flat stores they used to write were a second answerer the render only reached
	// when neither section had said anything. `FilterCount` / `GetFilterAt` went with them; what
	// counts scope conditions now is `ScopeCount`, and that is a different subject.
	ASSERT_EQ(1u, composer.GetCurrentFilterDesc().m_nodes.size());
	ASSERT_EQ(1u, composer.SortCount());
	EXPECT_EQ(0u, composer.GroupCount());

	const ibFilterNodeDescription& kept = composer.GetCurrentFilterDesc().m_nodes[0];
	EXPECT_EQ(wxT("Code"), kept.m_left.m_path);
	EXPECT_EQ(wxT("A-1"), ibStoredValue(kept.m_right.m_value, nullptr).GetString()) <<"the surviving line must keep its bound value";
}

TEST(QueryComposerPrune, AWalkIsJudgedByWhatItSTARTSFrom)
{
	// The first segment is what has to exist; the rest is a reference walk, and a walk resolves
	// through the metadata of whatever the first segment turned out to be.
	ibDataDBComposer composer;
	composer.FromSource(wxT("Catalog"), wxT("Products"));
	composer.Sort(wxT("Owner.Region.Name"));

	const int dropped = composer.PruneUnresolvedSettings([](const ibString& path) {
		return path.BeforeFirst(wxT('.')) == wxT("Owner");
	});

	EXPECT_EQ(0, dropped);
	EXPECT_EQ(1u, composer.SortCount());
}

TEST(QueryComposerPrune, WithNoAnswerNothingIsDropped)
{
	// ⚠ The same promise PruneUnresolved makes: what cannot be VERIFIED is left alone. "We do not
	// know" must never delete somebody's work.
	ibDataDBComposer composer;
	composer.FromSource(wxT("Catalog"), wxT("Products"));
	composer.Filter(wxT("Anything"), wxT("="), ibValue(1));
	composer.Sort(wxT("AnythingElse"));

	EXPECT_EQ(0, composer.PruneUnresolvedSettings(nullptr));
	EXPECT_EQ(1u, composer.GetCurrentFilterDesc().m_nodes.size());
	EXPECT_EQ(1u, composer.SortCount());
}

// ===========================================================================
//  Grouping — one door, two readings
// ===========================================================================

TEST(QueryGrouping, ANonGroupingQueryOwesNothing)
{
	// The rule only exists once a query FOLDS. Asking a plain select what it still has to group by
	// must answer "nothing" — not "everything", which would be the constructor helpfully wrecking
	// an ordinary query the moment anybody looked at it.
	const ibQuerySelectPtr select = Parse(wxT("SELECT Code, Name FROM Catalog.Products AS Products"));
	ASSERT_NE(nullptr, select);
	EXPECT_TRUE(ibQueryLowering::UngroupedProjections(*select, {}).empty());
}

TEST(QueryGrouping, AnUnresolvableQueryIsNotJudged)
{
	// ⚠ The promise the whole check family makes: what cannot be VERIFIED is left alone. A host
	// reading this as "the work still to do" would otherwise add group keys to a query nobody could
	// resolve — and the constructor calls it on every add.
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT Code, SUM(Qty) FROM Catalog.NoSuchThingExists AS t"));
	ASSERT_NE(nullptr, select);
	EXPECT_TRUE(ibQueryLowering::UngroupedProjections(*select, {}).empty());
}

TEST(QueryGrouping, AWindowAggregateDoesNotTurnTheSelectIntoAGroup)
{
	WindowSales sales;
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&sales);
	const ibSourceMetaDataScope scope(&cfg);

	ibQueryParser parser;
	const ibQueryPackage package = parser.ParsePackage(
		wxT("SELECT S.Region, S.Period, SUM(S.Amount) OVER (S.Region ORDER BY S.Period) AS RunningAmount ")
		wxT("FROM Document.Sales AS S"));

	EXPECT_NO_THROW(ibQueryLowering::CheckNames(package, {}));
}

TEST(QueryGrouping, AWindowArgumentStillObeysAnOrdinaryGroupBesideIt)
{
	WindowSales sales;
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&sales);
	const ibSourceMetaDataScope scope(&cfg);

	ibQueryParser parser;
	const ibQueryPackage package = parser.ParsePackage(
		wxT("SELECT S.Region, SUM(S.Amount) AS Total, ")
		wxT("SUM(S.Amount) OVER S.Region AS RegionalAmount ")
		wxT("FROM Document.Sales AS S GROUP BY S.Region"));

	EXPECT_THROW(ibQueryLowering::CheckNames(package, {}), ibBackendException);
}

// ⭐ A COMPUTED FIELD IS GROUPED BY WHOLE: a month beside a sum lacks the month, not its date - which made a group of every day.
TEST(QueryGrouping, AComputedFieldIsMissedWhole)
{
	WindowSales sales;
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&sales);
	const ibSourceMetaDataScope scope(&cfg);
	const auto missed = [](const ibString& text) {
		ibString out;
		for (const ibQueryAstExprPtr& one : ibQueryLowering::UngroupedProjections(*ibQueryParser().Parse(text), {}))
			out << (out.IsEmpty() ? wxT("") : wxT("; ")) << ibRenderQueryExpr(*one);
		return out;
	};
	EXPECT_EQ(ibString(wxT("S.Region; S.Amount * 2")), missed(wxT("SELECT S.Region, S.Amount * 2 AS Twice, COUNT(*) AS N FROM Document.Sales AS S")));
	EXPECT_EQ(ibString(), missed(wxT("SELECT S.Amount * 2 AS Twice, COUNT(*) AS N FROM Document.Sales AS S GROUP BY S.Amount * 2")));
	EXPECT_EQ(ibString(), missed(wxT("SELECT S.Amount * 2 AS Twice, COUNT(*) AS N FROM Document.Sales AS S GROUP BY S.Amount")));
	EXPECT_EQ(ibString(wxT("S.Region")), missed(wxT("SELECT PRESENTATION(S.Region) AS Said, COUNT(*) AS N FROM Document.Sales AS S"))) << "two of one name are two groups";
}

TEST(QueryGrouping, ARunQueryIsRefusedAsTheCheckRefusesIt)
{
	// The check refused an incomplete grouping and no road that RUNS a query passed the check: a script's
	// Execute, the composer, a dynamic list and a report ran it and handed back the ungrouped column EMPTY
	// (2026-10-01). Describing the output is filled through the same door as running it, and needs no
	// database — so it answers here for every road, in the check's own sentence.
	WindowSales sales;
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&sales);
	const ibSourceMetaDataScope scope(&cfg);

	ibQueryParser parser;
	const ibQueryPackage incomplete = parser.ParsePackage(
		wxT("SELECT S.Region, S.Period, SUM(S.Amount) AS Total FROM Document.Sales AS S GROUP BY S.Region"));
	EXPECT_THROW(ibQueryLowering::CheckNames(incomplete, {}), ibBackendException);

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	ibString refusal;
	try { ibQueryLowering::DescribeOutput(*incomplete.SingleSelect(), {}, schema); }
	catch (const ibBackendException& error) { refusal = error.GetErrorDescription(); }
	EXPECT_NE(wxNOT_FOUND, refusal.Find(wxT("neither grouped nor aggregated"))) << refusal.ToStdString();
	EXPECT_NE(wxNOT_FOUND, refusal.Find(wxT("Period"))) << "the field it names is the one left out";

	// …and the complete grouping runs as before.
	const ibQueryPackage complete = parser.ParsePackage(
		wxT("SELECT S.Region, S.Period, SUM(S.Amount) AS Total FROM Document.Sales AS S GROUP BY S.Region, S.Period"));
	EXPECT_NO_THROW(ibQueryLowering::DescribeOutput(*complete.SingleSelect(), {}, schema));
}

// ===========================================================================
//  A table handed in as a parameter
// ===========================================================================

TEST(QueryParameterTable, ItIsMARKED_InTheTextAndSurvivesTheRoundTrip)
{
	// `&` already means "this came from outside" everywhere else in this language, so it means the
	// same thing on a source. Without the mark, `FROM Goods` could be a temp table the package made,
	// a bound table or a metaobject, and which one would be decided by the order the resolver
	// happens to look — a query has to read as what it is.
	const ibQuerySelectPtr select = Parse(wxT("SELECT * INTO Goods FROM &GoodsTable"));
	ASSERT_NE(nullptr, select);
	EXPECT_TRUE(select->m_from.m_parameter);
	ASSERT_EQ(1u, select->m_from.m_name.size());
	EXPECT_EQ(wxT("GoodsTable"), select->m_from.m_name[0]);

	// AND WHAT IT WRITES, THE PARSER READS — the mark has to come back on.
	const ibString text = ibRenderQuery(*select);
	EXPECT_TRUE(text.Contains(wxT("&GoodsTable"))) << text;
	const ibQuerySelectPtr again = Parse(text);
	ASSERT_NE(nullptr, again);
	EXPECT_TRUE(again->m_from.m_parameter);
}

TEST(QueryParameterTable, ItIsReadWhereverATableIs)
{
	// The ampersand says where the rows come from, and nothing else: an ordinary select reads a value table as
	// readily as a temporary table's statement does — and a bare name is the temporary table, not the parameter.
	EXPECT_NO_THROW(Parse(wxT("SELECT Article FROM &GoodsTable")));
	EXPECT_NO_THROW(Parse(wxT("SELECT * INTO Goods FROM &GoodsTable")));
	EXPECT_TRUE(Parse(wxT("SELECT G.Article FROM Catalog.Products AS P INNER JOIN &GoodsTable AS G ON G.Article = P.Ref"))
		->m_joins.front().m_source.m_parameter);
	EXPECT_FALSE(Parse(wxT("SELECT Article FROM Goods"))->m_from.m_parameter);
}

// ===========================================================================
//  Which aggregates fit a type — one door, offered and refused by the same list
// ===========================================================================

namespace {

ibTypeDescription TypeOf(ibValueTypes primitive)
{
	ibTypeDescription type;
	type.SetDefaultMetaType(primitive);
	return type;
}

bool Offers(const std::vector<ibQueryKeyword>& list, ibQueryKeyword keyword)
{
	return std::find(list.begin(), list.end(), keyword) != list.end();
}

} // namespace

TEST(QueryAggregateTypes, ANumberTakesEveryFold)
{
	const std::vector<ibQueryKeyword> allowed =
		ibQueryAggregatesFor(TypeOf(ibValueTypes::TYPE_NUMBER));
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Sum));
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Avg));
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Min));
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Max));
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Count));
}

TEST(QueryAggregateTypes, AStringIsOrderedButNotSummable)
{
	// The whole point of the rule: `SUM(Description)` is not a mistake to be caught by the database
	// in a dialect of its own — it is a choice that should never have been offered.
	const std::vector<ibQueryKeyword> allowed =
		ibQueryAggregatesFor(TypeOf(ibValueTypes::TYPE_STRING));
	EXPECT_FALSE(Offers(allowed, ibQueryKeyword::Sum));
	EXPECT_FALSE(Offers(allowed, ibQueryKeyword::Avg));
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Min));
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Max));
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Count));
}

TEST(QueryAggregateTypes, ADateIsOrderedAndNotSummable)
{
	const std::vector<ibQueryKeyword> allowed =
		ibQueryAggregatesFor(TypeOf(ibValueTypes::TYPE_DATE));
	EXPECT_FALSE(Offers(allowed, ibQueryKeyword::Sum));
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Max));
}

TEST(QueryAggregateTypes, AnUnknownTypeOffersEverything)
{
	// ⚠ Empty means UNKNOWN, never "no type" — and unknown must not narrow. Which type a row holds
	// is the row's business; refusing on "it might be a string" would be this answer inventing one,
	// and it would take away a fold the query can perfectly well do.
	const std::vector<ibQueryKeyword> allowed = ibQueryAggregatesFor(ibTypeDescription());
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Sum));
	EXPECT_TRUE(Offers(allowed, ibQueryKeyword::Count));
}

TEST(QueryAggregateTypes, OfSeveralTypesASumNeedsANumberAmongThem)
{
	// A register kept by several documents has a field of all of them: counted, ranked, never added up. It was offered SUM first, as
	// a number is, and the DBMS was the one to refuse it.
	ibTypeDescription type = TypeOf(ibValueTypes::TYPE_DATE);
	type.AppendMetaType(ibValueTypes::TYPE_STRING);
	EXPECT_FALSE(Offers(ibQueryAggregatesFor(type), ibQueryKeyword::Sum));
	EXPECT_FALSE(Offers(ibQueryAggregatesFor(type), ibQueryKeyword::Avg));
	EXPECT_TRUE(Offers(ibQueryAggregatesFor(type), ibQueryKeyword::Min));
	EXPECT_TRUE(Offers(ibQueryAggregatesFor(type), ibQueryKeyword::Max));

	type.AppendMetaType(ibValueTypes::TYPE_NUMBER);
	EXPECT_TRUE(Offers(ibQueryAggregatesFor(type), ibQueryKeyword::Sum));
	EXPECT_TRUE(Offers(ibQueryAggregatesFor(type), ibQueryKeyword::Avg));
}

TEST(QueryAggregateTypes, CountIsAlwaysThere)
{
	// A cell whose list is empty is a cell nobody can fill. Counting asks nothing of the type, so it
	// is the one answer that always exists.
	EXPECT_TRUE(Offers(ibQueryAggregatesFor(TypeOf(ibValueTypes::TYPE_BOOLEAN)),
		ibQueryKeyword::Count));
}

// ===========================================================================
//  CAST — narrowing a composite reference so it can be walked
// ===========================================================================
//
// ⚠ WHAT IT IS AND IS NOT. `CAST(Recorder AS Document.Order)` NARROWS: the value already is of that
// type, and the cast only says WHICH of a composite reference's types is meant. It is not a
// conversion — `CAST(Code AS Number)` would need an operation the door does not have, in both
// providers and every dialect, and it is refused with a message that says so.
//
// The narrowing exists for one reason: a composite reference has no single set of fields behind it,
// so the walk is refused ("not a single-target reference"). Naming the type supplies the answer, and
// from there it is an ordinary dot-walk.

TEST(QueryCast, ACastAloneRoundTrips)
{
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT CAST(Recorder AS Document.Order) FROM AccumulationRegister.Goods"));
	ASSERT_NE(nullptr, select);
	ASSERT_EQ(1u, select->m_projections.size());

	const ibQueryAstExprPtr& expr = select->m_projections[0].m_expr;
	ASSERT_NE(nullptr, expr);
	EXPECT_EQ(ibQueryAstExprKind::Cast, expr->m_kind);
	ASSERT_EQ(2u, expr->m_path.size()) << "the TARGET TYPE is the cast's own path";
	EXPECT_EQ(wxT("Document"), expr->m_path[0]);
	EXPECT_EQ(wxT("Order"),    expr->m_path[1]);
	ASSERT_NE(nullptr, expr->m_arg);
	EXPECT_EQ(ibQueryAstExprKind::Column, expr->m_arg->m_kind) << "and the field it narrows is inside";

	EXPECT_EQ(wxT("CAST(Recorder AS Document.Order)"), ibRenderQueryExpr(*expr));
}

TEST(QueryCast, AWalkAfterACastIsAColumnRootedOnIt)
{
	// ⚠ THE SHAPE, and it is deliberate: `CAST(x AS T).A.B` is a COLUMN whose path is {A, B} and
	// whose ROOT is the cast. The resolver already walks a column's path from a starting queryable;
	// the cast only says which queryable to start on — so SelectPath, ExpandDotWalkJoins and the RAM
	// join all work on it unchanged, with nothing downstream learning a new trick.
	ibQueryParser parser;
	const ibQueryAstExprPtr expr = parser.ParseExpression(wxT("CAST(Recorder AS Document.Order).Number"));
	ASSERT_NE(nullptr, expr);
	EXPECT_EQ(ibQueryAstExprKind::Column, expr->m_kind);
	ASSERT_EQ(1u, expr->m_path.size());
	EXPECT_EQ(wxT("Number"), expr->m_path[0]);
	ASSERT_NE(nullptr, expr->m_arg);
	EXPECT_EQ(ibQueryAstExprKind::Cast, expr->m_arg->m_kind);
}

TEST(QueryCast, AWalkAfterACastWritesItsRootBack)
{
	// WHAT IT WRITES, THE PARSER READS — the contract every other clause holds to. A round trip that
	// dropped the cast would leave a walk through a composite the engine then refuses.
	const ibString text = wxT("CAST(Recorder AS Document.Order).Partner.Code");
	ibQueryParser parser;
	const ibQueryAstExprPtr expr = parser.ParseExpression(text);
	ASSERT_NE(nullptr, expr);
	EXPECT_EQ(text, ibRenderQueryExpr(*expr));

	const ibQueryAstExprPtr again = parser.ParseExpression(ibRenderQueryExpr(*expr));
	ASSERT_NE(nullptr, again);
	EXPECT_EQ(text, ibRenderQueryExpr(*again));
}

TEST(QueryCast, ItReadsInsideAWholeQueryAndComesBackOut)
{
	const ibString text =
		wxT("SELECT\n\tCAST(Recorder AS Document.Order).Number AS OrderNumber\nFROM\n\tAccumulationRegister.Goods");
	const ibQuerySelectPtr select = Parse(text);
	ASSERT_NE(nullptr, select);
	const ibString written = ibRenderQuery(*select);
	EXPECT_TRUE(written.Contains(wxT("CAST(Recorder AS Document.Order).Number"))) << written;

	const ibQuerySelectPtr again = Parse(written);
	ASSERT_NE(nullptr, again);
	EXPECT_EQ(written, ibRenderQuery(*again));
}

TEST(QueryCast, ItNeedsAType)
{
	// `CAST(x)` is not a shorter cast — it is an unfinished one, and a cast with no type says
	// nothing at all.
	ibQueryParser parser;
	EXPECT_THROW(parser.ParseExpression(wxT("CAST(Recorder)")), ibQueryRefusal);
}

// ===========================================================================
//  The names things HAVE (queryRender.h) — the reads, collapsed from many copies
// ===========================================================================

TEST(QueryDimensionName, ALevelAnswersToItsOwnNameElseTheLeaf)
{
	// A totals LEVEL is an output column, so it needs a name of its own: two levels over one column
	// (Date by month, Date by day) would otherwise both answer to `Date` and the second would win.
	// This rule was written out in the grid and in the lowering before it had a home.
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT Code FROM Catalog.Products AS Products TOTALS BY Products.Parent"));
	ASSERT_NE(nullptr, select);
	ASSERT_EQ(1u, select->m_totalsBy.size());
	EXPECT_EQ(wxT("Parent"), ibQueryDimensionName(select->m_totalsBy[0]));

	const ibQuerySelectPtr named = Parse(
		wxT("SELECT Code FROM Catalog.Products AS Products TOTALS BY Products.Parent AS Folder"));
	ASSERT_NE(nullptr, named);
	ASSERT_EQ(1u, named->m_totalsBy.size());
	EXPECT_EQ(wxT("Folder"), ibQueryDimensionName(named->m_totalsBy[0]));
}

TEST(QuerySourceName, ANestedTableWithNoAliasHasNoNameOfItsOwn)
{
	// EMPTY is the honest answer — a nested table has no path to fall back on. The window adds
	// "(nested table)" for the reader; the ENGINE must not, because that string is not a name
	// anything could be written against.
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT Code FROM (SELECT Code FROM Catalog.Products) AS sub"));
	ASSERT_NE(nullptr, select);
	EXPECT_EQ(wxT("sub"), ibQuerySourceName(select->m_from));

	ibQuerySource bare;
	bare.m_subquery = select->m_from.m_subquery;
	EXPECT_TRUE(ibQuerySourceName(bare).IsEmpty());
}

// ===========================================================================
//  One walk, two readings (queryConstructorModel)
// ===========================================================================

TEST(QueryConstructorModelPaths, APathIntoANestedTableResolvesToItsProjection)
{
	// The nested table answers with its OWN projections, so a path into it resolves without any
	// metadata at all — which is what makes this testable and what makes a temp table's fields work.
	ibQueryParser parser;
	const ibQueryPackage package = parser.ParsePackage(
		wxT("SELECT src.Code AS Article FROM (SELECT Code FROM Catalog.Products) AS src"));
	ASSERT_EQ(1u, package.m_statements.size());
	ASSERT_TRUE(package.m_statements[0].m_select != nullptr);

	ibQueryConstructorModel model(nullptr);
	const ibQueryConstructorField field = model.FieldOfPath(*package.m_statements[0].m_select,
		{ wxT("src"), wxT("Code") }, package, 0);
	EXPECT_EQ(wxT("Code"), field.m_name);
}

TEST(QueryConstructorModelPaths, AnUnresolvablePathIsEmptyNotAGuess)
{
	// ⚠ The promise the whole family makes. A host reads TypeOfPath to decide what to OFFER, and an
	// invented answer there would narrow a choice the query can perfectly well make.
	ibQueryParser parser;
	const ibQueryPackage package = parser.ParsePackage(
		wxT("SELECT src.Code FROM (SELECT Code FROM Catalog.Products) AS src"));
	ASSERT_EQ(1u, package.m_statements.size());

	ibQueryConstructorModel model(nullptr);
	const ibQuerySelect& select = *package.m_statements[0].m_select;

	EXPECT_TRUE(model.FieldOfPath(select, { wxT("src"), wxT("NoSuchField") }, package, 0).m_name.IsEmpty());
	EXPECT_EQ(0u, model.ReferenceOfPath(select, { wxT("src"), wxT("NoSuchField") }, package, 0));
	EXPECT_EQ(0u, model.TypeOfPath(select, { wxT("src"), wxT("NoSuchField") }, package, 0).GetClsidCount());

	// …and walking THROUGH something that is not a reference stops rather than inventing a level.
	EXPECT_TRUE(model.FieldOfPath(select, { wxT("src"), wxT("Code"), wxT("Anything") }, package, 0)
		.m_name.IsEmpty());
}

// ===========================================================================
//  OVERALL — the level above every dimension (queryAST.h m_totalsOverall)
// ===========================================================================

TEST(QueryTotalsOverall, ItIsReadWhereItIsWrittenAndWrittenBackFirst)
{
	// `TOTALS … BY OVERALL, Dim` — the overall sits above every dimension, so it is written first,
	// and reading it back has to put it there again or the round trip moves the level.
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT Code FROM Catalog.Products AS Products ")
		wxT("TOTALS SUM(Products.Price) BY OVERALL, Products.Parent"));
	ASSERT_NE(nullptr, select);
	EXPECT_TRUE(select->m_totalsOverall);
	ASSERT_EQ(1u, select->m_totalsBy.size());   // OVERALL is NOT a dimension in the list

	const ibString written = ibRenderQuery(*select);
	EXPECT_TRUE(written.Contains(wxT("OVERALL")));

	const ibQuerySelectPtr again = Parse(written);
	ASSERT_NE(nullptr, again);
	EXPECT_TRUE(again->m_totalsOverall);
	EXPECT_EQ(1u, again->m_totalsBy.size());
	EXPECT_EQ(written, ibRenderQuery(*again));
}

TEST(QueryTotalsOverall, ItStandsAloneWithNoDimensionsAtAll)
{
	// One row over everything is a whole totals query. The comma is what says dimensions follow, so
	// without one there are none — and that must parse rather than demand a dimension nobody wants.
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT Code FROM Catalog.Products AS Products TOTALS SUM(Products.Price) BY OVERALL"));
	ASSERT_NE(nullptr, select);
	EXPECT_TRUE(select->m_totalsOverall);
	EXPECT_TRUE(select->m_totalsBy.empty());
	EXPECT_TRUE(select->m_hasTotals);

	const ibQuerySelectPtr again = Parse(ibRenderQuery(*select));
	ASSERT_NE(nullptr, again);
	EXPECT_TRUE(again->m_totalsOverall);
	EXPECT_TRUE(again->m_totalsBy.empty());
}

TEST(QueryTotalsOverall, ADimensionOnlyTotalsDoesNotAcquireOne)
{
	// The flag is a CHOICE, and the default is off: the fold has always computed the root, and a
	// query that did not ask for the row must not start returning it.
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT Code FROM Catalog.Products AS Products TOTALS BY Products.Parent"));
	ASSERT_NE(nullptr, select);
	EXPECT_FALSE(select->m_totalsOverall);
	EXPECT_FALSE(ibRenderQuery(*select).Contains(wxT("OVERALL")));
}

TEST(QueryTotalsOverall, TotalsWithNeitherADimensionNorOverallIsRefused)
{
	// The refusal was relaxed, not removed: BY has to name SOMETHING.
	ibQueryParser parser;
	EXPECT_THROW(parser.ParsePackage(
		wxT("SELECT Code FROM Catalog.Products AS Products TOTALS SUM(Products.Price) BY")),
		ibQueryRefusal);
}

// ===========================================================================
//  A condition over a folded value is a HAVING (queryRewrite)
// ===========================================================================

TEST(QueryAggregateCondition, AnAggregateWrittenInWhereBecomesHaving)
{
	// The constructor's Conditions tab offers aggregate fields beside plain ones — they are all
	// fields of the result — so a condition over SUM(x) gets written where every condition is
	// written. Left in WHERE it reached the ROW filter, which has no aggregates to filter by.
	const ibQuerySelectPtr parsed = Parse(
		wxT("SELECT Products.Parent, SUM(Products.Price) FROM Catalog.Products AS Products ")
		wxT("WHERE SUM(Products.Price) > 100 GROUP BY Products.Parent"));
	ASSERT_NE(nullptr, parsed);

	const ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*parsed);
	ASSERT_NE(nullptr, rewritten);
	EXPECT_EQ(nullptr, rewritten->m_where);      // nothing left to filter rows by
	ASSERT_NE(nullptr, rewritten->m_having);
	EXPECT_EQ(ibQueryAstExprKind::Compare, rewritten->m_having->m_kind);
}

TEST(QueryLinkWalk, ASourceALinkWalksFromIsReadOneLevelDown)
{
	// #836: a link cannot hold a walk, a select list can — so the source the walk starts on is read one level down,
	// every field of it and the walk beside them, and the link compares the walk as a field of those rows. The source
	// keeps its name; the one the link does not walk from stays as it was.
	const ibQuerySelectPtr parsed = Parse(
		wxT("SELECT T.Number FROM Document.Sale AS T ")
		wxT("LEFT JOIN Catalog.Goods AS G ON T.Item.Producer = G.Producer"));
	ASSERT_NE(nullptr, parsed);

	const ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*parsed);
	ASSERT_NE(nullptr, rewritten);
	ASSERT_NE(nullptr, rewritten->m_from.m_subquery);
	EXPECT_EQ(ibString(wxT("T")), rewritten->m_from.m_alias);
	const ibQuerySelect& rows = *rewritten->m_from.m_subquery;
	ASSERT_EQ(2u, rows.m_projections.size());
	EXPECT_TRUE(rows.m_projections[0].m_star);
	ASSERT_NE(nullptr, rows.m_projections[1].m_expr);
	EXPECT_EQ((std::vector<ibString>{ wxT("T"), wxT("Item"), wxT("Producer") }), rows.m_projections[1].m_expr->m_path);

	ASSERT_EQ(1u, rewritten->m_joins.size());
	EXPECT_EQ(nullptr, rewritten->m_joins[0].m_source.m_subquery);
	const ibQueryAstExprPtr& on = rewritten->m_joins[0].m_on;
	ASSERT_NE(nullptr, on);
	ASSERT_NE(nullptr, on->m_lhs);
	EXPECT_EQ((std::vector<ibString>{ wxT("T"), rows.m_projections[1].m_alias }), on->m_lhs->m_path);
}

TEST(QueryLinkWalk, ALinkOfFieldsLeavesItsSourcesAsTheyAre)
{
	const ibQuerySelectPtr parsed = Parse(
		wxT("SELECT T.Number FROM Document.Sale AS T LEFT JOIN Catalog.Goods AS G ON T.Item = G.Ref"));
	ASSERT_NE(nullptr, parsed);
	const ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*parsed);
	ASSERT_NE(nullptr, rewritten);
	EXPECT_EQ(nullptr, rewritten->m_from.m_subquery);
}

TEST(QueryAggregateCondition, ThePlainTermsStayInWhere)
{
	// Split per AND-TERM: a row filter and a group filter written side by side are both kept, each
	// where it belongs. Moving the whole WHERE would have thrown away the row filter.
	const ibQuerySelectPtr parsed = Parse(
		wxT("SELECT Products.Parent, SUM(Products.Price) FROM Catalog.Products AS Products ")
		wxT("WHERE Products.Code = \"A\" AND SUM(Products.Price) > 100 GROUP BY Products.Parent"));
	ASSERT_NE(nullptr, parsed);

	const ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*parsed);
	ASSERT_NE(nullptr, rewritten);
	ASSERT_NE(nullptr, rewritten->m_where);
	EXPECT_EQ(ibQueryAstExprKind::Compare, rewritten->m_where->m_kind);   // the plain one, alone
	ASSERT_NE(nullptr, rewritten->m_having);
}

TEST(QueryAggregateCondition, AnOrAcrossTheTwoMovesWholeAndIsNeverSplit)
{
	// `A = 1 OR SUM(x) > 5` is ONE term and it goes to HAVING ENTIRE. Splitting it into a row filter
	// and a group filter would change which rows survive — and leaving it in WHERE is simply not an
	// option: anything naming an aggregate can only be evaluated after the fold.
	const ibQuerySelectPtr parsed = Parse(
		wxT("SELECT Products.Parent, SUM(Products.Price) FROM Catalog.Products AS Products ")
		wxT("WHERE Products.Code = \"A\" OR SUM(Products.Price) > 100 GROUP BY Products.Parent"));
	ASSERT_NE(nullptr, parsed);

	const ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*parsed);
	ASSERT_NE(nullptr, rewritten);
	EXPECT_EQ(nullptr, rewritten->m_where);              // the only term left, so nothing filters rows
	ASSERT_NE(nullptr, rewritten->m_having);
	EXPECT_EQ(ibQueryAstExprKind::Logical, rewritten->m_having->m_kind);   // still the whole OR
}

TEST(QueryAggregateCondition, AnExistingHavingIsKeptAndJoined)
{
	// The author may have written both. One must not silently replace the other.
	const ibQuerySelectPtr parsed = Parse(
		wxT("SELECT Products.Parent, SUM(Products.Price) FROM Catalog.Products AS Products ")
		wxT("WHERE COUNT(*) > 3 GROUP BY Products.Parent HAVING SUM(Products.Price) > 100"));
	ASSERT_NE(nullptr, parsed);

	const ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*parsed);
	ASSERT_NE(nullptr, rewritten);
	ASSERT_NE(nullptr, rewritten->m_having);
	EXPECT_EQ(ibQueryAstExprKind::Logical, rewritten->m_having->m_kind);   // both, AND-folded
	EXPECT_EQ(nullptr, rewritten->m_where);
}

TEST(QueryAggregateCondition, AConditionOnAGroupKeyWrittenInHavingBecomesAWhere)
{
	// THE SAME RULE READ THE OTHER WAY. A condition runs where the value it names exists — and a
	// group key exists before the fold, so `HAVING Code = "A"` is a row filter that was written one
	// clause too high. It used to come back as "HAVING must compare an aggregate function to a
	// value", which is a complaint about the clause rather than about the query.
	//
	// Filtering on a key before the fold removes exactly the same groups: the key cannot vary inside
	// its group, so no group is ever split by it.
	const ibQuerySelectPtr parsed = Parse(
		wxT("SELECT Products.Parent, SUM(Products.Price) FROM Catalog.Products AS Products ")
		wxT("GROUP BY Products.Parent HAVING Products.Parent = &P"));
	ASSERT_NE(nullptr, parsed);

	const ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*parsed);
	ASSERT_NE(nullptr, rewritten);
	EXPECT_EQ(nullptr, rewritten->m_having);     // nothing left that has to wait for the fold
	ASSERT_NE(nullptr, rewritten->m_where);
	EXPECT_EQ(ibQueryAstExprKind::Compare, rewritten->m_where->m_kind);
}

TEST(QueryAggregateCondition, EachTermOfAMixedHavingGoesToItsOwnFloor)
{
	// Both halves of the rule at once, in one clause: the term that folds stays a group filter, the
	// one over a key moves down to the row filter. Dealt back per AND-term, exactly as WHERE is.
	const ibQuerySelectPtr parsed = Parse(
		wxT("SELECT Products.Parent, SUM(Products.Price) FROM Catalog.Products AS Products ")
		wxT("GROUP BY Products.Parent HAVING Products.Parent = &P AND SUM(Products.Price) > 100"));
	ASSERT_NE(nullptr, parsed);

	const ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*parsed);
	ASSERT_NE(nullptr, rewritten);
	ASSERT_NE(nullptr, rewritten->m_where);
	EXPECT_EQ(ibQueryAstExprKind::Compare, rewritten->m_where->m_kind);    // the key one, alone
	ASSERT_NE(nullptr, rewritten->m_having);
	EXPECT_EQ(ibQueryAstExprKind::Compare, rewritten->m_having->m_kind);   // the folded one, alone
}

TEST(QueryAggregateCondition, AnIsNullOverAKeyDoesNotFoldButOverAnAggregateItDoes)
{
	// The question is asked of the TREE, not of the node at the top of it: `ISNULL(x, 0)` reads as a
	// Case either way, and what it is made OF is what decides. This is the same fact the lowering
	// asks about a computed PROJECTION — one function, so the two can never disagree.
	const ibQuerySelectPtr overKey = Parse(
		wxT("SELECT Products.Parent, SUM(Products.Price) FROM Catalog.Products AS Products ")
		wxT("GROUP BY Products.Parent HAVING ISNULL(Products.Parent, &P) = &P"));
	ASSERT_NE(nullptr, overKey);
	const ibQuerySelectPtr keyRewritten = ibQueryRewrite::Rewrite(*overKey);
	ASSERT_NE(nullptr, keyRewritten);
	EXPECT_NE(nullptr, keyRewritten->m_where);    // a row filter — it names no fold
	EXPECT_EQ(nullptr, keyRewritten->m_having);

	const ibQuerySelectPtr overFold = Parse(
		wxT("SELECT Products.Parent, SUM(Products.Price) FROM Catalog.Products AS Products ")
		wxT("WHERE ISNULL(SUM(Products.Price), 0) > 100 GROUP BY Products.Parent"));
	ASSERT_NE(nullptr, overFold);
	const ibQuerySelectPtr foldRewritten = ibQueryRewrite::Rewrite(*overFold);
	ASSERT_NE(nullptr, foldRewritten);
	EXPECT_EQ(nullptr, foldRewritten->m_where);
	EXPECT_NE(nullptr, foldRewritten->m_having);  // it can only be judged after the fold
}

// ===========================================================================
//  Grouping completeness reads the whole expression tree, not its top
// ===========================================================================

TEST(QueryGroupingCompleteness, AFreeColumnInsideAComputedProjectionStillNeedsGrouping)
{
	// `SUM(Qty) / Price` is neither a bare column nor an aggregate: it belongs in no list the
	// constructor shows, and both collectors used to skip it whole — so the free `Price` inside it
	// was held to no rule at all. An expression is a TREE; the rule reads it as one.
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT SUM(Products.Price) / Products.Code FROM Catalog.Products AS Products"));
	ASSERT_NE(nullptr, select);

	// Resolution needs an application, so this pins the SHAPE the walk sees rather than the
	// resolved answer: one folded column and one free one, in one projection.
	ASSERT_EQ(1u, select->m_projections.size());
	EXPECT_EQ(ibQueryAstExprKind::Arith, select->m_projections[0].m_expr->m_kind);
}

TEST(QueryAggregateCondition, HavingIsItsOwnClauseAndNeedsNoGroupBy)
{
	// With no GROUP BY the WHOLE RESULT is one group — the same thing `TOTALS … BY OVERALL` says in
	// the other clause. The parser read HAVING only as a tail of GROUP BY, so this shape died as
	// "unexpected text after the query" — and the constructor produces it by itself, because a
	// condition over a folded value MOVES here from WHERE.
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT Products.Code FROM Catalog.Products AS Products ")
		wxT("HAVING SUM(Products.Price) = &Total"));
	ASSERT_NE(nullptr, select);
	EXPECT_TRUE(select->m_groupBy.empty());
	ASSERT_NE(nullptr, select->m_having);

	// …and it survives the round trip, which is what the window depends on.
	const ibString written = ibRenderQuery(*select);
	const ibQuerySelectPtr again = Parse(written);
	ASSERT_NE(nullptr, again);
	ASSERT_NE(nullptr, again->m_having);
	EXPECT_EQ(written, ibRenderQuery(*again));
}

// ===========================================================================
//  COUNT(DISTINCT x) — a property of the CALL, not of the statement
// ===========================================================================

TEST(QueryDistinctAggregate, ItIsReadAndWrittenInsideTheCall)
{
	// `COUNT(DISTINCT Board)` asks how many DIFFERENT boards, not how many rows have one. It is not
	// the statement's own DISTINCT (whole rows) — a query may want either, or both.
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT COUNT(DISTINCT Actions.Board) FROM Catalog.Actions AS Actions"));
	ASSERT_NE(nullptr, select);
	ASSERT_EQ(1u, select->m_projections.size());
	const ibQueryAstExprPtr& call = select->m_projections[0].m_expr;
	ASSERT_NE(nullptr, call);
	EXPECT_EQ(ibQueryAstExprKind::Func, call->m_kind);
	EXPECT_TRUE(call->m_distinctArg);
	EXPECT_FALSE(select->m_distinct);   // the statement's own DISTINCT is untouched

	const ibString written = ibRenderQuery(*select);
	EXPECT_TRUE(written.Contains(wxT("COUNT(DISTINCT ")));
	const ibQuerySelectPtr again = Parse(written);
	ASSERT_NE(nullptr, again);
	EXPECT_TRUE(again->m_projections[0].m_expr->m_distinctArg);
	EXPECT_EQ(written, ibRenderQuery(*again));
}

TEST(QueryDistinctAggregate, ThePlainCallStaysPlain)
{
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT COUNT(Actions.Board) FROM Catalog.Actions AS Actions"));
	ASSERT_NE(nullptr, select);
	EXPECT_FALSE(select->m_projections[0].m_expr->m_distinctArg);
	EXPECT_FALSE(ibRenderQuery(*select).Contains(wxT("DISTINCT")));
}

TEST(QueryDistinctAggregate, DistinctStarIsRefusedWithAReasonNotASyntaxError)
{
	// `COUNT(DISTINCT *)` names nothing to be distinct ABOUT. Saying so beats a parser complaining
	// about a star it would otherwise have accepted.
	ibQueryParser parser;
	EXPECT_THROW(parser.Parse(wxT("SELECT COUNT(DISTINCT *) FROM Catalog.Actions AS Actions")),
		ibQueryRefusal);
}

TEST(QueryDistinctAggregate, ItSurvivesTheOptimizerClone)
{
	// The rewrite deep-clones the tree; a flag left behind there would run a different query from
	// the one that was read.
	const ibQuerySelectPtr parsed = Parse(
		wxT("SELECT COUNT(DISTINCT Actions.Board) FROM Catalog.Actions AS Actions"));
	ASSERT_NE(nullptr, parsed);
	const ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*parsed);
	ASSERT_NE(nullptr, rewritten);
	ASSERT_EQ(1u, rewritten->m_projections.size());
	EXPECT_TRUE(rewritten->m_projections[0].m_expr->m_distinctArg);
}

TEST(QueryDistinctAggregate, ItWorksInTotalsToo)
{
	// The shape Max wrote out: TOTALS COUNT(DISTINCT Board) BY OVERALL, Author.
	const ibQuerySelectPtr select = Parse(
		wxT("SELECT Actions.Author FROM Catalog.Actions AS Actions ")
		wxT("TOTALS COUNT(DISTINCT Actions.Board) BY OVERALL, Actions.Author"));
	ASSERT_NE(nullptr, select);
	EXPECT_TRUE(select->m_totalsOverall);
	ASSERT_EQ(1u, select->m_totalsAggregates.size());
	EXPECT_TRUE(select->m_totalsAggregates[0].m_expr->m_distinctArg);

	const ibString written = ibRenderQuery(*select);
	EXPECT_EQ(written, ibRenderQuery(*Parse(written)));
}

// ===========================================================================
//  Detail records — a level of the ladder, and NOT a word of the query text
// ===========================================================================

// ⭐ "A detail record is an empty grouping" (Max). The node sits in the ladder like any other,
// but it says nothing about WHAT TO COMPUTE — so the rendered query is the same query it would be
// without it, and the request travels as an argument of the READ (ExecuteTotals(…, withDetails)).
//
// The pin that matters: a fieldless level must not write `BY` with nothing after it. That produced
// a query the parser refused, and the caller saw an empty report with no reason given.
TEST(QueryComposerDetails, ADetailLevelWritesNothingIntoTheQuery)
{
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Partner, Number, Amount FROM Document.Sales"));
	composer.Resource(wxT("SUM"), wxT("Amount"));
	composer.TotalBy(wxT("Partner"));
	// A field no heading prints — without one a record would have nothing to show (see the next pin).
	composer.Select(wxT("Number"));

	const ibString grouped = composer.RenderText();
	EXPECT_TRUE(grouped.Contains(wxT("TOTALS")));
	EXPECT_TRUE(grouped.Contains(wxT("BY Partner")));

	// The detail level joins the ladder…
	ibDataComposer::GroupNode details;
	details.m_kind = ibCompositionLevelKind::Details;
	composer.Root().m_rowGroups.push_back(details);

	// …and the query text does not change by one character.
	EXPECT_EQ(grouped, composer.RenderText());
	EXPECT_FALSE(composer.RenderText().Contains(wxT("BY ,")));

	// What DID change is what the read is asked for.
	EXPECT_TRUE(composer.WantsDetails(composer.Root()));
}

// ⭐⭐ A RECORD SHOWS WHAT IS LEFT UNDER THE HEADINGS — and an output that shows only what its headings
// print and what its figures fold has nothing left, so it reads no records (Max, 2026-09-12: *"if you
// added only the grouping columns to the selection and no others, there can be no detail records by
// definition"*). The payroll sheet read 126 thousand of them that it never printed.
TEST(QueryComposerDetails, AnOutputShowingOnlyItsGroupingsAndFiguresReadsNoRecords)
{
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Partner, Number, Amount FROM Document.Sales"));
	composer.Resource(wxT("SUM"), wxT("Amount"));
	composer.TotalBy(wxT("Partner"));

	// Nothing chosen: a report that groups reads its grouping fields alone — nothing is left.
	EXPECT_FALSE(composer.WantsDetails(composer.Root()));

	// The heading's key and the figure are what the headings already print.
	composer.Select(wxT("Partner"));
	composer.Select(wxT("Amount"));
	EXPECT_FALSE(composer.WantsDetails(composer.Root()));

	// A field no heading prints is what a record is for.
	composer.Select(wxT("Number"));
	EXPECT_TRUE(composer.WantsDetails(composer.Root()));
}

// AN OUTPUT THAT GROUPS BY NOTHING asks for nothing special while nobody has said otherwise — its
// read is a flat cursor and every row it returns is a detail row already.
//
// 🛑 BUT PUTTING A DETAIL LEVEL THERE IS SAYING OTHERWISE, and this test pinned the opposite: the
// reasoning was "there is no heading to hang them under". That reasoning is exactly what made a
// detail level under an ungrouped output do nothing at all on screen (Max, 2026-08-27) — a person
// who added the level asked for the records, and the grand total still comes back over them
// (*"we can output detail records. That is normal. And get the overall total too"*).
TEST(QueryComposerDetails, AnUngroupedOutputWantsDetailsOnlyWhenAskedTo)
{
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Partner, Amount FROM Document.Sales"));

	EXPECT_FALSE(composer.WantsDetails(composer.Root()));

	ibDataComposer::GroupNode details;
	details.m_kind = ibCompositionLevelKind::Details;
	composer.Root().m_rowGroups.push_back(details);
	EXPECT_TRUE(composer.WantsDetails(composer.Root()));
	EXPECT_FALSE(ibDataComposer::HasGroupingFields(composer.Root()));   // still nothing to fold BY
}

// ===========================================================================
//  The cross-table — one fold, two axes
// ===========================================================================

// ⭐⭐ A CROSS-TABLE IS ONE `TOTALS BY`, ROWS FIRST. Both axes fold together and the server returns
// one row per intersection, which is what a cell IS. Nothing in the text says "cross": the shape
// comes out of the ORDER the keys were written in.
TEST(QueryComposerCross, BothAxesFoldInOneTotalsRowsFirst)
{
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Partner, Warehouse, Amount FROM Document.Sales"));
	composer.Resource(wxT("SUM"), wxT("Amount"));

	ibDataComposer::GroupNode rows;
	rows.m_settings.m_group.Append(wxT("Partner"));
	composer.Root().m_rowGroups.push_back(rows);

	ibDataComposer::GroupNode columns;
	columns.m_settings.m_group.Append(wxT("Warehouse"));
	composer.Root().m_columnGroups.push_back(columns);
	// ⚠ AND THE OUTPUT SAYS WHAT IT IS. The kind is STORED, not read off the axes (Output::Kind) —
	// an empty table is a legitimate thing to have declared, so FILLING a column axis is not what
	// makes an output a table. Whoever declares one says so; here that is the test.
	composer.Root().m_kind = ibCompositionOutputKind::Table;

	const ibString text = composer.RenderText();
	EXPECT_TRUE(text.Contains(wxT("TOTALS"))) << text;
	// One BY, both keys, rows before columns — a table transposed would be the same numbers in the
	// wrong place, with nothing in the answer to say which was meant.
	EXPECT_TRUE(text.Contains(wxT("BY Partner, Warehouse"))) << text;
	EXPECT_EQ(ibCompositionOutputKind::Table, composer.Root().Kind());
}

// ⭐ A TABLE GROUPED ONLY ACROSS THE PAGE IS STILL GROUPED. The gate that decides whether TOTALS is
// written at all used to look down the page only, so this output rendered with no TOTALS — an empty
// report, with the grouping plainly on screen.
TEST(QueryComposerCross, AGroupingOnTheColumnAxisAloneStillWritesTotals)
{
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Warehouse, Amount FROM Document.Sales"));
	composer.Resource(wxT("SUM"), wxT("Amount"));

	ibDataComposer::GroupNode columns;
	columns.m_settings.m_group.Append(wxT("Warehouse"));
	composer.Root().m_columnGroups.push_back(columns);

	EXPECT_TRUE(ibDataComposer::HasGroupingFields(composer.Root()));
	const ibString text = composer.RenderText();
	EXPECT_TRUE(text.Contains(wxT("BY Warehouse"))) << text;
	EXPECT_FALSE(text.Contains(wxT("BY OVERALL"))) << text;
}

// ⭐ WHICH AXIS A HEADING READS ALONG is asked of the output info, never worked out from the depth
// by each printer in turn. A dimension's depth alone cannot tell the third row heading from the
// first column heading — the seam between them is what the composer knows and the schema does not.
TEST(QueryComposerCross, TheOutputInfoClassifiesAHeadingByItsAxis)
{
	ibCompositionOutputInfo info;
	info.m_rowLevels = 2;   // two headings down the page, everything deeper reads across

	ibQueryLowering::ibQueryOutputColumn first;
	first.m_role = ibQueryLowering::ibColumnRole::Dimension;
	first.m_level = 0;
	ibQueryLowering::ibQueryOutputColumn third;
	third.m_role = ibQueryLowering::ibColumnRole::Dimension;
	third.m_level = 2;
	ibQueryLowering::ibQueryOutputColumn measure;
	measure.m_role = ibQueryLowering::ibColumnRole::Measure;

	EXPECT_EQ(ibCompositionAxis::Rows,    info.AxisOf(first));
	EXPECT_EQ(ibCompositionAxis::Columns, info.AxisOf(third));
	// A measure belongs to no axis — it is what stands where the two meet.
	EXPECT_EQ(ibCompositionAxis::None,    info.AxisOf(measure));
}

// A LEVEL WITH NO FIELDS IS THE DETAIL RECORDS and writes no key, so it must not move the seam. It
// did in the first draft — `m_rowGroups.size()` counted it — and one row heading printed across the
// page.
TEST(QueryComposerCross, ADetailLevelDoesNotMoveTheSeamBetweenTheAxes)
{
	ibDataComposer::Output output;
	ibDataComposer::GroupNode rows;
	rows.m_settings.m_group.Append(wxT("Partner"));
	output.m_rowGroups.push_back(rows);
	ibDataComposer::GroupNode details;
	details.m_kind = ibCompositionLevelKind::Details;
	output.m_rowGroups.push_back(details);

	EXPECT_EQ(2u, output.m_rowGroups.size());
	EXPECT_EQ(1u, ibDataComposer::DimensionCount(output.m_rowGroups));
}

// ⚠ AND THE DETAIL LEVEL SURVIVES A TIDY-UP. A level that LOST its fields is dropped — it would
// fold every row it sees into one nameless heading — and the two emptinesses must not be confused:
// one is a setting that stopped resolving, the other is a setting the author wrote.
TEST(QueryComposerDetails, CollapsingEmptyLevelsKeepsTheDetailOne)
{
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Partner, Amount FROM Document.Sales"));
	composer.TotalBy(wxT("Partner"));

	ibDataComposer::GroupNode orphan;              // a grouping whose fields stopped resolving
	composer.Root().m_rowGroups.push_back(orphan);
	ibDataComposer::GroupNode details;
	details.m_kind = ibCompositionLevelKind::Details;
	composer.Root().m_rowGroups.push_back(details);
	ASSERT_EQ(3u, composer.Root().m_rowGroups.size());

	composer.CollapseEmptyLevels();

	ASSERT_EQ(2u, composer.Root().m_rowGroups.size());
	EXPECT_EQ(ibCompositionLevelKind::Grouping, composer.Root().m_rowGroups[0].m_kind);
	EXPECT_EQ(ibCompositionLevelKind::Details,  composer.Root().m_rowGroups[1].m_kind);
}

// ⭐⭐ AND THE PERIODICITY REACHES THE QUERY. A level set to periods in the settings window is
// written into the text the same way a person would type it — the composer is the reader of that
// setting, and without it the strip would be one more thing that saves and means nothing.
TEST(QueryComposerCross, ALevelsPeriodicityIsWrittenIntoTheText)
{
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Date, Amount FROM Document.Sales"));
	composer.Resource(wxT("SUM"), wxT("Amount"));

	ibDataComposer::GroupNode level;
	level.m_settings.m_group.Append(wxT("Date"));
	level.m_settings.m_group.m_lines[0].m_periods.m_unit = wxT("Month");
	composer.Root().m_rowGroups.push_back(level);

	const ibString text = composer.RenderText();
	EXPECT_TRUE(text.Contains(wxT("BY Date PERIODS(Month)"))) << text;
}

// ⚠ A BOUND LEFT OUT KEEPS ITS POSITION — `PERIODS(Month, , &To)`. Filling it in would be the writer
// answering a question the person left open.
TEST(QueryComposerCross, AnUnstatedLowerBoundKeepsItsPlace)
{
	ibDataDBComposer composer;
	composer.FromText(wxT("SELECT Date, Amount FROM Document.Sales"));
	composer.Resource(wxT("SUM"), wxT("Amount"));

	ibDataComposer::GroupNode level;
	level.m_settings.m_group.Append(wxT("Date"));
	level.m_settings.m_group.m_lines[0].m_periods.m_unit = wxT("Month");
	level.m_settings.m_group.m_lines[0].m_periods.m_to   = wxT("&To");
	composer.Root().m_rowGroups.push_back(level);

	const ibString text = composer.RenderText();
	EXPECT_TRUE(text.Contains(wxT("PERIODS(Month, , &To)"))) << text;
}

// ===========================================================================
//  A COMPOSITION OVER A PACKAGE — where the settings land (2026-08-27)
// ===========================================================================

// ⭐⭐ THE SEAM THAT WAS MISSING. Everything a composition over "data sets" needs was already
// built — the language names results (`ONTO`) and relates them (`LINK`), the lowering declares each
// to the server as `WITH`, the field list already parsed the text as a package. What had no answer
// was WHERE THE SETTINGS GO, and the composer parsed its text with the single-statement door, so a
// package authored in the constructor failed at run with a syntax error.
//
// The answer: over what the package PRODUCES. The statements that prepare stay in front; the
// composer's own select reads the selections the links relate, and carries the filter, the totals
// and the order as it always did.
TEST(QueryComposerPackage, SettingsStandOverTheLinkedSelections)
{
	ibDataDBComposer composer;
	composer.FromText(
		wxT("SELECT Item, Amount ONTO Sales FROM Document.Sales\n")
		wxT(";\n")
		wxT("SELECT Item, Qty ONTO Plan FROM Document.Plan\n")
		wxT(";\n")
		wxT("LINK Sales LEFT JOIN Plan ON Sales.Item = Plan.Item"));
	composer.Resource(wxT("SUM"), wxT("Sales.Amount"));
	composer.TotalBy(wxT("Sales.Item"));

	const ibString text = composer.RenderText();

	// The preparing statements stand in front, as statements…
	EXPECT_TRUE(text.Contains(wxT("ONTO Sales"))) << text;
	EXPECT_TRUE(text.Contains(wxT("ONTO Plan")))  << text;
	// …the composer's own select reads them, joined exactly as the link said…
	EXPECT_TRUE(text.Contains(wxT("FROM Sales")))      << text;
	EXPECT_TRUE(text.Contains(wxT("LEFT JOIN Plan")))  << text;
	// …and the settings are written over THAT.
	EXPECT_TRUE(text.Contains(wxT("TOTALS")))          << text;
	EXPECT_TRUE(text.Contains(wxT("BY Sales.Item")))   << text;

	// ⚠ THE LINK SECTION IS NOT WRITTEN TWICE. It has BECOME the FROM above; leaving it in as well
	// would relate the selections a second time.
	EXPECT_FALSE(text.Contains(wxT("LINK "))) << text;

	// AND WHAT COMES OUT IS A QUERY THE ENGINE READS — the whole point of the composer writing text.
	EXPECT_NO_THROW(ibQueryParser().ParsePackage(text)) << text;
}

// ⚠ A PACKAGE IS NEVER HANDED BACK VERBATIM, settings or no settings. The verbatim road means
// "nothing is being asked of this text" — true of one query, false of a package: whoever parses the
// text afterwards reads its last SELECT as the result, and the relations a `LINK` states are not in
// that SELECT. A smaller answer, quietly, is the one kind of wrong this composer must not be.
//
// (This note used to say "the LINK section is not a statement". It is one since 2026-09-04 — it runs
//  where it stands and answers with how many rows it removed — which changes nothing here: the
//  composer still has to stand its own select on top rather than hand the text back.)
TEST(QueryComposerPackage, ALinkedPackageIsStoodOnEvenWithNoSettings)
{
	const ibString source =
		wxT("SELECT Item ONTO Sales FROM Document.Sales\n")
		wxT(";\n")
		wxT("SELECT Item ONTO Plan FROM Document.Plan\n")
		wxT(";\n")
		wxT("LINK Sales JOIN Plan ON Sales.Item = Plan.Item");

	ibDataDBComposer composer;
	composer.FromText(source);

	const ibString text = composer.RenderText();
	EXPECT_NE(text, source)                       << text;
	EXPECT_TRUE(text.Contains(wxT("JOIN Plan")))  << text;
}

// NO LINKS, SEVERAL STATEMENTS: the LAST one produces the result. Not a new rule — it is the one
// the field list has always followed (ibQueryFieldsOfText), and now the read follows the same one.
TEST(QueryComposerPackage, WithoutLinksTheLastStatementIsWhatIsRead)
{
	ibDataDBComposer composer;
	composer.FromText(
		wxT("SELECT Item, Amount ONTO Sales FROM Document.Sales\n")
		wxT(";\n")
		wxT("SELECT Item, Amount FROM Sales WHERE Amount > 0"));
	composer.Resource(wxT("SUM"), wxT("Amount"));

	const ibString text = composer.RenderText();
	EXPECT_TRUE(text.Contains(wxT("ONTO Sales")))    << text;   // the preparing statement, in front
	EXPECT_TRUE(text.Contains(wxT("AS AuthorQuery"))) << text;  // the result, read as a nested source
	EXPECT_TRUE(text.Contains(wxT("TOTALS")))         << text;
	EXPECT_NO_THROW(ibQueryParser().ParsePackage(text)) << text;
}

// ⭐⭐ `INTO` IS PREPARATION, AND IT IS NOT A RIVAL TO `ONTO` (Max, 2026-08-27: *"INTO is not in the
// link and should not be — INTO is for the ONTO selections, they can use it there"*). A package may
// use both at once: a statement MAKES a table, a named selection READS it, and the link relates the
// named selections. So a temp table is not refused and is not renamed away — it stays a statement in
// front, and the run makes it before anything is lowered (EnsureTempTables).
TEST(QueryComposerPackage, ATemporaryTableStaysAStatementThatPrepares)
{
	ibDataDBComposer composer;
	composer.FromText(
		wxT("SELECT Item, Amount INTO Tmp FROM Document.Sales\n")
		wxT(";\n")
		wxT("SELECT Item, Amount ONTO Sales FROM Tmp\n")
		wxT(";\n")
		wxT("SELECT Item, Qty ONTO Plan FROM Document.Plan\n")
		wxT(";\n")
		wxT("LINK Sales JOIN Plan ON Sales.Item = Plan.Item"));
	composer.Resource(wxT("SUM"), wxT("Sales.Amount"));

	const ibString text = composer.RenderText();

	// ⚠ READ BACK, NOT SPELLED OUT. The renderer puts a source on a line of its own — `FROM\n\tTmp`
	// — so `Contains("FROM Tmp")` pinned the LAYOUT and broke on it, while the behaviour it was
	// written for never changed (CI, 2026-08-28). What this test is about is which statement reads
	// what, and that is a question the parser answers.
	const ibQueryPackage back = ibQueryParser().ParsePackage(text);
	ASSERT_EQ(back.m_statements.size(), 4u);   // three of the author's, plus the composer's own

	// The preparing statement is there and still makes its table…
	ASSERT_TRUE(back.m_statements[0].m_select != nullptr);
	EXPECT_EQ(back.m_statements[0].m_select->m_intoTemp, wxT("Tmp"));
	// …the selection that uses it reads it by name…
	ASSERT_TRUE(back.m_statements[1].m_select != nullptr);
	ASSERT_FALSE(back.m_statements[1].m_select->m_from.m_name.empty());
	EXPECT_EQ(back.m_statements[1].m_select->m_from.m_name.back(), wxT("Tmp"));

	// …and what the composition stands on is the LINKED SELECTIONS, not the table: the last
	// statement is the composer's own, it reads Sales, joins Plan, and carries the totals.
	const ibQuerySelectPtr composed = back.m_statements.back().m_select;
	ASSERT_TRUE(composed != nullptr);
	ASSERT_FALSE(composed->m_from.m_name.empty());
	EXPECT_EQ(composed->m_from.m_name.back(), wxT("Sales"));
	ASSERT_EQ(composed->m_joins.size(), 1u);
	EXPECT_EQ(composed->m_joins[0].m_source.m_name.back(), wxT("Plan"));
	EXPECT_TRUE(composed->m_hasTotals) << text;
}

// …AND A STATEMENT THAT IS NEITHER is still refused: it makes nothing and nothing can read it, so a
// package quietly carrying one answers with a whole selection missing.
TEST(QueryComposerPackage, AnUnnamedSelectionAmongSeveralIsRefused)
{
	ibDataDBComposer composer;
	composer.FromText(
		wxT("SELECT Item FROM Document.Sales\n")
		wxT(";\n")
		wxT("SELECT Item ONTO Plan FROM Document.Plan\n")
		wxT(";\n")
		wxT("LINK Plan JOIN Plan ON Plan.Item = Plan.Item"));

	EXPECT_THROW(composer.RenderText(), ibBackendException);
}

// ===========================================================================
//  A resource written as an expression, over a query of several branches
// ===========================================================================

namespace {

// A document's rows in memory: the columns, typed, and the rows as (column name, value).
class RowsInMemory : public ibQueryableSourceDescriptor
{
public:
	RowsInMemory(const ibString& name, std::initializer_list<std::pair<ibString, ibValueTypes>> columns,
	             std::initializer_list<std::vector<ibValue>> rows)
		: m_name(name), m_rows(std::make_shared<ibTempTableQueryable>(Fill(columns, rows))) {}

	ibString GetNamespace() const override { return ibT("Document"); }
	ibString GetName() const override { return m_name; }
	std::shared_ptr<const ibBackendQueryable> CreateQueryable(ibValue**, long, const std::vector<ibQueryPredicatePtr>&,
		const ibQueryReadColumns&) override { return m_rows; }

private:
	static ibValue Fill(std::initializer_list<std::pair<ibString, ibValueTypes>> columns,
	                    std::initializer_list<std::vector<ibValue>> rows)
	{
		ibValueModelTable* const table = new ibValueModelTable();
		const ibValue held(table);
		std::vector<ibModelId> ids;
		for (const auto& column : columns) {
			ibTypeDescription type;
			type.SetDefaultMetaType(column.second);
			ids.push_back(table->GetColumnCollection()->AddColumn(column.first, type, column.first)->GetColumnId());
		}
		for (const std::vector<ibValue>& row : rows) {
			std::vector<std::pair<ibModelId, ibValue>> values;
			for (size_t at = 0; at < row.size(); ++at)
				values.emplace_back(ids[at], row[at]);
			table->AppendRow(values);
		}
		return held;
	}

	ibString                              m_name;
	std::shared_ptr<ibTempTableQueryable> m_rows;
};

} // namespace

// A resource with no function is its expression, and the totals fold over the author's query read one level down. The
// expression inside the call was carried into that query whole, as a field of its own (`q_carried0`), and the figure
// then folded a field the row it stands on does not have: `TOTALS aggregates "q_carried0", which the selection does
// not carry` (issue #486, met over a query of several branches). The expression is now worked out one level up, over
// the outputs it names, and the figure folds its value.
TEST(QueryComposerTotals, AResourceWrittenAsAnExpressionFoldsOverAUnion)
{
	RowsInMemory invoices(ibT("Invoice"),
		{ { ibT("Counterparty"), ibValueTypes::TYPE_STRING }, { ibT("TotalWithVAT"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("North"))), ibValue(100) }, { ibValue(ibString(ibT("South"))), ibValue(50) } });
	RowsInMemory payments(ibT("IncomingPayment"),
		{ { ibT("Counterparty"), ibValueTypes::TYPE_STRING }, { ibT("Amount"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("North"))), ibValue(30) } });
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&invoices);
	cfg.RegisterSource(&payments);
	const ibSourceMetaDataScope scope(&cfg);

	ibDataDBComposer composer;
	composer.SetMetaData(&cfg);   // the application a report's composer reads its sources from
	composer.FromText(
		ibT("SELECT Invoice.Counterparty AS Counterparty, Invoice.TotalWithVAT AS Charged, 0 AS Paid ")
		ibT("FROM Document.Invoice AS Invoice ")
		ibT("UNION ALL ")
		ibT("SELECT Payment.Counterparty, 0, Payment.Amount FROM Document.IncomingPayment AS Payment"));
	composer.Resource(ibT("SUM"), ibT("Charged"));
	composer.Resource(ibT("SUM"), ibT("Paid"));
	ibResourceDescription balance;
	balance.m_path  = ibT("SUM(Charged - Paid)");   // no function: the path is the expression
	balance.m_alias = ibT("Balance");
	composer.Resource(balance);
	composer.TotalBy(ibT("Counterparty"));
	composer.Select(ibT("Charged")).Select(ibT("Paid")).Select(ibT("Balance"));   // a figure is folded when it is shown

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	bool hasTotals = false;
	ibDataQueryResult rows = ibMakeEmptyQueryResult(nullptr);
	ASSERT_NO_THROW(rows = composer.Execute(schema, hasTotals)) << composer.RenderText();
	EXPECT_TRUE(hasTotals);

	// Read as the report reads it: through the column the schema hands back for the figure.
	const auto figure = std::find_if(schema.begin(), schema.end(),
		[](const ibQueryLowering::ibQueryOutputColumn& oc) { return oc.m_name == ibT("Balance"); });
	ASSERT_NE(schema.end(), figure);
	const ibSelector totals = rows.Select(ibSelectKind::ibSelectKind_ByGroups);
	const ibValue balanceTotal = figure->m_byAlias ? totals.GetTotalColumn(figure->m_alias) : totals.GetTotal(figure->m_col);
	EXPECT_EQ(0, balanceTotal.GetNumber().Compare(ibNumber(120))) << "150 charged, 30 paid";
}

namespace {

// What one output was handed: its columns, how they hang, what each is titled and reads, the key of every heading it
// opened, and the values of every heading and record by their columns' names.
class KeptOutput : public ibCompositionDriver
{
public:
	void OnOutputBegin(const ibCompositionOutputInfo& info) override {
		m_schema = info.m_schema;
		m_tree   = info.m_columnTree;
		m_titles = info.m_titles;
		m_paths  = info.m_paths;
	}
	void OnGroupBegin(const ibCompositionLine& /*line*/, const std::vector<ibValue>& values) override {
		for (size_t at = 0; at < m_schema.size() && at < values.size(); ++at)
			if (m_schema[at].m_role == ibQueryLowering::ibColumnRole::Dimension && !values[at].GetString().IsEmpty())
				m_keys.insert(values[at].GetString().ToStdString());
		m_headings.push_back(Named(values));
	}
	void OnRow(const ibCompositionLine& /*line*/, const std::vector<ibValue>& values) override { m_records.push_back(Named(values)); }

	size_t Keys() const {
		return static_cast<size_t>(std::count_if(m_schema.begin(), m_schema.end(), [](const ibQueryLowering::ibQueryOutputColumn& column) {
			return column.m_role == ibQueryLowering::ibColumnRole::Dimension;
		}));
	}

	// The title and the path of each figure column, in their order.
	std::vector<std::pair<ibString, ibString>> Figures() const {
		std::vector<std::pair<ibString, ibString>> figures;
		for (size_t at = 0; at < m_schema.size(); ++at)
			if (m_schema[at].m_role == ibQueryLowering::ibColumnRole::Measure)
				figures.emplace_back(at < m_titles.size() ? m_titles[at] : ibString(), at < m_paths.size() ? m_paths[at] : ibString());
		return figures;
	}

	std::vector<ibQueryLowering::ibQueryOutputColumn> m_schema;
	std::vector<ibCompositionColumnNode>              m_tree;
	std::vector<ibString>                             m_titles;
	std::vector<ibString>                             m_paths;
	std::set<std::string>                             m_keys;
	std::vector<std::map<ibString, ibValue>>          m_headings;
	std::vector<std::map<ibString, ibValue>>          m_records;

private:
	std::map<ibString, ibValue> Named(const std::vector<ibValue>& values) const {
		std::map<ibString, ibValue> named;
		for (size_t at = 0; at < m_schema.size() && at < values.size(); ++at)
			named[m_schema[at].m_name] = values[at];
		return named;
	}
};

} // namespace

// Two outputs of one read, each grouped by a field the selection does not carry. Such a field is read one level down
// under a name nobody wrote (`q_carried0`), so a branch looking for its key BY NAME found none: every table of the
// report lost its heading column and the caption of its total (a report given a second output, 2026-11-15). A branch
// takes its keys by their place in the read — its own, and not its neighbour's.
TEST(QueryComposerBranches, EachOutputKeepsItsOwnKeyWhenTheSelectionDoesNotCarryIt)
{
	RowsInMemory sales(ibT("Sale"),
		{ { ibT("Partner"), ibValueTypes::TYPE_STRING }, { ibT("Warehouse"), ibValueTypes::TYPE_STRING }, { ibT("Amount"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("North"))), ibValue(ibString(ibT("Main"))), ibValue(100) },
		  { ibValue(ibString(ibT("South"))), ibValue(ibString(ibT("Spare"))), ibValue(30) } });
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&sales);
	const ibSourceMetaDataScope scope(&cfg);

	ibDataDBComposer composer;
	composer.SetMetaData(&cfg);
	composer.FromText(ibT("SELECT Sale.Partner AS Partner, Sale.Warehouse AS Warehouse, Sale.Amount AS Amount FROM Document.Sale AS Sale"));
	composer.Resource(ibT("SUM"), ibT("Amount"));
	composer.Select(ibT("Amount"));   // the figure alone: neither key is selected

	ibVariantDescription zeroth;
	zeroth.m_name = ibT("Main");
	for (const ibString& field : { ibString(ibT("Partner")), ibString(ibT("Warehouse")) }) {
		ibOutputDescription output;
		ibLevelDescription level;
		level.m_kind = ibCompositionLevelKind::Grouping;
		level.m_settings.m_group.Append(field);
		output.m_rowGroups.push_back(level);
		zeroth.m_settings.m_structure.push_back(output);
	}
	composer.LoadVariants({ zeroth });
	composer.ApplyAvailableStructure();
	ASSERT_EQ(2u, composer.Outputs().size());

	KeptOutput byPartner, byWarehouse;
	composer.Outputs()[0].m_driver = &byPartner;
	composer.Outputs()[1].m_driver = &byWarehouse;
	ASSERT_NO_THROW(EXPECT_TRUE(composer.Run()));

	EXPECT_EQ(1u, byPartner.Keys()) << "the first table's heading column";
	EXPECT_EQ((std::set<std::string>{ "North", "South" }), byPartner.m_keys);
	EXPECT_EQ(1u, byWarehouse.Keys()) << "the second table's — its own, not the first one's";
	EXPECT_EQ((std::set<std::string>{ "Main", "Spare" }), byWarehouse.m_keys);
}

// A QUESTION WITH TOTALS OF ITS OWN AND NO LADDER — compose_run `query` — answers with the author's tree: a heading per
// key it folds by, and its records whole under them. Read as a ladder of no levels, the headings went to the
// cross-table road and the records were stepped over: the grand total alone (2026-12-04).
TEST(QueryComposerBranches, AQuestionWithTotalsOfItsOwnAnswersWithItsTree)
{
	RowsInMemory sales(ibT("Sale"),
		{ { ibT("Partner"), ibValueTypes::TYPE_STRING }, { ibT("Amount"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("North"))), ibValue(100) },
		  { ibValue(ibString(ibT("North"))), ibValue(20) },
		  { ibValue(ibString(ibT("South"))), ibValue(30) } });
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&sales);
	const ibSourceMetaDataScope scope(&cfg);

	ibDataDBComposer composer;
	composer.SetMetaData(&cfg);
	composer.FromText(ibT("SELECT Sale.Partner AS Partner, Sale.Amount AS Amount FROM Document.Sale AS Sale "
		"TOTALS SUM(Amount) BY Partner"));
	ASSERT_EQ(1u, composer.Outputs().size()) << "the one output a composition is born with";

	KeptOutput kept;
	composer.Outputs()[0].m_driver = &kept;
	ASSERT_NO_THROW(EXPECT_TRUE(composer.Run()));

	EXPECT_EQ((std::set<std::string>{ "North", "South" }), kept.m_keys) << "a heading per key the question folds by";
	ASSERT_EQ(3u, kept.m_records.size()) << "and its records under them";
	int amount = 0;
	for (const std::map<ibString, ibValue>& record : kept.m_records)
		amount += record.at(ibT("Amount")).GetInteger();
	EXPECT_EQ(150, amount) << "each record whole";
}

// A GROUP OF THE SELECTED FIELDS HEADS ITS COLUMNS IN THE READER'S LANGUAGE, as a column's title is read
// (docs/private/selected-field-groups.md §5.6): the tree a driver is handed holds the text, never the form it is stored
// in. Both languages say the same word here, so the answer is that word whatever language the machine reads in.
TEST(QueryComposerBranches, AGroupsTitleReachesTheDriverInTheReadersLanguage)
{
	RowsInMemory sales(ibT("Sale"),
		{ { ibT("Partner"), ibValueTypes::TYPE_STRING }, { ibT("Amount"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("North"))), ibValue(100) } });
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&sales);
	const ibSourceMetaDataScope scope(&cfg);

	ibDataDBComposer composer;
	composer.SetMetaData(&cfg);
	composer.FromText(ibT("SELECT Sale.Partner AS Partner, Sale.Amount AS Amount FROM Document.Sale AS Sale"));
	ibSelectedFieldDescription group =
		ibSelectedFieldDescription::Group(ibT("en = 'Sale'; uk = 'Sale';"), ibColumnGroupHorizontal);
	group.m_children = { ibSelectedFieldDescription::Field(ibT("Partner")), ibSelectedFieldDescription::Field(ibT("Amount")) };
	composer.Outputs().front().m_selected = { group };

	KeptOutput kept;
	composer.Outputs().front().m_driver = &kept;
	ASSERT_NO_THROW(EXPECT_TRUE(composer.Run()));

	ASSERT_EQ(1u, kept.m_tree.size());
	ASSERT_TRUE(kept.m_tree[0].IsGroup());
	EXPECT_EQ(ibString(ibT("Sale")), kept.m_tree[0].m_title);
	EXPECT_EQ(2u, kept.m_tree[0].m_children.size());
}

namespace {

// The headings an output was handed, in the order it was handed them: each one's rung and its key.
class RungsKept : public ibCompositionDriver
{
public:
	void OnOutputBegin(const ibCompositionOutputInfo& info) override { m_schema = info.m_schema; }
	void OnGroupBegin(const ibCompositionLine& line, const std::vector<ibValue>& values) override { Keep(line, values); }
	void OnRow(const ibCompositionLine& /*line*/, const std::vector<ibValue>& /*values*/) override {}
	void OnColumn(const ibCompositionLine& line, const std::vector<ibValue>& values) override { Keep(line, values); }

	std::vector<ibQueryLowering::ibQueryOutputColumn> m_schema;
	std::vector<std::pair<int, std::string>>          m_headings;

private:
	void Keep(const ibCompositionLine& line, const std::vector<ibValue>& values) {
		for (size_t at = 0; at < m_schema.size() && at < values.size(); ++at)
			if (m_schema[at].m_role == ibQueryLowering::ibColumnRole::Dimension && m_schema[at].m_level + 1 == line.m_level)
				m_headings.emplace_back(line.m_level, values[at].GetString().ToStdString());
	}
};

} // namespace

// ⭐ EACH AXIS OF A CROSS-TABLE STANDS IN ITS OWN ORDER (Max, 2026-12-17: "by the value of the group"). A heading holds its
// cells first and its sub-headings after, and one order over both arranged the second by the first's key: the columns
// came in the order the rows first met them - here Spare, the only warehouse of the first partner - and a row level
// sorted descending put the root's cells behind its headings, a missing key sorting last.
TEST(QueryComposerCross, EachAxisStandsInItsOwnOrder)
{
	RowsInMemory sales(ibT("Sale"),
		{ { ibT("Partner"), ibValueTypes::TYPE_STRING }, { ibT("Warehouse"), ibValueTypes::TYPE_STRING }, { ibT("Amount"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("North"))), ibValue(ibString(ibT("Spare"))), ibValue(100) },
		  { ibValue(ibString(ibT("South"))), ibValue(ibString(ibT("Main"))), ibValue(30) } });
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&sales);
	const ibSourceMetaDataScope scope(&cfg);

	ibDataDBComposer composer;
	composer.SetMetaData(&cfg);
	composer.FromText(ibT("SELECT Sale.Partner AS Partner, Sale.Warehouse AS Warehouse, Sale.Amount AS Amount FROM Document.Sale AS Sale"));
	composer.Resource(ibT("SUM"), ibT("Amount"));

	ibDataComposer::GroupNode rows;
	rows.m_settings.m_group.Append(ibT("Partner"));
	rows.m_settings.m_sort.m_lines.push_back({ ibT("Partner"), /*ascending*/ false });
	composer.Root().m_rowGroups.push_back(rows);
	ibDataComposer::GroupNode columns;   // states no order: it stands in the order of its key
	columns.m_settings.m_group.Append(ibT("Warehouse"));
	composer.Root().m_columnGroups.push_back(columns);
	composer.Root().m_kind = ibCompositionOutputKind::Table;

	RungsKept kept;
	composer.Root().m_driver = &kept;
	ASSERT_NO_THROW(EXPECT_TRUE(composer.Run()));

	// The root's cells first - they settle the axis - by the warehouse; then each partner, descending, with its own.
	const std::vector<std::pair<int, std::string>> expected{
		{ 2, "Main" }, { 2, "Spare" },
		{ 1, "South" }, { 2, "Main" },
		{ 1, "North" }, { 2, "Spare" } };
	EXPECT_EQ(expected, kept.m_headings);
}

// ⭐ A ROW'S CELLS ARE CUT WITH THE ROW. An answer keeps the first rows of a cross-table (compose_run), and the axis
// holds every row's cells one after another: cut by its own count, it lost the cells of rows it kept (2026-12-17). The
// cells under the first rows are those that came before the next row did.
TEST(QueryComposerCross, ARowsCellsAreCutWithTheRow)
{
	RowsInMemory sales(ibT("Sale"),
		{ { ibT("Partner"), ibValueTypes::TYPE_STRING }, { ibT("Warehouse"), ibValueTypes::TYPE_STRING }, { ibT("Amount"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("North"))), ibValue(ibString(ibT("Spare"))), ibValue(100) },
		  { ibValue(ibString(ibT("South"))), ibValue(ibString(ibT("Main"))), ibValue(30) } });
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&sales);
	const ibSourceMetaDataScope scope(&cfg);

	ibDataDBComposer composer;
	composer.SetMetaData(&cfg);
	composer.FromText(ibT("SELECT Sale.Partner AS Partner, Sale.Warehouse AS Warehouse, Sale.Amount AS Amount FROM Document.Sale AS Sale"));
	composer.Resource(ibT("SUM"), ibT("Amount"));

	ibDataComposer::GroupNode rows;
	rows.m_settings.m_group.Append(ibT("Partner"));
	composer.Root().m_rowGroups.push_back(rows);
	ibDataComposer::GroupNode columns;
	columns.m_settings.m_group.Append(ibT("Warehouse"));
	composer.Root().m_columnGroups.push_back(columns);
	composer.Root().m_kind = ibCompositionOutputKind::Table;

	ibCrossComposeDriver cross;
	composer.Root().m_driver = &cross;
	ASSERT_NO_THROW(EXPECT_TRUE(composer.Run()));

	const auto holds = [](const std::vector<ibValue>& values, const wxChar* text) {
		return std::any_of(values.begin(), values.end(), [&](const ibValue& v) { return v.GetString() == ibString(text); });
	};
	const auto under = [&](const ibComposedNode& cell, const wxChar* text) {
		return std::any_of(cell.m_path.begin(), cell.m_path.end(), [&](const std::vector<ibValue>& open) { return holds(open, text); });
	};
	const auto north = std::find_if(cross.Rows().begin(), cross.Rows().end(),
		[&](const ibComposedNode& row) { return row.m_isHeading && holds(row.m_values, wxT("North")); });
	ASSERT_NE(cross.Rows().end(), north);
	const std::size_t beforeNorth = static_cast<std::size_t>(north - cross.Rows().begin());

	// North's own cells came after its heading and before the next one - whichever partner the rows put after it.
	const auto afterNorth = std::find_if(north + 1, cross.Rows().end(), [](const ibComposedNode& row) { return row.m_isHeading; });
	const std::size_t kept = cross.AxisUnder(beforeNorth);
	const std::size_t through = cross.AxisUnder(static_cast<std::size_t>(afterNorth - cross.Rows().begin()));
	ASSERT_LT(kept, through) << "North's cells were kept with the rows before it";
	ASSERT_GT(kept, 0u) << "the cells of the rows kept were cut";
	for (std::size_t i = 0; i < cross.Axis().size(); ++i)
		EXPECT_EQ(i >= kept && i < through, under(cross.Axis()[i], wxT("North"))) << "cell " << i;
	EXPECT_EQ(cross.Axis().size(), cross.AxisUnder(cross.Rows().size()));
}

// A GROUP OF FIGURES STANDS AMONG THE FIGURES, WHERE IT WAS PUT (docs/private/selected-field-groups.md §5.4). The figures
// stand last, and a group holding only figures used to count as "what the row is" and go in front of them all: a trial
// balance with its closing balances grouped after the opening ones printed the group first (2026-11-23, both clients).
TEST(QueryComposerBranches, AGroupOfFiguresStandsWhereItWasPutAmongTheFigures)
{
	RowsInMemory sales(ibT("Sale"),
		{ { ibT("Partner"), ibValueTypes::TYPE_STRING }, { ibT("Opening"), ibValueTypes::TYPE_NUMBER }, { ibT("Closing"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("North"))), ibValue(100), ibValue(70) } });
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&sales);
	const ibSourceMetaDataScope scope(&cfg);

	ibDataDBComposer composer;
	composer.SetMetaData(&cfg);
	composer.FromText(ibT("SELECT Sale.Partner AS Partner, Sale.Opening AS Opening, Sale.Closing AS Closing FROM Document.Sale AS Sale"));
	composer.Resource(ibT("SUM"), ibT("Opening"));
	composer.Resource(ibT("SUM"), ibT("Closing"));

	// Grouped by the partner, so the two are the report's figures.
	ibVariantDescription zeroth;
	zeroth.m_name = ibT("Main");
	ibOutputDescription output;
	ibLevelDescription level;
	level.m_kind = ibCompositionLevelKind::Grouping;
	level.m_settings.m_group.Append(ibT("Partner"));
	output.m_rowGroups.push_back(level);
	zeroth.m_settings.m_structure.push_back(output);
	composer.LoadVariants({ zeroth });
	composer.ApplyAvailableStructure();
	ASSERT_EQ(1u, composer.Outputs().size());

	ibSelectedFieldDescription closing = ibSelectedFieldDescription::Group(ibT("Closing"), ibColumnGroupHorizontal);
	closing.m_children = { ibSelectedFieldDescription::Field(ibT("Closing")) };
	composer.Outputs().front().m_selected = { ibSelectedFieldDescription::Field(ibT("Opening")), closing };

	KeptOutput kept;
	composer.Outputs().front().m_driver = &kept;
	ASSERT_NO_THROW(EXPECT_TRUE(composer.Run()));

	ASSERT_EQ(2u, kept.m_tree.size());
	ASSERT_FALSE(kept.m_tree[0].IsGroup()) << "the figure chosen first stands first";
	EXPECT_EQ(ibQueryLowering::ibColumnRole::Measure, kept.m_schema[kept.m_tree[0].m_column].m_role);
	EXPECT_TRUE(kept.m_tree[1].IsGroup()) << "the group of figures after it, where it was put";
}

// THE K-TH FIGURE COLUMN IS THE K-TH RESOURCE FOLDED, not the k-th declared (#732). A resource nobody selected, declared
// first, put every figure after it out of step: the stock left came out headed "Cost", and its path - which a drill-down
// groups and filters by - was Cost's.
TEST(QueryComposerBranches, AFigureIsTitledByTheResourceThatFoldsIt)
{
	RowsInMemory stock(ibT("Stock"),
		{ { ibT("Warehouse"), ibValueTypes::TYPE_STRING }, { ibT("Remaining"), ibValueTypes::TYPE_NUMBER }, { ibT("Cost"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("Main"))), ibValue(5), ibValue(100) } });
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&stock);
	const ibSourceMetaDataScope scope(&cfg);

	ibDataDBComposer composer;
	composer.SetMetaData(&cfg);
	composer.FromText(ibT("SELECT Stock.Warehouse AS Warehouse, Stock.Remaining AS Remaining, Stock.Cost AS Cost FROM Document.Stock AS Stock"));
	composer.Resource(ibT("SUM"), ibT("Cost"));        // declared first, and nobody selects it
	composer.Resource(ibT("SUM"), ibT("Remaining"));
	composer.TotalBy(ibT("Warehouse"));
	composer.Select(ibT("Warehouse")).Select(ibT("Remaining"));

	KeptOutput kept;
	composer.Outputs().front().m_driver = &kept;
	ASSERT_NO_THROW(EXPECT_TRUE(composer.Run())) << composer.RenderText();

	const std::vector<std::pair<ibString, ibString>> figures = kept.Figures();
	ASSERT_EQ(1u, figures.size());
	EXPECT_EQ(ibString(ibT("Remaining")), figures.front().first) << "its title";
	EXPECT_EQ(ibString(ibT("Remaining")), figures.front().second) << "its path";
}

// …AND A NAMED FIGURE IS HEADED BY THE TITLE A PERSON GAVE IT (#737): `MAX(Ms) AS Longest` beside `SUM(Ms)` came out
// under its argument's heading - two figures under one word, the title set on Longest unused. Left untitled, a named
// figure is headed by its argument still.
TEST(QueryComposerBranches, ANamedFigureIsHeadedByTheTitleAPersonGaveIt)
{
	RowsInMemory runs(ibT("Run"),
		{ { ibT("Step"), ibValueTypes::TYPE_STRING }, { ibT("Ms"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("Load"))), ibValue(40) }, { ibValue(ibString(ibT("Load"))), ibValue(60) } });
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&runs);
	const ibSourceMetaDataScope scope(&cfg);

	ibDataDBComposer composer;
	composer.SetMetaData(&cfg);
	composer.FromText(ibT("SELECT Run.Step AS Step, Run.Ms AS Ms FROM Document.Run AS Run"));
	composer.Resource(ibT("SUM"), ibT("Ms"));
	ibResourceDescription longest;
	longest.m_func  = ibT("MAX");
	longest.m_path  = ibT("Ms");
	longest.m_alias = ibT("Longest");
	composer.Resource(longest);
	ibResourceDescription shortest = longest;
	shortest.m_func  = ibT("MIN");
	shortest.m_alias = ibT("Shortest");
	composer.Resource(shortest);
	composer.TotalBy(ibT("Step"));
	composer.Select(ibT("Step")).Select(ibT("Ms")).Select(ibT("Longest")).Select(ibT("Shortest"));
	ibFieldDescription* said = ibFieldEntryForPath(composer.Selects(), ibT("Longest"));   // report_field's door
	ASSERT_NE(nullptr, said);
	said->SayTitle(ibT("Longest run"));

	KeptOutput kept;
	composer.Outputs().front().m_driver = &kept;
	ASSERT_NO_THROW(EXPECT_TRUE(composer.Run())) << composer.RenderText();

	std::vector<ibString> titles;
	for (const std::pair<ibString, ibString>& figure : kept.Figures())
		titles.push_back(figure.first);
	EXPECT_EQ((std::vector<ibString>{ ibT("Ms"), ibT("Longest run"), ibT("Ms") }), titles);
}

// A FIGURE NAMED LIKE A FIELD THE QUERY PUBLISHES IS ONE FIELD SHOWN TWO WAYS (#737): a heading carries the figure, worked
// out over its rows, and a record keeps the query's own value. Read as the figure's columns alone, the field was gone from
// the rows - "expected a column", or the field divided in place of the folds.
TEST(QueryComposerBranches, AFigureNamedLikeAFieldHeadsWithTheFigureAndLeavesTheFieldToTheRecords)
{
	RowsInMemory runs(ibT("Run"),
		{ { ibT("Step"), ibValueTypes::TYPE_STRING }, { ibT("Ms"), ibValueTypes::TYPE_NUMBER },
		  { ibT("Lines"), ibValueTypes::TYPE_NUMBER }, { ibT("PerLine"), ibValueTypes::TYPE_NUMBER } },
		{ { ibValue(ibString(ibT("Load"))), ibValue(100), ibValue(4), ibValue(25) },
		  { ibValue(ibString(ibT("Load"))), ibValue(50), ibValue(1), ibValue(50) },
		  { ibValue(ibString(ibT("Idle"))), ibValue(0), ibValue(0), ibValue(0) } });
	OpenApplication cfg;
	ASSERT_NE(nullptr, cfg.GetSourceFactory());
	cfg.RegisterSource(&runs);
	const ibSourceMetaDataScope scope(&cfg);

	ibDataDBComposer composer;
	composer.SetMetaData(&cfg);
	composer.FromText(ibT("SELECT Run.Step AS Step, Run.Ms AS Ms, Run.Lines AS Lines, Run.PerLine AS PerLine FROM Document.Run AS Run"));
	ibResourceDescription perLine;
	perLine.m_path  = ibT("CASE WHEN SUM(Lines) = 0 THEN 0 ELSE SUM(Ms) / SUM(Lines) END");   // no function: the expression
	perLine.m_alias = ibT("PerLine");
	composer.Resource(perLine);
	composer.TotalBy(ibT("Step"));
	composer.Select(ibT("Step")).Select(ibT("Ms")).Select(ibT("PerLine"));   // Ms: a field no figure folds, in the records alone
	ibDataComposer::GroupNode details;
	details.m_kind = ibCompositionLevelKind::Details;
	composer.Root().m_rowGroups.push_back(details);

	KeptOutput kept;
	composer.Outputs().front().m_driver = &kept;
	ASSERT_NO_THROW(EXPECT_TRUE(composer.Run())) << composer.RenderText();

	std::map<ibString, int> headed;
	for (const std::map<ibString, ibValue>& heading : kept.m_headings)
		headed[heading.at(ibT("Step")).GetString()] = heading.at(ibT("PerLine")).GetInteger();
	EXPECT_EQ(30, headed[ibT("Load")]) << "150 ms over 5 lines - not the records' 25 and 50 added";
	EXPECT_EQ(0, headed[ibT("Idle")]) << "no lines: the guard";
	std::multiset<int> recorded;
	for (const std::map<ibString, ibValue>& record : kept.m_records)
		recorded.insert(record.at(ibT("PerLine")).GetInteger());
	EXPECT_EQ((std::multiset<int>{ 0, 25, 50 }), recorded);
}
