#ifndef __VISUAL_EDITOR_H__
#define __VISUAL_EDITOR_H__

#include <wx/wx.h>
#include "deskgui/univ/aui/aui.h"

#include "frmclient/backend/metaData.h"   // ibFormAttributeValue — its form's tab
#include "innerFrame.h"
#include "appstudio/win/editor/codeEditor/codeEditorStudio.h"

#include "frmclient/visualView/visualHostClient.h"

#include "core/description/commandDescription.h"  // ibCommandDescription — a command row's path
#include "core/description/sourceDescription.h"   // ibSourceHop — an attribute row's path
#include "protocol/protocolStudio.h"                     // ibProtocol::ibSchema::ibProperties::ibSourceDataType

#include "deskgui/univ/aui/auibook.h"
#include "deskgui/univ/splitterWindow.h"
#include "deskgui/univ/ctrl/treeCtrl.h"
#include "deskgui/univ/menu.h"

#include <wx/dnd.h>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

class ibModuleEditDocument;

class ibFormAttributeValue;
class ibFormCommandValue;
class ibFormDragItem;          // one polymorphic draggable KIND — format + (de)serialize + apply (visualEditorDragItem.h)
class ibValueLayerObject;
class ibValueCommandBar;
class ibValueCommandBarItem;
class ibValueCommandBarSubmenu;

// THE DESKTOP'S FORM EDITOR (designer/win/editor/visualEditor/visualEditor.h) IN A TAB THE SERVER RAISED. ⭐ THE CLIENT
// EDITS THE FORM, THE SERVER HOLDS IT (Max, 2026-10-15): the tab's answer brings the form whole — its node as a frame
// draws it (Form), each control's rows (Controls), the classes a control may be made of (Classes: a placed one's node
// and rows) — and the module's text; the form is drawn by the host the runtime draws it with (ibVisualHostClient) and
// edited here, as the desktop's editor did: its command processor over the form's node, the form handed back whole
// after each command, as the desktop's wrote it into its metaobject, and when the tab is saved or closed (SaveForm).
// The form's attributes and commands travel in its node (Attributes, FormCommands): their trees are the server's rows of it, and their doors the server's, asked with the form as it stands
// — the answer taken as an edit of the client's, undone as one.

#define wxNOTEBOOK_PAGE_DESIGNER 0
#define wxNOTEBOOK_PAGE_CODE_EDITOR 1

// wxDropTarget for a node dragged from a form-editor tree — the desktop's (studio visualEditor.h). Shared by the form
// CANVAS and the OBJECT TREE. It holds the registered draggable KINDS (ibFormDragItem — a source path, a command
// path); OnData matches the RECEIVED format to a kind, decodes it and enacts the drop. NO per-format branch — adding a
// draggable is a new ibFormDragItem subclass registered in the ctor, nothing here changes. Each surface supplies only a RESOLVER (drop
// point → the frame to act on, in that surface's coordinates) and an APPLIER (runs the decoded item's ApplyDrop with
// the surface's editor). `deferred` runs the apply through CallAfter — for a tablebox whose own target goes with it
// when the drop draws the form anew.
class ibSourceDragDropTarget : public wxDropTarget {
public:
	using PointResolver = std::function<ibValueFrame*(wxCoord, wxCoord)>;                  // drop point → target frame (may be null)
	using DropApply     = std::function<void(const ibFormDragItem&, ibValueFrame*)>;       // enact a decoded item on a frame
	ibSourceDragDropTarget(PointResolver resolver, DropApply apply, bool deferred = false);
	virtual ~ibSourceDragDropTarget() override;   // out-of-line: unique_ptr<ibFormDragItem> (forward-declared) destroyed here
	virtual wxDragResult OnData(wxCoord x, wxCoord y, wxDragResult def) override;
private:
	PointResolver m_resolver;
	DropApply     m_apply;
	bool          m_deferred;
	std::vector<std::unique_ptr<ibFormDragItem>> m_items;   // registered kinds (source)
	std::vector<wxCustomDataObject*>             m_data;    // composite sub-objects, index-parallel to m_items
};

///////////////////////////////////////////////////////////////////////////////
// ibDesignerWindow
///////////////////////////////////////////////////////////////////////////////

// THE FORM'S CARD on the canvas, with the selected control boxed: a dashed box, red round a window and blue round a
// sizer, out to the border its sizer item lays it out with — a layout's inside its box, at its edge. The box is painted
// over the panel the control sits in, a layout's over its box and the windows in it its line runs over; the client
// builds those windows itself, so they are bound as it is selected — bound, not pushed: a window that goes takes a
// binding with it.
class ibDesignerWindow : public ibInnerFrame {
public:

	ibDesignerWindow(wxWindow* parent, wxWindowID id, const wxPoint& pos);

	// The control boxed — drawn as its window, or else as its sizer — on the panel it sits in.
	void SetSelection(ibValueFrame* object, wxWindow* window, wxSizer* sizer, wxWindow* panel);

	// Nothing boxed. The editor clears it before every draw of the form: a frame of another shape builds the controls
	// anew, and the canvas never paints from a control that is gone.
	void ClearSelection() { SetSelection(nullptr, nullptr, nullptr, nullptr); }

private:

	// The box in the panel's coordinates; false when there is none to draw.
	bool GetSelectionRect(wxRect& rect) const;
	void DrawSelection(wxDC& dc) const;

	// The card painted, and the box with it when the box is on the content panel: there it may stick out of the panel.
	void OnPaint(wxPaintEvent& event);
	// The panel the box is drawn on, painted with the box over it.
	void OnPanelPaint(wxPaintEvent& event);

	ibValueFrame* m_selectedObject = nullptr;
	wxWindow* m_selectedWindow = nullptr;
	wxSizer* m_selectedSizer = nullptr;
	wxWindow* m_selectedPanel = nullptr;
	bool m_panelPainting = false;   // the panel's own pass under way, inside OnPanelPaint
};

///////////////////////////////////////////////////////////////////////////////
// ibVisualEditorCmd
///////////////////////////////////////////////////////////////////////////////

// THE DESKTOP'S COMMAND — a change of the form, done, and undone to what was before it.
class ibVisualEditorCmd {
public:

	// Virtual: the history deletes commands through this type.
	virtual ~ibVisualEditorCmd() = default;

	// Done once, undone once: a second call in a row changes nothing.
	void Execute() { if (!m_done) { DoExecute(); m_done = true; } }
	void Restore() { if (m_done) { DoRestore(); m_done = false; } }

protected:

	// The change made, and the form put back as it was before it.
	virtual void DoExecute() = 0;
	virtual void DoRestore() = 0;

private:

	bool m_done = false;
};

///////////////////////////////////////////////////////////////////////////////
// ibVisualEditorNotebook
///////////////////////////////////////////////////////////////////////////////

