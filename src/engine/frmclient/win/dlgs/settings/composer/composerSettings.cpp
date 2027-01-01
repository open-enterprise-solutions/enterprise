#include <wx/tokenzr.h>   // an area may name several groupings, comma-separated
#include "frmclient/win/dlgs/settings/composer/composerSettings.h"

#include "frmclient/win/dlgs/settings/settingsFieldTree.h"      // which fields this composition offers — one answer
#include "frmclient/win/dlgs/settings/settingsFilterEditor.h"   // SHARED with the list's world
#include "frmclient/win/dlgs/settings/settingsSortEditor.h"     // …and so is this one
#include "frmclient/win/dlgs/settings/settingsOutputParametersEditor.h"   // the other settings — theme, heading
#include "frmclient/win/dlgs/settings/settingsConditionalAppearanceEditor.h"   // what stands out, when
#include "frmclient/win/dlgs/settings/settingsStyle.h"          // how a settings surface LOOKS — said once, for both worlds
#include "frmclient/win/dlgs/settings/savedSettings.h"          // the shelf window — shared with the list's world
#include "frmclient/backend/settings/settingsComposer.h"                 // saving / restoring a composer's settings
#include "frmclient/win/dlgs/callbackDropTarget.h"              // dropping a field onto a list — the same-process drag
#include "frmclient/win/dlgs/queryConstructor/queryConstructor.h" // the Query tab's constructor button
#include "frmclient/win/dlgs/queryConstructor/queryExpressionDialog.h" // the resource expression editor
#include "frmclient/win/dlgs/typeSelector.h"              // the product.s type picker — a parameter declares its type
#include "frmclient/backend/compiler/value.h"             // ibValue — a grouping kind's text, the group picture
#include "frmclient/win/dlgs/translateConstructor/translateConstructor.h"   // a field's title, every language of it
#include "frmclient/win/dlgs/queryConstructor/queryConstructorInternal.h" // ibExpressionCellRenderer — the Totals tab's own cell
#include "core/query/queryLexer.h"                           // ibQueryLexer::ParamNames — the parameters a text names
#include "core/query/queryPeriodUnits.h"                     // ibPeriodUnits — the engine's own list of period words
#include "core/query/queryAggregates.h"                      // ibQueryAggregatesFor — the aggregates a field's type admits
#include "frmclient/win/editor/codeEditor/codeEditor.h"  // the script editor behind a parameter expression
#include "frmclient/mainFrame/mainFrame.h"                // the shared editor / font-colour settings
#include "frmclient/docView/docView.h"                    // ibMetaDocument — the composer editor's document mode
#include "frmclient/backend/metaCollection/metaTemplateObject.h"   // ibValueMetaObjectTemplate — what a composer document was opened ON
#include "frmclient/backend/appData.h"                              // the ACTIVE application, when the composition names none
#include "frmclient/backend/system/value/composition/valueComposerField.h"   // a declaration becomes a value for the reader
#include "frmclient/backend/system/valuePredefined.h"                          // a declared value
#include "frmclient/backend/metaData.h"                             // the compile cache the parent module comes from
#include "frmclient/backend/metadataApplication.h"                  // ibMetaDataApplicationBase — the active application IS one
#include "frmclient/backend/backend_exception.h"
#include "frmclient/backend/serialize/dataProtocol.h"         // the setting and the composition, as the server's question carries them
#include "frmclient/backend/metaCollection/partial/reference/reference.h"   // which of the fields' types are references
#include "frmclient/backend/metaCollection/resource/metaResourceObject.h"   // the RESOURCE metatype's own picture
#include "protocol/protocol.h"

#include <algorithm>   // std::min — MSVC drags it in transitively, libstdc++ does not

#include <wx/sizer.h>
#include "deskgui/univ/ctrl/button.h"
#include "deskgui/univ/ctrl/choice.h"
#include "deskgui/univ/ctrl/notebook.h"
#include <wx/panel.h>
#include <wx/statbox.h>
#include "deskgui/univ/aui/auibar.h"
#include <wx/artprov.h>
#include <wx/settings.h>   // wxSystemSettings — a generated title reads grey
#include <wx/menu.h>
#include "deskgui/univ/stc/stc.h"   // ibStyledTextCtrl — the query editor
#include <wx/dnd.h>       // wxDropSource / wxTextDataObject — the drag half

#include "frmclient/win/dlgs/callbackDropTarget.h"   // the drop half: a drop raises the same verb a button does
#include "frmclient/win/dlgs/rowValueCell.h"          // ibRowValueCellRenderer — a field and a kind are VALUES
#include "frmclient/win/dlgs/textWithDotsCell.h"      // ibTextWithDotsRenderer — a text cell with a "..."
#include "frmclient/win/dlgs/settings/settingsAppearanceEditor.h"   // a field's appearance — the "..." behind it
#include "deskgui/typeconv.h"                    // WxColourToColour — a row's grey is the model view's data
#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/ctrl/checkBox.h"
#include "deskgui/univ/ctrl/textCtrl.h"
#include "deskgui/univ/dialog.h"
#include "deskgui/univ/messageDialog.h"

namespace {
enum {
	ID_QUERY_BUILD = wxID_HIGHEST + 1,
	ID_RESOURCE_ADD,
	ID_RESOURCE_REMOVE,
	ID_RESOURCE_EXPR,
	// ONE VERB ADDS A LEVEL, and the form it opens is where the level is described — its fields, or
	// none of them, which is the detail records. A second command for the empty case would be a
	// second way to make one node.
	ID_LEVEL_ADD,
	// ⭐ AND A SECOND VERB THAT ADDS AN OUTPUT OF THE OTHER SHAPE — a TABLE, which opens with two
	// undeletable nodes, Rows and Columns (Max, 2026-08-25). It is not a second way to make a level:
	// a level is the same thing on either axis, and this says which SHAPE is being started.
	ID_TABLE_ADD,
	ID_LEVEL_REMOVE,
	ID_LEVEL_UP,
	ID_LEVEL_DOWN,
	ID_VARIANT_ADD,
	ID_VARIANT_COPY,
	ID_VARIANT_REMOVE,
	ID_PARAM_ADD,
	ID_PARAM_REMOVE,
	// The FIELDS OF ONE GROUPING — its own verbs, distinct from the ones that add a grouping to the
	// structure: one composes a level, the other adds a level to the report.
	ID_GROUPFIELD_ADD,
	ID_GROUPFIELD_REMOVE,
	ID_GROUPFIELD_UP,
	ID_GROUPFIELD_DOWN,
	// WHAT A NODE SHOWS — one set, so one triple of ids. There were two of everything here while
	// "available" was a page of its own.
	ID_SELECTED_ADD,
	// …AND THE `Auto` ROW, which is added rather than switched on: it is a row of this table like
	// any other, and what it says is WHERE everything the storey above chose lands.
	ID_SELECTED_AUTO,
	// …AND A GROUP — a title, a placement and rows of its own, as a table's column group.
	ID_SELECTED_GROUP,
	ID_SELECTED_REMOVE,
	ID_SELECTED_COPY,
	ID_SELECTED_UP,
	ID_SELECTED_DOWN,
};

// A ROW OF «SELECTED FIELDS» CARRIED BY THE MOUSE — its path, dotted. A field carried in from the
// available-fields tree and a row moved inside the list land in the same drop, so the text says which:
// the tree's carries no mark (its field is the tree's remembered drag item).
const wxString kSelectedDragMark = wxT("selected-row:");

wxString ibSelectedRowText(const std::vector<size_t>& row)
{
	wxString text;
	for (const size_t index : row) {
		if (!text.IsEmpty())
			text += wxT('.');
		text += wxString::Format(wxT("%zu"), index);
	}
	return text;
}

bool ibSelectedRowFromText(const wxString& text, std::vector<size_t>& row)
{
	row.clear();
	for (const wxString& part : wxSplit(text, wxT('.'), wxT('\0'))) {
		unsigned long index = 0;
		if (!part.ToULong(&index))
			return false;
		row.push_back((size_t)index);
	}
	return !row.empty();
}

// WHICH AGGREGATES FIT THIS FIELD — asked of the ENGINE, never listed here.
//
// `ibQueryAggregatesFor` is the one door: `CheckNames` reads it as a REFUSAL ("SUM
// cannot be taken over 'Description'") and a window reads it as WHAT TO OFFER. A hand-written
// list beside it drifts, and the drift is a dropdown offering something the query then refuses —
// which is exactly what a fixed { SUM, COUNT, MIN, MAX, AVG } did to every string field.
// WHICH FIELD A ROW STANDS FOR, by index into the panel's list. Carried on the row so the answer
// comes from the field object, never from parsing its label back.
class ibFieldItemData : public wxTreeItemData {
public:
	explicit ibFieldItemData(size_t index) : m_index(index) {}
	size_t GetIndex() const { return m_index; }
private:
	size_t m_index;
};

} // namespace


// THE RESOURCES, as a dataview model: WHAT is folded and HOW. Two columns because they are two
// facts about one line — a field and the aggregate over it — and a single caption ("SUM(Amount)")
// could be read but not sorted, measured or edited a column at a time.
//
// Read straight from the composer, which is the store: the window keeps no copy of what it shows.
class ibResourceModel : public ibDataViewVirtualListModel {
public:
	enum { kColField = 0, kColExpression, kColAlias, kColScope };

	// ⭐⭐ ON THE DESCRIPTION THIS WINDOW IS EDITING — the same road the structure model takes, and
	// asked through a callback so no copy is kept here. A resource is a LINE OF THE DESCRIPTION; it
	// used to be read and written straight into the running composer, which is filled FROM the
	// description at a run — so what this window showed and what was saved were two different lists,
	// and only the composer's survived until the report was closed (Max, 2026-08-24).
	// ⭐ `groupings` — WHAT AN AREA MAY NAME, asked the same way and for the same reason: the window
	// keeps no copy, so adding a grouping is visible here at once. Used to REFUSE a name that names
	// nothing, at the moment it is typed — a report whose resource points at a grouping that is not
	// there comes back empty, and "empty" is the least useful thing a report can say.
	explicit ibResourceModel(std::function<std::vector<ibResourceDescription>*()> resources,
	                         std::function<std::vector<wxString>()> groupings = nullptr)
		: m_resources(std::move(resources)), m_groupings(std::move(groupings)) { ResetFromList(); }

	std::vector<ibResourceDescription>* List() const { return m_resources ? m_resources() : nullptr; }

	void ResetFromList() {
		const std::vector<ibResourceDescription>* list = List();
		Reset(list != nullptr ? (unsigned int)list->size() : 0u);
	}

	void GetValueByRow(ibVariant& variant, unsigned row, unsigned col) const override {
		const std::vector<ibResourceDescription>* list = List();
		if (list == nullptr || row >= list->size())
			return;   // BOUNDS FIRST — a queued paint can outlive the line it was queued for
		const wxString& func = (*list)[row].m_func;
		const wxString& path = (*list)[row].m_path;

		if (col == kColField)
			variant = path;
		else if (col == kColExpression)
			// No function means the text IS the expression — the same rule the renderer follows.
			variant = func.IsEmpty() ? path : func + wxT("(") + path + wxT(")");
		else if (col == kColAlias)
			// ⚠ SHOWN EMPTY WHEN THERE IS NONE, not filled in with the name it would get. A hint in
			// an editable cell becomes a real value on the first click through it — the very trap
			// the level's alias cell documents one file over.
			variant = (*list)[row].m_alias;
		else if (col == kColScope)
			// ⭐⭐ OVER WHICH GROUPING THIS FIGURE IS COMPUTED — the composition's half of the same
			// question the query constructor asks in its own "computed over" column. Empty is the
			// ordinary answer and is shown empty: the area then comes from the ladder, and the figure
			// means one thing on each heading, exactly as every resource did before this existed.
			variant = (*list)[row].m_scope;
	}

	// ⭐ THE EXPRESSION IS EDITED IN THE CELL, the way the query constructor's Totals tab edits its
	// own (Max, 2026-08-19: "look at the query constructor"). What arrives is either one of the ready
	// calls the cell offered — `SUM(Amount)` — or anything a person wrote in the editor behind "...".
	// Both land here as text, and the split is the same one the store already speaks: a FUNC and its
	// argument, or an empty func meaning "the text is the expression".
	bool SetValueByRow(const ibVariant& variant, unsigned row, unsigned col) override {
		std::vector<ibResourceDescription>* list = List();
		if (list == nullptr || row >= list->size())
			return false;

		wxString text = variant.GetString();
		text.Trim(true).Trim(false);

		// THE NAME IS TYPED, NOT PARSED — and clearing it is a legitimate edit: the figure goes back
		// to being named after its argument. So an empty cell is stored here, unlike an empty
		// EXPRESSION, which is not a resource at all.
		if (col == kColAlias) {
			(*list)[row].m_alias = text;
			return true;
		}
		// …AND THE AREA IS A NAME TOO — a grouping of this composition, or several separated by
		// commas. Stored as given; whether such a grouping exists is the ENGINE's judgement (the
		// lowering refuses an unknown one by name), so this cell grows no second opinion about it.
		// Clearing it is a legitimate edit: the figure goes back to folding by the ladder.
		if (col == kColScope) {
			// ⭐⭐ AND IT IS CHECKED HERE, AS IT IS TYPED. Empty is legitimate — the figure goes back to
			// folding by the ladder — but a NAME must name a grouping this composition declares.
			// Left unchecked, a misspelt area is discovered by the reader, in front of a report that
			// shows nothing (Max, 2026-08-27: "when I put a wrong name nothing checks it at all").
			if (!text.IsEmpty() && m_groupings) {
				const std::vector<wxString> known = m_groupings();
				wxStringTokenizer names(text, wxT(","));
				while (names.HasMoreTokens()) {
					wxString one = names.GetNextToken();
					one.Trim(true).Trim(false);
					if (one.IsEmpty())
						continue;
					bool found = false;
					for (const wxString& had : known)
						if (had.IsSameAs(one, false)) { found = true; break; }
					if (!found) {
						ibMessageBox(ibString::Format(
							_("\"%s\" is not a grouping of this report: a figure can only be computed over one of its own groupings."),
							one), _("Computed over"), wxOK | wxICON_WARNING);
						return false;   // the cell keeps what it had — nothing silently wrong is stored
					}
				}
			}
			(*list)[row].m_scope = text;
			return true;
		}
		if (col != kColExpression)
			return false;
		if (text.IsEmpty())
			return false;   // a resource with no expression is not a resource — and empty would read as "delete"

		wxString func, path;
		if (!SplitCall(text, func, path)) { func.clear(); path = text; }
		// THE NAME SURVIVES AN EDIT OF THE FIGURE. Rewriting the whole line would drop it, and a
		// person changing SUM to COUNT is not renaming their column.
		(*list)[row].m_func = func;
		(*list)[row].m_path = path;
		return true;
	}

	// `SUM(Amount)` → { SUM, Amount }. FALSE when the text is not one plain call — a formula
	// (`SUM(Qty) / COUNT(Doc)`) is kept whole, because taking it apart here would be a second,
	// worse parser beside the engine's.
	static bool SplitCall(const wxString& text, wxString& func, wxString& arg) {
		const int open = text.Find(wxT('('));
		if (open <= 0 || !text.EndsWith(wxT(")")))
			return false;
		func = text.Left(open);
		func.Trim(true).Trim(false);
		arg = text.Mid(open + 1, text.length() - open - 2);
		arg.Trim(true).Trim(false);
		// A call, and nothing but: a nested parenthesis or an operator after the closing one means
		// the text is an expression that merely starts like a call.
		if (func.IsEmpty() || arg.IsEmpty() || arg.Find(wxT('(')) != wxNOT_FOUND)
			return false;
		for (const wxUniChar ch : func)
			if (!wxIsalpha(ch) && ch != wxT('_'))
				return false;
		return true;
	}

private:
	std::function<std::vector<ibResourceDescription>*()> m_resources;   // asked every time — no copy kept here
	std::function<std::vector<wxString>()>               m_groupings;   // …and what an area may name (see the ctor)
};

// THE ROW A COMMAND ACTS ON. A virtual list keys rows by (index + 1), so nothing selected answers
// wxNOT_FOUND rather than row zero — which would quietly act on the first resource.
static int ibSelectedRow(ibDataViewCtrl* view)
{
	if (view == nullptr)
		return wxNOT_FOUND;
	const ibDataViewItem row = view->GetSelection();
	if (!row.IsOk())
		return wxNOT_FOUND;
	const size_t id = reinterpret_cast<size_t>(row.GetId());
	return id > 0 ? (int)(id - 1) : wxNOT_FOUND;
}


// THE TYPES A DECLARATION HOLDS, as the text a cell shows — the application's own names, joined.
// Empty declaration reads as "any": that is what it MEANS (the expression decides), and a blank cell
// would read as "not filled in yet".
wxString ibDescribeTypes(const ibTypeDescription& typeDesc, const ibMetaData* metaData)
{
	if (metaData == nullptr || typeDesc.GetClsidCount() == 0)
		return _("<any>");

	wxString described;
	for (const ibClassId& clsid : typeDesc.GetClsidList()) {
		const ibCtorAbstractType* typeCtor = metaData->GetAvailableCtor(clsid);   // one look-up: known, and its name
		if (typeCtor == nullptr)
			continue;
		if (!described.IsEmpty())
			described += wxT(", ");
		described += typeCtor->GetClassName();
	}
	return described.IsEmpty() ? wxString(_("<any>")) : described;
}

// WHAT A FIELD READS AS, in the language a person reads — the title the output prints over its column
// (ibTitleForPath), generated from what the source calls the field where it says. One answer for the
// Fields page and for every picker in this window.
static wxString ibTitleShown(const std::vector<ibSelectDescription>& selects, const ibQueryConstructorField& field)
{
	return ibTranslateString(ibTitleForPath(selects, field.m_name, field.m_caption)).GetString();
}

// WHAT A ROLE IS CALLED on the Fields page — the words a person picks from. None is an empty cell.
static wxString ibBalanceRoleCaption(ibBalanceRole role)
{
	switch (role) {
	case ibBalanceRole::Moment:    return _("Period");
	case ibBalanceRole::Dimension: return _("Dimension");
	case ibBalanceRole::Opening:   return _("Opening balance");
	case ibBalanceRole::Closing:   return _("Closing balance");
	default:                       return wxString();
	}
}

static const ibBalanceRole s_balanceRoles[] = { ibBalanceRole::None, ibBalanceRole::Moment,
	ibBalanceRole::Dimension, ibBalanceRole::Opening, ibBalanceRole::Closing };

// ⭐⭐ THE FIELDS, as a dataview model — WHAT EACH FIELD THE QUERY READS IS.
//
// The rows are the QUERY's own fields (the panel's parse of the text, asked every time), so a field
// written into the text is a row here without anybody copying it in. Everything a row shows is
// GENERATED — the title from the name, the type from the query — until a person overrules one field,
// and only what they said is kept: an entry in its select's own list (ibSelectDescription::m_fields),
// which the store writes only when it says something. The page is the list of deltas over what
// generates itself.
class ibFieldModel : public ibDataViewVirtualListModel {
public:
	// kColBlank — the empty cell a row of the stack keeps where the other row has a column (see BuildFieldPage).
	enum { kColName = 0, kColOwnTitle, kColTitle, kColType, kColRole, kColAppearance, kColBlank };

	ibFieldModel(std::function<const std::vector<ibQueryConstructorField>*()> fields,
	             std::function<std::vector<ibSelectDescription>*()> selects,
	             std::function<const ibMetaData*()> metaData,
	             std::function<void()> changed)
		: m_fields(std::move(fields)), m_selects(std::move(selects)),
		  m_metaData(std::move(metaData)), m_changed(std::move(changed)) { ResetFromList(); }

	void ResetFromList() {
		const std::vector<ibQueryConstructorField>* fields = m_fields ? m_fields() : nullptr;
		Reset(fields != nullptr ? (unsigned int)fields->size() : 0u);
	}

	// THE PATH A ROW STANDS FOR — what every entry is keyed by. Empty past the end.
	wxString PathAt(unsigned row) const {
		const std::vector<ibQueryConstructorField>* fields = m_fields ? m_fields() : nullptr;
		return fields != nullptr && row < fields->size() ? (*fields)[row].m_name : ibString();
	}

	// WHAT WAS SAID about the field on this row — null when nothing was, which is the ordinary case.
	const ibFieldDescription* Said(unsigned row) const {
		const std::vector<ibSelectDescription>* selects = m_selects ? m_selects() : nullptr;
		const wxString path = PathAt(row);
		if (selects == nullptr || path.IsEmpty())
			return nullptr;
		const ibSelectDescription* select = ibSelectOfPath(*selects, path);
		return select != nullptr ? select->Find(ibNameFromPath(path)) : nullptr;
	}
	bool OwnTitle(unsigned row) const {
		const ibFieldDescription* said = Said(row);
		return said != nullptr && said->m_useTitle;
	}
	bool OwnRole(unsigned row) const {
		const ibFieldDescription* said = Said(row);
		return said != nullptr && said->m_useRole;
	}
	// THE FIELD A ROW STANDS FOR — the query's, with what its source says of it (caption, role). Null past the end.
	const ibQueryConstructorField* FieldAt(unsigned row) const {
		const std::vector<ibQueryConstructorField>* fields = m_fields ? m_fields() : nullptr;
		return fields != nullptr && row < fields->size() ? &(*fields)[row] : nullptr;
	}
	// …AND ITS ROLE IN FORCE — a person's word, else the source's (ibRoleForPath).
	ibBalanceRole RoleAt(unsigned row) const {
		const ibQueryConstructorField* field = FieldAt(row);
		const std::vector<ibSelectDescription>* selects = m_selects ? m_selects() : nullptr;
		if (field == nullptr || selects == nullptr)
			return ibBalanceRole::None;
		return ibRoleForPath(*selects, field->m_name, field->m_balanceRole);
	}

	void GetValueByRow(ibVariant& variant, unsigned row, unsigned col) const override {
		const std::vector<ibQueryConstructorField>* fields = m_fields ? m_fields() : nullptr;
		const std::vector<ibSelectDescription>* selects = m_selects ? m_selects() : nullptr;
		if (fields == nullptr || selects == nullptr || row >= fields->size())
			return;   // BOUNDS FIRST — a queued paint can outlive the line it was queued for
		const ibQueryConstructorField& field = (*fields)[row];
		if (col == kColName)
			variant = field.m_name;
		else if (col == kColOwnTitle)
			variant = OwnTitle(row);   // ticked = the title is a person's, edited; unticked = it generates itself
		else if (col == kColBlank)
			variant = wxString();
		else if (col == kColTitle)
			// THE TITLE IN FORCE, in the language a person reads — the output's own answer
			// (ibTitleForPath), so this cell and the column's header on the page cannot disagree.
			variant = ibTitleShown(*selects, field);
		else if (col == kColType)
			variant = ibDescribeTypes(field.m_type, m_metaData ? m_metaData() : nullptr);
		else if (col == kColRole) {
			// …with a period's number beside its word where a person gave one (`Period 1`).
			const ibFieldDescription* said = Said(row);
			variant = ibBalanceRoleCaption(RoleAt(row))
				+ (said != nullptr && said->m_useRole && said->m_periodRank > 0
					? wxString::Format(wxT(" %d"), said->m_periodRank) : wxString());
		}
		else if (col == kColAppearance) {
			const ibFieldDescription* said = Said(row);
			variant = said != nullptr ? ibAppearanceSummary(said->m_appearance) : wxString();
		}
	}

	// WHAT GENERATES ITSELF READS GREY — a title that follows the name (or the source's caption), a role the
	// source gave. Each until somebody takes it over, and a cell that looked the same either way could not say
	// which of the two it is showing.
	bool GetAttrByRow(unsigned row, unsigned col, ibDataViewItemAttr& attr) const override {
		if ((col == kColTitle && !OwnTitle(row)) || (col == kColRole && !OwnRole(row))) {
			attr.SetColour(typeConv::WxColourToColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT)));
			return true;
		}
		return false;
	}

	// THE WORDS THE ROLE CELL OFFERS — every role, "none" first as the empty one.
	static wxArrayString RoleChoices() {
		wxArrayString choices;
		for (const ibBalanceRole role : s_balanceRoles)
			choices.Add(ibBalanceRoleCaption(role));
		return choices;
	}

	// THE ENTRY A PERSON WRITES INTO for this row — found, or made the first time anything is said
	// about the field (ibFieldEntryForPath). Null, refused in words, when the field cannot be told apart:
	// two selects, and a path that names neither.
	ibFieldDescription* EntryToWrite(unsigned row) {
		std::vector<ibSelectDescription>* selects = m_selects ? m_selects() : nullptr;
		const wxString path = PathAt(row);
		if (selects == nullptr || path.IsEmpty())
			return nullptr;
		ibFieldDescription* entry = ibFieldEntryForPath(*selects, path);
		if (entry == nullptr)
			ibMessageBox(ibString::Format(_("\"%s\" does not say which select of the query it belongs to: name the selects with ONTO."),
				path), _("Fields"), wxOK | wxICON_WARNING);
		return entry;
	}

	bool SetValueByRow(const ibVariant& variant, unsigned row, unsigned col) override {
		if (col == kColRole)
			return SetRole(row, variant.GetString());
		if (col == kColAppearance) {
			// NOT TYPED — the "..." writes it (EditFieldAppearance); what reaches here is the cell cleared,
			// which takes the whole appearance away.
			const ibFieldDescription* said = Said(row);
			if (!variant.GetString().IsEmpty() || said == nullptr || said->m_appearance.IsEmpty())
				return false;
			ibFieldDescription* entry = EntryToWrite(row);
			if (entry == nullptr)
				return false;
			entry->m_appearance = ibAppearanceDescription();
			if (m_changed)
				m_changed();
			return true;
		}
		if (col != kColOwnTitle && col != kColTitle)
			return false;

		wxString text = variant.GetString();
		text.Trim(true).Trim(false);
		if (col == kColOwnTitle ? variant.GetBoolean() == OwnTitle(row) : !OwnTitle(row) && text == ShownTitle(row))
			return false;   // nothing changed — and a click through a generated title is not an edit of it

		ibFieldDescription* said = EntryToWrite(row);
		if (said == nullptr)
			return false;

		if (col == kColOwnTitle) {
			// TICKED, THE TITLE STARTS FROM WHAT WAS SHOWN — the generated one becomes the person's to edit, not an
			// empty cell to retype it into. Unticked, the field follows its source and its name again.
			said->SayTitle(variant.GetBoolean()
				? said->GetTitle(FieldAt(row) != nullptr ? FieldAt(row)->m_caption : ibString())
				: ibString());
		}
		else {
			// THE LANGUAGE IN FORCE is the one the cell shows, so it is the one typing writes; the others
			// stay as they were (the "..." edits them all). Emptied, that language is taken out — and a
			// title with no language left is given back, the door's own rule (SayTitle).
			ibTranslateString title(said->m_useTitle ? said->m_title : ibString());
			if (text.IsEmpty())
				title.RemoveTranslate(ibBackendLocalization::GetUserLanguage());
			else
				title.SetTranslate(text);
			said->SayTitle(title.GetRawText());
		}

		if (m_changed)
			m_changed();
		return true;
	}

	// THE ROLE PICKED FOR A ROW, said through the entry's door (SayRole): the source's own answer picked back is
	// no word of a person's — the field follows its source again; anything else is kept as the person's word.
	bool SetRole(unsigned row, const wxString& caption) {
		const ibQueryConstructorField* field = FieldAt(row);
		if (field == nullptr)
			return false;
		ibBalanceRole picked = ibBalanceRole::None;
		bool known = false;
		for (const ibBalanceRole role : s_balanceRoles)
			if (ibBalanceRoleCaption(role) == caption) { picked = role; known = true; break; }
		if (!known || picked == RoleAt(row))
			return false;   // not a word of the list, or nothing changed

		ibFieldDescription* said = EntryToWrite(row);
		if (said == nullptr)
			return false;
		said->SayRole(picked, field->m_balanceRole);   // the door report_field says it through too
		if (m_changed)
			m_changed();
		return true;
	}

	// VIEW ONLY reaches the tick through here and nowhere else — see ibParameterModel::SetReadOnly.
	// ⭐ …AND A GENERATED TITLE IS SHOWN, NOT EDITED (Max, 2026-09-29): unticked, the title is the source's caption or
	// the name, greyed and closed; ticked, it opens on that very text for a person to change — the tick says the
	// field's title is being edited (Max: "the tick means the field is edited, not the other way round").
	void SetReadOnly(bool readOnly) { m_readOnly = readOnly; }
	virtual bool IsEnabledByRow(unsigned int row, unsigned int col) const override {
		if (m_readOnly || col == kColBlank)
			return false;
		return col != kColTitle || OwnTitle(row);
	}

private:
	wxString ShownTitle(unsigned row) const {
		ibVariant shown;
		GetValueByRow(shown, row, kColTitle);
		return shown.GetString();
	}

	std::function<const std::vector<ibQueryConstructorField>*()> m_fields;     // the query's — asked every time
	std::function<std::vector<ibSelectDescription>*()>           m_selects;    // …and what was said about them
	std::function<const ibMetaData*()>                           m_metaData;   // the names a type is shown by
	std::function<void()>                                        m_changed;    // an entry was written
	bool m_readOnly = false;
};

// THE PARAMETERS, as a dataview model over the COMPOSITION — which owns them. Four columns, because
// a parameter answers four separate questions, and folding any two of them into one caption is how
// a settings page ends up unreadable:
//
//   Name        — what the query calls it (`&Period`). Editable only for a hand-made one: an auto
//                 parameter is named by the TEXT, and renaming it here would just be a rename the
//                 next re-parse undoes.
//   Value       — what it holds when no expression is given.
//   Expression  — evaluated BEFORE the read; its result becomes the value. `CurrentDate()`, a call
//                 into a shared module — legitimate here precisely because it runs once, not per row.
//   For user    — whether the author fixes it or hands it to the person reading the report.
//   Title       — what that person sees it called; empty, its name read out loud.
//
// Read straight from the composition: the window keeps no copy.
class ibParameterModel : public ibDataViewVirtualListModel {
public:
	// Column 0 is reserved by the fork, so these start at 1.
	enum { kColName = 1, kColValue, kColType, kColExpression, kColUser, kColTitle };

	// ⭐⭐ ON THE DESCRIPTION THIS WINDOW IS EDITING, like the resources and the structure. A parameter
	// is a line of it (`ibParameterDescription`); it used to be read and written through the live
	// composition, which held a second vector of its own — so what this window showed was not what
	// was saved (Max, 2026-08-24: "the parameters have the same illness as the resources").
	//
	// The metadata comes along because ONE column needs it: the declared type is rendered by name.
	// ⭐⭐ THE READER SEES ONLY WHAT WAS OFFERED TO THEM. "For user" is the author saying which
	// parameters a person filling in a report may set; the rest are the composition's own business.
	// Set this and the list holds only those, in the order they are declared (Max, 2026-08-28).
	void ShowOnlyUserSettable(bool only) { m_onlyUser = only; ResetFromList(); }

	// …and WHOSE value the Value column shows. Unset = the author's own line, which is what the
	// studio's page reads; set = the window answers ("the reader's where they set one").
	void SetValueSource(std::function<ibValue(const wxString&)> valueOf) { m_valueOf = std::move(valueOf); }
	// …and what type the Type column says: the window knows what the query's places give (ibParameterTypeOf).
	void SetTypeSource(std::function<ibTypeDescription(const ibParameterDescription&)> typeOf) { m_typeOf = std::move(typeOf); }

	// VIEW ROW → PARAMETER. Not the same number once the list is filtered, and this is the ONE place
	// that knows the difference — the page's cells ask through ParameterAt below.
	size_t IndexAt(unsigned int row) const {
		return (row < m_rows.size()) ? m_rows[row] : (size_t)-1;
	}
	int ParameterAt(const ibDataViewItem& item) const {
		if (!item.IsOk())
			return wxNOT_FOUND;
		const size_t at = IndexAt(GetRow(item));
		return at == (size_t)-1 ? wxNOT_FOUND : (int)at;
	}

	ibParameterModel(std::function<std::vector<ibParameterDescription>*()> parameters,
	                 std::function<const ibMetaData*()> metaData)
		: m_parameters(std::move(parameters)), m_metaData(std::move(metaData)) { ResetFromList(); }

	std::vector<ibParameterDescription>* List() const { return m_parameters ? m_parameters() : nullptr; }

	void ResetFromList() {
		const std::vector<ibParameterDescription>* list = List();
		m_rows.clear();
		for (size_t i = 0; list != nullptr && i < list->size(); ++i)
			if (!m_onlyUser || (*list)[i].m_userSettable)
				m_rows.push_back(i);
		Reset((unsigned int)m_rows.size());
	}

	void GetValueByRow(ibVariant& variant, unsigned row, unsigned col) const override {
		const std::vector<ibParameterDescription>* list = List();
		const size_t at = IndexAt(row);
		if (list == nullptr || at >= list->size())
			return;   // BOUNDS FIRST — a queued paint can outlive the row it was queued for
		const ibParameterDescription& parameter = (*list)[at];
		switch (col) {
		case kColName:
			// ⭐ THE READER IS SHOWN THE PRESENTATION, not the technical name: `PeriodFrom` is written
			// for the query, "Period From" is written for a person, and the page a person fills in is
			// the one that owes them the second (Max, 2026-08-28) — or the title the author gave it. The
			// author's page keeps the name — it is what the query text says, and that is what has to match there.
			if (m_onlyUser) {
				variant = ibTranslateString(parameter.GetTitle()).GetString();
				break;
			}
			// AN AUTO PARAMETER SAYS SO. Not decoration: it is the difference between a row that can
			// be renamed or removed here and one that is written in the query text.
			variant = parameter.m_fromQuery
				? parameter.m_name + wxT("  (") + _("from query") + wxT(")")
				: parameter.m_name;
			break;
		// ⭐⭐ WHOSE VALUE IS IN FORCE — asked of the window, not read off the author's line. On the
		// reader's road what they filled in lives in THEIR setting; the author's line is the default
		// behind it. Reading the line straight is why a value chosen on that page was written, stored
		// and never seen: the cell painted the author's empty node (Max, 2026-08-29: "the entry does
		// not work, the cell is always empty").
		case kColValue:      variant = m_valueOf ? m_valueOf(parameter.m_name).GetString()
			: ibStoredValue(parameter.m_value, m_metaData ? m_metaData() : nullptr).GetString();
			break;
		case kColType:       variant = ibDescribeTypes(m_typeOf ? m_typeOf(parameter) : parameter.m_type, m_metaData ? m_metaData() : nullptr); break;
		case kColExpression: variant = parameter.m_expression; break;
		case kColUser:       variant = parameter.m_userSettable; break;
		case kColTitle:      variant = ibTranslateString(parameter.GetTitle()).GetString(); break;
		default: break;
		}
	}

	bool SetValueByRow(const ibVariant& variant, unsigned row, unsigned col) override {
		std::vector<ibParameterDescription>* list = List();
		const size_t at = IndexAt(row);
		if (list == nullptr || at >= list->size())
			return false;
		ibParameterDescription& parameter = (*list)[at];
		switch (col) {
		// ⚠ THE VALUE IS NOT WRITTEN THROUGH THE MODEL. It is a value of a DECLARED type — a reference,
		// a date, a number — and the cell writes it shaped by that declaration. Taking the cell's TEXT
		// here would quietly turn `CatalogRef.Goods.Chair` into the string that renders it; the column
		// was a text one once, and this line is what is left of that.
		case kColValue:      return false;
		case kColExpression: parameter.m_expression   = variant.GetString();          return true;
		case kColUser:       parameter.m_userSettable = variant.GetBoolean();            return true;
		case kColTitle: {
			// …in the language in force, the others as they were; emptied, that language is taken out, and with none
			// left the parameter is called by its name again — a column group's title above, the same.
			const ibString text = variant.GetString();
			if (text == ibTranslateString(parameter.GetTitle()).GetString())
				return false;   // nothing changed — a click through the cell is not an edit of it
			ibTranslateString title(parameter.m_title);
			if (text.IsEmpty())
				title.RemoveTranslate(ibBackendLocalization::GetUserLanguage());
			else
				title.SetTranslate(text);
			parameter.m_title = title.GetRawText();
			return true;
		}
		default: return false;
		}
	}

	// 🛑 VIEW ONLY, AND THE ONLY DOOR THAT WORKS FOR IT. An ACTIVATABLE cell — the "For user" tick —
	// never sends the start-editing event the panel vetoes: the fork activates it straight from the
	// click and from Space, and the single gate it consults on both roads is the model's IsEnabled.
	// So a tick in a read-only tab wrote the composition until this was added (final audit,
	// 2026-08-20). Nothing else here needs a per-row answer, which is why the row is unused.
	void SetReadOnly(bool readOnly) { m_readOnly = readOnly; }
	virtual bool IsEnabledByRow(unsigned int, unsigned int) const override { return !m_readOnly; }

private:
	std::function<std::vector<ibParameterDescription>*()> m_parameters;   // asked every time — no copy here
	std::function<const ibMetaData*()>                    m_metaData;     // for the type column alone
	bool m_readOnly = false;
	bool m_onlyUser = false;              // the reader's page — see ShowOnlyUserSettable
	std::vector<size_t> m_rows;           // view row → parameter, rebuilt by ResetFromList
	std::function<ibValue(const wxString&)> m_valueOf;   // whose value the Value column shows
	std::function<ibTypeDescription(const ibParameterDescription&)> m_typeOf;   // …and what type the Type column says
};
// WHAT A VARIANT WITH NO NAME IS CALLED — its place in the list. Not a caption anybody wrote; the one answer for
// the variants list and the picker's menu.
static wxString ibUnnamedVariantCaption(size_t position)
{
	return ibString::Format(_("Variant %u"), static_cast<unsigned>(position + 1));
}

// THE VARIANTS, as a dataview model over the COMPOSITION — which is where they live. The window
// keeps no list of its own: a variant is a snapshot the composition owns, and a copy of the names
// here would be the second store that drifts the first time one is renamed.
//
// The name is EDITABLE in place: it is the only thing about a variant a person picks it by.
class ibVariantModel : public ibDataViewVirtualListModel {
public:
	enum { kColName = 0 };

	// ⭐⭐ ON THE COPY THIS WINDOW EDITS, like everything else here. The variants used to be read and
	// written through the live composition while the window held its own copy of the description —
	// so adding one wrote it THERE, and the first commit put the copy back and took it away again.
	// The list had already been told there were two rows, and the second had no variant behind it:
	// a row with an empty name that nothing could do anything with (Max, 2026-08-24).
	explicit ibVariantModel(std::function<std::vector<ibVariantDescription>*()> variants)
		: m_variants(std::move(variants)) { ResetFromList(); }

	std::vector<ibVariantDescription>* List() const { return m_variants ? m_variants() : nullptr; }

	void ResetFromList() {
		const std::vector<ibVariantDescription>* list = List();
		Reset(list != nullptr ? (unsigned int)list->size() : 0u);
	}

