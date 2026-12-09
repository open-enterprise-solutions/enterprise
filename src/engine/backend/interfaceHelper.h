#ifndef __INTERFACE_HELPER_H__
#define __INTERFACE_HELPER_H__

#include "backend_core.h"
#include "core/memory/memoryStream.h"
#include "core/description/commandDescription.h"   // ibInterfaceCommandType — kept with the description that stores it

#include <set>   // m_interfaces — arrived transitively while propgrid was in backend_core's chain

// The interface AREAS an object / command can occupy inside a section (subsystem) — the command-interface panels:
// Important (top, with the main items) + Normal make the navigation panel; Create / Reports / Service make the
// action panel. Combined = a list object that offers both its list (Normal) and a Create.
enum ibInterfaceCommandSection {

	ibInterfaceCommandSection_Default = 100,   // Normal
	ibInterfaceCommandSection_Important = 120, // Important — shown at the top with the main items

	ibInterfaceCommandSection_Create = 150,    // Create
	ibInterfaceCommandSection_Combined,
	ibInterfaceCommandSection_Report,          // Reports
	ibInterfaceCommandSection_Service,         // Service
};

//********************************************************************************************
//*										 Sybsystem - interface								 *
//********************************************************************************************

class BACKEND_API ibInterfaceObject {
public:

	// By the section's application's metaId (core/appMetaId.h): an object of a package may be checked into the application's section.
	void SetInterface(const ibAppMetaId& id, const bool& set = true) {
		if (set) m_interfaces.emplace(id);
		else m_interfaces.erase(id);
		DoSetInterface(id, set);
	}

	bool IsSetInterface(const ibAppMetaId& id) const { return m_interfaces.contains(id); }

	// MAY THIS BE CHECKED INTO A SECTION? Asked of the object, so the section editor builds
	// its tree by walking the metadata instead of naming every branch by hand — a metatype
	// that arrives later answers for itself.
	//
	// No by default: what a section shows is a navigation surface, and something with no
	// list and no command has nothing to contribute to one.
	virtual bool IsInterfaceAllowed() const { return false; }
	// …AND MUST IT BE, for a person to reach it? What a section may show is mostly reached ONLY from one — a list no
	// menu leads to is a list nobody opens. Not all of it: an enumeration is reached through the fields that hold it,
	// so a section listing it is a convenience, not its door. Asked by the audits that report "in no section".
	virtual bool IsInterfaceRequired() const { return IsInterfaceAllowed(); }

	virtual ~ibInterfaceObject() {}
	virtual ibInterfaceCommandSection GetCommandSection() const { return ibInterfaceCommandSection::ibInterfaceCommandSection_Default; }

protected:

	virtual void DoSetInterface(const ibAppMetaId& id, const bool& set = true) {}

	//load & save subsystem in metaobject
	bool LoadInterface(ibReaderMemory& reader);
	bool SaveInterface(ibWriterMemory& writer) const;

	std::set<ibAppMetaId> m_interfaces;
};

#endif