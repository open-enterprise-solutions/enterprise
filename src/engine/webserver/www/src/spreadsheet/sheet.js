// A SHEET drawn — a spreadsheet document in the form a template is stored in (ibSpreadsheetDescriptionMemory::
// WriteNode): `styles` (a look each — font, colours, alignment, borders, fit — written once for all its cells),
// `cells` (`row`, `col` from 0, `value` as shown, `style` — its look's place among `styles`, `rowSpan`/`colSpan` on the
// cell that spans — a cell spanned says 0 or less — and `acrossCols` on a cell across selection with a run, the columns
// after it its text is laid across, as the server counted them), `rows` and `cols` (`sizes`, `groups`, `breaks`, `areas`), `freeze`,
// `drawings` (over the cells, each a box held by its corners `from` and `to` — `row`, `col`, `rowOffset`, `colOffset` —
// the line round it in `border`, what it shows by its `type` in `content`: a picture — none or 0 — its bytes in `picture`
// filling the box as its `size` says; SheetGrid).
// A cell or a field absent is the default. Drawn as a table: the rows and columns frozen stay in view as it
// scrolls, a group of rows or of columns folds away, and a cell's text runs on over the empty cells beside it or breaks
// onto further lines, as the desktop's grid places it (placeText). Round it the labels — the rows' numbers down the
// left, the columns' along the top — a document's sheet's; a form's has nothing at its sides (`labels`) — and past what
// it holds empty cells as far as it is seen (fillSheet): the thin client's sheet, on the screen; paper has neither. On
// the screen only the rows its frame shows are drawn (fillSheet); what reads the sheet reads it whole (SheetGrid).

import { applyFont, colour } from '../controls/control.js';

/** @typedef {{[name: string]: any}} SheetNode */

// The thin client's sheet (core/description/spreadsheetDescription.h): a column with no width of its own and a row with
// no height of its own (form.css draws it), the row labels' width.
const defaultWidth = 70;
export const defaultHeight = 15;
const labelWidth = 40;
// …and what a cell keeps of its width for its sides (form.css, `.sheet td` padding): a run's box is as much narrower
const acrossPadding = 4;

// Its outline pane (deskgui ibGrid::DrawRowOutline): a lane a level, a margin past the last; a marker a square of its row
// less an inset on each side, within its lane, no larger than its column twin and no smaller than readable.
const laneWidth = 18;
const paneMargin = 4;
const markerInset = 3;
const markerMax = 10;
const markerMin = 7;

// wx's alignment flags, as a cell keeps them.
const alignCentreHorizontal = 0x100;
const alignRight = 0x200;
const alignBottom = 0x400;
const alignCentreVertical = 0x800;

// A cell's placement (`fit`, ibSpreadsheetCellDescription::ibFitMode) and its text turned on its side (wxVERTICAL).
const fitUnset = 0;
const fitAuto = 4;
const fitWrap = 6;
const fitMask = 7;
const orientVertical = 0x0008;

// wx's pen styles, as a border keeps them: solid, dot, long dash, short dash, dot dash, transparent.
// What a drawing shows (ibSpreadsheetDrawingType).
const pictureDrawing = 0, lineDrawing = 1, rectangleDrawing = 2;

const penStyles = { 100: 'solid', 101: 'dotted', 102: 'dashed', 103: 'dashed', 104: 'dashed', 106: 'none' };

/**
 * A sheet read a part at a time put together: a part of its rows (ibFetchSpreadsheet — Anchor, Count) joined to the rows
 * before it. A part writes each look once for its own cells, so a cell takes its look in; the rows' bands go on, the
 * sheet's end once; the columns' and the freeze are the sheet's, the same in every part.
 * @param {SheetNode} sheet
 * @param {SheetNode} part
 * @returns {SheetNode}
 */
export function joinSheet(sheet, part) {
	// …a node's cells with their looks taken in — the sheet joined so far has none left to take: its cells are kept as
	// they are, or each part made every cell before it again (a report of a hundred parts, seconds: 2026-12-11)
	const cellsOf = (/** @type {SheetNode} */ node) => node.styles === undefined ? node.cells ?? []
		: (node.cells ?? []).map((/** @type {SheetNode} */ cell) => {
			const { style, ...own } = cell;
			return style === undefined ? own : { ...node.styles?.[style], ...own };
		});
	const rows = /** @type {SheetNode} */ ({});
	for (const band of ['sizes', 'groups', 'areas'])
		if (sheet.rows?.[band] !== undefined || part.rows?.[band] !== undefined)
			rows[band] = [...(sheet.rows?.[band] ?? []), ...(part.rows?.[band] ?? [])];
	if (sheet.rows?.breaks !== undefined || part.rows?.breaks !== undefined)
		rows.breaks = [...new Set([...(sheet.rows?.breaks ?? []), ...(part.rows?.breaks ?? [])])].sort((a, b) => a - b);
	const joined = { ...sheet, ...part, cells: [...cellsOf(sheet), ...cellsOf(part)], rows };
	// A part carries the drawings whose top left corner stands in its rows (ibSpreadsheetDescriptionMemory::WriteNode).
	if (sheet.drawings !== undefined || part.drawings !== undefined)
		joined.drawings = [...(sheet.drawings ?? []), ...(part.drawings ?? [])];
	delete joined.styles;
	return joined;
}

/** @type {WeakMap<HTMLTableElement, SheetGrid>} each sheet drawn, by its table */
const grids = new WeakMap();

/**
 * @param {SheetNode} sheet
 * @param {{gridLines: boolean, labels: boolean, onCell: (row: number, col: number) => void,
 *   picture: (bytes: Uint8Array) => string, frame?: HTMLElement}} options `labels` — round it; none: laid out with no
 *   width and not shown (form.css, `bare`), so what reads them finds them still; `picture` — a picture's bytes as the
 *   URL it is drawn from, the page's (Pictures.url): made once for the bytes, however often the sheet is drawn again;
 *   `frame` — the frame it scrolls in: only the rows it shows are drawn, as it is filled (fillSheet); none — a sheet for
 *   paper — every row
 * @returns {HTMLTableElement}
 */
export function drawSheet(sheet, options) {
	return new SheetGrid(sheet, options).table;
}

/**
 * THE SHEET DRAWN AS FAR AS ITS FRAME SHOWS IT (drawSheet's `frame`): the rows the frame shows and `ahead` of a frame
 * round them drawn, those further away taken out — a report of thousands of rows drawn whole took seconds to be shown and
 * most of a second a scroll, Chrome laying every row out again at each (2026-12-11) — and empty rows and columns past
 * what it holds, until it covers the frame and one of each more, as the thin client's endless sheet (ibGridEditor::
 * FillVisibleArea): a sheet looks like one wherever its frame ends, and grows on as it is scrolled — by `ahead` along
 * the way it is scrolled. What it is filled with is the screen's: paper leaves it out (form.css, `filler`). Nothing while it is not laid out — its tab hidden: nothing is seen of it
 * then, and it measures nothing, so every hide read as a frame to cover from nothing and grew it by a column and a row
 * (2026-12-08: the home page's reports, a document opened over them and closed again ten times, took seconds to be
 * shown again).
 * @param {HTMLTableElement} table drawn by drawSheet
 * @param {number} ahead how much of a frame past what is seen
 * @returns {boolean} whether the cells drawn changed since it was last asked — a fold turned and a cell brought into view
 *   among them: what marks the cells drawn marks them again (CellSelection.mark)
 */
export function fillSheet(table, ahead) {
	const grid = grids.get(table);
	if (grid === undefined)
		return false;
	grid.fill(ahead);
	const redrawn = grid.redrawn;
	grid.redrawn = false;
	return redrawn;
}

/** The sheet a table drawn by drawSheet holds. @param {HTMLTableElement} table */
export function sheetGrid(table) {
	return grids.get(table);
}

/**
 * A SHEET DRAWN — what it holds by place, and the rows of it drawn: those its frame shows (fillSheet), every one with no
 * frame. A row not drawn is as high as it was drawn last, else as its own height or the sheet's; the rows above and below
 * those drawn stand in a row each as high as they are (form.css, `spacer`), so the frame scrolls over the whole sheet.
 * What reads the sheet — the cells taken, summed, copied, found (selection.js) — reads it here, the rows not drawn too.
 *
 * ⭐ WHERE IT IS SCROLLED TO AND ITS ROWS ARE ONE PICTURE, as the desktop's grid paints them (ibGrid::ScrollWindow): the
 * screen scrolls before the page hears of it, and past the rows drawn it showed blank paper till they were (Max,
 * 2026-12-27). So the rows drawn are held in the frame (holdRows): scrolled past, the last of them stay on the screen
 * until the rows there come.
 */
