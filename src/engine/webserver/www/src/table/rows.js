// A TABLE'S ROWS as the protocol gives them (docs/public/client-protocol.md, The frame): a page — `End`, `Before`,
// `CurrentRow`, the rows as its children — each row by its handle (NodeId) with `Container`, `Group`, `ReadOnly`,
// `Picture`, its cells as children by the column's id: `Text`, `Checked` for a flag, `Number`, `Value` when the cell
// takes an edit, `EditText` the text its mask is typed over, its look. Turned here into the grid's records, one field per
// column and what a cell says of itself. Rows of the page's own (rowsTable.js) say more: a folder that comes up open
// (`Open`), a cell that is grey (`Grey`), how this one cell is edited (`Edit`).

import { onFill } from '../controls/control.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

/**
 * A record of the grid: the row's handle and its own fields, and per column `c<id>` its text, with `n<id>` a number,
 * `k<id>` a flag's mark, `e<id>` editable, `r<id>` opened to be read alone, `t<id>` the text its mask is typed over where it is another, `s<id>` its look,
 * `d<id>` grey, `w<id>` how it is edited where that is not its column's.
 * @typedef {{[field: string]: any, handle: number}} Record
 */

/**
 * @param {ProtocolNode} row
 * @returns {Record}
 */
export function recordOf(row) {
	/** @type {Record} */
	const record = {
		handle: row.NodeId ?? 0,
		container: row.Container === true,
		unfolded: row.Open === true,
		group: row.Group ?? '',
		readOnly: row.ReadOnly === true,
		picture: row.Picture ?? '',
	};
	for (const cell of row.NodeChildren ?? []) {
		const id = cell.NodeId;
		record[`c${id}`] = cell.Text ?? '';
		if (cell.Number === true)
			record[`n${id}`] = true;
		if (cell.Checked !== undefined)
			record[`k${id}`] = cell.Checked === true;
		if (cell.Value !== undefined)
			record[`e${id}`] = true;
		if (cell.ReadOnly === true)
			record[`r${id}`] = true;
		if (cell.EditText !== undefined)
			record[`t${id}`] = cell.EditText;
		if (cell.Edit !== undefined)
			record[`w${id}`] = cell.Edit;
		if (cell.Grey === true)
			record[`d${id}`] = true;
		const look = lookOf(cell);
		if (look !== null)
			record[`s${id}`] = look;
	}
	return record;
}

/**
 * A cell's look, laid over the table's — the colours, the font, where its text stands; null when it has none.
 * @param {ProtocolNode} cell
 */
function lookOf(cell) {
	const look = {};
	const [color, backgroundColor] = onFill(cell.TextColour ? `rgb(${cell.TextColour})` : '',
		cell.BackgroundColour ? `rgb(${cell.BackgroundColour})` : '');
	if (color)
		look.color = color;
	if (backgroundColor)
		look.backgroundColor = backgroundColor;
	if (cell.Bold)
		look.fontWeight = 'bold';
	if (cell.Italic)
		look.fontStyle = 'italic';
	if (cell.Strikethrough || cell.Underlined)
		look.textDecoration = [cell.Strikethrough ? 'line-through' : '', cell.Underlined ? 'underline' : ''].join(' ').trim();
	if (cell.Face)
		look.fontFamily = `"${String(cell.Face).replace(/"/g, '')}", var(--oes-font-ui)`;
	if (cell.Size)
		look.fontSize = `${cell.Size}pt`;
	if (cell.Align)
		look.textAlign = String(cell.Align).toLowerCase();
	return Object.keys(look).length > 0 ? look : null;
}

/**
 * The page's records and what it says of itself: the top (Begin), the bottom (End), the row the server stands on. A
 * record of the top level; `level` and `path` — the way to it in a tree — are the table's to change for a folder's.
 * @param {ProtocolNode} page
 */
export function readPage(page) {
	return {
		records: (page.NodeChildren ?? []).map((row) => {
			const record = recordOf(row);
			record.level = 0;
			record.path = Object.keys(record).filter((name) => /^c\d+$/.test(name)).map((name) => record[name]).join('\t');
			return record;
		}),
		begin: page.Begin === true,
		end: page.End === true,
		current: page.CurrentRow ?? 0,
	};
}
