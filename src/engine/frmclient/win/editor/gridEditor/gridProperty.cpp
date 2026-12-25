////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : grid property
////////////////////////////////////////////////////////////////////////////

#include "gridEditor.h"
#include "frmclient/mainFrame/mainFrame.h"
#include "frmclient/mainFrame/objinspect/objinspect.h"   // the desktop's comes through its mainFrame.h

void ibGridEditor::ibPropertyGridEditorSpreadsheet::ShowInspector()
{
	m_selection.clear(); bool hasBlocks = false;

	for (const ibGridBlockCoords& coords : m_view->GetSelectedBlocks()) {
		m_selection.push_back(coords); hasBlocks = true;
	}

	if (!hasBlocks) {
		ibGridBlockCoords coords(m_view->GetGridCursorRow(), m_view->GetGridCursorCol(),
			m_view->GetGridCursorRow(), m_view->GetGridCursorCol());
		m_selection.push_back(coords);
	}

	if (m_view->IsPropertyEnabled()) {

		if (!objectInspector->IsShownInspector())
			objectInspector->ShowInspector();

		objectInspector->SelectObject(this, true);
	}
}

void ibGridEditor::ibPropertyGridEditorSpreadsheet::OnPropertyCreated(ibProperty* property, const ibGridBlockCoords& coords)
{
	if (m_propertyName == property) {
		if (coords.GetTopLeft() != coords.GetBottomRight()) {
			wxString nameField = wxString::Format(wxT("R%iC%i:R%iC%i"),
				coords.GetTopRow() + 1,
				coords.GetLeftCol() + 1,
				coords.GetBottomRow() + 1,
				coords.GetRightCol() + 1
			);
			m_propertyName->SetValue(nameField);
		}
		else {
			wxString nameField = wxString::Format(wxT("R%iC%i"),
				coords.GetTopRow() + 1,
				coords.GetLeftCol() + 1
			);
			m_propertyName->SetValue(nameField);
		}
	}
	else if (m_propertyAlignHorz == property) {
		int horz, vert;
		m_view->GetCellAlignment(coords.GetTopRow(), coords.GetLeftCol(), &horz, &vert);
		m_propertyAlignHorz->SetValue(horz);
		m_propertyAlignVert->SetValue(vert);
	}
	else if (m_propertyOrient == property) {
		m_propertyOrient->SetValue(
			m_view->GetCellTextOrient(coords.GetTopRow(), coords.GetLeftCol())
		);
	}
	else if (m_propertyFont == property) {
		m_propertyFont->SetValue(m_view->GetCellFont(coords.GetTopRow(), coords.GetLeftCol()));
	}
	else if (m_propertyBackgroundColour == property) {
		m_propertyBackgroundColour->SetValue(m_view->GetCellBackgroundColour(coords.GetTopRow(), coords.GetLeftCol()));
	}
	else if (m_propertyTextColour == property) {
		m_propertyTextColour->SetValue(m_view->GetCellTextColour(coords.GetTopRow(), coords.GetLeftCol()));
	}
	else if (m_propertyLeftBorder == property || m_propertyRightBorder == property || m_propertyTopBorder == property || m_propertyBottomBorder == property || m_propertyColourBorder == property) {
		ibGridCellBorder borderLeft = m_view->GetCellBorderLeft(coords.GetTopRow(), coords.GetLeftCol());
		ibGridCellBorder borderRight = m_view->GetCellBorderRight(coords.GetTopRow(), coords.GetLeftCol());
		ibGridCellBorder borderTop = m_view->GetCellBorderTop(coords.GetTopRow(), coords.GetLeftCol());
		ibGridCellBorder borderBottom = m_view->GetCellBorderBottom(coords.GetTopRow(), coords.GetLeftCol());
		m_propertyLeftBorder->SetValue(borderLeft.m_style);
		m_propertyRightBorder->SetValue(borderRight.m_style);
		m_propertyTopBorder->SetValue(borderTop.m_style);
		m_propertyBottomBorder->SetValue(borderBottom.m_style);
		m_propertyColourBorder->SetValue(borderLeft.m_colour);
	}
	else if (m_propertyFitMode == property) {
		// The two enums share their values on purpose (see ibToGridFitMode); going through the one
		// translation is what keeps a mode added to the model from being silently unlistable here.
		m_propertyFitMode->SetValue((ibSpreadsheetFitMode)
			ibFromGridFitMode(m_view->GetCellFitMode(coords.GetTopRow(), coords.GetLeftCol())));
	}
	else if (m_propertyReadOnly == property) {
		m_propertyReadOnly->SetValue(m_view->IsCellReadOnly(coords.GetTopRow(), coords.GetLeftCol()));
	}
	else if (m_propertyAcrossSelection == property) {
		m_propertyAcrossSelection->SetValue(m_view->IsCellAcrossSelection(coords.GetTopRow(), coords.GetLeftCol()));
	}
	else if (m_propertyFillType == property) {
		if (m_view->GetTable()->CanGetValueAs(coords.GetTopRow(), coords.GetLeftCol(), s_strTypeTextOrString))
			m_propertyFillType->SetValue(ibSpreadsheetFillType::ibSpreadsheetFillType_StrText);
		else if (m_view->GetTable()->CanGetValueAs(coords.GetTopRow(), coords.GetLeftCol(), s_strTypeTemplate))
			m_propertyFillType->SetValue(ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate);
		else if (m_view->GetTable()->CanGetValueAs(coords.GetTopRow(), coords.GetLeftCol(), s_strTypeParameter))
			m_propertyFillType->SetValue(ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter);
	}
	else if (m_propertyText == property) {

		if (m_propertyFillType->GetValueAsEnum() == ibSpreadsheetFillType::ibSpreadsheetFillType_StrText) {
			void* value = m_view->GetTable()->GetValueAsCustom(coords.GetTopRow(), coords.GetLeftCol(), s_strTypeTextOrString);
			wxSharedPtr<wxString> textString =
				wxSharedPtr<wxString>(static_cast<wxString*>(value));
			m_propertyText->SetValue(ibString(*textString));
		}
		else if (m_propertyFillType->GetValueAsEnum() == ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate) {
			void* value = m_view->GetTable()->GetValueAsCustom(coords.GetTopRow(), coords.GetLeftCol(), s_strTypeTemplate);
			wxSharedPtr<wxString> textString =
				wxSharedPtr<wxString>(static_cast<wxString*>(value));
			m_propertyText->SetValue(ibString(*textString));
		}
		else if (m_propertyFillType->GetValueAsEnum() == ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter) {
			void* value = m_view->GetTable()->GetValueAsCustom(coords.GetTopRow(), coords.GetLeftCol(), s_strTypeParameter);
			wxSharedPtr<wxString> textString =
				wxSharedPtr<wxString>(static_cast<wxString*>(value));
			m_propertyText->SetValue(ibString(*textString));
		}
	}
	else if (m_propertyParameter == property) {
		void* value = m_view->GetTable()->GetValueAsCustom(coords.GetTopRow(), coords.GetLeftCol(), s_strTypeParameter);
		wxSharedPtr<wxString> textString =
			wxSharedPtr<wxString>(static_cast<wxString*>(value));
		m_propertyParameter->SetValue(*textString);
	}
	else if (m_propertyDetailsParameter == property) {
		m_propertyDetailsParameter->SetValue(m_view->GetCellDetailsParameter(coords.GetTopRow(), coords.GetLeftCol()));
	}
	else if (m_propertyFormat == property) {
		m_propertyFormat->SetValue(ibString(m_view->GetCellFormat(coords.GetTopRow(), coords.GetLeftCol())));
	}
}

