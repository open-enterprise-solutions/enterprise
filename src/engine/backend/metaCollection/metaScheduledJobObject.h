#ifndef __META_SCHEDULED_JOB_OBJECT_H__
#define __META_SCHEDULED_JOB_OBJECT_H__

// A PREDEFINED scheduled job — the application's own unattended work, declared once and existing
// once. It serves the APPLICATION; a job that serves DATA is the parameterized kind, a reference
// object whose rows are its instances (docs/private/scheduled-jobs.md § 2).
//
// It is a plain ibValueMetaObject holding ONE module — the MANAGER module, which is where execution
// lives for both kinds. That choice is not stylistic: the scheduler knows the METAOBJECT, never a
// row, so the entry point is a type-level operation. A manager module also registers with the
// module manager (as a command's does), so it is compiled once with the session's modules rather
// than transiently per run.
//
// The handler is
//     Procedure JobProcessing()
// and the name is deliberately the same one the parameterized kind will use, where it takes the
// job's own reference as its single argument.
//
// LIFECYCLE. The module registers itself on run and unregisters on close — this object only
// forwards. What it adds is its own registration with ibJobManager: declared on the AFTER-run phase
// (the resolve half, once the module is registered) and withdrawn on BEFORE-close, inversely. In
// the Studio nothing is registered at all: a studio that ran the application's jobs on a
// schedule would execute application code while it is being edited.

#include "metaModuleObject.h"   // ibPropertyInnerModule + ibValueMetaObjectManagerModule
#include "backend/propertyManager/property/propertySchedule.h"
#include "core/description/jobScheduleDescription.h"

class BACKEND_API ibValueMetaObjectScheduledJob : public ibValueMetaObject {
public:

	ibValueMetaObjectScheduledJob(const ibString& name = ibEmptyString, const ibString& synonym = ibEmptyString, const ibString& comment = ibEmptyString);

	bool AccessRight_Use() const { return IsFullAccess() || AccessRight(m_roleUse); }

	// The module carrying JobProcessing. A manager module, so it is name-resolvable in a session —
	// which is also what lets the same handler be exercised by hand while debugging.
	const ibValueMetaObjectManagerModule* GetJobModule() const { return m_propertyJobModule->GetMetaObject(); }

	// WHEN it is due. The description is the core's (core/description/jobScheduleDescription.h), so the
	// studio edits exactly the structure the manager evaluates.
	ibJobScheduleDescription& GetSchedule() const { return m_propertySchedule->GetValueAsSchedule(); }

	// Declared but switched off — still visible, never registered. The Studio's value is the
	// STARTING POINT for a base that has not seen this job yet; the live value belongs in the
	// database (docs/private/scheduled-jobs.md § 8), which is a later step.
	bool IsUsed() const { return m_propertyUse->GetValueAsBoolean(); }

	// WHAT HAPPENS AFTER A FAILURE. Most failures of unattended work are transient — a network
	// blinked, a peer was busy — and waiting out the whole interval for that is wrong: for a nightly
	// job it means tomorrow. Zero attempts (the default) is the honest setting for work that is not
	// safe to repeat.
	int GetRetryCount() const { return m_propertyRetryCount->GetValueAsInteger(); }
	int GetRetryInterval() const { return m_propertyRetryInterval->GetValueAsInteger(); }

	// The name this job is registered under — and therefore the key of its cross-process claim
	// (sys_lock, `Job.<name>`) and of its shared clock (sys_job). A metaobject name cannot contain a
	// dot, so it can never collide with the platform's own jobs (`totals.fold`).
	ibString GetJobName() const { return GetName(); }

	// Hosts no children — a predefined job is code plus a schedule, and admitting forms or commands
	// here would change the studio tree rather than add a feature.
	virtual ibClassId ResolveChild(const ibClassId&) const override { return 0; }

	//support icons
	virtual ibPicture GetIcon() const;
	virtual void GetStandartProcedures(ibStandartProcedureList& list, ibStandartProcedureKind kind) const override;
	static ibPicture GetIconGroup();

	// studio context menu — "Open job module" opens the handler's code editor, exactly as a
	// shared module or a command does.
	virtual bool CollectContextMenu(std::vector<ibMetaMenuItem>& items) override;

	//lifecycle — forward to the inner module (its own registration), then our own with the manager
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);
	virtual bool OnLoadMetaObject(ibMetaData* metaData);
	virtual bool OnSaveMetaObject(int flags);
	virtual bool OnDeleteMetaObject();

	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterRunMetaObject(int flags);
	virtual bool OnBeforeCloseMetaObject();
	virtual bool OnAfterCloseMetaObject();

protected:


	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

	// Declare with ibJobManager. A no-op in the Studio and when there is no manager (launcher, pre-bootstrap).
	bool RegisterJob();

private:

	ibPropertyCategory* m_categoryJob = ibPropertyObject::CreatePropertyCategory(ibT("Job"), _("Job"));
	ibPropertyBoolean*  m_propertyUse = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryJob, ibT("Use"), _("Use"), _("Whether the job runs by its schedule. Off: the job stays declared and can still be started by hand, but the job manager never starts it."), true);
	ibPropertySchedule* m_propertySchedule = ibPropertyObject::CreateProperty<ibPropertySchedule>(m_categoryJob, ibT("Schedule"), _("Schedule"), _("When the job runs: the days, times and repeats the job manager starts it by. It runs on the server in a background session of its own."));

	// Retry on failure — the pair the manager reads (jobManager.h). Default 0 attempts: repeating
	// work that failed is only safe when the author says it is.
	ibPropertyInteger* m_propertyRetryCount = ibPropertyObject::CreateProperty<ibPropertyInteger>(m_categoryJob, ibT("RetryCount"), _("Retry count on failure"), _("How many more times a run that failed is started again. 0 (the default) never repeats it - the honest setting for work that is not safe to do twice."), 0);
	ibPropertyInteger* m_propertyRetryInterval = ibPropertyObject::CreateProperty<ibPropertyInteger>(m_categoryJob, ibT("RetryInterval"), _("Retry interval on failure"), _("Seconds to wait before starting a failed run again (used only when the retry count is above 0)."), 10);

	// The handler module — a MANAGER module (registered, compiled with the session), as a command's is.
	ibPropertyInnerModule<ibValueMetaObjectManagerModule>* m_propertyJobModule =
		ibPropertyObject::CreateProperty<ibPropertyInnerModule<ibValueMetaObjectManagerModule>>(
			m_categoryContext, ibT("JobModule"), _("Job module"), _("The job's code: the handler the job manager calls when the job runs, compiled with the session's modules so it can call shared modules like any other code."));

	ibRole* m_roleUse = ibValueMetaObject::CreateRole(ibT("Use"), ibGETTEXT_IN_CONTEXT("access right", "Use"));

	friend class ibMetaData;
};

#endif // !__META_SCHEDULED_JOB_OBJECT_H__
