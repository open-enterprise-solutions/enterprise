////////////////////////////////////////////////////////////////////////////
//	Description : who uses this installation
////////////////////////////////////////////////////////////////////////////
//
// WHO EXISTS is a table: the accounts of this installation, each with the
// roles it was given and the language it reads in. It answers "why can this
// person not open that document" and "which language is this application
// actually used in" - and the second one decides how synonyms are written.
// WHO IS HERE sounds alike and is a moment instead, changing by itself:
// session_list's, in mcpToolSession.cpp.
//
// THE ACCOUNTS ARE CHANGED HERE TOO - user_add, user_set, user_remove - through
// the doors the studio's Users list goes through (ibSchemaUserList::Save and
// Remove): one name to an account, somebody left to administer the base.
//
// PASSWORDS ARE GIVEN, NEVER READ. An account is told one; whether it has one
// is all anybody is told back.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"

#include <algorithm>
#include <functional>
#include <optional>

#include "backend/backend_exception.h"
#include "backend/metaCollection/metaLanguageObject.h"   // the languages an account reads in, by name
#include "backend/metaCollection/metaRoleObject.h"       // the roles an account holds, by name
#include "backend/metadataApplication.h"
#include "backend/session/session.h"          // Current() — the session the accounts are changed in
#include "backend/userInfo.h"
#include "core/guid.h"
#include "frmserver/schema/studio/userList.h"   // the accounts' doors — the studio's Users list's own

