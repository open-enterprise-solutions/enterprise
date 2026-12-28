// CELLS TAKEN, as in a spreadsheet program. The first cell is the current one until another is, as the thin client's
// cursor. A click takes a cell, a drag a block from it, Shift a block from the cell taken first, Ctrl one block more; a
// row's label takes the row, a column's the column, the corner the sheet; the arrows move the cell taken, Shift with
// them stretches the block; Ctrl+A takes the sheet, Ctrl+C copies what is taken — as text by tabs and lines and as a
// table, so a spreadsheet program pastes it into cells, a figure as a number whatever its decimal sign. A cell spanning
// several places takes its whole span. What is taken is what is seen: a row or a column folded away is neither summed nor
// copied, nor stopped on. The figures taken are summed in a line over the sheet's corner — average, count, sum. What is
// taken is read from the sheet as it holds it (sheet.js, SheetGrid), the rows not drawn too; the cells drawn are marked.

import { _, format } from '../localization.js';
import { sheetGrid } from './sheet.js';

/** @typedef {{row: number, col: number}} Place */
/** @typedef {{top: number, left: number, bottom: number, right: number}} Block */
/** @typedef {{row: number, col: number, rowSpan: number, colSpan: number, value: string}} Cell as the sheet holds it */

export class CellSelection {
	/**
	 * @param {HTMLElement} host the sheet's scrolling frame — it takes the keys
	 * @param {HTMLElement} summary the line the figures taken are summed in
	 */
	constructor(host, summary) {
		this.host = host;
		this.summary = summary;
		host.tabIndex = 0;
		/** @type {HTMLTableElement} the sheet's, from the first attach */
		this.table = /** @type {any} */ (null);
		/** @type {import('./sheet.js').SheetGrid} …and what it holds */
		this.grid = /** @type {any} */ (null);
		/** @type {Block[]} the blocks taken before the last one, with Ctrl */
		this.kept = [];
		/** @type {Place | null} the cell taken first — the current one */
		this.anchor = null;
		/** @type {Place} …and the corner the last block is stretched to */
		this.focus = { row: 0, col: 0 };
		/** @type {Set<HTMLTableCellElement>} */
		this.marked = new Set();
		/** @type {HTMLTableCellElement | undefined} */
		this.current = undefined;
		host.addEventListener('mousedown', (event) => this.pressed(event));
		host.addEventListener('mouseover', (event) => this.dragged(event));
		host.addEventListener('keydown', (event) => this.key(event));
	}

	/** A sheet drawn anew: nothing taken on it, its first cell the current one. @param {HTMLTableElement} table */
	attach(table) {
		this.table = table;
		this.grid = /** @type {import('./sheet.js').SheetGrid} */ (sheetGrid(table));
		this.kept = [];
		this.anchor = this.grid.cellAt(0, 0) !== undefined ? { row: 0, col: 0 } : null;
		this.focus = { row: 0, col: 0 };
		this.marked.clear();
		this.current = undefined;
		this.paint();
	}

	/**
	 * What the cells taken stand at — after the sheet is drawn again, each where it was.
	 * @param {Place | null} anchor the current cell
	 * @param {Place} focus the corner the last block is stretched to
	 * @param {Block[]} [kept] the blocks taken before it
	 */
	take(anchor, focus, kept = []) {
		this.kept = kept;
		this.anchor = anchor;
		this.focus = focus;
		this.paint();
	}

	/** @param {MouseEvent} event */
	pressed(event) {
		// A press in a cell's text being typed is the text's.
		if (event.button !== 0 || /** @type {HTMLElement} */ (event.target).closest('.cell-editor') !== null)
			return;
		const label = /** @type {HTMLElement} */ (event.target).closest('th.label');
		if (label instanceof HTMLTableCellElement) {
			this.pressedLabel(label, event);
			return;
		}
		const cell = /** @type {HTMLElement} */ (event.target).closest('td[data-row]');
		if (cell === null)
			return;
		const place = placeOf(/** @type {HTMLTableCellElement} */ (cell));
		if (event.shiftKey && this.anchor !== null) {
			this.focus = place;
		}
		else {
			if ((event.ctrlKey || event.metaKey) && this.anchor !== null)
				this.kept.push(this.block(this.anchor, this.focus));
			else
				this.kept = [];
			this.anchor = place;
			this.focus = place;
		}
		this.paint();
	}