	void GetValueByRow(ibVariant& variant, unsigned row, unsigned col) const override {
		const std::vector<ibVariantDescription>* list = List();
		if (list == nullptr || col != kColName || row >= list->size())
			return;   // BOUNDS FIRST — a queued paint can outlive the variant it was queued for
		// AN UNNAMED VARIANT SHOWS WHAT IT HAS — its place in the list, as the picker's menu shows it
		// (ibUnnamedVariantCaption); an empty row cannot be picked with any confidence (Max, 2026-09-29).
		variant = (*list)[row].m_name.IsEmpty() ? ibString(ibUnnamedVariantCaption(row)) : (*list)[row].m_name;
	}
	// …and it reads grey, like everything else here that generates itself.
	bool GetAttrByRow(unsigned row, unsigned col, ibDataViewItemAttr& attr) const override {
		const std::vector<ibVariantDescription>* list = List();
		if (list == nullptr || col != kColName || row >= list->size() || !(*list)[row].m_name.IsEmpty())
			return false;
		attr.SetColour(typeConv::WxColourToColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT)));
		return true;
	}
	bool SetValueByRow(const ibVariant& variant, unsigned row, unsigned col) override {
		std::vector<ibVariantDescription>* list = List();
		if (list == nullptr || col != kColName || row >= list->size())
			return false;
		const wxString name = variant.GetString();
		if (name.IsEmpty())
			return false;   // a nameless variant is unpickable — the name is how it is chosen
		if ((*list)[row].m_name.IsEmpty() && name == ibUnnamedVariantCaption(row))
			return false;   // a click through the shown caption is not a name given
		(*list)[row].m_name = name;
		return true;
	}

private:
	std::function<std::vector<ibVariantDescription>*()> m_variants;   // asked every time — no copy here
};

namespace {
wxArrayString ibAggregatesForField(const ibQueryConstructorField& field)
{
	wxArrayString words;
	for (const ibQueryKeyword keyword : ibQueryAggregatesFor(field.m_type))
		words.Add(ibQueryKeywordText(keyword));
	return words;
}
} // namespace

// ===========================================================================
//  The OUTPUT STRUCTURE — Report -> level -> level, as a tree over the ladder
// ===========================================================================
//
// ONE ROW OF THE STRUCTURE. A level is identified by its POSITION, because position is what a
// level IS here: the order is the nesting, so moving a level up is not "the same level somewhere
// else", it is a different report. (The filter tree keys its rows by the value object instead —
// there a row genuinely survives being re-parented.)
//
// The rows are POOLED and never dropped: the view may still be painting one when the ladder
// changes underneath it, and a row freed mid-paint is a crash with a stack that blames the paint.
// (ibStructurePos itself lives in the header — the panel keys its per-node buffers by the same
// coordinate the tree names its rows with, and one coordinate written twice is how the two came to
// disagree about what an AXIS row is.)

class ibStructureNode : public ibDataViewObject {
public:
	ibStructureNode(const ibStructurePos& pos, ibStructureNode* parent) : m_pos(pos), m_parent(parent) {}

	const ibStructurePos& GetPos() const { return m_pos; }
	// wxNOT_FOUND on anything that is not a level — a command aimed at a level then does nothing
	// where there is none, instead of acting on level zero.
	int GetLevel() const { return m_pos.IsLevel() ? m_pos.m_level : wxNOT_FOUND; }

	// A LEVEL CONTAINS THE NEXT ONE. Whether there IS a next one follows the ladder's length and
	// is re-stated on every rebuild — the front asks the ROW, not the model, so the row has to
	// carry the answer.
	void SetHasChild(bool hasChild) { m_hasChild = hasChild; }
	virtual bool IsContainer() const override { return m_hasChild; }

	virtual ibDataViewItem GetParentItem() const override {
		return m_parent != nullptr ? ibDataViewItem(m_parent) : ibDataViewItem();
	}

private:
	ibStructurePos   m_pos;
	ibStructureNode* m_parent;    // owned by the model, outlives this row
	bool             m_hasChild = false;
};

class ibComposerStructureModel : public ibDataViewModel {
public:
	// COLUMN 0 IS RESERVED by the fork (it paints blank and does not edit), so these start at 1.
	//
	// ⭐ THE FIELD IS NOT IN THE EXPANDER'S COLUMN. The tree hangs off the FIRST column, and the grid
	// refuses to start an edit there — a click belongs to open/close (the filter tab learnt this when
	// its "Left value" column carried the tree). So the first column is the TICK a level and an output
	// carry (m_use) — activated, not edited, as the filter's is — the node's column answers WHAT IT IS
	// (Report / Output / Grouping), and the field gets a column of its own.
	enum { kColNode = 1, kColField, kColKind, kColUse };

	// `fields` — the tree the page picks from, asked which fields a level's cell names (never owned here).
	explicit ibComposerStructureModel(std::function<std::vector<ibOutputDescription>*()> outputs,
		const ibSettingsFieldTree* fields = nullptr)
		: m_outputs(std::move(outputs)), m_fields(fields) {
	}

	// THE AXIS A ROW READS — its levels, or null where the coordinate points at nothing. Every
	// reader goes through here, so "is there such an output / such an axis" is answered once.
	std::vector<ibLevelDescription>* AxisOf(const ibStructurePos& pos) const {
		std::vector<ibOutputDescription>* outputs = m_outputs ? m_outputs() : nullptr;
		if (outputs == nullptr || pos.m_output < 0 || (size_t)pos.m_output >= outputs->size())
			return nullptr;
		ibOutputDescription& output = (*outputs)[pos.m_output];
		if (pos.m_axis == 1) return &output.m_columnGroups;
		if (pos.m_axis == 0) return &output.m_rowGroups;
		return nullptr;
	}

	size_t OutputCount() const {
		std::vector<ibOutputDescription>* outputs = m_outputs ? m_outputs() : nullptr;
		return outputs != nullptr ? outputs->size() : 0u;
	}

	size_t LevelCount(const ibStructurePos& pos) const {
		const std::vector<ibLevelDescription>* axis = AxisOf(pos);
		return axis != nullptr ? axis->size() : 0u;
	}

	// A CROSS-TABLE SHOWS ITS TWO AXES as rows of their own; a plain grouping shows its levels
	// straight under the output, because naming an axis that has no counterpart says nothing.
	//
	// 🛑 IT ASKED THE CONTENT — `LevelCount(columns) > 0` — and that answered "has a column heading
	// been added yet", which is a different question. A table is added EMPTY and its two nodes are
	// undeletable (Max, 2026-08-25), so the axes have to be there before anything is in them: asked
	// of the content, a fresh table showed as a plain grouping and there was nowhere to add the
	// first column heading. The kind is what somebody decided; it is stored, and this reads it.
	bool HasTwoAxes(int output) const {
		std::vector<ibOutputDescription>* outputs = m_outputs ? m_outputs() : nullptr;
		if (outputs == nullptr || output < 0 || (size_t)output >= outputs->size())
			return false;
		return (*outputs)[output].m_kind == ibCompositionOutputKind::Table;
	}

	// RE-READ THE STRUCTURE. Rows are pooled by coordinate, so they survive a rebuild; what changes
	// is how many the walk hands out and which of them still has a child.
	void Rebuild() {
		for (auto& entry : m_nodes)
			entry.second->SetHasChild(HasChildren(entry.first));
		Cleared();
	}

	ibDataViewItem RootItem() const { return ibDataViewItem(NodeFor(ibStructurePos(), nullptr)); }

	// View only — the tick is an activatable cell, which no veto reaches: the model is the one gate the fork asks
	// (see ibParameterModel::IsEnabledByRow).
	void SetReadOnly(bool readOnly) { m_readOnly = readOnly; }

	// The row for an output — the tree opens them, and a caller adding one selects it.
	ibDataViewItem ItemForOutput(int output) const {
		if (output < 0 || (size_t)output >= OutputCount())
			return ibDataViewItem();
		ibStructurePos pos; pos.m_output = output;
		return ibDataViewItem(NodeFor(pos, nullptr));
	}

	// THE ROW FOR ONE NODE, by its coordinate — what a caller that just added, moved or removed
	// something wants to put the cursor on. An axis or an output is named the same way, with the
	// parts it does not have left at -1.
	ibDataViewItem ItemForNode(int output, int axis, int level) const {
		if (output < 0 || (size_t)output >= OutputCount())
			return ibDataViewItem();
		ibStructurePos pos; pos.m_output = output; pos.m_axis = axis; pos.m_level = level;
		if (pos.IsLevel() && (size_t)level >= LevelCount(pos))
			return ibDataViewItem();
		return ibDataViewItem(NodeFor(pos, nullptr));
	}

	// The row for a level of the FIRST output's rows — what a caller that speaks the old flat
	// ladder means by "level N".
	ibDataViewItem ItemForLevel(int level) const {
		ibStructurePos pos; pos.m_output = 0; pos.m_axis = 0; pos.m_level = level;
		if (level < 0 || (size_t)level >= LevelCount(pos))
			return ibDataViewItem();
		return ibDataViewItem(NodeFor(pos, nullptr));
	}
	// THE LEVEL A ROW STANDS FOR, or wxNOT_FOUND on anything that is not one.
	int LevelAt(const ibDataViewItem& item) const {
		const ibStructureNode* node = static_cast<const ibStructureNode*>(item.GetId());
		return node != nullptr ? node->GetLevel() : wxNOT_FOUND;
	}
	// WHERE A ROW POINTS, whole — what the panel needs to edit the thing that was selected.
	ibStructurePos PosAt(const ibDataViewItem& item) const {
		const ibStructureNode* node = static_cast<const ibStructureNode*>(item.GetId());
		return node != nullptr ? node->GetPos() : ibStructurePos();
	}

	// ---- ibDataViewModel ----
	void GetValue(ibVariant& variant, const ibDataViewItem& item, ibModelId col) const override {
		const ibStructureNode* node = static_cast<const ibStructureNode*>(item.GetId());
		if (node == nullptr)
			return;
		const ibStructurePos pos = node->GetPos();

		if (pos.IsReport()) {
			// THE ROOT SAYS WHAT IT IS. Everything below it is an output of this one report.
			if (col == kColNode)
				variant = _("Report");
			return;
		}

		if (pos.IsOutput()) {
			std::vector<ibOutputDescription>* outputs = m_outputs ? m_outputs() : nullptr;
			if (col == kColUse && outputs != nullptr && (size_t)pos.m_output < outputs->size())
				variant = (*outputs)[pos.m_output].m_use;
			if (col != kColNode)
				return;
			// WHAT THIS OUTPUT IS — read off its own fields, exactly as the engine reads it: a
			// column axis makes it a table. Its NAME is shown beside that when it has one, since
			// that is how a query package addresses it (ONTO).
			if (outputs == nullptr || (size_t)pos.m_output >= outputs->size())
				return;
			const ibOutputDescription& output = (*outputs)[pos.m_output];
			// ⚠ NOT "Grouping" — that is what its LEVELS are called, and two rows reading the same
			// word one under another is how a tree stops saying anything (Max, on the first run).
			// An output is a place: what it holds is its levels, what it is called is its own.
			const ibString kind = HasTwoAxes(pos.m_output) ? _("Table") : _("Output");
			// ⚠ ASCII IN THE SEPARATOR, deliberately. This file has no BOM, so MSVC reads a UTF-8
			// em-dash in a literal as ANSI bytes and the row came out with mojibake between the two
			// names, `Output ??? Output2` (seen
			// live once outputs started carrying names, 2026-08-27). Anything a person must READ goes
			// through _() and the message catalogue; punctuation written in code stays ASCII.
			variant = output.m_name.IsEmpty() ? kind : kind + wxT(" - ") + output.m_name;
			return;
		}

		if (pos.IsAxis()) {
			if (col == kColNode)
				variant = pos.m_axis == 1 ? _("Columns") : _("Rows");
			return;
		}

		const std::vector<ibLevelDescription>* axis = AxisOf(pos);
		if (axis == nullptr || (size_t)pos.m_level >= axis->size())
			return;   // BOUNDS FIRST — a queued paint can outlive the level it was queued for
		const ibLevelDescription& level = (*axis)[pos.m_level];

		if (col == kColUse) {
			variant = level.m_use;
			return;
		}
		if (col == kColNode) {
			// WHAT THIS LEVEL IS — asked of the level, not read off its emptiness. The rows are a
			// level of their own kind, and the row says so where a person looks for it.
			variant = level.IsDetailRecords() ? _("Detail records") : _("Grouping");
			return;
		}
		if (col == kColField) {
			// EVERY FIELD OF THE LEVEL, in order — a level groups by all of them together, so
			// showing only the first would describe a different report. The detail level has none
			// to show: what it prints is the rows, and the fields cell has nothing to add.
			if (level.m_settings.m_group.m_lines.empty()) {
				variant = wxString();   // the records name no field — the Structure cell above already says so
				return;
			}
			// A field the options of the base take away is not named: the level stays — what it holds
			// hangs under it — and groups by it still, unseen.
			wxString fields;
			for (const auto& field : level.m_settings.m_group.m_lines) {
				if (m_fields != nullptr && !m_fields->IsAvailable(field.m_path))
					continue;
				if (!fields.IsEmpty()) fields += wxT(", ");
				fields += m_fields != nullptr ? m_fields->GetFieldText(field.m_path) : field.m_path.ToWxString();
			}
			variant = fields;
			return;
		}
		// (No kind here — it belongs to each FIELD, and they are shown on the Grouping page.)
	}

	// WRITTEN BY THE CELL, not through here: both columns are VALUES, and the cell hands the
	// chosen value straight to the ladder (a field through the picker, a kind through the quick
	// choice). Text arriving here would only be a string that looks like one of them. ONLY THE TICK writes here — a
	// toggle has no editor of its own (the panel hears ibEVT_DATAVIEW_ITEM_VALUE_CHANGED and marks the settings touched).
	bool SetValue(const ibVariant& variant, const ibDataViewItem& item, ibModelId col) override {
		const ibStructureNode* node = static_cast<const ibStructureNode*>(item.GetId());
		if (m_readOnly || col != kColUse || node == nullptr)
			return false;
		const ibStructurePos pos = node->GetPos();
		bool* use = nullptr;
		std::vector<ibOutputDescription>* outputs = m_outputs ? m_outputs() : nullptr;
		if (pos.IsOutput() && outputs != nullptr && (size_t)pos.m_output < outputs->size())
			use = &(*outputs)[pos.m_output].m_use;
		else if (pos.IsLevel()) {
			std::vector<ibLevelDescription>* axis = AxisOf(pos);
			if (axis != nullptr && (size_t)pos.m_level < axis->size())
				use = &(*axis)[pos.m_level].m_use;
		}
		if (use == nullptr || *use == variant.GetBoolean())
			return false;
		*use = variant.GetBoolean();
		return true;
	}

	ibDataViewItem GetParent(const ibDataViewItem& item) const override {
		const ibStructureNode* node = static_cast<const ibStructureNode*>(item.GetId());
		return node != nullptr ? node->GetParentItem() : ibDataViewItem();
	}

	bool IsContainer(const ibDataViewItem& item) const override {
		// The invisible root is a container, or the first fetch never happens.
		if (!item.IsOk())
			return true;
		const ibStructureNode* node = static_cast<const ibStructureNode*>(item.GetId());
		return node != nullptr && node->IsContainer();
	}

	// THE REPORT NODE HAS NO KIND — it is not a grouping, and drawing an empty editable cell
	// beside it would invite a choice that means nothing.
	// ONLY A LEVEL HAS A FIELD AND A KIND. The report, an output and an axis are places, not
	// settings — drawing empty editable cells beside them would invite a choice that means nothing.
	bool HasValue(const ibDataViewItem& item, ibModelId col) const override {
		const ibStructureNode* node = static_cast<const ibStructureNode*>(item.GetId());
		if (node == nullptr)
			return true;
		if (node->GetPos().IsOutput())
			return col == kColNode || col == kColUse;   // an output is switched off whole, as a level is
		if (!node->GetPos().IsLevel())
			return col == kColNode;
		return true;
	}

	// ...AND THEY ARE NOT EDITED. Their captions say what the report and its outputs ARE, which is
	// read off the structure, not typed over it — only an output's tick is.
	bool IsEnabled(const ibDataViewItem& item, ibModelId col) const override {
		const ibStructureNode* node = static_cast<const ibStructureNode*>(item.GetId());
		if (col == kColUse && m_readOnly)
			return false;
		return node == nullptr || node->GetPos().IsLevel() || (col == kColUse && node->GetPos().IsOutput());
	}

	unsigned int GetFirstFetch(const ibDataViewItem& parent, const ibDataViewItem& /*anchor*/,
		int /*count*/, ibDataViewItemArray& out) const override {
		// THE REPORT NODE IS THE ONLY TOP-LEVEL ROW; a level hangs under the level before it, so
		// the ladder reads on screen as the nesting it actually is.
		if (!parent.IsOk()) {
			out.Add(RootItem());
			return 1;
		}
		ibStructureNode* node = static_cast<ibStructureNode*>(parent.GetId());
		if (node == nullptr)
			return 0;
		const ibStructurePos pos = node->GetPos();

		// THE REPORT'S CHILDREN ARE ITS OUTPUTS — as many as were declared, printed in this order.
		if (pos.IsReport()) {
			// ⚠ AN OUTPUT WITH NOTHING IN IT IS NOT SHOWN. A composition always HAS one — that is
			// what makes "no output at all" impossible downstream — but an empty row under the
			// report says nothing to the person looking at it, and a report that was never
			// configured should read as empty, because it is.
			unsigned int shown = 0;
			const size_t count = OutputCount();
			for (size_t i = 0; i < count; ++i) {
				ibStructurePos child; child.m_output = (int)i;
				if (!HasChildren(child))
					continue;
				out.Add(ibDataViewItem(NodeFor(child, node)));
				++shown;
			}
			return shown;
		}

		// AN OUTPUT SHOWS ITS AXES only when it HAS two — a cross-table. A plain grouping hangs its
		// levels straight underneath, because a row called "Rows" with no "Columns" beside it is a
		// heading that answers a question nobody asked.
		if (pos.IsOutput()) {
			if (HasTwoAxes(pos.m_output)) {
				for (int axis = 0; axis <= 1; ++axis) {
					ibStructurePos child; child.m_output = pos.m_output; child.m_axis = axis;
					out.Add(ibDataViewItem(NodeFor(child, node)));
				}
				return 2;
			}
			ibStructurePos first; first.m_output = pos.m_output; first.m_axis = 0; first.m_level = 0;
			if (LevelCount(first) == 0)
				return 0;
			out.Add(ibDataViewItem(NodeFor(first, node)));
			return 1;
		}

		// AN AXIS OPENS ON ITS FIRST LEVEL; a level contains the next one, so the ladder reads on
		// screen as the nesting it actually is.
		ibStructurePos child = pos;
		child.m_level = pos.IsAxis() ? 0 : pos.m_level + 1;
		if ((size_t)child.m_level >= LevelCount(child))
			return 0;
		out.Add(ibDataViewItem(NodeFor(child, node)));
		return 1;
	}

private:
	// Does this row have anything under it? Asked on every rebuild, because the front asks the ROW
	// and the row has to carry the answer.
	bool HasChildren(const ibStructurePos& pos) const {
		if (pos.IsReport()) {
			// …and it has children only if one of its outputs has something in it — see the fetch.
			for (size_t i = 0; i < OutputCount(); ++i) {
				ibStructurePos output; output.m_output = (int)i;
				if (HasChildren(output))
					return true;
			}
			return false;
		}
		if (pos.IsOutput()) {
			if (HasTwoAxes(pos.m_output))
				return true;
			ibStructurePos rows; rows.m_output = pos.m_output; rows.m_axis = 0;
			return LevelCount(rows) > 0;
		}
		ibStructurePos next = pos;
		next.m_level = pos.IsAxis() ? 0 : pos.m_level + 1;
		return (size_t)next.m_level < LevelCount(next);
	}

	// The row for a coordinate, created on the way down so every row has its parent. Pooled BY
	// COORDINATE: the tree hands out pointers and keeps them, so the same place must always be the
	// same row — rebuilding into fresh objects is how a selection ends up pointing at nothing.
	// THE PARENT OF A COORDINATE, worked out rather than passed in: a level hangs under the level
	// before it (or under its axis / its output), an axis under its output, an output under the
	// report. Without this a row created on demand — the freshly added level, asked for so the tree
	// can open on it — had NO parent, and a row with no parent cannot be expanded to: the tree
	// stayed shut over a level that was really there.
	ibStructureNode* ParentFor(const ibStructurePos& pos) const {
		if (pos.IsReport())
			return nullptr;
		if (pos.IsOutput())
			return NodeFor(ibStructurePos(), nullptr);          // the report
		ibStructurePos up = pos;
		if (pos.IsAxis()) {
			up.m_axis = -1;                                     // its output
		}
		else if (pos.m_level == 0) {
			up.m_level = -1;
			if (!HasTwoAxes(pos.m_output))
				up.m_axis = -1;                                 // a plain grouping hangs off the output
		}
		else {
			up.m_level = pos.m_level - 1;                       // the level above it
		}
		return NodeFor(up, nullptr);
	}

	ibStructureNode* NodeFor(const ibStructurePos& pos, ibStructureNode* parent) const {
		const auto found = m_nodes.find(pos);
		if (found != m_nodes.end())
			return found->second.get();
		if (parent == nullptr)
			parent = ParentFor(pos);
		wxObjectDataPtr<ibStructureNode> node(new ibStructureNode(pos, parent));
		node->SetHasChild(HasChildren(pos));
		ibStructureNode* raw = node.get();
		m_nodes[pos] = node;
		return raw;
	}

	std::function<std::vector<ibOutputDescription>*()> m_outputs;   // asked every time — no copy kept here
	const ibSettingsFieldTree* m_fields = nullptr;   // which fields a level's cell names — see GetValue
	mutable std::map<ibStructurePos, wxObjectDataPtr<ibStructureNode>> m_nodes;
	bool m_readOnly = false;
};

// ---------------------------------------------------------------------------
// THE GROUPING FIELDS OF ONE LEVEL — "a grouping may be made of several elements" (Max).
//
// A flat list, because that is what a level's key IS: the fields it groups by TOGETHER, in order,
// each with its own unfold. The order matters to the reader (it is how the heading reads) and not
// to the engine, which groups by the tuple either way.
//
// It edits the level the structure tree has selected, asked for through a callback rather than
// held: the selection moves, and a page holding a pointer would go on editing the level that was
// selected when it was built.
// ---------------------------------------------------------------------------
// A PLAIN LIST OF PATHS, as a model — what the available-fields page shows. One column, no
// children, rows pooled by position; the list itself is asked for through a callback, so the page
// follows the selection instead of holding whichever node was selected when it was built.
// ⭐ THE SELECTED-FIELDS TABLE, and a row of it is not a string any more: it is a FIELD, the `Auto`
// row that says where everything the storey above chose lands (2026-08-28), or a GROUP — a title, a
// placement and rows of its own, as a table's column group (2026-11-23). Named for what it lists
// rather than for the C++ type it used to hold.
//
// A ROW IS ITS PATH — its index in the table, then in each group down to it — as the structure tree's
// row is its coordinate: the order is the meaning, so a row moved is a different row. Pooled by path
// and never dropped, for the structure tree's reason: a row freed mid-paint is a crash that blames the
// paint.
class ibSelectedListModel : public ibDataViewModel {
public:
	// COLUMN 0 IS RESERVED by the fork. The tree hangs off the first column, and the grid refuses to
	// start an edit there (the structure tree's lesson) — so the TICK is there (m_use; activated, not edited, as the
	// filter's), the field is shown next, and a group's title and placement, which are edited, are columns of their own.
	enum { kColText = 1, kColTitle, kColPlacement, kColUse };

	// `fields` — the tree the page picks from, asked which lines are shown (never owned here).
	explicit ibSelectedListModel(std::function<std::vector<ibSelectedFieldDescription>*()> list,
		const ibSettingsFieldTree* fields = nullptr)
		: m_list(std::move(list)), m_fields(fields) {}

	void GetValue(ibVariant& variant, const ibDataViewItem& item, ibModelId col) const override;
	bool SetValue(const ibVariant& variant, const ibDataViewItem& item, ibModelId col) override;
	ibDataViewItem GetParent(const ibDataViewItem& item) const override;
	// A GROUP'S TITLE AND PLACEMENT are a group's — no empty editable cell beside a field.
	bool HasValue(const ibDataViewItem& item, ibModelId col) const override;
	bool IsEnabled(const ibDataViewItem& item, ibModelId col) const override {
		return !(m_readOnly && col == kColUse) && HasValue(item, col);
	}
	unsigned int GetFirstFetch(const ibDataViewItem& parent, const ibDataViewItem&,
		int, ibDataViewItemArray& out) const override;

	// View only — the tick is an activatable cell, which no veto reaches (see ibParameterModel::IsEnabledByRow).
	void SetReadOnly(bool readOnly) { m_readOnly = readOnly; }

	// The rows under `parent` — the table itself for an empty path; null where the path names no group.
	std::vector<ibSelectedFieldDescription>* List(const std::vector<size_t>& parent = {}) const;
	// The row a path names, or null.
	ibSelectedFieldDescription* DescriptionAt(const std::vector<size_t>& row) const;
	// RE-READ THE TABLE. Rows are pooled by path, so they survive a rebuild; what changes is how many
	// the walk hands out and which group still has rows under it.
	void Rebuild();

	std::vector<size_t> RowAt(const ibDataViewItem& item) const;   // empty — no row
	ibDataViewItem ItemForRow(const std::vector<size_t>& row) const;
	// A title or a placement typed into a group's cell — the page marks the settings touched.
	void SetOnChanged(std::function<void()> changed) { m_changed = std::move(changed); }

	// THE PLACEMENT WORDS, in ibColumnGroupKind's order — the words a table's column group uses.
	static wxArrayString PlacementWords();

private:
	class Row;
	Row* RowFor(const std::vector<size_t>& row) const;
	bool HasChildren(const std::vector<size_t>& row) const;

	std::function<std::vector<ibSelectedFieldDescription>*()> m_list;
	const ibSettingsFieldTree* m_fields = nullptr;   // which lines are shown — see GetFirstFetch
	std::function<void()> m_changed;
	mutable std::map<std::vector<size_t>, wxObjectDataPtr<class ibSelectedListModel::Row>> m_rows;
	bool m_readOnly = false;
};

class ibSelectedListModel::Row : public ibDataViewObject {
public:
	Row(const std::vector<size_t>& row, Row* parent) : m_row(row), m_parent(parent) {}

	virtual bool IsContainer() const override { return m_hasChild; }
	virtual ibDataViewItem GetParentItem() const override {
		return m_parent != nullptr ? ibDataViewItem(m_parent) : ibDataViewItem();
	}

	const std::vector<size_t>& GetRow() const { return m_row; }
	// A GROUP CONTAINS ITS ROWS. Whether it has any is re-stated on every rebuild — the front asks the
	// ROW, not the model, so the row has to carry the answer.
	void SetHasChild(bool hasChild) { m_hasChild = hasChild; }

private:
	std::vector<size_t> m_row;
	Row*                m_parent;   // owned by the model, outlives this row
	bool                m_hasChild = false;
};

std::vector<ibSelectedFieldDescription>* ibSelectedListModel::List(const std::vector<size_t>& parent) const
{
	if (parent.empty())
		return m_list ? m_list() : nullptr;
	ibSelectedFieldDescription* group = DescriptionAt(parent);
	return group != nullptr && group->IsGroup() ? &group->m_children : nullptr;
}

ibSelectedFieldDescription* ibSelectedListModel::DescriptionAt(const std::vector<size_t>& row) const
{
	std::vector<ibSelectedFieldDescription>* list = m_list ? m_list() : nullptr;
	ibSelectedFieldDescription* at = nullptr;
	for (const size_t index : row) {
		if (list == nullptr || index >= list->size())
			return nullptr;
		at = &(*list)[index];
		list = at->IsGroup() ? &at->m_children : nullptr;
	}
	return at;
}

void ibSelectedListModel::Rebuild()
{
	for (auto& entry : m_rows)
		entry.second->SetHasChild(HasChildren(entry.first));
	Cleared();
}

// A GROUP HAS ROWS when one of them is shown — a group whose fields the options of the base all take
// away opens on nothing, so it does not offer to open.
bool ibSelectedListModel::HasChildren(const std::vector<size_t>& row) const
{
	const ibSelectedFieldDescription* group = DescriptionAt(row);
	if (group == nullptr || !group->IsGroup())
		return false;
	for (const ibSelectedFieldDescription& child : group->m_children)
		if (m_fields == nullptr || m_fields->IsAvailable(child.m_path))
			return true;
	return false;
}

// The row for a path, created on the way down so every row has its parent — a row created on demand
// with none could not be expanded to (the structure tree learnt that).
ibSelectedListModel::Row* ibSelectedListModel::RowFor(const std::vector<size_t>& row) const
{
	const auto found = m_rows.find(row);
	if (found != m_rows.end())
		return found->second.get();
	Row* parent = row.size() > 1 ? RowFor(std::vector<size_t>(row.begin(), row.end() - 1)) : nullptr;
	wxObjectDataPtr<Row> made(new Row(row, parent));
	made->SetHasChild(HasChildren(row));
	m_rows[row] = made;
	return made.get();
}

std::vector<size_t> ibSelectedListModel::RowAt(const ibDataViewItem& item) const
{
	const Row* row = static_cast<const Row*>(item.GetId());
	return row != nullptr ? row->GetRow() : std::vector<size_t>();
}

ibDataViewItem ibSelectedListModel::ItemForRow(const std::vector<size_t>& row) const
{
	return !row.empty() && DescriptionAt(row) != nullptr ? ibDataViewItem(RowFor(row)) : ibDataViewItem();
}

wxArrayString ibSelectedListModel::PlacementWords()
{
	wxArrayString words;
	words.Add(_("Horizontal"));   // ibColumnGroupHorizontal
	words.Add(_("Vertical"));     // ibColumnGroupVertical
	words.Add(_("In cell"));      // ibColumnGroupInCell
	return words;
}

void ibSelectedListModel::GetValue(ibVariant& variant, const ibDataViewItem& item, ibModelId col) const
{
	const ibSelectedFieldDescription* at = DescriptionAt(RowAt(item));
	if (at == nullptr)
		return;   // BOUNDS FIRST — a queued paint can outlive the row it was queued for

	if (col == kColUse) {
		variant = at->m_use;
		return;
	}
	if (col == kColTitle) {
		if (at->IsGroup())
			variant = ibTranslateString(at->m_title).GetString();   // in the language a person reads, as a field's title
		return;
	}
	if (col == kColPlacement) {
		const wxArrayString words = PlacementWords();
		if (at->IsGroup() && (size_t)at->m_placement < words.size())
			variant = words[(size_t)at->m_placement];
		return;
	}
	if (col != kColText)
		return;
	// ⭐ THE `Auto` ROW READS AS WHAT IT IS. It names no field — it says "everything the storey above
	// chose, here" — so it is drawn as the word rather than as a blank line, which is what an empty
	// path would look like and is a different thing entirely. A group says it is one; what it is
	// called is its title, a column of its own.
	if (at->IsGroup())
		variant = _("Group");
	else if (at->IsAuto())
		variant = _("<Auto>");
	else
		variant = m_fields != nullptr ? m_fields->GetFieldText(at->m_path) : at->m_path.ToWxString();
}

bool ibSelectedListModel::SetValue(const ibVariant& variant, const ibDataViewItem& item, ibModelId col)
{
	ibSelectedFieldDescription* at = DescriptionAt(RowAt(item));
	if (at == nullptr)
		return false;
	if (col == kColUse) {
		// THE TICK — every row has one, a field, the Auto row and a group alike: unticked, it stays and is not shown.
		if (m_readOnly || at->m_use == variant.GetBoolean())
			return false;
		at->m_use = variant.GetBoolean();
	}
	else if (!at->IsGroup()) {
		return false;
	}
	else if (col == kColTitle) {
		// THE LANGUAGE IN FORCE is the one the cell shows, so it is the one typing writes; the others stay as they were
		// (the "..." edits them all), as a field's title (ibFieldModel). Emptied, that language is taken out — and a
		// title with no language left is empty: a choice, the group then draws no heading band.
		const ibString text = variant.GetString();
		ibTranslateString title(at->m_title);
		if (text == title.GetString())
			return false;   // nothing changed — a click through the cell is not an edit of it
		if (text.IsEmpty())
			title.RemoveTranslate(ibBackendLocalization::GetUserLanguage());
		else
			title.SetTranslate(text);
		at->m_title = title.GetRawText();
	}
	else if (col == kColPlacement) {
		const int picked = PlacementWords().Index(variant.GetString().ToWxString());
		if (picked == wxNOT_FOUND)
			return false;   // a word that names no placement leaves the old one standing
		at->m_placement = (ibColumnGroupKind)picked;
	}
	else {
		return false;
	}
	if (m_changed)
		m_changed();
	return true;
}

ibDataViewItem ibSelectedListModel::GetParent(const ibDataViewItem& item) const
{
	const Row* row = static_cast<const Row*>(item.GetId());
	return row != nullptr ? row->GetParentItem() : ibDataViewItem();
}

bool ibSelectedListModel::HasValue(const ibDataViewItem& item, ibModelId col) const
{
	if (col != kColTitle && col != kColPlacement)
		return true;
	const ibSelectedFieldDescription* at = DescriptionAt(RowAt(item));
	return at != nullptr && at->IsGroup();
}

unsigned int ibSelectedListModel::GetFirstFetch(const ibDataViewItem& parent, const ibDataViewItem&,
	int, ibDataViewItemArray& out) const
{
	// THE TABLE'S ROWS under the invisible root, a group's under the group.
	const std::vector<size_t> under = RowAt(parent);
	if (parent.IsOk() && under.empty())
		return 0;
	const std::vector<ibSelectedFieldDescription>* list = List(under);
	if (list == nullptr)
		return 0;
	// ⭐ A ROW IS ITS PATH, so leaving one out needs no mapping: a field the options of the base take
	// away is not listed, stays in the set and is applied — hidden, never removed.
	unsigned int added = 0;
	std::vector<size_t> row = under;
	row.push_back(0);
	for (size_t i = 0; i < list->size(); ++i) {
		if (m_fields != nullptr && !m_fields->IsAvailable((*list)[i].m_path))
			continue;
		row.back() = i;
		out.Add(ibDataViewItem(RowFor(row)));
		++added;
	}
	return added;
}

// ONE ROW of that list — its position, and nothing else. A grouping field has no children and no
// identity beyond where it sits, so the row is the position.
class ibGroupingFieldRow : public ibDataViewObject {
public:
	explicit ibGroupingFieldRow(size_t row) : m_row(row) {}
	size_t GetRow() const { return m_row; }
	virtual bool IsContainer() const override { return false; }
	virtual ibDataViewItem GetParentItem() const override { return ibDataViewItem(); }
private:
	size_t m_row;
};

class ibGroupingFieldsModel : public ibDataViewModel {
public:
	// kColUse — the line's tick (m_use), shown first: unticked, the line stays and folds nothing.
	enum { kColField = 1, kColKind, kColUse };

	// `fields` — the tree the page picks from, asked which lines are shown (never owned here).
	explicit ibGroupingFieldsModel(std::function<ibLevelDescription*()> level,
		const ibSettingsFieldTree* fields = nullptr)
		: m_level(std::move(level)), m_fields(fields) {
	}

	ibLevelDescription* Level() const { return m_level ? m_level() : nullptr; }
	size_t FieldCount() const {
		const ibLevelDescription* level = Level();
		return level != nullptr ? level->m_settings.m_group.m_lines.size() : 0u;
	}

	void Rebuild() { Cleared(); }
	// View only — the tick is an activatable cell, which no veto reaches (see ibParameterModel::IsEnabledByRow).
	void SetReadOnly(bool readOnly) { m_readOnly = readOnly; }

	ibDataViewItem ItemForRow(size_t row) const {
		return row < FieldCount() ? ibDataViewItem(RowFor(row)) : ibDataViewItem();
	}
	int RowAt(const ibDataViewItem& item) const {
		const ibGroupingFieldRow* row = static_cast<const ibGroupingFieldRow*>(item.GetId());
		return row != nullptr ? (int)row->GetRow() : wxNOT_FOUND;
	}

	void GetValue(ibVariant& variant, const ibDataViewItem& item, ibModelId col) const override {
		const ibLevelDescription* level = Level();
		const int row = RowAt(item);
		if (level == nullptr || row == wxNOT_FOUND || (size_t)row >= level->m_settings.m_group.m_lines.size())
			return;   // BOUNDS FIRST — a queued paint can outlive the level it was queued for
		if (col == kColUse)
			variant = level->m_settings.m_group.m_lines[row].m_use;
		else if (col == kColField)
			variant = m_fields != nullptr ? m_fields->GetFieldText(level->m_settings.m_group.m_lines[row].m_path)
				: level->m_settings.m_group.m_lines[row].m_path.ToWxString();
		else if (col == kColKind)
			variant = ibValue::CreateEnumObject<ibValueEnumGroupKind>(level->m_settings.m_group.m_lines[row].m_kind).GetString();
	}

	// Written through the CELLS, which hand over values (a field through the picker, a kind through
	// the runtime's quick choice) — text arriving here would be a string that looks like one. ONLY THE TICK writes
	// here (the page hears ibEVT_DATAVIEW_ITEM_VALUE_CHANGED and marks the settings touched).
	bool SetValue(const ibVariant& variant, const ibDataViewItem& item, ibModelId col) override {
		ibLevelDescription* level = Level();
		const int row = RowAt(item);
		if (m_readOnly || col != kColUse || level == nullptr || row == wxNOT_FOUND
		 || (size_t)row >= level->m_settings.m_group.m_lines.size()
		 || level->m_settings.m_group.m_lines[row].m_use == variant.GetBoolean())
			return false;
		level->m_settings.m_group.m_lines[row].m_use = variant.GetBoolean();
		return true;
	}
	bool IsEnabled(const ibDataViewItem&, ibModelId col) const override { return !(m_readOnly && col == kColUse); }

	ibDataViewItem GetParent(const ibDataViewItem&) const override { return ibDataViewItem(); }
	bool IsContainer(const ibDataViewItem& item) const override { return !item.IsOk(); }

	unsigned int GetFirstFetch(const ibDataViewItem& parent, const ibDataViewItem& /*anchor*/,
		int /*count*/, ibDataViewItemArray& out) const override {
		if (parent.IsOk())
			return 0;
		// Left out the way the selected fields are — see ibSelectedListModel::GetFirstFetch.
		const ibLevelDescription* level = Level();
		unsigned int added = 0;
		for (size_t i = 0; i < FieldCount(); ++i) {
			if (m_fields != nullptr && !m_fields->IsAvailable(level->m_settings.m_group.m_lines[i].m_path))
				continue;
			out.Add(ibDataViewItem(RowFor(i)));
			++added;
		}
		return added;
	}

private:
	// Rows pooled by position — the view keeps the pointers it was handed, so the same position has
	// to stay the same row across a rebuild.
	ibGroupingFieldRow* RowFor(size_t row) const {
		while (m_rows.size() <= row)
			m_rows.push_back(wxObjectDataPtr<ibGroupingFieldRow>(new ibGroupingFieldRow(m_rows.size())));
		return m_rows[row].get();
	}

	std::function<ibLevelDescription*()> m_level;
	const ibSettingsFieldTree* m_fields = nullptr;   // which lines are shown — see GetFirstFetch
	mutable std::vector<wxObjectDataPtr<ibGroupingFieldRow>> m_rows;
	bool m_readOnly = false;
};

// The art and the command-append helper are NOT spelled here: they live in settingsStyle.h, which
// this folder was split around. Two byte-identical copies stood here under composer-flavoured
// names, which is exactly the drift the shared header exists to prevent.

