#include "sessionSnapshot.h"
#include "appData.h"   // appData->GetRunModeDescr in GetProgram
#include "session.h"   // ibSessionKind for CountByKind

ibString ibSessionSnapshot::GetUserName(unsigned int idx) const {
	if (idx > m_listSession.size())
		return ibEmptyString;
	return m_listSession[idx].m_strUserName;
}

ibString ibSessionSnapshot::GetComputerName(unsigned int idx) const {
	if (idx > m_listSession.size())
		return ibEmptyString;
	return m_listSession[idx].m_strComputerName;
}

ibString ibSessionSnapshot::GetSession(unsigned int idx) const {
	if (idx > m_listSession.size())
		return ibEmptyString;
	return m_listSession[idx].m_strSession;
}

ibString ibSessionSnapshot::GetStartedDate(unsigned int idx) const {
	if (idx > m_listSession.size())
		return ibEmptyString;
	const ibDateTime& startedDate = m_listSession[idx].m_startedDate;
	if (startedDate.IsEmpty())
		return ibEmptyString;
	return startedDate.ToString();
}

ibString ibSessionSnapshot::GetProgram(unsigned int idx) const {
	if (idx > m_listSession.size())
		return ibEmptyString;
	const auto& row = m_listSession[idx];
	// THE KIND SAYS WHAT A SESSION WORKS IN; the run mode only says whether its process is a server or a file
	// base, and either hosts the studio, the workspace and jobs alike. A row whose kind says nothing (Unknown) falls back
	// to the run-mode description.
	// A JOB IS NOT AN APPLICATION. Its run mode says which executable happens to
	// host it, which is exactly the wrong answer for the question this column
	// asks — a fold running inside a thin client's file base is not a client, and
	// reading it as one is how three rows look like three users. The kind is
	// checked first, because for these it carries the real answer.
	switch (row.m_kind) {
	case static_cast<int>(ibSessionKind::BackgroundJob): return _("Background job");
	case static_cast<int>(ibSessionKind::ScheduledJob):  return _("Scheduled job");
	case static_cast<int>(ibSessionKind::SystemJob):     return _("System job");
	case static_cast<int>(ibSessionKind::Workspace):     return _("Application Workspace");
	case static_cast<int>(ibSessionKind::Studio):        return _("Application Studio");
	case static_cast<int>(ibSessionKind::Service):       return _("Application server");
	case static_cast<int>(ibSessionKind::HttpService):   return _("HTTP service");
	case static_cast<int>(ibSessionKind::Assistant):     return _("Assistant");
	case static_cast<int>(ibSessionKind::Testing):       return _("Application Testing");
	default: break;
	}
	return appData->GetRunModeDescr(row.m_runMode);
}

ibRunMode ibSessionSnapshot::GetSessionApplication(unsigned int idx) const
{
	if (idx > m_listSession.size())
		return ibRunMode::eUNKNOWN_MODE;
	return m_listSession[idx].m_runMode;
}

int ibSessionSnapshot::GetSessionKind(unsigned int idx) const
{
	if (idx > m_listSession.size())
		return 0;
	return m_listSession[idx].m_kind;
}

bool ibSessionSnapshot::IsServer(unsigned int idx) const
{
	return GetSessionKind(idx) == static_cast<int>(ibSessionKind::Service);
}

ibString ibSessionSnapshot::GetSessionKindDescr(unsigned int idx) const
{
	if (idx >= m_listSession.size())
		return ibEmptyString;
	const auto& row = m_listSession[idx];
	// Whatever is not said below is user-facing, reported as "Client" for consistency in the Active Users dialog — a row
	// without a kind (m_kind = 0) included.
	// Jobs are neither: nobody is sitting at them. Saying "Client" here would
	// claim a person is connected, which is the one thing an administrator reads
	// this column to find out.
	// A client of the protocol is a client, as every other - the syntax helper's word (it said "Thin client" until
	// 2026-11-13, Max: everything is thin).
	switch (row.m_kind) {
	case static_cast<int>(ibSessionKind::BackgroundJob):
	case static_cast<int>(ibSessionKind::ScheduledJob):
	case static_cast<int>(ibSessionKind::SystemJob):
		return _("Job");
	// …and a request to an HTTP service is a system's call, not a person's; an assistant from outside is not one either.
	case static_cast<int>(ibSessionKind::HttpService):
		return _("HTTP request");
	case static_cast<int>(ibSessionKind::Assistant):
		return _("Assistant");
	default: break;
	}
	return _("Client");
}

ibString ibSessionSnapshot::GetActivity(unsigned int idx) const
{
	if (idx >= m_listSession.size())
		return ibEmptyString;
	return m_listSession[idx].m_activity;
}

bool ibSessionSnapshot::IsSingleUser(unsigned int idx) const
{
	if (idx >= m_listSession.size()) return false;
	return m_listSession[idx].m_singleUser;
}

ibString ibSessionSnapshot::SingleUserHolderSession() const
{
	for (const auto& u : m_listSession)
		if (u.m_singleUser)
			return u.m_strSession;
	return ibEmptyString;
}

ibString ibSessionSnapshot::SingleUserHolderUser() const
{
	for (const auto& u : m_listSession)
		if (u.m_singleUser)
			return u.m_strUserName;
	return ibEmptyString;
}

// IS A PERSON WORKING HERE? Both predicates below answer that, and neither may
// count a session that exists only to serve one — a background job carries the
// user name of whoever started it, so counting it makes one person read as two.
// The consequences are not cosmetic: an single-user-mode gate built on these would
// block on a job the blocking window itself started, and a licence count would
// double every seat that happens to be reading.
bool ibIsPersonSession(int kind)
{
	switch (kind) {
	case static_cast<int>(ibSessionKind::BackgroundJob):
	case static_cast<int>(ibSessionKind::ScheduledJob):
	case static_cast<int>(ibSessionKind::SystemJob):
		return false;
	default:
		return true;
	}
}

bool ibSessionSnapshot::HasActiveUsers() const
{
	for (const auto& u : m_listSession)
		if (!u.m_strUserName.IsEmpty() && ibIsPersonSession(u.m_kind))
			return true;
	return false;
}

bool ibSessionSnapshot::IsUserActive(const ibString& userName) const
{
	if (userName.IsEmpty())
		return false;
	for (const auto& u : m_listSession)
		if (u.m_strUserName == userName && ibIsPersonSession(u.m_kind))
			return true;
	return false;
}

unsigned int ibSessionSnapshot::CountByKind(ibSessionKind kind) const
{
	const int wanted = static_cast<int>(kind);
	unsigned int count = 0;
	for (const auto& u : m_listSession)
		if (u.m_kind == wanted)
			++count;
	return count;
}
