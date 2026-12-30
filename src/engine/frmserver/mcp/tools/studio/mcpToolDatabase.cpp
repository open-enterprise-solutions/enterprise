////////////////////////////////////////////////////////////////////////////
//	Description : save, apply, roll back — the three the buttons take
////////////////////////////////////////////////////////////////////////////
//
// ⭐ THE SAME FUNCTION THE MENU CALLS, not a second one that agrees with it. The three verbs are
// asked OF THE APPLICATION and answered by whatever is watching it — the studio's own tree, in
// a process that has one; the Application menu redirects into them and so does this file. Nothing
// is re-implemented here — each of these tools is a refusal or two and one call.
//
// ⭐ AND WHETHER ANYTHING CAN DO IT IS THE APPLICATION'S ANSWER, not a test made here. A runtime
// host has nothing watching, restructuring is not something it does, and the refusal comes back in
// words — so there is no second "are we in the studio?" in this file to drift from the first.
//
// ⚠ APPLYING IS CONSEQUENTIAL AND SAYS SO. The decision is brought WITH the call rather than asked
// back over the socket, because a transaction is held open while it is being made: an assistant
// that went away to think would hold the database open while it did. `confirm: false` therefore
// means "go all the way and roll it back" — a real pass, not a rehearsal — and what comes back is
// the ledger it declined.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"

#include "backend/appData.h"                  // database_unload - the base's SaveDatabase
#include "backend/metadataApplication.h"
#include "backend/compiler/scriptCheck.h"   // a shared module, compiled the way app_check asks
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/restructureInfo.h"
#include "backend/metaCollection/metaDiff.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"   // a field with no type
#include "backend/metaCollection/metaTemplateObject.h"              // …and a composer with no name
#include "backend/metaCollection/partial/dataReport.h"              // …and a report with no composer
#include "backend/metaCollection/metaSectionObject.h"                // …and an object no section leads to
#include "backend/metaCollection/partial/commonObject.h"             // …and a register the save would refuse
#include "backend/metaCollection/partial/accountingRegister.h"       // …and a dimension two accounts share that one of them does not keep
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "core/fileSystem.h"                  // ibPathOf - the unload's size

#include <filesystem>

namespace {

// The application these three verbs are asked of, refused in words when there is none.
//
// ⭐ IT USED TO HAND BACK THE TREE. That made the tool one of sixty sites that reached into the
// metadata for a watcher and called a method on it — so the tool could only run where a studio
// existed, and reached only the FIRST of several. The verbs now live on the application itself
// (metaData.h), which is what a tool should be talking to; whether anything is watching, and which
// of them can actually do it, is answered in there.
ibMetaDataApplicationBase* OpenApplication(ibString& refusal)
{
	ibMetaDataApplicationBase* metaData = activeMetaData;

	if (metaData == nullptr || !metaData->IsOpen()) {
		refusal = ibMcpText("No application is open.");
		return nullptr;
	}

	return metaData;
}

using ibArg = ibMcpTool::ibMcpArgument;

// database_diff's arguments — declared once and read through the same objects.
const ibArg& ArgProperties() { static const ibArg a(ibT("properties"), ibArg::Kind::Flag, ibMcpText("Also list the individual PROPERTIES that differ on a changed object. Off by default: a rename shows as one changed object, and the property rows are the detail behind it.")); return a; }
const ibArg& ArgLimit() { static const ibArg a(ibT("limit"), ibArg::Kind::Whole, ibMcpText("At most this many entries. A first apply of a fresh application differs in everything, and the whole list says less than its first page. Default 200.")); return a; }

// The word a caller acts on. The enum's own spelling is about two applications being compared
// side by side; here one side IS the database, so left and right have names.
ibString StatusWord(ibMetaDiffStatus status)
{
	switch (status) {
	case ibMetaDiffStatus::OnlyInRight: return ibT("added");     // in the application, not in the base
	case ibMetaDiffStatus::OnlyInLeft:  return ibT("removed");   // in the base, gone from the application
	case ibMetaDiffStatus::Changed:     return ibT("changed");
	case ibMetaDiffStatus::Reordered:   return ibT("reordered"); // the same children in another order
	default:                            return ibT("same");
	}
}


// ⭐ WHAT DIFFERS BETWEEN THE BASE AND THE APPLICATION, in objects — database_diff's list, and the account
// app_apply gives of what it carried (#311). One rendering for both, so what a caller was shown before an apply
// and what the apply says it did are the same words. Answers how many differ; at most `limit` of them are
// rendered into `entries`, the rest only counted - a truncated list must not lie about the total.
int ListDifferences(const std::vector<ibMetaDiffRecord>& records, bool withProperties, std::int32_t limit,
	std::vector<ibDataValue>& entries)
{
	int differing = 0;

	for (const ibMetaDiffRecord& record : records) {

		// ⭐ DELETED IN THE APPLICATION, HELD BY THE BASE: a removal. A deleted object stays in the tree until the
		// application is written, so the walk paired it with the base's and said "changed" — or "same", and a deleted
		// role was not in the list at all.
		const bool removed = record.m_left != nullptr && record.m_right != nullptr
			&& record.m_right->IsDeleted() && !record.m_left->IsDeleted();

		// Group rows are the tree's own scaffolding (Catalogs, Documents, …) and say nothing
		// a caller can act on; an unchanged object says nothing either. Both are skipped so
		// what remains is the answer rather than the walk.
		if (record.IsGroup() || (record.m_status == ibMetaDiffStatus::Same && !removed))
			continue;

		if (record.IsProperty() && !withProperties)
			continue;

		// 🛑 CREATED AND DELETED WITHOUT EVER BEING APPLIED IS NOT A DIFFERENCE. An object marked
		// deleted stays in the tree until the application is written, so one that the database
		// has never heard of shows up here as ADDED — and a caller reading the diff is told to
		// expect a table for something metadata_get answers "nothing has this id" about. Anything
		// the database DOES hold still reports, deleted or not: that is a removal, which is the
		// one thing this list must never hide.
		if (record.m_status == ibMetaDiffStatus::OnlyInRight) {
			const ibValueMetaObject* object = record.GetAnyObject();
			if (object != nullptr && object->IsDeleted())
				continue;
		}

		differing++;

		if ((int)entries.size() >= limit)
			continue;

		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();

		entry->SetValue(ibT("status"), removed ? StatusWord(ibMetaDiffStatus::OnlyInLeft) : StatusWord(record.m_status));

		if (record.IsProperty()) {
			entry->SetValue(ibT("property"), record.m_propertyName);
			entry->SetValue(ibT("inDatabase"), record.m_leftValue);
			entry->SetValue(ibT("inApplication"), record.m_rightValue);
		}
		else if (const ibValueMetaObject* object = record.GetAnyObject()) {
			ibMcpSayObject(object, *entry);
		}

		entry->AddField(ibT("depth"), ibDataValue::Int((std::int64_t)record.m_depth));

		entries.push_back(ibDataValue::Child(entry));
	}

	return differing;
}


// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgConfirm()
{
	static const ibArg s_a(ibT("confirm"), ibArg::Kind::Flag,
		ibMcpText("true commits it. false runs the whole apply and rolls it back, so the answer "
			  "describes exactly what would happen. REQUIRED - there is no default, because "
			  "neither answer is safe to assume."), /*required*/ true);
	return s_a;
}

} // namespace

