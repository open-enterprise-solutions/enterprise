#include "backend/system/value/valueDataComposition.h"
#include "backend/backend_composition.h"   // WHAT a saved composition consists of — the one file — and its values restored
#include "backend/composition/composeEvaluate.h"   // ibEvaluateParameters — what each parameter runs with
#include "backend/appData.h"                         // appData / GetActiveMetaData
#include "backend/query/queryable.h"                 // ibBackendQueryable
#include "backend/query/queryableFactory.h"          // ibQueryableSourceDescriptor (source holder + its command surface)
#include "backend/query/queryColumn.h"               // ibBackendQueryColumn::GetColumnId
#include "core/query/queryParser.h"               // the query is READ by the engine's own parser
#include "core/query/queryLexer.h"                // ibQueryLexer::ParamNames — the parameters the TEXT asks for
#include "backend/system/systemManager.h"            // system functions
#include "backend/session/session.h"                   // ibSession — the one a rented read runs in
#include "backend/query/queryConstructorModel.h"      // ibQueryConstructorModel — the fields a window offers; ibQueryTextOfSource — the seed
#include "backend/backend_exception.h"               // the engine's verdict on a query that will not resolve
#include "backend/srcDataObject.h"                   // ibSourceExplorer
#include "backend/metaCollection/metaGroups.h"       // ibMetaTypeCaption — the caption names the source's kind
#include "core/serialize/dataBuilder.h"           // ibDataNode (object-level save/load)
#include "backend/metadataApplication.h"             // ibMetaDataApplicationBase (GetSourceMetaData)
#include "backend/composition/drivers/spreadsheetComposeDriver.h"   // the OUTPUT — composition → document
#include "backend/system/value/composition/valueComposerSettings.h"   // ibValueEnumComparisonKind — a condition's word
#include "backend/system/value/composition/valueComposerStructure.h"    // …and what only a report has: its structure, resources, parameters
#include "backend/system/value/composition/valueCompositionOutput.h"    // what Compose is given
#include "backend/system/value/composition/valueCompositionSettings.h"  // Settings, Schema — each whole, as a value
#include "backend/system/value/composition/valueComposerField.h"      // a declared value becomes runtime here
#include "backend/system/value/valueSpreadsheet.h"   // ibValueSpreadsheetDocument — the script-side document
#include "backend/value_cast.h"                      // CastValue — the script argument to its type
#include "backend/job/jobManager.h"                  // ibJobManager / ibBackgroundRun — the rented read
#include "backend/settings/settingsComposer.h"       // the reader's saved settings — and the one marked for open
#include "backend/backend_localization.h"            // a variant's name, read in the reader's language

namespace {

// Columns over the QUERY's output schema. A query's column is an ibBackendQueryColumn exactly as a
// queryable's is (the lowering hands one back for every output, synthesising it where the column is
// computed) — the same idea of a column, reached a different way.
// (GONE with the list surface — see the note below.)

// The same collection straight off the SOURCE — what the composer offers between picking a source and
// the query resolving (a query being edited, or one the engine refused).
// ⏳ THE DATAVIEW SURFACE IS GONE, and it was never a composition's. Two COLUMN COLLECTIONS (one over
// the query's output schema, one straight off the source) and a script RETURN LINE lived here so a
// composition could be shown in a table — copied, with the cursor model, from the dynamic list.
//
// A composition is not read row by row into a grid: it is read ONCE and written into a SHEET. What
// the query produces is kept as the output SCHEMA (m_querySchema) and laid out by the compose driver,
// which places it BY ROLE — dimensions down one column, measures each in their own (Max, 2026-08-20:
// "a spreadsheet document has none of that — no dataview, no nodes").
} // namespace

// ===========================================================================
//  ibValueDataComposition
// ===========================================================================

ibValueDataComposition::ibValueDataComposition(const std::shared_ptr<const ibBackendQueryable>& queryable)
	: ibValueSpreadsheetModel(), ibSourceDataObject()
{
	// ⚠ THE SOURCE'S OWN APPLICATION FIRST, the ACTIVE one only if there is no source to ask. A
	// queryable lives in the application it was created in — the edited one in the studio, the
	// copy's own on a copy — and resolving against the active application there would answer with
	// somebody else's tables.
	//
	// ⚠⚠ A COMPOSITION BELONGING TO AN APPLICATION MUST NEVER FALL BACK TO THE ACTIVE ONE — it would
	// see THE WRONG TABLES. Two applications are open in the studio at once (the edited one and
	// the one being compared or copied from), and the active one is not necessarily this object's; a
	// name resolved there answers with somebody else's metadata and everything downstream is quietly
	// about the wrong report.
	//
	// The line below is INSURANCE, not the road: it catches the composition CREATED IN CODE
	// (`New DataComposition()` in a script, one a form builds), which has nowhere to take a
	// application from — no source was handed to it and it has no owner to ask — and where exactly
	// one application is running anyway. Anything that HAS an owner or a source is expected to have
	// been answered above.
	if (queryable != nullptr) {
		if (const ibValueMetaObjectGenericData* mo = queryable->GetSourceMetaObject())
			m_sourceMetaData = mo->GetMetaData();
	}
	if (m_sourceMetaData == nullptr)
		m_sourceMetaData = activeMetaData;

	// The sheet exists from the start — a control bound to a composition that has never been run
	// still has something to show, and it is the object it will stay subscribed to.
	// The script surface. It used to arrive with the model base that is gone; bound here, or CallAsProc dispatches on
	// indices nothing ever registered.
	m_members.Bind(this, &ibValueDataComposition::FillMembers);

	// THERE IS ALWAYS A VARIANT, from the first moment — a composition built from script or
	// generated by a report form has one too, so no window has to create it.
	EnsureVariant();
	if (queryable != nullptr)
		SetSourceQueryable(queryable);   // null → set later via SetSource
}

// THE RUNNING COMPOSITION OVER A DESCRIPTION SOMEBODY ELSE HOLDS — the two things it needs: the data,
// and the application to resolve names in.
//
// ⚠ NULL MEANS THE ACTIVE APPLICATION, decided here. A caller that has one passes it (a property
// passes its owner's — the edited application in the studio, the copy's own on a copy); a caller
// that has none passes null and says so. Leaving each of them to reach for the active one itself is
// the same decision written in as many places as there are callers.
ibValueDataComposition::ibValueDataComposition(ibCompositionDescription& desc, const ibMetaData* metaData)
	: ibValueDataComposition()
{
	m_sourceMetaData = metaData != nullptr ? metaData : activeMetaData;
	SetCompositionDesc(desc);
}

// 🛑 THE READ IS WAITED OUT BEFORE THE COMPOSITION GOES. The run holds this object's settings, its
// parameters and the sheet it is filling; letting it outlive the composition is a use-after-free with
// a delay on it. Cancel is cooperative and the walk polls per row, so this returns at the next one.
ibValueDataComposition::~ibValueDataComposition() { CancelFetch(); }

// --- source & query ---------------------------------------------------------

void ibValueDataComposition::SetSource(const ibString& ns, const ibString& name)
{
	const ibQueryId before = m_propertySource->GetTableId();
	m_propertySource->SetSource(ns, name);   // resolves the queryable INTO the property variant
	if (m_propertySource->GetTableId() != before) {   // only on a REAL change — re-picking the SAME source keeps the settings
		RebuildSource();
		OnChildChanged();
	}
}

void ibValueDataComposition::SetSourceQueryable(const std::shared_ptr<const ibBackendQueryable>& queryable)
{
	// The same source is the same table, never the same pointer (queryableFactory.h).
	if ((queryable != nullptr ? queryable->GetQueryTableId() : 0) == m_propertySource->GetTableId())
		return;   // same source — leave columns / composer / settings untouched
	m_propertySource->SetQueryable(queryable);   // the queryable lives in the property, not here
	RebuildSource();
	OnChildChanged();
}

