#ifndef __FORM_COMMAND_H__
#define __FORM_COMMAND_H__

// -----------------------------------------------------------------------
// ibFormCommandValue — a FORM-LOCAL command (an event), managed exactly like a form attribute.
//
// A form command is NOT a metaobject and never touches the metadata tree. It is the "button pressed" event moved
// off the button onto a named command the button DELEGATES to: its Action is a REAL event property (ibEventControl,
// exactly like a control's OnChange) whose value names a FORM-RUNTIME handler a projection runs by name
// (ibFrontendCommandReceiver → CallAsEvent). The inspector renders it with the standard event editor — the button opens /
// generates the handler procedure in the form module and jumps to it, and edits route through ModifyEvent, just as a
// control (and the non-control layer object) do.
//
// It IS an ibValueLayerObject: the same non-control property object that hangs off an owner FRAME and borrows its
// metadata + studio routing (GetMetaData / OnPropertyChanged / OnEventChanged, all shared through GetOwnerFrame()).
// The form command reuses that machinery wholesale instead of re-deriving it — it only adds its own properties (Name
// / Caption / Picture), its Action event, and its form-unique id.
//
// This is ONE of three "tables" the command navigator/picker splices together: form commands (this, managed) vs
// standard actions vs global application commands (both id-hops, read-only). Their natures stay separate.
// -----------------------------------------------------------------------

#include "frmserver/visualView/layerObject.h"                     // ibValueLayerObject — the shared base
#include "backend/propertyManager/property/eventControl.h"       // ibEventControl — the Action event

class ibDataNode;
class FRMSERVER_API ibValueForm;

// Form-command ids are allocated from this HIGH base so a form-command hop id never collides with a standard action
// id (~100+) or a metaobject / source metaId — the uniform command walk probes an untyped hop id against the form's
// own commands, and a distinct id space keeps that probe unambiguous (see ibValueForm::NextFormCommandId).
constexpr ibMetaId kFormCommandIdBase = 0x40000000;

class FRMSERVER_API ibFormCommandValue : public ibValueLayerObject {

	friend class ibValueForm;

public:

	explicit ibFormCommandValue(ibValueForm* ownerForm = nullptr);
	ibFormCommandValue(const ibFormCommandValue&) = delete;
	ibFormCommandValue& operator=(const ibFormCommandValue&) = delete;

	// --- ibValueLayerObject ---
	virtual ibValueFrame* GetOwnerFrame() const override;   // → the owner form (metadata + studio routing)
	virtual bool IsLayerContainer() const override { return false; }   // a leaf — no children
	virtual ibString GetName() const override { return m_propertyName->GetValueAsString(); }

	// --- value identity ---
	virtual ibString GetClassName() const override { return ibValue::GetClassName(); }   // registered value type
	virtual ibString GetObjectTypeName() const override { return GetName(); }
	virtual bool IsEditable() const override;   // → owner form (a view-only form's commands aren't editable)
	// Reject an empty or a duplicate Name — unique among the OWNER FORM's commands (the command-side twin of a bar item's
	// Name guard). The inspector and a script write m_propertyName through the gate, so the check lives here.
	virtual bool OnPropertyChanging(ibProperty* property, const ibVariant& newValue) override;
	// Its name changed — the form's names are stale (ThisForm.Commands.<name>).
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) override;

	// The command's own look / behaviour (a projection reads these; its own Title/Picture win on top). The Action
	// is the event whose VALUE names the form-runtime handler the command runs:
	// The fully qualified name, the SAME scheme metaobject commands use (see ibValueMetaObject::GetFullName) — a
	// form command is rooted at the form: "Form.<name>". One naming rule for menu, sections and form.
	ibString GetFullName()  const { return ibT("Form.") + GetName(); }
	ibString GetCaption()   const { return m_propertyCaption->IsEmptyProperty() ? GetName() : m_propertyCaption->GetValueAsTranslateString(); }
	ibString GetProcedure() const { return m_eventCommand->GetValue().GetString(); }
	// The Action as the EVENT object (not just its name), so the fire path dispatches through
	// GetDispatcher() -> named handler OR lambda, exactly like a control event. GetProcedure stays
	// for the string view (serialize / inspector).
	ibEvent* GetActionEvent() const { return m_eventCommand; }
	ibPictureDescription GetPictureDesc() const { return m_propertyPicture->GetValueAsPictureDesc(); }
	bool     IsEmptyPicture()   const { return m_propertyPicture->IsEmptyProperty(); }
	// Its key, as a menu writes it — pressed anywhere in the form, it runs the command where it stands (a bar, a button);
	// empty: none.
	ibString GetShortcut()      const { return m_propertyShortcut->GetValueAsString(); }
	// Whether it changes data — greyed then where the form is only viewed, as a metaobject's command is.
	bool     GetModifiesData()  const { return m_propertyModifiesData->GetValueAsBoolean(); }
	ibFormId GetId() const { return m_commandId; }

	void SetCommandName(const ibString& name) { m_propertyName->SetValue(name); }
	void SetProcedure(const ibString& proc)   { m_eventCommand->SetValue(proc); }
	void SetCommandId(const ibFormId& id)     { m_commandId = id; }

	// Serialize the properties + the Action event (base ibPropertyObject::WriteProperty covers only ATTACHED
	// objects — each own property/event is written by hand, exactly as a control / attribute does) PLUS the
	// form-unique id (not a property — kept on the entry).
	virtual bool ReadProperty(const ibDataNode& node) override;
	virtual bool WriteProperty(ibDataNode& node) const override;

private:

	ibValueForm* m_ownerForm;
	ibFormId     m_commandId;

	ibPropertyCategory* m_categoryCommon = ibPropertyObject::CreatePropertyCategory(ibT("Common"), _("General"));
	ibPropertyUString* m_propertyName = ibPropertyObject::CreateProperty<ibPropertyUString>(m_categoryCommon, ibT("Name"), _("Name"), _("The command's name: how buttons and command bars on the form refer to it. Unique among the form's commands."), ibT(""));
	ibPropertyTString* m_propertyCaption = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryCommon, ibT("Caption"), _("Caption"), _("The command's caption: the text of a button or menu item that runs it. Empty: made from the name. Can be written per language."), ibT(""));
	ibPropertyPicture* m_propertyPicture = ibPropertyObject::CreateProperty<ibPropertyPicture>(m_categoryCommon, ibT("Picture"), _("Picture"),
		_("The command's icon on buttons and command bars that show pictures."));
	ibPropertyShortcut* m_propertyShortcut = ibPropertyObject::CreateProperty<ibPropertyShortcut>(m_categoryCommon, ibT("Shortcut"), _("Shortcut"), _("The key that runs the command: pressed anywhere in the form, it runs the command as its button or command bar item would. It goes over a standard command's key. Set it by pressing the key in the cell; the cross clears it. Empty: none."), ibT(""));
	ibPropertyBoolean* m_propertyModifiesData = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryCommon, ibT("ModifiesData"), _("Modifies data"),
		_("Whether running the command changes data: a form open only for viewing greys it out, on a button and on a command bar. Off by default."), false);

	// The handler event — a parameterless form-runtime procedure (empty args → "Procedure <name>()"), run by the
	// projection through the string CallAsEvent. The inspector's event editor generates / opens it in the form module.
	ibPropertyCategory* m_categoryEvent = ibPropertyObject::CreatePropertyCategory(ibT("Event"), _("Event"));
	ibEventControl* m_eventCommand = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("Action"), _("Action"), std::vector<ibString>{});
};

#endif // __FORM_COMMAND_H__