//---------------------------------------------------------------------------
// app_save
//---------------------------------------------------------------------------

class ibMcpToolAppSave : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("app_save"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("saving the application");
	}

	ibString GetDescription() const override
	{
		// 🛑 THIS TEXT WAS TRUE, THEN FALSE FOR TWO DAYS, THEN TRUE AGAIN, AND IT NEVER MOVED.
		// SaveApplication was given saveApplicationFlag on 2026-09-04 — the flag that opens the
		// RESTRUCTURE branch, handed over to reach something else entirely — and from that moment a
		// plain save issued DDL: ten CREATE TABLE and six ALTER TABLE during saves alone, measured
		// 2026-09-05. The description was then corrected to say so, which was the right thing to do
		// about a false text; the flag went back on the same day (issue #85), and this went with it.
		//
		// ⭐ THE LESSON WORTH KEEPING IS NOT ABOUT THE WORDING. What a verb DOES is decided in the
		// engine, and a description that follows it around is the second copy of a fact. Both times
		// the text was wrong, the fix was in the save path.
		return ibMcpText("Store the application as it stands, so it survives closing the studio and "
			"logging in again. It does NOT touch the database structure and does NOT become the "
			"application the base runs - that is app_apply, and the two are separate "
			"because they are two intentions. This is the diskette: cheap, safe, and the thing to "
			"do before stopping work.\n"
			"WHAT A SAVE LEAVES BEHIND IS A DIFFERENCE, and that is the point: the stored "
			"application and the running one now disagree, database_diff says how, and the next "
			"apply - or the next time this base is opened - is what closes it. A restructure that "
			"fails leaves the same difference rather than losing the work.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {  };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaDataApplicationBase* application = OpenApplication(refusal);
		if (application == nullptr)
			return false;

		// 🛑 THE REFUSAL NAMES THE OBJECT AND THE FAULT (the engine reads them out of the ledger). An assistant that
		// cannot see WHY a save failed reads it as a hiccup, carries on, and reasons about an application the
		// database never received — a chart of accounts was lost exactly this way (2026-08-31).
		if (!application->SaveApplication(refusal))
			return false;

		result.AddField(ibT("saved"), ibDataValue::Bool(true));
		// ⭐ AND THE NOTE SAYS WHAT IS NOW OUTSTANDING, which is the useful half of a save. It said
		// this before, then said the opposite for the two days the save was restructuring, and says
		// it again — see the description above for why the text was never the thing to fix.
		result.SetValue(ibT("note"),
			ibMcpText("Stored. The base still runs the previously applied application - "
			  "database_diff says what it does not yet have."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolAppSave);

//---------------------------------------------------------------------------
// Application directories use the same metadata door as the Studio menu.
//---------------------------------------------------------------------------

namespace {
const ibArg& ArgDirectory()
{
	static const ibArg argument(ibT("directory"), ibArg::Kind::Text,
		ibMcpText("A dedicated application export directory on the studio host. "
			"Keep it inside a source repository, alongside the local database directory."), true);
	return argument;
}
const ibArg& ArgImportConfirm()
{
	static const ibArg argument(ibT("confirm"), ibArg::Kind::Flag,
		ibMcpText("true permits replacing the edited application with the selected files. "
			"false refuses without reading or changing metadata."), true);
	return argument;
}
}

class ibMcpToolAppExportFiles : public ibMcpTool {
public:
	virtual ibString GetName() const override { return ibT("app_export_files"); }
	virtual ibString GetActivity(const ibDataNode&) const override { return ibMcpText("exporting application files"); }
	virtual ibString GetDescription() const override
	{
		return ibMcpText("Export application metadata to text files for version control: a part is its name's folder "
			"under its type's (Catalog/Goods/node.json, the node in the engine's JSON form), a module's text and a "
			"binary are files beside it. Replaces a dedicated export directory, refusing unrelated files. Does not "
			"save or apply the database or export records.");
	}
	virtual const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> argumentArray = { ArgDirectory() };
		return argumentArray;
	}
	virtual bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaDataApplicationBase* application = OpenApplication(refusal);
		if (application == nullptr) return false;
		if (!application->AccessRight_DataAdministration()) {
			refusal = ibMcpText("Not enough access rights for this user.");
			return false;
		}
		if (!application->SaveApplicationToFiles(ArgDirectory().Text(params))) {
			refusal = ibMcpText("The application files could not be exported.");
			return false;
		}
		result.SetValue(ibT("directory"), ArgDirectory().Text(params));
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolAppExportFiles);

class ibMcpToolAppImportFiles : public ibMcpTool {
public:
	virtual ibString GetName() const override { return ibT("app_import_files"); }
	virtual ibString GetActivity(const ibDataNode&) const override { return ibMcpText("importing application files"); }
	virtual ibString GetDescription() const override
	{
		return ibMcpText("Replace the edited application with metadata from an application export directory "
			"on the studio host. Reads and validates every referenced file before replacing metadata. "
			"Requires confirm=true, closes open editors, and discards their edits. Does not save or apply: "
			"use app_check, database_diff, app_save and app_apply afterwards.");
	}
	virtual const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> argumentArray = { ArgDirectory(), ArgImportConfirm() };
		return argumentArray;
	}
	virtual bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaDataApplicationBase* application = OpenApplication(refusal);
		if (application == nullptr) return false;
		if (!ArgImportConfirm().Flag(params)) {
			refusal = ibMcpText("Importing replaces the edited application. Pass confirm=true to proceed.");
			return false;
		}
		if (!application->AccessRight_DataAdministration() || !application->IsEditable()) {
			refusal = ibMcpText("The application is read-only or access is denied.");
			return false;
		}
		if (!application->LoadApplicationFromFiles(ArgDirectory().Text(params))) {
			refusal = ibMcpText("The application files could not be imported.");
			return false;
		}
		result.SetValue(ibT("directory"), ArgDirectory().Text(params));
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolAppImportFiles);

//---------------------------------------------------------------------------
// database_unload
//---------------------------------------------------------------------------
//
// ⭐ THE BASE AS A FILE — the studio's Save database, the same SaveDatabase the menu writes with: the
// application, its records and its accounts in one zip, read back by Load database or `appstudio
// --load-database`. It was the one step of building a demo an assistant could not take: the menu only.

namespace {
const ibArg& ArgUnloadFile()
{
	static const ibArg argument(ibT("file"), ibArg::Kind::Text,
		ibMcpText("The file to write, on the machine the base runs on (the studio's for a file base). Its extension is "
			"the unload's own, .osv."), true);
	return argument;
}
const ibArg& ArgUnloadConfirm()
{
	static const ibArg argument(ibT("confirm"), ibArg::Kind::Flag,
		ibMcpText("true writes it. The file holds every record of the base and its users' accounts with their "
			"password hashes, so nothing is written without it."), true);
	return argument;
}
}

class ibMcpToolDatabaseUnload : public ibMcpTool {
public:
	virtual ibString GetName() const override { return ibT("database_unload"); }
	virtual ibString GetActivity(const ibDataNode&) const override { return ibMcpText("unloading the database"); }
	virtual ibString GetDescription() const override
	{
		return ibMcpText("Write the whole base to one file - the application the database runs, every record and the "
			"users' accounts - as the studio's Save database does; Load database, or `appstudio --file=<folder> "
			"--load-database=<file>`, makes a base from it. The APPLIED application is what goes: app_apply first "
			"when there are edits. It takes the base ALONE, as a load does: refused while anyone else is in it - an "
			"application started with app_run included, so app_stop it first. Requires confirm=true.");
	}
	virtual const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> argumentArray = { ArgUnloadFile(), ArgUnloadConfirm() };
		return argumentArray;
	}
	virtual bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaDataApplicationBase* application = OpenApplication(refusal);
		if (application == nullptr) return false;
		if (!ArgUnloadConfirm().Flag(params)) {
			refusal = ibMcpText("The unload holds every record and the users' accounts. Pass confirm=true to write it.");
			return false;
		}
		if (!application->AccessRight_DataAdministration()) {
			refusal = ibMcpText("Not enough access rights for this user.");
			return false;
		}
		const ibString file = ArgUnloadFile().Text(params);
		if (!appData->SaveDatabase(file)) {
			refusal = ibString::Format(ibMcpText("The base could not be written into '%s'."), file);
			for (const ibString& said : ibBackendException::DrainLastErrors())
				refusal += ibT("\n") + said;
			return false;
		}
		std::error_code error;
		const std::uintmax_t bytes = std::filesystem::file_size(ibPathOf(file), error);
		result.SetValue(ibT("file"), file);
		result.AddField(ibT("bytes"), ibDataValue::Int(error ? 0 : (std::int64_t)bytes));
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolDatabaseUnload);

