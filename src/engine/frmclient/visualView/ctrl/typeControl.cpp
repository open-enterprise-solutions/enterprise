#include "typeControl.h"
#include "deskgui/typeconv.h"   // DateTimeToWxDateTime / WxDateTimeToDateTime — a date across to wx and back

#include <utility>   // std::exchange — the owner told once

#include "deskgui/univ/ctrl/calendarCtrl.h"
#include "deskgui/univ/ctrl/timePickerCtrl.h"
#include "deskgui/univ/popupWindow.h"   // ibPopupWindow — a choice's window, the theme's popup
#include <wx/sizer.h>
#include "deskgui/univ/theme.h"          // ibThemeEngine — a choice window's ground and grey are the theme's
#include "deskgui/univ/colourScheme.h"   // wxTHEME_COLOUR

#include "core/clsid.h"                       // a family (`AnyRef`) — no type a cell stands on by itself
#include "core/localization/numberSeparator.h"   // ibDecimalSeparator — the calculator's point
#include "frmclient/mainFrame/mainFrame.h"   // ibFrontendMainFrame::ChooseValue — a value of the server's type
#include "frmclient/visualView/ctrl/frame.h"
#include "deskgui/univ/ctrl/control.h"         // ibControl — where a quick choice drops down from, beside its title
#include "deskgui/univ/ctrl/button.h"          // ibButton — the calculator's keys, the OK of a window
#include "deskgui/univ/ctrl/listBox.h"         // ibListBox — the quick choice's list
#include "deskgui/univ/ctrl/textCtrl.h"        // ibTextCtrl — the text a list is offered under
#include "protocol/protocol.h"                 // ibProtocol::ibForm::ibState::AutoComplete
#include "deskgui/univ/ctrl/staticText.h"      // ibStaticText — the calculator's display
#include "frmclient/backend/system/value/valueType.h"   // ibValueTypeDescription — the empty value of a settled type

bool ibTypeControlFactory::ChooseValue(ibControlFrame* ownerValue, const ibChooseValueRequest& request, wxWindow* parent)
{
	if (ownerValue == nullptr)
		return false;

	// THE VALUES OFFERED — the server's quick choice: dropped as they came, nothing to settle and nothing to read off a value.
	if (!request.m_values.empty())
		return ibTypeControlFactory::QuickChoice(ownerValue, request, parent);

	ibValue current;
	ownerValue->GetControlValue(current);

	// The type the cell stands on — a cell's own; the holder of a server's question has none but its value's class.
	ibTypeControlFactory* const factory = dynamic_cast<ibTypeControlFactory*>(ownerValue);
	const ibTypeDescription type = factory != nullptr ? factory->GetTypeValueDesc() : ibTypeDescription(current.GetClassType());

	// UNDEFINED = the type is not settled yet. A cell of ONE type stands on it here, and its value is chosen in this very
	// call. A cell of several — or of a family, `CatalogRef`, `AnyRef` — puts the type to the user, and that is the
	// server's question, as it was the desktop's (ShowSelectType there): the classes are named in its application, and
	// the value of the type picked is chosen in the same press. Asked here, the window had no class named and came up
	// empty, unseen: the «...» of an empty composite cell did nothing (2026-11-17). Only a cell has one to settle: the
	// holder of a server's question carries a value.
	if (current.GetType() == ibValueTypes::TYPE_EMPTY) {

		if (factory == nullptr || type.GetClsidCount() == 0)
			return false;   // no cell to settle, or one that admits nothing
		const ibClassId only = type.GetFirstClsid();
		if (type.GetClsidCount() == 1 && !clsid_is_any(only)) {
			current = ibValueTypeDescription::AdjustValue(ibTypeDescription(only));
			ownerValue->SetControlValue(current);   // the cell now stands on its settled type
		}
	}

	// A PRIMITIVE IS CHOSEN HERE — its calculator, its calendar, a flag's or an enumeration's list: what the value is
	// picked among (ibValue::FindValue), itself marked.
	if (current.GetType() != ibValueTypes::TYPE_EMPTY && ownerValue->HasQuickChoice()) {
		if (ibTypeControlFactory::SimpleChoice(ownerValue, current.GetClassType(), parent))
			return true;
		ibChooseValueRequest offered;
		if (current.FindValue(wxEmptyString, offered.m_values)) {
			for (const ibValue& value : offered.m_values) {
				if (value == current)
					offered.m_selected = static_cast<int>(offered.m_captions.size());
				offered.m_captions.Add(value.GetString());
			}
			if (ibTypeControlFactory::QuickChoice(ownerValue, offered, parent))
				return true;
		}
	}

	// …A VALUE OF THE SERVER'S TYPE THERE — its quick choice or its choice form, opened for the window asking (a dialog over
	// it); the value chosen comes back to this cell's ChoiceProcessing.
	ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	return frame != nullptr && frame->ChooseValue(ownerValue, type, current);
}