void ibGridEditor::ibPropertyGridEditorSpreadsheet::OnPropertyChanged(ibProperty* property, const ibGridBlockCoords& coords)
{
	if (m_propertyFont == property) {
		m_view->SetCellFont(coords, m_propertyFont->GetValueAsFont());
	}
	else if (m_propertyBackgroundColour == property) {
		m_view->SetCellBackgroundColour(coords, m_propertyBackgroundColour->GetValueAsColour());
	}
	else if (m_propertyTextColour == property) {
		m_view->SetCellTextColour(coords, m_propertyTextColour->GetValueAsColour());
	}
	else if (m_propertyAlignHorz == property || m_propertyAlignVert == property) {
		m_view->SetCellAlignment(coords, m_propertyAlignHorz->GetValueAsInteger(), m_propertyAlignVert->GetValueAsInteger());
	}
	else if (m_propertyOrient == property) {
		m_view->SetCellTextOrient(coords, m_propertyOrient->GetValueAsInteger());
	}
	else if (m_propertyLeftBorder == property) {
		m_view->SetCellBorderLeft(coords, (wxPenStyle)m_propertyLeftBorder->GetValueAsEnum(), m_propertyColourBorder->GetValueAsColour());
	}
	else if (m_propertyRightBorder == property) {
		m_view->SetCellBorderRight(coords, (wxPenStyle)m_propertyRightBorder->GetValueAsEnum(), m_propertyColourBorder->GetValueAsColour());
	}
	else if (m_propertyTopBorder == property) {
		m_view->SetCellBorderTop(coords, (wxPenStyle)m_propertyTopBorder->GetValueAsEnum(), m_propertyColourBorder->GetValueAsColour());
	}
	else if (m_propertyBottomBorder == property) {
		m_view->SetCellBorderBottom(coords, (wxPenStyle)m_propertyBottomBorder->GetValueAsEnum(), m_propertyColourBorder->GetValueAsColour());
	}
	else if (m_propertyColourBorder == property) {
		m_view->SetCellBorderLeft(coords, (wxPenStyle)m_propertyLeftBorder->GetValueAsEnum(), m_propertyColourBorder->GetValueAsColour());
		m_view->SetCellBorderRight(coords, (wxPenStyle)m_propertyRightBorder->GetValueAsEnum(), m_propertyColourBorder->GetValueAsColour());
		m_view->SetCellBorderTop(coords, (wxPenStyle)m_propertyTopBorder->GetValueAsEnum(), m_propertyColourBorder->GetValueAsColour());
		m_view->SetCellBorderBottom(coords, (wxPenStyle)m_propertyBottomBorder->GetValueAsEnum(), m_propertyColourBorder->GetValueAsColour());
	}
	else if (m_propertyFitMode == property) {
		m_view->SetCellFitMode(coords, ibToGridFitMode(
			(ibSpreadsheetCellDescription::ibFitMode)m_propertyFitMode->GetValueAsEnum()));
	}
	else if (m_propertyReadOnly == property) {
		m_view->SetCellReadOnly(coords, m_propertyReadOnly->GetValueAsBoolean());
	}
	else if (m_propertyAcrossSelection == property) {
		m_view->SetCellAcrossSelection(coords, m_propertyAcrossSelection->GetValueAsBoolean());
	}
	else if (m_propertyFillType == property) {
		ibSpreadsheetFillType type = m_propertyFillType->GetValueAsEnum();
		for (int row = coords.GetTopRow(); row <= coords.GetBottomRow(); row++) {
			for (int col = coords.GetLeftCol(); col <= coords.GetRightCol(); col++) {
				if (type == ibSpreadsheetFillType::ibSpreadsheetFillType_StrText) {
					wxSharedPtr<wxString> ptr;
					ptr = static_cast<wxString*>(m_view->GetTable()->GetValueAsCustom(row, col, s_strTypeTextOrString));
					m_view->GetTable()->SetValueAsCustom(row, col, s_strTypeTextOrString, ptr.get());
				}
				else if (type == ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate) {
					wxSharedPtr<wxString> ptr;
					ptr = static_cast<wxString*>(m_view->GetTable()->GetValueAsCustom(row, col, s_strTypeTemplate));
					m_view->GetTable()->SetValueAsCustom(row, col, s_strTypeTemplate, ptr.get());
				}
				else if (type == ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter) {
					wxSharedPtr<wxString> ptr;
					ptr = static_cast<wxString*>(m_view->GetTable()->GetValueAsCustom(row, col, s_strTypeParameter));
					m_view->GetTable()->SetValueAsCustom(row, col, s_strTypeParameter, ptr.get());
				}
			}
		}
	}
	else if (m_propertyText == property) {
		m_view->SetCellValue(coords, m_propertyText->GetValueAsRawString());
	}
	else if (m_propertyParameter == property) {
		m_view->SetCellValue(coords, m_propertyParameter->GetValueAsString());
	}
	else if (m_propertyDetailsParameter == property) {
		m_view->SetCellDetailsParameter(coords, m_propertyDetailsParameter->GetValueAsString());
	}
	else if (m_propertyFormat == property) {
		m_view->SetCellFormat(coords, m_propertyFormat->GetValueAsRawString());
	}
}

