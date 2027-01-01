////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the scenarios, the people they are run as, and how they came out
////////////////////////////////////////////////////////////////////////////

#include "scenariosWindow.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>

#include <wx/artprov.h>
#include <wx/config.h>
#include <wx/settings.h>
#include <wx/sizer.h>

#include "core/picturePredefined.h"
#include "deskgui/artProvider.h"
#include "deskgui/univ/menu.h"
#include "deskgui/univ/ctrl/notebook.h"
#include "deskgui/univ/splitterWindow.h"
#include "frmclient/backend/backend_picture.h"
#include "frmclient/mainFrame/mainFrame.h"
#include "protocol/protocolTesting.h"
#include "apptesting/scenarioRows.h"

namespace {

namespace ibScn = ibProtocol::ibSchema::ibScenarios;

// What a list line says: the title a person reads, and the name where it says something else.
wxString CaptionOf(const ibProtocolNode& row)
{
	const wxString name = row.GetString(ibScn::Name), title = row.GetString(ibScn::Title);
	return title.IsEmpty() || title == name ? name : wxString::Format(wxT("%s (%s)"), title, name);
}

// The lines of `rows` in the list, each ticked as the one of its name was before; a new one as `isTicked` says.
void FillList(ibCheckListBox& list, std::vector<ibProtocolNode>& shown, const std::vector<ibProtocolNode>& rows,
	const std::function<bool(const ibProtocolNode& row)>& isTicked)
{
	std::map<wxString, bool> before;
	for (size_t line = 0; line < shown.size(); ++line)
		before[shown[line].GetString(ibScn::Name)] = list.IsChecked(line);
	list.Clear();
	for (const ibProtocolNode& row : rows) {
		const auto stood = before.find(row.GetString(ibScn::Name));
		list.Check(list.Append(CaptionOf(row)), stood != before.end() ? stood->second : isTicked(row));
	}
	shown = rows;
}

// Where the program keeps how many run at once, and how many times each.
const wxChar* const kAtOnceEntry = wxT("Testing/AtOnce");
const wxChar* const kRepeatEntry = wxT("Testing/Repeat");

// How long between two askings, in milliseconds: while it runs, and while nothing does.
constexpr int kAskedRunning = 300, kAskedIdle = 1500;

// The outcomes' column of the time each took: pressed, the slowest stand first, and pressed again - as they came.
constexpr int kMillisecondsColumn = 2;

void TickLines(ibCheckListBox& list, const std::function<bool(unsigned int line)>& isTicked)
{
	for (unsigned int line = 0; line < list.GetCount(); ++line)
		list.Check(line, isTicked(line));
}

} // namespace

