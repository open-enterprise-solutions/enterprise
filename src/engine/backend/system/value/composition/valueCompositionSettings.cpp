#include "backend/system/value/composition/valueCompositionSettings.h"
#include "backend/compiler/typeCtor.h"

#include "backend/backend_composition.h"   // the pairs that read a description on this side; ibStoredValue / ibStoreValue
#include "backend/backend_exception.h"
#include "backend/metadataApplication.h"   // the application a value is read back in — an ibMetaData
#include "backend/composition/dataComposer.h"
#include "backend/system/value/valueColour.h"
#include "backend/system/value/valueDataComposition.h"   // a schema is a report's, its own where it was made by itself
#include "backend/system/value/valueFont.h"
#include "backend/system/value/valueSpreadsheet.h"       // how a cell is aligned, in a script's words
#include "core/composition/compositionTheme.h"   // ibCompositionThemes — the palettes a report is painted in
#include "core/serialize/dataBuilder.h"          // ibDataNode

namespace {

// The child the description is written into — the value's own type stands beside it in the node.
const ibChar* const kChildDescription = ibT("description");

// ---- the platform's two lists, under a script's names ------------------------------------------------------------

const std::vector<std::pair<ibAppearanceParameter, const ibChar*>>& NamesOf(ibAppearanceParameter)
{
	static const std::vector<std::pair<ibAppearanceParameter, const ibChar*>> s_names = {
		{ ibAppearanceParameter::BackgroundColour,    ibT("BackgroundColour") },
		{ ibAppearanceParameter::TextColour,          ibT("TextColour") },
		{ ibAppearanceParameter::Font,                ibT("Font") },
		{ ibAppearanceParameter::HorizontalAlignment, ibT("HorizontalAlignment") },
		{ ibAppearanceParameter::Format,              ibT("Format") },
		{ ibAppearanceParameter::MarkNegative,        ibT("MarkNegative") },
		{ ibAppearanceParameter::Text,                ibT("Text") },
		{ ibAppearanceParameter::Visible,             ibT("Visible") },
		{ ibAppearanceParameter::ReadOnly,            ibT("ReadOnly") },
	};
	return s_names;
}

const std::vector<std::pair<ibOutputParameter, const ibChar*>>& NamesOf(ibOutputParameter)
{
	static const std::vector<std::pair<ibOutputParameter, const ibChar*>> s_names = {
		{ ibOutputParameter::Theme,          ibT("Theme") },
		{ ibOutputParameter::Title,          ibT("Title") },
		{ ibOutputParameter::ShowTitle,      ibT("ShowTitle") },
		{ ibOutputParameter::ShowFilter,     ibT("ShowFilter") },
		{ ibOutputParameter::ShowParameters, ibT("ShowParameters") },
		{ ibOutputParameter::ShowGrandTotal, ibT("ShowGrandTotal") },
		{ ibOutputParameter::ShowRowTotals,  ibT("ShowRowTotals") },
	};
	return s_names;
}

// A VALUE AS THE PARAMETER KEEPS IT — false, where it is not one of its own.
bool ToKept(ibAppearanceParameter parameter, const ibValue& value, ibValue& kept)
{
	kept = value;
	switch (parameter) {
	case ibAppearanceParameter::BackgroundColour:
	case ibAppearanceParameter::TextColour: {
		ibValueColour* colour = nullptr;
		ibColour said;
		if (value.ConvertToValue(colour) && colour != nullptr)
			return true;
		if (value.GetType() != ibValueTypes::TYPE_STRING || !said.FromString(value.GetString()))
			return false;
		kept = ibValue(new ibValueColour(said));
		return true;
	}
	case ibAppearanceParameter::Font: {
		ibValueFont* font = nullptr;
		return value.ConvertToValue(font) && font != nullptr;
	}
	case ibAppearanceParameter::HorizontalAlignment:
		return value.GetClassType() == ibValue::CreateEnumObject<ibValueEnumSpreadsheetHorizontalAlignment>(ibAlignmentHorz_Left).GetClassType();
	case ibAppearanceParameter::MarkNegative:
	case ibAppearanceParameter::Visible:
	case ibAppearanceParameter::ReadOnly:
		return value.GetType() == ibValueTypes::TYPE_BOOLEAN;
	default:
		kept = ibValue(value.GetString());
		return true;
	}
}

bool ToKept(ibOutputParameter parameter, const ibValue& value, ibValue& kept)
{
	if (parameter == ibOutputParameter::Theme) {
		for (const ibCompositionTheme* const theme : ibCompositionThemes())
			if (value.GetString().IsSameAs(theme->m_id, false)) {
				kept = ibValue(ibString(theme->m_id));
				return true;
			}
		return false;
	}
	if (!ibOutputParameterShows(parameter)) {
		kept = ibValue(value.GetString());
		return true;
	}
	if (value.GetClassType() != g_enumShowModeCLSID)
		return false;
	kept = ibValue(static_cast<int>(value.ConvertToEnumValue<ibShowMode>()));
	return true;
}

// …and as a script reads it.
ibValue FromKept(ibAppearanceParameter, const ibValue& kept) { return kept; }

ibValue FromKept(ibOutputParameter parameter, const ibValue& kept)
{
	return ibOutputParameterShows(parameter)
		? ibValue::CreateEnumObject<ibValueEnumShowMode>(static_cast<ibShowMode>(kept.GetInteger())) : kept;
}

// ---- the parts of a setting, and of a schema, each a type of its own (valueComposerSettings.h) -------------------

class ibValueCompositionFilter : public ibValueModelFilter {
public:
	ibValueCompositionFilter(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder) : ibValueModelFilter(owner, std::move(holder)) {}
};

class ibValueCompositionSort : public ibValueModelSort {
public:
	ibValueCompositionSort(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder) : ibValueModelSort(owner, std::move(holder)) {}
};

class ibValueCompositionGrouping : public ibValueModelGrouping {
public:
	ibValueCompositionGrouping(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder) : ibValueModelGrouping(owner, std::move(holder)) {}
};

class ibValueCompositionStructure : public ibValueModelStructure {
public:
	ibValueCompositionStructure(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder) : ibValueModelStructure(owner, std::move(holder)) {}
};

class ibValueCompositionSelectedFields : public ibValueModelSelectedFields {
public:
	ibValueCompositionSelectedFields(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder) : ibValueModelSelectedFields(owner, std::move(holder)) {}
};

class ibValueCompositionConditionalAppearance : public ibValueModelConditionalAppearance {
public:
	ibValueCompositionConditionalAppearance(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder)
		: ibValueModelConditionalAppearance(owner, std::move(holder)) {}
};

class ibValueCompositionParameterValues : public ibValueModelParameterValues {
public:
	ibValueCompositionParameterValues(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder) : ibValueModelParameterValues(owner, std::move(holder)) {}
};

class ibValueCompositionFields : public ibValueModelFields {
public:
	ibValueCompositionFields(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition, const ibDataDBComposer& composer)
		: ibValueModelFields(owner, std::move(holder), composition, composer) {}
};

class ibValueCompositionParameters : public ibValueModelParameters {
public:
	ibValueCompositionParameters(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition)
		: ibValueModelParameters(owner, std::move(holder), composition) {}
};

class ibValueCompositionResources : public ibValueModelResources {
public:
	ibValueCompositionResources(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition)
		: ibValueModelResources(owner, std::move(holder), composition) {}
};

class ibValueCompositionVariants : public ibValueModelVariants {
public:
	ibValueCompositionVariants(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition)
		: ibValueModelVariants(owner, std::move(holder), composition) {}
};

} // namespace

