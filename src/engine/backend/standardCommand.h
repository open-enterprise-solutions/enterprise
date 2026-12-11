#ifndef __STANDARD_COMMAND_H__
#define __STANDARD_COMMAND_H__

#include "core/description/standardCommandDescription.h"   // ibStandardCommandDescription — the action a tool runs, the schema
#include "backend_picture.h"

struct ibCommandItem {
	ibActionId           m_actionId = ibNOT_FOUND;   // the action's id (ibNOT_FOUND = a separator)
	ibString             m_name;
	ibString             m_caption;
	ibPictureDescription m_pictureDescription;
	bool                 m_pictureAndText = false;   // show picture AND caption (else picture-only when it has one)
	bool                 m_createInForm   = false;   // put this command on the form by default (vs available-only)
	ibValue*             m_srcData        = nullptr;
	// Does running this action MODIFY data? Default true — a view-only form greys every data-modifying command
	// (Save / Post / Mark-for-delete / Create / …); read-only actions (Refresh / Filter / Sort / open) set it
	// false (SetModify) so they stay live. Only the view-only greying reads it (BuildCommands).
	bool                 m_modifiesData   = true;
	// The form's default command — the one its bar draws standing out (an object form's «… and close»). Read where the
	// bar fills itself (BuildCommands, AutoFill); a bar's own item says it for itself (ibValueCommandBarItem::IsDefault).
	bool                 m_default        = false;
	// Whether it may be run now — off: drawn greyed (a table's «Cancel search» while nothing is searched).
	bool                 m_enabled        = true;
	// The submenu it is drawn in, by that submenu's caption — the commands of one group gather under one entry of a bar
	// and of a context menu, where the first of them stands. Empty: it stands by itself.
	ibString             m_group;
	// The key it is run by on its control, as a menu writes it ("Ctrl+Alt+F"); empty — none.
	ibString             m_shortcut;

	ibCommandItem() {}
	ibCommandItem(const ibActionId& actionId, const ibString& name, const ibString& caption,
		const ibPictureDescription& pictureDescription, bool pictureAndText = false, bool createInForm = false, ibValue* srcData = nullptr)
		: m_actionId(actionId), m_name(name), m_caption(caption), m_pictureDescription(pictureDescription),
		  m_pictureAndText(pictureAndText), m_createInForm(createInForm), m_srcData(srcData) {}
	// …with its key, before the flags: `emplace_back(eEditValue, ibT("Edit"), _("Edit"), g_picEditCLSID, ibT("F2"))`.
	ibCommandItem(const ibActionId& actionId, const ibString& name, const ibString& caption,
		const ibPictureDescription& pictureDescription, const ibString& shortcut, bool pictureAndText = false,
		bool createInForm = false, ibValue* srcData = nullptr)
		: ibCommandItem(actionId, name, caption, pictureDescription, pictureAndText, createInForm, srcData) { m_shortcut = shortcut; }
	// …and the key written as a literal: without this one `ibT("F2")` goes to the flag of the first — a pointer converts
	// to bool before it becomes a string.
	ibCommandItem(const ibActionId& actionId, const ibString& name, const ibString& caption,
		const ibPictureDescription& pictureDescription, const ibChar* shortcut, bool pictureAndText = false,
		bool createInForm = false, ibValue* srcData = nullptr)
		: ibCommandItem(actionId, name, caption, pictureDescription, ibString(shortcut), pictureAndText, createInForm, srcData) {}

	// Fluent setters — chain right after AddAction: `actions.AddAction(…, eGenerate).SetModify(false)`.
	ibCommandItem& SetModify(bool modifies)      { m_modifiesData   = modifies; return *this; }
	ibCommandItem& SetPictureAndText(bool value) { m_pictureAndText = value;    return *this; }
	ibCommandItem& SetCreateInForm(bool value)   { m_createInForm   = value;    return *this; }
	ibCommandItem& SetDefault(bool value)        { m_default        = value;    return *this; }
	ibCommandItem& SetEnabled(bool value)        { m_enabled        = value;    return *this; }
	ibCommandItem& SetGroup(const ibString& value)    { m_group    = value; return *this; }
	ibCommandItem& SetShortcut(const ibString& value) { m_shortcut = value; return *this; }
};

class ibStandardCommandSource {
protected:

	class ibStandardCommandSet {

		ibValue* m_srcData;
		std::vector<ibCommandItem> m_vecAction;

	private:

