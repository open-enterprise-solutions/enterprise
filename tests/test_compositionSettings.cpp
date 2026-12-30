// L5 — WHAT A COMPOSER COMPOSES ON, and the description it is made of.
//
// PURE: no database, no appData, no GUI. Everything here is decided by ibDataComposer and
// ibCompositionDescription alone, which is what makes it worth asserting — the arc of 2026-08-24
// cost a day precisely because these rules lived only in people's heads and in a UI that was hard
// to drive.
//
// ⭐⭐ THE RULE, in one sentence: **the reader's saved setting composes when there is one, and
// `m_variants[0]`'s does when there is not.** No cursor, no flag, no "author's section" — the
// composer holds the variants (const, only ever copied out of) and one setting a reader saved, and
// `IsOk()` on that setting is the whole of "is there one".
//
// What is proven:
//   1. A SAVED SETTING COMPOSES WHOLE and the zeroth is dropped entire — and the imperative doors
//      (`Filter`, `Sort`) therefore start from a COPY of what composes, so stating one thing does
//      not silently drop the rest.
//   2. CLEARING THE READER'S SETTING IS THE RESET. No restore step, nothing remembered.
//   3. LOADING THE VARIANTS DOES NOT TOUCH THE READER'S SETTING. A source rebuild restates the
//      array every time — the defect that made a person's settings come back to the old ones a
//      second after they pressed OK.
//   4. SELECTED FIELDS PILE UP — composition + output + node, deduped. Replacing was the old
//      behaviour and it silently dropped what a storey above had asked for.
//   5. A FIELD NAMED TWICE IS NAMED ONCE — the guard behind Firebird's -104, "column … was
//      specified multiple times". The fields may hang in GROUPS: an `Auto` inside one lands there, a
//      group left empty is dropped, and a nested one reads back as it was written.
//   6. A DESCRIPTION SURVIVES A ROUND TRIP with its variant and that variant's structure.
//   7. EQUALITY NOTICES A CHANGED STRUCTURE — equality is how "modified" is decided, and a member
//      left out of it is a form that never saves.
//   8. VARIANT ZERO IS WHAT COMPOSES while nobody has saved a setting, whatever else is authored
//      beside it. There is no stored "active" index: at runtime there is no chosen variant at all,
//      and picking one will simply BE saving a setting.
//   9. THERE IS ALWAYS AT LEAST ONE VARIANT — by construction, and again after reading a record
//      that has none. `[0]` is handed out as the front element.
//  10. STATING AN ORDER SETS THE READER'S SORT — one store, so a heading click, a script and the
//      keyset anchor cannot disagree with the ORDER BY.
//  11. STATING A FILTER SETS THE READER'S FILTER — a declared line and a typed one are one fact.
//  12. THE SCOPE OF ONE FETCH IS NOT A SETTING — pushed, ANDed, popped, and the reader's own
//      setting is the same on both sides of it.
//  13. A LINE SWITCHED OFF IS KEPT AND NOT USED (`m_use`) — a sort, grouping or selected line, a level,
//      an output: written only when off, read back as it was, and the run reads it as not written.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include <functional>    // std::function — a written tree walked
#include <set>

#include "backend/composition/dataComposer.h"     // ibDataDBComposer — the two sections live on the base
#include "core/composition/compositionTheme.h"    // ibCompositionThemes — the palettes a setting names
#include "backend/system/value/valueColour.h"     // a conditional appearance's colour, packed and read back
#include "backend/system/value/valueArray.h"      // …and the list an «in» condition reads
#include "backend/system/value/valueList.h"       // …as it is kept
#include "backend/query/queryHierarchy.h"         // ibQueryInValues — what is in it
#include "backend/system/value/valueSpreadsheet.h" // …and an alignment, an enumeration's member
#include "backend/query/queryHierarchy.h"         // …and the subtree an «in hierarchy» one is handed
#include "backend/backend_composition.h"         // the description + its Memory (read/write) pair, its values packed
#include "backend/system/valuePredefined.h"   // …a value the studio declared among them
#include "core/serialize/dataBuilder.h"        // ibDataNode — what a description is written into

namespace {

ibSettingsDescription MakeFilterOn(const ibString& path)
{
	ibSettingsDescription settings;
	ibFilterNodeDescription node;
	node.m_kind = ibFilterNodeKind_Condition;
	node.m_left.m_path = path;
	settings.m_filter.m_nodes.push_back(node);
	return settings;
}

// ⭐ WHAT THE AUTHOR DECLARED — variant ZERO, driven in as the whole array. There is no "author's
// section" to set: the composer holds the variants and composes on `[0]` until a reader saves a
// setting of their own (Max, 2026-08-24).
void DeclareZeroth(ibDataDBComposer& composer, const ibSettingsDescription& settings)
{
	ibVariantDescription zeroth;
	zeroth.m_name = wxT("Main");
	zeroth.m_settings = settings;
	composer.LoadVariants({ zeroth });
}

// ⭐ A SELECTED FIELD IS A ROW, NOT A STRING (2026-08-27). The table has a second kind of row —
// `Auto`, which is what "take the storey above" IS and has a POSITION among the fields — so a plain
// list of paths no longer says what a table holds. These tests state ordinary fields, so they say
// so once, here, rather than nine times.
std::vector<ibSelectedFieldDescription> Fields(std::initializer_list<ibString> paths)
{
	std::vector<ibSelectedFieldDescription> rows;
	for (const ibString& path : paths)
		rows.push_back(ibSelectedFieldDescription::Field(path));
	return rows;
}

ibSettingsDescription MakeSortOn(const ibString& path, bool ascending = true)
{
	ibSettingsDescription settings;
	settings.m_sort.Append(path, ascending);
	return settings;
}

}   // namespace

// ===========================================================================
//  1. What composes — the reader's setting, or variant ZERO
// ===========================================================================

// ⭐⭐ A READER'S SETTING, ONCE THERE IS ONE, ANSWERS EVERY PART — THE EMPTY ONES INCLUDED. The
// author's is the fallback and it falls back AS A WHOLE: while nobody has set anything, the zeroth
// variant composes (Max, 2026-08-29: *"the presence of a user setting decides the outputs too; if
// somebody deliberately removed the selected fields, that is how they meant it to output. The
// author's exists as a safety net"*).
//
// 🛑 It read "each part answers for itself" (2026-08-25) — `theirs.IsOk() ? theirs : the author's`,
// asked part by part. Under it a reader who CLEARED the selected fields got the author's columns
// back and one who cleared the sort got the author's order: emptiness cannot mean both "not set"
// and "set to nothing", and the setting's own existence is what tells the two apart.
//
// ⚠ Nothing is lost by it — the settings window opens on what is IN FORCE, so a reader with no
// setting yet starts from a copy of the author's and OK writes the whole of it back. The only way a
// part of a user setting is empty is that somebody emptied it. The imperative doors do the same at
// their first write; the next test is that.
TEST(ComposerSettings, InForce_ReadersSettingAnswersEveryPart)
{
	ibDataDBComposer composer;
	DeclareZeroth(composer, MakeSortOn(wxT("Date")));
	composer.SetUserSettingsDesc(MakeFilterOn(wxT("Partner")));

	// Their filter composes…
	ASSERT_TRUE(composer.GetCurrentFilterDesc().IsOk());
	ASSERT_EQ(1u, composer.GetCurrentFilterDesc().m_nodes.size());
	EXPECT_EQ(wxT("Partner"), composer.GetCurrentFilterDesc().m_nodes[0].m_left.m_path);

	// …and their EMPTY order composes too: this setting is what they set, whole. The author's `Date`
	// does not come back under it.
	EXPECT_EQ(0u, composer.GetCurrentSortDesc().m_lines.size())
		<< "a setting that exists answers for the sort as well — empty means empty";
}

// …and with NO setting of the reader's, the author's whole setting composes — the safety net.
TEST(ComposerSettings, InForce_WithNoReaderSettingTheZerothComposes)
{
	ibDataDBComposer composer;
	DeclareZeroth(composer, MakeSortOn(wxT("Date")));

	ASSERT_EQ(1u, composer.GetCurrentSortDesc().m_lines.size());
	EXPECT_EQ(wxT("Date"), composer.GetCurrentSortDesc().m_lines[0].m_path);
}

// ⭐ …WHICH IS WHY THE IMPERATIVE DOORS START FROM A COPY. A column heading clicked or `Filter()`
// from a script states ONE thing, and it must not silently drop everything else the report was
// composing on.
TEST(ComposerSettings, InForce_StatingOneThingKeepsTheRest)
{
	ibDataDBComposer composer;
	DeclareZeroth(composer, MakeSortOn(wxT("Date")));

	composer.Filter(wxT("Partner"), wxT("="), ibValue(true));

	ASSERT_EQ(1u, composer.GetCurrentFilterDesc().m_nodes.size());
	ASSERT_EQ(1u, composer.GetCurrentSortDesc().m_lines.size());
	EXPECT_EQ(wxT("Date"), composer.GetCurrentSortDesc().m_lines[0].m_path)
		<< "stating a filter must not throw away the order the report was composing on";
}

// ⭐ WHETHER ANYTHING ARRANGES THE ROWS — nothing: a walk takes them where they stand, and a value changed moves none.
TEST(ComposerSettings, Arranged_BySortFilterOrGrouping)
{
	ibDataDBComposer composer;
	EXPECT_FALSE(composer.IsArranged());

	// …by a field: a sort by it, through a reference too, and by no other
	composer.SetUserSettingsDesc(MakeSortOn(wxT("Item.Code")));
	EXPECT_TRUE(composer.IsArranged());
	EXPECT_TRUE(composer.IsArranged(wxT("item")));
	EXPECT_FALSE(composer.IsArranged(wxT("Amount")));

	composer.SetUserSettingsDesc(MakeFilterOn(wxT("Partner")));
	EXPECT_TRUE(composer.IsArranged());
	EXPECT_TRUE(composer.IsArranged(wxT("Amount"))) << "a filter may read the field through another";
}

TEST(ComposerSettings, InForce_UserPartReplacesAuthorPartWhole)
{
	ibDataDBComposer composer;
	DeclareZeroth(composer, MakeSortOn(wxT("Date")));

	// The reader sorts by something else — theirs REPLACES, it is not merged. Half of one setting
	// beside half of another is a setting nobody wrote.
	composer.SetUserSettingsDesc(MakeSortOn(wxT("Number"), false));

	ASSERT_EQ(1u, composer.GetCurrentSortDesc().m_lines.size());
	EXPECT_EQ(wxT("Number"), composer.GetCurrentSortDesc().m_lines[0].m_path);
	EXPECT_FALSE(composer.GetCurrentSortDesc().m_lines[0].m_ascending);
}

TEST(ComposerSettings, InForce_NeitherSaidAnything)
{
	ibDataDBComposer composer;
	EXPECT_FALSE(composer.GetCurrentFilterDesc().IsOk());
	EXPECT_FALSE(composer.GetCurrentSortDesc().IsOk());
	EXPECT_FALSE(composer.GetCurrentGroupDesc().IsOk());
}

// ===========================================================================
//  2. Reset — an empty user section, and nothing else
// ===========================================================================

TEST(ComposerSettings, Reset_EmptyUserSectionFallsBackToAuthor)
{
	ibDataDBComposer composer;
	DeclareZeroth(composer, MakeSortOn(wxT("Date")));
	composer.SetUserSettingsDesc(MakeSortOn(wxT("Number")));
	ASSERT_EQ(wxT("Number"), composer.GetCurrentSortDesc().m_lines[0].m_path);

	// "Back to the defaults" IS this line. No restore step, nothing remembered, no second mechanism.
	composer.ClearUserSettings();

	ASSERT_EQ(1u, composer.GetCurrentSortDesc().m_lines.size());
	EXPECT_EQ(wxT("Date"), composer.GetCurrentSortDesc().m_lines[0].m_path);
}

// ===========================================================================
//  3. The author's section is not the reader's
// ===========================================================================

TEST(ComposerSettings, RestatingTheAuthorDoesNotTouchTheReader)
{
	ibDataDBComposer composer;
	composer.SetUserSettingsDesc(MakeFilterOn(wxT("Partner")));

	// Rebuilding a source restates what the AUTHOR declared — every time, because a rebuild builds
	// the composer from scratch. It must not reach the reader's section.
	//
	// 🛑 THIS IS THE REGRESSION. The declared settings were driven into the USER slot for a few
	// hours on 2026-08-24: a person accepted the settings window, the next rebuild ran, and their
	// filter was replaced by the author's — "I press OK, reopen, and see the old settings".
	DeclareZeroth(composer, MakeSortOn(wxT("Date")));

	ASSERT_TRUE(composer.GetUserSettingsDesc().m_filter.IsOk());
	EXPECT_EQ(wxT("Partner"), composer.GetUserSettingsDesc().m_filter.m_nodes[0].m_left.m_path);
	EXPECT_EQ(wxT("Partner"), composer.GetCurrentFilterDesc().m_nodes[0].m_left.m_path);
}