void ibValueDataComposition::SetQueryText(const ibString& text)
{
	if (text == GetQueryText())
		return;
	GetCompositionDesc().m_query = text;

	// ⚠ NO SIGNAL HERE, deliberately — the CALLER raises it. This runs on every keystroke, and what
	// hears the signal is not always cheap: a composition held by a form attribute re-renders the
	// whole form editor when it does (control tree, object tree, attribute tree, drop targets), so a
	// per-character signal made typing in a query redraw a form per character. The caller already
	// coalesces the work onto the pause after typing, which is where saying "it changed" belongs
	// too — and to a person "when I stop typing for an instant" is still immediate.

	// ⭐⭐ AND IT DOES NOT RE-READ THE SOURCE. Storing what the text IS and working out what it MEANS
	// are two acts, and the second one is expensive — it re-describes the query, re-syncs the
	// parameters and prunes settings that no longer resolve. They were one call because the only
	// caller pressed a button; now the editor stores on every keystroke and asks for the meaning
	// when the typing stops, so the two moments are no longer the same moment.
	//
	// The verb for the second act already exists and is public: ApplySource(). Nothing new was
	// added here — one call was moved out to the caller that always made it anyway.
}

void ibValueDataComposition::ApplyQueryText(const ibString& text)
{
	const ibCompositionDescription before = GetCompositionDesc();
	SetQueryText(text);
	ApplySource();
	if (m_queryError.IsEmpty())
		return;
	const ibString refused = m_queryError;
	SetCompositionDesc(before);
	ApplySource();
	ibBackendRuntimeException::Error(refused);
}

// RUNNING IS ASKING — see the header. Nothing to do when the composer already stands on this very
// text; a rebuild otherwise, which is the same act the settings window performs when it applies the
// query it just edited.
void ibValueDataComposition::EnsureSourceBuilt()
{
	if (m_sourceBuiltFor == GetQueryText() && GetModelComposer().HasSource())
		return;
	RebuildSource();
}

void ibValueDataComposition::RebuildSource()
{
	// 🛑⭐⭐ NOTHING MAY BE READING WHILE THIS REPLACES WHAT IS READ.
	//
	// A rebuild empties and refills `m_querySchema`, and a COMPOSE walks it — on the rented background
	// thread (SubmitFetchAsync). The two met on a live base: the report was open and composing while
	// the window applied the source, and the read walked a vector that had just been freed. It came
	// back as a crash inside GetSourceExplorer with the debug fill under the pointer (`0xdddddddd`,
	// dump of 2026-09-18), which names neither the rebuild nor the read.
	//
	// The rule is the one this class already keeps for its own slot — ONE SHEET, ONE READ: a second
	// intention cancels the first and WAITS it out. A rebuild is such an intention: what the reader is
	// building is no longer what anybody asked for.
	//
	// ⚠ …UNLESS WE ARE THAT READ. A compose asks for the source to be built (Compose ->
	// EnsureSourceBuilt -> here) on the very thread the run owns, and cancelling there would wait for
	// this thread to finish — which is this thread. Asked by the id recorded when the run started.
	if (m_fetchThread.load() != std::this_thread::get_id())
		CancelFetch();

	// WHAT THIS BUILD IS FOR — recorded before anything else, so an EnsureSourceBuilt after it knows
	// there is nothing left to do. (A seed below may replace an empty text; it re-stamps it there.)
	m_sourceBuiltFor = GetQueryText();

	// STORE the source application into the metadata VARIABLE, taken from the VALUE — the picked queryable's
	// metaobject knows its application (the edited one in the studio, the copy's on a copy). Held so
	// GetSourceMetaData stays TERMINAL: it never re-resolves the queryable through the attach owner,
	// which walks the form and would come back here.
	const std::shared_ptr<const ibBackendQueryable> queryable = GetSourceQueryable();
	if (queryable != nullptr) {
		if (const ibValueMetaObjectGenericData* mo = queryable->GetSourceMetaObject())
			m_sourceMetaData = mo->GetMetaData();
	}

	// Thread the stored application into the composer so the query text resolves its by-name FROM against
	// THIS application rather than the global factory.
	GetModelComposer().SetMetaData(GetSourceMetaData());

	// ⭐⭐ THE VARIANTS ARE PUT ON THE COMPOSER — the whole array, as a copy. Rebuilding the source
	// builds the composer from scratch, so what lived only in the description would silently vanish
	// with it.
	//
	// ⭐ AND `[0]` IS WHY A REPORT IS NEVER EMPTY. Max, 2026-08-24: *"a report may have no user
	// settings — the zeroth variant is used so the report is not blank, so a person can just open it
	// and run what was set up."* It is not "the author's settings" as a thing of its own; it is the
	// element that composes while nobody has saved a setting of their own.
	//
	// 🛑 NOT THE READER'S SLOT — putting it there stood for a day and did real damage: the reader
	// accepted the settings window, this line ran on the next rebuild, and their choice was
	// overwritten. They saw the old settings come back on reopening.
	GetModelComposer().LoadVariants(GetCompositionDesc().m_variants);

	// SEED ON FIRST SIGHT OF A SOURCE. A composer declares what to read; a source with no query text
	// reads nothing, and an empty text is not a query. So the moment a source exists and the text does
	// not, the source writes the query it would write for itself — something that already runs and can
	// be opened in the query constructor as it stands.
	if (queryable != nullptr && GetQueryText().IsEmpty()) {
		const ibString seed = SeedQuery();
		if (!seed.IsEmpty()) {
			GetCompositionDesc().m_query = seed;
			m_sourceBuiltFor = seed;   // what this build is for, now that the text is the seed
		}
	}

	// (⛔ THE DEFAULT IS NOT PUT ON HERE. It stood here for an hour and it was the wrong storey: a
	//  rebuild happens whenever the source or the query text changes, so it needed a "only once"
	//  flag to be safe — and a flag guarding a call is the shape of a call in the wrong place. The
	//  moment that happens ONCE is when a CONTROL is handed its model, which is also where the
	//  address comes from for a list. See ibValueGridBox / ibValueModelTableBox OnCreated.)

	m_querySchema.clear();
	m_queryError.clear();

	const ibString queryText = GetQueryText();

	// ⭐ THE PARAMETERS ARE READ FROM THE TEXT FIRST — before anything tries to describe the query.
	// A `&Ref` in the text IS a parameter of this composition, whether or not anybody filled it in,
	// so the page shows it the moment the text mentions it (and it cannot be removed there: the text
	// is what put it in).
	SyncParametersWithQuery();

	if (!queryText.IsEmpty()) {
		GetModelComposer().FromText(queryText);

		// The names resolve against the SOURCE's application, the same one the composer was just handed.
		const ibSourceMetaDataScope scope(GetSourceMetaData());
		try {
			// A PACKAGE, as the composer runs it and the settings window reads it: read here as one statement, a report over
			// a temporary table was refused as it was composed — "unexpected text after the query" (Max, 2026-12-23).
			const ibQueryPackage package = ibQueryParser().ParsePackage(queryText);
			const ibQuerySelectPtr ast = package.m_statements.empty() ? nullptr : package.m_statements.back().m_select;
			// 🛑 A COMPOSITION DOES NOT TAKE `TOTALS` (Max, 2026-08-19). Its totals ARE the
			// resources, and its levels ARE the groupings in the settings — the composer renders
			// the TOTALS clause itself from those two. A TOTALS written into the text would be the
			// same setting stated twice, in a place no window can show or edit, and the two would
			// disagree the moment either side changed.
			//
			// Refused OUT LOUD, in the query error, rather than ignored: a clause that is silently
			// dropped looks like a clause that did not work.
			if (ast && (!ast->m_totalsBy.empty() || !ast->m_totalsAggregates.empty() || ast->m_totalsOverall))
				ibBackendRuntimeException::Error(
					_("A composition does not take TOTALS: its totals are the resources and its levels are the groupings"));
			// ⭐ …AND THE PARAMETERS GO WITH IT. Describing a query resolves its names, and a name it
			// cannot resolve is a parameter nobody has set — which is exactly what an unfilled `&Ref`
			// is while the query is still being WRITTEN (Max: "how is it supposed to be set here, this
			// is the constructor?"). So every parameter the composition knows about is handed over,
			// with whatever it holds — an empty value included. Empty is an ANSWER: the shape of the
			// result does not depend on it, and describing the shape is all this is for.
			ibQueryLowering::DescribeOutput(package, ParameterValues(), m_querySchema);
		}
		catch (const ibCoreException& error) {
			// AT ONCE, AND IN THE ENGINE'S WORDS. A query that cannot be described is a query that
			// cannot be run, and learning that when the report is first composed — in front of a user
			// rather than its author — is the thing worth avoiding.
			m_queryError = error.GetErrorDescription();
			m_querySchema.clear();
		}
	}

	// (No column COLLECTION is built any more — what resolved is kept as the output SCHEMA above,
	//  and every field list in the settings window reads that. The collection existed only to feed
	//  a dataview.)

	if (queryText.IsEmpty() && queryable != nullptr)
		GetModelComposer().FromSource(queryable);   // no text yet — read the source plainly

	PruneUnresolvedSettings();   // the query decides which fields exist; the settings follow it
}

