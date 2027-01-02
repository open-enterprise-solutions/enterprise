// A REPORT OVER A TABLE A FUNCTION MAKES - `FROM &Goods`, the parameter worked out by an expression that calls a function
// of the application and names the report's other parameters as the query does. The application is a real one in memory.
#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include <wx/init.h>

#include "backend/appData.h"
#include "backend/backend_composition.h"        // ibStoredValue
#include "backend/appHost.h"
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/scriptCheck.h"       // ibCheckExpression
#include "backend/compiler/scriptComplete.h"    // ibValueAtCaret - what the editor is told
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/query/queryConstructorModel.h"  // ibQueryParameterTypesOfText
#include "backend/session/session.h"
#include "backend/system/value/valueDataComposition.h"
#include "core/query/queryLexer.h"               // ibQueryLexer::ParamNames
#include "core/serialize/dataBuilder.h"          // ibDataNode - what a box says of itself
#include "core/spreadsheet/spreadsheetObject.h"
#include "framedSession.h"                       // KeyFrame, FramedSession - the frame a form is born against
#include "frmserver/visualView/ctrl/gridBox.h"   // ibValueGridBox - the box a report is shown in
#include "threadSpeaks.h"   // ThreadSpeaks - the language a number is read in

#include <future>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Expressions = std::vector<std::pair<ibString, ibString>>;   // a parameter's name, what it is worked out by