#include "frmclient/backend/metadataApplication.h"

ibMetaData* ibGridEditor::ibPropertyGridEditorSpreadsheet::GetMetaData() const
{
	return appEnv::ActiveMetaData();
}

void ibGridEditor::ibPropertyGridEditorSpreadsheet::OnPropertyCreated(ibProperty* property)
{
	// a block the sheet no longer has is passed over: the selection is kept by the events, and the sheet takes rows away
	// behind it - the endless sheet trims its tail on a scroll, the cursor moves off a deleted row, and the inspector
	// asked the cell that was there (2026-11-11, a crash: a wheel up, GetValueAsCustom answered null)
	for (const auto& coords : m_selection)
		if (coords.GetTopRow() < m_view->GetNumberRows() && coords.GetLeftCol() < m_view->GetNumberCols())
			ibPropertyGridEditorSpreadsheet::OnPropertyCreated(property, coords);
}

void ibGridEditor::ibPropertyGridEditorSpreadsheet::OnPropertyRefresh()
{
	ibPropertyObject::OnPropertyRefresh();

	// Text and Parameter are the two faces of FillType — exactly one of them applies.
	const bool byParameter =
		m_propertyFillType->GetValueAsEnum() == ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter;
	HideProperty(m_propertyText, byParameter);
	HideProperty(m_propertyParameter, !byParameter);
}