ibScenariosWindow::ibScenariosWindow(wxWindow* parent, long long tab) : ibPanel(parent, wxID_ANY), m_tab(tab)
{
	const int gap = FromDIP(5);
	const auto split = [this](wxWindow* parent) {
		ibSplitterWindow* const splitter = new ibSplitterWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);
		splitter->SetMinimumPaneSize(FromDIP(60));
		return splitter;
	};
	// THE COMMANDS OF THE WHOLE TAB, above it, as every tab has its own.
	m_bar = new ibAuiToolBar(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORZ_TEXT);
	const auto add = [this](int id, const wxString& label, const wxArtID& art, const wxArtClient& client) {
		m_bar->AddTool(id, label, wxArtProvider::GetBitmapBundle(art, client, wxSize(16, 16)), label);
	};
	add(wxID_EXECUTE, _("Run"), wxART_DEBUG_START, wxART_DEBUG);
	add(wxID_STOP, _("Stop"), wxART_DEBUG_STOP_PROGRAM, wxART_DEBUG);
	m_bar->AddSeparator();
	m_bar->AddTool(wxID_REFRESH, _("Refresh"), ibBackendPicture::GetPicture(g_picUpdateFormCLSID), _("Refresh"));
	add(wxID_PRINT, _("Output list"), wxART_PRINT, wxART_MENU);
	m_bar->AddSeparator();
	const wxString wanted[] = { _("All"), _("Without the skipped"), _("What did not pass") };
	m_show = new ibChoice(m_bar, wxID_ANY, wxDefaultPosition, wxDefaultSize, WXSIZEOF(wanted), wanted);
	m_show->SetSelection(0);
	m_show->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { ShowLines(); });
	m_bar->AddControl(m_show);
	m_bar->AddSeparator();
	const auto count = [this](const wxString& label, const wxChar* entry, int most) {
		m_bar->AddLabel(wxID_ANY, label);
		ibSpinCtrl* const spin = new ibSpinCtrl(m_bar, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(56, -1)),
			wxSP_ARROW_KEYS, 1, most, wxConfig::Get()->ReadLong(entry, 1));
		m_bar->AddControl(spin);
		return spin;
	};
	m_atOnce = count(_("At once:"), kAtOnceEntry, 32);
	m_repeat = count(_("Times each:"), kRepeatEntry, 1000);
	m_bar->Realize();
	m_bar->Bind(wxEVT_MENU, &ibScenariosWindow::OnCommand, this);

	ibSplitterWindow* const sides = split(this);

	ibPanel* const askedPane = new ibPanel(sides, wxID_ANY);
	wxBoxSizer* const asked = new wxBoxSizer(wxVERTICAL);
	// Over a list of ticks a bar of its own: all of it, none.
	const auto ticks = [this](wxWindow* parent, wxSizer& sizer, ibCheckListBox* list) {
		ibAuiToolBar* const bar = new ibAuiToolBar(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORZ_TEXT);
		for (const auto& [id, picture, label] : { std::tuple(wxID_SELECTALL, g_picTickMarkCLSID, _("Tick all")),
				std::tuple(wxID_CLEAR, g_picCloseFormCLSID, _("Untick all")) })
			bar->AddTool(id, label, ibBackendPicture::GetPicture(picture), label);
		bar->Realize();
		bar->Bind(wxEVT_MENU, [list](wxCommandEvent& event) {
			TickLines(*list, [&event](unsigned int) { return event.GetId() == wxID_SELECTALL; });
		});
		sizer.Add(bar, 0, wxEXPAND);
	};
	asked->Add(new ibStaticText(askedPane, wxID_ANY, _("Scenarios")), 0, wxLEFT | wxTOP | wxRIGHT, gap);
	m_scenarios = new ibCheckListBox(askedPane, wxID_ANY);
	ticks(askedPane, *asked, m_scenarios);
	asked->Add(m_scenarios, 1, wxALL | wxEXPAND, gap);

	// WHOM IT IS RUN AS — a page for the people and one for the roles, each asked or not.
	ibNotebook* const whom = new ibNotebook(askedPane, wxID_ANY);
	const auto page = [&](const wxString& caption, const wxString& check, bool on, ibCheckBox*& asks, ibCheckListBox*& list) {
		ibPanel* const pane = new ibPanel(whom, wxID_ANY);
		wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
		asks = new ibCheckBox(pane, wxID_ANY, check);
		asks->SetValue(on);
		list = new ibCheckListBox(pane, wxID_ANY);
		list->Enable(on);
		asks->Bind(wxEVT_CHECKBOX, [asks, list](wxCommandEvent&) { list->Enable(asks->GetValue()); });
		sizer->Add(asks, 0, wxLEFT | wxRIGHT | wxTOP, gap);
		ticks(pane, *sizer, list);
		sizer->Add(list, 1, wxALL | wxEXPAND, gap);
		pane->SetSizer(sizer);
		whom->AddPage(pane, caption, on);
		return sizer;
	};
	page(_("Users"), _("Test as users"), true, m_byUsers, m_users);
	wxBoxSizer* const rolePage = page(_("Roles"), _("Test under roles"), false, m_byRoles, m_roles);
	m_together = new ibCheckBox(m_roles->GetParent(), wxID_ANY, _("The roles together, as one person's"));
	rolePage->Add(m_together, 0, wxLEFT | wxRIGHT | wxBOTTOM, gap);
	asked->Add(whom, 1, wxALL | wxEXPAND, gap);

	askedPane->SetSizer(asked);

	ibPanel* const answeredPane = new ibPanel(sides, wxID_ANY);
	wxBoxSizer* const answered = new wxBoxSizer(wxVERTICAL);
	m_total = new ibStaticText(answeredPane, wxID_ANY, _("Nothing has been run yet"));
	answered->Add(m_total, 0, wxLEFT | wxTOP | wxRIGHT | wxEXPAND, gap);
	ibSplitterWindow* const told = split(answeredPane);
	m_runningList = new ibListCtrl(told, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
	m_runningList->AppendColumn(_("Runs now"), wxLIST_FORMAT_LEFT, FromDIP(220));
	m_runningList->AppendColumn(_("Run as"), wxLIST_FORMAT_LEFT, FromDIP(140));
	m_runningList->AppendColumn(_("Test"), wxLIST_FORMAT_LEFT, FromDIP(360));
	m_runningList->AppendColumn(_("Seconds"), wxLIST_FORMAT_RIGHT, FromDIP(80));
	ibSplitterWindow* const outcomes = split(told);
	m_outcomes = new ibListCtrl(outcomes, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
	m_outcomes->AppendColumn(_("Result"), wxLIST_FORMAT_LEFT, FromDIP(100));
	m_outcomes->AppendColumn(_("Test"), wxLIST_FORMAT_LEFT, FromDIP(320));
	m_outcomes->AppendColumn(_("Milliseconds"), wxLIST_FORMAT_RIGHT, FromDIP(90));
	m_outcomes->AppendColumn(_("Run as"), wxLIST_FORMAT_LEFT, FromDIP(120));
	m_outcomes->AppendColumn(_("Scenario"), wxLIST_FORMAT_LEFT, FromDIP(180));
	m_outcomes->AppendColumn(_("What was said"), wxLIST_FORMAT_LEFT, FromDIP(420));
	m_details = new ibTextCtrl(outcomes, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_MULTILINE | wxTE_READONLY);
	outcomes->SetSashGravity(0.75);
	outcomes->SplitHorizontally(m_outcomes, m_details, -FromDIP(150));
	ShowDetails(wxNOT_FOUND);
	told->SplitHorizontally(m_runningList, outcomes, FromDIP(120));
	answered->Add(told, 1, wxALL | wxEXPAND, gap);
	answeredPane->SetSizer(answered);

	sides->SplitVertically(askedPane, answeredPane, FromDIP(280));
	wxBoxSizer* const mainSizer = new wxBoxSizer(wxVERTICAL);
	mainSizer->Add(m_bar, 0, wxEXPAND);
	mainSizer->Add(sides, 1, wxEXPAND);
	SetSizer(mainSizer);

	m_outcomes->Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent&) {
		const ibAuiToolBarItem* const tool = m_bar->FindTool(wxID_PRINT);
		ibMenu menu;
		wxMenuItem* const item = menu.Append(wxID_PRINT, tool->GetLabel());
		item->SetBitmap(tool->GetBitmapBundle());
		item->Enable(m_bar->GetToolEnabled(wxID_PRINT));
		menu.Bind(wxEVT_MENU, &ibScenariosWindow::OnCommand, this);
		m_outcomes->PopupMenu(&menu);
	});
	m_outcomes->Bind(wxEVT_LIST_COL_CLICK, [this](wxListEvent& event) {
		m_slowestFirst = event.GetColumn() == kMillisecondsColumn && !m_slowestFirst;
		ShowLines();
	});
	m_outcomes->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& event) { ShowDetails(event.GetIndex()); });

	for (ibCheckListBox* const list : { m_scenarios, m_users, m_roles })
		list->Bind(wxEVT_CONTEXT_MENU, [this, list](wxContextMenuEvent& event) { OnContextMenu(*list, event); });

	Reload();
	m_timer.Bind(wxEVT_TIMER, &ibScenariosWindow::OnTimer, this);
	m_timer.StartOnce(kAskedIdle);
}

