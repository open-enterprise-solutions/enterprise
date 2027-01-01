#include "composerSettings.h"

#include "core/codePage.h"                               // a file's bytes — the text in UTF-8
#include "core/description/compositionDescription.h"
#include "core/fileKind.h"                               // ibFileName, ibFileFilter — a schema's file
#include "core/spreadsheet/spreadsheetObject.h"
#include "backend/backend_composition.h"                 // ibWriteCompositionText / ibReadCompositionText
#include "backend/backend_mainFrame.h"                   // the refusal of a file, said
#include "backend/fileRequest.h"                         // ibRequestSaveFile / ibRequestLoadFile — the person's files
#include "backend/spreadsheetModel.h"                    // the model's composer — the setting in force, and the one set
#include "backend/system/value/valueDataComposition.h"   // the composition the model is: what it arranges, its application
#include "backend/query/queryConstructorModel.h"         // ibQueryFieldsOfText — the fields its query offers; ibQueryParameterTypesOfText
#include "core/serialize/dataBuilder.h"

#include "frmserver/win/dlgs/settings/settingsRequest.h"   // ibRequestSettings — the window, asked until it answers

#include "protocol/protocol.h"   // ibProtocol::ibRequest::ibKind::ComposerSettings

namespace {

// THE WINDOW'S QUESTION — the composition it arranges, and the fields its query offers: the desktop's panel reads them of
// the text and the application (ibQueryFieldsOfText), and the application is here. Each reads as its source calls it.
// THE COMPOSITION IS A COPY FOR THE WINDOW: a parameter goes with the type it is of now (ibParameterTypeOf), which the
// composition itself does not keep — a reader fills in values and declares nothing.
ibDataNode SettingsRequest(ibCompositionDescription composition, const ibMetaData* metaData)
{
	const std::map<ibString, ibTypeDescription> places = ibQueryParameterTypesOfText(composition.m_query, metaData);
	for (ibParameterDescription& parameter : composition.m_parameters)
		parameter.m_type = ibParameterTypeOf(parameter, places);

	ibDataNode request;
	request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::ComposerSettings));
	ibCompositionDescriptionMemory::WriteNode(request.Child(ibProtocol::ibRequest::ibComposerSettings::Composition), composition);

	ibDataNode& fields = request.Child(ibProtocol::ibRequest::ibListSettings::Fields);
	std::vector<ibTypeDescription> types;
	for (const ibQueryConstructorField& field : ibQueryFieldsOfText(composition.m_query, metaData)) {
		// NO metaId — a field of a parsed text stands behind no metaobject attribute (the desktop's BindFieldSource).
		ibWriteSettingsField(fields, field.m_name, field.m_caption, ibNOT_FOUND, field.m_type, field.m_available,
			ibPictureDescription(), metaData);
		types.push_back(field.m_type);
	}
	ibWriteSettingsReferences(request.Child(ibProtocol::ibRequest::ibListSettings::References), types, metaData);
	return request;
}

// THE WHOLE COMPOSITION IN A FILE OF THE PERSON'S — its query, its parameters, its resources, its variants; the setting they have in the
// window is its default one, so that read back it opens as it was kept.
void SaveToFile(ibCompositionDescription composition, const ibSettingsDescription& edited, const ibString& title, const ibMetaData* metaData)
{
	composition.GetCompositionSettingsDesc() = edited;
	ibMemoryBuffer bytes;
	ibCodePage::Of(ibCodePage::kUtf8).Encode(ibWriteCompositionText(composition, metaData), bytes);
	ibRequestSaveFile(bytes, ibFileName(ibFileKind::Composition, !title.IsEmpty() ? title : _("Report")));
}

// …and one read from such a file. False — none was chosen, or it holds none, which has been said.
bool LoadFromFile(ibCompositionDescription& composition)
{
	ibMemoryBuffer bytes;
	ibString name, text;
	if (!ibRequestLoadFile(ibFileFilter(ibFileKind::Composition) + ibT("|JSON (*.json)|*.json"), bytes, name))
		return false;
	try {
		ibCodePage::Of(ibCodePage::kUtf8).Decode(bytes, text);
		composition = ibReadCompositionText(text);
		return true;
	}
	catch (const ibCoreException& error) {
		namespace style = ibProtocol::ibRequest::ibMessage::ibStyle;
		ibSession::CurrentFrame()->ShowModalMessage(error.GetErrorDescription(), name, style::OK | style::IconWarning);
		return false;
	}
}

} // namespace

bool ibDialogComposerSettings::ShowUserSettings(ibValueSpreadsheetModel* model)
{
	if (model == nullptr)
		return false;

	ibValueDataComposition* composition = dynamic_cast<ibValueDataComposition*>(model);
	if (composition == nullptr)
		return false;   // a drawn document describes nothing — there is no setting to arrange

	// ⭐ FIRST, THE COMPOSITION IS ASKED TO RESOLVE ITSELF — the author's variants reach the composer when the source is
	// built, and until then what composes is empty (the desktop's).
	composition->EnsureSourceBuilt();

	// THE COPY — what Cancel drops, and what OK becomes: the reader's where they set one, the author's where they did not.
	ibSettingsDescription edited = model->GetModelComposer().GetCurrentSettingsDesc();
	const ibMetaData* const metaData = composition->GetMetaData();

	// …AND A COMPOSITION READ FROM A FILE IS THE WINDOW'S UNTIL OK, as the setting is: cancelled, the report is what it was.
	ibCompositionDescription arranged = composition->GetCompositionDesc();
	bool loaded = false;
	for (bool justLoaded = false;;) {
		ibDataNode question = SettingsRequest(arranged, metaData);
		if (justLoaded)
			question.SetValue(ibProtocol::ibRequest::ibComposerSettings::Loaded, true);
		const ibSettingsAnswer answer = ibRequestSettings(question, edited, metaData);
		if (answer == ibSettingsAnswer::Cancelled)
			return false;
		if (answer == ibSettingsAnswer::Accepted)
			break;
		if (answer == ibSettingsAnswer::Save)
			SaveToFile(arranged, edited, composition->GetSourceCaption(), metaData);
		justLoaded = answer == ibSettingsAnswer::Load && LoadFromFile(arranged);
		if (justLoaded) {
			edited = arranged.GetCompositionSettingsDesc();
			loaded = true;
		}
	}

	if (loaded) {
		composition->ApplyCompositionDesc(arranged);
		model->TakeSheet(std::make_shared<ibSpreadsheetObject>(), edited);   // the sheet was another report's
	}
	// ⭐⭐ WHAT THE WINDOW EDITED IS WHAT IS SAVED — the composer's user section.
	model->GetModelComposer().SetUserSettingsDesc(edited);
	return true;
}
