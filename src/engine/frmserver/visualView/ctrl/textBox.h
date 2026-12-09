#ifndef _TEXTBOX_H__
#define _TEXTBOX_H__

#include "window.h"

constexpr ibClassId g_controlTextBoxCLSID = control_to_clsid("CT_TEXT");

// A TEXT BOX — a multi-line text area on a form. It holds no text of its own: the text is the client's, as it
// was the editor widget's, so on the server it is a window like any other.
class ibValueTextBox : public ibValueWindow {
	public:

	ibValueTextBox();

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);        //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   //attribute value

	// Auto: the room there is, both ways.
	virtual int GetAutoStretch(int along) const override { return ibOrientation_Horizontal | ibOrientation_Vertical; }

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	//load & save object in control
	virtual bool ReadData(const ibDataNode& node);
	virtual bool WriteData(ibDataNode& node) const;
};

#endif
