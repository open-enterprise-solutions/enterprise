// A SPREADSHEET — a form's sheet: a report's result, a document's printed form. Its State says which sheet
// is on show by its Version; a new one is fetched a part after another and drawn whole when its last part lands — not
// while its report composes it. A report's spreadsheet also says what its sheet is to the report (ComposeState):
// composing — the old sheet stays on show under the word until the new one is read; outdated — the settings changed,
// and it waits for the person to compose.
// A double click on a cell is the report's to answer (Cell {Row, Col}, from 1) — a drill-down, a document opened.
// Cells are taken, copied and summed as in a spreadsheet program (selection.js). The rows its frame shows are drawn, and
// those it comes to as it is scrolled; the sheet is filled out with empty cells to its frame, and on as it is scrolled to
// its edge — the thin client's endless sheet (sheet.js, fillSheet). Printed, it is drawn whole.
//
// A sheet whose State is not ReadOnly is edited as the thin client's: a cell's text typed in place (cellEditor.js);
// Delete clears the cells taken, their text and their look; Ctrl+V pastes a text from the current cell, a line a row, a
// tab a column. Each change goes back whole (Change {Sheet}) and is the server's sheet from then on — its Version stays.
// The State says ReadOnly in every frame: a sheet on show turns editable or read-only as it says, not read again.

import { Control, EventKind, defineControl } from '../controls/control.js';
import { CommandBar } from '../controls/commandBar.js';
import { Command } from '../docView/tabDocument.js';
import { _ } from '../localization.js';
import { drawSheet, fillSheet, joinSheet, setCellText } from './sheet.js';
import { CellSelection } from './selection.js';
import { CellEditor } from './cellEditor.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

// What a sheet is to its report (ibSpreadsheet::ibComposeState).
const ComposeState = Object.freeze({ Composed: 0, Composing: 1, Outdated: 2 });

// The rows a part — as many as the thin client's (ibValueGridBox::s_partRows).
const partRows = 200;

// How far past what is seen the sheet is drawn as it is scrolled, in frames each way: a quick scroll ran past half a
// frame before the page heard of it, and the rows came in under the reader's eyes (sheet.js, fill).
const scrollAhead = 1.5;

