#include "gridBox.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode (control -> node)
#include "backend/system/value/valueDataComposition.h"   // the source that turns this box into a report
#include "backend/settings/settingsComposer.h"            // the setting marked "restore on open" goes on here
#include "backend/metaCollection/partial/dataReport.h"   // ibReportParameter::ComposeOnOpen — read off the form's request
#include "backend/system/systemManager.h"                 // ibValueSystemFunction::Message — the platform's own way to speak
#include "frmserver/visualView/visualHost.h"              // IsStudioHost — a form being drawn neither restores nor composes
#include "frmserver/docView/templates/docViewSpreadsheet.h"   // the document it holds, and its view

#include "protocol/protocol.h"   // ibProtocol::ibForm::ibSpreadsheet::ibComposeState — what the sheet is to its report

#include <algorithm>   // std::max — a row asked before the first is the first
#include <limits>      // a fetch that asks for no part takes the rows from the first on, as many as there are

//***********************************************************************************
//*                           IMPLEMENT_DYNAMIC_CLASS                               *
//***********************************************************************************

// ⭐⭐ THE MODEL INSTALLS ITSELF HERE. Anything that IS a spreadsheet model — a hand-filled document,
// a composer — is handed in and the box shows the sheet THAT model holds. Nothing else is accepted,
// and the box keeps what it had rather than half-taking a value it cannot show.
//
// 🛑 THE MODEL, never a bare document description: the drill-down parameters and the edit mode live
// on the OBJECT, so installing a description alone leaves every cell bound to a name nothing answers
// to — the sheet looks right and stops opening anything.
bool ibValueGridBox::SetControlValue(const ibValue& varControlVal)
{
	ibValueSpreadsheetModel* model = varControlVal.ConvertToType<ibValueSpreadsheetModel>();
	if (model == nullptr)
		return false;

	m_spreadsheetModel = model;

	// The sheet on show follows the model it was given — the sheet is the model's — and its version
	// moves, so a client drops the sheet it holds and fetches the new one.
	m_gridDocument->SetSpreadsheetDocument(model->GetSpreadsheetDocument());
	m_composedSettings.reset();   // …composed elsewhere, if at all: nothing to say it is outdated against

	return true;
}

bool ibValueGridBox::GetControlValue(ibValue& pvarControlVal) const
{
	pvarControlVal = m_spreadsheetModel;
	return true;
}

//***********************************************************************************
//*                                 Value Notebook                                  *
//***********************************************************************************

ibValueGridBox::ibValueGridBox() : ibValueWindowComposite(),
m_spreadsheetModel(new ibValueSpreadsheetDocument()),   // nothing bound yet — a sheet of its own IS a model
m_gridDocument(new ibSheetGridBoxDocument()),
m_gridView(new ibSheetGridBoxView())
{
	m_gridView->SetDocument(m_gridDocument);
	m_gridDocument->SetSpreadsheetDocument(m_spreadsheetModel->GetSpreadsheetDocument());

	m_members.Bind(this, &ibValueGridBox::FillControlMembers);
	// ⭐ THE SOURCE TAKES EXACTLY TWO TYPES (Max, 2026-08-19): a **spreadsheet document** — the
	// hand-filled sheet, a printable form — and a **composition** — the report, which builds its own
	// document and brings the two verbs with it. Declared here so the picker offers those and
	// nothing else; the control then behaves by what it was actually given (see ResolveComposition).
	ibTypeDescription allowedSources;
	allowedSources.AppendMetaType(g_valueSpreadsheetCLSID);
	allowedSources.AppendMetaType(g_valueDataCompositionCLSID);
	m_propertySource->SetValue(allowedSources);
}

#include "frmserver/visualView/ctrl/form.h"

ibValueGridBox::~ibValueGridBox()
{
	*m_aliveToken = false;

	// ⭐ THE BOX IS GOING — TELL THE READ TO STOP. A report composes on a rented background run,
	// and a form closing is not the same moment as the composition dying: the run holds references
	// of its own, so without this it keeps reading against a session nobody is watching, on a
	// connection somebody else is waiting for (Max, 2026-08-19: "sorry, break off, we changed our
	// mind"). CancelFetch raises the same cooperative flag the interpreter obeys and waits the run
	// out — the walk polls it per row, so it stops at the next one.
	//
	// ASKED OF THE MODEL, not of a composition: whatever is bound answers, and a sheet that reads
	// nothing has nothing to stop.
	if (m_spreadsheetModel)
		m_spreadsheetModel->CancelFetch();

	delete m_gridView;   // the view first: it is the document's
	delete m_gridDocument;
}

ibView* ibValueGridBox::GetControlView() const
{
	return m_gridView;
}

//**********************************************************************************
//*                                  Life                                          *
//**********************************************************************************