	/**
	 * A label pressed: its row, its column — the corner, the sheet — taken whole from its first cell, which is the
	 * current one; with Ctrl, one block more.
	 * @param {HTMLTableCellElement} label
	 * @param {MouseEvent} event
	 */
	pressedLabel(label, event) {
		const row = label.dataset.row === undefined ? undefined : Number(label.dataset.row);
		const col = label.dataset.col === undefined ? undefined : Number(label.dataset.col);
		if ((event.ctrlKey || event.metaKey) && this.anchor !== null)
			this.kept.push(this.block(this.anchor, this.focus));
		else
			this.kept = [];
		this.anchor = { row: row ?? 0, col: col ?? 0 };
		this.focus = { row: row ?? this.grid.rows - 1, col: col ?? this.grid.cols - 1 };
		this.paint();
	}

	/** A cell or a label the menu is asked over: taken, unless what is taken holds it. @param {HTMLTableCellElement} under */
	takeUnder(under) {
		const row = under.dataset.row === undefined ? undefined : Number(under.dataset.row);
		const col = under.dataset.col === undefined ? undefined : Number(under.dataset.col);
		const from = { row: row ?? 0, col: col ?? 0 };
		const to = { row: row ?? this.grid.rows - 1, col: col ?? this.grid.cols - 1 };
		if (!this.blocks().some((block) => from.row >= block.top && to.row <= block.bottom && from.col >= block.left && to.col <= block.right))
			this.take(from, to);
	}

	/** A drag, the button held: the last block stretched to the cell under it. @param {MouseEvent} event */
	dragged(event) {
		const cell = /** @type {HTMLElement} */ (event.target).closest('td[data-row]');
		if ((event.buttons & 1) === 0 || cell === null || this.anchor === null
			|| /** @type {HTMLElement} */ (event.target).closest('.cell-editor') !== null)
			return;
		const place = placeOf(/** @type {HTMLTableCellElement} */ (cell));
		if (place.row === this.focus.row && place.col === this.focus.col)
			return;
		this.focus = place;
		this.paint();
	}

	/** The sheet's keys — not those of a cell's text being typed. @param {KeyboardEvent} event */
	key(event) {
		if (event.target !== this.host)
			return;
		const ctrl = event.ctrlKey || event.metaKey;
		if (ctrl && event.code === 'KeyA') {
			event.preventDefault();
			this.selectAll();
			return;
		}
		if (ctrl && event.code === 'KeyC') {
			event.preventDefault();
			this.copy();
			return;
		}
		const step = { ArrowUp: [-1, 0], ArrowDown: [1, 0], ArrowLeft: [0, -1], ArrowRight: [0, 1] }[event.key];
		if (step === undefined || ctrl)
			return;
		event.preventDefault();
		this.moveBy(step, event.shiftKey);
	}

	/** Ctrl+A, Edit → Select All: one block over every cell, from the first. */
	selectAll() {
		this.kept = [];
		this.anchor = { row: 0, col: 0 };
		this.focus = { row: this.grid.rows - 1, col: this.grid.cols - 1 };
		this.paint();
	}

	/**
	 * The current cell a step away — or, stretched, the block's far corner — and brought into view.
	 * @param {number[]} step rows down, columns across
	 * @param {boolean} stretch
	 */
	moveBy(step, stretch) {
		if (this.anchor === null) {
			this.anchor = { row: 0, col: 0 };
			this.focus = this.anchor;
		}
		else if (stretch) {
			this.focus = this.next(this.focus, step);
		}
		else {
			this.kept = [];
			this.anchor = this.next(this.anchor, step);
			this.focus = this.anchor;
		}
		this.paint();
		this.bringIntoView(stretch ? this.focus : this.anchor);
	}

	/**
	 * Find over the sheet (the thin client's ibSpreadsheetEditView::OnFind): the next cell holding the text, row by row
	 * from the current one — down, or back up, on past the sheet's end from its other end, the current one last; from the
	 * first when there is none (the last, up) — becomes the current one, brought into view. A cell spanning several
	 * places is looked in once; a row or a column folded away is passed by, as a step passes it. The sheet's rows not
	 * drawn are looked in too.
	 * @param {import('../window/find.js').Asked} asked
	 * @returns {boolean} found
	 */
	find({ pattern, down }) {
		const { rows, cols } = this.grid;
		const places = rows * cols;
		const start = this.anchor !== null ? this.grid.cellAt(this.anchor.row, this.anchor.col) : undefined;
		const from = this.anchor !== null ? this.anchor.row * cols + this.anchor.col : (down ? places - 1 : 0);
		/** @type {Set<string>} */
		const looked = new Set();
		for (let step = 1; step <= places; step++) {
			const at = ((from + (down ? step : -step)) % places + places) % places;
			const row = Math.floor(at / cols), col = at % cols;
			const cell = this.grid.cellAt(row, col);
			if (cell === undefined || (start !== undefined && key(cell) === key(start) && step < places)
				|| looked.has(key(cell)) || !this.grid.isRowShown(row) || !this.grid.isColShown(col))
				continue;
			looked.add(key(cell));
			if (cell.value.search(pattern) < 0)
				continue;
			const place = { row: cell.row, col: cell.col };
			this.take(place, place);
			this.bringIntoView(place);
			return true;
		}
		return false;
	}

