// A SHEET BEING EDITED — a draft over a sheet's node (sheet.js), which is not touched: the lists a change goes into are the
// draft's own, a cell written is its own copy, all the rest is the same — so the sheet before a change is kept whole, for
// Undo, at the cost of what the change touched. What each does is the desktop's grid's (ibGridEditor).

/** @typedef {import('./sheet.js').SheetNode} SheetNode */
/** @typedef {import('./selection.js').Block} Block */
/** @typedef {'rows' | 'cols'} Axis */

// A cell's line, as the desktop's Border menu draws one — solid, black, one wide — and the one that takes a line away (wx's
// pen styles; a colour as the core writes it).
const line = { style: 100, width: 1, colour: '0,0,0' };
const noLine = { ...line, style: 106 };

export class SheetDraft {
	/** @param {SheetNode} sheet */
	constructor(sheet) {
		/** @type {SheetNode} */
		this.sheet = { ...sheet, cells: [...(sheet.cells ?? [])] };
		/** @type {Map<string, number>} where each cell stands among them, by `row:col` */
		this.places = new Map(this.sheet.cells.map((/** @type {SheetNode} */ cell, /** @type {number} */ at) => [`${cell.row}:${cell.col}`, at]));
	}

	/**
	 * A cell to write into, made when there is none: its own, its look taken out of the styles others share.
	 * @param {number} row
	 * @param {number} col
	 * @returns {SheetNode}
	 */
	cell(row, col) {
		const { cells, styles } = this.sheet;
		const place = `${row}:${col}`;
		const at = this.places.get(place) ?? cells.length;
		this.places.set(place, at);
		const { style, ...own } = cells[at] ?? { row, col };
		cells[at] = style === undefined ? own : { ...styles?.[style], ...own };
		return cells[at];
	}

	/** The cells of the blocks cleared, their text and their look. @param {Block[]} blocks */
	clear(blocks) {
		this.sheet.cells = this.sheet.cells.filter((/** @type {SheetNode} */ cell) => !blocks.some((block) => cell.row >= block.top
			&& cell.row <= block.bottom && cell.col >= block.left && cell.col <= block.right));
		this.places = new Map(this.sheet.cells.map((/** @type {SheetNode} */ cell, /** @type {number} */ at) => [`${cell.row}:${cell.col}`, at]));
	}

	/**
	 * A block's cells made one, its first — each of the others saying how far back that one stands; a block that is one
	 * merged cell already is taken apart.
	 * @param {Block} block
	 */
	merge({ top, left, bottom, right }) {
		const first = this.cell(top, left);
		const apart = (first.rowSpan ?? 1) === bottom - top + 1 && (first.colSpan ?? 1) === right - left + 1;
		for (let row = top; row <= bottom; row++) {
			for (let col = left; col <= right; col++) {
				const cell = this.cell(row, col);
				if (apart) {
					delete cell.rowSpan;
					delete cell.colSpan;
				}
				else if (row === top && col === left)
					Object.assign(cell, { rowSpan: bottom - top + 1, colSpan: right - left + 1 });
				else
					Object.assign(cell, { rowSpan: top - row, colSpan: left - col });
			}
		}
	}

	/**
	 * Lines round a block, or round each cell of it.
	 * @param {Block} block
	 * @param {('left' | 'top' | 'right' | 'bottom')[]} sides
	 * @param {{each?: boolean, drawn?: boolean}} [how] each — every cell's; drawn — false, taken away
	 */
	border({ top, left, bottom, right }, sides, { each = false, drawn = true } = {}) {
		const at = { left: (row, col) => col === left, right: (row, col) => col === right, top: (row) => row === top, bottom: (row) => row === bottom };
		for (let row = top; row <= bottom; row++) {
			for (let col = left; col <= right; col++) {
				const named = sides.filter((side) => each || at[side](row, col));
				if (named.length > 0) {
					const cell = this.cell(row, col);
					for (const side of named)
						cell[side] = { ...(drawn ? line : noLine) };
				}
			}
		}
	}

	/**
	 * What the rows or the columns keep of themselves, to write into: their sizes, breaks, groups.
	 * @param {Axis} axis
	 * @returns {SheetNode}
	 */
	lines(axis) {
		const lines = { ...this.sheet[axis] };
		this.sheet[axis] = lines;
		return lines;
	}

