#ifndef _FRMCLIENT_BACKEND_VALUE_VALUE_LIST_H__
#define _FRMCLIENT_BACKEND_VALUE_VALUE_LIST_H__

#include "frmclient/backend/compiler/value.h"

#include <vector>

// A VALUE LIST — the engine's (backend/system/value/valueList.h): what a condition of a filter that compares with a list
// holds. Its values, each with how it reads: a value of a type of the server's carries its words itself
// (ibValueSerializable), any other is read by them. Packed as the engine packs its own.
class FRMCLIENT_API ibValueValueList : public ibValue {
public:

	std::vector<ibValue> m_listValue;

	// …an object, of its kind, as the engine's is made — see ibValueColour
	ibValueValueList() : ibValue(ibValueTypes::TYPE_VALUE) {}
	ibValueValueList(const std::vector<ibValue>& listValue) : ibValue(ibValueTypes::TYPE_VALUE), m_listValue(listValue) {}

	virtual ibClassId GetClassType() const override { return g_valueListCLSID; }
	// Its items' presentations, in its order, by "; ".
	virtual ibString GetString() const override;
	virtual bool IsEmpty() const override { return m_listValue.empty(); }
	virtual bool CompareValueEQ(const ibVariant& value) const override;

protected:

	virtual bool DoSerialize(class ibDataNode& node) const override;
	virtual bool DoDeserialize(const class ibDataNode& node) override;
};

#endif
