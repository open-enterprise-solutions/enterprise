#ifndef __VALUE_PREDEFINED_H__
#define __VALUE_PREDEFINED_H__

// ONE OF THE VALUES AN APPLICATION DECLARES — a predefined item (or the empty reference) as the studio writes it:
// which metaobject, which of its declared values, how it reads. Every description that holds a value of a reference
// type stores it so — a composer's parameter, a predefined item's cell, a field's choice parameter — and every one of
// them makes it live through the one door below. It was the composer's (valueComposerField.h) and the others reached
// into the composer for it (Max, 2026-12-15: "take it out of the composer and make it common").

#include "backend/compiler/value.h"
#include "core/description/typeDescription.h"

// ⭐⭐ A TECHNICAL TYPE, AND ITS FIRST JOB IS TO STAND IN A TYPE LIST. A parameter that admits `CatalogRef.Banks, Date`
// asks two different questions: a DATE is typed in, and a reference — with no data behind it while the application is
// being written — is one of the values the application DECLARES. So the references collapse into ONE entry: choose it,
// and the declared values of every admitted reference type are offered together (Max, 2026-08-28: "such a technical
// type is introduced precisely so that all those references can be selected by it").
//
// ⚠ SYSTEM — nobody writes `New PredefinedValue`. It is VENDED by the tier that owns it: the studio's window makes one
// when a declared value is chosen, and a description builds it back when it reads its own blob. The value factory is
// not that road. The class id's key stays `VL_CPRV`, the one every stored value carries.
constexpr ibClassId g_predefinedValueCLSID = system_to_clsid("VL_CPRV");

// ⭐⭐ AND IT IS WHAT GETS STORED — A DECLARATION, NOT A LIVE REFERENCE.
//
// A reference object is RUNTIME: it belongs to a session, it has a register of its own, it reads rows. Putting one into
// a description means creating runtime while an application is being LOADED — the type it names may be three branches
// away and not exist yet, and the load dies on a value that was saved perfectly well (Max, 2026-08-28: "the runtime
// must not leak in; the runtime is made at execution").
//
// So what the studio writes is what it is: the metaobject this names and which of its declared values — two plain
// fields, read and written like any other data. The RUNTIME reference is built from them at execution, against the
// application it runs in (ibMaterializePredefinedValue below).
class BACKEND_API ibValuePredefined : public ibValue {
public:
	ibValuePredefined() : ibValue(ibValueTypes::TYPE_VALUE, true) {}
	ibValuePredefined(const ibAppMetaId& metaId, const ibGuid& guid, const ibString& written)
		: ibValue(ibValueTypes::TYPE_VALUE, true), m_metaId(metaId), m_guid(guid), m_written(written) {
	}

	virtual ibClassId GetClassType() const override { return g_predefinedValueCLSID; }

	// WHAT A PERSON READS IN THE CELL — `CatalogRef.Goods.Chair`, as it was written. Held rather than recomputed: the
	// name is what the studio chose, and it must read the same before there is any application to ask.
	virtual ibString GetString() const override { return m_written; }

	// ⚠ AN EMPTY REFERENCE IS NOT AN EMPTY VALUE. `CatalogRef.Goods.EmptyRef` is a value of that type and a legitimate
	// thing to store — saying otherwise made it skipped on the way to the store, and the cell came back blank (journal,
	// 2026-08-29: `store: '…EmptyRef' empty=1 packed=0`). Empty here means only "this declaration names nothing at all".
	virtual bool IsEmpty() const override { return !m_metaId.IsOk() && m_written.IsEmpty(); }

	ibAppMetaId GetMetaId() const { return m_metaId; }
	const ibGuid& GetGuid() const { return m_guid; }

protected:
	virtual bool DoSerialize(class ibDataNode& node) const override;
	virtual bool DoDeserialize(const class ibDataNode& node) override;

private:
	ibAppMetaId m_metaId;   // the metaobject the value belongs to — the application's id, as a reference packs it
	ibGuid m_guid;          // which of its declared values — empty = the empty reference
	ibString m_written;     // how it reads: `CatalogRef.Goods.Chair`
};

// ⭐ THE RUNTIME IS MADE HERE AND NOWHERE EARLIER. A declaration becomes a live reference against the application
// handed in; anything else is already a value and comes back untouched. Called where a description is EXECUTED — a
// composition's parameters worked out, a predefined item's cells written, a choice narrowed.
BACKEND_API ibValue ibMaterializePredefinedValue(const ibValue& stored, const class ibMetaData* metaData);

#endif // __VALUE_PREDEFINED_H__
