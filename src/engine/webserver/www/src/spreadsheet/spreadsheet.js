// A SPREADSHEET — a form's sheet: a report's result, a document's printed form. Its State says which sheet
// is on show by its Version; a new one is fetched a part after another and drawn whole when its last part lands — not
// while its report composes it. A report's spreadsheet also says what its sheet is to the report (ComposeState):
// composing — the old sheet stays on show under the word until the new one is read; outdated — the settings changed,
// and it waits for the person to compose; refused — why it was not composed, over the sheet before it.
// A double click on a cell is the report's to answer (Cell {Row, Col}, from 1) — a drill-down, a document opened.
// Cells are taken, copied and summed as in a spreadsheet program (selection.js). The rows its frame shows are drawn, and
// those it comes to as it is scrolled; the sheet is filled out with empty cells to its frame, and on as it is scrolled to
// its edge — the thin client's endless sheet (sheet.js, fillSheet). On paper it is laid whole, by the document's print parameters
// (sheetPrintout.js).
//
// A sheet whose State is not ReadOnly is edited as the thin client's: a cell's text typed in place (cellEditor.js);
// Delete clears the cells taken, their text and their look; Ctrl+V pastes a text from the current cell, a line a row, a
// tab a column; its menu and its tools stand in the window's (sheetCommands.js). Each change goes back whole (Change
// {Sheet}) and is the server's sheet from then on — its Version stays; the one before it is kept for Undo.
// The State says ReadOnly in every frame: a sheet on show turns editable or read-only as it says, not read again.

import { Control, EventKind, commandsEvent, defineControl } from '../controls/control.js';
import { CommandBar } from '../controls/commandBar.js';
import { Command } from '../docView/tabDocument.js';
import { _, format } from '../localization.js';
import { defaultHeight, drawSheet, fillSheet, joinSheet, setCellText } from './sheet.js';
import { SheetPrintout } from './sheetPrintout.js';
import { CellSelection } from './selection.js';
import { CellEditor } from './cellEditor.js';
import { DrawingMover } from './drawingMover.js';
import { LineSizer } from './lineSizer.js';
import { SheetDraft } from './sheetDraft.js';
import { contextMenu, sheetMenu, sheetTools, zooms } from './sheetCommands.js';
import { popupMenu } from '../window/popup.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

// What a sheet is to its report (ibSpreadsheet::ibComposeState).
const ComposeState = Object.freeze({ Composed: 0, Composing: 1, Outdated: 2, Refused: 3 });

// The rows of the first part, and of each after it. The first is what a person waits for: a frame of them, soon. The rest
// come in larger parts - each is a round trip, and two hundred of them for a report of forty thousand rows took more time
// on their way than in the server (2026-12-28) - yet none so large that the server's queue stands on it.
const firstRows = 200, partRows = 1000;

// How far past what is seen the sheet is drawn as it is scrolled, in frames each way: a quick scroll ran past half a
// frame before the page heard of it, and the rows came in under the reader's eyes (sheet.js, fill).
const scrollAhead = 1.5;

// The changes Undo takes back.
const undoDepth = 100;