// THE PICKER IS THE PANEL'S. Which fields this composition has is one question with one answer,
// and the panel below already builds it — so the structure's cells and its "Add grouping" button
// open that very tree instead of a second one assembled up here.
static ibRowValueCellRenderer::FieldChooser ibComposerFieldChooser(ibComposerSettingsPanel* panel)
{
	return [panel](wxWindow* parent, const wxString& held) -> ibValueCompositionField* {
		return panel != nullptr ? panel->ChooseStructureField(parent, held) : nullptr;
	};
}

// ⭐⭐ ADDING A GROUPING IS A FORM, NOT A FIELD PICKER (Max, 2026-08-21: adding one must open a form
// that composes the grouping, with the option of an EMPTY grouping — the detail records: a node
// with no group, but a node all the same).
//
// A grouping is not one field: it is a LIST of them, welded into one heading, each with its own
// unfold. A picker that asks for one field can only ever make a one-field level, and the rest had
// to be added afterwards on another tab — so the act of adding said less than the thing being
// added. This form is that list, at the moment the level is made.
//
// AND THE EMPTY LIST IS AN ANSWER. A node with no fields is the DETAIL RECORDS — a node all the
// same, with its own filter, sort and selected fields — so "OK with nothing in the list" is not a
// cancelled dialog: it is the level that prints the rows.
class ibComposerGroupingDialog : public ibDialog
{
public:
	ibComposerGroupingDialog(ibComposerSettingsPanel* panel, const ibLevelDescription& seed)
		: ibDialog(panel, wxID_ANY, _("Grouping"), wxDefaultPosition, wxDefaultSize,
			wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
		  m_panel(panel), m_node(seed)
	{
		wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);

		ibAuiToolBar* bar = new ibAuiToolBar(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORIZONTAL);
		bar->SetToolBitmapSize(FromDIP(wxSize(16, 16)));
		// ⚠ ASCII ONLY IN UI LITERALS — this file has no BOM, so MSVC reads it as ANSI.
		bar->AddTool(wxID_ADD, _("Add field"), ibSettingsArt(wxASCII_STR(wxART_NEW), this), _("Add field"));
		bar->AddTool(wxID_DELETE, _("Delete"), ibSettingsArt(wxASCII_STR(wxART_DELETE), this), _("Delete"));
		bar->AddSeparator();
		bar->AddTool(wxID_UP, _("Move up"), ibSettingsArt(wxASCII_STR(wxART_GO_UP), this), _("Move up"));
		bar->AddTool(wxID_DOWN, _("Move down"), ibSettingsArt(wxASCII_STR(wxART_GO_DOWN), this), _("Move down"));
		bar->Realize();
		sizer->Add(bar, 0, wxEXPAND | wxALL, FromDIP(4));

		m_view = new ibDataViewCtrl(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(430, 220)),
			wxDV_ROW_LINES | wxDV_SINGLE);
		ibStyleSettingsGrid(m_view);
		// THE SAME MODEL THE GROUPING TAB USES, over the node being MADE rather than the one
		// selected. It asks for its level through a callback, so handing it another level is the
		// whole of what this dialog had to do differently.
		m_model = new ibGroupingFieldsModel([this]() -> ibLevelDescription* { return &m_node; });
		m_view->AssociateModel(m_model.get());

		// THE TICK FIRST, as on the tab: the model writes it into the node being made (m_use).
		m_view->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(wxEmptyString,
			new ibDataViewToggleRenderer(ibDataViewToggleRenderer::GetDefaultType(), wxDATAVIEW_CELL_ACTIVATABLE),
			ibGroupingFieldsModel::kColUse, FromDIP(24), wxAlignment::wxALIGN_CENTER));

		m_view->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Field"),
			new ibRowValueCellRenderer(this, ibComposerFieldChooser(m_panel),
				[this](const ibDataViewItem& row) -> ibValue {
					const int at = m_model->RowAt(row);
					return (at != wxNOT_FOUND && (size_t)at < m_node.m_settings.m_group.m_lines.size())
						? ibValue(new ibValueCompositionField(m_node.m_settings.m_group.m_lines[at].m_path)) : ibValue();
				},
				[this](const ibDataViewItem& row, const ibValue& value) {
					const int at = m_model->RowAt(row);
					if (at == wxNOT_FOUND || (size_t)at >= m_node.m_settings.m_group.m_lines.size())
						return;
					ibValueCompositionField* field = nullptr;
					if (value.ConvertToValue(field) && field != nullptr)
						m_node.m_settings.m_group.m_lines[at].m_path = field->GetPath();
					else
						m_node.m_settings.m_group.m_lines.erase(m_node.m_settings.m_group.m_lines.begin() + at);   // cleared = out of the key
					Refresh();
				}),
			ibGroupingFieldsModel::kColField, FromDIP(240), wxAlignment::wxALIGN_LEFT));

		// THE UNFOLD BELONGS TO THE FIELD — same rule as on the tab, and the same refusal when a
		// level of several fields is asked to walk one field's parent chain.
		m_view->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Kind"),
			new ibRowValueCellRenderer(this, ibComposerFieldChooser(m_panel),
				[this](const ibDataViewItem& row) -> ibValue {
					const int at = m_model->RowAt(row);
					return (at != wxNOT_FOUND && (size_t)at < m_node.m_settings.m_group.m_lines.size())
						? ibValue::CreateEnumObject<ibValueEnumGroupKind>(m_node.m_settings.m_group.m_lines[at].m_kind) : ibValue();
				},
				[this](const ibDataViewItem& row, const ibValue& value) {
					const int at = m_model->RowAt(row);
					if (at == wxNOT_FOUND || (size_t)at >= m_node.m_settings.m_group.m_lines.size())
						return;
					const ibQueryDimUnfold kind = value.ConvertToEnumValue<ibQueryDimUnfold>();
					if (kind != ibQueryDimUnfold::Elements && m_node.m_settings.m_group.m_lines.size() > 1) {
						ibMessageBox(_("This grouping is made of several fields, and a hierarchy unfolds "
						               "one field's parent chain.\n\nGive the hierarchy field a grouping "
						               "of its own."),
							GetTitle(), wxOK | wxICON_WARNING, this);
						return;
					}
					m_node.m_settings.m_group.m_lines[at].m_kind = kind;
					Refresh();
				}),
			ibGroupingFieldsModel::kColKind, FromDIP(150), wxAlignment::wxALIGN_LEFT));

		sizer->Add(m_view, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(4));

		// ⭐⭐ BY PERIODS — the strip the query constructor's Totals tab already has, on the form that
		// makes a level here. Same three parts (`PERIODS(unit, from, to)`), same gate: it is HIDDEN,
		// not greyed, when the selected line is not a date (Max, 2026-08-25: "if the row is not a
		// date, the whole strip is not shown at all"). Greying it would say "there is something here
		// for you, but not now", which for a field that can never be a period is not true.
		m_periodPane = new ibPanel(this, wxID_ANY);
		{
			wxBoxSizer* strip = new wxBoxSizer(wxHORIZONTAL);
			m_byPeriods = new ibCheckBox(m_periodPane, wxID_ANY, _("By periods"));
			strip->Add(m_byPeriods, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));

			// THE UNITS ARE THE ENGINE'S OWN LIST — `ibPeriodUnits()` (core/query/queryPeriodUnits.h), the same
			// vocabulary the lowering reads and the query constructor offers. A list typed out here
			// would be a second copy of the words, and it would be right until one of them changed.
			m_periodUnit = new ibChoice(m_periodPane, wxID_ANY);
			for (const std::pair<ibTotalsPeriod, wxString>& unit : ibPeriodUnits())
				m_periodUnit->Append(unit.second);
			strip->Add(m_periodUnit, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(10));

			// THE BOUNDS ARE OPTIONAL and are typed as they are meant: `&From` — a parameter — or a
			// literal. Left empty they mean "from the data", which is what the renderer writes back.
			//
			// 🛑 wxTE_PROCESS_ENTER IS NOT DECORATION — it is what makes Enter reach this control at
			// all, and wx checks it: binding wxEVT_TEXT_ENTER to a field without the style trips an
			// assert inside wxTextCtrlBase::OnDynamicBind, which in a Debug build is an int 3 in the
			// dialog's CONSTRUCTOR. Dropped on the way over from the query constructor's strip (which
			// has it), the whole "Add grouping" command died with the window (dump 2026-08-25 22:18).
			const auto addBound = [&](const wxString& label, ibTextCtrl*& field) {
				strip->Add(new ibStaticText(m_periodPane, wxID_ANY, label), 0,
					wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
				field = new ibTextCtrl(m_periodPane, wxID_ANY, wxEmptyString,
					wxDefaultPosition, FromDIP(wxSize(90, -1)), wxTE_PROCESS_ENTER);
				field->SetToolTip(_("A parameter (&From) or a literal date. Empty = from the data.\n"
				                    "A bound does not filter rows - it says which periods to show."));
				strip->Add(field, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(10));
			};
			addBound(_("From:"), m_periodFrom);
			addBound(_("To:"), m_periodTo);

			m_periodPane->SetSizer(strip);
		}
		sizer->Add(m_periodPane, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(4));
		m_periodPane->Hide();

		m_byPeriods->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { ApplyPeriods(); });
		m_periodUnit->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { ApplyPeriods(); });
		// ⚠ COMMITTED ON LEAVING THE FIELD, not on every keystroke: a bound is half-typed most of the
		// time it is being typed. (`ChangeValue` in FillPeriods raises no event, so filling the strip
		// never reads back as an edit — the fault that made the constructor's strip fight the user.)
		for (ibTextCtrl* bound : { m_periodFrom, m_periodTo }) {
			bound->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { ApplyPeriods(); e.Skip(); });
			bound->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { ApplyPeriods(); });
		}
		m_view->Bind(ibEVT_DATAVIEW_SELECTION_CHANGED, [this](ibDataViewEvent&) { FillPeriods(); });

		// WHAT AN EMPTY LIST MEANS, said where the list is empty. Not a warning — it is one of the
		// two things this form makes, and a person should not have to know it in advance.
		m_hint = new ibStaticText(this, wxID_ANY, wxEmptyString);
		sizer->Add(m_hint, 0, wxEXPAND | wxALL, FromDIP(6));

		sizer->Add(CreateButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, FromDIP(6));
		SetSizerAndFit(sizer);

		Bind(wxEVT_TOOL, [this](wxCommandEvent&) { AddField(); }, wxID_ADD);
		Bind(wxEVT_TOOL, [this](wxCommandEvent&) { RemoveField(); }, wxID_DELETE);
		Bind(wxEVT_TOOL, [this](wxCommandEvent&) { MoveField(-1); }, wxID_UP);
		Bind(wxEVT_TOOL, [this](wxCommandEvent&) { MoveField(+1); }, wxID_DOWN);
		Refresh();
	}

	// WHAT WAS MADE — a grouping when fields were chosen, the detail records when none were. The
	// KIND is decided here, once, so nothing downstream has to read it off the emptiness.
	ibLevelDescription Node() const
	{
		ibLevelDescription node = m_node;
		node.m_kind = node.m_settings.m_group.m_lines.empty()
			? ibCompositionLevelKind::Details : ibCompositionLevelKind::Grouping;
		return node;
	}

private:
	void AddField()
	{
		ibValueCompositionField* field = m_panel != nullptr ? m_panel->ChooseStructureField(this) : nullptr;
		if (field == nullptr)
			return;   // closed without picking
		m_node.m_settings.m_group.m_lines.push_back({ field->GetPath(), ibQueryDimUnfold::Elements });
		Refresh();
	}

	void RemoveField()
	{
		const int at = m_model->RowAt(m_view->GetSelection());
		if (at == wxNOT_FOUND || (size_t)at >= m_node.m_settings.m_group.m_lines.size())
			return;
		m_node.m_settings.m_group.m_lines.erase(m_node.m_settings.m_group.m_lines.begin() + at);
		Refresh();
	}

	// The order of the fields is the order they are PRINTED in, side by side on the heading — so it
	// is worth moving, and moving it is a swap.
	void MoveField(int delta)
	{
		const int at = m_model->RowAt(m_view->GetSelection());
		const int to = at + delta;
		if (at == wxNOT_FOUND || to < 0 || (size_t)at >= m_node.m_settings.m_group.m_lines.size() || (size_t)to >= m_node.m_settings.m_group.m_lines.size())
			return;
		std::swap(m_node.m_settings.m_group.m_lines[at], m_node.m_settings.m_group.m_lines[to]);
		Refresh();
		const ibDataViewItem row = m_model->ItemForRow((size_t)to);
		if (row.IsOk())
			m_view->Select(row);
	}

	void Refresh()
	{
		m_model->Rebuild();
		m_hint->SetLabel(m_node.m_settings.m_group.m_lines.empty()
			// ⚠ ASCII ONLY IN A UI LITERAL — this file has no BOM, so MSVC reads it as ANSI and an em
			// dash comes out as three bytes of mojibake on screen (seen live 2026-08-21). The rule is
			// stated at the top of the toolbars above; this line is what happens when it is forgotten.
			? _("No fields: this node prints the DETAIL RECORDS - the rows under the grouping above it.")
			: _("The fields of one grouping are printed side by side, on one heading."));
		FillPeriods();
		Layout();
	}

	// THE STRIP, FILLED FROM THE SELECTED LINE — or hidden, when that line is not a date and never
	// could be a period. Shown/hidden rather than enabled/disabled: see where it is built.
	void FillPeriods()
	{
		const int at = m_model != nullptr ? m_model->RowAt(m_view->GetSelection()) : wxNOT_FOUND;
		std::vector<ibGroupLineDescription>& lines = m_node.m_settings.m_group.m_lines;
		const bool onLine = at != wxNOT_FOUND && (size_t)at < lines.size();
		const bool applies = onLine && m_panel != nullptr
			&& m_panel->StructureFieldIsDated(lines[(size_t)at].m_path);

		if (m_periodPane->IsShown() != applies) {
			m_periodPane->Show(applies);
			// ⚠ LAYOUT MOVES WINDOWS, IT DOES NOT PAINT. Without the repaint the pixels the strip
			// appears over keep whatever was drawn there — which came out as the labels of this strip
			// reading the text of the control that used to sit at those coordinates (seen live in the
			// query constructor, 2026-08-25).
			Layout();
			// ⚠ QUALIFIED. This class has a `Refresh()` of its own — rebuilding the field list — so
			// the unqualified name is THAT one, and asking it to repaint would rebuild, refill and
			// land back here: a loop, not a redraw. (The hidden-name trap: a member of this name
			// hides every wxWindow overload.)
			ibDialog::Refresh(true);
			ibDialog::Update();
		}
		if (!applies)
			return;

		const ibGroupPeriodsDescription& periods = lines[(size_t)at].m_periods;
		m_byPeriods->SetValue(periods.IsOk());
		const int unitAt = periods.IsOk() ? m_periodUnit->FindString(periods.m_unit) : wxNOT_FOUND;
		m_periodUnit->SetSelection(unitAt != wxNOT_FOUND ? unitAt : 0);
		// ChangeValue, not SetValue: filling the strip is not an edit of it.
		m_periodFrom->ChangeValue(periods.m_from);
		m_periodTo->ChangeValue(periods.m_to);

		m_periodUnit->Enable(periods.IsOk());
		m_periodFrom->Enable(periods.IsOk());
		m_periodTo->Enable(periods.IsOk());
	}

	// …AND BACK ONTO THE LINE. Unchecking clears all three: "not by periods" is the absence of the
	// answer, not a unit remembered in case it comes back.
	void ApplyPeriods()
	{
		const int at = m_model != nullptr ? m_model->RowAt(m_view->GetSelection()) : wxNOT_FOUND;
		std::vector<ibGroupLineDescription>& lines = m_node.m_settings.m_group.m_lines;
		if (at == wxNOT_FOUND || (size_t)at >= lines.size() || !m_periodPane->IsShown())
			return;

		ibGroupPeriodsDescription& periods = lines[(size_t)at].m_periods;
		if (!m_byPeriods->GetValue()) {
			periods.Clear();
		}
		else {
			const int unitAt = m_periodUnit->GetSelection();
			periods.m_unit = unitAt != wxNOT_FOUND
				? ibString(m_periodUnit->GetString(unitAt)) : ibPeriodUnits().front().second;
			periods.m_from = m_periodFrom->GetValue().Trim(true).Trim(false);
			periods.m_to   = m_periodTo->GetValue().Trim(true).Trim(false);
		}
		m_periodUnit->Enable(periods.IsOk());
		m_periodFrom->Enable(periods.IsOk());
		m_periodTo->Enable(periods.IsOk());
	}

	ibComposerSettingsPanel*  m_panel = nullptr;
	ibLevelDescription m_node;
	wxObjectDataPtr<ibGroupingFieldsModel> m_model;
	ibDataViewCtrl*           m_view  = nullptr;
	ibStaticText*             m_hint  = nullptr;
	// The BY PERIODS strip — one panel, so it is shown and hidden as one thing.
	ibPanel*                  m_periodPane = nullptr;
	ibCheckBox*               m_byPeriods  = nullptr;
	ibChoice*                 m_periodUnit = nullptr;
	ibTextCtrl*               m_periodFrom = nullptr;
	ibTextCtrl*               m_periodTo   = nullptr;
};

// ⭐ THE SETTINGS ARE A PANEL, AND THE DIALOG IS ONE OF ITS HOSTS. A composer declared in the
// metadata is edited on a TAB of its own (the studio opens it like a form or a template — see
// docViewComposer), while a composition held by a form is edited modally from the gridbox. The
// same shape the list settings already took: content in a panel, the modal window a thin wrapper
// around it, so the two hosts cannot drift about what a setting is.
// THE STUDIO'S — it edits the description's own variants, starting on the zeroth.
ibComposerSettingsPanel::ibComposerSettingsPanel(wxWindow* parent, ibCompositionDescription& edited,
	const ibMetaData* metaData)
	: ibPanel(parent, wxID_ANY),
	  m_metaData(metaData), m_readerRoad(false),
	  m_settings(&edited.m_variants.front().m_settings),
	  m_edited(edited),
	  m_fieldSource(new ibSettingsFieldTree())
{
	BuildPanel();
}

// 🛑⭐⭐ THE STUDIO'S, HOLDING WHAT IT EDITS. Same window as above; what differs is the GRIP: a window
// stays open far longer than the call that opened it, and what it was handed may go first (see the
// header's m_heldComposition — on the desktop, the 2026-09-02 crash under an MCP write).
ibComposerSettingsPanel::ibComposerSettingsPanel(wxWindow* parent, const ibCompositionDescription& composition,
	const ibMetaData* metaData)
	: ibPanel(parent, wxID_ANY),
	  m_metaData(metaData), m_readerRoad(false),
	  m_heldComposition(composition),
	  m_settings(&m_heldComposition.m_variants.front().m_settings),
	  m_edited(m_heldComposition),
	  m_fieldSource(new ibSettingsFieldTree())
{
	BuildPanel();
}

// THE READER'S — it edits the setting it was handed, and knows nothing of variants.
ibComposerSettingsPanel::ibComposerSettingsPanel(wxWindow* parent, ibCompositionDescription& edited,
	const ibMetaData* metaData, ibSettingsDescription& settings)
	: ibPanel(parent, wxID_ANY),
	  m_metaData(metaData), m_readerRoad(true),
	  m_settings(&settings),
	  m_edited(edited),
	  m_fieldSource(new ibSettingsFieldTree())
{
	BuildPanel();
}

void ibComposerSettingsPanel::BuildPanel()
{
	wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);
	// ⭐ THE WINDOW OPENS ON WHAT THE TEXT SAYS TODAY. Every field list here — the trees below, the
	// picker, the resources page — is the parse of the query text as it stands, so the state is the
	// same however the window was reached and costs one parse to get.
	//
	// (THERE IS NOTHING TO "APPLY" ANY MORE. This used to call ApplySource on a live composition to
	//  make it rebuild a column schema it kept; the fields are now read straight from the text, so
	//  the schema and the moment it was built stopped being things this window has to think about.)
	//
	// Only the READ happens here: the trees do not exist yet, and filling them is what
	// PopulateFieldTrees does once they do.
	RefreshQueryFields();

	// (THE NAMES A PARAMETER EXPRESSION MAY CALL are the server's to make exist: its check compiles the module manager
	//  before it parents the expression to it — ibCheckExpression. The desktop compiled it here, as the window opened.)

	// (NOTHING IS COPIED HERE ANY MORE. The description this window edits was handed to it BY
	//  REFERENCE and is edited in place — the shape the studio's other editors have, where the grid
	//  editor is given the metaobject and writes its description directly. A host that wants a
	//  transaction holds the copy itself and hands a reference to it, which is where Cancel belongs:
	//  it is the one who knows whether there is a Cancel at all.)


	// THE ORDER IS THE ORDER OF THE DECISIONS (Max, 2026-08-18): first WHAT IS READ — for a
	// composition that is the query, and it has no other source — then what is FOLDED, and last
	// how it is LAID OUT.
	//
	// 🛑 THE FIRST THREE PAGES ARE THE AUTHOR'S, THE LAST IS EVERYBODY'S (Max, 2026-08-19: "the
	// parameters and resources tabs are not available to the user — the user sees only the last
	// tab, the settings").
	//
	// What is READ (the query), what is FOLDED (the resources) and what the query ASKS FOR (the
	// parameters) are decisions taken when the report is written: they define what the report IS.
	// The person running it configures its OUTPUT — which groupings, which filter, which order —
	// and nothing they could do to the other three would survive as their setting.
	//
	// THE BUFFER AND THE FIELDS FIRST — every pane below is built over them. The settings arrived
	// with the copy above; there is nothing to load out of the composer, because the description is
	// where they live and the composer is only ever told.
	BindFieldSource();
	// ⭐⭐ AND THERE IS ALWAYS ONE OUTPUT — the engine's own rule (`ibDataComposer::Outputs`: "a
	// composition that has been told nothing still produces its rows"), stated here because the
	// DESCRIPTION does not carry that one until something is written into it.
	//
	// 🛑 WITHOUT IT EVERY STRUCTURE COMMAND REFUSED. "Add grouping" asks AxisForCommand, which answers
	// null on an empty structure, and the window said "this composition has no output to add a
	// grouping to" — with a variant named and selected right beside the message. A composer opened
	// fresh could never be given its FIRST grouping, on either road (Max, 2026-08-24).
	if (Structure().empty())
		AddOutput();

	ibNotebook* notebook = new ibNotebook(this, wxID_ANY);
	ibStyleSettingsTabs(notebook);
	if (appData->StudioMode()) {
		notebook->AddPage(BuildQueryPage(notebook), _("Query"), true, ibSettingsTabArt(ibSettingsTab::Query));
		// WHAT EACH FIELD THE QUERY READS IS — right after the query and before anything folds or lays
		// them out, because the resources and the output both take their fields from here.
		notebook->AddPage(BuildFieldPage(notebook), _("Fields"), false, ibSettingsTabArt(ibSettingsTab::Fields));
		notebook->AddPage(BuildResourcePage(notebook), _("Resources"), false, ibSettingsTabArt(ibSettingsTab::Resources));
		// PARAMETERS between what is READ and what is FOLDED: they are part of the reading — the query
		// asks for them — but they are filled in, not written, so they get a page of their own.
		notebook->AddPage(BuildParameterPage(notebook), _("Parameters"), false, ibSettingsTabArt(ibSettingsTab::Parameters));
	}
	notebook->AddPage(BuildOutputPage(notebook), _("Output"), notebook->GetPageCount() == 0,
		ibSettingsTabArt(ibSettingsTab::Output));

	mainSizer->Add(notebook, 1, wxALL | wxEXPAND, FromDIP(6));

	// LEAVING THE QUERY PAGE APPLIES IT. The query IS the composition's source: everything on every
	// other page - the fields to group by, the resources, the parameters - is read out of it. While
	// the text lived in the editor until somebody pressed "Apply", walking to the Output page showed
	// a composition with no fields, and closing the window dropped the query altogether - the report
	// then saved with an EMPTY source and the runtime opened on nothing (Max, 2026-08-19: "the data
	// is not saved").
	//
	// One rule now: what is on screen IS the composition — and since the text lands as it is typed,
	// leaving the page only has to make sure the SOURCE has been re-read for it.
	notebook->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, [this](wxBookCtrlEvent& e) {
		ApplyPendingQueryText();
		e.Skip();
	});

	// (Filter and Sort used to be buttons along the bottom of the window. They are SECTIONS under
	// the output tree now — they are about the result the tree describes, so that is where they
	// belong, and a button at the far end of the dialog said they were something else.)
	//
	// OK / Cancel belong to the HOST, not here: a modal window has them, a studio tab has Save
	// and Close instead. What they DO is Commit() / RestoreOnOpenState() below — one pair of rules
	// for both hosts.
	SetSizer(mainSizer);

	Bind(wxEVT_BUTTON, &ibComposerSettingsPanel::OnBuildQuery, this, ID_QUERY_BUILD);
	// THE QUERY IS RE-READ WHEN THE TYPING STOPS — see OnIdleApplyQuery.
	Bind(wxEVT_IDLE, &ibComposerSettingsPanel::OnIdleApplyQuery, this);
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnAddResource, this, ID_RESOURCE_ADD);
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnRemoveResource, this, ID_RESOURCE_REMOVE);
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnResourceExpression, this, ID_RESOURCE_EXPR);

	// THE STRUCTURE VERBS. Raised from its toolbar; each is a no-op when the cursor is on the
	// Report node, because a level command has nothing to act on there.
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnStructureAdd, this, ID_LEVEL_ADD);
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnStructureAddTable, this, ID_TABLE_ADD);
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnStructureRemove, this, ID_LEVEL_REMOVE);
	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { MoveStructureLevel(-1); }, ID_LEVEL_UP);
	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { MoveStructureLevel(+1); }, ID_LEVEL_DOWN);

	// THE VARIANT VERBS — add / copy / delete a snapshot of the settings.
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnVariantAdd, this, ID_VARIANT_ADD);
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnVariantCopy, this, ID_VARIANT_COPY);
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnVariantRemove, this, ID_VARIANT_REMOVE);

	// THE PARAMETER VERBS — a hand-made parameter is added and removed here; an auto one is not.
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnParameterAdd, this, ID_PARAM_ADD);
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnParameterRemove, this, ID_PARAM_REMOVE);

	// ⭐ EVERYTHING MOVES BY MOUSE (Max: "make it so a report can be made with the mouse"). A drag
	// from the field tree and a press of the ">" button are the SAME VERB reached two ways, which
	// is why every drop target below raises the handler the button raises — the drag carries no
	// payload of its own, because the thing being moved is what the tree has selected.
	//
	// ⚠ The begin-drag event is deliberately NOT Allow()ed: allowing it starts wxTreeCtrl's own
	// native drag beside ours, and MSW then refuses the second BeginDrag with an assert. Same shape
	// the query constructor uses.
	// ⚠ GUARDED, because a page that is not built leaves its controls null — the Query page is
	// Studio-only, and a rearrangement of the pages once left this binding pointing at a tree
	// nobody had created any more. It crashed in the constructor, before the window ever appeared
	// (designer_25192, 2026-08-18), and the stack said `Bind` rather than anything about layout.
	if (m_resourceFieldTree != nullptr) {
		m_resourceFieldTree->Bind(wxEVT_TREE_BEGIN_DRAG, [this](wxTreeEvent& e) {
			m_resourceFieldTree->SelectItem(e.GetItem());
			wxTextDataObject payload(wxT("field"));
			wxDropSource drag(payload, m_resourceFieldTree);
			drag.DoDragDrop(wxDrag_CopyOnly);
		});
		// THE AGGREGATE LIST FOLLOWS THE FIELD, and a double-click adds the resource. Without
		// these two the chooser stayed empty forever and ">" answered nothing: its handler asks
		// the chooser for a selection, and an unfilled chooser has none.
		m_resourceFieldTree->Bind(wxEVT_TREE_ITEM_ACTIVATED, &ibComposerSettingsPanel::OnResourceFieldActivated, this);
	}
	if (m_resourceView != nullptr)
		m_resourceView->SetDropTarget(new ibCallbackDropTarget([this] { wxCommandEvent e; OnAddResource(e); }));
	if (m_resourceView != nullptr)
		m_resourceView->Bind(ibEVT_DATAVIEW_ITEM_CONTEXT_MENU, &ibComposerSettingsPanel::OnResourceContextMenu, this);

	// VIEW ONLY, the cell half — every grid this window owns, in ONE place. Bound after all of them
	// exist so none is missed, and listed here rather than beside each creation for the same reason:
	// a fifth grid is added to this line, not remembered about.
	for (ibDataViewCtrl* view : { m_variantView, m_structureView, m_fieldView, m_resourceView, m_parameterView,
	                              m_selectedPage.m_view }) {
		if (view != nullptr)
			view->Bind(ibEVT_DATAVIEW_ITEM_START_EDITING, &ibComposerSettingsPanel::OnStartEditing, this);
	}

	PopulateFieldTrees();
	ReloadResources();
	ReloadStructure();
	ReloadVariants();
	ReloadParameters();   // the page is built before the first Apply — start it on what the text already asks for
	UpdateSettingsHeader();

	// ⭐ AND THE QUERY SAYS AT ONCE WHETHER IT STILL COMPILES. The parse happened in this
	// constructor; showing its verdict only after the first EDIT meant a composition whose stored
	// text had gone stale — a renamed field, a table dropped — opened looking healthy and admitted
	// nothing until somebody typed. The window knew from the start; now it says so from the start.
	ShowQueryFault();
}

// ⭐⭐ VIEW ONLY — every verb closed, everything still READABLE (Max, 2026-08-20: "in view mode you
// can only look: no copying, no adding, nothing").
//
// Three roads reach a verb in this window and all three are shut here, because leaving one open is
// the whole failure: the TOOLBARS (disabled — they also stop looking clickable, which is the honest
// signal), the CONTEXT MENUS (they ask m_readOnly and simply do not appear — a disabled menu item
// still invites the click), and the CELLS (the edit is vetoed as it starts, the same door the table
// control uses). The query text goes read-only rather than disabled, so it can still be read and
// copied out.
//
// ⭐ And the two SHARED editors are forwarded to, not re-implemented: filter and sort are the pieces
// this world holds in common with the list's, so the list gets the identical answer from the
// identical code — which is why they live one folder up.
void ibComposerSettingsPanel::SetReadOnly(bool readOnly)
{
	m_readOnly = readOnly;

	ibAuiToolBar* const bars[] = { m_variantBar, m_structureBar, m_resourceBar, m_parameterBar, m_selectedPage.m_bar };
	for (ibAuiToolBar* bar : bars) {
		if (bar != nullptr)
			bar->Enable(!readOnly);
	}

	if (m_queryText != nullptr)
		m_queryText->SetReadOnly(readOnly);
	// The Query page's two buttons, by id rather than by a member each: they are already NAMED — the
	// ids are what their handlers are bound to — so holding a second name for the same button would
	// be one more thing to keep in step.
	if (wxWindow* build = FindWindow(ID_QUERY_BUILD))
		build->Enable(!readOnly);

	if (m_filterEditor != nullptr)
		m_filterEditor->SetReadOnly(readOnly);
	if (m_sortEditor != nullptr)
		m_sortEditor->SetReadOnly(readOnly);
	if (m_outputParametersEditor != nullptr)
		m_outputParametersEditor->SetReadOnly(readOnly);
	if (m_conditionalAppearanceEditor != nullptr)
		m_conditionalAppearanceEditor->SetReadOnly(readOnly);

	// …AND THE ACTIVATABLE CELL, which no veto reaches — the model is the one gate the fork asks on
	// both the click and the Space road. See ibParameterModel::IsEnabledByRow.
	if (m_parameterModel != nullptr)
		m_parameterModel->SetReadOnly(readOnly);
	if (m_fieldModel != nullptr)
		m_fieldModel->SetReadOnly(readOnly);
	if (m_structureModel != nullptr)
		m_structureModel->SetReadOnly(readOnly);
	if (m_selectedPage.m_model != nullptr)
		m_selectedPage.m_model->SetReadOnly(readOnly);
	if (m_groupingModel != nullptr)
		m_groupingModel->SetReadOnly(readOnly);
}

// The cell half of the rule above — one handler for every grid, so a grid added later is covered by
// binding it rather than by remembering a rule.
void ibComposerSettingsPanel::OnStartEditing(ibDataViewEvent& event)
{
	if (m_readOnly)
		event.Veto();
	else
		event.Skip();
}

// ⭐ THE BUFFER WAS EDITED — one sentence said in one place. It carries BOTH consequences and they
// are different: the change is announced NOW (the value changed, so it changed — no OK required),
// and the fact is remembered so that accepting the window knows there is a buffer worth landing.
// Keeping them together is what stops the two from drifting apart.
void ibComposerSettingsPanel::MarkSettingsTouched()
{
	m_settingsDirty = true;
	MarkModified();
}

// --- what a HOST answers ------------------------------------------------------------------------
//
// The metadata mode's answers, and they are the ones this panel had inline everywhere before the
// document mode existed. Overridden whole by ibComposerEditor, which has a document to ask instead.

const ibMetaData* ibComposerSettingsPanel::GetEditedMetaData() const
{
	return m_metaData;
}

void ibComposerSettingsPanel::MarkModified()
{
	// ⭐ NOTHING, ON THIS ROAD, AND THAT IS THE POINT OF THE HOOK. The metadata mode edits a
	// description somebody else owns — the modal host's own copy, which OK writes and Cancel drops —
	// so there is nobody here to tell. The DOCUMENT mode has a dirty bit and a Save behind it, and
	// overrides this to set it (Max, 2026-08-24: "you set modified straight on the doc, and give
	// whoever has none a way to override it").
	//
	// 🛑 IT USED TO POKE THE LIVE COMPOSITION'S OnChildChanged and hope the attach chain carried it
	// somewhere. That is the mechanism it replaces, not a second one beside it.
}

// ⭐ WHAT "ACCEPT" MEANS, wherever the panel is hosted. Everything on screen is edited in a
// TRANSACTIONAL BUFFER, so committing is what puts it onto the composition — and a half-written
// condition is objected to here, with nothing written.
//
// Returns false when the host must stay open on what was objected to.
bool ibComposerSettingsPanel::Commit()
{
	// 🛑 VIEW ONLY WRITES NOTHING — and answers YES, because there is nothing to object to. Closing
	// a tab is accepting it (ibComposerEditView::OnClose), so without this a composer opened purely
	// to LOOK at would write itself back on the way out and raise the change signal doing it: the
	// application would come out modified from a session that changed none of it.
	if (m_readOnly)
		return true;

	// THE TEXT FIRST: the filter and sort about to be committed are expressed over the query's
	// fields, so the query has to be the current one before they land.
	ApplyPendingQueryText();

	// Gated on the same fact as the capture below: with nothing edited in the buffer there is
	// nothing to land, and writing it back anyway is how an untouched tab looked like a changed one.
	if (m_settingsDirty && !CommitSettings())
		return false;

	// ⭐ AN EXPRESSION CAN BE TYPED STRAIGHT INTO THE CELL, without ever opening the editor — so the
	// settings are checked on the way out (Max, 2026-08-19). It ASKS rather than refuses: a
	// half-written expression is a legitimate state to leave behind (the query may not be finished
	// either), and losing the rest of the settings over it would be worse.
	const wxString complaints = CheckAllExpressions();
	if (!complaints.IsEmpty()) {
		const int answer = ibMessageBox(
			_("Some parameter expressions do not compile:") + wxT("\n\n") + complaints + wxT("\n")
				+ _("Close anyway?"),
			_("Data composer settings"), wxYES_NO | wxICON_WARNING, this);
		if (answer != wxYES)
			return false;   // stay open, on the settings that are still being written
	}

	// 🛑 ONLY IF THE BUFFER WAS ACTUALLY EDITED. Closing a studio tab IS accepting it, so this runs
	// every time a composer is merely LOOKED at — and announcing unconditionally meant an untouched
	// tab came back as "the application changed", asterisk and all (found by the final audit,
	// 2026-08-20).
	//
	// (What used to happen here — capturing the composition into its active variant — is done inside
	//  CommitSettings now, over the COPY: the variant a person edits is a variant of the copy, and
	//  asking the live composition to capture itself would have captured what it held before OK.)
	m_settingsDirty = false;
	// The signal was already raised where the edit happened (see the editors' SetOnChanged), so it is
	// deliberately NOT raised again here.

	return true;
}

// ⭐ AND WHAT "CANCEL" MEANS. Switching variants inside this panel WRITES — the composer holds one
// set of settings at a time, so activating another one is not a preview. The whole set is
// snapshotted when the panel opens, and this puts it back.
// ⭐⭐ THE WINDOW EDITS A COPY, AND ON SUCCESS THE COPY REPLACES THE ORIGINAL (Max, 2026-08-23).
// That is the whole of accept and cancel: OK assigns the edited description over the composition's
// own and lets it fill its live objects from it; Cancel simply drops the copy. There is nothing to
// restore, because nothing was changed until the assignment — which is why this is a transaction
// and the old snapshot-and-put-back was only an imitation of one.
// (CommitDescription REMOVED — CommitSettings does exactly this on the studio's road, and a second
//  method saying the same thing is a second place to keep in step.)

// (RestoreOpenState DELETED — CANCEL is the copy being dropped, and that is all of it. What this
//  window edits is a description somebody else holds, and whoever holds it decided what Cancel
//  means: the modal host keeps a COPY and lets it die with the window, the studio's tab hands
//  over the metaobject's own and has no Cancel at all. So the body was empty, and an empty method
//  wired to a button is a promise that something happens there.)

// ---------------------------------------------------------------------------
//  ibDialogComposerSettings — the MODAL host: the panel plus OK / Cancel.
// ---------------------------------------------------------------------------


// ------------------------------------------------------------------------------------------------
// THE COMPOSER EDITOR — the document mode. Everything it adds is the pair of answers below; the
// content, the tabs and the commit are the panel's, unchanged.
// ------------------------------------------------------------------------------------------------

// ⭐ THE CAST IS THE EDITOR'S, exactly as ibGridEditor does it: the document is what this editor was
// given, and `ConvertMetaObjectToType` is how a document is asked what it was opened ON. Nothing is
// handed down from the view but the document itself (Max, 2026-08-24).
//
// Free functions rather than methods because the BASE CONSTRUCTOR needs both answers, and a virtual
// call during base construction dispatches to the base.
static ibValueMetaObjectTemplate* ComposerOf(ibMetaDocument* document)
{
	return document != nullptr ? document->ConvertMetaObjectToType<ibValueMetaObjectTemplate>() : nullptr;
}

static const ibMetaData* MetaDataOf(ibMetaDocument* document)
{
	const ibValueMetaObjectTemplate* metaComposer = ComposerOf(document);
	return metaComposer != nullptr ? metaComposer->GetMetaData() : nullptr;
}

// …AND THE COMPOSITION IS REACHED THE SAME WAY — the composer's description, held by the panel for as
// long as the tab lives.
//
// ⚠ THE STAND-IN. A composer tab with no composer metaobject cannot happen through the document
// manager — the tab is made for a template of the composer kind alone — but the panel has to bind to
// something, so it binds to an empty description here. Nothing written into it is ever saved, which is
// the truth about a tab that is editing nothing.
static ibCompositionDescription CompositionOf(ibMetaDocument* document)
{
	const ibValueMetaObjectTemplate* metaComposer = ComposerOf(document);

	return metaComposer != nullptr ? metaComposer->GetCompositionDesc() : ibCompositionDescription();
}