// ===========================================================================
//  4-5. Selected fields — the pile, and the dedupe behind -104
// ===========================================================================

// ⭐⭐ THE PILE IS WHAT `Auto` MEANS, AND IT HAS A POSITION (2026-08-27). It used to be unconditional
// — every storey added to the one above it, and there was no way to say otherwise. Now the table
// says it: an `Auto` ROW stands where the inherited fields come in, so a node can put what it
// inherits before, after or between its own.
TEST(ComposerSettings, Selected_AutoTakesTheStoreyAboveAtItsOwnPosition)
{
	ibDataDBComposer composer;
	composer.CommonSelected() = Fields({ wxT("Code"), wxT("Description") });

	ibDataComposer::Output& output = composer.Outputs().front();
	output.m_selected = { ibSelectedFieldDescription::Auto(),
	                      ibSelectedFieldDescription::Field(wxT("Date")) };

	const std::vector<ibString> selected = ibSelectedPathsOf(composer.SelectedFor(output));

	// ADDED, not replaced. Before 2026-08-24 an output naming one field made everything the report
	// was told to show disappear under it.
	ASSERT_EQ(3u, selected.size());
	EXPECT_EQ(wxT("Code"), selected[0]);
	EXPECT_EQ(wxT("Description"), selected[1]);
	EXPECT_EQ(wxT("Date"), selected[2]);
}

// ⭐⭐ …AND TAKING THE ROW OUT STATES A COMPOSITION OF ONE'S OWN. That is the whole of "hide what is
// above me": the node shows its own fields and nothing else, and its children then inherit from IT
// (Max, 2026-08-27). It is also where the saving is — the fields nobody shows do not reach the
// SELECT: *"the main thing we must end up with is that we shrink the SELECT itself"*.
TEST(ComposerSettings, Selected_WithoutAutoANodeStatesItsOwnComposition)
{
	ibDataDBComposer composer;
	composer.CommonSelected() = Fields({ wxT("Code"), wxT("Description") });

	ibDataComposer::Output& output = composer.Outputs().front();
	output.m_selected = Fields({ wxT("Date") });

	const std::vector<ibString> selected = ibSelectedPathsOf(composer.SelectedFor(output));
	ASSERT_EQ(1u, selected.size());
	EXPECT_EQ(wxT("Date"), selected[0]);
}

// ⚠ AND AN EMPTY TABLE INHERITS. Saying nothing is not the same as saying "nothing" — a node nobody
// has touched shows what the storey above shows, which is the state every node starts in.
TEST(ComposerSettings, Selected_AnUntouchedTableInherits)
{
	ibDataDBComposer composer;
	composer.CommonSelected() = Fields({ wxT("Code"), wxT("Description") });

	const std::vector<ibString> selected = ibSelectedPathsOf(composer.SelectedFor(composer.Outputs().front()));
	ASSERT_EQ(2u, selected.size());
	EXPECT_EQ(wxT("Code"), selected[0]);
	EXPECT_EQ(wxT("Description"), selected[1]);
}

TEST(ComposerSettings, Selected_FieldNamedTwiceIsNamedOnce)
{
	ibDataDBComposer composer;

	// The same field on both storeys — and once in the base list itself, which is the case that
	// reached the server: "column FLD1022_TYPE was specified multiple times for derived table
	// Q_SUB0" (Firebird -104, measured 2026-08-24).
	composer.CommonSelected() = Fields({ wxT("Code"), wxT("Code") });
	composer.Outputs().front().m_selected = Fields({ wxT("Code") });

	const std::vector<ibString> selected = ibSelectedPathsOf(composer.SelectedFor(composer.Outputs().front()));
	ASSERT_EQ(1u, selected.size());
	EXPECT_EQ(wxT("Code"), selected[0]);
}

// ⭐⭐ A GROUP CHANGES WHERE A COLUMN HANGS, NOT WHAT IS READ (docs/private/selected-field-groups.md). An `Auto` inside
// a group puts what the storey above shows THERE, a field the group names again keeps its first place, and the rows
// come back as rows — the group kept, its title and placement with it — flattened only where a name is asked.
TEST(ComposerSettings, Selected_AutoInsideAGroupLandsInTheGroup)
{
	ibDataDBComposer composer;
	composer.CommonSelected() = Fields({ wxT("Code"), wxT("Description") });

	ibSelectedFieldDescription group = ibSelectedFieldDescription::Group(wxT("Amounts"), ibColumnGroupHorizontal);
	group.m_children = { ibSelectedFieldDescription::Field(wxT("Date")),
	                     ibSelectedFieldDescription::Auto(),
	                     ibSelectedFieldDescription::Field(wxT("Code")) };   // named again — `Auto` placed it first
	composer.Outputs().front().m_selected = { ibSelectedFieldDescription::Field(wxT("Number")), group };

	const std::vector<ibSelectedFieldDescription> rows = composer.SelectedFor(composer.Outputs().front());
	ASSERT_EQ(2u, rows.size());
	EXPECT_EQ(wxT("Number"), rows[0].m_path);
	ASSERT_TRUE(rows[1].IsGroup());
	EXPECT_EQ(wxT("Amounts"), rows[1].m_title);
	EXPECT_EQ(ibColumnGroupHorizontal, rows[1].m_placement);
	ASSERT_EQ(3u, rows[1].m_children.size());
	EXPECT_EQ(wxT("Date"), rows[1].m_children[0].m_path);
	EXPECT_EQ(wxT("Code"), rows[1].m_children[1].m_path);
	EXPECT_EQ(wxT("Description"), rows[1].m_children[2].m_path);

	// …and what is READ is the tree flattened, in its order.
	const std::vector<ibString> paths = ibSelectedPathsOf(rows);
	ASSERT_EQ(4u, paths.size());
	EXPECT_EQ(wxT("Number"), paths[0]);
	EXPECT_EQ(wxT("Date"), paths[1]);
	EXPECT_EQ(wxT("Code"), paths[2]);
	EXPECT_EQ(wxT("Description"), paths[3]);
}

// A GROUP LEFT WITH NOTHING IN IT IS NOT THERE — a heading over no column is a blank band on the sheet.
TEST(ComposerSettings, Selected_AGroupLeftEmptyIsDropped)
{
	ibDataDBComposer composer;
	ibSelectedFieldDescription group = ibSelectedFieldDescription::Group(wxT("Twice"), ibColumnGroupVertical);
	group.m_children = Fields({ wxT("Code") });   // already placed before it — the first place stands
	composer.Outputs().front().m_selected = { ibSelectedFieldDescription::Field(wxT("Code")), group };

	const std::vector<ibSelectedFieldDescription> rows = composer.SelectedFor(composer.Outputs().front());
	ASSERT_EQ(1u, rows.size());
	EXPECT_FALSE(rows[0].IsGroup());
	EXPECT_EQ(wxT("Code"), rows[0].m_path);
}

// ⭐⭐ WHAT THE READ OWES IS NOT WHAT THE REPORT SHOWS. A level hides on a field, orders on a field
// and selects fields of its own — all three answered off the row already read — so all three are
// owed by the projection even though only the third is ever printed.
//
// 🛑 THE MISS WAS SILENT AND THAT IS THE POINT: a filter whose column is not in the schema hides
// nothing, a sort key not in the schema orders nothing. The setting stayed on screen and stopped
// meaning anything, which is why this is asserted rather than watched for.
TEST(ComposerSettings, Projection_OwesWhatEveryLevelNamesByName)
{
	ibDataDBComposer composer;
	composer.CommonSelected() = Fields({ wxT("Code") });

	ibDataComposer::Output& output = composer.Outputs().front();
	output.m_selected = { ibSelectedFieldDescription::Auto(),           // …and the report's own before it
	                      ibSelectedFieldDescription::Field(wxT("Date")) };

	ibDataComposer::GroupNode level;
	level.m_kind = ibCompositionLevelKind::Grouping;
	level.m_settings.m_group.Append(wxT("Partner"));
	level.m_selected = Fields({ wxT("Partner.Region") });               // shown by the level
	level.m_settings.m_filter.Append(wxT("Partner.IsActive"),
		ibComparisonKind_Equal, ibStoreValue(ibValue(true)));           // hidden on by the level
	level.m_settings.m_sort.Append(wxT("Partner.Rating"), /*ascending*/false);   // ordered on
	output.m_rowGroups.push_back(level);

	// What the report shows down to the output is unchanged — the level's fields are the LEVEL's.
	const std::vector<ibString> shown = ibSelectedPathsOf(composer.SelectedFor(output));
	ASSERT_EQ(2u, shown.size());
	EXPECT_EQ(wxT("Code"), shown[0]);
	EXPECT_EQ(wxT("Date"), shown[1]);

	// What the read owes carries all three, in the order they were said.
	const std::vector<ibString> owed = composer.ProjectionFor(output);
	ASSERT_EQ(5u, owed.size());
	EXPECT_EQ(wxT("Code"), owed[0]);
	EXPECT_EQ(wxT("Date"), owed[1]);
	EXPECT_EQ(wxT("Partner.Region"), owed[2]);
	EXPECT_EQ(wxT("Partner.IsActive"), owed[3]);
	EXPECT_EQ(wxT("Partner.Rating"), owed[4]);
}

// ⭐ A HEADING IS HIDDEN BY WHAT IT HAS: its level's keys, the keys above it - a column's heading stands under the rows' - and the
// resources by their names, which are all the grand total has. The keys below it, a key switched off and the fields of its
// records are not among them (2026-12-30).
TEST(ComposerSettings, AHeadingHasItsKeysThoseAboveItAndTheResources)
{
	ibOutputDescription output;
	const auto level = [](const std::vector<ibString>& keys) {
		ibLevelDescription made;
		for (const ibString& key : keys)
			made.m_settings.m_group.Append(key);
		return made;
	};
	output.m_rowGroups    = { level({ wxT("Account") }), level({ wxT("Kind"), wxT("Partner") }) };
	output.m_columnGroups = { level({ wxT("Month") }) };
	const std::vector<ibResourceDescription> resources = { { wxT("SUM"), wxT("Amount") }, { wxT("SUM"), wxT("Amount"), wxT("Total") } };

	using ibPaths = std::vector<ibString>;
	EXPECT_EQ(ibHeadingFieldsOf(output, &output.m_rowGroups[0], resources), (ibPaths{ wxT("Account"), wxT("Amount"), wxT("Total") }));
	EXPECT_EQ(ibHeadingFieldsOf(output, &output.m_rowGroups[1], {}), (ibPaths{ wxT("Account"), wxT("Kind"), wxT("Partner") }));
	EXPECT_EQ(ibHeadingFieldsOf(output, &output.m_columnGroups[0], {}), (ibPaths{ wxT("Account"), wxT("Kind"), wxT("Partner"), wxT("Month") }));
	EXPECT_EQ(ibHeadingFieldsOf(output, nullptr, resources), (ibPaths{ wxT("Amount"), wxT("Total") }));
	output.m_rowGroups[1].m_settings.m_group.m_lines.front().m_use = false;
	EXPECT_EQ(ibHeadingFieldsOf(output, &output.m_rowGroups[1], {}), (ibPaths{ wxT("Account"), wxT("Partner") }));
}

// A SWITCHED-OFF LINE STILL OWES ITS COLUMN — `m_use` is a checkbox on a line already written, and
// turning it back on must not need a re-read to start meaning something.
TEST(ComposerSettings, Projection_OwesTheColumnOfASwitchedOffLine)
{
	ibDataDBComposer composer;
	ibDataComposer::Output& output = composer.Outputs().front();

	ibDataComposer::GroupNode level;
	level.m_settings.m_filter.Append(wxT("Partner.IsActive"),
		ibComparisonKind_Equal, ibStoreValue(ibValue(true)), /*use*/false);
	output.m_rowGroups.push_back(level);

	const std::vector<ibString> owed = composer.ProjectionFor(output);
	ASSERT_EQ(1u, owed.size());
	EXPECT_EQ(wxT("Partner.IsActive"), owed[0]);
}

// ⭐ A LEVEL IS THE SAME THING ON EITHER AXIS. The columns of a cross-table hide, order and select
// exactly as its rows do, so the projection asks both — and asks them before there is anything to
// print across, because a read that owes only what it can already draw is a second thing to
// remember later.
TEST(ComposerSettings, Projection_AsksTheColumnAxisToo)
{
	ibDataDBComposer composer;
	ibDataComposer::Output& output = composer.Outputs().front();

	ibDataComposer::GroupNode rows;
	rows.m_settings.m_group.Append(wxT("Partner"));
	rows.m_selected = Fields({ wxT("Partner.Region") });
	output.m_rowGroups.push_back(rows);

	ibDataComposer::GroupNode columns;
	columns.m_settings.m_group.Append(wxT("Warehouse"));
	columns.m_selected = Fields({ wxT("Warehouse.Kind") });
	output.m_columnGroups.push_back(columns);

	const std::vector<ibString> owed = composer.ProjectionFor(output);
	ASSERT_EQ(2u, owed.size());
	EXPECT_EQ(wxT("Partner.Region"), owed[0]);
	EXPECT_EQ(wxT("Warehouse.Kind"), owed[1]);
}