class ibVisualEditorNotebook : public ibAuiNotebook {

public: class ibVisualEditor :
	public ibPanel {

	// THE DESKTOP'S COMMAND PROCESSOR — the history of the form's commands: those before the cursor done, those after it
	// undone; and where the form was last handed back (its save point).
	class ibCommandProcessor {
	public:

		// Done, and the undone ones after the cursor dropped: a new command starts another branch. A save point among
		// them goes with them — the form can no longer come back to what was handed. The cursor moves first, as an
		// undo's and a redo's does: the form a command draws is handed as it is drawn (ibVisualEditor::Draw), and is
		// past the save point then.
		void Execute(ibVisualEditorCmd* command) {
			if (m_savePoint > m_done)
				m_savePoint = kNoSavePoint;
			m_history.resize(m_done);
			m_history.emplace_back(command);
			++m_done;
			command->Execute();
		}
		// …A COMMAND THE SERVER DID (a door's answer): done as Execute does, the save point moved with it — the server
		// holds the form it leaves, so its drawing hands nothing; a redo of it does (the server may have gone on since).
		void Receive(ibVisualEditorCmd* command) {
			m_history.resize(m_done);
			m_history.emplace_back(command);
			m_savePoint = ++m_done;
			command->Execute();
		}

		void Undo() { if (m_done > 0) m_history[--m_done]->Restore(); }
		void Redo() { if (m_done < m_history.size()) m_history[m_done++]->Execute(); }

		// The whole history destroyed, not forgotten.
		void Reset() { m_history.clear(); m_done = 0; m_savePoint = 0; }

		bool CanUndo() const { return m_done > 0; }
		bool CanRedo() const { return m_done < m_history.size(); }

		void SetSavePoint() { m_savePoint = m_done; }
		bool IsAtSavePoint() const { return m_savePoint == m_done; }

	private:

		static constexpr size_t kNoSavePoint = static_cast<size_t>(-1);

		std::vector<std::unique_ptr<ibVisualEditorCmd>> m_history;
		size_t m_done = 0;        // the commands done — the cursor in the history
		size_t m_savePoint = 0;   // the cursor when the form was handed back
	};

public:

	// THE CANVAS — the desktop's ibVisualEditorHost: the card on the powder background, the form drawn in the card by the
	// host the runtime draws it with; this one holds the card, finds what a click is on and boxes the selection.
	class ibVisualEditorHost : public ibVisualHostClient {
	public:

		ibVisualEditorHost(ibVisualEditor* handler, wxWindow* parent, long long tabId);

		//override studio host
		virtual bool IsStudioHost() const override { return true; }
		virtual wxWindow* GetBackgroundWindow() const override;
		virtual void OnClickFromApp(wxWindow* currentWindow, wxMouseEvent& event) override;
		virtual void SelectControl(ibValueFrame* control) override { m_formHandler->SelectObject(control); }
		// Its rows held or asked of the server, received with its values as its node has them.
		virtual bool Fetch(ibValueFrame* control) override {
			if (!m_formHandler->FetchRows(control->GetControlId()))
				return false;
			m_formHandler->Receive(m_formHandler->m_formNode);
			return true;
		}
		virtual void ModifyProperty(ibProperty* prop, const ibVariant& oldValue, const ibVariant& newValue) override {
			m_formHandler->ModifyProperty(prop, oldValue, newValue);
		}
		virtual void MovePosition(ibValueFrame* control, ibValueFrame* parent, unsigned int pos) override {
			m_formHandler->MovePosition(control, parent, pos);
		}

		void OnClickBackPanel(wxMouseEvent& event);
		void OnResizeBackPanel(wxCommandEvent& event);

		bool OnLeftClickFromApp(wxWindow* currentWindow);
		bool OnRightClickFromApp(wxWindow* currentWindow, wxMouseEvent& event);
		// The control (or the form) whose command bar the window is on — none: on no bar.
		ibValueFrame* GetCommandBarOwner(wxWindow* window) const;

		//set and create window
		void SetObjectSelect(ibValueFrame* obj);
		void ClearObjectSelect();   // drop the canvas control highlight
		void ScrollToObject(ibValueFrame* obj);

		// The card's title — the form's caption, else what it is the form of (the View's State.Caption, composed by the
		// server where the metadata is).
		void SetCaption(const wxString& strCaption);

	protected:

		// A control reads its node — the editor's, its rows first (they make its properties), then its values and whether
		// it is open in the tree.
		virtual void ReadControl(ibValueFrame* control, const ibProtocolNode& node) override {
			ibVisualHostClient::ReadControl(control, node);
			m_formHandler->Receive(control);
			ibVisualEditor::Receive(control, node);
			control->SetExpanded(node.GetBool(ibProtocol::ibForm::Expanded, true));
		}
		// The card sized to the form it holds, and the canvas to the card.
		virtual void UpdateVirtualSize() override;

	private:

		//designer
		ibDesignerWindow* m_back = nullptr;
		//form handler
		ibVisualEditor* m_formHandler = nullptr;
	};

	//////////////////////////////////////////////////////////////////////////////////////////

	class ibVisualEditorObjectTreeItemData;

	class ibVisualEditorObjectTree : public ibPanel {
	public:

		ibVisualEditorObjectTree(ibVisualEditor* owner, wxWindow* parent, int id = wxID_ANY);
		virtual ~ibVisualEditorObjectTree() override;

		// The icons of the classes a control may be made of — the tab's answer's Classes (the desktop's tree took them
		// from the registry of control classes).
		void CreateTree(const ibProtocolNode& classes);

		void OnEditorLoaded();
		void OnEditorRefresh();
		void OnObjectSelected(ibValueFrame* obj);
		void OnObjectExpanded(ibValueFrame* obj);
		void OnPropertyModified(ibProperty* prop);

		// The holder whose property that is — none: no layer's (the attribute tree's FindEntry).
		ibValueLayerObject* FindEntry(const ibPropertyObject* owner) const;
		// …and a control's command bar's, by the control's id — none: no bar of it in the tree.
		ibValueLayerObject* FindEntry(long long controlId) const;

		// THE DESKTOP'S SelectCommandItem — a layer's node selected after an edit of it, the inspector showing it: the
		// holder, or a control's command or submenu by its path among the bar's (one just added, pasted, moved).
		void SelectCommandItem(const ibValueLayerObject* layer);
		void SelectCommandItem(long long controlId, const std::vector<unsigned int>& path);

	private:

		// The tree drawn anew from the form: the selected command bar's row kept, the rows opened as the form has them.
		void RebuildTree();
		// A control's row under the parent's (none: the root), its command bar's rows and its children's — its node beside
		// it, its children the control's in their order (the host lays each in at its place).
		void AddControl(ibValueFrame* control, const ibProtocolNode& node, const wxTreeItemId& parent);
		// The desktop's "Command interface" node under a control with a command bar (its node's state carries it) — its
		// commands and submenus under it, a submenu's under that, as its node has them (Layers, CommandBar).
		void AddCommandBar(ibValueFrame* obj, const ibProtocolNode& node, const wxTreeItemId& parent);

		// The row says the control's name and class; the selected control's row is selected.
		void UpdateItem(const wxTreeItemId& row, ibValueFrame* control);

		// The picture of a class among the tree's (CreateTree) — none: wxNOT_FOUND.
		int GetPictureIndex(const wxString& className) const;

		// What a row stands for — none for no row.
		ibVisualEditorObjectTreeItemData* GetItemData(const wxTreeItemId& row) const;
		// …the control of it — none for a command bar's row.
		ibValueFrame* GetControl(const wxTreeItemId& row) const;

		// A tree item's payload selected — a control node to the visual editor (which also scrolls to it), a layer's to
		// the inspector.
		void SelectItemData(ibVisualEditorObjectTreeItemData* data);

		void OnSelChanged(wxTreeEvent& event);
		void OnRightClick(wxTreeEvent& event);
		void OnKeyDown(wxTreeEvent& event);
		void OnBeginDrag(wxTreeEvent& event);
		void OnEndDrag(wxTreeEvent& event);
		void OnExpansionChange(wxTreeEvent& event);

		ibVisualEditor* m_formHandler = nullptr;
		ibTreeCtrl* m_tree = nullptr;

		std::map<ibValueFrame*, wxTreeItemId> m_controlItems;
		std::map<wxString, int> m_pictureIndex;

		// THE LAYERS' HOLDERS — a control's command bar by the control's id, a command or a submenu of it by the id and its
		// path: made as the tree is built, kept by those while it is built anew, gone with the node.
		std::map<long long, std::unique_ptr<ibValueCommandBar>> m_commandBars;
		std::map<std::pair<long long, std::vector<unsigned int>>, std::unique_ptr<ibValueCommandBarItem>> m_commandBarItems;
		std::map<const ibValueLayerObject*, wxTreeItemId> m_layerItemMap;

		// The form as the tree last showed it — each control, its class and name in order, nested as they are: a draw
		// that changes none of them leaves the tree alone.
		wxString m_shape;

		wxTreeItemId m_dragged;   // the row taken in a drag, until it is dropped

		// THE TREE FOLLOWING THE EDITOR, not the person: a row it selects is not selected in the editor again, a row it
		// opens or closes is not the form's expansion changed.
		bool m_selecting = false;
		bool m_expanding = false;
	};

	// What a row of the object tree stands for: a control, or a layer of one (a command bar, a command of it).
	class ibVisualEditorObjectTreeItemData : public wxTreeItemData {
	public:
		explicit ibVisualEditorObjectTreeItemData(ibValueFrame* object) : m_object(object) {}
		explicit ibVisualEditorObjectTreeItemData(ibValueLayerObject* layerObject) : m_layerObject(layerObject) {}
		ibValueFrame* GetObject() const { return m_object; }
		ibValueLayerObject* GetLayerObject() const { return m_layerObject; }
	private:
		ibValueFrame* m_object = nullptr;
		ibValueLayerObject* m_layerObject = nullptr;
	};

	//////////////////////////////////////////////////////////////////////////////////////////
	// ibVisualEditorAttributeTree — THE DESKTOP'S (studio visualEditorAttributeTree.cpp) OVER THE SERVER'S WALK: the
	// form's attributes and their composition are the server's (its holders, their source explorers, the metadata), so
	// its rows are — the answer's AttributeTree, a row's composition asked when it is expanded (Composition). The holder a
	// root row carries is the client's (ibFormAttributeValue): its properties the server's inspector's rows. Every action
	// is the server's editor's door (`Attribute`), the form as it stands asked with.
	//////////////////////////////////////////////////////////////////////////////////////////

	class ibVisualEditorAttributeTreeItemData;   // a row's data — below

	class ibVisualEditorAttributeTree : public ibPanel {
	public:

		ibVisualEditorAttributeTree(ibVisualEditor* owner, wxWindow* parent, int id = wxID_ANY);
		virtual ~ibVisualEditorAttributeTree() override;

		// THE ROWS DRAWN — the tree built anew when they, or the form's `attributes` they are of, say other than it shows
		// (the desktop's RebuildTree, on its commands): the selected attribute kept by its id, an expanded row's
		// composition asked again as it opens.
		void Draw(const ibProtocolNode& rows, const ibProtocolNode& attributes);

		// The holder whose property that is — none: no attribute's.
		ibFormAttributeValue* FindEntry(const ibPropertyObject* owner) const;
		// THE ATTRIBUTE A DOOR SHOWS (its answer's Attribute, Column) — its row lit (a column's: the attribute opened, the
		// column's row), its holder the editor's current element, shown in the inspector. False: no such row.
		bool SelectAttribute(long long attributeId, long long columnId);

		// ⭐ THE SOURCE WINDOW — the desktop's (frontend advpropSource.cpp): the tree the selected control's Source of
		// that `name` offers (the server's, asked as the window opens — Editor), a reference opened as the tree opens it
		// (Composition) and filtered by what the control may be bound to (`filter`), the binding's own row selected; OK —
		// `binding` the row's path. False: cancelled, or nothing.
		bool PickSource(wxWindow* parent, const wxString& name, ibProtocol::ibSchema::ibProperties::ibSourceDataType filter,
			ibSourceDescription& binding);

	protected:

		void OnSelChanged(wxTreeEvent& event);
		void OnContextMenu(wxContextMenuEvent& event);        // right-click anywhere (incl. empty)
		void OnActivated(wxTreeEvent& event);                 // double-click → activate properties
		void OnItemExpanding(wxTreeEvent& event);             // the node's composition asked each time it opens
		void OnBeginDrag(wxTreeEvent& event);                 // drag a node onto the form → a bound control
		void OnAdd(wxCommandEvent& event);
		void OnAddColumn(wxCommandEvent& event);              // add a column to a value-table attribute
		void OnEdit(wxCommandEvent& event);                   // inline rename (EditLabel)
		void OnRemove(wxCommandEvent& event);
		void OnSetMain(wxCommandEvent& event);
		void OnProperties(wxCommandEvent& event);             // show inspector
		void OnCopy(wxCommandEvent& event);                   // clipboard copy (the attribute's node of the form)
		void OnCut(wxCommandEvent& event);                    // clipboard copy + remove (undoable)
		void OnPaste(wxCommandEvent& event);                  // clipboard paste (made on the server)
		void OnEndLabelEdit(wxTreeEvent& event);              // the name given — the server takes or refuses it

	private:

		// The rows under one, as the server wrote them — each with its item data; one with a composition of its own not yet
		// asked gets the desktop's dummy [+].
		void AppendRows(const wxTreeItemId& parent, const ibProtocolNode& rows);
		// …and the rows under a row with a composition of its own, asked of the server (Composition): false — refused.
		bool FetchComposition(const ibVisualEditorAttributeTreeItemData* data, ibProtocolNode& rows) const;

		// The holder the tree item carries — what the inspector selects.
		ibFormAttributeValue* GetEntryFromItem(const wxTreeItemId& item) const;

		// Select the tree item carrying this attribute (0 = none), by its id — the rows are built anew under the same ids.
		void SelectEntry(long long id);

		// The single decode-and-select point (the desktop's) — the holder the editor's current element: shown in the
		// inspector, what the server says of it received (ibFormAttributeValue::Receive).
		void SelectInInspector(ibFormAttributeValue* entry);

		// A row under a value-table attribute carries no holder — its column's (the path [attribute, column]) shown in
		// the inspector instead. True when it handled the item (the caller then skips the holder path).
		bool SelectColumnInInspector(const wxTreeItemId& item);
		// …and the row of that column selected — the attribute's row opened so its columns are asked; false: not there.
		bool SelectColumn(long long attributeId, long long columnId);

		ibVisualEditor* m_formHandler = nullptr;
		ibTreeCtrl* m_tcAttributes = nullptr;
		// A row's picture as the server names it → its place in the tree's list, added once.
		std::map<wxString, int> m_pictureIndex;

		// THE HOLDERS — one per root row, by the attribute's id; made by the row, and gone with it.
		std::map<long long, std::unique_ptr<ibFormAttributeValue>> m_entries;
		// …and a value table's column of one, by the attribute's id and the column's: made as its row is selected, gone
		// with the attribute.
		std::map<std::pair<long long, long long>, std::unique_ptr<ibFormAttributeValue>> m_columns;

		// The rows and the attributes as the tree last showed them — a draw that says the same leaves the tree alone
		// (expanded rows stay so).
		ibProtocolNode m_rows;
		ibProtocolNode m_attributes;
		// The attribute selected, by its id.
		long long m_selectedId = 0;

		// True while the tree is torn down and re-appended — a selection changed then is no person's.
		bool m_rebuilding = false;

		wxDECLARE_EVENT_TABLE();
	};

	class ibVisualEditorAttributeTreeItemData : public wxTreeItemData {
	public:
		// A ROOT node carries the attribute HOLDER — the selectable; a COMPOSITION node (a field / table section /
		// reference target, asked on expand) passes entry == nullptr and carries the binding PATH (head = attribute id)
		// + view flags, as the server wrote them — what it is asked with again. A non-empty refTypes list means "expand me
		// through a reference-as-source"; m_loaded — its rows are there and not asked: written inline, or asked once by the
		// source window, which lives for one choice.
		ibVisualEditorAttributeTreeItemData(ibFormAttributeValue* entry, const std::vector<ibSourceHop>& path,
			const std::vector<ibAppMetaId>& refTypes = {}, bool tableSection = false, ibClassId dropControl = 0,
			bool underList = false)
			: m_entry(entry), m_path(path), m_refTypes(refTypes), m_tableSection(tableSection), m_dropControl(dropControl),
			m_underList(underList) {}
		// A COMMAND node of the navigator: carries a draggable command projection as a HOP PATH (ibCommandDescription) —
		// SYMMETRIC to a source node carrying its binding path. A command is a 1-hop [metaId]; a table command a 2-hop
		// [source, action]. Dragged onto the form → a bound button.
		explicit ibVisualEditorAttributeTreeItemData(const ibCommandDescription& commandDesc)
			: m_commandDesc(commandDesc) {}
		const ibCommandDescription& GetCommandDesc() const { return m_commandDesc; }
		ibFormAttributeValue* GetEntry() const { return m_entry; }
		const std::vector<ibSourceHop>& GetPath() const { return m_path; }
		const std::vector<ibAppMetaId>& GetRefTypes() const { return m_refTypes; }
		bool HasRef() const { return !m_refTypes.empty(); }
		bool IsTableSection() const { return m_tableSection; }
		bool IsLoaded() const { return m_loaded; }
		void SetLoaded() { m_loaded = true; }
		// The control-class CLSID this node maps to (0 = not draggable) — the server's, the drag's gate.
		ibClassId GetDropControl() const { return m_dropControl; }
		bool IsUnderList() const { return m_underList; }
		// What the row adds in itself, as the server's Menu says it (Column — a value table's attribute, an object's
		// tabular section: Add column) — a root row's is its holder's.
		const ibProtocolNode& GetMenu() const { return m_menu; }
		void SetMenu(const ibProtocolNode& menu) { m_menu = menu; }
	private:
		ibFormAttributeValue* m_entry = nullptr;
		std::vector<ibSourceHop> m_path;
		std::vector<ibAppMetaId> m_refTypes;
		bool m_tableSection = false;
		ibClassId m_dropControl = 0;
		bool m_underList = false;
		bool m_loaded = false;
		ibProtocolNode m_menu;
		ibCommandDescription m_commandDesc;
	};

	//////////////////////////////////////////////////////////////////////////////////////////
	// ibVisualEditorCommandTree — THE DESKTOP'S (studio visualEditorCommandTree.cpp) OVER THE SERVER'S GATHER: the
	// commands the form can bind are the server's (GatherFormCommands), so its rows are — the answer's CommandTree, the
	// three sections and what is in them. A form command's row carries its id, and the holder by it is the client's
	// (ibFormCommandValue): its properties the server's inspector's rows. Every action is the server's editor's door
	// (`FormCommand`), the form as it stands asked with.
	//////////////////////////////////////////////////////////////////////////////////////////

	class ibVisualEditorCommandTree : public ibPanel {
	public:

		ibVisualEditorCommandTree(ibVisualEditor* owner, wxWindow* parent, int id = wxID_ANY);
		virtual ~ibVisualEditorCommandTree() override;

		// THE ROWS DRAWN — the tree built anew when they say other than it shows (the desktop's RebuildTree): the selected
		// row kept by its command.
		void Draw(const ibProtocolNode& rows);

		// The holder whose property that is — none: no form command's.
		ibFormCommandValue* FindEntry(const ibPropertyObject* owner) const;

	protected:

		void OnBeginDrag(wxTreeEvent& event);      // drag a command onto the form -> a bound command button
		void OnContextMenu(wxContextMenuEvent& event);   // right-click IN THE FORM COMMANDS GROUP -> add / copy / paste / delete
		void OnSelChanged(wxTreeEvent& event);     // selection CHANGED -> show the form command in the inspector

	private:

		// The rows under one, as the server wrote them — a group's under it, a command's with its picture (into `images`);
		// the one carrying `keepDesc` given back in `keepNode`.
		void AppendRows(const wxTreeItemId& parent, const ibProtocolNode& rows, wxImageList* images,
			const ibCommandDescription& keepDesc, wxTreeItemId& keepNode);

		void AddCommand();                         // create a form-local command (property object) + reveal in the inspector
		void CopyCommand();                        // copy the selected form command to the clipboard (oes_clipboard_command)
		void CutCommand();                         // copy + delete the selected form command
		void PasteCommand();                       // paste a clipboard form command as a fresh entry on the form
		void DeleteCommand();                      // delete the selected form command from the form

		ibFormCommandValue* SelectedFormCommand() const;   // the selected node's FORM COMMAND, else null
		void SelectCommand(long long id);          // land the row on a form command BY IDENTITY (like the attribute tree's SelectEntry)
		void RevealSelectedCommand();              // surface the selected form command in the inspector (both click paths)

		ibVisualEditor* m_formHandler = nullptr;
		ibTreeCtrl* m_tcCommands = nullptr;
		wxTreeItemId m_formCommandsGroup;          // the "Form commands" section node — the ONLY place the menu shows

		// THE HOLDERS — one per form command's row, by its id; made by the row, and gone with it.
		std::map<long long, std::unique_ptr<ibFormCommandValue>> m_entries;

		// The rows as the tree last showed them — a draw that says the same leaves the tree alone.
		wxString m_shape;
		// The row selected, by its command.
		ibCommandDescription m_selectedDesc;

		bool m_rebuilding = false;                 // suppress OnSelChanged while the rows churn (same guard as the attribute tree)

		wxDECLARE_EVENT_TABLE();
	};

	//////////////////////////////////////////////////////////////////////////////////////////

	class ibVisualEditorItemPopupMenu : public ibMenu {
	public:

		ibVisualEditorItemPopupMenu(ibVisualEditor* owner, wxWindow* parent, ibValueFrame* obj);

	private:

		void OnMenuEvent(wxCommandEvent& event);
		void OnUpdateEvent(wxUpdateUIEvent& event);

		ibValueFrame* m_object = nullptr;
		ibVisualEditor* m_formHandler = nullptr;

		// The classes the control adds in itself (its class's Menu — the desktop's PrepareDefaultMenu), by their items'
		// place from the first id.
		std::vector<wxString> m_classNames;
	};

public:

	ibVisualEditorHost* GetVisualEditor() const { return m_visualEditor; }
	ibVisualEditorObjectTree* GetObjectTree() const { return m_objectTree; }
	ibVisualEditorAttributeTree* GetAttributeTree() const { return m_attributeTree; }
	ibVisualEditorCommandTree* GetCommandTree() const { return m_commandTree; }

	ibValueForm* GetValueForm() const { return m_visualEditor->GetValueForm(); }

	ibModuleEditDocument* GetEditorDocument() const { return m_document; }

	// The tab's view activated again — its menu and toolbar asked anew, for the page now shown.
	void Activate() const;

	// View-only follows the application (the View's State.ReadOnly — opened read-only, or locked by another).
	bool IsEditable() const { return !m_readOnly; }
	void SetReadOnly(bool readOnly = true) { m_readOnly = readOnly; }

	void ActivateEditor();

protected:

	// Notify every observer of the corresponding event
	void NotifyEditorLoaded();
	void NotifyEditorRefresh();
	void NotifyObjectSelected(ibValueFrame* obj, bool force = false);

	void NotifyPropertyModified(ibProperty* prop);

public:

	ibVisualEditor(ibModuleEditDocument* document, ibVisualEditorNotebook* parent, int id = wxID_ANY);
	virtual ~ibVisualEditor();

	void CreateWideGui();

	// THE DESKTOP'S DOORS (designer/win/editor/visualEditor/visualEditorCmdProc.cpp) OVER THE FORM'S NODE: what its
	// command processor did to the controls is done to the node — a command of the form before and after it — and the
	// form drawn again. A new control is its class's from the tab's answer (Classes, Node), put where a parent takes it
	// (ibValueFrame::FilterChild, the server's) under ids and a name of the form's own; the clipboard is this computer's.
	void CreateObject(const wxString& name);
	// …and a control bound to a source dropped on one (an attribute tree's row), and a command dropped on one (a command
	// tree's row): what is made of them is the server's to say (its metadata) — asked with the form as it stands, the
	// answer the command's form.
	void CreateBoundControl(ibValueFrame* parentHint, const ibSourceDescription& desc);
	void CreateCommandButton(ibValueFrame* target, const ibCommandDescription& desc);
	// Set by the drop resolver right before ApplyDrop when the drop landed on a command-bar TOOLBAR (form or tablebox):
	// the command joins THAT bar as a new item instead of spawning a free button — the bar by the id of the control it
	// is of. CreateCommandButton reads then clears it; 0 for any other drop.
	void SetPendingDropBar(long long controlId) { m_pendingDropBar = controlId; }
	// (Re)attach a drop target to every table's own window — its grid swallows the OS drop before the form-canvas
	// target sees it, so drops over the rows need the table's own target. Called on editor refresh.
	void WireTableDrops(ibValueFrame* obj);
	void RemoveObject(ibValueFrame* obj);
	void CutObject(ibValueFrame* obj);
	void CopyObject(ibValueFrame* obj);
	bool PasteObject(ibValueFrame* dstObject);

	void MovePosition(ibValueFrame* obj, bool right, unsigned int num = 1);
	// …and under `parent`, at `toPos` among its children — the desktop's table moved a column so by its header
	// (OnColumnReordered): done once the event that moved it is over, as the form drawn anew builds that table anew.
	void MovePosition(ibValueFrame* obj, ibValueFrame* parent, unsigned int toPos);
	// ⭐ OPEN OR CLOSED IN THE TREE IS THE FORM'S — saved with it (Expanded, as SaveNode writes it) and undone as a
	// command, as the desktop's was: the control, and — closed — every one under it, — opened — every one it is under.
	void ExpandObject(ibValueFrame* obj, bool expand);

	// ⭐ AN EDIT IS THE CLIENT'S — the control's node in the form takes the property (as the server's WriteData writes
	// it: under its name, its node value) and the control is drawn again with it, by a patch of the frame; a layer's (the
	// command bar's, a command's of it) in the control's node, the form drawn again by the server; an attribute's, a form
	// command's — the server's editor's door (Set). An event given a handler writes its procedure first (ModifyEvent).
	void ModifyProperty(ibProperty* prop, const ibVariant& oldValue, const ibVariant& newValue);

	// …and the attribute tree's, by the attribute's id (`Attribute`) — the server's editor's doors of the same names:
	// a new one (String, uniquely named) and a pasted one, its name given (false: refused — empty, or another's), the main
	// one (none: null); the tree lands on what the answer shows (Execute).
	void CreateAttribute();
	void RemoveAttribute(ibFormAttributeValue* entry);
	void CutAttribute(ibFormAttributeValue* entry);
	void CopyAttribute(ibFormAttributeValue* entry);
	void PasteAttribute();
	bool RenameAttribute(ibFormAttributeValue* entry, const wxString& newName);
	void SetMainAttribute(ibFormAttributeValue* entry);
	// …a value table's column (the desktop's OnAddColumn), or a column the form adds to the rows of a tabular section of
	// the attribute's object — `path` the section's row [attribute, section] (#785); the tree lands on the new one. And
	// such a column removed by its id.
	void AddColumn(long long attributeId, const std::vector<ibSourceHop>& path = {});
	void RemoveColumn(long long attributeId, long long columnId);

	// …and the command tree's, by the form command's id (`FormCommand`): a new one (uniquely named, its Action empty) and
	// a pasted one — its id, the tree lands on it (0: refused).
	long long CreateFormCommand();
	void RemoveFormCommand(ibFormCommandValue* entry);
	void CutFormCommand(ibFormCommandValue* entry);
	void CopyFormCommand(ibFormCommandValue* entry);
	long long PasteFormCommand();

	void Undo();
	void Redo();

	// The form opened as the runtime shows it — the form as it stands handed with it (the desktop's TestForm).
	void TestForm();

	bool CanUndo() const { return m_cmdProc.CanUndo(); }
	bool CanRedo() const { return m_cmdProc.CanRedo(); }

	bool CanPasteObject() const;
	bool CanCopyObject() const;
	bool CanPasteAttribute() const;
	bool CanPasteFormCommand() const;

	// Object will not be selected if it already is selected, unless force = true
	// Returns true if selection changed, false if already selected
	bool SelectObject(ibValueFrame* obj, bool force = false, bool notify = true);

	void ScrollToObject(ibValueFrame* obj);

	// THE ONE SELECTION — kept by the control's id: a form drawn anew is made of other controls, the same ids. None
	// found — the form.
	ibValueFrame* GetSelectedObject() const;

	// ⭐ THE CURRENT ELEMENT — the desktop's (SetCurrentElement), when it is no control: an attribute, a column of one, a
	// form command, a layer of this form. No control selected, its highlight dropped (no "two selected"), and the
	// inspector shows it — soft: an open one filled, never popped open.
	void SetCurrentElement(ibPropertyObject* element);
	// …the one current — the selected control, or else the element set, while a tree holds it still (a holder whose row
	// is gone went with it): none.
	ibPropertyObject* GetCurrentElement() const;

	// SHOW the current element in the inspector — the explicit "Properties": the inspector raised.
	void ShowCurrentElement(bool forceOpen = true);
	// …and REFRESH it, the desktop's: what it shows read anew after a command.
	void RefreshCurrentElement();

	void RefreshEditor() { NotifyEditorRefresh(); }

	// THE FORM AS A COMMAND LEAVES IT — drawn (by what `patch` changed; none: whole), each control built anew reading
	// its rows and every one its values from its node, the selection the control with that id; its attributes' and its
	// commands' trees as the server's last answer about it wrote them (`trees`: AttributeTree, CommandTree). Handed to
	// the server as it is drawn (SaveForm) — a command's, an undo's, a redo's alike. No control selected — the attribute
	// the answer shows the current element (`attribute`, a column of it: `column`; none: 0).
	void Draw(const ibProtocolNode& form, const ibProtocolNode& trees, const ibProtocolNode& patch, long long selected,
		long long attribute = 0, long long column = 0);
	// …and the same form as the server drew it again (State Redraw — the application under it changed: a field's type, in
	// another tab): drawn whole with its trees, the selection kept, no command — the rows held are of the drawing before,
	// each asked again as it is shown.
	void Draw(const ibProtocolNode& answer);
	// …and a control drawn as its properties say, the desktop's (ibVisualHost::UpdateControl): what of them its node does
	// not hold put in it.
	void UpdateControl(ibValueFrame* control);

	// ⭐ THE FORM FROM THE TAB'S ANSWER — drawn (Form), the tree's icons and the classes a control is made of (Classes); a
	// control's rows asked as it is shown (FetchRows). The desktop's LoadForm read the metaobject in its own process.
	bool LoadForm(const ibProtocolNode& answer);
	// …and handed back whole when it has changed since (Change with Form): the server loads it over the one it holds,
	// and every request after it is asked about that one — none carries the form it is about.
	bool SaveForm();

private:

	void Execute(ibVisualEditorCmd* cmd);
	// ⭐ A DOOR OF THE SERVER'S EDITOR — over the form the server holds (the one last handed), or over another the request
	// carries (Form — a layer's edit), its answer the command's form: drawn, its controls' rows kept, its trees, the
	// selection it names (Selected; none: as it was) — a command the server did, its form not handed back (Receive).
	// False — refused: nothing done.
	bool Execute(const ibProtocolNode& request, ibProtocolNode& answer);

	// The node of the attribute (`owner` Attributes) or command (FormCommands) with that id put on the clipboard in that
	// format — what Paste hands to the server's editor.
	void CopyEntry(const char* owner, long long id, const wxString& format, const wxString& name);
	// …that node itself — the system's clipboard, so another window, another studio, pastes it; `name` its text.
	void CopyEntry(const ibProtocolNode& entry, const wxString& format, const wxString& name);
	// …and the one on it, in that format — none: an empty node.
	ibProtocolNode PasteEntry(const wxString& format) const;

	void DoRemoveObject(ibValueFrame* obj, bool cutObject);

	// ⭐ A CONTROL'S ROWS ARE ASKED AS IT IS SHOWN — held (m_rows), else the server's editor's Rows of that control: a
	// door's answer carries none, the inspector fetches them (ibVisualEditorHost::Fetch), a layer of the control too.
	// Every new control's rode each answer before, the inspector shown or not (2026-10-22). False: no answer.
	bool FetchRows(long long controlId);
	// AN ANSWER RECEIVED — all of it but its form: its controls' rows held by their ids (m_rows), those it changed marked
	// (m_rowsChanged); its attributes' and its commands' trees given in `trees`.
	void Receive(const ibProtocolNode& answer, ibProtocolNode& trees);
	// A control receives its rows — the answers' (m_rows) — when it has none (the client's controls declare none) or an
	// answer changed them (m_rowsChanged): as the host reads its node (ibVisualEditorHost::ReadControl), its values after.
	void Receive(ibValueFrame* control);
	// …and each control of the node whose rows an answer changed while its node stayed as it was, which the host does not
	// read again — the one the inspector shows, its rows just fetched (ibVisualEditorHost::Fetch).
	void Receive(const ibProtocolNode& node);

	// A SOURCE PATH as the attribute tree's rows write it (Path — its hops, items {Id, Type}): what a row is asked
	// about again (Composition) and what a drop binds (BoundControl).
	static void WritePath(ibProtocolNode& node, const std::vector<ibSourceHop>& path);
	// …and a COMMAND's, as the command tree's rows write it (CommandPath — its hops, items {Id}; Kind): what a drop binds.
	static void WritePath(ibProtocolNode& node, const ibCommandDescription& desc);
	// …an object receives its values, as its node has them now — a control's, a layer's (a scalar the wire brings back a
	// field).
	static void Receive(ibPropertyObject* object, const ibProtocolNode& node);

	long long m_selected = 0;   // the selected control's id — the form's when none other is; none: the element is current
	// The current element when it is no control (SetCurrentElement) — a tree's holder; read through GetCurrentElement.
	ibPropertyObject* m_element = nullptr;

	// A command dropped on a command-bar toolbar joins THAT bar (the id of its control). EVERY drop resolver sets this
	// fresh, so it always reflects the CURRENT drop. CreateCommandButton reads + clears it. See SetPendingDropBar.
	long long m_pendingDropBar = 0;

	// THE FORM AS IT IS EDITED — its node from the tab's answer, each command's after it: what the host draws, and what
	// goes back to the server whole. Never changed in place: a command holds the one before.
	ibProtocolNode m_formNode;
	// Its attributes' and its commands' trees, as the server's last answer about it wrote them (AttributeTree,
	// CommandTree) — a command holds the ones before it with the form.
	ibProtocolNode m_trees;
	// The classes a control may be made of, as the tab's answer had them (Name, Picture, Type, Menu).
	ibProtocolNode m_classes;
	// Each control's rows, by its id — asked (FetchRows), or the edited control's that its edit's answer brought: an answer
	// about the form changed lets the others go, they are of the form before it.
	std::map<long long, ibProtocolNode> m_rows;
	// …and the controls whose rows an answer changed, until each receives them as it is drawn: the rest keep theirs.
	std::set<long long> m_rowsChanged;

	ibCommandProcessor m_cmdProc;

	//Elements form
	ibVisualEditorHost* m_visualEditor = nullptr;
	ibVisualEditorObjectTree* m_objectTree = nullptr;
	ibVisualEditorAttributeTree* m_attributeTree = nullptr;
	ibVisualEditorCommandTree* m_commandTree = nullptr;   // command navigator (its own panel)

	//Document & view
	ibModuleEditDocument* m_document;
	// The notebook it is the Designer page of — an event's procedure is its Code page's (ModifyEvent).
	ibVisualEditorNotebook* m_visualNotebook;

	//Splitter for studio
	ibSplitterWindow* m_splitter = nullptr;
	//Splitter between the control tree and the attribute tree
	ibSplitterWindow* m_treeSplitter = nullptr;
	//Splitter between the attribute tree and the command navigator (the right pane's own split)
	ibSplitterWindow* m_rightSplitter = nullptr;

	// One-shot guard: the three splitter sashes are balanced (canvas strip + equal-thirds navigators) on the FIRST
	// real size, then left to gravity — so a later manual drag is not overwritten. See CreateWideGui's size hook.
	bool m_layoutBalanced = false;

	bool m_readOnly = false;

	//access to private object
	friend class ibVisualEditorNotebook;
	friend class ibVisualEditorHost;
	friend class ibVisualEditorObjectTree;
	friend class ibVisualEditorAttributeTree;
	friend class ibVisualEditorCommandTree;
	friend class ::ibFormAttributeValue;
	friend class ::ibFormCommandValue;
	friend class ::ibValueLayerObject;
	friend class ::ibValueCommandBar;
	friend class ::ibValueCommandBarItem;
	friend class ::ibValueCommandBarSubmenu;
};

public:

