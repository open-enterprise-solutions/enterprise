#include "clientOutline.h"

#include <map>
#include <set>
#include <vector>

#include "protocol/protocol.h"

namespace {

constexpr int s_maxRows = 30;        // a table's: what a window shows at once
constexpr int s_maxSheetRows = 60;   // a sheet's
constexpr size_t s_maxText = 200;    // one value's

// ⚠ A FIELD IS READ BY WHAT IT HOLDS: the same word is a text in one part of the frame and a number in another (an
// entry's Id is a command's number, a question's its own text), and a typed read of the other kind throws.
ibString TextOf(const ibDataNode& node, const char* name)
{
	const auto value = node.FindField(name);
	if (!value)
		return ibEmptyString;
	switch (value->Kind()) {
	case ibDataKind::String: return value->AsString();
	case ibDataKind::Number: return ibString::Format(ibT("%lld"), static_cast<long long>(value->AsInt()));
	default:                 return ibEmptyString;
	}
}

std::int64_t NumberOf(const ibDataNode& node, const char* name)
{
	const auto value = node.FindField(name);
	return value && value->Kind() == ibDataKind::Number ? value->AsInt() : 0;
}

bool FlagOf(const ibDataNode& node, const char* name, bool otherwise = false)
{
	const auto value = node.FindField(name);
	return value && value->Kind() == ibDataKind::Bool ? value->AsBool() : otherwise;
}

ibDataNode ChildOf(const ibDataNode& node, const char* name)
{
	const auto child = node.FindChild(name);
	return child ? *child : ibDataNode();
}

ibDataNode StateOf(const ibDataNode& node)
{
	return ChildOf(node, ibProtocol::ibForm::ibState::State);
}

// On one line, and no longer than is read.
ibString LineOf(ibString text)
{
	text.Replace(ibT("\r"), ibEmptyString);
	text.Replace(ibT("\n"), ibT(" / "));
	return text.length() > s_maxText ? text.Left(s_maxText) + ibT("...") : text;
}

// What a field's State or a table's cell shows — a truth as its tick.
ibString ShownOf(const ibDataNode& node)
{
	const ibString text = LineOf(TextOf(node, ibProtocol::ibForm::ibState::Text));
	if (!node.Has(ibProtocol::ibForm::ibState::Checked))
		return text;
	const ibString tick = FlagOf(node, ibProtocol::ibForm::ibState::Checked) ? ibT("[x]") : ibT("[ ]");
	return text.IsEmpty() ? tick : tick + ibT(" ") + text;
}

void Append(ibString& list, const ibString& item, const ibChar* between)
{
	if (!list.IsEmpty())
		list << between;
	list << item;
}

// A bar's entries, a button's members, what a question offers: `id caption`, a group's own in parentheses.
ibString EntriesOf(const ibDataNode& bar)
{
	ibString entries;
	for (const ibDataNode& entry : bar.Children()) {
		if (entry.Has(ibProtocol::ibForm::ibCommandBar::Separator))
			continue;
		ibString caption = TextOf(entry, ibProtocol::ibForm::ibCommandBar::Caption);
		if (caption.IsEmpty())
			caption = TextOf(entry, ibProtocol::ibForm::ibCommandBar::Tooltip);   // drawn as its picture alone
		ibString line = TextOf(entry, ibProtocol::ibForm::ibCommandBar::Id) + ibT(" ") + caption;
		if (!FlagOf(entry, ibProtocol::ibForm::ibCommandBar::Enabled, true))
			line << ibT(" [off]");
		if (const ibString under = EntriesOf(entry); !under.IsEmpty())
			line << ibT(" (") << under << ibT(")");
		Append(entries, line, ibT(", "));
	}
	return entries;
}

// What a view is walked through beside a node's children: a start page's columns, and the form in a cell of one.
constexpr const char* s_parts[] = { ibProtocol::ibView::ibHomePage::Columns, ibProtocol::ibView::ibHomePage::View };

// What each kind takes, in the order a person meets it. A type with no line here is not acted on: a decoration, a layout.
struct ibControlEvents {
	const char* m_type;    // ibProtocol::ibForm::ibType
	const ibChar* m_events;
};
const ibControlEvents s_controlEvents[] = {
	{ ibProtocol::ibForm::ibType::Field,
		ibT("Change {Text} - type a value; Toggle {Checked} - a tick; Change {Member} - one of its choices, by its place; "
			"Select - its \"...\", a form or a question opens; Clear; Open - the object it holds") },
	{ ibProtocol::ibForm::ibType::Button, ibT("Press; with members: Command {Id}") },
	{ ibProtocol::ibForm::ibType::Table,
		ibT("Row {Row} - stand on a row; Open {Row} - double-click it; Change {Row, Column, Text} - type into a cell, Column "
			"by its id; Sort {Column}; Command {Id} - an entry of its commands; Action {Id} - one of its context menu (whole: "
			"State.ContextMenu)") },
	{ ibProtocol::ibForm::ibType::Pages, ibT("Page {Page} - turn to a page, by its id") },
	{ ibProtocol::ibForm::ibType::Spreadsheet, ibT("Cell {Row, Col} - click a cell, both from 1") },
	{ ibProtocol::ibForm::ibType::ClientForm, ibT("Command {Id} - an entry of its commands; Search {Text} - its search field") },
};

// THE FRAME READ — a packet's node says its type as a number, and the packet names it.
class ibOutlineWriter {
public:
	explicit ibOutlineWriter(const ibDataNode& frame, const ibClientFrameFetcher& fetcher = ibClientFrameFetcher())
		: m_types(ChildOf(frame, ibProtocol::ibRpc::Types)), m_tab(NumberOf(frame, ibProtocol::ibFrame::ActiveTab)), m_fetcher(fetcher) {}

