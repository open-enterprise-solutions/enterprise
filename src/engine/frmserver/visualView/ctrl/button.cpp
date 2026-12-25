#include "widgets.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode (control -> node)
#include "frmserver/visualView/ctrl/form.h"           // ibValueForm — GetOwnerForm (the command-door gate)
#include "frmserver/visualView/ctrl/formCommand.h"    // ibFormCommandValue — the command a button added with none gets
#include "frmserver/visualView/layers/commandBar.h"   // GatherFormCommands — the icon/caption source the navigator uses
#include "backend/backend_picture.h"                  // ibBackendPicture::SendPicture — the picture, by its id


//****************************************************************************
//*                              Button                                      *
//****************************************************************************

ibValueButton::ibValueButton() : ibValueWindow()
{
}

// Whose commands the door runs — a button is pressed on the form it lives on: its command path hops from that form,
// and a typed command runs on the form's record.
ibValueFrame* ibValueButton::GetCommandView() const
{
	return GetOwnerForm();
}

void ibValueButton::OnCreated(ibVisualHost* host, bool firstCreated)
{
	// firstCreated is set ONLY by the studio's add, never on a form open. A button has no click event of its own — the
	// code goes into its command — so a button ADDED with no command gets a fresh form command named after it and is
	// bound to it, as a field added with no source gets a fresh attribute (AutoBindNewSource). A command dropped on the
	// form or brought by a paste is bound before this and stays.
	ibValueForm* const ownerForm = GetOwnerForm();
	if (!firstCreated || ownerForm == nullptr || GetCommandDesc().IsOk())
		return;
	const ibFormCommandValue* const command = ownerForm->AddFormCommand(ownerForm->MakeUniqueFormCommandName(GetControlName()));
	SetCommandDesc(ibCommandDescription(command->GetId()), command->GetFullName());   // as a dropped form command binds
}

bool ibValueButton::IsVisible() const
{
	// A button carries ONLY a command — with none bound, OR the bound command DELETED (its path no longer resolves
	// through the door), it has nothing to do, so it is NOT shown. The orphaned control still lives in the object
	// tree (select it there to rebind or remove); mirrors an unbound command bar item. The button ASKS the door and
	// hides itself on a dead path — same rule whether the binding is empty or points at a gone command.
	if (!ibValueWindow::IsVisible())
		return false;
	const ibCommandDescription& cmdDesc = GetCommandDesc();
	ibString caption;
	ibPictureDescription picture;
	return cmdDesc.IsOk() && GetOwnerForm() != nullptr && ResolveCommand(cmdDesc, caption, picture);
}

bool ibValueButton::IsEnabled() const
{
	if (!ibValueWindow::IsEnabled())
		return false;
	// A command button OBEYS the command's "modifies data" flag: a view-only form greys a data-changing command
	// (controls aren't disabled in view-only, but command projections are — the same rule as the command bar).
	const ibValueForm* const ownerForm = GetOwnerForm();
	const ibCommandDescription& cmdDesc = GetCommandDesc();
	if (ownerForm == nullptr || !ownerForm->IsViewOnly() || !cmdDesc.IsOk())
		return true;
	ibString caption;
	ibPictureDescription picture;
	bool modifies = false;
	return !ResolveCommand(cmdDesc, caption, picture, &modifies) || !modifies;
}

void ibValueButton::OnUpdate(ibDataNode& state, ibVisualHost* host)
{
	ibValueWindow::OnUpdate(state, host);

	// The button's OWN Title / Picture win; where it sets nothing, the bound command provides the DEFAULT look —
	// pulled straight FROM the command through the command door (ResolveValueByPath), not gathered. So a plain
	// button shows its own text; a command button left blank shows the command's caption + icon.
	ibString title = m_propertyTitle->GetValueAsTranslateString();
	ibPictureDescription picture = m_propertyPicture->GetValueAsPictureDesc();
	const ibCommandDescription& cmdDesc = GetCommandDesc();
	ibValueForm* const ownerForm = GetOwnerForm();
	bool cmdResolved = false;   // the bound command still resolves through the door — a button with no LIVE command hides
	bool cmdPicAndText = true;  // the bound command's DEFAULT display (a standard action like Close is picture-only)
	ibString cmdShortcut;       // …and its key: the button has none of its own
	if (cmdDesc.IsOk() && ownerForm != nullptr) {
		ibString cmdCaption; ibPictureDescription cmdPicture;
		// THE one resolve (ResolveCommand on the door): walk + reliable gather fallback -> existence + caption + picture
		// + modifies + default display + key, decided in ONE place so the button, the command bar and the inspector cell
		// can't drift.
		cmdResolved = ResolveCommand(cmdDesc, cmdCaption, cmdPicture, nullptr, nullptr, &cmdPicAndText, &cmdShortcut);
		// The button's OWN Title / Picture win only when actually SET — test the PROPERTY (IsEmptyProperty), not the
		// resolved value: an unset backend-picture still yields an IsOk() bitmap, which used to mask the command icon.
		if (m_propertyTitle->IsEmptyProperty())   title = cmdCaption;
		if (m_propertyPicture->IsEmptyProperty()) picture = cmdPicture;
	}
	// The button's OWN Representation wins; left on Auto it takes the bound COMMAND's default (picture-only for
	// Close / Update, picture+text for Add / Post), and picture+text when nothing is bound. One resolved rep.
	ibRepresentation rep = m_propertyRepresentation->GetValueAsEnum();
	if (rep == ibRepresentation::ibRepresentation_Auto)
		rep = (cmdResolved && !cmdPicAndText) ? ibRepresentation::ibRepresentation_Picture
		                                      : ibRepresentation::ibRepresentation_PictureAndText;

	// The caption is always written — it names the button even when only the picture is shown; the
	// representation says which of the two are shown. The picture travels by its id, and only when it is shown at all.
	state.SetValue(ibProtocol::ibForm::ibState::Caption, title);
	state.SetValue(ibProtocol::ibForm::ibState::Representation, static_cast<std::int32_t>(rep));
	if (rep != ibRepresentation::ibRepresentation_Text && !picture.IsEmptyPicture())
		state.SetValue(ibProtocol::ibForm::ibState::Picture, ibBackendPicture::SendPicture(picture, GetMetaData()));
	// A tile's note goes with it; no other picture location shows one, so no other carries it.
	if (m_propertyPictureLocation->GetValueAsEnum() == ibPictureLocation::ibPictureLocation_Tile)
		state.SetValue(ibProtocol::ibForm::ibState::Note, m_propertyNote->GetValueAsTranslateString());
	// The command's key — pressed anywhere in the form, the button is pressed.
	if (!cmdShortcut.IsEmpty())
		state.SetValue(ibProtocol::ibForm::ibButton::Shortcut, cmdShortcut);

	// …and what the button is among the form's: its main one, a mode shown on.
	state.SetValue(ibProtocol::ibForm::ibButton::Default, m_propertyDefault->GetValueAsBoolean());
	state.SetValue(ibProtocol::ibForm::ibButton::Checked, m_propertyChecked->GetValueAsBoolean());

	// A GROUP command opens its sub-commands (groups nest) — the client draws the submenu from these, entries as a command
	// bar's group has (ibCommandBar), and one picked comes back as a bar's does: Command {Id}.
	std::vector<ibFrontendCommandReceiver::ibCommandSubItem> subs;
	if (cmdResolved && ResolveSubCommands(cmdDesc, subs)) {
		std::vector<ibCommandDescription> leaves;
		WalkGroup(subs, leaves, &state.Child(ibProtocol::ibForm::ibButton::Members));
	}
}

