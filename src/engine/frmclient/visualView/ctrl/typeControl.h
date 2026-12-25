#ifndef _ATTRIBUTE_CONTROL_H__
#define _ATTRIBUTE_CONTROL_H__

// THE VALUE CHOICE — the old desktop's ibTypeControlFactory as a value cell of the
// client's settings windows asks it: settle the type a cell holds, and choose a value of it — a number on its calculator,
// a date on its calendar. A value of a type of the server's (a reference, an enum member) is chosen on the server: the
// next step of the protocol.

#include <functional>
#include <vector>

#include <wx/arrstr.h>
#include <wx/timer.h>
#include <wx/weakref.h>

#include "frmclient/frmclient.h"
#include "frmclient/backend/backend_type.h"
#include "frmclient/backend/compiler/value.h"
#include "protocol/protocolNode.h"

class FRMCLIENT_API ibControlFrame;
class ibBackendSourceColumn;

// WHAT A VALUE IS CHOSEN AMONG — the values offered, each said by its caption, the selected one marked: the server's
// quick choice (ibProtocol::ibRequest::ibChoice::Quick), its items standing for their order. None — the value chosen
// says it itself.
struct ibChooseValueRequest {
	std::vector<ibValue> m_values;
	wxArrayString        m_captions;
	int                  m_selected = wxNOT_FOUND;
};

// ⭐ WHAT A TEXT BEING TYPED MAY BE (#758) — a field's and a cell's editor alike: the text told after a pause (`ask`), what is
// answered of that very text (the State's AutoComplete) listed under it, one picked handed back by its place (`pick`). The focus
// and the keys stay in the text: the arrows walk the list, Enter picks the one marked, Escape closes it.
class ibTextCompleter : public wxEvtHandler {
public:

	ibTextCompleter(class ibTextCtrl* text, std::function<void(const wxString& typed)> ask, std::function<void(int place)> pick);
	virtual ~ibTextCompleter();

	// The State read: what it says of the text told is listed. Of another text, or answered already, it is let be.
	void Update(const ibProtocolNode& state);

private:

	class ibChoiceList;

	void OnText(wxCommandEvent& event);
	void OnTimer(wxTimerEvent& event);
	void OnCharHook(wxKeyEvent& event);
	void OnKillFocus(wxFocusEvent& event);
	void HideChoices();

	wxWeakRef<class ibTextCtrl> m_text;
	std::function<void(const wxString&)> m_ask;
	std::function<void(int)> m_pick;
	wxTimer      m_timer;
	int          m_wait;                 // the pause, in milliseconds — the server's when it says one
	wxString     m_asked;                // the text told and not answered yet; none — typed on since, or answered
	wxWeakRef<ibChoiceList> m_list;      // the text's child, gone with it; shown for the text as it stands alone
};

class FRMCLIENT_API ibTypeControlFactory : public ibBackendTypeSourceFactory {
public:

	// THE ONE DOOR a value is chosen through — a field's Select, a server's question: the values offered dropped as a list;
	// none offered — the type settled, then a primitive chosen on its calculator, its calendar or its list, a value of the
	// server's type on the server. The one picked goes to ownerValue->ChoiceProcessing.
	static bool ChooseValue(ibControlFrame* ownerValue, const ibChooseValueRequest& request = {}, wxWindow* parent = nullptr);

	virtual ibValue CreateValue() const override;

private:

	static bool SimpleChoice(ibControlFrame* ownerValue, const ibClassId& clsid, wxWindow* parent);
	// False: nothing to offer.
	static bool QuickChoice(ibControlFrame* ownerValue, const ibChooseValueRequest& request, wxWindow* parent);
};

#endif