	const ibString& GetText() const { return m_text; }

	void WriteLine(int depth, const ibString& text)
	{
		m_text << ibString(ibT(' '), static_cast<size_t>(depth) * 2) << text << ibT("\n");
	}

	// What a tab shows: a form, the start page's forms, or a view of its own — a sheet, a text.
	void WriteView(const ibDataNode& view, int depth)
	{
		if (view.Has(ibProtocol::ibForm::ControlId)) {
			WriteControl(view, false, depth);
			return;
		}
		for (const ibDataNode& column : ChildOf(view, ibProtocol::ibView::ibHomePage::Columns).Children()) {
			WriteLine(depth, ibString::Format(ibT("column %lld"), static_cast<long long>(column.GetMetaId())));
			for (const ibDataNode& cell : column.Children()) {
				if (const auto shown = cell.FindChild(ibProtocol::ibView::ibHomePage::View))
					WriteView(*shown, depth + 1);
				else
					WriteLine(depth + 1, TextOf(cell, ibProtocol::ibView::ibHomePage::Title) + ibT(": ")
						+ TextOf(cell, ibProtocol::ibView::ibHomePage::Unavailable));
			}
		}
		if (view.FindChild(ibProtocol::ibView::ibHomePage::Columns))
			return;
		if (const ibString text = TextOf(view, ibProtocol::ibView::ibText::Text); !text.IsEmpty()) {
			WriteLine(depth, LineOf(text));
			return;
		}
		// …a sheet: the tab's own, no control's.
		ibDataNode params;
		params.SetValue(ibProtocol::ibFetch::Tab, static_cast<std::int32_t>(m_tab));
		if (const ibDataNode sheet = GetSheet(StateOf(view), params); sheet.Has(ibProtocol::ibForm::ibSpreadsheet::Sheet))
			WriteSheet(sheet, depth);
	}

	// The kinds of control a view shows — the hidden ones, and what is in them, left out.
	void CollectTypes(const ibDataNode& node, std::set<ibString>& types) const
	{
		if (node.Has(ibProtocol::ibForm::ControlId)) {
			if (!FlagOf(StateOf(node), ibProtocol::ibForm::ibState::Visible, true))
				return;
			types.insert(GetType(node));
		}
		for (const char* part : s_parts) {
			if (const auto child = node.FindChild(part))
				CollectTypes(*child, types);
		}
		for (const ibDataNode& child : node.Children())
			CollectTypes(child, types);
	}

private:

