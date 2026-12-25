////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : a button of a view
////////////////////////////////////////////////////////////////////////////

#include "widgets.h"

#include "frmclient/mainFrame/settings/keybinder.h"   // ibKeyBinder::GetTextAsKeyBinding — its Shortcut, as a key
#include "frmclient/visualView/commandBar.h"   // ibViewCommandBar::AppendEntries — a group's menu, as a bar's
#include "frmclient/win/picture.h"
#include "deskgui/univ/ctrl/button.h"
#include "deskgui/univ/menu.h"

namespace {

// A tile's picture, in DIP: twice the 16 of a button's - the engine's masters have four times to give. Handed to wx at
// this size and at twice it, as a bundle: wx draws the one the window's DPI asks for, scaled no further.
constexpr int kTilePicture = 32;

} // namespace

void ibValueButton::Create(wxWindow* parent, const ibProtocolNode& /*node*/)
{
	m_button = new ibButton(parent, wxID_ANY);
	m_button->Bind(wxEVT_BUTTON, &ibValueButton::OnButtonPressed, this);
}

void ibValueButton::Update(const ibProtocolNode& node)
{
	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);

	// The server has resolved what is shown — the button's own caption and picture, or its command's — and which of
	// the two; the caption names the button even when only the picture is shown.
	const wxString caption = state.GetString(ibProtocol::ibForm::ibState::Caption);
	const ibProtocol::ibForm::ibState::ibRepresentation representation = static_cast<ibProtocol::ibForm::ibState::ibRepresentation>(
		state.GetInt(ibProtocol::ibForm::ibState::Representation, static_cast<long long>(ibProtocol::ibForm::ibState::ibRepresentation::PictureAndText)));

	// Where the picture stands is the button's own, as it was saved: beside the caption, on the left unless the right is
	// asked for, or a tile - the picture large on top, the caption, the note - filling what its item gives it. The
	// bitmap's place is given WITH the bitmap: SetBitmap puts it on the left unless told otherwise.
	const ibProtocol::ibForm::ibProperty::ibPictureLocation location = static_cast<ibProtocol::ibForm::ibProperty::ibPictureLocation>(
		node.GetInt(ibProtocol::ibForm::ibProperty::PictureLocation, static_cast<long long>(ibProtocol::ibForm::ibProperty::ibPictureLocation::Auto)));
	const bool tile = location == ibProtocol::ibForm::ibProperty::ibPictureLocation::Tile;
	const wxDirection side = tile ? wxTOP : location == ibProtocol::ibForm::ibProperty::ibPictureLocation::Right ? wxRIGHT : wxLEFT;
	m_button->SetNote(tile ? wxString(state.GetString(ibProtocol::ibForm::ibState::Note)) : wxString());
	// …and how it is drawn: a hyperlink is the same button with no face and no frame.
	m_button->SetHyperlink(node.GetInt(ibProtocol::ibForm::ibProperty::View, static_cast<long long>(ibProtocol::ibForm::ibProperty::ibButtonView::Button))
		== static_cast<long long>(ibProtocol::ibForm::ibProperty::ibButtonView::Hyperlink));

	m_button->SetLabel(representation == ibProtocol::ibForm::ibState::ibRepresentation::Picture ? wxString() : caption);
	if (representation == ibProtocol::ibForm::ibState::ibRepresentation::Text)
		m_button->SetBitmap(wxNullBitmap, side);
	else if (tile) {
		const wxBitmap normal = ibProtocolPicture(state, ibProtocol::ibForm::ibState::Picture, kTilePicture);
		const wxBitmap twice = ibProtocolPicture(state, ibProtocol::ibForm::ibState::Picture, 2 * kTilePicture);
		m_button->SetBitmap(normal.IsOk() ? wxBitmapBundle::FromBitmaps(normal, twice) : wxBitmapBundle(), side);
	}
	else
		m_button->SetBitmap(ibProtocolPicture(state, ibProtocol::ibForm::ibState::Picture), side);

	const ibProtocolNode members = state.FindChild(ibProtocol::ibForm::ibButton::Members);
	m_members = members.IsNode() ? members.Clone() : ibProtocolNode();
	m_shortcut = state.GetString(ibProtocol::ibForm::ibButton::Shortcut);

	// The main one in the accent's colours, a mode that is on drawn pressed — as the bar draws such an entry.
	m_button->SetPrimary(state.GetBool(ibProtocol::ibForm::ibButton::Default));
	m_button->SetChecked(state.GetBool(ibProtocol::ibForm::ibButton::Checked));

	// Shown and enabled as State says — hidden with no live command, greyed on a view-only form for one that modifies.
	UpdateWindow(m_button, node);
}

wxWindow* ibValueButton::GetWindow() const
{
	return m_button;
}

bool ibValueButton::PressShortcut(const wxString& shortcut)
{
	return !m_shortcut.empty() && ibKeyBinder::GetTextAsKeyBinding(m_shortcut) == ibKeyBinder::GetTextAsKeyBinding(shortcut)
		&& Press();
}

bool ibValueButton::PressDefault()
{
	return m_button != nullptr && m_button->IsDefault() && Press();
}

bool ibValueButton::Press()
{
	// Not a greyed one's: its command is not to be run now (a view-only form's, one that modifies); not a hidden one's:
	// it does not stand in the form.
	if (!m_button->IsShown() || !m_button->IsEnabled())
		return false;

	// …pressed as a click presses it — the field being typed into commits first, as the click's focus would make it, and
	// the focus goes back where the person is; a group's menu drops under the button.
	wxWindow* const focus = wxWindow::FindFocus();
	m_button->SetFocus();
	if (focus != nullptr && focus != m_button)
		focus->SetFocus();
	wxCommandEvent press(wxEVT_BUTTON, m_button->GetId());
	press.SetEventObject(m_button);
	OnButtonPressed(press);
	return true;
}

//*******************************************************************
//*                             Events                              *
//*******************************************************************

void ibValueButton::OnButtonPressed(wxCommandEvent& WXUNUSED(event))
{
	// A plain command is run by the press.
	if (m_members.Children().empty()) {
		Send(ibProtocol::ibEvent::ibKind::Press);
		return;
	}

	// A GROUP is picked from as a bar's group is — its entries, groups nesting as submenus; the command picked is sent by
	// the id the server wrote on it.
	ibMenu menu;
	std::vector<long long> ids;
	ibViewCommandBar::AppendEntries(menu, m_members.Children(), wxString(), ids);
	const int chosen = m_button->GetPopupMenuSelectionFromUser(menu, wxPoint(0, m_button->GetSize().GetHeight()));
	if (chosen == wxID_NONE)
		return;
	const std::size_t place = static_cast<std::size_t>(chosen - ibViewCommandBar::kFirstEntryId);
	if (place >= ids.size())
		return;

	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Id, ids[place]);
	Send(ibProtocol::ibEvent::ibKind::Command, args);
}

CONTROL_REGISTER(ibValueButton, ibProtocol::ibForm::ibType::Button)