namespace {

// A WINDOW A VALUE IS CHOSEN IN, dropped under the field — the calculator, the calendar, the quick choice's list. Whoever
// waits for the choice (a server's question) is told ONCE that it went: wx tells a popup again each time it loses the
// activation, and by then the one waiting has gone on — the question answered, its holder gone with it (a crash, 2026-11-02).
class wxPopupChoiceWindow : public ibPopupWindow<wxPopupTransientWindow> {
public:

	wxPopupChoiceWindow(ibControlFrame* ownerValue, wxWindow* parent, int style) :
		ibPopupWindow<wxPopupTransientWindow>(parent, style), m_ownerValue(ownerValue) {}

protected:

	virtual void OnDismiss() override {
		if (ibControlFrame* const owner = std::exchange(m_ownerValue, nullptr))
			owner->ChoiceDismissed();
	}

	ibControlFrame* m_ownerValue = nullptr;
};

} // namespace

bool ibTypeControlFactory::SimpleChoice(ibControlFrame* ownerValue, const ibClassId& clsid, wxWindow* parent) {

	ibValueTypes valType = ibValue::GetVTById(clsid);

	if (valType == ibValueTypes::TYPE_NUMBER) {
		// A NUMBER IS WORKED OUT MORE OFTEN THAN IT IS LOOKED UP, so its "..." opens a pocket calculator the way
		// a date's opens a calendar: the field's value on the display, a figure keyed in or calculated, and OK
		// puts the result into the field. It counts in ibNumber, the exact decimal the field holds, so 0.1 + 0.2
		// is 0.3; left to right like any pocket calculator ("12 + 3 *" finishes 12 + 3 first).
		class wxPopupCalculatorWindow : public wxPopupChoiceWindow {
			enum ibCalcOp { ibCalcOp_None, ibCalcOp_Add, ibCalcOp_Subtract, ibCalcOp_Multiply, ibCalcOp_Divide };
			// What the display stands for: the last result, the figure being typed, or a division by zero.
			enum ibCalcState { ibCalcState_Result, ibCalcState_Typing, ibCalcState_Error };

			ibStaticText* m_operation = nullptr;
			ibStaticText* m_display = nullptr;

			wxString m_entry;            // the figure being typed, exactly as typed ("0.", "12.50")
			ibNumber m_accumulator;      // the left side of the open operation, or the last result
			ibCalcOp m_pending = ibCalcOp_None;
			ibCalcState m_state = ibCalcState_Result;
		public:

			wxPopupCalculatorWindow(ibControlFrame* ownerValue, wxWindow* parent, int style = wxBORDER_NONE | wxPU_CONTAINS_CONTROLS | wxWANTS_CHARS) :
				wxPopupChoiceWindow(ownerValue, parent, style) {

				// the panel's ground in the look in force, as every choice window's here - the system's frame
				// was another grey beside the palette's, and on the other ports not the look's at all
				SetBackgroundColour(wxTHEME_COLOUR(FRAME));

				wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);
				const int gap = FromDIP(3);

				// The open operation, small, above the figure it is waiting for.
				m_operation = new ibStaticText(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
					wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
				m_operation->SetForegroundColour(wxTHEME_COLOUR(CONTROL_TEXT_DISABLED));
				mainSizer->Add(m_operation, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT | wxTOP, gap * 2));

				m_display = new ibStaticText(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
					wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
				wxFont big = m_display->GetFont();
				big.SetPointSize(big.GetPointSize() + 6);
				m_display->SetFont(big);
				mainSizer->Add(m_display, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT | wxBOTTOM, gap * 2));

				const wxSize keySize(FromDIP(48), FromDIP(34));
				wxFlexGridSizer* keySizer = new wxFlexGridSizer(4, gap, gap);
				const auto key = [&](const wxString& label, std::function<void()> action) {
					ibButton* button = new ibButton(this, wxID_ANY, label, wxDefaultPosition, keySize);
					button->Bind(wxEVT_BUTTON, [this, action](wxCommandEvent&) { action(); ShowState(); });
					keySizer->Add(button, wxSizerFlags().Expand());
				};
				key(wxT("C"), [this] { Reset(ibNumber(0)); });
				key(wxT("\u232B"), [this] { Backspace(); });   // ⌫
				key(wxT("\u00B1"), [this] { Negate(); });      // ±
				key(OperatorSign(ibCalcOp_Divide), [this] { Operator(ibCalcOp_Divide); });
				for (int row = 2; row >= 0; --row) {
					for (int col = 0; col < 3; ++col) {
						const int digit = row * 3 + col + 1;
						key(wxString::Format(wxT("%d"), digit), [this, digit] { Digit(digit); });
					}
					const ibCalcOp op = row == 2 ? ibCalcOp_Multiply : row == 1 ? ibCalcOp_Subtract : ibCalcOp_Add;
					key(OperatorSign(op), [this, op] { Operator(op); });
				}
				key(wxT("0"), [this] { Digit(0); });
				key(wxString(static_cast<wxChar>(ibDecimalSeparator())), [this] { Point(); });
				key(wxT("="), [this] { Equals(); });

				ibButton* OKButton = new ibButton(this, wxID_OK, wxEmptyString, wxDefaultPosition, keySize);
				OKButton->Bind(wxEVT_COMMAND_BUTTON_CLICKED, &wxPopupCalculatorWindow::OnOKButtonClicked, this);
				keySizer->Add(OKButton, wxSizerFlags().Expand());

				mainSizer->Add(keySizer, wxSizerFlags().Expand().Border(wxALL, gap * 2));
				wxPopupTransientWindow::SetSizerAndFit(mainSizer);

				// Keys typed on the keyboard work as well as the ones clicked - a sum is keyed in far more
				// often than it is clicked in.
				Bind(wxEVT_CHAR_HOOK, &wxPopupCalculatorWindow::OnCharHook, this);
				for (wxWindow* child : GetChildren())
					child->Bind(wxEVT_CHAR_HOOK, &wxPopupCalculatorWindow::OnCharHook, this);
			}

			virtual void Popup(wxWindow* focus = nullptr) override {
				ibValue vSelected; m_ownerValue->GetControlValue(vSelected);
				wxPoint pos = m_parent->GetScreenPosition();
				pos.x += (m_parent->GetSize().x - GetSize().x + 2);
				pos.y += (m_parent->GetSize().y);
				wxPopupTransientWindow::SetPosition(pos);
				Reset(vSelected.GetType() == ibValueTypes::TYPE_NUMBER ? vSelected.GetNumber() : ibNumber(0));
				ShowState();
				wxPopupTransientWindow::Popup(focus);
				SetFocus();
			}

		private:

			// Start from a value - the one in the field. The next digit replaces it, as on any calculator
			// that shows a result, while an operator carries on from it.
			void Reset(const ibNumber& initial) {
				m_entry.clear();
				m_accumulator = initial;
				m_pending = ibCalcOp_None;
				m_state = ibCalcState_Result;
			}

			void BeginEntry() {
				m_entry.clear();
				m_state = ibCalcState_Typing;
			}

			void Digit(int digit) {
				if (m_state == ibCalcState_Error)
					Reset(ibNumber(0));
				if (m_state != ibCalcState_Typing)
					BeginEntry();
				// A leading zero is not kept ("007" is 7), and typing has a length: the field it ends up in
				// is a number of a declared size, not an unbounded string of digits.
				if (m_entry == wxT("0"))
					m_entry.clear();
				else if (m_entry == wxT("-0"))
					m_entry = wxT("-");
				int digits = 0;
				for (const wxUniChar c : m_entry)
					if (c >= wxT('0') && c <= wxT('9'))
						++digits;
				if (digits < 20)
					m_entry << digit;
			}

			void Point() {
				if (m_state == ibCalcState_Error)
					Reset(ibNumber(0));
				if (m_state != ibCalcState_Typing)
					BeginEntry();
				if (m_entry.Find(wxT('.')) != wxNOT_FOUND)
					return;
				if (m_entry.empty() || m_entry == wxT("-"))
					m_entry += wxT("0");
				m_entry += wxT('.');
			}

			void Backspace() {
				if (m_state == ibCalcState_Error)
					Reset(ibNumber(0));
				if (m_state != ibCalcState_Typing)
					return;   // a result is not typed text; there is nothing to take a character off
				if (!m_entry.empty())
					m_entry.RemoveLast();
				if (m_entry == wxT("-"))
					m_entry.clear();
			}

			void Negate() {
				if (m_state == ibCalcState_Typing) {
					if (m_entry.StartsWith(wxT("-")))
						m_entry.Remove(0, 1);
					else
						m_entry.Prepend(wxT("-"));
				}
				else if (m_state == ibCalcState_Result) {
					m_accumulator = -m_accumulator;
				}
			}

			// Two operators in a row ("12 + *") replace one another, they do not combine.
			void Operator(ibCalcOp op) {
				if (m_state == ibCalcState_Typing)
					TakeEntry();
				if (m_state != ibCalcState_Error)
					m_pending = op;
			}

			void Equals() {
				if (m_state == ibCalcState_Typing)
					TakeEntry();
				m_pending = ibCalcOp_None;
			}

			// The typed figure is taken: the right side of the open operation, or the value itself.
			void TakeEntry() {
				wxString text = m_entry;
				if (text.EndsWith(wxT(".")))
					text.RemoveLast();   // "12." is 12
				ibNumber right(0);
				if (!text.empty() && text != wxT("-"))
					right.FromString(text);

				m_entry.clear();
				m_state = ibCalcState_Result;

				switch (m_pending) {
				case ibCalcOp_None: m_accumulator = right; return;
				case ibCalcOp_Add: m_accumulator += right; break;
				case ibCalcOp_Subtract: m_accumulator -= right; break;
				case ibCalcOp_Multiply: m_accumulator *= right; break;
				case ibCalcOp_Divide:
					if (right.IsZero()) {
						m_state = ibCalcState_Error;
						return;
					}
					m_accumulator /= right;
					break;
				}
				// A quotient has no end in general (1 / 3): it is cut at ten places, and what was cut is
				// still exact in every place a person can read.
				m_accumulator = m_accumulator.Round(10);
			}

			static wxString OperatorSign(ibCalcOp op) {
				switch (op) {
				case ibCalcOp_Add: return wxT("+");
				case ibCalcOp_Subtract: return wxT("\u2212");   // −
				case ibCalcOp_Multiply: return wxT("\u00D7");   // ×
				case ibCalcOp_Divide: return wxT("\u00F7");     // ÷
				default: return wxT(" ");
				}
			}

			void ShowState() {
				wxString text;
				if (m_state == ibCalcState_Error) {
					text = _("Error");
				}
				else if (m_state == ibCalcState_Typing) {
					text = m_entry.empty() ? wxString(wxT("0")) : m_entry;
				}
				else {
					// The shortest exact spelling: no trailing zeros after the point, no bare point.
					text = m_accumulator.ToString();
					if (text.Find(wxT('.')) != wxNOT_FOUND) {
						while (text.EndsWith(wxT("0")))
							text.RemoveLast();
						if (text.EndsWith(wxT(".")))
							text.RemoveLast();
					}
					if (text.empty() || text == wxT("-0"))
						text = wxT("0");
				}
				// Counted with a point, shown with the separator of the base's language, as the field is.
				if (m_state != ibCalcState_Error)
					text.Replace(wxT("."), wxString(static_cast<wxChar>(ibDecimalSeparator())));
				m_display->SetLabel(text);
				m_operation->SetLabel(OperatorSign(m_pending));
			}

			void OnOKButtonClicked(wxCommandEvent&) {
				Equals();
				if (m_state == ibCalcState_Error) {
					ShowState();   // 12 / 0 is not a value to put into the field
					return;
				}
				ibValue cNumber(m_accumulator);
				if (m_ownerValue != nullptr)
					m_ownerValue->ChoiceProcessing(cNumber);
				Dismiss();
			}

			void OnCharHook(wxKeyEvent& event) {
				const int code = event.GetKeyCode();
				const wxUniChar ch = event.GetUnicodeKey();

				if (code == WXK_ESCAPE) {
					Dismiss();
					return;
				}
				// Enter finishes an open operation first, and only then takes the result.
				if (code == WXK_RETURN || code == WXK_NUMPAD_ENTER) {
					if (m_pending != ibCalcOp_None) {
						Equals();
						ShowState();
					}
					else {
						wxCommandEvent clicked(wxEVT_COMMAND_BUTTON_CLICKED, wxID_OK);
						OnOKButtonClicked(clicked);
					}
					return;
				}

				if (code == WXK_BACK) Backspace();
				else if (code == WXK_DELETE) Reset(ibNumber(0));
				else if (ch >= wxT('0') && ch <= wxT('9')) Digit(static_cast<int>(ch.GetValue() - wxT('0')));
				else if (ch == wxT('.') || ch == wxT(',')) Point();
				else if (ch == wxT('+')) Operator(ibCalcOp_Add);
				else if (ch == wxT('-')) Operator(ibCalcOp_Subtract);
				else if (ch == wxT('*')) Operator(ibCalcOp_Multiply);
				else if (ch == wxT('/')) Operator(ibCalcOp_Divide);
				else if (ch == wxT('=')) Equals();
				else { event.Skip(); return; }
				ShowState();
			}
		};

		if (ownerValue != nullptr) {
			wxPopupCalculatorWindow* popup =
				new wxPopupCalculatorWindow(ownerValue, parent);
			popup->Popup();
		}
		return true;
	}
	else if (valType == ibValueTypes::TYPE_DATE) {
		class wxPopupDateTimeWindow : public wxPopupChoiceWindow {
			ibCalendarCtrl* m_calendar = nullptr;
			ibTimePickerCtrl* m_timePicker = nullptr;
		public:

			wxPopupDateTimeWindow(ibControlFrame* ownerValue, wxWindow* parent, int style = wxBORDER_NONE | wxPU_CONTAINS_CONTROLS | wxWANTS_CHARS) :
				wxPopupChoiceWindow(ownerValue, parent, style) {

				SetBackgroundColour(wxTHEME_COLOUR(FRAME));

				wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);
				wxBoxSizer* subSizer = new wxBoxSizer(wxHORIZONTAL);

				m_calendar = new ibCalendarCtrl(this, wxID_ANY, wxDefaultDateTime,
					wxDefaultPosition, wxDefaultSize, wxNO_BORDER);
				mainSizer->Add(m_calendar, wxSizerFlags().Expand().Border(wxALL, FromDIP(2)));

				m_timePicker = new ibTimePickerCtrl(this, wxID_ANY);
				subSizer->Add(m_timePicker, wxSizerFlags(3).Expand().Border(wxALL, FromDIP(2)));

				ibButton* OKButton = new ibButton(this, wxID_OK);
				OKButton->Bind(wxEVT_COMMAND_BUTTON_CLICKED, &wxPopupDateTimeWindow::OnOKButtonClicked, this);
				subSizer->Add(OKButton, wxSizerFlags(3).Expand().Border(wxALL, FromDIP(2)));

				mainSizer->Add(subSizer, wxSizerFlags().Expand());
				wxPopupTransientWindow::SetSizerAndFit(mainSizer);
			}

			// overridden base class virtuals
			virtual bool SetBackgroundColour(const wxColour& colour) {
				if (m_calendar)
					m_calendar->SetBackgroundColour(colour);
				if (m_timePicker)
					m_timePicker->SetBackgroundColour(colour);
				return wxPopupTransientWindow::SetBackgroundColour(colour);
			}

			virtual bool SetForegroundColour(const wxColour& colour) {
				if (m_calendar)
					m_calendar->SetForegroundColour(colour);
				if (m_timePicker)
					m_timePicker->SetForegroundColour(colour);
				return wxPopupTransientWindow::SetForegroundColour(colour);
			}

			virtual bool SetFont(const wxFont& font) {
				if (m_calendar)
					m_calendar->SetFont(font);
				if (m_timePicker)
					m_timePicker->SetFont(font);
				return wxPopupTransientWindow::SetFont(font);
			}

			virtual void Popup(wxWindow* focus = nullptr) override {
				ibValue vSelected; m_ownerValue->GetControlValue(vSelected);
				wxPoint pos = m_parent->GetScreenPosition();
				pos.x += (m_parent->GetSize().x - GetSize().x + 2);
				pos.y += (m_parent->GetSize().y);
				wxPopupTransientWindow::SetPosition(pos);
				const wxDateTime dateTime = typeConv::DateTimeToWxDateTime(vSelected.GetDate());   // the empty date: invalid, the picker keeps its own
				if (dateTime.IsValid() &&
					dateTime.GetYear() > 1600 &&
					dateTime.GetYear() <= 9999) {
					SetDateTime(dateTime);
				}
				wxPopupTransientWindow::Popup(focus);
				m_calendar->SetFocus();
			}

		private:

			wxDateTime GetDateTime() const {
				wxDateTime dateOnly, timeOnly;
				dateOnly = m_calendar->GetDate();
				wxCHECK(dateOnly.IsValid(), wxInvalidDateTime);
				timeOnly = m_timePicker->GetValue();
				wxCHECK(timeOnly.IsValid(), wxInvalidDateTime);
				return wxDateTime(dateOnly.GetDay(), dateOnly.GetMonth(), dateOnly.GetYear(),
					timeOnly.GetHour(), timeOnly.GetMinute(), timeOnly.GetSecond());
			}

			void SetDateTime(const wxDateTime& dateTime) {
				m_calendar->SetDate(dateTime);
				m_timePicker->SetValue(dateTime);
			}

			void OnOKButtonClicked(wxCommandEvent&) {
				ibValue cDateTime = typeConv::WxDateTimeToDateTime(GetDateTime());
				if (m_ownerValue != nullptr)
					m_ownerValue->ChoiceProcessing(cDateTime);
				Dismiss();
			}
		};

		if (ownerValue != nullptr) {
			wxPopupDateTimeWindow* popup =
				new wxPopupDateTimeWindow(ownerValue, parent);
			popup->Popup();
		}
		return true;
	}
	else if (valType == ibValueTypes::TYPE_STRING) {
		return true;
	}

	return false;
}

