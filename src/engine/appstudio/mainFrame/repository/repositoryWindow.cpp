#include "repositoryWindow.h"

#include "appstudio/mainFrame/mainFrameStudio.h"
#include "appstudio/mainFrame/metaTree/treeApplication.h"
#include "core/core_exception.h"
#include "core/fileSystem.h"                 // ibFILE_SEP_PATH
#include "core/localization/dictionary.h"   // _() — the window's words
#include "core/picturePredefined.h"
#include "deskgui/univ/dialog.h"
#include "deskgui/univ/messageDialog.h"
#include "deskgui/univ/textEntryDialog.h"
#include "frmclient/backend/appData.h"
#include "frmclient/backend/backend_picture.h"

#include <wx/datetime.h>
#include <wx/dirdlg.h>
#include <wx/evtloop.h>
#include <wx/sizer.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>   // wxBusyCursor

namespace {

enum {
	ID_REPOSITORY_BRANCH = wxID_HIGHEST + 1,
	ID_REPOSITORY_HISTORY,
	ID_REPOSITORY_DISCONNECT,
};

// Words of several lines, as wide as the pane is.
ibStaticText* MakeWords(wxWindow* parent, const wxString& words)
{
	ibStaticText* const text = new ibStaticText(parent, wxID_ANY, words);
	parent->Bind(wxEVT_SIZE, [parent, text, words, width = 0](wxSizeEvent& event) mutable {
		event.Skip();
		if (const int now = parent->GetClientSize().x - parent->FromDIP(16); now > 0 && now != width) {
			width = now;
			text->SetLabel(words);
			text->Wrap(now);
			parent->Layout();
		}
	});
	return text;
}

ibStaticText* MakeTitle(wxWindow* parent)
{
	ibStaticText* const title = new ibStaticText(parent, wxID_ANY, wxEmptyString);
	title->SetFont(title->GetFont().Bold());
	return title;
}

// The columns as wide as said, and one more that takes what is left of the list.
ibListCtrl* MakeList(wxWindow* parent, std::initializer_list<int> columns)
{
	ibListCtrl* const list = new ibListCtrl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_NO_HEADER);
	int taken = 0;
	for (const int width : columns) {
		list->AppendColumn(wxEmptyString, wxLIST_FORMAT_LEFT, parent->FromDIP(width));
		taken += parent->FromDIP(width);
	}
	list->AppendColumn(wxEmptyString);
	list->Bind(wxEVT_SIZE, [list, taken](wxSizeEvent& event) {
		event.Skip();
		list->SetColumnWidth(list->GetColumnCount() - 1, std::max(list->FromDIP(80), list->GetClientSize().x - taken));
	});
	return list;
}

// The puts shown, from the last.
constexpr int kHistory = 50;

void FillPuts(ibListCtrl& list, const std::vector<ibGitLogEntry>& puts)
{
	list.DeleteAllItems();
	for (const ibGitLogEntry& put : puts) {
		const long row = list.InsertItem(list.GetItemCount(), put.date);
		list.SetItem(row, 1, put.author);
		list.SetItem(row, 2, put.subject);
	}
}

// WHERE THE WORKING COPY IS: beside a base that is a folder of this computer's, and goes with it; an application server's base - in the
// person's own folder for the program, by the address.
ibString GetWorkingCopy()
{
	const ibString sep(ibFILE_SEP_PATH);
	if (!appData->GetFile().IsEmpty())
		return appData->GetFile() + sep + ibT("repository");
	ibString base = appData->GetAddress();
	for (const ibChar* const taken : { ibT("://"), ibT(":"), ibT("/"), ibT("\\") })
		base.Replace(taken, ibT("_"));
	return ibString(wxStandardPaths::Get().GetUserLocalDataDir()) + sep + ibT("repositories") + sep + base;
}

// The edited application by the tree's doors, which tell the person themselves why one did not open.
class ibStudioApplication : public ibEditedApplication {
public:

	virtual void SaveApplicationToFiles(const ibString& directory) override { Check(mainFrame->GetMetaWindow()->SaveApplicationToFiles(directory)); }
	virtual void LoadApplicationFromFiles(const ibString& directory) override { Check(mainFrame->GetMetaWindow()->LoadApplicationFromFiles(directory)); }
	virtual void SaveDatabase() override { Check(mainFrame->GetMetaWindow()->SaveDatabase()); }

private:

	struct ibTold : ibCoreException {
		ibTold() : ibCoreException(ibString()) { SetErrorHandled(); }
	};

	static void Check(bool done) { if (!done) throw ibTold(); }
};

} // namespace