//---------------------------------------------------------------------------
// app_apply
//---------------------------------------------------------------------------

// The shared modules app_check complains of, by name - defined beside its audit, below.
static std::vector<ibDataValue> GetBrokenModules(ibMetaData* metaData);

class ibMcpToolAppApply : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("app_apply"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ArgConfirm().Flag(params)
			? ibMcpText("applying the application to the database")
			: ibMcpText("rehearsing what applying the application would do");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Make the edited application the one the database holds - the studio's "
			"Update database. Code as much as structure: the application runs what the "
			"database holds, so an edited module gets to the running application only through this, and "
			"then after a restart (app_run restart). READ database_diff FIRST: this writes DDL and can "
			"take the base exclusively - an application started from here holds it until app_stop ends it. "
			"With confirm=false it goes all the way and then rolls "
			"back, answering with the ledger of every CREATE, ALTER and DROP it would have made - "
			"which is the only way to see the schema changes in advance, because the engine has "
			"no rehearsal mode by design. What is rolled back is the structure: the application "
			"itself is stored first either way, as the studio's button stores it, and survives "
			"closing the studio - app_rollback takes the database's copy back. Saving first "
			"costs nothing here - app_save stores the application without touching the "
			"structure, so the ledger this hands back still holds everything the base has not got.\n"
			"THE ANSWER: `changes` counts the objects the apply carried - the list database_diff gave just "
			"before it, in `objects` (`shown` when it is longer than that) - and `ledger` is the structure "
			"work that needed, `structureChanges` long. They differ by design: a module, a form, a data "
			"tool or a report lives in no table, so an apply of only those has many changes and an "
			"empty ledger.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgConfirm() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaDataApplicationBase* application = OpenApplication(refusal);
		if (application == nullptr)
			return false;

		// ⚠ NO DEFAULT. A missing `confirm` is refused rather than read as either answer: assuming
		// true writes to a live database on a forgotten argument, and assuming false makes a
		// caller who meant to apply believe they did.
		auto asked = params.FindField(ArgConfirm().Name());

		if (!asked || asked->Kind() != ibDataKind::Bool) {
			refusal = ibMcpText("Say confirm: true to write this to the database, or confirm: false to "
				"see what it would do and roll back. Nothing was done.");
			return false;
		}

		const bool commit = asked->AsBool();

		// ⭐⭐ WHAT THE APPLY CARRIES, IN OBJECTS - taken BEFORE it, because afterwards the base holds it and there is
		// nothing left to compare (#311). The ledger below is the STRUCTURE the apply touched, and that is not the
		// same question: seventy-six data tools, seventy-five reports and their attributes need no table, so a
		// whole apply of them came back as `changes: 0` with an empty ledger while database_diff had listed every one
		// a moment earlier and was empty a moment later. The caller could not tell whether its work got in.
		std::vector<ibDataValue> objects;
		int carried = 0;
		if (ibMetaDataApplicationBase* const baseline = application->GetApplication())
			carried = ListDifferences(ibMetaDiffWalker::Walk(baseline->GetRootMetaObject(), application->GetRootMetaObject()),
				/*withProperties*/ false, /*limit*/ 200, objects);

		// WHAT THE LEDGER SAID, captured as the decision is made — afterwards it belongs to the
		// next apply, and a caller that declined would have nothing to show for it.
		std::vector<ibDataValue> ledger;
		bool sawErrors = false;

		// …AND HOW MUCH OF IT WE HAD SEEN BY THEN. The decision is made BEFORE the restructuring
		// runs, so everything the apply itself records — the DDL as it lands, a failure partway —
		// arrives after this snapshot and used to be dropped on the floor: the tool answered with
		// the plan and never with the outcome. See the second pass below.
		size_t capturedUpTo = 0;

		// 🛑 AND WHETHER THE RUN EVER GOT THIS FAR, which is a different question from what it
		// decided. `decide` is called at the one moment the ledger is complete and the transaction
		// is still open; an apply that could not START — the base held by another session, so the
		// builder never gets its exclusive — returns before reaching it.
		//
		// Without this the rehearsal LIED. `confirm: false` fell into the "rolled back as asked"
		// branch on any outcome, so a refusal the engine had spelled out in words came back as
		// `changes: 0` with a calm note, which reads as "there is nothing to do" — while
		// database_diff answered three differences in the same second (measured 2026-09-05). The
		// same failure was reported as a failure when committing and as a clean rehearsal when not.
		bool decisionReached = false;

		const auto appendEntry = [&ledger](const ibRestructureInfo::Entry& entry) {
			std::shared_ptr<ibDataNode> line = std::make_shared<ibDataNode>();
			line->SetValue(ibT("level"), ibString(
				entry.type == ibRestructure::error ? ibT("error")
				: entry.type == ibRestructure::warning ? ibT("warning") : ibT("info")));
			line->SetValue(ibT("what"), entry.descr);
			ledger.push_back(ibDataValue::Child(line));
		};

		const bool applied = application->ApplyApplication(refusal,
			[&appendEntry, &capturedUpTo, &sawErrors, &decisionReached, commit](const ibRestructureInfo& info) {

				decisionReached = true;

				for (const auto& entry : info)
					appendEntry(entry);

				capturedUpTo = info.Count();
				sawErrors = info.HasErrors();

				// ⭐ AN ERROR DECIDES FOR ITSELF. A ledger carrying errors is rolled back whatever
				// was asked — confirming an apply is confirming the CHANGE, not overriding the
				// engine's own account of it going wrong.
				return commit && !info.HasErrors();
			});

		// ⭐⭐ AND THE SECOND HALF: WHAT THE APPLY ITSELF SAID.
		//
		// The callback above runs at the DECISION, which is before any of it happens. Everything the
		// restructuring records while it runs — each table created or altered, each column added,
		// and any failure partway through — lands in the ledger after that snapshot was taken, and
		// this tool used to return the plan while dropping the outcome. The caller then had a
		// confident-looking answer describing something that had not been done yet.
		//
		// Read from where the snapshot ended, so nothing is reported twice and nothing is lost.
		{
			const ibRestructureInfo& live = ibMetaDataApplicationBase::GetRestructureInfo();
			for (size_t i = capturedUpTo; i < live.Count(); ++i)
				appendEntry(live.At(i));

			if (live.HasErrors())
				sawErrors = true;
		}

		result.AddField(ibT("changes"), ibDataValue::Int((std::int64_t)carried));
		result.AddField(ibT("objects"), ibDataValue::Array(objects));
		if ((int)objects.size() < carried)
			result.AddField(ibT("shown"), ibDataValue::Int((std::int64_t)objects.size()));
		result.AddField(ibT("structureChanges"), ibDataValue::Int((std::int64_t)ledger.size()));
		result.AddField(ibT("ledger"), ibDataValue::Array(ledger));
		result.AddField(ibT("applied"), ibDataValue::Bool(applied));

		if (applied) {
			// AN APPLICATION WHOSE SHARED MODULE DOES NOT COMPILE OPENS FOR NOBODY: applied without a word, it was found out by the
			// next session, refused at its start (2026-12-30).
			if (std::vector<ibDataValue> broken = GetBrokenModules(application); !broken.empty()) {
				result.AddField(ibT("doesNotCompile"), ibDataValue::Array(std::move(broken)));
				result.SetValue(ibT("warning"), ibMcpText("The base holds it now, and no session will open: a shared module does not "
					"compile. Correct it (module_write) and apply again."));
			}
			if (!decisionReached)
				result.SetValue(ibT("note"), ibMcpText("Nothing to apply: the base already holds this application. "
					"Nothing was written."));
			return true;
		}

		// A DECLINE IS NOT A FAILURE, and the ledger above is the whole point of it — so this
		// answers TRUE with the account, rather than refusing and throwing the account away.
		//
		// ⚠ BUT ONLY IF THERE WAS A DECISION TO DECLINE. Everything that stops the apply before
		// `decide` is a refusal with the engine's own words behind it, and it falls through.
		if (decisionReached && (!commit || sawErrors)) {
			// ⚠ THE APPLICATION ITSELF WAS STORED, whatever came of the rest: the apply's step 1 stores it
			// before the restructure is decided (ApplyApplication). "Nothing was written" read as "closing the
			// studio loses these edits" and a rehearsal's objects were in the stored copy at the next start
			// (2026-11-03).
			result.SetValue(ibT("note"), sawErrors
				? ibMcpText("Rolled back: the ledger carries errors, so the database structure is untouched "
					"whatever was confirmed. The application itself was stored, as applying stores it "
					"first - app_rollback takes the database's copy back.")
				: ibMcpText("Rolled back as asked - the database structure is untouched; the ledger above is "
					"what confirm: true would have done. The application itself was stored, as applying "
					"stores it first - app_rollback takes the database's copy back."));
			return true;
		}

		// ⭐ THE DOOR, NAMED (#646). An apply that never reached its decision most often found the base held, and the
		// holder is usually the application started from here, standing at a breakpoint - or a window of the assistant's
		// own, opened by client_call and left open: five of them held the base and nothing said so (2026-12-26).
		// …not when an object refused: that is the application's own, whoever holds the base.
		if (!decisionReached && !ibMetaDataApplicationBase::GetRestructureInfo().HasErrors())
			refusal += ibMcpText(" If an application started from here holds the base, app_stop ends it. A window you opened with "
				"client_call holds it too: its logout {Client} closes one, session_list shows who is left.");

		return false;   // a real failure — `refusal` already carries the engine's words
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolAppApply);

