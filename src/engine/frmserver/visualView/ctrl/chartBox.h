#ifndef _CHARTBOX_H__
#define _CHARTBOX_H__

#include "window.h"

class ibValueChartBox : public ibValueWindow {
	public:

	ibValueChartBox();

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