// THE DOCUMENT IS THE ONLY INPUT. Both of the other two — which description is edited, and which
// application it means — are reached from it here, so the view above hands over nothing else and
// stores nothing itself.
ibComposerEditor::ibComposerEditor(wxWindow* parent, ibMetaDocument* document)
	: ibComposerSettingsPanel(parent, CompositionOf(document), MetaDataOf(document)),
	  m_document(document)
{
}

const ibMetaData* ibComposerEditor::GetEditedMetaData() const
{
	// An absent application is a legitimate answer, not a broken one — see the base's constructor:
	// with nothing to ask, the primitive types are what a field can be. What it must never do is
	// reach for the ACTIVE application, which in the studio is somebody else's.
	return MetaDataOf(m_document);
}

void ibComposerEditor::MarkModified()
{
	// STRAIGHT ONTO THE DOCUMENT. It is the thing with a dirty bit, and the tab's Save reads it —
	// there is no chain to walk and nothing above it to hope for.
	if (m_document != nullptr)
		m_document->Modify(true);
}


// THE AUTHOR'S ROAD, OVER A DESCRIPTION — edited in place. The caller decides whose description it
// is (its own value, or a clone of it that Cancel simply drops), so nothing live is reached here.
// THE READER'S ROAD — see the header. A copy of the setting in force, the window over it, and the
// copy set back on OK. The description it stands over is the model's own, so the field lists offer
// what this report actually reads.
// THE DOOR — a model goes in, its composer answers. See the header for why it is a REPORT's model.
bool ibDialogComposerSettings::ShowVariantPicker(wxWindow* WXUNUSED(parent), ibValueSpreadsheetModel* WXUNUSED(model))
{
	// THE MODEL IS THE SERVER'S, and so is this door: the gridbox's Variants puts the menu up (a Menu request) and sets
	// what was picked. The client's window is never asked it.
	return false;
}

// ⭐⭐ THE VARIANT PICKER — the menu, and picking IS setting a setting. The variants are the composer's, which is the
// server's (see ShowVariantPicker).
bool ibDialogComposerSettings::PickVariant(wxWindow* WXUNUSED(parent), ibDataComposer& WXUNUSED(composer))
{
	return false;
}

// ⭐⭐ SAVE — the question is WHERE TO PUT what is in force. The shelf itself, plus a place that is
// not on it yet: saving over an entry is an ordinary act once you have saved before, so it is one
// gesture rather than a name typed again exactly as before.
bool ibDialogComposerSettings::ShowSavedSettings(wxWindow* parent, ibDataComposer& composer,
                                                 ibSettingsCategory category, const ibGuid& objectKey,
                                                 const ibMetaData* metaData)
{
	// ⭐ THE SAME SHELF, opened for the other act. It used to be a MENU here and a window there —
	// two surfaces over one set of entries, and the menu had no room for the mark a person wants to
	// set while they are saving (Max, 2026-08-26: *"beside it there is a button, set as the main
	// one"*). One window, and the mode decides which button is the main one.
	return ibDialogSavedSettings::Show(parent, composer, ibDialogSavedSettings::Mode::Save,
		category, objectKey, metaData);
}

// ⭐⭐ THE OTHER BUTTON — WHICH ONE TO PUT ON. A WINDOW rather than a menu, because this is where
// the shelf is kept as well as read: the entries with the default one in BOLD, and the verbs that
// act on whichever is selected (restore, mark as the one to restore on open, rename, delete).
// Picking an entry IS SetUserSettingsDesc — the same act as picking a variant.
bool ibDialogComposerSettings::ShowRestoreSettings(wxWindow* parent, ibDataComposer& composer,
                                                   ibSettingsCategory category, const ibGuid& objectKey,
                                                   const ibMetaData* metaData)
{
	return ibDialogSavedSettings::Show(parent, composer, ibDialogSavedSettings::Mode::Restore,
		category, objectKey, metaData);
}

// WHAT THE QUESTION SHOWS — the setting, the composition it arranges, as the server wrote it, and which of the fields' types are
// references, and to what (the [+] a field gets): the fields themselves the panel reads as the desktop's does, by its query
// (ibQueryFieldsOfText answers with the question's Fields).
static void ReadQuestion(const ibProtocolNode& request, ibSettingsDescription& settings, ibCompositionDescription& composition)
{
	ibDataNode written;
	ibReadProtocolNode(request.FindChild(ibProtocol::ibRequest::ibListSettings::Settings), written);
	settings = ibSettingsDescription();
	ibSettingsDescriptionMemory::ReadNode(written, settings);

	written = ibDataNode();
	ibReadProtocolNode(request.FindChild(ibProtocol::ibRequest::ibComposerSettings::Composition), written);
	composition = ibCompositionDescription();
	ibCompositionDescriptionMemory::ReadNode(written, composition);

	ibValueReferenceDataObject::ReadReferences(request.FindChild(ibProtocol::ibRequest::ibListSettings::References));
}

bool ibDialogComposerSettings::ShowUserSettings(wxWindow* parent, const ibProtocolNode& request, ibProtocolNode& response)
{
	wxWindow* top = parent != nullptr ? parent
		: ((wxTheApp != nullptr) ? wxTheApp->GetTopWindow() : nullptr);
	const ibMetaData* metaData = nullptr;   // the server's — the fields come described

	// THE COPY — what Cancel drops, and what OK becomes: the setting in force, the one the server sent (the model's
	// GetCurrentSettingsDesc there, after the composition resolved itself).
	ibSettingsDescription edited;

	// 🛑 AND THE SCHEMA IS NOT HANDED OVER TO BE EDITED. It used to go in as a NON-CONST reference on
	// this road, and the panel edits a description in place — so a reader switching, renaming, adding
	// or deleting a VARIANT was rewriting the live composition, and Cancel undid none of it. The
	// list's window has been const-schema since the same day; this is the mirror of it
	// (audit, 2026-08-24).
	//
	// A copy, because the panel's ctor takes a mutable reference and its structure pane genuinely
	// edits one. The composition is never written on this road — what the reader changed leaves
	// through the two halves below.
	// (The variants in this copy are NOT what the window edits and are never read back from: on a
	//  reader's road the panel stands over `edited` and nothing else. The copy is here because the
	//  panel's other pages — the query text, the resources — take a description.)
	ibCompositionDescription shown;
	ReadQuestion(request, edited, shown);

	// A setting the server refused comes back with why — said before the window opens on it again.
	const wxString error = request.GetString(ibProtocol::ibRequest::ibListSettings::Error);
	if (!error.IsEmpty())
		ibMessageBox(error, _("Data composer settings"), wxOK | wxICON_WARNING, top);

	ibDialogComposerSettings dlg(top, shown, metaData, edited);
	if (dlg.ShowModal() != wxID_OK)
		return false;

	// ⭐⭐ WHAT THE WINDOW EDITED IS WHAT IS SAVED — `edited`, the very object the panel stood over.
	// A node's settings live in its OUTPUTS, the outputs are part of a setting, and the setting is
	// what goes back; nothing is forwarded separately and nothing is re-derived.
	//
	// 🛑 THIS LINE READ A SNAPSHOT TAKEN BEFORE THE DIALOG. The copy `edited` was assigned into the
	// shown description's zeroth variant on the way IN, and the way OUT read that variant back — so
	// every edit made in the window was thrown away and the pre-dialog state was saved over it.
	// Seen live as *"a filter or a sort set on a NODE is never kept"* and as the structure snapping
	// back to `<detail records>`: the nodes were not written wrong, the wrong object was written
	// (Max, 2026-08-24).
	// …IT IS THE ANSWER: the server makes it the composer's user section, and the report waits for Compose (its box
	// says it is outdated); one it refuses is asked again, with why.
	ibDataNode settings;
	ibSettingsDescriptionMemory::WriteNode(settings, edited);
	ibWriteProtocolNode(settings, response.Child(ibProtocol::ibRequest::ibListSettings::Settings));
	return true;
}

bool ibDialogComposerSettings::ShowComposerSettings(wxWindow* parent, ibCompositionDescription& desc,
	const ibMetaData* metaData)
{
	wxWindow* top = parent != nullptr ? parent
		: ((wxTheApp != nullptr) ? wxTheApp->GetTopWindow() : nullptr);

	// WHAT IT WAS — the other half of the comparison at the close.
	const ibCompositionDescription before = desc;

	ibDialogComposerSettings dlg(top, desc, metaData);
	if (dlg.ShowModal() != wxID_OK)
		return false;

	// Compared at the CLOSE, not per keystroke: every character typed into the query would otherwise
	// be a version of its own.
	return before != desc;
}

// THE SAME WINDOW OVER A BARE DESCRIPTION — edited IN PLACE, so this host keeps no copy of its own:
// whoever handed the description in decided whether it is a clone (and therefore what Cancel drops).
// ⭐⭐ ONE CONSTRUCTOR, OVER A SNAPSHOT — see the header. A description and the application its
// names mean, edited IN PLACE, so this host keeps no copy of its own: whoever handed the description
// in decided whether it is a clone, and that decides what Cancel drops.
ibDialogComposerSettings::ibDialogComposerSettings(wxWindow* parent, ibCompositionDescription& desc,
	const ibMetaData* metaData, ibSettingsDescription& settings)
	: ibDialog(parent, wxID_ANY, _("Data composer settings"), wxDefaultPosition, wxSize(900, 620),
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER), m_composition(desc), m_settings(&settings), m_metaData(metaData)
{
	BuildAround();
}

// …AND THE AUTHOR'S, over the description itself.
ibDialogComposerSettings::ibDialogComposerSettings(wxWindow* parent, ibCompositionDescription& desc,
	const ibMetaData* metaData)
	: ibDialog(parent, wxID_ANY, _("Data composer settings"), wxDefaultPosition, wxSize(900, 620),
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER), m_composition(desc), m_settings(nullptr), m_metaData(metaData)
{
	BuildAround();
}

// The frame around the panel — the two ctors differ in whose setting it edits, and in nothing else.
void ibDialogComposerSettings::BuildAround()
{
	wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);
	SetSizer(mainSizer);
	CreatePanel();

	wxBoxSizer* const buttons = new wxBoxSizer(wxHORIZONTAL);
	if (m_settings != nullptr) {
		buttons->Add(new ibButton(this, wxID_SAVEAS, _("Save to file...")), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
		buttons->Add(new ibButton(this, wxID_OPEN, _("Load from file...")), 0, wxALIGN_CENTER_VERTICAL);
		Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { SaveToFile(); }, wxID_SAVEAS);
		Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { LoadFromFile(); }, wxID_OPEN);
	}
	buttons->AddStretchSpacer();
	buttons->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxALIGN_CENTER_VERTICAL);
	mainSizer->Add(buttons, 0, wxALL | wxEXPAND, FromDIP(6));

	Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
		if (m_panel != nullptr && !m_panel->Commit())
			return;   // the panel objected and said so — stay on it
		EndModal(wxID_OK);
	}, wxID_OK);

	// (NO CANCEL HANDLER. Dropping the copy IS the cancel — see the note where RestoreOpenState was.)
}

void ibDialogComposerSettings::CreatePanel()
{
	ibComposerSettingsPanel* const panel = m_settings != nullptr
		? new ibComposerSettingsPanel(this, m_composition, m_metaData, *m_settings)
		: new ibComposerSettingsPanel(this, m_composition, m_metaData);
	if (m_panel == nullptr)
		GetSizer()->Add(panel, 1, wxALL | wxEXPAND, FromDIP(6));
	else {
		GetSizer()->Replace(m_panel, panel);
		m_panel->Destroy();
	}
	m_panel = panel;
	Layout();
}

void ibDialogComposerSettings::SaveToFile()
{
	if (!m_panel->Commit())
		return;   // the panel objected and said so
	ibDataNode settings;
	ibSettingsDescriptionMemory::WriteNode(settings, *m_settings);
	ibProtocolNode act;
	act.SetValue(ibProtocol::ibRequest::ibListSettings::Act, static_cast<long long>(ibProtocol::ibRequest::ibListSettings::ibAct::Save));
	ibWriteProtocolNode(settings, act.Child(ibProtocol::ibRequest::ibListSettings::Settings));
	mainFrame->Respond(act);
}

void ibDialogComposerSettings::LoadFromFile()
{
	ibProtocolNode act;
	act.SetValue(ibProtocol::ibRequest::ibListSettings::Act, static_cast<long long>(ibProtocol::ibRequest::ibListSettings::ibAct::Load));
	if (!mainFrame->Respond(act))
		return;
	const ibProtocolNode asked = mainFrame->GetRequest();
	if (!asked.GetBool(ibProtocol::ibRequest::ibComposerSettings::Loaded))
		return;   // none was chosen, or it held no schema: the person has been told, and the window is as it was
	ReadQuestion(asked, *m_settings, m_composition);
	CreatePanel();
}

// ---------------------------------------------------------------------------
//  Pages
// ---------------------------------------------------------------------------

// THE OUTPUT PAGE, laid out the way the decisions nest (Max, 2026-08-19):
//
//   ┌──────────┬───────────────────────────────────────┐
//   │ Variants │  toolbar + the OUTPUT STRUCTURE        │
//   │          ├───────────── splitter ────────────────┤
//   │          │  the selected node's settings, with    │
//   │          │  THEIR field list on the left          │
//   └──────────┴───────────────────────────────────────┘
//
// Variants stand on the LEFT because choosing one reloads everything to its right — its own
// structure, its own filter, its own sort. The structure stands ABOVE the settings because the
// settings are about the result it describes. Every boundary is a SPLITTER: how much room a
// filter needs is the user's business, not the layout's.
//
// 🛑 NO FIELD LIST IN THE UPPER PANE. The lower area already has one, shared by its sections, and
// a second one up here is the same question answered twice side by side (which is exactly how this
// page read on 2026-08-19 before Max saw it). A field for a new grouping is picked in a DIALOG,
// raised from the structure toolbar — the panel's own picker, so there is still one answer to
// "which fields does this composition have".
wxWindow* ibComposerSettingsPanel::BuildOutputPage(wxWindow* parent)
{
	// ⭐⭐ VARIANTS ARE THE STUDIO'S, AND A READER MUST NOT SEE THEM (Max, 2026-08-24: "variants
	// are shown in the studio only; a run always takes the zeroth").
	//
	// 🛑 THE COLUMN WAS BUILT UNCONDITIONALLY, so Enterprise showed a reader the list of variants
	// with Add / Copy / Delete over the author's templates. Seen live on an external report.
	//
	// 🛑🛑 AND THE FIRST CURE CRASHED — a dump the same evening, `wxSplitterWindow::DoSplit` on an
	// assert. Dropping the PANE while keeping the SPLITTER left `SplitVertically(nullptr, inner)`:
	// a splitter with one half is not a splitter. So the outer one is not created at all on a
	// reader's road, and the structure with its settings band IS the page.
	// ⭐ THE LESSON, since it is the second of its kind today: removing a thing means removing what
	// held it, not passing null where it stood.
	ibSplitterWindow* outer = nullptr;
	wxWindow* variantPane = nullptr;
	if (!m_readerRoad) {
		outer = new ibSplitterWindow(parent, wxID_ANY,
			wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_3DSASH);
		outer->SetMinimumPaneSize(FromDIP(120));
		variantPane = BuildVariantPane(outer);
	}

	ibSplitterWindow* inner = new ibSplitterWindow(outer != nullptr ? (wxWindow*)outer : parent, wxID_ANY,
		wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_3DSASH);
	inner->SetMinimumPaneSize(FromDIP(90));

	// ⚠ THE SETTINGS PANE IS BUILT FIRST. The structure tree edits the PANEL's transactional
	// buffer (see Levels()), so the panel — and the buffer it loads from the composition — has
	// to exist before the tree reads a single level.
	wxWindow* settingsPane = BuildSettingsPane(inner);
	wxWindow* structurePane = BuildStructurePane(inner);

	// ⭐ THE STRUCTURE IS THE CENTRAL AREA (Max, 2026-08-19). This window is ABOUT the output, so
	// the tree takes the room and the settings sit UNDER it as a band — not two equal halves.
	//
	// The sash is set from the BOTTOM (a negative position) because the height the settings need is
	// a known quantity and the window's own height is not one yet at this point; and the gravity is
	// 1.0, so every pixel a resize adds goes to the CENTRE. Stretching the window grows the report's
	// structure; the band keeps the height the user gave it.
	inner->SetSashGravity(1.0);
	inner->SplitHorizontally(structurePane, settingsPane, -FromDIP(230));

	// A READER'S PAGE IS THE INNER ONE — no variants column, so no column to split off.
	if (outer == nullptr)
		return inner;

	// Variants are a fixed-width column: nothing about a list of names wants more room when the
	// window grows, so gravity 0.0 hands all of it to the centre as well.
	outer->SetSashGravity(0.0);
	outer->SplitVertically(variantPane, inner, FromDIP(170));
	return outer;
}

// VARIANTS — a toolbar over a dataview, and the reason the pane is on the LEFT: picking one
// reloads everything to its right. Add / Copy / Delete, exactly the three verbs a snapshot needs
// ("you can add one, you can copy an existing one — it copies the groupings, filters, sorts and so
// on", Max). Delete is greyed on the last one, because a composition without a variant has no
// settings at all.
wxWindow* ibComposerSettingsPanel::BuildVariantPane(wxWindow* parent)
{
	ibPanel* variantPane = new ibPanel(parent);
	wxBoxSizer* variantSizer = new wxBoxSizer(wxVERTICAL);

	m_variantBar = new ibAuiToolBar(variantPane, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORIZONTAL);
	m_variantBar->SetToolBitmapSize(FromDIP(wxSize(16, 16)));
	m_variantBar->AddTool(ID_VARIANT_ADD, _("Add"),
		ibSettingsArt(wxASCII_STR(wxART_NEW), this), _("Add variant"));
	m_variantBar->AddTool(ID_VARIANT_COPY, _("Copy"),
		ibSettingsArt(wxASCII_STR(wxART_COPY), this), _("Copy variant"));
	m_variantBar->AddTool(ID_VARIANT_REMOVE, _("Delete"),
		ibSettingsArt(wxASCII_STR(wxART_DELETE), this), _("Delete variant"));
	m_variantBar->Realize();
	variantSizer->Add(m_variantBar, 0, wxLEFT | wxRIGHT | wxTOP | wxEXPAND, FromDIP(4));

	m_variantView = new ibDataViewCtrl(variantPane, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxDV_ROW_LINES | wxDV_SINGLE | wxDV_NO_HEADER);
	ibStyleSettingsGrid(m_variantView);
	m_variantModel = new ibVariantModel([this] { return &m_edited.m_variants; });
	m_variantView->AssociateModel(m_variantModel.get());
	// THE NAME IS EDITABLE IN PLACE — it is the whole of a variant a person sees, and renaming it
	// somewhere else would be a dialog for one string.
	ibDataViewColumn* variantColumn = m_variantView->GetRootColumnGroup()->AppendTextColumn(_("Variant"),
		ibVariantModel::kColName, wxDATAVIEW_CELL_EDITABLE, FromDIP(160), wxAlignment::wxALIGN_LEFT);
	// THE ONE COLUMN FILLS THE LIST — a variant's name is the whole row, and a fixed width either cut it off at the
	// pane's edge or left an empty strip beside it (Max, 2026-09-29: "by default the variant does not fit").
	m_variantView->Bind(wxEVT_SIZE, [this, variantColumn](wxSizeEvent& e) {
		e.Skip();
		const int width = m_variantView->GetClientSize().x;
		if (variantColumn != nullptr && width > 0)
			variantColumn->SetWidth(width);
	});
	variantSizer->Add(m_variantView, 1, wxALL | wxEXPAND, FromDIP(4));
	variantPane->SetSizer(variantSizer);

	// PICKING ONE SWITCHES EVERYTHING. The row that is now selected is the variant the rest of the
	// window is about — see ActivateVariant for what "switching" costs.
	m_variantView->Bind(ibEVT_DATAVIEW_ITEM_CONTEXT_MENU, &ibComposerSettingsPanel::OnVariantContextMenu, this);
	m_variantView->Bind(ibEVT_DATAVIEW_SELECTION_CHANGED, [this](ibDataViewEvent& e) {
		const int picked = ibSelectedRow(m_variantView);
		if (picked != wxNOT_FOUND)
			ActivateVariant((size_t)picked);
		e.Skip();
	});

	return variantPane;
}

// THE STRUCTURE — the one editor this window owns, because it is the one thing only a composition
// has. A toolbar of verbs over a TREE: Report at the root, a level under each level, so what is on
// screen is the nesting the report will actually produce.
//
// Both cells are VALUES, edited through the shared row-value cell: the field opens the panel's
// picker, the kind opens the runtime's quick choice over the GroupKind enumeration. Neither is a
// drop-down assembled here — a hand-built list beside a registered type is a second enumeration.
wxWindow* ibComposerSettingsPanel::BuildStructurePane(wxWindow* parent)
{
	ibPanel* pane = new ibPanel(parent);
	wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);

	ibAuiToolBar* bar = m_structureBar = new ibAuiToolBar(pane, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		ibAUI_TB_HORIZONTAL);
	bar->SetToolBitmapSize(FromDIP(wxSize(16, 16)));
	// ⚠ ASCII ONLY IN UI LITERALS — this file has no BOM (see the query page below).
	bar->AddTool(ID_LEVEL_ADD, _("Add grouping"),
		ibSettingsArt(wxASCII_STR(wxART_NEW), this), _("Add grouping"));
	// …AND THE OTHER SHAPE, beside it: a table, which arrives with its two axes already there.
	bar->AddTool(ID_TABLE_ADD, _("Add table"),
		ibSettingsArt(wxASCII_STR(wxART_LIST_VIEW), this), _("Add table (rows and columns)"));
	bar->AddTool(ID_LEVEL_REMOVE, _("Delete"),
		ibSettingsArt(wxASCII_STR(wxART_DELETE), this), _("Delete"));
	bar->AddSeparator();
	bar->AddTool(ID_LEVEL_UP, _("Move up"), ibSettingsArt(wxASCII_STR(wxART_GO_UP), this), _("Move up"));
	bar->AddTool(ID_LEVEL_DOWN, _("Move down"), ibSettingsArt(wxASCII_STR(wxART_GO_DOWN), this), _("Move down"));
	bar->Realize();
	// THE BAR KEEPS THE VIEW.S MARGINS, or its left border reads as unfinished where the two meet.
	sizer->Add(bar, 0, wxLEFT | wxRIGHT | wxTOP | wxEXPAND, FromDIP(4));

	m_structureView = new ibDataViewCtrl(pane, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxDV_ROW_LINES | wxDV_SINGLE);
	ibStyleSettingsGrid(m_structureView);

	// ⚠ COLUMN 0 IS RESERVED by the ibDataViewCtrl fork (a model column 0 paints blank and does
	// not edit) — the filter tree starts at 1 for exactly this reason, and so does this one.
	// ⚠ AppendTextColumn does not exist in the fork: a column belongs to a column GROUP.
	//
	// THE TICK FIRST, and the tree hangs off it — the filter tree's layout: a toggle is activated, not edited, so the
	// expander's column takes it. Unticked, a level or an output stays and is not output (m_use).
	m_structureView->GetRootColumnGroup()->AppendToggleColumn(_("Use"), ibComposerStructureModel::kColUse,
		wxDATAVIEW_CELL_ACTIVATABLE, wxNOT_FOUND, wxAlignment::wxALIGN_LEFT);
	// WHAT THE NODE IS — deliberately not editable: the field is a column of its own rather than this one's caption.
	m_structureView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Structure"),
		new ibDataViewTextRenderer(), ibComposerStructureModel::kColNode,
		FromDIP(160), wxAlignment::wxALIGN_LEFT));

	// ⭐ THE FIELDS THIS LEVEL GROUPS BY — a LIST, so the cell's "…" opens the GROUPING FORM (Max,
	// 2026-08-21: "the three dots call the picker today, and they should open the window"). A picker chooses ONE
	// field, and a level is not one field: opening it here could only ever edit the head one, and
	// the row plainly shows several. Same button, and it still means "open what edits this cell".
	ibRowValueCellRenderer* fieldCell = new ibRowValueCellRenderer(this, ibComposerFieldChooser(this),
			[this](const ibDataViewItem& row) -> ibValue {
				// THE HEAD FIELD is what this cell edits; a level's full set is shown by the model
				// and composed on the level's own tab, where a list of fields has room to be a list.
				const ibLevelDescription* level = LevelAtRow(row);
				return (level != nullptr && !level->m_settings.m_group.m_lines.empty())
					? ibValue(new ibValueCompositionField(level->m_settings.m_group.m_lines.front().m_path)) : ibValue();
			},
			[this](const ibDataViewItem& row, const ibValue& value) {
				ibLevelDescription* level = LevelAtRow(row);
				if (level == nullptr)
					return;
				// ⚠ THE DETAIL LEVEL GROUPS BY NOTHING, and that is what it IS. A field written here
				// would turn the rows into a heading without anybody asking for one, so the cell
				// stays silent on it — deleting the level is how it stops being there.
				if (level->IsDetailRecords())
					return;
				// An empty value CLEARS the head field — which leaves the level with none, and a
				// level with no fields IS the detail records. The rest of its fields stay where
				// they are: this cell speaks for one of them.
				ibValueCompositionField* field = nullptr;
				const bool chosen = value.ConvertToValue(field) && field != nullptr;
				if (!chosen) {
					if (!level->m_settings.m_group.m_lines.empty())
						level->m_settings.m_group.m_lines.erase(level->m_settings.m_group.m_lines.begin());
				}
				else if (level->m_settings.m_group.m_lines.empty()) {
					level->m_settings.m_group.m_lines.push_back({ field->GetPath(), ibQueryDimUnfold::Elements });
				}
				else {
					level->m_settings.m_group.m_lines.front().m_path = field->GetPath();
				}
				MarkSettingsTouched();
				ReloadStructure(m_structureModel != nullptr ? m_structureModel->LevelAt(row) : wxNOT_FOUND);
			});
	// …and THAT is what the button opens: the level, whole, in the same form that made it.
	fieldCell->SetExpand([this](const ibDataViewItem& row) -> std::function<void()> {
		return [this, row] { EditLevelInForm(row); };
	});
	m_structureView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Field"),
		fieldCell, ibComposerStructureModel::kColField, FromDIP(220), wxAlignment::wxALIGN_LEFT));

	// ⚠ NO "KIND" COLUMN HERE. How a field unfolds is the FIELD's, and a grouping may be made of
	// several of them (Max) — so one cell on the level could only ever speak for one of them, and
	// would read as the level's own answer. The kind is set inside the group, on the Grouping page,
	// where every element has its own row.


	// ⭐ A TREE, NOT A LIST — said out loud, because the control defaults to ibDataViewList and the
	// list build walks children into the SAME flat level, inserting each one at its parent's index.
	// The nesting then reads inside out: the level came first and "Report" sat under it (seen live
	// 2026-08-19). The filter tab carries the same line for the same reason.
	m_structureView->SetViewMode(ibDataViewTree);
	// THE EXPANDER STAYS ON THE FIRST COLUMN — the tick's, as the filter tree has it: the grid refuses to start an
	// edit in the expander's column, and a toggle is not edited.
	if (m_structureView->GetColumnCount() > 0)
		m_structureView->SetExpanderColumn(m_structureView->GetColumn(0));
	sizer->Add(m_structureView, 1, wxALL | wxEXPAND, FromDIP(4));
	pane->SetSizer(sizer);

	// THE LADDER IS READ THROUGH A CALLBACK, not captured: the panel's buffer is what it edits,
	// and asking for it every time is what keeps this window from holding a second copy.
	// THE MODEL READS THE STRUCTURE BUFFER — the outputs themselves, not a flattened ladder. That is
	// what lets the tree show a second output, a column axis, and a level made of several fields.
	m_structureModel = new ibComposerStructureModel([this] { return &Structure(); }, m_fieldSource.get());
	m_structureView->AssociateModel(m_structureModel.get());

	// A DOUBLE-CLICK EDITS THE CELL under the cursor — the same gesture the settings grids use.
	m_structureView->Bind(ibEVT_DATAVIEW_ITEM_ACTIVATED, [this](ibDataViewEvent& e) {
		if (m_structureView != nullptr)
			m_structureView->EditItem(e.GetItem(), e.GetDataViewColumn());
		e.Skip();
	});
	// WHICH NODE IS SELECTED is what the settings below are about — and, until the engine holds
	// settings per node, the header is also where that limitation is stated out loud.
	// RIGHT-CLICK RAISES THE SAME VERBS the toolbar does — a list you can only command from a bar
	// above it makes you travel for every action.
	m_structureView->Bind(ibEVT_DATAVIEW_ITEM_CONTEXT_MENU, &ibComposerSettingsPanel::OnStructureContextMenu, this);
	// THE TICK writes through the model (SetValue) and says so here — the settings are touched.
	m_structureView->Bind(ibEVT_DATAVIEW_ITEM_VALUE_CHANGED, [this](ibDataViewEvent& e) {
		if (e.GetColumn() == ibComposerStructureModel::kColUse)
			MarkSettingsTouched();
		e.Skip();
	});
	m_structureView->Bind(ibEVT_DATAVIEW_SELECTION_CHANGED, [this](ibDataViewEvent& e) {
		// ⚠ THE ITEM COMES FROM THE EVENT. Asking the control for its selection HERE walks a
		// selection it is still rebuilding, and it fails the assertion that says so.
		if (m_structureModel != nullptr) {
			m_currentNode = m_structureModel->PosAt(e.GetItem());   // one coordinate, handed over whole
		}
		// THE PANELS FOLLOW THE SELECTION — a level's filter and sort are ITS OWN, and the editors
		// below are re-pointed at its buffer. The report and an output keep the composition-wide
		// one, which is the pair that stands above every output.
		BindNodeEditors();
		ReloadGrouping();   // the Grouping page follows the selection too — it edits THAT level
		ReloadFieldSets();  // both field-set pages follow the selection — they are per node too
		// ⭐ AND SO DO THE FIELD TREES: what may be used is the NODE's available set, so the panes
		// that offer fields are re-filled for the node now selected. Without this the narrowing is
		// a setting that only takes effect the next time the window opens.
		ReloadFieldTrees();
		UpdateSettingsHeader();
		e.Skip();
	});

	return pane;
}

// THE GROUPING PAGE — the fields ONE level groups by, with the available fields beside them.
//
// Same shape as the shared editors next to it (a splitter, the field tree on the left, a toolbar
// over the list on the right), because it answers the same kind of question and a page that looks
// different for no reason reads as a page that works differently.
wxWindow* ibComposerSettingsPanel::BuildGroupingPage(wxWindow* parent)
{
	ibSplitterWindow* splitter = new ibSplitterWindow(parent, wxID_ANY, wxDefaultPosition,
		wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_3DSASH);

	// LEFT — WHAT THIS NODE MAY SEE. The available fields are inherited: what the report offers is
	// what its outputs offer, and what an output offers is what its levels offer. The tree is the
	// shared one, so this page cannot come to a different answer than the filter tab beside it.
	ibPanel* left = new ibPanel(splitter);
	wxBoxSizer* leftSizer = new wxBoxSizer(wxVERTICAL);
	leftSizer->Add(new ibStaticText(left, wxID_ANY, _("Available fields")), 0, wxALL, FromDIP(4));
	m_groupingFieldTree = CreateFieldTree(left);
	leftSizer->Add(m_groupingFieldTree, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(4));
	left->SetSizer(leftSizer);
	// ⚠ ATTACH WIRES THE BEHAVIOUR, POPULATE PUTS THE FIELDS IN. Attaching alone leaves an empty
	// pane that unfolds and drags perfectly — which is exactly how this page first shipped, with
	// "no available fields" as the only visible symptom.
	if (m_fieldSource) {
		m_fieldSource->Attach(m_groupingFieldTree);
		m_fieldSource->Populate(m_groupingFieldTree);
	}
	// ⭐ FROM THE PICKER INTO THE GROUPING, the same gesture the filter and the sort answer to:
	// double-click a field on the left and it joins this level's elements. A reference row unfolds
	// instead — it is a road, not a field.
	m_groupingFieldTree->Bind(wxEVT_TREE_ITEM_ACTIVATED, [this](wxTreeEvent& e) {
		AddGroupingFieldFromTree(e.GetItem());
		e.Skip();
	});
	// RIGHT — the level's own elements, in order.
	ibPanel* right = new ibPanel(splitter);
	// ⭐ AND BY DRAGGING, the way the filter and the sort already take a field: drop it on this
	// pane and it joins the level's elements. The payload is nothing — what moved is what the tree
	// has selected, which the source knows (ibCallbackDropTarget).
	right->SetDropTarget(new ibCallbackDropTarget([this] {
		if (m_fieldSource)
			AddGroupingFieldFromTree(m_fieldSource->GetDragItem());
	}));
	wxBoxSizer* rightSizer = new wxBoxSizer(wxVERTICAL);

	ibAuiToolBar* bar = new ibAuiToolBar(right, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORIZONTAL);
	bar->AddTool(ID_GROUPFIELD_ADD, _("Add field"), ibSettingsArt(wxASCII_STR(wxART_NEW), this), _("Add field"));
	bar->AddTool(ID_GROUPFIELD_REMOVE, _("Delete"), ibSettingsArt(wxASCII_STR(wxART_DELETE), this), _("Delete"));
	bar->AddSeparator();
	bar->AddTool(ID_GROUPFIELD_UP, _("Move up"), ibSettingsArt(wxASCII_STR(wxART_GO_UP), this), _("Move up"));
	bar->AddTool(ID_GROUPFIELD_DOWN, _("Move down"), ibSettingsArt(wxASCII_STR(wxART_GO_DOWN), this), _("Move down"));
	bar->Realize();
	rightSizer->Add(bar, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(4));

	m_groupingView = new ibDataViewCtrl(right, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxDV_ROW_LINES | wxDV_SINGLE);
	ibStyleSettingsGrid(m_groupingView);
	m_groupingModel = new ibGroupingFieldsModel([this]() -> ibLevelDescription* {
		return CurrentLevel();   // the remembered node — this model is read DURING a selection change
	}, m_fieldSource.get());
	m_groupingView->AssociateModel(m_groupingModel.get());

	// THE TICK FIRST, as the sort's and the filter's: unticked, the line stays and folds nothing (m_use).
	m_groupingView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(wxEmptyString,
		new ibDataViewToggleRenderer(ibDataViewToggleRenderer::GetDefaultType(), wxDATAVIEW_CELL_ACTIVATABLE),
		ibGroupingFieldsModel::kColUse, FromDIP(24), wxAlignment::wxALIGN_CENTER));
	m_groupingView->Bind(ibEVT_DATAVIEW_ITEM_VALUE_CHANGED, [this](ibDataViewEvent& e) {
		if (e.GetColumn() == ibGroupingFieldsModel::kColUse)
			MarkSettingsTouched();
		e.Skip();
	});

	// THE FIELD, as a VALUE — the same cell the structure tree uses, opening the same picker.
	m_groupingView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Field"),
		new ibRowValueCellRenderer(this, ibComposerFieldChooser(this),
			[this](const ibDataViewItem& row) -> ibValue {
				ibLevelDescription* level = m_groupingModel != nullptr ? m_groupingModel->Level() : nullptr;
				const int at = m_groupingModel != nullptr ? m_groupingModel->RowAt(row) : wxNOT_FOUND;
				return (level != nullptr && at != wxNOT_FOUND && (size_t)at < level->m_settings.m_group.m_lines.size())
					? ibValue(new ibValueCompositionField(level->m_settings.m_group.m_lines[at].m_path)) : ibValue();
			},
			[this](const ibDataViewItem& row, const ibValue& value) {
				ibLevelDescription* level = m_groupingModel != nullptr ? m_groupingModel->Level() : nullptr;
				const int at = m_groupingModel != nullptr ? m_groupingModel->RowAt(row) : wxNOT_FOUND;
				if (level == nullptr || at == wxNOT_FOUND || (size_t)at >= level->m_settings.m_group.m_lines.size())
					return;
				ibValueCompositionField* field = nullptr;
				if (value.ConvertToValue(field) && field != nullptr)
					level->m_settings.m_group.m_lines[at].m_path = field->GetPath();
				else
					level->m_settings.m_group.m_lines.erase(level->m_settings.m_group.m_lines.begin() + at);   // cleared = removed from the key
				MarkSettingsTouched();
				ReloadGrouping();
				RefreshStructureText();
			}),
		ibGroupingFieldsModel::kColField, FromDIP(240), wxAlignment::wxALIGN_LEFT));

	// THE UNFOLD BELONGS TO THE FIELD — a level may take one field through a hierarchy and the next
	// one flat, which is why this cell sits on the field and not on the level.
	m_groupingView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Kind"),
		new ibRowValueCellRenderer(this, ibComposerFieldChooser(this),
			[this](const ibDataViewItem& row) -> ibValue {
				ibLevelDescription* level = m_groupingModel != nullptr ? m_groupingModel->Level() : nullptr;
				const int at = m_groupingModel != nullptr ? m_groupingModel->RowAt(row) : wxNOT_FOUND;
				return (level != nullptr && at != wxNOT_FOUND && (size_t)at < level->m_settings.m_group.m_lines.size())
					? ibValue::CreateEnumObject<ibValueEnumGroupKind>(level->m_settings.m_group.m_lines[at].m_kind) : ibValue();
			},
			[this](const ibDataViewItem& row, const ibValue& value) {
				ibLevelDescription* level = m_groupingModel != nullptr ? m_groupingModel->Level() : nullptr;
				const int at = m_groupingModel != nullptr ? m_groupingModel->RowAt(row) : wxNOT_FOUND;
				if (level == nullptr || at == wxNOT_FOUND || (size_t)at >= level->m_settings.m_group.m_lines.size())
					return;
				const ibQueryDimUnfold kind = value.ConvertToEnumValue<ibQueryDimUnfold>();
				if (kind != ibQueryDimUnfold::Elements && level->m_settings.m_group.m_lines.size() > 1) {
					ibMessageBox(_("This grouping is made of several fields, and a hierarchy unfolds "
					               "one field's parent chain.\n\nGive the hierarchy field a grouping "
					               "of its own."),
						_("Data composer settings"), wxOK | wxICON_WARNING, this);
					return;
				}
				level->m_settings.m_group.m_lines[at].m_kind = kind;
				MarkSettingsTouched();
				ReloadGrouping();
				RefreshStructureText();
			}),
		ibGroupingFieldsModel::kColKind, FromDIP(150), wxAlignment::wxALIGN_LEFT));

	rightSizer->Add(m_groupingView, 1, wxEXPAND | wxALL, FromDIP(4));
	right->SetSizer(rightSizer);

	splitter->SplitVertically(left, right, FromDIP(220));
	splitter->SetMinimumPaneSize(FromDIP(120));

	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnGroupingFieldAdd, this, ID_GROUPFIELD_ADD);
	Bind(wxEVT_TOOL, &ibComposerSettingsPanel::OnGroupingFieldRemove, this, ID_GROUPFIELD_REMOVE);
	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { MoveGroupingField(-1); }, ID_GROUPFIELD_UP);
	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { MoveGroupingField(+1); }, ID_GROUPFIELD_DOWN);
	return splitter;
}