	ibString GetType(const ibDataNode& node) const
	{
		const auto named = m_types.FindField(ibString::Format(ibT("%llu"), static_cast<unsigned long long>(node.GetClsid())));
		return named && named->Kind() == ibDataKind::String ? named->AsString() : ibString();
	}

	bool IsType(const ibDataNode& node, const char* type) const { return GetType(node) == ibString::FromUTF8(type); }

	// A PART READ APART (ibClientFrameFetcher) — of a control of the form being written, or of the tab's own view (`params`).
	ibDataNode Fetch(ibDataNode params, const ibDataNode& request) const
	{
		ibDataNode fetched;
		params.Child(ibProtocol::ibFetch::Request) = request;
		return m_fetcher && m_fetcher(params, fetched) ? fetched : ibDataNode();
	}

	ibDataNode GetFetchParams(const ibDataNode& node) const
	{
		ibDataNode params;
		params.SetValue(ibProtocol::ibFetch::Control, NumberOf(node, ibProtocol::ibForm::ControlId));
		params.SetValue(ibProtocol::ibFetch::Form, m_form);
		return params;
	}

	// A table's rows: the frame's own; the ones handed out so far; or, none yet, the first ones — as a client reads them to
	// draw the table.
	ibDataNode GetRows(const ibDataNode& node, const ibDataNode& state) const
	{
		if (const auto rows = state.FindChild(ibProtocol::ibForm::ibTable::Rows))
			return *rows;
		using ibDirection = ibProtocol::ibForm::ibTable::ibDirection;
		const ibDataNode params = GetFetchParams(node);
		ibDataNode request;
		request.SetValue(ibProtocol::ibForm::ibTable::Direction, static_cast<std::int32_t>(ibDirection::Shown));
		if (const ibDataNode shown = Fetch(params, request); !shown.Children().empty())
			return shown;
		request.SetField(ibProtocol::ibForm::ibTable::Direction, ibDataValue::Int(static_cast<std::int32_t>(ibDirection::Reset)));
		request.SetValue(ibProtocol::ibForm::ibTable::Count, s_maxRows);
		return Fetch(params, request);
	}

	// …and a sheet, its first rows.
	ibDataNode GetSheet(const ibDataNode& state, const ibDataNode& params) const
	{
		if (state.Has(ibProtocol::ibForm::ibSpreadsheet::Sheet))
			return state;
		ibDataNode request;
		request.SetValue(ibProtocol::ibForm::ibTable::Count, s_maxSheetRows);
		return Fetch(params, request);
	}

