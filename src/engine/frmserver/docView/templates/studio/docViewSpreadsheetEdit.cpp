#include "docViewSpreadsheetEdit.h"
#include "docViewComposerEdit.h"   // a composer template's view

#include "backend/metaCollection/metaTemplateObject.h"
#include "backend/propertyManager/property/propertyPicture.h"   // ibPropertyPicture::SendPictures — what a picture may be chosen from
#include "core/description/spreadsheetDescription.h"   // ibSpreadsheetDescription — the sheet as it is stored
#include "core/serialize/dataBuilder.h"

#include "frmserver/visualView/ctrl/gridBox.h"   // g_controlGridBoxCLSID — the node a client draws a sheet from; the sheet fetched and changed as a box's

// ----------------------------------------------------------------------------
// ibSpreadsheetTemplateView implementation
// ----------------------------------------------------------------------------

void ibSpreadsheetTemplateView::OnDraw(ibDataNode& frame)
{
	// A GRIDBOX'S NODE, as the file document's view draws it — its grid lines and the labels round it shown, and its
	// areas: the desktop's editor showed them for a template (ibSpreadsheetEditView::OnCreate).
	frame.SetClsid(g_controlGridBoxCLSID);
	ibDataNode& state = frame.Child(ibProtocol::ibView::State);
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::GridLines, true);
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::Headers, true);
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::GridArea, true);
	// …read-only where the application may not be edited, as the desktop's editor was.
	const ibValueMetaObjectTemplateBase* const creator =
		GetDocument()->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::ReadOnly, creator == nullptr || !creator->IsEditable());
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
	// …and with its first rows the pictures a picture of it may be chosen from — the application's and the engine's, as a
	// picture property's row offers them (ibPropertyPicture::SendPictures): the editor's picture is that property.
	if (request.GetValue<std::int32_t>(ibProtocol::ibForm::ibSpreadsheet::Anchor) == 0)
		ibPropertyPicture::SendPictures(response, creator->GetMetaData());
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
