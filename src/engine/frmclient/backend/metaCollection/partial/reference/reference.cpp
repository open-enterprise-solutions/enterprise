#include "reference.h"

#include <algorithm>

#include "frmclient/backend/compiler/value.h"          // the empty reference, made of the node it came as
#include "frmclient/backend/serialize/dataProtocol.h"  // …read off the wire as it lies
#include "protocol/protocol.h"

std::map<ibClassId, std::vector<ibAppMetaId>>& ibValueReferenceDataObject::Targets()
{
	static std::map<ibClassId, std::vector<ibAppMetaId>> s_targets;
	return s_targets;
}

std::vector<ibAppMetaId> ibValueReferenceDataObject::ConvertToMetaIds(const std::vector<ibClassId>& clsids,
	const ibMetaData* WXUNUSED(metaData))
{
	std::vector<ibAppMetaId> ids;
	for (const ibClassId& clsid : clsids) {
		const auto found = Targets().find(clsid);
		if (found == Targets().end())
			continue;
		for (const ibAppMetaId& id : found->second)
			if (std::find(ids.begin(), ids.end(), id) == ids.end())
				ids.push_back(id);
	}
	return ids;
}

std::map<ibClassId, ibDataNode>& ibValueReferenceDataObject::EmptyRefs()
{
	static std::map<ibClassId, ibDataNode> s_empty;
	return s_empty;
}

ibValue ibValueReferenceDataObject::EmptyRef(const ibClassId& clsid)
{
	const auto found = EmptyRefs().find(clsid);
	return found != EmptyRefs().end() ? ibValue::FromNode(found->second) : ibValue();
}

void ibValueReferenceDataObject::ReadReferences(const ibProtocolNode& references)
{
	for (const ibProtocolNode& reference : references.Children()) {
		unsigned long long clsid = 0;
		if (!reference.GetString(ibProtocol::ibRequest::ibListSettings::Type).ToULongLong(&clsid) || clsid == 0)
			continue;
		std::vector<ibAppMetaId> ids;
		for (const ibProtocolNode& target : reference.GetList(ibProtocol::ibRequest::ibListSettings::Targets))
			ids.push_back(static_cast<ibMetaId>(target.AsInt()));
		Targets()[static_cast<ibClassId>(clsid)] = std::move(ids);
		const ibProtocolNode empty = reference.FindChild(ibProtocol::ibRequest::ibListSettings::Value);
		if (empty.IsNode())
			ibReadProtocolNode(empty, EmptyRefs()[static_cast<ibClassId>(clsid)]);
	}
}
