////////////////////////////////////////////////////////////////////////////
//	Description : RUN A COMPOSITION SCHEMA - see composeRunSchema.h for why
//	              this runs on the application side and not in the studio,
//	              and for what crosses the wire to get here.
////////////////////////////////////////////////////////////////////////////

#include "backend/composition/composeRunSchema.h"

#include "backend/composition/composeEvaluate.h"   // a parameter WORKED OUT where the data is

#include "backend/backend_composition.h"
#include "backend/metadataApplication.h"
#include "backend/composition/dataComposer.h"                 // ibDataDBComposer - the composer this builds
#include "backend/composition/drivers/tableComposeDriver.h"   // ...and the two readers of its walk
#include "backend/appData.h"                                  // GetJobManager - who lends the thread
#include "backend/job/jobManager.h"                           // ...and the rented read itself
#include "backend/session/session.h"                          // the root module a parameter evaluates against
#include "backend/moduleManager/moduleManager.h"              // ...which is where its ProcUnit lives
#include "backend/compiler/procUnit.h"                        // ...and Evaluate itself
#include "backend/compiler/procUnitState.h"                   // GetCurrentRunContext - the caller's own frame
#include "backend/compiler/procContext.h"                     // ibRunContext - the frame it is given
#include "backend/system/value/valueType.h"                   // AdjustValue - the declared type wins
#include "backend/query/queryConstructorModel.h"              // ibQueryParameterTypesOfText - a parameter's type by its place
#include "backend/system/value/valueDataComposition.h"        // ibComposeSpreadsheet - the composer onto a sheet
#include "core/query/queryLexer.h"                         // ibQueryLexer::ParamNames - the text declares its parameters
#include "core/stringUtils.h"                              // IsSameAs - how this tree compares a NAME
#include "core/spreadsheet/sheetFormat.h"                   // ibSheetFormatFor - a file's format is its name's
#include "core/spreadsheet/spreadsheetObject.h"             // ...and the sheet it writes

#include <algorithm>
#include <map>
#include <memory>
#include <sstream>