//////////////////////////////////////////////////////////////////////
//               a finite list of parameters                        //
//////////////////////////////////////////////////////////////////////

template <class Parameter>
ibValueCompositionParameterSet<Parameter>::ibValueCompositionParameterSet(ibValue* owner, std::unique_ptr<ibParameterSetHolder<Parameter>> holder)
	: ibValueHoldingOwner<ibValueDynamicMembers>(owner), m_holder(std::move(holder))
{
	this->m_members.Bind(this, &ibValueCompositionParameterSet::FillMembers);
}

template <class Parameter>
void ibValueCompositionParameterSet<Parameter>::FillMembers(ibMemberTable& helper) const
{
	for (const auto& [parameter, name] : NamesOf(Parameter()))
		helper.AppendProp(name, static_cast<std::int64_t>(parameter));
}

template <class Parameter>
bool ibValueCompositionParameterSet<Parameter>::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const ibValues* const values = m_holder->GetValues();
	if (values == nullptr)
		ibBackendRuntimeException::Error(_("The line has been deleted from the setting"));
	const Parameter parameter = static_cast<Parameter>(this->m_members.GetPropData(lPropNum));
	pvarPropVal = FromKept(parameter, ibStoredValue(values->ValueInForce(parameter), ibApplicationInstance::GetActiveMetaData()));
	return true;
}

