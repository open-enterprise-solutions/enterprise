#include "userList.h"

#include <algorithm>

#include "backend/appData.h"   // GetSessionRegistry — the base's sessions
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObjectMetadata.h"   // AccessRight_Administration of a role — the item's OK check
#include "backend/metaCollection/metaLanguageObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"   // Kick — an account's sessions ended
#include "backend/session/sessionSnapshot.h"   // the sessions signed in under its name
#include "backend/userInfo.h"
#include "backend/utils/passwordHash.hpp"
#include "core/diagnostics/journal.h"          // ibJournalWarning — a kick that could not be queued
#include "core/serialize/dataBuilder.h"
#include "frmserver/frmserver_exception.h"     // ibFrmServerException — what the accounts' doors refuse
#include "protocol/protocolStudio.h"   // ibProtocol::ibSchema::ibUserList

namespace {

// ⭐ AN ACCOUNT WHOSE PASSWORD CHANGED, OR THAT IS GONE, KEEPS NO SESSION (#377): every person's session signed in under
// its name is ended, in every process of the base, by the kick the active users' list sends — but the asking one, the
// administrator at this list. A session went on with the old password, or with no account, until its person left. A
// job started under the name runs on: it signed in with no password, and a night's work is not cut for a new one.
void EndSessionsOf(const ibSession& session, const ibString& userName)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry(session.GetApplicationInstance());
	if (registry == nullptr || userName.IsEmpty())
		return;

	const ibSessionSnapshot snapshot = registry->GetClusterSnapshot();
	for (unsigned int idx = 0; idx < snapshot.GetSessionCount(); idx++) {
		const ibString guid = snapshot.GetSession(idx);
		if (guid == session.GetId() || !ibIsPersonSession(snapshot.GetSessionKind(idx))
			|| !snapshot.GetUserName(idx).IsSameAs(userName, /*caseSensitive*/false))
			continue;
		if (!registry->Kick(guid))
			ibJournalWarning(ibT("ui"), _("Failed to queue kick for session %s"), guid);
	}
}

// A role among the account's that carries BOTH administration rights — what keeps the base administered.
bool Administers(const ibValueMetaObjectApplication* root, const ibUserInfo& info)
{
	return std::any_of(info.m_roleArray.begin(), info.m_roleArray.end(), [root](const ibUserInfo::ibUserRole& role) {
		return root->AccessRight_Administration(role.m_miRoleId) && root->AccessRight_DataAdministration(role.m_miRoleId);
	});
}

// …among the accounts but `user`, read as the base has them now.
bool OtherAdministers(const ibValueMetaObjectApplication* root, const std::vector<ibUserInfo::Brief>& accounts,
	const ibGuid& user)
{
	return std::any_of(accounts.begin(), accounts.end(), [root, &user](const ibUserInfo::Brief& brief) {
		const ibGuid guid(brief.m_strUserGuid);
		return guid != user && Administers(root, ibUserInfo::Read(guid));
	});
}

} // namespace

bool ibSchemaUserList::AccessRight(const ibSession& session) const
{
	const ibMetaDataApplicationBase* const metaData = session.GetMetaData();
	return metaData != nullptr && metaData->AccessRight_DataAdministration();
}

