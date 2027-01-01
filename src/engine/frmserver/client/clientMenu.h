#ifndef __CLIENT_MENU_H__
#define __CLIENT_MENU_H__

// THE CLIENT'S MENU — wx's menu (wxMenuBar, wxMenu, wxMenuItem) made data: what the desktop's main frame put in its
// menu bar, which a client draws as it likes. Built by the frame of the client's mode, as the desktop's
// InitializeDefaultMenu built it (ibClientFrameWorkspace, ibClientFrameStudio). An item does one of the things the
// protocol already does — a command of the documents (`command`), a schema the client shows (`schema`) or that
// schema's command (`schema` with Command) — or opens a menu of its own; its name and key are the command's own, as the doc manager registered it. Whether an
// item is enabled is not kept here: it is asked as the frame is drawn — of the document a command is done on, of
// the schema's own right — the same questions a call of it is refused by.

#include <vector>

#include "core/fstring.h"   // ibString

#include "core/core.h"   // ibPictureId
#include "frmserver/docView/docCommand.h"
#include "frmserver/schema/clientSchema.h"
#include "frmserver/frmserver.h"

// What a menu item is — wx's item kinds, those a server menu has, each with what it does.
enum class ibClientMenuItemKind : std::int32_t {
	Separator = 0,   // a line between groups
	Command   = 1,   // one of the documents' commands — done by the server (`command`)
	Schema    = 2,   // a schema — asked for and shown by the client (`schema`)
	Menu      = 3,   // a menu of its own
};

class FRMSERVER_API ibClientMenu {
public:

	struct Item {
		ibClientMenuItemKind kind = ibClientMenuItemKind::Separator;
		ibDocCommand         command{};   // a command's
		ibProtocol::ibSchema::ibKind   schema{};    // a schema's
		ibProtocol::ibSchema::ibCommand schemaCommand{};   // …and the schema's command it does (none: the schema shown)
		ibString             title;       // a schema's and a menu's — a command's is its own
		ibPictureId          picture = 0; // …the same, wx's SetBitmap on the item: an engine's, by its id — the client
		                                  // keeps it (core/picturePredefined); 0: drawn without one
		std::vector<Item>    items;       // a menu's
	};

	Item& Append(ibDocCommand command);
	Item& Append(ibProtocol::ibSchema::ibKind schema, const ibString& title, ibPictureId picture = 0);
	Item& Append(ibProtocol::ibSchema::ibKind schema, ibProtocol::ibSchema::ibCommand command, const ibString& title, ibPictureId picture = 0);
	Item& AppendSubMenu(const ibClientMenu& menu, const ibString& title);
	void  AppendSeparator();

	const std::vector<Item>& GetItems() const { return m_items; }
	bool IsEmpty() const { return m_items.empty(); }

private:

	std::vector<Item> m_items;
};

#endif