bool ibTypeControlFactory::QuickChoice(ibControlFrame* ownerValue, const ibChooseValueRequest& request, wxWindow* parent)
{
	if (ownerValue == nullptr || request.m_values.empty() || request.m_values.size() != request.m_captions.size())
		return false;

	class wxPopupQuickSelectWindow : public wxPopupChoiceWindow {

		class wxQuickListBox : public ibListBox {

		public:

			wxQuickListBox(
				wxWindow* parent,
				wxWindowID  	    id,
				const wxPoint& pos = wxDefaultPosition,
				const wxSize& size = wxDefaultSize,
				long  	            style = wxLB_SINGLE,
				const wxValidator& validator = wxDefaultValidator,
				const wxString& name = wxListBoxNameStr) :
				ibListBox(parent, id, pos, size, 0, nullptr, style, validator, name)
			{
			}
		};

		std::map<int, ibValue> m_values;

		wxQuickListBox* m_selListBox = nullptr;

	public:
		wxPopupQuickSelectWindow(ibControlFrame* ownerValue, wxWindow* parent, int style = wxBORDER_NONE | wxPU_CONTAINS_CONTROLS | wxWANTS_CHARS) :
			wxPopupChoiceWindow(ownerValue, parent, style) {

			SetBackgroundColour(wxTHEME_COLOUR(FRAME));
			wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);

			m_selListBox = new wxQuickListBox(this, wxID_ANY, wxDefaultPosition, wxDefaultSize);

			m_selListBox->SetBackgroundColour(parent->GetBackgroundColour());
			m_selListBox->SetForegroundColour(parent->GetForegroundColour());
			m_selListBox->SetFont(parent->GetFont());

			m_selListBox->Connect(wxEVT_KEY_DOWN, wxKeyEventHandler(wxPopupQuickSelectWindow::OnKeyDown), nullptr, this);
			m_selListBox->Connect(wxEVT_LEFT_DOWN, wxMouseEventHandler(wxPopupQuickSelectWindow::OnMouseDown), nullptr, this);

			mainSizer->Add(m_selListBox, wxSizerFlags(1).Expand());
			wxPopupTransientWindow::SetSizerAndFit(mainSizer);
		}

		virtual void Dismiss() wxOVERRIDE {
			wxPopupTransientWindow::Dismiss();
		}

		// overridden base class virtuals
		virtual bool SetBackgroundColour(const wxColour& colour) {
			if (m_selListBox)
				m_selListBox->SetBackgroundColour(colour);
			return wxPopupTransientWindow::SetBackgroundColour(colour);
		}

		virtual bool SetForegroundColour(const wxColour& colour) {
			if (m_selListBox)
				m_selListBox->SetForegroundColour(colour);
			return wxPopupTransientWindow::SetForegroundColour(colour);
		}

		virtual bool SetFont(const wxFont& font) {
			if (m_selListBox)
				m_selListBox->SetFont(font);
			return wxPopupTransientWindow::SetFont(font);
		}

		virtual void Popup(wxWindow* focus = nullptr) override {
			const ibControl* const control = dynamic_cast<const ibControl*>(m_parent);
			const wxSize controlSize(m_parent->GetSize().x - (control != nullptr ? control->GetTitleWidth() : 0),
				m_parent->GetSize().y);
			// Ten rows at most, each as high as the list draws it (GetLineHeight, as the combo's popup measures them): a
			// character's height is less, and the last row was cut. And as wide as its longest word, wherever it is dropped from:
			// a cell's width cut the comparisons of a filter short (2026-12-28).
			const int rows = wxMax(1, wxMin((int)m_selListBox->GetCount(), 10));
			m_selListBox->InvalidateBestSize();   // …of the words it has now: it was fitted with none
			const int scroll = rows < (int)m_selListBox->GetCount() ? wxSystemSettings::GetMetric(wxSYS_VSCROLL_X, m_parent) : 0;
			wxPopupTransientWindow::SetSize(wxSize(wxMax(controlSize.x, m_selListBox->GetBestSize().x + scroll),
				m_selListBox->GetLineHeight() * rows + 4));

			// Under the field, from its left edge - past the title a control draws before it.
			wxPoint pos = m_parent->GetScreenPosition();
			pos.x += (m_parent->GetSize().x - controlSize.x);
			pos.y += (m_parent->GetSize().y - 1);
			wxPopupTransientWindow::Layout();
			wxPopupTransientWindow::SetPosition(pos);
			wxPopupTransientWindow::Popup(focus);
			m_selListBox->SetFocus();
		}

		void AppendItem(const wxString& caption, const ibValue& item, bool select = false) {
			int sel = m_selListBox->Append(caption);
			if (select)
				m_selListBox->Select(sel);
			m_values.insert_or_assign(sel, item);
		}

	protected:

		void OnKeyDown(wxKeyEvent& event) {
#if wxUSE_UNICODE
			const wxChar charcode = event.GetUnicodeKey();
#else
			const wxChar charcode = (wxChar)event.GetKeyCode();
#endif
			if (charcode == WXK_RETURN) {
				// Nothing marked, nothing chosen: not the empty value a missing row of the map would make.
				const int selection = m_selListBox->GetSelection();
				if (selection != wxNOT_FOUND && m_ownerValue != nullptr)
					m_ownerValue->ChoiceProcessing(m_values[selection]);
				Dismiss();
			}
			else if (charcode == WXK_ESCAPE) {
				Dismiss();
				return;
			}
			event.Skip();
		}

		void OnMouseDown(wxMouseEvent& event) {
			int selection = m_selListBox->HitTest(event.GetPosition());
			if (selection != wxNOT_FOUND) {
				if (m_ownerValue != nullptr)
					m_ownerValue->ChoiceProcessing(m_values[selection]);
				Dismiss();
				return;   // chosen: the click is taken — the list's own would capture the mouse in a window gone
			}
			event.Skip();
		}
	};

	wxPopupQuickSelectWindow* popup = new wxPopupQuickSelectWindow(ownerValue, parent);
	for (size_t idx = 0; idx < request.m_values.size(); ++idx)
		popup->AppendItem(request.m_captions[idx], request.m_values[idx], static_cast<int>(idx) == request.m_selected);
	popup->Popup();
	return true;
}