export class SheetGrid {
	/**
	 * @param {SheetNode} sheet
	 * @param {Parameters<typeof drawSheet>[1]} options
	 */
	constructor(sheet, options) {
		this.options = options;
		this.frame = options.frame;
		// Each cell as it looks: its style's fields, then its own.
		const styles = sheet.styles ?? [];
		// …of its own: a text typed is put into them, and the sheet they came in is kept as it was (setCellText)
		const cells = (sheet.cells ?? []).map((cell) => ({ ...(cell.style === undefined ? undefined : styles[cell.style]), ...cell }));
		this.rowSizes = sizesOf(sheet.rows);
		this.colSizes = sizesOf(sheet.cols);
		// What is shown runs on to a picture's bottom right corner, as the server's printout does (GetShownRows): the line its
		// offset ends in — an offset larger than its cell runs on into the next ones — and that line too when it ends inside it.
		const endOf = (/** @type {number} */ line, /** @type {number} */ offset, /** @type {Map<number, number>} */ sizes,
			/** @type {number} */ standard) => {
			for (let size = sizes.get(line) ?? standard; offset > 0 && offset >= size; size = sizes.get(++line) ?? standard)
				offset -= size;
			return line + (offset > 0 ? 1 : 0);
		};
		const drawingEnds = (sheet.drawings ?? []).map((drawing) => ({
			row: Math.max((drawing.from?.row ?? 0) + 1, endOf(drawing.to?.row ?? 0, drawing.to?.rowOffset ?? 0, this.rowSizes, defaultHeight)),
			col: Math.max((drawing.from?.col ?? 0) + 1, endOf(drawing.to?.col ?? 0, drawing.to?.colOffset ?? 0, this.colSizes, defaultWidth)),
		}));
		// …counted along, not spread into Math.max: a report's tens of thousands of cells are past the arguments a call takes
		// (RangeError — nothing drawn, and its word over it said composing for good: 2026-12-11)
		let rowCount = 0, colCount = 0;
		for (const cell of cells) {
			rowCount = Math.max(rowCount, cell.row + 1);
			colCount = Math.max(colCount, cell.col + 1);
		}
		for (const at of this.rowSizes.keys())
			rowCount = Math.max(rowCount, at + 1);
		for (const at of this.colSizes.keys())
			colCount = Math.max(colCount, at + 1);
		for (const end of drawingEnds) {
			rowCount = Math.max(rowCount, end.row);
			colCount = Math.max(colCount, end.col);
		}
		/** the rows and the columns the sheet holds */
		this.rowCount = rowCount;
		this.colCount = colCount;
		/** …and those it has on the screen, the empty ones it is filled out with past them among them (fillSheet) */
		this.rows = rowCount;
		this.cols = colCount;
		/** @type {Map<string, SheetNode>} the cells, by `row:col` */
		this.byPlace = new Map(cells.map((cell) => [`${cell.row}:${cell.col}`, cell]));
		/** @type {Map<string, SheetNode>} the cell over each place, by `row:col` */
		this.cover = coverOf(cells);
		// A table draws a cell spanning rows whole: the rows drawn are grown over it (windowOf) — the first row of a cell
		// spanning into a row, the last row of one spanning out of it.
		/** @type {Map<number, number>} */
		this.spannedFrom = new Map();
		/** @type {Map<number, number>} */
		this.spannedTo = new Map();
		for (const cell of cells) {
			const span = cell.rowSpan ?? 1;
			if (span <= 1 || (cell.colSpan ?? 1) <= 0)
				continue;
			for (let row = cell.row; row < cell.row + span; row++) {
				this.spannedFrom.set(row, Math.min(this.spannedFrom.get(row) ?? row, cell.row));
				this.spannedTo.set(row, Math.max(this.spannedTo.get(row) ?? row, cell.row + span - 1));
			}
		}

		/** @type {Fold[]} */
		this.folds = foldsOf(sheet.rows?.groups ?? []).filter((fold) => fold.end < rowCount);
		this.folding = this.folds.length > 0;
		this.pane = this.folding ? this.folds.reduce((deepest, fold) => Math.max(deepest, fold.level), 0) * laneWidth + paneMargin : 0;
		// …its strip laid down the frame under the rows (form.css, .sheet-host), as the thin client's margin runs: past the
		// sheet's last row and beside rows not drawn yet (Max, 2026-12-18: "the strip with the groups always runs to the end")
		this.frame?.style.setProperty('--sheet-pane', `${this.pane}px`);
		/** 1 for a row a fold closed keeps away */
		this.hidden = new Uint8Array(rowCount);
		this.hide();
		/** @type {Map<number, Fold[]>} the folds that draw into each row's pane (drawPane) */
		this.foldsAt = new Map();
		const touch = (/** @type {number} */ row, /** @type {Fold} */ fold) => this.foldsAt.set(row, [...(this.foldsAt.get(row) ?? []), fold]);
		for (const fold of this.folds) {
			touch(fold.head, fold);
			for (let row = fold.start; row <= fold.end; row++)
				touch(row, fold);
		}
		const colFolds = foldsOf(sheet.cols?.groups ?? []).filter((fold) => fold.end < colCount);
		/** @type {Map<number, number>} each row's height as it was drawn last (measureRows) */
		this.measured = new Map();
		/** @type {number[]} where each row starts, its first at 0 (topOf) */
		this.tops = [0];
		/** the first row whose top is to be counted again */
		this.uncounted = 0;

		// A frozen column stays at its place from the left edge: the outline pane, the labels and the widths before it.
		this.frozenCols = sheet.freeze?.col ?? 0;
		this.labelsWidth = options.labels ? labelWidth : 0;
		/** @type {number[]} each column's left edge */
		this.lefts = [];
		/** the sheet's columns' width */
		this.width = 0;
		this.colgroup = document.createElement('colgroup');
		/** @type {HTMLTableColElement[]} the sheet's own columns — a fold of them takes them away (drawColFolds) */
		this.columns = [];
		if (this.folding)
			this.colgroup.append(columnOf(this.pane, 'fold'));
		this.colgroup.append(columnOf(this.labelsWidth, 'label'));
		for (let col = 0; col < colCount; col++) {
			this.lefts.push(this.pane + this.labelsWidth + this.width);
			const size = this.colSizes.get(col) ?? defaultWidth;
			const column = columnOf(size);
			// Its place, for a fold of columns to take it away (drawColFolds).
			column.dataset.col = String(col);
			this.colgroup.append(column);
			this.columns.push(column);
			this.width += size;
		}

		const table = document.createElement('table');
		this.table = table;
		grids.set(table, this);
		table.className = 'sheet';
		table.classList.toggle('bare', !options.labels);
		// As wide as what it holds: the pane's, the labels' column and the empty ones it is filled with widen it on the
		// screen — a fixed table is the wider of its width and its columns' — and are taken off on paper (form.css). The row
		// labels stand past the pane.
		table.style.width = `${this.width}px`;
		table.style.setProperty('--oes-sheet-pane', `${this.pane}px`);
		// Where the sheet ends among the columns it is filled out with (fillSheet): no text runs on past it (placeText).
		table.dataset.cols = String(colCount);
		const head = document.createElement('thead');
		/** the rows drawn past the head — those not frozen */
		this.body = document.createElement('tbody');
		// The rows above and below those drawn, a row each as high as they are, each in a group of its own: the rows drawn
		// are held in the frame without them (holdRows).
		this.above = spacerOf();
		this.below = spacerOf();
		table.append(this.colgroup, head, groupOf(this.above), this.body, groupOf(this.below));
		// A double click on a cell is the report's — a drill-down, a document opened.
		table.addEventListener('dblclick', (event) => {
			const cell = /** @type {HTMLElement} */ (event.target).closest('td[data-row]');
			if (cell instanceof HTMLTableCellElement)
				options.onCell(Number(cell.dataset.row) + 1, Number(cell.dataset.col) + 1);
		});

		// The columns' outline over their labels, as the rows' beside theirs (ibGrid::DrawColOutline): a lane a level, its
		// corner the panes' and the labels'.
		/** @type {HTMLTableCellElement[]} */
		const colPanes = [];
		/** @type {HTMLTableRowElement | null} */
		this.outline = null;
		if (colFolds.length > 0) {
			this.outline = document.createElement('tr');
			this.outline.className = 'col-folds';
			this.outline.style.height = `${colFolds.reduce((deepest, fold) => Math.max(deepest, fold.level), 0) * laneWidth + paneMargin}px`;
			if (this.folding)
				this.outline.append(paneOf());
			this.outline.append(labelOf());
			for (let col = 0; col < colCount; col++)
				colPanes.push(colPaneOf());
			this.outline.append(...colPanes);
			head.append(this.outline);
		}

		// The column labels lead the head, the corner over the row labels; the pane runs on beside them.
		this.labels = document.createElement('tr');
		this.labels.className = 'labels';
		if (this.folding)
			this.labels.append(paneOf());
		this.labels.append(labelOf());
		for (let col = 0; col < colCount; col++)
			this.labels.append(labelOf('col', col));
		head.append(this.labels);

		// A page starts at a row's print break, and is broken above it, where the desktop's grid draws its dashed line. The
		// list's largest is the sheet's end, its last row, and breaks nothing.
		this.breaks = new Set(sheet.rows?.breaks ?? []);
		this.breaks.delete([...this.breaks].reduce((last, at) => Math.max(last, at), -Infinity));

		// THE DRAWINGS OVER THE CELLS — each box in the cell its top left corner stands in (the merged cell over it, when it
		// is covered), lifted out of the cell's bounds (form.css, `anchored`): a box is not cut at the cell it starts in, and
		// it moves with the rows and columns under it as they grow. Across the columns its place is known from their widths;
		// down the rows from where they stand (placeDrawings), a row of automatic height being as high as its text. Drawn
		// with its cell, and its cell's row is drawn while the box is seen (windowOf).
		/** @type {Map<number, {box: HTMLElement, from: SheetNode, to: SheetNode, row: number, col: number, end: number}[]>}
		 *  the drawings, by the row of the cell each stands in — `end`, the last row it reaches */
		this.drawings = new Map();
		const leftOf = (/** @type {number} */ col) => {
			let left = 0;
			for (let at = 0; at < col; at++)
				left += this.colSizes.get(at) ?? defaultWidth;
			return left;
		};
		(sheet.drawings ?? []).forEach((drawing, at) => {
			// …what it shows, by its type: a picture (0, the one said by none), a line, a rectangle's ground — a type this page
			// does not know, its box alone
			const type = drawing.type ?? 0;
			const picture = type === pictureDrawing ? drawing.content ?? {} : {};
			const ground = type === rectangleDrawing ? colour(drawing.content?.background) : '';
			const bytes = bytesOf(picture.picture);
			const from = drawing.from ?? {}, to = drawing.to ?? {};
			const fromRow = from.row ?? 0, fromCol = from.col ?? 0;
			const spanning = this.cover.get(`${fromRow}:${fromCol}`);
			const row = spanning?.row ?? fromRow, col = spanning?.col ?? fromCol;
			const url = bytes !== undefined ? options.picture((picture.size ?? 0) === 0 ? stretched(bytes) : bytes) : '';
			const line = lineOf(drawing.border);
			if (url === '' && line === undefined && ground === '')
				return;
			// …the picture, and the line round the box, inside it — with no picture in it too, as a cell's edge is drawn
			const box = document.createElement(url !== '' ? 'img' : 'div');
			box.className = 'drawing';
			box.dataset.drawing = String(at);   // its place among the sheet's (drawingMover.js)
			if (box instanceof HTMLImageElement) {
				box.alt = drawing.name ?? '';
				box.src = url;
			}
			if (type === lineDrawing)
				box.append(drawnLine(drawing));
			else if (line !== undefined) {
				box.style.border = line;
				box.style.boxSizing = 'border-box';
			}
			box.style.background = ground;
			box.style.objectFit = pictureFits[picture.size ?? 0] ?? 'fill';
			if (picture.size === 2)
				box.style.objectPosition = 'left top';
			const left = leftOf(fromCol) + (from.colOffset ?? 0);
			box.style.left = `${left - leftOf(col)}px`;
			box.style.width = `${Math.max(0, leftOf(to.col ?? 0) + (to.colOffset ?? 0) - left)}px`;
			this.drawings.set(row, [...(this.drawings.get(row) ?? []), { box, from, to, row, col, end: drawingEnds[at].row - 1 }]);
		});

		/** @type {Map<number, HTMLTableRowElement>} the rows drawn */
		this.lines = new Map();
		/** @type {Map<number, HTMLTableCellElement[]>} …and their cells, by column */
		this.drawn = new Map();
		/** the rows frozen — in the head, drawn always; the body's rows follow */
		this.frozen = Math.min(sheet.freeze?.row ?? 0, rowCount);
		for (let row = 0; row < this.frozen; row++) {
			const line = this.drawRow(row);
			line.hidden = this.hidden[row] === 1;
			head.append(line);
		}
		/** the body's rows drawn, from the first to the last — none yet */
		this.first = this.frozen;
		this.last = this.frozen - 1;
		/** whether the rows drawn changed since fillSheet was last asked */
		this.redrawn = false;
		drawColFolds(colFolds, colPanes, this.colSizes, table, this.width, () => this.measureText([table]));
		if (this.frame === undefined)
			this.draw(this.frozen, this.rows - 1);
		else
			this.setSpacers();
		// …its texts measured once it is laid out — shown, shown again from a hidden tab — and the rows drawn, and the
		// drawings placed down them, whenever it changes its size: a row grown by its text moves those under it
		let laidOut = false;
		new ResizeObserver(() => {
			const shown = table.getClientRects().length > 0;
			if (shown && !laidOut)
				this.measureText([table]);
			laidOut = shown;
			if (shown)
				this.measureRows(this.lines.keys());
			this.placeDrawings();
			this.holdRows();
		}).observe(table);
	}