// ⭐ A RULE'S FIELD IS READ BESIDE THE SELECTION, NEVER IN ITS PLACE. An empty selection is answered by what is read
// when nothing is chosen — a list reads every field — and a rule on AccountDr turned it into "AccountDr alone": the
// list read one column and blanked every other cell, on every row, the rule's or not (2026-09-30).
TEST(ComposerSettings, Projection_ARuleFieldIsReadBesideTheSelectionNotInsteadOfIt)
{
	ibDataDBComposer composer;
	ibSettingsDescription zeroth;
	ibConditionalAppearanceRuleDescription rule;
	ibFilterDescription::Append(rule.m_condition.m_nodes, wxT("AccountDr"), ibComparisonKind_Equal, ibStoreValue(ibValue(28)));
	zeroth.m_conditionalAppearance.m_rules.push_back(rule);
	DeclareZeroth(composer, zeroth);
	ibDataComposer::Output& output = composer.Outputs().front();

	EXPECT_TRUE(composer.ProjectionFor(output).empty());   // nothing chosen stays nothing chosen

	output.m_selected = { ibSelectedFieldDescription::Field(wxT("Code")) };
	const std::vector<ibString> owed = composer.ProjectionFor(output);
	ASSERT_EQ(2u, owed.size());
	EXPECT_EQ(wxT("Code"), owed[0]);
	EXPECT_EQ(wxT("AccountDr"), owed[1]);
}

// ===========================================================================
//  6-7. The description — round trip and equality
// ===========================================================================

TEST(CompositionDescription, RoundTrip_KeepsVariantStructure)
{
	ibCompositionDescription written;
	written.m_query = wxT("SELECT Code FROM Catalog.Products");
	written.m_selected = Fields({ wxT("Code") });

	// ⭐ THE AUTHOR'S SETTINGS ARE VARIANT ZERO, and a composition is born with it — so this fills
	// the one that is there rather than adding a second (Max, 2026-08-24). Pushing made the report
	// two variants deep, with the structure in the one a run never looks at.
	ASSERT_EQ(1u, written.m_variants.size());
	written.m_variants[0].m_name = wxT("Main");

	ibOutputDescription output;
	ibLevelDescription level;
	level.m_kind = ibCompositionLevelKind::Grouping;
	level.m_settings.m_group.Append(wxT("Partner"));
	output.m_rowGroups.push_back(level);
	written.m_variants[0].m_settings.m_structure.push_back(output);

	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, written));

	ibCompositionDescription read;
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(node, read));

	// A LEVEL WENT MISSING HERE on 2026-08-24 and was hunted through three layers before the
	// journal said the structure had never left the window. This is the assertion that would have
	// answered it in a second.
	ASSERT_EQ(1u, read.m_variants.size());
	ASSERT_EQ(1u, read.m_variants[0].m_settings.m_structure.size());
	ASSERT_EQ(1u, read.m_variants[0].m_settings.m_structure[0].m_rowGroups.size());
	ASSERT_EQ(1u, read.m_variants[0].m_settings.m_structure[0].m_rowGroups[0].m_settings.m_group.m_lines.size());
	EXPECT_EQ(wxT("Partner"),
		read.m_variants[0].m_settings.m_structure[0].m_rowGroups[0].m_settings.m_group.m_lines[0].m_path);
	EXPECT_EQ(written.m_query, read.m_query);
	EXPECT_EQ(written.m_selected, read.m_selected);
}

// ⭐ A GROUP OF SELECTED FIELDS READS BACK AS IT WAS WRITTEN — its title (an empty one too), its placement and its own
// rows, a group inside a group and `Auto` among them: the same table, one storey into the row.
TEST(CompositionDescription, RoundTrip_KeepsSelectedGroupsNested)
{
	ibCompositionDescription written;
	written.m_query = wxT("SELECT Code FROM Catalog.Products");

	ibSelectedFieldDescription inner = ibSelectedFieldDescription::Group(wxT(""), ibColumnGroupInCell);
	inner.m_children = Fields({ wxT("Debit"), wxT("Credit") });
	ibSelectedFieldDescription outer = ibSelectedFieldDescription::Group(wxT("Amounts"), ibColumnGroupHorizontal);
	outer.m_children = { ibSelectedFieldDescription::Field(wxT("Sum")), inner, ibSelectedFieldDescription::Auto() };
	written.m_selected = { ibSelectedFieldDescription::Field(wxT("Code")), outer };

	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, written));
	ibCompositionDescription read;
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(node, read));

	EXPECT_EQ(written.m_selected, read.m_selected);
	ASSERT_EQ(2u, read.m_selected.size());
	ASSERT_EQ(3u, read.m_selected[1].m_children.size());
	const ibSelectedFieldDescription& readInner = read.m_selected[1].m_children[1];
	ASSERT_TRUE(readInner.IsGroup());
	EXPECT_TRUE(readInner.m_title.IsEmpty());
	EXPECT_EQ(ibColumnGroupInCell, readInner.m_placement);
	ASSERT_EQ(2u, readInner.m_children.size());
	EXPECT_EQ(wxT("Credit"), readInner.m_children[1].m_path);
	EXPECT_TRUE(read.m_selected[1].m_children[2].IsAuto());
}

// ⭐ EVERY PART A COMPOSITION IS WRITTEN AS HAS A NAME THAT READS BACK INTO ITS ID (2026-11-15). A page reads a type it
// has no word for as a NUMBER, and these ids are past 2^53: a conditional appearance's rule and an other-settings line
// had no name, came back as another id, and the browser's OK lost them — nothing failing. The parts are the nodes of
// no class kind; a value packed among them is typed by its own class.
TEST(CompositionDescription, EveryPartWrittenHasAName)
{
	ibCompositionDescription written;
	written.m_query = wxT("SELECT Code FROM Catalog.Products");
	written.m_selected = Fields({ wxT("Code") });
	ibSettingsDescription& settings = written.m_variants[0].m_settings;
	ibConditionalAppearanceRuleDescription rule;
	rule.m_fields.push_back(wxT("Code"));
	rule.m_appearance.Say(ibAppearanceParameter::Text, true, ibStoreValue(ibValue(ibString(wxT("No.")))));
	settings.m_conditionalAppearance.m_rules.push_back(rule);
	settings.m_outputParameters.Say(ibOutputParameter::Theme, true, ibStoreValue(ibValue(ibString(wxT("Sea")))));
	ibOutputDescription output;
	ibLevelDescription level;
	level.m_kind = ibCompositionLevelKind::Grouping;
	level.m_settings.m_group.Append(wxT("Partner"));
	output.m_rowGroups.push_back(level);
	settings.m_structure.push_back(output);

	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, written));

	// Down every child, every sub-node under a name (a rule lies under ConditionalAppearance) and every node of a list.
	std::set<ibClassId> parts;
	std::function<void(const ibDataNode&)> walk;
	std::function<void(const ibDataValue&)> walkValue = [&](const ibDataValue& value) {
		if (value.Kind() == ibDataKind::Child)
			walk(*value.AsChild());
		else if (value.Kind() == ibDataKind::Array)
			for (const ibDataValue& item : value.AsArray())
				walkValue(item);
	};
	walk = [&](const ibDataNode& at) {
		for (const ibDataNode& child : at.Children()) {
			if (child.GetClsid() != 0 && clsid_kind(child.GetClsid()) == ibClassKind_None)
				parts.insert(child.GetClsid());
			walk(child);
		}
		for (const auto& field : at.Fields())
			walkValue(field.second);
	};
	walk(node);

	EXPECT_TRUE(parts.contains(ibCompositionNodeClsid(wxT("CompositionAppearanceRule"))));
	EXPECT_TRUE(parts.contains(ibCompositionNodeClsid(wxT("CompositionOutputParameter"))));
	for (const ibClassId clsid : parts) {
		const ibString name = ibCompositionNodeName(clsid);
		EXPECT_FALSE(name.IsEmpty()) << "a part written with no name: " << clsid;
		EXPECT_EQ(clsid, ibCompositionNodeClsid(name)) << name.ToStdString();
	}
}

TEST(CompositionDescription, Equality_NoticesAChangedStructure)
{
	ibCompositionDescription before;
	before.m_variants[0].m_name = wxT("Main");

	ibCompositionDescription after = before;
	EXPECT_TRUE(before == after);

	// ⭐ EQUALITY IS HOW "MODIFIED" IS DECIDED — a property asks it to tell a change from a
	// re-open, and a member left out of it is an edit that leaves the application looking
	// untouched, with Save having nothing to do.
	ibOutputDescription output;
	after.m_variants[0].m_settings.m_structure.push_back(output);
	EXPECT_TRUE(before != after);

	// …and the composition-wide selected set is in it too, for the same reason.
	ibCompositionDescription narrowed = before;
	narrowed.m_selected = Fields({ wxT("Code") });
	EXPECT_TRUE(before != narrowed);
}

// ===========================================================================
//  8-9. Variants — the author's settings, and the invariant under them
// ===========================================================================

// ⭐⭐ THE AUTHOR'S SETTING IS VARIANT ZERO (Max, 2026-08-24). Not "the active one" — there is no
// active one to store: which variant a reader chose is a frontend setting, and choosing one puts it
// in the composer's USER section rather than moving anything here.
TEST(CompositionDescription, AuthorSettingsAreVariantZero)
{
	ibCompositionDescription desc;
	desc.m_variants.emplace_back();          // a second one the studio authored
	desc.m_variants[0].m_name = wxT("Main");
	desc.m_variants[1].m_name = wxT("With profitability");

	desc.m_variants[0].m_settings.m_sort.Append(wxT("Code"), /*ascending*/true);
	desc.m_variants[1].m_settings.m_sort.Append(wxT("Profit"), /*ascending*/true);

	// The description hands out the FIRST one, whatever else is authored beside it…
	ASSERT_EQ(1u, desc.GetCompositionSettingsDesc().m_sort.m_lines.size());
	EXPECT_EQ(wxT("Code"), desc.GetCompositionSettingsDesc().m_sort.m_lines[0].m_path);

	// …and it survives a round trip through the file, second variant and all.
	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, desc));
	ibCompositionDescription read;
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(node, read));

	ASSERT_EQ(2u, read.m_variants.size());
	ASSERT_EQ(1u, read.GetCompositionSettingsDesc().m_sort.m_lines.size());
	EXPECT_EQ(wxT("Code"), read.GetCompositionSettingsDesc().m_sort.m_lines[0].m_path);
	EXPECT_EQ(wxT("With profitability"), read.m_variants[1].m_name);
}

// 🛑 THERE IS ALWAYS AT LEAST ONE. `GetCompositionSettingsDesc` hands out the front element, so an
// empty vector would be a read past the end — and a report with no variant has nowhere to keep its
// settings at all. A record can say anything; the invariant is ours.
TEST(CompositionDescription, ReadAlwaysLeavesOneVariant)
{
	ibCompositionDescription born;
	EXPECT_EQ(1u, born.m_variants.size());   // …by construction, before anything is read

	// A NODE WITH NO VARIANT CHILDREN AT ALL — what an empty vector would write.
	ibDataNode empty;
	ibCompositionDescription read;
	read.m_variants.clear();
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(empty, read));
	ASSERT_EQ(1u, read.m_variants.size());
	EXPECT_TRUE(read.GetCompositionSettingsDesc().m_sort.m_lines.empty());
}

// ===========================================================================
//  10-12. One store per question — the order, the filter, and the fetch's scope
// ===========================================================================