//****************************************************************************
//*                      What a text being typed may be                      *
//****************************************************************************

// The list under the text — in a window that takes no focus and is not transient: it stands while the text is typed on.
class ibTextCompleter::ibChoiceList : public ibPopupWindow<wxPopupWindow> {

	class ibList : public ibListBox {
	public:
		explicit ibList(wxWindow* parent) : ibListBox(parent, wxID_ANY) {}
		virtual bool AcceptsFocus() const override { return false; }
	};

public:

	ibChoiceList(ibTextCtrl* text, std::function<void(int)> pick)
		: ibPopupWindow<wxPopupWindow>(text, wxBORDER_NONE | wxPU_CONTAINS_CONTROLS), m_text(text), m_pick(std::move(pick)) {
		m_list = new ibList(this);
		m_list->SetFont(text->GetFont());
		m_list->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event) {
			const int place = m_list->HitTest(event.GetPosition());
			if (place != wxNOT_FOUND)
				m_pick(place);
		});
	}
	virtual bool AcceptsFocus() const override { return false; }

	void ShowChoices(const wxArrayString& captions) {
		m_list->Set(captions);
		// Eight rows at most, as wide as the field — wider where a caption needs it.
		int width = m_text->GetSize().x - m_text->GetTitleWidth();
		for (const wxString& caption : captions)
			width = wxMax(width, m_list->GetTextExtent(caption).x + FromDIP(24));
		const int height = m_list->GetLineHeight() * wxMin(static_cast<int>(captions.size()), 8) + 2 * FromDIP(2);
		wxRect field = m_text->GetScreenRect();
		field.SetLeft(field.x + m_text->GetTitleWidth());
		PositionBelow(field, wxSize(width, height));
		m_list->SetSize(0, 0, width, height);
		if (!IsShown())
			Show();
	}

	// A key while it is shown; false — the text's.
	bool OnKey(int key) {
		const int last = static_cast<int>(m_list->GetCount()) - 1;
		const int at = m_list->GetSelection();
		switch (key) {
		case WXK_DOWN: m_list->SetSelection(wxMin(at + 1, last)); return true;
		case WXK_UP:   m_list->SetSelection(wxMax(at - 1, 0)); return true;
		case WXK_ESCAPE: Dismiss(); return true;
		case WXK_RETURN:
		case WXK_NUMPAD_ENTER:
			if (at == wxNOT_FOUND) {
				Dismiss();
				return false;   // none marked: Enter commits the text
			}
			m_pick(at);
			return true;
		default: return false;
		}
	}

