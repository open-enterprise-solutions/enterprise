#include <wx/wx.h>

#include "keybinder.h"
#include "settingsxml.h"

// Ctrl+Break arrives as WXK_CANCEL, which wx writes "Cancel"; a person pressed Break, and profiles say so.
static const wxString kBreakName = wxT("Break");
static const wxString kCancelName = wxT("Cancel");

void ibKeyBinder::AddCommand(const Command& command)
{
	if (GetCommandForId(command.id) == nullptr)
		m_commands.push_back(command);
}

void ibKeyBinder::AddCommandsFromMenuBar(wxMenuBar* menuBar)
{
	for (size_t i = 0; i < menuBar->GetMenuCount(); ++i)
		AddCommandsFromMenu(menuBar->GetMenuLabelText(i), menuBar->GetMenu(i));
}

void ibKeyBinder::AddCommandsFromMenu(const wxString& group, wxMenu* menu)
{
	for (wxMenuItem* item : menu->GetMenuItems()) {
		if (item->IsSubMenu()) {
			if (item->GetSubMenu() != nullptr)
				AddCommandsFromMenu(group + wxT(" / ") + item->GetItemLabelText(), item->GetSubMenu());
		}
		else if (!item->IsSeparator()) {
			Command command;
			command.id = item->GetId();
			command.name = item->GetItemLabelText();
			command.group = group;
			command.help = item->GetHelp();
			AddCommand(command);
		}
	}
}

void ibKeyBinder::SetShortcut(int id, const wxString& shortcut)
{
	Command* const command = GetCommandForId(id);
	if (command == nullptr)
		return;

	const Key key = GetTextAsKeyBinding(shortcut);
	command->keys.push_back(key);
	command->defaultKeys.push_back(key);
}

void ibKeyBinder::UpdateWindow(wxWindow* window)
{
	std::vector<wxAcceleratorEntry> entries;
	for (const Command& command : m_commands) {
		for (const Key& key : command.keys)
			entries.emplace_back(key.flags, key.code, command.id);
	}

	window->SetAcceleratorTable(entries.empty()
		? wxNullAcceleratorTable : wxAcceleratorTable(static_cast<int>(entries.size()), entries.data()));
}

void ibKeyBinder::UpdateMenuBar(wxMenuBar* menuBar)
{
	for (size_t i = 0; i < menuBar->GetMenuCount(); ++i)
		UpdateMenu(menuBar->GetMenu(i));
}

void ibKeyBinder::UpdateMenu(wxMenu* menu)
{
	for (wxMenuItem* item : menu->GetMenuItems()) {
		if (item->IsSubMenu()) {
			if (item->GetSubMenu() != nullptr)
				UpdateMenu(item->GetSubMenu());
			continue;
		}

		const Command* const command = GetCommandForId(item->GetId());
		if (command == nullptr || item->IsSeparator())
			continue;

		// The item's own label, its mnemonic kept; only what follows the tab is the binder's.
		wxString label = item->GetItemLabel().BeforeFirst(wxT('\t'));
		if (!command->keys.empty())
			label << wxT('\t') << GetKeyBindingAsText(command->keys.front());
		if (label != item->GetItemLabel())
			item->SetItemLabel(label);
	}
}

void ibKeyBinder::Save(ibXmlWriter& writer, const wxString& tag) const
{
	// Written with no key at all too, when the default was taken away: "removed" is a choice.
	const auto write = [&writer](const Command& command) {
		writer.WriteStartElement(wxT("command"), ibString());
		AddTextNode(writer, wxT("id"), wxString::Format(wxT("%d"), command.id));
		for (const Key& key : command.keys)
			AddTextNode(writer, wxT("key"), GetKeyBindingAsText(key));
		writer.WriteEndElement();
	};

	writer.WriteStartElement(tag, ibString());
	for (const Command& command : m_commands) {
		if (command.keys != command.defaultKeys)
			write(command);
	}
	// …and a command not on the bar as the profile had it - the bar's own, when it has one now, answers for it
	for (const Command& command : m_absent) {
		if (GetCommandForId(command.id) == nullptr)
			write(command);
	}
	writer.WriteEndElement();
}