// ⭐⭐ STATING AN ORDER IS SETTING THE READER'S SORT. The imperative door and the settings section
// used to be two stores, and the render preferred the section — so on a list that had a sort setting
// a column-heading click moved the arrow and nothing else, `AddSort` from a script did nothing, and
// `ValueTable.Sort` did nothing. The keyset anchor is the fourth: it was built from the flat store
// while the SQL ordered by the setting. All four read through here now.
TEST(ComposerSettings, Sort_StatesTheReadersOrder)
{
	ibDataDBComposer composer;
	DeclareZeroth(composer, MakeSortOn(wxT("Date")));

	composer.ClearSorts();
	composer.Sort(wxT("Code"), /*ascending*/false);

	// What is IN FORCE is what was just stated — not the author's, which the reader has now replaced.
	ASSERT_EQ(1u, composer.SortCount());
	ibString path; bool ascending = true;
	ASSERT_TRUE(composer.GetSortAt(0, path, ascending));
	EXPECT_EQ(wxT("Code"), path);
	EXPECT_FALSE(ascending);
	ASSERT_EQ(1u, composer.GetUserSettingsDesc().m_sort.m_lines.size());
	EXPECT_EQ(wxT("Code"), composer.GetUserSettingsDesc().m_sort.m_lines[0].m_path);

	// ⭐⭐ …AND EMPTYING IT AGAIN MEANS **NO ORDER**, not the author's back. A reader who has a setting
	// has one for every part, empty ones included — clearing the order is them saying they want none,
	// and the developer's `Date` creeping back under it would be the engine overruling them.
	composer.ClearSorts();
	EXPECT_EQ(0u, composer.SortCount())
		<< "a reader with a setting has one for the sort too — emptied means empty";

	// The author's comes back by DROPPING the reader's setting, which is what a reset is. That is a
	// different act from emptying a part of it, and it has its own door.
	composer.ClearUserSettings();
	ASSERT_EQ(1u, composer.SortCount());
	ASSERT_TRUE(composer.GetSortAt(0, path, ascending));
	EXPECT_EQ(wxT("Date"), path);
}

// ⭐ AND SO IS STATING A FILTER. A filter a script declares and a filter a person types are the same
// fact; the first used to live in a store the settings window could not see.
TEST(ComposerSettings, Filter_StatesTheReadersFilter)
{
	ibDataDBComposer composer;
	composer.Filter(wxT("IsFolder"), wxT("="), ibValue(true));

	ASSERT_TRUE(composer.GetCurrentFilterDesc().IsOk());
	ASSERT_EQ(1u, composer.GetUserSettingsDesc().m_filter.m_nodes.size());
	const ibFilterNodeDescription& node = composer.GetUserSettingsDesc().m_filter.m_nodes[0];
	EXPECT_EQ(wxT("IsFolder"), node.m_left.m_path);
	EXPECT_EQ(ibComparisonKind_Equal, node.m_comparison);

	// The operator arrives as TEXT and is stored as a KIND — one mapping, so a spelling cannot reach
	// the renderer as a word it has no meaning for.
	composer.Filter(wxT("Date"), wxT(">="), ibValue(true));
	ASSERT_EQ(2u, composer.GetUserSettingsDesc().m_filter.m_nodes.size());
	EXPECT_EQ(ibComparisonKind_GreaterEqual,
		composer.GetUserSettingsDesc().m_filter.m_nodes[1].m_comparison);
}

// 🛑 THE SCOPE OF ONE FETCH IS NOT A SETTING. The drilled parent and the primary key of a point
// query are pushed before a read and popped after it — putting them in the reader's section would
// mean drilling into a folder cost the reader their filter, and popping put back a filter they
// never wrote.
TEST(ComposerSettings, Scope_IsNotASettingAndPopsBack)
{
	ibDataDBComposer composer;
	composer.Filter(wxT("Partner"), wxT("="), ibValue(true));
	ASSERT_EQ(1u, composer.GetUserSettingsDesc().m_filter.m_nodes.size());

	const ibDataComposer::SettingsScope scope = composer.MarkScope();
	composer.ScopeTo(wxT("Parent"), wxT("="), ibValue(true));
	EXPECT_EQ(1u, composer.ScopeCount());
	// …and the reader's setting is untouched by it.
	EXPECT_EQ(1u, composer.GetUserSettingsDesc().m_filter.m_nodes.size());

	composer.RestoreScope(scope);
	EXPECT_EQ(0u, composer.ScopeCount());
	EXPECT_EQ(1u, composer.GetUserSettingsDesc().m_filter.m_nodes.size());
}

// ⭐⭐ WHAT AN OUTPUT IS, IS A DECISION AND IS STORED. It used to be read off the content —
// `m_columnGroups.empty() ? Grouping : Table` — which answered "has a column axis been filled in",
// a different question. A table is ADDED empty and its two axes are undeletable, so it has to be a
// table before anything is in it.
TEST(CompositionDescription, AnEmptyTableIsStillATable)
{
	ibCompositionDescription written;
	written.m_variants[0].m_name = wxT("Main");

	ibOutputDescription table;
	table.m_kind = ibCompositionOutputKind::Table;   // added, not yet filled in
	written.m_variants[0].m_settings.m_structure.push_back(table);

	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, written));

	ibCompositionDescription read;
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(node, read));

	ASSERT_EQ(1u, read.m_variants[0].m_settings.m_structure.size());
	const ibOutputDescription& back = read.m_variants[0].m_settings.m_structure[0];
	EXPECT_EQ(ibCompositionOutputKind::Table, back.m_kind);
	EXPECT_TRUE(back.m_rowGroups.empty());
	EXPECT_TRUE(back.m_columnGroups.empty());
}

// ⚠ A RECORD WRITTEN BEFORE THE KIND EXISTED reads back 0 — Grouping — and that is right for every
// output that could be authored then, except one: a table could not be SAID, but its column axis
// could be stored. So the content answers where the record is silent.
TEST(CompositionDescription, AnOlderRecordWithColumnsReadsBackAsATable)
{
	ibCompositionDescription written;
	written.m_variants[0].m_name = wxT("Main");

	ibOutputDescription output;                       // kind left at Grouping, as an old file has it
	ibLevelDescription columns;
	columns.m_settings.m_group.Append(wxT("Warehouse"));
	output.m_columnGroups.push_back(columns);
	written.m_variants[0].m_settings.m_structure.push_back(output);

	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, written));
	// …and the stored kind is scrubbed, standing in for a file that never had the property.
	ibCompositionDescription read;
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(node, read));

	EXPECT_EQ(ibCompositionOutputKind::Table,
		read.m_variants[0].m_settings.m_structure[0].m_kind);
}

// A GROUPING STAYS A GROUPING. The rescue above must not fire on the ordinary output — it keys on a
// stored COLUMN axis, which a grouping never has.
TEST(CompositionDescription, AnOutputWithNoColumnAxisStaysAGrouping)
{
	ibCompositionDescription written;
	written.m_variants[0].m_name = wxT("Main");

	ibOutputDescription output;
	ibLevelDescription rows;
	rows.m_settings.m_group.Append(wxT("Partner"));
	output.m_rowGroups.push_back(rows);
	written.m_variants[0].m_settings.m_structure.push_back(output);

	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, written));
	ibCompositionDescription read;
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(node, read));

	EXPECT_EQ(ibCompositionOutputKind::Grouping,
		read.m_variants[0].m_settings.m_structure[0].m_kind);
}

// ⭐⭐ A LEVEL CAN BE GROUPED BY PERIODS FROM THE SETTINGS WINDOW, and it is the same three parts the
// query text says: `BY <field> PERIODS(unit, from, to)`. Stored as TEXT, because a description goes
// to a file and an expression tree does not — what a person types is `&From`, a parameter.
TEST(ComposerSettings, Periods_AreStoredOnTheGroupingLine)
{
	ibCompositionDescription written;
	written.m_variants[0].m_name = wxT("Main");

	ibOutputDescription output;
	ibLevelDescription level;
	level.m_settings.m_group.Append(wxT("Date"));
	level.m_settings.m_group.m_lines[0].m_periods.m_unit = wxT("Month");
	level.m_settings.m_group.m_lines[0].m_periods.m_to   = wxT("&To");   // no lower bound stated
	output.m_rowGroups.push_back(level);
	written.m_variants[0].m_settings.m_structure.push_back(output);

	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, written));
	ibCompositionDescription read;
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(node, read));

	const ibGroupPeriodsDescription& back =
		read.m_variants[0].m_settings.m_structure[0].m_rowGroups[0].m_settings.m_group.m_lines[0].m_periods;
	EXPECT_TRUE(back.IsOk());
	EXPECT_EQ(wxT("Month"), back.m_unit);
	EXPECT_TRUE(back.m_from.IsEmpty()) << "a bound nobody stated stays unstated";
	EXPECT_EQ(wxT("&To"), back.m_to);
}

// AN ORDINARY GROUPING LINE HAS NO PERIODICITY, and "is there any" is asked of the unit — a unit
// with no periodicity is nothing, and periodicity with no unit is impossible.
TEST(ComposerSettings, Periods_AnOrdinaryLineHasNone)
{
	ibGroupDescription group;
	group.Append(wxT("Partner"));
	EXPECT_FALSE(group.m_lines[0].m_periods.IsOk());
}

// ⭐⭐ AN OUTPUT NOBODY DECLARED ANYTHING ABOUT IS NOT PRINTED — because the settings tree does not
// show it either, and the two must agree. A composition is born with one output and keeps it, so a
// structure built beside it leaves that first one empty; printing it put a stray block of grand
// totals above the report, with nothing in the structure a person could click to remove it.
TEST(ComposerSettings, AnUndeclaredOutputIsNotRead)
{
	ibDataDBComposer composer;
	composer.Outputs().resize(2);

	ibDataComposer::GroupNode level;
	level.m_settings.m_group.Append(wxT("Partner"));
	composer.Outputs()[1].m_rowGroups.push_back(level);

	EXPECT_FALSE(composer.Declares(composer.Outputs()[0])) << "empty, and something else was declared";
	EXPECT_TRUE(composer.Declares(composer.Outputs()[1]));
}

// …AND THE LONE OUTPUT IS NOT THAT CASE. A composition nobody structured IS one empty output, and it
// means "the rows as they are" — every list and every plain report.
TEST(ComposerSettings, TheLoneEmptyOutputStillReads)
{
	ibDataDBComposer composer;
	ASSERT_EQ(1u, composer.Outputs().size());
	EXPECT_TRUE(composer.Declares(composer.Outputs().front()));
}

// A TABLE JUST ADDED IS EMPTY ON BOTH AXES and is still an output somebody declared — the kind is
// what says so, which is why it is stored (see AnEmptyTableIsStillATable).
TEST(ComposerSettings, AnEmptyTableCountsAsDeclared)
{
	ibDataDBComposer composer;
	composer.Outputs().resize(2);
	composer.Outputs()[1].m_kind = ibCompositionOutputKind::Table;

	EXPECT_TRUE(composer.Declares(composer.Outputs()[1]));
}

// ===========================================================================
//  The selects, and what a field is CALLED
// ===========================================================================

// ⭐⭐ A NAME IS FOR THE LANGUAGE, A TITLE IS FOR A READER. Nobody should have to type the second one
// out to get a report that can be read, so it is generated from the first: the capitals are where
// the words are (Max, 2026-08-26).
TEST(CompositionFields, ATitleIsGeneratedFromTheNameUntilSomebodySaysOtherwise)
{
	EXPECT_EQ(wxT("Data Version"), ibTitleFromName(wxT("DataVersion")));
	EXPECT_EQ(wxT("Number"),       ibTitleFromName(wxT("Number")));
	// A RUN OF CAPITALS IS ONE WORD — `IDNumber` is "ID Number", not "I D Number".
	EXPECT_EQ(wxT("ID Number"),    ibTitleFromName(wxT("IDNumber")));
	// …and something already written for a reader is left exactly as it is.
	EXPECT_EQ(wxT("Already Said"), ibTitleFromName(wxT("Already Said")));
	EXPECT_TRUE(ibTitleFromName(wxEmptyString).IsEmpty());
}

// ⭐ WHAT IS STORED IS THE DELTA. A query and its selects say everything by themselves; the table
// holds only what somebody added to that (Max: "so as not to clog the table"). So a description
// nobody touched writes nothing, and an untouched field is still titled.
TEST(CompositionFields, AnUntouchedCompositionStoresNothingAndStillTitlesItsFields)
{
	ibCompositionDescription composition;
	EXPECT_TRUE(composition.m_selects.empty());
	EXPECT_EQ(wxT("Data Version"), composition.TitleForPath(wxT("DataVersion")));
	// A PATH IS READ BY ITS LEAF — the walk to a field is not part of what the field is called.
	EXPECT_EQ(wxT("Contract"), composition.TitleForPath(wxT("Partner.Contract")));

	ibDataNode node;
	ibCompositionDescriptionMemory::WriteNode(node, composition);
	ibCompositionDescription read;
	ibCompositionDescriptionMemory::ReadNode(node, read);
	EXPECT_TRUE(read.m_selects.empty());   // nothing was said, so nothing was written
}

