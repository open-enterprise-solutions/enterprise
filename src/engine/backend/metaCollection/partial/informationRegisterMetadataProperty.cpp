#include "informationRegister.h"

// Which of its predefined attributes a record has, as its settings say: written by a document, it has the document, the line's number, the
// line's activity and its moment; its period - then too, or where it is periodic. The others are switched off and stay as they were
// declared, each with its number. Applied as the register is run - a new one, one read - and where its settings are changed: the mark is
// kept nowhere.
void ibValueMetaObjectInformationRegister::ApplyWriteMode()
{
	const auto present = [](ibValueMetaObjectAttributePredefined* attribute, bool exists) {
		if (exists) attribute->ClearFlag(metaDisableFlag);
		else        attribute->SetFlag(metaDisableFlag);
	};
	present(GetRegisterActive(),     HasRecorder());
	present(GetRegisterRecorder(),   HasRecorder());
	present(GetRegisterLineNumber(), HasRecorder());
	present(GetPointInTime(),        HasRecorder());
	present(GetRegisterPeriod(),     HasRecorder() || HasPeriod());
}

void ibValueMetaObjectInformationRegister::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	ApplyWriteMode();
	ibValueMetaObjectRegisterData::OnPropertyChanged(property, oldValue, newValue);
}