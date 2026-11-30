#ifndef __SETTINGS_STYLE_H__
#define __SETTINGS_STYLE_H__

// ---------------------------------------------------------------------------
// How a settings surface LOOKS — shared by both worlds under this folder.
//
// A verb wears one picture wherever it appears, and a settings grid reads as a
// grid. Spelled once here rather than per window: the two roads to the same
// command (a toolbar and a context menu) drifted the moment each spelled its own
// art, and the tables took the dialog's flat grey until a rule said otherwise.
// ---------------------------------------------------------------------------

#include <initializer_list>
#include <vector>

#include <wx/accel.h>
#include <wx/artprov.h>
#include "deskgui/univ/menu.h"
#include <wx/window.h>
#include <wx/withimages.h>

#include "deskgui/artProvider.h"   // the tabs' pictures (client wxART_FRONTEND)
#include "deskgui/univ/aui/auibar.h"   // ibBindToolKeys — a key presses the tool
#include "deskgui/univ/dataview/dataview.h"
#include "deskgui/univ/theme.h"          // a grid's colours: the theme's, in the look in force
#include "deskgui/univ/colourScheme.h"   // wxTHEME_COLOUR

// ONE PICTURE PER VERB. Art ids, not files: they follow the platform's theme, as
// the rest of the shell does.
inline wxBitmapBundle ibSettingsArt(const wxString& artId, const wxWindow* owner)
{
	return wxArtProvider::GetBitmapBundle(artId, wxASCII_STR(wxART_MENU),
		owner != nullptr ? owner->FromDIP(wxSize(16, 16)) : wxSize(16, 16));
}

// Append a command that LOOKS the same wherever it appears.
inline wxMenuItem* ibAppendCmd(ibMenu& menu, int id, const wxString& label,
	const wxString& artId, const wxWindow* owner)
{
	wxMenuItem* item = menu.Append(id, label);
	if (item != nullptr)
		item->SetBitmap(ibSettingsArt(artId, owner));
	return item;
}

// A LIST'S KEYS ARE ITS TOOLBAR'S: the key pressed in the list presses the tool its entry names, as a click does (the
// browser's lineTools). The list's own window takes them, as the form's table takes its own (ibValueModelTableBox::
// OnKeyDown), so a cell being edited keeps its keys - Del there deletes text. A greyed bar (view only) or tool takes none.
inline void ibBindToolKeys(wxWindow* window, ibAuiToolBar* toolbar, std::initializer_list<wxAcceleratorEntry> keys)
{
	window->Bind(wxEVT_KEY_DOWN, [toolbar, entries = std::vector<wxAcceleratorEntry>(keys)](wxKeyEvent& event) {
		for (const wxAcceleratorEntry& entry : entries) {
			if (!entry.MatchesEvent(event) || !toolbar->IsEnabled() || !toolbar->GetToolEnabled(entry.GetCommand()))
				continue;
			wxCommandEvent click(wxEVT_TOOL, entry.GetCommand());
			click.SetEventObject(toolbar);
			toolbar->GetEventHandler()->ProcessEvent(click);
			return;
		}
		event.Skip();
	});
}

// A TAB WEARS ITS PICTURE, the same tab the same one in both worlds. Every settings notebook is handed
// the whole set; a page names its picture by what the page IS, so a page taken off and put back (the
// grouping, the reader's parameters) finds it again without counting.
enum class ibSettingsTab { Query, Fields, Resources, Parameters, Output, Grouping, SelectedFields, Filter, Sort,
	OtherSettings, ConditionalAppearance };

inline void ibStyleSettingsTabs(wxWithImages* tabs)
{
	static const wxString s_art[] = { wxART_QUERY_CONSTRUCTOR, wxART_TABLE, wxART_TOTALS, wxART_PARAMETERS,
		wxART_OUTPUT, wxART_GROUPING, wxART_SELECTED_FIELDS, wxART_FILTER, wxART_SORT,
		wxART_ADVANCED, wxART_FORMAT_CONSTRUCTOR };   // in ibSettingsTab's order
	wxWithImages::Images images;
	for (const wxString& id : s_art)   // a bundle's size is at normal DPI — no FromDIP
		images.push_back(wxArtProvider::GetBitmapBundle(id, wxART_FRONTEND, wxSize(16, 16)));
	tabs->SetImages(images);
}

inline int ibSettingsTabArt(ibSettingsTab tab)
{
	return static_cast<int>(tab);
}

// THE TABLES READ AS TABLES. They used to take the dialog's own grey background,
// which made the grid and the panel one flat surface — the rows had no field of
// their own to sit on. The theme's content colour (in the look in force) plus a
// faint alternating row makes the data area obvious without drawing a single
// border — the striping the table's own (ibDataViewMainWindow::OnPaint: a tint of
// the background, darker in the light, lighter in the dark).
inline void ibStyleSettingsGrid(ibDataViewCtrl* view)
{
	if (view == nullptr)
		return;
	view->SetBackgroundColour(wxTHEME_COLOUR(WINDOW));
	view->SetForegroundColour(wxTHEME_COLOUR(CONTROL_TEXT));
}

// A virtual-list row id is 1-based — the cursor follows what was just added.
inline void ibSelectLastSettingsRow(ibDataViewCtrl* view, size_t count)
{
	if (view == nullptr || count == 0)
		return;
	view->Select(ibDataViewItem(reinterpret_cast<void*>(count)));
	view->EnsureVisible(ibDataViewItem(reinterpret_cast<void*>(count)));
}

#endif // __SETTINGS_STYLE_H__