void ibScenariosWindow::OnContextMenu(ibCheckListBox& list, const wxContextMenuEvent& event)
{
	const int line = event.GetPosition() == wxDefaultPosition ? list.GetSelection()
		: list.HitTest(list.ScreenToClient(event.GetPosition()));
	const auto tickAlone = [&list, line]() { TickLines(list, [line](unsigned int at) { return static_cast<int>(at) == line; }); };
	ibMenu menu;
	const auto append = [&menu](const wxString& caption, const std::function<void()>& act) {
		menu.Bind(wxEVT_MENU, [act](wxCommandEvent&) { act(); }, menu.Append(wxID_ANY, caption)->GetId());
	};
	if (line != wxNOT_FOUND && !m_running) {
		if (&list == m_scenarios)
			append(_("Run this scenario"), [&]() {
				tickAlone();
				CallAfter(&ibScenariosWindow::RunTicked);   // …once the menu is gone
			});
		append(_("Tick this one alone"), tickAlone);
		menu.AppendSeparator();
	}
	append(_("Tick all"), [&]() { TickLines(list, [](unsigned int) { return true; }); });
	append(_("Untick all"), [&]() { TickLines(list, [](unsigned int) { return false; }); });
	list.PopupMenu(&menu);
}

bool ibScenariosWindow::Ask(ibProtocolNode args, ibProtocolNode& answer, std::optional<int> command) const
{
	args.SetValue(ibScn::Tab, m_tab);
	ibProtocolNode params;
	params.SetValue(ibProtocol::ibSchema::Schema, static_cast<int>(ibProtocol::ibSchema::ibKind::Scenarios)).SetValue(ibProtocol::ibSchema::Args, args);
	if (command)
		params.SetValue(ibProtocol::ibSchema::Command, *command);
	return ibFrontendMainFrame::GetFrame()->Call(ibProtocol::ibMethod::Schema, params, answer);
}