namespace {

using ibArg = ibMcpTool::ibMcpArgument;

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgFull()
{
	static const ibArg s_a(ibT("full"), ibArg::Kind::Flag,
		ibMcpText("Include roles and language for EVERY account. Costs one read per account, so it "
		  "is off by default - but it is one call instead of one per person."));
	return s_a;
}

const ibArg& ArgName()
{
	static const ibArg s_a(ibT("name"), ibArg::Kind::Text,
		ibMcpText("One account, in full. Omit for the list."));
	return s_a;
}

const ibArg& ArgAccount()
{
	static const ibArg s_a(ibT("name"), ibArg::Kind::Text,
		ibMcpText("The account - the name it signs in by."), /*required*/ true);
	return s_a;
}

const ibArg& ArgNewName()
{
	static const ibArg s_a(ibT("newName"), ibArg::Kind::Text,
		ibMcpText("The name it signs in by from now on. Omit to keep it."));
	return s_a;
}

const ibArg& ArgFullName()
{
	static const ibArg s_a(ibT("fullName"), ibArg::Kind::Text,
		ibMcpText("The person's full name, as the application shows it."));
	return s_a;
}

const ibArg& ArgPassword()
{
	static const ibArg s_a(ibT("password"), ibArg::Kind::Text,
		ibMcpText("The password, stored hashed and never shown back; \"\" - none. Omit to keep the one it has. A "
		  "password changed ends the account's other sessions."));
	return s_a;
}

const ibArg& ArgRoles()
{
	static const ibArg s_a(ibT("roles"), ibArg::Kind::Many,
		ibMcpText("The application's roles it holds, by name - they REPLACE what it held; [] - none. `role_rights` "
		  "lists the roles. Omit to keep them."));
	return s_a;
}

const ibArg& ArgLanguage()
{
	static const ibArg s_a(ibT("language"), ibArg::Kind::Text,
		ibMcpText("The application's language it reads in, by name or code; \"\" - none. Omit to keep it."));
	return s_a;
}

// ⭐ ONE ACCOUNT, DESCRIBED ONCE. The list, the single account and what a change leaves say the same things about a
// person, so they say them from the same place — the alternative is renderings that agree today.
void DescribeAccount(const ibUserInfo& info, ibDataNode& into)
{
	if (!info.IsOk())
		return;

	std::vector<ibDataValue> roles;

	for (const ibString& name : ibMcpRoleNames(info))
		roles.push_back(ibDataValue::String(name));

	into.AddField(ibT("roles"), ibDataValue::Array(roles));

	// NO ROLES IS THE MOST PERMISSIVE STATE, not the least, and it is worth a
	// sentence because it reads the other way round at first glance.
	if (roles.empty())
		into.SetValue(ibT("rolesNote"),
			ibMcpText("No roles are assigned - nothing narrows what this account may do."));

	if (info.IsSetLanguage()) {
		into.SetValue(ibT("language"), ibMcpLanguageName(info));
		into.SetValue(ibT("languageCode"), info.m_strLanguageCode);
	}

	// Whether it has one — never the password.
	into.SetValue(ibT("hasPassword"), info.IsSetPassword());
}

// …with its names first: the answer about one account.
void AnswerAccount(const ibUserInfo& info, ibDataNode& result)
{
	result.SetValue(ibT("name"), info.m_strUserName);
	if (!info.m_strUserFullName.IsEmpty())
		result.SetValue(ibT("fullName"), info.m_strUserFullName);
	DescribeAccount(info, result);
}

// The names of what an application has, for a refusal that says what there is instead.
template<class Objects> ibString NamesOf(const Objects& objects)
{
	ibString names;
	for (const auto& object : objects) {
		if (!names.IsEmpty())
			names += ibT(", ");
		names += object->GetName();
	}
	return names.IsEmpty() ? ibString(ibMcpText("none")) : names;
}

// ⭐ THE ACCOUNT AS THE ARGUMENTS SAY IT, over `info`: what is given replaces what it had — the roles and the language
// found in the session's application by their names, as user_list names them. False, `refusal` saying which: one the
// application does not have.
bool ApplyAccount(const ibDataNode& params, ibUserInfo& info, ibString& refusal)
{
	const ibSession* const session = ibSession::Current();
	const ibMetaDataApplicationBase* const metaData = session != nullptr ? session->GetMetaData() : nullptr;
	if (metaData == nullptr) {
		refusal = ibMcpText("No application is open.");
		return false;
	}

	if (ArgFullName().Given(params))
		info.m_strUserFullName = ArgFullName().Text(params);

	if (const auto given = params.FindField(ArgRoles().Name())) {
		const auto roles = metaData->GetAnyArrayObject<ibValueMetaObjectRole>(g_metaRoleCLSID);
		info.m_roleArray.clear();
		for (const ibDataValue& one : given->AsArray()) {
			const ibString name = one.AsString();
			const auto found = std::find_if(roles.begin(), roles.end(),
				[&name](const auto& role) { return role->GetName().IsSameAs(name, /*caseSensitive*/false); });
			if (found == roles.end()) {
				refusal = ibString::Format(ibMcpText("This application has no role named '%s'. Its roles: %s. Nothing was changed."),
					name, NamesOf(roles));
				return false;
			}
			const ibString guid = (*found)->GetDocPath();
			if (std::any_of(info.m_roleArray.begin(), info.m_roleArray.end(),
				[&guid](const ibUserInfo::ibUserRole& held) { return held.m_strRoleGuid == guid; }))
				continue;
			ibUserInfo::ibUserRole& entry = info.m_roleArray.emplace_back();
			entry.m_strRoleGuid = guid;
			entry.m_strRoleName = (*found)->GetName();
			entry.m_miRoleId = (*found)->GetAppMetaId();
			entry.m_mode = (*found)->GetRoleCompositionMode();
		}
	}

	if (ArgLanguage().Given(params)) {
		const ibString name = ArgLanguage().Text(params);
		info.m_strLanguageGuid.clear();
		info.m_strLanguageName.clear();
		info.m_strLanguageCode.clear();
		if (!name.IsEmpty()) {
			const auto languages = metaData->GetAnyArrayObject<ibValueMetaObjectLanguage>(g_metaLanguageCLSID);
			const auto found = std::find_if(languages.begin(), languages.end(), [&name](const auto& language) {
				return language->GetName().IsSameAs(name, /*caseSensitive*/false)
					|| language->GetLangCode().IsSameAs(name, /*caseSensitive*/false);
			});
			if (found == languages.end()) {
				refusal = ibString::Format(ibMcpText("This application has no language named '%s'. Its languages: %s. Nothing "
					"was changed."), name, NamesOf(languages));
				return false;
			}
			info.m_strLanguageGuid = (*found)->GetDocPath();
			info.m_strLanguageCode = (*found)->GetLangCode();
		}
	}
	return true;
}

// The password the arguments give — none given: the account keeps the one it has.
std::optional<ibString> PasswordOf(const ibDataNode& params)
{
	return ArgPassword().Given(params) ? std::optional<ibString>(ArgPassword().Text(params)) : std::nullopt;
}

// ⭐ THROUGH THE USERS LIST'S DOOR, in the asking session — what the door refuses is said back as it said it.
bool ThroughTheDoor(const std::function<void(const ibSession& session)>& change, ibString& refusal)
{
	const ibSession* const session = ibSession::Current();
	if (session == nullptr) {
		refusal = ibMcpText("There is no session to change the accounts in.");
		return false;
	}
	try {
		change(*session);
		return true;
	}
	catch (const ibBackendInterruptException&) {
		throw;
	}
	catch (const ibCoreException& err) {
		refusal = err.GetErrorDescription();
		return false;
	}
}

} // namespace

