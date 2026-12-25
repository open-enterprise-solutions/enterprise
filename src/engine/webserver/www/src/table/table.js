// A TABLE (Table) — its command bar, its columns (the node's children: TableColumn, and a ColumnLayout's own),
// and its rows, read by pages from the server and never all at once: a list is paged in the engine, and pretending
// otherwise on the way to the browser would mean reading a whole catalogue to draw twenty lines of it. The grid is
// Tabulator (vendor/tabulator), loaded only when a form has a table on it, and on a narrow screen it folds the columns
// that do not fit into the row they belong to. The thin client's table (frmclient/visualView/ctrl/tableBox.cpp) is
// the one this follows.
//
// The first page comes in the State (Rows, protocol 5) or is fetched — a reset with no anchor, which the server reads
// from the top, or around the row it stands on with as many rows ahead as the page, the page saying how many came
// (Before); the next ones are fetched as the person scrolls — after the last row held (Direction 1) and before the
// first (Direction -1), keyset, never an offset.
// A new Version is the rows read anew IN PLACE: around the row at the top of the window, which stays where it stood —
// from the State's page when it holds that row, else fetched. A read is one of a generation: a page asked before the
// rows were read anew is dropped when it comes.
//
// ⭐ A WINDOW OF ROWS, NOT ALL OF THEM — the thin client's (frmclient/win/ctrls/dataview, datavgen.paged.cpp): a page is
// as many rows as the window shows, asked when fewer than `slack` rows are left past its edge the way the person goes,
// and the rows held are kept to the window and `slack` on each side — the side left behind let go, never a row on view
// nor the current one. Read to the end of a long list, the browser holds what it shows, not the list. So the grid's own
// scrollbar would measure nothing; the thin client's stands beside it instead (updatePager): three places — at the
// top, in the middle, at the bottom — from whether there are rows before and after the window, not from a length
// nobody knows.
//
// What the person does goes back as the thin client's table sends it: the cursor moved (Row, held until the next call),
// a row activated (Open {Row}) — its cell's editor opened at once when the row has one that may be edited, else the one
// the server opens (State's Edit) — a sortable header clicked (Sort {Column}), a column's edge dragged (Resize, held), a
// cell typed into (Input) and committed (Change {Row, Column, Text}), an editor's button (Select, Open, Clear {Row,
// Column}), a box toggled — a Flag column's, or a boolean's editor in an Input's (Toggle {Row, Column, Checked}). The cell
// shows the server's text, never the one typed: what the server takes comes back with the rows read anew, and an edit it
// refused leaves the cell as it was. What a column's cells are for is its View (a box, typed into, shown — ColumnView).
//
// HOW IT SHOWS ITS ROWS is the State's ViewMode, the person's to switch (the bar's View mode, a question of the server's):
// every row flat (List); one level, a folder activated entered and the folders it stands in frozen over its rows, one of
// them activated gone back out of (Hierarchical, the thin client's crumbs); or the hierarchy in place, a folder opened
// by its expander (Tree). Every read names its level (Parent). A tree's rows opened stay held: only the top level is
// paged, and what the window lets go of applies to a flat level alone.
//
// WHAT THE CURSOR STANDS ON is the table's RowSelectionMode: the row, or the cell, its row tinted (the thin client's). A
// second click on the cell it stands on opens the cell's editor, and the keys are the data view's (pressKey).
//
// HOW MANY ROWS ARE PICKED OUT is its SelectionMode: the cursor's alone, or several beside it - Ctrl adds a row and lets it
// go, Shift takes the rows from the one the picking began at. They go with the cursor's Row (Rows, by their handles, in the
// order they stand) and last while the rows are not read anew: a row read again has a new handle.
//
// THE FIRST COLUMN'S CELL is the row's as much as its own, as the thin client draws it: the step in, the expander, the
// row's picture, what the cell shows (firstCell). A row with a Group is that caption alone, across the whole line.

import { ColumnView, Control, EventKind, colour, defineControl, onFill, textWidth } from '../controls/control.js';
import { CommandBar, shortcutCommand } from '../controls/commandBar.js';
import { InputMask } from '../controls/inputMask.js';
import { TextEditor } from '../controls/textEditor.js';
import { popupMenu } from '../window/popup.js';
import { ColumnSizer, fitColumns, sliver } from './columnSizer.js';
import { RowDrawing } from './rowDrawing.js';
import { readPage, recordOf } from './rows.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */
/** @typedef {import('tabulator').TabulatorFull} TabulatorFull */

/** The rows held past the window on each side (the thin client's kBufferSlack). */
const slack = 5;

// Which way a fetch reads from its Anchor (ibTable::ibDirection) — or the folders it lies in, from the top.
export const Direction = Object.freeze({ Backward: -1, Reset: 0, Forward: 1, Ancestors: 2 });

// A header's alignment (wx's flags).
const centred = 0x100;
const right = 0x200;

// What a column's header shows (ibState::ibRepresentation): its picture alone.
const pictureOnly = 2;

// How a column group lays its columns (ibColumnGroupKind): side by side, one under the other in one column, in one cell.
const sideBySide = 0;
const oneUnderAnother = 1;
const inCell = 2;

// A command that edits (eStartEditingFlag): the current row's editor is opened before it goes.
const startEditing = 0x1000;

// A context menu's entry that is a group (ibCommandBar::ibKind): its commands a submenu.
const group = 2;

// How a table shows its rows (ibTable::ibViewMode).
export const ViewMode = Object.freeze({ Tree: 0, Hierarchical: 1, List: 2 });

// What the cursor stands on (ibDataViewSelectionMode): the cell; otherwise its row.
const selectCell = 0;

// How many rows are picked out (ibTable::ibSelectionMode): several; otherwise the cursor's alone.
const multiRow = 1;

// The window a table folds its columns in, the stylesheets' narrow one.
const narrowWindow = '(max-width: 40rem)';

/** A tree's step in, per level, in pixels — and how many of a folder's rows one read asks for. */
const treeIndent = 16;
const treeBatch = 100;

/** How long a second click on the cursor's cell waits for the double click it may be (the data view's rename timer). */
const secondClickDelay = 100;

/** @type {Promise<typeof import('tabulator').TabulatorFull> | null} */
let loading = null;

/** The grid, and its stylesheet, fetched once — and only for a form that has a table. */
function loadGrid() {
	if (loading === null) {
		const sheet = document.createElement('link');
		sheet.rel = 'stylesheet';
		sheet.href = new URL('../../vendor/tabulator/6.6.1/tabulator.min.css', import.meta.url).href;
		document.head.append(sheet);
		loading = import('tabulator').then(({ TabulatorFull }) => {
			TabulatorFull.extendModule('layout', 'modes', { fitColumns });
			return TabulatorFull;
		});
	}
	return loading;
}

class Table extends Control {
	// A table's own: white — the theme's table.
	/** @type {[string, string]} */
	static platformBackground = ['rgb(255,255,255)', 'var(--oes-table-bg)'];

	/** @param {ProtocolNode} node */
	build(node) {
		this.bar = new CommandBar(this);
		// The grid, and beside it the scrollbar over the window of rows it holds.
		this.frame = document.createElement('div');
		this.frame.className = 'grid-frame';
		this.host = document.createElement('div');
		this.host.className = 'grid';
		this.pager = document.createElement('div');
		this.pager.className = 'pager';
		this.thumb = document.createElement('div');
		this.thumb.className = 'thumb';
		this.pager.append(this.thumb);
		this.frame.append(this.host, this.pager);
		this.append(this.bar.element, this.frame);
		/** @type {TabulatorFull | null} */
		this.table = null;
		/** @type {Promise<TabulatorFull> | null} */
		this.built = null;
		/** @type {RowDrawing | null} the rows drawn anew, once the grid is built */
		this.rowDrawing = null;
		this.disposed = false;
		this.drawnColumns = '';
		/** @type {Map<string, {said: number, width: number}>} what each column asks for, and what the server had said by then */
		this.askedWidths = new Map();
		/** the rows read carry pictures: the first column's lead counts one (drawColumns) */
		this.rowPictures = false;
		/** @type {ProtocolNode[]} what stands directly under the table, as the server has it, the hidden columns too — the
		 *  columns laid from it (drawColumns) */
		this.columnNodes = [];
		/** @type {number | undefined} the Version of the rows held */
		this.version = undefined;
		/** the reads of the rows held — a page asked under an older one is dropped */
		this.generation = 0;
		/** the rows held reach the top, the bottom */
		this.begin = true;
		this.end = true;
		/** the scrollbar over the window is shown — rows lie beyond it */
		this.paged = false;
		this.firstHandle = 0;
		this.lastHandle = 0;
		this.fetchingAhead = false;
		this.fetchingBack = false;
		/** where the window stood at the last scroll — which way the person goes */
		this.scrolled = 0;
		/** the table was out of sight at the last change of its size: its window has lost its place (comeBack) */
		this.outOfSight = false;
		/** the row and the column the cursor stands on */
		this.currentRow = 0;
		this.currentColumn = 0;
		/** @type {Set<number>} the rows picked out, by their handles, when they are not the cursor's alone (SelectionMode) */
		this.selectedRows = new Set();
		/** the row Shift picks from: the last one gone to without it */
		this.rangeRow = 0;
		/** the column under the last press — one of a group's drawn in one grid column */
		this.pressedColumn = 0;
		/** the last press was inside a cell's editor: the editor's, no move of the cursor */
		this.pressedEditor = false;
		/** the table had the focus as the last press came: a click on the cursor's cell is then a second one */
		this.pressedFocused = false;
		/** @type {ReturnType<typeof setTimeout> | undefined} a second click, waiting to open the editor */
		this.secondClick = undefined;
		/** the keys put the current column: on a row selected whole, its cell is marked */
		this.columnByKeys = false;
		/** @type {number | undefined} how its rows are shown (the State's ViewMode) */
		this.viewMode = undefined;
		/** @type {any[]} the folders it stands in, the outermost first — the Hierarchical view's records of them */
		this.crumbs = [];
		/** the cursor stands on a cell, not on a row */
		this.cellMode = false;
		/** @type {Element | null} the row and the cell marked as the cursor's */
		this.markedRow = null;
		this.markedCell = null;
		/** the first rows are in the grid: {@link Control#drawing} */
		this.drawn = () => {};
		this.drawing = new Promise((resolve) => { this.drawn = resolve; });
		/** @type {Map<number | undefined, string>} the rows written again in place, each as it was said last (drawChanged) */
		this.changed = new Map();
		/** @type {string | null} a row activated, a command run: the server may open a cell's editor in the answer, and it is
		 *  opened here - unless it is the Edit its State had by then (as JSON) */
		this.awaitEdit = null;
		/** @type {{editor: TextEditor, column: number} | null} the cell's editor while it is open */
		this.openEditor = null;
		/** @type {(() => void) | null} rows read anew while a cell's editor stood open: the read, done as it closes */
		this.awaitReload = null;
		/** @type {ProtocolNode | undefined} the table's standard commands, as its State offers them */
		this.contextMenu = undefined;
		this.host.addEventListener('pointerdown', (event) => {
			this.pressedColumn = columnUnder(event.target);
			this.pressedEditor = event.target instanceof Element && event.target.closest('.cell-editor') !== null;
			this.pressedFocused = this.host.contains(document.activeElement);
		}, true);
		// A press on a row leaves the focus on the table: on a cell it would go with the cell, which the grid draws anew.
		this.host.addEventListener('mousedown', (event) => {
			const row = event.target instanceof Element && event.target.closest('.cell-editor') === null
				? /** @type {HTMLElement | null} */ (event.target.closest('.tabulator-row')) : null;
			if (row === null)
				return;
			const focus = () => this.host.focus({ preventScroll: true });
			// One that can be dragged (rowsTable.js) keeps its press, stopped it starts no drag: the focus comes after it.
			if (row.draggable) {
				setTimeout(focus);
				return;
			}
			event.preventDefault();
			focus();
		});
		this.listenPager();
		// A window grown taller shows more rows than are held past it: read on, and the scrollbar placed again.
		/** the size the rows and the columns were drawn to; none — to be drawn anew once the table is on show (fit) */
		this.fitted = { width: 0, height: 0 };
		this.resized = new ResizeObserver(() => {
			this.comeBack();
			this.fit();
			this.updatePager();
			this.fill();
		});
		this.resized.observe(this.frame);
		this.listenKeys();
		this.update(node);
	}

	/**
	 * The grid drawn to its size once it is wider or narrower, or higher than its rows were drawn for — and once what it took
	 * out of sight has a size to be drawn to. Not as it is merely shown again, a tab gone back to, nor as it gets lower: the
	 * grid's own watch (its autoResize) draws every row anew then — half of what going between two tabs took (2026-12-28).
	 */
	fit() {
		const { width, height } = this.drawnSize();
		if (this.table === null || height === 0 || (width === this.fitted.width && height <= this.fitted.height))
			return;
		const whole = this.fitted.height === 0;
		this.fitted = { width, height };
		this.table.redraw(whole);
	}

	/** The size there is to draw the rows and the columns to; none while the table is out of sight. */
	drawnSize() {
		return { width: this.frame.clientWidth, height: this.frame.clientHeight };
	}