export class Spreadsheet extends Control {
	/** @param {ProtocolNode} node */
	build(node) {
		this.bar = new CommandBar(this);
		this.host = document.createElement('div');
		this.host.className = 'sheet-host';
		this.composing = document.createElement('div');
		this.composing.className = 'compose-state';
		this.composing.hidden = true;
		const summary = document.createElement('div');
		summary.className = 'selection-summary';
		summary.hidden = true;
		this.selection = new CellSelection(this.host, summary);
		this.editor = new CellEditor(this.host, this.selection, (cell, text) => this.typed(cell, text));
		this.host.addEventListener('keydown', (event) => this.key(event));
		this.host.addEventListener('paste', (event) => {
			if (event.target === this.host && this.paste(event.clipboardData?.getData('text/plain') ?? ''))
				event.preventDefault();
		});
		this.drawings = new DrawingMover(this);
		new LineSizer(this.host, (axis, at, size) => this.resize(axis, at, size));
		this.host.addEventListener('contextmenu', (event) => this.offerMenu(event));
		this.host.addEventListener('wheel', (event) => {
			if (!event.ctrlKey || event.deltaY === 0)
				return;
			event.preventDefault();
			this.zoomTo(zooms[Math.max(0, Math.min(zooms.length - 1, zooms.indexOf(this.zoom) - Math.sign(event.deltaY)))]);
		}, { passive: false });
		this.host.addEventListener('edit', (event) => this.edit(/** @type {CustomEvent} */ (event)));
		this.append(this.bar.element, this.host, this.composing, summary);
		/** @type {any} the sheet on show, as the server's node has it */
		this.sheet = {};
		/** @type {HTMLTableElement | undefined} …drawn */
		this.table = undefined;
		/** the grid's lines and the labels round it, as its document says — or as the person put them (show) */
		this.gridLines = false;
		this.headers = false;
		/** @type {{gridLines?: boolean, headers?: boolean, readOnly?: boolean}} */
		this.chosen = {};
		this.takesEdits = false;
		this.zoom = 1;
		/** @type {any[]} the sheets before the person's changes, and those Undo took back */
		this.done = [];
		/** @type {any[]} */
		this.undone = [];
		this.readOnly = true;
		// Filled out to the frame as it — or the sheet — is sized, and past what is seen as it is scrolled on.
		this.resized = new ResizeObserver(() => this.fill(0));
		this.resized.observe(this.host);
		whenScrolled(this.host, (ahead) => this.fill(ahead));
		/** @type {number | undefined} the Version of the sheet on show — a form's gridbox and a document's tab both say it */
		this.version = undefined;
		/** whether the sheet asked for is on its way — the word over it says composing till it lands */
		this.loading = false;
		/** @type {HTMLElement | null} the first rows of a long sheet, shown while the rest is on its way (preview) */
		this.previewFrame = null;
		/** what the sheet is to its report, as the server said it last */
		this.reportState = ComposeState.Composed;
		this.composeState = ComposeState.Composed;
		/** …and why it was not composed, when that is what it said */
		this.composeError = '';
		this.update(node);
	}

	/** @param {ProtocolNode} node */
	update(node) {
		this.bar.update(this.state(node).CommandBar);
		return true;
	}

	/**
	 * No children: the sheet follows the State's Version, the word over it its ComposeState.
	 * @param {ProtocolNode} node
	 */
	drawChildren(node) {
		const state = this.state(node);
		/** whether its document takes edits at all: the person may put them out, not in */
		this.takesEdits = state.ReadOnly !== true;
		this.setReadOnly(!this.takesEdits || this.chosen.readOnly === true);
		this.reportState = state.ComposeState ?? ComposeState.Composed;
		this.composeError = state.Error ?? '';
		// Not while its report composes it: the sheet that Version names is about to be replaced, and the frame its
		// delivery sends names the new one.
		if (this.reportState !== ComposeState.Composing && state.Version !== this.version) {
			this.version = state.Version;
			this.drawing = this.load(state.Version, state.GridLines === true, state.Headers === true);
		}
		this.showComposeState(this.loading ? ComposeState.Composing : this.reportState);
	}

