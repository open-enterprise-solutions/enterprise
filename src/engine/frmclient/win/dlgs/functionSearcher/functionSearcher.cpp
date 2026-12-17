////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : function list window
////////////////////////////////////////////////////////////////////////////

#include "functionSearcher.h"

#include "deskgui/artProvider.h"
#include "frmclient/docView/tabDocument.h"

#include "frmclient/win/editor/codeEditor/codeEditor.h"
#include "core/compiler/scriptParseCode.h"
#include "protocol/protocolStudio.h"   // ibProtocol::ibView::ibModule

#include <wx/settings.h>   // wxSystemSettings — the grey of a handler not written yet

#include <algorithm>
#include <numeric>   // std::iota — the rows' order before a sort

#define ICON_SIZE 16

ibFunctionList::ibFunctionList(ibTabDocument* moduleDoc, ibCodeEditor* parent)
	: ibDialog(parent, wxID_ANY, _("Procedures and functions"), wxDefaultPosition, wxDefaultSize,
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER), m_docModule(moduleDoc), m_codeEditor(parent)
{
	// The window wears the picture of the button that opens it.
	SetIcon(wxArtProvider::GetIcon(wxART_PROC_AND_FUNC, wxART_DOC_MODULE, FromDIP(wxSize(16, 16))));

	m_OK = new ibButton(this, wxID_ANY, _("OK"));
	m_OK->Connect(wxEVT_BUTTON, wxCommandEventHandler(ibFunctionList::OnButtonOk), nullptr, this);
	m_Cancel = new ibButton(this, wxID_ANY, _("Cancel"));
	m_Cancel->Connect(wxEVT_BUTTON, wxCommandEventHandler(ibFunctionList::OnButtonCancel), nullptr, this);

	m_Sort = new ibCheckBox(this, wxID_ANY, _("Sort"));
	m_Sort->Connect(wxEVT_CHECKBOX, wxCommandEventHandler(ibFunctionList::OnCheckBoxSort), nullptr, this);

	wxBoxSizer* boxsizerList = new wxBoxSizer(wxHORIZONTAL);

	m_listProcedures = new ibListCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_NO_HEADER);
	m_listProcedures->AppendColumn(_("Procedures and functions"));
	// The one column fills the list at any size of the window — no horizontal scrollbar under a name that fits.
	m_listProcedures->Bind(wxEVT_SIZE, [this](wxSizeEvent& event) {
		m_listProcedures->SetColumnWidth(0,
			std::max(0, event.GetSize().x - m_listProcedures->GetScrollbarSize(wxVERTICAL) - FromDIP(6)));
		event.Skip();
	});

	m_listProcedures->Connect(wxEVT_LIST_ITEM_SELECTED, wxListEventHandler(ibFunctionList::OnItemSelected), nullptr, this);

	wxImageList* imageList = new wxImageList(ICON_SIZE, ICON_SIZE);
	const int procImage = imageList->Add(wxArtProvider::GetIcon(wxART_PROCEDURE, wxART_AUTOCOMPLETE));
	const int funcImage = imageList->Add(wxArtProvider::GetIcon(wxART_FUNCTION, wxART_AUTOCOMPLETE));
	m_listProcedures->AssignImageList(imageList, wxIMAGE_LIST_SMALL);

	// Source text — the editor's, which is what the desktop's metaobject held (its editor wrote it on every key); the
	// "default procedures" suggestion list — the module's tab's, none for a document-less host (no module to ask).
	wxString moduleText = m_codeEditor != nullptr ? m_codeEditor->GetText() : wxString();

	ibProtocolNode defaultProcedures;
	if (moduleDoc != nullptr) {
		ibProtocolNode request;
		request.SetValue(ibProtocol::ibView::ibModule::Kind, static_cast<int>(ibProtocol::ibView::ibModule::ibRequest::Procedures));
		moduleDoc->Fetch(request, defaultProcedures);
	}

	ibParseCode moduleParser(m_codeEditor->GetCodeStyle()); int maxLine = 0;

	if (moduleParser.ParseModule(moduleText)) {
		for (auto content : moduleParser.GetAllContent()) {

			if (content.m_eType == ibContentType::eExportFunction ||
				content.m_eType == ibContentType::eFunction ||
				content.m_eType == ibContentType::eExportProcedure ||
				content.m_eType == ibContentType::eProcedure) {
				const bool function = content.m_eType == ibContentType::eExportFunction ||
					content.m_eType == ibContentType::eFunction;
				m_rows.push_back({ content.m_name, function ? funcImage : procImage,
					content.m_lineStart + 1, content.m_lineEnd - content.m_lineStart, wxString() });
				maxLine = content.m_lineEnd;
			}
		}
	}

	//Get default proc — only available when a module's tab backs the editor.
	for (const ibProtocolNode& defaultProcedure : defaultProcedures.Children()) {
		const wxString procedureName = defaultProcedure.GetString(ibProtocol::ibView::ibModule::Name);
		const auto written = std::find_if(m_rows.begin(), m_rows.end(), [&procedureName](const ibProcedureRow& row) {
			return row.m_name.CompareTo(procedureName, wxString::caseCompare::ignoreCase) == 0; });
		if (written != m_rows.end())
			continue;

		const bool function = defaultProcedure.GetInt(ibProtocol::ibView::ibModule::Kind) == ibContentType::eFunction;
		m_rows.push_back({ procedureName, function ? funcImage : procImage,
			maxLine, wxNOT_FOUND, defaultProcedure.GetString(ibProtocol::ibView::ibModule::Args) });
	}

	FillList();

	wxBoxSizer* boxsizerButton = new wxBoxSizer(wxVERTICAL);
	boxsizerButton->Add(m_OK, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
	boxsizerButton->Add(m_Cancel, 0, wxEXPAND);
	boxsizerButton->AddSpacer(FromDIP(10));
	boxsizerButton->Add(m_Sort, 0, wxEXPAND);

	boxsizerList->Add(m_listProcedures, 1, wxEXPAND | wxALL, FromDIP(6));
	boxsizerList->Add(boxsizerButton, 0, wxEXPAND | wxTOP | wxRIGHT | wxBOTTOM, FromDIP(6));

	SetSizer(boxsizerList);
	SetMinSize(FromDIP(wxSize(320, 240)));
	SetSize(FromDIP(wxSize(440, 400)));
	CentreOnParent();
}