	/**
	 * The cell over a place — a cell spanning several, at its first — as it is read: its place, its span, its text as
	 * shown; an empty one inside the sheet; none past it.
	 * @param {number} row
	 * @param {number} col
	 * @returns {{row: number, col: number, rowSpan: number, colSpan: number, value: string} | undefined}
	 */
	cellAt(row, col) {
		if (row < 0 || col < 0 || row >= this.rows || col >= this.cols)
			return undefined;
		const cell = this.cover.get(`${row}:${col}`);
		if (cell === undefined)
			return { row, col, rowSpan: 1, colSpan: 1, value: '' };
		return { row: cell.row, col: cell.col, rowSpan: Math.max(1, cell.rowSpan ?? 1), colSpan: Math.max(1, cell.colSpan ?? 1),
			value: String(cell.value ?? '') };
	}

	/** Whether a row is seen — no fold closed keeps it away. @param {number} row */
	isRowShown(row) {
		return this.hidden[row] !== 1;
	}

	/** Whether a column is seen — no fold closed keeps it away (drawColFolds). @param {number} col */
	isColShown(col) {
		return this.columns[col]?.classList.contains('folded') !== true;
	}

	/**
	 * The cell drawn over a place; none while its row is not drawn.
	 * @param {number} row
	 * @param {number} col
	 * @returns {HTMLTableCellElement | undefined}
	 */
	drawnAt(row, col) {
		const cell = this.cover.get(`${row}:${col}`);
		return this.drawn.get(cell?.row ?? row)?.[cell?.col ?? col];
	}

	/**
	 * A cell brought into view clear of the labels and the frozen rows, which stand over the top of the frame, and of the
	 * outline and the row labels at its left, as far as the corner's right edge — a cell whose row is not drawn scrolled
	 * to where its row stands as far as it is known, and drawn, first.
	 * @param {number} row
	 * @param {number} col
	 */
	makeCellVisible(row, col) {
		const frame = this.frame;
		const head = this.table.tHead;
		const cell = this.cellAt(row, col);
		if (frame !== undefined && cell !== undefined && cell.row >= this.frozen && this.isRowShown(cell.row)
			&& this.drawnAt(row, col) === undefined) {
			const top = frame.scrollTop - this.viewOf().top + this.topOf(cell.row) - this.topOf(this.frozen);
			const bottom = top + this.heightOf(cell.row);
			const covered = head?.offsetHeight ?? 0;
			if (top - covered < frame.scrollTop)
				frame.scrollTop = top - covered;
			else if (bottom > frame.scrollTop + frame.clientHeight)
				frame.scrollTop = bottom - frame.clientHeight;
			this.fill(0);
		}
		const element = this.drawnAt(row, col);
		if (element === undefined)
			return;
		if (frame !== undefined) {
			const corner = /** @type {HTMLElement | null | undefined} */ (head?.rows[0]?.querySelector('th.label:not([data-col])'));
			frame.style.scrollPaddingTop = `${head?.offsetHeight ?? 0}px`;
			frame.style.scrollPaddingLeft = `${corner ? corner.offsetLeft + corner.offsetWidth : 0}px`;
		}
		element.scrollIntoView({ block: 'nearest', inline: 'nearest' });
		if (frame !== undefined)
			this.fill(0);
	}

