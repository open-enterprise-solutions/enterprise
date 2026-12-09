#ifndef _FRMCLIENT_GENERATION_DATA_WND_H__
#define _FRMCLIENT_GENERATION_DATA_WND_H__

#include "deskgui/univ/ctrl/listCtrl.h"
#include "deskgui/univ/ctrl/button.h"
#include <wx/sizer.h>
#include "deskgui/univ/dialog.h"

#include "frmclient/backend/backend_core.h"   // ibAppMetaId
#include "protocol/protocolNode.h"

// THE OBJECT TO BASE A NEW ONE ON — the old desktop's ibDialogGeneration.What it lists
// the server sent (ibProtocol::ibRequest::ibKind::Generation) — a row per object generated, its Id, Caption and Picture, and
// the window's Picture; the desktop's read them of the application.
class ibDialogGeneration : public ibDialog {
	ibListCtrl* m_listData;
	ibButton* m_buttonOk;
	ibButton* m_buttonCancel;
	ibProtocolNode m_request;   // what the server sent — a row per child, in its order: a row's Id is its child's
public:

	bool ShowModal(ibAppMetaId& id);

	ibDialogGeneration(const ibProtocolNode& request);
	virtual ~ibDialogGeneration();

protected:
	virtual void OnListItemSelected(wxListEvent& event);
};

#endif