// THE QUERY THE SOURCE WOULD WRITE FOR ITSELF — every column spelled out rather than `SELECT *`: the
// point of a composer is to CHANGE what is read, and changing a list of fields you can see is an edit,
// while changing a star is a rewrite. (ibQueryTextOfSource — the dynamic list's seed too.)
ibString ibValueDataComposition::SeedQuery() const
{
	return ibQueryTextOfSource(GetSourceDescriptor());
}

std::vector<ibQueryConstructorField> ibValueDataComposition::GetConstructorFields() const
{
	// ONE IMPLEMENTATION, TWO CALLERS. The body moved to ibQueryFieldsOfText (query/queryConstructorModel)
	// on 2026-08-24: it never needed a composition — the text and the application are the whole of
	// the question, and a settings window that had to hold a RUNNING composition to ask it was holding
	// a runtime object for a metadata answer.
	return ibQueryFieldsOfText(GetQueryText(), GetSourceMetaData());
}

// DROP THE SETTINGS WHOSE FIELD THE COMPOSITION NO LONGER HAS — by RESOLUTION after every rebuild,
// never by chasing the change. A field removed from the query leaves a filter, a sort or a grouping
// pointing at nothing; so does an attribute renamed in the application. The answer comes from the
// SOURCE EXPLORER, the same list the pickers are built from, so what a person can still choose and what
// the composer still keeps are one answer rather than two.
void ibValueDataComposition::PruneUnresolvedSettings()
{
	const ibSourceExplorer* explorer = GetSourceExplorer();
	if (explorer == nullptr || explorer->GetHelperCount() == 0)
		return;   // nothing to check against is not a verdict — leave the settings alone

	GetModelComposer().PruneUnresolvedSettings([explorer](const ibString& path) {
		// THE FIRST SEGMENT is what has to exist here: the rest is a reference walk, and a walk
		// resolves through the metadata of whatever the first segment turned out to be.
		const ibString head = path.BeforeFirst(ibT('.'));
		if (head.IsEmpty())
			return true;
		return explorer->FindByName(head) != nullptr;
	});
}

// ⭐⭐ WHAT THE COMPOSITION DECLARES, PUT BACK — the same act the list's method of this name performs,
// and now the same body. Two classes, one name, one meaning.
//
// 🛑 IT WAS EMPTY, and its comment explained why: *"the settings object is a live facade writing the
// composer directly, so by the time anybody asks, the store already says what the settings say."*
// That stopped being true in this arc — the settings window writes the DESCRIPTION now, and the
// composer is seeded from it. So an AUTHOR editing the settings reached the composer only if the
// SOURCE happened to be rebuilt too; nothing else re-stated the declared section, and Compose does
// not (EnsureSourceBuilt only builds what was never built). A naming collision on the surface, a
// hole underneath (2026-08-24).
//
// ⚠ AND STILL NOTHING TO REDRAW — a report is not a list. What is on screen is the sheet that was
// BUILT; it is rebuilt when somebody says Compose, not the moment a condition is edited. This
// re-states the SETTING, not the picture.
void ibValueDataComposition::RefreshComposerSettings()
{
	// ⭐ THE VARIANTS, never the reader's setting — see RebuildSource for what writing the author's
	// into the reader's slot cost. A reader who has saved one goes on composing on it.
	GetModelComposer().LoadVariants(GetCompositionDesc().m_variants);
}

// ===========================================================================
//  Variants — N snapshots of the settings, one of them active
// ===========================================================================
//
// ⭐ WHAT A VARIANT IS (Max, 2026-08-19): a SNAPSHOT of the settings — its own groupings, its own
// filter, its own sort, "as if every variant were a page of settings of its own". One report then
// answers "sales" and "sales plus turnover" by having the person pick a variant, instead of being
// two reports. Parameters will join the snapshot when the composition grows them.
//
// ⚠ THE COMPOSER HOLDS EXACTLY ONE SET OF SETTINGS, and that is deliberate: the fetch, the compose
// and every reader below it stay unaware that variants exist at all. A variant becomes real by
// becoming the description's own settings, and the composer is then told through the ONE door there
// is — ibDataComposer::SetUserSettingsDesc. It goes in one direction only: nobody reads them back
// out of the composer, because the description is what they are.

void ibValueDataComposition::ApplyCompositionDesc(const ibCompositionDescription& desc)
{
	SetCompositionDesc(desc);
	EnsureVariant();
	ApplySource();
}

void ibValueDataComposition::EnsureVariant()
{
	// ⭐⭐ THERE IS ALWAYS ONE, AND FOR A LIST THAT ONE IS ALL THERE IS (Max, 2026-08-23): a variant
	// is part of the report — a KIND of it, "Sales" and "Sales with profitability" over one source —
	// so a report has many and a list has the degenerate single. Held here rather than in a window,
	// so a composition built from script or generated by a report form has it too.
	//
	// ⭐⭐ AND IT LIVES IN THE DESCRIPTION, WHOLE. A live vector stood beside desc.m_variants holding
	// the structure and the parameter values while the description held the name and the settings —
	// one variant, split across two stores, and only one of them ever reached the file. That is why
	// a structure edited in the studio came back the way it was (Max, 2026-08-23).
	ibCompositionDescription& desc = GetCompositionDesc();
	if (desc.m_variants.empty()) {
		ibVariantDescription first;
		first.m_name = _("Main");
		desc.m_variants.push_back(std::move(first));
	}

	// ⚠ AND NO OUTPUT IS MADE HERE. A variant with no structure is a LEGITIMATE state — "I add the
	// output myself, and the grouping I add may well be empty; then nothing is printed" (Max,
	// 2026-08-24). The composer keeps an output of its own because something has to be RUN; what a
	// report DECLARES starts empty, like everything else a person writes.
}



// ===========================================================================
//  Parameters — what the query asks for, and who fills it in
// ===========================================================================

void ibValueDataComposition::SyncParametersWithQuery()
{
	ibSyncParameters(GetCompositionDesc(), ibQueryLexer::ParamNames);
}



std::map<ibString, ibValue> ibValueDataComposition::ParameterValues() const
{
	std::map<ibString, ibValue> values;
	for (const ibCompositionParameter& parameter : Parameters()) {
		if (parameter.m_name.IsEmpty())
			continue;
		// AN EXPRESSION IS NOT EVALUATED HERE (that happens at the run — see
		// ibEvaluateParameters): for describing the query the value it will produce is
		// irrelevant, only that the name IS answered.
		//
		// ⭐ THE STORED NODE IS READ, because describing asks what TYPE stands behind the name and a
		// packed node answers nothing. The description is not touched by it — the value goes into
		// this map and no further.
		values[parameter.m_name] = ibStoredValue(parameter.m_value, GetSourceMetaData());
	}
	return values;
}

// (RunComposerPage is gone: it was the LIST's fetch — a page, an anchor, a direction. A composition
//  has one read and one result, and it lives in Compose.)

// A RESOURCE IS AN AGGREGATE OVER A FIELD — what the levels actually fold. Without one a grouped
// composition produces the shape of a report and none of its numbers.
//
// ⭐⭐ THE FACADE WRITES THE DESCRIPTION, AND THAT IS ALL IT DOES. There is nothing to apply
// afterwards and nothing to keep in step: the description is held BY REFERENCE, so a script filling
// it through this value and a window editing the same description are looking at one object (Max,
// 2026-08-24). The composer is handed the list at a run.
void ibValueDataComposition::AddResource(const ibString& func, const ibString& path)
{
	if (path.IsEmpty())
		return;   // a resource with no expression is not a resource
	GetCompositionDesc().m_resources.push_back({ func, path });
	OnChildChanged();
}

