#ifndef _BASE__FRAME__H__
#define _BASE__FRAME__H__

#include "frmserver/frmserver.h"

#include "backend/compiler/value.h"
#include "backend/propertyManager/propertyManager.h"

#include "backend/backend_type.h"
#include "backend/backend_form.h"
#include "backend/backend_localization.h"
#include "backend/eventDispatcher.h"   // ibEventDispatcher — CallAsEvent dispatches the event's value through it

#include "frmserver/visualView/formdefs.h"
#include "frmserver/visualView/controlCtor.h"
#include "protocol/protocol.h"

class BACKEND_API ibProcUnit;

class BACKEND_API ibValueMetaObjectFormBase;

class BACKEND_API ibSourceDataObject;
class BACKEND_API ibValueRecordDataObject;
class ibDataNode;   // serialize/dataBuilder.h — universal node (control -> node)

class FRMSERVER_API ibValueForm;
class FRMSERVER_API ibVisualHost;   // visualHost.h — who holds the form; every step of a control's life is told it

#include "backend/standardCommand.h"
#include "backend/moduleInfo.h"
#include "frmserver/visualView/layers/commandBar.h"   // ibValueCommandBar (command STORE the frame owns)
#include "frmserver/visualView/ctrl/sizerItem.h"      // ibSizerItem (the place in the sizer above the frame owns)

#include "core/memory/memoryStream.h"

class FRMSERVER_API ibFormVisualDocument;

#include "frmserver/visualView/controlEnum.h"

class FRMSERVER_API ibControlFrame : public ibBackendControlFrame {
public:

	//get value control and guid 
	virtual bool GetControlValue(ibValue& pvarControlVal) const { return false; }
	// ...AND WRITE IT BACK. The pair belongs together: the shared value-choice route
	// (ibTypeControlFactory::ChooseValue) holds an ibControlFrame*, reads the current
	// value through the getter above and puts the chosen one back through this. With
	// only the getter here, everything that edited a value had to be reached through
	// its concrete type — which is why the sequence was copied per control instead of
	// written once. Default arg = clear (what "empty" means is the type's business).
	virtual bool SetControlValue(const ibValue& varControlVal = ibValue()) { return false; }
	virtual ibGuid GetControlGuid() const { return ibGuid::newGuid(); }

	//get owner form 
	virtual ibValueForm* GetOwnerForm() const { return nullptr; }

	//get ref class 
	virtual ibClassId GetClassType() const { return 0; }

	//get visual document
	virtual ibFormVisualDocument* GetVisualDocument() const { return nullptr; }

	virtual bool HasQuickChoice() const = 0;
	virtual void ChoiceProcessing(ibValue& vSelected) = 0;

	// ⭐ THE CONTROL'S OWN LINKS (#616) — a link by type and choice parameters said on the control, for a field reached
	// through the dot that has no attribute of its own to declare them. A field's paths are the form's, through any of its
	// attributes, and the form reads them; a column's are its row's, read where it stands (GetChoiceHolder). Here, beside
	// the value they narrow, so a write that leaves a
	// neighbour's value stale reads them off any control of the form (ibTypeControlFactory::ClearLinked). Empty by
	// default: a control saying nothing adds nothing to what its bound field says.
	virtual const struct ibChoiceTypeLinkDescription& GetTypeLink() const;
	virtual const struct ibChoiceParameterLinksDescription& GetChoiceParameterLinks() const;
	virtual const struct ibChoiceParametersDescription& GetChoiceParameters() const;
	virtual struct ibChoiceHolder GetChoiceHolder() const;
};

// CAN A VALUE OF THIS TYPE BE PICKED FROM A SHORT LIST? ONE function, and the only place the ctor kinds
// are walked. It used to be written out at both callsites — the form control and the filter cell — and the
// two copies disagreed about enumerations, so the same account type dropped its member list in a filter and
// refused to on a form. Body in frame.cpp.
FRMSERVER_API bool HasQuickChoice(const class ibCtorAbstractType* typeCtor);