	/**
	 * The sheet read a part after another, and drawn whole — unless another came while it was on its way. A long one's first
	 * rows are shown as they come (preview).
	 * @param {number | undefined} version
	 * @param {boolean} gridLines
	 * @param {boolean} headers
	 */
	async load(version, gridLines, headers) {
		// ⭐ THE PARTS ONE AFTER ANOTHER — each a short task in the server's queue: a report's sheet is megabytes, and one
		// fetch of it held the queue (2026-12-03). The first says the version the sheet came at; one that came at another
		// ends the read — composed again on its way, and the frame that says so reads it anew. Drawn when the last lands:
		// what reads the sheet — copying, summing, editing — reads all of it.
		this.loading = true;
		/** @type {any} */
		let sheet;
		let read;
		try {
			for (let anchor = 0, count = firstRows; version === this.version; anchor += count, count = partRows) {
				const part = await this.context.fetch(this.node.ControlId, { Anchor: anchor, Count: count });
				if (part?.Sheet === undefined || (anchor !== 0 && part.Version !== read)) {
					sheet = undefined;
					break;
				}
				if (anchor === 0) {
					read = part.Version;
					sheet = part.Sheet;
				}
				else
					sheet = joinSheet(sheet, part.Sheet);
				const rows = part.Rows ?? 0;
				if (anchor + count >= rows)
					break;
				if (version !== this.version)
					break;
				if (anchor === 0)
					this.preview(sheet, rows, gridLines, headers);
				this.composing.textContent = format(_('Reading the rows: %d of %d'), anchor + count, rows);
			}
		}
		catch {
			// The form went, or the server refused: the sheet on show stays.
			sheet = undefined;
		}
		if (version !== this.version)
			return;
		this.loading = false;
		const stood = this.endPreview();
		if (sheet !== undefined)
			this.draw(sheet, gridLines, headers);
		if (stood !== null)
			this.host.scrollTo(stood);
		this.showComposeState(this.reportState);
	}

	/**
	 * The first rows of a long sheet, shown as soon as they come: a frame of their own in the sheet's place, to look at and to
	 * scroll - as long as the whole sheet is, the rows not come yet blank. The sheet and all that is done with it - copying,
	 * summing, finding, printing - are the one before until all of this one is here.
	 * @param {any} sheet
	 * @param {number} rows how many it has in all
	 * @param {boolean} gridLines
	 * @param {boolean} headers
	 */
	preview(sheet, rows, gridLines, headers) {
		this.endPreview();
		const frame = document.createElement('div');
		frame.className = 'sheet-host';
		frame.tabIndex = -1;
		frame.style.zoom = this.host.style.zoom;
		const table = drawSheet({ ...sheet, rows: { ...sheet.rows, sizes: [...(sheet.rows?.sizes ?? []), { at: rows - 1, size: defaultHeight }] } }, {
			gridLines: this.chosen.gridLines ?? gridLines,
			labels: this.chosen.headers ?? headers,
			onCell: () => {},
			picture: (bytes) => this.context.picture(bytes),
			frame,
		});
		frame.append(table);
		whenScrolled(frame, (ahead) => fillSheet(table, ahead));
		const focused = this.host === document.activeElement;
		this.host.hidden = true;
		this.host.after(frame);
		this.previewFrame = frame;
		fillSheet(table, 0);
		if (focused)
			frame.focus({ preventScroll: true });
	}

	/** …and taken away, the sheet's frame in its place again. @returns {{left: number, top: number} | null} where it was scrolled to */
	endPreview() {
		const frame = this.previewFrame;
		if (frame === null)
			return null;
		const stood = { left: frame.scrollLeft, top: frame.scrollTop };
		const focused = frame === document.activeElement;
		this.previewFrame = null;
		this.host.hidden = false;
		frame.remove();
		if (focused)
			this.host.focus({ preventScroll: true });
		return stood;
	}

	/**
	 * A sheet on show, nothing taken on it but its first cell.
	 * @param {any} sheet
	 * @param {boolean} gridLines
	 * @param {boolean} headers
	 */
	draw(sheet, gridLines, headers) {
		this.sheet = sheet;
		this.gridLines = this.chosen.gridLines ?? gridLines;
		this.headers = this.chosen.headers ?? headers;
		this.done = [];
		this.undone = [];
		this.drawTable();
		this.selection.attach(/** @type {HTMLTableElement} */ (this.table));
	}

	/**
	 * Edited or only read, as the State says now — the sheet on show kept, what is taken on it too: it is drawn again
	 * with the editable sheet's frame round its current cell, or without it and with its editor closed.
	 * @param {boolean} readOnly
	 */
	setReadOnly(readOnly) {
		if (readOnly === this.readOnly)
			return;
		this.readOnly = readOnly;
		this.editor.editable = !readOnly;
		// A text being typed when it turns read-only is dropped: the server takes no edit of it now.
		if (readOnly)
			this.editor.close(false);
		if (this.table === undefined)
			return;
		this.redraw();
		this.dispatchEvent(new Event(commandsEvent, { bubbles: true }));
	}