// THE AVAILABLE-FIELDS PAGE — what the selected node MAY see.
//
// A set of its own, or the one above it ("Auto"). Set on the report it reaches every output; set on
// an output it reaches its levels — that is the inheritance Max described, and the reason this is a
// page of its own rather than a pane beside the others: it is a SETTING, not a catalogue.
wxWindow* ibComposerSettingsPanel::BuildFieldSetPage(wxWindow* parent)
{
	ibFieldSetPage& page = m_selectedPage;

	ibSplitterWindow* splitter = new ibSplitterWindow(parent, wxID_ANY, wxDefaultPosition,
		wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_3DSASH);

	// LEFT — everything the source can give, which is where a set is picked FROM.
	ibPanel* left = new ibPanel(splitter);
	wxBoxSizer* leftSizer = new wxBoxSizer(wxVERTICAL);
	leftSizer->Add(new ibStaticText(left, wxID_ANY, _("Available fields")), 0, wxALL, FromDIP(4));
	page.m_sourceTree = CreateFieldTree(left);
	leftSizer->Add(page.m_sourceTree, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(4));
	left->SetSizer(leftSizer);
	if (m_fieldSource) {
		m_fieldSource->Attach(page.m_sourceTree);
		m_fieldSource->Populate(page.m_sourceTree);
	}

	// RIGHT — what this node shows.
	//
	// ⭐ THE `Auto` ROW IS BACK, AND IT IS A ROW (2026-08-28). It was a SWITCH once, removed when a
	// node started adding instead of replacing — a flag that could only mean "do not replace" has
	// nothing to say once nothing replaces. What returns is the choice itself, in the table: it
	// stands where the inherited fields land, and taking it out is how a node states its whole
	// composition by hand. A flag could not say WHERE.
	ibPanel* right = new ibPanel(splitter);
	wxBoxSizer* rightSizer = new wxBoxSizer(wxVERTICAL);

	const int idAdd    = ID_SELECTED_ADD;
	const int idRemove = ID_SELECTED_REMOVE;
	const int idCopy   = ID_SELECTED_COPY;
	const int idUp     = ID_SELECTED_UP;
	const int idDown   = ID_SELECTED_DOWN;

	ibAuiToolBar* bar = new ibAuiToolBar(right, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORIZONTAL);
	page.m_bar = bar;
	bar->AddTool(idAdd, _("Add field"), ibSettingsArt(wxASCII_STR(wxART_NEW), this), _("Add field"));
	bar->AddTool(ID_SELECTED_GROUP, _("Add group"), ibSettingsArt(wxASCII_STR(wxART_NEW_DIR), this),
		_("Columns under one title: side by side, one under another, or in one cell"));
	bar->AddTool(ID_SELECTED_AUTO, _("Add \"Auto\""), ibSettingsArt(wxASCII_STR(wxART_GO_DIR_UP), this),
		_("Everything the level above shows, in this place"));
	bar->AddTool(idRemove, _("Delete"), ibSettingsArt(wxASCII_STR(wxART_DELETE), this), _("Delete"));
	bar->AddTool(idCopy, _("Copy"), ibSettingsArt(wxASCII_STR(wxART_COPY), this), _("Copy"));
	bar->AddSeparator();
	// THE ORDER OF THE SET IS THE ORDER IT READS IN, so it is moved, not re-entered.
	bar->AddTool(idUp, _("Move up"), ibSettingsArt(wxASCII_STR(wxART_GO_UP), this), _("Move up"));
	bar->AddTool(idDown, _("Move down"), ibSettingsArt(wxASCII_STR(wxART_GO_DOWN), this), _("Move down"));
	bar->Realize();
	rightSizer->Add(bar, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(4));

	page.m_view = new ibDataViewCtrl(right, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxDV_ROW_LINES | wxDV_SINGLE);
	ibStyleSettingsGrid(page.m_view);
	page.m_model = new ibSelectedListModel([this]() -> std::vector<ibSelectedFieldDescription>* {
		return CurrentFieldSet();
	}, m_fieldSource.get());
	page.m_model->SetOnChanged([this] { MarkSettingsTouched(); });
	page.m_view->AssociateModel(page.m_model.get());

	// THE TICK FIRST, and the tree hangs off it, as the structure tree's: unticked, a row stays and is not shown.
	page.m_view->GetRootColumnGroup()->AppendToggleColumn(_("Use"), ibSelectedListModel::kColUse,
		wxDATAVIEW_CELL_ACTIVATABLE, wxNOT_FOUND, wxAlignment::wxALIGN_LEFT);
	// ⭐ THE FIELD. A field shows what it is called and a group says it is one; neither is typed over — the field
	// picker the row-value cell used to open here (Max, 2026-08-21: "open the picker here as one can in the sort")
	// opens on a double-click instead.
	page.m_view->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Field"),
		new ibDataViewTextRenderer(), ibSelectedListModel::kColText, FromDIP(240), wxAlignment::wxALIGN_LEFT));
	// …a group's TITLE, typed where it stands for the language in force, the "..." opening every language — empty draws
	// no heading band…
	ibDataViewColumn* titleColumn = new ibDataViewColumn(_("Title"),
		new ibTextWithDotsRenderer(this, [this](wxString& text) -> bool { return EditFieldSetTitle(text); }),
		ibSelectedListModel::kColTitle, FromDIP(140), wxAlignment::wxALIGN_LEFT);
	page.m_view->GetRootColumnGroup()->AppendColumn(titleColumn);
	// …and its PLACEMENT, in the words a table's column group uses.
	page.m_view->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Placement"),
		new ibDataViewChoiceRenderer(ibSelectedListModel::PlacementWords(), wxDATAVIEW_CELL_EDITABLE),
		ibSelectedListModel::kColPlacement, FromDIP(110), wxAlignment::wxALIGN_LEFT));

	// ⭐ A TREE, NOT A LIST — said out loud, because the control defaults to a list (the structure tree
	// carries the same line for the same reason).
	page.m_view->SetViewMode(ibDataViewTree);
	page.m_view->SetExpanderColumn(page.m_view->GetColumn(0));
	rightSizer->Add(page.m_view, 1, wxEXPAND | wxALL, FromDIP(4));
	right->SetSizer(rightSizer);

	splitter->SplitVertically(left, right, FromDIP(220));
	splitter->SetMinimumPaneSize(FromDIP(120));

	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnFieldSetAdd(); }, idAdd);
	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnFieldSetGroup(); }, ID_SELECTED_GROUP);
	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnFieldSetAuto(); }, ID_SELECTED_AUTO);
	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnFieldSetRemove(); }, idRemove);
	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { OnFieldSetCopy(); }, idCopy);
	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { MoveFieldSetRow(-1); }, idUp);
	Bind(wxEVT_TOOL, [this](wxCommandEvent&) { MoveFieldSetRow(+1); }, idDown);

	// ⭐ A DOUBLE-CLICK EDITS THE ROW. A field opens the picker standing on it — re-picked, not deleted
	// and added again; a group opens the cell that was clicked, its title when that was the field.
	//
	// ⚠ OPENED ON THE NEXT TURN of the event loop and the event OWNED, not skipped — the control is
	// still inside its own click when it raises this, and what follows tears down whatever was opened
	// underneath it (dataviewEditOnActivate.h, four attempts).
	page.m_view->Bind(ibEVT_DATAVIEW_ITEM_ACTIVATED, [this, titleColumn](ibDataViewEvent& event) {
		ibSelectedListModel* model = m_selectedPage.m_model.get();
		const ibDataViewItem item = event.GetItem();
		const std::vector<size_t> row = model != nullptr ? model->RowAt(item) : std::vector<size_t>();
		const ibSelectedFieldDescription* at = model != nullptr ? model->DescriptionAt(row) : nullptr;
		if (m_readOnly || at == nullptr || at->IsAuto()) {
			event.Skip();   // `Auto` names nothing — there is nothing to pick
			return;
		}
		if (at->IsGroup()) {
			ibDataViewColumn* column = event.GetDataViewColumn();
			if (column == nullptr || column->GetModelColumn() == ibSelectedListModel::kColText)
				column = titleColumn;
			m_selectedPage.m_view->Select(item);
			CallAfter([this, item, column] {
				if (m_selectedPage.m_view != nullptr)
					m_selectedPage.m_view->EditItem(item, column);
			});
			return;
		}
		CallAfter([this, row] {
			const ibSelectedFieldDescription* held = m_selectedPage.m_model != nullptr
				? m_selectedPage.m_model->DescriptionAt(row) : nullptr;
			if (held == nullptr || held->IsGroup() || held->IsAuto())
				return;
			ibValueCompositionField* chosen = ChooseStructureField(this, held->m_path.ToWxString());
			// The row is asked for again: a modal ran in between, and a pointer held across one is a
			// pointer into whatever the table was then.
			ibSelectedFieldDescription* field = m_selectedPage.m_model != nullptr
				? m_selectedPage.m_model->DescriptionAt(row) : nullptr;
			if (chosen == nullptr || field == nullptr)
				return;   // closed without picking
			*field = ibSelectedFieldDescription::Field(chosen->GetPath());
			MarkSettingsTouched();
			ReloadFieldSets(row);
		});
	});
	// RIGHT-CLICK RAISES THE SAME VERBS the toolbar does — on a row, or on the empty space below them.
	page.m_view->Bind(ibEVT_DATAVIEW_ITEM_CONTEXT_MENU, &ibComposerSettingsPanel::OnFieldSetContextMenu, this);

	// ⭐ FROM THE TREE INTO THE LIST, by hand. Double-clicking a field on the left puts it on the
	// right — the shortest gesture, and the one people try first; the toolbar's Add opens the same
	// picker for whoever reaches for a button instead.
	page.m_sourceTree->Bind(wxEVT_TREE_ITEM_ACTIVATED, [this](wxTreeEvent& e) {
		AddFieldFromTree(e.GetItem());
		e.Skip();
	});

	// ⭐⭐ …AND BY THE MOUSE, both ways into the list through ONE drop: a field carried from the tree is
	// put where it lands, a row carried inside the list is moved there — into a group, out of it, within
	// it. The list is a drag SOURCE, so the drop is the list's own: a target set on the pane around it
	// stops being asked the moment the control takes drops over (the query constructor's totals learnt
	// that, 2026-08-27).
	page.m_view->EnableDragSource(wxDF_UNICODETEXT);
	page.m_view->EnableDropTarget(wxDF_UNICODETEXT);
	page.m_view->Bind(ibEVT_DATAVIEW_ITEM_BEGIN_DRAG, [this](ibDataViewEvent& event) {
		const std::vector<size_t> row = m_selectedPage.m_model != nullptr
			? m_selectedPage.m_model->RowAt(event.GetItem()) : std::vector<size_t>();
		if (m_readOnly || row.empty()) {
			event.Veto();
			return;
		}
		event.SetDataObject(new wxTextDataObject(kSelectedDragMark + ibSelectedRowText(row)));
		event.SetDragFlags(wxDrag_AllowMove);
	});
	// ⚠ THE EFFECT IS LEFT AS PROPOSED — the tree's drag is copy-only, and forcing a move refuses it
	// (choiceParameters.cpp, 2026-09-23).
	page.m_view->Bind(ibEVT_DATAVIEW_ITEM_DROP_POSSIBLE, [this](ibDataViewEvent& event) {
		if (m_readOnly || event.GetDataFormat() != wxDF_UNICODETEXT)
			event.Veto();
	});
	page.m_view->Bind(ibEVT_DATAVIEW_ITEM_DROP, &ibComposerSettingsPanel::OnFieldSetDrop, this);
	return splitter;
}

// WHAT THE SELECTED NODE ADDS — its OWN list, never the pile. A node states what it contributes;
// what it ends up showing is the composer's answer (SelectedFor), and showing the pile here would
// mean a person deleting an inherited line and nothing happening.
std::vector<ibSelectedFieldDescription>* ibComposerSettingsPanel::CurrentFieldSet()
{
	if (ibLevelDescription* level = CurrentLevel())
		return &level->m_selected;

	const int output = m_currentNode.m_output;
	if (output >= 0 && (size_t)output < Structure().size())
		return &Structure()[output].m_selected;

	// ⭐⭐ THE REPORT ROW — and WHOSE table it is depends on which road this window is on.
	//
	// 🛑 IT WAS ALWAYS THE COMPOSITION'S, and on the READER road that is an object about to be
	// dropped: the caller keeps only the SETTING, so a person chose their columns, pressed OK and
	// lost them — no error, nothing written, nothing said (Max, 2026-08-28, live: "I set the selected
	// fields, pressed OK, they were not saved").
	//
	// The reader edits the SETTING's own table, which is saved with the rest of what they set; the
	// author edits the composition's, which is the report itself. The same division the filter and
	// the sort have had all along — this one part simply never got it.
	if (m_readerRoad)
		return &EditedSettings().m_selected;
	return &m_edited.m_selected;
}

void ibComposerSettingsPanel::OnFieldSetAdd()
{
	if (CurrentFieldSet() == nullptr)
		return;
	ibValueCompositionField* field = ChooseStructureField(this);
	if (field == nullptr)
		return;   // closed without picking

	// ADDING IS ADDING — nothing is cleared first. A node contributes this field on top of what its
	// output and the composition already show; it never takes over the list by naming one line.
	InsertFieldSetRow(ibSelectedFieldDescription::Field(field->GetPath()));
}

// ⭐⭐ THE `Auto` ROW — added like any other row, and there is at most ONE of it, anywhere in the tree:
// two would say "everything from above, twice", and the second one contributes nothing the first did
// not. Its position is its whole meaning — before the node's own fields the inherited ones come
// first, after them they come last, inside a group they hang there — so it goes where the cursor says.
void ibComposerSettingsPanel::OnFieldSetAuto()
{
	std::vector<ibSelectedFieldDescription>* fields = CurrentFieldSet();
	if (fields == nullptr || ibSelectedInherits(*fields))
		return;   // it is already there, and one is all it can mean
	InsertFieldSetRow(ibSelectedFieldDescription::Auto());
}

// A NEW GROUP is titled, so it reads as one before anything is in it, and vertical — a table's new
// column group is vertical too.
void ibComposerSettingsPanel::OnFieldSetGroup()
{
	InsertFieldSetRow(ibSelectedFieldDescription::Group(_("Group"), ibColumnGroupVertical));
}

// THE "..." BEHIND A GROUP'S TITLE — every language of it at once, in the window every caption opens (EditFieldTitle).
// What it writes goes straight into the group; the cell then commits the language in force, which the window has
// already written.
bool ibComposerSettingsPanel::EditFieldSetTitle(wxString& text)
{
	ibSelectedListModel* model = m_selectedPage.m_model.get();
	const ibSelectedFieldDescription* said = model != nullptr ? model->DescriptionAt(SelectedFieldSetRow()) : nullptr;
	if (said == nullptr || !said->IsGroup())
		return false;

	const ibTranslateString before(said->m_title);
	ibDialogTranslateConstructor dialog(this, _("Title"), before, GetEditedMetaData(), m_readOnly);
	if (dialog.ShowModal() != wxID_OK)
		return false;
	const ibTranslateString after = dialog.GetTranslate();
	if (after == before)
		return false;

	// …the row asked for again — the window was modal, and what stood under it is not held across one.
	ibSelectedFieldDescription* group = model->DescriptionAt(SelectedFieldSetRow());
	if (group == nullptr || !group->IsGroup())
		return false;
	group->m_title = after.GetRawText();
	text = after.GetString();
	MarkSettingsTouched();
	return true;
}

void ibComposerSettingsPanel::OnFieldSetRemove()
{
	const std::vector<size_t> row = SelectedFieldSetRow();
	std::vector<size_t> parent = row;
	if (!parent.empty())
		parent.pop_back();
	std::vector<ibSelectedFieldDescription>* list = m_selectedPage.m_model != nullptr
		? m_selectedPage.m_model->List(parent) : nullptr;
	if (m_readOnly || row.empty() || list == nullptr || row.back() >= list->size())
		return;
	list->erase(list->begin() + row.back());
	MarkSettingsTouched();
	// THE CURSOR STAYS WHERE THE ROW WAS — on the one that took its place, the one before it when it was
	// the last, its group when it was the only one.
	std::vector<size_t> select = parent;
	if (!list->empty())
		select.push_back(std::min(row.back(), list->size() - 1));
	ReloadFieldSets(select);
}

// COPY A LINE — the third verb of the toolbar (Max: add, delete, copy). A field listed twice is
// not a mistake to refuse here: the same field can be wanted under two names, and what a duplicate
// means is the engine's answer, not this list's. A group is copied whole.
void ibComposerSettingsPanel::OnFieldSetCopy()
{
	const std::vector<size_t> row = SelectedFieldSetRow();
	const ibSelectedFieldDescription* at = m_selectedPage.m_model != nullptr
		? m_selectedPage.m_model->DescriptionAt(row) : nullptr;
	if (at == nullptr)
		return;
	const ibSelectedFieldDescription copy = *at;   // a copy first: the insert may move the original
	InsertFieldSetRow(copy, std::vector<size_t>(row.begin(), row.end() - 1), row.back() + 1);
}

// MOVE A LINE — the set is read in order, so its order is a setting like any other. Within its own
// group: out of one and into another is the mouse's.
void ibComposerSettingsPanel::MoveFieldSetRow(int delta)
{
	const std::vector<size_t> row = SelectedFieldSetRow();
	std::vector<size_t> parent = row;
	if (!parent.empty())
		parent.pop_back();
	std::vector<ibSelectedFieldDescription>* list = m_selectedPage.m_model != nullptr
		? m_selectedPage.m_model->List(parent) : nullptr;
	if (m_readOnly || row.empty() || list == nullptr || row.back() >= list->size())
		return;
	const long target = (long)row.back() + delta;
	if (target < 0 || (size_t)target >= list->size())
		return;
	std::swap((*list)[row.back()], (*list)[(size_t)target]);
	MarkSettingsTouched();
	// The cursor travels with the line — a move whose result you have to go and find again reads
	// as a move that did nothing.
	std::vector<size_t> moved = row;
	moved.back() = (size_t)target;
	ReloadFieldSets(moved);
}

// A ROW CARRIED TO `parent` AT `at` — the drop's move. Everything is checked before the row leaves its
// place, so a refused move leaves the table as it was.
void ibComposerSettingsPanel::MoveFieldSetRow(const std::vector<size_t>& from,
	const std::vector<size_t>& parent, size_t at)
{
	ibSelectedListModel* model = m_selectedPage.m_model.get();
	if (m_readOnly || model == nullptr || from.empty())
		return;
	// A GROUP IS NEVER DROPPED INTO ITSELF, nor into anything under it — it would hang off a row it
	// took away with it.
	if (parent.size() >= from.size() && std::equal(from.begin(), from.end(), parent.begin()))
		return;
	const std::vector<size_t> fromParent(from.begin(), from.end() - 1);
	std::vector<ibSelectedFieldDescription>* source = model->List(fromParent);
	const std::vector<ibSelectedFieldDescription>* landing = model->List(parent);
	if (source == nullptr || from.back() >= source->size() || landing == nullptr)
		return;
	at = std::min(at, landing->size());
	// Dropped where it already is — just above itself or just below — is no move at all.
	if (parent == fromParent && (at == from.back() || at == from.back() + 1))
		return;

	ibSelectedFieldDescription moved = std::move((*source)[from.back()]);
	source->erase(source->begin() + from.back());

	// ⚠ THE PLACE IS RE-READ after the row has left: everything after it in its list moved up one, so
	// a target in that list — or under a group that stood after it — is one place higher now, and a
	// pointer taken before the erase points at whichever row moved into the old place.
	std::vector<size_t> into = parent;
	const size_t depth = fromParent.size();
	if (into.size() > depth && std::equal(fromParent.begin(), fromParent.end(), into.begin())
	    && into[depth] > from.back())
		--into[depth];
	if (into == fromParent && at > from.back())
		--at;
	std::vector<ibSelectedFieldDescription>* target = model->List(into);
	target->insert(target->begin() + at, std::move(moved));
	MarkSettingsTouched();
	into.push_back(at);
	ReloadFieldSets(into);
}

// ⭐ WHERE A NEW ROW GOES — one rule for every verb that adds (a field, a group, `Auto`, a field from
// the tree): into the group the cursor is on, at its end; right after any other row the cursor is on,
// in that row's group; at the end of the table when the cursor is on nothing.
void ibComposerSettingsPanel::InsertFieldSetRow(const ibSelectedFieldDescription& row)
{
	std::vector<size_t> parent = SelectedFieldSetRow();
	const ibSelectedFieldDescription* on = m_selectedPage.m_model != nullptr
		? m_selectedPage.m_model->DescriptionAt(parent) : nullptr;
	if (on != nullptr && on->IsGroup()) {
		InsertFieldSetRow(row, parent, on->m_children.size());
		return;
	}
	size_t at = (size_t)-1;   // the end
	if (on != nullptr) {
		at = parent.back() + 1;
		parent.pop_back();
	}
	else {
		parent.clear();
	}
	InsertFieldSetRow(row, parent, at);
}

void ibComposerSettingsPanel::InsertFieldSetRow(const ibSelectedFieldDescription& row,
	const std::vector<size_t>& parent, size_t at)
{
	std::vector<ibSelectedFieldDescription>* list = m_selectedPage.m_model != nullptr
		? m_selectedPage.m_model->List(parent) : nullptr;
	if (m_readOnly || list == nullptr)
		return;
	at = std::min(at, list->size());
	list->insert(list->begin() + at, row);
	MarkSettingsTouched();
	std::vector<size_t> inserted = parent;
	inserted.push_back(at);
	ReloadFieldSets(inserted);
}

// A FIELD PICKED IN THE TREE goes into the set — the same act as Add, from the other side.
void ibComposerSettingsPanel::AddFieldFromTree(const wxTreeItemId& item)
{
	ibFieldSetPage& page = m_selectedPage;
	if (m_readOnly || page.m_sourceTree == nullptr || !item.IsOk())
		return;
	ibValueCompositionField* field = ibSettingsFieldTree::FieldAt(page.m_sourceTree, item);
	if (field == nullptr)
		return;   // a reference row is a road, not a field — double-clicking it unfolds instead
	InsertFieldSetRow(ibSelectedFieldDescription::Field(field->GetPath()));
}

std::vector<size_t> ibComposerSettingsPanel::SelectedFieldSetRow()
{
	ibFieldSetPage& page = m_selectedPage;
	if (page.m_view == nullptr || page.m_model == nullptr)
		return {};
	const ibDataViewItem row = page.m_view->GetSelection();
	return row.IsOk() ? page.m_model->RowAt(row) : std::vector<size_t>();
}

// ⭐⭐ WHERE A CARRIED ROW LANDS, in the control's own words (datavgen.cpp, GetDropItemInfo):
//  * a PLACE in a container — between the rows of a group, or of the table when the item is not ok:
//    the index counts the rows on screen, so it is read through them (a field the options of the base
//    hide is still in the table);
//  * ONTO a group — into it, at the end;
//  * ONTO any other row — it takes that row's place, and the row moves down, as in the other lists of
//    this family (choiceParameters.cpp);
//  * NOTHING — the empty space below the rows: the end of the table.
void ibComposerSettingsPanel::OnFieldSetDrop(ibDataViewEvent& event)
{
	ibFieldSetPage& page = m_selectedPage;
	if (m_readOnly || page.m_model == nullptr || event.GetDataFormat() != wxDF_UNICODETEXT) {
		event.Veto();
		return;
	}
	wxTextDataObject carried;
	carried.SetData(event.GetDataSize(), event.GetDataBuffer());
	const wxString said = carried.GetText();

	const ibDataViewItem onto = event.GetItem();
	const std::vector<size_t> ontoRow = page.m_model->RowAt(onto);
	std::vector<size_t> parent;
	size_t at = (size_t)-1;   // the end
	if (event.GetProposedDropIndex() >= 0) {
		ibDataViewItemArray shown;
		page.m_model->GetFirstFetch(onto, ibDataViewItem(), -1, shown);
		const size_t index = (size_t)event.GetProposedDropIndex();
		parent = ontoRow;
		if (index < shown.size())
			at = page.m_model->RowAt(shown[index]).back();
	}
	else if (const ibSelectedFieldDescription* on = page.m_model->DescriptionAt(ontoRow)) {
		if (on->IsGroup()) {
			parent = ontoRow;
		}
		else {
			parent.assign(ontoRow.begin(), ontoRow.end() - 1);
			at = ontoRow.back();
		}
	}

	if (said.StartsWith(kSelectedDragMark)) {
		std::vector<size_t> from;
		if (ibSelectedRowFromText(said.Mid(kSelectedDragMark.length()), from))
			MoveFieldSetRow(from, parent, at);
		return;
	}
	// ANYTHING ELSE IS A FIELD FROM THE TREE — asked of the tree for the row it remembers dragging, as
	// the double-click asks it for the row clicked (its text is a stub — settingsFieldTree.cpp).
	ibValueCompositionField* field = m_fieldSource && page.m_sourceTree != nullptr
		? ibSettingsFieldTree::FieldAt(page.m_sourceTree, m_fieldSource->GetDragItem()) : nullptr;
	if (field != nullptr)
		InsertFieldSetRow(ibSelectedFieldDescription::Field(field->GetPath()), parent, at);
}

// (⭐ NO "AUTO" HANDLER. The switch it served said "take the fields from above" — and under adding,
//  what a node states is ALWAYS on top of what is above it, so there is no other mode to switch to.
//  Its old body had to guess what "turning it off" should start from, which is a question that no
//  longer exists.)

void ibComposerSettingsPanel::ReloadFieldSets(const std::vector<size_t>& select)
{
	if (m_selectedPage.m_model == nullptr || m_selectedPage.m_view == nullptr)
		return;
	// ⚠ DROP THE SELECTION FIRST — a rebuild clears the view's state, and a selection left pointing
	// into what was there is the control's "invalid item in selection" assertion (ReloadStructure).
	m_selectedPage.m_view->UnselectAll();
	m_selectedPage.m_model->Rebuild();

	// ⚠ EVERY GROUP IS OPENED, on the next turn of the event loop: a row the view has not fetched yet
	// does not open, and a field added into a closed group reads as a field that was not added.
	// Parent before child — a child does not exist for the view until its parent is open.
	CallAfter([this, select] {
		ibSelectedListModel* model = m_selectedPage.m_model.get();
		ibDataViewCtrl* view = m_selectedPage.m_view;
		if (model == nullptr || view == nullptr)
			return;
		std::function<void(const ibDataViewItem&)> openAll = [&](const ibDataViewItem& parent) {
			ibDataViewItemArray children;
			model->GetFirstFetch(parent, ibDataViewItem(), -1, children);
			for (const ibDataViewItem& child : children) {
				if (!child.IsContainer())
					continue;
				view->Expand(child);
				openAll(child);
			}
		};
		openAll(ibDataViewItem());

		const ibDataViewItem row = model->ItemForRow(select);
		if (row.IsOk()) {
			view->Select(row);
			view->EnsureVisible(row);
		}
	});
}

// RIGHT-CLICK — the toolbar's verbs, and the same handlers. On a row the verbs act on it; on the empty
// space below the rows the cursor is let go, so whatever is added lands at the end of the table.
void ibComposerSettingsPanel::OnFieldSetContextMenu(ibDataViewEvent& event)
{
	ibFieldSetPage& page = m_selectedPage;
	if (m_readOnly || page.m_view == nullptr)   // view only — see OnParameterContextMenu
		return;
	if (event.GetItem().IsOk())
		page.m_view->Select(event.GetItem());
	else
		page.m_view->UnselectAll();
	const bool onRow = !SelectedFieldSetRow().empty();
	const std::vector<ibSelectedFieldDescription>* fields = CurrentFieldSet();

	ibMenu menu;
	ibAppendCmd(menu, ID_SELECTED_ADD, _("Add field"), wxASCII_STR(wxART_NEW), this);
	ibAppendCmd(menu, ID_SELECTED_GROUP, _("Add group"), wxASCII_STR(wxART_NEW_DIR), this);
	// 🛑 One `Auto` is all it can mean — greyed while there is one, as the last variant's Delete is.
	ibAppendCmd(menu, ID_SELECTED_AUTO, _("Add \"Auto\""), wxASCII_STR(wxART_GO_DIR_UP), this)
		->Enable(fields != nullptr && !ibSelectedInherits(*fields));
	ibAppendCmd(menu, ID_SELECTED_REMOVE, _("Delete"), wxASCII_STR(wxART_DELETE), this)->Enable(onRow);
	ibAppendCmd(menu, ID_SELECTED_COPY, _("Copy"), wxASCII_STR(wxART_COPY), this)->Enable(onRow);
	menu.AppendSeparator();
	ibAppendCmd(menu, ID_SELECTED_UP, _("Move up"), wxASCII_STR(wxART_GO_UP), this)->Enable(onRow);
	ibAppendCmd(menu, ID_SELECTED_DOWN, _("Move down"), wxASCII_STR(wxART_GO_DOWN), this)->Enable(onRow);

	menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { OnFieldSetAdd(); }, ID_SELECTED_ADD);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { OnFieldSetGroup(); }, ID_SELECTED_GROUP);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { OnFieldSetAuto(); }, ID_SELECTED_AUTO);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { OnFieldSetRemove(); }, ID_SELECTED_REMOVE);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { OnFieldSetCopy(); }, ID_SELECTED_COPY);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { MoveFieldSetRow(-1); }, ID_SELECTED_UP);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { MoveFieldSetRow(+1); }, ID_SELECTED_DOWN);
	page.m_view->PopupMenu(&menu);   // on the view: an ib menu shows over an ib window, the panel is native
}

void ibComposerSettingsPanel::OnGroupingFieldAdd(wxCommandEvent&)
{
	ibLevelDescription* level = m_groupingModel != nullptr ? m_groupingModel->Level() : nullptr;
	if (level == nullptr) {
		// SAID, NOT IGNORED: the page is only about a grouping, and pressing its button on the
		// report is a reasonable thing to try.
		ibMessageBox(_("Select a grouping in the structure above: these are the fields IT groups by."),
			_("Data composer settings"), wxOK | wxICON_INFORMATION, this);
		return;
	}
	ibValueCompositionField* field = ChooseStructureField(this);
	if (field == nullptr)
		return;   // closed without picking
	level->m_settings.m_group.m_lines.push_back({ field->GetPath(), ibQueryDimUnfold::Elements });
	MarkSettingsTouched();
	RefreshStructureText();
	ReloadGrouping();
}

void ibComposerSettingsPanel::AddGroupingFieldFromTree(const wxTreeItemId& item)
{
	ibLevelDescription* level = m_groupingModel != nullptr ? m_groupingModel->Level() : nullptr;
	if (m_readOnly || level == nullptr || m_groupingFieldTree == nullptr || !item.IsOk())
		return;
	ibValueCompositionField* field = ibSettingsFieldTree::FieldAt(m_groupingFieldTree, item);
	if (field == nullptr)
		return;   // a reference row unfolds instead of being taken
	level->m_settings.m_group.m_lines.push_back({ field->GetPath(), ibQueryDimUnfold::Elements });
	MarkSettingsTouched();
	RefreshStructureText();
	ReloadGrouping((int)level->m_settings.m_group.m_lines.size() - 1);
}

void ibComposerSettingsPanel::OnGroupingFieldRemove(wxCommandEvent&)
{
	ibLevelDescription* level = m_groupingModel != nullptr ? m_groupingModel->Level() : nullptr;
	const int at = SelectedGroupingField();
	if (level == nullptr || at == wxNOT_FOUND || (size_t)at >= level->m_settings.m_group.m_lines.size())
		return;
	level->m_settings.m_group.m_lines.erase(level->m_settings.m_group.m_lines.begin() + at);
	MarkSettingsTouched();
	RefreshStructureText();
	ReloadGrouping();
}

void ibComposerSettingsPanel::MoveGroupingField(int delta)
{
	ibLevelDescription* level = m_groupingModel != nullptr ? m_groupingModel->Level() : nullptr;
	const int at = SelectedGroupingField();
	if (level == nullptr || at == wxNOT_FOUND || (size_t)at >= level->m_settings.m_group.m_lines.size())
		return;
	const int target = at + delta;
	if (target < 0 || (size_t)target >= level->m_settings.m_group.m_lines.size())
		return;
	std::swap(level->m_settings.m_group.m_lines[at], level->m_settings.m_group.m_lines[target]);
	MarkSettingsTouched();
	RefreshStructureText();
	ReloadGrouping(target);
}

int ibComposerSettingsPanel::SelectedGroupingField() const
{
	if (m_groupingView == nullptr || m_groupingModel == nullptr)
		return wxNOT_FOUND;
	const ibDataViewItem row = m_groupingView->GetSelection();
	return row.IsOk() ? m_groupingModel->RowAt(row) : wxNOT_FOUND;
}

// THE TREE'S "Field" COLUMN SHOWS A LEVEL'S ELEMENTS, so it is refreshed when they change — and
// only then. Refreshing it costs the whole view its expanded state, so it is not something to do
// on the way past.
void ibComposerSettingsPanel::RefreshStructureText()
{
	if (m_structureModel == nullptr || m_structureView == nullptr)
		return;
	m_structureView->Refresh();
}

// SHOW THE GROUPING PAGE ONLY WHERE THERE IS A GROUPING. Taken off the notebook and put back at
// the front, rather than greyed: an empty page invites a click that can do nothing.
void ibComposerSettingsPanel::SyncGroupingPage()
{
	if (m_settingsTabs == nullptr || m_groupingPage == nullptr)
		return;

	// …AND THE DETAIL RECORDS ARE NOT ONE. That level groups by nothing by construction — a page
	// listing the fields it groups by would be a page that can only ever be empty, and the one verb
	// on it (add a field) would turn the rows back into a heading behind the author's back.
	// ⚠ AND THIS ONE ASKS THE KIND, not `IsDetailRecords()` — the ONE place where the two differ on
	// purpose. A level somebody just added has no fields yet, so it IS the records to the engine;
	// hiding its grouping page would leave nowhere to type the first field, and the level could
	// never stop being the records. The page goes only for a node DECLARED as records, which is a
	// decision, not an empty list.
	const ibLevelDescription* level = CurrentLevel();
	const bool wanted = level != nullptr && level->m_kind != ibCompositionLevelKind::Details;
	size_t at = m_settingsTabs->GetPageCount();
	for (size_t i = 0; i < m_settingsTabs->GetPageCount(); ++i)
		if (m_settingsTabs->GetPage(i) == m_groupingPage) { at = i; break; }
	const bool shown = at < m_settingsTabs->GetPageCount();

	if (wanted == shown)
		return;
	if (wanted) {
		m_settingsTabs->InsertPage(0, m_groupingPage, _("Grouping"), true, ibSettingsTabArt(ibSettingsTab::Grouping));
		m_groupingPage->Show();
	}
	else {
		m_settingsTabs->RemovePage(at);   // REMOVE, not Delete — the page is ours and comes back
		m_groupingPage->Hide();
	}
}

// SHOW THE READER'S PARAMETERS ONLY AT THE ROOT — the same shape as the grouping page above, and for
// the same reason: a page that can do nothing where it stands invites a click that does nothing.
//
// A parameter is the COMPOSITION's: it is put into the query once and every output reads through it.
// So the page belongs to the report row and to no node under it.
void ibComposerSettingsPanel::SyncParameterPage()
{
	if (m_settingsTabs == nullptr || m_readerParameterPage == nullptr)
		return;

	const bool anyForReader = std::any_of(m_edited.m_parameters.begin(), m_edited.m_parameters.end(),
		[](const ibParameterDescription& parameter) { return parameter.m_userSettable; });
	const bool wanted = anyForReader && m_currentNode.IsReport();

	size_t at = m_settingsTabs->GetPageCount();
	for (size_t i = 0; i < m_settingsTabs->GetPageCount(); ++i)
		if (m_settingsTabs->GetPage(i) == m_readerParameterPage) { at = i; break; }
	const bool shown = at < m_settingsTabs->GetPageCount();

	if (wanted == shown)
		return;
	if (wanted) {
		m_settingsTabs->InsertPage(0, m_readerParameterPage, _("Parameters"), true, ibSettingsTabArt(ibSettingsTab::Parameters));
		m_readerParameterPage->Show();
		if (m_parameterModel != nullptr)
			m_parameterModel->ResetFromList();
	}
	else {
		m_settingsTabs->RemovePage(at);   // REMOVE, not Delete — the page is ours and comes back
		m_readerParameterPage->Hide();
	}
}

void ibComposerSettingsPanel::ReloadGrouping(int select)
{
	SyncGroupingPage();
	SyncParameterPage();
	ReloadFilterFields();
	if (m_groupingModel == nullptr || m_groupingView == nullptr)
		return;
	m_groupingModel->Rebuild();
	// ⚠ AND NOT THE STRUCTURE TREE. Rebuilding it clears the view — every node collapses and the
	// row that was just clicked stops responding, which is what "clicking a grouping folds it and
	// nothing works" was. The tree is rebuilt where its CONTENT changed (a field added, removed or
	// renamed), not on the way through a selection.
	if (select == wxNOT_FOUND)
		return;
	const ibDataViewItem row = m_groupingModel->ItemForRow((size_t)select);
	if (row.IsOk())
		m_groupingView->Select(row);
}