	/**
	 * The window put back where it stood over its rows, as the table comes into sight again: hidden — its tab behind
	 * another, a page of a notebook not on show — the browser took its scroll away, and the table, standing at the top,
	 * read the rows before it and showed them, not the row the person had left (a list under a dialog it opened and
	 * closed, #957).
	 */
	comeBack() {
		const holder = this.holder();
		if (holder === null)
			return;
		if (holder.clientHeight === 0) {
			this.outOfSight = true;
			return;
		}
		if (!this.outOfSight)
			return;
		// …once the grid has drawn its rows again, in the frame after this one: before that the window has nothing to
		// scroll over and stays at the top.
		requestAnimationFrame(() => {
			this.outOfSight = false;
			const shown = this.holder();
			if (shown !== null && shown.clientHeight > 0 && shown.scrollTop !== this.scrolled)
				shown.scrollTop = this.scrolled;
		});
	}

	/**
	 * The focus on the rows: the keys are theirs.
	 * @param {FocusOptions} [options]
	 */
	focus(options) {
		this.host.focus(options);
	}

	/** …and not its bar's search. */
	async takeFocus() {
		this.focus({ preventScroll: true });
	}

	/** @param {ProtocolNode} node */
	update(node) {
		this.bar.update(this.state(node).CommandBar);
		this.contextMenu = this.state(node).ContextMenu;
		this.host.classList.toggle('no-header', node.Header === false);
		this.host.classList.toggle('no-horizontal-lines', node.HorizontalLines === false);
		this.host.classList.toggle('no-vertical-lines', node.VerticalLines === false);
		this.host.style.setProperty('--oes-header-lines', String(node.HeaderHeight ?? 1));
		this.host.style.setProperty('--oes-footer-lines', String(node.FooterHeight ?? 1));
		this.cellMode = node.RowSelectionMode === selectCell;
		this.host.classList.toggle('select-cell', this.cellMode);
		this.severalRows = node.SelectionMode === multiRow;
		return true;
	}

	/**
	 * What the person did, sent — and a command of the table's (its bar's, its context menu's) that edits opens the
	 * current row's editor before it goes, or awaits the one the server opens, as it does on a line it made (Add, Copy): the
	 * thin client's CallAsAction.
	 * @param {number} kind
	 * @param {any} [args]
	 */
	send(kind, args) {
		if ((kind === EventKind.Command || kind === EventKind.Action)
			&& (((args?.Id ?? 0) & startEditing) === 0 || !this.editCurrentRow()))
			this.awaitEdit = JSON.stringify(this.state(this.node).Edit ?? null);
		return super.send(kind, args);
	}

	/**
	 * Edit → Find over the table (window.js, findOnShow; the thin client's OnFind): to the server with what the dialog
	 * says, which puts the cursor on the next row holding the text — the cursor's Row, held, goes before it — and says
	 * when none does.
	 * @param {import('../window/find.js').Asked} asked
	 */
	find({ sought, wholeWord, matchCase, down }) {
		this.send(EventKind.Find, { Text: sought, Down: down, MatchCase: matchCase, WholeWord: wholeWord });
		return true;
	}

	/**
	 * The columns are a header, and the rows follow the State's Version.
	 * @param {ProtocolNode} node
	 */
	drawChildren(node) {
		const state = this.state(node);
		const mode = state.ViewMode ?? ViewMode.Hierarchical;
		const switched = this.viewMode !== undefined && this.viewMode !== mode;
		this.viewMode = mode;
		this.columnNodes = node.NodeChildren ?? [];
		// …what the text typed in the open cell may be: its column's State says it.
		if (this.openEditor)
			this.openEditor.editor.showChoices(this.stateOfColumn(this.columnNodes, this.openEditor.column) ?? {});
		this.drawColumns(node).then(() => {
			if (this.disposed)
				return;
			if (state.CurrentColumn)
				this.currentColumn = state.CurrentColumn;
			if (state.Version !== this.version)
				this.changed.clear();   // the rows are read anew
			// …and the level the server left: the top, said once (Parent) — a list's setting replaced, its groups the old
			// arrangement's. Unheard, the old group was read again and its crumb stood over the flat rows.
			const left = state.Parent !== undefined && this.crumbs.length > 0;
			/** @type {Promise<any> | undefined} the rows on their way */
			let read;
			if (switched || left) {
				// Another way of showing them: read from nothing, no folder stood in. The State's page is of the mode just
				// left unless its Version moved with the switch.
				// …and stood on the row the server names, else on its own: between a tree and a Hierarchical view the row is
				// the same and the server says none (its AfterReset), as the thin client takes its row into the new mode (its
				// SetViewMode). Read from the top, the row was lost (Max, 2026-12-07: "it is lost when you change the view").
				this.crumbs = [];
				const moved = state.Version !== this.version;
				this.version = state.Version;
				read = this.load(moved ? state.Rows : undefined, state.CurrentRow ?? this.currentRow);
			}
			else if (state.Version !== this.version) {
				const first = this.version === undefined;
				this.version = state.Version;
				read = first ? this.load(state.Rows, state.CurrentRow ?? 0) : this.reload(state.Rows, state.CurrentRow ?? 0);
			}
			else {
				this.drawChanged(state.Changed);
				if (state.CurrentRow)
					this.select(state.CurrentRow);
				else
					this.markCursor();
			}
			if (this.awaitEdit !== null && state.Edit !== undefined && JSON.stringify(state.Edit) !== this.awaitEdit) {
				this.awaitEdit = null;
				const { Row: handle, Column: column } = state.Edit;
				// …once its row is here: a line just made comes with the rows read anew.
				Promise.resolve(read).then(() => {
					const cell = this.rowOf(handle)?.getCells().find((one) => columnsOf(one).includes(column));
					if (cell !== undefined && this.openEditor === null)
						this.editIn(cell, column);
				});
			}
		});
	}

	/**
	 * The rows the server wrote again in place (the State's Changed): a value typed into a cell, what followed from it in its
	 * row. Their cells are drawn anew — the one being typed in as its editor closes — and nothing else: no row is read, the
	 * scroll and the cursor are where they were. Said with every frame, so those said already are left as they are: a page
	 * read since may hold them newer.
	 * @param {ProtocolNode | undefined} changed
	 */
	drawChanged(changed) {
		for (const node of changed?.NodeChildren ?? []) {
			const said = JSON.stringify(node);
			const row = this.changed.get(node.NodeId) !== said ? this.rowOf(node.NodeId) : null;
			this.changed.set(node.NodeId, said);
			if (row === null)
				continue;
			const record = row.getData();
			for (const field of Object.keys(record).filter((one) => /^[a-z]\d+$/.test(one)))
				delete record[field];
			Object.assign(record, recordOf(node));
			for (const cell of row.getCells()) {
				cell._cell.value = record[cell.getField()];   // …what the grid puts back as an editor closes
				if (cell.getElement().querySelector('.cell-editor') === null)
					cell._cell.layoutElement();
			}
		}
	}

	/**
	 * A column's State, wherever among the groups it stands; null — it is not in the table.
	 * @param {ProtocolNode[]} nodes
	 * @param {number} column
	 * @returns {ProtocolNode | null}
	 */
	stateOfColumn(nodes, column) {
		for (const node of nodes) {
			if (node.ControlId === column)
				return this.state(node);
			const found = this.stateOfColumn(node.NodeChildren ?? [], column);
			if (found !== null)
				return found;
		}
		return null;
	}

	/**
	 * The columns as the grid takes them — the first shown with what firstCell puts before its value (form.css .first-cell):
	 * the expander's place, a button's touch-sized on a coarse pointer in a tree, and the row's picture when the rows read
	 * carry one (rowPictures), each with the gap after it. The table's own, added to what the column asks for, as the
	 * desktop's lead is (ibWidthRange::lead).
	 * @param {ProtocolNode} node the table's own — its footer and its frozen columns; the columns are columnNodes
	 */
	definitions(node) {
		const definitions = this.columnNodes.flatMap((child) => this.definitionsOf(child, node));
		const first = columnsIn(definitions).find((definition) => definition.visible !== false);
		if (first !== undefined) {
			const root = getComputedStyle(document.documentElement);
			const rem = parseFloat(root.fontSize);
			const expander = this.viewMode === ViewMode.Tree && matchMedia('(pointer: coarse)').matches ? touchSize()
				: parseFloat(this.fontStyle().fontSize);
			const lead = Math.ceil(expander + 0.2 * rem + (this.rowPictures ? 16 + 0.2 * rem : 0));
			// …a group drawn as one: on its first track, the first line's first column's (formatCell), as the desktop's
			// expander is its first column's and the lead is on the slot that holds it.
			const laid = first.formatterParams.placed;
			const placed = laid === undefined ? undefined
				: { ...laid, tracks: laid.tracks.map((track, n) => n === 0 ? track + lead : track) };
			first.formatterParams = { ...first.formatterParams, first: true, lead, ...(placed !== undefined ? { placed } : {}) };
			first.minWidth += lead;
			first.width += lead;
			// Never folded under the row in a narrow window: with every column folded there is no row to see.
			first.responsive = 0;
		}
		// The columns frozen at the left (its FreezeCol).
		const frozen = node.FreezeCol ?? 0;
		if (frozen > 0)
			definitions.slice(0, frozen).forEach((definition) => { definition.frozen = true; });
		return definitions;
	}

	/**
	 * The columns, laid again only when they differ from the ones drawn.
	 * @param {ProtocolNode} node
	 * @returns {Promise<TabulatorFull>}
	 */
	drawColumns(node) {
		const definitions = this.definitions(node);
		const drawn = signatureOf(definitions);
		return this.grid(definitions, node).then((table) => {
			if (!this.disposed && drawn !== this.drawnColumns) {
				this.drawnColumns = drawn;
				// In a narrow window the grid folds its columns away from the last, and goes on from the one it came to among the
				// columns before these: begun anew, or it folds the first of them and leaves the others past the edge.
				const folding = /** @type {any} */ (table).modules.responsiveLayout;
				if (folding !== undefined)
					Object.assign(folding, { index: 0, hiddenColumns: [] });
				table.setColumns(definitions);
				this.fitted = this.drawnSize();
			}
			return table;
		});
	}

	/** The font its columns are measured in: its own — the page's, which it takes, while it stands in nothing drawn yet. */
	fontStyle() {
		const own = getComputedStyle(this.host);
		return own.fontSize !== '' ? own : getComputedStyle(document.body);
	}

	/**
	 * The grid, built once with its first columns — and the rows frozen at its top (its FreezeRow), which the grid
	 * takes only as it is built.
	 * @param {object[]} definitions
	 * @param {ProtocolNode} node
	 * @returns {Promise<TabulatorFull>}
	 */
	grid(definitions, node) {
		if (this.built !== null)
			return this.built;
		this.drawnColumns = signatureOf(definitions);
		this.built = loadGrid().then((Grid) => new Promise((resolve) => {
			const table = new Grid(this.host, {
				index: 'handle',
				height: '100%',
				layout: 'fitColumns',
				autoResize: false,   // its size is watched here (fit)
				// Folded only in a narrow window: anywhere else a table narrower than its columns scrolls, as the thin client's.
				responsiveLayout: matchMedia(narrowWindow).matches ? 'collapse' : false,
				placeholder: '',
				// The keys are the table's own (pressKey), not the grid's scrolling.
				keybindings: false,
				// A column dragged by its header, where the columns are a row of them: a group holds its own.
				movableColumns: (node.NodeChildren ?? []).every((child) => child.NodeType === 'TableColumn'
					&& child.Reorderable !== false),
				// A row the grid draws as the window comes to it: the cursor, a crumb and a group's caption are marked as it is.
				rowFormatter: (row) => {
					const record = row.getData();
					row.getElement().classList.toggle('crumb', record.crumb === true);
					row.getElement().classList.toggle('group-row', Boolean(record.group));
					// Tab is the table's (pressKey): a cell with an editor is no stop of the page's.
					for (const cell of row.getElement().querySelectorAll('.tabulator-cell[tabindex]'))
						cell.removeAttribute('tabindex');
					if (record.handle === this.currentRow)
						this.markCursor();
				},
				// A cell's editor opens as the row is activated, as the desktop's does — a click only moves the cursor.
				editTriggerEvent: 'dblclick',
				frozenRows: node.FreezeRow > 0 ? node.FreezeRow : 0,
				columns: definitions,
				data: [],
			});
			table.on('tableBuilt', () => {
				// Taken away while it was built: nothing is drawn into a form gone.
				if (this.disposed) {
					table.destroy();
					return;
				}
				this.table = table;
				this.rowDrawing = new RowDrawing(table, (top) => this.scrollTo(top));
				this.listen(table);
				resolve(table);
			});
		}));
		return this.built;
	}