void ibSchemaUserList::Build(const ibSession& session, const ibDataNode& args, ibDataNode& result) const
{
	const ibString guid = args.GetValue<ibString>(ibProtocol::ibSchema::ibUserList::Guid);

	// The list — the rows ibUserListModel::PrepareData read, a Brief each — and what a user's record is chosen from:
	// the roles ibDialogUserItem listed off the application, which the client does not hold (its languages are
	// every translation's — ibSchemaLanguages).
	if (guid.IsEmpty()) {
		ibDataNode& users = result.Child(ibProtocol::ibSchema::ibUserList::Users);
		const std::vector<ibUserInfo::Brief> list = ibUserInfo::ListAll();
		for (std::size_t idx = 0; idx < list.size(); idx++) {
			ibDataNode& row = users.AddChild(0, static_cast<ibMetaId>(idx));
			row.SetValue(ibProtocol::ibSchema::ibUserList::Guid, list[idx].m_strUserGuid);
			row.SetValue(ibProtocol::ibSchema::ibUserList::Name, list[idx].m_strUserName);
			row.SetValue(ibProtocol::ibSchema::ibUserList::FullName, list[idx].m_strUserFullName);
		}

		const ibMetaDataApplicationBase* const metaData = session.GetMetaData();
		if (metaData == nullptr)
			return;

		ibDataNode& roles = result.Child(ibProtocol::ibSchema::ibUserList::Roles);
		ibMetaId idx = 0;
		for (const auto object : metaData->GetAnyArrayObject<ibValueMetaObjectRole>(g_metaRoleCLSID)) {
			ibDataNode& row = roles.AddChild(0, idx++);
			row.SetValue(ibProtocol::ibSchema::ibUserList::Guid, object->GetDocPath());
			row.SetValue(ibProtocol::ibSchema::ibUserList::Name, object->GetName());
			row.SetValue(ibProtocol::ibSchema::ibUserList::Title, object->GetSynonym());
			row.SetValue(ibProtocol::ibSchema::ibUserList::Mode, static_cast<std::int32_t>(object->GetRoleCompositionMode()));
		}
		return;
	}

	// One user — what ibDialogUserItem::ReadUserData read; none of it when there is no such user. The stored password is
	// said, not given.
	const ibUserInfo userInfo = ibUserInfo::Read(ibGuid(guid));
	if (!userInfo.IsOk())
		return;

	ibDataNode& user = result.Child(ibProtocol::ibSchema::ibUserList::User);
	user.SetValue(ibProtocol::ibSchema::ibUserList::Guid, userInfo.m_strUserGuid);
	user.SetValue(ibProtocol::ibSchema::ibUserList::Name, userInfo.m_strUserName);
	user.SetValue(ibProtocol::ibSchema::ibUserList::FullName, userInfo.m_strUserFullName);
	user.SetValue(ibProtocol::ibSchema::ibUserList::Password, userInfo.IsSetPassword());
	if (userInfo.IsSetLanguage())
		user.SetValue(ibProtocol::ibSchema::ibUserList::Language, userInfo.m_strLanguageGuid);
	std::vector<ibDataValue> roles;
	for (const ibUserInfo::ibUserRole& role : userInfo.m_roleArray)
		roles.push_back(ibDataValue::String(role.m_strRoleGuid));
	user.AddField(ibProtocol::ibSchema::ibUserList::Roles, ibDataValue::Array(std::move(roles)));
}