void ibScenariosWindow::Reload()
{
	ibProtocolNode shown;
	if (!Ask(ibProtocolNode(), shown))
		return;

	FillList(*m_scenarios, m_scenarioRows, shown.FindChild(ibScn::Scenarios).Children(), [](const ibProtocolNode&) { return true; });

	// A base nobody is registered in: run as whoever sits here.
	std::vector<ibProtocolNode> users = shown.FindChild(ibScn::Users).Children();
	if (users.empty()) {
		ibProtocolNode nobody;
		nobody.SetValue(ibScn::Name, _("Whoever is here")).SetValue(ibScn::Current, true);
		users.push_back(nobody);
	}
	FillList(*m_users, m_userRows, users, [](const ibProtocolNode& row) { return row.GetBool(ibScn::Current); });
	FillList(*m_roles, m_roleRows, shown.FindChild(ibScn::Roles).Children(), [](const ibProtocolNode&) { return false; });

	UpdateBar();
}

void ibScenariosWindow::Append(const ibProtocolNode& said)
{
	const wxString test = said.GetString(ibScn::Name), why = said.GetString(ibScn::Said), output = said.GetString(ibScn::Output);
	ibLine line = { said.GetString(ibScn::Title), test, said.GetString(ibScn::Person), said.GetString(ibScn::Scenario), why, wxString(), ibLine::Passed,
		said.GetInt(ibScn::Milliseconds) };
	switch (static_cast<ibScn::ibResult>(said.GetInt(ibScn::Result))) {
	case ibScn::ibResult::Passed:  break;
	case ibScn::ibResult::Failed:
	case ibScn::ibResult::Stopped: line.m_kind = ibLine::Failed; break;   // what kept a scenario from its end is a failure of its own
	case ibScn::ibResult::Skipped: line.m_kind = ibLine::Skipped; break;
	case ibScn::ibResult::Message: line.m_kind = ibLine::Message; break;
	}
	// Told whole, which one it is as well: what is copied from there says it by itself.
	line.m_told << line.m_result << (test.IsEmpty() ? wxT("") : wxT(": ")) << test << wxT("\n") << line.m_scenario << wxT(", ") << line.m_user;
	if (line.m_milliseconds != 0)
		line.m_told << wxT(", ") << wxString::Format(_("%lld ms"), line.m_milliseconds);
	if (!why.IsEmpty())
		line.m_told << wxT("\n\n") << why;
	if (!output.IsEmpty())
		line.m_told << wxT("\n\n") << _("Put out by the scenario:") << wxT("\n") << output;
	m_lines.push_back(line);
	if (IsWanted(line))
		ShowLine(m_lines.size() - 1);
}