	/** @param {TabulatorFull} table */
	listen(table) {
		table.on('cellClick', (event, cell) => {
			if (this.pressedEditor || cell.getRow().getData().crumb === true)
				return;
			const column = this.pressedColumn || idOf(cell.getField());
			const second = this.pressedFocused && !event.shiftKey && !event.ctrlKey && !event.metaKey && cell.getRow().getData().handle === this.currentRow && column === this.currentColumn;
			this.sendCursor(cell, this.pickRows(cell.getRow().getData().handle, event));
			// The file manager's rule, the data view's: a click on the cell the cursor stands on opens its editor.
			if (second && mayEdit(cell, column))
				this.secondClick = setTimeout(() => this.editIn(cell, column), secondClickDelay);
		});
		table.on('cellDblClick', (event, cell) => {
			clearTimeout(this.secondClick);
			if (!this.pressedEditor)
				this.activate(cell);
		});
		// …and what a narrow window folded under a row, in no cell of it, is the row's too: pressed on its first cell shown.
		const firstOver = (/** @type {any} */ event, /** @type {any} */ row) => event.target.closest('.tabulator-responsive-collapse') === null
			? undefined : row.getCells().find((/** @type {any} */ one) => one.getColumn().isVisible());
		table.on('rowClick', (event, row) => {
			const cell = firstOver(event, row);
			if (cell !== undefined)
				this.sendCursor(cell, this.pickRows(row.getData().handle, event));
		});
		table.on('rowDblClick', (event, row) => {
			const cell = firstOver(event, row);
			if (cell !== undefined)
				this.activate(cell);
		});
		table.on('columnMoved', (column, columns) => this.sendMove(column, columns));
		table.on('rowContext', (event, row) => {
			const cell = row.getCells().find((one) => one.getElement().contains(/** @type {Node} */ (event.target)));
			if (cell !== undefined && row.getData().crumb !== true) {
				// …on one of the rows picked out, about all of them.
				this.sendCursor(cell, this.selectedRows.has(row.getData().handle) ? this.selectedRows : new Set());
				// The part pressed, of a group's cell: its own caption and text, not the group's whole.
				const part = partOf(cell, this.pressedColumn);
				const drawn = part === undefined ? cell.getElement()
					: cell.getElement().querySelector(`[data-column="${part.id}"]`) ?? cell.getElement();
				const title = part?.title ?? cell.getColumn().getDefinition().title ?? '';
				this.offerContextMenu(event, `${title} - ${/** @type {HTMLElement} */ (drawn).innerText.trim()}`);
				return;
			}
			this.offerContextMenu(event);
		});
		// …and past the last row: the data view offers them wherever among the rows it is pressed, on a row or not.
		this.host.addEventListener('contextmenu', (event) => {
			if (event.target instanceof Element && event.target.closest('.tabulator-row, .tabulator-header, .cell-editor') === null)
				this.offerContextMenu(event);
		});
		new ColumnSizer(table, (sized, dragged) => this.sendWidth(sized, dragged));
		table.on('scrollVertical', (top) => {
			// Hidden, the window has no place of its own: the browser put it at the top. Not a way the person went, and
			// not where it stands — it is put back as it comes into sight (comeBack).
			if (this.outOfSight || this.holder()?.clientHeight === 0)
				return;
			const direction = Math.sign(top - this.scrolled);
			this.scrolled = top;
			this.edge(direction);
			this.updatePager();
		});
	}

	/**
	 * A border dragged: the columns ask for what it left them with from now on — by what the server says of the others they
	 * would all be shared anew — and the server is told the one it was of; of a group drawn as one, each of its columns.
	 * @param {{field: string, width: number}[]} sized
	 * @param {string} dragged
	 */
	sendWidth(sized, dragged) {
		const { placed: laid, lead = 0 } = columnsIn(this.definitions(this.node)).find((one) => one.field === dragged).formatterParams;
		const width = sized.find((one) => one.field === dragged)?.width ?? 0;
		const told = laid === undefined ? [{ field: dragged, width }] : widthsIn(laid, lead, width);
		for (const one of [...sized, ...told])
			Object.assign(this.askedWidths.get(one.field) ?? {}, { width: one.width });
		this.drawnColumns = signatureOf(this.definitions(this.node));   // they stand so already
		for (const one of told)
			this.send(EventKind.Resize, { Column: idOf(one.field), Width: one.width });
	}

	/**
	 * A column dragged by its header, told where it now stands among the table's columns, the hidden ones too.
	 * @param {any} column
	 * @param {any[]} columns as they stand now
	 */
	sendMove(column, columns) {
		const id = idOf(column.getField());
		const order = columns.map((one) => idOf(one.getField()));
		const next = order[order.indexOf(id) + 1];
		const others = this.columnNodes.map((one) => one.ControlId).filter((one) => one !== id);
		this.send(EventKind.Move, { Column: id, Holder: 0, Position: next === undefined ? others.length : others.indexOf(next) });
	}

	/**
	 * A row double-clicked. In the Hierarchical view a folder is entered and a crumb gone back out of — the view's own,
	 * nothing for the server to open (the thin client's SetTopParent). Anything else is the row activated; the cell clicked
	 * opens its editor when it may be edited (the grid opens it).
	 * @param {any} cell
	 */
	activate(cell) {
		const record = cell.getRow().getData();
		if (record.crumb === true) {
			this.leave(record.handle);
			return;
		}
		if (this.viewMode === ViewMode.Hierarchical && record.container) {
			this.enter(record);
			return;
		}
		if (!this.isSubscribed(EventKind.Open) && mayEdit(cell, this.pressedColumn))
			this.send(EventKind.Open, { Row: record.handle });
		else
			this.activateRow(record.handle);
	}

	/**
	 * The desktop's ActivateRow, a double click's and Enter's: the row's current or first cell that may be edited opens its
	 * editor, and with none the server opens one if it will. What else activating it is the server decides — the row's
	 * object opened, a choice made. The server opens the editor too while the form answers the activation first (its
	 * Selection — subscribed to Open): the handler may leave the row as it is (#883).
	 * @param {number} handle
	 */
	activateRow(handle) {
		if (this.isSubscribed(EventKind.Open) || !this.editCurrentRow())
			this.awaitEdit = '';
		this.send(EventKind.Open, { Row: handle });
	}

	/**
	 * A folder entered: its level read, it frozen over its rows.
	 * @param {any} record
	 */
	enter(record) {
		return this.readLevel([...this.crumbs, { ...record, crumb: true }]);
	}

	/**
	 * A crumb activated: it and what stands in it gone, the level it stands in read.
	 * @param {number} handle
	 */
	leave(handle) {
		return this.readLevel(this.crumbs.slice(0, this.crumbs.findIndex((crumb) => crumb.handle === handle)));
	}

	/**
	 * The level the crumbs lead to, read from its top; the cursor stands on the row the server names, else on its first.
	 * A level refused stays unentered.
	 * @param {any[]} crumbs
	 */
	async readLevel(crumbs) {
		if (this.table === null)
			return;
		const generation = ++this.generation;
		const parent = crumbs.at(-1)?.handle ?? 0;
		const page = await this.fetch({ Direction: Direction.Reset, Parent: parent, Count: this.perPage() + slack, Before: 0 });
		if (page === null || generation !== this.generation || this.table === null)
			return;
		this.crumbs = crumbs;
		const read = readPage(page);
		await this.setRows(read.records);
		this.take(read);
		this.scrollTo(0);
		if (read.current !== 0)
			this.select(read.current, false);
		else if (read.records.length > 0)
			this.moveCursor(read.records[0].handle, this.currentColumn);
		this.updatePager();
		this.fill();
	}

	/**
	 * The rows of a read anew, the crumbs frozen over them.
	 * @param {any[]} records
	 * @param {boolean} [inPlace] the window stays where it stands
	 */
	async setRows(records, inPlace = false) {
		if (this.table === null)
			return;
		// Whether its rows carry pictures is known only once they are read: the first column's lead counts one.
		const pictures = records.some((record) => Boolean(record.picture));
		if (pictures !== this.rowPictures) {
			this.rowPictures = pictures;
			await this.drawColumns(this.node);
		}
		if (inPlace)
			await this.rowDrawing?.once(async () => { await this.table?.replaceData(records); });
		else
			await this.table.setData(records);
		this.fitted = this.drawnSize();
		if (this.crumbs.length > 0) {
			// A copy: the grid turns the rows it adds at the top round in place.
			await this.table.addData(this.crumbs.map((crumb) => ({ ...crumb })), true);
			for (const crumb of this.crumbs)
				this.rowOf(crumb.handle)?.freeze();
		}
	}

	/**
	 * A folder of the tree opened or closed by its expander.
	 * @param {any} row
	 */
	async toggle(row) {
		const record = row.getData();
		if (record.open)
			await this.collapse(row);
		else
			await this.expand(row);
		this.updatePager();
	}

	/**
	 * A folder of the tree opened: its rows read whole — after it, a level further in — and those of them that were open
	 * before a read anew opened again.
	 * @param {any} row
	 * @param {Set<string>} [wasOpen]
	 * @returns {Promise<any[]>} what it held
	 */
	async expand(row, wasOpen) {
		const record = row.getData();
		const generation = this.generation;
		const records = await this.readFolder(record);
		if (records === null || generation !== this.generation || this.table === null)
			return [];
		record.open = true;
		row.reformat();
		this.dispatchEvent(new CustomEvent('folder', { detail: { handle: record.handle, open: true } }));
		await this.table.addData(records.map((one) => ({ ...one })), false, row);
		if (wasOpen !== undefined)
			await this.reopen(records, wasOpen);
		this.markCursor();
		return records;
	}

	/**
	 * A folder of the tree opened with every folder in it (the keys' *).
	 * @param {any} row
	 */
	async expandWhole(row) {
		for (const record of await this.expand(row)) {
			const inner = record.container ? this.rowOf(record.handle) : null;
			if (inner !== null)
				await this.expandWhole(inner);
		}
	}

	/**
	 * A folder's rows, all of them — read ahead of the page too when the server stands inside it. Null when refused.
	 * @param {any} folder
	 */
	async readFolder(folder) {
		const level = (record) => ({ ...record, level: folder.level + 1, path: `${folder.path}/${keyOf(record)}` });
		const page = await this.fetch({ Direction: Direction.Reset, Parent: folder.handle, Count: treeBatch, Before: 0 });
		if (page === null)
			return null;
		const read = readPage(page);
		let records = read.records;
		for (let end = read.end; !end && records.length > 0;) {
			const next = await this.fetch({ Direction: Direction.Forward, Parent: folder.handle, Anchor: records.at(-1).handle, Count: treeBatch });
			if (next === null)
				return null;
			const more = readPage(next);
			records = [...records, ...more.records];
			end = more.end || more.records.length < treeBatch;
		}
		for (let begin = read.begin; !begin && records.length > 0;) {
			const next = await this.fetch({ Direction: Direction.Backward, Parent: folder.handle, Anchor: records[0].handle, Count: treeBatch });
			if (next === null)
				return null;
			const more = readPage(next);
			records = [...more.records, ...records];
			begin = more.records.length < treeBatch;
		}
		return records.map(level);
	}

	/**
	 * A folder of the tree closed: what stands in it let go of, the cursor moved onto it if it stood there.
	 * @param {any} row
	 */
	async collapse(row) {
		const record = row.getData();
		const rows = this.table?.getRows() ?? [];
		const inside = [];
		for (let at = rows.indexOf(row) + 1; at < rows.length && rows[at].getData().level > record.level; at++)
			inside.push(rows[at]);
		const cursorInside = inside.some((one) => one.getData().handle === this.currentRow);
		// Once for all of them: the grid lets go of the rows of an array one by one, and draws itself after each.
		await this.rowDrawing?.once(async () => { await this.table?.deleteRow(inside); });
		record.open = false;
		row.reformat();
		this.dispatchEvent(new CustomEvent('folder', { detail: { handle: record.handle, open: false } }));
		if (cursorInside)
			this.moveCursor(record.handle, this.currentColumn);
		else
			this.markCursor();
	}

	/**
	 * The folders open before a read anew, opened again — a row read again has a new handle, so they are known by the way
	 * to them: what their rows read. And one that comes up open (Open).
	 * @param {any[]} records
	 * @param {Set<string>} wasOpen
	 */
	async reopen(records, wasOpen) {
		for (const record of records) {
			if (record.container && (record.unfolded || wasOpen.has(record.path))) {
				const row = this.rowOf(record.handle);
				if (row !== null)
					await this.expand(row, wasOpen);
			}
		}
	}

	/** The keys of the rows — wherever in the grid the focus is (a click leaves it on the grid's window), but an editor. */
	listenKeys() {
		this.host.tabIndex = 0;
		this.host.addEventListener('keydown', (event) => {
			if (this.table === null || (event.target instanceof Element && event.target.closest('.cell-editor') !== null))
				return;
			// A command of the context menu whose key it is — on the cell the cursor is on, which the server was told.
			const command = shortcutCommand(this.contextMenu?.NodeChildren ?? [], event);
			if (command !== null) {
				event.preventDefault();
				this.send(EventKind.Action, { Id: command });
				return;
			}
			if (event.ctrlKey || event.altKey || event.metaKey)
				return;
			if (this.pressKey(event.key, event.shiftKey))
				event.preventDefault();
		});
	}

	/**
	 * A key among the rows, the data view's (ProcessTableCharEvent): the arrows, a page, the ends; sideways and Tab a
	 * column, in a tree a folder closed, opened, its parent; + - * a folder; Enter activates; F2 and Space edit.
	 * @param {string} key
	 * @param {boolean} shift
	 * @returns {boolean} it was one of its
	 */
	pressKey(key, shift) {
		const rows = this.heldRows();
		const at = rows.findIndex((row) => row.getData().handle === this.currentRow);
		switch (key) {
		case 'ArrowUp': return this.goToRow(rows, at - 1, shift);
		case 'ArrowDown': return this.goToRow(rows, at + 1, shift);
		case 'PageUp': return this.goToRow(rows, at - (this.perPage() - 1), shift);
		case 'PageDown': return this.goToRow(rows, at + (this.perPage() - 1), shift);
		case 'Home': return this.goToRow(rows, 0, shift);
		case 'End': return this.goToRow(rows, rows.length - 1, shift);
		}
		const row = rows[at];
		if (row === undefined)
			return false;
		const record = row.getData();
		const folder = this.viewMode === ViewMode.Tree && record.container === true;
		const columns = row.getCells().flatMap(columnsOf);
		switch (key) {
		case 'ArrowLeft':
			if (this.moveColumn(columns, -1))
				return true;
			if (folder && record.open)
				this.toggle(row);
			else
				this.goToRow(rows, rows.slice(0, at).findLastIndex((one) => one.getData().level < record.level));
			return true;
		case 'ArrowRight':
			if (!folder)
				return this.moveColumn(columns, 1);
			if (record.open)
				this.goToRow(rows, at + 1);
			else
				this.toggle(row);
			return true;
		case 'Tab':
			return this.moveColumn(columns, shift ? -1 : 1) || this.tabToRow(rows[at + (shift ? -1 : 1)], shift);
		case '+':
			if (folder && !record.open)
				this.toggle(row);
			return true;
		case '-':
			if (folder && record.open)
				this.toggle(row);
			return true;
		case '*':
			if (folder && record.open)
				this.toggle(row);
			else if (folder)
				this.expandWhole(row).then(() => this.updatePager());
			return true;
		case 'Enter':
			this.activateRow(record.handle);
			return true;
		case 'F2':
		case ' ':
			this.editCurrentRow();
			return true;
		default:
			return false;
		}
	}