namespace {

// The refusals here are read by an ASSISTANT rather than shown in somebody's window, so they are not
// run through the translation macro - the same choice every MCP description makes, for the same
// reason: one wording, and it is the wording the caller was written against.
#define ibComposeText(text) ibString(ibT(text))

// ⭐⭐ A FIGURE TRAVELS AS MORE THAN ITS SPELLING. Everything in this family writes values as text,
// which is right when a person reads them and wrong here: this exists to COMPARE numbers, and a
// number rendered to a string has already lost its exactness and its type. So a value carries what
// it IS - the number, the date, the flag - and `text` beside them, for reading: the cell as the
// report's sheet writes it (ibComposedDriverBase::ColumnText), so what a person sees and what is
// answered here are one. It was the value's own spelling, and whether a Format was in force could not
// be told from the answer (2026-12-26).
//
// A reference carries neither: what identifies it is not text at all. Its presentation is what a
// person sees, so that is what travels, and anything needing the identity asks the schema for the
// column instead (docs/private/reference-key-metaid.md - the name carries the name, the id carries the
// object).
ibDataValue ValueEntry(const ibValue& value, const ibString& text)
{
	std::shared_ptr<ibDataNode> out = std::make_shared<ibDataNode>();
	out->SetValue(ibT("text"), text);
	switch (value.GetType()) {
	case ibValueTypes::TYPE_NUMBER:  out->AddField(ibT("number"), ibDataValue::Number(value.GetNumber())); break;
	case ibValueTypes::TYPE_BOOLEAN: out->AddField(ibT("bool"),   ibDataValue::Bool(value.GetBoolean())); break;
	case ibValueTypes::TYPE_DATE:    out->AddField(ibT("date"),   ibDataValue::Date(value.GetDate())); break;
	case ibValueTypes::TYPE_NULL:    out->SetValue(ibT("null"),   true); break;
	default: break;   // a reference, an enum, a composite - the presentation is what there is
	}
	return ibDataValue::Child(out);
}

// ...and back, for a parameter somebody states.
//
// 🛑⭐⭐ THIS IS AN IDENTITY, NOT A CONVERSION TABLE, and the difference is the whole design (Max,
// 2026-09-06: *"make it so they only have to be CONNECTED afterwards, not written for each case"*).
// What is here is the four kinds JSON HAS, each becoming the value it already is — a closed set that
// will not grow, because JSON will not gain a kind.
//
// ⛔ WHAT MUST NOT BE ADDED HERE is a case that CONVERTS: string-to-date, number-to-date,
// bool-to-string. That is the table which grows without end, and every pair somebody has not written
// yet fails by producing an empty value — silently, and looking exactly like an answer. One such
// branch existed for an hour and made a report say 0 at every date.
//
// A value that has to survive as a PARTICULAR type does not come this way at all: it comes PACKED,
// and `ibStoredValue` unpacks it. That is the platform's own serialiser, it already knows every
// value there is, and a new type reaches it by being connected there rather than by being written
// again here.
ibValue ValueFrom(const ibDataValue& given)
{
	switch (given.Kind()) {
	case ibDataKind::String: return ibValue(given.AsString());
	case ibDataKind::Number: return ibValue(given.AsNumber());
	case ibDataKind::Bool:   return ibValue(given.AsBool());
	case ibDataKind::Date:   return ibValue(given.AsDate());
	default: return ibValue();
	}
}

// ⭐⭐ EVALUATE AGAINST THE SESSION'S ROOT MODULE — the one thing a caller cannot do for itself
// before sending, and the reason a computed parameter has to be settled HERE.
//
// A caller can state any literal it knows: a number, a date, a flag, a string. What it cannot state
// is anything that has to be WORKED OUT where the data is — today's date as this session reckons it,
// a rate looked up in a register, a catalogue item found by its code. Those are not values a sender
// has; they are values a runtime produces. So the third road exists for exactly them, and in a
// studio it would have nothing to evaluate against.
//
// NO FRAME OF OUR OWN — the root module's is borrowed. A run context is a frame descriptor: it
// carries the ProcUnit whose bytecode the expression is compiled against, which is what "attached to
// the root" means.
//
// ⭐ THE HELPER MOVED OUT — composeEvaluate.{h,cpp}, beside this file. It stood here file-local and
// again as a static in valueDataComposition.cpp, each with a note pointing at the other, and the
// two had already drifted: that one knew the studio's edit manager and this one did not. One
// home, one answer.

// --- what a driver accumulated, as a node --------------------------------------------------------

ibDataValue NodeEntry(const ibComposedDriverBase& driver, const ibComposedNode& node)
{
	std::shared_ptr<ibDataNode> out = std::make_shared<ibDataNode>();
	out->SetValue(ibT("level"), (std::int32_t)node.m_level);
	if (node.m_indent != 0)
		out->SetValue(ibT("indent"), (std::int32_t)node.m_indent);
	out->SetValue(ibT("heading"), node.m_isHeading);
	// The fold's fact and the output's promise - two questions, and a reader checking whether a
	// report adds up wants the first; one deciding whether to offer an expander wants the second.
	if (node.m_hasChildren)
		out->SetValue(ibT("hasChildren"), node.m_hasChildren);
	if (node.m_showsWhatIsUnder)
		out->SetValue(ibT("showsWhatIsUnder"), node.m_showsWhatIsUnder);

	std::vector<ibDataValue> values;
	values.reserve(node.m_values.size());
	for (size_t i = 0; i < node.m_values.size(); ++i)
		values.push_back(ValueEntry(node.m_values[i], driver.ColumnText(i, node)));
	out->AddField(ibT("values"), ibDataValue::Array(values));

	// ⭐⭐ WHERE IT STOOD. Without this a figure is a number nobody can place: the walk emits one node
	// at a time and carries the position in a cursor of its own, so the address has to travel WITH
	// the figure or it is gone. In a cross-table it is half the answer - a cell is the row's
	// headings AND the column's value.
	if (!node.m_path.empty()) {
		std::vector<ibDataValue> path;
		path.reserve(node.m_path.size());
		for (const std::vector<ibValue>& step : node.m_path) {
			std::vector<ibDataValue> stepValues;
			stepValues.reserve(step.size());
			for (size_t i = 0; i < step.size(); ++i)
				stepValues.push_back(ValueEntry(step[i], driver.ColumnText(i, step[i])));
			path.push_back(ibDataValue::Array(stepValues));
		}
		out->AddField(ibT("path"), ibDataValue::Array(path));
	}
	return ibDataValue::Child(out);
}

ibDataValue ColumnEntry(const ibComposedColumn& column)
{
	std::shared_ptr<ibDataNode> out = std::make_shared<ibDataNode>();
	// Three different things, and not interchangeable: the title is what a person reads, the name is
	// what a script says, the id is what a value is keyed by - and an aggregate or a dot-walk has no
	// source column at all, so it answers with its alias and no id.
	out->SetValue(ibT("title"), column.m_title);
	if (!column.m_name.IsEmpty() && column.m_name != column.m_title)
		out->SetValue(ibT("name"), column.m_name);
	if (!column.m_alias.IsEmpty())
		out->SetValue(ibT("alias"), column.m_alias);
	if (column.m_hasId)
		out->SetValue(ibT("id"), column.m_id);
	return ibDataValue::Child(out);
}

void WriteColumns(ibDataNode& into, const ibComposedDriverBase& driver)
{
	std::vector<ibDataValue> columns;
	columns.reserve(driver.Columns().size());
	for (const ibComposedColumn& c : driver.Columns())
		columns.push_back(ColumnEntry(c));
	into.AddField(ibT("columns"), ibDataValue::Array(columns));
}

// ⭐ AN ANSWER IS READ, so at most this many rows of an output travel back - and of a cross table, the cells under
// them. A journal of postings over a year composed into 121 MB (2026-12-17): past the 64 MB a message may be, the
// socket to the application closed, and nobody could have read it whole anyway. The whole report is `file`'s.
constexpr std::size_t kAnsweredLines = 1000;

// Writes the first `most` of them; answers how many it left out.
std::size_t WriteNodes(ibDataNode& into, const ibString& field, const ibComposedDriverBase& driver,
	const std::vector<ibComposedNode>& nodes, std::size_t most = kAnsweredLines)
{
	const std::size_t written = std::min(nodes.size(), most);
	std::vector<ibDataValue> out;
	out.reserve(written);
	for (std::size_t i = 0; i < written; ++i)
		out.push_back(NodeEntry(driver, nodes[i]));
	into.AddField(field, ibDataValue::Array(out));
	return nodes.size() - written;
}

}   // namespace

