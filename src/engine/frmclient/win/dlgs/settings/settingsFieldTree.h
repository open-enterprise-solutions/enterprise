#ifndef __SETTINGS_FIELD_TREE_H__
#define __SETTINGS_FIELD_TREE_H__

// ---------------------------------------------------------------------------
// "WHICH FIELDS DOES THIS THING HAVE" — asked once, answered once.
//
// Every settings surface needs the same left-hand pane: the source's fields, a
// reference field unfolding lazily into its target's (Supplier.Region.Country),
// double-click or drag putting one into the list on the right. And every value
// cell that holds a FIELD needs the same picker over it.
//
// That is one question, so it is one class — and it is what lets the dynamic
// list's window and the composer's window share their filter and sort editors
// without either of them containing the other (Max, 2026-08-20: "two different
// worlds; what is really shared is filter and sort").
//
// It is NOT a widget. A tree control belongs to whoever laid the pane out; this
// fills one, wires the two behaviours a field tree has (unfold, drag) and opens
// the picker. A window can drive several trees with one of these — which is what
// the list's four tabs do.
// ---------------------------------------------------------------------------

#include "deskgui/univ/ctrl/treeCtrl.h"

#include <vector>
#include <functional>

#include "frmclient/backend/system/value/composition/valueComposerSettings.h"   // ibValueCompositionField — a field IS a value
#include "core/description/typeDescription.h"                // ibTypeDescription
#include "core/serialize/dataBuilder.h"                      // ibDataValue — a field's picture, as the wire said it

class ibSourceDataObject;
class ibMetaData;

// A field as a FLAT list gives it — the fallback for a source that cannot describe
// itself (a plain table model's columns). A self-describing source needs none of
// this: its explorer is walked directly.
struct ibSettingsPlainField {
	wxString          m_name;
	std::int64_t      m_id = wxNOT_FOUND;
	ibTypeDescription m_type;
	// The column's own answer (feature options): an unavailable field is known to the tree — a line
	// standing on it is recognised — and not put up.
	bool              m_available = true;
	// WHAT A PERSON READS — the title the host gives the field (a composition: its title in force, the
	// one printed over its column). Empty reads as the name. What a pick STORES stays the name above.
	wxString          m_presentation;
	// HOW IT IS DRAWN — the column's picture as the server names it (ibBackendPicture::SendPicture: its id, or a file's
	// PNG), where the desktop's tree walks a source's explorer; none on a flat list, drawn with the attribute picture.
	ibDataValue       m_picture;
	// WHETHER ITS REFERENCE OPENS onto the fields of what it points at. A heading has its key and not what is behind it.
	bool              m_unfolds = true;
};

// THE FIELDS AS THE SERVER DESCRIBES THEM — children Name, Presentation, Id, Type, Available, Picture (ibDialogListSettings
// on the server): a list's columns, or the fields of the targets a reference field opened on. Their pictures are asked
// before any is drawn, in one call.
std::vector<ibSettingsPlainField> ibReadSettingsFields(const class ibProtocolNode& fields);

// ⭐⭐ WHAT A FIELD READS AS — one rule for every settings surface (the tree, its picker, the lists beside it, a filter's
// side): THE STUDIO WORKS WITH NAMES, THE ENTERPRISE SHOWS A PERSON THE SYNONYM (Max, 2026-11-14). `path` is what the
// field stores, `presentation` its readable spelling — shown where it names every hop the path does: one that lost a
// prefix on the way would hide that the value is reached through the dot (Max, 2026-09-25), so the path answers.
// What is SHOWN only — a presentation a pick stores (a filter's side) stays what it is.
wxString ibSettingsFieldText(const wxString& path, const wxString& presentation);

class ibSettingsFieldTree {
public:

	// WHERE THE FIELDS COME FROM — on the client, a flat list: the server describes them (a source that describes
	// itself is the application's to walk).
	void SetPlainFields(std::vector<ibSettingsPlainField> fields, const ibMetaData* metaData) {
		m_plain = std::move(fields);
		m_metaData = metaData;
	}

	// ⭐ WHICH OF THESE FIELDS ARE RESOURCES — asked of the HOST, because being a resource is not a
	// property of the field: it is a DECLARATION the composition makes about it (Max, 2026-08-22:
	// once a field is added to the resources, the settings list must already show that it is one).
	//
	// A predicate rather than a list, so the tree never holds a second copy of the resources and
	// cannot fall out of step with them; unset, every field is drawn as it always was.
	void SetResourceTest(std::function<bool(const wxString& path)> isResource) {
		m_isResource = std::move(isResource);
	}

