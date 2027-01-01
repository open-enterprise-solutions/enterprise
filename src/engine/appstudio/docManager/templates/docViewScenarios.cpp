////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the scenarios attached to the base - the studio's Administration, Testing
////////////////////////////////////////////////////////////////////////////

#include "docViewScenarios.h"

#include <wx/artprov.h>
#include <wx/dir.h>
#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/sizer.h>

#include "appstudio/mainFrame/mainFrameStudio.h"
#include "core/fileKind.h"
#include "deskgui/artProvider.h"
#include "deskgui/univ/menu.h"
#include "deskgui/univ/messageDialog.h"
#include "deskgui/univ/textEntryDialog.h"
#include "protocol/protocolStudio.h"   // ibProtocol::ibView::ibModule
#include "protocol/protocolTesting.h"

namespace {

namespace ibScn = ibProtocol::ibSchema::ibScenarios;

enum {
	ID_SCENARIO_CREATE = wxID_HIGHEST + 1,
	ID_SCENARIO_OPEN,
	ID_SCENARIO_RENAME,
	ID_SCENARIO_REMOVE,
	ID_SCENARIO_LOAD,
	ID_SCENARIO_SAVE,
	ID_SCENARIO_LOAD_FOLDER,
	ID_SCENARIO_SAVE_FOLDER,
	ID_SCENARIO_RUN,
	ID_SCENARIO_RUN_SELECTED,

	ID_SCENARIO_RUN_OPEN = wxID_HIGHEST + 10100,   // on the window's own bar, past the module editor's (docViewModuleEditor.cpp)
};

wxString FileNameOf(const wxString& name) { return ibFileName(ibFileKind::Scenario, name); }

} // namespace