class FRMSERVER_API ibValueFrame : public ibValueDynamicMembers,
	public ibPropertyObjectHelper<ibValueFrame>,
	public ibControlFrame,
	public ibStandardCommandSource {
private:

	ibValueFrame* DoFindControlById(const ibFormId& id, ibValueFrame* control) const;
	ibValueFrame* DoFindControlByName(const ibString& controlName, ibValueFrame* control) const;

public:

	// NOT transferable across sessions — and this one override covers the whole
	// control tree, the form included (ibValueForm derives from here).
	//
	// A control is MUTABLE and being edited by the user right now, so a second
	// session reading it would see a moving target.
	//
	// Pass a job the DATA instead — a reference, a number, a string. Whatever the
	// form is showing can be re-derived on the other side; the form itself cannot.
	virtual bool IsTransferable() const override { return false; }

	// ⭐ A CONTROL IS THE SAME ONLY AS ITSELF (#937). The runtime's rule for an object asks its presentation and its
	// class (ibValue::CompareValueEQ), and a control's presentation is its kind: any two pages were one, and so were
	// any two tables. A module that chose a branch by the page shown (`Pages.ActivePage() = Controls.First`) always
	// took the first. One override covers the whole tree, the form included. A finer `==` than the order keeps the
	// hash bound to the order (GetValueHash) correct: one control orders equal to itself.
	virtual bool CompareValueEQ(const ibVariant& cParam) const override {
		return static_cast<const ibVariant*>(this) == cParam.GetRef();
	}

	void SetControlName(const ibString& controlName) { SetControlNameAsString(controlName); }
	ibString GetControlName() const {
		ibString result;
		GetControlNameAsString(result);
		return result;
	}

	ibValueFrame();
	virtual ~ibValueFrame();

	//system override 
	virtual ibString GetClassName() const final;
	virtual ibString GetObjectTypeName() const final;

	/**
	* Support generate id
	*/
	virtual ibFormId GenerateNewId();

	/**
	* Support get/set object id
	*/
	virtual bool SetControlId(const ibFormId& id) {
		if (id.IsOk()) {
			ibValueFrame* foundedControl =
				FindControlById(id);
			ibASSERT(foundedControl == nullptr);
			if (foundedControl == nullptr) {
				m_controlId = id;
				return true;
			}
		}
		else {
			m_controlId = id;
			return true;
		}
		return false;
	}

	virtual ibFormId GetControlId() const { return m_controlId; }

	// If the id was never populated (typed-factory controls, demo
	// forms, etc.), synthesise one via GenerateNewId. Idempotent after
	// the first call: once m_controlId is non-zero, returns it unchanged.
	// The frame addresses a control by this id — an event comes back
	// naming it — so every node the form writes must carry one.
	//
	// Leaves m_controlId == 0 when there is no owner form (a detached
	// control): nothing could find it through form->FindControlById anyway.
	ibFormId EnsureControlId() {
		if (!m_controlId.IsOk() && GetOwnerForm() != nullptr)
			GenerateNewId();
		return m_controlId;
	}

	/**
	* Support control name
	*/

	virtual bool GetControlNameAsString(ibString& result) const {
		result = GetObjectTypeName();
		return true;
	}

	virtual bool SetControlNameAsString(const ibString& result) const {
		return false;
	}

	// get control caption
	virtual ibString GetControlTitle() const {
		return ibGetTranslation(stringUtils::GenerateSynonym(GetClassName()));
	}

	virtual ibGuid GetControlGuid() const { return m_controlGuid; }

	/**
	* Find by control id
	*/
	virtual ibValueFrame* FindControlByName(const ibString& controlName) const;
	virtual ibValueFrame* FindControlById(const ibFormId& id) const;

	/**
	* Support form
	*/
	virtual ibValueForm* GetOwnerForm() const = 0;
	virtual void SetOwnerForm(ibValueForm* ownerForm) {};
	// …and the view that is the SOURCE a command pressed on it runs on: its form, itself one (#259) — a table answers
	// itself, standing on its current row. What a typed command takes as CommandParameter (GetSourceReference) and what
	// the command picker offers there. Body in frame.cpp, where the form is complete.
	virtual ibSourceDataObject* GetSourceView() const;

	/**
	Sets whether the object is expanded in the object tree or not.
	*/
	void SetExpanded(bool expanded) { m_expanded = expanded; }

	/**
	Gets whether the object is expanded in the object tree or not.
	*/
	bool GetExpanded() const { return m_expanded; }

	//get metaData
	virtual const ibMetaData* GetMetaData() const = 0;

	/**
	* Can delete object
	*/
	virtual bool CanDeleteControl() const = 0;

	// ⭐ WHAT IT TAKES AS A CHILD — asked of the parent before a control of `clsid` is made in it (the studio's drop and
	// palette, a paste, a script, MCP), as a metaobject is asked (ibValueMetaObject::FilterChild): a form, a page and a
	// sizer take what a sizer lays out (IsPlaceableControl), a notebook its pages, a table its columns; anything else
	// takes none.
	virtual bool FilterChild(const ibClassId& clsid) const { return false; }

	// Available by the feature options of this base — answered by an element of a form (control.h);
	// anything else in the tree (a form) always is.
	virtual bool IsAvailable() const { return true; }

public:

	// before/after run
	virtual bool InitializeControl() { return true; }

	// ⭐ THE CONTROL'S LIFE, as the window's was — driven by the host that holds the form (visualHost.h), a pair at
	// each step, the second when the children have had theirs:
	//   OnCreate → the children → OnCreated   the form opened (its beforeOpen / onOpen ran, the parameters an
	//                                         opener set are in place), or the control added to an open form
	//   OnUpdate → the children → OnUpdated   the frame drawn
	//   the children → OnCleanup              the form closed, or the control taken off an open one
	// …and OnSelected: the control picked out (the client's Focus). What holds the form is asked of the host
	// (IsStudioHost), as the window's events asked it.
	virtual void OnCreate(ibVisualHost* host) {}
	// firstCreated — the studio has just made it (the desktop's), never on a form opened: a source control with no
	// source binds to a fresh attribute (ibValueControl::AutoBindNewSource).
	virtual void OnCreated(ibVisualHost* host, bool firstCreated) {}
	virtual void OnSelected(ibVisualHost* host) {}
	virtual void OnCleanup(ibVisualHost* host) {}

public:

	// ⭐ WHAT THIS CONTROL SHOWS NOW. There is no window here: a client draws the form from the frame, and
	// the frame is the form's own schema — the node SaveNode writes, properties as the studio saved them —
	// with a `State` child beside them, which is what this writes: the value, the caption as resolved,
	// whether the control is enabled and shown. Everything a renderer would otherwise have to work out
	// itself is worked out here, once, on the server. A child of its own and not more fields, because the
	// JSON a client reads flattens fields and properties into one key set (serialize/provider/jsonProvider.h): a
	// resolved `Enabled` beside the saved one would be the same key twice. The node stands where the window
	// stood in the window's Update — and, like it, this is not const: resolving can build what it reads (a
	// command bar gathers its entries).
	virtual void OnUpdate(ibDataNode& state, ibVisualHost* host) {}
	// …and the children have written theirs: what a container says once its children are drawn.
	virtual void OnUpdated(ibDataNode& state, ibVisualHost* host) {}

	// ⭐ AN EVENT FROM THE CLIENT, on this control: `event` is what happened to it (ibProtocol::ibEvent::ibKind), `args` the rest
	// of it. Each control answers the events it has and maps them onto its own model methods; the base answers its
	// command bar's — Command, an entry pressed, and Search, its search field typed into — and its place's: Resize with a
	// Share, the bar beside it moved. False — not an event this control has. Reached
	// only through the form's door (ibValueForm::DispatchEvent), which has already refused a control that is not
	// enabled or not shown.
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args);
	// …and the events it is subscribed to: something here runs on them (its State's Subscribed). A state event
	// (ibProtocol::ibEvent::IsStateEvent) the client then sends at once — any other one waits for its next call; an event
	// done it leaves to the server's answer rather than acting on it first (a table's Open). Asked at each frame, so a
	// handler a script hangs on at run time subscribes with the frame it draws. The base: Focus, on a control with a view
	// of its own — the form's menu and toolbar become that view's.
	virtual bool IsSubscribed(ibProtocol::ibEvent::ibKind event) const {
		return event == ibProtocol::ibEvent::ibKind::Focus && GetControlView() != nullptr;
	}

	// ⭐ A PART OF WHAT THIS CONTROL SHOWS, written when the client asks for it — what is too large to travel in
	// the frame: a table's rows, a spreadsheet's cells. `request` says which part, `response` gets it. False —
	// this control has nothing fetched (the default: everything it shows is in its State).
	virtual bool Fetch(const ibDataNode& request, ibDataNode& response) { return false; }

