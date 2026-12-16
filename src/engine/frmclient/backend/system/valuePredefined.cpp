#include "frmclient/backend/system/valuePredefined.h"

#include "core/serialize/dataBuilder.h"

namespace {
const ibString kPredefinedMetaId = ibT("m");    // the same two field names a reference packs itself
const ibString kPredefinedGuid   = ibT("g");    // with — this IS that pair, held rather than resolved
const ibString kPredefinedText   = ibT("n");    // how it reads — the engine's: not `t`, the header's name for the type
}

bool ibValuePredefined::DoSerialize(ibDataNode& node) const
{
	node.SetValue(kPredefinedMetaId, m_metaId);
	node.SetValue(kPredefinedGuid, m_guid.str());
	node.SetValue(kPredefinedText, m_written);
	return true;
}

bool ibValuePredefined::DoDeserialize(const ibDataNode& node)
{
	m_metaId  = node.GetValue<ibAppMetaId>(kPredefinedMetaId);
	m_guid    = ibGuid(node.GetValue<ibString>(kPredefinedGuid));
	m_written = node.GetValue<ibString>(kPredefinedText);
	return true;
}
