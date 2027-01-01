#ifndef __VALUE_COMPOSITION_SETTINGS_H__
#define __VALUE_COMPOSITION_SETTINGS_H__

// ---------------------------------------------------------------------------
// A REPORT'S SCHEMA AND ITS SETTINGS AS A SCRIPT HOLDS THEM — one tree, and the path says whose a thing is:
//
//     schema = New CompositionSchema("SELECT … FROM AccumulationRegister.Sales.Turnovers(&From, &To)");
//     schema.Parameters.Find("From").Value = begins;                   // the parameter as it is DECLARED
//     settings = schema.Variants.Add("ByManager").Settings;            // one way of showing it…
//     settings.Filter.Add("Manager");  settings.Parameters.Add("From", yearBegins);
//     settings.Structure.Add(CompositionNodeKind.Grouping, "Manager").Settings.Sort.Add("Amount");   // a node has Settings too
//     report = New DataComposition(schema);  report.Variant = schema.Variants.Find("ByManager");
//     report.Settings.Filter.Find("Manager").RightValue = manager;     // …and the reader's, the one in force
//
// The description stays the model (core/description/compositionDescription.h): a line written here is that line, whoever's
// setting it stands in, and one body serves every storey (ibSettingsHolder says whose). What is read by a report is one
// setting whole — conditions of two storeys are not added up; a parameter alone is answered one by one: the value the
// setting in force gives it, else the declared one.
// ---------------------------------------------------------------------------

#include "backend/system/value/composition/valueComposerStructure.h"

#include <array>
#include <memory>

constexpr ibClassId g_enumShowModeCLSID = enum_to_clsid("EN_SHMD");
constexpr ibClassId g_valueCompositionSettingsCLSID = value_to_clsid("VL_CSET");

// WHETHER A PART OF THE PRINTOUT IS SHOWN — Auto: as the report does when nobody said anything (ibShowMode).
class BACKEND_API ibValueEnumShowMode : public ibValueEnumeration<ibShowMode> {
public:
	ibValueEnumShowMode() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibShowMode::Auto, ibT("Auto"), ibTRANSLATE("Auto"));
		AddEnumeration(ibShowMode::Show, ibT("Show"), ibTRANSLATE("Show"));
		AddEnumeration(ibShowMode::Hide, ibT("Hide"), ibTRANSLATE("Hide"));
	}
};

// WHOSE PARAMETERS THEY ARE, as ibSettingsHolder says it of a setting: read, and written - null where what they were said of is gone -
// and the owner told of a write.
template <class Parameter>
class ibParameterSetHolder {
public:

	using ibValues = ibParameterValuesDescription<Parameter>;

	virtual ~ibParameterSetHolder() = default;

	virtual const ibValues* GetValues() const = 0;
	virtual ibValues* UserValues() = 0;
	virtual void RefetchAll() = 0;
};

// HOW A VALUE IS SHOWN, AND HOW A REPORT IS PRINTED — the platform's finite lists (ibParameterValuesDescription), each parameter
// under its name: `rule.Appearance.TextColour = New Colour("200,0,0")`, `settings.OutputParameters.ShowFilter = ShowMode.Hide`.
// Undefined gives a parameter back to whoever stands above.
template <class Parameter>
class ibValueCompositionParameterSet : public ibValueHoldingOwner<ibValueDynamicMembers> {
public:

	using ibValues = ibParameterValuesDescription<Parameter>;

	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor

	ibValueCompositionParameterSet(ibValue* owner, std::unique_ptr<ibParameterSetHolder<Parameter>> holder);

private:

	const std::unique_ptr<ibParameterSetHolder<Parameter>> m_holder;
};

using ibValueCompositionAppearance       = ibValueCompositionParameterSet<ibAppearanceParameter>;
using ibValueCompositionOutputParameters = ibValueCompositionParameterSet<ibOutputParameter>;

// A SETTING — the filter, the sort, the structure, the fields shown, what stands out, the values given to the parameters: what a
// person arranges in the settings window. A report's in force, one variant's, or one kept by itself (`New CompositionSettings`,
// one read back by its key); given to another, it is copied.
class BACKEND_API ibValueCompositionSettings : public ibValueHoldingOwner<ibValueDynamicMembers> {
public:

