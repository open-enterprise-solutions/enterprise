#ifndef __CONSOLE_DIALOG_H__
#define __CONSOLE_DIALOG_H__

// THE CONSOLE'S DIALOGS — a cluster of the list, a base of a cluster, its administrator, its port. Each asks the cluster
// itself and closes once the cluster has done it: refused, it says why and stays, with what was typed.

#include <functional>
#include <utility>
#include <vector>

#include <wx/sizer.h>

#include "core/server/clusterConnection.h"
#include "deskgui/univ/ctrl/button.h"
#include "deskgui/univ/ctrl/checkBox.h"
#include "deskgui/univ/ctrl/choice.h"
#include "deskgui/univ/ctrl/radioButton.h"
#include "deskgui/univ/ctrl/spinCtrl.h"
#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/ctrl/textCtrl.h"
#include "deskgui/univ/dialog.h"

#include "clusterList.h"

// A kind of a base in a person's words - one the cluster does not know is said as it is written.
wxString ibGetKindText(const ibClusterInfo& info, const ibString& kind);

// Captions and their fields in two columns, a line of explanation under them, OK and Cancel.
class ibConsoleDialog : public ibDialog {
protected:

	ibConsoleDialog(wxWindow* parent, const wxString& title);

	ibTextCtrl* AddText(const wxString& caption, const wxString& value = wxEmptyString, long style = 0);
	// …with the field's own "..." — a folder chosen, or a file of `wildcard`.
	ibTextCtrl* AddPath(const wxString& caption, const wxString& value, const wxString& wildcard = wxEmptyString);
	void        AddField(const wxString& caption, wxWindow* field);
	// The caption with the field; the window grows and shrinks with them.
	void        ShowField(wxWindow* field, bool show);

	void AddNote(const wxString& text);
	void SetNote(const wxString& text);
	// OK — `accept` — and Cancel; `extra` stands before them.
	void AddButtons(const wxString& accept, wxWindow* extra = nullptr);
	void FitFields();

	// OK pressed: what the dialog is for is done here, and ends it (EndModal).
	virtual void OnAccept() = 0;

	// THE CLUSTER ASKED — nothing is pressed till it answers; refused, why, and the dialog stays. `done` — once it has.
	void Ask(ibClusterConnection& connection, const char* verb, ibDataNode& message, const wxString& waiting,
		std::function<void()> done);
	void Refuse(const wxString& why);

private:

	void SetWaiting(bool waiting);

	wxBoxSizer*                                  m_main;
	wxFlexGridSizer*                             m_fields;
	ibStaticText*                                m_note = nullptr;
	wxString                                     m_noteText;
	std::vector<std::pair<wxWindow*, wxWindow*>> m_rows;      // a caption and its field
	std::vector<wxWindow*>                       m_buttons;   // what is not, while the cluster is asked
};

// A CLUSTER OF THE LIST — this machine's by its folder, any by its address. The password is asked for with it and never
// kept.
class ibDialogCluster : public ibConsoleDialog {
public:
	ibDialogCluster(wxWindow* parent, const ibClusterEntry* entry);

	ibClusterEntry GetEntry() const;
	ibString       GetPassword() const { return m_password->GetValue(); }

private:
	virtual void OnAccept() override;
	void OnPlaceChanged(wxCommandEvent& event);
	void UpdatePlace();

	ibTextCtrl*    m_name;
	ibRadioButton* m_local;
	ibRadioButton* m_remote;
	ibTextCtrl*    m_folder;
	ibTextCtrl*    m_address;
	ibTextCtrl*    m_user;
	ibTextCtrl*    m_password;
	ibTextCtrl*    m_trusted;
};

// A BASE OF A CLUSTER — added, or changed (`base`). The kinds are the cluster's.
class ibDialogBase : public ibConsoleDialog {
public:
	ibDialogBase(wxWindow* parent, ibClusterConnection& connection, const ibConfiguredInstance* base);

private:
	virtual void OnAccept() override;
	void OnCheck(wxCommandEvent& event);
	void OnKindChanged(wxCommandEvent& event);
	void UpdateKind();
	const ibClusterKind* GetKind() const;
	bool                 IsFile() const;

	// The base as the fields say it, into the message.
	void WriteBase(ibDataNode& message) const;

	ibClusterConnection& m_connection;
	const bool           m_exists;       // changed, not added
	ibTextCtrl*          m_name;
	ibChoice*            m_kind;
	ibTextCtrl*          m_path;
	ibTextCtrl*          m_server;
	ibTextCtrl*          m_port;
	ibTextCtrl*          m_database;
	ibTextCtrl*          m_user;
	ibTextCtrl*          m_password;
	ibCheckBox*          m_create = nullptr;
	ibSpinCtrl*          m_processes;
	ibButton*            m_check;
};

// AN ADMINISTRATOR OF A CLUSTER — added, or given another password (`name`).
class ibDialogAdministrator : public ibConsoleDialog {
public:
	ibDialogAdministrator(wxWindow* parent, ibClusterConnection& connection, const ibString& name);

private:
	virtual void OnAccept() override;

	ibClusterConnection& m_connection;
	ibTextCtrl*          m_name;
	ibTextCtrl*          m_password;
	ibTextCtrl*          m_repeated;
};

// WHERE A CLUSTER LISTENS — its address and its port.
class ibDialogListener : public ibConsoleDialog {
public:
	ibDialogListener(wxWindow* parent, ibClusterConnection& connection);

	int GetPort() const { return m_port->GetValue(); }

private:
	virtual void OnAccept() override;
	void OnScopeChanged(wxCommandEvent& event);

	ibClusterConnection& m_connection;
	ibRadioButton*       m_machine;
	ibRadioButton*       m_everywhere;
	ibRadioButton*       m_one;
	ibTextCtrl*          m_host;
	ibSpinCtrl*          m_port;
};

#endif