	ibVisualEditorNotebook(ibModuleEditDocument* document, wxWindow* parent, wxWindowID id, long flags) :
		ibAuiNotebook(parent, id, wxDefaultPosition, wxDefaultSize, ibAUI_NB_BOTTOM | ibAUI_NB_TAB_FIXED_WIDTH),
		m_visualEditor(new ibVisualEditor(document, this)), m_codeEditor(new ibCodeEditorStudio(document, this)) {
		CreateVisualEditor(document, parent, id, flags);
	}

	virtual ~ibVisualEditorNotebook() {
		DestroyVisualEditor();
	}

	void CreateVisualEditor(ibModuleEditDocument* document, wxWindow* parent, wxWindowID id, long flags);
	void DestroyVisualEditor();

	// A control the palette or the Form menu adds — done once the menu is gone, on the Designer page.
	void CreateControl(const wxString& controlName) {
		CallAfter([this, controlName]() {
			m_visualEditor->CreateObject(controlName);
			if (ibAuiNotebook::GetSelection() != wxNOTEBOOK_PAGE_DESIGNER)
				ibAuiNotebook::SetSelection(wxNOTEBOOK_PAGE_DESIGNER);
		});
	}

	// THE DESKTOP'S ModifyEvent — an event given a handler: its procedure in the module renamed, deleted, found or
	// written from the template with the event's parameters, and the Code page shown on it.
	void ModifyEvent(ibProperty* event, const ibVariant& oldValue, const ibVariant& newValue);

