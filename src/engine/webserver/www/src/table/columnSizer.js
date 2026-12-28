// columnSizer.js — how wide the columns of the table stand: their shares of its width, and what a border dragged does to
// them. The desktop's law (deskgui/univ/dataview: UpdateColumnSizes, WXApplyColumnWidth; docs/private/column-groups.md), in
// place of the grid's own: that one stretched the columns by whole times alone, the rest to the last of them, and a border
// dragged moved no column but its own (Max, 2026-12-28: the widths change differently on the desktop and here).
//
// A column's definition says what it asks for: its `width`, and of it the `lead` - the room before the value, the first
// one's expander and picture (table.js, drawColumns) - which is never stretched. `minWidth` is the narrowest it is dragged to.

/** The narrowest a column is dragged to: enough to see it is there and to take its border back. */
export const sliver = 24;

/**
 * The widths the columns stand with: what they ask for when that does not fit - the scrollbar carries the rest, nothing is
 * squeezed - else the whole room, shared in proportion to what they ask for, the odd pixels to the last.
 * @param {{width: number, lead: number}[]} columns
 * @param {number} room
 * @returns {number[]}
 */
export function sharedWidths(columns, room) {
	const leads = columns.reduce((sum, column) => sum + column.lead, 0);
	const asked = columns.reduce((sum, column) => sum + column.width - column.lead, 0);
	if (asked <= 0 || asked + leads > room)
		return columns.map((column) => Math.max(column.width, sliver + column.lead));
	let left = room;
	return columns.map((column, n) => {
		const width = n === columns.length - 1 ? left
			: Math.max(Math.floor((room - leads) * (column.width - column.lead) / asked), sliver) + column.lead;
		left -= width;
		return width;
	});
}

/**
 * The widths while a border is dragged, from the ones the drag began with - never from the last move's, so that dragged back
 * they are what they were. The column is as wide as the pointer says; those before it stand still; those after it take what
 * is left of the room - of the row, once it is wider - in proportion to the widths they began with, none under its floor.
 * @param {number[]} widths as the drag began
 * @param {number[]} floors
 * @param {number} at the column dragged
 * @param {number} width what the pointer says
 * @param {number} room
 * @returns {number[]}
 */
export function draggedWidths(widths, floors, at, width, room) {
	const shown = [...widths];
	const sum = (/** @type {number[]} */ some) => some.reduce((all, one) => all + one, 0);
	const before = sum(widths.slice(0, at));
	shown[at] = Math.max(width, floors[at]);
	// The last one's right edge is the table's: nobody after it to take the room it gives up.
	if (at === widths.length - 1) {
		shown[at] = Math.max(shown[at], room - before);
		return shown;
	}
	let budget = Math.max(room, sum(widths)) - before - shown[at];
	let sharing = widths.map((_one, n) => n).slice(at + 1);
	for (;;) {
		const weight = sum(sharing.map((n) => widths[n]));
		const share = (/** @type {number} */ n) => Math.floor(budget * widths[n] / weight);
		const short = sharing.find((n) => share(n) < floors[n]);
		if (short === undefined) {
			const last = sharing.at(-1);
			if (last !== undefined) {
				sharing.forEach((n) => { shown[n] = share(n); });
				shown[last] += budget - sum(sharing.map((n) => shown[n]));
			}
			return shown;
		}
		// Under its floor: on it, and what is left shared among the others anew.
		shown[short] = floors[short];
		budget -= floors[short];
		sharing = sharing.filter((n) => n !== short);
	}
}

/** The grid's way of laying its columns (its `fitColumns`), by the law here. @param {any[]} columns the grid's own */
export function fitColumns(columns) {
	// A narrow window's: those that do not fit are folded under the row first.
	if (this.table.options.responsiveLayout)
		this.table.modules.responsiveLayout.update();
	const shown = columns.filter((column) => column.visible);
	const room = this.table.rowManager.element.clientWidth;
	// …and the one left, never folded, takes what there is: a wider one would be scrolled to be read.
	stand(shown, this.table.options.responsiveLayout && shown.length === 1 ? [room] : sharedWidths(shown.map(askedOf), room));
}

/** What a column of the grid asks for. @param {any} column */
function askedOf(column) {
	return { width: column.definition.width, lead: column.definition.formatterParams.lead ?? 0 };
}

/** The columns made as wide as that: a width not moved is not set, every cell of the column hears of it. @param {any[]} columns @param {number[]} widths */
function stand(columns, widths) {
	columns.forEach((column, n) => {
		if (column.width !== widths[n])
			column.setWidth(widths[n]);
	});
}

/** The borders between the columns, dragged. */
export class ColumnSizer {
	/**
	 * @param {any} table the grid
	 * @param {(sized: {field: string, width: number}[], dragged: string) => void} settled the drag done: what each column
	 *   that took part asks for from now on, its lead aside, and the one whose border it was
	 */
	constructor(table, settled) {
		this.table = table;
		this.settled = settled;
		/** @type {{columns: any[], widths: number[], room: number} | null} the picture the drag began with */
		this.began = null;
		// The grid's own drag, its moves by the law here.
		table.modules.resizeColumns.resize = (/** @type {any} */ event, /** @type {any} */ column) => this.drag(event, column);
		table.on('columnResizing', () => { this.began = null; });
		table.on('columnResized', (/** @type {any} */ component) => this.settle(component.getField()));
	}

	/**
	 * @param {MouseEvent | TouchEvent} event
	 * @param {any} column the grid's own
	 */
	drag(event, column) {
		const { startX, startWidth } = this.table.modules.resizeColumns;
		const pointer = 'clientX' in event ? event.clientX : event.touches[0]?.clientX;
		if (pointer === undefined)
			return;
		if (this.began === null) {
			const columns = this.table.columnManager.columnsByIndex.filter((/** @type {any} */ one) => one.visible);
			this.began = { columns, widths: columns.map((/** @type {any} */ one) => one.getWidth()),
				room: this.table.rowManager.element.clientWidth };
		}
		const { columns, widths, room } = this.began;
		stand(columns, draggedWidths(widths, columns.map((one) => one.minWidth), columns.indexOf(column),
			startWidth + pointer - startX, room));
	}

	/**
	 * The border let go of: the columns ask for what they stand with. Pressed twice, the grid has fitted the column to what it
	 * holds - it alone asks for that, and the room is shared anew.
	 * @param {string} field
	 */
	settle(field) {
		const all = this.table.columnManager.columnsByIndex;
		const columns = this.began?.columns ?? all.filter((/** @type {any} */ one) => one.getField() === field);
		const dragged = this.began !== null;
		this.began = null;
		for (const column of columns)
			column.definition.width = column.getWidth();
		if (!dragged)
			this.table.columnManager.layoutRefresh();
		this.settled(columns.map((/** @type {any} */ column) => ({ field: column.getField(),
			width: column.definition.width - askedOf(column).lead })), field);
	}
}