class Spreadsheet extends Control {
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
		this.host.addEventListener('edit', (event) => this.edit(/** @type {CustomEvent} */ (event)));
		this.append(this.bar.element, this.host, this.composing, summary);
		/** @type {any} the sheet on show, as the server's node has it */
		this.sheet = {};
		/** @type {HTMLTableElement | undefined} …drawn */
		this.table = undefined;
		this.gridLines = false;
		this.headers = false;
		this.readOnly = true;
		// Filled out to the frame as it — or the sheet — is sized, and past what is seen as it is scrolled on.
		this.resized = new ResizeObserver(() => this.fill(0));
		this.resized.observe(this.host);
		this.host.addEventListener('scroll', () => this.fill(scrollAhead), { passive: true });
		/** @type {number | undefined} the Version of the sheet on show — a form's gridbox and a document's tab both say it */
		this.version = undefined;
		/** whether the sheet asked for is on its way — the word over it says composing till it lands */
		this.loading = false;
		/** what the sheet is to its report, as the server said it last */
		this.reportState = ComposeState.Composed;
		this.composeState = ComposeState.Composed;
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
		this.setReadOnly(state.ReadOnly === true);
		this.reportState = state.ComposeState ?? ComposeState.Composed;
		// Not while its report composes it: the sheet that Version names is about to be replaced, and the frame its
		// delivery sends names the new one.
		if (this.reportState !== ComposeState.Composing && state.Version !== this.version) {
			this.version = state.Version;
			this.drawing = this.load(state.Version, state.GridLines === true, state.Headers === true);
		}
		this.showComposeState(this.loading ? ComposeState.Composing : this.reportState);
	}

	/**
	 * The sheet read a part after another, and drawn whole — unless another came while it was on its way.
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
			for (let anchor = 0; version === this.version; anchor += partRows) {
				const part = await this.context.fetch(this.node.ControlId, { Anchor: anchor, Count: partRows });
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
				if (anchor + partRows >= (part.Rows ?? 0))
					break;
			}
		}
		catch {
			// The form went, or the server refused: the sheet on show stays.
			sheet = undefined;
		}
		if (version !== this.version)
			return;
		this.loading = false;
		if (sheet !== undefined)
			this.draw(sheet, gridLines, headers);
		this.showComposeState(this.reportState);
	}

	/**
	 * A sheet on show, nothing taken on it but its first cell.
	 * @param {any} sheet
	 * @param {boolean} gridLines
	 * @param {boolean} headers
	 */
	draw(sheet, gridLines, headers) {
		// One to be edited is the box's own copy: the frame keeps the node as the server sent it.
		this.sheet = this.readOnly ? sheet : structuredClone(sheet);
		this.gridLines = gridLines;
		this.headers = headers;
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
		// …the box's own copy to be edited, as draw() makes it.
		if (!readOnly)
			this.sheet = structuredClone(this.sheet);
		this.redraw();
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
	}

	/**
	 * A cell's text typed: into the cell where it stands, and into the sheet, which goes back.
	 * @param {HTMLTableCellElement} cell
	 * @param {string} text
	 */
	typed(cell, text) {
		setCellText(cell, text);
		this.cellAt(Number(cell.dataset.row), Number(cell.dataset.col)).value = text;
		this.changed();
	}

	/** Delete: the cells taken cleared, their text and their look (ibGridEditor::OnDelete). @param {KeyboardEvent} event */
	key(event) {
		if (event.target !== this.host || this.readOnly || event.key !== 'Delete' || event.ctrlKey || event.metaKey
			|| event.altKey || event.shiftKey)
			return;
		const blocks = this.selection.blocks();
		if (blocks.length === 0)
			return;
		event.preventDefault();
		const taken = (/** @type {any} */ cell) => blocks.some((block) => cell.row >= block.top && cell.row <= block.bottom
			&& cell.col >= block.left && cell.col <= block.right);
		this.sheet.cells = (this.sheet.cells ?? []).filter((/** @type {any} */ cell) => !taken(cell));
		this.redraw();
		this.changed();
	}

	/**
	 * An edit of the Edit menu, as the thin client's sheet answers one (ibGridEditor's wxID_COPY, wxID_PASTE,
	 * wxID_SELECTALL): its own copy, paste and select-all; Cut and Delete are not a sheet's.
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
		const cells = (this.sheet.cells ??= []);
		/** @type {Map<string, any>} */
		const byPlace = new Map(cells.map((/** @type {any} */ cell) => [`${cell.row}:${cell.col}`, cell]));
		text.replace(/\r?\n$/, '').split(/\r?\n/).forEach((line, down) => line.split('\t').forEach((field, across) => {
			const row = from.row + down;
			const col = from.col + across;
			const cell = byPlace.get(`${row}:${col}`);
			if (cell !== undefined)
				cell.value = field;
			else
				cells.push({ row, col, value: field });
		}));
		this.redraw();
		this.changed();
		return true;
	}

	/**
	 * The sheet's cell at a place, made when it has none.
	 * @param {number} row
	 * @param {number} col
	 */
	cellAt(row, col) {
		const cells = (this.sheet.cells ??= []);
		let cell = cells.find((/** @type {any} */ one) => one.row === row && one.col === col);
		if (cell === undefined) {
			cell = { row, col };
			cells.push(cell);
		}
		return cell;
	}

	/** The sheet as the person left it, handed over whole: the server's from now on. */
	changed() {
		this.send(EventKind.Change, { Sheet: this.sheet });
	}

	/**
	 * The sheet drawn to what its frame shows and a part of a frame round it, filled out past it along the way it is
	 * scrolled on: a sheet scrolled down is not filled out across, a column more being a cell more in each of its rows (a
	 * second at a report's first scroll, 2026-12-11). The cells drawn anew are marked as taken — a fold turned changes the
	 * sheet's height, and its observer brings it here. Infinity draws it whole, the page printed.
	 * @param {number} ahead how much of a frame past what is seen
	 */
	fill(ahead) {
		if (this.table !== undefined && fillSheet(this.table, ahead))
			this.selection.mark();
	}

	dispose() {
		this.resized.disconnect();
	}

	/** @param {number} state */
	showComposeState(state) {
		if (state === this.composeState)
			return;
		this.composeState = state;
		// …the sheet saying it waits itself: the window's sign of a call waited on yields to it (window.css, `.busy`)
		this.setAttribute('aria-busy', String(state === ComposeState.Composing));
		this.composing.hidden = state === ComposeState.Composed;
		this.composing.replaceChildren();
		if (state === ComposeState.Composing)
			this.composing.append(document.createElement('wa-spinner'));
		this.composing.append(state === ComposeState.Composing ? _('Composing...')
			: _('The settings have changed. Press Compose to build the report.'));
	}
}

// The page printed — by the menu's Print or the browser's own: every sheet drawn whole, as paper shows it, and drawn to
// its frame again after.
addEventListener('beforeprint', () => {
	for (const box of /** @type {NodeListOf<Spreadsheet>} */ (document.querySelectorAll('oes-spreadsheet')))
		box.fill(Infinity);
});
addEventListener('afterprint', () => {
	for (const box of /** @type {NodeListOf<Spreadsheet>} */ (document.querySelectorAll('oes-spreadsheet')))
		box.fill(0);
});

defineControl('Spreadsheet', Spreadsheet);
