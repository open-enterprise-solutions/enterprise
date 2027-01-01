#include "backend/composition/drivers/tableComposeDriver.h"

#include <unordered_map>

bool ibIsFiguresAlone(const ibCompositionOutputInfo& info)
{
	for (size_t column = 0; column < info.m_schema.size(); ++column)
		if (info.ShowsColumn(column) && info.m_schema[column].m_role != ibQueryLowering::ibColumnRole::Measure)
			return false;
	return true;
}

ibComposedTable ibCrossComposeDriver::GetTable() const
{
	const std::vector<ibComposedColumn>& schema = Columns();
	ibComposedTable table;
	table.m_figuresAlone = IsFiguresAlone();
	std::vector<size_t> standing, across, figures;   // by their places in the schema
	for (size_t i = 0; i < schema.size(); ++i) {
		if (schema[i].m_across) {
			across.push_back(i);
			continue;
		}
		standing.push_back(i);
		table.m_columns.push_back(schema[i]);
		if (schema[i].m_role == ibQueryLowering::ibColumnRole::Measure)
			figures.push_back(i);
	}

	table.m_lines.reserve(m_rows.size());
	for (size_t row = 0; row < m_rows.size(); ++row) {
		ibComposedNode& line = table.m_lines.emplace_back(m_rows[row]);
		line.m_values.clear();
		for (const size_t column : standing)
			line.m_values.push_back(m_rows[row].m_values[column]);
		// Its cells stand under it as well - whether another ROW does is what a reader of the table asks.
		line.m_showsWhatIsUnder = row + 1 < m_rows.size() && m_rows[row + 1].m_path.size() > m_rows[row].m_path.size();
	}
	if (across.empty() || figures.empty())
		return table;

	// A cell belongs to the row whose heading came before it. The columns stand as their values arrived: the line over everything
	// has them all, and comes first.
	std::unordered_map<std::vector<ibValue>, size_t, ibValueSeqHash, ibValueSeqEqual> places;
	for (size_t i = 0; i < m_axis.size(); ++i) {
		const ibComposedNode& cell = m_axis[i];
		if (cell.m_showsWhatIsUnder || m_axisRows[i] == 0)
			continue;   // a year over its months: the months are the columns
		std::vector<ibValue> key;
		for (const size_t column : across)
			key.push_back(cell.m_values[column]);
		const auto [place, isNew] = places.emplace(key, table.m_columns.size());
		if (isNew) {
			ibString caption;
			for (const size_t column : across)
				caption << (caption.IsEmpty() ? ibT("") : ibT(", ")) << ColumnText(column, cell.m_values[column]);
			for (const size_t column : figures) {
				ibComposedColumn made = schema[column];
				made.m_field << places.size();
				made.m_title = figures.size() == 1 ? caption : caption + ibT(", ") + schema[column].m_title;
				table.m_columns.push_back(std::move(made));
			}
		}
		std::vector<ibValue>& values = table.m_lines[m_axisRows[i] - 1].m_values;
		values.resize(std::max(values.size(), place->second + figures.size()));
		for (size_t figure = 0; figure < figures.size(); ++figure)
			values[place->second + figure] = cell.m_values[figures[figure]];
	}
	for (ibComposedNode& line : table.m_lines)
		line.m_values.resize(table.m_columns.size());
	return table;
}