public:

	// call current event — ask the event for its dispatcher (a named-event value or a lambda, both ibEventDispatcher)
	// and Dispatch. The fire site stays agnostic: named vs lambda is pure polymorphism behind GetDispatcher()->Dispatch.
	template <typename ...Types>
	bool CallAsEvent(const ibEvent* event, Types&&... args) const {
		ibValue* ppParams[] = { (&args)..., nullptr };   // trailing null keeps a 0-arg array valid (mirrors CallAsProc)
		return CallAsEvent(event, ppParams, (long)sizeof...(args));
	}

	//call current form
	template <typename ...Types>
	bool CallAsEvent(const ibString& functionName, Types&&... args) const {
		ibValue* ppParams[] = { (&args)..., nullptr };
		return CallAsEvent(functionName, ppParams, (long)sizeof...(args));
	}

	// ⭐ A HANDLER RUN UPDATES THE FORM WHOLE (ibVisualHost::UpdateControl) — whatever it changed, the next frame draws.
	bool CallAsEvent(const ibEvent* event, ibValue** ppParams, const long lSizeArray) const;
	bool CallAsEvent(const ibString& functionName, ibValue** ppParams, const long lSizeArray) const;
	// …something to run: a named handler or a lambda — what CallAsEvent dispatches, and IsSubscribed asks.
	bool HasHandler(const ibEvent* event) const;
	bool HasHandler(const ibString& functionName) const;   // …a procedure of the form's module, by its name

