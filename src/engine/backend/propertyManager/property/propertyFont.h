#ifndef __PROPERTY_FONT_H__
#define __PROPERTY_FONT_H__

#include "backend/propertyManager/propertyObject.h"
#include "core/graphics/font.h"   // ibFont — the font, as data

//base property for "font"
class BACKEND_API ibPropertyFont : public ibProperty {
public:

	ibFont GetValueAsFont() const { ibFont font; font.FromString(m_propValue.GetString()); return font; }
	ibString GetValueAsString() const { return m_propValue.GetString(); }
	void SetValue(const ibFont& val) { m_propValue = ibVariant(ibString(val.ToString())); }
	void SetValue(const ibString& val) { m_propValue = ibVariant(val); }

	ibPropertyFont(ibPropertyCategory* cat, const ibString& name, const ibFont& f = ibFont())
		: ibProperty(cat, name, ibVariant(ibString(f.ToString())))
	{
	}

	ibPropertyFont(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibFont& f = ibFont())
		: ibProperty(cat, name, label, ibVariant(ibString(f.ToString())))
	{
	}

	ibPropertyFont(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibString& helpString, const ibFont& f = ibFont())
		: ibProperty(cat, name, label, helpString, ibVariant(ibString(f.ToString())))
	{
	}

	// Unset — no text, or one that says nothing (ibFont::IsOk); one with no size of its own is a font, the usual size.
	virtual bool IsEmptyProperty() const override { return !GetValueAsFont().IsOk(); }

	// set/get property data
	virtual bool SetDataValue(const ibValue& varPropVal);
	virtual bool GetDataValue(ibValue& pvarPropVal) const;

	//load & save object in control 

	// readable node value
	virtual bool ReadNodeValue(const ibDataValue& value) override;
	virtual bool WriteNodeValue(ibDataValue& value) const override;

public:

};

#endif