ibRepositoryWindow::ibRepositoryWindow(wxWindow* parent, const wxString& author)
	: ibPanel(parent, wxID_ANY), m_application(std::make_unique<ibStudioApplication>())
{
	// The window paints while git works, and takes nothing else: no second verb is pressed into the first.
	m_copy = std::make_unique<ibApplicationRepository>(GetWorkingCopy(), author, *m_application, []() {
		if (wxEventLoopBase* const loop = wxEventLoopBase::GetActive(); loop != nullptr && !loop->IsYielding())
			loop->YieldFor(wxEVT_CATEGORY_UI);
	});
	m_invitation = CreateInvitation();
	m_repository = CreateRepository();
	m_repository->Hide();
	wxBoxSizer* const all = new wxBoxSizer(wxVERTICAL);
	all->Add(m_invitation, 1, wxEXPAND);
	all->Add(m_repository, 1, wxEXPAND);
	SetSizer(all);
}

ibPanel* ibRepositoryWindow::CreateInvitation()
{
	const int gap = FromDIP(8);
	ibPanel* const pane = new ibPanel(this, wxID_ANY);
	ibStaticText* const words = MakeWords(pane, _("Several people write one application together. Each works in a base of their own. What one has changed goes into a shared repository, and the others take it from there."));
	ibButton* const folder = new ibButton(pane, wxID_ANY, _("Shared folder..."));
	folder->SetToolTip(_("A folder everybody sees. An empty one becomes the repository, and your application is the first in it"));
	ibButton* const address = new ibButton(pane, wxID_ANY, _("Repository's address..."));
	address->SetToolTip(_("A Git repository - on GitHub or a server of your own"));
	folder->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
		wxDirDialog dialog(mainFrame, _("The folder everybody sees"));
		if (dialog.ShowModal() == wxID_OK)
			Connect(dialog.GetPath(), true);
	});
	address->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
		ibTextEntryDialog question(mainFrame, _("The repository's address:"), _("Group development"));
		if (question.ShowModal() == wxID_OK)
			Connect(question.GetValue(), false);
	});
	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(words, 0, wxEXPAND | wxALL, gap);
	sizer->Add(folder, 0, wxEXPAND | wxLEFT | wxRIGHT, gap);
	sizer->Add(address, 0, wxEXPAND | wxALL, gap);
	pane->SetSizer(sizer);
	return pane;
}

ibPanel* ibRepositoryWindow::CreateRepository()
{
	const int gap = FromDIP(4);
	ibPanel* const pane = new ibPanel(this, wxID_ANY);
	ibAuiToolBar* const bar = new ibAuiToolBar(pane, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORZ_TEXT | ibAUI_TB_OVERFLOW);
	bar->AddTool(wxID_REFRESH, _("Refresh"), ibBackendPicture::GetPicture(g_picUpdateFormCLSID), _("Read my changes again, and ask the repository what the others have put since"));
	bar->AddSeparator();
	bar->AddTool(ID_REPOSITORY_HISTORY, _("History"), ibBackendPicture::GetPicture(g_picListViewCLSID), _("Who put what"));
	bar->AddTool(ID_REPOSITORY_BRANCH, _("New branch..."), ibBackendPicture::GetPicture(g_picAddCLSID), _("A line of work of its own, your changes with it"));
	bar->AddSeparator();
	bar->AddTool(ID_REPOSITORY_DISCONNECT, _("Disconnect"), ibBackendPicture::GetPicture(g_picQuitCLSID), _("The application and the repository stay as they are"));
	bar->Realize();
	m_address = new ibStaticText(pane, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_START | wxST_NO_AUTORESIZE);
	m_branch = new ibChoice(pane, wxID_ANY);
	m_branch->SetToolTip(_("The branch: a line of work of its own in the repository"));

	m_changesTitle = MakeTitle(pane);
	m_changes = MakeList(pane, { 80 });
	m_changes->SetToolTip(_("Double-click - what is changed in it"));
	m_text = new ibTextCtrl(pane, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_MULTILINE);
	m_text->SetMinSize(wxSize(-1, FromDIP(54)));
	m_text->SetHint(_("What have you done? The others read it"));
	m_put = new ibButton(pane, wxID_ANY, _("Put into the repository"));

	m_incomingTitle = MakeTitle(pane);
	m_incoming = MakeList(pane, { 80, 120 });
	m_take = new ibButton(pane, wxID_ANY, _("Take them"));

	wxBoxSizer* const place = new wxBoxSizer(wxHORIZONTAL);
	place->Add(m_address, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
	place->Add(m_branch, 0, wxALIGN_CENTER_VERTICAL);

	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(bar, 0, wxEXPAND);
	sizer->Add(place, 0, wxEXPAND | wxALL, gap);
	sizer->Add(m_changesTitle, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, gap);
	sizer->Add(m_changes, 3, wxEXPAND | wxALL, gap);
	sizer->Add(m_text, 0, wxEXPAND | wxLEFT | wxRIGHT, gap);
	sizer->Add(m_put, 0, wxALIGN_RIGHT | wxALL, gap);
	sizer->Add(m_incomingTitle, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, gap);
	sizer->Add(m_incoming, 2, wxEXPAND | wxALL, gap);
	sizer->Add(m_take, 0, wxALIGN_RIGHT | wxALL, gap);
	pane->SetSizer(sizer);

	m_branch->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
		const ibString branch = m_branch->GetStringSelection();
		Command([&]() { m_copy->Checkout(branch, false); });
	});
	bar->Bind(wxEVT_MENU, &ibRepositoryWindow::OnCommand, this);
	m_changes->Bind(wxEVT_LIST_ITEM_ACTIVATED, &ibRepositoryWindow::OnChangeActivated, this);
	m_put->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
		Command([this]() { Put(); });
		if (m_paths.empty())
			m_text->Clear();   // …it is in the repository
	});
	m_take->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Command([this]() { Take(); }); });
	return pane;
}