// …AND WHAT WAS SAID SURVIVES, under the select that said it.
TEST(CompositionFields, ATitleSomebodySetIsStoredAndReadBack)
{
	ibCompositionDescription composition;
	ibSelectDescription select;
	select.m_id = ibSelectDescription::NewId();
	ibFieldDescription field;
	field.m_path     = wxT("DataVersion");
	field.m_useTitle = true;
	field.m_title    = wxT("Version of the record");
	select.m_fields.push_back(field);
	composition.m_selects.push_back(select);

	EXPECT_EQ(wxT("Version of the record"), composition.TitleForPath(wxT("DataVersion")));

	ibDataNode node;
	ibCompositionDescriptionMemory::WriteNode(node, composition);
	ibCompositionDescription read;
	ibCompositionDescriptionMemory::ReadNode(node, read);

	ASSERT_EQ(1u, read.m_selects.size());
	EXPECT_EQ(select.m_id, read.m_selects.front().m_id);          // the identity is what paths refer to
	EXPECT_EQ(wxT("Version of the record"), read.TitleForPath(wxT("DataVersion")));
}

// ⭐⭐ TWO SELECTS MAKE THE NAME COMPULSORY — that is the whole job of `ONTO`. With one select an
// unqualified path can only mean it; with two it names nothing in particular, and the field falls
// back to being titled by its own name rather than picking up a stranger's caption.
TEST(CompositionFields, AnUnqualifiedPathNamesNothingOnceThereAreTwoSelects)
{
	ibCompositionDescription composition;

	ibSelectDescription sales;
	sales.m_id   = ibSelectDescription::NewId();
	sales.m_name = wxT("Sales");
	ibFieldDescription qty;
	qty.m_path = wxT("Qty"); qty.m_useTitle = true; qty.m_title = wxT("Sold");
	sales.m_fields.push_back(qty);

	ibSelectDescription stock;
	stock.m_id   = ibSelectDescription::NewId();
	stock.m_name = wxT("Stock");
	ibFieldDescription onHand;
	onHand.m_path = wxT("Qty"); onHand.m_useTitle = true; onHand.m_title = wxT("On hand");
	stock.m_fields.push_back(onHand);

	composition.m_selects.push_back(sales);
	composition.m_selects.push_back(stock);

	// The SAME word in two selects is two fields, and each keeps its own caption.
	EXPECT_EQ(wxT("Sold"),    composition.TitleForPath(wxT("Sales.Qty")));
	EXPECT_EQ(wxT("On hand"), composition.TitleForPath(wxT("Stock.Qty")));
	// …and unqualified, it is neither: the name read out loud, not a guess between them.
	EXPECT_EQ(wxT("Qty"),     composition.TitleForPath(wxT("Qty")));

	// ⭐ A QUALIFIER IS MATCHED BY IDENTITY FIRST — so a path that carries the id finds its select
	// whatever the select is currently called. That is the property a rename has to preserve.
	EXPECT_EQ(wxT("Sold"), composition.TitleForPath(sales.m_id + wxT(".Qty")));
}

// ⭐ ONE DOOR FOR EVERY WRITER — the settings window's Fields page and report_field both go through
// ibFieldEntryForPath. It finds the entry a field already has rather than adding a second one, makes
// the first select of a composition that said nothing yet, and refuses a path that could be either of
// two selects. An entry made and left saying nothing is not stored.
TEST(CompositionFields, OneDoorFindsOrMakesTheEntryAFieldIsDescribedIn)
{
	ibCompositionDescription composition;

	ibFieldDescription* made = ibFieldEntryForPath(composition.m_selects, wxT("Qty"));
	ASSERT_NE(nullptr, made);
	ASSERT_EQ(1u, composition.m_selects.size());
	EXPECT_EQ(made, ibFieldEntryForPath(composition.m_selects, wxT("Qty")));   // found, not made twice
	EXPECT_EQ(1u, composition.m_selects.front().m_fields.size());

	// Said nothing yet — the store writes no such entry.
	{
		ibDataNode node;
		ibCompositionDescriptionMemory::WriteNode(node, composition);
		ibCompositionDescription read;
		ibCompositionDescriptionMemory::ReadNode(node, read);
		EXPECT_TRUE(read.m_selects.empty());
	}

	made->m_useTitle = true;
	made->m_title    = wxT("Sold");
	EXPECT_EQ(wxT("Sold"), composition.TitleForPath(wxT("Qty")));

	// Two selects: unqualified names nothing, qualified finds its own.
	ibSelectDescription stock;
	stock.m_id   = ibSelectDescription::NewId();
	stock.m_name = wxT("Stock");
	composition.m_selects.front().m_name = wxT("Sales");
	composition.m_selects.push_back(stock);
	EXPECT_EQ(nullptr, ibFieldEntryForPath(composition.m_selects, wxT("Amount")));
	ibFieldDescription* onHand = ibFieldEntryForPath(composition.m_selects, wxT("Stock.Qty"));
	ASSERT_NE(nullptr, onHand);
	EXPECT_EQ(1u, composition.m_selects.back().m_fields.size());
	EXPECT_EQ(wxT("Sold"), composition.TitleForPath(wxT("Sales.Qty")));   // the other select's entry untouched
}

// ⭐ A ROLE IS A PERSON'S WORD OVER THE SOURCE'S, kept only where it differs — SayRole, the door the Fields
// page and report_field both say it through — and it survives the store.
TEST(CompositionFields, ARoleIsKeptOnlyWhereItDiffersFromTheSource)
{
	ibCompositionDescription composition;
	ibFieldDescription* field = ibFieldEntryForPath(composition.m_selects, wxT("Start"));
	ASSERT_NE(nullptr, field);

	field->SayRole(ibBalanceRole::Opening, ibBalanceRole::Opening);   // what the source says already
	EXPECT_FALSE(field->m_useRole);
	EXPECT_EQ(ibBalanceRole::Opening, ibRoleForPath(composition.m_selects, wxT("Start"), ibBalanceRole::Opening));

	field->SayRole(ibBalanceRole::None, ibBalanceRole::Opening);      // taken away — a word of its own
	EXPECT_TRUE(field->m_useRole);
	EXPECT_EQ(ibBalanceRole::None, ibRoleForPath(composition.m_selects, wxT("Start"), ibBalanceRole::Opening));

	ibDataNode node;
	ibCompositionDescriptionMemory::WriteNode(node, composition);
	ibCompositionDescription read;
	ibCompositionDescriptionMemory::ReadNode(node, read);
	EXPECT_EQ(ibBalanceRole::None, ibRoleForPath(read.m_selects, wxT("Start"), ibBalanceRole::Opening));
	// …and a field nobody spoke of follows its source.
	EXPECT_EQ(ibBalanceRole::Moment, ibRoleForPath(read.m_selects, wxT("Day"), ibBalanceRole::Moment));

	// A PERIOD'S NUMBER is always a person's word — even over a source that says "period" already — and it
	// is what a report numbers its periods with, its query saying no roles.
	ibFieldDescription* day = ibFieldEntryForPath(composition.m_selects, wxT("Day"));
	ASSERT_NE(nullptr, day);
	day->SayRole(ibBalanceRole::Moment, ibBalanceRole::Moment, 2);
	EXPECT_TRUE(day->m_useRole);
	ibDataNode ranked;
	ibCompositionDescriptionMemory::WriteNode(ranked, composition);
	ibCompositionDescription back;
	ibCompositionDescriptionMemory::ReadNode(ranked, back);
	const ibFieldDescription* dayBack = back.m_selects.front().Find(wxT("Day"));
	ASSERT_NE(nullptr, dayBack);
	EXPECT_EQ(2, dayBack->m_periodRank);
	day->SayRole(ibBalanceRole::Moment, ibBalanceRole::Moment, 0);   // no number, the source's word — back to it
	EXPECT_FALSE(day->m_useRole);
}

// ⭐ A FIELD POINTS AT AN APPEARANCE — the platform's parameters, each ticked and given a value through one door
// (Say). Unticked is kept and not applied; unticked and emptied is forgotten, and an entry left saying nothing
// else is not stored. What is set survives the store.
TEST(CompositionFields, AnAppearanceKeepsWhatWasTickedThroughTheStore)
{
	const ibString format = wxT("en = 'NFD=2'; ru = 'NFD=3'");
	ibCompositionDescription composition;
	ibFieldDescription* field = ibFieldEntryForPath(composition.m_selects, wxT("Amount"));
	ASSERT_NE(nullptr, field);

	field->m_appearance.Say(ibAppearanceParameter::Format, true, ibStoreValue(ibValue(format)));
	EXPECT_EQ(format, ibStoredValue(ibAppearanceForPath(composition.m_selects, wxT("Amount"))
		.ValueInForce(ibAppearanceParameter::Format), nullptr).GetString());
	EXPECT_TRUE(ibAppearanceForPath(composition.m_selects, wxT("Qty")).IsEmpty());   // nobody spoke of it

	{
		ibDataNode node;
		ibCompositionDescriptionMemory::WriteNode(node, composition);
		ibCompositionDescription read;
		ibCompositionDescriptionMemory::ReadNode(node, read);
		EXPECT_EQ(composition.m_selects, read.m_selects);
	}

	field->m_appearance.Say(ibAppearanceParameter::Format, false, ibStoreValue(ibValue(format)));
	EXPECT_TRUE(field->m_appearance.ValueInForce(ibAppearanceParameter::Format).Fields().empty());
	EXPECT_NE(nullptr, field->m_appearance.Find(ibAppearanceParameter::Format));   // kept

	field->m_appearance.Say(ibAppearanceParameter::Format, false, ibDataNode());
	EXPECT_TRUE(field->m_appearance.IsEmpty());
	{
		ibDataNode node;
		ibCompositionDescriptionMemory::WriteNode(node, composition);
		ibCompositionDescription read;
		ibCompositionDescriptionMemory::ReadNode(node, read);
		EXPECT_TRUE(read.m_selects.empty());
	}
}

// ⭐⭐ THE OTHER SETTINGS TRAVEL WITH THE SETTING — the report's own and a node's alike, through the store, and
// a setting that says nothing writes nothing (Max, 2026-09-29: the page after Sort, on every node).
TEST(CompositionOtherSettings, AreKeptOnTheReportAndOnANodeThroughTheStore)
{
	ibCompositionDescription written;
	ibSettingsDescription& settings = written.m_variants[0].m_settings;
	settings.m_outputParameters.Say(ibOutputParameter::Theme, true, ibStoreValue(ibValue(ibString(wxT("Sea")))));
	settings.m_outputParameters.Say(ibOutputParameter::ShowParameters, true,
		ibStoreValue(ibValue(static_cast<int>(ibShowMode::Show))));

	ibOutputDescription output;
	ibLevelDescription level;
	level.m_settings.m_group.Append(wxT("Partner"));
	level.m_settings.m_outputParameters.Say(ibOutputParameter::Theme, true, ibStoreValue(ibValue(ibString(wxT("Sand")))));
	output.m_rowGroups.push_back(level);
	settings.m_structure.push_back(output);

	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, written));
	ibCompositionDescription read;
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(node, read));

	// EQUALITY IS HOW "MODIFIED" IS DECIDED — a part left out of it is a page that never saves.
	EXPECT_EQ(written.m_variants[0].m_settings, read.m_variants[0].m_settings);
	const ibOutputParametersDescription& back = read.m_variants[0].m_settings.m_outputParameters;
	EXPECT_EQ(wxT("Sea"), ibStoredValue(back.ValueInForce(ibOutputParameter::Theme), nullptr).GetString());
	EXPECT_EQ(static_cast<int>(ibShowMode::Show),
		ibStoredValue(back.ValueInForce(ibOutputParameter::ShowParameters), nullptr).GetInteger());
	EXPECT_FALSE(back.Says(ibOutputParameter::Title));   // nobody said it

	settings.m_outputParameters.Clear();
	settings.m_structure.clear();
	EXPECT_FALSE(settings.IsOk());   // …and a setting that says nothing is no setting at all
}

// ⭐⭐ INHERITED THE WAY A SORT IS: a node's own where it ticked one, else its output's, else the setting in force.
// An unticked word is kept and says nothing — the storey above answers.
TEST(CompositionOtherSettings, ANodeSaysItsOwnElseTheOutputElseTheSetting)
{
	ibDataDBComposer composer;
	ibSettingsDescription zeroth;
	zeroth.m_outputParameters.Say(ibOutputParameter::Theme, true, ibStoreValue(ibValue(ibString(wxT("Neutral")))));
	DeclareZeroth(composer, zeroth);

	ibDataComposer::Output& output = composer.Outputs().front();
	ibLevelDescription node;

	EXPECT_EQ(wxT("Neutral"), composer.OutputParameterFor(output, &node, ibOutputParameter::Theme).GetString());

	output.m_settings.m_outputParameters.Say(ibOutputParameter::Theme, true, ibStoreValue(ibValue(ibString(wxT("Sea")))));
	EXPECT_EQ(wxT("Sea"), composer.OutputParameterFor(output, &node, ibOutputParameter::Theme).GetString());

	node.m_settings.m_outputParameters.Say(ibOutputParameter::Theme, false, ibStoreValue(ibValue(ibString(wxT("Sand")))));
	EXPECT_EQ(wxT("Sea"), composer.OutputParameterFor(output, &node, ibOutputParameter::Theme).GetString());

	node.m_settings.m_outputParameters.Say(ibOutputParameter::Theme, true, ibStoreValue(ibValue(ibString(wxT("Sand")))));
	EXPECT_EQ(wxT("Sand"), ibString(composer.ThemeFor(output, &node).m_id));

	// A THEME NOBODY KNOWS PAINTS IN THE FIRST — the way a field that has gone still prints under its name.
	EXPECT_EQ(ibCompositionThemes().front(), &ibCompositionThemeById(wxT("NoSuchTheme")));
}

