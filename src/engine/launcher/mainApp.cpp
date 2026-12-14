////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : launcher app
////////////////////////////////////////////////////////////////////////////

#include "mainApp.h"
#include "core/fileConfig.h"               // ibFileConfig - backend.conf, read
#include "core/fileSystem.h"               // ibBackendConfPath - where it is
#include "core/localization/locale.h"      // ibSetProcessLocale - the process's language

bool ibAppLauncher::DoOnInit()
{
	if (m_launcher)
		return false;

	// The command line first.
	if (!wxApp::OnInit())
		return false;

	// The image handlers are the window's: the core keeps its pictures as data and puts none up (core/graphics/picture.h).
	wxInitAllImageHandlers();

	// ibWxApp::OnInit already armed ibCrashGuard (deskgui/app.h, header-only). THE LAUNCHER HOLDS NO BASE — it lists
	// them and starts the programs that open them — so it stands on the core alone: its language is backend.conf's
	// Locale, settled as a base's process settles it (ibSetProcessLocale), its window speaks it and the programs it
	// starts are handed it (--locale).
	m_locale = ibSetProcessLocale(ibFileConfig(ibBackendConfPath()).Read(ibT("Locale")));

	m_launcher = new ibDialogLauncher(nullptr, wxID_ANY);

	m_launcher->Show();
	return true;
}

#include "core/diagnostics/leakTracker.h"

IB_LEAK_TRACKER_ARM();

wxIMPLEMENT_APP(ibAppLauncher);