	void WriteControl(const ibDataNode& node, bool activePage, int depth)
	{
		const ibDataNode state = StateOf(node);
		if (const ibString key = TextOf(node, ibProtocol::ibForm::Key); !key.IsEmpty())
			m_form = key;   // whose controls follow

		ibString line = GetType(node);
		line << ibT(" ") << TextOf(node, ibProtocol::ibForm::ControlId) << ibT(" ") << TextOf(node, ibProtocol::ibForm::Name);
		ibString caption = TextOf(state, ibProtocol::ibForm::ibState::Caption);
		if (caption.IsEmpty())
			caption = TextOf(state, ibProtocol::ibForm::ibState::Title);
		if (!caption.IsEmpty())
			line << ibT(" \"") << LineOf(caption) << ibT("\"");
		// A field's tick is said on and off; a button is said pressed, or not at all.
		const bool button = IsType(node, ibProtocol::ibForm::ibType::Button);
		if (button ? FlagOf(state, ibProtocol::ibForm::ibState::Checked)
				: state.Has(ibProtocol::ibForm::ibState::Text) || state.Has(ibProtocol::ibForm::ibState::Checked))
			line << ibT(" = ") << ShownOf(state);

		const bool visible = FlagOf(state, ibProtocol::ibForm::ibState::Visible, true);
		if (!visible)
			line << ibT(" [hidden]");
		if (!FlagOf(state, ibProtocol::ibForm::ibState::Enabled, true))
			line << ibT(" [off]");
		if (FlagOf(state, ibProtocol::ibForm::ibState::ReadOnly) || FlagOf(state, ibProtocol::ibForm::ibState::ViewOnly))
			line << ibT(" [read-only]");
		if (FlagOf(state, ibProtocol::ibForm::ibState::Modified))
			line << ibT(" [modified]");
		if (activePage)
			line << ibT(" [active]");
		if (const ibString key = TextOf(node, ibProtocol::ibForm::Key); !key.IsEmpty())
			line << ibT(" (form ") << key << ibT(")");
		WriteLine(depth, line);
		if (!visible)
			return;   // …nor is what is in it

		if (const ibString commands = EntriesOf(ChildOf(state, ibProtocol::ibForm::ibCommandBar::CommandBar)); !commands.IsEmpty())
			WriteLine(depth + 1, ibT("commands: ") + commands);
		if (const ibString members = EntriesOf(ChildOf(state, ibProtocol::ibForm::ibButton::Members)); !members.IsEmpty())
			WriteLine(depth + 1, ibT("members: ") + members);

		// A switch's — named back by their place, from 0 (event Change's Member).
		ibString choices;
		int place = 0;
		for (const ibDataNode& choice : ChildOf(state, ibProtocol::ibForm::ibState::Choices).Children())
			Append(choices, ibString::Format(ibT("%d %s%s"), place++, TextOf(choice, ibProtocol::ibForm::ibState::Caption),
				FlagOf(choice, ibProtocol::ibForm::ibState::Selected) ? ibT("*") : ibT("")), ibT(", "));
		if (!choices.IsEmpty())
			WriteLine(depth + 1, ibT("choices: ") + choices);

		if (IsType(node, ibProtocol::ibForm::ibType::Table)) {
			WriteTable(node, state, depth + 1);
			return;
		}
		if (IsType(node, ibProtocol::ibForm::ibType::Spreadsheet)) {
			WriteSheet(GetSheet(state, GetFetchParams(node)), depth + 1);
			WriteComposeState(state, depth + 1);
			return;
		}

		const std::int64_t page = NumberOf(state, ibProtocol::ibForm::ibNotebook::ActivePage);
		for (const ibDataNode& child : node.Children())
			WriteControl(child, page != 0 && NumberOf(child, ibProtocol::ibForm::ControlId) == page, depth + 1);
	}

	void CollectColumns(const ibDataNode& node, std::vector<ibDataNode>& columns) const
	{
		for (const ibDataNode& child : node.Children()) {
			if (IsType(child, ibProtocol::ibForm::ibType::ColumnLayout))
				CollectColumns(child, columns);
			else if (IsType(child, ibProtocol::ibForm::ibType::TableColumn)
				&& FlagOf(StateOf(child), ibProtocol::ibForm::ibState::Visible, true))
				columns.push_back(child);
		}
	}

	void WriteTable(const ibDataNode& node, const ibDataNode& state, int depth)
	{
		std::vector<ibDataNode> columns;
		CollectColumns(node, columns);
		ibString captions, footers;
		for (const ibDataNode& column : columns) {
			const ibDataNode shown = StateOf(column);
			const ibString caption = LineOf(TextOf(shown, ibProtocol::ibForm::ibState::Caption));
			Append(captions, TextOf(column, ibProtocol::ibForm::ControlId) + ibT(" ") + caption, ibT(" | "));
			if (const ibString footer = TextOf(shown, ibProtocol::ibForm::ibTable::FooterText); !footer.IsEmpty())
				Append(footers, caption + ibT(": ") + LineOf(footer), ibT(" | "));
		}
		WriteLine(depth, ibT("columns: ") + captions);

		const ibDataNode rows = GetRows(node, state);
		const std::int64_t current = NumberOf(state, ibProtocol::ibForm::ibTable::CurrentRow);
		int written = 0;
		for (const ibDataNode& row : rows.Children()) {
			if (++written > s_maxRows) {
				WriteLine(depth, ibString::Format(ibT("... %d rows here"), static_cast<int>(rows.Children().size())));
				break;
			}
			std::map<std::int64_t, ibString> cells;
			for (const ibDataNode& cell : row.Children())
				cells[cell.GetMetaId()] = ShownOf(cell);

			ibString line = ibString::Format(ibT("row %lld%s"), static_cast<long long>(row.GetMetaId()),
				row.GetMetaId() == current ? ibT("*") : ibT(""));
			if (const std::int64_t parent = NumberOf(row, ibProtocol::ibForm::ibTable::Parent); parent != 0)
				line << ibT(" in ") << static_cast<long long>(parent);
			if (FlagOf(row, ibProtocol::ibForm::ibTable::Container))
				line << ibT(" (folder)");
			if (const ibString group = TextOf(row, ibProtocol::ibForm::ibTable::Group); !group.IsEmpty())
				line << ibT(" ") << LineOf(group);
			for (const ibDataNode& column : columns)
				line << ibT(" | ") << cells[NumberOf(column, ibProtocol::ibForm::ControlId)];
			WriteLine(depth, line);
		}
		if (written == 0)
			WriteLine(depth, m_fetcher || state.Has(ibProtocol::ibForm::ibTable::Rows) ? ibT("no rows") : ibT("rows: not in this frame, fetch them"));
		if (!footers.IsEmpty())
			WriteLine(depth, ibT("footer: ") + footers);
	}

