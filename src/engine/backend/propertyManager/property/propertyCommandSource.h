#ifndef __PROPERTY_COMMAND_SOURCE_H__
#define __PROPERTY_COMMAND_SOURCE_H__

#include "backend/propertyManager/propertyObject.h"
#include "core/description/commandDescription.h"

class BACKEND_API ibBackendCommandReceiver;

// The button's COMMAND-source property — the command-door twin of ibPropertySource. It holds an
// ibCommandDescription (a command-hop path: own object / main attribute / table / general) and, like the
// source property, gets a registered FRONTEND picker (ibPGCommandSourceProperty — a "Kind" selector + a
// command-source DIALOG). The button binds to this instead of a flat id, and renders from the resolved command.
class BACKEND_API ibPropertyCommandSource : public ibProperty {
	// The owning property object (a button / a bar item) becomes the variant's factory — cast to ibBackendCommandReceiver,
	// its WalkCommand validates the binding. Mirrors ibPropertySource::CreateVariantData taking the property.
	static ibVariant CreateVariantData(const ibPropertyObject* property, const ibCommandDescription& desc, const ibString& display = ibEmptyString);
public:

#pragma region _value_
	// The binding address — the command-hop path stored in the variant (fed to the button, serialised here).
	ibCommandDescription& GetValueAsCommandDesc() const;
	// The binding rendered as its NAME — the same string the inspector cell shows ("<not selected>" if unbound).
	ibString GetValueAsString() const;

	void SetValue(const ibCommandDescription& desc, const ibString& display = ibEmptyString);

	// The part that runs the command — the button, the bar's item: it walks a binding and says whether it resolves.
	const ibBackendCommandReceiver* GetReceiver() const;
#pragma endregion

	ibPropertyCommandSource(ibPropertyCategory* cat, const ibString& name)
		: ibProperty(cat, name, CreateVariantData(cat->GetPropertyObject(), ibCommandDescription())) {}
	ibPropertyCommandSource(ibPropertyCategory* cat, const ibString& name, const ibString& label)
		: ibProperty(cat, name, label, CreateVariantData(cat->GetPropertyObject(), ibCommandDescription())) {}
	ibPropertyCommandSource(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibString& helpString)
		: ibProperty(cat, name, label, helpString, CreateVariantData(cat->GetPropertyObject(), ibCommandDescription())) {}

	virtual bool IsEmptyProperty() const;

	// set/get property data — a command source is not a script value (bound + run by the button, not read).
	virtual bool SetDataValue(const ibValue& varPropVal);
	virtual bool GetDataValue(ibValue& pvarPropVal) const;

	// Load & save — the DUMB command-hop path (ibCommandDescriptionMemory, symmetric to the source path).
	virtual bool ReadNodeValue(const ibDataValue& value) override;
	virtual bool WriteNodeValue(ibDataValue& value) const override;

	// Copy & paste — their OWN binary, as ibPropertySource's: a hop naming a command rides its GUID, so a paste
	// re-homes the binding onto the pasted command, not the original (#668). Transient — the first save re-emits raw.
	virtual bool CopyNodeValue(ibDataValue& value) const override;
	virtual bool PasteNodeValue(const ibDataValue& value) override;

	// …and the commands of the owner's form it may name, as the desktop's picker gathered them over the owner's command
	// door (advpropCommandSource.cpp): CommandTree, the form editor's (ibBackendCommandReceiver::WriteCommandTree).
	virtual bool GetProtocolValue(ibDataNode& row, ibReader reader) override;
};

#endif // !__PROPERTY_COMMAND_SOURCE_H__
