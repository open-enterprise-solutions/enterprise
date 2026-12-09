#include "propertyDynamicSource.h"

#include "backend/appData.h"
#include "backend/metaData.h"                 // ibMetaData::GetSourceFactory — resolve the source through the owner's application
#include "backend/query/queryableFactory.h"
#include "backend/query/queryable.h"
#include "core/serialize/dataBuilder.h"
#include "backend/compiler/value.h"
#include "backend/backend_picture.h"           // ibBackendPicture::SendPicture — a source's picture, by its id
#include "backend/metaCollection/genericData.h"  // ibValueMetaObjectGenericData — the metaobject a source reads


// The factory the list resolves THROUGH — the metadata it runs ON BEHALF OF (its owner's application). Its per-application
// factory descends to the global one INTERNALLY on a miss, so a bound list resolves ITS application's source (the fix for
// a copied list picking the original's columns). Entry is ALWAYS the metadata — no appData / active-metadata grab;
// a null owner-application resolves nothing. (CONST owner: the non-const GetMetaData wxFAILs.)
static ibQueryableFactory* ibDynamicSourceFactory(const ibPropertyObject* owner)
{
	const ibMetaData* md = owner != nullptr ? owner->GetMetaData() : nullptr;
	ibQueryableFactory* factory = md != nullptr ? md->GetSourceFactory() : nullptr;
	// No owner application → knock on the global base factory (the common/plugin one). It is empty today, so this is a
	// harmless safety net, not a source of the copy bug (which is fixed by resolving through the application when present).
	return factory != nullptr ? factory : ibApplicationInstance::GetQueryableFactory();
}

void ibPropertyDynamicSource::SetSource(const ibString& ns, const ibString& name)
{
	if (ibQueryableFactory* factory = ibDynamicSourceFactory(m_owner)) {
		ibQueryableSourceDescriptor* const descriptor = factory->FindDescriptor(ns, name);
		const std::shared_ptr<const ibBackendQueryable> source = descriptor != nullptr ? descriptor->CreateQueryable(nullptr, 0) : nullptr;
		SetTableId(source != nullptr ? (ibMetaId)source->GetQueryTableId() : ibNOT_FOUND);
	}
}

// Value = the source's table id (a stable variable id, NOT text).
bool ibPropertyDynamicSource::SetDataValue(const ibValue& varPropVal)
{
	ibQueryableFactory* factory = ibDynamicSourceFactory(m_owner);
	if (factory == nullptr)
		return false;
	const ibMetaId tableId = (ibMetaId)varPropVal.GetInteger();
	const bool resolved = factory->ResolveDescriptorById(tableId) != nullptr;   // a source answering to this very id
	SetTableId(resolved ? tableId : ibNOT_FOUND);
	return resolved;
}

bool ibPropertyDynamicSource::GetDataValue(ibValue& pvarPropVal) const
{
	const std::shared_ptr<const ibBackendQueryable> q = GetQueryable();
	pvarPropVal = ibValue(q != nullptr ? q->GetQueryTableId() : 0);
	return true;
}

// SAVE / LOAD — the source's table id VERBATIM (an Int; metadata-agnostic, stable within an application). On COPY the
// source already follows the main attribute's TYPE, which the standard metaobject copy
// remaps to the copy's id — the list is re-materialised from that type, so its queryable points at the copy with
// no remap here. A normal reopen resolves the stored id directly. (Deep dot-walk column bindings — the "leaves" —
// are handled by the source-description path, not this scalar source id.)
bool ibPropertyDynamicSource::ReadNodeValue(const ibDataValue& value)
{
	// ⭐⭐ THE ID IS STORED AS AN ID, AND RESOLVED LATER. Reading used to resolve first —
	// `SetQueryable(factory->ResolveById(id))` — and a source that does not resolve AT THIS MOMENT
	// (the metatypes are not registered yet, which is ordinary during a load) came back null, which
	// this property stores as "no source". The number was right there in the blob and was discarded.
	//
	// The variant resolves on demand, so nothing is lost by not resolving now — and a source that
	// really has been deleted still answers null when it is next asked, which is the truth about it.
	if (value.Kind() == ibDataKind::Number)
		SetTableId((ibMetaId)value.AsInt());
	return true;
}

bool ibPropertyDynamicSource::WriteNodeValue(ibDataValue& value) const
{
	// …AND WRITTEN THE SAME WAY IT IS READ. This used to write `GetQueryable()->GetQueryTableId()`,
	// so a list saved while its source could not be resolved right then wrote NOTHING — the same
	// loss as the read half, from the other side. The id is what is stored; whether it resolves
	// today is not a fact about the file.
	const ibQueryId tableId = GetTableId();
	if (tableId == ibNOT_FOUND)
		return true;   // no source picked → nothing to write
	value = ibDataValue::Int((int)tableId);
	return true;
}

#include "protocol/protocolStudio.h"   // ibProtocol::ibSchema::ibProperties — the row's keys

bool ibPropertyDynamicSource::GetProtocolValue(ibDataNode& row, ibReader reader)
{
	if (!ibProperty::GetProtocolValue(row, reader))
		return false;
	ibQueryableFactory* const factory = ibDynamicSourceFactory(m_owner);
	if (factory == nullptr)
		return true;
	for (ibQueryableSourceDescriptor* const descriptor : factory->GetDescriptors(ibQueryableSourceKind::Any)) {
		if (descriptor == nullptr)
			continue;
		const std::shared_ptr<const ibBackendQueryable> queryable = descriptor->CreateQueryable(nullptr, 0);
		const ibQueryId tableId = queryable != nullptr ? queryable->GetQueryTableId() : 0;
		if (tableId == 0 || tableId == ibNOT_FOUND)
			continue;   // a source with no table id (temp, computed) cannot be stored
		const ibMetaId place = static_cast<ibMetaId>(row.Children().size() + 1);
		ibDataNode& choice = row.AddChild(0, place);
		choice.SetValue(ibProtocol::ibSchema::ibProperties::Id, static_cast<std::int32_t>(tableId));
		choice.SetValue(ibProtocol::ibSchema::ibProperties::Title, descriptor->GetNamespace() + ibT(".") + descriptor->GetName());
		// …drawn as the desktop's drop-down draws it: the picture of the metaobject behind the source (its class's, as
		// CreateValueList draws a metaobject); a source with no metaobject behind it goes without.
		const ibValueMetaObjectGenericData* const metaObject = queryable->GetSourceMetaObject();
		if (metaObject != nullptr)
			choice.SetValue(ibProtocol::ibSchema::ibProperties::Picture,
				ibBackendPicture::SendPicture(metaObject->GetClassType()));
	}
	return true;
}
