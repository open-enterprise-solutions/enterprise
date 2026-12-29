#ifndef _FRMCLIENT_VIEW_GRID_BOX_H__
#define _FRMCLIENT_VIEW_GRID_BOX_H__

#include <memory>
#include <thread>
#include <vector>

#include "frmclient/visualView/ctrl/frame.h"
#include "deskgui/univ/panel.h"
#include "core/print/printParameters.h"   // ibPrintParameters — how the sheet goes on paper

class ibViewCommandBar;
class ibGridEvent;
class ibSpreadsheetObject;

// THE SPREADSHEET CONTROL — the old desktop's:its command bar above the sheet, which is
// a DOCUMENT and its VIEW, held as long as the box lives (ibSpreadsheetGridBoxDocument / ibSpreadsheetGridBoxView). The
// view's editor draws the sheet as the desktop's does, and while the box is the active control the form's view hands
// the view its menu, its toolbar and its commands (GetControlView).
//
// The sheet is the server's, read when the sheet on show is another (its State's Version) — a part after another, on a
// thread of the box's own, as a list reads its page — and put into the document WHOLE, when its last part lands; not
// while its report composes it. Changed here, each part that changed goes back, as Change {Sheet, Anchor, Count}; a cell
// double-clicked goes back as Cell {Row, Col}, counted from 1.
class ibValueGridBox : public ibValueFrame {
public:

	ibValueGridBox(ibVisualHostClient& host, long long controlId);
	virtual ~ibValueGridBox();

	virtual void Create(wxWindow* parent, const ibProtocolNode& node) override;
	virtual void Update(const ibProtocolNode& node) override;
	virtual wxWindow* GetWindow() const override;

	// The view of the document this box holds — the form's view is a facade over it while the box is the active
	// control (menu, toolbar, commands, printing, saving).
	virtual ibFrontendView* GetControlView() const override;
	virtual ibViewCommandBar* GetCommandBar() const override { return m_commandBar.get(); }

private:

	// The sheet of a version read whole — `read` the version it came at, its parts as the server has them (kept for a
	// sheet that takes edits), the pictures a picture of it is chosen from (a template's); none: refused, not given, or
	// composed again on its way — put on show on the window's thread.
	void OnSheetFetched(long long version, long long read, const std::shared_ptr<ibSpreadsheetObject>& document,
		std::vector<ibDataValue> parts, const ibDataNode& pictures);
	// ⭐ THE FIRST ROWS OF A LONG SHEET, shown as they come: a grid of their own in the sheet's place, to look at and to scroll —
	// as long as the whole sheet is, the rows not come yet blank — with how far the rest has come in its corner. The sheet on
	// show, and with it all that is done with one (copying, finding, printing, saving), is the one before until all of this
	// one is here (OnSheetFetched takes the grid away).
	void OnFirstRowsFetched(const std::shared_ptr<ibSpreadsheetObject>& document);
	void EndPreview();
	// The document changed — each part of it that changed, as the editor left it, handed over.
	void OnSheetModified(const struct ibSpreadsheetDescription& spreadsheetDesc);
	// How the sheet goes on paper, set in the print window's Page Setup — handed over: the server's document takes it,
	// a PDF written after goes on it, and keeps it under its print parameters' key.
	void OnPageSetup(const ibPrintParameters& printParams);
	void OnCellLeftClick(ibGridEvent& event);
	// The sheet on show edited or only read, as the State says (its ReadOnly) — kept for a sheet still on its way.
	void EnableEditing(bool editable);
	// …and how it goes on paper (its PrintParameters), kept the same way.
	void SetPrintParameters(const ibPrintParameters& printParams);

	ibPanel*                          m_panel = nullptr;
	std::unique_ptr<ibViewCommandBar> m_commandBar;
	ibViewFetcher                     m_fetcher;

	long long m_version = -1;        // the sheet on show — -1: none yet; a version that brought none is asked no more
	long long m_fetchVersion = -1;   // …the one on its way — -1: none
	bool m_editable = false;         // whether the sheet takes edits, as the State said last
	ibPrintParameters m_printParameters;   // …and how it goes on paper

	// ⭐ THE SHEET A PART AT A TIME ON THE WIRE (2026-12-03: a report's sheet was megabytes, one fetch the server's queue
	// stood behind) — s_partRows rows a part. A sheet that takes edits keeps each as the server has it, so an edit hands
	// back only the parts it changed.
	static constexpr int s_partRows = 200;
	// …and read so: the first part is what a person waits for, the rest come in larger ones — each is a round trip.
	static constexpr int s_readRows = 1000;
	std::vector<ibDataValue> m_parts;   // by part, as the server has it
	// What the sheet is to its report, as the server said it last (its State's ComposeState).
	ibProtocol::ibForm::ibSpreadsheet::ibComposeState m_composeState = ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composed;
	wxString m_composeError;   // …and why it was not composed, when that is what it said (Refused)

	// The sheet's read — one at a time, the previous waited out before the next and as the box goes: it speaks to the
	// communicator the window holds (the list's model's, ibDataViewModel::SubmitFetchAsync).
	std::thread           m_fetchThread;
	// …and whether it is still the one wanted — asked between its parts and before what it hands the UI touches this;
	// another taken in its place when another sheet is read, gone with the box.
	std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

	// The document (it holds the sheet on show) and its view, both as long as the box lives — held side by side so
	// nothing is cast to find them. The box's Create creates the view, its going closes it.
	class ibSpreadsheetGridBoxDocument* m_gridDocument = nullptr;
	class ibSpreadsheetGridBoxView*     m_gridView = nullptr;
	class ibGridEditor*                 m_preview = nullptr;   // the first rows' grid (OnFirstRowsFetched), while there is one
};

#endif