	/** The sheet drawn again from what it holds now, after a change of more than a text — the view and what is taken kept. */
	redraw() {
		const { anchor, focus, kept } = this.selection;
		this.drawTable();
		this.selection.attach(/** @type {HTMLTableElement} */ (this.table));
		this.selection.take(anchor, focus, kept);
	}

	/** The table drawn from the sheet held, its rows where it is scrolled to drawn, filled out to the frame there. */
	drawTable() {
		this.editor.close(false);
		const { scrollLeft, scrollTop } = this.host;
		// The labels round it a document's sheet shows where it says so, as its grid lines; a form's sheet is a report to
		// read, nothing at its sides (Max, 2026-11-25).
		const table = drawSheet(this.sheet, {
			gridLines: this.gridLines,
			labels: this.headers,
			onCell: (row, col) => this.send(EventKind.Cell, { Row: row, Col: col }),
			picture: (bytes) => this.context.picture(bytes),
			frame: this.host,
		});
		// An editable sheet's current cell is framed wider, as the thin client's.
		table.classList.toggle('editable', !this.readOnly);
		this.host.replaceChildren(table);
		// Filled out again as it narrows too — a fold of columns closed takes its width away.
		if (this.table !== undefined)
			this.resized.unobserve(this.table);
		this.resized.observe(table);
		this.table = table;
		// …scrolled where it was first: the rows drawn are those seen there
		this.host.scrollLeft = scrollLeft;
		this.host.scrollTop = scrollTop;
		fillSheet(table, 0);
		this.drawings.mark();
	}

	/**
	 * A cell's text typed: into the cell where it stands, and into the sheet, which goes back.
	 * @param {HTMLTableCellElement} cell
	 * @param {string} text
	 */
	typed(cell, text) {
		this.keep();
		const draft = new SheetDraft(this.sheet);
		draft.cell(Number(cell.dataset.row), Number(cell.dataset.col)).value = text;
		this.sheet = draft.sheet;
		setCellText(cell, text);
		this.changed();
	}

	/**
	 * A change of the sheet: made on a draft of it, drawn, handed over; the sheet before it kept for Undo.
	 * @param {(draft: SheetDraft) => void} make
	 */
	change(make) {
		if (this.readOnly || this.table === undefined)
			return;
		this.keep();
		const draft = new SheetDraft(this.sheet);
		make(draft);
		this.put(draft.sheet);
	}

	/** The sheet as it stands kept, a change about to be made. */
	keep() {
		this.done.push(this.sheet);
		if (this.done.length > undoDepth)
			this.done.shift();
		this.undone = [];
	}

	/** @param {any} sheet */
	put(sheet) {
		this.sheet = sheet;
		this.redraw();
		this.changed();
	}

	canUndo() {
		return !this.readOnly && this.done.length > 0;
	}

	undo() {
		const before = this.done.pop();
		if (before === undefined)
			return;
		this.undone.push(this.sheet);
		this.put(before);
	}

	canRedo() {
		return !this.readOnly && this.undone.length > 0;
	}

	redo() {
		const after = this.undone.pop();
		if (after === undefined)
			return;
		this.done.push(this.sheet);
		this.put(after);
	}

	/** Delete: the cells taken cleared. @param {KeyboardEvent} event */
	key(event) {
		if (event.target !== this.host || this.readOnly || event.key !== 'Delete' || event.ctrlKey || event.metaKey
			|| event.altKey || event.shiftKey)
			return;
		if (this.deleteTaken())
			event.preventDefault();
	}

	/** The drawing taken taken away, else the cells taken cleared, their text and their look (ibGridEditor::OnDelete); false — nothing taken. */
	deleteTaken() {
		if (this.drawings.delete())
			return true;
		const blocks = this.selection.blocks();
		if (blocks.length > 0)
			this.change((draft) => draft.clear(blocks));
		return blocks.length > 0;
	}

