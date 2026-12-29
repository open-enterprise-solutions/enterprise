////////////////////////////////////////////////////////////////////////////
//	Description : parameterized scheduled job — actions & source commands
////////////////////////////////////////////////////////////////////////////

#include "parameterizedJob.h"

#include "backend/system/systemManager.h"   // ibValueSystemFunction::Alert
#include "core/picturePredefined.h"       // the command band's pictures

enum action {
	eExecute = 1,
	eDefActionAndClose,
	eSave,
	eCopy,
	eMarkAsDelete,
	eRead,
};

// The CARD's command band. EXECUTE COMES FIRST — it is what this object exists for; writing it is
// the preparation, not the point. Then a separator, then the ordinary write pair, then the rest.
//
// It carries SetModify(false): running a job changes the WORLD, not this open object, so the form
// must not come back thinking it has unsaved edits.
ibValueRecordDataObjectParameterizedJob::ibStandardCommandSet ibValueRecordDataObjectParameterizedJob::GetStandardCommands(const ibFormType& formType)
{
	ibStandardCommandSet jobActions(this);
	jobActions.AddAction(ibT("Execute"), _("Execute"), g_picExecuteJobCLSID, true, eExecute).SetModify(false);
	jobActions.AddSeparator();
	jobActions.AddAction(ibT("SaveAndClose"), _("Save and close"), g_picSaveCLSID, true, eDefActionAndClose).SetDefault(true);
	jobActions.AddAction(ibT("Save"), _("Save"), g_picSaveCLSID, true, eSave);
	jobActions.AddSeparator();
	jobActions.AddAction(ibT("Clone"), _("Clone"), g_picCloneCLSID, true, eCopy).SetModify(false).SetEnabled(m_metaObject->AccessRight_Write());   // a NEW one is made, for who may write it
	jobActions.AddSeparator();
	jobActions.AddAction(ibT("Read"), _("Read again"), g_picUndoCLSID, false, eRead).SetModify(false).SetEnabled(!IsNewObject());
	return jobActions;
}


void ibValueRecordDataObjectParameterizedJob::CallAsAction(const ibActionId& action, ibBackendValueForm* srcForm)
{
	switch (action)
	{
	case eDefActionAndClose:
		if (WriteObject())
			srcForm->CloseForm();
		break;
	case eSave: WriteObject(); break;
	case eExecute:
	{
		// WRITE FIRST, then run. The job reads its own row, so an edit still on screen would
		// simply not be there when the handler looked — and a write that must not happen says so
		// itself, through its own refusal, which is why nothing is asked here.
		if (!WriteObject())
			break;

		try {
			// The run is QUEUED, so nothing here waits for it. The dates on the card move when the
			// run finishes and the card is next refreshed — the alternative is a window frozen for
			// the length of somebody's exchange.
			ExecuteJob();
		}
		catch (const ibBackendInterruptException&) {}   // the user stopped it — nothing to report
		catch (const ibCoreException&) {}   // already reported where it happened - see ProcessExceptionError
		break;
	}
	case eCopy: CopyObject(true); break;
	case eRead: if (TryReadSource()) srcForm->UpdateForm(); break;
	}
}

// The LIST's command interface (source-command layer) — the writeable + folder base set plus
// Execute. Same shape a document's Post has: load the row by key and run it, knowing nothing about
// who pressed the button.
void ibValueMetaObjectParameterizedJob::GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const
{
	ibValueMetaObjectRecordDataHierarchyMutableRef::GetCommandCollection(formType, commands);
	commands.emplace_back(eExecuteValue, ibT("Execute"), _("Execute"), g_picPostCLSID, true);
}

void ibValueMetaObjectParameterizedJob::CallAsCommand(ibActionId id, const ibUniqueKey& anchor, const ibUniqueKey& key, const std::vector<ibUniqueKey>& selected, ibBackendValueForm* srcForm) const
{
	if (id == eExecuteValue) {
		if (!key.IsOk()) return;
		try {
			ibValuePtr<ibValueRecordDataObjectRef> obj(CreateObjectValue(ibObjectMode::OBJECT_ITEM, key));
			ibValueRecordDataObjectParameterizedJob* job = nullptr;
			if (obj != nullptr && obj->ConvertToValue(job) && job != nullptr) {
				job->ExecuteJob();
				if (srcForm != nullptr) srcForm->UpdateForm();
			}
		}
		// Catch the BASE, not ibBackendRuntimeException: a denied right and a lock conflict are
		// ibBackendException too, and catching only Core would drop them into catch(...) — the run
		// refused for lack of rights, with nothing but a line in the log to say so.
		catch (const ibBackendInterruptException&) {}
		catch (const ibCoreException&) {}   // already reported where it happened - see ProcessExceptionError
		catch (...) { ibJournalError(ibT("metadata.action"),ibT("ibValueMetaObjectParameterizedJob::CallAsCommand: unhandled non-ibBackend exception swallowed")); }
		return;
	}

	ibValueMetaObjectRecordDataHierarchyMutableRef::CallAsCommand(id, anchor, key, selected, srcForm);
}