	/**
	 * The cursor on a row of those held, the place kept inside them, and the row brought into view.
	 * @param {any[]} rows
	 * @param {number} at
	 * @param {boolean} [shift] the rows on the way picked out
	 */
	goToRow(rows, at, shift = false) {
		const row = rows[Math.max(0, Math.min(rows.length - 1, at))];
		if (row === undefined)
			return false;
		const handle = row.getData().handle;
		this.moveCursor(handle, this.currentColumn, this.pickRows(handle, { shiftKey: shift }));
		row.scrollTo('nearest', false).catch(() => {});
		return true;
	}

	/**
	 * The cursor a column along its row. On a row selected whole the first press marks the first cell, and back past it the
	 * row is whole again (the data view's TryAdvanceCurrentColumn).
	 * @param {number[]} columns the row's
	 * @param {number} step
	 * @returns {boolean} false at the row's edge
	 */
	moveColumn(columns, step) {
		const place = columns.indexOf(this.currentColumn);
		const from = this.cellMode ? Math.max(0, place) : this.columnByKeys ? place : -1;
		const next = from + step;
		if (next < 0 && from === 0 && !this.cellMode) {
			this.columnByKeys = false;
			this.markCursor();
			return true;
		}
		if (next < 0 || next >= columns.length)
			return false;
		this.columnByKeys = true;
		this.moveCursor(this.currentRow, columns[next], this.selectedRows);
		this.markCursor();
		this.markedCell?.scrollIntoView({ block: 'nearest', inline: 'nearest' });
		return true;
	}

	/**
	 * Tab past a row's edge: the next row's first column, or the one before's last; with none the focus leaves the table.
	 * @param {any} row
	 * @param {boolean} back
	 */
	tabToRow(row, back) {
		if (row === undefined)
			return false;
		const columns = row.getCells().flatMap(columnsOf);
		this.columnByKeys = true;
		this.moveCursor(row.getData().handle, back ? columns.at(-1) : columns[0]);
		row.scrollTo('nearest', false).catch(() => {});
		return true;
	}

	/**
	 * A page read the way the person goes when fewer than `slack` rows are left past the window's edge — only that way:
	 * read the other way too, a window short of rows behind it jumped as its far side was let go (the thin client's
	 * OnScrollEvent).
	 * @param {number} direction 1 down, -1 up
	 */
	edge(direction) {
		const holder = this.holder();
		if (holder === null || holder.clientHeight === 0)
			return;
		const margin = slack * this.rowHeight();
		if (direction > 0 && holder.scrollHeight - holder.scrollTop - holder.clientHeight < margin)
			this.more();
		else if (direction < 0 && holder.scrollTop < margin)
			this.back();
	}

	/**
	 * Rows read while those held do not reach `slack` past the window — a short first page, a window grown: on, and back
	 * once there is nothing after them (a window read around the last row would otherwise hold that row alone, with no
	 * scroll to reach the rows before it). Not while the table is not on show (a notebook page behind another): with no
	 * height no number of rows would fill it, and the whole list was read; it is read when shown (the resize).
	 */
	fill() {
		const holder = this.holder();
		if (holder === null || holder.clientHeight === 0)
			return;
		if (holder.scrollHeight - holder.clientHeight >= slack * this.rowHeight())
			return;
		if (!this.end)
			this.more();
		else if (!this.begin)
			this.back();
	}

	/** The rows the window shows (the thin client's GetCountPerPage) — the size of a page. */
	perPage() {
		const holder = this.holder();
		return Math.max(1, Math.ceil((holder?.clientHeight ?? 0) / this.rowHeight()));
	}

	/** A row's height, as drawn; before any is, the touch target's. */
	rowHeight() {
		const row = /** @type {HTMLElement | null} */ (this.host.querySelector('.tabulator-row'));
		return row?.offsetHeight || touchSize();
	}

	/**
	 * The scrollbar over the window, the thin client's three-place one (datavgen.scrollbar.cpp): at the top with
	 * nothing before what is shown, at the bottom with nothing after it, in the middle with rows both ways; none at all
	 * when every row is held and on view. Out of sight it stays as it was: with no height every row fits, and the grid drawn
	 * anew for that let go of them all - gone back to, the table was empty.
	 */
	updatePager() {
		const holder = this.holder();
		if (holder === null || this.drawnSize().height === 0)
			return;
		const atTop = holder.scrollTop <= 0;
		const atBottom = holder.scrollTop + holder.clientHeight >= holder.scrollHeight - 1;
		const ahead = !this.end || !atBottom;
		const behind = !this.begin || !atTop;
		this.setPaged(ahead || behind);
		this.pager.dataset.thumb = ahead && behind ? 'middle' : behind ? 'bottom' : 'top';
	}

	/**
	 * The scrollbar there or not. It takes its room from the grid, whose columns fit the width: the grid's own watch over its
	 * size misses the first time, as the first rows come in, and the columns stood a scrollbar wider than the grid.
	 * @param {boolean} paged
	 */
	setPaged(paged) {
		if (paged === this.paged)
			return;
		this.paged = paged;
		this.frame.classList.toggle('paged', paged);
		this.table?.redraw();
	}

	/**
	 * What the scrollbar takes: a press beside the thumb turns a page that way, the wheel scrolls the rows, and the thumb
	 * dragged turns a page the way it went — let go at the very top, the list is read again from its first row (the
	 * thin client's snap to the start). Dragged, it follows the pointer and comes back to its place.
	 */
	listenPager() {
		/** @type {number | null} */
		let pressed = null;
		/** where the thumb rests and the track it moves in, as the drag began */
		let rest = new DOMRect();
		let track = new DOMRect();
		const page = (/** @type {number} */ direction) => {
			const holder = this.holder();
			if (holder !== null)
				holder.scrollTop += direction * holder.clientHeight;
		};
		this.pager.addEventListener('wheel', (event) => {
			const holder = this.holder();
			if (holder === null)
				return;
			event.preventDefault();
			holder.scrollTop += event.deltaY;
		}, { passive: false });
		this.pager.addEventListener('pointerdown', (event) => {
			event.preventDefault();
			if (event.target !== this.thumb) {
				const thumb = this.thumb.getBoundingClientRect();
				page(event.clientY < thumb.top ? -1 : 1);
				return;
			}
			pressed = event.clientY;
			rest = this.thumb.getBoundingClientRect();
			track = this.pager.getBoundingClientRect();
			this.thumb.setPointerCapture(event.pointerId);
		});
		this.thumb.addEventListener('pointermove', (event) => {
			if (pressed === null)
				return;
			const shift = Math.min(Math.max(event.clientY - pressed, track.top - rest.top), track.bottom - rest.bottom);
			this.thumb.style.translate = `0 ${shift}px`;
		});
		this.thumb.addEventListener('pointerup', (event) => {
			if (pressed === null)
				return;
			const shift = event.clientY - pressed;
			pressed = null;
			this.thumb.style.translate = '';
			if (rest.top + shift <= track.top && !this.begin)
				this.fromTop();
			else if (shift !== 0)
				page(Math.sign(shift));
		});
		this.thumb.addEventListener('pointercancel', () => {
			pressed = null;
			this.thumb.style.translate = '';
		});
	}

	/**
	 * The cursor moved to a cell — its row, and its column, one of a group's the one pressed — told when it moved (the
	 * thin client's SendCursor); the person going on lets an activation's editor go.
	 * @param {any} cell
	 * @param {Set<number>} [picked] the rows picked out with it
	 */
	sendCursor(cell, picked) {
		this.columnByKeys = false;
		this.moveCursor(cell.getRow().getData().handle, this.pressedColumn || idOf(cell.getField()), picked);
		this.markCursor();
	}

	/**
	 * The cursor moved here, marked and told - and the rows picked out with it, when they are not the row alone.
	 * @param {number} handle
	 * @param {number} column
	 * @param {Set<number>} [picked]
	 */
	moveCursor(handle, column, picked = new Set()) {
		const alike = picked.size === this.selectedRows.size && [...picked].every((one) => this.selectedRows.has(one));
		if (handle === this.currentRow && column === this.currentColumn && alike)
			return;
		if (handle !== this.currentRow)
			this.awaitEdit = null;
		this.currentRow = handle;
		this.currentColumn = column;
		this.selectedRows = picked;
		this.markCursor();
		/** @type {any} */
		const args = column !== 0 ? { Row: handle, Column: column } : { Row: handle };
		if (picked.size > 0)
			args.Rows = [...picked];
		this.send(EventKind.Row, args);
	}

	/**
	 * What is picked out as the cursor goes to a row: with Shift the rows from the one the picking began at, with Ctrl those
	 * picked already and this one, or without it when it was among them; with neither, or in a table of one row at a time -
	 * nothing beside the row.
	 * @param {number} handle
	 * @param {{shiftKey?: boolean, ctrlKey?: boolean, metaKey?: boolean}} keys
	 * @returns {Set<number>} in the order the rows stand
	 */
	pickRows(handle, { shiftKey, ctrlKey, metaKey }) {
		const picked = new Set();
		if (this.severalRows && shiftKey) {
			const rows = this.heldRows().map((row) => row.getData().handle);
			// …the row the cursor stood on as Shift went down, when none was gone to without it: kept, for the next step.
			if (!rows.includes(this.rangeRow))
				this.rangeRow = this.currentRow;
			const from = rows.indexOf(this.rangeRow);
			const to = rows.indexOf(handle);
			if (from >= 0 && from !== to)
				return new Set(rows.slice(Math.min(from, to), Math.max(from, to) + 1));
			return picked;
		}
		this.rangeRow = handle;
		if (!this.severalRows || !(ctrlKey || metaKey))
			return picked;
		const held = this.selectedRows.size > 0 ? this.selectedRows : new Set([this.currentRow]);
		const added = !held.has(handle);
		const shown = this.heldRows().map((row) => row.getData().handle);
		// …one the window has let go of is picked out still
		for (const one of [...held].filter((row) => !shown.includes(row)).concat(shown)) {
			if (one === handle ? added : held.has(one))
				picked.add(one);
		}
		return picked.size === 1 && picked.has(handle) ? new Set() : picked;
	}

	/**
	 * The cursor's marks where it stands: its row and, when it stands on cells or the keys put a column, its cell — the
	 * current column's, else the row's first shown (the data view's, a hidden column has no cell to mark); of a group
	 * drawn as one, that column's part.
	 */
	markCursor() {
		if (this.severalRows) {
			for (const one of this.heldRows())
				one.getElement().classList.toggle('selected-row', this.selectedRows.has(one.getData().handle));
		}
		const row = this.rowOf(this.currentRow);
		const element = row?.getElement() ?? null;
		if (this.markedRow !== element) {
			this.markedRow?.classList.remove('current-row');
			element?.classList.add('current-row');
			this.markedRow = element;
		}
		/** @type {Element | null} */
		let cell = null;
		if ((this.cellMode || this.columnByKeys) && row !== null) {
			const cells = row.getCells();
			const found = cells.find((one) => columnsOf(one).includes(this.currentColumn))
				?? cells.find((one) => one.getColumn().isVisible());
			cell = found?.getElement().querySelector(`[data-column="${this.currentColumn}"]`) ?? found?.getElement() ?? null;
		}
		if (this.markedCell !== cell) {
			this.markedCell?.classList.remove('current-cell');
			cell?.classList.add('current-cell');
			this.markedCell = cell;
		}
	}

	/**
	 * The current row's editor opened — in the current column when its cell may be edited, else the first that may
	 * (the desktop's EditCurrentRow); false when none may.
	 */
	editCurrentRow() {
		const row = this.rowOf(this.currentRow);
		if (row === null)
			return false;
		const cells = row.getCells();
		const current = cells.find((cell) => columnsOf(cell).includes(this.currentColumn)
			&& mayEdit(cell, this.currentColumn));
		if (current !== undefined) {
			this.editIn(current, this.currentColumn);
			return true;
		}
		for (const cell of cells) {
			const column = columnsOf(cell).find((one) => mayEdit(cell, one));
			if (column !== undefined) {
				this.editIn(cell, column);
				return true;
			}
		}
		return false;
	}

