/////////////////////////////////////////////////////////////////////////////
// Name:        core/print/printParameters.cpp
// Purpose:     how a document goes on paper - its node
/////////////////////////////////////////////////////////////////////////////

#include "core/print/printParameters.h"

#include "core/serialize/dataBuilder.h"

// only what differs from the default is written, as a sheet's cell is

bool ibPrintParametersMemory::ReadNode(const ibDataValue& value, ibPrintParameters& printParams)
{
	printParams = ibPrintParameters();
	const auto node = value.AsChild();
	if (!node)
		return true;   // nothing said — the defaults

	node->GetValue(ibT("pageWidth"), printParams.m_pageWidth);
	node->GetValue(ibT("pageHeight"), printParams.m_pageHeight);
	if (node->FindField(ibT("orientation")))
		printParams.m_orientation = (ibPageOrientation)node->GetValue<std::int32_t>(ibT("orientation"));
	node->GetValue(ibT("marginLeft"), printParams.m_marginLeft);
	node->GetValue(ibT("marginTop"), printParams.m_marginTop);
	node->GetValue(ibT("marginRight"), printParams.m_marginRight);
	node->GetValue(ibT("marginBottom"), printParams.m_marginBottom);
	if (node->FindField(ibT("scale")))
		printParams.m_scale = (ibPrintScale)node->GetValue<std::int32_t>(ibT("scale"));
	node->GetValue(ibT("scalePercent"), printParams.m_scalePercent);
	return true;
}

bool ibPrintParametersMemory::WriteNode(ibDataValue& value, const ibPrintParameters& printParams)
{
	const ibPrintParameters byDefault;
	std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
	const auto write = [&node](const ibString& key, int number, int ordinary) {
		if (number != ordinary)
			node->AddField(key, ibDataValue::Int((std::int64_t)number));
	};
	write(ibT("pageWidth"), printParams.m_pageWidth, byDefault.m_pageWidth);
	write(ibT("pageHeight"), printParams.m_pageHeight, byDefault.m_pageHeight);
	write(ibT("orientation"), printParams.m_orientation, byDefault.m_orientation);
	write(ibT("marginLeft"), printParams.m_marginLeft, byDefault.m_marginLeft);
	write(ibT("marginTop"), printParams.m_marginTop, byDefault.m_marginTop);
	write(ibT("marginRight"), printParams.m_marginRight, byDefault.m_marginRight);
	write(ibT("marginBottom"), printParams.m_marginBottom, byDefault.m_marginBottom);
	write(ibT("scale"), printParams.m_scale, byDefault.m_scale);
	write(ibT("scalePercent"), printParams.m_scalePercent, byDefault.m_scalePercent);
	value = ibDataValue::Child(node);
	return true;
}