	// The form opened as the runtime shows it (the Form menu's Test form).
	void TestForm() { m_visualEditor->TestForm(); }

	void Copy() {
		if (ibAuiNotebook::GetSelection() == wxNOTEBOOK_PAGE_DESIGNER) {
			if (m_visualEditor->CanCopyObject())
				m_visualEditor->CopyObject(m_visualEditor->GetSelectedObject());
		}
		else if (ibAuiNotebook::GetSelection() == wxNOTEBOOK_PAGE_CODE_EDITOR) {
			m_codeEditor->Copy();
		}
	}

	void Paste() {
		if (ibAuiNotebook::GetSelection() == wxNOTEBOOK_PAGE_DESIGNER) {
			m_visualEditor->PasteObject(m_visualEditor->GetSelectedObject());
		}
		else if (ibAuiNotebook::GetSelection() == wxNOTEBOOK_PAGE_CODE_EDITOR) {
			m_codeEditor->Paste();
		}
	}

	void SelectAll() {
		if (ibAuiNotebook::GetSelection() == wxNOTEBOOK_PAGE_CODE_EDITOR) {
			m_codeEditor->SelectAll();
		}
	}

	bool Undo();
	bool Redo();

	bool CanUndo() const;
	bool CanRedo() const;

	void FindText(const wxString& findString, int wxflags) {
		m_codeEditor->FindText(findString, wxflags);
		if (ibAuiNotebook::GetSelection() != wxNOTEBOOK_PAGE_CODE_EDITOR)
			ibAuiNotebook::SetSelection(wxNOTEBOOK_PAGE_CODE_EDITOR);
	}

