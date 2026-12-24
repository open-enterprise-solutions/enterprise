#ifndef __MCP_TOOL_METADATA_H__
#define __MCP_TOOL_METADATA_H__

// What the metadata tools share: those that read (mcpToolMetadata.cpp, common) and those that change the
// application (designer/mcpToolMetadataWrite.cpp).

#include "frmserver/mcp/mcpTool.h"

#include "backend/metadataApplication.h"

namespace ibMcpMetadata {

using ibArg = ibMcpTool::ibMcpArgument;

// ⭐ A CODE'S OR A DESCRIPTION'S FULL-TEXT FLAG, over MCP as in the inspector. The field is a metaobject of its own
// with no property for it: the flag is kept in the owner's holder of the field (ibPropertyPredefinedType), in the field's
// node beside its type, which is where the inspector writes it. metadata_get on the field's id says it, metadata_set on
// that id writes it there - the road metadata_set_type already takes for the field's type. Null for anything else.
ibProperty* PredefinedFullTextHolder(ibValueMetaObject* object, ibValueMetaObject** owner);

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
inline const ibArg& ArgKind()
{
	// 🛑 THE EXAMPLES ENDED IN `Enum`, WHICH IS NOT A KIND ANYTHING MAY BE ADDED AS. The metaobject
	// is an `Enumeration`; `Enum` is one VALUE inside one. A caller following this description to
	// the letter was refused — "A Enum cannot be added to 'Application'" — by the tool whose own
	// text had just told them to write it (2026-09-05, building a delivery note over this server).
	// An example in a description is read as a promise, and naming a kind that does not exist costs
	// more than naming none: the caller doubts the platform rather than the sentence.
	static const ibArg s_a(ibT("kind"), ibArg::Kind::Text,
		ibMcpText("The kind, spelled the way a script writes it: Catalog, Document, Enumeration, "
			  "InformationRegister, AccumulationRegister, Report, DataTool... The kinds that "
			  "live INSIDE something are named the same way - Attribute, TabularSection, and the "
			  "`Enum` that is one value of an Enumeration. metadata_accepts answers the exact list "
			  "a given parent takes, which beats trying kinds until one is let through."), /*required*/ true);
	return s_a;
}

inline const ibArg& ArgId()
{
	static const ibArg s_a(ibT("id"), ibArg::Kind::Whole,
		ibMcpText("The object's identity, as NodeId in a previous answer. Survives a rename, "
			  "and finds an attribute or a tabular section as readily as its owner."));
	return s_a;
}

inline const ibArg& ArgName()
{
	static const ibArg s_a(ibT("name"), ibArg::Kind::Text,
		ibMcpText("What to call it. Omitted, it gets the same generated name a click would give it."));
	return s_a;
}

} // namespace ibMcpMetadata

#endif