// WHAT THE TESTS OF A REPORT BUILT IN CODE CALL — each a function of the module, handing back what is to be looked at.
const wxChar* const s_built =
	wxT("function Filtered() Public { var r = Report(); r.Settings.Filter.Add(\"Quantity\", ComparisonKind.Greater, 10);\n")
	wxT("  r.Settings.Sort.Add(\"Item\", SortDirection.Descending); return r; }\n")
	// A filter is a tree: this one OR that one, and a line switched off is not asked.
	wxT("function Grouped() Public { var r = Report(); var g = r.Settings.Filter.AddGroup(FilterGroupKind.Or);\n")
	wxT("  g.Rows.Add(\"Quantity\", ComparisonKind.Equal, 10); g.Rows.Add(\"Item\", , \"Item 3\");\n")
	wxT("  r.Settings.Filter.Add(\"Quantity\", ComparisonKind.Equal, 20).Use = false; return r; }\n")
	// The word decides what stands across the field: a list, filled where it stands.
	wxT("function Listed() Public { var r = Report(); var c = r.Settings.Filter.Add(\"Item\", ComparisonKind.In);\n")
	wxT("  c.RightValue.Add(\"Item 1\"); c.RightValue.Add(\"Item 3\"); return r; }\n")
	// A line held goes on being that line while others come and go.
	wxT("function Held() Public { var r = Report(); var said = \"\";\n")
	wxT("  var a = r.Settings.Filter.Add(\"Quantity\", , 1); var b = r.Settings.Filter.Add(\"Quantity\", , 2); var c = r.Settings.Filter.Add(\"Item\", , \"x\");\n")
	wxT("  r.Settings.Filter.Delete(a); b.RightValue = 5; r.Settings.Filter.Move(c, -1); c.RightValue = \"y\";\n")
	wxT("  foreach (line in r.Settings.Filter) { said = said + line.LeftValue.Path + \"=\" + String(line.RightValue) + \";\"; }\n")
	wxT("  try { a.RightValue = 7; } except { said = said + \"refused\"; }\n")
	wxT("  said = said + \"|\" + String(r.Settings.Filter.Find(\"Item\").RightValue) + String(r.Settings.Filter.Find(\"Nobody\") == Undefined);\n")
	wxT("  r.Settings.Filter.Clear(); return said + String(r.Settings.Filter.Count()); }\n")
	// The levels of one output lie one under another; a table has them across the page too.
	wxT("function Tabled() Public { var r = Report(); r.Settings.Structure.Clear(); var t = r.Settings.Structure.Add(CompositionNodeKind.Table); t.Name = \"By size\";\n")
	wxT("  t.Rows.Add(CompositionNodeKind.Grouping, \"Item\"); t.Columns.Add(CompositionNodeKind.Grouping, \"Quantity\"); return r; }\n")
	wxT("function Told() Public { var r = Report(); var made = r.Settings.Structure.Find(\"Item\"); made.Settings.Structure.Add(CompositionNodeKind.DetailRecords); var said = \"\";\n")
	wxT("  var node = r.Settings.Structure[0]; while (node.Settings.Structure.Count() > 0) { node = node.Settings.Structure[0]; said = said + node.Field + \":\" + String(node.Kind == CompositionNodeKind.DetailRecords) + \";\"; }\n")
	wxT("  foreach (under in r.Settings.Structure[0].Settings.Structure) { said = said + under.Field + \"!\"; } try { made.Settings.Structure.Add(CompositionNodeKind.Grouping, \"Quantity\"); } except { said = said + \"one;\"; }\n")
	wxT("  try { made.Columns.Add(CompositionNodeKind.Grouping, \"Item\"); } except { said = said + \"no table;\"; }\n")
	wxT("  try { r.Settings.Structure.Add(CompositionNodeKind.Table).Settings.Structure.Count(); } except { said = said + \"across;\"; }\n")
	wxT("  made.Settings.Structure.Delete(0); said = said + String(made.Settings.Structure.Count()); r.Settings.Structure.Clear(); try { made.Use = False; } except { said = said + \";gone\"; } return said; }\n")
	// The setting taken from one report and given to another; the schema likewise.
	wxT("function Taken() Public { var given = Filtered(); var r = Report(); r.Settings = given.Settings; return r; }\n")
	wxT("function Copied() Public { var given = Filtered(); var r = New DataComposition; r.Schema = given.Schema; r.Settings = given.Settings; return r; }\n")
	wxT("function GivenUp() Public { var r = Filtered(); r.Settings = Undefined; return r; }\n")
	wxT("function Wrong() Public { var r = Report(); r.Filter.Add(\"Quantity\", 5, 1); return r; }\n")
	wxT("procedure Sell(t, item, manager, amount, cost) { var r = t.Add(); r.Item = item; r.Manager = manager; r.Amount = amount; r.Cost = cost; }\n")
	wxT("function Sales() Public { var text = New TypeDescription(\"String\", , , New QualifierString(20)); var t = New ValueTable; t.Columns.AddColumn(\"Item\", text); t.Columns.AddColumn(\"Manager\", text);\n")
	wxT("t.Columns.AddColumn(\"Amount\", New TypeDescription(\"Number\")); t.Columns.AddColumn(\"Cost\", New TypeDescription(\"Number\"));\n")
	wxT("Sell(t, \"Tea\", \"Ann\", 100, 50); Sell(t, \"Ink\", \"Ann\", 100, 75); Sell(t, \"Tea\", \"Bob\", 300, 150); Sell(t, \"Pen\", \"Bob\", 10, 12); return t; }\n")
	wxT("procedure Arrange(settings) { settings.SelectedFields.Add(\"Amount\"); settings.SelectedFields.Add(\"Profit\"); settings.SelectedFields.Add(\"Margin\");\n")
	wxT("settings.Filter.Add(\"Amount\", ComparisonKind.Greater, 0); settings.Sort.Add(\"Amount\", SortDirection.Descending);\n")
	wxT("var rule = settings.ConditionalAppearance.Add(\"Profit\"); rule.Filter.Add(\"Profit\", ComparisonKind.Less, 0); rule.Appearance.TextColour = New Colour(\"200,0,0\"); }\n")
	wxT("function SalesSchema() Public { var s = New CompositionSchema;\n")
	wxT("s.SetQueryText(\"SELECT T.Item AS Item, T.Manager AS Manager, T.Amount AS Amount, T.Cost AS Cost, T.Amount - T.Cost AS Profit FROM &Sales AS T WHERE T.Amount >= &Least\");\n")
	wxT("s.Parameters.Find(\"Sales\").Expression = \"Maker.Sales()\"; s.Parameters.Find(\"Least\").Value = 0; s.Fields.Find(\"Profit\").Title = \"Gross profit\";\n")
	wxT("s.Resources.Add(\"Amount\"); s.Resources.Add(\"Profit\"); s.Resources.Add(\"CASE WHEN SUM(Amount) = 0 THEN 0 ELSE SUM(Profit) * 100 / SUM(Amount) END\", , \"Margin\");\n")
	wxT("Arrange(s.DefaultSettings); s.DefaultSettings.Structure.Add(CompositionNodeKind.Grouping, \"Item\");\n")
	wxT("var m = s.Variants.Add(\"ByManager\", \"Sales by manager\").Settings; Arrange(m); m.Parameters.Add(\"Least\", 20);\n")
	wxT("m.Structure.Add(CompositionNodeKind.Grouping, \"Manager\").Settings.Structure.Add(CompositionNodeKind.Grouping, \"Item\", GroupKind.Elements);\n")
	wxT("var x = s.Variants.Add(\"Matrix\").Settings; Arrange(x); var table = x.Structure.Add(CompositionNodeKind.Table); table.Rows.Add(CompositionNodeKind.Grouping, \"Item\"); table.Columns.Add(CompositionNodeKind.Grouping, \"Manager\"); return s; }\n")
	wxT("function Opened() Public { return New DataComposition(SalesSchema()); }\n")
	wxT("function Chosen(r, name) { r.Variant = r.Schema.Variants.Find(name, \"Name\"); return r; }\n")
	wxT("function ByManager() Public { return Chosen(Opened(), \"ByManager\"); }\n")
	wxT("function Reread() Public { var r = ByManager(); r.SetParameter(\"Least\", 200); r.Settings.Filter.Add(\"Manager\", , \"Bob\"); return r; }\n")
	wxT("function Nested() Public { var r = ByManager(); var boss = r.Settings.Structure.Find(\"Manager\"); boss.Settings.Filter.Add(\"Amount\", ComparisonKind.Greater, 250);\n")
	wxT("  boss.Settings.OutputParameters.Theme = \"Sea\"; r.Settings.OutputParameters.ShowGrandTotal = ShowMode.Hide; r.Settings.OutputParameters.ShowFilter = ShowMode.Hide; return r; }\n")
	wxT("function Matrix() Public { return Chosen(Opened(), \"Matrix\"); }\n")
	wxT("function FirstOwn() Public { var s = SalesSchema(); s.DefaultSettings.Parameters.Add(\"Least\", 200); return New DataComposition(s); }\n")
	wxT("function Tree(settings, kind) { var either = settings.Filter.AddGroup(FilterGroupKind.Or); either.Rows.Add(\"Amount\", ComparisonKind.Greater, 250);\n")
	wxT("var neither = either.Rows.AddGroup(FilterGroupKind.Not); neither.Rows.Add(\"Item\", ComparisonKind.NotEqual, \"Pen\"); neither.Rows.Add(\"Cost\", kind, New CompositionField(\"Amount\")); return either; }\n")
	wxT("function Either() Public { var r = Opened(); Tree(r.Settings, ComparisonKind.Less); return r; }\n")
	wxT("function Walked() Public { var s = SalesSchema(); Tree(s.Variants.Find(\"ByManager\").Settings, ComparisonKind.Less); var said = \"\";\n")
	wxT("foreach (variant in s.Variants) { said = said + variant.Name + \":\" + String(variant.Settings.Filter.Count()) + \";\"; }\n")
	wxT("var line = s.Variants.Find(\"ByManager\").Settings.Filter.Find(\"Cost\"); said = said + String(line.RightValue) + \";\" + String(line.Kind == FilterNodeKind.Group) + \";\" + String(s.Variants.Find(\"ByManager\").Settings.Filter.Find(\"Nobody\") == Undefined);\n")
	wxT("foreach (field in s.Fields) { said = said + \";\" + field.Name; } said = said + \";\" + s.Fields.Find(\"Profit\").Title + \";\" + String(s.Parameters.Count()) + \";\" + String(s.Resources.Count()); return said; }\n")
	wxT("function Refused() Public { var s = SalesSchema(); var said = \"\";\n")
	wxT("try { s.SetQueryText(\"SELECT T.Item AS Item FROM Nowhere.Land AS T\"); said = said + \"read;\"; } except { said = said + \"query;\"; } said = said + String(s.Fields.Count()) + \";\";\n")
	wxT("try { s.DefaultSettings.Parameters.Add(\"Nobody\", 1); said = said + \"given;\"; } except { said = said + \"name;\"; }\n")
	wxT("try { s.DefaultSettings.Parameters.Add(\"Sales\", 1); said = said + \"given;\"; } except { said = said + \"expression;\"; }\n")
	wxT("try { s.Variants.Add(\"matrix\"); said = said + \"added;\"; } except { said = said + \"variant;\"; }\n")
	wxT("try { s.DefaultSettings.ConditionalAppearance.Add(\"Profit\").Appearance.TextColour = 5; said = said + \"drawn;\"; } except { said = said + \"colour;\"; } return said; }\n")
	wxT("function Kept() Public { var r = Reread(); var kept = New CompositionSettings(r.Settings); var other = Opened(); other.Settings = kept; other.Settings.Filter.Find(\"Manager\").RightValue = \"Ann\";\n")
	wxT("other.SetParameter(\"Least\", 20); return other; }\n")
	wxT("function Handed() Public { var s = SalesSchema(); s.Parameters.Find(\"Sales\").Expression = \"\"; var r = New DataComposition(s); r.SetParameter(\"Sales\", Sales()); return r; }\n")
	wxT("function Nothing() Public { var r = Opened(); r.Settings.Filter.Find(\"Amount\").RightValue = 100000; return r; }\n")
	wxT("function ComposedHere() Public { var r = Opened(); var d = New SpreadsheetDocument(); r.Compose(New CompositionSpreadsheetOutput(d)); return d.TableHeight; }\n")
	wxT("function ComposedByEvaluate() Public { return Evaluate(\"Maker.ComposedHere()\"); }\n")
	// …and read into tables: the lowest lines, the tree of them all, the figure over everything.
	wxT("function ReadInto(r) { var all = New Array; r.Compose(New CompositionTableOutput(all)); return all; }\n")
	wxT("function Read(r) { var t = New ValueTable; r.Compose(New CompositionTableOutput(t)); return t; }\n")
	// …given no target: a report grouped is a tree, one of detail records alone a table, one of several outputs an array of them.
	wxT("function Made(r) { var o = New CompositionTableOutput(); r.Compose(o); return o.Table; }\n")
	wxT("function MadeAll(r) { var o = New CompositionTableOutput(); r.Compose(o); return o.Output; }\n")
	wxT("function Detailed() { var r = Opened(); r.Settings.Structure.Clear(); r.Settings.Structure.Add(CompositionNodeKind.DetailRecords); r.Settings.SelectedFields.Add(\"Item\"); return r; }\n")
	// …figures with no field among them are one line, the report itself.
	wxT("function FiguresAlone() { var r = Opened(); r.Settings.Structure.Clear(); return r; }\n")
	wxT("function ReadAsItIs() Public { var two = MadeAll(TwoOutputs()); return String(Made(ByManager()).Rows.Count()) + \";\" + String(Made(Detailed()).Count()) + \";\"\n")
	wxT("+ String(two.Count()) + \";\" + String(two[1].Rows.Count()) + \";\" + String(ReadInto(Detailed())[0].Count()); }\n")
	wxT("function Lines(t) { var said = \"\"; foreach (row In t) { said = said + row.Manager + \" \" + row.Item + \" \" + String(row.Amount) + \";\"; } return said; }\n")
	wxT("function ReadAsTable() Public { var r = ByManager(); r.Settings.Filter.Add(\"Item\", , \"Tea\"); var all = ReadInto(r);\n")
	wxT("var t = New ValueTable; t.Columns.AddColumn(\"Old\", New TypeDescription(\"String\")); t.Add(); var output = New CompositionTableOutput(t); r.Compose(output);\n")
	wxT("return String(all.Count()) + \":\" + Lines(t) + String(all[0].Rows.Count()) + String(t.Total(\"Amount\") == output.Total(\"Amount\")) + \";\" + t.Columns[3].Caption; }\n")
	wxT("function Grown(r) { var tree = New ValueTree; r.Compose(New CompositionTableOutput(tree)); return tree; }\n")
	wxT("function ReadAsTree() Public { var said = \"\"; foreach (top In Grown(ByManager()).Rows) {\n")
	wxT("said = said + top.Manager + \" \" + String(top.Amount) + \"(\" + String(top.Rows.Count()) + \");\"; } return said; }\n")
	wxT("function ReadAcross() Public { var t = Read(Matrix()); var said = String(t.Count()) + \";\";\n")
	wxT("foreach (c In t.Columns) { said = said + c.Name + \"=\" + c.Caption + \";\"; } var tea = t.Find(\"Tea\", \"Item\"); return said + String(tea.Amount) + \"=\" + String(tea.Amount1) + \"+\" + String(tea.Amount2); }\n")
	wxT("function ReadTitled() Public { var s = SalesSchema(); var share = s.Resources.Find(\"Margin\", \"Name\"); share.Title = \"Share, %\"; share.Appearance.Format = \"NFD=1\";\n")
	wxT("var r = New DataComposition(s); var t = Read(r); return s.Resources[0].Title + \";\" + s.Resources[1].Title + \";\" + t.Columns[3].Caption; }\n")
	wxT("function Titled() Public { var s = SalesSchema(); var share = s.Resources.Find(\"Margin\", \"Name\"); share.Title = \"Share, %\"; share.Appearance.Format = \"NFD=1\"; return New DataComposition(s); }\n")
	// …what the program fixed stands whatever setting is put in force.
	wxT("function Fixed() Public { var r = Opened(); r.FixedSettings.Filter.Add(\"Manager\", , \"Bob\"); r.FixedSettings.Parameters.Add(\"Least\", 200); return Chosen(r, \"ByManager\"); }\n")
	wxT("function FixedTold() Public { var r = Fixed(); var said = r.Variant.Name + \";\"; r.SetParameter(\"Least\", 0); said = said + String(r.Settings.Filter.Count()) + \";\" + String(r.FixedSettings.Filter.Count()) + \";\";\n")
	wxT("try { r.FixedSettings.Structure.Count(); said = said + \"arranged;\"; } except { said = said + ErrorDescription() + \";\"; }\n")
	wxT("r.Settings.Filter.Add(\"Manager\", , \"Ann\"); said = said + String(Read(r).Count()) + \";\"; r.Settings = Undefined; said = said + Lines(Read(Fixed()));\n")
	wxT("r.FixedSettings = Undefined; return said + String(r.FixedSettings.Filter.Count()) + \";\" + String(Read(r).Count()); }\n")
	wxT("function FixedHeading() Public { var r = Opened(); r.FixedSettings.Filter.Add(\"Manager\", , \"Bob\"); var d = New SpreadsheetDocument(); r.Compose(New CompositionSpreadsheetOutput(d)); var said = \"\"; for (i = 0 To 3) { said = said + d.Area(i, 0).Value + \";\"; } return said; }\n")
	wxT("function ReadNothing() Public { var o = ReadInto(Nothing()); return String(o.Count()) + \";\" + String(o[0].Rows.Count()) + \";\" + String(Grown(Nothing()).Rows.Count()); }\n")
	wxT("function Refusal(r, output) { try { r.Compose(output); } except { return ErrorDescription(); } return \"\"; }\n")
	wxT("function TwoOutputs() { var r = ByManager(); r.Settings.Structure.Add(CompositionNodeKind.Grouping, \"Item\"); return r; }\n")
	wxT("function ReadSeveral() Public { var all = ReadInto(TwoOutputs()); return String(all.Count()) + \";\" + String(all[1].Columns.Count() < all[0].Columns.Count()); }\n")
	wxT("function RefusedSeveral() Public { return Refusal(TwoOutputs(), New CompositionTableOutput(New ValueTable)); }\n")
	wxT("function RefusedSheet() Public { return Refusal(ByManager(), New SpreadsheetDocument()); }\n")
	wxT("function RefusedTarget() Public { try { var o = New CompositionTableOutput(New SpreadsheetDocument()); } except { return ErrorDescription(); } return \"\"; }\n")
	wxT("function RefusedEmpty() Public { return Refusal(ByManager(), New CompositionSpreadsheetOutput()); }\n")
	// …a variant is given as it is added, a document by its verb; a text is neither.
	wxT("function GivenByObjects() Public { var s = SalesSchema(); var mine = s.Variants.Add(\"Mine\"); Arrange(mine.Settings); mine.Settings.Structure.Add(CompositionNodeKind.Grouping, \"Manager\");\n")
	wxT("var r = New DataComposition(s); r.Variant = mine; var said = r.Variant.Name + \";\"; var d = New SpreadsheetDocument(); var out = New CompositionSpreadsheetOutput; out.SetDocument(d); r.Compose(out);\n")
	wxT("said = said + String(out.Document.TableHeight == d.TableHeight && d.TableHeight > 0) + \";\"; r.Settings.Filter.Add(\"Manager\", , \"Bob\"); said = said + String(r.Variant == Undefined) + \";\";\n")
	wxT("try { r.Variant = \"Mine\"; said = said + \"text;\"; } except { said = said + String(Find(ErrorDescription(), \"Schema.Variants.Find\") > 0) + \";\"; }\n")
	wxT("var figures = New CompositionTableOutput; figures.SetTable(New ValueTable); r.Compose(figures); said = said + String(figures.Table.Count()) + String(figures.Output == Undefined) + \";\";\n")
	wxT("figures.SetOutput(New Array); r.Compose(figures); said = said + String(figures.Output.Count()) + String(figures.Table == Undefined) + \";\";\n")
	wxT("try { figures.SetTable(New Array); said = said + \"array;\"; } except { said = said + String(Find(ErrorDescription(), \"SetOutput\") > 0) + \";\"; }\n")
	wxT("try { figures.SetOutput(New ValueTable); said = said + \"table;\"; } except { said = said + String(Find(ErrorDescription(), \"SetTable\") > 0); } return said; }\n")
	// …whether anything was written into an output: nothing yet, and nothing found - under a heading printed all the same.
	wxT("function Emptied() Public { var sheet = New CompositionSpreadsheetOutput(New SpreadsheetDocument()); var figures = New CompositionTableOutput; var said = String(sheet.IsEmpty()) + String(figures.IsEmpty()) + \";\";\n")
	wxT("var across = Matrix(); across.Settings.Filter.Add(\"Amount\", ComparisonKind.Greater, 100000); var flat = Detailed(); flat.Settings.Filter.Add(\"Amount\", ComparisonKind.Greater, 100000);\n")
	wxT("var all = New Array; all.Add(Nothing()); all.Add(Opened()); all.Add(across); all.Add(Matrix()); all.Add(flat); all.Add(Detailed()); all.Add(FiguresAlone());\n")
	wxT("foreach (r In all) { said = said + String(r.Compose(sheet) && r.Compose(figures)) + String(sheet.Document.TableHeight > 0) + String(sheet.IsEmpty()) + String(figures.IsEmpty()) + \";\"; } return said; }\n")
	// …what a verb does not take is refused, and leaves nothing behind; a resource is a field or a formula the query takes.
	wxT("function Untaken() Public { var r = ByManager(); var s = r.Settings; var said = \"\"; var count = s.Sort.Count();\n")
	wxT("try { s.Sort.Add(\"Amount\", \"Descending\"); said = said + \"sorted;\"; } except { said = said + \"refused;\"; }\n")
	wxT("try { s.Structure.Add(CompositionNodeKind.Grouping, \"Item\", \"Hierarchy\"); said = said + \"grouped;\"; } except { said = said + \"refused;\"; }\n")
	wxT("try { s.Filter.AddGroup(\"Or\"); said = said + \"joined;\"; } except { said = said + \"refused;\"; }\n")
	wxT("return said + String(s.Sort.Count() == count) + String(s.Structure.Count()) + String(s.Filter.Count()); }\n")
	wxT("function Folded() Public { var s = SalesSchema(); var said = \"\"; s.Resources.Add(\"Cost\"); said = said + String(s.Resources.Find(\"Cost\", \"Name\").Function) + \";\";\n")
	wxT("s.Resources.Add(\"SUM(Cost) * 2\", , \"Twice\"); said = said + String(s.Resources.Find(\"Twice\", \"Name\").Function == Undefined) + \";\";\n")
	wxT("var count = s.Resources.Count(); try { s.Resources.Add(\"Cost * 2\", , \"Wrong\"); } except { said = said + \"refused;\"; } return said + String(s.Resources.Count() == count); }\n")
	wxT("function NothingDetailed() Public { var r = Detailed(); r.Settings.Filter.Add(\"Amount\", ComparisonKind.Greater, 100000); return Made(r).Count(); }\n")
	wxT("function Added(Val t) Public { var r = t.Add(); r.Item = \"New\"; return t; }\n")
	wxT("function Same(Val v) Public { return v; }\n")
	wxT("function Travelled() Public { var t = Sales(); var c = Added(t); var tree = New ValueTree; tree.Columns.AddColumn(\"Item\", New TypeDescription(\"String\"));\n")
	wxT("var top = tree.Rows.Add(); top.Item = \"Top\"; var under = top.Rows.Add(); under.Item = \"Under\"; var copy = Same(tree); under.Item = \"Changed\";\n")
	wxT("var deep = copy.Rows[0].Rows[0].Rows.Add(); deep.Item = \"Deep\";\n")
	wxT("return String(t.Count()) + \";\" + String(c.Count()) + \";\" + c[3].Manager + \";\" + String(c[0].Amount) + \";\" + copy.Rows[0].Item + \";\" + copy.Rows[0].Rows[0].Item + \";\" + String(copy.Rows[0].Rows.Count()) + \";\" + String(copy.Rows[0].Rows[0].Rows.Count()); }\n")
	wxT("function Settled() Public { return Filtered().Settings; }\n");

