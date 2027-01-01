#include "roleHelper.h"

#include "backend/session/session.h"   // whether this session has a user at all

#include <cassert>

#define roleBlock 0x200000

////////////////////////////////////////////////////////////////////////

void ibRole::InitRole(ibAccessObject* obj, const bool& value)
{
	m_owner->AddRole(this);
	m_defValue = value;
}

////////////////////////////////////////////////////////////////////////

#pragma region role 

ibAccessObject::~ibAccessObject()
{
	for (auto& role : m_roles) { delete role.second; }
	m_roles.clear();
}

void ibAccessObject::AddRole(ibRole* role)
{
	m_roles.emplace_back(role->GetName(), role);
}

bool ibAccessObject::AccessRight(const ibRole* role, const ibRoleUserInfo& roleInfo) const
{
	if (role == nullptr || !DoAccessRight(role))
		return false;

	// A BASE WITH NO USERS IS OPEN ACCESS (ibApplicationInstance::AuthenticateUser): a session in it has nobody to keep
	// out, so a right closed by default is open there too. A session in a base with users always has its user.
	const ibSession* const session = ibSession::Current();
	if (!roleInfo.IsSetRole() && session != nullptr && !session->GetUserInfo().IsOk())
		return true;

	// UNSET is not the same as DENIED, and the answer for it is not hard-wired here: every right
	// DECLARES its own default where it is created (CreateRole(name, label, defValue) — allowed
	// unless the declaration says otherwise). That default is what a user with no roles gets, and
	// what a role that never had this particular right flipped in the editor contributes. Reading
	// it off the role is also what makes the studio's checkbox and this gate agree: the editor
	// paints an unset right by calling right here.
	const bool defValue = role->GetDefValue();
	bool access = defValue;

	// What THIS role says about the right, or nothing at all. "Never flipped in the editor" has no
	// entry, and that silence is what both folds read as neutral.
	const auto statedBy = [&](const ibRoleId& rid, bool& stated) -> bool {
		stated = false;
		const auto iterator_role = m_valRoles.find(rid);
		if (iterator_role == m_valRoles.end())
			return false;
		const auto iterator = std::find_if(iterator_role->second.begin(), iterator_role->second.end(),
			[role](const auto& pair) { return stringUtils::IsSameAs(role->GetName(), pair.first); });
		if (iterator == iterator_role->second.end())
			return false;
		stated = true;
		return iterator->second;
	};

	// The UNION pass — any permitting role that grants the right wins, and a role silent about it
	// falls back to the right's default rather than to whatever the previously examined role said.
	// A restricting role takes no part: it grants nothing (see the second pass).
	for (const auto& userRole : roleInfo.m_arrayRole) {
		if (!userRole.IsUnion())
			continue;
		bool stated = false;
		const bool value = statedBy(userRole.m_id, stated);
		access = stated ? value : defValue;
		if (access) break;
	}

	// The INTERSECTION pass — restricting roles SUBTRACT from whatever the union granted, which is
	// the object-level twin of the RLS fold (docs/private/access-policy-rls.md, § Multi-role). An explicit
	// True here means "I do not object", never "I allow": only an explicit False is an answer that
	// changes anything, and silence stays neutral — otherwise a separator role would strip every
	// right in the application the moment it was created.
	//
	// Order is irrelevant: one denial is enough and denial is terminal, so the sequence a user's
	// roles were assigned in cannot change the answer — the property an ACL with DENY does not have.
	for (const auto& userRole : roleInfo.m_arrayRole) {
		if (userRole.IsUnion())
			continue;
		bool stated = false;
		const bool value = statedBy(userRole.m_id, stated);
		if (stated && !value) {
			access = false;                               // an explicit denial — terminal
			break;
		}
	}

	return access;
}

bool ibAccessObject::SetRight(const ibRole* role, const ibRoleId& id, const bool& set)
{
	if (role == nullptr)
		return false;
	m_valRoles[id].insert_or_assign(role->GetName(), set);
	DoSetRight(role, set);
	return true;
}

ibRole* ibAccessObject::GetRole(const ibString& nameParam) const
{
	auto iterator = std::find_if(m_roles.begin(), m_roles.end(),
		[nameParam](const std::pair<ibString, ibRole*>& pair) { return stringUtils::IsSameAs(nameParam, pair.first); });

	if (iterator != m_roles.end())
		return &(*iterator->second);

	return nullptr;
}

ibRole* ibAccessObject::GetRole(unsigned int idx) const
{
	assert(idx < m_roles.size());

	auto iterator = m_roles.begin();
	unsigned int i = 0;
	while (i < idx && iterator != m_roles.end()) {
		i++;
		iterator++;
	}

	if (iterator != m_roles.end())
		return &(*iterator->second);

	return nullptr;
}

bool ibAccessObject::LoadRole(ibReaderMemory& dataReader)
{
	m_valRoles.clear();
	ibMemoryBuffer buf;
	if (dataReader.r_chunk(roleBlock, buf)) {
		std::shared_ptr<ibReaderMemory> dataRoleReader(new ibReaderMemory(buf));
		unsigned int countRole = dataRoleReader->r_u32();
		for (unsigned int idx = 0; idx < countRole; idx++) {
			unsigned int countData = dataRoleReader->r_u32();
			const ibRoleId id(dataRoleReader->r_s64());
			for (unsigned int idc = 0; idc < countData; idc++) {
				ibString roleName = dataRoleReader->r_stringZ();
				bool roleValue = dataRoleReader->r_u8();
				m_valRoles[id].insert_or_assign(roleName, roleValue);
			}
		}
	}

	// An absent chunk is no word said of any role (SaveRole).
	return true;
}

bool ibAccessObject::SaveRole(ibWriterMemory& dataWritter) const
{
	if (m_valRoles.empty())
		return true;
	ibWriterMemory dataRoleWritter;
	dataRoleWritter.w_u32(m_valRoles.size());
	for (auto role_id : m_valRoles) {
		dataRoleWritter.w_u32(role_id.second.size());
		dataRoleWritter.w_s64(role_id.first); // role id — the application's metaId
		for (auto role_data : role_id.second) {
			dataRoleWritter.w_stringZ(role_data.first); //strName role
			dataRoleWritter.w_u8(role_data.second); // value true/false
		}
	}

	dataWritter.w_chunk(roleBlock, dataRoleWritter.buffer());
	return true;
}

#pragma endregion