// FORKED from the wxUniversal theme engine (wx -> ib prefixes applied mechanically).
// Revive control by control: fix compile errors, add to the demo form (docs/private/deskgui.md,
// the porting workflow).

/////////////////////////////////////////////////////////////////////////////
// Name:        wx/univ/textctrl.h
// Purpose:     ibTextCtrl class
// Author:      Vadim Zeitlin
// Created:     15.09.00
// Copyright:   (c) 2000 SciTech Software, Inc. (www.scitechsoft.com)
// Licence:     ibWindows licence
/////////////////////////////////////////////////////////////////////////////

#ifndef _DESKGUI_UNIV_TEXTCTRL_H_
#define _DESKGUI_UNIV_TEXTCTRL_H_

#include "deskgui/deskgui.h"
#include "core/inputMask.h"   // ibInputMask - what a masked field lets the person type

class wxCaret;
class ibTextCtrlCommandProcessor;

#include "deskgui/univ/inputHandler.h"
#include "deskgui/univ/scrolwin.h"    // for ibScrollHelper

// ----------------------------------------------------------------------------
// ibTextCtrl actions
// ----------------------------------------------------------------------------

// cursor movement and also selection and delete operations
#define ibACTION_TEXT_GOTO          wxT("goto")  // to pos in numArg
#define ibACTION_TEXT_FIRST         wxT("first") // go to pos 0
#define ibACTION_TEXT_LAST          wxT("last")  // go to last pos
#define ibACTION_TEXT_HOME          wxT("home")
#define ibACTION_TEXT_END           wxT("end")
#define ibACTION_TEXT_LEFT          wxT("left")
#define ibACTION_TEXT_RIGHT         wxT("right")
#define ibACTION_TEXT_UP            wxT("up")
#define ibACTION_TEXT_DOWN          wxT("down")
#define ibACTION_TEXT_WORD_LEFT     wxT("wordleft")
#define ibACTION_TEXT_WORD_RIGHT    wxT("wordright")
#define ibACTION_TEXT_PAGE_UP       wxT("pageup")
#define ibACTION_TEXT_PAGE_DOWN     wxT("pagedown")
#define ibACTION_TEXT_RETURN        wxT("return")

// clipboard operations
#define ibACTION_TEXT_COPY          wxT("copy")
#define ibACTION_TEXT_CUT           wxT("cut")
#define ibACTION_TEXT_PASTE         wxT("paste")

// insert text at the cursor position: the text is in strArg of PerformAction
#define ibACTION_TEXT_INSERT        wxT("insert")

// if the action starts with either of these prefixes and the rest of the
// string is one of the movement commands, it means to select/delete text from
// the current cursor position to the new one
#define ibACTION_TEXT_PREFIX_SEL    wxT("sel")
#define ibACTION_TEXT_PREFIX_DEL    wxT("del")

// mouse selection
#define ibACTION_TEXT_ANCHOR_SEL    wxT("anchorsel")
#define ibACTION_TEXT_EXTEND_SEL    wxT("extendsel")
#define ibACTION_TEXT_SEL_WORD      wxT("wordsel")
#define ibACTION_TEXT_SEL_LINE      wxT("linesel")

// undo or redo
#define ibACTION_TEXT_UNDO          wxT("undo")
#define ibACTION_TEXT_REDO          wxT("redo")

// ----------------------------------------------------------------------------
// ibTextCtrl
// ----------------------------------------------------------------------------

#include <wx/artprov.h>       // wxArtID - a button's picture by its name (GetButtonBitmap)
#include <wx/bmpbndl.h>       // wxBitmapBundle - a button's picture (GetButtonBitmap)
#include <wx/textctrl.h>      // wxTextCtrlIface, wxTE_* styles
#include "deskgui/univ/ctrl/control.h"

class ibButton;
class ibComboPopup;
class ibComboPopupWindow;