	/**
	 * An edit of the Edit menu, as the thin client's sheet answers one (ibGridEditor's wxID_COPY, wxID_PASTE,
	 * wxID_DELETE, wxID_SELECTALL): its own copy, paste, delete and select-all; Cut is not a sheet's.
	 * @param {CustomEvent} event (editFocused) {command, text}
	 */
	edit(event) {
		const { command, text } = event.detail;
		if (event.target !== this.host)
			return;
		if (command === Command.Copy)
			this.selection.copy();
		else if (command === Command.SelectAll)
			this.selection.selectAll();
		else if (command === Command.Delete) {
			if (this.readOnly || !this.deleteTaken())
				return;
		}
		else if (command !== Command.Paste || !this.paste(text))
			return;
		event.preventDefault();
	}

	/**
	 * Edit → Find over the sheet (window.js, findOnShow): the next cell holding the text becomes the current one
	 * (CellSelection.find).
	 * @param {import('../window/find.js').Asked} asked
	 */
	find(asked) {
		return this.selection.find(asked);
	}

	/**
	 * Ctrl+V, Edit → Paste: a text pasted from the current cell on — a line a row, a tab a column (ibGridEditor::Paste,
	 * a text's). False when the sheet takes none: read-only, no current cell, no text.
	 * @param {string} text
	 */
	paste(text) {
		const from = this.selection.anchor;
		if (this.readOnly || from === null || text === '')
			return false;
		this.change((draft) => text.replace(/\r?\n$/, '').split(/\r?\n/).forEach((line, down) => line.split('\t')
			.forEach((field, across) => { draft.cell(from.row + down, from.col + across).value = field; })));
		return true;
	}

	/** The sheet as the person left it, handed over whole: the server's from now on. */
	changed() {
		this.send(EventKind.Change, { Sheet: this.sheet });
		this.dispatchEvent(new Event(commandsEvent, { bubbles: true }));
	}

	/** Its menu in the window's, while it is the one worked in. */
	menu() {
		return sheetMenu(this);
	}

	/** …and its tools. */
	tools() {
		return sheetTools(this);
	}

	/** The menu under the pointer, over the cells taken: a press beside them takes the one pressed. @param {MouseEvent} event */
	offerMenu(event) {
		const target = /** @type {HTMLElement} */ (event.target);
		if (this.table === undefined || target.closest('.cell-editor') !== null)
			return;
		const place = /** @type {HTMLTableCellElement | null} */ (target.closest('td[data-row], th.label'));
		if (place !== null)
			this.selection.takeUnder(place);
		const axis = place?.localName !== 'th' ? undefined : place.dataset.col !== undefined ? 'cols' : place.dataset.row !== undefined ? 'rows' : undefined;
		const { items, done } = contextMenu(this, axis);
		popupMenu(event, items, (id) => id !== null && done(id), (id) => this.context.picture(id));
	}

	/**
	 * The rows or the columns of the blocks taken changed, one block after another.
	 * @param {import('./sheetDraft.js').Axis} axis
	 * @param {(draft: SheetDraft, from: number, to: number) => void} make
	 */
	changeLines(axis, make) {
		const blocks = this.selection.blocks();
		this.change((draft) => blocks.forEach((block) => axis === 'rows' ? make(draft, block.top, block.bottom) : make(draft, block.left, block.right)));
	}

	/**
	 * A row or a column as large as it was dragged — on a sheet only read, as long as it is on show.
	 * @param {import('./sheetDraft.js').Axis} axis
	 * @param {number} at
	 * @param {number} size
	 */
	resize(axis, at, size) {
		const make = (/** @type {SheetDraft} */ draft) => draft.setSize(axis, at, at, size);
		if (!this.readOnly) {
			this.change(make);
			return;
		}
		const draft = new SheetDraft(this.sheet);
		make(draft);
		this.sheet = draft.sheet;
		this.redraw();
	}

	/** The last row or column the sheet holds. @param {import('./sheetDraft.js').Axis} axis */
	lastLine(axis) {
		const grid = this.selection.grid;
		return (axis === 'rows' ? grid.rowCount : grid.colCount) - 1;
	}