std::function<void()> ibSchemaUserList::Command(const ibSession& session, std::int32_t command,
	const ibDataNode& args, ibProtocol::ibRefusal& refusal, ibString& error) const
{
	const ibMetaDataApplicationBase* const metaData = session.GetMetaData();
	if (metaData == nullptr) {
		refusal = ibProtocol::ibRefusal::NoSession;
		error = ibT("the session has no application");
		return nullptr;
	}

	// Done in the asking — the work is nothing more: the frame the client is answered with.
	const auto done = []() {};

	switch (static_cast<ibProtocol::ibSchema::ibCommand>(command)) {
	case ibProtocol::ibSchema::ibCommand::Save: {
		const ibGuid userGuid(args.GetValue<ibString>(ibProtocol::ibSchema::ibUserList::Guid));
		if (!userGuid.isValid()) {
			refusal = ibProtocol::ibRefusal::NotFound;
			error = ibT("no user guid");
			return nullptr;
		}

		try {
			ibUserInfo userInfo;

			userInfo.m_strUserGuid = userGuid.str();
			userInfo.m_strUserName = args.GetValue<ibString>(ibProtocol::ibSchema::ibUserList::Name);
			userInfo.m_strUserFullName = args.GetValue<ibString>(ibProtocol::ibSchema::ibUserList::FullName);

			// The language and the roles the item offered — the application's, found by the guids it sent.
			const ibString languageGuid = args.GetValue<ibString>(ibProtocol::ibSchema::ibUserList::Language);
			for (const auto object : metaData->GetAnyArrayObject<ibValueMetaObjectLanguage>(g_metaLanguageCLSID)) {
				if (object->GetDocPath() != languageGuid)
					continue;
				userInfo.m_strLanguageGuid = object->GetDocPath();
				userInfo.m_strLanguageCode = object->GetLangCode();
				break;
			}

			std::vector<ibString> checked;
			if (const auto roles = args.FindField(ibProtocol::ibSchema::ibUserList::Roles)) {
				for (const ibDataValue& role : roles->AsArray())
					checked.push_back(role.AsString());
			}

			for (const auto object : metaData->GetAnyArrayObject<ibValueMetaObjectRole>(g_metaRoleCLSID)) {
				if (std::find(checked.begin(), checked.end(), object->GetDocPath()) == checked.end())
					continue;
				auto& entry = userInfo.m_roleArray.emplace_back();
				entry.m_strRoleGuid = object->GetDocPath();
				entry.m_strRoleName = object->GetName();
				entry.m_miRoleId = object->GetAppMetaId();
				entry.m_mode = object->GetRoleCompositionMode();
			}

			// A password the item sent — absent: it kept the stored one.
			const auto password = args.FindField(ibProtocol::ibSchema::ibUserList::Password);
			Save(session, std::move(userInfo),
				password.has_value() ? std::optional<ibString>(password->AsString()) : std::nullopt);
			return done;
		}
		catch (const ibCoreException& e) {
			error = BackendErrorChain(e.GetErrorDescription());
		}
		refusal = ibProtocol::ibRefusal::Failed;
		return nullptr;
	}
	case ibProtocol::ibSchema::ibCommand::Remove: {
		try {
			Remove(session, ibGuid(args.GetValue<ibString>(ibProtocol::ibSchema::ibUserList::Guid)));
			return done;
		}
		catch (const ibCoreException& e) {
			error = BackendErrorChain(e.GetErrorDescription());
		}
		refusal = ibProtocol::ibRefusal::Failed;
		return nullptr;
	}
	default:
		break;
	}

	refusal = ibProtocol::ibRefusal::NotFound;
	error = ibString::Format(ibT("the users take no command %d"), command);
	return nullptr;
}

void ibSchemaUserList::Save(const ibSession& session, ibUserInfo info, const std::optional<ibString>& password)
{
	const ibValueMetaObjectApplication* const root = session.GetMetaData()->GetRootMetaObject();
	const ibGuid user(info.m_strUserGuid);

	// Somebody to administer the base after it: this account, or another one. A name, no other account's, is
	// ibUserInfo::Save's to refuse.
	if (!Administers(root, info) && !OtherAdministers(root, ibUserInfo::ListAll(), user))
		ibFrmServerException::Error(_("After recording, there would not be a single role with admin rights. The action is impossible!"));

	// The hash kept untouched is the stored one — read here, where it stays. A new account has none stored, and starts
	// without a password unless one is given.
	const ibUserInfo stored = ibUserInfo::Read(user);
	info.m_strUserPassword = ibPasswordHash::PasswordToStore(stored.m_strUserPassword, password.has_value(),
		password.value_or(ibString()));
	if (!ibUserInfo::Save(info))
		ibFrmServerException::Error(_("The user '%s' is not saved."), info.m_strUserName);

	// A password given anew ends the sessions the old one signed in — under the name they signed in by.
	if (password.has_value() && stored.IsOk())
		EndSessionsOf(session, stored.m_strUserName);
}

void ibSchemaUserList::Remove(const ibSession& session, const ibGuid& user)
{
	const ibValueMetaObjectApplication* const root = session.GetMetaData()->GetRootMetaObject();

	// Somebody to administer the base after it — unless nobody is left: a base with no users is open to anyone.
	const std::vector<ibUserInfo::Brief> accounts = ibUserInfo::ListAll();
	const bool others = std::any_of(accounts.begin(), accounts.end(),
		[&user](const ibUserInfo::Brief& brief) { return ibGuid(brief.m_strUserGuid) != user; });
	if (others && !OtherAdministers(root, accounts, user))
		ibFrmServerException::Error(_("After the removal, no user would keep a role with admin rights. The action is impossible!"));

	const ibUserInfo gone = ibUserInfo::Read(user);   // the name its sessions signed in by, read while it is there
	if (!ibUserInfo::Delete(user))
		ibFrmServerException::Error(_("The user '%s' is not removed."), gone.m_strUserName);
	EndSessionsOf(session, gone.m_strUserName);
}