	/**
	 * The rows drawn to what the frame shows (fillSheet): filled out past the sheet's end first, then drawn again as long
	 * as what is drawn does not cover what is seen and `ahead` past it — a row measured otherwise than it was known moves
	 * those under it — and while it is six frames high and more: printed whole, or a fold opened over it.
	 * @param {number} ahead
	 */
	fill(ahead) {
		if (this.table.getClientRects().length === 0)
			return;
		if (this.frame === undefined) {
			this.draw(this.frozen, this.rows - 1);
			return;
		}
		this.grow(ahead);
		this.holdRows();
		for (let pass = 0; pass < 3; pass++) {
			const view = this.viewOf();
			// ⭐ DRAWN AGAIN AS WHAT IS SEEN MOVES, `ahead` of it kept drawn both ways: the screen scrolls before the page
			// hears of it, and rows drawn only once what is seen had run past them stood blank on the way (Max, 2026-12-18:
			// "you see the boxes load in"). A row the scroll brings is drawn, one it takes away let go of.
			const kept = view.height * ahead;
			if (this.first <= this.rowAt(view.top - kept) && this.rowAt(view.bottom + kept) <= this.last
				&& this.topOf(this.last + 1) - this.topOf(this.first) <= view.height * 6)
				return;
			const [first, last] = this.windowOf(view.top - view.height * ahead, view.bottom + view.height * ahead);
			if (first === this.first && last === this.last)
				return;
			// …what is seen kept where it is seen: the row at the frame's top stays there, however high the rows drawn over it
			// turn out (form.css, overflow-anchor)
			const anchor = this.lines.get(this.rowAt(view.top));
			const before = anchor?.getBoundingClientRect().top ?? 0;
			this.draw(first, last);
			this.holdRows();
			if (anchor?.isConnected)
				this.frame.scrollTop += anchor.getBoundingClientRect().top - before;
		}
	}

	/**
	 * Empty rows and columns past the sheet's end, until it covers what its frame shows — `ahead` of a frame past it along
	 * the way it is scrolled — and one of each more: a column a cell more in each row drawn, a row one more to draw.
	 * @param {number} ahead
	 */
	grow(ahead) {
		const { scrollLeft, scrollTop, clientWidth, clientHeight } = /** @type {HTMLElement} */ (this.frame);
		const cols = Math.max(0, Math.ceil((scrollLeft + clientWidth * (1 + (scrollLeft > 0 ? ahead : 0)) + defaultWidth
			- this.table.offsetWidth) / defaultWidth));
		const rows = Math.max(0, Math.ceil((scrollTop + clientHeight * (1 + (scrollTop > 0 ? ahead : 0)) + defaultHeight
			- this.table.offsetHeight) / defaultHeight));
		if (cols > 0) {
			const end = this.cols;
			this.cols += cols;
			for (let col = end; col < this.cols; col++) {
				this.colgroup.append(columnOf(defaultWidth, 'filler'));
				this.outline?.append(colPaneOf());
				this.labels.append(labelOf('col', col));
			}
			for (const [row, line] of this.lines) {
				// A text at the old edge runs on over the empty cells now beside it.
				const last = line.lastElementChild;
				if (last instanceof HTMLTableCellElement && last.dataset.col !== undefined
					&& Number(last.dataset.col) + last.colSpan === end)
					this.placeText(last);
				const cells = /** @type {HTMLTableCellElement[]} */ (this.drawn.get(row));
				for (let col = end; col < this.cols; col++) {
					const element = /** @type {HTMLTableCellElement} */ (this.drawCell(row, col, line.style.height !== ''));
					line.append(element);
					cells[col] = element;
				}
			}
			this.redrawn = true;
		}
		if (rows > 0) {
			this.uncounted = Math.min(this.uncounted, this.rows);
			this.rows += rows;
			this.setSpacers();
		}
	}

	/**
	 * The body's rows from the first to the last drawn, but those a fold keeps away, and no others: a row drawn already
	 * kept, any other taken out — the focus in it handed to the frame first, so a text being typed in it is taken as
	 * leaving its field takes it (cellEditor.js) — and each not drawn yet drawn in its place, measured once laid out.
	 * @param {number} first
	 * @param {number} last
	 */
	draw(first, last) {
		for (const [row, line] of this.lines) {
			if (row < this.frozen || (row >= first && row <= last && this.hidden[row] !== 1))
				continue;
			if (line.contains(document.activeElement))
				this.frame?.focus({ preventScroll: true });
			line.remove();
			this.lines.delete(row);
			this.drawn.delete(row);
			this.redrawn = true;
		}
		/** @type {number[]} */
		const come = [];
		/** @type {HTMLTableRowElement | undefined} */
		let at;
		for (let row = first; row <= last; row++) {
			if (this.hidden[row] === 1)
				continue;
			let line = this.lines.get(row);
			if (line === undefined) {
				line = this.drawRow(row);
				if (at === undefined)
					this.body.prepend(line);
				else
					at.after(line);
				come.push(row);
			}
			at = line;
		}
		this.first = first;
		this.last = last;
		this.setSpacers();
		if (come.length === 0)
			return;
		this.redrawn = true;
		if (this.table.getClientRects().length === 0)
			return;
		this.measureText(come.map((row) => /** @type {HTMLTableRowElement} */ (this.lines.get(row))));
		this.measureRows(come);
		this.placeDrawings();
	}

	/** A row drawn — its pane, its label, its cells and the drawings standing in them. @param {number} row */
	drawRow(row) {
		const line = document.createElement('tr');
		const height = this.rowSizes.get(row);
		if (height !== undefined)
			line.style.height = `${height}px`;
		line.classList.toggle('page-break', this.breaks.has(row));
		line.classList.toggle('filler', row >= this.rowCount);
		if (this.folding)
			line.append(this.drawPane(row));
		line.append(labelOf('row', row));
		/** @type {HTMLTableCellElement[]} */
		const cells = [];
		for (let col = 0; col < this.cols; col++) {
			const element = this.drawCell(row, col, height !== undefined);
			if (element === undefined)
				continue;
			line.append(element);
			cells[col] = element;
		}
		for (const { box, col } of this.drawings.get(row) ?? []) {
			const cell = cells[col];
			if (cell === undefined)
				continue;
			// …from the cell's corner, its lines with it: a box placed in a cell stands inside them, and a cell at the
			// sheet's top or left edge draws one there (linesOf). Read from the line as written, its width first
			// (lineOf): a line written with a var() leaves its width unread (borderTopWidth is '').
			box.style.marginTop = `${-(parseFloat(cell.style.borderTop) || 0)}px`;
			box.style.marginLeft = `${-(parseFloat(cell.style.borderLeft) || 0)}px`;
			cell.classList.add('anchored');
			cell.append(box);
		}
		this.lines.set(row, line);
		this.drawn.set(row, cells);
		return line;
	}

	/**
	 * A place's cell drawn, its lines and its text's placement with it; none for a place a cell spanning it covers.
	 * @param {number} row
	 * @param {number} col
	 * @param {boolean} sized its row has a height of its own
	 */
	drawCell(row, col, sized) {
		const cell = this.byPlace.get(`${row}:${col}`);
		if ((cell?.rowSpan ?? 1) <= 0 || (cell?.colSpan ?? 1) <= 0)
			return undefined;
		const element = cellOf(cell, row, col, sized);
		for (const [side, line] of Object.entries(linesOf(cell, row, col, this.cover, this.options.gridLines))) {
			if (line !== undefined)
				element.style[`border${side}`] = line;
		}
		if ((cell?.acrossCols ?? 0) > 0) {
			// ⭐ ACROSS ITS RUN (ibSpreadsheetDescription::GetCellAcrossCols, counted by the server): the text placed in a
			// box as wide as the cell and the columns of its run, aligned and broken in it as the cell says — as the
			// desktop's grid draws it (ibGridCellStringRenderer::Draw). Broken where its row follows its text (fitOf).
			let width = 0;
			for (let at = col; at < col + Math.max(1, cell.colSpan ?? 1) + cell.acrossCols; at++)
				width += this.colSizes.get(at) ?? defaultWidth;
			const text = document.createElement('span');
			text.className = 'run';
			text.textContent = element.textContent;
			text.style.width = `${width - acrossPadding}px`;
			element.replaceChildren(text);
			element.classList.add('across');
			element.classList.toggle('wraps', element.dataset.fit === 'wrap' || element.dataset.fit === 'auto');
		}
		else if (row < this.rowCount && col < this.colCount) {
			this.placeText(element);
		}
		if (col < this.frozenCols) {
			element.classList.add('frozen');
			element.style.left = `${this.lefts[col]}px`;
		}
		return element;
	}

