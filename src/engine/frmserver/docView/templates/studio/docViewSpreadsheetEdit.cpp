#include "docViewSpreadsheetEdit.h"
#include "docViewComposerEdit.h"   // a composer template's view

#include "backend/metaCollection/metaTemplateObject.h"
#include "core/description/spreadsheetDescription.h"   // ibSpreadsheetDescription — the sheet as it is stored
#include "core/serialize/dataBuilder.h"

#include "frmserver/visualView/ctrl/gridBox.h"   // g_controlGridBoxCLSID — the node a client draws a sheet from; the sheet fetched and changed as a box's

// ----------------------------------------------------------------------------
// ibSpreadsheetTemplateView implementation
// ----------------------------------------------------------------------------

void ibSpreadsheetTemplateView::OnDraw(ibDataNode& frame)
{
	// A GRIDBOX'S NODE, as the file document's view draws it — its grid lines and the labels round it as the template's
	// sheet says (shown, unless it was laid out as a page: Show cells, Show headers), and its areas: the desktop's editor
	// showed them for a template (ibSpreadsheetEditView::OnCreate).
	const ibValueMetaObjectTemplateBase* const creator =
		GetDocument()->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();
	const bool gridLines = creator == nullptr || creator->GetTemplateDesc().GetSpreadsheetDesc().GridLinesEnabled();
	const bool headers = creator == nullptr || creator->GetTemplateDesc().GetSpreadsheetDesc().HeadersEnabled();
	frame.SetClsid(g_controlGridBoxCLSID);
	ibDataNode& state = frame.Child(ibProtocol::ibView::State);
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::GridLines, gridLines);
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::Headers, headers);
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::GridArea, true);
}

bool ibSpreadsheetTemplateView::Fetch(const ibDataNode& request, ibDataNode& response)
{
	const ibValueMetaObjectTemplateBase* const creator =
		GetDocument()->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();
	if (creator == nullptr)
		return false;

	// The template's sheet as it is stored — whole or the part of its rows asked, as a box's sheet is fetched…
	if (!ibFetchSpreadsheet(creator->GetTemplateDesc().GetSpreadsheetDesc(), request, response))
		return false;
	// …and read-only where the application may not be edited, as the desktop's editor was.
	if (!creator->IsEditable())
		response.SetValue(ibProtocol::ibForm::ibSpreadsheet::ReadOnly, true);
	return true;
}

bool ibSpreadsheetTemplateView::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	ibMetaDocument* const document = GetDocument();
	ibValueMetaObjectTemplateBase* const creator =
		document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();
	if (creator == nullptr)
		return false;

	switch (event) {
	case ibProtocol::ibEvent::ibKind::Cell:
		// A cell clicked is the edit's, as on the desktop's sheet being edited.
		return true;
	case ibProtocol::ibEvent::ibKind::Change: {
		// The sheet handed back, whole or a part of its rows, read into the one stored…
		ibSpreadsheetDescription sheet = creator->GetTemplateDesc().GetSpreadsheetDesc();
		if (!creator->IsEditable() || !ibChangeSpreadsheet(args, sheet))
			return false;
		// Where the desktop's editor wrote — the metaobject's sheet — and the application modified (ibMetaDocument::Modify).
		creator->SetTemplateDesc(sheet);
		document->Modify(true);
		return true;
	}
	default:
		return false;
	}
}

// ----------------------------------------------------------------------------
// ibTemplateDocument implementation
// ----------------------------------------------------------------------------

ibView* ibTemplateDocument::DoCreateView()
{
	const ibValueMetaObjectTemplateBase* const creator = ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();
	if (creator != nullptr && creator->GetTemplateDesc().GetType() == ibTemplateType::Composer)
		return new ibComposerCompositionView();
	return ibMetaDocument::DoCreateView();
}