	/**
	 * A cell brought into view — its row drawn first when it is not (sheet.js, SheetGrid.makeCellVisible) — and the cells
	 * drawn marked.
	 * @param {Place} place
	 */
	bringIntoView(place) {
		this.grid.makeCellVisible(place.row, place.col);
		this.mark();
	}

	/**
	 * The cell a step away: past the cell it starts on when that spans, past a row folded away, and where it stands
	 * when there is nothing further.
	 * @param {Place} from
	 * @param {number[]} step
	 * @returns {Place}
	 */
	next(from, [down, across]) {
		const start = this.grid.cellAt(from.row, from.col);
		for (let row = from.row + down, col = from.col + across; ; row += down, col += across) {
			const cell = this.grid.cellAt(row, col);
			if (cell === undefined)
				return from;
			if ((start === undefined || key(cell) !== key(start)) && this.grid.isRowShown(row) && this.grid.isColShown(col))
				return { row: cell.row, col: cell.col };
		}
	}

	/**
	 * The block between two corners, grown over every cell that spans out of it.
	 * @param {Place} one
	 * @param {Place} other
	 * @returns {Block}
	 */
	block(one, other) {
		const block = {
			top: Math.min(one.row, other.row), left: Math.min(one.col, other.col),
			bottom: Math.max(one.row, other.row), right: Math.max(one.col, other.col),
		};
		for (let grown = true; grown;) {
			grown = false;
			for (const { row, col, rowSpan, colSpan } of this.cellsIn(block)) {
				const bottom = row + rowSpan - 1;
				const right = col + colSpan - 1;
				if (row < block.top || col < block.left || bottom > block.bottom || right > block.right) {
					block.top = Math.min(block.top, row);
					block.left = Math.min(block.left, col);
					block.bottom = Math.max(block.bottom, bottom);
					block.right = Math.max(block.right, right);
					grown = true;
				}
			}
		}
		return block;
	}

	/** Each cell over a block's places, once. @param {Block} block @returns {Cell[]} */
	cellsIn(block) {
		/** @type {Map<string, Cell>} */
		const cells = new Map();
		for (let row = block.top; row <= block.bottom; row++) {
			for (let col = block.left; col <= block.right; col++) {
				const cell = this.grid.cellAt(row, col);
				if (cell !== undefined && !cells.has(key(cell)))
					cells.set(key(cell), cell);
			}
		}
		return [...cells.values()];
	}

	/** @returns {Block[]} */
	blocks() {
		return this.anchor === null ? [] : [...this.kept, this.block(this.anchor, this.focus)];
	}

	/** The cells taken marked (mark) and the figures summed — those of the rows not drawn too. */
	paint() {
		this.mark();
		/** @type {Map<string, Cell>} */
		const taken = new Map();
		for (const block of this.blocks()) {
			for (const cell of this.cellsIn(block))
				taken.set(key(cell), cell);
		}
		this.sum([...taken.values()].filter((cell) => this.grid.isRowShown(cell.row) && this.grid.isColShown(cell.col)));
	}