	// A sheet's text, by its rows — numbered from 1, as a cell is clicked (event Cell). The sheet is in the form a
	// template is stored in (ibProtocol::ibForm::ibSpreadsheet), its own words those.
	void WriteSheet(const ibDataNode& state, int depth)
	{
		std::map<std::int64_t, std::map<std::int64_t, ibString>> rows;
		if (const auto cells = ChildOf(state, ibProtocol::ibForm::ibSpreadsheet::Sheet).FindField("cells");
			cells && cells->Kind() == ibDataKind::Array) {
			for (const ibDataValue& entry : cells->AsArray()) {
				const auto cell = entry.AsChild();
				if (!cell)
					continue;
				if (const ibString text = TextOf(*cell, "value"); !text.IsEmpty())
					rows[NumberOf(*cell, "row") + 1][NumberOf(*cell, "col") + 1] = LineOf(text);
			}
		}
		int written = 0;
		for (const auto& [row, cells] : rows) {
			if (++written > s_maxSheetRows)
				break;
			ibString line = ibString::Format(ibT("R%lld"), static_cast<long long>(row));
			for (const auto& [col, text] : cells)
				line << ibT(" | C") << static_cast<long long>(col) << ibT(" ") << text;
			WriteLine(depth, line);
		}
		const std::int64_t count = NumberOf(state, ibProtocol::ibForm::ibSpreadsheet::Rows);
		WriteLine(depth, count == 0 ? ibString(ibT("an empty sheet")) : ibString::Format(ibT("a sheet of %lld rows"), static_cast<long long>(count)));
	}

	// What a sheet is to its report: read while one is being composed, it is the one before it.
	void WriteComposeState(const ibDataNode& state, int depth)
	{
		switch (static_cast<ibProtocol::ibForm::ibSpreadsheet::ibComposeState>(NumberOf(state, ibProtocol::ibForm::ibSpreadsheet::ComposeState))) {
		case ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composing:
			WriteLine(depth, ibT("its report is being composed, the sheet above is the one before it: ask for the frame again"));
			break;
		case ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Outdated:
			WriteLine(depth, ibT("composed before its settings were changed: compose it again"));
			break;
		case ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Refused:
			WriteLine(depth, ibT("its report was not composed, the sheet above is the one before it: ")
				+ LineOf(TextOf(state, ibProtocol::ibForm::ibSpreadsheet::Error)));
			break;
		default:
			break;
		}
	}

	const ibDataNode         m_types;
	const std::int64_t       m_tab;
	const ibClientFrameFetcher m_fetcher;
	ibString                 m_form;   // the key of the form being written
	ibString                 m_text;
};

std::optional<ibDataNode> FindControl(const ibDataNode& node, const ibString& formKey, std::int64_t controlId, bool inForm)
{
	inForm = inForm || (node.Has(ibProtocol::ibForm::Key)
		&& (formKey.IsEmpty() || TextOf(node, ibProtocol::ibForm::Key) == formKey));
	if (inForm && node.Has(ibProtocol::ibForm::ControlId) && NumberOf(node, ibProtocol::ibForm::ControlId) == controlId)
		return node;

	for (const char* part : s_parts) {
		if (const auto child = node.FindChild(part)) {
			if (const auto found = FindControl(*child, formKey, controlId, inForm))
				return found;
		}
	}
	for (const ibDataNode& child : node.Children()) {
		if (const auto found = FindControl(child, formKey, controlId, inForm))
			return found;
	}
	return std::nullopt;
}

} // namespace