	/**
	 * THE OUTLINE, as the thin client's pane draws it (ibGrid::DrawRowOutline) — a row's part of it: in its level's lane, a
	 * chevron on the row that opens a fold — open, it points down — and, while open, its rail from under the chevron down
	 * to the fold's last row and a tick from there to the pane's edge. A chevron pressed folds its rows away or brings them
	 * back, but for those a fold of their own keeps closed (turn); a marker on a row folded away goes with it.
	 * @param {number} row
	 */
	drawPane(row) {
		const pane = paneOf();
		for (const fold of this.foldsAt.get(row) ?? []) {
			const lane = (fold.level - 1) * laneWidth;
			const size = Math.max(markerMin, Math.min(laneWidth - markerInset * 2,
				(this.rowSizes.get(fold.head) ?? defaultHeight) - markerInset * 2, markerMax));
			const x = lane + Math.floor((laneWidth - size) / 2);
			const railX = x + Math.floor(size / 2);
			if (row === fold.head) {
				const button = markerOf(fold, size, () => this.turn());
				button.style.left = `${x}px`;
				button.style.top = `calc(50% - ${size / 2}px)`;
				const stem = railOf(railX);
				stem.style.top = `calc(50% + ${Math.ceil(size / 2)}px)`;
				pane.append(button, stem);
			}
			else if (row < fold.end) {
				pane.append(railOf(railX));
			}
			else {
				const tick = document.createElement('span');
				tick.className = 'tick';
				tick.style.left = `${railX}px`;
				pane.append(railOf(railX), tick);
			}
		}
		return pane;
	}

	/**
	 * A fold turned: the frozen rows it keeps away hidden, those it brings back shown and measured; the body's rows drawn
	 * again for what the frame shows now — every row, with no frame.
	 */
	turn() {
		this.hide();
		this.uncounted = 0;
		/** @type {HTMLTableRowElement[]} */
		const shown = [];
		for (const [row, line] of this.lines) {
			if (row >= this.frozen || line.hidden === (this.hidden[row] === 1))
				continue;
			line.hidden = !line.hidden;
			if (!line.hidden)
				shown.push(line);
		}
		this.measureText(shown);
		if (this.frame === undefined) {
			this.draw(this.frozen, this.rows - 1);
			return;
		}
		const view = this.viewOf();
		this.draw(...this.windowOf(view.top, view.bottom));
		this.holdRows();
	}

	/** The rows the folds closed now keep away. */
	hide() {
		this.hidden.fill(0);
		for (const fold of this.folds) {
			if (fold.collapsed)
				this.hidden.fill(1, fold.start, fold.end + 1);
		}
	}

	/**
	 * A masked text is measured once it is laid out — shown, shown again from a hidden tab — and as a fold brings its rows
	 * or columns back (maskText); so is a text free to run on that is to be weighed against the room it has (placeText): the rows as
	 * they are drawn, the whole sheet drawn as it is first laid out. Not as it is filled out with empty columns
	 * (fillSheet): they change no cell's width, and a sheet of thousands of rows measured whole at each was most of a
	 * second a scroll at its end (2026-12-11). A face the server holds (fonts/fonts.css) is fetched once a cell is drawn
	 * in it, and is measured in the one standing in for it until then: measured again once it is here.
	 * @param {Element[]} lines rows drawn, or the table
	 */
	measureText(lines) {
		for (const line of lines) {
			line.querySelectorAll('td[data-fit="mask"]').forEach(maskText);
			line.querySelectorAll('td[data-weighed]').forEach((cell) =>
				this.placeText(/** @type {HTMLTableCellElement} */ (cell)));
		}
		if (document.fonts.status === 'loading')
			document.fonts.ready.then(() => this.measureText([this.table]));
	}

