#ifndef _STUDIO_COMPOSER_EDIT_H__
#define _STUDIO_COMPOSER_EDIT_H__

// A REPORT'S COMPOSER AS THE STUDIO EDITS IT — the desktop designer's ibComposerEditDocument and ibComposerEditView
// (designer/docManager/templates/docViewComposer.h): a tab of its own over a template of the composer kind, whose
// content — the query, the resources, the parameters, the structure and its settings — is edited by the composition
// panel (ibComposerSettingsPanel). The panel is the client's (ViewKind Composer); this view says what it edits — the
// composition in its node form and the fields its query offers — and takes back what was edited (Change {Composition}).
// Its document is the template's (ibTemplateDocument, docViewSpreadsheetEdit.h), which makes this view for the kind.
// Not the desktop's names — see docViewModuleEdit.h.

#include "core/serialize/dataBuilder.h"   // ibDataNode — what the query offers, held between frames
#include "frmserver/docView/docView.h"

class FRMSERVER_API ibComposerCompositionView : public ibMetaView {
public:
	ibComposerCompositionView() : ibMetaView() {}

	// View.State {ReadOnly, Chosen — a value chosen for a cell}, View.Composition — the composer's description,
	// View.Fields and View.References — what its query offers, as the settings windows have them; View.Error — why the
	// query offers none; View.Classes — what its type cells name.
	virtual void OnDraw(ibDataNode& frame) override;
	virtual ibProtocol::ibView::ibKind GetViewKind() const override { return ibProtocol::ibView::ibKind::Composer; }

	// fetch {Tab, Request: {Kind: Fields, Text}} — the fields a query text offers, while it is being edited on the
	// panel's Query tab (the desktop's panel read them of the text and the application, which are here); the rest of
	// what the panel asks — ibFetchComposerRequest.
	virtual bool Fetch(const ibDataNode& request, ibDataNode& response) override;

	// Input — the panel was edited: the application is modified; Change {Composition} — what the panel holds, put on
	// the composer (the desktop's panel edited the metaobject's description in place); Select — a cell's "...", a
	// settings window's Act Choose: chosen by the frame through the composer's application (ibClientFrame::ChooseValue).
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args) override;

private:

	// What the query offers as last worked out — Fields, References, ParameterTypes, Error, Classes, as the view carries
	// them — and what it was worked out of: the composition as written, and the application's version
	// (ibMetaData::GetFactoryCountChanges).
	ibDataNode   m_fields;
	ibDataNode   m_composition;
	unsigned int m_fieldsVersion = 0;
};

// WHAT A COMPOSITION'S PANEL ASKS OF THE APPLICATION, on whichever studio tab it is — a composer's own, or a form's
// whose attribute holds a composition (ibPropertyDataComposition): the fields of a query text (Kind Fields {Text}) and
// of a reference's targets (Kind Expand {Targets}), a dynamic list's (Kind Source {Id, Text}; with no Text, the query its
// main table writes for itself beside them — Text), what a parameter may be
// given (Kind Types) and what is wrong with its expression (Kind Check {Text} — Error, or nothing). False: not one of
// these.
FRMSERVER_API bool ibFetchComposerRequest(const ibDataNode& request, ibDataNode& response, const ibMetaData* metaData);

#endif