// THE SETTINGS OF THE SELECTED NODE — the platform's own editors, embedded. Selected fields /
// Filter / Sort, each with the field list on ITS left, shared by all of them: switching Sort to
// Filter changes what is on the right, never the list of fields on the left.
//
// Grouping is NOT among the pages asked for: the structure tree above is the composition's
// grouping, and a second ladder inside the panel would be the same setting edited in two places
// on one screen.
wxWindow* ibComposerSettingsPanel::BuildSettingsPane(wxWindow* parent)
{
	ibPanel* pane = new ibPanel(parent);
	wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);

	m_settingsHeader = new ibStaticText(pane, wxID_ANY, wxEmptyString);
	sizer->Add(m_settingsHeader, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(4));

	// ⭐⭐ THE TWO SHARED EDITORS, over THIS window's buffer. Not the dynamic list's settings
	// window with some tabs switched off — that made a composition a case of a table model, which
	// it is not, and the cast that got it in there was the proof (Max, 2026-08-20: "two different
	// worlds").
	ibNotebook* tabs = m_settingsTabs = new ibNotebook(pane, wxID_ANY);
	ibStyleSettingsTabs(tabs);

	// ⭐ THE GROUPING'S OWN FIELDS — first, because it is what a grouping IS before it is anything
	// else: it may be made of SEVERAL elements (Max), grouped by their tuple, and this is where
	// that list is composed.
	//
	// ⚠ AND IT IS SHOWN ONLY ON A GROUPING. On the report and on an output the page has nothing to
	// hold — "what grouping could there be here" (Max) — so it is taken off the notebook rather
	// than left standing empty, which reads as a page that is broken.
	m_groupingPage = BuildGroupingPage(tabs);
	tabs->AddPage(m_groupingPage, _("Grouping"), true, ibSettingsTabArt(ibSettingsTab::Grouping));

	// ⭐⭐ …AND THE READER'S PARAMETERS, HERE — beside the selected fields and the filter, because a
	// value the reader fills in is one of the things they SET, exactly like those. It stands FIRST of
	// them: what the report is asked for comes before how it is arranged.
	//
	// ⚠ ONLY AT THE ROOT, and only when the author offered anything. A parameter belongs to the
	// COMPOSITION — it goes into the query once, for every output at once — so it is not a page a
	// node has; and with nothing marked "For user" there is nothing to ask about, so the tab is not
	// there at all (Max, 2026-08-29). Put on and taken off by SyncParameterPage, like the grouping.
	if (m_readerRoad) {
		m_readerParameterPage = BuildParameterPage(tabs, /*forReader*/true);
		m_readerParameterPage->Hide();   // SyncParameterPage puts it on where it belongs
	}

	// ⭐⭐ WHAT THIS NODE SHOWS — ONE PAGE, AND THE ONLY ONE THERE EVER SHOULD HAVE BEEN.
	//
	// There were two, "Available" and "Selected", and the objection to them was right the first time:
	// two nearly identical lists, and the person has to work out which they meant. It was answered by
	// explaining the difference instead of removing it. The difference does not survive the question
	// "what does a person want to say here" (Max, 2026-08-24: "available tells us nothing, it is the
	// same thing understood in a harder way") — they want to say which fields they want to see, and
	// that is this list. `ibDataComposer::SelectedFor(output[, level])` builds the query's SELECT out
	// of it, piling the composition's, the output's and the node's own together.
	//
	// The other page said what MAY be reached, had no reader on the run path at all, and cost a
	// parameter on every verb of this window to tell the two apart.
	tabs->AddPage(BuildFieldSetPage(tabs), _("Selected fields"), false, ibSettingsTabArt(ibSettingsTab::SelectedFields));

	m_filterEditor = new ibFilterEditor(tabs, &EditedSettings().m_filter, m_fieldSource.get());
	tabs->AddPage(m_filterEditor, _("Filter"), false, ibSettingsTabArt(ibSettingsTab::Filter));
	m_sortEditor = new ibSortEditor(tabs, &EditedSettings().m_sort, m_fieldSource.get());
	tabs->AddPage(m_sortEditor, _("Sort"), false, ibSettingsTabArt(ibSettingsTab::Sort));
	// ⭐ …AND WHAT STANDS OUT, WHEN — the conditional appearance, a part of the setting like the filter (Max,
	// 2026-09-30), on the report and on every node.
	m_conditionalAppearanceEditor = new ibConditionalAppearanceEditor(tabs,
		&EditedSettings().m_conditionalAppearance, m_fieldSource.get(), [this] { return GetEditedMetaData(); });
	tabs->AddPage(m_conditionalAppearanceEditor, _("Conditional appearance"), false,
		ibSettingsTabArt(ibSettingsTab::ConditionalAppearance));
	// ⭐ …AND HOW THE REPORT BEHAVES — its theme, its heading (Max, 2026-09-29: "after Sort a tab appears").
	// Pointed at the storey selected as the two before it are; a grouping lists only what it can hold.
	m_outputParametersEditor = new ibOutputParametersEditor(tabs, &EditedSettings().m_outputParameters,
		ibOutputParameterScope::Report, [this] { return GetEditedMetaData(); });
	tabs->AddPage(m_outputParametersEditor, _("Other settings"), false,
		ibSettingsTabArt(ibSettingsTab::OtherSettings));

	// ⭐ THESE TWO EDIT A BUFFER, so nothing they do reaches the composition until this window is
	// accepted — but the CHANGE is a fact the moment it is made (Max, 2026-08-20: "we changed the
	// value, we do not have to press OK"). So they say so as it happens, and the buffer landing at
	// commit is gated on the same fact: a tab opened and closed without touching anything writes
	// nothing and announces nothing.
	//
	// ⚠ Wired from HERE, not inside the editors: they are shared with the list's world, which is
	// left exactly as it was — an editor nobody wired behaves as it always did.
	m_filterEditor->SetOnChanged([this] { MarkSettingsTouched(); });
	// ⭐ WHOSE WINDOW THIS IS — the same question the list's panel asks, and the same answer: a
	// setting handed in means a reader, and an inaccessible line is hidden from them.
	m_filterEditor->SetAuthoring(!m_readerRoad);
	m_sortEditor->SetOnChanged([this] { MarkSettingsTouched(); });
	m_outputParametersEditor->SetOnChanged([this] { MarkSettingsTouched(); });
	m_conditionalAppearanceEditor->SetOnChanged([this] { MarkSettingsTouched(); });
	sizer->Add(tabs, 1, wxEXPAND);

	pane->SetSizer(sizer);
	return pane;
}

// ⭐⭐ THE FIELDS PAGE — every field the query reads, and what it is. Nothing here has to be filled in:
// the rows come from the text, the title from the name, the type from the query. A person overrules one
// field at a time, and what they said is the whole of what is kept.
//
// The columns stand ONE UNDER ANOTHER — the field on its line, its title under it — so a row grows down
// instead of sideways (Max, 2026-09-29): the table control's vertical group, the same one a form's table
// stacks its columns with.
wxWindow* ibComposerSettingsPanel::BuildFieldPage(wxWindow* parent)
{
	ibPanel* page = new ibPanel(parent);
	wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);

	m_fieldView = new ibDataViewCtrl(page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxDV_ROW_LINES | wxDV_SINGLE);
	ibStyleSettingsGrid(m_fieldView);
	m_fieldModel = new ibFieldModel([this] { return &m_fieldList; },
	                                [this] { return &m_edited.m_selects; },
	                                [this] { return GetEditedMetaData(); },
	                                [this] { OnFieldDescribed(); });
	m_fieldView->AssociateModel(m_fieldModel.get());

	// TWO LINES A FIELD (Max, 2026-09-29): the field and what it IS on the first — its name, type, role and
	// appearance side by side — and under them what a reader sees, its title, the whole width.
	//
	// ⚠ THE LINES LINE UP BY PLACE. The table gives the first column of every line of a stack one width, the
	// second another — so the tick and the empty cell above it are both the tick's width, and the name and the
	// title start at one line. (A name alone over tick + title gave the tick the name's width: it grew to half
	// the screen whenever the table was stretched.)
	ibDataViewColumnGroup* lines = new ibDataViewColumnGroup(wxEmptyString, ibColumnGroupVertical, wxALIGN_LEFT);
	m_fieldView->GetRootColumnGroup()->AppendGroup(lines);

	ibDataViewColumnGroup* is = new ibDataViewColumnGroup(wxEmptyString, ibColumnGroupHorizontal, wxALIGN_LEFT);
	lines->AppendGroup(is);
	is->AppendColumn(new ibDataViewColumn(wxEmptyString,
		new ibDataViewTextRenderer(), ibFieldModel::kColBlank, FromDIP(24), wxAlignment::wxALIGN_CENTER));
	// The field's NAME — what the query's SELECT calls it, shown only: the fields are the query's, and a new name
	// is a new query (Max, 2026-09-29: "the query drives them, and when you change the query they are worked out
	// again").
	is->AppendColumn(new ibDataViewColumn(_("Field"),
		new ibDataViewTextRenderer(), ibFieldModel::kColName, FromDIP(256), wxAlignment::wxALIGN_LEFT));
	// WHAT IT HOLDS — the query's, shown only.
	is->AppendColumn(new ibDataViewColumn(_("Type"),
		new ibDataViewTextRenderer(), ibFieldModel::kColType, FromDIP(200), wxAlignment::wxALIGN_LEFT));
	// WHAT IT IS IN A BALANCE — the source's until somebody picks another: the period a balance is taken at, the
	// dimensions it is kept apart by, its opening and its closing. The quick list in the cell, and "..." for the
	// ROLE EDITOR — the one window a role is set in, the query constructor's too.
	is->AppendColumn(new ibDataViewColumn(_("Role"),
		new queryctor::ibExpressionCellRenderer(
			[]() -> wxArrayString { return ibFieldModel::RoleChoices(); },
			[this](wxString& text) -> bool { return EditFieldRole(text); }, wxDATAVIEW_CELL_EDITABLE),
		ibFieldModel::kColRole, FromDIP(200), wxAlignment::wxALIGN_LEFT));
	// …AND HOW IT IS SHOWN — what its appearance sets, and "..." for the appearance window: the platform's
	// parameters, each ticked and given a value. Not typed into.
	is->AppendColumn(new ibDataViewColumn(_("Appearance"),
		new ibTextWithDotsRenderer(this, [this](wxString& text) -> bool { return EditFieldAppearance(text); },
			/*typed*/ false),
		ibFieldModel::kColAppearance, FromDIP(200), wxAlignment::wxALIGN_LEFT));

	ibDataViewColumnGroup* title = new ibDataViewColumnGroup(wxEmptyString, ibColumnGroupHorizontal, wxALIGN_LEFT);
	lines->AppendGroup(title);
	// THE TITLE IS EDITED — ticked, it is the person's (open); unticked, it generates itself (greyed, closed) (Max,
	// 2026-09-29).
	title->AppendColumn(new ibDataViewColumn(wxEmptyString,
		new ibDataViewToggleRenderer(ibDataViewToggleRenderer::GetDefaultType(), wxDATAVIEW_CELL_ACTIVATABLE),
		ibFieldModel::kColOwnTitle, FromDIP(24), wxAlignment::wxALIGN_CENTER));
	// Typed in the cell for the language in force; the "..." opens every language at once. The last of its line,
	// so it takes the width the line above has.
	title->AppendColumn(new ibDataViewColumn(_("Title"),
		new ibTextWithDotsRenderer(this, [this](wxString& text) -> bool { return EditFieldTitle(text); }),
		ibFieldModel::kColTitle, FromDIP(256), wxAlignment::wxALIGN_LEFT));

	// A DOUBLE-CLICK (or Enter) EDITS THE CELL under the cursor — the same gesture the settings grids use.
	m_fieldView->Bind(ibEVT_DATAVIEW_ITEM_ACTIVATED, [this](ibDataViewEvent& e) {
		if (m_fieldView != nullptr)
			m_fieldView->EditItem(e.GetItem(), e.GetDataViewColumn());
		e.Skip();
	});

	sizer->Add(m_fieldView, 1, wxALL | wxEXPAND, FromDIP(4));
	page->SetSizer(sizer);
	return page;
}

// THE "..." BEHIND A TITLE — every language of it at once, in the window every caption opens. What it
// writes goes straight into the field's entry; the cell then commits the language in force, which the
// window has already written.
bool ibComposerSettingsPanel::EditFieldTitle(wxString& text)
{
	const int row = ibSelectedRow(m_fieldView);
	if (row == wxNOT_FOUND || m_fieldModel == nullptr)
		return false;

	// A GENERATED TITLE OPENS AS ITSELF — what the cell showed, in the language in force.
	const ibFieldDescription* said = m_fieldModel->Said(row);
	const ibTranslateString before(said != nullptr && said->m_useTitle ? said->m_title : ibString(text));
	ibDialogTranslateConstructor dialog(this, _("Title"), before, GetEditedMetaData(), m_readOnly);
	if (dialog.ShowModal() != wxID_OK)
		return false;
	const ibTranslateString after = dialog.GetTranslate();
	if (after == before)
		return false;

	ibFieldDescription* entry = m_fieldModel->EntryToWrite(row);
	if (entry == nullptr)
		return false;
	// Every language emptied gives the title back — the door's own rule (SayTitle).
	entry->SayTitle(after.GetRawText());
	text = ibTitleShown(m_edited.m_selects, *m_fieldModel->FieldAt(row));
	OnFieldDescribed();
	return true;
}

// THE "..." BEHIND A ROLE — the role editor (ibEditBalanceRole), the window the query constructor opens too. "As
// its source says" gives the field back to its source; a word is kept as the person's (SayRole) — and a
// period's number with it: a report's query says no roles (the composer drops them), so this is where a report
// numbers its periods (Max, 2026-09-29: "where do I put the 1 here?").
bool ibComposerSettingsPanel::EditFieldRole(wxString& text)
{
	const int row = ibSelectedRow(m_fieldView);
	if (row == wxNOT_FOUND || m_fieldModel == nullptr || m_fieldModel->FieldAt(row) == nullptr)
		return false;
	const ibBalanceRole fromSource = m_fieldModel->FieldAt(row)->m_balanceRole;
	const ibFieldDescription* before = m_fieldModel->Said(row);
	bool          said = m_fieldModel->OwnRole(row);
	ibBalanceRole role = m_fieldModel->RoleAt(row);
	int           rank = before != nullptr && before->m_useRole ? before->m_periodRank : 0;
	if (!ibEditBalanceRole(this, said, role, rank, m_readOnly, /*withNumber*/true))
		return false;

	ibFieldDescription* entry = m_fieldModel->EntryToWrite(row);
	if (entry == nullptr)
		return false;
	entry->SayRole(said ? role : fromSource, fromSource, said ? rank : 0);
	ibVariant shown;
	m_fieldModel->GetValueByRow(shown, row, ibFieldModel::kColRole);   // the word, and the number beside it
	text = shown.GetString();
	OnFieldDescribed();
	return true;
}

// THE "..." BEHIND AN APPEARANCE — the appearance window (ibEditAppearance): the platform's parameters, each
// ticked and given a value. What it writes goes straight into the field's entry, as a title's window does.
bool ibComposerSettingsPanel::EditFieldAppearance(wxString& text)
{
	const int row = ibSelectedRow(m_fieldView);
	if (row == wxNOT_FOUND || m_fieldModel == nullptr || m_fieldModel->FieldAt(row) == nullptr)
		return false;
	const ibFieldDescription* said = m_fieldModel->Said(row);
	ibAppearanceDescription appearance = said != nullptr ? said->m_appearance : ibAppearanceDescription();
	if (!ibEditAppearance(this, appearance, GetEditedMetaData(), m_readOnly))
		return false;

	ibFieldDescription* entry = m_fieldModel->EntryToWrite(row);
	if (entry == nullptr)
		return false;
	entry->m_appearance = appearance;
	text = ibAppearanceSummary(appearance);
	OnFieldDescribed();
	return true;
}

// A FIELD'S ENTRY WAS WRITTEN — by the cell or by the "..." behind it, one consequence for both.
void ibComposerSettingsPanel::OnFieldDescribed()
{
	MarkModified();
	// A tick changes how the title beside it reads (grey or not) — the row repaints whole.
	if (m_fieldView != nullptr)
		m_fieldView->Refresh();
	// …AND EVERY PICKER READS THE FIELD BY ITS TITLE, so they are re-filled — after the cell has finished
	// committing, not from inside it.
	CallAfter([this] {
		ReloadFields();
		PopulateFieldTree(m_resourceFieldTree);
	});
}

// WHAT THE LEVELS FOLD. A level says "break here"; a resource says "and add this up". The two are
// separate pages because they are separate decisions — the same table folded by warehouse can carry
// a sum of quantity, a count of documents, or both, and changing one has nothing to do with the other.
wxWindow* ibComposerSettingsPanel::BuildResourcePage(wxWindow* parent)
{
	// ⭐ THE SAME LANGUAGE AS THE OUTPUT PAGE (2026-08-19): a splitter between the two halves, and a
	// TOOLBAR over the list that is being built. The column of ">" / "<" / "..." buttons floating in
	// the middle was the odd one out in this window — it read as three unlabelled arrows between two
	// panes, and it fixed the proportion of those panes at exactly half and half.
	ibSplitterWindow* split = new ibSplitterWindow(parent, wxID_ANY,
		wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_3DSASH);
	split->SetMinimumPaneSize(FromDIP(140));

	// ---- LEFT: the fields this composition offers ----------------------------
	// Resources carry their own field list because they are their own screen; the Output page's
	// fields live in ITS lower area, shared by its sections.
	ibPanel* leftPane = new ibPanel(split);
	wxBoxSizer* left = new wxBoxSizer(wxVERTICAL);
	left->Add(new ibStaticText(leftPane, wxID_ANY, _("Available fields")), 0, wxALL, FromDIP(4));
	m_resourceFieldTree = CreateFieldTree(leftPane);
	left->Add(m_resourceFieldTree, 1, wxLEFT | wxRIGHT | wxBOTTOM | wxEXPAND, FromDIP(4));
	leftPane->SetSizer(left);

	// ---- RIGHT: what is folded, and the verbs that build it ------------------
	ibPanel* rightPane = new ibPanel(split);
	wxBoxSizer* right = new wxBoxSizer(wxVERTICAL);

	ibAuiToolBar* bar = m_resourceBar = new ibAuiToolBar(rightPane, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		ibAUI_TB_HORIZONTAL);
	bar->SetToolBitmapSize(FromDIP(wxSize(16, 16)));
	// ⭐ NO AGGREGATE CHOOSER ON THE BAR ANY MORE. Adding a field now lands the FIRST aggregate the
	// engine admits for its type — `SUM(Amount)`, `COUNT(Description)` — and the choice of which one
	// lives in the row's Expression cell, where the answer is about that row. A chooser on the
	// toolbar was a second place stating what a type may be folded by, one gesture away from the
	// cell that states it properly.
	bar->AddTool(ID_RESOURCE_ADD, _("Add"),
		ibSettingsArt(wxASCII_STR(wxART_NEW), this), _("Add resource"));
	// The way out of the ready list, for the row under the cursor — the same editor the cell's "..."
	// opens, reachable without entering the cell first.
	bar->AddTool(ID_RESOURCE_EXPR, _("Expression"),
		ibSettingsArt(wxASCII_STR(wxART_EDIT), this), _("Expression..."));
	bar->AddTool(ID_RESOURCE_REMOVE, _("Delete"),
		ibSettingsArt(wxASCII_STR(wxART_DELETE), this), _("Delete resource"));
	bar->Realize();
	right->Add(bar, 0, wxLEFT | wxRIGHT | wxTOP | wxEXPAND, FromDIP(4));

	m_resourceView = new ibDataViewCtrl(rightPane, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxDV_ROW_LINES | wxDV_SINGLE);
	ibStyleSettingsGrid(m_resourceView);
	m_resourceModel = new ibResourceModel([this] { return &m_edited.m_resources; },
	                                      [this] { return ResourceScopeNames(); });
	m_resourceView->AssociateModel(m_resourceModel.get());
	m_resourceView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Field"),
		new ibDataViewTextRenderer(), ibResourceModel::kColField, FromDIP(150), wxAlignment::wxALIGN_LEFT));

	// ⭐ THE SAME CELL THE QUERY CONSTRUCTOR'S TOTALS TAB USES (Max, 2026-08-19: "look at the query
	// constructor"). A resource expression is nearly always one of the calls the engine admits over
	// THIS row's field, so the cell offers those whole — `SUM(Amount)`, `COUNT(Amount)` — and the
	// "..." beside the list opens the full expression editor for everything else: a ratio, a
	// restricted measure, anything the ready calls do not cover. Quick choice and free text side by
	// side, and neither takes the other away.
	//
	// It is the SAME class, not a lookalike: which aggregates fit a type is one answer
	// (`ibQueryAggregatesFor`), and a second cell over it would drift from this one.
	m_resourceView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Expression"),
		new queryctor::ibExpressionCellRenderer(
			[this]() -> wxArrayString { return ResourceChoices(); },
			[this](wxString& text) -> bool { return EditResourceExpression(text); },
			wxDATAVIEW_CELL_EDITABLE),
		ibResourceModel::kColExpression, FromDIP(260), wxAlignment::wxALIGN_LEFT));
	// ⭐ AND WHAT THE FIGURE IS CALLED ON THE REPORT. Empty means "after its argument", which is what
	// `SUM(Amount)` reads as — and the cell is where a person overrules that, instead of discovering
	// a name the engine invented to dodge a collision with a grouping (Max, 2026-08-26).
	// ⛔ NO "ALIAS" COLUMN. A column of the result is NAMED WHERE COLUMNS ARE NAMED — in the selection
	// — and the figure is read back under the name of the field it is a reading of. A second name
	// written beside the resource was a duplicate of that one, and duplicates drift the day somebody
	// renames the field (Max, 2026-08-27, on the same column in the query constructor and then here).
	//
	// ⚠ The stored alias is untouched: `ibResourceDescription::m_alias` still travels as `AS name`,
	// so a report that has one keeps it and keeps working. What is gone is the second door to it.
	// ⭐⭐ …AND OVER WHICH GROUPING IT IS COMPUTED — the reason all of this was built. A resource
	// normally folds by the ladder and means one figure per heading; named a grouping, it is computed
	// there and stays constant inside it, which is how a share gets its denominator and how a group
	// reads its neighbour's total.
	//
	// The choices are THIS composition's own groupings, so nothing can be named that the report does
	// not declare — and picking is one gesture, as everywhere else in this window.
	// THE SAME PICKER THE CONSTRUCTOR USES — the ticked tree, where a separator is a node and its
	// levels hang inside it. A dropdown was the first shape of this cell and it was wrong for the
	// question: choosing an area is choosing PLACES, possibly several, and a flat list can neither
	// show where a level lives nor let two be marked (Max, 2026-08-27).
	m_resourceView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Computed over"),
		new queryctor::ibExpressionCellRenderer(
			[this]() -> wxArrayString { return ResourceScopeChoices(); },
			[this](wxString& text) -> bool {
				return ibPickGroupingScope(this, ResourceScopeNames(), ResourceScopeSeparators(), text);
			},
			wxDATAVIEW_CELL_EDITABLE),
		ibResourceModel::kColScope, FromDIP(160), wxAlignment::wxALIGN_LEFT));
	// ⭐⭐ A RESOURCE IS ONE OF THE TEXTS THAT DECLARE PARAMETERS — `COUNT(Date) * &Rate` — so the
	// parameters follow it exactly as they follow the query body (ibSyncParameters). Typed straight
	// into the cell, nothing was re-reading them and the row never appeared (Max, 2026-08-29: "when I
	// enter a parameter in a resource, no synchronisation happens").
	//
	// ⚠ QUEUED, because this event is sent BEFORE the model is written: reading the description here
	// would ask about the text before the one just typed (the same order the parameter page's own
	// check had to be written around).
	m_resourceView->Bind(ibEVT_DATAVIEW_ITEM_EDITING_DONE, [this](ibDataViewEvent& event) {
		event.Skip();
		if (event.IsEditCancelled())
			return;
		CallAfter([this] {
			ibSyncParameters(m_edited, ibQueryLexer::ParamNames);
			ReloadParameters();
			});
		});

	right->Add(m_resourceView, 1, wxALL | wxEXPAND, FromDIP(4));
	rightPane->SetSizer(right);

	// The list of fields is long and the list of resources is short — but which of them wants the
	// room is the user's business, so the sash is only a starting point.
	split->SplitVertically(leftPane, rightPane, FromDIP(260));
	return split;
}


// THE PARAMETERS PAGE — what the query asks for, and how each one behaves.
//
// The list follows the TEXT: writing `&Period` puts Period here the moment the query is applied.
// A parameter can also be added by hand — for a shared module to read, or because the text is still
// being written — and only a hand-made one can be renamed or removed here (an auto one is named by
// the query, and removing it would last exactly until the next re-parse).
// ⭐⭐ TWO PAGES, ONE PAGE BUILDER. The AUTHOR declares parameters — their name, type, expression and
// who fills each one in; the READER fills in the ones offered to them, and has no business with the
// other four columns or with adding and removing rows. Same grid, same cell, same description: what
// differs is which rows are shown and how much of each (Max, 2026-08-28: "when you mark a setting
// for the user, a Parameters tab appears last, and there you set the value — its presentation and
// its value").
wxWindow* ibComposerSettingsPanel::BuildParameterPage(wxWindow* parent, bool forReader)
{
	ibPanel* panel = new ibPanel(parent);
	wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);

	if (!forReader) {
		ibAuiToolBar* bar = m_parameterBar = new ibAuiToolBar(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
			ibAUI_TB_HORIZONTAL);
		bar->SetToolBitmapSize(FromDIP(wxSize(16, 16)));
		bar->AddTool(ID_PARAM_ADD, _("Add"),
			ibSettingsArt(wxASCII_STR(wxART_NEW), this), _("Add parameter"));
		bar->AddTool(ID_PARAM_REMOVE, _("Delete"),
			ibSettingsArt(wxASCII_STR(wxART_DELETE), this), _("Delete parameter"));
		bar->Realize();
		sizer->Add(bar, 0, wxLEFT | wxRIGHT | wxTOP | wxEXPAND, FromDIP(4));
	}

	m_parameterView = new ibDataViewCtrl(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxDV_ROW_LINES | wxDV_SINGLE);
	ibStyleSettingsGrid(m_parameterView);
	m_parameterModel = new ibParameterModel(
		[this] { return &m_edited.m_parameters; },
		[this]() -> const ibMetaData* { return GetEditedMetaData(); });
	m_parameterModel->ShowOnlyUserSettable(forReader);
	// THE CELL AND THE COLUMN READ THE SAME THING — see the getter below: what is in force for this
	// parameter, materialised for the reader and left as the declaration for the author.
	m_parameterModel->SetValueSource([this](const wxString& name) -> ibValue {
		const ibValue held = ibStoredValue(StoredParameterValue(name), GetEditedMetaData());
		return appData->StudioMode() ? held : ibMaterializePredefinedValue(held, GetEditedMetaData());
		});
	m_parameterModel->SetTypeSource([this](const ibParameterDescription& parameter) { return ibParameterTypeOf(parameter, m_parameterTypes); });
	m_parameterView->AssociateModel(m_parameterModel.get());

	m_parameterView->GetRootColumnGroup()->AppendTextColumn(_("Parameter"), ibParameterModel::kColName,
		wxDATAVIEW_CELL_INERT, FromDIP(170), wxAlignment::wxALIGN_LEFT);
	// ⭐⭐ THE VALUE IS CHOSEN, NOT TYPED. A parameter holds a VALUE of a declared type — a date, a
	// reference — and a text column can only take letters: there was no way to put a reference in at
	// all (Max, 2026-08-28: "and how am I supposed to change it?"). This is the same cell the filter
	// and the sort lines are edited through, told where the row's declared type comes from, so the
	// "…" walks the one route: settle the type, then choose a value of it — which in the studio is
	// the predefined-value form.
	ibRowValueCellRenderer* valueCell = new ibRowValueCellRenderer(this,
		ibComposerFieldChooser(this),
		// ⭐ THE CELL WORKS IN VALUES, THE DESCRIPTION IN NODES — and the pair of doors between them is
		// the same one the runtime uses (ibStoredValue / ibStoreValue). A window is a place where a
		// value is chosen and shown; the store keeps what was written.
		[this](const ibDataViewItem& row) -> ibValue {
			const int at = (m_parameterModel != nullptr) ? m_parameterModel->ParameterAt(row) : wxNOT_FOUND;
			if (at == wxNOT_FOUND || (size_t)at >= m_edited.m_parameters.size())
				return ibValue();

			// ⭐⭐ THE READER'S OWN VALUE WHERE THEY SET ONE, the author's otherwise — the same rule the
			// filter and the sort follow, asked per PARAMETER because that is the grain a person fills
			// them in at.
			const ibValue held = ibStoredValue(
				StoredParameterValue(m_edited.m_parameters[at].m_name), GetEditedMetaData());

			// ⭐⭐ THE READER SEES A VALUE, THE AUTHOR SEES A DECLARATION. What the studio wrote is
			// `CatalogRef.Goods.Chair` — a declaration, and that is exactly what the author should read
			// back. At RUN TIME the same parameter is a DEFAULT somebody may replace, so it is shown as
			// the thing itself, in its ordinary presentation, and changed through the ordinary choice
			// (Max, 2026-08-29: "the runtime digests what the studio set — it sees a predefined value
			// as the default, in a normal presentation, and can change it with its own interface").
			return appData->StudioMode()
				? held : ibMaterializePredefinedValue(held, GetEditedMetaData());
		},
		[this](const ibDataViewItem& row, const ibValue& value) {
			const int at = (m_parameterModel != nullptr) ? m_parameterModel->ParameterAt(row) : wxNOT_FOUND;
			if (at == wxNOT_FOUND || (size_t)at >= m_edited.m_parameters.size())
				return;
			ibStoreValue(WritableParameterValue(m_edited.m_parameters[at].m_name), value);
			MarkSettingsTouched();
		});
	valueCell->SetTypeSource([this](const ibDataViewItem& row) -> ibTypeDescription {
		const int at = (m_parameterModel != nullptr) ? m_parameterModel->ParameterAt(row) : wxNOT_FOUND;
		return (at != wxNOT_FOUND && (size_t)at < m_edited.m_parameters.size())
			? ibParameterTypeOf(m_edited.m_parameters[at], m_parameterTypes) : ibTypeDescription();
	},
		[this]() -> const ibMetaData* { return GetEditedMetaData(); });
	m_parameterView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Value"),
		valueCell, ibParameterModel::kColValue, FromDIP(160), wxAlignment::wxALIGN_LEFT));
	// ⭐ AND THAT IS THE WHOLE OF THE READER'S PAGE: what the parameter is called, and what it holds.
	// The three columns below are the DECLARATION — how the value is worked out, what it may be, and
	// who fills it in — and those are the author's answers, already given.
	if (forReader) {
		sizer->Add(m_parameterView, 1, wxALL | wxEXPAND, FromDIP(4));
		panel->SetSizer(sizer);
		return panel;
	}

	// WHAT THE READER SEES IT CALLED — typed for the language in force, every language behind "...", as a field's title.
	m_parameterView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Title"),
		new ibTextWithDotsRenderer(this,
			[this](wxString& text) -> bool { return EditParameterTitle(text); }),
		ibParameterModel::kColTitle, FromDIP(170), wxAlignment::wxALIGN_LEFT));
	// THE EXPRESSION IS EVALUATED BEFORE THE READ and its result becomes the value — which is why a
	// call into a shared module is legitimate here and a scripted FIELD is not: this runs once.
	// One line in the cell, and "..." opens the same text with room to write it.
	m_parameterView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Expression"),
		new ibTextWithDotsRenderer(this,
			[this](wxString& text) -> bool { return EditParameterExpression(text); }),
		ibParameterModel::kColExpression, FromDIP(200), wxAlignment::wxALIGN_LEFT));
	// THE DECLARED TYPE — what the value is adjusted to. Empty means "whatever the expression
	// produces". Edited through the PRODUCT'S type picker (the same dialog an attribute's Type
	// opens), because "which types may this hold" has one answer and one window.
	m_parameterView->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Type"),
		new ibTextWithDotsRenderer(this,
			[this](wxString& text) -> bool { return EditParameterType(text); }),
		ibParameterModel::kColType, FromDIP(150), wxAlignment::wxALIGN_LEFT));
	// WHO FILLS IT IN — the author, or the person reading the report. Kept as its own column because
	// it is a different question from what the parameter holds.
	m_parameterView->GetRootColumnGroup()->AppendToggleColumn(_("For user"), ibParameterModel::kColUser,
		wxDATAVIEW_CELL_ACTIVATABLE, FromDIP(80), wxAlignment::wxALIGN_CENTER);

	sizer->Add(m_parameterView, 1, wxALL | wxEXPAND, FromDIP(4));
	panel->SetSizer(sizer);

	// ⭐⭐ THE EXPRESSION IS CHECKED WHERE IT IS WRITTEN — when the cell stops being edited, not only
	// on the way out of the window. A person types a name, the focus leaves, and by then it is known
	// whether that name exists; saying so a screen later, when the tab closes, is saying it to
	// somebody who has moved on (Max, 2026-08-28: "the focus leaves — at that moment it should ask
	// me: there is an error, are you sure you want to leave?").
	//
	// It ASKS rather than refuses, like the window's own check: a half-written expression is a
	// legitimate thing to leave behind. "No" puts the person back in the cell they were writing —
	// queued, because the grid is still finishing the edit that brought us here.
	// ⚠⚠ THE TEXT COMES FROM THE EVENT, NOT FROM THE BUFFER. This event is sent BEFORE the model is
	// written (DoHandleEditingDone: the value lands only `if (value && event.IsAllowed())`), so the
	// description still holds the PREVIOUS expression here — checking it there asked about the text
	// before the one just typed, which is the desync. And because the write has not happened yet,
	// refusing is one call: VETO, and nothing was stored. No second edit is started and no queued
	// re-entry into the grid — the event already carries both the answer and the say.
	m_parameterView->Bind(ibEVT_DATAVIEW_ITEM_EDITING_DONE, [this](ibDataViewEvent& event) {
		event.Skip();
		const ibDataViewColumn* column = event.GetDataViewColumn();
		if (column == nullptr || column->GetModelColumn() != ibParameterModel::kColExpression
			|| event.IsEditCancelled())
			return;   // Esc, or another column — nothing was said to check

		wxString complaint;
		if (CheckExpression(event.GetValue().GetString(), complaint, GetEditedMetaData()))
			return;

		// It ASKS rather than refuses, like the window's own check on the way out: a half-written
		// expression is a legitimate thing to leave behind. "No" drops what was typed and the cell
		// keeps the expression it had.
		const int answer = ibMessageBox(
			_("The expression has an error:") + wxT("\n\n") + complaint + wxT("\n\n")
				+ _("Leave it as it is?"),
			_("Data composer settings"), wxYES_NO | wxICON_WARNING, this);
		if (answer != wxYES)
			event.Veto();
		});

	// RIGHT-CLICK OFFERS WHAT THE TOOLBAR OFFERS — every list in this window answers the right hand.
	m_parameterView->Bind(ibEVT_DATAVIEW_ITEM_CONTEXT_MENU, &ibComposerSettingsPanel::OnParameterContextMenu, this);
	m_parameterView->Bind(ibEVT_DATAVIEW_ITEM_ACTIVATED, [this](ibDataViewEvent& e) {
		if (m_parameterView != nullptr)
			m_parameterView->EditItem(e.GetItem(), e.GetDataViewColumn());
		e.Skip();
	});
	// THE TICK AND THE EXPRESSION write through the model (SetValueByRow) and say so here, as the structure's tick does.
	//
	// …AND AN EXPRESSION IS ONE OF THE TEXTS THAT DECLARE PARAMETERS, as a resource is: `GoodsForReport(&From, &To)` has a
	// From and a To to be given (ibSyncParameters). Queued: the rows are read anew, and the grid is still in the middle of one.
	m_parameterView->Bind(ibEVT_DATAVIEW_ITEM_VALUE_CHANGED, [this](ibDataViewEvent& e) {
		MarkSettingsTouched();
		const int idx = m_parameterModel != nullptr ? m_parameterModel->ParameterAt(e.GetItem()) : wxNOT_FOUND;
		if (idx != wxNOT_FOUND && (size_t)idx < m_edited.m_parameters.size()
			&& e.GetDataViewColumn() != nullptr && e.GetDataViewColumn()->GetModelColumn() == ibParameterModel::kColExpression)
			CallAfter([this, name = m_edited.m_parameters[idx].m_name] {
				ibSyncParameters(m_edited, ibQueryLexer::ParamNames);
				ReloadParameters();
				SelectParameter(name);
				});
		e.Skip();
	});

	return panel;
}

// ---------------------------------------------------------------------------
//  Parameter commands
// ---------------------------------------------------------------------------

// ⭐⭐ WHOSE VALUE IS IN FORCE FOR THIS PARAMETER — the reader's where they set one, the author's
// otherwise. Asked per NAME: the author declares them all and offers some, and a person who filled
// in a period said nothing about anything else (Max, 2026-08-29).
//
// ⚠ ON THE AUTHOR'S ROAD THERE IS NO SECOND ANSWER — the composition IS what is being written.
const ibDataNode& ibComposerSettingsPanel::StoredParameterValue(const wxString& name) const
{
	if (m_readerRoad) {
		for (const ibParameterDescription& theirs : EditedSettings().m_parameters)
			if (theirs.m_name.IsSameAs(name, false))
				return theirs.m_value;
	}
	for (const ibParameterDescription& declared : m_edited.m_parameters)
		if (declared.m_name.IsSameAs(name, false))
			return declared.m_value;

	static const ibDataNode s_nothing;
	return s_nothing;
}

// …AND WHERE A NEW VALUE GOES. The reader writes into their own setting — the composition is the
// author's and is not touched on that road — adding the line the first time they fill one in.
ibDataNode& ibComposerSettingsPanel::WritableParameterValue(const wxString& name)
{
	std::vector<ibParameterDescription>& into =
		m_readerRoad ? EditedSettings().m_parameters : m_edited.m_parameters;

	for (ibParameterDescription& parameter : into)
		if (parameter.m_name.IsSameAs(name, false))
			return parameter.m_value;

	ibParameterDescription added;
	added.m_name = name;   // the NAME and the value: what a parameter IS stays with the author
	return into.emplace_back(std::move(added)).m_value;
}

int ibComposerSettingsPanel::SelectedParameter() const
{
	// THROUGH THE MODEL'S OWN MAPPING — the reader's page shows only the parameters offered to them,
	// so the row on screen and the parameter in the description are not the same number there.
	const int row = ibSelectedRow(m_parameterView);
	if (row == wxNOT_FOUND || m_parameterModel == nullptr)
		return row;
	const size_t at = m_parameterModel->IndexAt((unsigned int)row);
	return at == (size_t)-1 ? wxNOT_FOUND : (int)at;
}

void ibComposerSettingsPanel::SelectParameter(const ibString& name)
{
	if (m_parameterView == nullptr || m_parameterModel == nullptr)
		return;
	for (unsigned int row = 0; row < m_parameterModel->GetCount(); ++row) {
		const size_t at = m_parameterModel->IndexAt(row);
		if (at < m_edited.m_parameters.size() && m_edited.m_parameters[at].m_name.IsSameAs(name, false)) {
			m_parameterView->Select(m_parameterModel->GetItem(row));
			return;
		}
	}
}

void ibComposerSettingsPanel::ReloadParameters()
{
	if (m_parameterModel != nullptr)
		m_parameterModel->ResetFromList();
}



// THE "..." BEHIND THE EXPRESSION CELL — the same expression, with room to write it.
//
// A parameter is usually one line (`CurrentDate()`, a call into a shared module), and one line is
// what the cell shows. What does not fit is written here: the SAME text, in a box big enough to read
// it. No field tree, no palette — it is the LANGUAGE, not a query, and the value it produces is what
// the parameter takes (see EvaluateParameters).

// THE TYPE PICKER — the product's own, the same dialog an attribute's Type opens. The cell hands us

// COMPILE AN EXPRESSION AND SAY WHY NOT — the ONE check, used by the editor's OK and by the window's. The translator is
// the server's: the tab the application is on is asked (fetch {Tab, Request: {Kind: Check, Text}}), and its Error is
// the complaint (2026-10-29: `1 + (` was accepted without a word). No tab to ask — nothing is said against it.
bool ibComposerSettingsPanel::CheckExpression(const wxString& expression, wxString& complaint,
	const ibMetaData* metaData)
{
	complaint.clear();
	if (expression.IsEmpty() || metaData == nullptr)
		return true;
	ibProtocolNode request, answer;
	request.SetValue(ibProtocol::ibView::ibComposer::Kind, static_cast<long long>(ibProtocol::ibView::ibComposer::ibRequest::Check))
		.SetValue(ibProtocol::ibView::ibComposer::Text, ibString(expression));
	if (!metaData->Fetch(request, answer))
		return true;
	complaint = answer.GetString(ibProtocol::ibView::ibComposer::Error).ToWxString();
	return complaint.IsEmpty();
}