	/**
	 * The cells drawn marked as taken — tinted when more than one is, the current one framed: as they are drawn, the
	 * sheet scrolled or folded (sheet.js, fillSheet). A block is grown over each cell spanning out of it (block), so a
	 * cell drawn is taken when its first place is in one; a block is one cell when it is that cell's span.
	 */
	mark() {
		const blocks = this.blocks();
		const ones = new Set(blocks.map((block) => {
			const cell = this.grid.cellAt(block.top, block.left);
			return cell !== undefined && cell.row + cell.rowSpan - 1 === block.bottom && cell.col + cell.colSpan - 1 === block.right
				? key(cell) : '';
		}));
		const tinted = ones.size > 1 || ones.has('');
		for (const cell of this.marked)
			cell.classList.remove('selected');
		this.marked.clear();
		if (tinted) {
			for (const cell of /** @type {NodeListOf<HTMLTableCellElement>} */ (this.table.querySelectorAll('td[data-row]'))) {
				const { row, col } = placeOf(cell);
				if (blocks.some((block) => row >= block.top && row <= block.bottom && col >= block.left && col <= block.right)) {
					cell.classList.add('selected');
					this.marked.add(cell);
				}
			}
		}
		this.current?.classList.remove('current');
		this.current = this.anchor === null ? undefined : this.grid.drawnAt(this.anchor.row, this.anchor.col);
		this.current?.classList.add('current');
	}

	/** @param {Cell[]} cells the cells taken and seen */
	sum(cells) {
		let count = 0;
		let figures = 0;
		let total = 0;
		let digits = 0;
		for (const cell of cells) {
			const text = cell.value.trim();
			if (text === '')
				continue;
			count++;
			const figure = figureOf(text);
			if (figure === undefined)
				continue;
			figures++;
			total += figure.value;
			digits = Math.max(digits, figure.digits);
		}
		this.summary.hidden = count < 2;
		const counted = format(_('Count: %d'), count);
		this.summary.textContent = figures === 0 ? counted : [format(_('Average: %s'), (total / figures).toFixed(digits)),
			counted, format(_('Sum: %s'), total.toFixed(digits))].join('    ');
	}

	/** What is taken onto the clipboard: the rows and columns the blocks cover, a place not taken left empty. */
	copy() {
		const blocks = this.blocks();
		if (blocks.length === 0)
			return;
		const top = Math.min(...blocks.map((block) => block.top));
		const left = Math.min(...blocks.map((block) => block.left));
		const bottom = Math.max(...blocks.map((block) => block.bottom));
		const right = Math.max(...blocks.map((block) => block.right));
		const taken = (/** @type {number} */ row, /** @type {number} */ col) => blocks.some((block) =>
			row >= block.top && row <= block.bottom && col >= block.left && col <= block.right);
		/** @type {string[][]} */
		const lines = [];
		for (let row = top; row <= bottom; row++) {
			if (!this.grid.isRowShown(row))
				continue;
			const line = [];
			for (let col = left; col <= right; col++) {
				if (!this.grid.isColShown(col))
					continue;
				const cell = this.grid.cellAt(row, col);
				// A spanning cell says its text once, at its first place.
				const first = cell !== undefined && cell.row === row && cell.col === col;
				line.push(first && taken(row, col) ? cell.value : '');
			}
			lines.push(line);
		}
		const text = lines.map((line) => line.join('\t')).join('\r\n');
		const html = `<table>${lines.map((line) => `<tr>${line.map(htmlCell).join('')}</tr>`).join('')}</table>`;
		const put = (/** @type {ClipboardEvent} */ event) => {
			event.clipboardData?.setData('text/plain', text);
			event.clipboardData?.setData('text/html', html);
			event.preventDefault();
		};
		// The copy event of the page, not the clipboard's promise: it asks for no secure origin.
		document.addEventListener('copy', put, { once: true });
		document.execCommand('copy');
		document.removeEventListener('copy', put);
	}
}

/** @param {HTMLTableCellElement} cell @returns {Place} */
function placeOf(cell) {
	return { row: Number(cell.dataset.row), col: Number(cell.dataset.col) };
}

/** @param {Place} place */
function key(place) {
	return `${place.row}:${place.col}`;
}

/**
 * A cell's text read as a figure — spaces between its thousands, a point or a comma before its fraction — and how many
 * digits that fraction has; undefined for a text that is no figure.
 * @param {string} text
 */
function figureOf(text) {
	let plain = text.replace(/[\s  ]/g, '');
	plain = plain.includes('.') ? plain.replaceAll(',', '') : plain.replace(',', '.');
	if (!/^[-+]?\d+(\.\d+)?$/.test(plain))
		return undefined;
	return { value: Number(plain), digits: plain.split('.')[1]?.length ?? 0 };
}

/** A cell of the table copied; a figure carries its value, so a spreadsheet program reads it as a number. */
function htmlCell(/** @type {string} */ text) {
	const escaped = text.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
	const figure = figureOf(text.trim());
	return figure === undefined ? `<td>${escaped}</td>` : `<td x:num="${figure.value}">${escaped}</td>`;
}