bool ibScenarioListView::OnCreate(ibFrontendDocument* docBase, long flags)
{
	m_toolbar = new ibAuiToolBar(m_viewFrame, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORZ_TEXT);
	const auto add = [this](int id, const wxString& label, const wxArtID& art, const wxArtClient& client = wxART_FRONTEND) {
		m_toolbar->AddTool(id, label, wxArtProvider::GetBitmapBundle(art, client, wxSize(16, 16)), label);
	};
	add(ID_SCENARIO_CREATE, _("Create..."), wxART_ADD);
	add(ID_SCENARIO_OPEN, _("Open"), wxART_FILE_OPEN);
	add(ID_SCENARIO_RENAME, _("Rename..."), wxART_EDIT);
	add(ID_SCENARIO_REMOVE, _("Delete"), wxART_DELETE);
	m_toolbar->AddSeparator();
	add(ID_SCENARIO_LOAD, _("Add from file..."), wxART_FILE_OPEN);
	add(ID_SCENARIO_SAVE, _("Save to file..."), wxART_FILE_SAVE);
	m_toolbar->AddSeparator();
	add(ID_SCENARIO_LOAD_FOLDER, _("Load from folder..."), wxART_COMMON_FOLDER);
	add(ID_SCENARIO_SAVE_FOLDER, _("Save all to folder..."), wxART_COMMON_FOLDER);
	m_toolbar->AddSeparator();
	add(ID_SCENARIO_RUN, _("Run..."), wxART_DEBUG_START, wxART_DEBUG);
	m_toolbar->Realize();
	m_toolbar->Bind(wxEVT_MENU, &ibScenarioListView::OnCommand, this);
	m_toolbar->Bind(wxEVT_UPDATE_UI, &ibScenarioListView::OnUpdate, this);

	m_list = new ibListCtrl(m_viewFrame, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
	m_list->AppendColumn(_("Name"), wxLIST_FORMAT_LEFT, m_viewFrame->FromDIP(360));
	m_list->AppendColumn(_("Changed"), wxLIST_FORMAT_LEFT, m_viewFrame->FromDIP(160));
	m_list->Bind(wxEVT_LIST_ITEM_ACTIVATED, &ibScenarioListView::OnItemActivated, this);
	m_list->Bind(wxEVT_CONTEXT_MENU, &ibScenarioListView::OnContextMenu, this);

	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(m_toolbar, 0, wxEXPAND);
	sizer->Add(m_list, 1, wxEXPAND);
	m_viewFrame->SetSizer(sizer);

	return ibFrontendView::OnCreate(docBase, flags);
}

void ibScenarioListView::OnActivateView(bool activate, ibFrontendView* activeView, ibFrontendView* deactiveView)
{
	if (activate)
		Reload();
	ibMetaView::OnActivateView(activate, activeView, deactiveView);
}

void ibScenarioListView::Reload()
{
	ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	ibProtocolNode params, shown;
	params.SetValue(ibProtocol::ibSchema::Schema, static_cast<int>(ibProtocol::ibSchema::ibKind::Scenarios));
	if (frame == nullptr || !frame->Call(ibProtocol::ibMethod::Schema, params, shown))
		return;
	const ibRow* const selected = GetSelected();
	const wxString standing = selected != nullptr ? selected->m_id : wxString();
	m_rows.clear();
	m_list->DeleteAllItems();
	for (const ibProtocolNode& row : shown.FindChild(ibScn::Scenarios).Children()) {
		m_rows.push_back({ row.GetString(ibScn::Id), row.GetString(ibScn::Name) });
		const long line = m_list->InsertItem(m_list->GetItemCount(), m_rows.back().m_name);
		m_list->SetItem(line, 1, row.GetString(ibScn::Changed));
		if (m_rows.back().m_id == standing)
			m_list->SetItemState(line, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
	}
}

bool ibScenarioListView::Command(ibProtocol::ibSchema::ibCommand command, const ibProtocolNode& args)
{
	ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	ibProtocolNode params, answer;
	params.SetValue(ibProtocol::ibSchema::Schema, static_cast<int>(ibProtocol::ibSchema::ibKind::Scenarios))
		.SetValue(ibProtocol::ibSchema::Command, static_cast<int>(command))
		.SetValue(ibProtocol::ibSchema::Args, args);
	return frame != nullptr && frame->Call(ibProtocol::ibMethod::Schema, params, answer);
}

const ibScenarioListView::ibRow* ibScenarioListView::GetSelected() const
{
	const long line = m_list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
	return line >= 0 && static_cast<size_t>(line) < m_rows.size() ? &m_rows[line] : nullptr;
}

void ibScenarioListView::LoadFiles(const wxArrayString& paths)
{
	wxString standing;
	for (const wxString& path : paths)
		for (const ibRow& row : m_rows)
			if (FileNameOf(row.m_name).IsSameAs(wxFileName(path).GetFullName(), false))
				standing << wxT("\n") << row.m_name;
	if (!standing.IsEmpty() && ibMessageBox(_("These scenarios are in the list already and will be replaced:") + standing, _("Testing"),
			wxOK | wxCANCEL | wxICON_WARNING, m_viewFrame) != wxOK)
		return;
	for (const wxString& path : paths) {
		wxString file;
		ibProtocolNode args;
		if (!ibFrontendMainFrame::GetFrame()->UploadFile(path, file))
			break;
		args.SetValue(ibScn::File, file);
		if (!Command(ibProtocol::ibSchema::ibCommand::Load, args))
			break;   // …the person has been told which and why
	}
	Reload();
}

bool ibScenarioListView::SaveToFile(const ibRow& row, const wxString& path)
{
	// Written on the server under the file's own name, and taken down to where the person keeps it.
	ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	wxString file;
	if (!frame->MakeFile(wxFileName(path).GetFullName(), file))
		return false;
	ibProtocolNode args;
	args.SetValue(ibScn::Id, row.m_id).SetValue(ibScn::File, file);
	return Command(ibProtocol::ibSchema::ibCommand::Save, args) && frame->DownloadFile(file, path);
}

void ibScenarioListView::OnCommand(wxCommandEvent& event)
{
	const ibRow* const selected = GetSelected();
	switch (event.GetId()) {
	case ID_SCENARIO_CREATE: {
		ibTextEntryDialog question(m_viewFrame, _("The scenario's name:"), _("Testing"));
		if (question.ShowModal() != wxID_OK)
			return;
		ibProtocolNode args;
		args.SetValue(ibScn::Name, question.GetValue());
		Command(ibProtocol::ibSchema::ibCommand::Create, args);
		Reload();
		return;
	}
	case ID_SCENARIO_RENAME:
		if (selected != nullptr) {
			ibTextEntryDialog question(m_viewFrame, _("The scenario's name:"), _("Testing"), selected->m_name);
			if (question.ShowModal() != wxID_OK)
				return;
			ibProtocolNode args;
			args.SetValue(ibScn::Id, selected->m_id).SetValue(ibScn::Name, question.GetValue());
			Command(ibProtocol::ibSchema::ibCommand::Set, args);
			Reload();
		}
		return;
	case ID_SCENARIO_OPEN:
		if (selected != nullptr) {
			ibProtocolNode args;
			args.SetValue(ibScn::Id, selected->m_id);
			Command(ibProtocol::ibSchema::ibCommand::Open, args);
		}
		return;
	case ID_SCENARIO_REMOVE:
		if (selected != nullptr && ibMessageBox(wxString::Format(_("Delete the scenario '%s'?"), selected->m_name), _("Testing"),
				wxYES_NO | wxICON_QUESTION, m_viewFrame) == wxYES) {
			ibProtocolNode args;
			args.SetValue(ibScn::Id, selected->m_id);
			Command(ibProtocol::ibSchema::ibCommand::Remove, args);
			Reload();
		}
		return;
	case ID_SCENARIO_LOAD: {
		wxFileDialog dialog(m_viewFrame, _("Add scenarios"), wxString(), wxString(), ibFileFilter(ibFileKind::Scenario),
			wxFD_OPEN | wxFD_FILE_MUST_EXIST | wxFD_MULTIPLE);
		wxArrayString paths;
		if (dialog.ShowModal() == wxID_OK) {
			dialog.GetPaths(paths);
			LoadFiles(paths);
		}
		return;
	}
	case ID_SCENARIO_SAVE:
		if (selected != nullptr) {
			wxFileDialog dialog(m_viewFrame, _("Save the scenario"), wxString(), FileNameOf(selected->m_name), ibFileFilter(ibFileKind::Scenario),
				wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
			if (dialog.ShowModal() == wxID_OK)
				SaveToFile(*selected, dialog.GetPath());
		}
		return;
	case ID_SCENARIO_LOAD_FOLDER: {
		wxDirDialog dialog(m_viewFrame, _("The folder the scenarios are in"), wxString(), wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
		if (dialog.ShowModal() != wxID_OK)
			return;
		wxArrayString paths;
		wxDir::GetAllFiles(dialog.GetPath(), &paths, ibFileMask(ibFileKind::Scenario), wxDIR_FILES);
		if (paths.IsEmpty())
			ibMessageBox(_("There are no scenarios in this folder."), _("Testing"), wxOK | wxICON_INFORMATION, m_viewFrame);
		else
			LoadFiles(paths);
		return;
	}
	case ID_SCENARIO_SAVE_FOLDER: {
		wxDirDialog dialog(m_viewFrame, _("The folder to save every scenario to"));
		if (dialog.ShowModal() != wxID_OK)
			return;
		wxString standing;
		for (const ibRow& row : m_rows)
			if (wxFileName::FileExists(wxFileName(dialog.GetPath(), FileNameOf(row.m_name)).GetFullPath()))
				standing << wxT("\n") << FileNameOf(row.m_name);
		if (!standing.IsEmpty() && ibMessageBox(_("These files are in the folder already and will be replaced:") + standing, _("Testing"),
				wxOK | wxCANCEL | wxICON_WARNING, m_viewFrame) != wxOK)
			return;
		for (const ibRow& row : m_rows)
			if (!SaveToFile(row, wxFileName(dialog.GetPath(), FileNameOf(row.m_name)).GetFullPath()))
				return;
		return;
	}
	case ID_SCENARIO_RUN:
		mainFrame->StartTesting();
		return;
	case ID_SCENARIO_RUN_SELECTED:
		if (selected != nullptr)
			mainFrame->StartTesting(true, selected->m_id);
		return;
	}
}

// What needs a scenario picked, or any at all, is lit with one.
void ibScenarioListView::OnUpdate(wxUpdateUIEvent& event)
{
	switch (event.GetId()) {
	case ID_SCENARIO_OPEN: case ID_SCENARIO_RENAME: case ID_SCENARIO_REMOVE: case ID_SCENARIO_SAVE:
		event.Enable(GetSelected() != nullptr);
		break;
	case ID_SCENARIO_SAVE_FOLDER: case ID_SCENARIO_RUN:
		event.Enable(!m_rows.empty());
		break;
	}
}

void ibScenarioListView::OnItemActivated(wxListEvent& WXUNUSED(event))
{
	wxCommandEvent opened(wxEVT_MENU, ID_SCENARIO_OPEN);
	OnCommand(opened);
}

// Of the line selected — pressed over a line, the list has selected that one.
void ibScenarioListView::OnContextMenu(wxContextMenuEvent& WXUNUSED(event))
{
	ibMenu menu;
	const auto append = [&](std::initializer_list<int> commands) {
		for (const int command : commands) {
			const ibAuiToolBarItem* const tool = m_toolbar->FindTool(command);
			wxMenuItem* const item = menu.Append(command, tool->GetLabel());
			item->SetBitmap(tool->GetBitmapBundle());
		}
	};
	if (GetSelected() != nullptr) {
		menu.Append(ID_SCENARIO_RUN_SELECTED, _("Run this scenario"));
		append({ ID_SCENARIO_OPEN, ID_SCENARIO_RENAME, ID_SCENARIO_REMOVE });
		menu.AppendSeparator();
		append({ ID_SCENARIO_SAVE });
		menu.AppendSeparator();
	}
	append({ ID_SCENARIO_CREATE, ID_SCENARIO_LOAD });
	menu.Bind(wxEVT_MENU, &ibScenarioListView::OnCommand, this);
	m_list->PopupMenu(&menu);
}

// ----------------------------------------------------------------------------
// ibScenarioEditView, ibScenarioEditDocument
// ----------------------------------------------------------------------------

wxBEGIN_EVENT_TABLE(ibScenarioEditView, ibModuleEditView)
EVT_MENU(ID_SCENARIO_RUN_OPEN, ibScenarioEditView::OnRun)
wxEND_EVENT_TABLE()

void ibScenarioEditView::OnCreateToolbar(ibAuiToolBar* toolbar)
{
	const bool made = toolbar->GetToolCount() != 0;
	ibModuleEditView::OnCreateToolbar(toolbar);
	if (made)
		return;
	toolbar->AddSeparator();
	toolbar->AddTool(ID_SCENARIO_RUN_OPEN, _("Run this scenario"), wxArtProvider::GetBitmapBundle(wxART_DEBUG_START, wxART_DEBUG),
		_("Run this scenario"), wxItemKind::wxITEM_NORMAL);
}

void ibScenarioEditView::OnRun(wxCommandEvent& WXUNUSED(event))
{
	ibScenarioEditDocument* const document = dynamic_cast<ibScenarioEditDocument*>(GetDocument());
	if (document != nullptr && ((!document->IsModified() && !document->GetRunName().IsEmpty()) || document->Save()))
		mainFrame->StartTesting(true, document->GetRunName());
}

bool ibScenarioEditDocument::Save()
{
	if (m_scenario.IsEmpty())
		return ibModuleEditDocument::Save();
	GetCodeEditor()->SaveModule();
	ibProtocolNode params, answer;
	params.SetValue(ibProtocol::ibFrame::Command, static_cast<long long>(ibProtocol::ibFrame::ibCommand::Save));
	ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	return frame != nullptr && frame->Call(ibProtocol::ibMethod::Command, params, answer) && !IsModified();
}

void ibScenarioEditDocument::DrawView(const ibProtocolNode& view, const ibProtocolNode& patch)
{
	ibModuleEditDocument::DrawView(view, patch);
	if (!patch.IsNode() || patch.Has(ibProtocol::ibView::State))
		m_scenario = view.FindChild(ibProtocol::ibView::State).GetString(ibProtocol::ibView::ibModule::Scenario);
}

TAB_DOCUMENT_REGISTER(ibScenarioListDocument, ibProtocol::ibView::ibKind::ScenarioList)
TAB_DOCUMENT_REGISTER(ibScenarioEditDocument, ibProtocol::ibView::ibKind::Scenario)