void ibScenariosWindow::ShowRunning(const std::vector<ibProtocolNode>& running)
{
	// Written over in place: a list emptied and filled three times a second would blink.
	while (m_runningList->GetItemCount() > static_cast<int>(running.size()))
		m_runningList->DeleteItem(m_runningList->GetItemCount() - 1);
	for (size_t line = 0; line < running.size(); ++line) {
		const ibProtocolNode& one = running[line];
		if (static_cast<int>(line) == m_runningList->GetItemCount())
			m_runningList->InsertItem(static_cast<long>(line), wxString());
		const wxString cells[] = { one.GetString(ibScn::Scenario), one.GetString(ibScn::Person), one.GetString(ibScn::Name),
			wxString::Format(wxT("%.1f"), one.GetInt(ibScn::Milliseconds) / 1000.0) };
		for (int column = 0; column < static_cast<int>(WXSIZEOF(cells)); ++column)
			if (m_runningList->GetItemText(static_cast<long>(line), column) != cells[column])
				m_runningList->SetItem(static_cast<long>(line), column, cells[column]);
	}
}

void ibScenariosWindow::ShowTotal()
{
	int counts[4] = {};
	long long milliseconds = 0;
	std::set<wxString> ran;
	for (const ibLine& line : m_lines) {
		++counts[line.m_kind];
		milliseconds += line.m_milliseconds;
		ran.insert(line.m_scenario);
	}
	wxString total = wxString::Format(_("Passed: %d, failed: %d, skipped: %d"), counts[ibLine::Passed], counts[ibLine::Failed], counts[ibLine::Skipped]);
	if (milliseconds != 0)
		total << wxT(". ") << wxString::Format(_("The tests took %.1f s"), milliseconds / 1000.0);
	const size_t listed = std::count_if(m_scenarioRows.begin(), m_scenarioRows.end(), [&](const ibProtocolNode& row) { return ran.count(row.GetString(ibScn::Name)) != 0; });
	if (!m_running && listed != 0 && listed < m_scenarioRows.size())   // ended, and what was not run is no "passed"
		total << wxT(". ") << wxString::Format(_("Scenarios run: %d of %d"), static_cast<int>(listed), static_cast<int>(m_scenarioRows.size()));
	if (m_left > 0)
		total << wxT(". ") << wxString::Format(_("Waiting their turn: %d"), m_left);
	if (total != m_total->GetLabel())
		m_total->SetLabel(total);
}

bool ibScenariosWindow::IsWanted(const ibLine& line) const
{
	return m_show->GetSelection() == 0 || line.m_kind == ibLine::Failed || (m_show->GetSelection() == 1 && line.m_kind != ibLine::Skipped);
}