private:

	ibTextCtrl* m_text;
	std::function<void(int)> m_pick;
	ibList* m_list = nullptr;
};

ibTextCompleter::ibTextCompleter(ibTextCtrl* text, std::function<void(const wxString&)> ask, std::function<void(int)> pick)
	: m_text(text), m_ask(std::move(ask)), m_pick(std::move(pick)), m_timer(this), m_wait(300)
{
	Bind(wxEVT_TIMER, &ibTextCompleter::OnTimer, this);
	text->Bind(wxEVT_TEXT, &ibTextCompleter::OnText, this);
	text->Bind(wxEVT_CHAR_HOOK, &ibTextCompleter::OnCharHook, this);
	text->Bind(wxEVT_KILL_FOCUS, &ibTextCompleter::OnKillFocus, this);
}

ibTextCompleter::~ibTextCompleter()
{
	HideChoices();
}

void ibTextCompleter::Update(const ibProtocolNode& state)
{
	const ibProtocolNode complete = state.FindChild(ibProtocol::ibForm::ibState::AutoComplete);
	if (m_asked.empty() || !m_text || complete.GetString(ibProtocol::ibForm::ibState::Text) != m_asked)
		return;
	m_asked.clear();
	m_wait = static_cast<int>(complete.GetInt(ibProtocol::ibForm::ibState::Wait, m_wait));

	wxArrayString captions;
	for (const ibProtocolNode& item : complete.Children())
		captions.Add(item.GetString(ibProtocol::ibForm::ibState::Caption));
	if (captions.IsEmpty())
		return;
	if (!m_list) {
		// Handed over once the press is done with: what is made of it may take the text away, and this with it.
		m_list = new ibChoiceList(m_text, [this](int place) {
			HideChoices();
			m_text->CallAfter([pick = m_pick, place]() { pick(place); });
		});
	}
	m_list->ShowChoices(captions);
}

void ibTextCompleter::OnText(wxCommandEvent& event)
{
	HideChoices();   // another text: what was offered was of the one before
	m_timer.StartOnce(m_wait);
	event.Skip();
}

void ibTextCompleter::OnTimer(wxTimerEvent& /*event*/)
{
	if (!m_text || !m_text->HasFocus())
		return;
	m_asked = m_text->GetValue();
	if (!m_asked.empty())
		m_ask(m_asked);
}

void ibTextCompleter::OnCharHook(wxKeyEvent& event)
{
	if (!m_list || !m_list->IsShown() || event.HasAnyModifiers() || !m_list->OnKey(event.GetKeyCode()))
		event.Skip();
}

void ibTextCompleter::OnKillFocus(wxFocusEvent& event)
{
	HideChoices();
	event.Skip();
}

void ibTextCompleter::HideChoices()
{
	m_timer.Stop();
	m_asked.clear();
	if (m_list && m_list->IsShown())
		m_list->Dismiss();
}

ibValue ibTypeControlFactory::CreateValue() const
{
	// Value creation is the FACTORY's job — it knows its bound Type (GetTypeDesc).
	return ibBackendTypeSourceFactory::CreateValue();
}