struct ReportParameters : ::testing::Test {

	void SetUp() override {
		if (m_wxInit.IsOk() && ibApplicationHost::IsEmpty()) {
			ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE);
			m_owns = !ibApplicationHost::IsEmpty();
		}
		ASSERT_TRUE(m_owns);
		m_cfg = std::make_unique<ibMetaDataApplicationFile>();
		auto* const module = dynamic_cast<ibValueMetaObjectSharedModule*>(
			m_cfg->CreateMetaObject(g_metaSharedModuleCLSID, m_cfg->GetRootMetaObject(), false));
		ASSERT_NE(module, nullptr);
		module->SetName(wxT("Maker"));
		module->SetModuleText(
			wxT("function Goods(first, last) Public {\n")
			wxT("  var t = New ValueTable; t.Columns.AddColumn(\"Item\"); t.Columns.AddColumn(\"Quantity\");\n")
			wxT("  var i = first; while (i <= last) { Add(t, \"Item \" + String(i), i * 10); i = i + 1; }\n")
			wxT("  return t;\n}\n")
			wxT("procedure Add(t, item, quantity) { var row = t.Add(); row.Item = item; row.Quantity = quantity; }\n")
			wxT("function Cleared() Public { var t = Goods(1, 9); t.Clear(); Add(t, \"one\", 5); return t; }\n")
			wxT("function Caught() Public { var t = Goods(1, 0);\n")
			wxT("  try { Raise(\"no stock\"); } except { Add(t, ErrorDescription(), 1); } return t; }\n")
			wxT("function Broken(x) Public { Raise(\"no goods \" + String(x)); return x; }\n")
			wxT("function Bare() Public { return New ValueTable; }\n")
			// A report built in code: the goods, 10, 20 and 30 of them.
			wxT("function Report() Public {\n")
			wxT("  var r = New DataComposition(\"SELECT T.Item AS Item, T.Quantity AS Quantity FROM &Goods AS T\");\n")
			wxT("  r.Schema.Parameters.Find(\"Goods\").Expression = \"Maker.Goods(1, 3)\";\n")
			wxT("  r.Schema.Resources.Add(\"Quantity\");\n")
			wxT("  r.Settings.Structure.Add(CompositionNodeKind.Grouping, \"Item\"); r.Settings.SelectedFields.Add(\"Quantity\");\n")
			wxT("  return r;\n}\n")
			+ ibString(s_built));
		ASSERT_TRUE(m_cfg->RunDatabase()) << "the application in memory did not run";
		m_session = std::make_shared<FramedSession>(wxT("report-parameters"), ibSessionKind::Workspace);
		m_frame = std::make_unique<KeyFrame>(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(m_session));
		m_session->Attach(m_frame.get());
		m_scope = std::make_unique<ibSessionScope>(m_session.get());
		ASSERT_NE(m_session->CreateRoot(m_cfg.get()), nullptr);
		ASSERT_TRUE(m_session->CompileRoot());
	}

	void TearDown() override {
		if (m_session != nullptr)
			m_session->ClearRoot();
		m_scope.reset();
		m_frame.reset();
		m_session.reset();
		if (m_cfg != nullptr)
			m_cfg->CloseDatabase();
		m_cfg.reset();
		// RunDatabase sets this thread's code style to the application's; the binary runs on in its own.
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (m_owns)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	// What a function of the module answers — called as code calls it: an expression of the root is a debugger's watch, where a
	// verb that changes something does nothing.
	ibValue Call(const wxChar* function) {
		ibValue module, answer;
		EXPECT_TRUE(m_session->EvaluateInRoot(wxT("Maker"), module)) << module.GetString();
		const long method = module.FindMethod(function);
		EXPECT_NE(method, wxNOT_FOUND) << ibString(function).ToStdString();
		module.CallAsFunc(method, answer, nullptr, 0);
		return answer;
	}

	// …and the rows of the report it built.
	ibString Built(const wxChar* function) {
		const ibValue answer = Call(function);
		ibValueDataComposition* report = nullptr;
		return answer.ConvertToValue(report) && report != nullptr ? Rows(ibValuePtr<ibValueDataComposition>(report)) : wxT("? ") + answer.GetString();
	}

	// The report's rows under its header, `a|b` a line - or why there are none.
	ibString Compose(const ibString& query, const Expressions& expressions) {
		ibCompositionDescription description;
		description.m_query = query;
		for (const auto& [name, expression] : expressions) {
			ibParameterDescription& parameter = description.m_parameters.emplace_back();
			parameter.m_name = name;
			parameter.m_expression = expression;
		}
		return Rows(ibValuePtr<ibValueDataComposition>(new ibValueDataComposition(description, m_cfg.get())));
	}

	ibString Rows(const ibValuePtr<ibValueDataComposition>& report) {
		ibString said;
		try {
			if (!report->Compose())
				return wxT("(not composed)");
			const ibSpreadsheetObject& sheet = *report->GetSpreadsheetDocument();
			for (int row = 0; row < sheet.GetNumberRows(); ++row) {
				ibString line;
				for (int col = 0; col < sheet.GetNumberCols(); ++col) {
					const ibString cell = sheet.GetCellValue(row, col);
					if (!cell.IsEmpty())   // …its depth told by spaces before it
						line << (line.IsEmpty() ? wxT("") : wxT("|")) << cell.Strip(ibString::both);
				}
				if (!line.IsEmpty())
					said << line << wxT("\n");
			}
		}
		catch (const ibCoreException& error) {
			said = wxT("! ") + error.GetErrorDescription();
		}
		return said;
	}

	wxInitializer                              m_wxInit;
	bool                                       m_owns = false;
	const short                                m_codeStyle = ibCompileCode::GetCodeStyle();
	std::unique_ptr<ibMetaDataApplicationFile> m_cfg;
	std::shared_ptr<FramedSession>             m_session;
	std::unique_ptr<KeyFrame>                  m_frame;
	std::unique_ptr<ibSessionScope>            m_scope;
};

