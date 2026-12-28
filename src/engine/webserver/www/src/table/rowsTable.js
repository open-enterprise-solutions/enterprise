// ROWS OF THE PAGE'S OWN IN THE FORM'S TABLE — what a window of the page shows in rows (who works in the base, the
// registration journal, the lines of a list's settings) is the table a form has (table.js), and behaves as one: a list, a
// hierarchy or a tree, the header and the widths dragged, the cursor and its keys, a cell's editor with its buttons and
// its mask, a window of rows drawn and not all of them. That table asks everything of the form it stands in
// (FormContext) — its rows by pages, what the person did told to it; here this answers in the form's place, from the rows
// it holds.

import { ColumnView, EventKind, reconcile } from '../controls/control.js';
import { InputMask } from '../controls/inputMask.js';
import { Direction, ViewMode } from './table.js';

/** @typedef {import('../protocol/pictures.js').Pictures} Pictures */
/** @typedef {[string, number, boolean?]} TableColumn its caption, its width in pixels, and whether it is of flags */
/**
 * What a cell is, past the text of one only read.
 * @typedef {object} TableCell
 * @property {string} [text]
 * @property {boolean} [bold]
 * @property {boolean} [grey] kept and not in force, or said and nothing to edit
 * @property {boolean} [checked] a flag's mark
 * @property {(typed: any) => void} [write] takes the text typed into it, or a flag's new mark
 * @property {string} [mask] what can be typed (inputMask.js); none — anything
 * @property {(under: DOMRect) => void} [choose] its Select button: the choice dropped under the cell
 * @property {() => void} [clear] its Clear button
 * @property {() => void} [open] activated, it opens this in place of an editor
 */
/**
 * A row as it is given: its cells in the columns' order, the picture before the first, and what it is known by when the
 * rows are given anew — the cursor stays on it; none for rows that are only ever added. A folder of a hierarchy or a tree
 * holds the rows under it, and says whether it comes up open. Whatever else its giver put in it comes back with it.
 * @typedef {{cells: (string | TableCell)[], picture?: string, key?: any, rows?: TableRow[], open?: boolean, [own: string]: any}} TableRow
 */
/** @typedef {TableRow & {handle: number, rows?: HeldRow[]}} HeldRow */

export class RowsTable {
	/**
	 * @param {HTMLElement} parent
	 * @param {Pictures} pictures the rows' and the buttons' of a cell's field
	 * @param {TableColumn[]} columns
	 * @param {{view?: number, lines?: boolean, read?: (offset: number) => Promise<TableRow[]>, take?: (row: TableRow) => void,
	 *   activate?: (row: TableRow) => void, expand?: (row: TableRow) => void, drag?: (row: TableRow | null) => void}} [owner]
	 *   view — how it shows its rows (ViewMode), a list unless said; lines — false, none between its rows; read — the rows
	 *   after so many, asked for as the person comes to them, none when there are no more: rows given whole have none; take —
	 *   the cursor came to a row; activate — a row double-clicked, or Enter on it; expand — a folder opened; drag — a row taken
	 *   up by the mouse, null as it is let go: rows with none stay where they are
	 */
	constructor(parent, pictures, columns, { view = ViewMode.List, lines = true, read, take, activate, expand, drag } = {}) {
		this.read = read;
		this.take = take;
		this.activate = activate;
		/** @type {HeldRow[]} */
		this.rows = [];
		this.lastHandle = 0;
		/** the rows as they are drawn, to tell whether those given anew are */
		this.drawn = '[]';
		/** @type {Map<number, boolean>} the folders the person opened and closed, by their handles */
		this.opened = new Map();
		/** the row the cursor stands on, by its handle, and the column */
		this.current = 0;
		this.column = 0;
		/** there are no rows past those held */
		this.ended = read === undefined;
		/** @type {Promise<void> | null} the rows after those held, on their way */
		this.reading = null;
		/** @type {import('../controls/control.js').FormContext} */
		this.context = {
			key: '',
			// Where the cursor stands is known at once; what was done in a cell is heard once its editor has closed, as the
			// server hears it: the rows drawn anew under one still closing took the cell from it.
			send: async (_control, kind, args) => {
				if (kind !== EventKind.Row)
					await new Promise((resolve) => setTimeout(resolve));
				this.send(kind, args);
			},
			fetch: (_control, request) => this.fetch(request),
			picture: (picture) => pictures.url(picture),
			fetchPictures: (node) => pictures.fetchFor(node).catch(() => {}),
			studioMode: () => false,
		};
		// No header over columns that none of them names: a list of names under the window's own title.
		this.node = { NodeType: 'Table', ControlId: 1, State: { ViewMode: view, Version: 1 }, Header: columns.some(([caption]) => caption !== ''),
			HorizontalLines: lines, VerticalLines: lines,
			NodeChildren: columns.map(([caption, width, flags], at) => ({ NodeType: 'TableColumn', ControlId: at + 1, Width: width,
				View: flags === true ? ColumnView.Flag : ColumnView.Input, State: { Caption: caption } })) };
		this.element = /** @type {any} */ (reconcile(parent, null, this.node, this.context));
		this.element.addEventListener('folder', (/** @type {CustomEvent} */ event) => {
			const { handle, open } = event.detail;
			const row = this.find(handle);
			if (open && this.opened.get(handle) !== true && row !== undefined)
				expand?.(row);
			this.opened.set(handle, open);
		});
		if (drag !== undefined)
			this.enableDragRow(drag);
	}

