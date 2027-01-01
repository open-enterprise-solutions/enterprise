#ifndef _VALUE_GUID_H__
#define _VALUE_GUID_H__

#include "backend/compiler/value.h"

class BACKEND_API ibValueGuid : public ibValue {
	public:

	operator ibGuid() const {
		return m_guid;
	}

	ibValueGuid();
	ibValueGuid(const ibGuid &guid);

	virtual bool Init();
	virtual bool Init(ibValue **paParams, const long lSizeArray);

	virtual ibString GetString() const {
		return m_guid.str();
	}

	// A text typed into a field of this type: the identifier it spells, and nothing for any other.
	virtual bool FindValue(const ibString& input, const class ibChoiceCondition& condition, std::vector<ibValue>& out) const override;

	//check is empty
	virtual bool IsEmpty() const { 
		return !m_guid.isValid(); 
	}

	//operator '=='
	virtual bool CompareValueEQ(const ibVariant &cParam) const {
		return m_guid == ibGuid(cParam.GetString());
	}

	//operator '!='
	virtual bool CompareValueNE(const ibVariant &cParam) const {
		return m_guid != ibGuid(cParam.GetString());
	}

	// …their order, and the hash that agrees with it: an identifier among identifiers, by its bytes.
	virtual int CompareValueLS(const ibVariant& cParam) const override;
	virtual size_t GetValueHash() const override;

	// ⭐ A PACKED FORM — the guid (its 16 bytes), the nil guid's included; read back from its text too, where a text
	// form carried it, and refused when that text is no guid.
	virtual bool DoSerialize(class ibDataNode& node) const override;
	virtual bool DoDeserialize(const class ibDataNode& node) override;

private:
	ibGuid m_guid;
};

// ⭐⭐ THE GUID A VALUE CARRIES — asked, not spelled out and read back.
//
// A guid value prints itself, so `ibGuid(value.GetString())` compiles and works and is two conversions
// of something that was already the answer: 36 characters written and parsed for every row of every
// scan. Worse, it reads as if the text were the identity, which is the belief that put a guid's
// SPELLING into a sixteen-byte key column.
//
// The fallback stays, and is the whole reason this is a function rather than a cast at each site: a
// value that genuinely holds a guid's TEXT (a script variable, a parameter someone typed) still
// answers correctly, and the sites that call this do not each decide how to handle that. Text that is
// no guid (an object handed where its reference belongs) raises; empty text is the nil guid.
BACKEND_API ibGuid GuidOf(const ibValue& value);

#endif // !_VALUEUUID_H__