bool ibValueDataComposition::SetResource(size_t idx, const ibString& func, const ibString& path)
{
	std::vector<ibResourceDescription>& resources = GetCompositionDesc().m_resources;
	if (idx >= resources.size() || path.IsEmpty())
		return false;
	resources[idx] = { func, path };
	OnChildChanged();
	return true;
}

bool ibValueDataComposition::RemoveResource(size_t idx)
{
	std::vector<ibResourceDescription>& resources = GetCompositionDesc().m_resources;
	if (idx >= resources.size())
		return false;
	resources.erase(resources.begin() + idx);
	OnChildChanged();
	return true;
}

bool ibValueDataComposition::GetResourceAt(size_t idx, ibString& func, ibString& path) const
{
	const std::vector<ibResourceDescription>& resources = GetCompositionDesc().m_resources;
	if (idx >= resources.size())
		return false;
	func = resources[idx].m_func;
	path = resources[idx].m_path;
	return true;
}

// COMPOSE INTO A DOCUMENT. The composer walks its rows into the spreadsheet driver, which owns the
// whole layout decision (header + freeze, one row per row, nesting as outline groups, a bound
// parameter on every cell that stands for something openable). Nothing here knows about a window:
// the document is the result, and a view is a subscriber to it.
// ⭐⭐ READ, LAY OUT, AND FILL THE SHEET THIS MODEL HOLDS. The control is already subscribed to that
// sheet, so filling it IS what puts the report on screen — nothing is installed afterwards and the
// control is never re-pointed (Max, 2026-08-20).
//
// 🛑 IT BUILDS INTO A DOCUMENT OF ITS OWN FIRST (ComposeSheet), and that one is moved in whole. Written straight into the shown
// one, it would be told of cell by cell, from whatever thread the run is on, and seen half-drawn while it is built.
bool ibValueDataComposition::Compose()
{
	const std::shared_ptr<ibSpreadsheetObject> composed = ComposeSheet();
	TakeSheet(composed, GetModelComposer().GetCurrentSettingsDesc());
	return composed != nullptr;
}

std::shared_ptr<ibSpreadsheetObject> ibValueDataComposition::ComposeSheet()
{
	const std::shared_ptr<ibSpreadsheetObject> composed = std::make_shared<ibSpreadsheetObject>();
	ibSpreadsheetComposeDriver sheet(composed.get());
	return Compose(sheet) ? composed : nullptr;
}

void ibValueDataComposition::PrepareRun()
{
	// ⭐ THE SOURCE IS BUILT HERE IF NOBODY HAS BUILT IT — running is the asking, and a description
	// read from a file has resolved nothing by design. Without this the FIRST Generate after opening
	// a report answered "no source is set" and the second worked, because opening the settings window
	// in between had applied the query (Max, 2026-08-24).
	EnsureSourceBuilt();

	// 🛑 A QUERY THAT COULD NOT BE DESCRIBED CANNOT BE COMPOSED — AND SAYS SO.
	//
	// RebuildSource already asked the engine to describe the query and kept its refusal verbatim
	// (m_queryError). Until now only the settings window read that field, so pressing Generate over
	// a query the engine had refused did nothing at all: no rows, no message, no clue — "I press
	// compose and it quietly dies" (Max, 2026-08-20). The engine's own words are the message.
	if (!m_queryError.IsEmpty())
		ibBackendRuntimeException::Error(m_queryError);

	// THE PARAMETERS ARE SETTLED FIRST: expressions evaluated once, values handed to the composer, and only then the read.
	// …the ones the program fixed over whatever a setting gives.
	ibEvaluateParameters(GetModelComposer(), Parameters(), GetQueryText(), m_fixedSettings.m_parameters);
}

// …AND THE ONE ROUTINE BOTH ENTRANCES USE. A script's output hands over the document it was given
// (ibValueCompositionSpreadsheetOutput); the model's own verb hands over a fresh one and installs it. Nothing
// here knows which of the two it is — and no finished sheet is ever copied afterwards.
bool ibValueDataComposition::Compose(ibSpreadsheetComposeDriver& sheet)
{
	ibDataComposer& composer = PrepareComposer();   // …first: it works the parameters out
	return ibComposeSpreadsheet(composer, sheet, GetSourceCaption(), Parameters());
}

bool ibValueDataComposition::Compose(std::vector<std::shared_ptr<ibComposedDriverBase>>& outputs)
{
	return ibComposeOutputs(PrepareComposer(), outputs);
}

ibDataComposer& ibValueDataComposition::PrepareComposer()
{
	if (m_fetchThread.load() != std::this_thread::get_id())
		PrepareRun();   // …else this is the rented read, and SubmitFetchAsync did it before it rented
	ibDataComposer& composer = GetModelComposer();

	// ⭐⭐ AND THE SETTINGS ARE DRIVEN IN HERE — at the moment the composer FIRES (Max, 2026-08-23:
	// "you need it at the moment your composer goes off at L5").
	//
	// Not on a refresh, not when a window closes, not when a filter line is typed: THIS is the run,
	// and what it runs on is stated once, in the breath before it. Everything up to here only
	// changed DATA — the description, or the copy a window was editing — and data that has not
	// reached a run has changed nothing about what the report says.
	//
	// NOTHING HANDED IN = RUN ON THE ACTIVE SETTING — the one somebody set, or, when nobody did, the
	// composition's own. That is not a fallback: a report nobody configured produces what it was
	// written to produce, and its own description is where that is written.
	// (NOTHING IS HANDED IN. The composer already carries what is in force — the author's, put there
	//  when the source was built, or the reader's, put there when they accepted the settings window.
	//  A run does not choose a setting; it uses the one that was chosen.)

	// ⭐ …AND THE STRUCTURE AFTER THEM, ALWAYS IN THAT ORDER. The settings rebuild the grouping
	// ladder out of a flat list of lines, and a flat list cannot say "one level made of two fields",
	// nor "a second output", nor "an axis of columns". Applying the active variant's own outputs
	// last is what makes those survive a run — and doing it HERE, at the run, is what keeps the two
	// in order however the settings arrived.
	{
		const ibCompositionDescription& desc = GetCompositionDesc();

		// ⭐ THE RESOURCES ARE THE COMPOSITION'S OWN — declared once and computed by every output over
		// its own rows. They come from the DESCRIPTION, which is where they are saved from: they used
		// to be edited straight into the composer, so closing the report and opening it again showed
		// none of them (Max, 2026-08-24).
		composer.ClearResources();
		for (const ibResourceDescription& resource : desc.m_resources)
			composer.Resource(resource);   // whole — its name and its area with it

		// ⭐ …AND WHAT THE QUERY'S SELECTS SAY ABOUT THEIR FIELDS, from the same place and for the
		// same reason. A title belongs to a FIELD, a field belongs to a SELECT, and everything that
		// names one — a resource, a level, a printed column — reads it through the path
		// (ibTitleForPath). Empty is the ordinary state: only what somebody said is carried.
		composer.Selects() = desc.m_selects;

		// ⭐ AND WHAT THE WHOLE COMPOSITION SHOWS, from the same place and for the same reason — the
		// bottom of the pile every output and node adds to (SelectedFor).
		//
		// 🛑 IT WAS THE LAST SET STILL EDITED STRAIGHT INTO THE RUNNING COMPOSER. The settings window
		// read and wrote `CommonSelected()`, nothing ever carried the description's own into it, and
		// `ibDataComposer::Select` — the flat door that was the only other way to fill it — had no
		// callers at all. So what a person chose on the REPORT row lived until the report closed and
		// reached the file never, exactly as the resources above did before they moved.
		composer.CommonSelected() = desc.m_selected;

		// ⭐⭐ THE STRUCTURE OF WHAT COMPOSES — the reader's saved setting when there is one, variant
		// `[0]` when there is not. ONE question, asked of the composer, so the outputs and the
		// settings can never come from two different places.
		//
		// 🛑 IT READ THE DESCRIPTION'S FIRST VARIANT REGARDLESS, and that is what lost every per-node
		// edit: a reader set a grouping's own filter, the window handed it back, and this line put
		// the AUTHOR's structure over it on the next compose.
		// Asked of the SECTION — the question is about the structure, so it is put to the accessor that
		// answers it — and applied by the composer's one door, less what this base does not use.
		composer.ApplyAvailableStructure();
	}

	// …and the conditions the program fixed, over them all.
	ibFilterDescription fixed;
	fixed.Append(m_fixedSettings.m_filter);
	composer.ClearScope();
	for (const ibFilterNodeDescription& condition : fixed.m_nodes)
		composer.ScopeTo(condition);

	return composer;
}