	/** The row the cursor stands on; undefined — on none. */
	currentRow() {
		return this.find(this.current);
	}

	/**
	 * A row held, wherever it lies.
	 * @param {number} handle
	 */
	find(handle) {
		return this.wayTo(handle).at(-1);
	}

	/**
	 * A row held and the folders it lies in, the outermost first; none — it is not held.
	 * @param {number} handle
	 * @param {HeldRow[]} [rows]
	 * @returns {HeldRow[]}
	 */
	wayTo(handle, rows = this.rows) {
		for (const row of rows) {
			if (row.handle === handle)
				return [row];
			const way = this.wayTo(handle, row.rows ?? []);
			if (way.length > 0)
				return [row, ...way];
		}
		return [];
	}

	/**
	 * The row drawn where an event came from, and its element; null — on none.
	 * @param {EventTarget | null} target
	 */
	rowUnder(target) {
		const element = target instanceof Element ? /** @type {HTMLElement | null} */ (target.closest('.tabulator-row')) : null;
		const handle = this.element.heldRows().find((/** @type {any} */ row) => row.getElement() === element)?.getData().handle;
		const row = this.find(handle);
		return row !== undefined && element !== null ? { row, element } : null;
	}

	/**
	 * The rows given whole, in place of those held: the window, the folders open and the cursor stay on theirs, by their
	 * keys — or the cursor goes to the row named.
	 * @param {TableRow[]} rows
	 * @param {any} [key]
	 */
	show(rows, key) {
		/** @type {Map<any, number>} */
		const handles = new Map();
		const known = (/** @type {HeldRow[]} */ held) => held.forEach((row) => {
			handles.set(row.key, row.handle);
			known(row.rows ?? []);
		});
		known(this.rows);
		this.rows = rows.map((row) => this.held(row, handles));
		const drawn = this.drawing(this.rows);
		const named = key !== undefined ? handles.get(key) ?? 0 : 0;
		if (drawn === this.drawn && (named === 0 || named === this.current))
			return;
		this.drawn = drawn;
		this.current = named || this.current;
		const { CurrentRow: _, ...state } = this.node.State;
		this.node.State = { ...state, Version: state.Version + 1, ...(named !== 0 ? { CurrentRow: named } : {}) };
		reconcile(this.element.parentElement, this.element, this.node, this.context);
	}

	/**
	 * A row dragged by any place of it but an editor, whose press is its own.
	 * @param {(row: TableRow | null) => void} drag
	 */
	enableDragRow(drag) {
		this.element.addEventListener('pointerdown', (/** @type {PointerEvent} */ event) => {
			const under = this.rowUnder(event.target);
			if (under !== null)
				under.element.draggable = /** @type {Element} */ (event.target).closest('.cell-editor, input, button') === null;
		});
		this.element.addEventListener('dragstart', (/** @type {DragEvent} */ event) => {
			const under = this.rowUnder(event.target);
			if (under === null)
				return;
			// …something carried, or the browser drags nothing: what it is, is told here
			event.dataTransfer?.setData('text/plain', '');
			drag(under.row);
		});
		this.element.addEventListener('dragend', () => drag(null));
	}

	/** A folder opened, or closed, as by its expander. @param {TableRow} row */
	toggle(row) {
		this.element.toggle(this.element.rowOf(row.handle));
	}

	/** None held, and read again from the top. */
	reset() {
		this.rows = [];
		this.current = 0;
		this.ended = false;
		this.reading = null;
		this.element.fromTop();
	}