	/**
	 * Where a cell's text wider than the cell goes, by its fit (fitOf) and the cells beside it — as the desktop's grid places
	 * it (ibSpreadsheetDescription::IsCellWrapped, GetCellOverflowCols): over them while they are empty, on the side its
	 * alignment leaves free — after it aligned left (`spills`), before it aligned right, both ways centred (`runs`) — onto
	 * further lines at the cell's width (`wraps`), or cut at the cell's edge. Auto that reaches the sheet's end, its last
	 * column or its first, and is wider than the room there breaks instead, as beside a cell taken: past it there is no
	 * paper. That is weighed once the cell is in the page, its fonts known (measureText); before, it runs on.
	 * @param {HTMLTableCellElement} element
	 */
	placeText(element) {
		// a cell across selection is placed in its run's box (drawCell), whatever is beside it
		if (element.classList.contains('across'))
			return;
		const fit = element.dataset.fit;
		const auto = fit === 'auto';
		const runsAfter = element.style.textAlign !== 'right';
		const runsBefore = element.style.textAlign !== '';
		const col = Number(element.dataset.col);
		const end = col + element.colSpan;
		let { before, after } = auto || fit === 'run' ? this.overflowColsOf(element, false) : { before: 0, after: 0 };
		// …Auto breaks with either side it runs to taken; cut in a row of its own height, it runs on where it can
		let runs = auto ? (!runsAfter || after > 0) && (!runsBefore || before > 0) : before > 0 || after > 0;
		const toEnd = auto && runsAfter && end + after >= this.colCount;
		// …an empty one, the empty cells the sheet is filled out with among them (fillSheet), has nothing to measure
		const weighed = runs && (toEnd || runsBefore) && element.textContent !== '';
		let over = 0;
		if (weighed && element.isConnected) {
			over = this.overWidthOf(element);
			if (over > 0 && runsBefore)
				before = this.overflowColsOf(element, true).before;
			if ((toEnd && over > this.widthOf(end, this.colCount))
				|| (auto && runsBefore && (before === 0 || before === col) && over > this.widthOf(col - before, col)))
				runs = false;
		}
		element.toggleAttribute('data-weighed', weighed);
		element.classList.toggle('spills', runs && !runsBefore);
		element.classList.toggle('runs', runs && runsBefore && over > 0);
		element.classList.toggle('wraps', fit === 'wrap' || (auto && !runs));

		if (!element.classList.contains('runs')) {
			if (element.querySelector(':scope > .run') !== null)
				setText(element, document.createTextNode(element.textContent ?? ''));
			return;
		}
		// THE TEXT IN A BOX OVER THE COLUMNS IT MAY COVER, cut at its ends, and in it where the cell aligns it: no overflow lets
		// a text out to the left. The box takes no more of the line than the cell has — its margins give the columns back.
		const style = getComputedStyle(element);
		const room = this.widthOf(col, end) - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight)
			- parseFloat(style.borderLeftWidth) - parseFloat(style.borderRightWidth);
		const beforeWidth = this.widthOf(col - before, col);
		const afterWidth = this.widthOf(end, end + after);
		const spare = room - (textWidth(element) - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight));
		const text = document.createElement('span');
		text.textContent = element.textContent;
		text.style.textAlign = element.style.textAlign;
		text.style.marginLeft = `${beforeWidth + (runsAfter ? spare / 2 : spare)}px`;
		const box = document.createElement('span');
		box.className = 'run';
		box.style.width = `${beforeWidth + room + afterWidth}px`;
		box.style.marginLeft = `${-beforeWidth}px`;
		box.style.marginRight = `${-afterWidth}px`;
		box.append(text);
		setText(element, box);
	}

	/**
	 * How many columns before a cell and after it its text may run on over: those empty in every row it spans, on the sides
	 * it runs to — a place under a block answered by the block (ibSpreadsheetDescription::GetCellOverflowCols).
	 * @param {HTMLTableCellElement} element
	 * @param {boolean} shared less, before it, the columns the text of the cell they end at runs on over: where two texts
	 *   meet, the one on the left has them as far as it reaches
	 */
	overflowColsOf(element, shared) {
		const row = Number(element.dataset.row);
		const col = Number(element.dataset.col);
		const end = col + element.colSpan;
		let before = element.style.textAlign !== '' ? col : 0;
		let after = element.style.textAlign !== 'right' ? this.cols - end : 0;
		const taken = (/** @type {number} */ line, /** @type {number} */ at) => (this.cover.get(`${line}:${at}`)?.value ?? '') !== '';
		for (let line = row; line < row + element.rowSpan; line++) {
			for (let at = 0; at < after; at++) {
				if (taken(line, end + at))
					after = at;
			}
			for (let at = 0; at < before; at++) {
				if (taken(line, col - 1 - at))
					before = shared ? Math.max(0, at - this.reachOf(line, col - 1 - at)) : at;
			}
		}
		return { before, after };
	}

	/** The columns after the cell over a place its text reaches over, as it is placed. @param {number} row @param {number} col */
	reachOf(row, col) {
		const across = this.cover.get(`${row}:${col}`)?.acrossCols ?? 0;
		const element = this.drawnAt(row, col);
		if (across > 0 || element === undefined)
			return across;
		if (element.style.textAlign === 'right' || !(element.classList.contains('spills') || element.classList.contains('runs')))
			return 0;
		const { after } = this.overflowColsOf(element, false);
		const end = Number(element.dataset.col) + element.colSpan;
		let reach = 0;
		for (let over = this.overWidthOf(element); over > 0 && reach < after; reach++)
			over -= this.widthOf(end + reach, end + reach + 1);
		return reach;
	}

	/**
	 * How far a cell's text drawn as it stands goes past the cell on a side it runs to — half of what is over for a centred
	 * one; none or less, it fits.
	 * @param {HTMLTableCellElement} element
	 */
	overWidthOf(element) {
		const col = Number(element.dataset.col);
		const over = textWidth(element) - this.widthOf(col, col + element.colSpan);
		return element.style.textAlign === 'center' ? over / 2 : over;
	}

	/** The width of the columns from one up to another, those a fold keeps away none. @param {number} from @param {number} to */
	widthOf(from, to) {
		let width = 0;
		for (let col = from; col < to; col++)
			width += this.isColShown(col) ? this.colSizes.get(col) ?? defaultWidth : 0;
		return width;
	}

	/**
	 * The width a column's texts take, each as it is drawn — a cell spanning others is theirs as well, and sets no width; a
	 * column with no text is as wide as one with no width of its own (ibSpreadsheetColWidth).
	 * @param {number} col
	 */
	contentWidth(col) {
		let width = 0;
		const line = document.createElement('tr');
		this.body.append(line);
		for (const cell of this.byPlace.values()) {
			if (cell.col !== col || (cell.colSpan ?? 1) !== 1 || String(cell.value ?? '') === '')
				continue;
			const drawn = this.drawnAt(cell.row, col);
			if (drawn === undefined)
				line.replaceChildren(cellOf(cell, cell.row, col, true));
			width = Math.max(width, textWidth(drawn ?? line.children[0]));
		}
		line.remove();
		return width > 0 ? Math.ceil(width) + 1 : defaultWidth;
	}

	/** The rows drawn measured as they stand — a row of automatic height as high as its text. @param {Iterable<number>} rows */
	measureRows(rows) {
		for (const row of rows) {
			const height = this.lines.get(row)?.getBoundingClientRect().height ?? 0;
			if (height > 0 && height !== this.measured.get(row)) {
				this.measured.set(row, height);
				this.uncounted = Math.min(this.uncounted, row);
			}
		}
	}

	/**
	 * The drawings drawn placed down the rows, from where the rows stand: the box's top and bottom are its corners' rows'
	 * tops and their offsets.
	 */
	placeDrawings() {
		for (const drawings of this.drawings.values()) {
			for (const { box, from, to, row } of drawings) {
				if (!box.isConnected)
					continue;
				const start = this.topOf(from.row ?? 0) + (from.rowOffset ?? 0);
				box.style.top = `${start - this.topOf(row)}px`;
				box.style.height = `${Math.max(0, this.topOf(to.row ?? 0) + (to.rowOffset ?? 0) - start)}px`;
			}
		}
	}

	/** The rows above and below those drawn standing in for them, as high as they are. */
	setSpacers() {
		const base = this.topOf(this.frozen);
		const drawn = this.first <= this.last;
		const above = drawn ? this.topOf(this.first) - base : 0;
		const below = this.topOf(this.rows) - (drawn ? this.topOf(this.last + 1) : base);
		for (const [line, height] of /** @type {[HTMLTableRowElement, number][]} */ ([[this.above, above], [this.below, below]])) {
			line.hidden = height <= 0;
			line.style.height = `${height}px`;
		}
	}

	/**
	 * The rows drawn held in the frame: they scroll with the sheet as far as they cover what is seen, and past their last
	 * one it stays at the frame's bottom, past their first one it stays under the head (form.css, `tbody`). Said again
	 * whenever they, or the frame, change their height.
	 */
	holdRows() {
		if (this.frame === undefined || this.table.getClientRects().length === 0)
			return;
		const over = this.frame.clientHeight - this.body.offsetHeight;
		this.body.style.top = `${over}px`;
		this.body.style.bottom = `${over - (this.table.tHead?.offsetHeight ?? 0)}px`;
	}

	/** A row's height: as it was drawn last, else its own, else the sheet's — none while a fold keeps it away. @param {number} row */
	heightOf(row) {
		return this.hidden[row] === 1 ? 0 : this.measured.get(row) ?? this.rowSizes.get(row) ?? defaultHeight;
	}

	/**
	 * Where a drawing's corner stands, from the sheet's first cell.
	 * @param {SheetNode} anchor {row, col, rowOffset, colOffset}
	 */
	pointOf({ row = 0, col = 0, rowOffset = 0, colOffset = 0 }) {
		return { x: this.widthOf(0, col) + colOffset, y: this.topOf(row) + rowOffset };
	}

	/**
	 * …and the corner that stands there.
	 * @param {number} x
	 * @param {number} y
	 */
	anchorAt(x, y) {
		let col = 0, row = 0;
		while (col < this.cols && this.widthOf(0, col + 1) <= x)
			col++;
		while (row < this.rows && this.topOf(row + 1) <= y)
			row++;
		return { row, col, rowOffset: Math.round(y - this.topOf(row)), colOffset: Math.round(x - this.widthOf(0, col)) };
	}

	/** Where a row starts, down from the sheet's first: the heights of the rows before it. @param {number} row */
	topOf(row) {
		for (let at = this.uncounted; at < this.rows; at++)
			this.tops[at + 1] = this.tops[at] + this.heightOf(at);
		this.uncounted = this.rows;
		return this.tops[Math.min(row, this.rows)] + Math.max(0, row - this.rows) * defaultHeight;
	}

	/** The body's row a point stands in, down from the body's top — its first above it, its last past its end. @param {number} y */
	rowAt(y) {
		const base = this.topOf(this.frozen);
		let low = this.frozen;
		let high = Math.max(this.frozen, this.rows - 1);
		while (low < high) {
			const middle = (low + high) >> 1;
			if (this.tops[middle + 1] - base > y)
				high = middle;
			else
				low = middle + 1;
		}
		return low;
	}

	/**
	 * The body's rows to draw for what is seen from one point down it to another: those it crosses, grown over each cell
	 * spanning out of them — a table draws a cell whole — and to the row of each drawing over them, drawn in its cell.
	 * @param {number} from
	 * @param {number} to
	 * @returns {[number, number]}
	 */
	windowOf(from, to) {
		let first = this.rowAt(from);
		let last = Math.min(this.rowAt(to), this.rows - 1);
		for (let grown = true; grown;) {
			let up = this.spannedFrom.get(first) ?? first;
			for (const drawings of this.drawings.values()) {
				for (const drawing of drawings) {
					if (drawing.row < first && drawing.end >= first)
						up = Math.min(up, drawing.row);
				}
			}
			up = Math.max(up, this.frozen);
			const down = Math.min(this.spannedTo.get(last) ?? last, this.rows - 1);
			grown = up < first || down > last;
			first = up;
			last = down;
		}
		return [first, last];
	}

	/** What the frame shows of the body, down from the body's top, and how high it is. */
	viewOf() {
		const frame = /** @type {HTMLElement} */ (this.frame);
		// …the body's top is under the table's head: the rows drawn may be held elsewhere (holdRows)
		const top = frame.getBoundingClientRect().top + frame.clientTop - this.table.getBoundingClientRect().top
			- (this.table.tHead?.offsetHeight ?? 0);
		return { top, bottom: top + frame.clientHeight, height: frame.clientHeight };
	}
}

/**
 * A label of the strips round the sheet — a row's number down the left, a column's along the top, both from 1 as the
 * thin client's grid numbers them (ibGridEditor::GetRowLabelValue, GetColLabelValue); the corner, with neither. Its
 * place says which row or column a press on it takes (selection.js).
 * @param {'row' | 'col'} [axis]
 * @param {number} [at]
 */
function labelOf(axis, at) {
	const label = document.createElement('th');
	label.className = 'label';
	if (axis !== undefined && at !== undefined) {
		label.dataset[axis] = String(at);
		label.textContent = String(at + 1);
	}
	return label;
}

/** A row standing in for the rows above or below those drawn, as high as they are (SheetGrid.setSpacers). */
function spacerOf() {
	const line = document.createElement('tr');
	line.className = 'spacer';
	line.append(document.createElement('td'));
	return line;
}

/** A group of the table's rows. @param {...HTMLTableRowElement} lines */
function groupOf(...lines) {
	const group = document.createElement('tbody');
	group.append(...lines);
	return group;
}

/**
 * @param {SheetNode | undefined} cell
 * @param {number} row
 * @param {number} col
 * @param {boolean} sized its row has a height of its own
 */