		// The single lookup primitive — every id-keyed accessor routes through here (nullptr on miss).
		const ibCommandItem* FindById(const ibActionId& lNumAction) const {
			auto iterator = std::find_if(m_vecAction.begin(), m_vecAction.end(), [lNumAction](const ibCommandItem& act) {
				return lNumAction == act.m_actionId; });
			return iterator != m_vecAction.end() ? &*iterator : nullptr;
		}

		bool ExistsAction(const ibActionId& lNumAction) const { return FindById(lNumAction) != nullptr; }

		// The single construction/placement primitive — index < 0 appends at the end, otherwise inserts at
		// index. All AddAction / InsertAction wrappers funnel through here (field order defined in ONE place),
		// and it returns the placed item BY REF so a caller can chain a fluent setter right after.
		ibCommandItem& EmplaceAction(int index, const ibActionId& lNumAction, const ibString& name, const ibString& caption,
			const ibPictureDescription& pictureDescription, bool pictureAndText, bool createInForm, ibValue* srcData) {
			ibASSERT(!ExistsAction(lNumAction));
			ibValue* src = srcData ? srcData : m_srcData;
			if (index < 0) {
				return m_vecAction.emplace_back(lNumAction, name, caption, pictureDescription, pictureAndText, createInForm, src);
			}
			return *m_vecAction.insert(m_vecAction.begin() + index,
				ibCommandItem(lNumAction, name, caption, pictureDescription, pictureAndText, createInForm, src));
		}

	public:

		ibStandardCommandSet(ibValue* srcData = nullptr) : m_srcData(srcData) {}

		// ---- append at the end (returns the item BY REF — chain .SetModify(...) etc right after) -------------

		ibCommandItem& AddAction(const ibString& name, const ibActionId& lNumAction, bool createInForm = true, ibValue* srcData = nullptr) {
			return EmplaceAction(-1, lNumAction, name, ibEmptyString, ibPictureDescription(), false, createInForm, srcData);
		}

		ibCommandItem& AddAction(const ibString& name, const ibString& caption, const ibActionId& lNumAction, bool createInForm = true, ibValue* srcData = nullptr) {
			return EmplaceAction(-1, lNumAction, name, caption, ibPictureDescription(), false, createInForm, srcData);
		}

		ibCommandItem& AddAction(const ibString& name, const ibString& caption, const ibPictureDescription& pictureDescription, const ibActionId& lNumAction, bool createInForm = true, ibValue* srcData = nullptr) {
			return EmplaceAction(-1, lNumAction, name, caption, pictureDescription, false, createInForm, srcData);
		}

		ibCommandItem& AddAction(const ibString& name, const ibString& caption, const ibPictureDescription& pictureDescription, bool pictureAndText, const ibActionId& lNumAction, bool createInForm = true, ibValue* srcData = nullptr) {
			return EmplaceAction(-1, lNumAction, name, caption, pictureDescription, pictureAndText, createInForm, srcData);
		}

		void AddSeparator() { m_vecAction.emplace_back(); }

		// ---- insert at index (also returns the item BY REF) -------------------

		ibCommandItem& InsertAction(unsigned int index, const ibString& name, const ibActionId& lNumAction, bool createInForm = true, ibValue* srcData = nullptr) {
			return EmplaceAction((int)index, lNumAction, name, ibEmptyString, ibPictureDescription(), false, createInForm, srcData);
		}

		ibCommandItem& InsertAction(unsigned int index, const ibString& name, const ibString& caption, const ibActionId& lNumAction, bool createInForm = true, ibValue* srcData = nullptr) {
			return EmplaceAction((int)index, lNumAction, name, caption, ibPictureDescription(), false, createInForm, srcData);
		}

		ibCommandItem& InsertAction(unsigned int index, const ibString& name, const ibString& caption, const ibPictureDescription& pictureDescription, const ibActionId& lNumAction, bool createInForm = true, ibValue* srcData = nullptr) {
			return EmplaceAction((int)index, lNumAction, name, caption, pictureDescription, false, createInForm, srcData);
		}

		ibCommandItem& InsertAction(unsigned int index, const ibString& name, const ibString& caption, const ibPictureDescription& pictureDescription, bool pictureAndText, const ibActionId& lNumAction, bool createInForm = true, ibValue* srcData = nullptr) {
			return EmplaceAction((int)index, lNumAction, name, caption, pictureDescription, pictureAndText, createInForm, srcData);
		}

		void InsertSeparator(unsigned int index) { m_vecAction.insert(m_vecAction.begin() + index, {}); }