// ⭐ WHETHER A PART IS PRINTED — the mode said for it; said by nobody, or `Auto`, what the report does by itself.
TEST(CompositionOtherSettings, AutoIsWhatTheReportDoesByItself)
{
	const auto shown = [](ibShowMode mode, bool autoShown) {
		return ibDataComposer::IsShown(ibValue(static_cast<int>(mode)), autoShown);
	};
	for (const bool autoShown : { false, true }) {
		EXPECT_EQ(autoShown, ibDataComposer::IsShown(ibValue(), autoShown));
		EXPECT_EQ(autoShown, shown(ibShowMode::Auto, autoShown));
		EXPECT_TRUE(shown(ibShowMode::Show, autoShown));
		EXPECT_FALSE(shown(ibShowMode::Hide, autoShown));
	}
}

// ⭐ A VALUE THE STUDIO DECLARED READS BACK AS IT WAS WRITTEN — its text was written under `t`, the name the header
// gives the type, and a read finds the first field of a name: it came back reading as its type's id (2026-10-29).
TEST(CompositionParameters, ADeclaredValueIsKeptThroughTheStore)
{
	const ibGuid element(ibString(wxT("6f9619ff-8b86-d011-b42d-00cf4fc964ff")));
	const ibValue back = ibStoredValue(
		ibStoreValue(ibValue(new ibValuePredefined(ibAppMetaId(0, 1005), element, wxT("CatalogRef.Goods.Chair")))), nullptr);

	ibValuePredefined* declared = nullptr;
	ASSERT_TRUE(back.ConvertToValue(declared));
	EXPECT_EQ(wxT("CatalogRef.Goods.Chair"), back.GetString());
	EXPECT_EQ(ibAppMetaId(0, 1005), declared->GetMetaId());
	EXPECT_TRUE(element == declared->GetGuid());
}

// ⭐⭐ A CONDITIONAL APPEARANCE TRAVELS WITH THE SETTING — its condition, its fields and its appearance, a
// colour included (a colour packs itself since 2026-09-30).
TEST(CompositionConditionalAppearance, ARuleIsKeptThroughTheStore)
{
	ibCompositionDescription written;
	ibConditionalAppearanceRuleDescription rule;
	ibFilterDescription::Append(rule.m_condition.m_nodes, wxT("Amount"), ibComparisonKind_Less, ibStoreValue(ibValue(0)));
	rule.m_fields = { wxT("Amount") };
	rule.m_appearance.Say(ibAppearanceParameter::TextColour, true, ibStoreValue(ibValue(new ibValueColour(ibColour(0xC0, 0, 0)))));
	written.m_variants[0].m_settings.m_conditionalAppearance.m_rules.push_back(rule);

	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, written));
	ibCompositionDescription read;
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(node, read));

	EXPECT_EQ(written.m_variants[0].m_settings, read.m_variants[0].m_settings);
	const ibConditionalAppearanceDescription& back = read.m_variants[0].m_settings.m_conditionalAppearance;
	ASSERT_EQ(1u, back.m_rules.size());
	ibValue colour = ibStoredValue(back.m_rules[0].m_appearance.ValueInForce(ibAppearanceParameter::TextColour), nullptr);
	ibValueColour* asColour = nullptr;
	ASSERT_TRUE(colour.ConvertToValue(asColour) && asColour != nullptr);
	EXPECT_EQ(0xC0, asColour->m_colour.m_red);
}

// ⭐⭐ ONE ENGINE, READ IN THREE VALUES — a field the row does not carry is UNKNOWN, and the caller says what
// unknown means: a filter that hides shows the row, a rule that marks does not mark it. A switched-off line of
// an OR group decides nothing for the group.
TEST(CompositionConditionalAppearance, TheEngineReadsWhatItCannotSeeAsTheCallerSays)
{
	const ibValue amount(-5);
	const ibCompositionValueOf valueOf = [&amount](const ibString& path) -> const ibValue* {
		return path.IsSameAs(wxT("Amount"), false) ? &amount : nullptr;
	};

	ibFilterDescription below;
	ibFilterDescription::Append(below.m_nodes, wxT("Amount"), ibComparisonKind_Less, ibStoreValue(ibValue(0)));
	EXPECT_TRUE(ibCompositionCondition(below, nullptr).Holds(valueOf, nullptr, false));

	ibFilterDescription unseen;
	ibFilterDescription::Append(unseen.m_nodes, wxT("Qty"), ibComparisonKind_Greater, ibStoreValue(ibValue(0)));
	EXPECT_TRUE(ibCompositionCondition(unseen, nullptr).Holds(valueOf, nullptr, /*whenUnknown*/ true));
	EXPECT_FALSE(ibCompositionCondition(unseen, nullptr).Holds(valueOf, nullptr, /*whenUnknown*/ false));

	ibFilterDescription either;
	either.m_rootKind = ibFilterGroupKind_Or;
	ibFilterDescription::Append(either.m_nodes, wxT("Amount"), ibComparisonKind_Greater, ibStoreValue(ibValue(0)));
	ibFilterDescription::Append(either.m_nodes, wxT("Amount"), ibComparisonKind_Less, ibStoreValue(ibValue(-100))).m_use = false;
	EXPECT_FALSE(ibCompositionCondition(either, nullptr).Holds(valueOf, nullptr, true));

	EXPECT_TRUE(ibCompositionCondition(ibFilterDescription(), nullptr).Holds(valueOf, nullptr, false));   // no condition — always
}

// ⭐ A LIST IS READ HERE, AND A NULL IS NOT A VALUE — «in» holds on any value its operand lists (or on the operand
// itself where it lists nothing), and a column the row does not hold arrives as NULL (the fold's word for it) and is
// unknown: `<>` does not mark a heading that has no such field at all.
TEST(CompositionConditionalAppearance, AListIsReadHereAndANullIsNotAValue)
{
	const ibValue amount(3);
	const ibValue comment(ibValueTypes::TYPE_NULL);
	const ibCompositionValueOf valueOf = [&amount, &comment](const ibString& path) -> const ibValue* {
		if (path.IsSameAs(wxT("Amount"), false))
			return &amount;
		return path.IsSameAs(wxT("Comment"), false) ? &comment : nullptr;
	};

	ibFilterDescription inList;
	ibFilterDescription::Append(inList.m_nodes, wxT("Amount"), ibComparisonKind_In,
		ibStoreValue(ibValueListOf(ibValue(new ibValueArray({ ibValue(1), ibValue(3) })))));
	EXPECT_TRUE(ibCompositionCondition(inList, nullptr).Holds(valueOf, nullptr, false));

	ibFilterDescription inOne;
	ibFilterDescription::Append(inOne.m_nodes, wxT("Amount"), ibComparisonKind_In, ibStoreValue(ibValue(4)));
	EXPECT_FALSE(ibCompositionCondition(inOne, nullptr).Holds(valueOf, nullptr, true));

	// …«not in» is the other half of it, and a NULL is in neither.
	ibFilterDescription notInList;
	ibFilterDescription::Append(notInList.m_nodes, wxT("Amount"), ibComparisonKind_NotIn,
		ibStoreValue(ibValueListOf(ibValue(new ibValueArray({ ibValue(1), ibValue(3) })))));
	EXPECT_FALSE(ibCompositionCondition(notInList, nullptr).Holds(valueOf, nullptr, true));
	ibFilterDescription notInNull;
	ibFilterDescription::Append(notInNull.m_nodes, wxT("Comment"), ibComparisonKind_NotIn,
		ibStoreValue(ibValueListOf(ibValue(new ibValueArray({ ibValue(ibString(wxT("x"))) })))));
	EXPECT_FALSE(ibCompositionCondition(notInNull, nullptr).Holds(valueOf, nullptr, false));

	ibFilterDescription notX;
	ibFilterDescription::Append(notX.m_nodes, wxT("Comment"), ibComparisonKind_NotEqual, ibStoreValue(ibValue(ibString(wxT("x")))));
	EXPECT_FALSE(ibCompositionCondition(notX, nullptr).Holds(valueOf, nullptr, /*whenUnknown*/ false));
	EXPECT_TRUE(ibCompositionCondition(notX, nullptr).Holds(valueOf, nullptr, /*whenUnknown*/ true));
}

// ⭐ A LIST MEANS WHAT THE QUERY'S «IN» MEANS BY IT (ibQueryInValues): an empty value in it is a value to find, and a list
// of none holds for no row — the empties were dropped here, and a list of them alone found nothing the server found.
TEST(CompositionConditionalAppearance, AListIsOpenedAsTheQueryOpensIt)
{
	const ibValue blank{ ibString() };
	const ibCompositionValueOf valueOf = [&blank](const ibString& path) -> const ibValue* {
		return path.IsSameAs(wxT("Supplier"), false) ? &blank : nullptr;
	};
	const auto holds = [&valueOf](ibComparisonKind kind, const std::vector<ibValue>& values) {
		ibFilterDescription filter;
		ibFilterDescription::Append(filter.m_nodes, wxT("Supplier"), kind, ibStoreValue(ibValueListOf(ibValue(new ibValueArray(values)))));
		return ibCompositionCondition(filter, nullptr).Holds(valueOf, nullptr, false);
	};
	const std::vector<ibValue> withBlank = { ibValue(ibString()), ibValue(ibString(wxT("Grain"))) };
	EXPECT_TRUE(holds(ibComparisonKind_In, withBlank));
	EXPECT_FALSE(holds(ibComparisonKind_NotIn, withBlank));
	EXPECT_FALSE(holds(ibComparisonKind_In, {}));
	EXPECT_TRUE(holds(ibComparisonKind_NotIn, {}));
}

// ⭐ SEVERAL VALUES A SCRIPT GIVES AS AN ARRAY are kept as a value list, each with how it reads — a settings window opens a list, and showed
// an array by its type's name; one value is itself.
TEST(ComposerSettings, SeveralValuesOfAScriptAreAValueList)
{
	const ibValue kept = ibValueListOf(ibValue(new ibValueArray({ ibValue(ibString(wxT("Grain"))), ibValue(3) })));
	ibValueValueList* list = nullptr;
	ASSERT_TRUE(kept.ConvertToValue(list));
	EXPECT_EQ(list->GetString(), ibString(wxT("Grain; 3")));
	EXPECT_EQ(ibQueryInValues(kept).size(), 2u);
	EXPECT_TRUE(ibValueListOf(ibValue(3)) == ibValue(3));
}

// ⭐ EACH OF A LIST IS WHAT THE FIELD HOLDS — a setting with a value of another type among them is refused, as one value is;
// a list where one value is compared with is no value of the field.
TEST(ComposerSettings, EachOfAListIsOfTheFieldsType)
{
	const auto refused = [](ibComparisonKind kind, const std::vector<ibValue>& values) {
		ibSettingsDescription settings;
		ibFilterDescription::Append(settings.m_filter.m_nodes, wxT("Name"), kind,
			ibStoreValue(ibValueListOf(ibValue(new ibValueArray(values))))).m_left.m_type = ibTypeDescription(g_valueStringCLSID);
		try {
			ibValidateSettings(settings);
		}
		catch (const ibBackendException&) {
			return true;
		}
		return false;
	};
	const ibValue name(ibString(wxT("Grain"))), number(3);
	EXPECT_FALSE(refused(ibComparisonKind_In, { name, name }));
	EXPECT_FALSE(refused(ibComparisonKind_NotIn, {}));
	EXPECT_TRUE(refused(ibComparisonKind_In, { name, number }));
	EXPECT_TRUE(refused(ibComparisonKind_Equal, { name }));
	ibSettingsDescription array;   // …and an array is no list: what is given as one is made a list first (ibValueListOf)
	ibFilterDescription::Append(array.m_filter.m_nodes, wxT("Name"), ibComparisonKind_In, ibStoreValue(ibValue(new ibValueArray({ name })))).m_left.m_type = ibTypeDescription(g_valueStringCLSID);
	EXPECT_THROW(ibValidateSettings(array), ibBackendException);
}

