// The keys a person gave the menu's commands, kept in their profile (frmclient/mainFrame/settings/keybinder.h). Only
// what they changed is written; a command the profile names that the bar has not now - a view's, its tab not the active
// one - keeps its keys through a save made meanwhile (Settings → OK on another tab), and has them again when its menu is
// back. While it is on the bar, the bar's command answers for it.

#include <gtest/gtest.h>
#include <wx/event.h>    // wxKeyEvent - a press, as the window hands it
#include <wx/string.h>   // wxT, wxString - the binder's names and keys

#include <vector>

#include "core/codePage.h"                                // ibCodePage — the profile written as SaveOptions writes it
#include "frmclient/mainFrame/settings/keybinder.h"
#include "frmclient/mainFrame/settings/settingsxml.h"     // FindChildNode, ibXmlDocument, ibXmlWriter

namespace {

constexpr int kSave = 5003;        // the window's own (File → Save)
constexpr int kTestForm = 15001;   // a view's: the form editor's Form → Test form

ibKeyBinder::Key KeyOf(const wxString& text)
{
	return ibKeyBinder::GetTextAsKeyBinding(text);
}

// A command of the bar with the key its code gives it.
ibKeyBinder::Command CommandOf(int id, const wxString& key)
{
	ibKeyBinder::Command command;
	command.id = id;
	command.keys = { KeyOf(key) };
	command.defaultKeys = command.keys;
	return command;
}

// The profile as SaveOptions writes it, read back as LoadOptions reads it.
class Profile {
public:
	explicit Profile(const ibKeyBinder& binder)
	{
		ibXmlWriter writer(ibT("options.xml"), ibCodePage::Of(ibCodePage::kUtf8));
		writer.WriteStartElement(wxT("options"), ibString());
		binder.Save(writer, wxT("shortcuts"));
		writer.WriteEndElement();
		writer.Finish();
		m_document.Load(writer.Take());
	}

	// What Load is handed: the "shortcuts" element.
	const ibXmlNode* Shortcuts() const { return FindChildNode(m_document.GetRoot(), wxT("shortcuts")); }

	// The profile has an entry for the command.
	bool Names(int id) const
	{
		for (const ibXmlNode* node = Shortcuts()->GetChildren(); node != nullptr; node = node->GetNext()) {
			const ibXmlNode* const field = node->GetName() == wxT("command") ? FindChildNode(node, wxT("id")) : nullptr;
			long named = 0;
			if (field != nullptr && field->GetNodeContent().ToLong(&named) && named == id)
				return true;
		}
		return false;
	}

private:
	ibXmlDocument m_document;
};

// The person moved Test form to the keys while the form editor's tab was active.
Profile MovedWhileItsTabWasActive(const std::vector<ibKeyBinder::Key>& keys)
{
	ibKeyBinder binder;
	binder.AddCommand(CommandOf(kSave, wxT("Ctrl+S")));
	ibKeyBinder::Command moved = CommandOf(kTestForm, wxT("Ctrl+R"));
	moved.keys = keys;
	binder.AddCommand(moved);
	return Profile(binder);
}

// The bar of another tab: Save, no Test form.
ibKeyBinder BarWithoutTheView()
{
	ibKeyBinder binder;
	binder.AddCommand(CommandOf(kSave, wxT("Ctrl+S")));
	return binder;
}

// The form editor's tab active again: the profile over its bar's defaults, as UpdateHotKeys puts them.
std::vector<ibKeyBinder::Key> TestFormKeysWhenItsTabIsBack(const Profile& profile)
{
	ibKeyBinder binder;
	binder.AddCommand(CommandOf(kSave, wxT("Ctrl+S")));
	binder.AddCommand(CommandOf(kTestForm, wxT("Ctrl+R")));
	binder.Load(profile.Shortcuts());
	const ibKeyBinder& loaded = binder;   // asked as the welcome window asks: the lookup outside the binder is the const one
	return loaded.GetCommandForId(kTestForm)->keys;
}

} // namespace

TEST(KeyBinder, Save_CommandNotOnTheBar_IsWrittenBackAsRead)
{
	const Profile first = MovedWhileItsTabWasActive({ KeyOf(wxT("Ctrl+T")) });

	ibKeyBinder other = BarWithoutTheView();
	other.Load(first.Shortcuts());
	const Profile second(other);

	EXPECT_TRUE(second.Names(kTestForm));
	EXPECT_TRUE(TestFormKeysWhenItsTabIsBack(second) == std::vector<ibKeyBinder::Key>{ KeyOf(wxT("Ctrl+T")) });
}