	// A setting whoever's it is: a list's and what a program fixed have fewer parts, and are of this type.
	virtual ibClassId GetClassType() const override { return g_valueCompositionSettingsCLSID; }

	enum Part { eFilter = 0, eSort, eGrouping, eStructure, eSelectedFields, eConditionalAppearance, eParameters, eOutputParameters, ePartCount };

	// Nothing arranged — a setting that says nothing.
	virtual bool IsEmpty() const override { return !GetSettingsDesc().IsOk(); }
	virtual bool CompareValueEQ(const ibVariant& cParam) const override;
	virtual bool CompareValueNE(const ibVariant& cParam) const override { return !CompareValueEQ(cParam); }

	virtual bool Init(ibValue** paParams, const long lSizeArray) override;   // New CompositionSettings(settings) — a copy
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

	// The parts it has — a list has no structure, a report no flat grouping — and one of them.
	virtual bool HasPart(Part part) const { return part != eGrouping; }
	virtual ibValue GetPart(Part part);

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor

	const ibSettingsDescription& GetSettingsDesc() const;

	ibValueCompositionSettings();
	explicit ibValueCompositionSettings(const ibSettingsDescription& settings);
	// …the setting `owner` holds.
	ibValueCompositionSettings(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder);
	virtual ~ibValueCompositionSettings();

	// The setting a value is: Undefined is one that says nothing, and a value of any other type is refused.
	static ibSettingsDescription GetSettingsDesc(const ibValue& settings);

protected:

	virtual bool DoSerialize(class ibDataNode& node) const override;
	virtual bool DoDeserialize(const class ibDataNode& node) override;

private:

	class ibKeptSettings;             // the setting kept here, as its parts are read and written
	class ibOutputParametersHolder;   // …and its output parameters, whoever's it is

	const std::shared_ptr<ibSettingsHolder> m_holder;   // whose it is: asked by the setting, and by each part of it
	ibSettingsDescription m_settings;             // …kept here, where it is nobody's
	std::array<ibValueHoldPtr<ibValueModelSettings>, ePartCount> m_parts;
};

// THE SCHEMA — what is read and what is counted of it: the query and the fields it gives, the parameters it asks for, the
// resources, and the variants, the first of them the default setting. A report's own, or one made by itself — which is a
// report nobody has composed yet.
class BACKEND_API ibValueCompositionSchema : public ibValueHoldingOwner<ibValueDynamicMembers> {
public:

	virtual bool IsEmpty() const override { return !GetCompositionDesc().IsOk(); }
	virtual bool CompareValueEQ(const ibVariant& cParam) const override;
	virtual bool CompareValueNE(const ibVariant& cParam) const override { return !CompareValueEQ(cParam); }

	virtual bool Init(ibValue** paParams, const long lSizeArray) override;   // New CompositionSchema(query)
	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override;
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

	enum Part { eFields = 0, eParameters, eResources, eVariants, ePartCount };

	ibValue GetPart(Part part);

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor

	const ibCompositionDescription& GetCompositionDesc() const;

	ibValueCompositionSchema();
	explicit ibValueCompositionSchema(class ibValueDataComposition* report);   // …that report's
	virtual ~ibValueCompositionSchema();

protected:

	virtual bool DoSerialize(class ibDataNode& node) const override;
	virtual bool DoDeserialize(const class ibDataNode& node) override;

private:

	enum Prop { enQueryText = ePartCount, enDefaultSettings };   // …beside its parts
	enum Func { enSetQueryText = 0 };

	class ibSchemaHolder;   // a write into the schema, as its parts make one

	ibValuePtr<class ibValueDataComposition> m_made;   // the report it is the schema of, where it was made by itself
	class ibValueDataComposition* m_report;            // …and in any case: its owner, else the one above
	std::array<ibValueHoldPtr<ibValueModelSettings>, ePartCount> m_parts;
};

#endif // !__VALUE_COMPOSITION_SETTINGS_H__