namespace {

// The pointers do not outlive the call that handed the drivers over: an output holding a dangling one would be read on the next
// compose. On EVERY way out: a run that is cancelled or refused leaves by a throw, and it left them dangling.
struct ibDriverRelease {
	ibDataComposer& m_composer;
	~ibDriverRelease() {
		for (ibDataComposer::Output& output : m_composer.Outputs())
			output.m_driver = nullptr;
	}
};

} // namespace

bool ibComposeOutputs(ibDataComposer& composer, std::vector<std::shared_ptr<ibComposedDriverBase>>& outputs)
{
	outputs.clear();
	const ibDriverRelease release{ composer };
	for (ibDataComposer::Output& output : composer.Outputs()) {
		// ⭐⭐ THE RIGHT ONE FOR ITS SHAPE. A grouping's columns are the schema's; a cross-table's are made by its column dimension's
		// VALUES and are not known until they arrive. The composer states which; nothing here infers it from what arrives.
		if (output.Kind() == ibCompositionOutputKind::Table)
			outputs.push_back(std::make_shared<ibCrossComposeDriver>());
		else
			outputs.push_back(std::make_shared<ibGroupingComposeDriver>());
		output.m_driver = outputs.back().get();
	}
	return composer.Run();
}

// ⭐⭐ THE SHEET A COMPOSER FILLS — one heading, one layout, whoever asked for the sheet (valueDataComposition.h).
bool ibComposeSpreadsheet(ibDataComposer& composer, ibSpreadsheetComposeDriver& driver, const ibString& caption,
	const std::vector<ibParameterDescription>& parameters)
{
	const ibMetaData* const metaData = composer.GetMetaData();

	// THE HEADING SAYS WHAT WAS ASKED. A report without its conditions cannot be defended a week
	// later, and the conditions are not a second store — they are the filters the composition
	// already carries, read back through the same door the settings window reads.
	//
	// ⭐ …AND WHAT THE OTHER SETTINGS LET IT SAY (ibOutputParameter) — the report's own storey, the setting in
	// force. `Auto` is what a heading does by itself: a title and the conditions print, the parameters do not.
	const ibOutputParametersDescription& other = composer.GetCurrentOutputParametersDesc();
	const auto shows = [metaData, &other](ibOutputParameter parameter, bool autoShown) {
		return ibDataComposer::IsShown(ibStoredValue(other.ValueInForce(parameter), metaData), autoShown);
	};
	if (shows(ibOutputParameter::ShowTitle, true)) {
		// A title a person wrote, read in the reader's language — else what the report is called.
		const ibString title = ibStoredValue(other.ValueInForce(ibOutputParameter::Title), metaData).GetString();
		driver.SetTitle(title.IsEmpty() ? caption : ibBackendLocalization::GetTranslateGetRawLocText(title));
	}
	// …THE VALUES THE READER FILLED IN, as the query was given them — only the ones offered to the reader: a
	// value the author settles is not a condition anybody chose.
	if (shows(ibOutputParameter::ShowParameters, false)) {
		for (const ibParameterDescription& parameter : parameters) {
			if (!parameter.m_userSettable)
				continue;
			ibValue value;
			if (composer.GetParameter(parameter.m_name, value))
				driver.AddHeaderLine(ibBackendLocalization::GetTranslateGetRawLocText(parameter.GetTitle())
					+ ibT(": ") + value.GetString());
		}
	}
	// 🛑 IT PRINTED THE SCOPE AND NOT THE FILTER. This walked the flat list — the engine's own
	// per-fetch conditions — while everything a PERSON asked for lives in the filter in force. So a
	// report run with conditions printed a heading that said there were none, which is the one thing
	// a heading exists to prevent (2026-08-24).
	const std::vector<ibFilterNodeDescription> noConditions;
	const std::vector<ibFilterNodeDescription> conditions = shows(ibOutputParameter::ShowFilter, true)
		? composer.GetScopedFilterDesc().m_nodes : noConditions;
	const std::function<ibString(const ibFilterNodeDescription&)> textOfNode = [&](const ibFilterNodeDescription& node) -> ibString {
		// ⭐ THE LINE'S OWN LABEL WINS, AND THIS IS WHAT IT IS FOR. `m_presentation` is the wording a
		// person typed for the condition; it round-tripped through the file and the window and was
		// consulted by nothing at all (audit, 2026-08-24). A heading is exactly where somebody's own
		// phrasing of a condition belongs.
		if (!node.m_presentation.IsEmpty())
			return ibBackendLocalization::GetTranslateGetRawLocText(node.m_presentation);
		// ⭐ A GROUP IS ONE LINE, its conditions joined by its word: left out, a report run with "this OR that" was headed as one
		// with no condition at all (2026-12-31).
		if (node.m_kind == ibFilterNodeKind_Group) {
			const auto word = [](ibFilterGroupKind kind) { return ibValue::CreateEnumObject<ibValueEnumFilterGroupKind>(kind).GetString(); };
			const ibString joint = ibT(" ") + word(node.m_groupKind == ibFilterGroupKind_Or ? ibFilterGroupKind_Or : ibFilterGroupKind_And) + ibT(" ");
			ibString text;
			for (const ibFilterNodeDescription& child : node.m_children)
				if (const ibString said = child.m_use ? textOfNode(child) : ibString(); !said.IsEmpty())
					text += (text.IsEmpty() ? ibString() : joint) + said;
			if (text.IsEmpty())
				return text;   // nothing in it is asked
			return (node.m_groupKind == ibFilterGroupKind_Not ? word(ibFilterGroupKind_Not) + ibT(" ") : ibString()) + ibT("(") + text + ibT(")");
		}
		// …and generated otherwise. A SIDE READS AS ITS OWN TEXT — a field as its presentation, a
		// value as its value: the same rule the settings window prints a line by
		// (ibFilterTreeModel::GetValueByRow), so a heading and the window a person set it in cannot
		// word one condition two ways. A presentation is kept in every language it was written in and
		// read in the reader's, as the title above is — a heading line is text, not a cell PutArea reads.
		// …and a field with no wording of its own is called what the columns call it.
		const auto side = [&composer, metaData](const ibFilterOperandDescription& operand) {
			return operand.IsField()
				? ibBackendLocalization::GetTranslateGetRawLocText(operand.m_presentation.IsEmpty() ? composer.TitleForPath(operand.m_path) : operand.m_presentation)
				: ibStoredValue(operand.m_value, metaData).GetString();
		};
		return side(node.m_left) + ibT(" ") + ibValue::CreateEnumObject<ibValueEnumComparisonKind>(node.m_comparison).GetString()
			+ (ibComparisonTakesValue(node.m_comparison) ? ibT(" ") + side(node.m_right) : ibString());
	};
	for (const ibFilterNodeDescription& node : conditions)
		if (const ibString said = node.m_use ? textOfNode(node) : ibString(); !said.IsEmpty())   // a line switched off was not asked for
			driver.AddHeaderLine(said);

	// ⭐ EVERY OUTPUT PRINTS, one after another, onto the SAME sheet (Max: "you load the outputs and
	// then run once, and it fills the drivers"). Running the first one only is what made a second
	// output look dead: it was declared, settings and all, and never read.
	//
	// One driver for all of them — the document is one, and an output's block follows the previous
	// one down the page. A driver of its own comes when an output needs a different KIND of drawing
	// (a chart), which is a driver question, not a composition one.
	for (ibDataComposer::Output& output : composer.Outputs())
		output.m_driver = &driver;

	const ibDriverRelease release{ composer };
	return composer.Run();
}