// EVERY PARAMETER'S EXPRESSION, checked at once — what the window asks before it closes.
//
// ⭐ BECAUSE A CELL CAN BE EDITED WITHOUT OPENING THE EDITOR (Max, 2026-08-19: "if I change the
// expression field by hand, without going into the editor, it should say on the way out that there
// are errors"). The editor's OK guards one expression; this guards the window.
wxString ibComposerSettingsPanel::CheckAllExpressions()
{
	wxString complaints;

	for (size_t i = 0; i < m_edited.m_parameters.size(); ++i) {
		wxString complaint;
		// ⭐ THE OBJECT'S OWN APPLICATION, through the attach chain — NOT the query's SOURCE application. A
		// parameter expression is SCRIPT, and the names it may call are the ones the application
		// this composition lives in declares; where the query reads its rows from is a different
		// question that happens to have the same answer most of the time (Max, 2026-08-21).
		if (CheckExpression(m_edited.m_parameters[i].m_expression, complaint, GetEditedMetaData()))
			continue;
		complaints += m_edited.m_parameters[i].m_name + wxT(": ") + complaint + wxT("\n");
	}
	return complaints;
}
// text only because that is what a cell carries; what is edited is the DECLARATION on the parameter.
bool ibComposerSettingsPanel::EditParameterType(wxString& text)
{
	const int idx = SelectedParameter();
	if (idx == wxNOT_FOUND)
		return false;

	if ((size_t)idx >= m_edited.m_parameters.size())
		return false;
	// ⭐ THE REFERENCE FILTER, as asked (Max, 2026-08-28) — what may stand under it is the tab's to say: the desktop's
	// picker asked its application, and the client has none — the picker asks the tab (Kind Types).
	const ibTypeDescription was = ibParameterTypeOf(m_edited.m_parameters[idx], m_parameterTypes);
	ibTypeDescription declared = was;
	if (!ibShowTypeSelector(this, ibSelectorDataType::ibSelectorDataType_reference, std::vector<ibClassId>(),
			declared, GetEditedMetaData(), /*allowEdit*/true, /*single*/false))
		return false;

	// ⭐ A NEW TYPE BRINGS ITS OWN EMPTY VALUE. What a parameter holds is a value OF its declared type,
	// so the moment the declaration changes the old value belongs to something else. `AdjustValue`
	// already says what a declaration holds when it holds nothing: the empty value of a SINGLE type —
	// the empty reference of that catalog, an empty string — and undefined for a composite one, which
	// is exactly the difference (Max, 2026-08-28). The rule is the product's, not this window's.
	if (declared == was)
		return false;   // the type its place gives, left as it is, is nobody's declaration
	ibStoreValue(m_edited.m_parameters[idx].m_value,
		ibValueTypeDescription::AdjustValue(declared, GetEditedMetaData()));

	m_edited.m_parameters[idx].m_type = declared;
	MarkSettingsTouched();
	ReloadParameters();
	text = ibDescribeTypes(declared, GetEditedMetaData());
	return true;
}

bool ibComposerSettingsPanel::EditParameterTitle(wxString& text)
{
	const int idx = SelectedParameter();
	if (idx == wxNOT_FOUND || (size_t)idx >= m_edited.m_parameters.size())
		return false;
	ibParameterDescription& parameter = m_edited.m_parameters[idx];

	// A NAME READ OUT LOUD OPENS AS ITSELF — what the cell showed, in the language in force.
	const ibTranslateString before(!parameter.m_title.IsEmpty() ? parameter.m_title : ibString(text));
	ibDialogTranslateConstructor dialog(this, _("Title"), before, GetEditedMetaData(), m_readOnly);
	if (dialog.ShowModal() != wxID_OK)
		return false;
	const ibTranslateString after = dialog.GetTranslate();
	if (after == before)
		return false;

	parameter.m_title = after.IsEmpty() ? ibString() : after.GetRawText();
	MarkSettingsTouched();
	text = ibTranslateString(parameter.GetTitle()).GetString();
	return true;
}

bool ibComposerSettingsPanel::EditParameterExpression(wxString& text)
{
	// WHOSE EXPRESSION — asked before the window opens, and kept by its name. Under the window the cell closes, what was typed
	// in it declares its parameters and the rows are read anew: asked afterwards, no row was selected and the text written in
	// the window went nowhere (Max, 2026-12-29).
	const int idx = SelectedParameter();
	if (idx == wxNOT_FOUND || (size_t)idx >= m_edited.m_parameters.size())
		return false;
	const ibString name = m_edited.m_parameters[idx].m_name;

	ibDialog dlg(this, wxID_ANY, _("Expression editor"), wxDefaultPosition, FromDIP(wxSize(620, 380)),
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);

	// THE PRODUCT'S OWN CODE EDITOR, SET UP THE WAY EVERY OTHER ONE IS — the shared font and colour
	// settings and the shared editor settings (line numbers among them), taken from the main frame.
	//
	// ⚠ WITHOUT THOSE TWO CALLS THE EDITOR IS PLAIN TEXT. The highlighting is not built into the
	// control: it styles what it lexes using the colours it was GIVEN, so a bare `new ibCodeEditor`
	// shows black text on white and no line numbers — which is exactly what the first version did
	// (Max: "there is no highlighting here"). Every other place that shows code calls this pair.
	//
	// The module DOCUMENT stays null: it is needed for load / save / syntax-check against a module,
	// none of which a parameter expression has — highlighting needs none of it.
	ibCodeEditor* editor = new ibCodeEditor(nullptr, &dlg, wxID_ANY);
	if (mainFrame != nullptr) {
		editor->SetEditorSettings(mainFrame->GetEditorSettings());
		editor->SetFontColorSettings(mainFrame->GetFontColorSettings());
	}
	editor->SetText(text);

	wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(editor, 1, wxALL | wxEXPAND, FromDIP(6));
	sizer->Add(dlg.CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxALL | wxEXPAND, FromDIP(6));
	dlg.SetSizer(sizer);

	dlg.Bind(wxEVT_INIT_DIALOG, [editor](wxInitDialogEvent& e) { editor->SetFocus(); e.Skip(); });
	// OK COMPILES THE EXPRESSION — the same check the window runs on the way out, so the two cannot
	// disagree about what is valid. A failure keeps this window open on the text that failed.
	// The object's own application — see CheckAllExpressions: a parameter expression is script.
	const ibMetaData* metaData = GetEditedMetaData();
	dlg.Bind(wxEVT_BUTTON, [&dlg, editor, metaData](wxCommandEvent& e) {
		wxString complaint;
		if (!CheckExpression(editor->GetText(), complaint, metaData)) {
			ibMessageBox(complaint, _("Expression editor"), wxOK | wxICON_WARNING, &dlg);
			return;
		}
		dlg.EndModal(wxID_OK);
	}, wxID_OK);


	if (dlg.ShowModal() != wxID_OK)
		return false;
	text = editor->GetText();

	// ⭐⭐ AND THE VALUE IS WRITTEN HERE, not left for the cell to commit (Max, 2026-08-21: "I press
	// OK and the value is not written into the expression").
	//
	// The modal takes the focus, the grid closes the cell editor behind it, and there is then no
	// editor left for the grid to read a value out of — so the text made it back to the caller and
	// no further. The TYPE cell beside this one never had the problem because it writes the
	// declaration itself and only hands the caption back; this one now does the same.
	const auto parameter = std::find_if(m_edited.m_parameters.begin(), m_edited.m_parameters.end(),
		[&name](const ibParameterDescription& other) { return other.m_name.IsSameAs(name, false); });
	if (parameter == m_edited.m_parameters.end())
		return false;
	parameter->m_expression = text;
	ibSyncParameters(m_edited, ibQueryLexer::ParamNames);   // the parameters it names, as after the cell above
	MarkSettingsTouched();
	ReloadParameters();
	SelectParameter(name);
	return true;
}
void ibComposerSettingsPanel::OnParameterContextMenu(ibDataViewEvent& event)
{
	// VIEW ONLY — no menu at all rather than a menu of greyed items: this is the SECOND road to the
	// verbs the toolbar above already refuses, and offering it half-open only invites the click.
	if (m_readOnly)
		return;
	if (m_parameterView != nullptr && event.GetItem().IsOk())
		m_parameterView->Select(event.GetItem());

	const int idx = SelectedParameter();
	// An AUTO parameter cannot be removed here — greyed rather than refusing after the click.
	const bool removable = idx != wxNOT_FOUND && (size_t)idx < m_edited.m_parameters.size()
	                    && !m_edited.m_parameters[idx].m_fromQuery;

	ibMenu menu;
	ibAppendCmd(menu, ID_PARAM_ADD, _("Add parameter"), wxASCII_STR(wxART_NEW), this);
	ibAppendCmd(menu, ID_PARAM_REMOVE, _("Delete parameter"), wxASCII_STR(wxART_DELETE), this)
		->Enable(removable);

	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnParameterAdd(e); }, ID_PARAM_ADD);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnParameterRemove(e); }, ID_PARAM_REMOVE);
	m_parameterView->PopupMenu(&menu);   // on the view: an ib menu shows over an ib window, the panel is native
}
// A HAND-MADE PARAMETER IS NAMED WHEN IT IS ADDED — the name is what the query will refer to, so an
// unnamed row would be a row nothing can use.
void ibComposerSettingsPanel::OnParameterAdd(wxCommandEvent&)
{
	const wxString name = ibGetTextFromUser(_("Parameter name"), _("Add parameter"), wxEmptyString, this);
	if (name.IsEmpty())
		return;

	// A NAME IS TAKEN OR IT IS NOT — the same name twice would be two rows the query cannot tell
	// apart. An existing one is simply selected: that IS what the person asked for.
	std::vector<ibParameterDescription>& parameters = m_edited.m_parameters;
	size_t added = parameters.size();
	for (size_t i = 0; i < parameters.size(); ++i)
		if (parameters[i].m_name.IsSameAs(name, false)) { added = i; break; }
	if (added == parameters.size()) {
		ibParameterDescription parameter;
		parameter.m_name = name;   // hand-made: m_fromQuery stays false, which is what makes it removable
		// ⭐ A NEW PARAMETER IS A STRING — declared from the first moment, so the value cell is usable
		// straight away and the person types into it (Max, 2026-08-28). The LENGTH is not spelled out
		// here: AppendMetaType already answers "String means String(10)" for every type description in
		// the product, so a second statement of it would be a second place to keep in step.
		parameter.m_type.AppendMetaType(ibValueTypes::TYPE_STRING);
		parameters.push_back(std::move(parameter));
		MarkSettingsTouched();
	}

	ReloadParameters();
	if (m_parameterView != nullptr)
		m_parameterView->Select(ibDataViewItem(reinterpret_cast<void*>(added + 1)));
}

void ibComposerSettingsPanel::OnParameterRemove(wxCommandEvent&)
{
	const int idx = SelectedParameter();
	if (idx == wxNOT_FOUND || (size_t)idx >= m_edited.m_parameters.size())
		return;
	// 🛑 AN AUTO PARAMETER IS NOT REMOVED HERE — it is in the query text. Said out loud rather than
	// silently doing nothing, because the row looks exactly like a removable one.
	if (m_edited.m_parameters[idx].m_fromQuery) {
		ibMessageBox(_("This parameter comes from the query text. Remove it from the query instead."),
			_("Parameters"), wxOK | wxICON_INFORMATION, this);
		return;
	}
	m_edited.m_parameters.erase(m_edited.m_parameters.begin() + idx);
	MarkSettingsTouched();
	ReloadParameters();
}
wxWindow* ibComposerSettingsPanel::BuildQueryPage(wxWindow* parent)
{
	ibPanel* panel = new ibPanel(parent);
	wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);

	// ⚠ ASCII ONLY IN UI LITERALS. The file has no BOM, so MSVC reads it as ANSI and a UTF-8 dash
	// arrives on screen as three mojibake characters. Seen live 2026-08-18 on this very label.
	wxBoxSizer* head = new wxBoxSizer(wxHORIZONTAL);
	head->Add(new ibStaticText(panel, wxID_ANY, _("Query text - what the composition reads")),
		0, wxALIGN_CENTER_VERTICAL);
	head->AddStretchSpacer();
	// THE CONSTRUCTOR EDITS THIS VERY TEXT and writes it back — the same door the dynamic list's
	// query tab opens, so a composition is authored with the tool that already exists.
	head->Add(new ibButton(panel, ID_QUERY_BUILD, _("Query constructor")), 0);
	sizer->Add(head, 0, wxALL | wxEXPAND, FromDIP(4));
	// THE SAME STYLED EDITOR the query constructor and the list settings use — SQL lexer, the
	// language's own keyword set, line numbers. A query is query text wherever it is shown, and
	// showing it as grey characters HERE while it is highlighted THERE is one language wearing
	// two faces.
	m_queryText = new ibStyledTextCtrl(panel, wxID_ANY);
	ibStyleQueryText(m_queryText);
	// THE TEXT IS THE DESCRIPTION'S, and there is no second copy of it to fall out of step with.
	m_queryText->SetText(m_edited.m_query);
	// ⭐ BOUND AFTER THE FILL, deliberately: the initial SetText is not somebody typing, and a
	// handler bound before it would report the composition as modified the instant it was opened.
	// No flag is needed to tell the two apart — the order does it.
	m_queryText->Bind(ibEVT_STC_MODIFIED, &ibComposerSettingsPanel::OnQueryTextChanged, this);
	sizer->Add(m_queryText, 1, wxLEFT | wxRIGHT | wxEXPAND, FromDIP(4));

	// THE ENGINE'S OWN WORDS, verbatim — a query that cannot be described cannot be run, and
	// hearing that here, from its author's chair, is the whole point of describing it early.
	m_queryError = new ibStaticText(panel, wxID_ANY, wxEmptyString);
	m_queryError->SetForegroundColour(*wxRED);
	m_queryError->Hide();
	sizer->Add(m_queryError, 0, wxALL | wxEXPAND, FromDIP(4));

	// ⭐ NO "APPLY" BUTTON. It was the second place a query lived: what the editor held and what the
	// composition held were two facts that a button reconciled, and until it was pressed a save wrote
	// the older one. The text now lands as it is typed and is re-read when the typing stops, so there
	// is nothing left for the button to do (Max, 2026-08-20).

	panel->SetSizer(sizer);
	return panel;
}

// ---------------------------------------------------------------------------
//  Fields and levels
// ---------------------------------------------------------------------------

// THE FIELD PICKER, forwarded to the one thing that knows which fields this composition offers.
// The structure pane deliberately has no field tree of its own, so this modal picker IS the way a
// field gets in.
ibValueCompositionField* ibComposerSettingsPanel::ChooseStructureField(wxWindow* parent, const wxString& held)
{
	return m_fieldSource != nullptr ? m_fieldSource->ChooseField(parent != nullptr ? parent : this, held) : nullptr;
}

// See the header for why this is a question and not a list, and why "contains" rather than "is".
bool ibComposerSettingsPanel::StructureFieldIsDated(const wxString& path) const
{
	if (path.IsEmpty())
		return false;   // no field named yet — there is nothing to offer periodicity ON
	for (const ibQueryConstructorField& field : m_fieldList)
		if (field.m_name.IsSameAs(path, false))
			return !field.m_type.IsOk() || field.m_type.ContainType(g_valueDateCLSID);
	// A dot-walk, or a field of a source this window has not read: unknown, so not refused.
	return true;
}

// WHICH FIELDS THIS COMPOSITION OFFERS — its own explorer, which is what its query resolved to.
void ibComposerSettingsPanel::BindFieldSource()
{
	// ⚠ BOTH STATEMENTS ARE GUARDED. The second one used to sit outside the `if` for want of a pair
	// of braces — a null field tree took the source check and then dereferenced anyway.
	if (m_fieldSource == nullptr)
		return;

	// ⭐ THE FIELDS AS THE QUERY GIVES THEM — a FLAT list, which is what a parsed text has to offer.
	// A reference among them still unfolds: what a value may BE is a question about its TYPE, and the
	// tree asks the application that (see SetPlainFields). With no application to ask, the
	// primitive types are all anything can be — which is a smaller window, not a broken one.
	std::vector<ibSettingsPlainField> plain;
	plain.reserve(m_fieldList.size());
	for (const ibQueryConstructorField& field : m_fieldList)
		// NO metaId — a field of a PARSED TEXT stands behind no metaobject attribute, and the type is
		// what says whether it unfolds anyway. wxNOT_FOUND is what "there is no such id" means here.
		// ⭐ What the options of the base take away goes in too, marked: the query keeps the field, the
		// pickers do not show it, and a line already on it is hidden, not dropped.
		// ⭐ …AND IT READS AS ITS TITLE — the one the Fields page sets and the page prints over its column.
		plain.push_back({ field.m_name, wxNOT_FOUND, field.m_type, field.m_available,
			ibTitleShown(m_edited.m_selects, field) });
	m_fieldSource->SetPlainFields(std::move(plain), GetEditedMetaData());
	// ⭐ AND WHICH OF THOSE FIELDS ARE RESOURCES — asked of the composition every time the tree
	// draws, never copied into it. Being a resource is a DECLARATION this window makes on the
	// Resources tab; a list handed over once would be a second copy, and it would still say
	// "attribute" the moment somebody adds one (Max, 2026-08-22).
	m_fieldSource->SetResourceTest([this](const wxString& path) {
		// FROM THE DESCRIPTION — where the resources are declared and saved from. They were read off
		// the running composer, which is filled from the description at a RUN, so before the first
		// one every field answered "not a resource" however many had just been added.
		for (const ibResourceDescription& resource : m_edited.m_resources)
			if (resource.m_path.IsSameAs(path, false))
				return true;
		return false;
	});
	// (⭐ AND NOTHING NARROWS WHAT THE PICKERS OFFER. There used to be a second test here, over the
	//  "available" set: what this node MAY be shown at all. It is gone with the set — the source
	//  offers what it has, and choosing among that is what SELECTED says. A narrowing that only
	//  decided which names a person could type was a rule to maintain, not an answer to anything.)
}

// ACCEPTING WHAT IS ON SCREEN. There is no description to assign anywhere: this window edits one BY
// REFERENCE and has been writing into it all along. What is left is the two things that only exist
// while the window is open — the structure buffer and "which variant is in force" — and landing them
// is what makes the description whole. FALSE = objected to, stay where you are.
bool ibComposerSettingsPanel::CommitSettings()
{
	if (!ValidateEditedSettings())
		return false;

	// ⭐⭐ A SETTING WAS HANDED IN: somebody is configuring THIS run, not writing the report. It is
	// copied into the setting they gave us and the caller decides what that means — the report is
	// left exactly as its author wrote it, and the whole session is undone later by dropping that one
	// setting (Max, 2026-08-23: the gridbox is the other host).
	if (m_readerRoad)
		return true;   // …edited in place all along, and nothing about the report was touched

	// (No node buffers to commit: a level's filter and sort are ON the level, inside the structure
	//  buffer, and they landed there as they were typed.)
	CaptureIntoActiveVariant();
	return true;
}

// THE SAME CHECK THE RUNTIME MAKES. A half-written line raises there; here that exception becomes a
// warning and the window stays open on the offending setting, instead of closing and quietly
// dropping it. Its own function because TWO moments ask it: accepting the window, and LEAVING a
// variant — the second writes nothing to the composition and still must not carry a broken line
// into a variant nobody is looking at any more.
bool ibComposerSettingsPanel::ValidateEditedSettings()
{
	try {
		ibValidateSettings(EditedSettings());
	}
	catch (const ibCoreException& err) {
		ibMessageBox(err.GetErrorDescription(), _("Data composer settings"), wxOK | wxICON_WARNING, this);
		return false;
	}
	return true;
}

// ⭐⭐ WHAT IS ON SCREEN BELONGS TO THE VARIANT IT WAS WRITTEN IN — over the COPY, which is the only
// place this window edits. A variant holds the settings AND the structure, and both are in force
// outside it while it is the active one (that is what "active" means), so landing them is what makes
// them the variant's own.
//
// 🛑 IT USED TO BE ASKED OF THE LIVE COMPOSITION (`CaptureActiveVariant`), which holds what it was
// last told — not what a person has just typed here. And the variants themselves lived there too,
// so adding one wrote it into the composition while this window's copy knew nothing about it: the
// next commit assigned the copy over the composition and the new variant vanished, leaving the list
// showing a row with no variant behind it (Max, 2026-08-24: "a variant with an empty name appears").
void ibComposerSettingsPanel::CaptureIntoActiveVariant()
{
	// ⭐ NOTHING TO CAPTURE. The settings ARE the active variant's and so is the structure — both are
	// handed out by reference (`GetCompositionSettingsDesc`, `Structure`), so the editors and the
	// structure pane have been writing into the variant all along. What stood here copied two things
	// onto themselves (2026-08-24).
	//
	// The function stays because callers speak it — "keep what I edited" is a real thing to say at a
	// variant switch — and because a future variant that is loaded lazily would land exactly here.
}

// RE-READ THE SETTINGS — another variant was activated, so the composition now holds a different
// set and the editors have to start over on it. The SAME m_edited object, so the editors' pointers
// into it stay valid; only its contents are replaced.
void ibComposerSettingsPanel::ReloadSettings()
{
	// 🛑 THE COPY IS NOT RE-READ FROM THE COMPOSITION HERE. It used to be — `m_edited` was assigned
	// the composition's description again — which was right while the composition was the store this
	// window wrote through: a variant switch committed first, so re-reading picked the switch up.
	//
	// It is the copy that holds the variants now, and switching happens IN it (ActivateVariant), so
	// re-reading would throw away everything the person has done since the window opened. What is
	// needed is what this function is FOR: the editors and the structure buffer start again on
	// whatever the copy now has in force.
	// (Nothing to re-read for the structure: it is the cursor's variant's, so moving the cursor
	//  moved it. The editors below are RE-POINTED, because a variant is a separate object: Reload
	//  alone re-read the pointer taken when the window was built, so switching variants left the
	//  filter and sort pages showing the FIRST one's while everything else had moved.)
	if (Structure().empty())
		AddOutput();   // …and a variant nobody authored still gets its output
	if (m_filterEditor != nullptr) m_filterEditor->SetFilter(&EditedSettings().m_filter);
	if (m_sortEditor   != nullptr) m_sortEditor->SetSort(&EditedSettings().m_sort);
	if (m_outputParametersEditor != nullptr)
		m_outputParametersEditor->SetParameters(&EditedSettings().m_outputParameters, ibOutputParameterScope::Report);
	if (m_conditionalAppearanceEditor != nullptr)
		m_conditionalAppearanceEditor->SetConditionalAppearance(&EditedSettings().m_conditionalAppearance);
	ReloadResources();
	ReloadParameters();
}

// THE LEVEL THE REMEMBERED SELECTION POINTS AT — the one door every panel reads through, so none of
// them has to touch the tree control while it is telling us the selection changed.
ibLevelDescription* ibComposerSettingsPanel::CurrentLevel()
{
	const int output = m_currentNode.m_output, axis = m_currentNode.m_axis,
	          level  = m_currentNode.m_level;
	if (output < 0 || axis < 0 || level < 0 || (size_t)output >= Structure().size())
		return nullptr;
	std::vector<ibLevelDescription>& ladder = axis == 1
		? Structure()[output].m_columnGroups : Structure()[output].m_rowGroups;
	return (size_t)level < ladder.size() ? &ladder[level] : nullptr;
}

ibLevelDescription* ibComposerSettingsPanel::LevelAtRow(const ibDataViewItem& row)
{
	if (m_structureModel == nullptr)
		return nullptr;
	const ibStructurePos pos = m_structureModel->PosAt(row);
	if (!pos.IsLevel() || (size_t)pos.m_output >= Structure().size())
		return nullptr;
	ibOutputDescription& output = Structure()[pos.m_output];
	std::vector<ibLevelDescription>& axis = pos.m_axis == 1 ? output.m_columnGroups : output.m_rowGroups;
	return (size_t)pos.m_level < axis.size() ? &axis[pos.m_level] : nullptr;
}

// (THE PER-NODE BUFFER IS GONE, and with it the map that held it. A node's settings ARE on the node
//  — ibLevelDescription::m_settings, the same whole the composition has — so there was nothing for a
//  buffer to hold that the structure buffer did not already hold. It cost three keeping-in-step
//  chores: copy in on first selection, write back at commit, and re-key every entry whenever a level
//  was added, removed or moved. Settings travel WITH their node now, because they are part of it.)

// POINT THE SHARED EDITORS AT WHAT IS SELECTED. A LEVEL is edited in place; the report and an output
// keep the composition-wide one, which is what stands above every output (Max: the topmost filter
// and sort admit what all of them may see).
void ibComposerSettingsPanel::BindNodeEditors()
{
	if (m_filterEditor == nullptr || m_sortEditor == nullptr)
		return;

	// READ THE REMEMBERED NODE, not the control — see m_currentNode.
	ibLevelDescription* level = CurrentLevel();
	ibSettingsDescription& target = level != nullptr
		? level->m_settings : EditedSettings();
	m_filterEditor->SetFilter(&target.m_filter);
	m_sortEditor->SetSort(&target.m_sort);
	if (m_outputParametersEditor != nullptr)
		m_outputParametersEditor->SetParameters(&target.m_outputParameters,
			level != nullptr ? ibOutputParameterScope::Node : ibOutputParameterScope::Report);
	if (m_conditionalAppearanceEditor != nullptr)
		m_conditionalAppearanceEditor->SetConditionalAppearance(&target.m_conditionalAppearance);
}

// (CommitNodeSettings REMOVED. There is nothing to write back: the editors work on the node's own
//  settings inside the structure buffer, so a level's filter and sort land there as they are typed
//  and travel with the structure on accept. What it also used to do — build the level's condition
//  into a cached expression — belongs where the condition is USED, not where it is edited.)

// THE SNAPSHOT, taken whole. Copying the outputs — rather than reading them through some flattened
// view — is what lets this window edit a level made of several fields, a second output beside the
// first, and a column axis: all three are things a flat ladder cannot say.

// RE-READ WHICH FIELDS EXIST — the query was edited on this window's Query tab, so what may be
// filtered, sorted and grouped by is something else now.
void ibComposerSettingsPanel::ReloadFields()
{
	BindFieldSource();
	ReloadFilterFields();
	if (m_sortEditor   != nullptr) m_sortEditor->ReloadFields();
	// The pages this window owns are filled here too — the query changed, so which fields exist
	// changed, and a pane that is not re-filled goes on offering the ones that are gone.
	ReloadFieldTrees();
}

// THE PANES THAT OFFER FIELDS, re-filled. Two things change what they should show: the QUERY (other
// fields exist now) and the SELECTED NODE (the same fields, narrowed by what that node may use) —
// so the filling is one call and both callers reach it.
void ibComposerSettingsPanel::ReloadFieldTrees()
{
	if (m_fieldSource == nullptr)
		return;
	if (m_groupingFieldTree != nullptr)
		m_fieldSource->Populate(m_groupingFieldTree);
	if (m_selectedPage.m_sourceTree != nullptr)
		m_fieldSource->Populate(m_selectedPage.m_sourceTree);
}

// ⭐ A GROUPING'S FILTER HIDES ITS HEADINGS, by what they have (ibHeadingFieldsOf, which the run asks) - and that is what it
// offers. Every field was offered, and by a field of the records under a heading nothing is hidden (2026-12-30). The
// report's own filter and the detail records take any.
void ibComposerSettingsPanel::ReloadFilterFields()
{
	if (m_filterEditor == nullptr || m_fieldSource == nullptr)
		return;
	const ibLevelDescription* const level = CurrentLevel();
	if (level == nullptr || level->IsDetailRecords()) {
		m_filterEditor->SetFields(std::nullopt);
		return;
	}

	std::vector<ibSettingsPlainField> held;
	for (const ibString& path : ibHeadingFieldsOf(Structure()[m_currentNode.m_output], level, m_edited.m_resources)) {
		ibSettingsPlainField& field = held.emplace_back();
		field.m_name = path;
		field.m_unfolds = false;
		// A field of the query; else one behind its reference, as picking it types it; else a figure over a formula, whose type
		// nobody says (`MAX(Period)` is a date, a share has more places than money): any simple one, chosen with the value.
		const auto own = std::find_if(m_fieldList.begin(), m_fieldList.end(),
			[&path](const ibQueryConstructorField& each) { return each.m_name.IsSameAs(path, false); });
		if (own != m_fieldList.end()) {
			field.m_type = own->m_type;
			field.m_available = own->m_available;
			field.m_presentation = ibTitleShown(m_edited.m_selects, *own);
			continue;
		}
		field.m_presentation = ibTranslateString(m_edited.TitleForPath(path)).GetString();
		const ibValuePtr<ibValueCompositionField> walked(
			ibSettingsFieldTree::FieldAt(m_groupingFieldTree, m_fieldSource->FindByPath(m_groupingFieldTree, path)));
		if (walked) {
			field.m_id = walked->GetLeafId();
			field.m_type = walked->GetTypeDescription();
		}
		else {
			for (const ibValueTypes simple : { ibValueTypes::TYPE_NUMBER, ibValueTypes::TYPE_DATE, ibValueTypes::TYPE_STRING, ibValueTypes::TYPE_BOOLEAN })
				field.m_type.AppendMetaType(simple);
			field.m_type.SetNumber(0, 0);   // …and none cut
			field.m_type.SetString(0);
		}
	}
	m_filterEditor->SetFields(std::move(held));
}

// (Out of line, so the header can forward-declare the field tree it holds by pointer.)
ibComposerSettingsPanel::~ibComposerSettingsPanel() = default;

ibTreeCtrl* ibComposerSettingsPanel::CreateFieldTree(wxWindow* parent)
{
	return new ibTreeCtrl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxTR_HAS_BUTTONS | wxTR_SINGLE | wxTR_HIDE_ROOT | wxTR_LINES_AT_ROOT | wxTR_NO_LINES | wxTR_TWIST_BUTTONS);
}

// EVERY TREE, ONE WALK. Which fields the composition has is one question, so a query change
// refreshes all of them together — a page still offering a field another page has dropped is the
// same defect as a setting pointing at a field that is gone.
// ⭐ THE ONE PLACE THE QUERY IS READ. Text plus application in, fields plus the parser's complaint
// out — no composition, no column schema, nothing kept between calls but the answer.
void ibComposerSettingsPanel::RefreshQueryFields()
{
	m_fieldList = ibQueryFieldsOfText(m_edited.m_query, GetEditedMetaData(), &m_queryFault);
	m_parameterTypes = ibQueryParameterTypesOfText(m_edited.m_query, GetEditedMetaData());
}

// EVERY TREE, ONE WALK. Which fields the composition has is one question, so a query change
// refreshes all of them together — a page still offering a field another page has dropped is the
// same defect as a setting pointing at a field that is gone.
void ibComposerSettingsPanel::PopulateFieldTrees()
{
	// ONE READ, then every tree shows it. Parsing once per tree would answer differently mid-edit.
	RefreshQueryFields();

	PopulateFieldTree(m_resourceFieldTree);
	// …and the fields page, whose ROWS are that same read.
	if (m_fieldModel != nullptr)
		m_fieldModel->ResetFromList();
}

// The field a tree's cursor stands on, or null on the root / an empty tree.
const ibQueryConstructorField* ibComposerSettingsPanel::SelectedField(ibTreeCtrl* tree) const
{
	if (tree == nullptr)
		return nullptr;
	const wxTreeItemId sel = tree->GetSelection();
	if (!sel.IsOk())
		return nullptr;
	const ibFieldItemData* data = dynamic_cast<ibFieldItemData*>(tree->GetItemData(sel));
	if (data == nullptr || data->GetIndex() >= m_fieldList.size())
		return nullptr;
	return &m_fieldList[data->GetIndex()];
}

void ibComposerSettingsPanel::PopulateFieldTree(ibTreeCtrl* tree)
{
	if (tree == nullptr)
		return;

	wxTreeItemId root = tree->GetRootItem();
	if (root.IsOk())
		tree->DeleteChildren(root);
	else
		root = tree->AddRoot(wxEmptyString);

	// THE SAME ATTRIBUTE ICON the list settings put on every field. A field list without them reads
	// as text; with them it reads as the same thing a person sees everywhere else in the studio.
	//
	// ⭐ …AND A RESOURCE WEARS THE RESOURCE METATYPE'S OWN PICTURE (Max, 2026-08-22: highlight them
	// in the available fields too). Index 0 is the attribute, index 1 the resource — the same two
	// answers the settings field tree gives, so a field looks the same on every page of this window.
	wxImageList* icons = new wxImageList(16, 16);
	icons->Add(ibValue::GetIconGroup());
	const wxIcon resourceIcon = ibValueMetaObjectResource::GetIconGroup();
	icons->Add(resourceIcon.IsOk() ? resourceIcon : ibValue::GetIconGroup());
	tree->AssignImageList(icons);

	// WHICH PATHS ARE RESOURCES — asked of the DESCRIPTION, never copied: adding one changes the
	// picture on the next fill without anything else being told.
	auto isResource = [this](const wxString& path) {
		for (const ibResourceDescription& resource : m_edited.m_resources)
			if (resource.m_path.IsSameAs(path, false))
				return true;
		return false;
	};

	// THE FIELDS THE ENGINE SAYS THIS QUERY OFFERS, carrying their TYPE — which is what lets the
	// resources page ask "which aggregates fit this one" instead of guessing. The same list the
	// query constructor builds its own trees from.
	//
	// The row carries the field's INDEX, so a later question about the selected row (its type, its
	// path) is answered from the field itself rather than by parsing the label back.
	for (size_t i = 0; i < m_fieldList.size(); ++i) {
		const ibQueryConstructorField& field = m_fieldList[i];
		// ⚠ BY ITS NAME, NOT ITS TITLE. Resources are the AUTHOR's page, written in the query's words — the
		// expression cell beside this tree says `SUM(Amount)`, so the field it is picked from reads `Amount`
		// (Max, 2026-09-29: "we are setting up resources, not showing them to a user"). The title is for the
		// pickers a reader sees too — the Output page's.
		const wxString label = field.m_presentation.IsEmpty() ? field.m_name : field.m_presentation;
		// ⭐ …AND THE PICTURE SAYS WHICH IT IS. The predicate above was written and then not asked:
		// every node went on with the attribute icon, so a field already declared as a resource looked
		// exactly like one that was not — on the very page where resources are declared (found by
		// Max's question, 2026-08-29: "does it work?").
		const int icon = isResource(field.m_name) ? 1 : 0;   // 0 = attribute, 1 = resource
		tree->AppendItem(root, label, icon, icon, new ibFieldItemData(i));
	}
}

// THE RESOURCES, READ BACK FROM THE COMPOSER. They live there and nowhere else, which is why this
// window needed the composer to grow a reading for them — a settings page that keeps its own copy
// of what it is editing is the second store that drifts.
void ibComposerSettingsPanel::ReloadResources()
{
	// THE MODEL IS THE COMPOSER — reset re-reads it. Nothing is copied into the window.
	if (m_resourceModel != nullptr)
		m_resourceModel->ResetFromList();
	ReloadFilterFields();

	// ⭐ AND THE PARAMETERS FOLLOW THE RESOURCES TOO. A resource expression is one of the texts that
	// declare parameters (`COUNT(Date) * &Rate`), so re-reading the resources re-reads them — the same
	// rule the query text has always had, said in one place for both (ibSyncParameters).
	ibSyncParameters(m_edited, ibQueryLexer::ParamNames);
	ReloadParameters();
}



// ---------------------------------------------------------------------------
//  Context menus — the same verbs the toolbars raise, reached with the right hand
// ---------------------------------------------------------------------------
//
// ⭐ ONE IMPLEMENTATION PER VERB. The menu items carry the toolbar's own ids and end in the toolbar's
// own handlers, so a rule about what is possible where (a level command does nothing on the Report
// node, the last variant cannot be removed) is written once and both roads obey it. A menu with its
// own copy of the logic is the pair that disagrees the first time one of them changes.

void ibComposerSettingsPanel::OnStructureContextMenu(ibDataViewEvent& event)
{
	if (m_readOnly)   // view only — see OnParameterContextMenu
		return;
	// The row under the cursor becomes the selection first — a menu that acts on something other
	// than what was right-clicked is worse than no menu.
	if (m_structureView != nullptr && event.GetItem().IsOk())
		m_structureView->Select(event.GetItem());

	const bool onLevel = SelectedLevel() != wxNOT_FOUND;
	// An OUTPUT can be moved and deleted as well — its position is the order it prints in.
	//
	// 🛑 AND AN AXIS IS NOT AN OUTPUT. "No level" alone is true on the Rows and Columns rows too, so
	// Delete stood ENABLED there and did nothing when pressed — OnStructureRemove asks IsOutput()
	// and correctly refused. A command that is offered and then silently declines is worse than one
	// that is greyed: the axes of a table are UNDELETABLE (Max, 2026-08-25), and the menu says so.
	const bool onOutput = m_currentNode.IsOutput();

	ibMenu menu;
	ibAppendCmd(menu, ID_LEVEL_ADD, _("Add grouping"), wxASCII_STR(wxART_NEW), this);
	ibAppendCmd(menu, ID_TABLE_ADD, _("Add table"), wxASCII_STR(wxART_LIST_VIEW), this);
	ibAppendCmd(menu, ID_LEVEL_REMOVE, _("Delete"), wxASCII_STR(wxART_DELETE), this)
		->Enable(onLevel || onOutput);
	menu.AppendSeparator();
	ibAppendCmd(menu, ID_LEVEL_UP, _("Move up"), wxASCII_STR(wxART_GO_UP), this)
		->Enable(onLevel || onOutput);
	ibAppendCmd(menu, ID_LEVEL_DOWN, _("Move down"), wxASCII_STR(wxART_GO_DOWN), this)
		->Enable(onLevel || onOutput);

	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnStructureAdd(e); }, ID_LEVEL_ADD);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnStructureAddTable(e); }, ID_TABLE_ADD);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnStructureRemove(e); }, ID_LEVEL_REMOVE);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent&)   { MoveStructureLevel(-1); }, ID_LEVEL_UP);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent&)   { MoveStructureLevel(+1); }, ID_LEVEL_DOWN);
	m_structureView->PopupMenu(&menu);   // on the view: an ib menu shows over an ib window, the panel is native
}

void ibComposerSettingsPanel::OnVariantContextMenu(ibDataViewEvent& event)
{
	if (m_readOnly)   // view only — see OnParameterContextMenu
		return;
	if (m_variantView != nullptr && event.GetItem().IsOk())
		m_variantView->Select(event.GetItem());

	ibMenu menu;
	ibAppendCmd(menu, ID_VARIANT_ADD, _("Add variant"), wxASCII_STR(wxART_NEW), this);
	ibAppendCmd(menu, ID_VARIANT_COPY, _("Copy variant"), wxASCII_STR(wxART_COPY), this);
	// 🛑 The last variant stays — greyed here for the same reason it is greyed on the toolbar.
	ibAppendCmd(menu, ID_VARIANT_REMOVE, _("Delete variant"), wxASCII_STR(wxART_DELETE), this)
		->Enable(m_edited.m_variants.size() > 1);

	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnVariantAdd(e); }, ID_VARIANT_ADD);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnVariantCopy(e); }, ID_VARIANT_COPY);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnVariantRemove(e); }, ID_VARIANT_REMOVE);
	m_variantView->PopupMenu(&menu);   // on the view: an ib menu shows over an ib window, the panel is native
}

// THE RESOURCES LIST answers the right hand too — same two verbs its buttons carry.
void ibComposerSettingsPanel::OnResourceContextMenu(ibDataViewEvent& event)
{
	if (m_readOnly)   // view only — see OnParameterContextMenu
		return;
	if (m_resourceView != nullptr && event.GetItem().IsOk())
		m_resourceView->Select(event.GetItem());

	ibMenu menu;
	ibAppendCmd(menu, ID_RESOURCE_ADD, _("Add"), wxASCII_STR(wxART_NEW), this);
	ibAppendCmd(menu, ID_RESOURCE_EXPR, _("Expression..."), wxASCII_STR(wxART_EDIT), this);
	ibAppendCmd(menu, ID_RESOURCE_REMOVE, _("Delete"), wxASCII_STR(wxART_DELETE), this)
		->Enable(SelectedResourceIndex() != wxNOT_FOUND);

	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnAddResource(e); }, ID_RESOURCE_ADD);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnResourceExpression(e); }, ID_RESOURCE_EXPR);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnRemoveResource(e); }, ID_RESOURCE_REMOVE);
	m_resourceView->PopupMenu(&menu);   // on the view: an ib menu shows over an ib window, the panel is native
}
// ---------------------------------------------------------------------------
//  Variants — add / copy / delete, and what a switch costs
// ---------------------------------------------------------------------------

