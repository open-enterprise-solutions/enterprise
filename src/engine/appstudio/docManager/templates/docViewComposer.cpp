#include "docViewComposer.h"

#include "frmclient/backend/compiler/value.h"                 // ibValue::ReadClasses — the classes the view named
#include "frmclient/backend/query/queryConstructorModel.h"   // ibQueryFieldsKnown — the fields the view said of its text
#include "frmclient/backend/serialize/dataProtocol.h"         // the composition, as the view carries it
#include "frmclient/mainFrame/mainFrame.h"
#include "frmclient/win/dlgs/settings/composer/composerSettings.h"

#include "core/fileKind.h"
#include "deskgui/artProvider.h"
#include "deskgui/univ/aui/auibar.h"
#include "deskgui/univ/messageDialog.h"

#include <wx/ffile.h>
#include <wx/filedlg.h>
#include <wx/sizer.h>

// ----------------------------------------------------------------------------
// THE PANEL ON A TAB — the desktop's ibComposerEditor, whose document answered the application and took the dirty
// bit: here the application is the tab's (its fields asked of the server) and an edit is the composition sent.
// ----------------------------------------------------------------------------
class ibComposerTabEditor : public ibComposerSettingsPanel {
public:
	ibComposerTabEditor(wxWindow* parent, ibCompositionDescription& edited, const ibMetaData* metaData,
		const ibTabDocument* document)
		: ibComposerSettingsPanel(parent, edited, metaData), m_edited(edited), m_document(document), m_built(true) {}

	// WHAT THE PANEL HOLDS, TO THE SERVER — at once, not posted: the answer brings the fields of the text it now has
	// (the view's Fields), which the panel reads right after an edit of the query. What the server already has is not
	// sent again: the panel marks itself modified on a page change too, and that is no edit.
	void Send()
	{
		ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
		if (frame == nullptr || m_document == nullptr || IsReadOnly())
			return;
		const ibProtocolNode args = Held();
		const ibString held = args.Write();
		if (held == m_sent)
			return;
		m_sent = held;
		ibProtocolNode params, answer;
		params.SetValue(ibProtocol::ibEvent::Tab, m_document->GetTabId())
			.SetValue(ibProtocol::ibEvent::Event, static_cast<int>(ibProtocol::ibEvent::ibKind::Change))
			.SetValue(ibProtocol::ibEvent::Args, args);
		frame->Call(ibProtocol::ibMethod::Event, params, answer);
	}

	// What the server has — the composition the tab was built of.
	void Remember() { m_sent = Held().Write(); }

protected:
	// THE DIRTY BIT IS THE SERVER'S DOCUMENT'S — the edit is sent, and the application is modified there.
	virtual void MarkModified() override
	{
		if (m_built)
			Send();
	}

private:
	ibProtocolNode Held() const
	{
		ibDataNode composition;
		ibCompositionDescriptionMemory::WriteNode(composition, m_edited);
		ibProtocolNode args;
		ibWriteProtocolNode(composition, args.Child(ibProtocol::ibView::ibComposer::Composition));
		return args;
	}

	ibCompositionDescription& m_edited;
	ibString m_sent;   // what the server has, as the wire wrote it
	const ibTabDocument* m_document = nullptr;
	bool m_built = false;
};

// ----------------------------------------------------------------------------
// ibComposerEditView implementation
// ----------------------------------------------------------------------------

bool ibComposerEditView::OnCreate(ibFrontendDocument* docBase, long flags)
{
	if (const ibTabDocument* const document = dynamic_cast<const ibTabDocument*>(docBase))
		m_metaData = document->GetMetaData();
	return ibFrontendView::OnCreate(docBase, flags);
}

