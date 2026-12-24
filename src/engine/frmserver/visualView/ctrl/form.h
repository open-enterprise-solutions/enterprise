#ifndef __FORM_VALUE_H__
#define __FORM_VALUE_H__

////////////////////////////////////////////////////////////////////////////
// ibValueForm — ⭐ THE FORM KNOWS NO KIND OF CONTROL.
////////////////////////////////////////////////////////////////////////////
//
// It holds controls (ibValueFrame) and asks each of them the same way, through the virtuals they all have: OnUpdate,
// OnSelected, IsVisible, IsMainSourceBound. That one of them is a page, a table or a button is known to the page, the table
// and the button alone.
//
// 🛑 IF YOU ARE ABOUT TO ADD A CONTROL HERE — to include its header, to cast to it, to ask whether one is a page — you are
// most likely doing something wrong. Say what you need as a question every control can be asked, and let that one answer it;
// often it answers already (2026-12-26: the form looked for pages to bring up, and a page's OnSelected had done it all along).
//
// The one place that names them makes them: the form the platform draws by itself (BuildForm, formObject.cpp).
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/visualView/ctrl/control.h"
#include "frmserver/docView/docView.h"   // ibDocument / ibMetaDocument — the doc-parent a form opens under
#include "core/description/sourceDescription.h"   // ibSourceDescription — the binding-path wrapper (Get/SetValueByAttributePath)
#include "backend/backend_command.h"   // ibBackendCommandSender — the form IS-A command-hop source (entry gate)
#include "backend/srcDataObject.h"     // ibSourceDataObject — the form is a source over its own attributes

#include <chrono>   // an attached procedure's interval and due time
#include <memory>   // std::unique_ptr — owns the form's attribute/value registry entries

#define defaultFormId 1
#define thisForm ibT("ThisForm")

//********************************************************************************************
//*                                     Defines                                              *
//********************************************************************************************

class BACKEND_API ibValueType;
class BACKEND_API ibUniqueKey;

class FRMSERVER_API ibFormVisualEditView;

class BACKEND_API ibValueMetaObjectFormBase;
class BACKEND_API ibValueMetaObjectGenericData;

class FRMSERVER_API ibFormAttributeValue;   // registry entry: owns an attribute + its managed value
class FRMSERVER_API ibFormCommandValue;     // registry entry: a form-local command (event) property object
class BACKEND_API ibBackendFormAttribute;

//********************************************************************************************
//*                                 define commom clsid									     *
//********************************************************************************************

//SHARED FORM
constexpr ibClassId g_controlFormCLSID = control_to_clsid("CT_FRME");

//********************************************************************************************
//*                                      Value Frame                                         *
//********************************************************************************************