// THE FIELD'S BUTTONS PRESSED (ibTextCtrl::ShowSelectButton...): "..." picks a value, "×" clears it, the glass opens
// it. Sent by the field, its value in the string (but for Clear), and queued: a handler that opens a choice or a form
// may rebuild the form, the field with it, while the press is still being handled under it.
// ▾ is the field's list dropping (ShowPopup), its value in the string: sent, not queued, before the list drops - the
// handler fills it with what there is to pick, or, the field holding none (SetPopupControl), drops what it has itself.
wxDECLARE_EXPORTED_EVENT(DESKGUI_API, wxEVT_CONTROL_BUTTON_DROPDOWN, wxCommandEvent);
wxDECLARE_EXPORTED_EVENT(DESKGUI_API, wxEVT_CONTROL_BUTTON_SELECT, wxCommandEvent);
wxDECLARE_EXPORTED_EVENT(DESKGUI_API, wxEVT_CONTROL_BUTTON_OPEN, wxCommandEvent);
wxDECLARE_EXPORTED_EVENT(DESKGUI_API, wxEVT_CONTROL_BUTTON_CLEAR, wxCommandEvent);

// SEAM vs univ: wxTextCtrlBase sits on the native wxControl in our build;
// wxTextCtrlIface carries the windowless text API (wxTextAreaBase +
// wxTextEntryBase), so the control derives from ibControl + the iface
class DESKGUI_API ibTextCtrl : public ibControl,
                               public wxTextCtrlIface,
                               public ibScrollHelper
{
public:
    // creation
    // --------

    ibTextCtrl() : ibScrollHelper(this) { Init(); }

    ibTextCtrl(wxWindow *parent,
               wxWindowID id,
               const wxString& value = wxEmptyString,
               const wxPoint& pos = wxDefaultPosition,
               const wxSize& size = wxDefaultSize,
               long style = 0,
               const wxValidator& validator = wxDefaultValidator,
               const wxString& name = wxASCII_STR(wxTextCtrlNameStr))
        : ibScrollHelper(this)
    {
        Init();

        Create(parent, id, value, pos, size, style, validator, name);
    }

    bool Create(wxWindow *parent,
                wxWindowID id,
                const wxString& value = wxEmptyString,
                const wxPoint& pos = wxDefaultPosition,
                const wxSize& size = wxDefaultSize,
                long style = 0,
                const wxValidator& validator = wxDefaultValidator,
                const wxString& name = wxASCII_STR(wxTextCtrlNameStr));

    virtual ~ibTextCtrl();

    // wxTextCtrlBase shims (see the SEAM note above)
    bool IsMultiLine() const { return (GetWindowStyle() & wxTE_MULTILINE) != 0; }
    bool IsSingleLine() const { return !IsMultiLine(); }

    // context menu (native bridge until the univ menu revives)
    void OnContextMenu(wxContextMenuEvent& event);
    void OnContextMenuCommand(wxCommandEvent& event);

    // wxTextAreaBase pure virtuals: univ has no rich-style support, same
    // honest no-ops wxTextCtrlBase used to provide
    virtual bool SetStyle(long WXUNUSED(start), long WXUNUSED(end),
        const wxTextAttr& WXUNUSED(style)) override { return false; }
    virtual bool GetStyle(long WXUNUSED(position),
        wxTextAttr& WXUNUSED(style)) override { return false; }
    virtual bool SetDefaultStyle(const wxTextAttr& WXUNUSED(style)) override { return false; }

    // wxTextEntryBase plumbing
    virtual wxWindow *GetEditableWindow() override { return this; }

    // implement base class pure virtuals
    // ----------------------------------

    virtual int GetLineLength(wxTextCoord lineNo) const override;
    virtual wxString GetLineText(wxTextCoord lineNo) const override;
    virtual int GetNumberOfLines() const override;

    virtual bool IsModified() const override;
    virtual bool IsEditable() const override;

    virtual void SetMaxLength(unsigned long len) override;
    // If the return values from and to are the same, there is no selection.
    virtual void GetSelection(wxTextPos* from, wxTextPos* to) const override;

    // operations
    // ----------

    // editing
    virtual void Clear() override;
    virtual void Replace(wxTextPos from, wxTextPos to, const wxString& value) override;
    virtual void Remove(wxTextPos from, wxTextPos to) override;

    // sets/clears the dirty flag
    virtual void MarkDirty() override;
    virtual void DiscardEdits() override;

    // writing text inserts it at the current position, appending always
    // inserts it at the end
    virtual void WriteText(const wxString& text) override;
    virtual void AppendText(const wxString& text) override;

    // translate between the position (which is just an index in the text ctrl
    // considering all its contents as a single strings) and (x, y) coordinates
    // which represent (logical, i.e. unwrapped) column and line.
    virtual wxTextPos XYToPosition(wxTextCoord x, wxTextCoord y) const override;
    virtual bool PositionToXY(wxTextPos pos,
                              wxTextCoord *x, wxTextCoord *y) const override;

    // wxUniv-specific: find a screen position (in client coordinates) of the
    // given text position or of the caret
    bool PositionToLogicalXY(wxTextPos pos, wxCoord *x, wxCoord *y) const;
    bool PositionToDeviceXY(wxTextPos pos, wxCoord *x, wxCoord *y) const;
    wxPoint GetCaretPosition() const;

    virtual void ShowPosition(wxTextPos pos) override;

    // Clipboard operations
    virtual void Copy() override;
    virtual void Cut() override;
    virtual void Paste() override;

    // Undo/redo
    virtual void Undo() override;
    virtual void Redo() override;

    virtual bool CanUndo() const override;
    virtual bool CanRedo() const override;

    // Insertion point
    virtual void SetInsertionPoint(wxTextPos pos) override;
    virtual void SetInsertionPointEnd() override;
    virtual wxTextPos GetInsertionPoint() const override;
    virtual wxTextPos GetLastPosition() const override;

    virtual void SetSelection(wxTextPos from, wxTextPos to) override;
    virtual void SetEditable(bool editable) override;

    // wxUniv-specific methods
    // -----------------------

    // caret stuff
    virtual void ShowCaret(bool show = true);
    void HideCaret() { ShowCaret(false); }
    void CreateCaret(); // for the current font size

    // helpers for cursor movement
    wxTextPos GetWordStart() const;
    wxTextPos GetWordEnd() const;

    // selection helpers
    bool HasSelection() const
        { return m_selStart != -1 && m_selEnd > m_selStart; }
    void ClearSelection();
    void RemoveSelection();
    wxString GetSelectionText() const;

    virtual wxTextCtrlHitTestResult HitTest(const wxPoint& pt, long *pos) const override;
    virtual wxTextCtrlHitTestResult HitTest(const wxPoint& pt,
                                            wxTextCoord *col,
                                            wxTextCoord *row) const override;

    // find the character at this position in the given line, return value as
    // for HitTest()
    //
    // NB: x is the logical coord (client and unscrolled)
    wxTextCtrlHitTestResult HitTestLine(const wxString& line,
                                        wxCoord x,
                                        wxTextCoord *colOut) const;

    // bring the given position into view
    void ShowHorzPosition(wxCoord pos);

    // scroll the window horizontally so that the first character shown is in
    // position pos
    void ScrollText(wxTextCoord col);

    // adjust the DC for horz text control scrolling too
    virtual void DoPrepareReadOnlyDC(wxReadOnlyDC& dc) override;

    // implementation only from now on
    // -------------------------------

    // override this to take into account our scrollbar-less scrolling
    virtual void CalcUnscrolledPosition(int x, int y, int *xx, int *yy) const;
    virtual void CalcScrolledPosition(int x, int y, int *xx, int *yy) const;

    // perform an action
    virtual bool PerformAction(const ibControlAction& action,
                               long numArg = -1,
                               const wxString& strArg = wxEmptyString) override;

    static ibInputHandler *GetStdInputHandler(ibInputHandler *handlerDef);
    virtual ibInputHandler *DoGetStdInputHandler(ibInputHandler *handlerDef) override
    {
        return GetStdInputHandler(handlerDef);
    }

    // override these methods to handle the caret
    virtual bool SetFont(const wxFont &font) override;
    virtual bool Enable(bool enable = true) override;

    // SEAM vs MSW: a single-line field come to from the keyboard has its text selected, as the dialog manager selects
    // an EDIT's (wxWindowMSW asks the EDIT for DLGC_HASSETSEL - this field is no EDIT)
    virtual void SetFocusFromKbd() override;

    // A WIDTH THAT IS SET IS ANSWERED NO NARROWER THAN THE FIELD CAN BE TYPED IN. A form author gives a field a width
    // (a sum: 72 pixels), and the title and the field's buttons are drawn inside that same width, so on a narrow field
    // they used up all of it and left the text none - a field with nowhere to enter the value. Asked here, of the
    // control, a sizer never lays it out narrower whoever set the width, and the answer follows the title and the
    // buttons as they change. A width that is not set stays unset: the best size already leaves room.
    virtual wxSize GetMinSize() const override;
    virtual wxSize GetMaxSize() const override;

    // a field that can be typed into lives on the content colour, not on the chrome - its white well tells it; one that
    // cannot, read-only or disabled, framed or not, stands on the surface under it, its frame paler
    // (ibLunaRenderer::DrawTextBorder), as a read-only EDIT is on wxMSW (WM_CTLCOLORSTATIC, the dialog's colour). A
    // framed one kept the well until 2026-11-13 and could not be told from one typed into (Max, variant E3); About's
    // values took a field's cream once the dialog stopped setting them its own colour (2026-11-12). On GTK3/Cocoa the
    // same - the field is the engine's there too
    virtual bool HasContentBackground() const override { return m_isEditable && IsEnabled(); }

    // more readable flag testing methods
    bool IsPassword() const { return HasFlag(wxTE_PASSWORD); }
    bool WrapLines() const { return m_wrapLines; }

    // SEAM vs univ: the kind of field, changed in place (the canon fixed both at creation) - the text carried over
    void SetPassword(bool password);

    // A password's hint too. wx refuses one: a native field would show it as asterisks, and this one draws its text itself.
    virtual bool SetHint(const wxString& hint) override;
    void SetMultiLine(bool multiLine);
    // SEAM vs univ: THE INPUT MASK (core/inputMask.h) - what the person may type, position by position: a key its
    // position does not take does not go in, the characters written in the mask stay; an empty one is none. A
    // multi-line field has none (GetMask): a mask is positions on one line. The text set from outside is not laid
    // into it - the caller's text stands
    void SetMask(const ibInputMask& mask);
    const ibInputMask& GetMask() const;

    // THE FIELD'S BUTTONS - inside its frame, after the text, as tall as it: ▾, "…", "×", the glass; none unless shown.
    // Their presence does not change the field's best size: they take their room from the text.
    void ShowDropDownButton(bool show = true);
    bool IsDropDownButtonVisible() const;
    void ShowSelectButton(bool show = true);
    bool IsSelectButtonVisible() const;
    void ShowOpenButton(bool show = true);
    bool IsOpenButtonVisible() const;
    void ShowClearButton(bool show = true);
    bool IsClearButtonVisible() const;

    // DropDown, Select and Clear change the value: a field that is not editable locks them (SetEditable), greyed in
    // their place; given back here where the text is read-only but the value is still picked. Open only reads. A
    // read-only field with its ▾ given back is a choice (IsChoice): picked, not typed.
    void EnableDropDownButton(bool enable);
    void EnableSelectButton(bool enable);
    void EnableClearButton(bool enable);

    // THE FIELD'S LIST - what its ▾ drops under its frame (wx's wxComboCtrl's popup; a combo box's items, a date's
    // calendar): set once, its control made in a transient window of the field and gone with it. It is told the value
    // as it drops and as the value is set (ibComboPopup::SetStringValue); a disabled field drops nothing.
    void SetPopupControl(ibComboPopup* popup);
    ibComboPopup* GetPopupControl() const { return m_popup; }
    void ShowPopup();
    void HidePopup();
    bool IsPopupShown() const;

    // the strip before the text its list paints (ibComboPopup::PaintComboControl) - the value's picture; 0, the
    // default: none
    void SetCustomPaintWidth(int width);
    int GetCustomPaintWidth() const { return m_widthCustomPaint; }

    // A field's button's picture (wxART_SELECT_BUTTON…) drawn to fill the button as large as it now is - a square
    // as wide as its narrower side, less a margin: it grows with the field, as a character of its font would not. The
    // field's own and the inspector's lone "..." alike (ibPropertyGrid::GenerateEditorButton).
    static wxBitmapBundle GetButtonBitmap(const wxArtID& id, const wxWindow* button);

    // the text area of a field whose width is set, in DIP (GetMinSize)
    static constexpr int kMinimumTextWidth = 56;

    // override ibScrollHelper method to prevent (auto)scrolling beyond the end
    // of line
    virtual bool SendAutoScrollEvents(wxScrollWinEvent& event) const override;

    // SEAM vs wx: the room the lines get for a window of that size - the scroll helper scrolls the text area
    // (SetTargetRect), not the window, and asks it whether the scrollbars can go (as the grid, the data view and the list)
    virtual wxSize GetSizeAvailableForScrollTarget(const wxSize& size) override;

    // idle processing
    virtual void OnInternalIdle() override;

protected:
    // ensure we have correct default border
    virtual wxBorder GetDefaultBorder() const override { return wxBORDER_SUNKEN; }

    // override base class methods
    virtual void DrawBorder(wxDC& dc, const wxRect& rect) override;

    // calc the size from the text extent
    virtual wxSize DoGetBestClientSize() const override;
    virtual wxSize DoGetSizeFromTextSize(int xlen, int ylen = -1) const override;
    // SEAM vs wx: the lines' size is at least the text area they are scrolled in, not the window's client area
    virtual wxSize DoGetVirtualSize() const override;

    // SEAM vs univ: the margins of wxMSW's field - the horizontal one stands on both sides of the text in place of the
    // theme's padding (a grid's editor sets none: its text where the cell drew it), a vertical one it has not
    virtual bool DoSetMargins(const wxPoint& pt) override;
    virtual wxPoint DoGetMargins() const override;

    // implements Set/ChangeValue()
    virtual void DoSetValue(const wxString& value, int flags = 0) override;
    virtual wxString DoGetValue() const override;

    // SEAM vs univ: THE TEXT OF wxEVT_TEXT. wxCommandEvent::GetString() asks the window for it (WXGetTextEntry), and
    // only wx's text entry answers - this field is not one, and its events came with an empty string to a handler
    // reading the text from the event (the application tree's search, the help's). Its own get it here, before any
    // handler.
    virtual bool TryBefore(wxEvent& event) override;

#if wxUSE_ACCEL
    // SEAM vs univ: the keys used for editing the text are the field's, not an accelerator's - wxTextCtrlBase's own
    // (FORKED from src/common/textcmn.cpp; this field is not derived from it): the window's Ctrl+V went to the active
    // view and pasted into its editor, the Watch's name field got nothing
    virtual bool ClaimsKeyBeforeAccelerator(const wxKeyEvent& event, int command) const override;
#endif // wxUSE_ACCEL

    // common part of all ctors
    void Init();

    // drawing
    // -------

    // draw the text in the given rectangle
    void DoDrawTextInRect(wxDC& dc, const wxRect& rectUpdate);

    // draw the line wrap marks in this rect
    void DoDrawLineWrapMarks(wxDC& dc, const wxRect& rectUpdate);

    // line/row geometry calculations
    // ------------------------------

    // get the extent (width) of the text
    wxCoord GetTextWidth(const wxString& text) const;

    // get the logical text width (accounting for scrolling)
    wxCoord GetTotalWidth() const;

    // get total number of rows (different from number of lines if the lines
    // can be wrapped)
    wxTextCoord GetRowCount() const;

    // find the number of rows in this line (only if WrapLines())
    wxTextCoord GetRowsPerLine(wxTextCoord line) const;

    // get the starting row of the given line
    wxTextCoord GetFirstRowOfLine(wxTextCoord line) const;

    // get the row following this line
    wxTextCoord GetRowAfterLine(wxTextCoord line) const;

    // refresh functions
    // -----------------

    // the text area is the part of the window in which the text can be
    // displayed, i.e. part of it inside the margins and the real text area is
    // the area in which the text *is* currently displayed: for example, in the
    // multiline control case the text area can have extra space at the bottom
    // which is not tall enough for another line and which is then not included
    // into the real text area
    wxRect GetRealTextArea() const;

    // refresh the text in the given (in logical coords) rect
    void RefreshTextRect(const wxRect& rect, bool textOnly = true);

    // refresh the line wrap marks for the given range of lines (inclusive)
    void RefreshLineWrapMarks(wxTextCoord rowFirst, wxTextCoord rowLast);

    // refresh the text in the given range (in logical coords) of this line, if
    // width is 0, refresh to the end of line
    void RefreshPixelRange(wxTextCoord line, wxCoord start, wxCoord width);

    // refresh the text from in the given line range (inclusive)
    void RefreshLineRange(wxTextCoord lineFirst, wxTextCoord lineLast);

    // refresh the text in the given range which can span multiple lines - the whole lines it touches
    // (this method accepts arguments in any order)
    void RefreshTextRange(wxTextPos start, wxTextPos end);

    // get the text to show: either the text itself or the text replaced with
    // starts for wxTE_PASSWORD control
    wxString GetTextToShow(const wxString& text) const;
    // The text shown is the hint, not what was typed.
    bool IsHintShown() const;

    // find the row in this line where the given position (counted from the
    // start of line) is
    wxTextCoord GetRowInLine(wxTextCoord line,
                             wxTextCoord col,
                             wxTextCoord *colRowStart = nullptr) const;

    // find the number of characters of a line before it wraps
    // (and optionally also the real width of the line)
    size_t GetPartOfWrappedLine(const wxChar* text,
                                wxCoord *widthReal = nullptr) const;

    // get the start and end of the selection for this line: if the line is
    // outside the selection, both will be -1 and false will be returned
    bool GetSelectedPartOfLine(wxTextCoord line,
                               wxTextPos *start, wxTextPos *end) const;

    // update the text rect: the zone inside our client rect (its coords are
    // client coords) which contains the text
    void UpdateTextRect();

    // calculate the last visible position
    void UpdateLastVisible();

    // move caret to the given position unconditionally
    // (SetInsertionPoint() does nothing if the position didn't change)
    void DoSetInsertionPoint(wxTextPos pos);

    // move caret to the new position without updating the display (for
    // internal use only)
    void MoveInsertionPoint(wxTextPos pos);

    // set the caret to its initial (default) position
    void InitInsertionPoint();

    // get the width of the longest line in pixels
    wxCoord GetMaxWidth() const;

    // force recalculation of the max line width
    void RecalcMaxWidth();

    // update the max width after the given line was modified
    void UpdateMaxWidth(wxTextCoord line);

    // hit testing
    // -----------

    // HitTest2() is more efficient than 2 consecutive HitTest()s with the same
    // line (i.e. y) and it also returns the offset of the starting position in
    // pixels
    //
    // as the last hack, this function accepts either logical or device (by
    // default) coords depending on devCoords flag
    wxTextCtrlHitTestResult HitTest2(wxCoord y,
                                     wxCoord x1,
                                     wxCoord x2,
                                     wxTextCoord *row,
                                     wxTextCoord *colStart,
                                     wxTextCoord *colEnd,
                                     wxTextCoord *colRowStart,
                                     bool devCoords = true) const;

    // HitTest() version which takes the logical text coordinates and not the
    // device ones
    wxTextCtrlHitTestResult HitTestLogical(const wxPoint& pos,
                                           wxTextCoord *col,
                                           wxTextCoord *row) const;

    // get the line and the row in this line corresponding to the given row,
    // return true if ok and false if row is out of range
    //
    // NB: this function can only be called for controls which wrap lines
    bool GetLineAndRow(wxTextCoord row,
                       wxTextCoord *line,
                       wxTextCoord *rowInLine) const;

    // get the height of one line (the same for all lines)
    wxCoord GetLineHeight() const
    {
        // this one should be already precalculated
        wxASSERT_MSG( m_heightLine != -1, wxT("should have line height") );

        return m_heightLine;
    }

    // get the average char width
    wxCoord GetAverageWidth() const { return m_widthAvg; }

    // recalc the line height and char width (to call when the font changes)
    void RecalcFontMetrics();

    // vertical scrolling helpers
    // --------------------------

    // all these functions are for multi line controls only

    // get the number of visible lines
    size_t GetLinesPerPage() const;

    // return the position above the cursor or INVALID_POS_VALUE
    wxTextPos GetPositionAbove();

    // return the position below the cursor or INVALID_POS_VALUE
    wxTextPos GetPositionBelow();

    // event handlers
    // --------------
    void OnPaint(wxPaintEvent& event);
    void OnChar(wxKeyEvent& event);
    void OnSize(wxSizeEvent& event);

public:
    // SEAM vs univ: the univ partial-blit scroll (ScrollNoRefresh on the
    // target rect) leaves stale rows with the buffered paint pipeline —
    // scroll by full repaint instead (the prepared-DC origin does the rest)
    virtual void ScrollWindow(int dx, int dy,
                              const wxRect* rect = nullptr) override;

protected:

    // return the struct containing control-type dependent data
    struct wxTextSingleLineData& SData() { return *m_data.sdata; }
    struct wxTextMultiLineData& MData() { return *m_data.mdata; }
    struct wxTextWrappedData& WData() { return *m_data.wdata; }
    const wxTextSingleLineData& SData() const { return *m_data.sdata; }
    const wxTextMultiLineData& MData() const { return *m_data.mdata; }
    const wxTextWrappedData& WData() const { return *m_data.wdata; }

    // clipboard operations (unlike the versions without Do prefix, they have a
    // return code)
    bool DoCut();
    bool DoPaste();

    bool ClickDefaultButtonIfPossible();

private:
    // the lines' data of the kind the style asks for - one line, lines, wrapped lines - made and deleted (Create,
    // SetMultiLine, the dtor)
    void CreateLinesData(long style);
    void DeleteLinesData();

    // the field's buttons: each made when first shown, laid out after the text (UpdateTextRect) with its picture drawn
    // to its size there, its press sent as the field's (wxEVT_CONTROL_BUTTON_*)
    void ShowButton(ibButton*& button, bool show);
    int GetButtonWidth() const;
    int GetButtonsWidth() const;
    void OnFieldButton(wxCommandEvent& event);

    // ▾ pressed - on the press, as a combo's drop button: the list goes up if shown, else drops (ShowPopup)
    void OnDropDownButton(wxMouseEvent& event);

    // read-only with its ▾ given back: the frame is an open field's, there is no caret, and nothing is selected as
    // the focus comes - the value is picked, not typed (DrawBorder, CreateCaret, SetFocusFromKbd)
    bool IsChoice() const;

    // all these methods are for multiline text controls only

    // update the scrollbars (only called from OnIdle)
    void UpdateScrollbars();

    // get read only access to the lines of multiline control
    inline const wxArrayString& GetLines() const;
    inline size_t GetLineCount() const;

    // replace a line (returns true if the number of rows in thel ine changed)
    bool ReplaceLine(wxTextCoord line, const wxString& text);

    // remove a line
    void RemoveLine(wxTextCoord line);

    // insert a line at this position
    void InsertLine(wxTextCoord line, const wxString& text);

    // calculate geometry of this line
    void LayoutLine(wxTextCoord line, class wxWrappedLineData& lineData) const;

    // calculate geometry of all lines until the given one
    void LayoutLines(wxTextCoord lineLast) const;

    // the initially specified control size
    wxSize m_sizeInitial;

    // the global control text
    wxString m_value;

    // current position
    wxTextPos m_curPos;
    wxTextCoord m_curCol,
                m_curRow;

    // last position (only used by GetLastPosition())
    wxTextPos m_posLast;

    // max text line length
    unsigned long m_maxLength;

    // the input mask the person types through (SetMask); none when empty
    ibInputMask m_mask;

    // selection
    wxTextPos m_selAnchor,
              m_selStart,
              m_selEnd;

    // flags
    bool m_isModified:1,
         m_isEditable:1,
         m_hasCaret:1,
         m_wrapLines:1; // changes with the lines' data only (CreateLinesData)

    // the field's buttons, none until shown (ShowSelectButton...)
    ibButton *m_buttonDropDown = nullptr,
             *m_buttonSelect = nullptr,
             *m_buttonClear = nullptr,
             *m_buttonOpen = nullptr;

    // the field's list and the transient window it is made in (SetPopupControl), none until set; the strip before the
    // text it paints
    ibComboPopup *m_popup = nullptr;
    ibComboPopupWindow *m_winPopup = nullptr;
    int m_widthCustomPaint = 0;

    // the rectangle (in client coordinates) to draw text inside
    wxRect m_rectText;

    // the margin SetMargins gave the text on its left and right, -1 while the theme's padding stands
    wxCoord m_marginText = -1;

    // the height of one line (cached value of GetCharHeight)
    wxCoord m_heightLine;

    // and the average char width (cached value of GetCharWidth)
    wxCoord m_widthAvg;

    // we have some data which depends on the kind of control (single or multi
    // line)
    union
    {
        wxTextSingleLineData *sdata;
        wxTextMultiLineData *mdata;
        wxTextWrappedData *wdata;
        void *data;
    } m_data;

    // the object to which we delegate our undo/redo implementation
    ibTextCtrlCommandProcessor *m_cmdProcessor;

    wxDECLARE_EVENT_TABLE();
    wxDECLARE_DYNAMIC_CLASS(ibTextCtrl);

    friend class wxWrappedLineData;
};

#endif // _DESKGUI_UNIV_TEXTCTRL_H_