//---------------------------------------------------------------------------
// app_rollback
//---------------------------------------------------------------------------

namespace {
const ibArg& ArgRollbackConfirm()
{
	static const ibArg argument(ibT("confirm"), ibArg::Kind::Flag,
		ibMcpText("true discards every edit since the last apply and takes the database's copy back. "
			"false refuses and changes nothing."), true);
	return argument;
}
}

class ibMcpToolAppRollback : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("app_rollback"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("taking the application back from the database");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Throw away everything edited since the last apply and take the database's own "
			"copy again. Only meaningful BEFORE applying - afterwards the database's copy is what "
			"was edited. Every open editor is closed by this, and nothing about it can be undone: "
			"database_diff first says exactly what would be lost.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgRollbackConfirm() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaDataApplicationBase* application = OpenApplication(refusal);
		if (application == nullptr)
			return false;

		if (!ArgRollbackConfirm().Flag(params)) {
			refusal = ibMcpText("This discards every edit since the last apply and cannot be undone. Pass "
				"confirm: true if that is what you mean; database_diff lists what would go.");
			return false;
		}

		if (!application->RollbackApplication(refusal))
			return false;

		result.AddField(ibT("rolled_back"), ibDataValue::Bool(true));
		result.SetValue(ibT("note"),
			ibMcpText("The application is the database's copy again. Anything built and not applied is "
			  "gone."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolAppRollback);

//---------------------------------------------------------------------------
// database_diff — moved here from mcpToolDiff.cpp on 2026-09-01. It belongs beside
// save / apply / rollback: the four are one subject — what the DATABASE has versus
// what is being built — and the diff is the sentence a person reads before applying.
//
//
// ⭐ THE ONE THING A BUILDER COULD NOT SEE. Everything else here answers about
// the application in memory: what objects exist, what a form holds, what a
// query offers. None of it says what would HAPPEN to the database — and since
// applying is deliberately the developer's button and not a tool's, the caller
// was building blind and asking a person to approve something neither of them
// could read.
//
// ⭐ NOTHING IS COMPUTED HERE. Two things already existed and had never been
// pointed at each other:
//
//   • ibMetaDataApplicationStorage keeps m_applicationMetadata — the application
//     AS THE DATABASE HAS IT. It is what IsApplicationSave() compares against, and
//     it is reachable through GetApplication().
//   • ibMetaDiffWalker::Walk pairs two metadata trees by guid and returns a
//     flat, pre-ordered list of what differs. It was written for comparing two
//     applications; the database's own copy IS an application.
//
// So this tool is one call and a rendering. That it did not exist is not a gap
// in the engine — it is a question nobody had asked out loud.
//
// ⭐ AND IT ANSWERS IN OBJECTS, NOT IN DDL. What a person approves is "the
// document Goods receipt gained an attribute", not an ALTER TABLE: the diff is
// the source of truth about the schema (docs/private/schema-authority.md), and the DDL
// is derived from it further down. Naming the derived form here would invite a
// caller to reason about tables, which is exactly the layer this platform keeps
// nobody's business.
//
//---------------------------------------------------------------------------
// database_diff
//---------------------------------------------------------------------------

class ibMcpToolDatabaseDiff : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("database_diff"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("reading what the database does not yet have");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("What would change in the database if the application were applied - object by "
			"object, in the words the metadata tree uses, plus whether the change touches the "
			"database STRUCTURE at all. Ask it after building or editing anything, and ask it "
			"BEFORE app_apply: an application is only a proposal until it is applied, and "
			"this list is the only description of what applying would do. Answers nothing "
			"changed when the base is already up to date.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgProperties(), ArgLimit() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		// The BASE type, which is what the global actually is — an application open from a file
		// is one too, and narrowing here would have refused it for the wrong reason.
		ibMetaDataApplicationBase* metaData = activeMetaData;

		if (metaData == nullptr || !metaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return false;
		}

		// ⭐ THE BASELINE IS AN APPLICATION OF ITS OWN — the one the database holds. Only a
		// STORAGE application has one: an external report or a data tool opened from a
		// file answers to no database, and saying so is better than comparing it against itself
		// and reporting "nothing changed".
		// ⭐ ASKED, NOT RECOGNISED. GetApplication is virtual on ibMetaDataApplicationBase and
		// answers null for exactly the containers that have no baseline — so the cast to the
		// storage class was reaching past a question the base already answers.
		ibMetaDataApplicationBase* baseline = metaData->GetApplication();

		// ⚠ ONE NULL, TWO MEANINGS, AND THEY USED TO BE TWO CHECKS: a container that HAS no baseline
		// (an external report answers to no database) and a baseline not loaded. The cast made the
		// first, the null the second. With the cast gone they collapse into one answer, and the
		// sentence says the thing a caller can act on.
		if (baseline == nullptr) {
			refusal = ibMcpText("This application is not held in a database, so there is nothing to "
				"compare it against.");
			return false;
		}

		// LEFT IS THE DATABASE, RIGHT IS WHAT IS BEING BUILT. Stated once, here, because every
		// word below reads off it: what exists only on the right was ADDED.
		const std::vector<ibMetaDiffRecord> records = ibMetaDiffWalker::Walk(
			baseline->GetRootMetaObject(), metaData->GetRootMetaObject());

		std::int32_t limit = (std::int32_t)ArgLimit().Whole(params);
		if (limit <= 0)
			limit = 200;

		std::vector<ibDataValue> entries;
		const int differing = ListDifferences(records, ArgProperties().Flag(params), limit, entries);

		result.AddField(ibT("differences"), ibDataValue::Int((std::int64_t)differing));

		// ⭐ WOULD IT TOUCH THE DATABASE AT ALL — the question that decides everything else, and
		// the platform already answers it: IsDynamicUpdateAvailable is what the apply flow asks
		// before it starts, resting on SameStructure, which "holds no connection and calls
		// nothing" (schemaSnapshot.h). A change living in modules, forms and properties moves no
		// table under anybody.
		//
		// ⚠ AND NO FURTHER. A table-by-table forecast is deliberately NOT available: it would
		// need a rehearsal mode inside the differ, and the header says plainly why there is none
		// — "one missed branch there writes to a live database during what the caller believed
		// was a question". So this answers WHICH OBJECTS differ and WHETHER the schema is
		// involved; what DDL falls out is the apply's own truth, shown by the apply's own dialog.
		// Virtual on ibMetaDataApplicationBase too — asked of the container it is, not of a class
		// it was first converted into.
		result.AddField(ibT("structural"),
			ibDataValue::Bool(differing != 0 && !metaData->IsDynamicUpdateAvailable()));

		result.AddField(ibT("entries"), ibDataValue::Array(entries));

		if ((int)entries.size() < differing) {
			result.AddField(ibT("shown"), ibDataValue::Int((std::int64_t)entries.size()));
			result.SetValue(ibT("note"),
				ibMcpText("More than the limit. Raise `limit` to see the rest."));
		}

		// ⭐ THE ANSWER A CALLER WANTS MOST, said plainly rather than left to be inferred from an
		// empty list — which is also what an error looks like.
		if (differing == 0) {
			result.SetValue(ibT("note"),
				ibMcpText("The database already holds this application - applying it would change "
				  "nothing."));
		}
		else {
			// Where the verb is, said here because a caller reading a list of pending changes
			// will look for it next.
			result.SetValue(ibT("apply"),
				ibMcpText("app_apply writes these to the database - the same road the studio's "
				  "Update database button takes. Read this list first: it is the "
				  "only description of what that would do."));
		}

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolDatabaseDiff);

//---------------------------------------------------------------------------
// app_check
//---------------------------------------------------------------------------
//
// ⭐⭐ WHAT IS HALF-BUILT, ASKED OF THE WHOLE APPLICATION. Every verb here already knows how to
// complain about the thing it just touched — a composer says what it still lacks after every
// change, and that one line is what stopped a report being finished with no columns (Max,
// 2026-09-02). But it only ever speaks about the object under the caller's hand, and a
// application is worked on across sessions, by more than one pair of hands, and read by somebody
// who did not build it.
//
// So the same questions are asked of everything, in one call. Not a style review: every line here
// is something that either REFUSES TO SAVE or produces silence in front of a user — a report whose
// composer nobody named, a field that can hold no type, a register that records nothing. Taste
// stays out, because an audit that mixes "this is wrong" with "I would have done it differently"
// is one nobody reads twice.
class ibMcpToolAppCheck : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("app_check"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("checking what is unfinished");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("WHAT IS UNFINISHED IN THIS APPLICATION, object by object - the questions each "
			"verb asks about the thing it just touched, asked of everything at once. Only faults "
			"that BITE: what will refuse to save (a composer with a nameless variant, a register "
			"with no column or no recorder), and what produces silence for the person using it (a "
			"report showing no columns, an attribute that can hold no type). Ask it when picking up a base "
			"somebody else built, and before saving or applying.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {};
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaData* metaData = activeMetaData;

		if (metaData == nullptr || !metaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return false;
		}

		std::vector<ibDataValue> problems;

		// The complaint, said about ONE object — the id and the name are what the caller acts on,
		// and a fault with no address is a fault nobody can find (measured the same day: a refused
		// save said "MainComposer: variant 1 has no name" of an application holding three
		// composers called MainComposer).
		// What the audit keeps beside the sentence (a module's diagnostics) goes into the entry as fields.
		const ibMcpAudit::ibComplain complain(
			[&problems](const ibValueMetaObject* about, const ibString& says, const ibDataValue& extra) {

			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			ibMcpSayObject(about, *entry);

			if (const ibValueMetaObject* owner = about->GetParent())
				entry->SetValue(ibT("in"), owner->GetName());

			entry->SetValue(ibT("says"), says);
			if (extra.Kind() == ibDataKind::Child && extra.AsChild())
				for (const std::pair<ibString, ibDataValue>& field : extra.AsChild()->Fields())
					entry->AddField(field.first, field.second);
			problems.push_back(ibDataValue::Child(entry));
		});

		// EVERY CHECK THAT REGISTERED ITSELF, whichever DLL it came from. The backend's own are one
		// of them (below) — today the only ones; a DLL that knows another kind may add its own, and
		// a host that links none simply has fewer questions rather than a broken call.
		for (const ibMcpAudit* audit : ibMcpAudits()) {
			if (audit != nullptr)
				audit->Check(metaData, complain);
		}

		result.AddField(ibT("checks"), ibDataValue::Int((std::int64_t)ibMcpAudits().size()));
		result.AddField(ibT("problems"), ibDataValue::Array(problems));

		result.SetValue(ibT("note"), problems.empty()
			? ibMcpText("Nothing half-built. Every composer names its variants and shows something, "
			  "every field can hold a value, every report has a composer.")
			: ibMcpText("Each line names the object it is about and what it lacks. These are faults "
			  "that either refuse to save or show a person an empty page - not opinions."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolAppCheck);

// THE BACKEND'S OWN QUESTIONS — what a metaobject can be half-built into. Registered like any
// other, so this file has no privilege over the ones that come from elsewhere.
class ibMcpAuditMetadata : public ibMcpAudit {
public:

	void Check(ibMetaData* metaData, const ibComplain& complain) const override
	{
		if (metaData == nullptr || !metaData->IsOpen())
			return;

		// ⭐⭐ AN OBJECT THE COMMAND INTERFACE COULD SHOW AND NO SECTION DOES. It saves, it applies,
		// it works perfectly — and nobody can reach it, which is exactly the silence this audit is
		// for. It reads as "the feature was never built" from where the person is sitting, and as
		// "done" from where it was built, and nothing in between says otherwise.
		//
		// WHO MAY BE IN A SECTION IS THE OBJECT'S OWN ANSWER (`IsInterfaceAllowed`) — the same one
		// section_include refuses on and the same one the editor draws its checkbox from. A list
		// of kinds kept here would be right until somebody adds a kind.
		//
		// The sections are gathered ONCE rather than per object: this walk is already the whole
		// tree, and asking it again inside itself is where a check turns quadratic.
		const std::vector<ibValueMetaObjectSection*> sections =
			metaData->GetAnyArrayObject<ibValueMetaObjectSection>(true);

		for (ibValueMetaObject* object : metaData->GetAnyArrayObject<ibValueMetaObject>(true)) {

			if (object == nullptr)
				continue;

			// ⚠ Only once a section EXISTS. In an application that has none, "in no section" is
			// true of everything and says nothing about any of it — that is a base at the start,
			// not a base with a fault, and an audit that fires on all of it teaches people to skip
			// the audit.
			// …and only of what is reached ONLY from a section (`IsInterfaceRequired`): an enumeration is picked in
			// the fields that hold it, and reporting it here would send someone to fix what is not broken.
			if (!sections.empty() && object->IsInterfaceRequired() && !object->IsDeleted()) {

				bool reachable = false;
				for (const ibValueMetaObjectSection* section : sections) {
					if (section != nullptr && !section->IsDeleted()
						&& object->IsSetInterface(section->GetAppMetaId())) {
						reachable = true;
						break;
					}
				}

				if (!reachable) {
					complain(object, ibMcpText("in no section - nothing in the command interface leads to "
						"it, so the person using the application cannot open it at all. "
						"`section_include` puts it in one; `section_content` says what each holds."));
				}
			}

			// A COMPOSER DECLARED IN THE METADATA — the same list the report verbs answer with, so
			// a rule added there arrives here without being written twice.
			//
			// ⭐⭐ THREE DOORS, AND THIS ONE IS THE QUESTION. The tree distinguishes them and the
			// distinction is not style:
			//   · ConvertToType  — "narrow this, I know what it is". With _USE_CONTROL_VALUECAST
			//     (on) a miss calls ThrowErrorTypeOperation, which RAISES everywhere except the
			//     studio — an assertion, and the way to tell a runtime that the wrong type came.
			//   · ConvertToValue — "are you one of these?" Answers true/false, raises nothing, and
			//     still unwraps a REFERENCE-held value the way the house cast does.
			//   · a bare dynamic_cast — the same question, minus that unwrapping.
			//
			// 🛑 This walks the whole tree asking each object what it is, so it is a question three
			// times over. Written through ConvertToType it would be an exception per non-match,
			// hidden only because this server runs inside the studio — the one process where
			// that check stays quiet (caught by Max asking whether ConvertToType throws, after I
			// had "improved" these four casts into it — 2026-09-02).
			const ibValueMetaObjectTemplate* composer = nullptr;
			if (object->ConvertToValue(composer) && composer->GetTemplateDesc().GetType() == ibTemplateType::Composer) {

				std::vector<ibString> missing;
				ibMcpComposerComplaints(composer->GetTemplateDesc().GetCompositionDesc(), missing);

				for (const ibString& one : missing)
					complain(object, one);

				continue;
			}

			// ⭐ A REGISTER THE SAVE WOULD REFUSE — no column at all, or written by a recorder and bound to
			// none. The save itself is asked (ibMcpComplaints), because it refuses the WHOLE application over
			// one of them: every other change of the session waited behind a sequence that was still being
			// built, and nothing said so until the save (#189).
			const ibValueMetaObjectRegisterData* registerData = nullptr;
			if (object->ConvertToValue(registerData)) {

				for (const ibString& one : ibMcpComplaints(object))
					complain(object, one);

				continue;
			}

			// A FIELD THAT CAN HOLD NOTHING. A type description with no type in it is a column the
			// database cannot be given and a control the form cannot draw — and it is what an
			// attribute looks like the moment it is created, so it is exactly what an interrupted
			// piece of work leaves behind.
			const ibValueMetaObjectAttribute* attribute = nullptr;
			if (object->ConvertToValue(attribute)) {

				if (!attribute->GetTypeDesc().IsOk())
					complain(object, ibMcpText("no type - metadata_set_type says what it may hold; a "
						  "field with no type is one nothing can be written into"));

				// ⭐ ONE VALUE FOR TWO ACCOUNTS, OF WHICH ONE KEEPS THE KIND. A currency kept as one value of the line is a key of
				// both accounts' balances: income booked against a currency account had a balance in dollars and, once closed, two
				// that undo each other - 1 400 on each side of the expanded pair (2026-12-30).
				const ibValueMetaObjectDimension* dimension = nullptr;
				const ibValueMetaObjectAccountingRegister* ledger = nullptr;
				if (object->ConvertToValue(dimension) && dimension->IsBalanceDimension() && dimension->GetAccountingKind().IsOk()
					&& object->GetParent() != nullptr && object->GetParent()->ConvertToValue(ledger) && ledger->IsCorrespondence())
					complain(object, ibString::Format(ibMcpText("kept as one value for both accounts of a line while it belongs to an "
						"accounting kind - an account that does not keep the kind gets a balance by it. metadata_set `Balance` to "
						"false keeps it per side, %sDr and %sCr, and the side whose account does not keep the kind is emptied"),
						dimension->GetName(), dimension->GetName()));

				continue;
			}

			// A REPORT WITH NOTHING TO COMPOSE — a menu entry that opens an empty window.
			const ibValueMetaObjectReport* report = nullptr;
			if (object->ConvertToValue(report)) {

				bool anyComposer = false;
				for (unsigned int index = 0; index < object->GetChildCount(); index++) {

					const ibValueMetaObject* child = object->GetChild(index);
					const ibValueMetaObjectTemplate* inside = nullptr;

					anyComposer = anyComposer
						|| (child != nullptr && child->ConvertToValue(inside) && inside->GetTemplateDesc().GetType() == ibTemplateType::Composer);
				}

				if (!anyComposer) {
					complain(object, ibMcpText("no composer - a report reads through one, and without it "
						  "there is nothing to run"));
					continue;
				}

				// 🛑 AND HAVING ONE IS NOT THE SAME AS USING IT. A report whose composers are all
				// declared and complete still opens as an EMPTY window when none of them is the
				// DEFAULT: the generated form is a gridbox bound to that one, and with nothing named
				// there is nothing for it to bind to. Measured 2026-09-03 - two finished reports,
				// every check clean, and both opened blank in the running application.
				//
				// The one-composer case is the trap: with a single composer "the default" reads as
				// obvious and is still unset, so nothing but this says so.
				const ibProperty* byDefault = object->GetProperty(ibT("DefaultComposer"));

				if (byDefault != nullptr && byDefault->IsEmptyProperty())
					complain(object, ibMcpText("no default composer - the report has one but does not "
						  "name it, so its form opens empty; metadata_set DefaultComposer says which"));
			}
		}
	}
};

MCP_AUDIT_REGISTER(ibMcpAuditMetadata);

// Compiling the shared modules is one more question app_check asks, beside
// the ones already registered. A module with no compile unit stays in the
// answer: nothing was checked, which is not a pass - an empty diagnostics list
// is a clean module only when the compile actually ran.
class ibMcpAuditSharedModules : public ibMcpAudit {
public:
	void Check(ibMetaData* metaData, const ibComplain& complain) const override
	{
		if (metaData == nullptr || !metaData->IsOpen())
			return;

		for (ibValueMetaObjectSharedModule* module :
			metaData->GetAnyArrayObject<ibValueMetaObjectSharedModule>(true)) {

			if (module == nullptr || module->IsDeleted())
				continue;

			const ibScriptCheckAnswer answer = ibCheckModule(module);
			if (answer.IsClean())
				continue;

			std::shared_ptr<ibDataNode> extra = std::make_shared<ibDataNode>();
			const bool checked = answer.m_outcome == ibScriptCheckOutcome::Checked;
			extra->AddField(ibT("checked"), ibDataValue::Bool(checked));

			std::vector<ibDataValue> diagnostics;
			for (const ibDiagnostic& diagnostic : answer.m_diagnostics) {
				std::shared_ptr<ibDataNode> line = std::make_shared<ibDataNode>();
				line->AddField(ibT("line"), ibDataValue::Int(static_cast<std::int64_t>(diagnostic.m_line)));
				line->SetValue(ibT("module"), diagnostic.m_moduleName);
				line->SetValue(ibT("message"), diagnostic.m_message);
				if (!diagnostic.m_codeLine.IsEmpty())
					line->SetValue(ibT("codeLine"), diagnostic.m_codeLine);
				diagnostics.push_back(ibDataValue::Child(line));
			}
			extra->AddField(ibT("diagnostics"), ibDataValue::Array(std::move(diagnostics)));

			complain(module,
				checked
					? ibMcpText("does not compile")
					: ibMcpText("nothing was compiled, so an empty diagnostics list is not a clean module"),
				ibDataValue::Child(extra));
		}
	}
};

MCP_AUDIT_REGISTER(ibMcpAuditSharedModules);

static std::vector<ibDataValue> GetBrokenModules(ibMetaData* metaData)
{
	std::vector<ibDataValue> broken;
	ibMcpAuditSharedModules().Check(metaData, ibMcpAudit::ibComplain(
		[&broken](const ibValueMetaObject* module, const ibString& what, const ibDataValue&) {
			broken.push_back(ibDataValue::String((module != nullptr ? module->GetName() + ibT(": ") : ibString()) + what));
		}));
	return broken;
}
