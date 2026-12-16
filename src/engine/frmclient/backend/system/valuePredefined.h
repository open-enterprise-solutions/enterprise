#ifndef __VALUE_PREDEFINED_H__
#define __VALUE_PREDEFINED_H__

// ONE OF THE VALUES AN APPLICATION DECLARES — the engine's (backend/system/valuePredefined.h) as the client holds one: which
// metaobject, which of its declared values, how it reads. On the client it is one more value the server wrote; its
// class id is the engine's, and no application builds it into a reference here.

#include "frmclient/backend/compiler/value.h"
#include "core/description/typeDescription.h"

constexpr ibClassId g_predefinedValueCLSID = system_to_clsid("VL_CPRV");

class FRMCLIENT_API ibValuePredefined : public ibValue {
public:

	ibValuePredefined() : ibValue(ibValueTypes::TYPE_VALUE, true) {}
	ibValuePredefined(const ibAppMetaId& metaId, const ibGuid& guid, const ibString& written)
		: ibValue(ibValueTypes::TYPE_VALUE, true), m_metaId(metaId), m_guid(guid), m_written(written) {
	}

	virtual ibClassId GetClassType() const override { return g_predefinedValueCLSID; }
	virtual ibString GetString() const override { return m_written; }
	virtual bool IsEmpty() const override { return !m_metaId.IsOk() && m_written.IsEmpty(); }

	ibAppMetaId GetMetaId() const { return m_metaId; }
	const ibGuid& GetGuid() const { return m_guid; }

protected:

	virtual bool DoSerialize(class ibDataNode& node) const override;
	virtual bool DoDeserialize(const class ibDataNode& node) override;

private:

	ibAppMetaId m_metaId;   // the metaobject the value belongs to — the application's metaId, as a reference packs it
	ibGuid m_guid;          // which of its declared values — empty = the empty reference
	ibString m_written;     // how it reads: `CatalogRef.Goods.Chair`
};

// THE RUNTIME IS MADE HERE — the engine's: a declaration becomes a live reference against the application, which is
// the server's. Here every value comes back untouched, a declaration as it reads.
inline ibValue ibMaterializePredefinedValue(const ibValue& stored, const class ibMetaData* WXUNUSED(metaData))
{
	return stored;
}

#endif // __VALUE_PREDEFINED_H__