template <class Parameter>
bool ibValueCompositionParameterSet<Parameter>::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	const Parameter parameter = static_cast<Parameter>(this->m_members.GetPropData(lPropNum));
	const bool given = varPropVal.GetType() != ibValueTypes::TYPE_EMPTY;
	ibValue kept;
	if (given && !ToKept(parameter, varPropVal, kept))
		ibBackendRuntimeException::Error(_("'%s' does not take the value '%s' of the type %s"),
			this->GetPropName(lPropNum), varPropVal.GetString(), varPropVal.GetClassName());
	ibValues* const values = m_holder->UserValues();
	if (values == nullptr)
		ibBackendRuntimeException::Error(_("The line has been deleted from the setting"));
	values->Say(parameter, given, given ? ibStoreValue(kept) : ibDataNode());
	m_holder->RefetchAll();
	return true;
}

template class BACKEND_API ibValueCompositionParameterSet<ibAppearanceParameter>;
template class BACKEND_API ibValueCompositionParameterSet<ibOutputParameter>;

//////////////////////////////////////////////////////////////////////
//               the setting                                        //
//////////////////////////////////////////////////////////////////////

// A SETTING THAT IS NOBODY'S — kept in the value itself, with a composer that reads nothing: a field is named as it is written.
class ibValueCompositionSettings::ibKeptSettings : public ibSettingsHolder {
public:

	virtual ibDataComposer& GetSettingsComposer() const override { return *m_composer; }
	virtual const ibSettingsDescription* GetSettingsDesc() const override { return &m_kept->m_settings; }
	virtual ibSettingsDescription* UserSettings() override { return &m_kept->m_settings; }
	virtual void RefetchAll() override {}
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_guid; }

	explicit ibKeptSettings(ibValueCompositionSettings* kept) : m_kept(kept), m_composer(std::make_unique<ibDataDBComposer>()) {}

private:

	ibValueCompositionSettings* m_kept;   // it holds the part this is held by
	std::unique_ptr<ibDataDBComposer> m_composer;
	ibUniqueKey m_guid;                   // of no source
};

// HOW A REPORT IS PRINTED, of the setting it stands in.
class ibValueCompositionSettings::ibOutputParametersHolder : public ibParameterSetHolder<ibOutputParameter> {
public:

	virtual const ibValues* GetValues() const override {
		const ibSettingsDescription* const settings = m_settings->GetSettingsDesc();
		return settings != nullptr ? &settings->m_outputParameters : nullptr;
	}
	virtual ibValues* UserValues() override {
		ibSettingsDescription* const settings = m_settings->UserSettings();
		return settings != nullptr ? &settings->m_outputParameters : nullptr;
	}
	virtual void RefetchAll() override { m_settings->RefetchAll(); }

	explicit ibOutputParametersHolder(const std::shared_ptr<ibSettingsHolder>& settings) : m_settings(settings) {}

private:

	const std::shared_ptr<ibSettingsHolder> m_settings;
};

ibValueCompositionSettings::ibValueCompositionSettings()
	: ibValueCompositionSettings(ibSettingsDescription())
{
}