// ⭐⭐ THE COMPOSITION'S OWN FETCH — one shot, not a page.
//
// The twin of ibValueModel::SubmitFetchAsync, and deliberately NOT it: a list rents a run and then
// serialises PORTIONS through the view door's lock, because a table is read a window at a time. A
// composition is not: one request produces one sheet, so there is nothing to serialise and no door to
// lock — what is borrowed is only the background thread and a connection of its own, so the window
// stays alive while the report is built.
//
// A refusal to rent (no job manager, nothing free, a headless test) means "read it here instead" —
// never "no data".
void ibValueDataComposition::SubmitFetchAsync(std::function<void()> work)
{
	if (!work)
		return;

	// ONE SHEET, ONE SLOT: a second Compose means the first read is no longer wanted.
	CancelFetch();

	// …and what the read cannot do for itself. What it raises goes to whoever asked for the report: nothing was rented.
	// A Compose pressed in a window rented first, and no expression could be worked out there — not `CurrentDate()`
	// (Max, 2026-12-29: "there is no runtime in this process").
	PrepareRun();

	// ⭐ THE RUN SAYS WHICH THREAD IT IS ON, because a rebuild asked FROM INSIDE it must
	// not wait for it (RebuildSource, the note there). Recorded on the run's own thread and
	// cleared however it leaves — a refusal leaves by a throw.
	const auto run = [work, this]() {
		struct ibOnThisThread {
			std::atomic<std::thread::id>& m_slot;
			explicit ibOnThisThread(std::atomic<std::thread::id>& slot) : m_slot(slot) { m_slot = std::this_thread::get_id(); }
			~ibOnThisThread() { m_slot = std::thread::id(); }
		} onThisThread{ m_fetchThread };
		work();
	};

	if (ibJobManager* const jobs = ibApplicationInstance::GetJobManager()) {
		try {
			// The handle is KEPT: CancelFetch waits on it, so a read cannot outlive this composition.
			m_fetchRun = jobs->StartBackground(
				[run](ibSession*) -> ibValue { run(); return ibValue(); },
				_("composing the report"),
				ibJobTenancy::Tenant);
			return;
		}
		catch (const ibCoreException&) {
			// Nothing to rent — fall through and read on this thread.
		}
	}

	run();
}

// Cooperative: the flag is raised and the run is waited out — it stops at its next row or line
// (ibSession::RunState says who listens).
void ibValueDataComposition::CancelFetch()
{
	if (!m_fetchRun)
		return;
	m_fetchRun->Cancel();
	m_fetchRun->Wait();
	m_fetchRun.reset();
}

// (GetFeatures / GetValueByRow / GetValueByMetaId / GetRowAt are GONE with the list surface — a
//  composition has no dataview rows to marshal a value out of. What it produces is a SHEET.)

const ibUniqueKey& ibValueDataComposition::GetSourceGuid() const
{
	if (const std::shared_ptr<const ibBackendQueryable> q = GetSourceQueryable())
		return q->GetQueryTableGuid();   // the key its source's metaobject keeps

	static const ibUniqueKey none;   // no source picked yet
	return none;
}

// (GetItemKey / ActivateItem are gone with the list surface: they keyed a DATAVIEW row, and a
//  composition has none. The drill-down never went through them — a composed cell carries its value
//  as a document parameter and the click ends in ibValue::ShowValue.)

// Forward the source's command SET — metadata-blind, whatever the descriptor lists is what shows. This
// is what puts a working command bar on a composition dropped onto any form, with no code written.
// ⭐⭐ THE COMPOSER NAMES ITS OWN VERBS. Compose and Settings are facts about a COMPOSITION — it
// reads, and it has settings to read by — not about whatever control happens to show it (Max,
// 2026-08-20: "those you do not need; they are determined by the composer itself"). A control lays
// out what it is given, so the same two appear wherever a composition is shown, and a spreadsheet
// document offers neither because it has neither.
//
// They land in the FORM's own toolbar when the composition is the form's main view — the control
// bound to it reports itself as such, and its bar is suppressed in favour of the form's.
void ibValueDataComposition::GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const
{
	// COMPOSE changes what is SHOWN, not what is stored — live even on a view-only form. The report's default button,
	// as Save and close is an object's (Max, 2026-11-12: "Compose is the main button too").
	commands.push_back(ibCommandItem(ibSpreadsheetModelCommand_Compose, ibT("Compose"), _("Compose"),
		ibPictureDescription(g_picComposeCLSID), true).SetModify(false).SetDefault(true));
	commands.push_back(ibCommandItem());   // separator — "show it" is not "arrange it"
	commands.push_back(ibCommandItem(ibSpreadsheetModelCommand_Settings, ibT("Settings"), _("Settings"),
		ibPictureDescription(g_picComposerSettingsCLSID), false).SetModify(false));
	// ⭐ AND THE VARIANTS — the settings the author NAMED, offered as a menu. A verb of the
	// composition like the two above: picking one sets the reader's setting and nothing is stored
	// as "the active variant" (ibDialogComposerSettings::ShowVariantPicker). Shows what is READ, so
	// it stays live on a view-only form.
	// …AND IT SHOWS ITS NAME, like Compose does: a tick-mark icon alone says nothing about what will
	// happen, and this is a verb a person looks for by word (Max, 2026-08-26).
	// …AND THE AUTHOR'S VARIANTS STAND APART FROM THE SETTINGS WINDOW TOO (Max, 2026-08-26). Four
	// groups, four questions: what the report SHOWS (compose) · how it is ARRANGED right now
	// (settings) · which of the AUTHOR's arrangements to take (variants) · what THIS person kept
	// (restore, save). A bar of seven equal buttons makes a reader find the one they want by reading
	// all seven.
	commands.push_back(ibCommandItem());   // separator — the author's named arrangements are their own group
	commands.push_back(ibCommandItem(ibSpreadsheetModelCommand_Variants, ibT("Variants"), _("Variants"),
		ibPictureDescription(g_picVariantsCLSID), true).SetModify(false));

	commands.push_back(ibCommandItem());   // separator — …and the reader's own shelf is another

	// ⭐ …AND THE READER'S OWN, beside the author's. Same shape, different shelf: a variant ships
	// with the application, a saved setting is what THIS person arranged and kept. Both show what
	// is READ — nothing in the base's data changes — so they stay live on a view-only form.
	commands.push_back(ibCommandItem(ibSpreadsheetModelCommand_RestoreSettings, ibT("RestoreSettings"), _("Restore settings"),
		ibPictureDescription(g_picRestoreSettingsCLSID), true).SetModify(false));
	commands.push_back(ibCommandItem(ibSpreadsheetModelCommand_SaveSettings, ibT("SaveSettings"), _("Save settings"),
		ibPictureDescription(g_picSaveSettingsCLSID), true).SetModify(false));

	// …then whatever the SOURCE offers, after a rule.
	if (const ibQueryableSourceDescriptor* holder = GetSourceDescriptor()) {
		const size_t before = commands.size();
		holder->GetCommandCollection(formType, commands);
		if (commands.size() > before)
			commands.insert(commands.begin() + before, ibCommandItem());   // separator
	}
}

// ⚠ NO ROW KEYS. The command surface is forwarded as it always was, but the anchor and the selection
// were DATAVIEW rows — a composition has none. A command that acts on "the current row" belongs to
// whatever shows the result (the sheet knows which value a cell carries), so an empty key is the
// honest argument here rather than one invented from a row that does not exist.
//
// The gridbox hands back an id it took from this very store, so it goes straight to the source.
// (A spreadsheet document has no store and never reaches here.)
void ibValueDataComposition::CallAsModelCommand(const ibActionId& id, ibBackendValueForm* srcForm)
{
	if (const ibQueryableSourceDescriptor* holder = GetSourceDescriptor())
		holder->CallAsCommand(id, ibUniqueKey(), ibUniqueKey(), {}, srcForm);
}