void ibValueGridBox::OnUpdate(ibDataNode& state, ibVisualHost* host)
{
	ibValueWindowComposite::OnUpdate(state, host);

	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::Version, m_gridDocument->GetVersion());
	// …and whether it takes edits NOW — the document's, read each time: a script that turns editing on or off on a sheet
	// already on show (EnableEditing) is seen at the next frame, the sheet itself not read again.
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::ReadOnly, !m_gridDocument->GetSpreadsheet().IsEditable());
	// …and how it goes on paper, said the same way: the client's printout asks the sheet it holds.
	ibDataValue paper;
	ibPrintParametersMemory::WriteNode(paper, m_gridDocument->GetSpreadsheet().GetPrintParameters());
	state.SetField(ibProtocol::ibForm::ibSpreadsheet::PrintParameters, paper);

	// WHAT THE SHEET IS TO ITS REPORT — read each time, never kept: a run under way, else the setting it was composed
	// with against the one that composes now.
	ibProtocol::ibForm::ibSpreadsheet::ibComposeState composeState = ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composed;
	if (m_composeRuns > 0)
		composeState = ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composing;
	else if (m_composedSettings.has_value() && m_spreadsheetModel != nullptr
		&& !(*m_composedSettings == m_spreadsheetModel->GetModelComposer().GetCurrentSettingsDesc()))
		composeState = ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Outdated;
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::ComposeState, static_cast<std::int32_t>(composeState));

	// ⚠ THE SHEET ITSELF IS NOT IN THE FRAME — the client fetches it by its Version, off the thread its window draws on,
	// as a list its page. Carried here (2026-10-15, a round trip spared), a report's sheet rode the frame the window waits
	// for: 8 MB, a second written and a second more drawn, the start page white the while (2026-12-03).
}

void ibValueGridBox::OnCreated(ibVisualHost* host, bool firstCreated)
{
	// A JUST-DROPPED BOX PROVISIONS ITS OWN ATTRIBUTE — the same door every source control uses. Its
	// TYPE is the first type this box DECLARES it accepts (spreadsheet document), so there is nothing
	// to state twice.
	if (firstCreated)
		AutoBindNewSource(this);

	// THE BINDING IS HONOURED HERE TOO — the same moment every other source control takes its value
	// (a field, a table all read the bound attribute as they are shown). The form has
	// already handed it over at InitializeControl; taking it again is idempotent.
	RefreshModel();

	// ⚠ NOT FOR THE STUDIO'S PICTURE OF THE FORM: there the box is a picture of itself — running the report
	// while somebody is drawing the form would read live data into an editor, and slowly; and a person drawing
	// a form is not a reader whose settings these are.
	if (host->IsStudioHost())
		return;

	// ⭐⭐ THE SETTING MARKED "restore on open" IS PUT ON — HERE, BEFORE THE COMPOSE, because the compose
	// below must read by it. This is the moment a control has been handed its model (Max, 2026-08-26: *"it
	// fires when you assign the model, or on the created event — it happens once anyway"*), and it is the
	// FRONT's job: the back has no idea a form was opened.
	ApplyDefaultSettings();

	// ⭐⭐ COMPOSE ON OPEN — here, as the form opens, and nowhere else. This is the one moment that happens
	// once per opened form: OnUpdate runs again for every frame a client is sent, and a report re-reading
	// the database because a form was drawn again is not a feature.
	//
	// ⭐ A PARAMETER OF THE OPENING, NOT A PROPERTY OF THE CONTROL (Max, 2026-11-03): whoever opens the form knows
	// whether anything is left to ask — a report opened over a schema (ibOpenReportOver), one on the start page —
	// and says so in its request. The control only reads it.
	//
	// Through the control's own command rather than the model's verb, so it takes exactly the road
	// the button takes: the progress indicator, the background read, the failure message.
	ibValueForm* const form = GetOwnerForm();
	if (form != nullptr && form->GetFormRequest().Get(ibReportParameter::ComposeOnOpen).GetBoolean())
		CallAsAction(ibSpreadsheetModelCommand_Compose, form);
}

void ibValueGridBox::OnCleanup(ibVisualHost* host)
{
	// The form closed while a report was being built: the read stops at its next row (the destructor says
	// the same for a box that goes without its form having been shown).
	if (m_spreadsheetModel)
		m_spreadsheetModel->CancelFetch();
}