void ibScenariosWindow::ShowLine(size_t at)
{
	const ibLine& said = m_lines[at];
	const long line = m_outcomes->InsertItem(m_outcomes->GetItemCount(), said.m_result);
	m_outcomes->SetItem(line, 1, said.m_test);
	if (said.m_kind == ibLine::Passed || said.m_kind == ibLine::Failed)
		m_outcomes->SetItem(line, kMillisecondsColumn, wxString::Format(wxT("%lld"), said.m_milliseconds));
	m_outcomes->SetItem(line, 3, said.m_user);
	m_outcomes->SetItem(line, 4, said.m_scenario);
	m_outcomes->SetItem(line, 5, said.m_said);
	if (said.m_kind == ibLine::Failed)
		m_outcomes->SetItemTextColour(line, wxSystemSettings::GetAppearance().IsDark() ? wxColour(244, 120, 110) : wxColour(192, 0, 0));
	else if (said.m_kind == ibLine::Skipped)
		m_outcomes->SetItemTextColour(line, wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
	m_outcomes->SetItemData(line, static_cast<long>(at));
	m_outcomes->EnsureVisible(line);
}

void ibScenariosWindow::ShowLines()
{
	m_outcomes->DeleteAllItems();
	ShowDetails(wxNOT_FOUND);
	std::vector<size_t> order;
	for (size_t line = 0; line < m_lines.size(); ++line)
		if (IsWanted(m_lines[line]))
			order.push_back(line);
	if (m_slowestFirst)
		std::stable_sort(order.begin(), order.end(), [this](size_t a, size_t b) { return m_lines[a].m_milliseconds > m_lines[b].m_milliseconds; });
	for (const size_t line : order)
		ShowLine(line);
	if (m_outcomes->GetItemCount() != 0)
		m_outcomes->EnsureVisible(m_slowestFirst ? 0 : m_outcomes->GetItemCount() - 1);
}

void ibScenariosWindow::ShowDetails(long line)
{
	// …none picked: what the place is for, in the ink of what is not there yet.
	const bool none = line == wxNOT_FOUND;
	m_details->SetForegroundColour(wxSystemSettings::GetColour(none ? wxSYS_COLOUR_GRAYTEXT : wxSYS_COLOUR_WINDOWTEXT));
	m_details->SetValue(none ? wxString(_("Pick a line above: all it said and put out is read here.")) : m_lines[m_outcomes->GetItemData(line)].m_told);
}

ibProtocolNode ibScenariosWindow::GetRunners() const
{
	ibProtocolNode runners;
	for (size_t line = 0; line < m_userRows.size() && m_byUsers->GetValue(); ++line)
		if (m_users->IsChecked(line))
			runners.AddChild().SetValue(ibScn::User, m_userRows[line].GetString(ibScn::User));

	wxString together;
	for (size_t line = 0; line < m_roleRows.size() && m_byRoles->GetValue(); ++line) {
		if (!m_roles->IsChecked(line))
			continue;
		const wxString name = m_roleRows[line].GetString(ibScn::Name);
		if (m_together->GetValue())
			together << (together.IsEmpty() ? wxT("") : wxT(",")) << name;
		else
			runners.AddChild().SetValue(ibScn::Roles, name);
	}
	if (!together.IsEmpty())
		runners.AddChild().SetValue(ibScn::Roles, together);
	return runners;
}

void ibScenariosWindow::RunAlone(const wxString& scenario, const wxString& person)
{
	const ibProtocolNode* const wanted = ibFindScenarioRow(m_scenarioRows, ibScn::Id, scenario);
	const ibProtocolNode* const runner = ibFindScenarioRow(m_userRows, ibScn::User, person);
	TickLines(*m_scenarios, [&](unsigned int line) { return &m_scenarioRows[line] == wanted; });
	TickLines(*m_users, [&](unsigned int line) { return person.IsEmpty() ? m_userRows[line].GetBool(ibScn::Current)
		: &m_userRows[line] == runner; });
	m_byUsers->SetValue(true);
	m_users->Enable();
	m_byRoles->SetValue(false);
	m_roles->Disable();
	RunTicked();
}

void ibScenariosWindow::UpdateBar()
{
	m_bar->EnableTool(wxID_EXECUTE, !m_running && !m_scenarioRows.empty());
	m_bar->EnableTool(wxID_STOP, m_running && !m_stopping);
	m_bar->EnableTool(wxID_REFRESH, !m_running);
	m_bar->EnableTool(wxID_PRINT, !m_running && !m_lines.empty());
	m_bar->Refresh();
}

void ibScenariosWindow::OnCommand(wxCommandEvent& event)
{
	ibProtocolNode answer;
	switch (event.GetId()) {
	case wxID_EXECUTE:
		RunTicked();
		break;
	case wxID_STOP:
		m_stopping = Ask(ibProtocolNode(), answer, static_cast<int>(ibScn::ibCommand::Stop));
		UpdateBar();
		break;
	case wxID_REFRESH:   // one was attached meanwhile
		Reload();
		break;
	case wxID_PRINT:
		// The outcomes put out as a sheet - kept, sent and printed as any.
		Ask(ibProtocolNode(), answer, static_cast<int>(ibScn::ibCommand::Report));
		break;
	}
}

void ibScenariosWindow::RunTicked()
{
	if (m_running)
		return;
	ibProtocolNode args;
	for (size_t line = 0; line < m_scenarioRows.size(); ++line)
		if (m_scenarios->IsChecked(line))
			args.Child(ibScn::Scenarios).AddChild().SetValue(ibScn::Id, m_scenarioRows[line].GetString(ibScn::Id));
	const ibProtocolNode runners = GetRunners();
	if (!args.Has(ibScn::Scenarios) || runners.Children().empty())
		return;
	args.SetValue(ibScn::Runners, runners);
	args.SetValue(ibScn::AtOnce, m_atOnce->GetValue()).SetValue(ibScn::Repeat, m_repeat->GetValue());
	wxConfig::Get()->Write(kAtOnceEntry, m_atOnce->GetValue());
	wxConfig::Get()->Write(kRepeatEntry, m_repeat->GetValue());
	if (ibProtocolNode answer; Ask(args, answer, static_cast<int>(ibProtocol::ibSchema::ibCommand::Start))) {
		m_running = true;
		UpdateBar();
		m_timer.StartOnce(kAskedRunning);
	}
}

void ibScenariosWindow::OnTimer(wxTimerEvent&)
{
	ibProtocolNode known, shown;
	known.SetValue(ibScn::Known, static_cast<int>(m_lines.size()));
	const wxWeakRef<ibScenariosWindow> alive(this);
	if (!IsShownOnScreen() || !Ask(known, shown)) {
		if (alive)
			m_timer.StartOnce(kAskedIdle);
		return;
	}
	if (!alive)
		return;   // the window was closed meanwhile

	// Another run than the one shown: its lines from the first.
	if (const int run = shown.GetInt(ibScn::Run); run != m_run) {
		const bool asked = m_lines.empty();   // …which are what came, when none stood here
		m_run = run;
		m_lines.clear();
		ShowLines();
		if (!asked) {
			m_timer.StartOnce(1);
			return;
		}
	}
	for (const ibProtocolNode& line : shown.FindChild(ibScn::Lines).Children())
		Append(line);
	ShowRunning(shown.FindChild(ibScn::Running).Children());
	m_left = shown.GetInt(ibScn::Left);

	const bool active = shown.GetBool(ibScn::Active);
	if (active != m_running) {
		m_running = active;
		m_stopping = false;
		UpdateBar();
		// Ended: stood on what did not pass, where something did not.
		for (long line = 0; !active && line < m_outcomes->GetItemCount(); ++line)
			if (m_lines[m_outcomes->GetItemData(line)].m_kind == ibLine::Failed) {
				m_outcomes->SetItemState(line, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
				m_outcomes->EnsureVisible(line);
				break;
			}
	}
	ShowTotal();
	m_timer.StartOnce(active ? kAskedRunning : kAskedIdle);
}