	/**
	 * @param {TableRow} row
	 * @param {Map<any, number>} [handles] the handles rows are known by, by their keys — a new one's put in
	 * @returns {HeldRow}
	 */
	held(row, handles) {
		const handle = handles?.get(row.key) ?? ++this.lastHandle;
		handles?.set(row.key, handle);
		return { ...row, handle, rows: row.rows?.map((one) => this.held(one, handles)) };
	}

	/**
	 * What the rows are drawn by.
	 * @param {HeldRow[]} rows
	 * @returns {string}
	 */
	drawing(rows) {
		const cell = (/** @type {string | TableCell} */ given) => typeof given === 'string' ? given
			: [given.text, given.bold, given.grey, given.checked];
		return JSON.stringify(rows.map((row) => [row.handle, row.cells.map(cell), this.drawing(row.rows ?? [])]));
	}

	/**
	 * What the person did with the table, as the server would hear it.
	 * @param {number} kind
	 * @param {any} args
	 */
	send(kind, args) {
		const row = this.find(args.Row);
		if (row === undefined)
			return;
		if (kind === EventKind.Row) {
			this.current = row.handle;
			this.column = args.Column ?? this.column;
			this.take?.(row);
			return;
		}
		const given = row.cells[(args.Column ?? this.column) - 1];
		const cell = given === undefined || typeof given === 'string' ? {} : given;
		switch (kind) {
		case EventKind.Open:
			if (cell.open !== undefined)
				cell.open();
			else
				this.activate?.(row);
			break;
		case EventKind.Toggle: cell.write?.(args.Checked); break;
		case EventKind.Change: cell.write?.(args.Text); break;
		case EventKind.Select: cell.choose?.(this.placeOf(row.handle, args.Column)); break;
		case EventKind.Clear: cell.clear?.(); break;
		}
	}

	/**
	 * Where a cell stands in the window.
	 * @param {number} handle
	 * @param {number} column
	 * @returns {DOMRect}
	 */
	placeOf(handle, column) {
		const row = this.element.rowOf(handle)?.getElement();
		return (row?.querySelector(`[data-column="${column}"]`) ?? row ?? this.element).getBoundingClientRect();
	}

	/**
	 * A page of a level's rows — the top's, or a folder's (Parent) — those after them read first when it reaches past them;
	 * or the folders a row lies in.
	 * @param {any} request
	 */
	async fetch({ Direction: direction, Anchor, Parent = 0, Count, Before = 0 }) {
		const node = (/** @type {HeldRow} */ row) => ({ NodeId: row.handle, Picture: row.picture ?? '', Container: row.rows !== undefined,
			Open: this.opened.get(row.handle) ?? row.open === true, NodeChildren: row.cells.map(cellNode) });
		if (direction === Direction.Ancestors)
			return { Begin: true, End: true, NodeChildren: this.wayTo(Anchor).slice(0, -1).map(node) };
		const level = () => Parent === 0 ? this.rows : this.find(Parent)?.rows ?? [];
		const at = level().findIndex((row) => row.handle === Anchor);
		const from = Math.max(0, direction === Direction.Backward ? at - Count : direction === Direction.Forward ? at + 1 : at - Before);
		const to = direction === Direction.Backward ? at : Math.max(from, at) + Count;
		while (Parent === 0 && to >= this.rows.length && !this.ended)
			await (this.reading ??= this.readOn());
		return { Begin: from === 0, End: to >= level().length, NodeChildren: level().slice(from, to).map(node) };
	}

	/** The rows after those held, read — of a list started anew meanwhile, let go. */
	async readOn() {
		const rows = this.rows;
		const read = await this.read?.(rows.length) ?? [];
		if (rows !== this.rows)
			return;
		rows.push(...read.map((row) => this.held(row)));
		this.ended = read.length === 0;
		this.reading = null;
	}
}

/**
 * A cell as the table reads one of a page (rows.js).
 * @param {string | TableCell} given
 * @param {number} at
 */
function cellNode(given, at) {
	const { text = '', bold = false, grey = false, checked, write, mask = '', choose, clear } = typeof given === 'string' ? { text: given } : given;
	return { NodeId: at + 1, Text: text, Bold: bold, Grey: grey,
		...(checked !== undefined ? { Checked: checked } : {}),
		...(write !== undefined || choose !== undefined ? { Value: true, Edit: { typed: write !== undefined,
			mask: InputMask.parse(mask), select: choose !== undefined, open: false, clear: clear !== undefined } } : {}) };
}