// ⭐ THE ADDRESS COMES FROM THE BINDING — the leaf of this box's source path, which for a report is
// the COMPOSER's metaId. What a person arranged belongs to what is shown, not to the widget: the
// box can be deleted and drawn again and the shelf is still theirs.
void ibValueGridBox::ApplyDefaultSettings()
{
	const ibGuid objectKey = SettingsObjectKey();
	if (!m_spreadsheetModel || !objectKey.isValid())
		return;   // nothing bound — nothing for a shelf to be about

	switch (ibRestoreDefaultComposerSettings(ibSettingsCategory::Composer, objectKey,
		m_spreadsheetModel->GetModelComposer(), GetMetaData())) {
	case ibDefaultSettingsOutcome::Missing:
		// ⚠ SAID OUT LOUD (Max, 2026-08-26: *"and if it cannot find that setting afterwards, it
		// complains"*). The person marked something to come back on open and it did not: what they
		// then see is the author's settings, which looks exactly like the mark being ignored.
		ibValueSystemFunction::Message(
			_("The settings marked to be restored on open could not be found"),
			ibStatusMessage::ibStatusMessage_Warning);
		break;
	case ibDefaultSettingsOutcome::Restored:
	case ibDefaultSettingsOutcome::None:
		break;   // nothing to say: it worked, or nobody asked for anything
	}
}

//**********************************************************************************
//*                                   Fetch                                        *
//**********************************************************************************

bool ibValueGridBox::Fetch(const ibDataNode& request, ibDataNode& response)
{
	// Of which sheet: the client takes it as the one of that version — the sheet's now, as the rows are: code may have
	// written to it since the frame that named one.
	response.SetValue(ibProtocol::ibForm::ibSpreadsheet::Version, m_gridDocument->GetVersion());
	return ibFetchSpreadsheet(m_gridDocument->GetSpreadsheet(), request, response);
}

bool ibFetchSpreadsheet(const ibSpreadsheetObject& document, ibDataNode& response)
{
	return ibFetchSpreadsheet(document, ibDataNode(), response);
}

bool ibFetchSpreadsheet(const ibSpreadsheetObject& document, const ibDataNode& request, ibDataNode& response)
{
	// The rows asked, as they are stored…
	const ibSpreadsheetDescription& desc = document.GetSpreadsheetDesc();
	if (!ibFetchSpreadsheet(desc, request, response))
		return false;

	// …each cell's text AS SHOWN — a caption in the document's language, a parameter by its value, a template filled in:
	// the document's to say, and the client's sheet holds no parameters.
	// A value is its bytes, read: the cells are written anew, each as it is or with its text as shown.
	ibDataNode written = *response.GetProperty(ibProtocol::ibForm::ibSpreadsheet::Sheet).AsChild();
	if (const auto cells = written.FindField(ibT("cells"))) {
		std::vector<ibDataValue> shown;
		for (const ibDataValue& entry : cells->AsArray()) {
			ibDataNode node = *entry.AsChild();
			const int row = node.GetValue<std::int32_t>(ibT("row")), col = node.GetValue<std::int32_t>(ibT("col"));
			const ibSpreadsheetCellDescription* const cell = desc.GetCell(row, col);
			ibString text;
			const bool isShown = cell != nullptr && document.GetShownValue(*cell, text);

			// …and a cell across selection the columns of its run (GetCellOverflowCols): the browser lays its text across
			// them as the desktop's grid does, and counts them by no rule of its own
			const int acrossCols = cell != nullptr && cell->m_acrossSelection ? desc.GetCellOverflowCols(row, col, desc.GetNumberCols()) : 0;

			if (!isShown && acrossCols == 0) {
				shown.push_back(entry);   // shown as it is stored: its entry as written, not a node made again and copied
				continue;
			}
			if (isShown) {
				node.SetField(ibT("value"), ibDataValue::String(text));
				node.SetField(ibT("fill"), ibDataValue::Int(static_cast<std::int64_t>(ibSpreadsheetFillType::ibSpreadsheetFillType_StrText)));
			}
			if (acrossCols > 0)
				node.SetField(ibT("acrossCols"), ibDataValue::Int(acrossCols));
			shown.push_back(ibDataValue::Child(std::make_shared<ibDataNode>(std::move(node))));
		}
		written.SetField(ibT("cells"), ibDataValue::Array(std::move(shown)));
	}

	response.SetField(ibProtocol::ibForm::ibSpreadsheet::Sheet, ibDataValue::Child(std::make_shared<ibDataNode>(std::move(written))));
	return true;
}

bool ibFetchSpreadsheet(const ibSpreadsheetDescription& spreadsheetDesc, const ibDataNode& request, ibDataNode& response)
{
	// THE SHEET IN THE FORM A TEMPLATE IS STORED IN (ibSpreadsheetDescriptionMemory::WriteNode): a client reads it back
	// the same way into a sheet of its own, and its editor shows that sheet as the desktop's shows its own. Whole, or the
	// part of its rows asked — a report's sheet is megabytes, and a client reads the rows it shows (2026-12-03).
	const int first = std::max(request.GetValue<std::int32_t>(ibProtocol::ibForm::ibSpreadsheet::Anchor), 0);
	const int count = request.FindField(ibProtocol::ibForm::ibSpreadsheet::Count)
		? request.GetValue<std::int32_t>(ibProtocol::ibForm::ibSpreadsheet::Count) : std::numeric_limits<int>::max();
	ibDataValue sheet;
	if (!ibSpreadsheetDescriptionMemory::WriteNode(sheet, spreadsheetDesc, first, count))
		return false;

	response.SetField(ibProtocol::ibForm::ibSpreadsheet::Sheet, sheet);
	// …and how long it is, the rows a part does not bring included — on to its pictures' corners (GetShownRows): a part
	// carries the pictures that start in it, and a picture below the last cell starts in a part the client reads too.
	response.SetValue(ibProtocol::ibForm::ibSpreadsheet::Rows, static_cast<std::int32_t>(spreadsheetDesc.GetShownRows()));
	return true;
}

