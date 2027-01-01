////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko, wxwidgets community
//	Description : main frame window
////////////////////////////////////////////////////////////////////////////

#include "mainFrameWorkspace.h"

#include "win/dlg/functionAll.h"
#include "frmclient/win/picture.h"   // ibProtocolPicture — a picture from the server's bytes
#include "core/graphics/picture.h"

#include <wx/gdicmn.h>
#include <wx/iconbndl.h>

#include <algorithm>

ibFrontendMainFrameWorkspace::ibFrontendMainFrameWorkspace(std::unique_ptr<ibCommunicator> communicator,
	ibProcessSplashScreen& splash, const wxString& user, const wxString& password,
	const wxString& title, const wxPoint& pos, const wxSize& size)
	: ibFrontendMainFrame(std::move(communicator), ibProtocol::ibLogin::ibMode::Workspace, user, password, title, pos, size),
	m_splash(&splash)
{
}

void ibFrontendMainFrameWorkspace::OnConnected(const ibProtocolNode& answer)
{
	if (const ibSize size = ibPicture(answer.GetBinary(ibProtocol::ibLogin::Logo)).GetSize();
		size.m_width > 0 && size.m_height > 0 && m_splash != nullptr) {
		// …as large as it was drawn, and no larger than half the screen each way: a photograph is a splash too.
		const wxSize room = wxGetClientDisplayRect().GetSize() / 2;
		const double scale = std::min({ 1.0, static_cast<double>(room.x) / size.m_width, static_cast<double>(room.y) / size.m_height });
		m_splash->SetBitmap(ibProtocolPicture(answer, ibProtocol::ibLogin::Logo, wxRound(std::max(size.m_width, size.m_height) * scale)));
	}

	// The title takes the small one, the taskbar and the switch between windows the large: each drawn at its size.
	wxIconBundle icons;
	for (const int pixels : { 16, 24, 32, 48, 256 }) {
		wxIcon icon;
		if (const wxBitmap drawn = ibProtocolPicture(answer, ibProtocol::ibLogin::Icon, pixels); drawn.IsOk()) {
			icon.CopyFromBitmap(drawn);
			icons.AddIcon(icon);
		}
	}
	if (!icons.IsEmpty())
		SetIcons(icons);
}

void ibFrontendMainFrameWorkspace::CreateStartupPage()
{
	CreateSubSystem();
}

void ibFrontendMainFrameWorkspace::ShowSchema(ibProtocol::ibSchema::ibKind schema, const ibProtocolNode& shown)
{
	if (schema != ibProtocol::ibSchema::ibKind::AllFunctions) {
		ibFrontendMainFrame::ShowSchema(schema, shown);
		return;
	}

	// An item opened is the schema's own command — Open {Item}, as the navigation opens it; the default command type.
	ibDialogFunctionAll* dlg = new ibDialogFunctionAll(this, shown, [this](long long item) {
		ibProtocolNode params, answer;
		params.SetValue(ibProtocol::ibSchema::Schema, static_cast<int>(ibProtocol::ibSchema::ibKind::AllFunctions))
			.SetValue(ibProtocol::ibSchema::Command, static_cast<int>(ibProtocol::ibSchema::ibCommand::Open));
		params.Child(ibProtocol::ibSchema::Args).SetValue(ibProtocol::ibSchema::ibAllFunctions::Item, item);
		return Call(ibProtocol::ibMethod::Schema, params, answer);
	});
	dlg->Show();
}
