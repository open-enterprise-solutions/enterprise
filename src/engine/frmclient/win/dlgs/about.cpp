#include "about.h"

#include <wx/clipbrd.h>

#include "protocol/protocol.h"
#include "frmclient/backend/appData.h"   // StudioMode — which of the two programs this is
#include "frmclient/win/picture.h"
#include "deskgui/univ/ctrl/button.h"
#include "deskgui/univ/ctrl/staticBitmap.h"
#include "deskgui/univ/ctrl/staticLine.h"
#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/ctrl/textCtrl.h"

namespace {

// WHAT THE PLATFORM IS BUILT ON — NOTICE.md's components the desktop carries, its drawing and its code editor first.
// Names, as their projects say them; the dot between them by its code point, as the calculator's keys are said.
const wxChar* const s_builtOn =
	wxT("wxWidgets \u00B7 Scintilla \u00B7 Mbed TLS \u00B7 Asio \u00B7 llhttp \u00B7 Expat\n")
	wxT("LodePNG \u00B7 lunasvg \u00B7 SQLite \u00B7 Firebird \u00B7 PostgreSQL");

const wxChar* const s_licence = wxT("\u00A9 2026 Open Enterprise Solutions \u00B7 PolyForm Noncommercial 1.0.0");

const wxChar* const s_project = wxT("https://github.com/open-enterprise-solutions/enterprise");

// A FACT'S ROW: its name, and the value as a borderless read-only field the text can be copied out of
// (ibTextCtrl::HasContentBackground — on the dialog's colour), as wide as its text; an empty value is a dash. The line
// goes to the facts Copy hands on.
void AddFact(wxWindow* parent, wxFlexGridSizer* grid, wxString& facts, const wxString& label, const wxString& value)
{
	const wxString shown = !value.IsEmpty() ? value : wxString(wxT("\u2014"));
	grid->Add(new ibStaticText(parent, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);

	ibTextCtrl* field = new ibTextCtrl(parent, wxID_ANY, shown, wxDefaultPosition, wxDefaultSize,
		wxTE_READONLY | wxBORDER_NONE);
	field->SetMinSize(wxSize(field->GetTextExtent(shown).x + parent->FromDIP(8), -1));
	grid->Add(field, 1, wxEXPAND);

	facts << label << wxT(": ") << shown << wxT("\n");
}

// AN ADDRESS THE APPLICATION GIVES: a link where it is one of the web, else the text it is — whoever wrote the application
// wrote it, and what the system would start by it is not started from here.
void AddAddress(wxWindow* parent, wxFlexGridSizer* grid, const wxString& label, const wxString& address)
{
	if (address.IsEmpty())
		return;
	grid->Add(new ibStaticText(parent, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
	ibStaticText* text = new ibStaticText(parent, wxID_ANY, address);
	const wxString scheme = address.BeforeFirst(wxT(':')).Lower();
	if (scheme == wxT("https") || scheme == wxT("http")) {
		text->SetHyperlink();
		text->Bind(wxEVT_BUTTON, [address](wxCommandEvent&) { wxLaunchDefaultBrowser(address); });
	}
	grid->Add(text, 0, wxALIGN_CENTER_VERTICAL);
}

// …AND ITS WORDS, wrapped to the window; none — no line.
void AddWords(wxWindow* parent, wxSizer* sizer, const wxString& words, int gap)
{
	if (words.IsEmpty())
		return;
	ibStaticText* text = new ibStaticText(parent, wxID_ANY, words);
	text->Wrap(parent->FromDIP(440));
	sizer->Add(text, 0, wxTOP, gap);
}

} // namespace

ibDialogAbout::ibDialogAbout(wxWindow* parent, const ibProtocolNode& shown, int id)
	: ibDialog(parent, id, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE)
{
	// WHICH PROGRAM — the studio or the workspace, as the frame logged in; the brand is not translated.
	const wxString program = wxT("OES ") + (appData->StudioMode() ? _("Application Studio") : _("Application Workspace"));
	SetTitle(wxString::Format(_("About %s"), program));

	// The platform's version and its build — the server's, the engine a report names.
	const wxString version = wxString::Format(_("Version %s, build %d"),
		shown.GetString(ibProtocol::ibSchema::ibAbout::Version),
		static_cast<int>(shown.GetInt(ibProtocol::ibSchema::ibAbout::Build)));

	const wxFont font = wxSystemSettings::GetFont(wxSYS_DEFAULT_GUI_FONT);
	wxFont programFont = font;
	programFont.SetPointSize(font.GetPointSize() + 5);
	programFont.MakeBold();

	const int pad = FromDIP(6);
	const int gap = FromDIP(2);

	wxBoxSizer* root = new wxBoxSizer(wxVERTICAL);

	// --- The program beside the logo ---
	wxBoxSizer* head = new wxBoxSizer(wxHORIZONTAL);
	const wxBitmap logo = ibProtocolPicture(shown, ibProtocol::ibSchema::ibAbout::Picture, 48);
	if (logo.IsOk()) {
		const wxBitmapBundle logos = wxBitmapBundle::FromBitmaps(logo,
			ibProtocolPicture(shown, ibProtocol::ibSchema::ibAbout::Picture, 96));
		head->Add(new ibStaticBitmap(this, wxID_ANY, logos), 0, wxALIGN_TOP | wxRIGHT, pad * 2);
	}
	wxBoxSizer* title = new wxBoxSizer(wxVERTICAL);
	ibStaticText* programText = new ibStaticText(this, wxID_ANY, program);
	programText->SetFont(programFont);
	title->Add(programText);
	title->Add(new ibStaticText(this, wxID_ANY, version), 0, wxTOP, gap);
	title->Add(new ibStaticText(this, wxID_ANY, _("Business applications from metadata and a language of their own")),
		0, wxTOP, pad);
	head->Add(title, 1, wxALIGN_CENTER_VERTICAL);
	root->Add(head, 0, wxEXPAND | wxALL, pad * 2);

	root->Add(new ibStaticLine(this, wxID_ANY), 0, wxEXPAND | wxLEFT | wxRIGHT, pad * 2);

	// --- The application worked in, as it tells of itself; it says nothing — no block ---
	const wxString application = shown.GetString(ibProtocol::ibSchema::ibAbout::Application);
	if (!application.IsEmpty()) {
		wxBoxSizer* told = new wxBoxSizer(wxVERTICAL);
		ibStaticText* caption = new ibStaticText(this, wxID_ANY, application);
		caption->SetFont(font.Bold());
		told->Add(caption);
		AddWords(this, told, shown.GetString(ibProtocol::ibSchema::ibAbout::BriefInformation), gap);
		AddWords(this, told, shown.GetString(ibProtocol::ibSchema::ibAbout::DetailedInformation), pad);
		AddWords(this, told, shown.GetString(ibProtocol::ibSchema::ibAbout::Copyright), pad);
		wxFlexGridSizer* addresses = new wxFlexGridSizer(0, 2, gap, pad * 2);
		AddAddress(this, addresses, _("Vendor"), shown.GetString(ibProtocol::ibSchema::ibAbout::VendorInformationAddress));
		AddAddress(this, addresses, _("Application"), shown.GetString(ibProtocol::ibSchema::ibAbout::ApplicationInformationAddress));
		told->Add(addresses, 0, wxTOP, pad);
		root->Add(told, 0, wxEXPAND | wxALL, pad * 2);

		root->Add(new ibStaticLine(this, wxID_ANY), 0, wxEXPAND | wxLEFT | wxRIGHT, pad * 2);
	}

	// --- The facts: the base (none, no row), the connection, the person, the language, this computer, the plugins
	// loaded (a row only when there are any) ---
	m_facts << program << wxT("\n") << version << wxT("\n");
	wxFlexGridSizer* grid = new wxFlexGridSizer(0, 2, gap, pad * 2);
	grid->AddGrowableCol(1, 1);

	const wxString database = !appData->GetAddress().IsEmpty() ? appData->GetAddress()
		: shown.GetString(ibProtocol::ibSchema::ibAbout::Database);
	if (!database.IsEmpty())
		AddFact(this, grid, m_facts, _("Database"), database);
	AddFact(this, grid, m_facts, _("Connection"), shown.GetString(ibProtocol::ibSchema::ibAbout::Program));
	AddFact(this, grid, m_facts, _("User"), shown.GetString(ibProtocol::ibSchema::ibAbout::User));
	AddFact(this, grid, m_facts, _("User language"), shown.GetString(ibProtocol::ibSchema::ibAbout::UserLocale));
	AddFact(this, grid, m_facts, _("Platform language"), shown.GetString(ibProtocol::ibSchema::ibAbout::Locale));
	AddFact(this, grid, m_facts, _("System"), wxGetOsDescription());

	wxString plugins;
	for (const ibProtocolNode& plugin : shown.FindChild(ibProtocol::ibSchema::ibAbout::Plugins).Children()) {
		if (!plugins.IsEmpty())
			plugins << wxT(", ");
		plugins << plugin.GetString(ibProtocol::ibSchema::ibAbout::Name) << wxT(" ")
			<< plugin.GetString(ibProtocol::ibSchema::ibAbout::Version);
	}
	if (!plugins.IsEmpty())
		AddFact(this, grid, m_facts, _("Plugins"), plugins);
	m_facts.Trim();

	root->Add(grid, 0, wxEXPAND | wxALL, pad * 2);

	root->Add(new ibStaticLine(this, wxID_ANY), 0, wxEXPAND | wxLEFT | wxRIGHT, pad * 2);

	// --- What it is built on, whose ideas it grew from, the licence and where the project lives ---
	wxBoxSizer* credits = new wxBoxSizer(wxVERTICAL);
	ibStaticText* builtOnCaption = new ibStaticText(this, wxID_ANY, _("Built on"));
	builtOnCaption->SetFont(font.Bold());
	credits->Add(builtOnCaption);
	credits->Add(new ibStaticText(this, wxID_ANY, s_builtOn), 0, wxTOP, gap);
	credits->Add(new ibStaticText(this, wxID_ANY,
		_("Grown from wxFormBuilder (the form editor) and the ideas of 2C (the interpreter)")), 0, wxTOP, pad);
	credits->Add(new ibStaticText(this, wxID_ANY, s_licence), 0, wxTOP, pad);

	ibStaticText* link = new ibStaticText(this, wxID_ANY, wxT("github.com/open-enterprise-solutions/enterprise"));
	link->SetHyperlink();
	link->Bind(wxEVT_BUTTON, [](wxCommandEvent&) { wxLaunchDefaultBrowser(s_project); });
	credits->Add(link, 0, wxTOP, gap);

	root->Add(credits, 0, wxEXPAND | wxALL, pad * 2);

	// --- Copy, OK ---
	wxBoxSizer* buttons = new wxBoxSizer(wxHORIZONTAL);
	buttons->AddStretchSpacer();
	ibButton* copy = new ibButton(this, wxID_ANY, _("Copy"));
	copy->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
		if (wxTheClipboard->Open()) {
			wxTheClipboard->SetData(new wxTextDataObject(m_facts));
			wxTheClipboard->Close();
		}
	});
	buttons->Add(copy, 0, wxRIGHT, pad);
	ibButton* ok = new ibButton(this, wxID_OK);
	ok->SetDefault();
	buttons->Add(ok);
	root->Add(buttons, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad * 2);

	SetSizerAndFit(root);
	Centre(wxBOTH);

	// The title bar's icon — the same picture.
	const wxBitmap icon = ibProtocolPicture(shown, ibProtocol::ibSchema::ibAbout::Picture);
	if (icon.IsOk()) {
		wxIcon dialogIcon;
		dialogIcon.CopyFromBitmap(icon);
		SetIcon(dialogIcon);
	}
	ok->SetFocus();
}
