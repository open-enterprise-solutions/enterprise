#ifndef __ROLE_HELPER_H__
#define __ROLE_HELPER_H__

#include "backend_core.h"
#include "core/roleCompositionMode.h"   // ibRoleCompositionMode — how a role combines; folded here (ibRoleUserInfo, AccessRight)

//********************************************************************************************
//*                                     Defines                                              *
//********************************************************************************************

class BACKEND_API ibAccessObject;

//********************************************************************************************
//*										 Role												 *
//********************************************************************************************

class BACKEND_API ibRole {
public:

	const ibString& GetName() const { return m_roleName; }
	ibString GetLabel() const { return m_roleLabel.IsEmpty() ? m_roleName : m_roleLabel; }

	ibAccessObject* GetRoleObject() const { return m_owner; }

	bool GetDefValue() const { return m_defValue; }

protected:

	ibRole(ibAccessObject* metaObject, const ibString& roleName, const ibString& roleLabel,
		const bool& value = true) :
		m_roleName(roleName),
		m_roleLabel(roleLabel),
		m_owner(metaObject),
		m_defValue(value)
	{
		InitRole(metaObject, value);
	}

private:

	friend class ibAccessObject;

	void InitRole(ibAccessObject* obj, const bool& value = true);

	ibString m_roleName;
	ibString m_roleLabel;
	ibAccessObject* m_owner; // pointer to the owner object
	bool m_defValue;  // the answer when nothing was ever set for this right
};

// ONE of the user's roles at run time: which role, and how it combines. A single list of these —
// splitting them into two would state the same fact twice and let the halves drift.
struct ibUserRoleEntry {

	ibUserRoleEntry() {}
	ibUserRoleEntry(const ibRoleId& id, const ibRoleCompositionMode& mode = ibRoleCompositionMode_Union)
		: m_id(id), m_mode(mode) {}

	bool IsUnion() const { return m_mode == ibRoleCompositionMode_Union; }

	ibRoleId m_id;
	ibRoleCompositionMode m_mode = ibRoleCompositionMode_Union;
};

struct ibRoleUserInfo {

	ibRoleUserInfo() {}
	ibRoleUserInfo(const ibRoleId& id) : m_arrayRole({ ibUserRoleEntry(id) }) {}
	ibRoleUserInfo(const std::vector<ibUserRoleEntry>& array) : m_arrayRole(array) {}

	bool IsSetRole() const { return m_arrayRole.size() > 0; }

	// The user's roles, each carrying its own composition mode (see ibRoleCompositionMode above).
	// A restricting role participates only where it SAYS something: "never flipped in the editor" is
	// already distinguishable from "cleared" — the value map holds an entry only for a right that was
	// actually set (see ibAccessObject::AccessRight) — so neutrality needs no new stored state.
	std::vector<ibUserRoleEntry> m_arrayRole;
};

#include "core/memory/memoryStream.h"

class BACKEND_API ibAccessObject {
public:

	virtual ~ibAccessObject();

	// How THIS object combines when it is used as a role. Union for everything that is not a role —
	// asked through the base so a caller collecting the user's roles never has to know the Role
	// metatype (the Role metaobject overrides it from its own property).
	virtual ibRoleCompositionMode GetRoleCompositionMode() const { return ibRoleCompositionMode_Union; }

	bool AccessRight(const ibRole* role) const { return AccessRight(role, GetUserRoleInfo()); }
	bool AccessRight(const ibString& strRoleName) const { return AccessRight(strRoleName, GetUserRoleInfo()); }

	bool AccessRight(const ibRole* role, const ibRoleUserInfo& roleInfo) const;
	bool AccessRight(const ibString& strRoleName, const ibRoleUserInfo& roleInfo) const {
		if (!strRoleName.IsEmpty()) {
			auto iterator = std::find_if(m_roles.begin(), m_roles.end(),
				[strRoleName](const auto& pair) { return stringUtils::IsSameAs(strRoleName, pair.first); });
			if (iterator != m_roles.end()) return AccessRight(iterator->second, roleInfo);
		}
		return false;
	}

	bool SetRight(const ibRole* role, const ibRoleId& id, const bool& val);
	bool SetRight(const ibString& strRoleName, const ibRoleId& id, const bool& val) {
		if (!strRoleName.IsEmpty()) {
			auto iterator = std::find_if(m_roles.begin(), m_roles.end(),
				[strRoleName](const auto& pair) { return stringUtils::IsSameAs(strRoleName, pair.first); });
			if (iterator != m_roles.end()) return SetRight(iterator->second, id, val);
		}
		return false;
	}

	// Does it state the same rights as the other: each role's, as set — a right never set is not one set to its default.
	bool CompareRights(const ibAccessObject& accessObject) const { return m_valRoles == accessObject.m_valRoles; }

	/**
	* Obtiene la propiedad identificada por el nombre.
	*
	* @note Notar que no existe el método SetProperty, ya que la modificación
	*       se hace a través de la referencia.
	*/
	ibRole* GetRole(const ibString& nameParam) const;
	ibRole* GetRole(unsigned int idx) const; // throws ...;

	// Do this object's rights control a ROW, or the whole TABLE? A property of the OBJECT — one
	// answer for all of its rights, not something an individual right entry carries.
	//
	// ROW is the DEFAULT, because that is what data normally is: a catalog element, a document, a
	// constant — each exists as itself, and a write that touched nothing about it is worth a second
	// question. A REGISTER says otherwise: its set is addressed by its recorder and may be
	// legitimately empty, so it overrides this to control the table instead.
	virtual bool IsAccessPerRecord() const { return true; }

	/**
	* Obtiene el número de propiedades del objeto.
	*/
	unsigned int GetRoleCount() const {
		return (unsigned int)m_roles.size();
	}

	friend class ibRole;

protected:

	virtual bool DoAccessRight(const ibRole* role) const { return true; }
	virtual void DoSetRight(const ibRole* role, const bool& set) {}

	//Check is full access 
	virtual bool IsFullAccess() const { return false; }

	//Create user info
	virtual ibRoleUserInfo GetUserRoleInfo() const = 0;

	//load & save role in metaobject 
	bool LoadRole(ibReaderMemory& reader);
	bool SaveRole(ibWriterMemory& writer) const;

	/**
	* Añade una propiedad al objeto.
	*
	* Este método será usado por el registro de descriptores para crear la
	* instancia del objeto.
	* Los objetos siempre se crearán a través del registro de descriptores.
	*/
	void AddRole(ibRole* value);

	template <typename... Args>
	inline ibRole* CreateRole(Args&&... args) {
		return new ibRole(this, std::forward<Args>(args)...);
	}

	std::map<ibRoleId,
		std::map<ibString, bool>
	> m_valRoles;

	std::vector<std::pair<ibString, ibRole*>> m_roles;
};

#endif