public:

	virtual ibBackendValueForm* GetBackendForm() const;

	//get visual doc
	virtual ibFormVisualDocument* GetVisualDocument() const;

	virtual bool HasQuickChoice() const;
	virtual void ChoiceProcessing(ibValue& vSelected) {}

	// ⭐ A CONTROL THAT IS A DOCUMENT OF ITS OWN HANDS OVER ITS VIEW (Max, 2026-09-22: "the form is the same
	// doc/view, redirecting to the active element… the form's doc is only a facade"). The grid box and the
	// text box hold a document and its view; while the control is the active element, the form's view
	// (ibFormVisualEditView) is a facade over this one: menu, toolbar, commands, PRINTING — there is no
	// printout of a control's own any more, the view prints it — and saving. Everything else answers nothing.
	virtual class ibView* GetControlView() const { return nullptr; }

public:

	//support actionData
	virtual ibStandardCommandSet GetStandardCommands(const ibFormType& formType) override { return ibStandardCommandSet(); }
	virtual void CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm) override {}

	// Command bar STORE, owned by this frame (created in the ctor of controls that
	// carry one — form/table). HasCommandBar = it exists; the visual host reads it
	// to form the toolbar around this control. Virtual so a control can suppress its
	// own bar (e.g. a table that IS the form's main source — the form toolbar covers it).
	virtual bool HasCommandBar() const { return m_commandBar != nullptr; }
	ibValueCommandBar* GetCommandBar() const { return m_commandBar; }

	// THE PLACE IN THE SIZER ABOVE, owned by this frame (made and attached in the ctor of a window and of a sizer — what a
	// sizer lays out); a form, a notebook's page, a table's column have none.
	ibSizerItem* GetSizerItem() const { return m_sizerItem.get(); }
	// ⭐ THE AXES IT TAKES THE ROOM ALONG in a holder laid out along `along` (the holder's GetOrient; 0 — a grid's cells),
	// decided here once for every client (its State's Stretch, ibOrientation's bits): its place's HorizontalStretch and
	// VerticalStretch, Auto — its kind's (GetAutoStretch); none without a place.
	int GetStretch(int along) const { return m_sizerItem != nullptr ? m_sizerItem->GetStretch(along) : 0; }
	// …what Auto means for its kind: none here — a field, a button, a text keep their own size.
	virtual int GetAutoStretch(int along) const { return 0; }
	// HOW IT LAYS OUT WHAT IT HOLDS — a layout by its Grouping (a grid's cells: none), a page and the form by their Orient;
	// anything else lays out nothing (0).
	virtual ibOrientation GetOrient() const { return static_cast<ibOrientation>(0); }
	// SHOWN, as its State says (OnUpdate writes it): here always; a window and a layout by their Visible and what else
	// decides it.
	virtual bool IsVisible() const { return true; }
	// …AND MAY BE WORKED WITH, the same way (its Enabled): here always; a window by its Enabled and its form's, a button by
	// its command's too. What the client was offered, and an event on it is taken by (ibValueForm::DispatchEvent).
	virtual bool IsEnabled() const { return true; }
	// THE SEARCH FIELD at the end of its command bar: whether it looks for text — a table; a form, when its command view
	// does — what it holds, and the text typed into it, looked for.
	virtual bool HasSearch() const { return false; }
	virtual const ibString& GetSearchText() const { return ibEmptyString; }
	virtual void SetSearchText(const ibString& text) {}

	// Does THIS control's binding reference the form's MAIN attribute (i.e. it IS the form's main data view)?
	// Base: no. A view bound single-hop to the main attribute overrides (ibValueModelTableBox::IsMainSourceBound);
	// the form's command-provider walk asks every control this base virtual — no per-type cast.
	virtual bool IsMainSourceBound() const { return false; }

	class ibValueEventContainer : public ibValueDynamicMembers {
	public:

		ibValueEventContainer();
		ibValueEventContainer(ibValueFrame* ownerEvent);
		virtual ~ibValueEventContainer();

		// DoGetPMethods (protected) + by-value m_members come from ibValueDynamicMembers.
		void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)
		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);

		virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal); //attribute value

		virtual bool SetAt(const ibValue& varKeyValue, const ibValue& varValue);
		virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue);

		//??????????? ??????:
		bool Property(const ibValue& varKeyValue, ibValue& cValueFound);
		unsigned int Count() const { return m_controlEvent->GetEventCount(); }

		//?????? ? ???????????:
		virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override;

	private:
		ibValueFrame* m_controlEvent;
	};

	virtual bool GetControlValue(ibValue& pvarControlVal) const { return false; }

	/**
	* Property events
	*/
	virtual bool OnPropertyChanging(ibProperty* property, const ibVariant& newValue);
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue);

	// `override` on purpose: this was declared with `const wxString&`, overrode nothing, and ran for
	// nobody — the inspector calls through ibPropertyObject, whose signature takes an ibVariant.
	virtual bool OnEventChanging(ibEvent* event, const ibVariant& newValue) override;
	virtual void OnEventChanged(ibEvent* event, const ibVariant& oldValue, const ibVariant& newValue);

	/**
	* Devuelve la posicion del hijo o GetChildCount() en caso de no encontrarlo
	*/
	bool ChangeChildPosition(ibValueFrame* obj, unsigned int pos);