void ibComposerEditView::Build(const ibProtocolNode& view)
{
	if (m_composerPanel != nullptr || m_viewFrame == nullptr)
		return;

	ibDataNode composition;
	ibReadProtocolNode(view.FindChild(ibProtocol::ibView::ibComposer::Composition), composition);
	ibCompositionDescriptionMemory::ReadNode(composition, m_composition);

	const bool readOnly = view.FindChild(ibProtocol::ibView::State).GetBool(ibProtocol::ibView::ibComposer::ReadOnly);

	wxSizer* sizer = m_viewFrame->GetSizer();
	if (sizer == nullptr) {
		sizer = new wxBoxSizer(wxVERTICAL);
		m_viewFrame->SetSizer(sizer);
	}
	ibAuiToolBar* const toolbar = new ibAuiToolBar(m_viewFrame, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORZ_TEXT);
	const auto add = [toolbar](int id, const wxString& label, const wxArtID& art) {
		toolbar->AddTool(id, label, wxArtProvider::GetBitmapBundle(art, wxART_FRONTEND, wxSize(16, 16)), label);
	};
	add(wxID_OPEN, _("Load from file..."), wxART_FILE_OPEN);
	add(wxID_SAVEAS, _("Save to file..."), wxART_FILE_SAVE);
	toolbar->EnableTool(wxID_OPEN, !readOnly);
	toolbar->Realize();
	toolbar->Bind(wxEVT_MENU, [this](wxCommandEvent&) { LoadFromFile(); }, wxID_OPEN);
	toolbar->Bind(wxEVT_MENU, [this](wxCommandEvent&) { SaveToFile(); }, wxID_SAVEAS);
	sizer->Add(toolbar, 0, wxEXPAND);

	CreatePanel(readOnly);
	m_composerPanel->Remember();
}

void ibComposerEditView::CreatePanel(bool readOnly)
{
	if (m_composerPanel != nullptr)
		m_composerPanel->Destroy();
	m_composerPanel = new ibComposerTabEditor(m_viewFrame, m_composition, &m_metaData,
		dynamic_cast<const ibTabDocument*>(GetDocument()));
	m_composerPanel->SetReadOnly(readOnly);
	m_viewFrame->GetSizer()->Add(m_composerPanel, 1, wxEXPAND);
	m_viewFrame->Layout();
}

