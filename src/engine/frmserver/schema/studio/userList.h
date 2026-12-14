#ifndef __SCHEMA_USER_LIST_H__
#define __SCHEMA_USER_LIST_H__

// THE BASE'S USERS — the studio's Administration → Users (frmclient/win/dlgs, ibDialogUserList and ibDialogUserItem), as
// the server holds them: the calls those dialogs made on ibUserInfo, and what the item's OK checked before it saved. The
// dialogs themselves — the list, the user's two pages, the roles and the language offered — are the client's, copied as
// they were. A stored password stays here: the client is told whether there is one, and sends a new one to be hashed.

#include <optional>

#include "frmserver/schema/clientSchema.h"

class FRMSERVER_API ibSchemaUserList : public ibClientSchema {
public:

	// The application's right to administer the data — what the desktop's menu item stood on.
	virtual bool AccessRight(const ibSession& session) const override;

	// Users {Guid, Name, FullName} — the list's rows (ibUserInfo::ListAll), with the application's Roles {Guid, Name,
	// Title, Mode} and Languages {Guid, Title, Code} a record is chosen from; with `Args: {Guid}`, that one's User {Guid,
	// Name, FullName, Password — whether one is stored, Language, Roles} (ibUserInfo::Read). A list that cannot be read
	// is thrown, as ListAll throws it: an unreadable list is not an empty one.
	virtual void Build(const ibSession& session, const ibDataNode& args, ibDataNode& result) const override;

	// Save {Guid, Name, FullName, Language, Roles[, Password]} — the item's OK: the language and the roles found in the
	// application by their guids, then Save below; Remove {Guid} — the list's Delete, Remove below. Done in the asking.
	virtual std::function<void()> Command(const ibSession& session, std::int32_t command,
		const ibDataNode& args, ibProtocol::ibRefusal& refusal, ibString& error) const override;

	// ⭐ THE ACCOUNTS' DOORS — the list's commands above and the assistant's user_add / user_set / user_remove go through
	// them; each does it or throws why not, the roles asked of the session's application — the right to come here is
	// the caller's gate (AccessRight above; the studio, for the tools). Save — `info` as it is to be, by
	// ibUserInfo::Save (a name, no other account's); the password hashed (none given — the stored one kept, an empty
	// one — none); refused when no account would keep a role with both administration rights. Remove — refused the
	// same way while other accounts stay: with none left the base is open to anyone, and nobody is locked out. A
	// password changed, or the account gone, ends the person's sessions it signed in but the asking one.
	static void Save(const ibSession& session, struct ibUserInfo info, const std::optional<ibString>& password);
	static void Remove(const ibSession& session, const class ibGuid& user);
};

#endif