public:

	/**
	* Get type form
	*/
	virtual ibFormType GetTypeForm() const = 0;

	//counter
	virtual void ControlIncrRef() { ibValue::IncrRef(); }
	virtual void ControlDecrRef() { ibValue::DecrRef(); }

	//methods
	// DoGetPMethods (protected) + by-value m_members come from ibValueDynamicMembers.
	// A KIND of row is the filler that appended it (GetPropData(n, this, &Self::Fill…)), never an alias: the frame's
	// properties (its attached children's among them), then its Events, then its layers — its CommandBar, where it carries
	// one; derived controls bind their own after them.
	void FillFrameProperties(ibMemberTable& helper) const;
	void FillFrameEvents(ibMemberTable& helper) const;
	void FillFrameLayers(ibMemberTable& helper) const;

	//attributes
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);

	//check is empty
	virtual bool IsEmpty() const { return false; }

	virtual bool Init() final override;
	virtual bool Init(ibValue** paParams, const long lSizeArray) final override;

	//Get ref class 
	virtual ibClassId GetClassType() const {
		return ibValue::GetClassType();
	}

	virtual bool IsEditable() const;

	// Is this control READ-ONLY at runtime (its form in view-only mode)? Distinct from IsEditable (studio:
	// can the STRUCTURE be changed). The form is the root frame, so a control resolves this off its owner
	// form's IsViewOnly(); a control reads it at build time and renders classic read-only — value visible,
	// selectable, copyable, openable, but NOT editable. NOT Enable(false): that is availability (a dead,
	// greyed widget), which is for action BUTTONS, not data controls.
	virtual bool IsReadOnly() const;

	//runtime
	std::shared_ptr<ibProcUnit> GetFormProcUnit() const;