bool ibRepositoryWindow::Run(const std::function<void()>& verb)
{
	const wxBusyCursor busy;
	try {
		verb();
		return true;
	}
	catch (const ibCoreException& refused) {
		if (!refused.IsErrorHandled())
			ibMessageBox(refused.GetErrorDescription(), _("Group development"), wxOK | wxICON_WARNING, mainFrame);
	}
	return false;
}

void ibRepositoryWindow::Command(const std::function<void()>& verb)
{
	Run(verb);
	RefreshRepository();
}

wxString ibRepositoryWindow::GetPartName(const ibString& path) const
{
	const ibString part = ibApplicationRepository::GetPartName(path);
	return part.IsEmpty() ? mainFrame->GetMetaWindow()->GetApplicationName() : wxString(part);
}

void ibRepositoryWindow::RefreshRepository()
{
	const bool connected = m_copy->IsConnected();
	m_invitation->Show(!connected);
	m_repository->Show(connected);
	Layout();
	if (!connected)
		return;

	m_paths.clear();
	m_changes->DeleteAllItems();
	m_branch->Clear();
	int ahead = 0, behind = 0;
	Run([&]() {
		const wxString address = m_copy->GetAddress();
		m_address->SetLabel(address);
		m_address->SetToolTip(address);
		for (const ibString& branch : m_copy->GetBranches())
			m_branch->Append(branch);
		m_branch->SetStringSelection(m_copy->GetBranch());
		for (const ibGitStatusEntry& change : m_copy->GetChanges()) {
			const long row = m_changes->InsertItem(static_cast<long>(m_paths.size()), change.xy.StartsWith(ibT("A")) ? _("Added")
				: change.xy.StartsWith(ibT("D")) ? _("Deleted") : _("Changed"));
			m_changes->SetItem(row, 1, GetPartName(change.path));
			m_paths.push_back(change.path);
		}
	});
	// A repository out of reach is no refusal of anything the person asked: what was known of the others stands, and the title says so.
	ibString unanswered;
	try {
		m_copy->Fetch();
	}
	catch (const ibCoreException& refused) {
		unanswered = refused.GetErrorDescription();
	}
	m_copy->GetDistance(ahead, behind);
	FillPuts(*m_incoming, m_copy->GetIncoming(kHistory));

	const wxString now = wxDateTime::Now().Format(wxT("%H:%M"));
	m_changesTitle->SetLabel(!m_paths.empty() ? wxString::Format(_("My changes at %s: %d"), now, static_cast<int>(m_paths.size()))
		: ahead != 0 ? wxString(_("My changes are written down here, and not in the repository yet"))
		: wxString::Format(_("My changes at %s: none, everything is in the repository"), now));
	m_incomingTitle->SetLabel(!unanswered.IsEmpty() ? wxString(_("The others' changes: the repository does not answer"))
		: behind == 0 ? wxString::Format(_("The others' changes at %s: none"), now) : wxString::Format(_("The others' changes at %s: %d"), now, behind));
	m_incomingTitle->SetToolTip(unanswered);
	m_take->Enable(behind != 0);
	m_repository->Layout();
}