	void ShowGotoLine() {
		m_codeEditor->ShowGotoLine();
		if (ibAuiNotebook::GetSelection() != wxNOTEBOOK_PAGE_CODE_EDITOR)
			ibAuiNotebook::SetSelection(wxNOTEBOOK_PAGE_CODE_EDITOR);
	}

	void ShowMethods() {
		m_codeEditor->ShowMethods();
		if (ibAuiNotebook::GetSelection() != wxNOTEBOOK_PAGE_CODE_EDITOR)
			ibAuiNotebook::SetSelection(wxNOTEBOOK_PAGE_CODE_EDITOR);
	}

	void SyntaxControl() {
		if (ibAuiNotebook::GetSelection() != wxNOTEBOOK_PAGE_CODE_EDITOR)
			ibAuiNotebook::SetSelection(wxNOTEBOOK_PAGE_CODE_EDITOR);
		m_codeEditor->SyntaxControl();
	}

	void SetCurrentLine(int line, bool setLine = true) {
		if (ibAuiNotebook::GetSelection() != wxNOTEBOOK_PAGE_CODE_EDITOR)
			ibAuiNotebook::SetSelection(wxNOTEBOOK_PAGE_CODE_EDITOR);
		m_codeEditor->SetCurrentLine(line, setLine);
	}