bool ibChangeSpreadsheet(const ibDataNode& args, ibSpreadsheetDescription& spreadsheetDesc)
{
	const ibDataValue& sheet = args.GetProperty(ibProtocol::ibForm::ibSpreadsheet::Sheet);
	if (args.FindField(ibProtocol::ibForm::ibSpreadsheet::Count))
		return ibSpreadsheetDescriptionMemory::ReadNode(sheet, spreadsheetDesc,
			args.GetValue<std::int32_t>(ibProtocol::ibForm::ibSpreadsheet::Anchor), args.GetValue<std::int32_t>(ibProtocol::ibForm::ibSpreadsheet::Count));
	spreadsheetDesc = ibSpreadsheetDescription();
	return ibSpreadsheetDescriptionMemory::ReadNode(sheet, spreadsheetDesc);
}

//**********************************************************************************
//*                                   Data										   *
//**********************************************************************************

bool ibValueGridBox::ReadData(const ibDataNode& node)
{
	// ⭐ THE SOURCE IS PART OF THE CONTROL (Max, 2026-08-19: "you forgot the serialisation that
	// stores the source"). Everything else about a gridbox survived a save and the binding did not,
	// so a form reopened with the box pointing at nothing — and the report it was built for looked
	// like it had lost its composition.
	m_propertySource->SetNodeValue(node.GetProperty(m_propertySource->GetName()));
	// …and the click's handler, as a field keeps its own: a box read without it lost the one a studio named.
	m_eventOnDetailProcessing->SetNodeValue(node.GetProperty(m_eventOnDetailProcessing->GetName()));

	// The sheet a studio typed into travels with the control — read into the sheet the MODEL holds,
	// which with no source bound is the box's own document.
	if (m_spreadsheetModel) {
		ibSpreadsheetDescriptionMemory::ReadNode(node.GetProperty(ibT("Spreadsheet")),
			m_spreadsheetModel->GetSpreadsheetDocument()->GetSpreadsheetDesc());
	}
	return ibValueWindowComposite::ReadData(node);
}
bool ibValueGridBox::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertySource->GetName(), m_propertySource->GetNodeValue());
	node.SetProperty(m_eventOnDetailProcessing->GetName(), m_eventOnDetailProcessing->GetNodeValue());

	// ⭐ THE SHEET IS THE CONTROL'S ONLY WHEN NOTHING IS BOUND — the one a studio typed in (HasValueInControl). A bound
	// box shows what its source holds — a report's output, an attribute's document — taken again when the form opens
	// (RefreshModel), so writing it would keep a copy nobody reads back: into a saved form, and into every frame a
	// client is sent (100 KB re-written on each click in a report, for a patch that came out empty — the client takes
	// the sheet by its Version, Fetch).
	if (m_spreadsheetModel && HasValueInControl()) {
		ibDataValue spreadsheet;
		ibSpreadsheetDescriptionMemory::WriteNode(spreadsheet,
			m_spreadsheetModel->GetSpreadsheetDocument()->GetSpreadsheetDesc());
		node.SetProperty(ibT("Spreadsheet"), spreadsheet);
	}
	return ibValueWindowComposite::WriteData(node);
}

//***********************************************************************************
enum prop {
	eGridValue,
};

void ibValueGridBox::FillControlMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Value"), eGridValue);
}

bool ibValueGridBox::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	switch (m_members.GetPropData(lPropNum, this, &ibValueGridBox::FillControlMembers)) {
	case eGridValue:
		return SetControlValue(varPropVal);   // ONE door: a script assigns what the form binds
	}
	return ibValueFrame::SetPropVal(lPropNum, varPropVal);
}

bool ibValueGridBox::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (m_members.GetPropData(lPropNum, this, &ibValueGridBox::FillControlMembers)) {
	case eGridValue:
		return GetControlValue(pvarPropVal);
	}
	return ibValueFrame::GetPropVal(lPropNum, pvarPropVal);
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

CONTROL_TYPE_REGISTER(ibValueGridBox, "Spreadsheet", "Container", g_controlGridBoxCLSID);