bool ibComposeRunSchema::Run(const ibDataNode& request, ibDataNode& result, ibString& refusal)
{
	if (activeMetaData == nullptr || !activeMetaData->IsOpen()) {
		refusal = ibComposeText("No application is open here, so there is nothing to "
			"compose against.");
		return false;
	}

	// ⭐ THE SCHEMA ARRIVED; NOTHING IS LOOKED UP. What the studio resolved - which composer, which
	// variant, whose saved setting - was resolved where the application and the settings live. This
	// end is handed the answer, which is why there is no metaobject and no settings table in sight.
	//
	// `activeMetaData` is still needed, and only for the setting's own VALUES: a filter's right-hand
	// side may be a reference or an enum member, and those live in an application's registry rather
	// than in the node. The read keeps them packed; the composer restores them against the
	// application it is given below.
	auto schemaNode = request.FindChild(kComposeSchema);
	if (!schemaNode) {
		refusal = ibComposeText("No schema came with the request. Nothing was composed.");
		return false;
	}

	ibCompositionDescription description;
	if (!ibCompositionDescriptionMemory::ReadNode(*schemaNode, description)) {
		refusal = ibComposeText("The schema that arrived could not be read as a composition.");
		return false;
	}

	// ⚠ A COMPOSER WITH NO SOURCE ANSWERS NOTHING, and saying so beats running an empty walk and
	// reporting no rows: those read identically and mean opposite things.
	if (!description.IsOk()) {
		refusal = ibComposeText("The schema has no source to read - neither a query nor a main table.");
		return false;
	}

	// ⭐ A FILE, WHEN ONE IS ASKED FOR — refused before anything is read when nothing here writes its kind.
	const ibString fileName = request.GetValue<ibString>(kComposeFile);
	const ibSheetFormat* const format = fileName.IsEmpty() ? nullptr : ibSheetFormatFor(fileName);
	if (!fileName.IsEmpty() && (format == nullptr || !format->CanWrite())) {
		refusal = ibString::Format(ibComposeText("Nothing here writes '%s'. These can be written: %s."),
			fileName, ibSheetFormatSaveExtensions());
		return false;
	}

	// ⭐ THE TEXT DECLARES ITS PARAMETERS HERE TOO. A report's list follows its query — `&Month` in the
	// text IS a parameter called Month (ibSyncParameters, run whenever a report's text is set) — and a
	// schema handed over whole never passed through that door. So its query named a parameter the run
	// did not know: a stated Month was neither applied nor refused, and the engine answered "parameter
	// '&Month' is not set" (2026-09-10). For a report's own schema this changes nothing: its list
	// already follows the same text.
	ibDataDBComposer composer;
	composer.SetMetaData(activeMetaData);
	ibSyncParameters(description, ibQueryLexer::ParamNames);
	if (description.HasQuery())
		composer.FromText(description.m_query);

	// ⚠ THE ORDER IS NOT ARBITRARY, and the authority for it is the runtime's own setup: resources
	// and selects first, then the settings, and the STRUCTURE of the outputs LAST - the settings
	// rebuild the grouping ladder from a flat list of lines, and a flat list cannot say "one level of
	// two fields", nor "a second output", nor "an axis of columns".
	composer.ClearResources();
	for (const ibResourceDescription& resource : description.m_resources)
		composer.Resource(resource);   // whole — its name and its area with it
	composer.Selects()        = description.m_selects;
	composer.CommonSelected() = description.m_selected;
	composer.LoadVariants(description.m_variants);

	// ⭐ THE SETTINGS SECTION AS IT WAS CHOSEN. The studio folded the author's variant and whoever's
	// saved setting into one section before sending it, so there is one thing to apply and no order
	// to get wrong on this side.
	if (auto settingsNode = request.FindChild(kComposeSettings)) {
		ibSettingsDescription settings;
		if (!ibSettingsDescriptionMemory::ReadNode(*settingsNode, settings)) {
			refusal = ibComposeText("The settings that arrived could not be read.");
			return false;
		}
		composer.SetUserSettingsDesc(settings);
	}

	// ⭐⭐ THE PARAMETERS ARE SETTLED HERE, AND THAT IS WHY THIS RUNS WHERE IT DOES. A parameter is one
	// of three things and only the last one needs anything: a value the caller stated, a value the
	// schema stored, or an EXPRESSION — and an expression needs a runtime to evaluate against. In a
	// studio there is none, which is exactly the case that used to answer "true, produced nothing"
	// and look like a parameter that legitimately evaluated to empty.
	//
	// ⭐ AND A CALLER MAY SEND AN EXPRESSION OF ITS OWN (Max, 2026-09-06: *"it should still be able to
	// construct computed parameters — you want the current date in a query, you just make a computed
	// parameter"*). So a field under `parameters` is read two ways: a scalar is a VALUE, and a child
	// carrying `expression` is computed here, where `CurrentDate()` means something.
	//
	// 🛑 THIS IS A SECOND ROAD, marked rather than hidden: ibValueDataComposition::
	// EvaluatedParameterValues folds parameters the same way for the screen's own compose. They are
	// obliged to agree and nothing enforces it. Converging them is a change to the composition
	// value's own setup and is not made from here.
	std::map<ibString, ibValue> settled;   // the value each parameter runs with — a file's heading prints them
	{
		auto given = request.FindChild(kComposeParameters);
		const std::map<ibString, ibTypeDescription> places = ibQueryParameterTypesOfText(description.m_query, composer.GetMetaData());

		for (const ibParameterDescription& parameter : description.m_parameters) {
			if (parameter.m_name.IsEmpty())
				continue;

			// WHAT THE CALLER SAID ABOUT THIS ONE, asked BY NAME rather than section-wide: somebody
			// who stated a period said nothing about any other parameter.
			auto stated     = given ? given->FindField(parameter.m_name) : std::nullopt;
			auto statedNode = given ? given->FindChild(parameter.m_name) : std::nullopt;

			ibString expression = parameter.m_expression;
			ibValue  value;
			bool     haveValue = false;

			if (statedNode) {
				auto written = statedNode->FindField(ibT("expression"));
				if (written && written->Kind() == ibDataKind::String) {
					expression = written->AsString();   // …the caller's, over whatever was declared
				}
				else {
					// ⭐⭐ A PACKED VALUE, THROUGH THE PLATFORM'S OWN DOOR. `ibStoredValue` is one of the
					// TWO places a store becomes a runtime value — the header says so, and says the
					// other direction needs nothing because *a value packs itself*. So a caller that
					// read a schema saw its parameters in exactly this form and can hand one straight
					// back, which is what makes a REFERENCE or an enum member expressible at all: those
					// are built by the metadata, and no scalar on a wire can carry one.
					value     = ibStoredValue(*statedNode, composer.GetMetaData());
					haveValue = true;
					expression.Clear();
				}
			}
			else if (stated) {
				value     = ValueFrom(*stated);
				haveValue = true;
				// ⚠⚠ AND THIS IS A DELIBERATE DIVERGENCE FROM THE ENGINE, named rather than left to be
				// discovered. In ibValueDataComposition::EvaluatedParameterValues an EXPRESSION always
				// wins: a parameter that declares one is computed and its stored value is ignored. A
				// caller here is not storing a value, it is OVERRIDING for this one run — and the whole
				// point of stating a period is to vary it. If the declared expression won, no report
				// whose period is computed could be re-run for a different one, which is most of them.
				expression.Clear();
			}

			// …then whatever the SETTINGS section carried for this name — a saved setting usually
			// brings a period of its own, and it stands above the schema's stored value and below the
			// caller's. Asked BY NAME: somebody who saved a period said nothing about anything else.
			if (!haveValue && expression.IsEmpty()) {
				const ibDataNode* stored = &parameter.m_value;
				for (const ibParameterDescription& theirs : composer.GetUserParameters())
					// ⚠ stringUtils::IsSameAs, which is how this tree compares a NAME — folding case
					// is not the same operation in every alphabet, and an application's identifiers are
					// written in the person's own. (valueDataComposition.cpp does this comparison with
					// wxString::IsSameAs; the two can disagree on a Cyrillic name, and that file is the
					// one to bring across, not this one to match.)
					if (stringUtils::IsSameAs(theirs.m_name, parameter.m_name)) {
						stored = &theirs.m_value;
						break;
					}

				// …and a packed node becomes a live value only NOW, with every metaobject in place —
				// the only moment a reference can be built truthfully.
				value     = ibStoredValue(*stored, composer.GetMetaData());
				haveValue = true;
			}

			// ⭐⭐ A BROKEN EXPRESSION STOPS THE READ AND SAYS SO. Producing nothing and carrying on
			// makes a report composed on an unfilled parameter look exactly like one with no data.
			if (!expression.IsEmpty()) {
				ibValue produced;
				if (!ibEvaluateInRoot(expression, produced, activeMetaData)) {

					// ⭐ WHY, FROM THE VALUE: Evaluate writes the compiler's or the run's own words there and
					// takes them off the error chain (procUnit.cpp) — so `Date` misspelt as `DateTime` says so,
					// rather than coming back indistinguishable from a name that does not exist (measured
					// 2026-09-09, and it cost a round trip).
					refusal = ibString::Format(
						ibComposeText("Parameter '%s' could not be evaluated: %s"),
						parameter.m_name, produced.GetString());
					return false;
				}
				value = produced;
			}

			// 🛑⭐⭐ THE DECLARED TYPE WINS, AND IT HAS TO APPLY TO ALL THREE ROADS. This adjustment
			// used to sit inside the expression branch only — so a COMPUTED period was made into a
			// date and a STATED one was not, and JSON has no date type: `"2026-12-31"` arrives as a
			// STRING. A string handed to a Date parameter does not become the boundary of a Balance
			// virtual table; it is simply not applied, and the report answers with everything.
			//
			// ⚠ MEASURED, BECAUSE IT LOOKS RIGHT: the balance at 2026-12-31 and at 2001-01-01 came
			// back identical, in a base whose documents are all of 2026 (2026-09-06). Nothing failed,
			// nothing was refused, and every figure was wrong in the one way that cannot be seen —
			// the report was answering a question nobody asked.
			//
			// ⭐ WITH NO DECLARED TYPE the produced value decides: a parameter has no type of its own
			// until somebody gives it one, and forcing one onto nothing would invent it.
			{
				ibTypeDescription target = ibParameterTypeOf(parameter, places);
				if (target.GetClsidCount() == 0 && !value.IsEmpty())
					target.SetDefaultMetaType(value.GetClassType());

				// 🛑⭐⭐ ASKED BEFORE THE CONVERSION, AND ABOUT THE TYPE — not after it, and not about
				// emptiness. A first version refused a value that came out EMPTY, reasoning that a
				// conversion which produced nothing had failed. It is not so, and the counter-example
				// is ordinary: FALSE is an empty Boolean, and so is 0 a number (Max, 2026-09-06:
				// *"sometimes empty is legitimate — False is empty for a boolean, and you would see it
				// as an error"*). Emptiness cannot tell a failed conversion from a legitimate value,
				// so nothing downstream of the conversion can.
				//
				// ⚠ WHAT CAN BE ASKED is whether the value the caller sent IS one of the types the
				// parameter declares. A string against a Date is not, and no amount of converting will
				// honestly make it one — that is the road that ends in a table of every pair.
				if (target.GetClsidCount() > 0 && haveValue && !value.IsEmpty() &&
				    !target.ContainType(value.GetClassType())) {
					refusal = ibString::Format(
						ibComposeText("Parameter '%s' was given a value of a type it does not declare, so "
							      "it cannot be applied as it stands - and applying it converted "
							      "would be guessing. Send it in its PACKED form instead (the shape "
							      "report_get shows under `Value`), which carries its own type, or "
							      "as an expression evaluated where the data is."),
						parameter.m_name);
					return false;
				}

				if (target.GetClsidCount() > 0)
					value = ibValueTypeDescription::AdjustValue(target, value, activeMetaData);
			}

			composer.Parameter(parameter.m_name, value);
			settled[parameter.m_name] = value;
		}

		// ⚠ AND A NAME THE SCHEMA DOES NOT DECLARE IS REFUSED, not swallowed. Setting one changes
		// nothing and says nothing, so `StartDate` on a report that asks for `From` runs with the
		// period unset — and the engine's complaint then names `&From`, a name the caller never used,
		// which reads as a defect in the report rather than a typo in the call.
		// 🛑 BOTH AREAS OF THE NODE. A scalar is a FIELD, while a packed value and an `expression` are
		// CHILDREN, which live among the properties — and only the fields were asked, so an undeclared
		// name sent the second way was neither applied nor refused (2026-09-10). One set since 2026-10-26.
		if (given) {
			for (const std::pair<ibString, ibDataValue>& field : given->Fields()) {
				const bool declared = std::any_of(
					description.m_parameters.begin(), description.m_parameters.end(),
					// ⚠ IsSameAs, like every other name lookup here. `==` on wxString is
					// case-SENSITIVE, so `period` against a declared `Period` would have been refused
					// as an unknown name — a refusal naming the very parameter that is right there in
					// the list it prints.
					[&field](const ibParameterDescription& p) {
						return field.first.IsSameAs(p.m_name, false);
					});
				if (!declared) {
					ibString names;
					for (const ibParameterDescription& p : description.m_parameters)
						names += (names.IsEmpty() ? ibString() : ibString(ibT(", "))) + p.m_name;
					refusal = names.IsEmpty()
						? ibString::Format(
							ibComposeText("This schema asks for no parameters, so '%s' sets nothing."),
							field.first)
						: ibString::Format(
							ibComposeText("This schema has no parameter '%s'. It asks for: %s."),
							field.first, names);
					return false;
				}
			}
		}
	}

	// ⭐⭐ AND THE STRUCTURE INTO THE LIVE OUTPUTS, which is the step that makes a report a report. A
	// composer is born with ONE output and no levels; the groupings live in whichever setting is now
	// current, and until they are carried across, the walk has nothing to fold by. Missing it does
	// not fail - it ANSWERS, with the grand total and nothing under it, which reads as a report whose
	// groupings produced no rows rather than as a setup that never arrived.
	//
	// ⚠ ASKED OF THE COMPOSER, NOT OF THE DESCRIPTION. `GetCurrentStructure` answers with the setting
	// in force, so the outputs and the settings cannot come from two different places.
	//
	// (🗑️ A SECOND ROAD stood here — the same six lines valueDataComposition.cpp ran before its own compose,
	//  obliged to agree with them and nothing enforcing it. Both now go through the composer's one door, which
	//  also leaves out what this base does not use.)
	composer.ApplyAvailableStructure();

	// ⭐⭐ A DRIVER PER OUTPUT, AND THE RIGHT ONE FOR ITS SHAPE. A grouping's columns are the schema's;
	// a cross-table's are made by its column dimension's VALUES and are not known until they arrive.
	// The composer's own `Output::m_driver` is per output precisely so the two can differ. It comes
	// AFTER the structure: resizing the outputs would drop the pointers.
	//
	// A FILE NEEDS NONE OF THEM: the sheet's own driver takes every output (ibComposeSpreadsheet).
	std::vector<std::unique_ptr<ibComposedDriverBase>> drivers;
	std::vector<ibDataComposer::Output>& outputs = composer.Outputs();
	if (format == nullptr) {
		drivers.reserve(outputs.size());
		for (ibDataComposer::Output& output : outputs) {
			// The composer states it; nothing here infers it from the shape of what arrives.
			const bool cross = output.Kind() == ibCompositionOutputKind::Table;
			drivers.push_back(cross
				? std::unique_ptr<ibComposedDriverBase>(new ibCrossComposeDriver())
				: std::unique_ptr<ibComposedDriverBase>(new ibGroupingComposeDriver()));
			output.m_driver = drivers.back().get();
		}
	}

	// ⭐⭐ READ IT ON A RENTED SESSION, so the person at this application keeps working. A report can
	// read for a long time and they did not ask for it - so what is borrowed is a thread and a
	// connection of its own, and their window stays alive throughout. Same road
	// ibValueDataComposition::SubmitFetchAsync takes for the screen's own compose.
	//
	// ⭐⭐ WHAT IS RENTED IS A CONNECTION PLUS A POLICY, not a place in anybody's session. The session
	// a tenant is minted on is UNLISTED: it takes no row in the registry, answers no lookup and
	// installs no identity of its own. That is what lets it read ALONGSIDE them rather than queueing
	// behind them - and here, unlike in a studio, the policy it borrows is the policy of the very
	// person whose report this is, so the rows are the rows they would see.
	//
	// ⚠ AND A REFUSAL TO RENT MEANS "READ IT HERE", never "no data". The wait for a free worker is
	// BOUNDED (five seconds) exactly so a caller gets an answer it can act on rather than patience it
	// did not ask for - so this catches, and reads on this thread instead.
	bool     composed = false;
	ibString failed;
	ibSpreadsheetObject sheet;
	const ibString title = request.GetValue<ibString>(kComposeTitle);
	auto work = [&]() {
		composed = format != nullptr
			? ibComposeSpreadsheet(composer, sheet, title, description.m_parameters, settled, activeMetaData)
			: composer.Run();
	};

	std::shared_ptr<ibBackgroundRun> rented;
	if (ibJobManager* const jobs = ibApplicationInstance::GetJobManager()) {
		try {
			rented = jobs->StartBackground(
				[work](ibSession*) -> ibValue { work(); return ibValue(); },
				ibComposeText("reading a report for an assistant"),
				ibJobTenancy::Tenant);
		}
		catch (const ibCoreException&) {
			rented.reset();   // nothing to rent - fall through and read here
		}
	}
	if (rented) {
		rented->Wait();      // 0 = until it finishes; the waiting is off the window's thread
		failed = rented->Error();
	}
	else {
		// ⚠ CAUGHT HERE TOO, so the two paths answer alike. A rented run turns a throw into `Error()`;
		// reading on this thread would let the same failure travel as an exception, and then "the
		// period is not set" would reach the caller two different ways depending on whether a session
		// happened to be free.
		try                                      { work(); }
		catch (const ibCoreException& thrown) { failed = thrown.GetErrorDescription(); }
	}

	// The pointers do not outlive this call - the drivers are locals, and an output holding a
	// dangling one would be read on the next compose.
	for (ibDataComposer::Output& output : outputs)
		output.m_driver = nullptr;

	// ⭐ THE ENGINE'S OWN WORDS WHEN IT HAS ANY. "did not compose" says a report failed; "parameter
	// '&Period' is not set" says WHICH INPUT is missing, and only one of those can be acted on.
	if (!failed.IsEmpty()) {
		refusal = failed;
		return false;
	}
	if (!composed) {
		refusal = ibComposeText("It did not compose. The schema is there; running it failed.");
		return false;
	}

	// ⭐ THE FILE, written whole: its name and its bytes, and nothing read back.
	if (format != nullptr) {
		std::ostringstream bytes;
		if (!format->Write(bytes, sheet)) {
			refusal = ibString::Format(ibComposeText("The report composed, but '%s' could not be written."), fileName);
			return false;
		}
		const std::string written = bytes.str();
		std::shared_ptr<ibDataNode> file = std::make_shared<ibDataNode>();
		file->SetValue(ibT("name"), fileName);
		file->AddField(ibT("data"), ibDataValue::Binary(ibMemoryBuffer(written.data(), written.size())));
		result.AddField(kComposeFile, ibDataValue::Child(file));
		if (outputs.empty())
			result.SetValue(ibT("note"), ibComposeText("The composer declares no output - the file holds the heading alone. "
					      "report_output is where one is declared."));
		return true;
	}

	std::vector<ibDataValue> tables;
	tables.reserve(drivers.size());
	std::size_t leftOut = 0;   // rows past kAnsweredLines, over every output
	for (size_t i = 0; i < drivers.size(); ++i) {
		const std::unique_ptr<ibComposedDriverBase>& driver = drivers[i];
		std::shared_ptr<ibDataNode> table = std::make_shared<ibDataNode>();
		if (!driver->Name().IsEmpty())
			table->SetValue(ibT("name"), driver->Name());
		if (driver->Totals())
			table->SetValue(ibT("totals"), true);
		// ⭐ WHAT WAS ASKED, beside what came back. The figures alone could not be argued with: a column
		// of zeros said nothing about whether the author's query, the settings written over it, or the
		// engine was wrong, and the text that would have said so went only to a journal a Release build
		// does not keep (the payroll demo, 2026-09-10: a timesheet of zeros taken apart by reasoning).
		// The same render the read used, so it cannot describe a different query. (A report's FILTER is
		// ANDed into the parsed query as a condition — dataComposer.h, AndWhere — and is not in the text.)
		try { table->SetValue(ibT("query"), composer.RenderTextFor(outputs[i])); }
		catch (const ibCoreException&) { /* it rendered for the read; a second refusal says nothing new */ }
		WriteColumns(*table, *driver);

		if (const ibCrossComposeDriver* cross = dynamic_cast<const ibCrossComposeDriver*>(driver.get())) {
			table->SetValue(ibT("shape"), ibString(ibT("cross")));
			const std::size_t rowsLeftOut = WriteNodes(*table, ibT("rows"), *driver, cross->Rows());
			leftOut += rowsLeftOut;
			// ⭐ The axis, in ARRIVAL order - that order IS the axis. The root heading's cells come
			// first, which is why a printed cross-table carries its total column leftmost. The cells under the
			// rows written and none under a row left out: cut by its own count, the axis of 100 rows by 12
			// months lost the second half of its rows' cells while every row was there.
			WriteNodes(*table, ibT("axis"), *driver, cross->Axis(), cross->AxisUnder(cross->Rows().size() - rowsLeftOut));
		}
		else if (const ibGroupingComposeDriver* grouping =
				dynamic_cast<const ibGroupingComposeDriver*>(driver.get())) {
			table->SetValue(ibT("shape"), ibString(ibT("grouping")));
			leftOut += WriteNodes(*table, ibT("rows"), *driver, grouping->Lines());
		}
		tables.push_back(ibDataValue::Child(table));
	}
	result.AddField(ibT("outputs"), ibDataValue::Array(tables));

	if (tables.empty())
		result.SetValue(ibT("note"),
			ibComposeText("The composer declares no output - nothing was produced. report_output is "
				      "where one is declared."));
	else if (leftOut > 0)
		result.SetValue(ibT("note"), ibString::Format(
			ibComposeText("Each output answers with its first %u rows (a cross table, with the cells under them); "
				      "%u more rows were composed and are not here. A narrower period or a filter in `parameters` "
				      "reads them, and `file` writes the whole report."),
			static_cast<unsigned>(kAnsweredLines), static_cast<unsigned>(leftOut)));
	return true;
}