ibValueCompositionSettings::ibValueCompositionSettings(const ibSettingsDescription& settings)
	: ibValueCompositionSettings(nullptr, std::make_shared<ibKeptSettings>(this))
{
	m_settings = settings;
}

ibValueCompositionSettings::ibValueCompositionSettings(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder)
	: ibValueHoldingOwner<ibValueDynamicMembers>(owner), m_holder(std::move(holder))
{
	m_members.Bind(this, &ibValueCompositionSettings::FillMembers);
}

ibValueCompositionSettings::~ibValueCompositionSettings() = default;

const ibSettingsDescription& ibValueCompositionSettings::GetSettingsDesc() const
{
	const ibSettingsDescription* const settings = m_holder->GetSettingsDesc();
	if (settings == nullptr)
		ibBackendRuntimeException::Error(_("The line has been deleted from the setting"));
	return *settings;
}

bool ibValueCompositionSettings::CompareValueEQ(const ibVariant& cParam) const
{
	ibValueCompositionSettings* other = nullptr;
	return cParam.ConvertToValue(other) && other != nullptr && GetSettingsDesc() == other->GetSettingsDesc();
}

bool ibValueCompositionSettings::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray > 0)
		m_settings = GetSettingsDesc(*paParams[0]);
	return true;
}

void ibValueCompositionSettings::FillMembers(ibMemberTable& helper) const
{
	helper.AppendConstructor(1, ibT("CompositionSettings(settings : CompositionSettings)"));

	static const std::pair<Part, const ibChar*> s_parts[] = {
		{ eFilter, ibT("Filter") }, { eSort, ibT("Sort") }, { eGrouping, ibT("Grouping") }, { eStructure, ibT("Structure") },
		{ eSelectedFields, ibT("SelectedFields") }, { eConditionalAppearance, ibT("ConditionalAppearance") },
		{ eParameters, ibT("Parameters") }, { eOutputParameters, ibT("OutputParameters") },
	};
	for (const auto& [part, name] : s_parts)
		if (HasPart(part))
			helper.AppendProp(name, true, false, static_cast<std::int64_t>(part));
}

bool ibValueCompositionSettings::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	pvarPropVal = GetPart(static_cast<Part>(m_members.GetPropData(lPropNum)));
	return true;
}

ibValue ibValueCompositionSettings::GetPart(Part part)
{
	if (part == eOutputParameters)
		return ibValue(new ibValueCompositionOutputParameters(this, std::make_unique<ibOutputParametersHolder>(m_holder)));

	// Kept: a line held is followed by the table it was taken from, so a part asked for twice is one table.
	if (m_parts[part] == nullptr) {
		ibValueModelSettings* made = nullptr;
		switch (part) {
		case eFilter:                made = new ibValueCompositionFilter(this, m_holder); break;
		case eSort:                  made = new ibValueCompositionSort(this, m_holder); break;
		case eGrouping:              made = new ibValueCompositionGrouping(this, m_holder); break;
		case eStructure:             made = new ibValueCompositionStructure(this, m_holder); break;
		case eSelectedFields:        made = new ibValueCompositionSelectedFields(this, m_holder); break;
		case eConditionalAppearance: made = new ibValueCompositionConditionalAppearance(this, m_holder); break;
		case eParameters:            made = new ibValueCompositionParameterValues(this, m_holder); break;
		default: return ibValue();
		}
		m_parts[part] = ibValueHoldPtr<ibValueModelSettings>(made);
	}
	return m_parts[part];
}

bool ibValueCompositionSettings::DoSerialize(ibDataNode& node) const
{
	return ibSettingsDescriptionMemory::WriteNode(node.Child(kChildDescription), GetSettingsDesc());
}

bool ibValueCompositionSettings::DoDeserialize(const ibDataNode& node)
{
	const auto description = node.FindChild(kChildDescription);
	return description && ibBackendSettingsDescriptionMemory::ReadNode(*description, m_settings);
}