void ibFunctionList::OnButtonOk(wxCommandEvent& event)
{
	long lSelectedItem = m_listProcedures->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);

	m_codeEditor->Raise();
	m_codeEditor->SetFocus();

	m_codeEditor->SetSTCFocus(true);

	if (lSelectedItem != wxNOT_FOUND) {
		const ibProcedureRow& row = m_rows[m_listProcedures->GetItemData(lSelectedItem)];
		if (row.m_offset != wxNOT_FOUND) {
			m_codeEditor->GotoLine(row.m_line - 1);
		}
		else {
			int endPos = m_codeEditor->GetLineEndPosition(row.m_line);

			wxString offset = endPos > 0 ?
				wxT("\r\n\r\n") : wxT("");

			// The parameters as the tab gave them, joined as the desktop's joined the metaobject's.
			m_codeEditor->Replace(endPos, endPos,
				offset + m_codeEditor->MakeProcedureTemplate(row.m_name, row.m_args));

			m_codeEditor->GotoLine(row.m_line + (endPos > 0 ? 2 : 0));
		}
	}

	EndModal(0); event.Skip();
}

void ibFunctionList::OnButtonCancel(wxCommandEvent& event)
{
	m_codeEditor->Raise();
	m_codeEditor->SetFocus();

	m_codeEditor->SetSTCFocus(true);

	EndModal(1); event.Skip();
}

void ibFunctionList::OnCheckBoxSort(wxCommandEvent& event)
{
	FillList();
	event.Skip();
}

// THE ROWS IN THE ORDER ASKED — as the module has them, or by name in the core's order of text (ibString::Cmp,
// Unicode's) — laid out anew rather than sorted in place: each item's data is its row in m_rows, so the pick finds its
// row whatever the order, and nothing reads the list while it moves. The picked row stays picked.
void ibFunctionList::FillList()
{
	const long picked = m_listProcedures->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
	const long pickedRow = picked != wxNOT_FOUND ? static_cast<long>(m_listProcedures->GetItemData(picked)) : wxNOT_FOUND;

	std::vector<long> order(m_rows.size());
	std::iota(order.begin(), order.end(), 0L);
	if (m_Sort->GetValue()) {
		std::stable_sort(order.begin(), order.end(), [this](const long left, const long right) {
			return ibString(m_rows[left].m_name).Cmp(ibString(m_rows[right].m_name)) < 0;
		});
	}

	m_listProcedures->DeleteAllItems();
	for (const long row : order) {
		const long item = m_listProcedures->InsertItem(m_listProcedures->GetItemCount(), m_rows[row].m_name, m_rows[row].m_image);
		m_listProcedures->SetItemData(item, row);
		// Written — in bold, OK goes to it; not written yet — offered, in the grey of a hint: OK writes it.
		if (m_rows[row].m_offset != wxNOT_FOUND)
			m_listProcedures->SetItemFont(item, m_listProcedures->GetFont().Bold());
		else
			m_listProcedures->SetItemTextColour(item, wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
		if (row == pickedRow) {
			m_listProcedures->SetItemState(item, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
				wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
			m_listProcedures->EnsureVisible(item);
		}
	}
}

void ibFunctionList::OnItemSelected(wxListEvent& event)
{
	/*long lSelectedItem = m_listProcedures->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);

	if (lSelectedItem != wxNOT_FOUND) {
		wxUIntPtr line = m_listProcedures->GetItemData(lSelectedItem);
		m_codeEditor->GotoLine(line);
	}

	m_codeEditor->SetFocus();
	EndModal(0);*/ event.Skip();
}