//---------------------------------------------------------------------------
// user_list
//---------------------------------------------------------------------------
class ibMcpToolUserList : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("user_list"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		const ibString name = ArgName().Text(params);
		return name.IsEmpty()
			? ibString(ibMcpText("looking at the accounts"))
			: ibString::Format(ibMcpText("looking at the account '%s'"), name);
	}

	ibString GetDescription() const override
	{
		return ibMcpText("The accounts of this installation - who exists, what roles they hold and which "
			"language they read in, which together decide what each may see and how they are "
			"spoken to, and whether each has a password. A name gives one account; `full` gives every "
			"account with its roles and language in a single answer, instead of asking again once per "
			"person. user_add, user_set and user_remove change them.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgName(), ArgFull() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const ibString name = ArgName().Text(params);

		if (name.IsEmpty()) {

			const bool full = ArgFull().Flag(params);

			std::vector<ibUserInfo::Brief> accounts;
			try {
				accounts = ibUserInfo::ListAll();
			}
			catch (const ibBackendInterruptException&) {
				throw;
			}
			catch (const ibCoreException& err) {
				refusal = ibString::Format(
					_("The user list could not be read: %s"), err.GetErrorDescription());
				return false;
			}

			std::vector<ibDataValue> users;
			for (const ibUserInfo::Brief& brief : accounts) {
				std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
				entry->SetValue(ibT("name"), brief.m_strUserName);
				if (!brief.m_strUserFullName.IsEmpty()
					&& brief.m_strUserFullName != brief.m_strUserName)
					entry->SetValue(ibT("fullName"), brief.m_strUserFullName);

				// THE SAME FACTS THE SINGLE-ACCOUNT BRANCH GIVES, read the same way. Written as
				// one helper above rather than twice, because two renderings of one account are
				// two chances to report it differently.
				if (full)
					DescribeAccount(ibUserInfo::Read(brief.m_strUserName), *entry);

				users.push_back(ibDataValue::Child(entry));
			}

			result.AddField(ibT("count"), ibDataValue::Int((std::int64_t)users.size()));
			result.AddField(ibT("users"), ibDataValue::Array(users));

			// AN EMPTY TABLE IS A MODE, NOT AN ABSENCE. With no accounts at all the
			// installation is open to anyone, and reading "no users" as "the list
			// failed" would be exactly backwards.
			if (users.empty())
				result.SetValue(ibT("note"),
					ibMcpText("No accounts at all - this installation opens without asking who you are."));

			return true;
		}

		const ibUserInfo info = ibUserInfo::Read(name);
		if (!info.IsOk()) {
			refusal = ibString::Format(ibMcpText("No account named '%s'."), name);
			return false;
		}

		AnswerAccount(info, result);

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolUserList);

//---------------------------------------------------------------------------
// user_add
//---------------------------------------------------------------------------
class ibMcpToolUserAdd : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("user_add"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("adding the account '%s'"), ArgAccount().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("A NEW ACCOUNT of this installation: the name it signs in by, its password, the application's "
			"roles it holds and the language it reads in - added as the studio's Users list adds one, with its "
			"checks: a name no other account has, and somebody left holding a role with both administration "
			"rights (the first account must). Answers the account as user_list describes it.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgAccount(), ArgFullName(), ArgPassword(), ArgRoles(),
			ArgLanguage() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibUserInfo info;
		info.m_strUserGuid = ibGuid(ibGuid::newGuid()).str();
		info.m_strUserName = ArgAccount().Text(params);
		if (!ApplyAccount(params, info, refusal))
			return false;
		if (!ThroughTheDoor([&](const ibSession& session) { ibSchemaUserList::Save(session, info, PasswordOf(params)); },
			refusal))
			return false;

		AnswerAccount(ibUserInfo::Read(ibGuid(info.m_strUserGuid)), result);
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolUserAdd);

//---------------------------------------------------------------------------
// user_set
//---------------------------------------------------------------------------
class ibMcpToolUserSet : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("user_set"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("changing the account '%s'"), ArgAccount().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("CHANGES AN ACCOUNT: only what is given - its name, full name, password, roles, language; "
			"what is omitted stays. The studio's Users list's checks hold: a name no other account has, and "
			"somebody left holding a role with both administration rights. A password changed ends the "
			"account's other sessions. Answers the account as user_list describes it.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgAccount(), ArgNewName(), ArgFullName(), ArgPassword(),
			ArgRoles(), ArgLanguage() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const ibString name = ArgAccount().Text(params);
		ibUserInfo info = ibUserInfo::Read(name);
		if (!info.IsOk()) {
			refusal = ibString::Format(ibMcpText("No account named '%s'. Nothing was changed."), name);
			return false;
		}
		if (ArgNewName().Given(params))
			info.m_strUserName = ArgNewName().Text(params);
		if (!ApplyAccount(params, info, refusal))
			return false;
		if (!ThroughTheDoor([&](const ibSession& session) { ibSchemaUserList::Save(session, info, PasswordOf(params)); },
			refusal))
			return false;

		AnswerAccount(ibUserInfo::Read(ibGuid(info.m_strUserGuid)), result);
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolUserSet);

//---------------------------------------------------------------------------
// user_remove
//---------------------------------------------------------------------------
class ibMcpToolUserRemove : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("user_remove"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("removing the account '%s'"), ArgAccount().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("REMOVES AN ACCOUNT, and ends its sessions. Refused while other accounts stay and none of them "
			"would hold a role with both administration rights; the last account may go - an installation with "
			"none opens without asking who you are.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgAccount() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const ibString name = ArgAccount().Text(params);
		const ibUserInfo info = ibUserInfo::Read(name);
		if (!info.IsOk()) {
			refusal = ibString::Format(ibMcpText("No account named '%s'."), name);
			return false;
		}
		if (!ThroughTheDoor([&](const ibSession& session) { ibSchemaUserList::Remove(session, ibGuid(info.m_strUserGuid)); },
			refusal))
			return false;

		result.SetValue(ibT("removed"), info.m_strUserName);
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolUserRemove);
