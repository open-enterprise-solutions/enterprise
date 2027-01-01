#include "listSettings.h"

#include "core/description/compositionDescription.h"
#include "core/serialize/dataBuilder.h"
#include "backend/tabularModel.h"          // ibValueModel — the model whose setting is edited

#include "frmserver/win/dlgs/settings/settingsRequest.h"   // ibRequestSettings — the window, asked until it answers; ibWriteSettingsFields

#include "protocol/protocol.h"   // ibProtocol::ibRequest::ibKind::ListSettings

namespace {

// THE WINDOW'S QUESTION — the fields it offers.
ibDataNode SettingsRequest(ibValueModel* model, const ibMetaData* metaData)
{
	ibDataNode request;
	request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::ListSettings));

	ibWriteSettingsFields(request.Child(ibProtocol::ibRequest::ibListSettings::Fields),
		request.Child(ibProtocol::ibRequest::ibListSettings::References), model, metaData);
	return request;
}

} // namespace

bool ibDialogListSettings::ShowUserSettings(ibValueModel* model, const ibMetaData* metaData)
{
	if (model == nullptr)
		return false;

	// ⭐⭐ TAKE THE SETTING IN FORCE — a COPY of it: the reader's own if they have set one, the author's if they have not
	// (GetCurrentSettingsDesc answers exactly that).
	ibSettingsDescription edited = model->GetModelComposer().GetCurrentSettingsDesc();
	if (ibRequestSettings(SettingsRequest(model, metaData), edited, metaData) != ibSettingsAnswer::Accepted)
		return false;   // …and Cancel leaves the composer exactly as it was: the copy is dropped

	// …AND ON OK IT BECOMES THE COMPOSER'S USER SECTION, which is what the next open will hand back. Then the model
	// re-reads, because a setting that is not read is not shown.
	model->GetModelComposer().SetUserSettingsDesc(edited);
	model->RefetchAll();
	return true;
}