	/**
	 * Tab in a cell's editor, once it is closed: the next cell that may be edited, its editor opened — along the row, past its
	 * last the next row's first; Shift+Tab the other way. At the table's end none is.
	 * @param {number} handle the row's it stood in
	 * @param {number} column
	 * @param {number} step 1 on, -1 back
	 */
	editNext(handle, column, step) {
		const rows = this.heldRows();
		const at = rows.findIndex((row) => row.getData().handle === handle);
		if (at < 0)
			return;
		const taking = (/** @type {any} */ row) => (row?.getCells() ?? []).flatMap((/** @type {any} */ cell) => columnsOf(cell)
			.filter((one) => mayEdit(cell, one)).map((one) => ({ cell, column: one })));
		const here = taking(rows[at]);
		const next = here[here.findIndex((one) => one.column === column) + step] ?? taking(rows[at + step]).at(step > 0 ? 0 : -1);
		if (next === undefined)
			return;
		this.moveCursor(next.cell.getRow().getData().handle, next.column);
		next.cell.getRow().scrollTo('nearest', false).catch(() => {});
		this.editIn(next.cell, next.column);
	}

	/**
	 * A cell's editor opened on one of the columns it draws.
	 * @param {any} cell
	 * @param {number} column
	 */
	editIn(cell, column) {
		this.pressedColumn = column;
		cell.edit(true);
	}

	/**
	 * The desktop's OnContextMenu: the table's standard commands, as the server offers them, in the browser's menu's
	 * place; with none offered the browser's stays. A group's commands are a submenu, one with none left out; the command
	 * about the cell says it after its caption. The one picked goes back as Action {Id}.
	 * @param {MouseEvent} event
	 * @param {string} [cell] the cell it was asked on — «column - its text» — for the command about it (CurrentCell)
	 */
	offerContextMenu(event, cell = '') {
		/** @param {ProtocolNode[]} entries @returns {ProtocolNode[]} */
		const itemsOf = (entries) => entries.filter((entry) => entry.Kind !== group || (entry.NodeChildren?.length ?? 0) > 0)
			.map((entry) => ({ ...entry, NodeChildren: itemsOf(entry.NodeChildren ?? []),
				Caption: entry.CurrentCell === true && cell !== '' ? `${entry.Caption ?? ''}: ${cell}` : entry.Caption }));
		const items = itemsOf(this.contextMenu?.NodeChildren ?? []);
		if (items.length === 0)
			return;
		popupMenu(event, items, (id) => id !== null && this.send(EventKind.Action, { Id: id }), (id) => this.context.picture(id));
	}


	/**
	 * The width a column asks for: what the server says, unless a border dragged here since had it another (sendWidth).
	 * @param {string} field
	 * @param {number} said
	 */
	askedWidth(field, said) {
		const asked = this.askedWidths.get(field);
		if (asked?.said === said)
			return asked.width;
		this.askedWidths.set(field, { said, width: said });
		return said;
	}

	/**
	 * A column's definition for the grid. A group lays its columns as its Grouping says: side by side — each a column
	 * of the grid — or one under the other, or in one cell — one column of the grid drawing them all; with its title
	 * shown, the group's caption stands over them — not over an in-cell group drawn as one, whose header is its caption
	 * already. A column of the grid draws its parts (formatterParams): one for a column, a group's for a group drawn as one.
	 * @param {ProtocolNode} child
	 * @param {ProtocolNode} table
	 * @returns {object[]}
	 */
	definitionsOf(child, table) {
		const state = this.state(child);
		if (child.NodeType === 'ColumnLayout') {
			if (state.Visible === false)
				return [];
			const grouping = child.Grouping ?? oneUnderAnother;
			// …each child's own: a group inside, drawn as one, stays one part of this one's
			const members = (child.NodeChildren ?? []).map((one) => this.definitionsOf(one, table)
				.filter((definition) => definition.visible !== false)).filter((definitions) => definitions.length > 0);
			const columns = members.flat();
			const asOne = grouping !== sideBySide && columns.length > 1;
			const laid = asOne ? [this.joined(child, members, grouping, table)] : columns;
			return child.ShowTitle !== true || laid.length === 0 || asOne && grouping === inCell ? laid
				: [{ title: state.Caption ?? '', headerHozAlign: alignOf(child.HeaderAlign ?? centred), columns: laid }];
		}
		if (child.NodeType !== 'TableColumn')
			return [];
		const id = child.ControlId;
		const sortable = state.Sortable === true;
		// The width it asks for: its own, in pixels, or the characters its type needs (Chars) in the grid's font — a "0"
		// each — with the cell's two 0.3rem paddings and its rule (form.css).
		const asked = this.askedWidth(`c${id}`, Math.max(sliver, child.Width > 0 ? child.Width
			: Math.ceil((state.Chars ?? 0) * textWidth('0', this.fontStyle())
				+ 0.6 * parseFloat(getComputedStyle(document.documentElement).fontSize)) + 1));
		/** @type {Part} */
		const part = {
			id,
			view: child.View ?? ColumnView.Input,
			title: state.Representation === pictureOnly ? '' : state.Caption ?? '',
			typed: state.ReadOnly !== true && child.TexteditMode !== false,
			autoComplete: (state.Subscribed ?? []).includes(EventKind.AutoComplete),
			select: child.ButtonSelect !== false,
			open: child.ButtonOpen === true,
			clear: child.ButtonClear !== false,
			password: child.PasswordMode === true,
			multiline: child.MultilineMode === true,
			mask: InputMask.parse(state.Mask ?? ''),
			width: asked,
		};
		/** @type {any} */
		const definition = {
			title: part.title,
			field: `c${id}`,
			visible: state.Visible !== false && child.Visible !== false,
			// What it asks for: the columns share the table's width in proportion to it (columnSizer.js).
			width: asked,
			minWidth: sliver,
			headerSort: false,
			headerHozAlign: alignOf(child.HeaderAlign ?? 0),
			// The header's picture and sort are in the definition, so one changed draws the header again.
			// …the caption as the column has it: the grid says a blank one as a space of its own.
			titleFormatter: (_cell, header) => headerOf(this, part.title, header),
			titleFormatterParams: { picture: state.HeaderPicture ?? '', sort: state.Sort ?? 0, sortable,
				colour: child.HeaderColour ?? '' },
			// The sort is the server's: asked of it, the arrow and the rows come back with its answer.
			headerClick: sortable ? () => this.send(EventKind.Sort, { Column: id }) : undefined,
			// By its header alone, as the thin client's: an edge in every cell takes the click meant for the row.
			resizable: child.Resizable !== false ? 'header' : false,
			formatter: (cell, drawn) => formatCell(this, cell, drawn),
			formatterParams: { parts: [part], grouping: sideBySide },
			editor: cellEditor(this),
			// A double click opens it while the form does not answer the row's activation first (activate).
			editable: (cell) => !this.isSubscribed(EventKind.Open) && mayEdit(cell, this.pressedColumn),
		};
		// The footer, when the table shows one: the column's text and picture — the picture alone when its representation
		// says so, as the header's — where its FooterAlign puts them.
		if (table.Footer === true) {
			definition.bottomCalc = () => '';
			definition.bottomCalcFormatter = (cell, footer) => footerOf(this, footer);
			definition.bottomCalcFormatterParams = {
				text: state.Representation === pictureOnly ? '' : state.FooterText ?? '',
				picture: state.FooterPicture ?? '',
				align: alignOf(child.FooterAlign ?? 0),
			};
		}
		return [definition];
	}

	/**
	 * A group drawn as one column of the grid: its columns placed in a grid of their own (placed) — the header a cell over
	 * each column, an in-cell group's one, its own caption, shown or not, as the desktop draws it
	 * (ibDataViewColumnLayout::OwnsHeaderCell); the cells and the footer each column's under its title. A group inside
	 * it stays one part, laid as it says — an in-cell group under a column of a vertical one is one line of it; one whose
	 * columns stand side by side stands side by side in its line. It asks for its tracks' widths together, as columns
	 * side by side do.
	 * @param {ProtocolNode} group
	 * @param {any[][]} members each child's definitions, in order
	 * @param {number} grouping
	 * @param {ProtocolNode} table
	 */
	joined(group, members, grouping, table) {
		/** @type {(Part | Joined)[]} */
		const parts = members.map(memberOf);
		const title = grouping === inCell ? this.state(group).Caption ?? '' : titleOf(parts, grouping);
		const laid = placed({ parts, grouping, title });
		const width = laid.tracks.reduce((sum, track) => sum + track, 0);
		const footers = table.Footer === true ? Object.assign({}, ...members.flat().map(footersOf)) : undefined;
		const kind = kindOf(grouping);
		// The header and the footer are placed as its cells, read when they are drawn: the first column's track widened
		// too (drawColumns).
		/** @type {any} */
		const definition = {
			...(footers !== undefined ? {
				bottomCalc: () => '',
				bottomCalcFormatter: (cell, drawn) => drawFooters(this, drawn, definition.formatterParams.placed, kind),
				bottomCalcFormatterParams: { footers },
			} : {}),
			title,
			field: `g${group.ControlId}`,
			width: this.askedWidth(`g${group.ControlId}`, width),
			minWidth: sliver,
			headerSort: false,
			headerHozAlign: alignOf(group.HeaderAlign ?? 0),
			titleFormatter: () => drawTitles(definition.formatterParams.placed, kind),
			resizable: group.Resizable !== false ? 'header' : false,
			formatter: (cell, drawn) => formatCell(this, cell, drawn),
			formatterParams: { parts, grouping, placed: laid },
			editor: cellEditor(this),
			editable: (cell) => !this.isSubscribed(EventKind.Open) && mayEdit(cell, this.pressedColumn),
		};
		return definition;
	}

	/**
	 * The rows of the table's first Version: the page the State carries, or the first one fetched — and the row the
	 * server stands on, read around when the page does not hold it (a choice form opened on its value).
	 * A reset with no anchor is the server's to place (frmserver tableBox.cpp, Fetch): from the top, or around the row it
	 * stands on with rows ahead of it — the page says whether it is the top (Begin). Taken for the top whatever it said,
	 * a table standing on its last row came back as that one row with no way to the rows above it (a resumed session on
	 * the gallery's grown table, 2026-10-28).
	 * @param {ProtocolNode | undefined} rows
	 * @param {number} current
	 */
	async load(rows, current) {
		try {
			const generation = ++this.generation;
			const page = rows ?? await this.fetch({ Direction: Direction.Reset, Count: this.perPage() + slack, Before: 0 });
			if (page === null || generation !== this.generation || this.table === null)
				return;
			const read = readPage(page);
			// Room made for the scrollbar while there are no rows to draw again: put there after them, it had every row drawn twice
			// (an opening list spent most of its time on that, 2026-12-28).
			this.setPaged(!read.begin || !read.end || read.records.length * this.rowHeight() > (this.holder()?.clientHeight ?? 0));
			await this.setRows(read.records);
			this.take(read);
			if (this.viewMode === ViewMode.Tree)
				await this.reopen(read.records, new Set());
			const at = read.current || current;
			if (at !== 0 && !this.select(at))
				this.around(at);
			this.updatePager();
			this.fill();
		}
		finally {
			this.drawn();
		}
	}

	/**
	 * The list read again, the window at its top — the thumb let go at the very top. From the first row when the server
	 * reads from the top; else around the row it stands on, the rows ahead of it with it (see `load`), and the page is
	 * not taken for the top when it does not say so: the rows above stay to be read.
	 */
	async fromTop() {
		if (this.table === null)
			return;
		const generation = ++this.generation;
		const page = await this.fetch({ Direction: Direction.Reset, Count: this.perPage() + slack, Before: 0 });
		if (page === null || generation !== this.generation || this.table === null)
			return;
		const read = readPage(page);
		await this.setRows(read.records, true);
		this.take(read);
		this.scrollTo(0);
		this.restore(read);
		this.updatePager();
	}

	/**
	 * The rows read anew in place: around the row at the top of the window, which is put back where it stood — from
	 * the State's page when it holds that row (the server reads around its current row, which the person was at),
	 * else fetched with as many rows ahead of it.
	 * And stood on the row the server named with them, the thin client's road (its SetPagedRestoreSelection): found in the
	 * read, else in the folders it lies in, entered or opened. Left on the row it stood on, the client showed one row while
	 * the server stood on another — a child added stood hidden in its folder, and the next one went under it (Max,
	 * 2026-12-07: "the value tree glitches").
	 * @param {ProtocolNode | undefined} rows
	 * @param {number} [named] the row the server named with them (the State's CurrentRow)
	 */
	async reload(rows, named = 0) {
		if (this.table === null)
			return;
		const generation = ++this.generation;
		// …around a row of the level read: in a tree a row opened is another's, and the crumbs stand over the level.
		const visible = this.table.getRows('visible').filter((row) => row.getData().crumb !== true && !row.getData().level);
		const top = visible[0]?.getData().handle ?? 0;
		const place = this.placeOf(top);
		const wasOpen = new Set(this.table.getRows().filter((row) => row.getData().open).map((row) => row.getData().path));
		// A page of the top is no answer in a folder: there the level is read, whatever the State holds.
		const held = rows !== undefined && this.crumbs.length === 0
			&& (top === 0 || (rows.NodeChildren ?? []).some((row) => row.NodeId === top));
		const page = held ? rows : await this.fetch(top !== 0
			? { Direction: Direction.Reset, Anchor: top, Count: this.perPage() + slack, Before: slack }
			: { Direction: Direction.Reset, Count: this.perPage() + slack, Before: 0 });
		if (page === null || generation !== this.generation || this.table === null)
			return;
		const read = readPage(page);
		// The grid draws its rows anew, and an editor among them would go, committing what was typed so far: the answer
		// to one cell comes back while the person is already typing in the next. The row named is kept for that read: the
		// server names it once.
		if (this.host.querySelector('.cell-editor') !== null) {
			this.awaitReload = () => this.reload(undefined, read.current || named);
			return;
		}
		// …the rows picked out were others, by other handles
		this.selectedRows = new Set();
		this.rangeRow = 0;
		await this.setRows(read.records, true);
		this.take(read);
		if (this.viewMode === ViewMode.Tree)
			await this.reopen(read.records, wasOpen);
		await this.putBack(top, place);
		const at = read.current || named;
		if (at !== 0) {
			if (!this.select(at))
				await this.around(at);
		}
		else if (this.currentRow !== 0)
			this.select(this.currentRow, false);
		this.updatePager();
		this.fill();
	}