class FRMSERVER_API ibValueForm :
	// ibValueFrame FIRST: it carries the ibValue/ibValueDynamicMembers sub-object, so
	// putting it at offset 0 keeps ibValue at the form's offset 0 — member-pmf binds
	// (m_members.Bind(this, &ibValueForm::FillFormMembers)) then need no MI
	// this-adjustment, which the cast to void(ibValue::*) would otherwise drop.
	// The form is the command SOURCE / ENTRY hop of the walk — the ibBackendCommandSender contract comes through
	// ibBackendValueForm (server-side, so a headless caller can walk commands); ibValueForm IMPLEMENTS GetCommandByHop.
	// …and a SOURCE over its own attributes (ibSourceDataObject): a hop is an attribute's id.
	public ibValueModuleDataObject<ibValueFrame>, public ibBackendValueForm, public ibSourceDataObject
{
public:

	const ibUniqueKey& GetFormKey() const { return m_formKey; }
	bool CompareFormKey(const ibUniqueKey& formKey) const { return m_formKey == formKey; }

public:

	void SetCaption(const ibString& caption) { return m_propertyTitle->SetValue(caption); }
	ibString GetCaption() const { return m_propertyTitle->GetValueAsTranslateString(); }

	// Soft-lock state. m_lockBadgeHolder holds the blocking user's name
	// when the source's TryLock conflicted on open; empty means the form
	// is editable normally. UI consumers (future lock-icon overlay /
	// status bar) read GetLockBadgeHolder to decide whether to render
	// the badge - title decoration was tried and rolled back as too
	// noisy (titles in OES are already long with code + description).
	//
	// RefreshLockBadge: re-attempt acquire and flip badge accordingly.
	// On success - clear badge (we now hold the lock, form editable).
	// On persistent conflict - update holder if it changed. Called
	// from UpdateForm so cross-user notifier ticks naturally refresh
	// lock state alongside data state; explicit callers (focus / poll
	// timer) may invoke directly too. Safe no-op when not in soft-
	// lock state.
	void SetLockBadge(const ibString& holderName) { m_lockBadgeHolder = holderName; }
	const ibString& GetLockBadgeHolder() const { return m_lockBadgeHolder; }
	void RefreshLockBadge();

	ibColour GetForegroundColour() const { return m_propertyFG->GetValueAsColour(); }
	ibColour GetBackgroundColour() const { return m_propertyBG->GetValueAsColour(); }

	virtual bool IsEnabled() const override { return m_propertyEnabled->GetValueAsBoolean(); }

	virtual ibOrientation GetOrient() const override { return m_propertyOrient->GetValueAsEnum(); }

	ibValueFrame* NewObject(const ibClassId& clsid, ibValueFrame* parentControl = nullptr, const ibValue& generateId = true);
	ibValueFrame* NewObject(const ibString& classControl, ibValueFrame* controlParent, const ibValue& generateId = true) {
		const ibClassId& clsid = ibValue::GetIdObjectFromString(classControl);
		if (clsid > 0) {
			return NewObject(
				ibValue::GetIdObjectFromString(classControl),
				controlParent,
				generateId
			);
		}
		return nullptr;
	}

	template <typename retType>
	inline retType* NewObject(const ibClassId& clsid, ibValueFrame* parentControl = nullptr, const ibValue& generateId = true) {
		return dynamic_cast<retType*>(
			NewObject(clsid, parentControl, generateId));
	}

	template <typename retType>
	inline retType* NewObject(const ibString& className, ibValueFrame* parentControl = nullptr, const ibValue& generateId = true) {
		return dynamic_cast<retType*>(
			NewObject(className, parentControl, generateId));
	}

	/**
	* Resuelve un posible conflicto de nombres.
	* @note el objeto a comprobar debe estar insertado en proyecto, por tanto
	*       no es v�lida para arboles "flotantes".
	*/
	void ResolveNameConflict(ibValueFrame* control);

	// A control made from a COPY — the node as a form holds a control (SaveNode), its place in the sizer with it: put in
	// what it is pasted on, else in the first of its parents that takes one of its class (FilterChild), under this form's
	// ids and with names unique on it. The studio's paste and form_paste both. Null: nothing there takes it, or it did
	// not read.
	ibValueFrame* PasteObject(ibValueFrame* dstObject, const ibDataNode& copied);

public:

	// ⭐⭐ BORN WITH WHAT IT WAS ASKED FOR. The opening parameters arrive here, in the constructor, so
	// the form knows them before anything runs on it — its module, its source, its own build. That is
	// the whole road: the front asks for a form with parameters, the server makes it with them, and
	// this object is where they come to rest (Max, 2026-09-23: "and then you pass it into the form's
	// constructor — at runtime it gets written down in the constructor").
	ibValueForm(const ibFormRequest& request = ibFormRequest(),
		const ibValueMetaObjectFormBase* creator = nullptr, ibControlFrame* ownerControl = nullptr,
		ibSourceDataObject* srcObject = nullptr);

	// What this form was opened with — its own parameters, for whoever reads them (the module, and the
	// list command that fills a new row with the very values the list is narrowed by).
	virtual const ibFormRequest& GetFormRequest() const override { return m_request; }

	virtual ~ibValueForm();

	// Counter reference — ibFormPtr's, and a desktop form's reference is its value's.
	virtual void FormIncrRef() override { ibValue::IncrRef(); }
	virtual void FormDecrRef() override { ibValue::DecrRef(); }

	//****************************************************************************
	//*                              Override attribute                          *
	//****************************************************************************

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);        //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   //attribute value

	//****************************************************************************
	//*                              Support methods                             *
	//****************************************************************************

	// The form's OWN members, ADDED on top of ibValueFrame::FillFrameProperties / FillFrameEvents
	// (the base binds); module exports follow as the helper's tail
	// (descriptor autobind). Bound in the ctor (was PrepareNames). The member-pmf bind
	// is lossless here because ibValueFrame is ibValueForm's FIRST base, so the ibValue
	// sub-object is at offset 0 (no MI this-adjustment to lose in the pmf cast).
	// A row's filler IS its kind: FillFormMembers — the form's own properties and verbs; FillFormAttributes —
	// ThisForm.<attribute>, the attribute's id. (A control is no member: it is reached through Controls.)
	void FillFormMembers(ibMemberTable& helper) const;
	void FillFormAttributes(ibMemberTable& helper) const;

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray);
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);

	//****************************************************************************
	//*                              Support form context                        *
	//****************************************************************************

	virtual void BuildForm(const ibFormType& formType);
	virtual void InitializeForm(const ibValueMetaObjectFormBase* creator, ibControlFrame* ownerControl,
		ibSourceDataObject* srcObject, const ibUniqueKey& formGuid);

	virtual bool InitializeFormModule();

	// The module a form compiles is its meta-object, set at InitializeForm time.
	// A form generated from its source has none.
	virtual const class ibValueMetaObjectModuleBase* GetMetaForCompile() const override;

	//get metaData
	virtual const ibMetaData* GetMetaData() const;

	virtual ibValueForm* GetImplValueRef() const override {
		return const_cast<ibValueForm*>(this);
	}

	// The form's live source = the source assigned into the MAIN attribute
	// (falls back to m_sourceObject for back-compat / no main attribute).
	// Controls read it (and dot-walk on it) through here, so routing the source
	// through the attribute needs no per-control change. Out-of-line: needs the
	// complete ibValueFormAttribute type.
	virtual ibSourceDataObject* GetSourceObject() const;
	virtual const ibValueMetaObjectFormBase* GetFormMetaObject() const { return m_metaFormObject; }

	// ⭐⭐ THE FORM IS A SOURCE ITSELF — over its own attributes, as an object is over its fields (issue #259). Its explorer
	// is made of them as they stand, and a hop is an attribute's id. It is the source a control's own links are read in
	// (#616): their paths are the form's, as its binding is. No metaobject, and counted as the form value is. Bodies in
	// formAttribute.cpp.
	virtual const ibMetaData* GetSourceMetaData() const override { return GetMetaData(); }
	virtual ibClassId GetSourceClassType() const override { return GetClassType(); }
	virtual ibString GetSourceCaption() const override { return GetCaption(); }
	virtual void SourceIncrRef() override { ibValue::IncrRef(); }
	virtual void SourceDecrRef() override { ibValue::DecrRef(); }
	virtual bool IsEmpty() const override { return false; }
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_formKey; }
	virtual const ibSourceExplorer* GetSourceExplorer() const override;
	// …and the record it names outside it — what a typed command of its bar runs on: its command view's (a list form's
	// table names its current row's), else its object's. Body in formAction.cpp, beside GetCommandProvider.
	virtual ibValue* GetSourceReference() const override;
	virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const override;
	virtual bool SetValueBySourceHop(const ibSourceHop& hop, const ibValue& value) override;
	// The holder of a field it binds — walked by GetValueByAttributePath, the door its paths are read by
	// (formAttribute.cpp).
	virtual ibChoiceHolder GetChoiceHolderByPath(const ibSourceDescription& path) override;

	//****************************************************************************
	//*           Attribute store — the form's typed source registry            *
	//****************************************************************************
	// Externally managed (studio CRUD / build-time defaulting). Each entry is
	// a typed form-local source; the MAIN one receives the source object passed
	// on open. Serialized as a separate "Attributes" child node of the form,
	// read back on load. Each attribute is also a local variable of the form
	// module (bound by Name).

	// Registry CRUD — every accessor hands out the ENTRY (ibFormAttributeValue): the
	// entity carrying the attribute (its hidden private description) AND its value. Never
	// a raw attribute. An attribute is NEVER empty: name + Type + value.
	ibFormAttributeValue* AddAttribute(const ibString& name, const ibClassId& type, const ibValue& value);
	// ⭐ …AND THE ONE A MODULE ADDS while the form is open — `ThisForm.Attributes.Add(name, type)`: a value table of
	// columns only known at run time, a list a control is then bound to. Typed with the WHOLE description (a string's
	// length, a number's digits), not only its first class, and marked as the module's (IsAddedByModule), so it is not
	// stored with the form and RemoveAttribute may take it again. Raises for a name that is not a name or that another
	// attribute already has.
	ibFormAttributeValue* AddAttribute(const ibString& name, const ibTypeDescription& typeDesc);
	// The MAIN entry (the source object lands here) — guards that no other main exists.
	ibFormAttributeValue* AddMainAttribute(const ibString& name, const ibClassId& type, ibSourceDataObject* value);

	// Provision a fresh attribute — name = `name` made UNIQUE among the form's attributes, typed from
	// `typeDesc` (the control's default type, already produced by the source-type generator) — and return
	// its id. The auto-source the source controls' creation helper (ibValueControl::AutoBindNewSource)
	// binds to. wxNOT_FOUND on failure.
	ibFormId AddAutoAttribute(const ibString& name, const ibTypeDescription& typeDesc);

	// Command-friendly split of AddAttribute (lets the visual-editor undo stack co-own the exact
	// entry across undo/redo — the holder is a ref-counted runtime value, held by ibValuePtr like a
	// control):
	//   MAKE   — build a holder UNOWNED by the form (no registry slot, no module bind); it creates
	//            its own description;
	//   ATTACH — the form co-owns the holder and module-wires it;
	//   DETACH — the form drops its ref (undo), unbinding it first; the caller keeps it alive.
	ibValuePtr<ibFormAttributeValue> MakeAttribute(const ibString& name, const ibClassId& type = 0, const ibValue& value = ibValue());
	ibFormAttributeValue* AttachAttribute(ibValuePtr<ibFormAttributeValue> holder);
	ibValuePtr<ibFormAttributeValue> DetachAttribute(ibFormAttributeValue* entry);

	ibFormAttributeValue* GetAttribute(const ibString& name) const;
	ibFormAttributeValue* GetAttribute(unsigned int idx) const;
	// Path-head resolve: a binding stores the attribute's id at path[0].
	ibFormAttributeValue* FindAttributeById(const ibFormId& id) const;
	// The main entry — found by the attribute's Main flag (single source of truth).
	ibFormAttributeValue* GetMainAttribute() const;
	// What its module is offered, as the form stands: its metaobject's own events and what its main attribute brings.
	void GetStandartProcedures(ibStandartProcedureList& list) const;
	// Make entry the SOLE main attribute (sets its flag, clears it on all others).
	void SetMainAttribute(ibFormAttributeValue* entry);

	void DeleteAttribute(unsigned int idx);
	// The module's removal — `ThisForm.Attributes.Remove(attribute)`: only an attribute the module added. One the form
	// was designed with is what the compiled module and the controls are bound to, and taking it from under them is not
	// a script's call; that raises, as an attribute of another form does, and one a control still shows.
	void RemoveAttribute(ibFormAttributeValue* entry);
	// Bind `entry` into the form module: its value cell as a LOCAL named <attrName>, and —
	// when it is the MAIN — the exported DataSource too. Self-managed by the attribute's
	// lifecycle / main flag: add and become-main bind, delete and lose-main unbind, so no
	// external "is it bound" bookkeeping is needed. Idempotent (binds overwrite by name).
	void BindAttributeVariable(ibFormAttributeValue* entry);
	// Remove the form-module binds pointing into `entry` before it is destroyed (its local
	// name bind, and DataSource if it is the main) — prevents dangling-pointer compiles.
	void DropAttributeBinds(ibFormAttributeValue* entry);

	// Name uniqueness among the form's attributes (optionally ignoring one entry — for rename).
	bool IsAttributeNameUnique(const ibString& name, const ibFormAttributeValue* except = nullptr) const;
	// `base` made unique by appending a counter when it collides.
	ibString MakeUniqueAttributeName(const ibString& base = ibT("Attribute")) const;
	// Rename `entry` to `newName`, re-binding its module variable. False if empty / not unique.
	bool RenameAttribute(ibFormAttributeValue* entry, const ibString& newName);
	// Paste a clipboard-deserialized attribute node as a fresh NON-main entry (unique name + id,
	// wired into the module). Returns the new entry, or nullptr on failure.
	ibFormAttributeValue* PasteAttribute(const ibDataNode& node);

	// FORM COMMAND CRUD — form-local events managed like ATTRIBUTES: each is an ibFormCommandValue property object
	// (Name/Caption/Action/Picture) the inspector edits, held by ibValuePtr, serialized WITH the form data. A
	// projection binds to a form command by its ID (a normal 1-hop command path, rename-stable) and runs its Action
	// (a form-runtime procedure) live; nothing to do with metaobjects.
	ibFormCommandValue* AddFormCommand(const ibString& name, const ibString& procedure = ibEmptyString);
	const std::vector<ibValuePtr<ibFormCommandValue>>& GetFormCommands() const { return m_formCommands; }
	ibFormCommandValue* GetFormCommand(const ibString& name) const;
	ibFormCommandValue* FindFormCommandById(const ibFormId& id) const;

	// ibBackendCommandSender — the form is the command SOURCE / entry hop: resolve an id to a command-capable
	// value. Either the id is an application command / object command (a command metaobject, itself command-capable, which
	// then hops its own sub-commands / a section its items), or the walk ends here. The front-end door starts
	// ResolveCommandPath on the form; each further hop self-describes, exactly as a source path does.
	virtual bool GetCommandByHop(const ibCommandHop& hop, ibValue& out) override;

	void DeleteFormCommand(const ibString& name);
	ibString MakeUniqueFormCommandName(const ibString& base = ibT("Command")) const;
	bool IsFormCommandNameUnique(const ibString& name, const ibFormCommandValue* except = nullptr) const;
	ibFormId NextFormCommandId() const;
	ibFormCommandValue* PasteFormCommand(const ibDataNode& node);
	bool ReadFormCommands(const ibDataNode& node);
	bool WriteFormCommands(ibDataNode& node) const;

	unsigned int GetAttributeCount() const { return (unsigned int)m_attributes.size(); }

	// ⭐⭐ IS EVERY REQUIRED ATTRIBUTE FILLED — the form's own filling check, and the seam the
	// attribute's `FillCheck` was declared against. Messages each one that is not and answers false;
	// it does NOT raise, because a form is somebody standing in front of a window and the caller
	// decides what an empty field costs. Reachable from a script as `ThisForm.CheckFilling()`.
	bool CheckFilling() const;

	// Serialize the attribute store as its own "Attributes" child node. Called from ReadData / WriteData.
	bool ReadAttributes(const ibDataNode& node);
	bool WriteAttributes(ibDataNode& node) const;

	// Available sources (backend wrappers) for a control of the given kind: the
	// MAIN attribute is always reachable; auxiliary attributes match by kind;
	// tableColumn enumerates nothing (a column sources from its parent table).
	// Filled into out; returns false (empty) when nothing is available. By an `id` - the one that has it alone.
	bool GetSourceList(ibSourceDataType kind, std::vector<ibBackendSourceHolder*>& out, const ibSourceId& id = ibNOT_FOUND) const;

	// Resolve a binding DESCRIPTION whose HEAD (path[0]) selects an attribute from the table;
	// the remainder dot-walks that attribute's value/source. A head that matches no
	// attribute is a stale binding (returns false) — path[0] is always a form-local id.
	bool GetValueByAttributePath(const ibSourceDescription& desc, ibValue& result) const;

	// Write a value through a binding description (head selects the attribute). Only a DIRECT
	// field is writable — the attribute itself [attr] or head + one field [attr, field].
	// A deeper reference dot-walk is READ-ONLY (returns false / no-op).
	bool SetValueByAttributePath(const ibSourceDescription& desc, const ibValue& value);
	bool IsWritableBinding(const ibSourceDescription& desc) const;

	const ibValueMetaObjectGenericData* GetMetaObject() const;

	// get control caption
	virtual ibString GetControlTitle() const;

	ibValue GetCreatedValue() const { return m_createdValue; }

	// One-shot consume - read and reset.  NotifyCreate sets this to drive
	// position-to-new on the next UpdateForm.  Without clearing, every
	// subsequent UpdateForm (manual Refresh, sort, idle reset) sees the
	// same value and re-positions, bouncing the user's later selection
	// back to the create row.
	//
	// There is no changedValue twin any more: a CHANGE carries no position
	// anchor, because the current row survives a refresh as a refcounted
	// node and re-locates itself by row-key.  Only a create — a row that
	// did not exist to stand on — moves the user.
	ibValue ConsumeCreatedValue() {
		ibValue v = m_createdValue;
		m_createdValue = ibEmptyValue;
		return v;
	}

	// How many times the form was updated (UpdateForm — its Update command, a script's call): a table that has drawn
	// fewer reads its rows again, as the desktop's table did at every update. Its rows are no part of the frame.
	unsigned int GetUpdateCount() const { return m_updateCount; }

	virtual ibValueForm* GetOwnerForm() const {
		return const_cast<ibValueForm*>(this);
	}

	// ⭐⭐ WHAT IS HELD, NOT A NARROWER VIEW OF IT. The owner is kept as an ibControlFrame, and that is
	// the interface its two readers ask through: the value it holds (GetControlValue) and the window
	// key it was opened under (GetControlGuid) are both declared there.
	//
	// 🛑 IT USED TO dynamic_cast TO ibValueFrame, and everything that is not a full form control fell
	// through the hole. A filter's cell is a RENDERER — ibDataViewValueRenderer + ibControlFrame — so
	// the choice list it opened had nobody to ask which value it was replacing, and opened standing on
	// nothing (Max, 2026-09-24: "the current row is what you get from the control's value"; "if there
	// is no form, take what you can take").
	ibControlFrame* GetOwnerControl() const {
		return m_controlOwner;
	}

	/**
	* Get type form
	*/
	virtual ibFormType GetTypeForm() const;

	/**
	* Can delete object
	*/
	virtual bool CanDeleteControl() const { return false; }

	// What its sizer lays out.
	virtual bool FilterChild(const ibClassId& clsid) const override { return IsPlaceableControl(clsid); }

	/**
	* Is editable object?
	*/
	virtual bool IsEditable() const;

	// Is the form in VIEW-ONLY mode? Runtime state (NOT a persisted property): the form was opened over a
	// source whose WRITE right is denied (a read-only role), or opened explicitly view-only. Controls read it
	// through ibValueFrame::IsReadOnly() and build themselves read-only; data-modifying commands grey out.
	// Distinct from IsEditable() (studio: can the STRUCTURE be changed). SetViewOnly forces it on open.
	bool IsViewOnly() const;
	void SetViewOnly(bool viewOnly) { m_viewOnly = viewOnly; }

	// The control of this form last clicked into (given the focus) — ThisForm.CurrentItem, and what the form's
	// view is a facade over. Put by that view as the focus moves; a focus outside the form (a menu, a toolbar,
	// the print preview) leaves it where it was, and one that has left the form since is no longer answered.
	ibValueFrame* GetActiveControl() const;
	// …and set by code: the client puts the focus there with the next frame, and what it stands in is told it is picked out.
	// One the person could not go into themselves is refused.
	void SetActiveControl(ibValueFrame* control);