void ibComposerEditView::SaveToFile()
{
	if (m_composerPanel == nullptr || !m_composerPanel->Commit())
		return;
	wxFileDialog dialog(m_viewFrame, _("Save the report schema"), wxString(),
		ibFileName(ibFileKind::Composition, GetDocument()->GetTitle()), ibFileFilter(ibFileKind::Composition), wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
	if (dialog.ShowModal() != wxID_OK)
		return;
	ibDataNode composition;
	ibCompositionDescriptionMemory::WriteNode(composition, m_composition);
	ibProtocolNode request, answer;
	request.SetValue(ibProtocol::ibView::ibComposer::Kind, static_cast<long long>(ibProtocol::ibView::ibComposer::ibRequest::Save));
	ibWriteProtocolNode(composition, request.Child(ibProtocol::ibView::ibComposer::Composition));
	if (!m_metaData.Fetch(request, answer))
		return;   // …the person has been told why
	wxFFile file(dialog.GetPath(), wxT("wb"));
	if (file.IsOpened())
		file.Write(answer.GetString(ibProtocol::ibView::ibComposer::Text).ToWxString(), wxConvUTF8);
}

void ibComposerEditView::LoadFromFile()
{
	wxFileDialog dialog(m_viewFrame, _("Load a report schema"), wxString(), wxString(),
		ibFileFilter(ibFileKind::Composition).ToWxString() + wxT("|JSON (*.json)|*.json"), wxFD_OPEN | wxFD_FILE_MUST_EXIST);
	if (m_composerPanel == nullptr || m_composerPanel->IsReadOnly() || dialog.ShowModal() != wxID_OK)
		return;
	wxString text;
	wxFFile file(dialog.GetPath(), wxT("rb"));
	if (!file.IsOpened() || !file.ReadAll(&text, wxConvUTF8))
		return;
	ibProtocolNode request, answer;
	request.SetValue(ibProtocol::ibView::ibComposer::Kind, static_cast<long long>(ibProtocol::ibView::ibComposer::ibRequest::Load))
		.SetValue(ibProtocol::ibView::ibComposer::Text, ibString(text));
	if (!m_metaData.Fetch(request, answer))
		return;
	const wxString refused = answer.GetString(ibProtocol::ibView::ibComposer::Error).ToWxString();
	if (!refused.IsEmpty()) {
		ibMessageBox(refused, _("Report schema"), wxOK | wxICON_WARNING, m_viewFrame);
		return;
	}
	ibDataNode composition;
	ibReadProtocolNode(answer.FindChild(ibProtocol::ibView::ibComposer::Composition), composition);
	m_composition = ibCompositionDescription();
	ibCompositionDescriptionMemory::ReadNode(composition, m_composition);
	CreatePanel(/*readOnly*/false);
	m_composerPanel->Send();
}

bool ibComposerEditView::Commit()
{
	if (m_composerPanel == nullptr || m_composerPanel->IsReadOnly())
		return true;
	if (!m_composerPanel->Commit())
		return false;
	m_composerPanel->Send();
	return true;
}

void ibComposerEditView::OnDraw(wxDC* WXUNUSED(dc))
{
	// nothing to do here — the panel draws itself
}

bool ibComposerEditView::OnClose(bool deleteWindow)
{
	// ⚠ THE TAB IS THE SERVER'S: closing it asks there (ibTabDocument::Close, after the panel was accepted), and its
	// window goes with the document when the frame no longer has the tab.
	if (ibFrontendView::OnClose(deleteWindow)) {
		if (m_composerPanel != nullptr) {
			m_composerPanel->Freeze();
			m_composerPanel->Destroy();
			m_composerPanel = nullptr;
		}
		return true;
	}
	return false;
}

// ----------------------------------------------------------------------------
// ibComposerEditDocument implementation
// ----------------------------------------------------------------------------

ibComposerEditDocument::~ibComposerEditDocument()
{
	ibQueryFieldsForget(GetTabId());
}

void ibComposerEditDocument::DrawView(const ibProtocolNode& view, const ibProtocolNode& WXUNUSED(patch))
{
	// The fields the view said, for the text it said them of — read before the panel is built, which reads them.
	ibDataNode node;
	ibReadProtocolNode(view.FindChild(ibProtocol::ibView::ibComposer::Composition), node);
	ibCompositionDescription composition;
	ibCompositionDescriptionMemory::ReadNode(node, composition);
	ibQueryFieldsKnown(GetTabId(), composition.m_query, view);
	// …and the classes its type cells name — a parameter's too, which no field read brings.
	ibValue::ReadClasses(view.FindChild(ibProtocol::ibView::ibComposer::Classes));

	if (ibComposerEditView* const composerView = dynamic_cast<ibComposerEditView*>(GetFirstView()))
		composerView->Build(view);
}

bool ibComposerEditDocument::Save()
{
	ibComposerEditView* const view = dynamic_cast<ibComposerEditView*>(GetFirstView());
	if (view != nullptr && !view->Commit())
		return false;
	return ibTabDocument::Save();
}

bool ibComposerEditDocument::Close()
{
	// The panel accepted before the tab is asked closed — while the server has the tab (ibTabDocument::Close). A tab the
	// server closed takes nothing: the panel sent there drew the tabs again under this close, and the document went in it
	// (the studio closed with a composer open, the dump of 2026-11-07).
	ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	if (frame != nullptr && frame->FindTab(GetTabId()).GetId() == GetTabId()) {
		ibComposerEditView* const view = dynamic_cast<ibComposerEditView*>(GetFirstView());
		if (view != nullptr && !view->Commit())
			return false;
	}
	return ibTabDocument::Close();
}

ibFrontendView* ibComposerEditDocument::DoCreateView()
{
	return new ibComposerEditView();
}

TAB_DOCUMENT_REGISTER(ibComposerEditDocument, ibProtocol::ibView::ibKind::Composer)