	/**
	 * The rows around one the page did not hold, it among them and selected — in the folders it lies in, when it lies in
	 * any (Ancestors; the thin client's model answers its data view so): entered in the Hierarchical view, frozen over its
	 * level; opened in the tree, from the top. A choice form opened on a value in a folder stood on no row.
	 * @param {number} handle
	 */
	async around(handle) {
		const generation = ++this.generation;
		const hierarchical = this.viewMode === ViewMode.Hierarchical;
		const answer = hierarchical || this.viewMode === ViewMode.Tree
			? await this.fetch({ Direction: Direction.Ancestors, Anchor: handle, Parent: 0 }) : null;
		if (generation !== this.generation || this.table === null)
			return;
		const folders = answer !== null ? readPage(answer).records : [];
		const crumbs = hierarchical ? folders.map((record) => ({ ...record, crumb: true })) : this.crumbs;
		const tree = !hierarchical && folders.length > 0;
		// …the tree's page is of the top, around the folder the way starts at.
		const page = await this.fetch({ Direction: Direction.Reset, Anchor: tree ? folders[0].handle : handle,
			Parent: crumbs.at(-1)?.handle ?? 0, Count: this.perPage() + slack, Before: slack });
		if (page === null || generation !== this.generation || this.table === null)
			return;
		this.crumbs = crumbs;
		const read = readPage(page);
		await this.setRows(read.records);
		this.take(read);
		for (const folder of tree ? folders : []) {
			const row = this.rowOf(folder.handle);
			if (row === null)
				break;
			await this.expand(row);
		}
		this.select(read.current || handle);
		this.updatePager();
	}

	/**
	 * What a page read says of the rows now held: the top when it says Begin, the bottom when it says End — the server's
	 * to say, which knows how many it read ahead of the page.
	 * @param {ReturnType<typeof readPage>} read
	 */
	take(read) {
		this.begin = read.begin;
		this.end = read.end;
		this.firstHandle = read.records[0]?.handle ?? 0;
		this.lastHandle = read.records.at(-1)?.handle ?? 0;
	}

	/** The page after the last row held, when there is one — and the rows above the window let go of. */
	async more() {
		if (this.end || this.fetchingAhead || this.lastHandle === 0 || this.table === null)
			return;
		const generation = this.generation;
		const count = this.perPage();
		this.fetchingAhead = true;
		try {
			const page = await this.fetch({ Direction: Direction.Forward, Anchor: this.lastHandle, Count: count });
			if (page === null || generation !== this.generation || this.table === null)
				return;
			const read = readPage(page);
			const top = this.shown()?.top ?? 0;
			await this.rowDrawing?.once(async () => {
				await this.table?.addData(read.records);
				await this.trimFront(top);
			});
			this.end = read.end || read.records.length < count;
			this.lastHandle = read.records.at(-1)?.handle ?? this.lastHandle;
			this.restore(read);
		}
		finally {
			this.fetchingAhead = false;
		}
		// Scrolled on past the page while it was read: the next one.
		this.edge(1);
		this.updatePager();
	}

	/** The page before the first row held, when the rows held do not reach the top — the window stays on its rows, and
	 * the rows under it are let go of. */
	async back() {
		if (this.begin || this.fetchingBack || this.firstHandle === 0 || this.table === null)
			return;
		const generation = this.generation;
		const count = this.perPage();
		this.fetchingBack = true;
		try {
			const first = this.firstHandle;
			const page = await this.fetch({ Direction: Direction.Backward, Anchor: first, Count: count });
			if (page === null || generation !== this.generation || this.table === null)
				return;
			const read = readPage(page);
			const bottom = (this.shown()?.bottom ?? 0) + read.records.length;
			await this.rowDrawing?.once(async () => {
				// A copy: the grid turns the rows it adds at the top round in place, and the page's first would be its last.
				await this.table?.addData([...read.records], true);
				await this.trimTail(bottom);
			});
			this.begin = read.records.length < count;
			this.firstHandle = read.records[0]?.handle ?? first;
			this.restore(read);
		}
		finally {
			this.fetchingBack = false;
		}
		this.edge(-1);
		this.updatePager();
	}

	/**
	 * The rows held kept to the window and `slack` on each side, the ones above let go of — never one on view or within
	 * `slack` of it; the window stays on its rows (the thin client's trim of the front).
	 *
	 * 🛑 THE CURRENT ROW IS LET GO OF TOO, unlike the thin client's, which pins it: the cursor stands on the first row of
	 * a list just opened, so a pinned one kept every row read past it — the whole list, scrolled to its end. The server
	 * keeps the current row; a page that brings it back selects it again (restore).
	 * @param {number} top the first row the window shows, by its number among them
	 */
	async trimFront(top) {
		const rows = this.heldRows();
		const cut = Math.min(rows.length - (this.perPage() + 2 * slack), top - slack);
		if (this.viewMode === ViewMode.Tree || cut <= 0)
			return;
		await this.table?.deleteRow(rows.slice(0, cut));
		this.begin = false;
		this.firstHandle = rows[cut].getData().handle;
	}

	/**
	 * The current row selected again when a page brings it back — let go of while the window was away from it. Read
	 * again, a row is a new object with a new handle; the server names the current one by it (CurrentRow).
	 * @param {ReturnType<typeof readPage>} read
	 */
	restore(read) {
		const current = read.current || this.currentRow;
		if (current !== 0 && read.records.some((record) => record.handle === current))
			this.select(current, false);
	}

	/**
	 * …and the rows under it, after a page read above (the thin client's trim of the tail).
	 * @param {number} bottom the last row the window shows, by its number among them
	 */
	async trimTail(bottom) {
		const rows = this.heldRows();
		const cut = Math.min(rows.length - (this.perPage() + 2 * slack), rows.length - 1 - bottom - slack);
		if (this.viewMode === ViewMode.Tree || cut <= 0)
			return;
		await this.table?.deleteRow(rows.slice(rows.length - cut));
		this.end = false;
		this.lastHandle = rows[rows.length - cut - 1].getData().handle;
	}

	/**
	 * The first and the last of the rows held the window shows, by their numbers — by where the window stands and the rows'
	 * height (the thin client's line height), not by what the grid drew last: it draws a scroll a frame later, and a trim
	 * that read its drawing let go of rows coming into view. Null before the grid is built.
	 */
	shown() {
		const holder = this.holder();
		if (this.table === null || holder === null)
			return null;
		const height = this.rowHeight();
		const last = this.heldRows().length - 1;
		return {
			top: Math.min(last, Math.floor(holder.scrollTop / height)),
			bottom: Math.min(last, Math.ceil((holder.scrollTop + holder.clientHeight) / height) - 1),
		};
	}

	/**
	 * The window put somewhere over its rows — set, not scrolled by the person: no way taken, nothing read for it.
	 * @param {number} top
	 */
	scrollTo(top) {
		const holder = this.holder();
		if (holder === null)
			return;
		holder.scrollTop = Math.max(0, top);
		this.scrolled = holder.scrollTop;
	}

	/** The rows held, in their order, without the crumbs frozen over them. */
	heldRows() {
		return (this.table?.getRows() ?? []).filter((row) => row.getData().crumb !== true);
	}

	/**
	 * A page read, with the pictures its rows name — drawn once and whole. Of the level the table stands in unless it
	 * says which (Parent).
	 * @param {object} request
	 */
	async fetch(request) {
		// None in the studio: its tables have no rows to show, the server reads none there (the thin client's
		// tableBox, StudioMode — a form tried out in it was refused, each of its tables).
		if (this.context.studioMode())
			return null;
		try {
			const page = await this.context.fetch(this.node.ControlId, { Parent: this.crumbs.at(-1)?.handle ?? 0, ...request });
			await this.context.fetchPictures(page);
			return page;
		}
		catch {
			return null;
		}
	}

	/**
	 * A row held, by its handle; null when it is not — asked without the grid's warning for one it does not hold, which
	 * a handle of the rows read before is.
	 * @param {number} handle
	 */
	rowOf(handle) {
		if (handle === 0 || this.table === null)
			return null;
		return this.table.searchRows('handle', '=', handle)[0] ?? null;
	}

	/** The grid's scrolling window over its rows. */
	holder() {
		return /** @type {HTMLElement | null} */ (this.host.querySelector('.tabulator-tableholder'));
	}

	/**
	 * Where a row stands in the window: its top from the window's top; null when it is not drawn.
	 * @param {number} handle
	 */
	placeOf(handle) {
		const element = this.rowOf(handle)?.getElement();
		const holder = this.holder();
		if (!element?.isConnected || holder === null)
			return null;
		return element.getBoundingClientRect().top - holder.getBoundingClientRect().top;
	}

	/**
	 * A row put back where it stood in the window, the rows read anew - drawn around it, unless it stands there already: a
	 * tree's folder opened again above it moves it.
	 * @param {number} handle
	 * @param {number | null} place
	 */
	async putBack(handle, place) {
		if (place === null || this.table === null || this.rowOf(handle) === null || Math.abs((this.placeOf(handle) ?? Infinity) - place) < 1)
			return;
		await this.table.scrollToRow(handle, 'top', true).catch(() => {});
		const stands = this.placeOf(handle);
		if (stands !== null)
			this.scrollTo((this.holder()?.scrollTop ?? 0) + stands - place);
	}

	/**
	 * The row the server stands on, selected — and brought into view unless said otherwise; false when it is not held.
	 * @param {number} handle
	 * @param {boolean} [show]
	 */
	select(handle, show = true) {
		if (handle !== this.currentRow) {
			this.selectedRows = new Set();
			this.rangeRow = 0;
		}
		this.currentRow = handle;
		const row = this.rowOf(handle);
		this.markCursor();
		if (row === null)
			return false;
		if (show && !this.isSeen(handle))
			row.scrollTo('nearest', false).catch(() => {});
		return true;
	}

	/**
	 * A row whole in the window. Asked before the grid is told to show it: the grid takes the row at the very top for one out
	 * of sight, and draws every row anew to bring it there.
	 * @param {number} handle
	 */
	isSeen(handle) {
		const place = this.placeOf(handle);
		return place !== null && place >= 0 && place + this.rowHeight() <= (this.holder()?.clientHeight ?? 0);
	}

	dispose() {
		this.disposed = true;
		clearTimeout(this.secondClick);
		this.drawn();
		this.resized.disconnect();
		this.table?.destroy();
		this.table = null;
	}
}

/** What a finger, or a mouse, is given to press, in pixels (tokens.css, --oes-touch): a row is as high at the least. */
function touchSize() {
	const root = getComputedStyle(document.documentElement);
	const touch = root.getPropertyValue('--oes-touch').trim();
	return parseFloat(touch) * (touch.endsWith('rem') ? parseFloat(root.fontSize) : 1);
}

/**
 * A column's header: its picture, its caption in its own colour if it has one (its HeaderColour, as each
 * theme paints it), and the arrow of the sort the server keeps on it — up ascending; one that sorts shows a pointer.
 * @param {Table} owner
 * @param {string} caption
 * @param {{picture: string, sort: number, sortable: boolean, colour?: string}} header
 */
function headerOf(owner, caption, header) {
	const element = document.createElement('span');
	element.className = 'column-header';
	element.classList.toggle('sortable', header.sortable);
	element.style.color = onFill(colour(header.colour), '')[0];
	const url = owner.context.picture(header.picture);
	if (url) {
		const image = document.createElement('img');
		image.src = url;
		image.alt = '';
		element.append(image);
	}
	element.append(cutInTheMiddle(caption ?? ''));
	if (header.sort !== 0) {
		const arrow = document.createElement('span');
		arrow.className = 'sort-arrow';
		arrow.textContent = header.sort > 0 ? '▲' : '▼';
		element.append(arrow);
	}
	return element;
}

/**
 * A table column as a column of the grid draws it: its id, what its cells are for (its View: typed into, a box, shown),
 * its caption, whether its editor takes typing, and its editor's buttons and kind as it was saved with them, the mask its
 * cells are typed through (the server's resolved), the width it asks for.
 * @typedef {{id: number, view: number, title: string, typed: boolean, select: boolean, open: boolean, clear: boolean,
 *   password: boolean, multiline: boolean, mask: InputMask, width: number}} Part
 */

/**
 * A group inside a group drawn as one column of the grid: its own parts, laid as its Grouping says, and its title — the
 * caption of a group showing it, when it shows it over its columns.
 * @typedef {{parts: (Part | Joined)[], grouping: number, title: string, caption?: string}} Joined
 */

/**
 * Where a group drawn as one column puts its columns: the tracks across, each the width it asks for; the cells, each a
 * column's — or a stack's inside a line, laid out in its own — in its line from its track, the last of a line on to the
 * end, merged with the next inside an in-cell group; and the header's titles, each over its lines and tracks.
 * @typedef {{tracks: number[], lines: number, headerLines: number,
 *   cells: {part: Part | Joined, inner?: Placed, line: number, track: number, last: boolean, merged: boolean}[],
 *   titles: {title: string, inner?: Placed, line: number, lines: number, track: number, span: number, last: boolean}[]}} Placed
 */

