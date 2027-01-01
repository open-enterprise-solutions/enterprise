#ifndef __WEB_ADDRESS_DIALOG_H__
#define __WEB_ADDRESS_DIALOG_H__

#include "deskgui/univ/dialog.h"
#include "deskgui/univ/aui/auibar.h"
#include "deskgui/univ/ctrl/listCtrl.h"
#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/ctrl/textCtrl.h"

#include "core/server/webConfig.h"
#include "protocol/protocolNode.h"

// THE BASE ON THE WEB — the studio's Administration → Web addresses.
//
// Above, its PUBLICATION on this computer: the name it has in the address and the port, Publish and Stop. The web server beside the program
// reads its folder (core/server/webConfig.h), and goes on when the studio is closed.
//
// Below, WHAT IT ANSWERS THERE beside its clients, on every web server that publishes it, as the server's schema holds it
// (frmserver/schema/studio/webAddress.h): what each kind offers, an HTTP service of the application, the assistant's channel - switched by its
// tick - and a path of a kind the person names. What the base refuses the person is told in its words, and the table is read again.
class ibDialogWebAddress : public ibDialog {
public:

	ibDialogWebAddress(wxWindow* parent, const ibProtocolNode& shown);

private:

	// How the base stands on the web now, and what may be done about it.
	void ShowPublication();
	// The table as the schema shows it; …asked of the server again.
	void Fill(const ibProtocolNode& shown);
	void Reload();

	void Publish();
	void Unpublish();
	// The server of the folder, started and come up; …asked to go and gone. False, and the person told why.
	bool StartServer(const ibWebConfig& config);
	bool StopServer(const ibWebConfig& config);

	void OnCommand(wxCommandEvent& event);
	void OnChecked(wxListEvent& event);
	void OnAdd();

	// The address a row answers at — whole while the base is served, else as it stands under any publication.
	wxString GetAddress(const ibString& path) const;
	void CopyAddress();

	struct ibRow {
		ibProtocolNode m_entry;
		bool           m_isRegistered;
	};

	ibAuiToolBar*      m_bar;
	ibTextCtrl*        m_name;
	ibTextCtrl*        m_port;
	ibStaticText*      m_state;
	ibListCtrl*        m_table;
	ibString           m_page;    // the base's page; empty - it is not served
	ibProtocolNode     m_shown;
	std::vector<ibRow> m_rows;    // the table's, in its order
};

#endif