// ⭐ «FILLED» ASKS WHETHER THERE IS A VALUE AT ALL — a NULL (a recorder of a kind without that attribute) and the empty
// value of its type are both "not filled", and that is an answer, not an unknown: `Supplier <> X OR Supplier not
// filled` holds on a row with no supplier, which `<>` alone never does (2026-09-30). A field the row does not carry at
// all stays unknown — «filled» asks the value, not whether the column exists.
TEST(CompositionConditionalAppearance, NotFilledHoldsOnANullAndOnAnEmptyValue)
{
	const ibValue none(ibValueTypes::TYPE_NULL), blank{ ibString() }, named(ibString(wxT("Grain")));   // braces: `blank(wxString())` declares a function
	const ibValue* supplier = &none;
	const ibCompositionValueOf valueOf = [&supplier](const ibString& path) -> const ibValue* {
		return path.IsSameAs(wxT("Supplier"), false) ? supplier : nullptr;
	};

	ibFilterDescription notFilled, filled, notXOrNone, elsewhere;
	ibFilterDescription::Append(notFilled.m_nodes, wxT("Supplier"), ibComparisonKind_NotFilled, ibDataNode());
	ibFilterDescription::Append(filled.m_nodes, wxT("Supplier"), ibComparisonKind_Filled, ibDataNode());
	notXOrNone.m_rootKind = ibFilterGroupKind_Or;
	ibFilterDescription::Append(notXOrNone.m_nodes, wxT("Supplier"), ibComparisonKind_NotEqual,
		ibStoreValue(ibValue(ibString(wxT("Sweets")))));
	ibFilterDescription::Append(notXOrNone.m_nodes, wxT("Supplier"), ibComparisonKind_NotFilled, ibDataNode());
	ibFilterDescription::Append(elsewhere.m_nodes, wxT("Comment"), ibComparisonKind_NotFilled, ibDataNode());

	for (const ibValue* held : { &none, &blank }) {
		supplier = held;
		EXPECT_TRUE(ibCompositionCondition(notFilled, nullptr).Holds(valueOf, nullptr, false));
		EXPECT_FALSE(ibCompositionCondition(filled, nullptr).Holds(valueOf, nullptr, true));
		EXPECT_TRUE(ibCompositionCondition(notXOrNone, nullptr).Holds(valueOf, nullptr, false));
	}
	supplier = &named;
	EXPECT_FALSE(ibCompositionCondition(notFilled, nullptr).Holds(valueOf, nullptr, true));
	EXPECT_TRUE(ibCompositionCondition(filled, nullptr).Holds(valueOf, nullptr, false));

	EXPECT_FALSE(ibCompositionCondition(elsewhere, nullptr).Holds(valueOf, nullptr, false));
	EXPECT_TRUE(ibCompositionCondition(elsewhere, nullptr).Holds(valueOf, nullptr, true));
}

// ⭐ A RULE'S FONT IS SAID PART BY PART — an italic rule and a bold one on one line make it bold AND italic, and what
// neither says (the size, the face) stays the cell's own: a whole font took a heading's bold and turned the report's
// 8pt into the system's 9 (2026-09-30, the run). (Built from parts, not from a wxFont: a font asked for its sizes
// wants a toolkit, and this suite runs without one.)
TEST(CompositionConditionalAppearance, AFontIsSaidPartByPart)
{
	ibCompositionAttr line;
	EXPECT_TRUE(line.IsDefault());

	ibCompositionAttr italic, bold;
	italic.m_font.m_style = ibFONTSTYLE_ITALIC;
	bold.m_font.m_weight = ibFONTWEIGHT_BOLD;
	EXPECT_FALSE(italic.IsDefault());

	line.Say(italic);
	line.Say(bold);
	EXPECT_EQ(ibFONTSTYLE_ITALIC, line.m_font.m_style);
	EXPECT_EQ(static_cast<int>(ibFONTWEIGHT_BOLD), line.m_font.m_weight);
	EXPECT_EQ(0, line.m_font.m_pointSize);     // not said — the cell's own size
	EXPECT_TRUE(line.m_font.m_face.IsEmpty()); // …and its own face
}

// ⭐ A STORED ALIGNMENT IS ASKED AS WHAT IT COMES BACK AS (2026-11-15): a stored value is made again by its class
// (ibStoredValue), an enumeration's member as the enumeration holding it — asked as a member, every list the rule
// dressed was refused («does not support this operation»).
TEST(CompositionConditionalAppearance, AStoredAlignmentIsReadBack)
{
	ibConditionalAppearanceDescription rules;
	ibConditionalAppearanceRuleDescription& rule = rules.m_rules.emplace_back();
	rule.m_appearance.Say(ibAppearanceParameter::HorizontalAlignment, true,
		ibStoreValue(ibValue::CreateEnumObject<ibValueEnumSpreadsheetHorizontalAlignment>(ibAlignmentHorz_Center)));

	const std::vector<ibCompositionRule> made = ibCompositionRulesOf(rules, nullptr);
	ASSERT_EQ(1u, made.size());
	EXPECT_EQ(static_cast<int>(ibAlignment_CenterHorizontal), made[0].m_attr.m_horizontalAlignment);
}

// ⭐ A FIELD IS READ AGAINST A FIELD OF THE SAME ROW, AND A SUBTREE AS THE CALLER READ IT — a table in memory has no
// server to answer `Amount > Limit` for it; «in hierarchy» is admitted by the scope the caller hands over
// (ibCompositionSubtreeOf), and with none handed over it is unknown. A scope over no catalog admits the named
// value alone — what «in hierarchy» of a flat list is.
TEST(CompositionConditionalAppearance, AFieldIsReadAgainstAFieldAndASubtreeAsTheCallerReadsIt)
{
	const ibValue amount(3), limit(2), account(ibString(wxT("60")));
	const ibCompositionValueOf valueOf = [&](const ibString& path) -> const ibValue* {
		if (path.IsSameAs(wxT("Amount"), false))
			return &amount;
		if (path.IsSameAs(wxT("Limit"), false))
			return &limit;
		return path.IsSameAs(wxT("Account"), false) ? &account : nullptr;
	};

	ibFilterDescription overLimit;
	ibFilterDescription::Append(overLimit.m_nodes, wxT("Amount"), ibComparisonKind_Greater, ibDataNode()).m_right.m_path = wxT("Limit");
	EXPECT_TRUE(ibCompositionCondition(overLimit, nullptr).Holds(valueOf, nullptr, false));

	ibFilterDescription under;
	ibFilterDescription::Append(under.m_nodes, wxT("Account"), ibComparisonKind_InHierarchy, ibStoreValue(ibValue(ibString(wxT("60")))));
	EXPECT_FALSE(ibCompositionCondition(under, nullptr).Holds(valueOf, nullptr, /*whenUnknown*/ false));   // nobody read the tree

	const ibQueryHierarchyScope flat(nullptr, ibTypeDescription(), { ibValue(ibString(wxT("60"))) }, ibQueryDimUnfold::Hierarchy);
	const ibCompositionSubtreeOf subtreeOf = [&flat](const ibString&, const ibValue&) { return &flat; };
	EXPECT_TRUE(ibCompositionCondition(under, nullptr).Holds(valueOf, subtreeOf, false));

	// …and its denial is read against the same subtree: with none read it is unknown as well, not true.
	ibFilterDescription notUnder;
	ibFilterDescription::Append(notUnder.m_nodes, wxT("Account"), ibComparisonKind_NotInListHierarchy,
		ibStoreValue(ibValueListOf(ibValue(new ibValueArray({ ibValue(ibString(wxT("60"))) })))));
	EXPECT_FALSE(ibCompositionCondition(notUnder, nullptr).Holds(valueOf, subtreeOf, true));
	EXPECT_FALSE(ibCompositionCondition(notUnder, nullptr).Holds(valueOf, nullptr, /*whenUnknown*/ false));

	ibFilterDescription elsewhere;
	ibFilterDescription::Append(elsewhere.m_nodes, wxT("Account"), ibComparisonKind_InHierarchy, ibStoreValue(ibValue(ibString(wxT("41")))));
	const ibQueryHierarchyScope other(nullptr, ibTypeDescription(), { ibValue(ibString(wxT("41"))) }, ibQueryDimUnfold::Hierarchy);
	EXPECT_FALSE(ibCompositionCondition(elsewhere, nullptr).Holds(valueOf,
		[&other](const ibString&, const ibValue&) { return &other; }, true));
}

// ⭐⭐ THE STOREYS PAINT OVER ONE ANOTHER — the setting's rule, then the output's, then the node's; a rule naming a
// field dresses that column, one naming none dresses the line. Made ready once for the output, read per line — and
// only the column a rule of its own held on keeps an attribute of its own.
TEST(CompositionConditionalAppearance, ADeeperSettingPaintsOverAndAFieldFindsItsColumn)
{
	ibDataDBComposer composer;
	ibSettingsDescription zeroth;
	ibConditionalAppearanceRuleDescription everyRow;
	everyRow.m_appearance.Say(ibAppearanceParameter::Text, true, ibStoreValue(ibValue(ibString(wxT("setting")))));
	zeroth.m_conditionalAppearance.m_rules.push_back(everyRow);
	DeclareZeroth(composer, zeroth);

	ibDataComposer::Output& output = composer.Outputs().front();
	ibLevelDescription node;
	ibConditionalAppearanceRuleDescription onAmount;
	onAmount.m_fields = { wxT("Amount") };
	onAmount.m_appearance.Say(ibAppearanceParameter::Text, true, ibStoreValue(ibValue(ibString(wxT("node")))));
	node.m_settings.m_conditionalAppearance.m_rules.push_back(onAmount);
	output.m_rowGroups.push_back(node);

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema(2);
	schema[0].m_name = wxT("Item");
	schema[1].m_name = wxT("Amount");
	const std::vector<ibValue> row = { ibValue(ibString(wxT("Sugar"))), ibValue(3) };

	const ibDataComposer::ConditionalAppearance appearance = composer.ConditionalAppearanceFor(output);
	ASSERT_FALSE(appearance.IsEmpty());
	ibCompositionLineAttr attr;
	ASSERT_TRUE(appearance.AttrFor(&output.m_rowGroups.back(), nullptr, schema, row, attr));
	EXPECT_EQ(wxT("setting"), attr.AttrOf(0).m_text.value_or(ibString()));
	EXPECT_EQ(wxT("node"), attr.AttrOf(1).m_text.value_or(ibString()));
	EXPECT_EQ(1u, attr.m_cells.size());
}

// ⭐ THE THREE SAID YES OR NO ARE READ AS EVERY PARAMETER IS (2026-12-21, #726, #261): a negative a rule marks is a
// colour on the cell whose value is one, made where the line's values are; a value not Visible says nothing; ReadOnly is
// carried for a table. Ticked with no value kept, each is Yes; a later rule's No undoes an earlier Yes.
TEST(CompositionConditionalAppearance, TheYesOrNoParametersAreReadAsEveryOneIs)
{
	ibDataDBComposer composer;
	ibSettingsDescription zeroth;
	ibConditionalAppearanceRuleDescription marked;
	marked.m_appearance.Say(ibAppearanceParameter::MarkNegative, true, ibDataNode());   // ticked, no value: Yes
	marked.m_appearance.Say(ibAppearanceParameter::ReadOnly, true, ibStoreValue(ibValue(true)));
	zeroth.m_conditionalAppearance.m_rules.push_back(marked);
	ibConditionalAppearanceRuleDescription hidden;
	hidden.m_fields = { wxT("Item") };
	hidden.m_appearance.Say(ibAppearanceParameter::Visible, true, ibStoreValue(ibValue(false)));
	zeroth.m_conditionalAppearance.m_rules.push_back(hidden);
	DeclareZeroth(composer, zeroth);
	ibDataComposer::Output& output = composer.Outputs().front();

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema(3);
	schema[0].m_name = wxT("Item");
	schema[1].m_name = wxT("Amount");
	schema[2].m_name = wxT("Balance");
	const ibDataComposer::ConditionalAppearance appearance = composer.ConditionalAppearanceFor(output);
	ibCompositionLineAttr attr;
	ASSERT_TRUE(appearance.AttrFor(nullptr, nullptr, schema, { ibValue(ibString(wxT("Sugar"))), ibValue(-3), ibValue(5) }, attr));

	EXPECT_EQ(ibCompositionAttr::NegativeColour(), attr.AttrOf(1).m_textColour);   // the negative, coloured
	EXPECT_FALSE(attr.AttrOf(2).m_textColour.IsOk());                               // …the positive, not
	EXPECT_TRUE(attr.AttrOf(2).IsReadOnly());                                       // the whole line's
	ibString text = wxT("not cleared");
	EXPECT_TRUE(attr.AttrOf(0).TextOf(ibValue(ibString(wxT("Sugar"))), text));
	EXPECT_TRUE(text.IsEmpty());                                                     // not Visible: nothing said
	EXPECT_TRUE(attr.AttrOf(1).IsVisible());

	ibCompositionAttr undone = attr.AttrOf(0);
	ibCompositionAttr yes;
	yes.m_visible = true;
	undone.Say(yes);
	EXPECT_TRUE(undone.IsVisible());
}