	// ⭐ ONE ANSWER OPENS BOTH PAGES — the tab's: the form to the Designer page, the module's text to the Code page.
	bool LoadForm(const ibProtocolNode& answer) {
		return m_visualEditor->LoadForm(answer) &&
			m_codeEditor->LoadModule(answer);
	}

	bool IsEditable() const {
		return m_visualEditor->IsEditable() &&
			m_codeEditor->IsEditable();
	}

	ibVisualEditor* GetVisualEditor() const { return m_visualEditor; }
	ibCodeEditor* GetCodeEditor() const { return m_codeEditor; }

	void RefreshEditor() {

		if (m_visualEditor != nullptr)
			m_visualEditor->RefreshEditor();

		if (m_codeEditor != nullptr)
			m_codeEditor->RefreshEditor();
	}

	ibValueForm* GetValueForm() const { return m_visualEditor->GetValueForm(); }
	ibVisualHostClient* GetVisualHost() const { return m_visualEditor->GetVisualEditor(); }

	void ActivateEditor();

protected:
	//A general selection function
	virtual int DoModifySelection(size_t n, bool events) override {
		ibAuiNotebook::Freeze();
		const int selection = ibAuiNotebook::DoModifySelection(n, events);
		ibAuiNotebook::Thaw();
		return selection;
	}
private:

