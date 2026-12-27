#include "field.h"
#include "core/graphics/picture.h"                 // ibPicture::CanRead — whether the file is one to be drawn
#include "core/serialize/dataBuilder.h"             // ibDataNode — the state written
#include "backend/appData.h"
#include "backend/fileRequest.h"                    // ibRequestLoadFile, ibRequestSaveFile — a file of the person's, and one to them
#include "backend/system/value/valueBinaryData.h"   // what the source holds

//****************************************************************************
//*                                Picture                                   *
//****************************************************************************

namespace {

// The most a field sends to be drawn: a picture past it is said by its name — opened, it is the whole file all the same.
constexpr std::size_t kMostShown = 8 * 1024 * 1024;

} // namespace

void ibFieldViewPicture::OnUpdate(ibDataNode& state, ibVisualHost* host)
{
	// Not in the studio: there the field shows no value.
	if (appData->StudioMode())
		return;

	ibValue value;
	ibValueBinaryData* file = nullptr;
	if (!GetField()->GetControlValue(value) || !value.ConvertToValue(file) || file->IsEmpty())
		return;
	state.SetValue(ibProtocol::ibForm::ibState::Text, file->GetName());
	if (file->GetLength() <= kMostShown && ibPicture::CanRead(file->GetBuffer()))
		state.SetValue(ibProtocol::ibForm::ibState::Picture, file->GetBuffer());
}

bool ibFieldViewPicture::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	ibValueField* const field = GetField();
	ibValue value;
	ibValueBinaryData* file = nullptr;
	switch (event) {
	case ibProtocol::ibEvent::ibKind::Open:
		if (field->GetControlValue(value) && value.ConvertToValue(file) && !file->IsEmpty())
			ibRequestSaveFile(file->GetBuffer(), !file->GetName().IsEmpty() ? file->GetName() : ibString(ibT("file")));
		return true;
	case ibProtocol::ibEvent::ibKind::Select: {
		// A read-only field takes none: nothing is asked and no event is raised.
		ibMemoryBuffer bytes;
		ibString name;
		if (field->IsReadOnly() || !ibRequestLoadFile(
				ibString(_("Pictures")) + ibT("|*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.svg|") + _("All files") + ibT("|*.*"), bytes, name))
			return true;
		const ibValuePtr<ibValueBinaryData> chosen(new ibValueBinaryData(bytes));
		chosen->SetName(name);
		field->SetControlValue(ibValue(chosen));
		break;
	}
	case ibProtocol::ibEvent::ibKind::Clear:
		if (field->IsReadOnly())
			return true;
		field->SetControlValue();
		break;
	default:
		return false;
	}
	field->CallAsEvent(m_eventOnChange, field->GetValue());
	return true;
}

//*******************************************************************
//*                              Data	                            *
//*******************************************************************

bool ibFieldViewPicture::ReadData(const ibDataNode& node)
{
	m_eventOnChange->SetNodeValue(node.GetProperty(m_eventOnChange->GetName()));
	return true;
}

bool ibFieldViewPicture::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_eventOnChange->GetName(), m_eventOnChange->GetNodeValue());
	return true;
}