// ⭐ A FIELD THE HEADING HAS NOT ANSWERS NO CONDITION - neither filled nor not: the fold hands NULL for it, and "is not filled"
// painted every heading and the grand total (2026-12-30). A NULL of what the heading has is a value, and so it is on a
// record, which has every field.
TEST(CompositionConditionalAppearance, AFieldTheHeadingHasNotAnswersNoCondition)
{
	ibDataDBComposer composer;
	ibSettingsDescription zeroth;
	ibConditionalAppearanceRuleDescription rule;
	ibFilterDescription::Append(rule.m_condition.m_nodes, wxT("Supplier"), ibComparisonKind_NotFilled, ibDataNode());
	rule.m_appearance.Say(ibAppearanceParameter::Text, true, ibStoreValue(ibValue(ibString(wxT("marked")))));
	zeroth.m_conditionalAppearance.m_rules.push_back(rule);
	DeclareZeroth(composer, zeroth);

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema(1);
	schema[0].m_name = wxT("Supplier");
	const std::vector<ibValue> row = { ibValue(ibValueTypes::TYPE_NULL) };
	const std::vector<ibString> its = { wxT("Supplier") }, others = { wxT("Item") };
	const ibDataComposer::ConditionalAppearance appearance = composer.ConditionalAppearanceFor(composer.Outputs().front());
	ibCompositionLineAttr attr;
	EXPECT_FALSE(appearance.AttrFor(nullptr, &others, schema, row, attr));
	EXPECT_TRUE(appearance.AttrFor(nullptr, &its, schema, row, attr));
	EXPECT_TRUE(appearance.AttrFor(nullptr, nullptr, schema, row, attr)) << "a record";
}

// ⭐ A FIELD THROUGH A REFERENCE IS FOUND BY THE COLUMN IT IS READ AS — `Recorder.Supplier` comes back as
// `RecorderSupplier`; asked by its literal name it was never in the row, and its rule never held (2026-09-30).
TEST(CompositionConditionalAppearance, AFieldThroughAReferenceIsFoundByTheColumnItIsReadAs)
{
	ibDataDBComposer composer;
	ibSettingsDescription zeroth;
	ibConditionalAppearanceRuleDescription rule;
	ibFilterDescription::Append(rule.m_condition.m_nodes, wxT("Recorder.Supplier"), ibComparisonKind_Equal,
		ibStoreValue(ibValue(ibString(wxT("Grain")))));
	rule.m_appearance.Say(ibAppearanceParameter::Text, true, ibStoreValue(ibValue(ibString(wxT("marked")))));
	zeroth.m_conditionalAppearance.m_rules.push_back(rule);
	DeclareZeroth(composer, zeroth);
	ibDataComposer::Output& output = composer.Outputs().front();

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema(1);
	schema[0].m_name = wxT("RecorderSupplier");
	const ibDataComposer::ConditionalAppearance appearance = composer.ConditionalAppearanceFor(output);
	ibCompositionLineAttr attr;
	EXPECT_TRUE(appearance.AttrFor(nullptr, nullptr, schema, { ibValue(ibString(wxT("Grain"))) }, attr));
	EXPECT_FALSE(appearance.AttrFor(nullptr, nullptr, schema, { ibValue(ibString(wxT("Coffee"))) }, attr));
}

// ⭐⭐ A RENAME IS ONE WRITE, and everything that referred to the select BY ID still does. The name
// is what the select is rendered with; the id is what it IS.
//
// ⚠ WHAT THIS DOES NOT YET COVER: a path stored as TEXT still says the old name, because that text
// is what goes into the query. Closing that is its own arc — see RenameSelect.
TEST(CompositionFields, RenamingASelectKeepsEveryReferenceThatHoldsItsId)
{
	ibCompositionDescription composition;
	ibSelectDescription sales;
	sales.m_id   = ibSelectDescription::NewId();
	sales.m_name = wxT("Sales");
	ibFieldDescription qty;
	qty.m_path = wxT("Qty"); qty.m_useTitle = true; qty.m_title = wxT("Sold");
	sales.m_fields.push_back(qty);
	composition.m_selects.push_back(sales);

	ASSERT_TRUE(composition.RenameSelect(sales.m_id, wxT("Turnover")));

	EXPECT_EQ(wxT("Sold"), composition.TitleForPath(sales.m_id + wxT(".Qty")));   // by identity — unchanged
	EXPECT_EQ(wxT("Sold"), composition.TitleForPath(wxT("Turnover.Qty")));        // …and by the new word
	EXPECT_FALSE(composition.RenameSelect(ibSelectDescription::NewId(), wxT("Nobody")));
}

// ===========================================================================
//  13. A line switched off — kept, and not used
// ===========================================================================

// ⭐⭐ THE TICK READS BACK AS IT WAS WRITTEN, on every kind of line that carries one — and it is written only when off,
// so a record made before there was a tick reads back with everything on.
TEST(CompositionDescription, Use_RoundTripsOnEveryLine)
{
	ibSettingsDescription settings;
	settings.m_sort.Append(wxT("Date"), true);
	settings.m_sort.Append(wxT("Code"), true);
	settings.m_sort.m_lines[1].m_use = false;
	settings.m_group.Append(wxT("Warehouse"));
	settings.m_group.m_lines[0].m_use = false;
	settings.m_selected = Fields({ wxT("Code"), wxT("Description") });
	settings.m_selected[1].m_use = false;

	ibOutputDescription output;
	output.m_use = false;
	ibLevelDescription level;
	level.m_settings.m_group.Append(wxT("Partner"));
	level.m_use = false;
	output.m_rowGroups.push_back(level);
	settings.m_structure.push_back(output);

	ibDataNode node;
	ASSERT_TRUE(ibSettingsDescriptionMemory::WriteNode(node, settings));
	ibSettingsDescription read;
	ASSERT_TRUE(ibSettingsDescriptionMemory::ReadNode(node, read));

	EXPECT_EQ(settings, read);
	ASSERT_EQ(2u, read.m_sort.m_lines.size());
	EXPECT_TRUE(read.m_sort.m_lines[0].m_use);
	EXPECT_FALSE(read.m_sort.m_lines[1].m_use);
	ASSERT_EQ(1u, read.m_group.m_lines.size());
	EXPECT_FALSE(read.m_group.m_lines[0].m_use);
	ASSERT_EQ(2u, read.m_selected.size());
	EXPECT_TRUE(read.m_selected[0].m_use);
	EXPECT_FALSE(read.m_selected[1].m_use);
	ASSERT_EQ(1u, read.m_structure.size());
	EXPECT_FALSE(read.m_structure[0].m_use);
	ASSERT_EQ(1u, read.m_structure[0].m_rowGroups.size());
	EXPECT_FALSE(read.m_structure[0].m_rowGroups[0].m_use);
}

// …AND EQUALITY NOTICES IT — equality is how "modified" is decided, and a tick it did not see would never save.
TEST(CompositionDescription, Use_EqualityNoticesATick)
{
	ibSettingsDescription before;
	before.m_sort.Append(wxT("Date"), true);
	ibSettingsDescription after = before;
	after.m_sort.m_lines[0].m_use = false;
	EXPECT_FALSE(before == after);
}

// ⭐ A SORT OR GROUPING LINE SWITCHED OFF IS NOT IN FORCE — the doors every reader asks leave it out, the setting keeps it.
TEST(ComposerSettings, Use_ASwitchedOffSortOrGroupingLineIsNotInForce)
{
	ibSettingsDescription settings;
	settings.m_sort.Append(wxT("Date"), true);
	settings.m_sort.Append(wxT("Code"), true);
	settings.m_sort.m_lines[0].m_use = false;
	settings.m_group.Append(wxT("Warehouse"));
	settings.m_group.Append(wxT("Item"));
	settings.m_group.m_lines[1].m_use = false;

	ibDataDBComposer composer;
	DeclareZeroth(composer, settings);

	ASSERT_EQ(1u, composer.SortCount());
	ibString path; bool ascending = false;
	ASSERT_TRUE(composer.GetSortAt(0, path, ascending));
	EXPECT_EQ(wxT("Code"), path);
	EXPECT_EQ(2u, composer.GetCurrentSortDesc().m_lines.size()) << "the setting keeps the line";

	const ibGroupDescription group = composer.GetAvailableGroupDesc();
	ASSERT_EQ(1u, group.m_lines.size());
	EXPECT_EQ(wxT("Warehouse"), group.m_lines[0].m_path);
	EXPECT_EQ(2u, composer.GetCurrentGroupDesc().m_lines.size()) << "the setting keeps the line";
}

// ⭐ A SELECTED FIELD SWITCHED OFF IS NOT SHOWN, and an `Auto` switched off inherits nothing.
TEST(ComposerSettings, Use_ASwitchedOffSelectedRowIsNotShown)
{
	ibDataDBComposer composer;
	composer.CommonSelected() = Fields({ wxT("Code"), wxT("Description") });
	composer.CommonSelected()[1].m_use = false;

	std::vector<ibString> selected = ibSelectedPathsOf(composer.SelectedFor(composer.Outputs().front()));
	ASSERT_EQ(1u, selected.size());
	EXPECT_EQ(wxT("Code"), selected[0]);

	ibDataComposer::Output& output = composer.Outputs().front();
	output.m_selected = { ibSelectedFieldDescription::Auto(), ibSelectedFieldDescription::Field(wxT("Date")) };
	output.m_selected[0].m_use = false;
	selected = ibSelectedPathsOf(composer.SelectedFor(output));
	ASSERT_EQ(1u, selected.size());
	EXPECT_EQ(wxT("Date"), selected[0]);
}

// ⭐ AN OUTPUT SWITCHED OFF IS NOT READ — the lone one too, which an empty one would be.
TEST(ComposerSettings, Use_ASwitchedOffOutputIsNotRead)
{
	ibDataDBComposer composer;
	ASSERT_EQ(1u, composer.Outputs().size());
	composer.Outputs().front().m_use = false;
	EXPECT_FALSE(composer.Declares(composer.Outputs().front()));
}

// ⭐ A LEVEL SWITCHED OFF GOES FROM THE RUN WITH EVERYTHING UNDER IT; its sibling stays. A level whose every grouping
// line is switched off stays — as the detail records, as one whose lines were deleted.
TEST(ComposerSettings, Use_ASwitchedOffLevelGoesFromTheRun)
{
	ibOutputDescription output;
	ibLevelDescription partner;
	partner.m_settings.m_group.Append(wxT("Partner"));
	ibLevelDescription contract;
	contract.m_settings.m_group.Append(wxT("Contract"));
	partner.m_children.push_back(contract);
	partner.m_use = false;
	ibLevelDescription item;
	item.m_settings.m_group.Append(wxT("Item"));
	item.m_settings.m_group.m_lines[0].m_use = false;
	output.m_rowGroups = { partner, item };

	ibSettingsDescription settings;
	settings.m_structure.push_back(output);
	ibDataDBComposer composer;
	DeclareZeroth(composer, settings);
	composer.ApplyAvailableStructure();

	ASSERT_EQ(1u, composer.Outputs().size());
	const std::vector<ibDataComposer::GroupNode>& levels = composer.Outputs().front().m_rowGroups;
	ASSERT_EQ(1u, levels.size()) << "the level switched off went, with the one under it";
	EXPECT_TRUE(levels[0].m_settings.m_group.m_lines.empty()) << "its only line switched off — no grouping left";
	EXPECT_EQ(2u, composer.GetCurrentStructure().front().m_rowGroups.size()) << "the setting keeps both";
}

// A PARAMETER IS CALLED WHAT ITS AUTHOR CALLS IT, else by its name read out loud — and the title is kept with it.
TEST(CompositionSettings, AParameterKeepsItsTitle)
{
	ibCompositionDescription written;
	ibParameterDescription from, to;
	from.m_name = ibT("PeriodFrom");
	from.m_title = ibT("en = 'From the day'; uk = 'З дня'");
	to.m_name = ibT("PeriodTo");
	written.m_parameters = { from, to };

	ibDataNode node;
	ASSERT_TRUE(ibCompositionDescriptionMemory::WriteNode(node, written));
	ibCompositionDescription read;
	ASSERT_TRUE(ibCompositionDescriptionMemory::ReadNode(node, read));
	ASSERT_EQ(2u, read.m_parameters.size());
	EXPECT_EQ(from.m_title, read.m_parameters[0].GetTitle());
	EXPECT_EQ(ibString(ibT("Period To")), read.m_parameters[1].GetTitle());
	EXPECT_FALSE(read.m_parameters[0] == to);
}