function cellOf(cell, row, col, sized) {
	const element = document.createElement('td');
	// Its place, for the cells taken (selection.js) and the report's double click.
	element.dataset.row = String(row);
	element.dataset.col = String(col);
	// …and how its text is placed, an empty cell's too: a text typed into it is placed as it says (setCellText).
	element.dataset.fit = fitOf(cell, sized);
	if (cell === undefined)
		return element;
	element.textContent = cell.value ?? '';
	if ((cell.rowSpan ?? 1) > 1)
		element.rowSpan = cell.rowSpan;
	if ((cell.colSpan ?? 1) > 1)
		element.colSpan = cell.colSpan;
	applyFont(element, cell.font);
	// What it does not name is the sheet's, the same in every theme: nothing to pair with the theme's.
	element.style.color = colour(cell.textColour);
	element.style.backgroundColor = colour(cell.background);
	const horizontal = cell.alignHorz ?? 0;
	element.style.textAlign = (horizontal & alignRight) !== 0 ? 'right'
		: (horizontal & alignCentreHorizontal) !== 0 ? 'center' : '';
	const vertical = cell.alignVert ?? 0;
	element.style.verticalAlign = (vertical & alignCentreVertical) !== 0 ? 'middle'
		: (vertical & alignBottom) !== 0 ? 'bottom' : '';
	// A cell a report fills with a value it can decode on a double click; one that is not to be typed into.
	element.classList.toggle('decoded', Boolean(cell.parameter));
	element.classList.toggle('read-only', cell.readOnly === true);
	return element;
}

/**
 * How a cell's text wider than the cell is placed — its `fit` (ibSpreadsheetCellDescription::ibFitMode), Auto when it
 * names none: `wrap`, onto further lines; `auto`, over the empty cells beside it, else onto further lines — Auto where
 * the row's height follows its text: the row has none of its own, the cell is one row high and its text level
 * (ibSpreadsheetDescription::IsCellWrapped); `run`, Auto anywhere else — over the empty cells beside it, else cut;
 * `mask`, shown as `#` where it is wider (maskText); `cut`, Clip and the ellipses.
 * @param {SheetNode | undefined} cell
 * @param {boolean} sized its row has a height of its own
 */
function fitOf(cell, sized) {
	const fit = cell?.fit ?? fitAuto;
	if (fit === fitWrap)
		return 'wrap';
	if (fit === fitMask)
		return 'mask';
	if (fit !== fitAuto && fit !== fitUnset)
		return 'cut';
	return sized || (cell?.rowSpan ?? 1) > 1 || cell?.orient === orientVertical ? 'run' : 'auto';
}

/**
 * A cell's text put in place of the one it holds, whatever holds it — the cell itself or its run's box; what else stands in
 * the cell, a drawing's box, stays.
 * @param {HTMLTableCellElement} element
 * @param {Node} text
 */
function setText(element, text) {
	const held = element.querySelector(':scope > .run') ?? [...element.childNodes].find((node) => node instanceof Text);
	if (held !== undefined)
		held.replaceWith(text);
	else
		element.prepend(text);
}

/** @type {CanvasRenderingContext2D | null} */
let measure = null;

/**
 * The width a cell's text takes drawn as it stands — its widest line and the cell's padding (ibSpreadsheetTextWidth).
 * @param {Element} element
 */
function textWidth(element) {
	const style = getComputedStyle(element);
	measure ??= document.createElement('canvas').getContext('2d');
	if (measure === null)
		return 0;
	measure.font = `${style.fontStyle} ${style.fontWeight} ${style.fontSize} ${style.fontFamily}`;
	const widest = Math.max(...(element.textContent ?? '').split('\n').map((line) => measure?.measureText(line).width ?? 0));
	return widest + parseFloat(style.paddingLeft) + parseFloat(style.paddingRight);
}

/**
 * A masked cell's text, where it is wider than the cell, shown as the `#` that fit in its place — one at least — as
 * the desktop's grid shows it (ibGrid::MaskTextLine). The text stays the cell's: what is copied, found, summed or
 * edited reads it (selection.js, cellEditor.js); the `#` are drawn over it (form.css, `masked`).
 * @param {Element} element
 */
function maskText(element) {
	element.classList.remove('masked');
	if (element.textContent === '' || element.scrollWidth <= element.clientWidth)
		return;
	const style = getComputedStyle(element);
	measure ??= document.createElement('canvas').getContext('2d');
	if (measure === null)
		return;
	measure.font = `${style.fontStyle} ${style.fontWeight} ${style.fontSize} ${style.fontFamily}`;
	const room = element.clientWidth - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight);
	const hash = measure.measureText('#').width || 1;
	/** @type {HTMLElement} */ (element).dataset.mask = '#'.repeat(Math.max(1, Math.floor(room / hash)));
	/** @type {HTMLElement} */ (element).style.setProperty('--oes-mask-size', style.fontSize);
	element.classList.add('masked');
}

/**
 * A cell's text changed where it stands, and in the sheet as it is read (SheetGrid.cellAt): copied, found and summed as
 * typed, and drawn so again. The texts of its rows are placed again, from the first (placeText): one before it or after it
 * runs on over this one no longer, or again once it is empty, and takes from the next what it runs on over.
 * @param {HTMLTableCellElement} cell
 * @param {string} text
 */
export function setCellText(cell, text) {
	// …in its run's box, for a cell across selection (SheetGrid.drawCell)
	if (cell.classList.contains('across'))
		/** @type {Element} */ (cell.querySelector(':scope > .run')).textContent = text;
	else
		setText(cell, document.createTextNode(text));
	if (cell.dataset.fit === 'mask')
		maskText(cell);
	const table = cell.closest('table');
	const grid = table !== null ? grids.get(table) : undefined;
	if (grid === undefined)
		return;
	const place = `${cell.dataset.row}:${cell.dataset.col}`;
	const written = grid.cover.get(place);
	if (written !== undefined) {
		written.value = text;
	}
	else {
		const made = { row: Number(cell.dataset.row), col: Number(cell.dataset.col), value: text };
		grid.byPlace.set(place, made);
		grid.cover.set(place, made);
	}
	const row = Number(cell.dataset.row);
	/** @type {Set<HTMLTableCellElement>} */
	const beside = new Set();
	for (let line = row; line < row + cell.rowSpan; line++) {
		for (let col = 0; col < grid.cols; col++) {
			const element = grid.drawnAt(line, col);
			if (element !== undefined)
				beside.add(element);
		}
	}
	beside.forEach((element) => grid.placeText(element));
}

/**
 * The lines a cell draws. ONE LINE BETWEEN TWO CELLS, drawn once: the desktop's grid draws on the line two cells share
 * the border either of them names, and the table here keeps its cells' borders apart (collapsed, Chromium paints the
 * rows scrolled under a frozen head over it). So a cell draws its right and its bottom — its own border there, else the
 * one the cell beyond names, else the grid's — and its top and its left only at the sheet's edge. The folds' column is
 * a margin, as the desktop's: it draws none.
 * @param {SheetNode | undefined} cell
 * @param {number} row
 * @param {number} col
 * @param {Map<string, SheetNode>} cover
 * @param {boolean} gridLines
 */
function linesOf(cell, row, col, cover, gridLines) {
	const grid = gridLines ? '1px solid var(--oes-sheet-rule)' : undefined;
	const below = row + Math.max(1, cell?.rowSpan ?? 1);
	const beyond = col + Math.max(1, cell?.colSpan ?? 1);
	return {
		Top: row === 0 ? lineOf(cell?.top) ?? grid : undefined,
		Left: col === 0 ? lineOf(cell?.left) ?? grid : undefined,
		Right: lineOf(cell?.right) ?? lineOf(cover.get(`${row}:${beyond}`)?.left) ?? grid,
		Bottom: lineOf(cell?.bottom) ?? lineOf(cover.get(`${below}:${col}`)?.top) ?? grid,
	};
}

// A line's dashes, by its pen's style, in widths of the pen; none for one drawn whole.
const penDashes = { 101: '1 2', 102: '8 4', 103: '4 3', 104: '4 3 1 3' };

/** A line over the cells (ibDrawingType_Line), across its box from corner to corner in the box's pen. @param {SheetNode} drawing */
function drawnLine(drawing) {
	const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
	const line = document.createElementNS('http://www.w3.org/2000/svg', 'line');
	const rising = drawing.content?.rising === true;
	const width = drawing.border?.width ?? 1;
	const attributes = { x1: '0', y1: rising ? '100%' : '0', x2: '100%', y2: rising ? '0' : '100%',
		stroke: colour(drawing.border?.colour) || 'currentColor', 'stroke-width': String(width) };
	for (const [name, value] of Object.entries(attributes))
		line.setAttribute(name, value);
	const dashes = penDashes[drawing.border?.style];
	if (dashes !== undefined)
		line.setAttribute('stroke-dasharray', dashes.split(' ').map((step) => Number(step) * width).join(' '));
	svg.append(line);
	return svg;
}

/** A border a cell keeps, as CSS; none for one that draws nothing. @param {SheetNode | undefined} border */
function lineOf(border) {
	const style = penStyles[border?.style] ?? 'solid';
	if (border === undefined || style === 'none')
		return undefined;
	return `${border.width ?? 1}px ${style} ${colour(border.colour) || 'currentColor'}`;
}

