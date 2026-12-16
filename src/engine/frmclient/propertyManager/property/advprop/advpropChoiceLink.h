#ifndef __ADVPROP_CHOICE_LINK_H__
#define __ADVPROP_CHOICE_LINK_H__

#include "deskgui/univ/propgrid/propgrid.h"
#include "deskgui/univ/propgrid/props.h"
#include "frmclient/backend/backend_core.h"

class FRMCLIENT_API ibBackendProperty;

// -----------------------------------------------------------------------
// ibPGChoiceLinkProperty
// -----------------------------------------------------------------------

// ⭐ THE LINK BY TYPE — the row NAMES what governs this field, and the "…" opens the window where it is
// chosen (win/dlgs/choiceLink), exactly as its companion below does for the parameters.
//
// 🛑 IT WAS A DROP-DOWN ROW THAT UNFOLDED into a second one, and a row can show a name and nothing
// else. Choosing the field that decides this one's TYPE is a consequence an author cannot read off a
// name: they want the picture, the company the candidates keep, and a sentence saying what the choice
// would mean (Max, 2026-09-23). Typing is refused for the same reason as next door — a row that took
// text it cannot turn into a link would be answering a question it does not understand.
//
// The old desktop's, over the client's row: the name is
// the server's Presentation, the candidates the row's choices.
class ibPGChoiceLinkProperty : public ibPGProperty {
	IB_PG_DECLARE_PROPERTY_CLASS(ibPGChoiceLinkProperty);
public:

	ibPGChoiceLinkProperty(ibBackendProperty* property = nullptr, const wxString& label = ibPG_LABEL,
		const wxString& name = ibPG_LABEL, const ibVariant& value = ibVariant());

	virtual wxString ValueToString(ibVariant& value,
		ibPGPropValFormatFlags flags = ibPGPropValFormatFlags::Null) const override { return value.GetString(); }

	virtual bool StringToValue(ibVariant& variant, const wxString& text,
		ibPGPropValFormatFlags flags = ibPGPropValFormatFlags::Null) const override { return false; }

	// The click on "…" — the window edits a COPY and the value is posted only when it says something
	// changed, which is what keeps Cancel a real cancel all the way up to the property.
	virtual bool OnEvent(ibPropertyGrid* propgrid, wxWindow* primary, wxEvent& event) override;

protected:

	ibBackendProperty* m_property = nullptr;
};

// -----------------------------------------------------------------------
// ibPGChoiceParameterLinksProperty
// -----------------------------------------------------------------------

// The choice parameters are a TABLE, and a table is not edited on a property row: the row NAMES what it
// holds and the "…" opens the window where the rows live (win/dlgs/choiceParameters). Typing is refused
// for the same reason — a row that took text it cannot turn into rows would be answering a question it
// does not understand.
//
// The window's lists are the server's, brought on the row; a row without them names the rows and does not edit them
// (see the .cpp).
class ibPGChoiceParameterLinksProperty : public ibPGProperty {
	IB_PG_DECLARE_PROPERTY_CLASS(ibPGChoiceParameterLinksProperty);
public:

	ibPGChoiceParameterLinksProperty(ibBackendProperty* property = nullptr, const wxString& label = ibPG_LABEL,
		const wxString& name = ibPG_LABEL, const ibVariant& value = ibVariant());

	virtual wxString ValueToString(ibVariant& value,
		ibPGPropValFormatFlags flags = ibPGPropValFormatFlags::Null) const override { return value.GetString(); }

	virtual bool StringToValue(ibVariant& variant, const wxString& text,
		ibPGPropValFormatFlags flags = ibPGPropValFormatFlags::Null) const override { return false; }

	// The click on "…" — the window edits a COPY and the value is posted only when it says something changed.
	virtual bool OnEvent(ibPropertyGrid* propgrid, wxWindow* primary, wxEvent& event) override;

protected:

	ibBackendProperty* m_property = nullptr;
};

// -----------------------------------------------------------------------
// ibPGChoiceParametersProperty
// -----------------------------------------------------------------------

// …and the choice parameters (#773), the fixed values beside the links: a table too, its row naming what it holds and
// the "…" opening its window (win/dlgs/choiceParameters/choiceParameters.h).
class ibPGChoiceParametersProperty : public ibPGProperty {
	IB_PG_DECLARE_PROPERTY_CLASS(ibPGChoiceParametersProperty);
public:

	ibPGChoiceParametersProperty(ibBackendProperty* property = nullptr, const wxString& label = ibPG_LABEL,
		const wxString& name = ibPG_LABEL, const ibVariant& value = ibVariant());

	virtual wxString ValueToString(ibVariant& value,
		ibPGPropValFormatFlags flags = ibPGPropValFormatFlags::Null) const override { return value.GetString(); }

	virtual bool StringToValue(ibVariant& variant, const wxString& text,
		ibPGPropValFormatFlags flags = ibPGPropValFormatFlags::Null) const override { return false; }

	// The click on "…" — the window edits a COPY and the value is posted only when it says something changed.
	virtual bool OnEvent(ibPropertyGrid* propgrid, wxWindow* primary, wxEvent& event) override;

protected:

	ibBackendProperty* m_property = nullptr;
};

#endif