TEST(KeyBinder, Save_KeysRemovedFromACommandNotOnTheBar_StayRemoved)
{
	const Profile first = MovedWhileItsTabWasActive({});

	ibKeyBinder other = BarWithoutTheView();
	other.Load(first.Shortcuts());
	const Profile second(other);

	EXPECT_TRUE(second.Names(kTestForm));
	EXPECT_TRUE(TestFormKeysWhenItsTabIsBack(second).empty());
}

// Settings → OK puts the chosen keys onto the bar's commands anew (ClearCommands, AddCommand).
TEST(KeyBinder, ClearCommands_KeepsTheProfilesCommandsNotOnTheBar)
{
	const Profile first = MovedWhileItsTabWasActive({ KeyOf(wxT("Ctrl+T")) });

	ibKeyBinder other = BarWithoutTheView();
	other.Load(first.Shortcuts());
	other.ClearCommands();
	other.AddCommand(CommandOf(kSave, wxT("Ctrl+S")));
	const Profile second(other);

	EXPECT_TRUE(TestFormKeysWhenItsTabIsBack(second) == std::vector<ibKeyBinder::Key>{ KeyOf(wxT("Ctrl+T")) });
}

TEST(KeyBinder, Save_CommandBackOnTheBar_AnswersForItself)
{
	const Profile first = MovedWhileItsTabWasActive({ KeyOf(wxT("Ctrl+T")) });

	ibKeyBinder other = BarWithoutTheView();
	other.Load(first.Shortcuts());
	other.AddCommand(CommandOf(kTestForm, wxT("Ctrl+R")));   // its default, unchanged on the bar
	const Profile second(other);

	EXPECT_FALSE(second.Names(kTestForm));
}

TEST(KeyBinder, Save_DefaultKeys_AreNotWritten)
{
	ibKeyBinder binder = BarWithoutTheView();
	binder.AddCommand(CommandOf(kTestForm, wxT("Ctrl+R")));
	const Profile profile(binder);

	EXPECT_FALSE(profile.Names(kSave));
	EXPECT_FALSE(profile.Names(kTestForm));
}

namespace {

// A press as the window hands it: the key and the modifiers held.
wxKeyEvent PressOf(int code, bool ctrl = false, bool shift = false, bool alt = false)
{
	wxKeyEvent event(wxEVT_KEY_DOWN);
	event.m_keyCode = code;
	event.SetControlDown(ctrl);
	event.SetShiftDown(shift);
	event.SetAltDown(alt);
	return event;
}

wxString TakenFrom(const wxKeyEvent& event)
{
	return ibKeyBinder::GetKeyBindingAsText(ibKeyBinder::GetEventAsKeyBinding(event));
}

} // namespace

// A key taken by a press - the options' page, the inspector's key cell - is written as the menu writes it, so a menu, a
// command's Shortcut and the browser read it back.
TEST(KeyBinder, GetEventAsKeyBinding_IsWrittenAsTheMenuWritesIt)
{
	EXPECT_EQ(TakenFrom(PressOf('R', true, true)), wxT("Ctrl+Shift+R"));
	EXPECT_EQ(TakenFrom(PressOf(WXK_F5)), wxT("F5"));
	EXPECT_EQ(TakenFrom(PressOf(WXK_DELETE)), wxT("Delete"));
	EXPECT_EQ(TakenFrom(PressOf(WXK_BACK, false, false, true)), wxT("Alt+Backspace"));   // wx reads "Back", writes this
}

// A modifier on its own is half a key: nothing is taken until the rest comes.
TEST(KeyBinder, GetEventAsKeyBinding_AModifierAlone_IsNoKey)
{
	EXPECT_EQ(ibKeyBinder::GetEventAsKeyBinding(PressOf(WXK_CONTROL, true)).code, 0);
	EXPECT_EQ(ibKeyBinder::GetEventAsKeyBinding(PressOf(WXK_SHIFT, false, true)).code, 0);
	EXPECT_EQ(ibKeyBinder::GetEventAsKeyBinding(PressOf(WXK_ALT, false, false, true)).code, 0);
}