// WHICH VARIANT THE CURSOR STANDS ON, or wxNOT_FOUND when nothing is selected — never row zero.
int ibComposerSettingsPanel::SelectedVariant() const
{
	return ibSelectedRow(m_variantView);
}

// RE-READ THE VARIANT LIST and land the cursor on `select`. Delete is greyed when only one is left:
// the store refuses anyway, and a button that refuses silently reads as a broken button.
void ibComposerSettingsPanel::ReloadVariants(int select)
{
	if (m_variantModel == nullptr || m_variantView == nullptr)
		return;
	m_variantModel->ResetFromList();
	const size_t count = m_edited.m_variants.size();
	if (m_variantBar != nullptr)
		m_variantBar->EnableTool(ID_VARIANT_REMOVE, count > 1);

	const size_t row = (select >= 0 && (size_t)select < count) ? (size_t)select : 0;
	// A VIRTUAL LIST KEYS ITS ROWS BY (index + 1) — the same off-by-one every list here obeys.
	m_variantView->Select(ibDataViewItem(reinterpret_cast<void*>(row + 1)));
}

// SWITCHING IS: keep what is on screen, then load the other one.
//
// ⭐ WHAT IS ON SCREEN BELONGS TO THE VARIANT BEING LEFT, so it is captured INTO that variant before
// another becomes the one in force. Miss the capture and switching away silently discards the edit —
// the defect a person only finds when they come back.
//
// ⭐⭐ ALL OF IT ON THE COPY. A variant is part of the description, and this window edits a copy of
// the description; asking the live composition to switch would switch something the copy is about to
// be assigned over. Nothing is written to the composition until OK.
void ibComposerSettingsPanel::ActivateVariant(size_t idx)
{
	// 🛑 VIEW ONLY — and this one WRITES, which is exactly why it needs saying. Switching variants
	// captures the buffer into the variant being left; the grid stays selectable in a read-only tab,
	// so without this a look-only session could rewrite the composition by clicking a row (found by
	// the final audit, 2026-08-20).
	if (m_readOnly)
		return;
	if (idx >= m_edited.m_variants.size())
		return;
	// ⭐ ALREADY THERE — asked of the POINTER, not of the index. It read `idx == 0` for as long as
	// this window always edited the zeroth; the moment a click began re-pointing it, that line meant
	// "you may never go BACK to variant zero" — the list would highlight row 0 while the pages went
	// on editing variant 1. A guard that outlived the thing it guarded (found by reading, 2026-08-24).
	if (m_settings == &m_edited.m_variants[idx].m_settings)
		return;

	// A HALF-WRITTEN SETTING KEEPS US HERE, and the cursor goes back to the variant it belongs to:
	// leaving the list pointing at one variant while another is active is the lie that follows.
	if (!ValidateEditedSettings()) {
		ReloadVariants(wxNOT_FOUND);
		return;
	}
	CaptureIntoActiveVariant();

	// ⭐⭐ …AND THE PAGES ARE RE-POINTED AT THAT VARIANT'S SETTING. That is the whole of the switch:
	// what this window edits is a SETTING, so going into another variant is being handed another
	// one. The outputs come with it — they are part of a setting — so the structure follows without
	// being carried.
	//
	// ⭐ AND NOTHING IS MARKED MODIFIED. Looking at another row is NAVIGATION, not an edit.
	//
	// 🛑 THIS IS THE STUDIO'S ROAD ONLY. A reader has no variant list at all (Max, 2026-08-24:
	// *"there are no selected variants on the runtime side; they exist only in the studio"*), and
	// the guard above already returned for them — the pointer they were handed is their own setting
	// and nothing here may move it.
	m_settings = &m_edited.m_variants[idx].m_settings;

	ReloadSettings();
	ReloadStructure();
	UpdateSettingsHeader();
}

// ⭐ ADD / COPY / DELETE ARE EDITS OF THE COPY, like everything else on this window. They used to go
// through the live composition, which this window's copy is assigned over on OK — so a variant added
// here was gone at the first commit and the list was left showing a row with nothing behind it.
void ibComposerSettingsPanel::OnVariantAdd(wxCommandEvent&)
{
	// WHAT IS ON SCREEN BELONGS TO THE VARIANT IT WAS WRITTEN IN — captured before another becomes
	// the one in force, exactly as a switch does it.
	if (!ValidateEditedSettings())
		return;
	CaptureIntoActiveVariant();

	// A NEW VARIANT IS EMPTY, and it is named so it can be told apart before anything is in it.
	ibVariantDescription added;
	added.m_name = wxString::Format(wxT("%s %u"), _("Variant"),
		(unsigned)(m_edited.m_variants.size() + 1));
	m_edited.m_variants.push_back(std::move(added));
	MarkSettingsTouched();

	const size_t at = m_edited.m_variants.size() - 1;
	ReloadVariants((int)at);
	ActivateVariant(at);
}

// COPY — "it copies the groupings, filters, sorts and so on" (Max), and it is ONE ASSIGNMENT of the
// variant's description: the settings, the structure, the parameter values. (It used to be made by
// the store through the node the settings serialise into — serialisation standing in for
// assignment, free to differ from a real save the moment the two paths part.)
void ibComposerSettingsPanel::OnVariantCopy(wxCommandEvent&)
{
	// THE ACTIVE VARIANT'S EDITS ARE PART OF WHAT IS COPIED, so they are captured first — copying a
	// variant and getting the state it had when the window opened is the surprise worth avoiding.
	if (!ValidateEditedSettings())
		return;
	CaptureIntoActiveVariant();

	// COPY THE SELECTED ROW — the list's own selection is what "copy this one" means; there is no
	// cursor beside it to disagree with.
	const int selected = SelectedVariant();
	const size_t source = (selected != wxNOT_FOUND) ? (size_t)selected : 0;
	if (source >= m_edited.m_variants.size())
		return;
	ibVariantDescription added = m_edited.m_variants[source];
	added.m_name = m_edited.m_variants[source].m_name + wxT(" ") + _("(copy)");
	m_edited.m_variants.push_back(std::move(added));
	MarkSettingsTouched();

	const size_t at = m_edited.m_variants.size() - 1;
	ReloadVariants((int)at);
	ActivateVariant(at);
}

void ibComposerSettingsPanel::OnVariantRemove(wxCommandEvent&)
{
	const int idx = SelectedVariant();
	if (idx == wxNOT_FOUND || (size_t)idx >= m_edited.m_variants.size())
		return;
	// 🛑 THE LAST ONE STAYS. A composition with no variant has no settings at all — the button is
	// greyed to say so before the click, and this is the answer if it is reached anyway.
	if (m_edited.m_variants.size() <= 1)
		return;

	m_edited.m_variants.erase(m_edited.m_variants.begin() + idx);
	// 🛑 AND THE POINTER IS PUT BACK ON SOMETHING THAT EXISTS. An erase moves every element after it,
	// so the setting the pages stand over would silently become a DIFFERENT variant's — or the one
	// just deleted. The zeroth always survives (the guard above), so it is what the window falls back
	// to, exactly as it opened.
	//
	// The comment that stood here said this window always edits the zeroth. That was true until the
	// same hour's change taught a click to re-point it — a claim that outlived its premise, which is
	// the second one of those found today (found by reading, 2026-08-24).
	m_settings = &m_edited.m_variants.front().m_settings;
	MarkSettingsTouched();

	ReloadSettings();
	ReloadStructure();
	ReloadVariants(wxNOT_FOUND);
	UpdateSettingsHeader();
}
// ---------------------------------------------------------------------------
//  The structure's commands — its toolbar, and nothing else raises them
// ---------------------------------------------------------------------------

// THE LEVEL THE CURSOR STANDS ON, or wxNOT_FOUND on the Report node and on nothing-selected —
// so a command aimed at a level does nothing there instead of acting on level zero.
int ibComposerSettingsPanel::SelectedLevel()
{
	// ASKED OF THE REMEMBERED NODE, and checked against the buffer: a coordinate the structure no
	// longer has is not a level, however recently it was one.
	return CurrentLevel() != nullptr ? m_currentNode.m_level : wxNOT_FOUND;
}

// RE-READ THE LADDER and land the cursor on the level the user just acted on — a command whose
// result you have to go and find again reads as a command that did nothing.
void ibComposerSettingsPanel::ReloadStructure(int selectLevel)
{
	if (m_structureModel == nullptr || m_structureView == nullptr)
		return;
	// ⚠ DROP THE SELECTION FIRST. A rebuild clears the view's internal state, and a selection left
	// pointing into what was there is what the control's own assertion calls "invalid item in
	// selection - bad internal state". The cursor is put back below, on purpose and on a row that
	// exists by then.
	m_structureView->UnselectAll();
	m_structureModel->Rebuild();

	// ⚠ EXPANDING RUNS ON THE NEXT TURN of the event loop: expanding a row the view has not
	// fetched yet does nothing at all, which is how a freshly added level ends up invisible under
	// a collapsed parent. (The filter tree learnt this the same way.)
	// WHERE THE CURSOR SHOULD LAND — the node that was just acted on, by its own coordinate. The
	// old spelling ("level N") could only ever name the first output's ladder, so adding a level to
	// the second output left the cursor on the first one's — which reads as the command having done
	// nothing.
	const ibNodeKey landOn = selectLevel == wxNOT_FOUND
		? m_currentNode
		: ibNodeKey(std::max(0, m_currentNode.m_output), std::max(0, m_currentNode.m_axis), selectLevel);

	CallAfter([this, landOn] {
		if (m_structureModel == nullptr || m_structureView == nullptr)
			return;

		// EVERY NODE IS OPENED, not just the first output's ladder. A rebuild collapses the tree,
		// and a level that stays hidden under a collapsed parent reads as a level that was not
		// added — which is what "the nodes fold up" was.
		m_structureView->Expand(m_structureModel->RootItem());
		for (size_t out = 0; out < Structure().size(); ++out) {
			const ibDataViewItem output = m_structureModel->ItemForOutput((int)out);
			if (output.IsOk())
				m_structureView->Expand(output);
			for (int axis = 0; axis <= 1; ++axis) {
				const std::vector<ibLevelDescription>& ladder = axis == 1
					? Structure()[out].m_columnGroups : Structure()[out].m_rowGroups;
				for (size_t level = 0; level < ladder.size(); ++level) {
					const ibDataViewItem item = m_structureModel->ItemForNode((int)out, axis, (int)level);
					if (item.IsOk())
						m_structureView->Expand(item);
				}
			}
		}

		const ibDataViewItem row = m_structureModel->ItemForNode(
			landOn.m_output, landOn.m_axis, landOn.m_level);
		m_structureView->Select(row.IsOk() ? row : m_structureModel->RootItem());
		if (row.IsOk()) {
			m_structureView->EnsureVisible(row);
			m_currentNode = landOn;   // the panels below follow the cursor we just placed
		}
		BindNodeEditors();
		ReloadGrouping();
		ReloadFieldSets();
		UpdateSettingsHeader();
	});
}

// WHICH NODE THE SETTINGS BELOW BELONG TO.
//
// ⚠ AND THAT THEY ARE STILL THE WHOLE COMPOSITION'S. The engine holds one filter, one sort and one
// set of totals for the composer as a whole; the layout asks the per-node question already, and
// saying so here is cheaper than a window that quietly answers it wrong. When totals move to the
// node, this line loses its second half.
void ibComposerSettingsPanel::UpdateSettingsHeader()
{
	if (m_settingsHeader == nullptr)
		return;

	wxString node = _("Report");
	if (const ibLevelDescription* level = CurrentLevel()) {
		// EVERY FIELD OF THE LEVEL — it groups by all of them together, and a header naming only
		// the first would describe a narrower heading than the one being edited.
		wxString fields;
		for (const auto& field : level->m_settings.m_group.m_lines) {
			if (!fields.IsEmpty()) fields += wxT(", ");
			fields += m_fieldSource != nullptr ? m_fieldSource->GetFieldText(field.m_path) : field.m_path.ToWxString();   // …as the tree above says it
		}
		node = fields.IsEmpty() ? _("Detail records") : _("Grouping") + wxT(": ") + fields;
	}

	// WHAT THESE SETTINGS REACH — no longer one answer. A level's filter and sort are its own; on
	// the report and on an output they are the pair that stands above every output.
	const bool onLevel = CurrentLevel() != nullptr;
	// ⚠ ASCII ONLY IN UI LITERALS — this file has no BOM, so MSVC reads it as ANSI.
	m_settingsHeader->SetLabel(_("Settings of") + wxT(": ") + node + wxT("  ")
		+ (onLevel ? _("(this grouping only)") : _("(applies to every output)")));
	if (m_settingsHeader->GetParent() != nullptr)
		m_settingsHeader->GetParent()->Layout();
}

// A NEW GROUPING IS A FIELD, PICKED IN A DIALOG. There is no field list in this pane on purpose —
// the settings below already have one, and two of them side by side is the same question answered
// twice. The kind is not asked for here: it is a VALUE on the level's own row, chosen through the
// runtime's quick choice like every other registered type.
//
// THE NEW LEVEL GOES INNERMOST. "By warehouse, then by item" is what appending means, and moving it
// is one keystroke — a rule about where a level lands relative to the cursor would be a second rule
// about an order the user can already see.
std::vector<ibLevelDescription>* ibComposerSettingsPanel::AxisForCommand(int& at)
{
	at = wxNOT_FOUND;
	if (Structure().empty())
		return nullptr;

	// FROM THE REMEMBERED NODE — the same one every other panel reads, so a command and the panels
	// can never disagree about what is selected.
	ibStructurePos pos;
	pos.m_output = m_currentNode.m_output;
	pos.m_axis   = m_currentNode.m_axis;
	pos.m_level  = m_currentNode.m_level;

	// ⭐ ON THE REPORT ITSELF, ADDING STARTS A NEW OUTPUT (Max): levels added one under another
	// belong to one output; going back to the root and adding again is exactly how a SECOND one is
	// asked for. The only exception is an output that has nothing in it yet — starting a second
	// empty one beside it would produce two headings for one act.
	if (pos.IsReport()) {
		if (!Structure().back().m_rowGroups.empty() || !Structure().back().m_columnGroups.empty())
			AddOutput();
		// THE COMMAND MOVES THE CURSOR WITH IT — what is added lands in the output the command
		// just chose, and the cursor has to be looking at that one, not at where it started.
		m_currentNode = ibNodeKey((int)Structure().size() - 1, 0, -1);
		return &Structure().back().m_rowGroups;
	}

	const size_t output = pos.m_output >= 0 && (size_t)pos.m_output < Structure().size()
		? (size_t)pos.m_output : 0u;
	const bool columns = pos.m_axis == 1;
	if (pos.IsLevel())
		at = pos.m_level;
	// The axis this command works on is where the cursor belongs afterwards — an output row and an
	// axis row both mean "the rows of this output" here, and the reload lands accordingly.
	m_currentNode = ibNodeKey((int)output, columns ? 1 : 0, at);
	return columns ? &Structure()[output].m_columnGroups : &Structure()[output].m_rowGroups;
}

void ibComposerSettingsPanel::OnStructureAdd(wxCommandEvent&)
{
	int at = wxNOT_FOUND;
	std::vector<ibLevelDescription>* axis = AxisForCommand(at);
	if (axis == nullptr) {
		// SAID, NOT SWALLOWED. A command that does nothing and explains nothing reads as broken,
		// and this is the one state where it can happen: the composition has no output to add to.
		ibMessageBox(_("This composition has no output to add a grouping to."),
			_("Data composer settings"), wxOK | wxICON_INFORMATION, this);
		return;
	}
	// ⭐ A FORM, NOT A FIELD PICKER (Max). A grouping is a LIST of fields welded into one heading —
	// asking for one field could only ever make a one-field level — and an EMPTY list is the second
	// thing this form makes: the detail records, a node with no group but a node all the same.
	ibComposerGroupingDialog dialog(this, ibLevelDescription());
	if (dialog.ShowModal() != wxID_OK)
		return;
	axis->push_back(dialog.Node());

	MarkSettingsTouched();
	ReloadStructure((int)axis->size() - 1);
}

// ⭐⭐ ADD A TABLE — an output of the other shape, which is not a level and never lands inside one.
//
// A table opens with BOTH ITS AXES, and they are undeletable: "table (output) — rows (undeletable),
// columns (undeletable), and the groupings hang off each" (Max, 2026-08-25). Nothing is created for
// them here, because an axis is not a thing to create — it is the pair of level lists an output of
// this KIND has. Saying the kind is the whole act.
//
// ⚠ AND IT IS ALWAYS A NEW OUTPUT — the one exception being a last output nobody has put anything
// in, exactly as adding a grouping on the report node reuses it. Turning a FILLED grouping into a
// table would silently move its levels onto the rows axis of a shape the person did not ask for.
void ibComposerSettingsPanel::OnStructureAddTable(wxCommandEvent&)
{
	if (m_readOnly)
		return;

	const bool lastIsUntouched = !Structure().empty()
		&& Structure().back().m_kind == ibCompositionOutputKind::Grouping
		&& Structure().back().m_rowGroups.empty() && Structure().back().m_columnGroups.empty();
	if (!lastIsUntouched)
		AddOutput();

	Structure().back().m_kind = ibCompositionOutputKind::Table;

	// THE CURSOR FOLLOWS THE COMMAND, onto the ROWS of what was just made — the next thing a person
	// does is add a heading, and that is where the first one goes.
	m_currentNode = ibNodeKey((int)Structure().size() - 1, 0, -1);
	MarkSettingsTouched();
	ReloadStructure();
}

// ⭐ EDIT AN EXISTING LEVEL IN THE SAME FORM THAT MADE IT — what the "..." on its Field cell opens.
// One window for a grouping, whether it is being made or being changed: a second, different way to
// edit the same node is how the two start to disagree about what a grouping is.
//
// Emptying the field list here turns the level into the DETAIL RECORDS, and filling it turns it
// back — the form decides the kind from what it holds, so nothing else has to.
void ibComposerSettingsPanel::EditLevelInForm(const ibDataViewItem& row)
{
	if (m_readOnly)
		return;
	ibLevelDescription* level = LevelAtRow(row);
	if (level == nullptr)
		return;

	ibComposerGroupingDialog dialog(this, *level);
	if (dialog.ShowModal() != wxID_OK)
		return;

	const ibLevelDescription edited = dialog.Node();
	// ITS OWN SETTINGS STAY ITS OWN — the form edits the fields and the kind; the filter, the sort
	// and the selected fields of this level are not its business.
	level->m_kind   = edited.m_kind;
	level->m_settings.m_group.m_lines = edited.m_settings.m_group.m_lines;
	MarkSettingsTouched();
	ReloadStructure(m_structureModel != nullptr ? m_structureModel->LevelAt(row) : wxNOT_FOUND);
	ReloadGrouping();
}

void ibComposerSettingsPanel::OnStructureRemove(wxCommandEvent&)
{
	// AN OUTPUT IS REMOVED WHOLE — with its nodes, both its axes and everything each node holds.
	// Never the last one: a composition always has at least one output, and "no outputs" is not a
	// state anything downstream handles.
	// ⚠ AN AXIS ROW IS NOT THE OUTPUT — the coordinate says which it is, and it is asked (IsOutput),
	// not re-derived from the numbers. Testing "no level" alone made Delete on the "Columns" row
	// erase the whole output, its rows included.
	const int selectedOutput = m_currentNode.m_output;
	if (m_currentNode.IsOutput()
	    && (size_t)selectedOutput < Structure().size() && Structure().size() > 1) {
		// (One erase, and that is the whole of it. A map of per-node settings used to be re-keyed here
		//  — every remaining entry shifted down by one — because the settings lived beside the nodes
		//  rather than on them. They are on them now, so they leave with what they belong to.)
		Structure().erase(Structure().begin() + selectedOutput);

		m_currentNode = ibNodeKey(std::min<int>(selectedOutput, (int)Structure().size() - 1), -1, -1);
		MarkSettingsTouched();
		ReloadStructure();
		return;
	}

	int level = wxNOT_FOUND;
	std::vector<ibLevelDescription>* axis = AxisForCommand(level);
	if (axis == nullptr || level == wxNOT_FOUND || (size_t)level >= axis->size())
		return;

	// ⭐ REMOVING A GROUPING BREAKS THE CHAIN, so everything nested under it goes with it (Max).
	// Pulling the deeper levels up instead would silently re-parent them: "by warehouse, then by
	// item" would become "by item", which is a different report nobody asked for.
	axis->erase(axis->begin() + level, axis->end());

	// (What each removed node held went with it. There used to be a second sweep here, dropping the
	//  buffers of every coordinate at or below the removal — otherwise a filter written on a level
	//  that no longer exists would land on whatever level later took that coordinate.)
	const int output = m_currentNode.m_output, axisIndex = m_currentNode.m_axis;
	MarkSettingsTouched();
	// The chain now ends where the removal started, so the cursor lands on its new last level —
	// or on the output itself when nothing is left to stand on.
	const int count = (int)axis->size();
	if (count == 0)
		m_currentNode = ibNodeKey(output, axisIndex, -1);
	ReloadStructure(count == 0 ? wxNOT_FOUND : count - 1);
}

// ORDER IS THE NESTING — "by warehouse, then by item" is a different report from the other way
// round — so moving a level is a real edit and not a view preference.
void ibComposerSettingsPanel::MoveStructureLevel(int delta)
{
	// ⭐ AN OUTPUT MOVES TOO. The order of the outputs is the order they are PRINTED in, so it is a
	// setting like any other — and the arrows were dead on an output row, which reads as a command
	// that does not work rather than one that does not apply.
	// An AXIS row is not the output — see OnStructureRemove. Moving one would move the output it
	// hangs under, which on a cross-table is every level of both axes.
	const int selectedOutput = m_currentNode.m_output;
	if (m_currentNode.IsOutput() && (size_t)selectedOutput < Structure().size()) {
		const int target = selectedOutput + delta;
		if (target < 0 || (size_t)target >= Structure().size())
			return;
		// ONE SWAP, and everything the two outputs hold swaps with them — their nodes, and each node's
		// own settings. (A parallel map used to be re-keyed here for the same reason it was re-keyed
		// on a removal: a filter written on one output would otherwise stay behind and land on
		// whatever moved into its place.)
		std::swap(Structure()[selectedOutput], Structure()[target]);

		m_currentNode = ibNodeKey(target, m_currentNode.m_axis, m_currentNode.m_level);
		MarkSettingsTouched();
		ReloadStructure();
		return;
	}

	int level = wxNOT_FOUND;
	std::vector<ibLevelDescription>* axis = AxisForCommand(level);
	if (axis == nullptr || level == wxNOT_FOUND || (size_t)level >= axis->size())
		return;
	const int target = level + delta;
	if (target < 0 || (size_t)target >= axis->size())
		return;   // already at the end it was moved towards
	// THE ORDER IS THE NESTING, so moving a level is moving a heading up or down the report —
	// swap keeps every other level exactly where it was.
	std::swap((*axis)[level], (*axis)[target]);
	MarkSettingsTouched();
	ReloadStructure(target);
}




// WHAT THE CELL OFFERS FOR THE ROW UNDER THE CURSOR — the calls the ENGINE admits over that row's
// field, whole and ready to pick. Empty when the row's expression is not a plain call over a field
// (a ratio has no "which aggregate" to ask about), and the cell then behaves as a free text box
// with the editor behind "...".
// ⭐⭐ THE GROUPINGS THIS COMPOSITION DECLARES — what a resource's area may name, and nothing else.
//
// Read off the structure itself, so the list is the report's own: add a grouping and it is offered
// at once, remove one and it stops being. The empty line comes first and is not a placeholder — no
// area IS the ordinary answer, and it is the way back to it.
//
// ⚠ THE SAME NAMES THE ENGINE RESOLVES BY. A level is addressed by its PATH here (that is what the
// composition stores and what the rendered `TOTALS … BY` writes), so what is picked is what the
// lowering will find (docs/private/query-language-arc.md §27).
std::vector<wxString> ibComposerSettingsPanel::ResourceScopeNames() const
{
	std::vector<wxString> names = { ibQueryKeywordText(ibQueryKeyword::Overall) };   // the whole report, then its groupings
	for (const ibOutputDescription& output : Structure())
		for (const std::vector<ibLevelDescription>* axis : { &output.m_rowGroups, &output.m_columnGroups })
			for (const ibLevelDescription& level : *axis)
				for (const ibGroupLineDescription& line : level.m_settings.m_group.m_lines)
					if (!line.m_path.IsEmpty()
					    && std::find(names.begin(), names.end(), line.m_path) == names.end())
						names.push_back(line.m_path);
	return names;
}

// ⚠ A COMPOSITION HAS NO SEPARATORS OF ITS OWN — `SPLIT` is a shape of the QUERY, and a composition
// says the same thing by having several OUTPUTS. So nothing here is a node, and the tree comes out
// flat; the picker draws whatever it is given.
std::vector<wxString> ibComposerSettingsPanel::ResourceScopeSeparators() const
{
	return {};
}

wxArrayString ibComposerSettingsPanel::ResourceScopeChoices() const
{
	wxArrayString words;
	words.Add(wxEmptyString);   // the ladder — the ordinary case, and the way back to it
	for (const wxString& name : ResourceScopeNames())
		words.Add(name);
	return words;
}

wxArrayString ibComposerSettingsPanel::ResourceChoices() const
{
	wxArrayString words;
	const int row = SelectedResourceIndex();
	if (row == wxNOT_FOUND || (size_t)row >= m_edited.m_resources.size())
		return words;

	// FROM THE DESCRIPTION — the resources are declared there, and the running composer only ever
	// held a copy of them taken at a run.
	const wxString path = m_edited.m_resources[(size_t)row].m_path;
	if (path.IsEmpty())
		return words;

	// THE FIELD'S TYPE is what decides, so the path is looked up among the fields this composition
	// offers. A path that is not one of them (a hand-written expression) has no type to ask about.
	for (const ibQueryConstructorField& field : m_fieldList) {
		if (!field.m_name.IsSameAs(path, false))
			continue;
		// THE ENGINE COMPOSES THE OFFERS: the calls this type admits over this field, DISTINCT twin
		// included where it asks a different question. One door, so the constructor and this window
		// never offer different things about the same field.
		for (const wxString& call : ibQueryAggregateCallsFor(field.m_type, path))
			words.Add(call);
		break;
	}
	return words;
}

// THE FULL EDITOR, over the text the cell holds. Returns true when the author changed it — the
// same contract the query constructor's own cells use.
bool ibComposerSettingsPanel::EditResourceExpression(wxString& text)
{

	ibDialogQueryExpression editor(this, _("Resource"), m_fieldList, nullptr,
		GetEditedMetaData(), /*readOnly*/false);
	editor.SetText(text);
	if (editor.ShowModal() != wxID_OK)
		return false;
	text = editor.GetText();
	return true;
}

// A RESOURCE IS A FIELD AND WHAT IS DONE TO IT. The aggregate is the FIRST one the engine admits
// for that field's type — a number arrives as a sum, a string as a count — and which one it should
// really be is answered in the row's own Expression cell. One gesture to add, one place to change.
void ibComposerSettingsPanel::OnAddResource(wxCommandEvent&)
{
	// VIEW ONLY — guarded in the HANDLER, not on each road to it: the toolbar, the context menu, a
	// double-click on the field tree and a drop on the pane all end here, and guarding roads is how
	// the fourth one gets forgotten (the double-click and the drop were, until the final audit).
	if (m_readOnly)
		return;
	const ibQueryConstructorField* field = SelectedField(m_resourceFieldTree);
	if (field == nullptr || field->m_name.IsEmpty())
		return;

	const wxArrayString aggregates = ibAggregatesForField(*field);
	// NOTHING THE ENGINE ADMITS means the field cannot be folded at all — added as a bare
	// expression rather than wrapped in a call it would refuse.
	m_edited.m_resources.push_back({ aggregates.IsEmpty() ? wxString() : aggregates[0], field->m_name, wxString() });
	MarkSettingsTouched();
	ReloadResources();
	// THE CURSOR FOLLOWS WHAT WAS ADDED — a row you have to go and find reads as a command that did
	// nothing, and the Expression cell is the next thing a person reaches for.
	if (m_resourceView != nullptr && !m_edited.m_resources.empty())
		m_resourceView->Select(ibDataViewItem(
			reinterpret_cast<void*>(m_edited.m_resources.size())));
}

// THE EXPRESSION EDITOR FOR THE ROW UNDER THE CURSOR — the same door the cell's "..." opens, on the
// toolbar for reach. With no row selected it adds one: writing an expression is a way to CREATE a
// resource too, not only to change one.
void ibComposerSettingsPanel::OnResourceExpression(wxCommandEvent&)
{
	if (m_readOnly)   // view only — see OnAddResource
		return;

	const int row = SelectedResourceIndex();
	wxString text;
	if (row != wxNOT_FOUND && (size_t)row < m_edited.m_resources.size()) {
		const ibResourceDescription& resource = m_edited.m_resources[(size_t)row];
		text = resource.m_func.IsEmpty() ? resource.m_path
		                                 : resource.m_func + wxT("(") + resource.m_path + wxT(")");
	}
	else if (const ibQueryConstructorField* field = SelectedField(m_resourceFieldTree)) {
		// A head start rather than a default: the field the cursor stands on, with the aggregate the
		// engine put first for its type.
		const wxArrayString aggregates = ibAggregatesForField(*field);
		text = aggregates.IsEmpty() ? field->m_name : aggregates[0] + wxT("(") + field->m_name + wxT(")");
	}

	if (!EditResourceExpression(text) || text.IsEmpty())
		return;

	// THE SAME SPLIT THE CELL MAKES — a plain call keeps its field and its function apart, anything
	// else is kept whole as an expression. Written once, in the model.
	wxString func, path;
	if (!ibResourceModel::SplitCall(text, func, path)) { func.clear(); path = text; }

	// INTO THE COPY THIS WINDOW EDITS — the description, where a resource lives.
	if (row != wxNOT_FOUND && (size_t)row < m_edited.m_resources.size()) {
		// THE FIGURE IS EDITED, THE NAME STAYS — this editor is about the expression.
		m_edited.m_resources[row].m_func = func;
		m_edited.m_resources[row].m_path = path;
	}
	else
		m_edited.m_resources.push_back({ func, path, wxString() });
	MarkSettingsTouched();
	ReloadResources();
}
// AND THE WAY OUT OF THE READY LIST: an expression. `SUM(Amount) / COUNT(DISTINCT Doc)` is a
// resource too, and it is written in the SAME editor the query constructor uses — with the field
// tree, the language palette and the engine as the only judge of what parses.

void ibComposerSettingsPanel::OnResourceFieldActivated(wxTreeEvent&)
{
	wxCommandEvent unused;
	OnAddResource(unused);
}

void ibComposerSettingsPanel::OnRemoveResource(wxCommandEvent&)
{
	if (m_readOnly)   // view only — see OnAddResource
		return;
	const int idx = SelectedResourceIndex();
	if (idx == wxNOT_FOUND || (size_t)idx >= m_edited.m_resources.size())
		return;
	m_edited.m_resources.erase(m_edited.m_resources.begin() + idx);
	MarkSettingsTouched();
	ReloadResources();


}

// THE COMPOSITION IS AUTHORED HERE. It has no main table to fall back on — the query IS its
// source — so the constructor edits the one text everything else hangs off, and what it renders
// comes straight back into the box. The names resolve against the composition's own application, never
// a quietly-defaulted active one.
void ibComposerSettingsPanel::OnBuildQuery(wxCommandEvent&)
{
	if (m_queryText == nullptr)
		return;

	wxString text = m_queryText->GetText();
	// EXCLUDING TOTALS: a composition folds through its RESOURCES and its levels are its GROUPINGS,
	// so a TOTALS clause in this text would be the same setting written where no window can show it.
	// …AND ROLES, for the same reason: what a field is in a balance is said on the Fields page.
	// A LOCK stays: the report holds it until it is built (record-locks.md, stage 10).
	if (!ibShowQueryConstructor(this, text, GetEditedMetaData(), /*readOnly*/false,
			ibQueryExclude_Totals | ibQueryExclude_Roles))
		return;   // cancelled — the box keeps what the author had

	// SetText fires the change handler, which stores the text and marks the source for a re-read —
	// the same road a typed character takes. Doing it here as well would be the second answer.
	m_queryText->SetText(text);
}

// THE PENDING RE-READ, FORCED. The text itself is never pending any more — a keystroke stores it —
// so what can still be outstanding is the SOURCE not having been re-read for it yet. Leaving the
// page and accepting the window both come through here, so neither can act on a stale source.
//
// (It also catches the text the editor holds when something wrote it without going through the
// change handler, which is why it still compares before storing.)
void ibComposerSettingsPanel::ApplyPendingQueryText()
{
	if (m_queryText == nullptr)
		return;
	// ⭐ THE TEXT LANDS IN THE DESCRIPTION THIS WINDOW EDITS, and that is the only place it lands.
	// It used to be written into a live composition as well, so the ENGINE could read it — but a
	// composition is a FACADE over a description (Max, 2026-08-24), and the fields, the parameters
	// and the parser's complaint all come off the text itself now. One store, so nothing can hold
	// the old one and put it back at commit.
	if (m_queryText->GetText() != m_edited.m_query) {
		m_edited.m_query = m_queryText->GetText();
		m_queryDirty = true;
		// 🛑 AND THE BUFFER NOW HAS SOMETHING TO LAND. Commit only writes the copy back when the
		// buffer was touched, and "touched" was raised by the filter / sort / structure editors
		// alone — so a session that edited nothing but the QUERY closed without writing it (Max,
		// 2026-08-24: "saving the query does not work"). The text is part of the copy like
		// everything else on this window.
		MarkSettingsTouched();
	}
	if (!m_queryDirty)
		return;
	m_queryDirty = false;
	RefreshFromQueryText();
}

// ⭐ A KEYSTROKE STORES THE TEXT — and nothing more. Cheap on purpose: this runs per character, so it
// writes the text and marks the source as needing a re-read, and that is all. Working out what the
// text MEANS costs a describe, a parameter sync and a settings prune; ANNOUNCING it can cost a whole
// form-editor re-render at the listener. Both wait for the pause — see RefreshFromQueryText.
//
// ⚠ INSERT / DELETE ONLY — ibSTC_MOD_* also reports styling, folding and selection, which are not
// changes to the text. The code editor filters on exactly this pair, for exactly this reason.
void ibComposerSettingsPanel::OnQueryTextChanged(ibStyledTextEvent& event)
{
	event.Skip();

	const int modFlags = event.GetModificationType();
	if ((modFlags & (ibSTC_MOD_INSERTTEXT | ibSTC_MOD_DELETETEXT)) == 0)
		return;
	if (m_queryText == nullptr || m_readOnly)
		return;

	// ONLY THE FLAG. The text is carried into the description by ApplyPendingQueryText, once per
	// pause — a keystroke marks that there is something to carry, and nothing more.
	m_queryDirty = true;
}

// …AND THE TYPING STOPPING IS WHEN IT IS READ. Idle, not a timer: it fires once the queue is empty,
// which IS "the user paused", and it needs nothing to start, stop or cancel. The flag is what keeps
// it from doing the work on every idle turn.
void ibComposerSettingsPanel::OnIdleApplyQuery(wxIdleEvent& event)
{
	event.Skip();

	if (!m_queryDirty)
		return;

	// ⭐ THE TEXT FIRST, THEN WHAT FOLLOWS FROM IT — through the one door that does both, so the
	// pause cannot refresh over a text it has not stored yet.
	//
	// 🛑 IT CALLED RefreshFromQueryText DIRECTLY. That was right only while a keystroke ALSO wrote
	// the text into a live composition, which is what the refresh then read; with the text living in
	// the description alone, refreshing without carrying it there first re-reads the PREVIOUS text —
	// so the fields and the red line described the query as it was before the edit (Max, 2026-08-24:
	// "it cannot refresh when the text changes").
	ApplyPendingQueryText();
}

// EVERYTHING THAT FOLLOWS FROM THE QUERY, re-read in one place — so the idle pass, leaving the page
// and accepting the window cannot disagree about what "the query changed" entails.
void ibComposerSettingsPanel::RefreshFromQueryText()
{
	// (NOTHING TO REBUILD FIRST. This began with ApplySource on a live composition, which parsed the
	//  text into a column schema it kept; PopulateFieldTrees below parses it straight, so the schema
	//  and the question of whether it was up to date both stopped existing.)

	// ⭐ AND THIS IS WHERE THE TEXT EDIT IS ANNOUNCED — once per pause, not once per character.
	// SetQueryText deliberately stays silent (see it): whoever hears the signal may re-render a
	// whole form editor, and doing that per keystroke made typing a query unusable.
	MarkModified();

	// The fields follow the text: a field added to the query is there to group by without closing
	// anything.
	PopulateFieldTrees();
	// ...AND SO DO THE EDITORS. Their trees are the SAME question asked in the lower half of this
	// window; leaving them behind is how one screen ends up with two answers about one query.
	ReloadFields();

	// AND THE PARAMETERS: a new &Name in the text is a new row here, and one the text stopped asking
	// for is gone. The list follows the query, so it is re-read where the query is applied — over
	// THIS window's copy, through the one spelling of that rule (compositionDescription.h).
	ibSyncParameters(m_edited, ibQueryLexer::ParamNames);
	ReloadParameters();

	// WHAT THE PARSER SAID, taken at the same moment the fields were — PopulateFieldTrees above is
	// what wrote it, so the line and the trees can never be describing two different texts.
	ShowQueryFault();
}

// ⭐ THE LINE UNDER THE TEXT, said in one place because TWO moments say it: the text changing, and
// the window OPENING.
//
// 🛑 IT USED TO BE SAID ONLY ON A CHANGE. So a composition whose stored query no longer compiles —
// a field renamed in the application, a table gone — opened looking perfectly fine, and only
// admitted it after somebody typed into the text or pressed OK. The window has already parsed by
// then (the constructor reads the fields), so it KNEW and was not saying (Max, 2026-08-24).
void ibComposerSettingsPanel::ShowQueryFault()
{
	if (m_queryError == nullptr)
		return;
	m_queryError->SetLabel(m_queryFault);
	m_queryError->Show(!m_queryFault.IsEmpty());
	if (m_queryError->GetParent() != nullptr)
		m_queryError->GetParent()->Layout();
}

int ibComposerSettingsPanel::SelectedResourceIndex() const
{
	return ibSelectedRow(m_resourceView);
}

// ⭐⭐ AN OUTPUT IS BORN WITH A NAME — see the declaration for why it is not decoration: the composer
// addresses a branch of the shared read by exactly this name, and a nameless output falls out of
// that read and costs a query of its own.
ibOutputDescription& ibComposerSettingsPanel::AddOutput()
{
	wxString name;
	for (size_t at = Structure().size() + 1; ; ++at) {
		name = wxString::Format(wxT("Output%u"), static_cast<unsigned>(at));
		bool taken = false;
		for (const ibOutputDescription& output : Structure())
			if (output.m_name.IsSameAs(name, false)) { taken = true; break; }
		if (!taken)
			break;
	}

	ibOutputDescription added;
	added.m_name = name;
	Structure().push_back(std::move(added));
	return Structure().back();
}