/** The cell over each place, by `row:col` — a spanning cell over every place it spans. @param {SheetNode[]} cells */
function coverOf(cells) {
	/** @type {Map<string, SheetNode>} */
	const cover = new Map();
	for (const cell of cells) {
		if ((cell.rowSpan ?? 1) <= 0 || (cell.colSpan ?? 1) <= 0)
			continue;
		for (let row = cell.row; row < cell.row + (cell.rowSpan ?? 1); row++) {
			for (let col = cell.col; col < cell.col + (cell.colSpan ?? 1); col++)
				cover.set(`${row}:${col}`, cell);
		}
	}
	return cover;
}

/**
 * @param {number} width
 * @param {'label' | 'fold' | 'filler'} [kind] none for a column of the sheet's own
 */
function columnOf(width, kind) {
	const column = document.createElement('col');
	column.style.width = `${width}px`;
	if (kind !== undefined)
		column.className = kind;
	return column;
}

/** A row's or a column's sizes by its place. @param {SheetNode | undefined} axis */
function sizesOf(axis) {
	return new Map((axis?.sizes ?? []).map((one) => [one.at, one.size]));
}

/** @typedef {{head: number, start: number, end: number, level: number, collapsed: boolean}} Fold */

/**
 * THE GROUPS AS THE THIN CLIENT'S GRID SHAPES THEM (ibGrid::NormalizeRowGroups). A sheet's groups come as headings with a
 * depth each: a heading folds the run of deeper ones after it and stays in sight itself, its marker on its first row; a
 * heading nothing deeper follows has nothing to fold and no marker. One that came collapsed is folded.
 * @param {{start: number, end: number, level: number, collapsed?: boolean}[]} groups
 * @returns {Fold[]}
 */
function foldsOf(groups) {
	/** @type {Fold[]} */
	const folds = [];
	groups.forEach((heading, at) => {
		let end = heading.end;
		for (let next = at + 1; next < groups.length && groups[next].level > heading.level; next++)
			end = groups[next].end;
		if (end > heading.end)
			folds.push({ head: heading.start, start: heading.end + 1, end, level: heading.level, collapsed: heading.collapsed === true });
	});
	return folds;
}

/** A row's cell of the outline pane — the folds draw into it (SheetGrid.drawPane). */
function paneOf() {
	const element = document.createElement('td');
	element.className = 'fold';
	return element;
}

/** A column's cell of the outline over the labels — the folds of columns draw into it (drawColFolds). */
function colPaneOf() {
	const element = document.createElement('td');
	element.className = 'col-fold';
	return element;
}

/**
 * A fold's marker — a chevron, pointing down while open, on along the fold while closed, its arms a third of its side
 * and more, its depth half of that (ibThemeRenderer::DrawTreeItemButton): the rows' and the columns' alike, as the thin
 * client's grid draws both with the one button. Pressed, it turns the fold and says so.
 * @param {Fold} fold
 * @param {number} size
 * @param {() => void} turned
 */
function markerOf(fold, size, turned) {
	const button = document.createElement('button');
	button.type = 'button';
	button.style.width = `${size}px`;
	button.style.height = `${size}px`;
	const chevron = document.createElementNS('http://www.w3.org/2000/svg', 'polyline');
	const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
	svg.setAttribute('viewBox', '0 0 1 1');
	svg.append(chevron);
	button.append(svg);
	const shape = () => {
		button.setAttribute('aria-expanded', String(!fold.collapsed));
		chevron.setAttribute('points', fold.collapsed ? '0.32,0.14 0.68,0.5 0.32,0.86' : '0.14,0.32 0.5,0.68 0.86,0.32');
	};
	shape();
	button.addEventListener('click', () => {
		fold.collapsed = !fold.collapsed;
		shape();
		turned();
	});
	return button;
}

/**
 * THE COLUMNS' OUTLINE, as the thin client's (ibGrid::DrawColOutline) — the rows' turned on its side: in its level's
 * lane over the labels, a chevron on the column that opens a fold and, while open, its rail across to the fold's last
 * column and a tick from there down to the labels. Pressed, the fold's columns go away or come back, but for those a fold
 * of their own keeps closed — a marker on a column gone goes with it; the table narrows by them, or a fixed table would
 * spread what is left over its width.
 * @param {Fold[]} folds
 * @param {HTMLTableCellElement[]} cells the outline's, a column each
 * @param {Map<number, number>} colSizes
 * @param {HTMLTableElement} table
 * @param {number} width the sheet's columns', all shown
 * @param {() => void} measureText the sheet's texts measured again — columns brought back are measured as they are shown
 */
function drawColFolds(folds, cells, colSizes, table, width, measureText) {
	const columns = /** @type {HTMLTableColElement[]} */ ([...table.querySelectorAll('col[data-col]')]);
	const hide = () => {
		const away = new Array(columns.length).fill(false);
		for (const fold of folds) {
			if (fold.collapsed)
				away.fill(true, fold.start, fold.end + 1);
		}
		let shown = width;
		columns.forEach((column, col) => {
			column.classList.toggle('folded', away[col]);
			if (away[col])
				shown -= colSizes.get(col) ?? defaultWidth;
		});
		table.style.width = `${shown}px`;
	};
	for (const fold of folds) {
		const lane = (fold.level - 1) * laneWidth;
		const headWidth = colSizes.get(fold.head) ?? defaultWidth;
		const size = Math.max(markerMin, Math.min(laneWidth - markerInset * 2, headWidth - markerInset * 2, markerMax));
		const x = Math.max(0, Math.floor((headWidth - size) / 2));
		const y = lane + Math.floor((laneWidth - size) / 2);
		const railY = y + Math.floor(size / 2);

		/** @type {HTMLElement[]} the rail and its tick — a fold closed has neither */
		const rails = [];
		const rail = (/** @type {number} */ col, /** @type {number} */ from) => {
			const element = document.createElement('span');
			element.className = 'rail-across';
			element.style.left = `${from}px`;
			element.style.top = `${railY}px`;
			cells[col].append(element);
			rails.push(element);
		};
		const button = markerOf(fold, size, () => {
			rails.forEach((element) => { element.hidden = fold.collapsed; });
			hide();
			measureText();
		});
		button.style.left = `${x}px`;
		button.style.top = `${y}px`;
		cells[fold.head].append(button);
		rail(fold.head, x + size);
		for (let col = fold.head + 1; col <= fold.end; col++)
			rail(col, 0);
		const tick = document.createElement('span');
		tick.className = 'tick-down';
		tick.style.top = `${railY}px`;
		cells[fold.end].append(tick);
		rails.push(tick);
		rails.forEach((element) => { element.hidden = fold.collapsed; });
	}
	if (folds.some((fold) => fold.collapsed))
		hide();
}

/** A rail down a pane cell, at its lane's middle. @param {number} x */
function railOf(x) {
	const rail = document.createElement('span');
	rail.className = 'rail';
	rail.style.left = `${x}px`;
	return rail;
}

// How a picture fills its box (ibSpreadsheetPictureSize): over the whole of it, as large as it lets with its own sides
// kept, at its own size from its top left corner and cut at its edges.
const pictureFits = { 0: 'fill', 1: 'contain', 2: 'none' };

/** @type {WeakMap<Uint8Array, Uint8Array>} a drawing's bytes → the same, its sides given up; made once, as its URL is */
const stretchedDrawings = new WeakMap();

/**
 * A picture that fills the whole of its box. An SVG keeps its own sides whatever box it is given, unless it says it does
 * not: it is made to say so, and then fills the box as a PNG does and as the server's paper has it.
 * @param {Uint8Array} bytes
 */
function stretched(bytes) {
	const known = stretchedDrawings.get(bytes);
	if (known !== undefined)
		return known;
	let made = bytes;
	if (bytes[0] === 0x3c) {
		const text = new TextDecoder().decode(bytes);
		const tag = /<svg\b[^>]*>/.exec(text)?.[0] ?? '';
		if (tag !== '' && !/\spreserveAspectRatio\s*=/.test(tag))
			made = new TextEncoder().encode(text.replace('<svg', '<svg preserveAspectRatio="none"'));
	}
	stretchedDrawings.set(bytes, made);
	return made;
}

/**
 * A picture's bytes as the sheet's node brings them: bytes over the wire, the text of their base64 through a JSON door.
 * @param {any} value
 * @returns {Uint8Array | undefined}
 */
function bytesOf(value) {
	if (value instanceof Uint8Array)
		return value.length > 0 ? value : undefined;
	if (value instanceof ArrayBuffer)
		return value.byteLength > 0 ? new Uint8Array(value) : undefined;
	if (typeof value === 'string' && value !== '')
		return Uint8Array.from(atob(value), (char) => char.charCodeAt(0));
	return undefined;
}