ibString ibClientFrameOutline(const ibDataNode& frame, const ibClientFrameFetcher& fetcher)
{
	ibOutlineWriter writer(frame, fetcher);
	writer.WriteLine(0, TextOf(frame, ibProtocol::ibFrame::Title) + ibT(" - ") + TextOf(frame, ibProtocol::ibFrame::Status));

	const std::int64_t active = NumberOf(frame, ibProtocol::ibFrame::ActiveTab);
	for (const ibDataNode& tab : ChildOf(frame, ibProtocol::ibFrame::Tabs).Children())
		writer.WriteLine(0, ibString::Format(ibT("tab %lld%s %s"), static_cast<long long>(tab.GetMetaId()),
			tab.GetMetaId() == active ? ibT("*") : ibT(""), TextOf(tab, ibProtocol::ibFrame::ibTab::Title)));

	for (const ibDataNode& message : ChildOf(frame, ibProtocol::ibFrame::Messages).Children())
		writer.WriteLine(0, ibT("message: ") + LineOf(TextOf(message, ibProtocol::ibFrame::ibMessage::Text)));

	// A question asked of the person: the window under it takes nothing until it is answered.
	if (const auto request = frame.FindChild(ibProtocol::ibFrame::Request)) {
		writer.WriteLine(0, ibString::Format(ibT("QUESTION %s (Kind %s): %s - %s"), TextOf(*request, ibProtocol::ibRequest::Id),
			TextOf(*request, ibProtocol::ibRequest::Kind), LineOf(TextOf(*request, ibProtocol::ibRequest::ibMessage::Caption)),
			LineOf(TextOf(*request, ibProtocol::ibRequest::ibMessage::Text))));
		if (const ibString offered = EntriesOf(*request); !offered.IsEmpty())
			writer.WriteLine(1, ibT("offered: ") + offered);
	}

	writer.WriteView(ChildOf(frame, ibProtocol::ibFrame::View), 0);
	return writer.GetText();
}

ibString ibClientFrameCalls(const ibDataNode& frame)
{
	ibOutlineWriter writer(frame);

	// Asked something, the person answers it first: every other call is refused until then.
	if (const auto request = frame.FindChild(ibProtocol::ibFrame::Request)) {
		const bool message = NumberOf(*request, ibProtocol::ibRequest::Kind) == static_cast<std::int64_t>(ibProtocol::ibRequest::ibKind::Message);
		writer.WriteLine(0, ibString::Format(ibT("the QUESTION first: respond {Client, Id: \"%s\", Response%s}"),
			TextOf(*request, ibProtocol::ibRequest::Id),
			message ? ibT(": {Button: 2 Yes, 8 No, 4 OK, 16 Cancel}")
				: request->Children().empty() ? ibT("") : ibT(": {Id: one of those offered}, or {} to cancel")));
		return writer.GetText();
	}

	std::set<ibString> types;
	writer.CollectTypes(ChildOf(frame, ibProtocol::ibFrame::View), types);
	for (const ibControlEvents& control : s_controlEvents) {
		if (const ibString type = ibString::FromUTF8(control.m_type); types.contains(type))
			writer.WriteLine(0, type + ibT(": ") + control.m_events);
	}
	writer.WriteLine(0, ibT("a tab: activate {Client, Tab}, close {Client, Tab}"));
	return writer.GetText();
}

std::optional<ibDataNode> ibClientFrameFindControl(const ibDataNode& frame, const ibString& formKey, std::int64_t controlId)
{
	return FindControl(ChildOf(frame, ibProtocol::ibFrame::View), formKey, controlId, false);
}