public:

	class ibValueFormCollectionControl : public ibValueDynamicMembers {
	public:
		ibValueFormCollectionControl();
		ibValueFormCollectionControl(ibValueForm* ownerFrame);
		virtual ~ibValueFormCollectionControl();

		// DoGetPMethods (protected) + by-value m_members come from ibValueDynamicMembers.
		void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)

		virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray);
		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);

		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal); //attribute value
		virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue);

		//??????????? ??????:
		bool Property(const ibValue& varKeyValue, ibValue& cValueFound);
		unsigned int Count() const { return (unsigned int)m_formOwner->GetControlList().size(); }

		//?????? ? ???????????:
		virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override;
	private:
		ibValueForm* m_formOwner;
	};

	// ⭐ THE FORM'S ATTRIBUTES AS A SCRIPT WALKS THEM — `ThisForm.Attributes`, as `Controls` walks the controls: an
	// element is the attribute's STRUCTURE (its name, caption, type, fill check, its value's own settings), not its
	// value, which the module reads by the attribute's name. Add / Remove are the module's own attributes only.
	class ibValueFormCollectionAttribute : public ibValueDynamicMembers {
	public:
		explicit ibValueFormCollectionAttribute(ibValueForm* ownerForm);

		void FillMembers(ibMemberTable& helper) const;   // bound in ctor

		virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override;
		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
		virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue) override;

		virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override;
	private:
		ibValueForm* m_formOwner;
	};

	// …AND ITS COMMANDS — `ThisForm.Commands`: an element is the command's structure (name, caption, picture).
	class ibValueFormCollectionCommand : public ibValueDynamicMembers {
	public:
		explicit ibValueFormCollectionCommand(ibValueForm* ownerForm);

		void FillMembers(ibMemberTable& helper) const;   // bound in ctor

		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
		virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue) override;

		virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override;
	private:
		ibValueForm* m_formOwner;
	};