void ibGridEditor::ibPropertyGridEditorSpreadsheet::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	// …as when it is shown (OnPropertyCreated)
	for (const ibGridBlockCoords& coords : m_selection)
		if (coords.GetTopRow() < m_view->GetNumberRows() && coords.GetLeftCol() < m_view->GetNumberCols())
			ibPropertyGridEditorSpreadsheet::OnPropertyChanged(property, coords);

	m_view->ForceRefresh();
}

void ibGridEditor::ibPropertyGridEditorSpreadsheet::OnSelectCell(ibGridEvent& event)
{
	if (event.Selecting()) {
		ibGridBlockCoords coords(event.GetRow(), event.GetCol(),
			event.GetRow(), event.GetCol());
		m_selection.push_back(coords);
		// …a cell come to — by the keyboard too — is no drawing picked: Delete is the cells' again
		m_view->SelectDrawing(ibNOT_FOUND);
	}
	else {
		m_selection.clear();
	}

	// the selection is the inspector's to show; the sheet repaints what the selection moved itself - painted whole
	// here too, the sheet flickered at every click, its heading strips erased and drawn again (2026-11-11, Max: "the
	// sheet flickers at any click"); a property changed paints it whole (OnPropertyChanged)
	if (m_view->IsPropertyEnabled())
		objectInspector->SelectObject(this, true);

	event.Skip();
}

void ibGridEditor::ibPropertyGridEditorSpreadsheet::OnSelectCells(ibGridRangeSelectEvent& event)
{
	if (event.Selecting()) {
		ibGridBlockCoords coords(event.GetTopRow(), event.GetLeftCol(),
			event.GetBottomRow(), event.GetRightCol());
		m_selection.push_back(coords);
	}
	else {
		m_selection.clear();
	}

	// …as a cell's (OnSelectCell)
	if (m_view->IsPropertyEnabled())
		objectInspector->SelectObject(this, true);

	event.Skip();
}