public:

	// What a person may arrange on a form for themselves, each by the property's own name — a control has those of them it
	// declares, or its place in a layout does. Named otherwise, one is found on no control and nobody is told: the sizes,
	// the colours and the stretch were, once the properties were renamed.
	static inline std::vector<ibString> GetAllowedUserProperty() {
		return {
			ibT("Title"), ibT("Tooltip"), ibT("Visible"), ibT("Orient"),
			ibT("MinimumSize"), ibT("MaximumSize"), ibT("Width"), ibT("HorizontalStretch"), ibT("VerticalStretch"),
			ibT("Font"), ibT("ForegroundColour"), ibT("BackgroundColour"),
		};
	}

	// A control a sizer lays out — one the palette offers to place; a system child (a page, a column) only its own
	// parent takes (ibCtorControlTypeBase::IsControlSystem). What a form, a page and a sizer answer FilterChild with.
	static bool IsPlaceableControl(const ibClassId& clsid);

	// (de)serialize the whole control through the binary provider (form-blob entry)
	bool LoadControl(const ibValueMetaObjectFormBase* metaForm, ibReaderMemory& dataReader);
	bool SaveControl(const ibValueMetaObjectFormBase* metaForm, ibWriterMemory& dataWritter) const;

	// Node form, mirrors the metaobject path. Load/SaveNode add the header
	// (id / name / expanded) then delegate the per-type data to Read/WriteData — the
	// base has none, a control overrides. (Read/Load before Write/Save in every pair.)
	bool LoadNode(const ibDataNode& node);
	bool SaveNode(ibDataNode& node) const;

	// Copy / Paste node — the control's own clipboard serialization (routed to from Load/SaveControl while the form
	// is marked). Header + every property/event through the Copy/PasteNodeValue pair (source hops ride guids).
	bool PasteNode(const ibDataNode& node);
	bool CopyNode(ibDataNode& node) const;

	// The control's own properties, read from / written into its node — what Load/SaveNode carry beside the
	// header, and what the host writes into the frame (ibVisualHost::UpdateVisualHost). Base has none.
	virtual bool ReadData(const ibDataNode& node) { return true; }
	virtual bool WriteData(ibDataNode& node) const { return true; }

protected:

	virtual void OnChangeChildPosition(ibValueFrame* obj, unsigned int pos) {}
	virtual void OnChoiceProcessing(ibValue& vSelected) {}

	// Extra per-type data carried on the COPY/PASTE blob beyond properties & events — the
	// copy-path twin of Read/WriteData (which the copy walk bypasses to ride source hops on
	// guids). Base has none; ibValueForm overrides to carry its attribute collection.
	virtual bool CopyData(ibDataNode& node) const { return true; }
	virtual bool PasteData(const ibDataNode& node) { return true; }

protected:

	bool m_expanded = true; // is expanded in the object tree, allows for saving to file

	ibFormId	 m_controlId;
	ibGuid				 m_controlGuid;

	ibValuePtr<ibValueEventContainer> m_valEventContainer;
	ibValuePtr<ibValueCommandBar> m_commandBar;
	std::unique_ptr<ibSizerItem> m_sizerItem;

};

#endif // !_BASE_H_