const ibSourceExplorer* ibValueDataComposition::GetSourceExplorer() const
{
	// Columns come from the QUERYABLE, not a metaobject — a composition is queryable-based.
	// ⭐ A COMPOSITION IS NOT A TABLE (Max, 2026-08-19): "the composer is seen as a table, but a
	// composer is not a table — what it is, is where it OUTPUTS: a spreadsheet document".
	//
	// The root used to be flagged a tabular section, and that one flag is what made the whole
	// product treat it as a list: `IsTableSource` reads the flag, so dragging the attribute onto a
	// form built a TABLEBOX, and a tablebox's source picker offered the composition while the
	// GRIDBOX's picker — the control that actually shows a composed report — offered nothing.
	//
	// Unflagged, it is an attribute like any other value: the box that shows it is the gridbox, and
	// what appears there is the DOCUMENT the composition composed.
	m_sourceExplorer->Reset(GetObjectTypeName(), GetObjectTypeName(), ibNOT_FOUND, g_valueDataCompositionCLSID, /*tableSection*/false);
	if (const ibQueryableSourceDescriptor* holder = GetSourceDescriptor())
		holder->FillSourceExplorer(*m_sourceExplorer);

	// …AND WHAT THE QUERY ADDS ON TOP. The source's fields are there because the rows are its rows; the
	// query's output columns are there because that is what the composition actually shows. Added, not
	// substituted — and a name the source already offers is not added twice.
	for (const ibQueryLowering::ibQueryOutputColumn& column : m_querySchema) {
		if (column.m_name.IsEmpty())
			continue;
		if (m_sourceExplorer->FindByName(column.m_name) != nullptr)
			continue;

		// BY NAME AND TYPE — an output the source's own fields above do not already hold is the query's (a walk,
		// a rename, a figure): it has no field of the source behind it, and the source does not meet the query.
		m_sourceExplorer->AppendColumn(column.m_name,
			column.m_col != nullptr ? column.m_col->GetColumnId() : ibNOT_FOUND,
			column.GetTypeDesc());
	}
	return m_sourceExplorer;
}

ibString ibValueDataComposition::GetSourceCaption() const
{
	if (const std::shared_ptr<const ibBackendQueryable> q = GetSourceQueryable())
		return GetSourceMetaObject() ?
			ibMetaTypeCaption(GetSourceMetaObject()->GetClassType()) + ibT(": ") + GetSourceMetaObject()->GetSynonym() : q->GetQueryName();

	// ⭐ A COMPOSITION OVER A QUERY HAS NO OBJECT TO BE NAMED AFTER — a person knows it by its report,
	// and the name the report carries for them is its variant's, in their language. It answered with
	// its own class name, so every report built on a query opened under the heading "DataComposition"
	// (the payroll demo, 2026-09-10). The variant is captioned the way its picker captions it — its synonym,
	// else its name: a name is still the report's word, the class name is nobody's (2026-11-03).
	const ibCompositionDescription& desc = GetCompositionDesc();
	if (!desc.m_variants.empty()) {
		// …the one in force; the first, where the setting is nobody's.
		const ibVariantDescription* const inForce = GetVariant();
		const ibString caption = ibVariantCaption(inForce != nullptr ? *inForce : desc.m_variants.front());
		if (!caption.IsEmpty())
			return caption;
	}

	return ibString();   // one nobody named has no heading: the class's name stood there, on the person's sheet
}

const ibMetaData* ibValueDataComposition::GetMetaData() const
{
	// SELECTION — which application to PICK / resolve a source FROM: the owner FORM's application, via the attach
	// chain. Non-cyclic: the form falls back to its SOURCE (this composer) for metadata, and the
	// composer's GetSourceMetaData reads from the VALUE (terminal), so the walk ends.
	if (const ibPropertyObject* o = GetAttachOwner())
		return o->GetMetaData();

	return ibApplicationInstance::GetActiveMetaData();
}

const ibMetaData* ibValueDataComposition::GetSourceMetaData() const
{
	// READ — the STORED source application, captured in RebuildSource. Returned straight from the field: no
	// owner-walk, no queryable re-resolve, so a form's metadata may fall back here without looping.
	// Nothing stored yet → the ACTIVE application.
	return m_sourceMetaData != nullptr ? m_sourceMetaData : ibApplicationInstance::GetActiveMetaData();
}

// --- settings surface -------------------------------------------------------

// THE SETTING OF A REPORT IN FORCE. Nothing is read again at a change of it: the sheet on show stays the one that was built, and
// the next Compose runs by the setting in force then.
class ibValueDataComposition::ibReportSettings : public ibSettingsHolder {
public:

	virtual ibDataComposer& GetSettingsComposer() const override { return m_report->GetModelComposer(); }
	virtual const ibSettingsDescription* GetSettingsDesc() const override { return &GetSettingsComposer().GetCurrentSettingsDesc(); }
	virtual ibSettingsDescription* UserSettings() override { return &GetSettingsComposer().UserSettings(); }
	virtual void RefetchAll() override {}
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_report->GetSourceGuid(); }
	virtual const ibCompositionDescription* GetSchemaDesc() const override { return &m_report->GetCompositionDesc(); }

	explicit ibReportSettings(ibValueDataComposition* report) : m_report(report) {}

protected:

	ibValueDataComposition* m_report;   // it holds the setting this is held by
};

// WHAT THE PROGRAM FIXED — kept by the report itself, so no setting put in force takes it away.
class ibValueDataComposition::ibReportFixedSettings : public ibReportSettings {
public:

	virtual const ibSettingsDescription* GetSettingsDesc() const override { return &m_report->m_fixedSettings; }
	virtual ibSettingsDescription* UserSettings() override { return &m_report->m_fixedSettings; }

	using ibReportSettings::ibReportSettings;
};

// …AND ITS PARTS: what narrows a report. How it is arranged and shown is the setting's in force - there is one of it.
class ibValueDataComposition::ibValueReportFixedSettings : public ibValueCompositionSettings {
public:

	virtual bool HasPart(Part part) const override { return part == eFilter || part == eParameters; }

	explicit ibValueReportFixedSettings(ibValueDataComposition* report)
		: ibValueCompositionSettings(report, std::make_shared<ibReportFixedSettings>(report)) {}
};

ibValueCompositionSettings& ibValueDataComposition::GetSettings()
{
	if (m_settingsValue == nullptr) {
		m_settingsValue = ibValueHoldPtr<ibValueCompositionSettings>(new ibValueCompositionSettings(this, std::make_shared<ibReportSettings>(this)));
	}
	return *m_settingsValue;
}

ibValueCompositionSchema& ibValueDataComposition::GetSchema()
{
	if (m_schemaValue == nullptr)
		m_schemaValue = ibValueHoldPtr<ibValueCompositionSchema>(new ibValueCompositionSchema(this));
	return *m_schemaValue;
}

const ibVariantDescription* ibValueDataComposition::GetVariant() const
{
	const ibSettingsDescription& inForce = m_composer.GetCurrentSettingsDesc();
	const std::vector<ibVariantDescription>& variants = GetCompositionDesc().m_variants;
	const auto found = std::find_if(variants.begin(), variants.end(),
		[&inForce](const ibVariantDescription& variant) { return variant.m_settings == inForce; });
	return found != variants.end() ? &*found : nullptr;
}

void ibValueDataComposition::SetVariant(const ibString& name)
{
	const std::vector<ibVariantDescription>& variants = GetCompositionDesc().m_variants;
	const auto chosen = std::find_if(variants.begin(), variants.end(),
		[&name](const ibVariantDescription& variant) { return variant.m_name.IsSameAs(name, false); });
	if (chosen == variants.end()) {
		ibString known;
		for (const ibVariantDescription& variant : variants)
			known += (known.IsEmpty() ? ibString() : ibString(ibT(", "))) + variant.m_name;
		ibBackendRuntimeException::Error(_("The report has no variant '%s'; it has: %s"), name, known);
	}
	m_composer.SetUserSettingsDesc(chosen->m_settings);
}

bool ibValueDataComposition::Init(ibValue** paParams, const long lSizeArray)
{
	ibValueCompositionSchema* schema = nullptr;
	if (lSizeArray < 1 || paParams[0]->IsEmpty())
		return true;
	if (paParams[0]->ConvertToValue(schema) && schema != nullptr)
		ApplyCompositionDesc(ibCompositionDescription(schema->GetCompositionDesc()));
	else
		ApplyQueryText(paParams[0]->GetString());
	return true;
}