	/**
	 * The rows' height, the columns' width — 0 hides them, none gives them back to what they are with no size of their own.
	 * @param {Axis} axis
	 * @param {number} from
	 * @param {number} to
	 * @param {number} [size]
	 */
	setSize(axis, from, to, size) {
		const lines = this.lines(axis);
		const sizes = (lines.sizes ?? []).filter((/** @type {SheetNode} */ one) => one.at < from || one.at > to);
		for (let at = from; size !== undefined && at <= to; at++)
			sizes.push({ at, size });
		lines.sizes = sizes.sort((/** @type {SheetNode} */ one, /** @type {SheetNode} */ other) => one.at - other.at);
	}

	/** The rows above and the columns before a cell kept in view. @param {number} row @param {number} col */
	freeze(row, col) {
		this.sheet.freeze = { row, col };
	}

	/**
	 * A page to start at a row or a column. The largest break is where the sheet ends, and breaks nothing: it is said when the
	 * first is added, and one goes above it alone (ibGrid::AddRowBrake).
	 * @param {Axis} axis
	 * @param {number} at
	 * @param {number} last the last line the sheet holds
	 */
	addBreak(axis, at, last) {
		const lines = this.lines(axis);
		const breaks = new Set(lines.breaks ?? []);
		breaks.add(Math.max(last, ...breaks));
		if (at > 0 && at < Math.max(...breaks))
			breaks.add(at);
		lines.breaks = [...breaks].sort((one, other) => one - other);
	}

	/** @param {Axis} axis @param {number} at */
	deleteBreak(axis, at) {
		const lines = this.lines(axis);
		const end = Math.max(...(lines.breaks ?? [-1]));
		lines.breaks = (lines.breaks ?? []).filter((/** @type {number} */ one) => one !== at || one === end);
	}

	/**
	 * Lines folded under the one before them — a sheet's groups are headings with a depth each, and a heading folds the run
	 * of deeper ones after it (sheet.js, foldsOf) — a level deeper than what they hold.
	 * @param {Axis} axis
	 * @param {number} from
	 * @param {number} to
	 */
	group(axis, from, to) {
		if (from === 0)
			return;
		const lines = this.lines(axis);
		const groups = [...(lines.groups ?? [])];
		const heading = groups.find((one) => one.start <= from - 1 && one.end >= from - 1);
		const level = heading?.level ?? 1;
		if (heading === undefined)
			groups.push({ start: from - 1, end: from - 1, level });
		const inside = groups.filter((one) => one.start >= from && one.end <= to);
		lines.groups = [...groups.filter((one) => !inside.includes(one)),
			...(inside.length > 0 ? inside.map((one) => ({ ...one, level: Math.max(one.level, level + 1) })) : [{ start: from, end: to, level: level + 1 }])]
			.sort((one, other) => one.start - other.start || one.level - other.level);
	}

	/** Their fold taken away, and the heading over them once it folds nothing. @param {Axis} axis @param {number} from @param {number} to */
	ungroup(axis, from, to) {
		const lines = this.lines(axis);
		const groups = (lines.groups ?? []).filter((/** @type {SheetNode} */ one) => one.start < from || one.end > to);
		lines.groups = groups.filter((/** @type {SheetNode} */ one, /** @type {number} */ at) => one.end !== from - 1 || (groups[at + 1]?.level ?? 0) > one.level);
	}

	/** A drawing put elsewhere, by its corners. @param {number} at @param {SheetNode} from @param {SheetNode} to */
	placeDrawing(at, from, to) {
		this.sheet.drawings = this.sheet.drawings.map((/** @type {SheetNode} */ one, /** @type {number} */ place) => place === at ? { ...one, from, to } : one);
	}

	/** @param {number} at */
	deleteDrawing(at) {
		this.sheet.drawings = this.sheet.drawings.filter((/** @type {SheetNode} */ _, /** @type {number} */ place) => place !== at);
	}

	/**
	 * A drawing over the cells, at a cell: a picture, a line, a rectangle (ibGridEditor::InsertDrawing — two columns by four
	 * rows from it, a line along its top edge).
	 * @param {number} type (ibSpreadsheetDrawingType)
	 * @param {{row: number, col: number}} from
	 * @param {SheetNode} [content]
	 */
	addDrawing(type, from, content = {}) {
		const drawings = this.sheet.drawings ?? [];
		const names = new Set(drawings.map((/** @type {SheetNode} */ one) => one.name));
		let number = 1;
		while (names.has(`D${number}`))
			number++;
		this.sheet.drawings = [...drawings, { name: `D${number}`, type, from: { row: from.row, col: from.col },
			to: { row: from.row + (type === 1 ? 0 : 4), col: from.col + 2 }, ...(type === 0 ? {} : { border: { ...line } }), content }];
	}
}