	void OnPageChanged(ibAuiNotebookEvent& event);

	ibVisualEditor* m_visualEditor;
	ibCodeEditorStudio* m_codeEditor;
};

///////////////////////////////////////////////////////////////////////////////
// ibFormAttributeValue
///////////////////////////////////////////////////////////////////////////////

// THE DESKTOP'S ATTRIBUTE HOLDER, AS ITS TREE AND ITS INSPECTOR HAVE IT (frontend visualView/ctrl/formAttribute.h) — the
// attribute is the server's (frmserver ibFormAttributeValue): its name and whether it is main are its row's, its
// properties the rows the server's inspector writes of it; a value given back is the editor's door, as a control's is
// (ModifyProperty).
class ibFormAttributeValue : public ibPropertyObject {
public:

	// …or the holder of a value table's column of it (`column`: its id) — the desktop's column info, a property object
	// of its own.
	ibFormAttributeValue(ibVisualEditorNotebook::ibVisualEditor* formHandler, long long id, long long column = 0);

	virtual ibString GetClassName() const override { return wxT("FormAttributeValue"); }
	virtual ibString GetObjectTypeName() const override { return m_name; }
	virtual bool IsEditable() const override;

	// ITS APPLICATION IS ITS FORM'S TAB — what a window its rows open asks the application (a composition's fields:
	// fetch {Tab, Request: {Kind: Fields, Text}}) the form's tab answers.
	virtual const ibMetaData* GetMetaData() const override { return &m_metaData; }

	// What the server says of it, asked as it is shown — the server's editor's Properties, with the form as it stands: the
	// attribute's rows, or its column's.
	virtual bool Fetch() override;
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) override;

	long long GetId() const { return m_attributeId; }
	long long GetColumnId() const { return m_columnId; }
	const wxString& GetName() const { return m_name; }
	bool IsMain() const { return m_main; }
	// What its row adds to the tree's menu (a value table's "Add column": Name Column) — as a class's Menu.
	const ibProtocolNode& GetMenu() const { return m_menu; }

	// Its row of the tree (Name, Main, Menu).
	void ReadRow(const ibProtocolNode& row);

private:

	// …each of its rows, the server's property (ibPropertySerializable).
	virtual ibProperty* CreateProperty(ibPropertyCategory* cat, ibDataNode&& row) override;

	ibVisualEditorNotebook::ibVisualEditor* m_formHandler;
	const long long m_attributeId;
	const long long m_columnId;
	const ibMetaData m_metaData;   // the form's tab
	wxString m_name;
	bool m_main = false;
	ibProtocolNode m_menu;
};

///////////////////////////////////////////////////////////////////////////////
// ibFormCommandValue
///////////////////////////////////////////////////////////////////////////////

// THE DESKTOP'S FORM COMMAND, AS ITS TREE AND ITS INSPECTOR HAVE IT (frontend visualView/ctrl/formCommand.h) — the
// command is the server's (frmserver ibFormCommandValue): its name its row's, its properties the rows the server's
// inspector writes of it; a value given back is the editor's door, as an attribute's is.
class ibFormCommandValue : public ibPropertyObject {
public:

	ibFormCommandValue(ibVisualEditorNotebook::ibVisualEditor* formHandler, long long id);

	virtual ibString GetClassName() const override { return wxT("FormCommandValue"); }
	virtual ibString GetObjectTypeName() const override { return m_name; }
	virtual bool IsEditable() const override;

	// What the server says of it, asked as it is shown — as an attribute's is.
	virtual bool Fetch() override;
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) override;

	long long GetId() const { return m_commandId; }
	const wxString& GetName() const { return m_name; }

	// Its row of the tree (Name).
	void ReadRow(const ibProtocolNode& row);

private:

	// …each of its rows, the server's property (ibPropertySerializable).
	virtual ibProperty* CreateProperty(ibPropertyCategory* cat, ibDataNode&& row) override;

	ibVisualEditorNotebook::ibVisualEditor* m_formHandler;
	const long long m_commandId;
	wxString m_name;
};