const wxChar* const g_goods = wxT("SELECT T.Item AS Item, T.Quantity AS Quantity FROM &Goods AS T");

bool Says(const ibString& text, const wxChar* what) { return text.Find(what) != wxNOT_FOUND; }

} // namespace

// THE FUNCTION MAKES THE TABLE, THE QUERY READS IT. The query is described before the function is called, by the fields it
// reads of the table; it was refused there, "a source must be <Kind>.<Name>", and no such report could be composed.
TEST_F(ReportParameters, ATableAFunctionMakesIsRead) {
	const ibString said = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Goods(1, 2)") } });
	EXPECT_TRUE(Says(said, wxT("Item 1|10\nItem 2|20\n"))) << said.ToStdString();
}

// …NAMING THE OTHERS AS THE QUERY DOES, whatever order they stand in and though From and To are words of the script. The
// two nobody declared are declared by the expression that names them.
TEST_F(ReportParameters, AnExpressionTakesTheOthers) {
	const ibString said = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Goods(&From, &To)") },
		{ wxT("From"), wxT("&To - 1") }, { wxT("To"), wxT("4") } });
	EXPECT_TRUE(Says(said, wxT("Item 3|30\nItem 4|40\n"))) << said.ToStdString();

	ibCompositionDescription description;
	description.m_query = g_goods;
	ibParameterDescription& goods = description.m_parameters.emplace_back();
	goods.m_name = wxT("Goods");
	goods.m_expression = wxT("Maker.Goods(&From, ?(&From > 0 && &To > 0, &To, 1), \"&Text\")");
	ibSyncParameters(description, ibQueryLexer::ParamNames);
	ASSERT_EQ(description.m_parameters.size(), 3u);
	EXPECT_EQ(description.m_parameters[1].m_name, ibString(wxT("From")));
	EXPECT_EQ(description.m_parameters[2].m_name, ibString(wxT("To")));
	// …and one nobody has filled in goes with what named it: the expression rewritten, To is gone, and From, which has a title,
	// stays as if it had been added by hand - and is the expression's again as soon as it names it (Max, 2026-12-29).
	description.m_parameters[1].m_title = wxT("From the day");
	const auto rewrite = [&description](const wxChar* expression) {
		description.m_parameters.front().m_expression = expression;
		ibSyncParameters(description, ibQueryLexer::ParamNames);
	};
	rewrite(wxT("Maker.Goods(1, 2)"));
	ASSERT_EQ(description.m_parameters.size(), 2u);
	EXPECT_EQ(description.m_parameters[1].m_title, ibString(wxT("From the day")));
	EXPECT_FALSE(description.m_parameters[1].m_fromQuery) << "it can be taken away by hand";
	rewrite(wxT("Maker.Goods(&From, &To)"));
	ASSERT_EQ(description.m_parameters.size(), 3u);
	EXPECT_EQ(description.m_parameters[1].m_title, ibString(wxT("From the day")));
	EXPECT_TRUE(description.m_parameters[1].m_fromQuery);
	// So does one with an expression when the query names it no more, and with it what the expression names.
	description.m_query = wxT("SELECT 1 AS One");
	ibSyncParameters(description, ibQueryLexer::ParamNames);
	ASSERT_EQ(description.m_parameters.size(), 3u);
	EXPECT_FALSE(description.m_parameters[0].m_fromQuery);
	EXPECT_TRUE(description.m_parameters[2].m_fromQuery);
	// …and a type or a value is as much a word of somebody's as a title is.
	ibParameterDescription& to = description.m_parameters[2];
	to.m_value.SetValue(ibT("Value"), ibString(wxT("4")));
	rewrite(wxT("Maker.Goods(1, 2)"));
	ASSERT_EQ(description.m_parameters.size(), 3u);

	const ibString noted = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Goods(1, 1) // one") } });
	EXPECT_TRUE(Says(noted, wxT("Item 1|10"))) << noted.ToStdString();
}

