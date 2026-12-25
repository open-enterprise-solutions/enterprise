#include "variantTemplate.h"

// What it reads as — its kind.
ibString ibVariantTemplate::GetString() const
{
	if (m_templateDesc.GetType() == ibTemplateType::Spreadsheet)
		return _("Spreadsheet document");
	if (m_templateDesc.GetType() == ibTemplateType::Composer)
		return _("Data composer");
	return ibString();
}

void ibVariantTemplate::GetValueList(ibPropertyChoiceList& list)
{
	const std::pair<ibTemplateType, const ibChar*> types[] = {
		{ ibTemplateType::Spreadsheet, ibT("Spreadsheet") },
		{ ibTemplateType::Composer,    ibT("Composer") },
	};
	for (const auto& [type, name] : types) {
		const ibVariant value(new ibVariantTemplate(ibTemplateDescription(type)));
		list.Add(static_cast<long>(type), name, value.GetString(), value);
	}
}