ibSettingsDescription ibValueCompositionSettings::GetSettingsDesc(const ibValue& settings)
{
	ibValueCompositionSettings* given = nullptr;
	if (settings.GetType() == ibValueTypes::TYPE_EMPTY)
		return ibSettingsDescription();
	if (!settings.ConvertToValue(given) || given == nullptr)
		ibBackendRuntimeException::Error(_("Settings are given as CompositionSettings, not as %s"), settings.GetClassName());
	return given->GetSettingsDesc();
}

//////////////////////////////////////////////////////////////////////
//               the schema                                         //
//////////////////////////////////////////////////////////////////////

// A WRITE INTO THE SCHEMA — the report reads its source, its parameters and its variants anew at the next question.
class ibValueCompositionSchema::ibSchemaHolder : public ibSettingsHolder {
public:

	virtual ibDataComposer& GetSettingsComposer() const override { return m_report->GetModelComposer(); }
	virtual const ibSettingsDescription* GetSettingsDesc() const override { return &m_report->GetCompositionDesc().GetCompositionSettingsDesc(); }
	virtual ibSettingsDescription* UserSettings() override { return &m_report->GetCompositionDesc().GetCompositionSettingsDesc(); }
	virtual void RefetchAll() override { m_report->RefetchSource(); }
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_report->GetSourceGuid(); }
	virtual const ibCompositionDescription* GetSchemaDesc() const override { return &m_report->GetCompositionDesc(); }

	explicit ibSchemaHolder(ibValueDataComposition* report) : m_report(report) {}

private:

	ibValueDataComposition* m_report;   // held by the schema, which holds the part this is held by
};

ibValueCompositionSchema::ibValueCompositionSchema()
	: ibValueHoldingOwner<ibValueDynamicMembers>(nullptr), m_made(new ibValueDataComposition()), m_report(m_made)
{
	m_members.Bind(this, &ibValueCompositionSchema::FillMembers);
}

ibValueCompositionSchema::ibValueCompositionSchema(ibValueDataComposition* report)
	: ibValueHoldingOwner<ibValueDynamicMembers>(report), m_report(report)
{
	m_members.Bind(this, &ibValueCompositionSchema::FillMembers);
}

ibValueCompositionSchema::~ibValueCompositionSchema() = default;

const ibCompositionDescription& ibValueCompositionSchema::GetCompositionDesc() const
{
	return m_report->GetCompositionDesc();
}

bool ibValueCompositionSchema::CompareValueEQ(const ibVariant& cParam) const
{
	ibValueCompositionSchema* other = nullptr;
	return cParam.ConvertToValue(other) && other != nullptr && GetCompositionDesc() == other->GetCompositionDesc();
}

bool ibValueCompositionSchema::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray > 0 && !paParams[0]->IsEmpty())
		m_report->ApplyQueryText(paParams[0]->GetString());
	return true;
}

void ibValueCompositionSchema::FillMembers(ibMemberTable& helper) const
{
	helper.AppendConstructor(1, ibT("CompositionSchema(query = \"\" : string)"));

	helper.AppendProc(ibT("SetQueryText"), 1, ibT("SetQueryText(query : string)"));
	helper.AppendProp(ibT("QueryText"), true, false, enQueryText);
	helper.AppendProp(ibT("Fields"), true, false, eFields);
	helper.AppendProp(ibT("Parameters"), true, false, eParameters);
	helper.AppendProp(ibT("Resources"), true, false, eResources);
	helper.AppendProp(ibT("Variants"), true, false, eVariants);
	helper.AppendProp(ibT("DefaultSettings"), true, false, enDefaultSettings);
}

bool ibValueCompositionSchema::CallAsProc(const long lMethodNum, ibValue** paParams, const long /*lSizeArray*/)
{
	if (lMethodNum != enSetQueryText)
		return false;
	m_report->ApplyQueryText(paParams[0]->GetString());
	return true;
}

