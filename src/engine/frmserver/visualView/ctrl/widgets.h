#ifndef _COMMON_H_
#define _COMMON_H_

#include "window.h"
#include "backend/propertyManager/property/propertyCommandSource.h"   // ibPropertyCommandSource — assign a COMMAND to the button
#include "frmserver/visualView/layers/commandReceiver.h"             // ibFrontendCommandReceiver — the command door the button IS-A (IS-A ibBackendCommandReceiver too)

/////////////////////////////////////////////////////////////////////////////////////
//                                 COMMON ELEMENTS                                 //
/////////////////////////////////////////////////////////////////////////////////////

// ibValueButton's control clsid — kind-typed identity (mirror g_controlTableBoxCLSID), so a control's TYPE is
// read from its clsid, never via dynamic_cast.
constexpr ibClassId g_controlButtonCLSID = control_to_clsid("CT_BUTN");

class ibValueButton : public ibValueWindow, public ibFrontendCommandReceiver {
	public:

	void SetCaption(const ibString& caption) { return m_propertyTitle->SetValue(caption); }
	ibString GetCaption() const { return m_propertyTitle->GetValueAsTranslateString(); }

	ibValueButton();

	//get title
	virtual ibString GetControlTitle() const { return GetCaption(); }

	// Added in the studio with no command: a fresh form command named after the button, bound — as a field gets an attribute.
	virtual void OnCreated(ibVisualHost* host, bool firstCreated) override;

	// The caption, the picture and the representation as they come out once the bound command has filled
	// in what the button leaves unset; disabled when it modifies data on a view-only form.
	virtual void OnUpdate(ibDataNode& state, ibVisualHost* host) override;
	// …and shown only while its command resolves; greyed on a form only viewed, when the command modifies data.
	virtual bool IsVisible() const override;
	virtual bool IsEnabled() const override;

	// Press — the bound command runs; Command {Id}, one command of its group.
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args) override;

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	//load & save object in control
	virtual bool ReadData(const ibDataNode& node);
	virtual bool WriteData(ibDataNode& node) const;

	/**
	* Property events
	*/
	// Note is offered on a tile alone, the one picture location that draws it.
	virtual void OnPropertyRefresh() override;

private:

	// The press — runs the bound command.
	void OnButtonPressed();
	// …and when the bound command is a GROUP, the press on one of its leaves: `id` is the one the frame wrote on
	// it, its place in the order the frame listed them (WalkGroup). A group runs nothing by itself.
	void OnButtonPressed(size_t id);

	// ⭐ THE GROUP'S SUBMENU, walked ONCE for both ends: the frame (`node` given — the tree as a command bar's group
	// entries, captions and pictures by their ids, a nested group a Group entry, a leaf carrying its Id — its place)
	// and the press (`node` null — only the leaves, in the same order). Two walks would be two orders, and a press
	// would run a neighbour.
	void WalkGroup(const std::vector<ibFrontendCommandReceiver::ibCommandSubItem>& subs,
		std::vector<ibCommandDescription>& leaves, ibDataNode* node) const;

	ibPropertyCategory* m_categoryButton = ibPropertyObject::CreatePropertyCategory(ibT("Button"), _("Button"));
	ibPropertyEnum<ibValueEnumButtonView>* m_propertyView = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumButtonView>>(m_categoryButton, ibT("View"), ibGETTEXT_IN_CONTEXT("button", "View"),
		_("How the button is drawn: a button, or a hyperlink - no face and no frame, its caption underlined. Pressed the same way, and its picture, its representation and its command are the same."),
		ibButtonView::ibButtonView_Button);
	ibPropertyTString* m_propertyTitle = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryButton, ibT("Title"), _("Title"),
		_("The text on the button. Empty: the bound command's own caption. Can be written per language and changed from code while the form is open."), ibT(""));
	ibPropertyEnum<ibValueEnumRepresentation>* m_propertyRepresentation = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumRepresentation>>(m_categoryButton, ibT("Representation"), _("Representation"),
		_("What the button shows: text, picture, or both. Auto: what the bound command prefers (Close is a picture alone, Add a picture with text); picture and text when no command is bound."),
		ibRepresentation::ibRepresentation_Auto);
	ibPropertyPicture* m_propertyPicture = ibPropertyObject::CreateProperty<ibPropertyPicture>(m_categoryButton, ibT("Picture"), _("Picture"),
		_("The button's icon, beside or instead of the text (see Representation)."));
	ibPropertyEnum<ibValueEnumPictureLocation>* m_propertyPictureLocation = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumPictureLocation>>(m_categoryButton, ibT("PictureLocation"), _("Picture location"),
		_("Where the picture stands. Auto: where the button puts it, on the left of the text. Left, Right: on that side of the text. Tile: the picture large over the text and the Note under them, the button filling what its sizer gives it - a big button for a finger; put tiles in a grid sizer for a panel of them."),
		ibPictureLocation::ibPictureLocation_Auto);
	ibPropertyTString* m_propertyNote = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryButton, ibT("Note"), _("Note"),
		_("The line under a tile's title - a price, a count, a state. Shown only when the picture location is Tile. Can be written per language and changed from code while the form is open."), ibT(""));
	ibPropertyBoolean* m_propertyDefault = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryButton, ibT("Default"), _("Default button"),
		_("Whether the button is the form's main one: drawn standing out, in the accent's colours, and pressed by Enter in a one-line field of the form. Of several, Enter presses the first."), false);
	// THE PRESSED STATE OF A TOGGLE — a bar item's rule (ibValueCommandBarItem): the form's code sets it when the command
	// turns a mode on or off; a press runs the command and flips nothing behind the code's back.
	ibPropertyBoolean* m_propertyChecked = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryButton, ibT("Checked"), _("Checked"),
		_("Whether the button is drawn pressed: a command that turns a mode on and off shows that the mode is on. Pressing the button runs its command and does not change this; the form's code sets it when the mode changes. What is set here is how the form opens."), false);
	// A button has NO event — it carries ONLY a bound COMMAND (command-source picker, the command-door twin of a
	// control's data source). A press RUNS the command through ibFrontendCommandReceiver::ExecuteValueByPath. Internal
	// name MUST differ from any category name (wxPropertyGrid keys both in one map); lives in the Button category.
	ibPropertyCommandSource* m_propertyCommand = ibPropertyObject::CreateProperty<ibPropertyCommandSource>(m_categoryButton, ibT("Command"), _("Command"),
		_("The command a press runs: a form command, a standard command of the form or of one of its tables, or a command of the application. A button has no click event of its own - the code goes into the command's handler."));

public:
	// ibFrontendCommandReceiver — the button IS-A command door running its owner form's commands: the walk starts
	// there. WalkCommand (the backend receiver's validate) is inherited from the door — no per-control impl.
	virtual ibValueFrame* GetCommandView() const override;
	// the button's bound command-hop path (empty = none) — the click handler runs it.
	const ibCommandDescription& GetCommandDesc() const { return m_propertyCommand->GetValueAsCommandDesc(); }
	// Bind a command to this button (a command drop / the picker): desc = the hop path, display = its caption.
	void SetCommandDesc(const ibCommandDescription& desc, const ibString& display) { m_propertyCommand->SetValue(desc, display); }
};

#endif