public:

	// A control of `clsid` made in `control` (the form when none), when it takes one (FilterChild); null otherwise.
	ibValueFrame* CreateControl(const ibClassId& clsid, ibValueFrame* control = nullptr);
	// …by the class's name, as a script and MCP give it — turned into its id here, once; a name no class has is null.
	ibValueFrame* CreateControl(const ibString& classControl, ibValueFrame* control = nullptr);

	// …as the class it was asked by — the cast once here, as NewObject<retType> does it.
	template <typename retType>
	inline retType* CreateControl(const ibClassId& clsid, ibValueFrame* control = nullptr) {
		return dynamic_cast<retType*>(CreateControl(clsid, control));
	}

	void RemoveControl(ibValueFrame* control);

	// All controls owned by this form, derived by walking the control hierarchy
	// (m_children). Replaces the maintained m_listControl set
	// (whose SetOwnerForm erase-bookkeeping was a teardown hazard). Cold path -
	// script Controls collection + design-time name-conflict; the form tree is small.
	std::vector<ibValueControl*> GetControlList() const;
	// The control bound to the attribute `id` (its source path starts there) — null when none shows it.
	ibValueControl* FindControlByAttributeId(const ibFormId& id) const;

public:

	virtual bool LoadForm(const ibMemoryBuffer& data);
	virtual bool SaveForm(ibMemoryBuffer &data) const;

	//notify
	virtual void NotifyCreate(const ibValue& vCreated);
	virtual void NotifyChange(const ibValue& vChanged);
	virtual void NotifyDelete(const ibValue& vChanged);

	virtual void NotifyChoice(ibValue& vSelected);

	// An event of the object this form shows (#770) — its module's procedure of the same name, as beforeOpen is called.
	virtual void ExecAsEvent(const ibString& strEventName, ibValue** paParams, const long lSizeArray) const override { CallAsEvent(strEventName, paParams, lSizeArray); }

	ibValue CreateControl(const ibValueType* classControl, const ibValue& vControl);
	ibValue FindControl(const ibValue& vControl);
	void RemoveControl(const ibValue& vControl);