void ibKeyBinder::Load(const ibXmlNode* root)
{
	m_absent.clear();
	for (const ibXmlNode* node = root->GetChildren(); node != nullptr; node = node->GetNext()) {
		if (node->GetName() != wxT("command"))
			continue;

		long id = 0;
		bool hasId = false;
		std::vector<Key> keys;
		for (const ibXmlNode* field = node->GetChildren(); field != nullptr; field = field->GetNext()) {
			if (field->GetName() == wxT("id"))
				hasId = field->GetNodeContent().ToLong(&id);
			else if (field->GetName() == wxT("key")) {
				const Key key = GetTextAsKeyBinding(field->GetNodeContent());
				if (key.code != 0)
					keys.push_back(key);
			}
		}

		Command* const command = hasId ? GetCommandForId(static_cast<int>(id)) : nullptr;
		if (command != nullptr)
			command->keys = keys;
		else if (hasId) {
			// …one the bar has not now (a view's, its tab not the active one): held as read, for Save
			Command absent;
			absent.id = static_cast<int>(id);
			absent.keys = keys;
			m_absent.push_back(absent);
		}
	}
}

wxString ibKeyBinder::GetKeyBindingAsText(const Key& key)
{
	if (key.code == 0)
		return wxString();

	// Untranslated, so the profile reads the same in every language and wx parses the menu label back.
	wxString text = wxAcceleratorEntry(key.flags, key.code).ToRawString();
	if (key.code == WXK_CANCEL && text.EndsWith(kCancelName))
		text = text.Left(text.length() - kCancelName.length()) + kBreakName;
	return text;
}

ibKeyBinder::Key ibKeyBinder::GetTextAsKeyBinding(const wxString& text)
{
	wxString shortcut = text;
	shortcut.Trim().Trim(false);
	if (shortcut.Lower().EndsWith(kBreakName.Lower()))
		shortcut = shortcut.Left(shortcut.length() - kBreakName.length()) + kCancelName;

	Key key;
	wxAcceleratorEntry entry;
	if (!shortcut.IsEmpty() && entry.FromString(shortcut)) {
		key.flags = entry.GetFlags();
		key.code = entry.GetKeyCode();
	}
	return key;
}

ibKeyBinder::Key ibKeyBinder::GetEventAsKeyBinding(const wxKeyEvent& event)
{
	// A modifier on its own is half a key. (Not a switch: off the Mac RAW_CONTROL is CONTROL.)
	const int code = event.GetKeyCode();
	if (code == WXK_SHIFT || code == WXK_ALT || code == WXK_CONTROL || code == WXK_RAW_CONTROL
		|| code == WXK_WINDOWS_LEFT || code == WXK_WINDOWS_RIGHT || code == WXK_WINDOWS_MENU)
		return Key();

	Key key;
	key.code = code;
	if (event.ControlDown())
		key.flags |= wxACCEL_CTRL;
	// On a Mac Ctrl is Command and this the Control key; elsewhere the two are one flag.
	if (event.RawControlDown())
		key.flags |= wxACCEL_RAW_CTRL;
	if (event.AltDown())
		key.flags |= wxACCEL_ALT;
	if (event.ShiftDown())
		key.flags |= wxACCEL_SHIFT;
	return key;
}

const ibKeyBinder::Command* ibKeyBinder::GetCommandForId(int id) const
{
	for (const Command& command : m_commands) {
		if (command.id == id)
			return &command;
	}
	return nullptr;
}

ibKeyBinder::Command* ibKeyBinder::GetCommandForId(int id)
{
	for (Command& command : m_commands) {
		if (command.id == id)
			return &command;
	}
	return nullptr;
}