/**
 * A child of a group drawn as one, from its definitions: a column's part; a group's drawn as one, with its parts and its
 * header; a group whose columns stand side by side (each a definition) — side by side in its line; a group showing its
 * title (a definition holding them) — what it holds, its caption a line of the header over theirs, as the desktop gives
 * it a band of its own.
 * @param {any[]} definitions
 * @returns {Part | Joined}
 */
function memberOf(definitions) {
	if (definitions.length > 1) {
		const parts = definitions.map((definition) => memberOf([definition]));
		return { parts, grouping: sideBySide, title: titleOf(parts, sideBySide) };
	}
	const [definition] = definitions;
	if (definition.columns !== undefined) {
		const held = memberOf(definition.columns);
		const title = `${definition.title}\n${held.title}`;
		// …its caption over what it holds: a line's or a stack's own, a column or an in-cell group held in a line of its own
		return 'parts' in held && held.grouping !== inCell && held.caption === undefined
			? { ...held, caption: definition.title, title }
			: { parts: [held], grouping: sideBySide, caption: definition.title, title };
	}
	const drawn = definition.formatterParams;
	return drawn.parts.length === 1 && !('parts' in drawn.parts[0]) ? drawn.parts[0]
		: { parts: drawn.parts, grouping: drawn.grouping, title: definition.title };
}

/**
 * …and the footers of its columns, by their ids: a column's own, a group's drawn as one, a titled group's columns'.
 * @param {any} definition
 * @returns {Object<number, {text: string, picture: string, align: string}>}
 */
function footersOf(definition) {
	if (definition.columns !== undefined)
		return Object.assign({}, ...definition.columns.map(footersOf));
	const params = definition.bottomCalcFormatterParams;
	if (params === undefined)
		return {};
	return 'footers' in params ? params.footers : { [idOf(definition.field)]: params };
}

/**
 * Where a group drawn as one column of the grid puts its columns, as the desktop's layout does (datavlayout.cpp,
 * MeasureNode and PlaceNode) — in tracks across and lines down rather than pixels. The lines of a stack are its children;
 * the columns of a line, through groups side by side and in one cell at any depth, stand in tracks one after another. The
 * k-th column of every line stands in the k-th track, as wide as the widest of them asks (ibDataViewCtrl::ForEachWidthPeer,
 * a stack's slot), and the last column of a shorter line takes the tracks left, as PlaceNode's last child takes the width
 * left. A stack inside a line is one column of it, a stack inside the stack a line across it, each laid out the same way
 * inside, with slots of its own. The header: a title over each column, its lines the line's; an in-cell group's one, its
 * caption, over all its columns (OwnsHeaderCell); a group showing its title, a line with its caption over its columns'
 * titles.
 * @param {Joined} group
 * @returns {Placed}
 */
function placed(group) {
	/** @type {Placed} */
	const laid = { tracks: [], lines: 0, headerLines: 0, cells: [], titles: [] };
	/** @param {Part | Joined} node @returns {boolean} drawn as one column of a line: a column, a stack inside it */
	const single = (node) => !('parts' in node) || node.grouping === oneUnderAnother;
	/** @param {Part | Joined} node @returns {number} the columns of a line it stands in */
	const width = (node) => single(node) ? 1 : node.parts.reduce((sum, part) => sum + width(part), 0);
	/** @param {Part | Joined} node @returns {number} the header's lines it takes */
	const depth = (node) => single(node) || node.grouping === inCell ? 1
		: Math.max(...node.parts.map(depth)) + (node.caption !== undefined ? 1 : 0);
	/**
	 * A line's titles from a track, over the header's lines given — a column's alone takes them all, a stack's is laid
	 * out as its cell is.
	 * @param {Part | Joined} node @param {number} track @param {number} line @param {number} lines
	 * @param {{inner?: Placed}[]} columns the line's
	 */
	const title = (node, track, line, lines, columns) => {
		const span = width(node);
		const last = track + span === columns.length;
		if (!('parts' in node) || node.grouping === inCell)
			laid.titles.push({ title: node.title, line, lines, track, span, last });
		else if (node.grouping === oneUnderAnother)
			laid.titles.push({ title: node.title, inner: columns[track].inner, line, lines, track, span, last });
		else {
			const titled = node.caption !== undefined;
			if (titled)
				laid.titles.push({ title: node.caption, line, lines: 1, track, span, last });
			let at = track;
			for (const part of node.parts) {
				title(part, at, titled ? line + 1 : line, titled ? Math.max(lines - 1, 1) : lines, columns);
				at += width(part);
			}
		}
	};
	// The width a stack inside the stack asks for across the line.
	let whole = 0;
	/** @param {Part | Joined} node */
	const lay = (node) => {
		if ('parts' in node && node.grouping === oneUnderAnother) {
			if (node === group) {
				if (node.caption !== undefined)
					laid.titles.push({ title: node.caption, line: laid.headerLines++, lines: 1, track: 0, span: 1, last: true });
				node.parts.forEach(lay);
				return;
			}
			// A stack inside the stack: a line of its own, laid out inside it — its columns line up among themselves, as a
			// stack's slots are its own (ForEachWidthPeer), and it takes the whole line, as PlaceNode gives it.
			const inner = placed(node);
			laid.cells.push({ part: node, inner, line: laid.lines++, track: 0, last: true, merged: false });
			laid.titles.push({ title: node.title, inner, line: laid.headerLines++, lines: 1, track: 0, span: 1, last: true });
			whole = Math.max(whole, inner.tracks.reduce((sum, track) => sum + track, 0));
			return;
		}
		/** @type {{part: Part | Joined, inner?: Placed, merged: boolean}[]} */
		const columns = [];
		/** @param {Part | Joined} one @param {boolean} merged inside an in-cell group already */
		const collect = (one, merged) => {
			if (single(one)) {
				columns.push('parts' in one ? { part: one, inner: placed(one), merged: false } : { part: one, merged: false });
				return;
			}
			const from = columns.length;
			one.parts.forEach((part) => collect(part, merged || one.grouping === inCell));
			// An in-cell group's columns are one cell: none of them but its last draws a rule at its end.
			if (one.grouping === inCell && !merged)
				columns.slice(from, -1).forEach((column) => { column.merged = true; });
		};
		collect(node, false);
		columns.forEach((column, track) => {
			const asked = column.inner !== undefined ? column.inner.tracks.reduce((sum, one) => sum + one, 0)
				: /** @type {Part} */ (column.part).width;
			laid.tracks[track] = Math.max(laid.tracks[track] ?? 0, asked);
			laid.cells.push({ ...column, line: laid.lines, track, last: track + 1 === columns.length });
		});
		laid.lines++;
		const lines = depth(node);
		title(node, 0, laid.headerLines, lines, columns);
		laid.headerLines += lines;
	};
	lay(group);
	// A stack inside it wider than the columns' lines: what is left goes to the last track, as PlaceNode's last child
	// takes it.
	const asked = laid.tracks.reduce((sum, track) => sum + track, 0);
	if (whole > asked)
		laid.tracks[Math.max(laid.tracks.length - 1, 0)] = (laid.tracks.at(-1) ?? 0) + whole - asked;
	return laid;
}

/**
 * What each column of a group drawn as one asks for when the group is made that wide: its track's share.
 * @param {Placed} laid
 * @param {number} lead of its first track, no column's own
 * @param {number} width the lead aside
 * @returns {{field: string, width: number}[]}
 */
function widthsIn(laid, lead, width) {
	const asked = laid.tracks.map((track, n) => n === 0 ? track - lead : track);
	const sum = asked.reduce((all, track) => all + track, 0);
	let left = width;
	const tracks = asked.map((track, n) => {
		const share = n === asked.length - 1 ? left : Math.round(width * track / sum);
		left -= share;
		return share;
	});
	return laid.cells.flatMap(({ part, inner, track, last }) => inner === undefined ? [{ field: `c${/** @type {Part} */ (part).id}`, width: tracks[track] }]
		: widthsIn(inner, 0, tracks.slice(track, last ? undefined : track + 1).reduce((all, one) => all + one, 0)));
}

/** A group's class by its Grouping. @param {number} grouping */
function kindOf(grouping) {
	return grouping === oneUnderAnother ? 'one-under-another' : grouping === inCell ? 'in-cell' : 'side-by-side';
}

/**
 * A group's grid: its tracks sharing its width as the table's columns share the table's, in proportion to what each
 * asks for — and a cell for each of the places given, standing in its lines and tracks, the last of a line on to the end.
 * @template T
 * @param {Placed} laid
 * @param {string} kind
 * @param {(T & {line: number, track: number, last: boolean})[]} places
 * @param {(element: HTMLElement, place: T & {line: number, track: number, last: boolean}) => void} fill
 * @returns {HTMLElement}
 */
function gridOf(laid, kind, places, fill) {
	const holder = document.createElement('div');
	holder.className = `joined ${kind}`;
	holder.style.gridTemplateColumns = laid.tracks.map((track) => `minmax(0, ${track}fr)`).join(' ');
	for (const place of places) {
		const element = document.createElement('div');
		const { lines = 1, span = 1 } = /** @type {any} */ (place);
		element.style.gridRow = `${place.line + 1} / span ${lines}`;
		element.style.gridColumn = place.last ? `${place.track + 1} / -1` : `${place.track + 1} / span ${span}`;
		fill(element, place);
		holder.append(element);
	}
	return holder;
}

/**
 * A group's header: a cell for each title, a rule at its end and under it where another stands there.
 * @param {Placed} laid
 * @param {string} kind
 * @returns {HTMLElement}
 */
function drawTitles(laid, kind) {
	return gridOf(laid, `titles ${kind}`, laid.titles, (element, title) => {
		element.classList.toggle('ruled', !title.last);
		element.classList.toggle('over', title.line + title.lines < laid.headerLines);
		if (title.inner !== undefined)
			element.append(drawTitles(title.inner, 'one-under-another'));
		else
			element.textContent = title.title;
	});
}

/**
 * A group's header text: its parts' titles, a group inside it by its own — one under the other, or side by side.
 * @param {(Part | Joined)[]} parts
 * @param {number} grouping
 */
function titleOf(parts, grouping) {
	return parts.map((part) => part.title).join(grouping === oneUnderAnother ? '\n' : ' ');
}

/**
 * The parts a column of the grid draws — one, or a group's — each column, wherever it stands in groups inside groups.
 * @param {any} cell
 * @returns {Part[]}
 */
function partsOf(cell) {
	/** @param {(Part | Joined)[]} parts @returns {Part[]} */
	const leaves = (parts) => parts.flatMap((part) => 'parts' in part ? leaves(part.parts) : [part]);
	return leaves(cell.getColumn().getDefinition().formatterParams?.parts ?? []);
}

/** The ids of the columns a column of the grid draws. @param {any} cell */
function columnsOf(cell) {
	return partsOf(cell).map((part) => part.id);
}

/**
 * The part of a cell a column names — the cell's only one when it names none of them.
 * @param {any} cell
 * @param {number} column
 */
function partOf(cell, column) {
	const parts = partsOf(cell);
	return parts.find((part) => part.id === column) ?? (parts.length === 1 ? parts[0] : undefined);
}

/**
 * May this cell's editor open — an Input's, the server wrote its value. A column that takes no typing still has its
 * buttons (`typed`); a Flag's box is toggled where it stands, a Label edits nothing.
 * @param {any} cell
 * @param {number} column
 */
function mayEdit(cell, column) {
	const part = partOf(cell, column);
	return part !== undefined && part.view === ColumnView.Input && cell.getRow().getData()[`e${part.id}`] === true;
}

/**
 * The table column a press landed on — the cell or the part of a group's cell that says it.
 * @param {EventTarget | null} target
 */
function columnUnder(target) {
	const marked = target instanceof Element ? target.closest('[data-column]') : null;
	return marked instanceof HTMLElement ? Number(marked.dataset.column) : 0;
}

/**
 * A cell's editor — its column's text editor (the part pressed, of a group's), the buttons inside it as the column was
 * saved with them: Select (…), Open (▷), Clear (×). Opened, it tells the server the cell is typed into (Input); Enter,
 * Tab or leaving it commits what was typed (Change {Row, Column, Text}), Escape lets it go. The cell keeps the server's
 * text either way: what the server takes comes with the rows read anew, an edit it refuses leaves the cell as it was.
 * A button lets the edit go — nothing typed is committed to race the value it brings — and asks the server for its act
 * on the cell, {Row, Column}.
 * @param {Table} owner
 */