public:

	virtual void ActivateForm() { ActivateDocForm(); }
	virtual void RefreshForm();
	virtual void UpdateForm();
	virtual void ReadForm();
	virtual bool CloseForm(bool force = false);
	virtual void HelpForm();
	virtual void ChangeForm();

	// The backend contract, and nothing beyond a type step: backend cannot name the doc/view
	// types, and the two hierarchies meet in ibMetaDocument alone. It has no body of its own.
	virtual void ShowForm(ibBackendMetaDocument* docParent = nullptr, bool createContext = true) override {
		ShowForm(static_cast<ibDocument*>(static_cast<ibMetaDocument*>(docParent)), createContext);
	}

	//set & get modify
	virtual void Modify(bool modify = true);
	virtual bool IsModified() const { return m_formModified; }

	//shown form 
	virtual bool IsShown() const { return GetVisualDocument() != nullptr; }

	//support close form
	virtual void CloseOnChoice(bool close = true) { m_closeOnChoice = close; }
	virtual bool IsCloseOnChoice() const { return m_closeOnChoice; }

	virtual void CloseOnOwnerClose(bool close = true) { m_closeOnOwnerClose = close; }
	virtual bool IsCloseOnOwnerClose() const { return m_closeOnOwnerClose; }

	//timers
	// The interval is a script's number of seconds, a fraction included ("0.1": once, right after the event that
	// attached it); it is kept in milliseconds, and one that is not positive attaches nothing.
	void AttachIdleHandler(const ibString& procedureName, std::chrono::milliseconds interval, bool single);
	void DetachIdleHandler(const ibString& procedureName);

	// THE ATTACHED PROCEDURES THAT ARE DUE, run now — on the form's session, which is where it is called (the
	// client's tick hands it to the session: ibClient). A once-only handler goes after its run.
	void RunIdleHandlers();

	//get visual document
	virtual ibFormVisualDocument* GetVisualDocument() const;

	// The form as it shows now: its title as resolved, whether it is enabled and view-only, whether it is
	// modified, who holds the lock that made it view-only, and its own command bar.
	virtual void OnUpdate(ibDataNode& state, ibVisualHost* host) override;

	// ⭐ THE ONE DOOR AN EVENT FROM THE CLIENT COMES IN BY. `controlId` names the control as the frame named it
	// (the form itself for its own command bar), `event` what happened, `args` the rest. Refused, changing
	// nothing, when there is no such control or it is not enabled or not shown NOW — asked of the same State
	// the client was drawn from, so a client cannot do what it was not offered. Focus is the form's own: the
	// control becomes the active one (the row a command acts on is the active table's). Every other event is
	// the control's (ibValueFrame::OnClientEvent).
	bool DispatchEvent(const ibFormId& controlId, ibProtocol::ibEvent::ibKind event, const ibDataNode& args);

	//actionData
	virtual ibStandardCommandSet GetStandardCommands(const ibFormType& formType);
	virtual void CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm);
	// …and the search field of its bar — its command view's, as its commands are (a list form's table's).
	virtual bool HasSearch() const override;
	virtual const ibString& GetSearchText() const override;
	virtual void SetSearchText(const ibString& text) override;

	// The form's COMMAND provider, resolved LIVE on every query (never cached — a stored pointer would go stale
	// the moment the studio re-points the MAIN attribute without re-running any view's bind). A list form:
	// the control whose WHOLE binding is the main attribute (ibValueModelTableBox::IsMainSourceBound) adapts its dumb
	// command model into a full action interface. An object form: the self-commanding source object (both
	// ibSourceDataObject and ibStandardCommandSource). null when neither exists.
	ibStandardCommandSource* GetCommandProvider();

	// THE open — one body, one door. The form says only WHOSE child it is; where it lands
	// follows from that: a parent that composes its children (the home page) hands the
	// document a window of its own frame, everyone else gets a tab.
	bool ShowForm(ibDocument* docParent, bool createContext = true);

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	// The next id of the form's ONE numbering — an element stamps it as its own (ibValueFrame::GenerateNewId), an
	// attribute is made with it. Saved with the form's data (Read/WriteData).
	virtual ibFormId GenerateNewId() override;

	//load & save object in control
	virtual bool ReadData(const ibDataNode& node);
	virtual bool WriteData(ibDataNode& node) const;

	// Copy/paste twin of Read/WriteData — carry the attribute store on the clipboard blob
	// (the copy walk bypasses Read/WriteData, so attributes would otherwise be dropped).
	virtual bool CopyData(ibDataNode& node) const;
	virtual bool PasteData(const ibDataNode& node);

	virtual int GetComponentType() const { return COMPONENT_TYPE_FRAME; }