// WHAT CANNOT BE WORKED OUT SAYS SO, under the parameter's name: a circle, a refusal of the function, what is no table.
TEST_F(ReportParameters, WhatCannotBeWorkedOutIsSaid) {
	const ibString circle = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Goods(&From, 3)") },
		{ wxT("From"), wxT("&To") }, { wxT("To"), wxT("&From") } });
	EXPECT_TRUE(Says(circle, wxT("'To'")) && Says(circle, wxT("'&From'"))) << circle.ToStdString();
	const ibString itself = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Goods(&Goods, 3)") } });
	EXPECT_TRUE(Says(itself, wxT("'&Goods'"))) << itself.ToStdString();
	const ibString broken = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Broken(&From)") }, { wxT("From"), wxT("7") } });
	EXPECT_TRUE(Says(broken, wxT("'Goods'")) && Says(broken, wxT("no goods 7")) && Says(broken, wxT("Maker"))) << broken.ToStdString();
	EXPECT_FALSE(ibBackendException::IsErrorOutputProcessing()) << "the failure went to the caller, and only that one";
	const ibString number = Compose(g_goods, { { wxT("Goods"), wxT("5") } });
	EXPECT_TRUE(Says(number, wxT("Goods")) && Says(number, wxT("ValueTable")) && Says(number, wxT("Number"))) << number.ToStdString();
	for (const wxChar* const given : { wxT("Maker.Bare()"), wxT("") }) {
		const ibString said = Compose(g_goods, { { wxT("Goods"), given } });
		EXPECT_TRUE(Says(said, wxT("'&Goods'"))) << said.ToStdString();
	}
	const ibString star = Compose(wxT("SELECT * FROM &Goods AS T"), { { wxT("Goods"), wxT("Maker.Goods(1, 2)") } });
	EXPECT_TRUE(Says(star, wxT("SELECT *"))) << star.ToStdString();
}

// THE FUNCTION RUNS AS ANY CODE OF THE APPLICATION: it clears its table and reads what it caught. An expression was worked
// out as a debugger's watch, where both do nothing and say nothing.
TEST_F(ReportParameters, TheFunctionRunsAsOrdinaryCode) {
	const ibString cleared = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Cleared()") } });
	EXPECT_TRUE(Says(cleared, wxT("one|5"))) << cleared.ToStdString();
	EXPECT_FALSE(Says(cleared, wxT("Item 1"))) << cleared.ToStdString();
	const ibString caught = Compose(g_goods, { { wxT("Goods"), wxT("Maker.Caught()") } });
	EXPECT_TRUE(Says(caught, wxT("no stock"))) << caught.ToStdString();
	// …and two expressions a letter's case apart are two: what is kept compiled is kept by the text as it is written.
	EXPECT_TRUE(Says(Compose(g_goods, { { wxT("Goods"), wxT("Maker.Broken(\"a\")") } }), wxT("no goods a")));
	EXPECT_TRUE(Says(Compose(g_goods, { { wxT("Goods"), wxT("Maker.Broken(\"A\")") } }), wxT("no goods A")));
}

// THE COMPOSE BUTTON'S ROAD: the read is rented and the rented thread has no runtime, so the parameters are worked out before
// it. No expression could be under the button, not `CurrentDate()`, while a schema run whole and a script's Compose answered.
TEST_F(ReportParameters, TheyAreWorkedOutBeforeTheReadIsRented) {
	ibCompositionDescription description;
	description.m_query = g_goods;
	ibParameterDescription& goods = description.m_parameters.emplace_back();
	goods.m_name = wxT("Goods");
	goods.m_expression = wxT("Maker.Goods(1, 2)");
	const ibValuePtr<ibValueDataComposition> report(new ibValueDataComposition(description, m_cfg.get()));

	std::promise<ibString> composed;
	const std::thread::id here = std::this_thread::get_id();
	bool elsewhere = false;
	report->SubmitFetchAsync([&] {
		elsewhere = std::this_thread::get_id() != here;
		try { composed.set_value(report->Compose() ? ibString() : ibString(wxT("(not composed)"))); }
		catch (const ibCoreException& error) { composed.set_value(error.GetErrorDescription()); }
	});
	EXPECT_EQ(composed.get_future().get(), ibString());
	EXPECT_TRUE(elsewhere) << "nothing was rented: the test proves nothing";
	EXPECT_EQ(report->GetSpreadsheetDocument()->GetCellValue(report->GetSpreadsheetDocument()->GetNumberRows() - 1, 1), ibString(wxT("20")));

	// …and what cannot be is refused before anything is rented.
	description.m_parameters.front().m_expression = wxT("Maker.Broken(7)");
	const ibValuePtr<ibValueDataComposition> broken(new ibValueDataComposition(description, m_cfg.get()));
	EXPECT_THROW(broken->SubmitFetchAsync([] { FAIL() << "a read was started"; }), ibCoreException);
}

// A FORM'S OWN FIELD GIVES A PARAMETER ITS VALUE: the reader's setting, so the settings window shows it, and the author's
// declaration stays as it was. One the report works out itself is refused - the expression would win, with nothing said.
TEST_F(ReportParameters, AFormGivesOneItsValue) {
	ibCompositionDescription description;
	description.m_query = g_goods;
	ibParameterDescription& goods = description.m_parameters.emplace_back();
	goods.m_name = wxT("Goods");
	goods.m_expression = wxT("Maker.Goods(1, &To)");
	ibParameterDescription& to = description.m_parameters.emplace_back();
	to.m_name = wxT("To");
	ibStoreValue(to.m_value, ibValue(1));
	const ibValuePtr<ibValueDataComposition> report(new ibValueDataComposition(description, m_cfg.get()));
	const auto last = [&report] {
		const ibSpreadsheetObject& sheet = *report->GetSpreadsheetDocument();
		return sheet.GetCellValue(sheet.GetNumberRows() - 1, 1);
	};
	ASSERT_TRUE(report->Compose());
	EXPECT_EQ(last(), ibString(wxT("10")));

	report->SetParameter(wxT("to"), ibValue(3));
	ASSERT_TRUE(report->Compose());
	EXPECT_EQ(last(), ibString(wxT("30")));
	const std::vector<ibParameterDescription> given = report->GetModelComposer().GetCurrentSettingsDesc().m_parameters;
	ASSERT_EQ(given.size(), 1u);
	EXPECT_EQ(given.front().m_name, ibString(wxT("To")));
	EXPECT_EQ(ibStoredValue(report->GetCompositionDesc().m_parameters.back().m_value, m_cfg.get()), ibValue(1));

	report->SetParameter(wxT("To"), ibValue(2));   // …and again: the same one, not a second
	EXPECT_EQ(report->GetModelComposer().GetCurrentSettingsDesc().m_parameters.size(), 1u);
	EXPECT_THROW(report->SetParameter(wxT("Goods"), ibValue(1)), ibCoreException);
	EXPECT_THROW(report->SetParameter(wxT("Till"), ibValue(1)), ibCoreException);
}