///////////////////////////////////////////////////////////////////////////////
// ibValueLayerObject
///////////////////////////////////////////////////////////////////////////////

// THE DESKTOP'S LAYER (frontend visualView/layers/commandBar.h), AS ITS TREE AND ITS INSPECTOR HAVE IT — what a control
// carries beside its children (Layers): its properties the rows the server wrote of it with the control's (Controls),
// its values its node in the control's. ⭐ AN EDIT IS THE CLIENT'S, of that node (the desktop's layer changed itself):
// the form so edited is drawn again by the server — what the bar shows is its to compose.
class ibValueLayerObject : public ibPropertyObject {
public:

	ibValueLayerObject(ibVisualEditorNotebook::ibVisualEditor* formHandler, long long controlId);

	virtual bool IsEditable() const override;

	// What it holds, fetched as it is shown: its rows with its control's (Controls — asked when none are held), in place
	// of what it had — a command's presentations (what its command is called, its picture) are its own and the server's
	// to say — and its values as its node has them now.
	virtual bool Fetch() override;
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) override;

	// Its node in the control's node — none: an empty node.
	virtual ibProtocolNode FindNode(const ibProtocolNode& control) const = 0;
	// …and its rows in the control's rows (Controls) — none: an empty node.
	virtual ibProtocolNode FindRows(const ibProtocolNode& control) const = 0;

	// THE DESKTOP'S LAYER MENU — what it fills the tree's popup with, and what a choice does.
	virtual void PrepareDefaultMenu(ibMenu* menu) const = 0;
	virtual void ExecuteMenu(int menuId) = 0;

	// Open in the tree (the desktop's) — a command always; the bar as it was left.
	virtual bool IsTreeExpanded() const { return true; }
	virtual void SetTreeExpanded(bool value) {}

	long long GetControlId() const { return m_controlId; }
	// Its node in the form as it is drawn — none: an empty node.
	ibProtocolNode GetNode() const;

protected:

	// …each of its rows, the server's property (ibPropertySerializable).
	virtual ibProperty* CreateProperty(ibPropertyCategory* cat, ibDataNode&& row) override;

	// The form as it stands with the command bar of this control given those commands and submenus under the one at
	// `under` (none: the bar itself) — each name free on the whole bar, drawn by the server, a command the editor's; then
	// the one at `selected` shown (none: nothing).
	void SetCommandItems(const std::vector<unsigned int>& under, const std::vector<ibProtocolNode>& items,
		const std::vector<unsigned int>& selected) const;

	// THE HOLDER'S MENU — the bar's, a submenu's: add a command, add a submenu, paste into it…
	void PrepareHolderMenu(ibMenu* menu) const;
	// …and the one chosen, for the holder at `under`: a new command or submenu (the server's — the desktop's
	// AddCommandItem, AddSubmenu) or the one copied put last in it, and shown. False: the menu was none of those three.
	bool ExecuteHolderMenu(const std::vector<unsigned int>& under, int menuId) const;

	ibVisualEditorNotebook::ibVisualEditor* m_formHandler;
	const long long m_controlId;
};

// The control's command bar — the desktop's "Command interface" node: its AutoFill, and its commands and submenus under
// it.
class ibValueCommandBar : public ibValueLayerObject {
public:

	ibValueCommandBar(ibVisualEditorNotebook::ibVisualEditor* formHandler, long long controlId) :
		ibValueLayerObject(formHandler, controlId) {
	}

	virtual ibString GetClassName() const override { return ibProtocol::ibView::ibFormDesigner::CommandBar; }
	virtual ibString GetObjectTypeName() const override { return ibProtocol::ibView::ibFormDesigner::CommandBar; }

	virtual ibProtocolNode FindNode(const ibProtocolNode& control) const override;
	virtual ibProtocolNode FindRows(const ibProtocolNode& control) const override;

	virtual void PrepareDefaultMenu(ibMenu* menu) const override;
	virtual void ExecuteMenu(int menuId) override;

	virtual bool IsTreeExpanded() const override { return m_treeExpanded; }
	virtual void SetTreeExpanded(bool value) override { m_treeExpanded = value; }

private:

	bool m_treeExpanded = true;
};

// A command of the bar — by its path among the bar's (each step its place among its holder's NodeChildren — the bar's,
// a submenu's: the bar reads them in order).
class ibValueCommandBarItem : public ibValueLayerObject {
public:

	ibValueCommandBarItem(ibVisualEditorNotebook::ibVisualEditor* formHandler, long long controlId, const std::vector<unsigned int>& path) :
		ibValueLayerObject(formHandler, controlId), m_path(path) {
	}

	virtual ibString GetClassName() const override { return ibProtocol::ibView::ibFormDesigner::CommandBarItem; }
	virtual ibString GetObjectTypeName() const override { return ibProtocol::ibView::ibFormDesigner::CommandBarItem; }

	// Its name stays unique among the bar's commands and submenus (the desktop's).
	virtual bool OnPropertyChanging(ibProperty* property, const ibVariant& newValue) override;

	virtual ibProtocolNode FindNode(const ibProtocolNode& control) const override;
	// …its own, by its name, among its bar's (Items) — none such: a new one's of its kind (CommandBarItem,
	// CommandBarSubmenu).
	virtual ibProtocolNode FindRows(const ibProtocolNode& control) const override;

	// Cut, copy, paste at its holder's end, delete, move within its holder, properties.
	virtual void PrepareDefaultMenu(ibMenu* menu) const override;
	virtual void ExecuteMenu(int menuId) override;

	const std::vector<unsigned int>& GetPath() const { return m_path; }

private:

	const std::vector<unsigned int> m_path;
};

// A submenu of the bar — the desktop's ibValueCommandBarSubmenu. Here a child of the bar as a command is — found by its
// path, named, cut, copied and moved the same way — and a holder besides: a command and a submenu are added in it, and
// pasted into it.
class ibValueCommandBarSubmenu : public ibValueCommandBarItem {
public:

	ibValueCommandBarSubmenu(ibVisualEditorNotebook::ibVisualEditor* formHandler, long long controlId, const std::vector<unsigned int>& path) :
		ibValueCommandBarItem(formHandler, controlId, path) {
	}

	virtual ibString GetClassName() const override { return ibProtocol::ibView::ibFormDesigner::CommandBarSubmenu; }
	virtual ibString GetObjectTypeName() const override { return ibProtocol::ibView::ibFormDesigner::CommandBarSubmenu; }

	// Add command, add submenu, paste into it — then a command's.
	virtual void PrepareDefaultMenu(ibMenu* menu) const override;
	virtual void ExecuteMenu(int menuId) override;

	virtual bool IsTreeExpanded() const override { return m_treeExpanded; }
	virtual void SetTreeExpanded(bool value) override { m_treeExpanded = value; }

private:

	bool m_treeExpanded = true;
};

///////////////////////////////////////////////////////////////////////////////
// ibVisualDesignerCommandProcessor
///////////////////////////////////////////////////////////////////////////////

class ibVisualDesignerCommandProcessor : public wxCommandProcessor {
public:

	ibVisualDesignerCommandProcessor(ibVisualEditorNotebook* visualNotebook) : wxCommandProcessor(),
		m_visualNotebook(visualNotebook) {
	}

	virtual bool Undo() override { return m_visualNotebook->Undo(); }
	virtual bool Redo() override { return m_visualNotebook->Redo(); }

	virtual bool CanUndo() const override { return m_visualNotebook->CanUndo(); }
	virtual bool CanRedo() const override { return m_visualNotebook->CanRedo(); }

private:

	ibVisualEditorNotebook* m_visualNotebook;
};

#endif