bool ibValueDataComposition::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const std::int64_t prop = m_members.GetPropData(lPropNum);
	if (prop == enSchema) {
		GetSchema();
		pvarPropVal = m_schemaValue;
		return true;
	}

	// ARRANGING IS ASKING — the variants reach the composer when the source is built (EnsureSourceBuilt).
	EnsureSourceBuilt();
	switch (prop) {
	case enSettings:
		GetSettings();
		pvarPropVal = m_settingsValue;
		return true;
	case enFixedSettings:
		if (m_fixedSettingsValue == nullptr)
			m_fixedSettingsValue = ibValueHoldPtr<ibValueCompositionSettings>(new ibValueReportFixedSettings(this));
		pvarPropVal = m_fixedSettingsValue;
		return true;
	case enVariant:
		if (const ibVariantDescription* const variant = GetVariant())
			pvarPropVal = GetSchema().GetPart(ibValueCompositionSchema::eVariants).ConvertToType<ibValueModelVariants>()
				->GetVariant(variant - GetCompositionDesc().m_variants.data());
		return true;   // …a setting of nobody's: Undefined
	}
	return false;
}

bool ibValueDataComposition::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	switch (m_members.GetPropData(lPropNum)) {
	case enSchema: {
		ibValueCompositionSchema* schema = nullptr;
		if (!varPropVal.ConvertToValue(schema) || schema == nullptr)
			ibBackendRuntimeException::Error(_("A schema is given as CompositionSchema, not as %s"), varPropVal.GetClassName());
		ApplyCompositionDesc(ibCompositionDescription(schema->GetCompositionDesc()));   // a copy first: it may be this report's own
		return true;
	}
	case enSettings:
		EnsureSourceBuilt();
		if (varPropVal.GetType() == ibValueTypes::TYPE_EMPTY)
			m_composer.ClearUserSettings();   // given up: the author's is in force again
		else
			SetUserSettingsDesc(ibValueCompositionSettings::GetSettingsDesc(varPropVal));
		return true;
	case enFixedSettings: {
		// Taken of it: the parts there are (ibValueReportFixedSettings).
		const ibSettingsDescription given = ibValueCompositionSettings::GetSettingsDesc(varPropVal);
		m_fixedSettings.m_filter     = given.m_filter;
		m_fixedSettings.m_parameters = given.m_parameters;
		return true;
	}
	case enVariant:
		EnsureSourceBuilt();
		SetVariant(ibValueModelVariants::GetVariantName(varPropVal));
		return true;
	}
	return false;
}

void ibValueDataComposition::FillMembers(ibMemberTable& helper) const
{
	helper.AppendConstructor(1, ibT("DataComposition(schema : CompositionSchema | string)"));

	helper.AppendProp(ibT("Schema"), enSchema);
	helper.AppendProp(ibT("Settings"), enSettings);
	helper.AppendProp(ibT("Variant"), enVariant);
	helper.AppendProp(ibT("FixedSettings"), enFixedSettings);

	helper.AppendProc(ibT("Refresh"), ibT("Refresh()"));
	// 🛑 ONE PARAMETER, SAID IN THE NUMBER AND NOT ONLY IN THE HELP TEXT. The two-argument form takes the
	// second string as the text a person reads and declares NO parameters, so the documented call was
	// refused by the language before it reached the report: "Too many parameters passed to 'Compose'"
	// (found 2026-09-12, composing a report from a script).
	helper.AppendFunc(ibT("Compose"), 1, ibT("Compose(output : CompositionSpreadsheetOutput | CompositionTableOutput)"));
	helper.AppendProc(ibT("SetParameter"), 2, ibT("SetParameter(name : string, value)"));
}

bool ibValueDataComposition::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum) {
	case 0:   // Refresh — for a report that means BUILD IT AGAIN, with whatever the settings now say.
		RefreshComposerSettings();
		Compose();
		return true;
	case 2:
		SetParameter(paParams[0]->GetString(), *paParams[1]);
		return true;
	}
	return false;
}

// ⭐ AN OUTPUT, AND IT HOLDS THE TARGET (Max, 2027-01-01): what a report is written into is no business of the report's. THREE
// ANSWERS, AND NONE STANDS FOR ANOTHER: a refusal is raised; False — the report had no output to run; True — it ran, and
// whether it found anything is the output's to say (IsEmpty).
bool ibValueDataComposition::CallAsFunc(const long /*lMethodNum*/, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	ibValueCompositionOutput* output = nullptr;
	if (lSizeArray < 1 || !paParams[0]->ConvertToValue(output) || output == nullptr)
		ibBackendRuntimeException::Error(_("Compose is given an output, and the output its target: New CompositionSpreadsheetOutput(sheet), New CompositionTableOutput(table)"));
	pvarRetValue = output->Compose(*this);
	return true;
}

// ⭐ A PARAMETER OF THE REPORT, GIVEN BY THE FORM IT STANDS ON — a period typed into the form's own two fields, as a list is given
// one (ibValueDynamicList::SetParameter). It is the READER'S setting, the one the settings window edits: both show the
// same, and the next Compose reads it (2026-12-30). One the report works out itself is refused: the expression would win.
void ibValueDataComposition::SetParameter(const ibString& name, const ibValue& value)
{
	RefreshComposerSettings();
	GetSettings().GetPart(ibValueCompositionSettings::eParameters).ConvertToType<ibValueModelParameterValues>()->SetParameter(name, value);
}

// --- ibPropertyObject -------------------------------------------------------


void ibValueDataComposition::OnPropertyRefresh()
{
	// See the header: the inspector shows "Settings..." and nothing else. Hidden rather than
	// removed — what they hold still serialises, and the settings window still edits the query.
	HideProperty(m_propertySource, true);
}
void ibValueDataComposition::OnPropertyChanged(ibProperty* property, const ibVariant& /*oldValue*/, const ibVariant& /*newValue*/)
{
	if (m_propertySource == property)
		RebuildSource();
	RefreshComposerSettings();
}

bool ibValueDataComposition::ReadProperty(const ibDataNode& node)
{
	// ⚠ THE SOURCE IS NOT READ HERE ANY MORE, and that is the point of the id being in the
	// description. ibPropertyDynamicSource reads by RESOLVING (`SetQueryable(factory->ResolveById(id))`)
	// and `SetQueryable(nullptr)` writes ibNOT_FOUND back — so a composition read before its metatype
	// registered did not merely fail to describe its query, it FORGOT WHICH TABLE IT WAS. The
	// description keeps the number whatever the world knows at the moment of reading; the property is
	// filled from it later, by Apply(), when resolving can succeed.

	// ⭐⭐ AND NOT A WORD ABOUT WHAT IT MEANS. Reading stores what the composition IS; working out what
	// its query means is the OTHER act (ApplySource — see SetQueryText, where the two were separated
	// for the editor), and it belongs to whoever ASKS for the composition. The cell it lives in makes
	// that the rule: ibVariantComposition refreshes on GetComposition() and never on a load.
	//
	// 🛑 A COMPOSER IS READ WITH THE TREE. Since it became a metaobject of its own, a composition is
	// read in the LOAD pass — while the tables its query names announce themselves in the RUN pass
	// afterwards — so describing the query here asked about metatypes that had not spoken yet and
	// recorded an error about a name that resolves perfectly a moment later. A composition on a FORM
	// never showed it: a form is read when it opens, with everything already up.
	//
	// ⚠ AND NOTHING IS SYNCHRONISED HERE EITHER. If getting the composition needed something to be
	// brought up to date on the side first, the split would not be a split at all — asking is the
	// whole of it (Max). What the TEXT asks for is added by the refresh, at the asking.
	// ⚠ AGAINST ITS OWN APPLICATION — the one this composition was made with. The values inside a
	// saved composition (a filter's right side, a parameter) are references and enum members, and
	// those are built by the metadata, not by the value factory.
	return ibBackendCompositionDescriptionMemory::ReadNode(node, GetCompositionDesc(), GetSourceMetaData());
}

// …AND THE OTHER HALF OF THE TRANSLATION: a description becomes live objects. Nothing here reads a
// node — what a record LOOKS like was settled in compositionDescription.cpp — this only puts the
// pieces where a running composition keeps them.

bool ibValueDataComposition::WriteProperty(ibDataNode& node) const
{
	return ibCompositionDescriptionMemory::WriteNode(node, GetCompositionDesc());
}

// Register the type — runtime / studio know "DataComposition".
VALUE_TYPE_REGISTER(ibValueDataComposition, "DataComposition", g_valueDataCompositionCLSID);
// (The row type is gone with the dataview surface: there is no return LINE where there are no rows.)
