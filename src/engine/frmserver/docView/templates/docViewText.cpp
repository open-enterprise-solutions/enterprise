#include "docViewText.h"

#include "backend/temp/tempStorage.h"   // ibTempFile — the document's file
#include "frmserver/visualView/ctrl/textBox.h"   // the text drawn as a textbox's

// ----------------------------------------------------------------------------
// ibTextEditView implementation
// ----------------------------------------------------------------------------

bool ibTextEditView::OnCreate(ibDocument* doc, long flags)
{
	m_readOnly = flags == ibDOC_READONLY;

	return ibView::OnCreate(doc, flags);
}

void ibTextEditView::OnDraw(ibDataNode& frame)
{
	const ibTextDocument* const document = dynamic_cast<const ibTextDocument*>(GetDocument());
	if (document == nullptr)
		return;

	// THE TAB'S VIEW IS A TEXTBOX'S NODE — a client draws it with the one it draws a form's text box with, as a sheet's
	// is a gridbox's. The text it shows, and whether it takes typing; what is typed comes back as Change {Text}.
	frame.SetClsid(g_controlTextBoxCLSID);
	ibDataNode& state = frame.Child(ibProtocol::ibView::State);
	state.SetValue(ibProtocol::ibView::ibText::Text, document->GetText());
	if (m_readOnly)
		state.SetValue(ibProtocol::ibView::ibText::ReadOnly, true);
}

bool ibTextEditView::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	ibTextDocument* const document = dynamic_cast<ibTextDocument*>(GetDocument());
	if (document == nullptr || event != ibProtocol::ibEvent::ibKind::Change || m_readOnly)
		return false;

	document->SetText(args.GetValue<ibString>(ibProtocol::ibView::ibText::Text));
	return true;
}

// ----------------------------------------------------------------------------
// ibTextDocument: ibDocument and its text married
// ----------------------------------------------------------------------------

// ----------------------------------------------------------------------------
// ibTextFileDocument implementation
// ----------------------------------------------------------------------------

bool ibTextFileDocument::OnCreate(const ibString& path, long flags)
{
	if (!ibDocument::OnCreate(path, flags))
		return false;

	return true;
}

// The text is the document's own, so it saves and loads it itself rather than through Save/LoadObject.
// Its file is the session's temporary one (ibTempFile), where the desktop's was on disk.
bool ibTextFileDocument::DoSaveDocument(const ibString& filename)
{
	ibTempFile file;
	if (!file.Open(filename, ibTempFile::write) || !file.Write(m_text))
		return false;

	return true;
}

bool ibTextFileDocument::DoOpenDocument(const ibString& filename)
{
	ibTempFile file(filename);
	if (!file.IsOpened() || !file.ReadAll(&m_text))
		return false;

	Modify(false);
	return true;
}