function cellEditor(owner) {
	return (cell, onRendered, success, cancel) => {
		const column = partOf(cell, owner.pressedColumn) ?? partsOf(cell).find((one) => mayEdit(cell, one.id));
		if (column === undefined) {
			cancel();
			return document.createElement('span');
		}
		// The second click of the double one that opened it opens nothing more: heard later, its cell may be gone.
		clearTimeout(owner.secondClick);
		const record = cell.getRow().getData();
		const row = record.handle;
		// …as its column says, unless the cell says it itself
		const part = { ...column, ...record[`w${column.id}`] };
		// A boolean opens a box, not a text (Max, 2026-11-24).
		if (record[`k${part.id}`] !== undefined)
			return boxEditor(owner, row, part.id, record[`k${part.id}`] === true, onRendered, cancel);
		const text = record[`c${part.id}`] ?? '';
		// Under a mask it starts from the text the mask is typed over (the cell's EditText where it shows another) laid
		// into it — an empty date as its skeleton — and only a text changed from that is committed.
		const begun = part.mask.isEmpty() ? text : part.mask.apply(record[`t${part.id}`] ?? text);
		const editor = new TextEditor({ multiline: part.multiline, password: part.password,
			picture: (id) => owner.context.picture(id) });
		editor.setMask(part.mask);
		const field = editor.field;
		field.readonly = !part.typed;
		if (part.multiline)
			field.setAttribute('rows', '1');
		let done = false;
		// Committed — as one of what the text may be, by its `place`, when one was picked.
		const finish = (/** @type {boolean} */ commit, /** @type {number | undefined} */ place = undefined) => {
			if (done)
				return;
			done = true;
			owner.openEditor = null;
			const typed = field.value ?? begun;
			cancel();
			if (commit && typed !== begun)
				owner.send(EventKind.Change, { Row: row, Column: part.id, Text: typed, ...(place !== undefined ? { Member: place } : {}) });
			const reload = owner.awaitReload;
			owner.awaitReload = null;
			reload?.();
		};
		owner.awaitEdit = null;
		owner.send(EventKind.Input, { Row: row, Column: part.id });
		owner.openEditor = { editor, column: part.id };
		if (part.autoComplete)
			editor.onAutoComplete = (typed) => owner.send(EventKind.AutoComplete, { Row: row, Column: part.id, Text: typed });
		editor.onPick = (place) => finish(true, place);
		field.classList.add('cell-editor');
		field.value = begun;
		editor.showButtons({ ButtonSelect: part.select, ButtonOpen: part.open, ButtonClear: part.clear });
		editor.onButton = (kind) => {
			finish(false);
			owner.send(kind, { Row: row, Column: part.id });
		};
		field.addEventListener('keydown', (/** @type {KeyboardEvent} */ event) => {
			if ((event.key === 'Enter' && !event.shiftKey) || event.key === 'Tab')
				finish(true);
			else if (event.key === 'Escape')
				finish(false);
			else
				return;
			// The keys go on among the rows, and a window the table stands in stays: Escape was the cell's.
			event.preventDefault();
			event.stopPropagation();
			owner.host.focus({ preventScroll: true });
			if (event.key === 'Tab')
				owner.editNext(row, part.id, event.shiftKey ? -1 : 1);
		});
		field.addEventListener('blur', () => finish(true));
		onRendered(() => editor.focus());
		return field;
	};
}

/**
 * A boolean cell's editor in an Input's column — a check box, as the thin client's: opened, it tells the server the cell
 * is edited (Input); Enter, Tab or leaving it commits a state changed as a flag's box is toggled (Toggle {Row, Column,
 * Checked}), Escape lets it go.
 * @param {Table} owner
 * @param {number} row
 * @param {number} column
 * @param {boolean} checked the cell's truth
 * @param {(focus: () => void) => void} onRendered
 * @param {() => void} cancel
 */
function boxEditor(owner, row, column, checked, onRendered, cancel) {
	const box = document.createElement('input');
	box.type = 'checkbox';
	box.className = 'cell-editor cell-flag';
	box.checked = checked;
	let done = false;
	const finish = (/** @type {boolean} */ commit) => {
		if (done)
			return;
		done = true;
		cancel();
		if (commit && box.checked !== checked)
			owner.send(EventKind.Toggle, { Row: row, Column: column, Checked: box.checked });
		const reload = owner.awaitReload;
		owner.awaitReload = null;
		reload?.();
	};
	owner.awaitEdit = null;
	owner.send(EventKind.Input, { Row: row, Column: column });
	box.addEventListener('keydown', (/** @type {KeyboardEvent} */ event) => {
		if (event.key === 'Enter' || event.key === 'Tab')
			finish(true);
		else if (event.key === 'Escape')
			finish(false);
		else
			return;
		event.preventDefault();
		event.stopPropagation();
		owner.host.focus({ preventScroll: true });
		if (event.key === 'Tab')
			owner.editNext(row, column, event.shiftKey ? -1 : 1);
	});
	box.addEventListener('blur', () => finish(true));
	onRendered(() => box.focus());
	return box;
}

/**
 * A cell drawn as text — never as markup, whatever the text holds — with its look and a flag's mark; a group's drawn
 * as one, each of its columns in its place, each marked with its column. A group's row is its caption alone, in the
 * first column, running on over the others. The first column has the row's own before it — a group's, its first line's
 * first column.
 * @param {Table} owner
 * @param {any} cell
 * @param {{parts: (Part | Joined)[], grouping: number, placed?: Placed, first?: boolean}} drawn
 */
function formatCell(owner, cell, drawn) {
	const record = cell.getRow().getData();
	const element = cell.getElement();
	// …a column's alone, not a group's inside
	const single = drawn.parts.length === 1 && !('parts' in drawn.parts[0]) ? /** @type {Part} */ (drawn.parts[0]) : null;
	if (single !== null)
		element.dataset.column = String(single.id);
	/** @type {Node} */
	let content;
	if (record.group)
		content = document.createTextNode(drawn.first === true ? record.group : '');
	else if (single !== null)
		content = drawPart(owner, element, record, single);
	else
		return drawJoined(owner, record, /** @type {Placed} */ (drawn.placed), kindOf(drawn.grouping),
			drawn.first === true ? (inner) => firstCell(owner, cell, record, inner) : undefined);
	return drawn.first === true ? firstCell(owner, cell, record, content) : content;
}

/**
 * A group's columns in one cell, each in its place (placed) and marked with its column — a stack inside a line drawn the
 * same way in its place.
 * @param {Table} owner
 * @param {any} record
 * @param {Placed} laid
 * @param {string} kind
 * @param {(content: Node) => Node} [first] what the first line's first column has before it, in the grid's first column
 * @returns {HTMLElement}
 */
function drawJoined(owner, record, laid, kind, first) {
	return gridOf(laid, kind, laid.cells, (element, cell) => {
		element.classList.toggle('ruled', !cell.merged && !cell.last);
		/** @type {Node} */
		let content;
		if (cell.inner !== undefined)
			content = drawJoined(owner, record, cell.inner, 'one-under-another');
		else {
			const part = /** @type {Part} */ (cell.part);
			element.dataset.column = String(part.id);
			content = drawPart(owner, element, record, part);
		}
		element.append(first !== undefined && cell.line === 0 && cell.track === 0 ? first(content) : content);
	});
}

/**
 * The first column's cell, as the data view draws it in every view: stepped in by its level, the place of the expander —
 * a folder's in a tree a button, in the Hierarchical view a mark, a crumb's open — the row's picture, what the cell shows.
 * @param {Table} owner
 * @param {any} cell
 * @param {any} record
 * @param {Node} content
 */
function firstCell(owner, cell, record, content) {
	const holder = document.createElement('span');
	holder.className = 'first-cell';
	holder.style.paddingInlineStart = `${(record.level ?? 0) * treeIndent}px`;
	const folder = record.container === true || record.crumb === true;
	const open = record.open === true || record.crumb === true;
	const button = folder && owner.viewMode === ViewMode.Tree;
	const expander = document.createElement(button ? 'button' : 'span');
	expander.className = 'expander';
	expander.classList.toggle('chevron', folder);
	expander.setAttribute('aria-expanded', String(open));
	if (button) {
		expander.setAttribute('type', 'button');
		expander.setAttribute('aria-label', open ? 'Close' : 'Open');
		// Its own: neither a move of the cursor nor an activation of the row.
		expander.addEventListener('click', (event) => {
			event.stopPropagation();
			owner.toggle(cell.getRow());
		});
		expander.addEventListener('dblclick', (event) => event.stopPropagation());
	}
	holder.append(expander);
	const url = owner.context.picture(record.picture);
	if (url) {
		const image = document.createElement('img');
		image.src = url;
		image.alt = '';
		holder.append(image);
	}
	const text = document.createElement('span');
	text.className = 'first-text';
	text.append(content);
	holder.append(text);
	return holder;
}

/**
 * One column's text of a row, its look laid on the element that shows it — a Flag's box, a boolean's tick in an Input.
 * @param {Table} owner
 * @param {HTMLElement} element
 * @param {any} record
 * @param {Part} part the column's
 */
function drawPart(owner, element, record, part) {
	const id = part.id;
	const look = record[`s${id}`] ?? {};
	element.style.textAlign = look.textAlign ?? (record[`n${id}`] ? 'right' : '');
	element.style.color = look.color ?? '';
	element.style.backgroundColor = look.backgroundColor ?? '';
	element.style.fontWeight = look.fontWeight ?? '';
	element.style.fontStyle = look.fontStyle ?? '';
	element.style.textDecoration = look.textDecoration ?? '';
	element.style.fontFamily = look.fontFamily ?? '';
	element.style.fontSize = look.fontSize ?? '';
	element.classList.toggle('grey', record[`d${id}`] === true);
	const checked = record[`k${id}`];
	if (checked === undefined)
		return cutInTheMiddle(record[`c${id}`] ?? '');
	if (part.view !== ColumnView.Flag)
		return document.createTextNode(checked ? '✓' : '');   // an Input's boolean: a tick, edited with a box (cellEditor)
	return flagBox(owner, record, id, checked);
}

/**
 * A Flag's box: the cell's truth. A click on it is a Toggle {Row, Column, Checked} with the state it was toggled to —
 * where the server lets the cell take an edit (it wrote its Value) — and the box shows it when the rows are read again,
 * as the thin client's: it is not ticked here first, so a toggle the server refuses leaves it as it was.
 * @param {Table} owner
 * @param {any} record
 * @param {number} id the column's
 * @param {boolean} checked
 */
function flagBox(owner, record, id, checked) {
	const box = document.createElement('input');
	box.type = 'checkbox';
	box.className = 'cell-flag';
	box.checked = checked;
	box.tabIndex = -1;
	box.addEventListener('click', (event) => {
		event.preventDefault();
		if (record[`e${id}`] === true)
			owner.send(EventKind.Toggle, { Row: record.handle, Column: id, Checked: !checked });
	});
	// Two clicks are two toggles, not the row opened.
	box.addEventListener('dblclick', (event) => event.stopPropagation());
	return box;
}

/**
 * A text that loses its middle when it does not fit, as the thin client's cell (wxELLIPSIZE_MIDDLE): a person reads the
 * first letters and the last. Two halves, each giving up room as its length says, the first cut at its end, the second at
 * its start, so no width is measured here and a column dragged needs nothing drawn. A text of several lines stays as it is.
 * @param {string} text
 * @returns {Node}
 */
function cutInTheMiddle(text) {
	const letters = Array.from(text);
	if (letters.length < 4 || text.includes('\n'))
		return document.createTextNode(text);
	const middle = Math.ceil(letters.length / 2);
	const holder = document.createElement('span');
	holder.className = 'cut';
	holder.title = text;
	const start = document.createElement('span');
	start.className = 'cut-start';
	start.textContent = letters.slice(0, middle).join('');
	const end = document.createElement('span');
	end.className = 'cut-end';
	end.append(document.createElement('span'));
	/** @type {HTMLElement} */ (end.firstChild).textContent = letters.slice(middle).join('');
	holder.append(start, end);
	return holder;
}

/**
 * A column's footer: its picture and its text, standing where its alignment says.
 * @param {Table} owner
 * @param {{text: string, picture: string, align: string}} footer
 */
function footerOf(owner, footer) {
	const element = document.createElement('span');
	element.className = 'column-footer';
	element.style.justifyContent = footer.align === 'right' ? 'flex-end' : footer.align === 'center' ? 'center' : '';
	const url = owner.context.picture(footer.picture);
	if (url) {
		const image = document.createElement('img');
		image.src = url;
		image.alt = '';
		element.append(image);
	}
	element.append(footer.text);
	return element;
}

/**
 * A group's footers in one cell, each under its column (placed) — a stack inside a line the same way in its place.
 * @param {Table} owner
 * @param {{footers: Object<number, {text: string, picture: string, align: string}>}} drawn
 * @param {Placed} laid
 * @param {string} kind
 * @returns {HTMLElement}
 */
function drawFooters(owner, drawn, laid, kind) {
	return gridOf(laid, kind, laid.cells, (element, cell) => {
		element.classList.toggle('ruled', !cell.merged && !cell.last);
		if (cell.inner !== undefined)
			element.append(drawFooters(owner, drawn, cell.inner, 'one-under-another'));
		else {
			const footer = drawn.footers[/** @type {Part} */ (cell.part).id];
			if (footer !== undefined)
				element.append(footerOf(owner, footer));
		}
	});
}

/** A header's alignment for the grid, from wx's flags. @param {number} flags */
function alignOf(flags) {
	return (flags & right) !== 0 ? 'right' : (flags & centred) !== 0 ? 'center' : 'left';
}

/**
 * The columns of the grid, a group's standing under its title too.
 * @param {any[]} definitions
 * @returns {any[]}
 */
function columnsIn(definitions) {
	return definitions.flatMap((definition) => definition.columns !== undefined ? columnsIn(definition.columns) : [definition]);
}

/** What the columns are told apart by: all their definitions say but how a cell is drawn. @param {any[]} definitions */
function signatureOf(definitions) {
	return JSON.stringify(definitions, (_name, value) => typeof value === 'function' ? undefined : value);
}

/**
 * What a row of a tree is known by when it is read again with another handle: what it reads.
 * @param {any} record
 */
function keyOf(record) {
	return Object.keys(record).filter((name) => /^c\d+$/.test(name)).map((name) => record[name]).join('\t');
}

/** A grid field's column id: `c<id>` → id; 0 for a group drawn as one. @param {string} field */
function idOf(field) {
	return field?.startsWith('c') ? Number(field.slice(1)) : 0;
}

defineControl('Table', Table);