//*******************************************************************
//*                    ibPropertyGridEditorDrawing                  *
//*******************************************************************

#include "frmclient/backend/backend_picture.h"                                        // ibBackendPicture — the picture a source names
#include "frmclient/backend/propertyManager/property/variant/variantSerializable.h"   // the picture property's value — its node
#include "protocol/protocolStudio.h"                                                  // ibProtocol::ibSchema::ibProperties — its row's keys

const ibSpreadsheetDrawingDescription* ibGridEditor::ibPropertyGridEditorDrawing::GetDrawing() const
{
	return m_idx != ibNOT_FOUND && m_view->m_spreadsheetObject != nullptr ? m_view->m_spreadsheetObject->GetSpreadsheetDesc().GetDrawingByIdx(m_idx) : nullptr;
}

void ibGridEditor::ibPropertyGridEditorDrawing::ShowInspector()
{
	if (!objectInspector->IsShownInspector())
		objectInspector->ShowInspector();
	objectInspector->SelectObject(this, true);
}

void ibGridEditor::ibPropertyGridEditorDrawing::OnPropertyCreated(ibProperty* property)
{
	const ibSpreadsheetDrawingDescription* const drawing = GetDrawing();
	if (drawing == nullptr)
		return;
	if (m_propertyName == property)
		m_propertyName->SetValue(drawing->m_name);
	else if (m_propertyBorder == property)
		m_propertyBorder->SetValue(drawing->m_border.m_style);
	else if (m_propertyColourBorder == property)
		m_propertyColourBorder->SetValue(typeConv::ColourToWxColour(drawing->m_border.m_colour));
	else if (m_propertyWidthBorder == property)
		m_propertyWidthBorder->SetValue(drawing->m_border.m_width);
}

void ibGridEditor::ibPropertyGridEditorDrawing::OnPropertyChanged(ibProperty* property, const ibVariant& WXUNUSED(oldValue), const ibVariant& WXUNUSED(newValue))
{
	const ibSpreadsheetDrawingDescription* const shown = GetDrawing();
	if (shown == nullptr)
		return;
	ibSpreadsheetDrawingDescription drawing = *shown;
	if (m_propertyName == property)
		drawing.m_name = m_propertyName->GetValueAsString();
	else if (m_propertyBorder == property || m_propertyColourBorder == property || m_propertyWidthBorder == property) {
		drawing.m_border.m_width = std::max(static_cast<int>(m_propertyWidthBorder->GetValueAsUInteger()), 1);
		// …a colour unset is the line's default, kept so: what draws it draws a colour
		const wxColour colour = m_propertyColourBorder->GetValueAsColour();
		drawing.m_border.m_style = m_propertyBorder->GetValueAsEnum();
		drawing.m_border.m_colour = colour.IsOk() ? typeConv::WxColourToColour(colour) : ibSpreadsheetBorderDescription().m_colour;
	}
	else
		return;
	m_view->SetDrawing(m_idx, drawing);
}

//*******************************************************************
//*            ibPropertyGridEditorLine, …Rectangle                 *
//*******************************************************************

void ibGridEditor::ibPropertyGridEditorLine::OnPropertyCreated(ibProperty* property)
{
	const ibSpreadsheetDrawingDescription* const drawing = GetDrawing();
	if (drawing != nullptr && m_propertyRising == property)
		m_propertyRising->SetValue(drawing->m_shape.m_rising);
	else
		ibPropertyGridEditorDrawing::OnPropertyCreated(property);
}

void ibGridEditor::ibPropertyGridEditorLine::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	const ibSpreadsheetDrawingDescription* const shown = GetDrawing();
	if (shown == nullptr || m_propertyRising != property) {
		ibPropertyGridEditorDrawing::OnPropertyChanged(property, oldValue, newValue);
		return;
	}
	ibSpreadsheetDrawingDescription drawing = *shown;
	drawing.m_shape.m_rising = m_propertyRising->GetValueAsBoolean();
	m_view->SetDrawing(m_idx, drawing);
}