void ibValueButton::WalkGroup(const std::vector<ibFrontendCommandReceiver::ibCommandSubItem>& subs,
	std::vector<ibCommandDescription>& leaves, ibDataNode* node) const
{
	for (const ibFrontendCommandReceiver::ibCommandSubItem& sub : subs) {
		ibDataNode* member = node != nullptr ? &node->AddChild(0, 0) : nullptr;
		if (member != nullptr) {
			member->SetValue(ibProtocol::ibForm::ibCommandBar::Caption, sub.caption);
			if (!sub.picture.IsEmptyPicture())
				member->SetValue(ibProtocol::ibForm::ibCommandBar::Picture, ibBackendPicture::SendPicture(sub.picture, GetMetaData()));
		}
		std::vector<ibFrontendCommandReceiver::ibCommandSubItem> nested;
		if (ResolveSubCommands(sub.desc, nested)) {   // a GROUP -> its own submenu
			if (member != nullptr)
				member->SetValue(ibProtocol::ibForm::ibCommandBar::Kind, static_cast<std::int32_t>(ibProtocol::ibForm::ibCommandBar::ibKind::Group));
			WalkGroup(nested, leaves, member);
			continue;
		}
		if (member != nullptr)                        // a LEAF -> the id the press names: its place among the leaves
			member->SetValue(ibProtocol::ibForm::ibCommandBar::Id, static_cast<std::int32_t>(leaves.size()));
		leaves.push_back(sub.desc);
	}
}

//*******************************************************************
//*                           Data									*
//*******************************************************************

bool ibValueButton::ReadData(const ibDataNode& node)
{
	m_propertyView->SetNodeValue(node.GetProperty(m_propertyView->GetName()));
	m_propertyTitle->SetNodeValue(node.GetProperty(m_propertyTitle->GetName()));
	m_propertyRepresentation->SetNodeValue(node.GetProperty(m_propertyRepresentation->GetName()));
	m_propertyPicture->SetNodeValue(node.GetProperty(m_propertyPicture->GetName()));
	m_propertyPictureLocation->SetNodeValue(node.GetProperty(m_propertyPictureLocation->GetName()));
	m_propertyNote->SetNodeValue(node.GetProperty(m_propertyNote->GetName()));
	m_propertyDefault->SetNodeValue(node.GetProperty(m_propertyDefault->GetName()));
	m_propertyChecked->SetNodeValue(node.GetProperty(m_propertyChecked->GetName()));
	m_propertyCommand->SetNodeValue(node.GetProperty(m_propertyCommand->GetName()));   // the button's ONLY binding (hop path)

	return ibValueWindow::ReadData(node);
}

bool ibValueButton::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyView->GetName(), m_propertyView->GetNodeValue());
	node.SetProperty(m_propertyTitle->GetName(), m_propertyTitle->GetNodeValue());
	node.SetProperty(m_propertyRepresentation->GetName(), m_propertyRepresentation->GetNodeValue());
	node.SetProperty(m_propertyPicture->GetName(), m_propertyPicture->GetNodeValue());
	node.SetProperty(m_propertyPictureLocation->GetName(), m_propertyPictureLocation->GetNodeValue());
	node.SetProperty(m_propertyNote->GetName(), m_propertyNote->GetNodeValue());
	node.SetProperty(m_propertyDefault->GetName(), m_propertyDefault->GetNodeValue());
	node.SetProperty(m_propertyChecked->GetName(), m_propertyChecked->GetNodeValue());
	node.SetProperty(m_propertyCommand->GetName(), m_propertyCommand->GetNodeValue());   // the button's ONLY binding (hop path)

	return ibValueWindow::WriteData(node);
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

CONTROL_TYPE_REGISTER(ibValueButton, "Button", "Widget", control_to_clsid("CT_BUTN"));