protected:

	// Its names stale — and its collections' with them: ThisForm.Controls, .Attributes, .Commands name what it holds.
	virtual void DoInvalidateNames() const override;

private:

	//doc event
	bool CreateDocForm(ibDocument* docParent, bool createContext = true);
	void ActivateDocForm();
	void ChoiceDocForm(ibValue& vSelected);
	void RefreshDocForm();
	bool CanCloseDocForm();
	void CloseDocForm();

	ibValue					m_createdValue;
	unsigned int			m_updateCount = 0;

	ibFormType		m_formType;
	ibUniqueKey				m_formKey;

	bool					m_formModified;

	// Explicit view-only override (set on open); IsViewOnly() also derives it live from the source's WRITE
	// right, so an unset flag still yields view-only when the role denies writing.
	bool					m_viewOnly = false;

	// Kept, never followed, until it is found among the form's own controls (GetActiveControl).
	ibValueFrame*			m_activeControl = nullptr;
	// The one code took the person into last. Not m_activeControl: the Enter that ran the code moves the focus on by itself,
	// and that event may come in before the frame goes out - the client would be told the neighbour.
	ibFormId				m_shownControl;
	std::int64_t			m_activeVersion = 0;   // another each time it was told one (the State's ActiveVersion)

	bool					m_closeOnChoice;
	bool					m_closeOnOwnerClose;

	const ibValueMetaObjectFormBase* m_metaFormObject; // ref to metaData

	ibControlFrame* m_controlOwner;

	// What this opening asked for. Written in the constructor and not touched again — a form is not
	// re-opened with different parameters, it is made again.
	ibFormRequest m_request;

	// The form's typed source registry: each entry OWNS an attribute (its definition)
	// and holds, separately, the runtime VALUE that attribute manages. Held by unique_ptr
	// so a returned entry pointer stays valid across vector growth. The MAIN entry is the
	// one whose attribute carries the Main flag — no separate pointer (single source of
	// truth = the flag).
	std::vector<ibValuePtr<ibFormAttributeValue>> m_attributes;
	// The next number the form gives out (GenerateNewId) — its elements' and its attributes', above its own; an id is
	// made of it and whose the element is. Saved with it.
	ibMetaId m_nextId = defaultFormId + 1;

	// FORM COMMANDS — form-local events (NOT metaobjects), managed like m_attributes: each is an ibFormCommandValue
	// property object, held ref-counted, serialized with the form data, listed in the navigator's "Form commands".
	std::vector<ibValuePtr<ibFormCommandValue>> m_formCommands;

	// Shared internals of the Add*/Paste attribute paths (dedup):
	void WireAttribute(ibFormAttributeValue* entry);                    // bind (if module live) + InvalidateNames

	// The procedures attached to run every so often, by name — data, not timers: a tick of the client's runs the
	// due ones in the form's own session (RunIdleHandlers), so nothing ticks on a thread of its own.
	struct ibIdleHandler {
		std::chrono::milliseconds             interval;
		bool                                  single;
		std::chrono::steady_clock::time_point due;
	};
	std::map<ibString, ibIdleHandler> m_idleHandlerArray;

	ibValuePtr<ibValueFormCollectionControl> m_formCollectionControl;
	ibValuePtr<ibValueFormCollectionAttribute> m_formCollectionAttribute;
	ibValuePtr<ibValueFormCollectionCommand> m_formCollectionCommand;

	ibPropertyCategory* m_categoryFrame = ibPropertyObject::CreatePropertyCategory(ibT("Frame"), _("Frame"));
	ibPropertyTString* m_propertyTitle = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryFrame, ibT("Title"), _("Title"),
		_("The form window's title. Empty: the synonym of the object the form shows (or of the form itself) is used. Can be written per language and changed from code while the form is open."),
		ibT(""));
	ibPropertyColour* m_propertyFG = ibPropertyObject::CreateProperty<ibPropertyColour>(m_categoryFrame, ibT("ForegroundColour"), _("Foreground"), _("The form's text colour. Default: the system colour, which follows the user's theme."));
	ibPropertyColour* m_propertyBG = ibPropertyObject::CreateProperty<ibPropertyColour>(m_categoryFrame, ibT("BackgroundColour"), _("Background"), _("The form's background colour. Default: the system colour, which follows the user's theme."));
	ibPropertyBoolean* m_propertyEnabled = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryFrame, ibT("Enabled"), _("Enabled"), _("Whether the user can interact with the form. Off: every control on it is greyed out and takes no input - a view-only form."), true);
	ibPropertyCategory* m_categorySizer = ibPropertyObject::CreatePropertyCategory(ibT("Sizer"), _("Sizer"));
	ibPropertyEnum<ibValueEnumOrient>* m_propertyOrient = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumOrient>>(m_categorySizer, ibT("Orient"), _("Orient"),
		_("How the form lays out its top-level controls: vertically (the default, one under another) or horizontally (side by side). Groups inside the form have their own orientation."),
		ibOrientation_Vertical);

	// Soft-lock badge - user name of the session that holds the lock.
	// Empty when the form is editable; set on form-open conflict.
	ibString m_lockBadgeHolder;

	friend class ibValueControl;
	friend class ibValueFormCollectionControl;
	friend class ibValueFormCollectionAttribute;
	friend class ibValueFormCollectionCommand;

	friend class ibFormAttributeValue;

	friend class ibFormVisualDocument;
	friend class ibFormVisualEditView;
	friend class ibClientFrame;   // onClose, as its tab is marked (MarkTabForClose)
};

#endif 