// WHY IT WAS NOT COMPOSED IS SAID BY THE BOX THAT SHOWS IT, over the sheet before it, and no longer than it is so.
TEST_F(ReportParameters, TheBoxSaysWhyItWasNotComposed) {
	const ibValuePtr<ibValueForm> form(new ibValueForm());
	ibValueGridBox* const box = dynamic_cast<ibValueGridBox*>(form->NewObject(g_controlGridBoxCLSID, form));
	ASSERT_NE(box, nullptr);
	namespace sheet = ibProtocol::ibForm::ibSpreadsheet;
	const auto said = [box](ibString& error) {
		ibDataNode state;
		box->OnUpdate(state, nullptr);
		error = state.GetValue<ibString>(sheet::Error);
		return static_cast<sheet::ibComposeState>(state.GetValue<std::int32_t>(sheet::ComposeState));
	};
	const auto report = [this](const wxChar* expression) {
		ibCompositionDescription description;
		description.m_query = g_goods;
		ibParameterDescription& goods = description.m_parameters.emplace_back();
		goods.m_name = wxT("Goods");
		goods.m_expression = expression;
		return ibValue(new ibValueDataComposition(description, m_cfg.get()));
	};

	ibString error;
	ASSERT_TRUE(box->SetControlValue(report(wxT("Maker.Broken(7)"))));
	EXPECT_EQ(said(error), sheet::ibComposeState::Composed) << "nothing was composed yet, and nothing refused";
	box->CallAsAction(ibSpreadsheetModelCommand_Compose, nullptr);
	EXPECT_EQ(said(error), sheet::ibComposeState::Refused);
	EXPECT_TRUE(Says(error, wxT("no goods 7"))) << error.ToStdString();
	EXPECT_TRUE(m_frame->m_message.IsEmpty()) << "a window over the whole program: " << m_frame->m_message.ToStdString();

	ASSERT_TRUE(box->SetControlValue(report(wxT("Maker.Goods(1, 2)"))));
	EXPECT_EQ(said(error), sheet::ibComposeState::Composed) << "another report: the refusal was the one before's";
	EXPECT_TRUE(error.IsEmpty()) << error.ToStdString();
}

// WHICH FIELDS THE TABLE HAS IS WHAT THE QUERY READS OF IT: folded, computed, nested, joined - a bare name of a join the
// table's where the source beside it has no such field - and put into a temporary table first.
TEST_F(ReportParameters, TheTableIsDescribedByWhatIsReadOfIt) {
	const Expressions goods = { { wxT("Goods"), wxT("Maker.Goods(1, 3)") }, { wxT("Others"), wxT("Maker.Goods(3, 5)") } };
	for (const wxChar* const query : {
		wxT("SELECT T.Item AS Item, SUM(T.Quantity) AS Quantity FROM &Goods AS T WHERE T.Quantity > 20 GROUP BY T.Item"),
		wxT("SELECT Item, Quantity FROM &Goods WHERE Quantity > 20"),
		wxT("SELECT Item, Quantity FROM &goods WHERE Quantity > 20"),
		wxT("SELECT N.Item AS Item, N.Quantity AS Quantity FROM (SELECT T.Item AS Item, T.Quantity AS Quantity FROM &Goods AS T WHERE T.Quantity > 20) AS N"),
		wxT("SELECT A.Item AS Item, B.Quantity AS Quantity FROM &Goods AS A INNER JOIN &Others AS B ON A.Item = B.Item"),
		wxT("SELECT A.Item AS Item, Quantity FROM &Goods AS A INNER JOIN (SELECT X.Item AS Name FROM &Others AS X) AS B ON A.Item = B.Name"),
		wxT("SELECT A.Item AS Item, Total FROM &Goods AS A INNER JOIN (SELECT X.Item AS Name, SUM(X.Quantity) AS Total FROM &Others AS X GROUP BY X.Item) AS B ON A.Item = B.Name"),
		wxT("SELECT A.Item AS Item, Total FROM &Goods AS A INNER JOIN (SELECT * FROM (SELECT X.Item AS Name, SUM(X.Quantity) AS Total FROM &Others AS X GROUP BY X.Item) AS Y) AS B ON A.Item = B.Name"),
		wxT("SELECT N.*, A.Quantity AS Quantity FROM &Goods AS A INNER JOIN (SELECT X.Item AS Item FROM &Others AS X) AS N ON A.Item = N.Item"),
		wxT("SELECT T.Item AS Item, T.Quantity AS Quantity INTO Made FROM &Goods AS T WHERE T.Quantity > 20; SELECT M.Item AS Item, M.Quantity AS Quantity FROM Made AS M"),
		wxT("SELECT CAST(T.Item AS String(50)) AS Item, CAST(T.Quantity AS Number(15, 2)) AS Quantity FROM &Goods AS T WHERE T.Quantity > 20") }) {
		const ibString said = Compose(query, goods);
		EXPECT_TRUE(Says(said, wxT("Item 3|30"))) << ibString(query).ToStdString() << "\n" << said.ToStdString();
		EXPECT_FALSE(Says(said, wxT("Item 1")) || Says(said, wxT("Item 5"))) << said.ToStdString();
	}
}

// THE PLACE SAYS THE TYPE, and the check reads an expression as the run does.
TEST_F(ReportParameters, ThePlaceSaysTheTypeAndTheCheckKnowsTheNames) {
	const auto types = ibQueryParameterTypesOfText(g_goods, m_cfg.get());
	ASSERT_EQ(types.count(wxT("Goods")), 1u);
	EXPECT_TRUE(types.at(wxT("Goods")).ContainType(g_valueTableCLSID));
	ibParameterDescription goods;
	goods.m_name = wxT("Goods");
	goods.m_type.AppendMetaType(ibValueTypes::TYPE_STRING);
	EXPECT_TRUE(ibParameterTypeOf(goods, types).ContainType(g_valueTableCLSID)) << "nothing else is read there";

	EXPECT_TRUE(ibCheckExpression(wxT("BegOfMonth(&From)"), m_cfg.get()).empty());
	EXPECT_FALSE(ibCheckExpression(wxT("BegOfMonth(&From) + Froom"), m_cfg.get()).empty());
	EXPECT_FALSE(ibCheckExpression(wxT("BegOfMonth(&From"), m_cfg.get()).empty());
}

// A REPORT IS BUILT IN CODE BY THE SCHEMA A WINDOW EDITS: the query, a parameter and its expression, what is counted, by what
// it is grouped, what is left out and in what order.
TEST_F(ReportParameters, AReportIsBuiltInCode) {
	const ibString plain = Built(wxT("Report"));
	EXPECT_TRUE(Says(plain, wxT("Item 1|10\nItem 2|20\nItem 3|30\n"))) << plain;
	EXPECT_TRUE(Says(plain, wxT("60"))) << "the resource is counted at every level: " << plain;
	const ibString filtered = Built(wxT("Filtered"));
	EXPECT_TRUE(Says(filtered, wxT("Item 3|30\nItem 2|20\n"))) << filtered;
	EXPECT_FALSE(Says(filtered, wxT("Item 1|10"))) << filtered;
	EXPECT_TRUE(Says(filtered, wxT("50"))) << filtered;
	const ibString table = Built(wxT("Tabled"));
	EXPECT_TRUE(Says(table, wxT("Item 2")) && Says(table, wxT("60"))) << table;
	EXPECT_EQ(Call(wxT("Told")).GetString(), ibString(wxT("Item:False;:True;Item!one;no table;across;0;gone")));
}

// ⭐ THE SCHEMA IS BUILT IN CODE WHOLE: a query read at once, a formula over folds, a default setting and named variants — each with
// levels, conditions, an order and a value of a parameter of its own, a table across the page, what stands out (Max, 2026-12-31).
TEST_F(ReportParameters, ASchemaIsBuiltInCodeWithItsVariants) {
	ThreadSpeaks english{ ibString() };   // whatever the machine speaks
	const ibString opened = Built(wxT("Opened"));
	EXPECT_TRUE(Says(opened, wxT("Tea|400|200|50\n"))) << opened;
	EXPECT_TRUE(Says(opened, wxT("Gross profit"))) << "a field is called as the schema calls it: " << opened;
	EXPECT_TRUE(Says(opened, wxT("Pen|10|-2|-20\n"))) << opened;
	const ibString managers = Built(wxT("ByManager"));
	EXPECT_TRUE(Says(managers, wxT("Bob|300|150|50\n")) && Says(managers, wxT("Ann|200|75|37.5\n"))) << managers;
	EXPECT_LT(managers.Find(wxT("Bob")), managers.Find(wxT("Ann"))) << managers;
	EXPECT_FALSE(Says(managers, wxT("Pen"))) << "the variant's own value of the parameter: " << managers;
	const ibString reread = Built(wxT("Reread"));
	EXPECT_TRUE(Says(reread, wxT("Bob|300|150|50\n")) && !Says(reread, wxT("Ann"))) << reread;
	const ibString nested = Built(wxT("Nested"));   // a grouping hides its own headings, and the printout has no totals under it
	EXPECT_TRUE(Says(nested, wxT("Bob|300|150|50\n")) && !Says(nested, wxT("Ann|")) && !Says(nested, wxT("500"))) << nested;
	const ibString matrix = Built(wxT("Matrix"));
	EXPECT_TRUE(Says(matrix, wxT("Ann")) && Says(matrix, wxT("Bob")) && Says(matrix, wxT("Tea"))) << matrix;
	EXPECT_FALSE(Says(Built(wxT("FirstOwn")), wxT("Ink"))) << "the first variant has values of its own too, though nobody chose it by name";
	const ibString handed = Built(wxT("Handed"));   // the table itself given to the parameter, not a function that makes it
	EXPECT_TRUE(Says(handed, wxT("Tea|400|200|50\n")) && Says(handed, wxT("Pen|10|-2|-20\n"))) << handed;
	const ibString nothing = Built(wxT("Nothing"));   // no row met the filter: an empty report, a share of nothing in it and no refusal
	EXPECT_TRUE(!Says(nothing, wxT("!")) && !Says(nothing, wxT("Tea"))) << nothing;
	const ibString kept = Built(wxT("Kept"));
	EXPECT_TRUE(Says(kept, wxT("Ann|200|75|37.5\n")) && !Says(kept, wxT("Bob|"))) << kept;
}