void ibRepositoryWindow::Connect(const wxString& address, bool folder)
{
	const ibString where = address.Strip(wxString::both);
	if (where.IsEmpty())
		return;
	Command([&]() {
		const auto replace = []() {
			return ibMessageBox(_("The repository holds an application already. It takes the place of the one edited in this base; what the base runs, and its data, are not touched until it is updated. Connect?"),
				_("Group development"), wxYES_NO | wxICON_QUESTION, mainFrame) == wxYES;
		};
		folder ? m_copy->ConnectFolder(where, replace) : m_copy->Connect(where, replace);
	});
}

bool ibRepositoryWindow::Take()
{
	using ibResolution = ibApplicationRepository::ibResolution;
	const std::vector<ibString> met = m_copy->Get();
	if (met.empty())
		return true;
	wxString parts;
	for (const ibString& path : met)
		parts << wxT("\n") << GetPartName(path);
	const int answer = ibMessageBox(wxString::Format(_("You and the others changed the same place:%s\n\nYes - yours stays there. No - theirs. Cancel - nothing is taken now."), parts),
		_("Group development"), wxYES_NO | wxCANCEL | wxICON_QUESTION, mainFrame);
	if (answer != wxYES && answer != wxNO)
		return false;
	m_copy->Get(answer == wxYES ? ibResolution::Mine : ibResolution::Theirs);
	return true;
}

// ONE ACT FOR THE PERSON: what they changed is recorded and in the repository. Somebody was there first - theirs is taken before, if
// the person agrees; else it waits here, recorded, and goes with the next put.
void ibRepositoryWindow::Put()
{
	int ahead = 0, behind = 0;
	m_copy->GetDistance(ahead, behind);
	if (ahead == 0 || !m_copy->GetChanges().empty())
		m_copy->Put(m_text->GetValue());
	while (!m_copy->Send())
		if (ibMessageBox(_("The others have put changes into the repository since. Take them into your application, and put yours after them?"),
				_("Group development"), wxYES_NO | wxICON_QUESTION, mainFrame) != wxYES || !Take())
			return;
}

void ibRepositoryWindow::OnCommand(wxCommandEvent& event)
{
	switch (event.GetId()) {
	case wxID_REFRESH:
		RefreshRepository();
		break;
	case ID_REPOSITORY_HISTORY:
		ShowHistory();
		break;
	case ID_REPOSITORY_BRANCH: {
		ibTextEntryDialog question(mainFrame, _("The new branch's name:"), _("New branch"));
		const ibString branch = question.ShowModal() == wxID_OK ? ibString(question.GetValue().Strip(wxString::both)) : ibString();
		if (!branch.IsEmpty())
			Command([&]() { m_copy->Checkout(branch, true); });
		break;
	}
	case ID_REPOSITORY_DISCONNECT:
		if (ibMessageBox(_("The repository and your application stay as they are; what has not been put into the repository is known to nobody else. Disconnect?"),
				_("Group development"), wxYES_NO | wxICON_QUESTION, mainFrame) == wxYES)
			Command([this]() { m_copy->Disconnect(); });
		break;
	default:
		event.Skip();
	}
}

void ibRepositoryWindow::ShowHistory()
{
	ibDialog dialog(mainFrame, wxID_ANY, _("Who put what"), wxDefaultPosition, FromDIP(wxSize(760, 480)),
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
	ibListCtrl* const list = MakeList(&dialog, { 90, 160 });
	FillPuts(*list, m_copy->GetHistory(kHistory));
	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(list, 1, wxEXPAND | wxALL, FromDIP(6));
	dialog.SetSizer(sizer);
	dialog.Centre(wxBOTH);
	dialog.ShowModal();
}

void ibRepositoryWindow::OnChangeActivated(wxListEvent& event)
{
	const long row = event.GetIndex();
	if (row < 0 || static_cast<size_t>(row) >= m_paths.size())
		return;
	ibString difference;
	if (!Run([&]() { difference = m_copy->GetDifference(m_paths[row]); }))
		return;

	// Over the studio's window, not over the strip at its foot this one is.
	ibDialog dialog(mainFrame, wxID_ANY, m_changes->GetItemText(row, 1), wxDefaultPosition, FromDIP(wxSize(760, 520)),
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
	ibTextCtrl* const text = new ibTextCtrl(&dialog, wxID_ANY, difference, wxDefaultPosition, wxDefaultSize,
		wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP);
	text->SetFont(wxFont(wxFontInfo().Family(wxFONTFAMILY_TELETYPE)));
	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(text, 1, wxEXPAND | wxALL, FromDIP(6));
	dialog.SetSizer(sizer);
	dialog.Centre(wxBOTH);
	dialog.ShowModal();
}
