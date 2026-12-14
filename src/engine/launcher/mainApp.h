#ifndef _MAINAPP_H__
#define _MAINAPP_H__

#include <wx/app.h>
#include "launcher.h"
#include "deskgui/app.h"

class ibAppLauncher :
	public ibWxApp {
public:
	wxString GetExeName() const override { return wxT("launcher"); }

	bool DoOnInit() override;

	// The process's language, as it was settled (ibSetProcessLocale): what the programs it starts are handed. Empty
	// when the machine could set none.
	const ibString& GetLocale() const { return m_locale; }

private:
	ibDialogLauncher* m_launcher = nullptr;
	ibString m_locale;
};

wxDECLARE_APP(ibAppLauncher);

#endif 