// ⭐ A REPORT IS COMPOSED BY THE CODE OF A MODULE — a mailing's, a job's — with its parameters worked out by their expressions, as the
// window composes it: a function made in an expression counted its frames one short, and every such report was refused there.
TEST_F(ReportParameters, AModuleComposesAReportWhoseParameterIsWorkedOut) {
	EXPECT_GT(Call(wxT("ComposedHere")).GetInteger(), 4);
	EXPECT_GT(Call(wxT("ComposedByEvaluate")).GetInteger(), 4);
}

// …AND BY ITS OWN FORM, whose module stands under the report's, and that one under the application: the module between is a frame too,
// and was passed over uncounted — every report a form composes, its parameter worked out by a shared module, was refused (2027-01-02).
TEST_F(ReportParameters, AFormUnderTheReportsModuleComposesIt) {
	const std::shared_ptr<ibProcUnit> root = m_session->GetManagerModule()->GetProcUnit();
	ASSERT_NE(root, nullptr);
	ibCompileCode ofReport(wxT("report"), wxT("memory"), false);
	ofReport.SetParent(root->GetByteCode());
	ASSERT_TRUE(ofReport.Compile(wxT("var kept Public; kept = 1;")));
	ibCompileCode ofForm(wxT("form"), wxT("memory"), false);
	ofForm.SetParent(ofReport.m_cByteCode);
	ASSERT_TRUE(ofForm.Compile(wxT("var begins; var ends;\n")
		wxT("function Give() { var r = Maker.Report(); var d = New SpreadsheetDocument(); r.Compose(New CompositionSpreadsheetOutput(d)); return d.TableHeight; }\n")
		wxT("function Opened() Public { return Give(); }\n")));

	const auto report = std::make_shared<ibProcUnit>(), form = std::make_shared<ibProcUnit>();
	report->SetParent(root.get());
	form->SetParent(report.get());
	ibValue height;
	try {
		ibByteBinder reportBinder = ofReport.CreateBinder(), formBinder = ofForm.CreateBinder();
		report->Execute(ofReport.m_cByteCode, reportBinder);
		form->Execute(ofForm.m_cByteCode, formBinder);
		ASSERT_TRUE(form->CallAsFunc(wxT("Opened"), height));
	}
	catch (const ibCoreException& error) {
		FAIL() << error.GetErrorDescription();
	}
	EXPECT_GT(height.GetInteger(), 3);
}

// A WORD COMPLETED AFTER A LINE A VERB ANSWERED WITH — the editor is told what the line has, and nothing is added for its sake:
// `node = settings.Structure.Add(…)` and `node.` offered nothing, so a grouping under a grouping was written from memory.
TEST_F(ReportParameters, ALineAVerbAnswersWithIsKnownToTheEditor) {
	const auto typeAfter = [](const wxChar* chain) {
		const ibString text = ibString(wxT("schema = New CompositionSchema; settings = schema.DefaultSettings;\n")
			wxT("node = settings.Structure.Add(CompositionNodeKind.Grouping, \"Item\");\n")
			wxT("under = node.Settings.Structure.Add(CompositionNodeKind.Grouping, \"Manager\");\n")
			wxT("rule = settings.ConditionalAppearance.Add(\"Amount\"); variant = schema.Variants.Add(\"One\");\n")) + chain;
		std::vector<ibCaretValue> values;
		return ibValueAtCaret(text, static_cast<unsigned int>(text.length()), nullptr, values) && !values.empty()
			? values.front().m_value.GetClassName() : ibString(wxT("nothing"));
	};
	EXPECT_EQ(typeAfter(wxT("under.Settings.")), ibString(wxT("CompositionSettings")));
	EXPECT_EQ(typeAfter(wxT("under.Settings.Filter.")), ibString(wxT("CompositionFilter")));
	EXPECT_EQ(typeAfter(wxT("rule.Appearance.")), ibString(wxT("CompositionAppearance")));
	EXPECT_EQ(typeAfter(wxT("schema.Resources.Add(\"Amount\").Appearance.")), ibString(wxT("CompositionAppearance")));
	EXPECT_EQ(typeAfter(wxT("variant.Settings.Structure.")), ibString(wxT("CompositionStructure")));
}

// A TABLE AND A TREE TRAVEL WITH THEIR ROWS, as an array does: what is given to a parameter, copied for `Val`, sent to a job is written
// down whole and read back. They had no form to be written in, and each of those was refused, or found out at the reading.
TEST_F(ReportParameters, ATableAndATreeTravelWithTheirRows) {
	EXPECT_EQ(Call(wxT("Travelled")).GetString(), ibString(wxT("4;5;Bob;100;Top;Under;1;1"))) << "a row put under one read back stands there alone: its parent's key is new";
}

// A VERB THAT IS GIVEN WHAT IT DOES NOT TAKE SAYS SO — a word where an enumeration stands sorted the other way, grouped by elements and
// joined by And, with nothing said — and the setting is as it was before it.
TEST_F(ReportParameters, WhatAVerbDoesNotTakeIsRefused) {
	EXPECT_EQ(Call(wxT("Untaken")).GetString(), ibString(wxT("refused;refused;refused;True11")));
	EXPECT_EQ(Call(wxT("GivenByObjects")).GetString(), ibString(wxT("Mine;True;True;True;1True;1True;True;True")));
	EXPECT_EQ(Call(wxT("Emptied")).GetString(), ibString(wxT("TrueTrue;TrueTrueTrueTrue;TrueTrueFalseFalse;TrueTrueTrueTrue;TrueTrueFalseFalse;TrueTrueTrueTrue;TrueTrueFalseFalse;TrueTrueFalseFalse;")));
	EXPECT_EQ(Call(wxT("Folded")).GetString(), ibString(wxT("Sum;True;refused;True")));
}

// …a condition is walked, found inside the groups, and compares a field with a field.
// WHAT A REPORT IS COMPOSED TO HOLDS THE TARGET: a table is filled with the lowest lines, so that a column added up is the report's own
// total, whatever it held before; a tree with all of them, under their headings; an array with every output, as it is.
TEST_F(ReportParameters, AReportIsReadIntoTables) {
	EXPECT_EQ(Call(wxT("ReadAsTable")).GetString(), ibString(wxT("1:Bob Tea 300;Ann Tea 100;2True;Gross profit")));
	EXPECT_EQ(Call(wxT("ReadAsTree")).GetString(), ibString(wxT("Bob 300(1);Ann 200(2);")));
	EXPECT_EQ(Call(wxT("ReadNothing")).GetString(), ibString(wxT("1;0;0")));
	EXPECT_EQ(Call(wxT("ReadSeveral")).GetString(), ibString(wxT("2;True")));
	EXPECT_EQ(Call(wxT("NothingDetailed")).GetInteger(), 0) << "the line over everything is no record";
	EXPECT_EQ(Call(wxT("ReadAsItIs")).GetString(), ibString(wxT("2;4;2;2;4"))) << "a grouping makes a tree, the detail records alone are a table";
	EXPECT_TRUE(Says(Call(wxT("RefusedSeveral")).GetString(), wxT("Array"))) << Call(wxT("RefusedSeveral")).GetString();
	EXPECT_TRUE(Says(Call(wxT("RefusedSheet")).GetString(), wxT("New CompositionSpreadsheetOutput(sheet)")));
	EXPECT_TRUE(Says(Call(wxT("RefusedTarget")).GetString(), wxT("SpreadsheetDocument")));
	EXPECT_TRUE(Says(Call(wxT("RefusedEmpty")).GetString(), wxT("SetDocument")));
}