	// (⛔ `SetVisibleTest` STOOD HERE — "which of these fields this node may use at all", the narrowing
	//  the AVAILABLE set existed to apply. The set is gone (docs/private/data-composer.md), and with it the
	//  only caller; what was left was a `std::function` threaded through seven call sites and two
	//  guards that could never be true.)

	// The application that resolves reference targets — the source's own, else the active one.
	const ibMetaData* GetMetaData() const;

	// FILL a tree control. REBUILT, not built once: changing the query changes which
	// fields exist, and this runs again to say so. With `fields` - of these alone.
	void Populate(ibTreeCtrl* tree) const { Populate(tree, m_plain); }
	void Populate(ibTreeCtrl* tree, const std::vector<ibSettingsPlainField>& fields) const;

	// Walk a dotted technical path down the tree, loading each reference on the way — the node, or an
	// invalid id when the path names nothing here. SelectByPath lands the cursor on it.
	wxTreeItemId FindByPath(ibTreeCtrl* tree, const wxString& path) const;
	void SelectByPath(ibTreeCtrl* tree, const wxString& path) const;

	// ⭐ WHETHER THE FIELD A PATH REACHES IS AVAILABLE — the question the tree asks of every field before
	// putting it up, asked of a path already written, so what a picker offers and which lines a list lists
	// are one answer. Every hop answers. A line on an unavailable field is not listed, stays in the
	// settings and keeps working.
	bool IsAvailable(const wxString& path) const;

	// ⭐ WHAT A LINE ON A PATH READS AS — the words the tree itself shows (ibSettingsFieldText), so a list on the right
	// and the tree on the left name a field the same way. A sort, a grouping and a selection keep only the path, and
	// the enterprise drew it ("Counterparty", "Quantity" under a tree reading "Покупатель", "Количество" — Max, 2026-11-14).
	wxString GetFieldText(const wxString& path) const;

	// WIRE the two behaviours every field tree has: unfold a reference lazily, and
	// drag a field out (dropping on the right-hand pane adds it — the dropped field
	// is GetDragItem()). The host binds what it does with a double-click itself,
	// because that differs per tab.
	void Attach(ibTreeCtrl* tree);

	// The field being dragged out of a tree, or an invalid id.
	const wxTreeItemId& GetDragItem() const { return m_dragItem; }

	// Read one tree node as a FIELD — the path, the readable presentation, the leaf
	// id and the type behind it. Null when the node is a road (a reference) or empty.
	static class ibValueCompositionField* FieldAt(const ibTreeCtrl* tree, const wxTreeItemId& item);

	// THE PICKER — the same tree as a form. A field is a VALUE, so choosing one is
	// choosing a value, and it happens where every other value choice happens: the
	// Select button of the cell. Returns null when the user closed without picking. With `fields` - among these alone.
	ibValueCompositionField* ChooseField(wxWindow* parent, const wxString& currentPath = wxEmptyString) const { return ChooseField(parent, currentPath, m_plain); }
	ibValueCompositionField* ChooseField(wxWindow* parent, const wxString& currentPath, const std::vector<ibSettingsPlainField>& fields) const;

private:

	std::vector<ibSettingsPlainField> m_plain;                // the fields, as the server described them
	const ibMetaData*                 m_metaData = nullptr;
	// "Is this path one of the composition's resources?" — see SetResourceTest.
	std::function<bool(const wxString& path)> m_isResource;

	wxTreeItemId m_dragItem;   // field being dragged from a tree
};

// ⭐ THE LINES A VIEW LISTS of an ordered list of settings (a sort, a grouping), row by row: row N of
// the view is line At(N) of the description — the filter tree's IsListed, for a flat list. A line on a
// field the options of the base take away is not listed and stays in the description, applied — hidden,
// never removed. A move trades places with the next LISTED line, so a hidden one keeps its own place.
class ibSettingsListedLines {
public:

	template <class Lines>
	void Read(const Lines& lines, const ibSettingsFieldTree* fields) {
		m_listed.clear();
		for (size_t i = 0; i < lines.size(); ++i)
			if (fields == nullptr || fields->IsAvailable(lines[i].m_path))
				m_listed.push_back(i);
	}

	unsigned int Count() const { return static_cast<unsigned int>(m_listed.size()); }

	// The line row `row` (0-based) is; past the end, (size_t)-1 — which every caller already reads as
	// "no such line" by its bounds check.
	size_t At(size_t row) const { return row < m_listed.size() ? m_listed[row] : (size_t)-1; }

private:
	std::vector<size_t> m_listed;
};

#endif // __SETTINGS_FIELD_TREE_H__
