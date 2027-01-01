#ifndef __REPOSITORY_WINDOW_H__
#define __REPOSITORY_WINDOW_H__

// GROUP DEVELOPMENT — several people write one application, each in a base of their own, over a repository they share. A pane on the
// right of the studio that says two things, one under the other: what I have changed, and a button that puts it into the repository;
// what the others have put, and a button that takes it. Nothing is connected — what it is for, and the two ways in, and nothing else.
// The working copy and git are this computer's (ibApplicationRepository), the edited application the server's: it comes down as files and
// goes back so, by the doors the menu Application has (ibApplicationTree).

#include "deskgui/univ/aui/auibar.h"
#include "deskgui/univ/panel.h"
#include "deskgui/univ/ctrl/button.h"
#include "deskgui/univ/ctrl/choice.h"
#include "deskgui/univ/ctrl/listCtrl.h"
#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/ctrl/textCtrl.h"

#include "core/vcs/applicationRepository.h"

#include <functional>
#include <memory>
#include <vector>

class ibRepositoryWindow : public ibPanel {
public:

	// `author` — the person the session is: whose name the puts bear where git knows none.
	ibRepositoryWindow(wxWindow* parent, const wxString& author);

	// How it stands now, mine and the others': the edited application is written into the working copy whole and compared, and the
	// repository asked - when the pane is first opened, by the button and after a verb, not at every edit. The titles say what moment they
	// are true of.
	void RefreshRepository();

private:

	// The pane while nothing is connected, and while something is: one of the two is shown.
	ibPanel* CreateInvitation();
	ibPanel* CreateRepository();

	// `folder` - one everybody sees, which may be empty; else an address.
	void Connect(const wxString& address, bool folder);
	void Put();
	// The others' changes taken; where both changed one place the person says whose stays. False - nothing was taken.
	bool Take();
	void OnCommand(wxCommandEvent& event);              // the bar's
	void OnChangeActivated(wxListEvent& event);         // what is changed in the part
	void ShowHistory();

	// A verb of the repository, and how it stands after it; what refused it the person is told.
	void Command(const std::function<void()>& verb);
	bool Run(const std::function<void()>& verb);
	// The part a file is of, as the application names it; the application itself by its own name.
	wxString GetPartName(const ibString& path) const;

	std::unique_ptr<ibEditedApplication>     m_application;
	std::unique_ptr<ibApplicationRepository> m_copy;

	ibPanel*      m_invitation;
	ibPanel*      m_repository;

	ibStaticText* m_address;
	ibChoice*     m_branch;
	ibStaticText* m_changesTitle;
	ibListCtrl*   m_changes;
	ibTextCtrl*   m_text;                               // what has been done: the others read it
	ibButton*     m_put;
	ibStaticText* m_incomingTitle;
	ibListCtrl*   m_incoming;
	ibButton*     m_take;

	std::vector<ibString> m_paths;                      // the changes' files, a row each
};

#endif // !__REPOSITORY_WINDOW_H__