// WHAT THE PROGRAM FIXED STANDS WHATEVER THE READER CHOOSES: a condition of its own beside theirs, on the same field as well - both
// are asked - and a parameter theirs does not change. The variant in force is still that variant.
TEST_F(ReportParameters, WhatTheProgramFixedStandsUnderEverySetting) {
	const ibString fixed = Built(wxT("Fixed"));
	EXPECT_TRUE(Says(fixed, wxT("Bob|300|150|50\n")) && !Says(fixed, wxT("Ann|")) && !Says(fixed, wxT("Pen|"))) << fixed;
	EXPECT_EQ(Call(wxT("FixedTold")).GetString(), ibString(wxT("ByManager;1;1;'Structure' is not a member of CompositionSettings;0;Bob Tea 300;0;3")));
	const ibString heading = Call(wxT("FixedHeading")).GetString();
	EXPECT_NE(heading.Find(wxT("Bob")), ibNOT_FOUND) << "a report says what it was narrowed by: " << heading;
}

// …AND A FILTER JOINED BY OR IS NARROWED BY A CONDITION FROM OUTSIDE, not offered it as an alternative.
TEST_F(ReportParameters, AScopeNarrowsAFilterJoinedByOr) {
	ibDataDBComposer composer;
	ibSettingsDescription settings;
	settings.m_filter.m_rootKind = ibFilterGroupKind_Or;
	settings.m_filter.Append(wxT("Item"), ibComparisonKind_Equal, ibStoreValue(ibValue(ibString(wxT("Tea")))));
	settings.m_filter.Append(wxT("Item"), ibComparisonKind_Equal, ibStoreValue(ibValue(ibString(wxT("Ink")))));
	composer.SetUserSettingsDesc(settings);
	ibFilterDescription searched;
	searched.Append(wxT("Manager"), ibComparisonKind_Equal, ibStoreValue(ibValue(ibString(wxT("Bob")))));
	composer.ScopeTo(searched.m_nodes.front());
	const ibFilterDescription scoped = composer.GetScopedFilterDesc();
	EXPECT_EQ(scoped.m_rootKind, ibFilterGroupKind_And);
	ASSERT_EQ(scoped.m_nodes.size(), 2u);
	EXPECT_EQ(scoped.m_nodes[0].m_groupKind, ibFilterGroupKind_Or);
	EXPECT_EQ(scoped.m_nodes[0].m_children.size(), 2u);
}

// A FORMULA IS TITLED AND FORMATTED ON ITS OWN LINE - by the name it goes by, as a field is; a resource that folds a field shows the field's.
TEST_F(ReportParameters, AFormulaHasATitleAndAFormat) {
	ThreadSpeaks english{ ibString() };   // whatever the machine speaks
	EXPECT_EQ(Call(wxT("ReadTitled")).GetString(), ibString(wxT("Amount;Gross profit;Share, %")));
	const ibString sheet = Built(wxT("Titled"));
	EXPECT_TRUE(Says(sheet, wxT("Tea|400|200|50.0\n"))) << sheet;
}

// …A CROSS TABLE AS WELL: a column for every value the columns were made of, after the row's own figures.
TEST_F(ReportParameters, ACrossTableIsReadWithAColumnForEveryValue) {
	const ibString across = Call(wxT("ReadAcross")).GetString();
	EXPECT_EQ(across, ibString(wxT("3;Item=Item;Amount=Amount;Profit=Gross profit;Margin=Margin;")
		wxT("Amount1=Ann, Amount;Profit1=Ann, Gross profit;Margin1=Ann, Margin;Amount2=Bob, Amount;Profit2=Bob, Gross profit;Margin2=Bob, Margin;400=100+300"))) << static_cast<const char*>(across.utf8_str().data());
	const ibString sheet = Built(wxT("Matrix"));
	EXPECT_LT(sheet.Find(wxT("Ann")), sheet.Find(wxT("Bob"))) << "the columns stand as the sheet prints them";
}

TEST_F(ReportParameters, TheConditionsOfAVariantAreWalkedAndFound) {
	EXPECT_EQ(Call(wxT("Walked")).GetString(),
		ibString(wxT(":1;ByManager:2;Matrix:1;Amount;False;True;Item;Manager;Amount;Cost;Profit;Gross profit;2;3")));
	const ibString either = Built(wxT("Either"));
	EXPECT_TRUE(Says(either, wxT("Tea|300")) && Says(either, wxT("Pen|10")) && !Says(either, wxT("Ink"))) << either;
	EXPECT_TRUE(Says(either, wxT("(Amount")) && Says(either, wxT("(Item"))) << "the heading says a group too, one inside the other: " << either;
	EXPECT_EQ(Call(wxT("Refused")).GetString(), ibString(wxT("query;5;name;expression;variant;colour;")));
}

// WHAT THE PLATFORM CAN SAY OF A LOOK AND OF A PRINTOUT, a script can say too: a parameter added to either list has its name here.
TEST_F(ReportParameters, EveryParameterOfALookAndAPrintoutHasItsName) {
	const auto named = [](ibValue& set) { return static_cast<size_t>(set.GetNProps()); };
	ibValue settings = Call(wxT("SalesSchema"));
	ASSERT_TRUE(settings.GetPropVal(settings.FindProp(wxT("DefaultSettings")), settings));
	ibValue printed, rules, rule, look;
	ASSERT_TRUE(settings.GetPropVal(settings.FindProp(wxT("OutputParameters")), printed));
	EXPECT_EQ(named(printed), ibOutputParameters(ibOutputParameterScope::Report).size());
	ASSERT_TRUE(settings.GetPropVal(settings.FindProp(wxT("ConditionalAppearance")), rules));
	ASSERT_TRUE(rules.GetAt(ibValue(0), rule));
	ASSERT_TRUE(rule.GetPropVal(rule.FindProp(wxT("Appearance")), look));
	EXPECT_EQ(named(look), ibAppearanceParameters().size());
}

// …AND THE BOX SHOWS WHAT CODE COMPOSED: Refresh from the form's module gives the report another sheet and tells nobody.
TEST_F(ReportParameters, TheBoxShowsWhatCodeComposed) {
	const ibValuePtr<ibValueForm> form(new ibValueForm());
	ibValueGridBox* const box = dynamic_cast<ibValueGridBox*>(form->NewObject(g_controlGridBoxCLSID, form));
	ASSERT_NE(box, nullptr);
	ibValue report = Call(wxT("Opened"));
	ASSERT_TRUE(box->SetControlValue(report));
	const auto rows = [box] {
		ibDataNode state, response;
		box->OnUpdate(state, nullptr);
		box->Fetch(ibDataNode(), response);
		return response.GetValue<std::int32_t>(ibProtocol::ibForm::ibSpreadsheet::Rows);
	};
	const std::int32_t before = rows();
	report.CallAsProc(report.FindMethod(wxT("Refresh")), nullptr, 0);
	EXPECT_GT(rows(), before);
}

// …the filter whole: its groups, its lists, the lines held while others come and go.
TEST_F(ReportParameters, AFilterIsATreeOfLines) {
	const ibString grouped = Built(wxT("Grouped"));
	EXPECT_TRUE(Says(grouped, wxT("Item 1|10\nItem 3|30\n"))) << grouped;
	const ibString listed = Built(wxT("Listed"));
	EXPECT_TRUE(Says(listed, wxT("Item 1|10\nItem 3|30\n"))) << listed;
	const ibString held = Call(wxT("Held")).GetString();
	EXPECT_TRUE(held.StartsWith(wxT("Item=y;Quantity=5;"))) << held;
	EXPECT_TRUE(Says(held, wxT("refused"))) << "the line taken away says so: " << held;
	EXPECT_TRUE(Says(held, wxT("|y"))) << "found by its field: " << held;
	EXPECT_TRUE(held.EndsWith(wxT("0"))) << held;
	ibValue wrong;
	EXPECT_FALSE(m_session->EvaluateInRoot(wxT("Maker.Wrong()"), wrong)) << "5 is no kind of comparison";
}

// …and the setting is a value: given to another report, given up, packed and read back.
TEST_F(ReportParameters, ASettingIsAValue) {
	const ibString filtered = Built(wxT("Filtered"));
	EXPECT_EQ(Built(wxT("Taken")), filtered);
	EXPECT_EQ(Built(wxT("Copied")), filtered);
	EXPECT_FALSE(Says(Built(wxT("GivenUp")), wxT("Item 3|30\nItem 2|20\n"))) << "the order was the setting's";

	const ibValue settled = Call(wxT("Settled"));
	ibDataNode packed;
	ASSERT_TRUE(settled.Serialize(packed));
	EXPECT_TRUE(ibStoredValue(packed, m_cfg.get()) == settled);
}