bool ibValueCompositionSchema::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const std::int64_t prop = m_members.GetPropData(lPropNum);
	if (prop == enQueryText) {
		pvarPropVal = GetCompositionDesc().m_query;
		return true;
	}
	m_report->EnsureSourceBuilt();   // its fields and its parameters are the query's
	if (prop == enDefaultSettings)
		pvarPropVal = GetPart(eVariants).ConvertToType<ibValueModelVariants>()->GetDefaultSettings();
	else
		pvarPropVal = GetPart(static_cast<Part>(prop));
	return true;
}

ibValue ibValueCompositionSchema::GetPart(Part part)
{
	if (m_parts[part] == nullptr) {
		const auto holder = std::make_shared<ibSchemaHolder>(m_report);
		ibValueModelSettings* made = nullptr;
		switch (part) {
		case eFields:     made = new ibValueCompositionFields(this, holder, *m_report, m_report->GetModelComposer()); break;
		case eParameters: made = new ibValueCompositionParameters(this, holder, *m_report); break;
		case eResources:  made = new ibValueCompositionResources(this, holder, *m_report); break;
		default:          made = new ibValueCompositionVariants(this, holder, *m_report); break;
		}
		m_parts[part] = ibValueHoldPtr<ibValueModelSettings>(made);
	}
	return m_parts[part];
}

bool ibValueCompositionSchema::DoSerialize(ibDataNode& node) const
{
	return ibCompositionDescriptionMemory::WriteNode(node.Child(kChildDescription), GetCompositionDesc());
}

bool ibValueCompositionSchema::DoDeserialize(const ibDataNode& node)
{
	const auto description = node.FindChild(kChildDescription);
	ibCompositionDescription composition;
	if (!description || !ibBackendCompositionDescriptionMemory::ReadNode(*description, composition))
		return false;
	m_report->SetCompositionDesc(composition);
	return true;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

ENUM_TYPE_REGISTER(ibValueEnumShowMode, "ShowMode", g_enumShowModeCLSID);

VALUE_TYPE_REGISTER(ibValueCompositionSettings, "CompositionSettings", g_valueCompositionSettingsCLSID);
VALUE_TYPE_REGISTER(ibValueCompositionSchema,   "CompositionSchema",   value_to_clsid("VL_CSCH"));

SYSTEM_TYPE_REGISTER(ibValueCompositionAppearance,             "CompositionAppearance",             system_to_clsid("VL_CAPR"));
SYSTEM_TYPE_REGISTER(ibValueCompositionOutputParameters,       "CompositionOutputParameters",       system_to_clsid("VL_COPR"));
SYSTEM_TYPE_REGISTER(ibValueCompositionFilter,                 "CompositionFilter",                 system_to_clsid("VL_CPFL"));
SYSTEM_TYPE_REGISTER(ibValueCompositionSort,                   "CompositionSort",                   system_to_clsid("VL_CPSR"));
SYSTEM_TYPE_REGISTER(ibValueCompositionGrouping,               "CompositionGrouping",               system_to_clsid("VL_CPGR"));
SYSTEM_TYPE_REGISTER(ibValueCompositionStructure,              "CompositionStructure",              system_to_clsid("VL_CPST"));
SYSTEM_TYPE_REGISTER(ibValueCompositionSelectedFields,         "CompositionSelectedFields",         system_to_clsid("VL_CPSF"));
SYSTEM_TYPE_REGISTER(ibValueCompositionConditionalAppearance,  "CompositionConditionalAppearance",  system_to_clsid("VL_CPCA"));
SYSTEM_TYPE_REGISTER(ibValueCompositionParameterValues,        "CompositionParameterValues",        system_to_clsid("VL_CPPV"));
SYSTEM_TYPE_REGISTER(ibValueCompositionFields,                 "CompositionFields",                 system_to_clsid("VL_CPFS"));
SYSTEM_TYPE_REGISTER(ibValueCompositionParameters,             "CompositionParameters",             system_to_clsid("VL_CPPR"));
SYSTEM_TYPE_REGISTER(ibValueCompositionResources,              "CompositionResources",              system_to_clsid("VL_CPRS"));
SYSTEM_TYPE_REGISTER(ibValueCompositionVariants,               "CompositionVariants",               system_to_clsid("VL_CPVR"));