void ibGridEditor::ibPropertyGridEditorRectangle::OnPropertyCreated(ibProperty* property)
{
	const ibSpreadsheetDrawingDescription* const drawing = GetDrawing();
	if (drawing == nullptr || m_propertyBackground != property)
		ibPropertyGridEditorDrawing::OnPropertyCreated(property);
	else if (drawing->m_shape.m_backgroundColour.IsOk())
		m_propertyBackground->SetValue(typeConv::ColourToWxColour(drawing->m_shape.m_backgroundColour));
}

void ibGridEditor::ibPropertyGridEditorRectangle::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	const ibSpreadsheetDrawingDescription* const shown = GetDrawing();
	if (shown == nullptr || m_propertyBackground != property) {
		ibPropertyGridEditorDrawing::OnPropertyChanged(property, oldValue, newValue);
		return;
	}
	ibSpreadsheetDrawingDescription drawing = *shown;
	const wxColour colour = m_propertyBackground->GetValueAsColour();
	drawing.m_shape.m_backgroundColour = colour.IsOk() ? typeConv::WxColourToColour(colour) : ibColour();
	m_view->SetDrawing(m_idx, drawing);
}

//*******************************************************************
//*                    ibPropertyGridEditorPicture                  *
//*******************************************************************

ibDataNode ibGridEditor::ibPropertyGridEditorPicture::GetPictureRow() const
{
	ibDataNode row;
	row.SetValue(ibProtocol::ibSchema::ibProperties::Name, ibString(ibT("Picture")));
	row.SetValue(ibProtocol::ibSchema::ibProperties::Title, ibString(_("Picture")));
	row.SetValue(ibProtocol::ibSchema::ibProperties::Help, ibString(_("The picture shown: one of the engine's, one of the application's (read anew where the template is taken out of it, so a change to it shows), or one from a file, kept in the template.")));
	row.SetValue(ibProtocol::ibSchema::ibProperties::Class, ibString(ibT("ibPropertyPicture")));
	if (const ibSpreadsheetDrawingDescription* const drawing = GetDrawing()) {
		ibDataValue value;
		ibPictureDescriptionMemory::WriteNode(value, drawing->m_picture.m_pictureDesc);
		row.SetProperty(ibProtocol::ibSchema::ibProperties::Value, value);
	}
	for (const char* const name : { ibProtocol::ibSchema::ibProperties::Pictures, ibProtocol::ibSchema::ibProperties::ClassPictures }) {
		if (const auto list = m_view->m_pictureChoices.FindProperty(name))
			row.SetProperty(name, *list);
	}
	return row;
}

void ibGridEditor::ibPropertyGridEditorPicture::OnPropertyCreated(ibProperty* property)
{
	const ibSpreadsheetDrawingDescription* const drawing = GetDrawing();
	if (drawing == nullptr)
		return;
	if (m_propertySize == property)
		m_propertySize->SetValue(drawing->m_picture.m_size);
	else
		ibPropertyGridEditorDrawing::OnPropertyCreated(property);
}

void ibGridEditor::ibPropertyGridEditorPicture::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	const ibSpreadsheetDrawingDescription* const shown = GetDrawing();
	if (shown == nullptr)
		return;
	ibSpreadsheetDrawingDescription drawing = *shown;
	if (m_propertyPicture == property) {
		// …where its picture comes from, and the picture itself as this client has it from there
		ibPictureDescription source;
		ibPictureDescriptionMemory::ReadNode(ibVariantSerializable::GetNodeValue(newValue), source);
		drawing.m_picture.SetPicture(source, ibBackendPicture::GetServerPicture(source));
	}
	else if (m_propertySize == property)
		drawing.m_picture.m_size = m_propertySize->GetValueAsEnum();
	else {
		// …the box's own, its name and its line
		ibPropertyGridEditorDrawing::OnPropertyChanged(property, oldValue, newValue);
		return;
	}
	m_view->SetDrawing(m_idx, drawing);
}