		void RemoveAction(const ibActionId& lNumAction) {
			auto iterator = std::find_if(m_vecAction.begin(), m_vecAction.end(), [lNumAction](const ibCommandItem& act) {
				return lNumAction == act.m_actionId; });
			if (iterator != m_vecAction.end()) m_vecAction.erase(iterator);
		}

		// Append every entry (separators included) of another collection onto this one — with no key: a form takes its
		// provider's set (ibValueForm::GetStandardCommands), and a data verb's key is run where its data is (a table's
		// Insert, its context menu); on the form's bar it would be pressed from any field, Del in a text deleting a row.
		void AppendFrom(const ibStandardCommandSet& data) {
			for (const ibCommandItem& act : data.m_vecAction) {
				m_vecAction.push_back(act);
				m_vecAction.back().m_shortcut.Clear();
			}
		}

		// ---- id-keyed accessors ----------------------------------------------

		ibString GetNameById(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			// wxString() rather than wxEmptyString: the two arms of ?: must agree, and
			// wxEmptyString is a const wxChar* — MSVC converts, GCC calls it ambiguous.
			return act != nullptr ? act->m_name : ibString();
		}

		ibString GetCaptionById(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			if (act == nullptr)
				return ibEmptyString;
			return act->m_caption.Length() > 0 ? act->m_caption : act->m_name;
		}

		ibPictureDescription GetPictureById(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			return act != nullptr ? act->m_pictureDescription : ibPictureDescription();
		}

		bool IsCreatePictureAndText(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			return act != nullptr ? act->m_pictureAndText : true;
		}

		bool IsCreateInForm(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			return act != nullptr ? act->m_createInForm : true;
		}

		bool IsDefault(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			return act != nullptr && act->m_default;
		}

		bool IsEnabled(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			return act == nullptr || act->m_enabled;
		}

		ibString GetGroupById(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			return act != nullptr ? act->m_group : ibString();
		}

		ibString GetShortcutById(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			return act != nullptr ? act->m_shortcut : ibString();
		}

		ibValue* GetSourceDataById(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			return act != nullptr ? act->m_srcData : nullptr;
		}

		// Does this action modify data? Unknown id → true (assume it does, so a view-only form greys it). Set at
		// add time via the fluent AddAction(...).SetModify(false) — no separate id-keyed setter.
		bool GetModifiesDataById(const ibActionId& lNumAction) const {
			const ibCommandItem* act = FindById(lNumAction);
			return act != nullptr ? act->m_modifiesData : true;
		}

		ibActionId GetId(unsigned int idx) const {
			if (idx >= GetCount())
				return ibNOT_FOUND;
			return m_vecAction[idx].m_actionId;
		}

		unsigned int GetCount() const { return (unsigned int)m_vecAction.size(); }
	};

public:

	// Polymorphic base (pure-virtual methods below) — a virtual destructor so deleting a derived object
	// through an ibStandardCommandSource* runs the derived dtor (else UB / leak). Mostly a mixin (ibValueFrame
	// IS-A one), but correctness shouldn't hinge on nobody ever owning it through this pointer.
	virtual ~ibStandardCommandSource() = default;

	//support action
	virtual ibStandardCommandSet GetStandardCommands(const ibFormType& formType) = 0;

	// execute action
	virtual void CallAsAction(const ibActionId& lNumAction, class ibBackendValueForm* srcForm) = 0;
};

// A simplified, STANDALONE action-analog that lives ON THE MODEL — the model has NO ibStandardCommandSource of its
// own; it is just a command STORE. Two jobs: (1) hand out its command set (the SAME ibCommandItem the action
// collection uses — one unified record; a default item, m_actionId == ibNOT_FOUND, is a separator), (2) execute a
// command by id against the CURRENT ROW + form. The FRONT (TableBox) merges the set into the real action it
// gives the command bar and routes the execute here with the front-owned row — the model never pulls the widget.
// A command's id may carry eStartEditingFlag (core/core.h): after the model runs it, the front opens the row's
// inline editor — the engine's front and the thin client's alike read the bit there.

class ibStandardCommandTabular {
public:
	virtual ~ibStandardCommandTabular() {}
	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const = 0;
	// Runs the command by id against the CURRENT ROW; srcForm is the form that invoked it. (The Edit command DOES
	// arrive here — its id still carries eStartEditingFlag, baked into the model's enum — so a list opens its object
	// form; the front then ALSO opens the inline editor. See eStartEditingFlag above + the TableBox's CallAsAction.)
	virtual void CallAsCommand(const ibActionId& lNumAction, const struct ibDataViewCommandContext& ctx, class ibBackendValueForm* srcForm) = 0;
};

#endif
