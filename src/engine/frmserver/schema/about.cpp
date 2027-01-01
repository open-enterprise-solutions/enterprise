#include "about.h"

#include "backend/appData.h"
#include "backend/backend_core.h"   // GetBuildId, OES_VERSION_* (core/build.h)
#include "backend/metaCollection/metaObjectMetadata.h"   // the application's root: its picture's class, what it says of itself
#include "backend/metadataApplication.h"
#include "backend/plugin/pluginManager.h"
#include "core/serialize/dataBuilder.h"
#include "backend/session/session.h"
#include "backend/backend_picture.h"   // ibBackendPicture::SendPicture — the picture, by its id

void ibSchemaAbout::Build(const ibSession& session, const ibDataNode& /*args*/, ibDataNode& result) const
{
	const ibApplicationInstance* const applicationInstance = session.GetApplicationInstance();

	result.SetValue(ibProtocol::ibSchema::ibAbout::Build, static_cast<std::int32_t>(GetBuildId()));
	// The platform's version, on the root's Version as a plugin's row says its own (core/build.h).
	result.SetValue(ibProtocol::ibSchema::ibAbout::Version, FormatVersion(GetBuildVersion()));
	result.SetValue(ibProtocol::ibSchema::ibAbout::Picture, ibBackendPicture::SendPicture(g_metaApplicationMetadataCLSID));
	result.SetValue(ibProtocol::ibSchema::ibAbout::User, session.GetUserInfo().m_strUserName);
	// Two languages, said apart: the one the session is spoken to in — its user's — and the platform's below (Locale), the
	// one it is spoken to in by default. A Russian user of a base on a Ukrainian machine read only «uk_UA» (2026-12-18).
	result.SetValue(ibProtocol::ibSchema::ibAbout::UserLocale, session.GetLocale());
	if (applicationInstance == nullptr)
		return;

	// WHERE THE BASE LIES is a file base's folder, said by the program that opened it. Any other base is an application
	// server's, and its person is given it by the address they came by, which their client knows and shows; what is behind
	// the server is said to nobody: it is not safe (Max, 2026-12-27).
	if (!applicationInstance->ServiceMode())
		result.SetValue(ibProtocol::ibSchema::ibAbout::Database, applicationInstance->GetFile());
	result.SetValue(ibProtocol::ibSchema::ibAbout::Program, applicationInstance->GetRunModeDescr());
	result.SetValue(ibProtocol::ibSchema::ibAbout::Locale, applicationInstance->GetLocale());

	// What the application says of itself — the words it has filled, under its caption.
	const ibMetaDataApplicationBase* const metaData = session.GetMetaData();
	if (const ibValueMetaObjectApplication* const root = metaData != nullptr ? metaData->GetRootMetaObject() : nullptr) {
		const std::pair<const char*, ibString> said[] = {
			{ ibProtocol::ibSchema::ibAbout::BriefInformation,              root->GetBriefInformation() },
			{ ibProtocol::ibSchema::ibAbout::DetailedInformation,           root->GetDetailedInformation() },
			{ ibProtocol::ibSchema::ibAbout::Copyright,                     root->GetCopyright() },
			{ ibProtocol::ibSchema::ibAbout::VendorInformationAddress,      root->GetVendorInformationAddress() },
			{ ibProtocol::ibSchema::ibAbout::ApplicationInformationAddress, root->GetApplicationInformationAddress() },
		};
		for (const auto& [word, text] : said)
			if (!text.IsEmpty()) {
				result.SetValue(ibProtocol::ibSchema::ibAbout::Application, root->GetSynonym());
				result.SetValue(word, text);
			}
	}

	// The plugins the process loaded — the dialog showed its block only when there were any.
	ibDataNode& plugins = result.Child(ibProtocol::ibSchema::ibAbout::Plugins);
	if (const ibPluginManager* const pluginManager = applicationInstance->GetPluginManager()) {
		for (const ibPluginManager::LoadedPlugin& plugin : pluginManager->Loaded()) {
			ibDataNode& row = plugins.AddChild(0, 0);
			row.SetValue(ibProtocol::ibSchema::ibAbout::Name, ibString::FromUTF8(plugin.m_info->name != nullptr ? plugin.m_info->name : "?"));
			row.SetValue(ibProtocol::ibSchema::ibAbout::Version, ibString::FromUTF8(plugin.m_info->version != nullptr ? plugin.m_info->version : ""));
		}
	}
}