	/** The current cell's row's height, its column's width. @param {import('./sheetDraft.js').Axis} axis */
	sizeOf(axis) {
		const { row, col } = this.selection.anchor ?? { row: 0, col: 0 };
		return Math.round(axis === 'rows' ? this.selection.grid.heightOf(row) : this.selection.grid.widthOf(col, col + 1));
	}

	/** The width a column's texts take. @param {number} col */
	contentWidth(col) {
		return this.selection.grid.contentWidth(col);
	}

	/** The grid's lines or the labels round the sheet shown or not, as the person wants them. @param {{gridLines?: boolean, headers?: boolean}} chosen */
	show(chosen) {
		Object.assign(this.chosen, chosen);
		Object.assign(this, chosen);
		if (this.table !== undefined)
			this.redraw();
		this.dispatchEvent(new Event(commandsEvent, { bubbles: true }));
	}

	/** Edited or only read, as the person wants a sheet that takes edits. @param {boolean} editable */
	enableEditing(editable) {
		this.chosen.readOnly = !editable;
		this.setReadOnly(!this.takesEdits || !editable);
	}

	/** @param {number} zoom */
	zoomTo(zoom) {
		if (zoom === this.zoom)
			return;
		this.zoom = zoom;
		this.host.style.zoom = String(zoom);
		this.fill(0);
		this.dispatchEvent(new Event(commandsEvent, { bubbles: true }));
	}

	/**
	 * The sheet drawn to what its frame shows and a part of a frame round it, filled out past it along the way it is
	 * scrolled on: a sheet scrolled down is not filled out across, a column more being a cell more in each of its rows (a
	 * second at a report's first scroll, 2026-12-11). The cells drawn anew are marked as taken — a fold turned changes the
	 * sheet's height, and its observer brings it here.
	 * @param {number} ahead how much of a frame past what is seen
	 */
	fill(ahead) {
		if (this.table !== undefined && fillSheet(this.table, ahead))
			this.selection.mark();
	}

	/** The sheet on paper, folded as it stands on the screen (paper.js). */
	printout() {
		return new SheetPrintout(this.sheet, this.printParameters, (bytes) => this.context.picture(bytes), this.table);
	}

	/** How it goes on paper: what the document keeps of it. */
	get printParameters() {
		return this.state(this.node).PrintParameters;
	}

	/** …and set by the person: the document's from then on (PageSetup). @param {import('./sheetPrintout.js').PrintParameters} parameters */
	setPrintParameters(parameters) {
		this.send(EventKind.PageSetup, { PrintParameters: parameters });
	}

	dispose() {
		this.resized.disconnect();
	}

	/** @param {number} state */
	showComposeState(state) {
		if (state === this.composeState && state !== ComposeState.Refused)
			return;
		this.composeState = state;
		// …the sheet saying it waits itself: the window's sign of a call waited on yields to it (window.css, `.busy`)
		this.setAttribute('aria-busy', String(state === ComposeState.Composing));
		this.composing.hidden = state === ComposeState.Composed;
		// …a refusal marked as a message box marks an error (window.css, `.text.marked`)
		this.composing.className = state === ComposeState.Refused ? 'compose-state text marked error' : 'compose-state';
		this.composing.replaceChildren();
		if (state === ComposeState.Composing)
			this.composing.append(document.createElement('wa-spinner'));
		this.composing.append(state === ComposeState.Composing ? _('Composing...')
			: state === ComposeState.Refused ? this.composeError
				: _('The settings have changed. Press Compose to build the report.'));
	}
}

/**
 * A sheet's frame scrolled: what it shows is drawn at once, and what lies ahead of it when the page has a moment - drawn
 * together they are four frames of rows, and a far scroll stood still for all of them (2026-12-28).
 * @param {HTMLElement} frame
 * @param {(ahead: number) => void} fill
 */
function whenScrolled(frame, fill) {
	let waits = false;
	const later = window.requestIdleCallback ?? ((/** @type {() => void} */ then) => setTimeout(then, 1));
	frame.addEventListener('scroll', () => {
		fill(0);
		if (waits)
			return;
		waits = true;
		later(() => {
			waits = false;
			fill(scrollAhead);
		});
	}, { passive: true });
}

defineControl('Spreadsheet', Spreadsheet);
