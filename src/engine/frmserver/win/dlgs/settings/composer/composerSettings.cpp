#include "composerSettings.h"

#include "core/description/compositionDescription.h"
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
	if (!ibRequestSettings(SettingsRequest(composition->GetCompositionDesc(), metaData), edited, metaData))
		return false;

	// ⭐⭐ WHAT THE WINDOW EDITED IS WHAT IS SAVED — the composer's user section.
	model->GetModelComposer().SetUserSettingsDesc(edited);
	return true;
}
