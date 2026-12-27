// A SETTING'S RUN OF LINES — each a field and what is said of it: the SORT (a direction — the thin client's
// ibSortEditor), the GROUPING (how a field unfolds — the list's group page, a grouping level's own), a LIST OF FIELDS
// (those a rule of the conditional appearance dresses), the SELECTED FIELDS (such a list, «Auto» — what the storey
// above chose, put in this place — and groups of them, a tree). The lines are the node's own array, edited in place:
// added at the end, deleted, moved; a double click on a field adds a line of it.

import { _ } from '../localization.js';
import { Picture } from '../protocol/pictures.js';
import { ViewMode } from '../table/table.js';
import { popupMenu } from '../window/popup.js';
import { SettingsEditor, lineTools, moveIn } from './settingsEditor.js';

/** @typedef {import('./fieldTree.js').SettingsFieldTree} SettingsFieldTree */
/** @typedef {import('./fieldTree.js').Field} Field */
/** @typedef {import('../table/rowsTable.js').TableCell} TableCell */
/** @typedef {import('../table/rowsTable.js').TableColumn} TableColumn */

export class LineEditor extends SettingsEditor {
	/**
	 * @param {SettingsFieldTree} fields
	 * @param {TableColumn[]} columns
	 * @param {number} [view] how the lines are shown (ViewMode)
	 */
	constructor(fields, columns, view = undefined) {
		super(fields, columns, view);
		/** @type {any[]} the lines edited */
		this.lines = [];
		this.build(this.tools());
	}

	/** The tools over the lines, in the thin client's order. */
	tools() {
		return lineTools(() => this.add(this.fields.taken ?? null), () => this.remove(), (step) => this.move(step));
	}

	/** @returns {import('../table/rowsTable.js').TableRow[]} */
	rows() {
		return this.lines.map((line) => ({ key: line, cells: this.cells(line) }));
	}

	/** @param {Field} field */
	pick(field) {
		this.add(field);
	}

	/**
	 * A line made of a field.
	 * @param {Field} field
	 * @returns {any}
	 */
	lineOf(field) {
		return { Field: field.path };
	}

	/**
	 * What a line shows, a cell each.
	 * @param {any} line
	 * @returns {(string | TableCell)[]}
	 */
	cells(line) {
		return [String(line.Field ?? '')];
	}

	/**
	 * The lines to edit — a node's array, edited in place.
	 * @param {any[]} lines
	 */
	show(lines) {
		this.lines = lines;
		this.taken = null;
		this.draw();
	}

	/**
	 * A line of the field — the one taken, or the first — added at the end, taken.
	 * @param {Field | null} field
	 */
	add(field) {
		const chosen = field ?? this.fields.allFields()[0];
		if (chosen !== undefined)
			this.append(this.lineOf(chosen));
	}

	/** @param {any} line */
	append(line) {
		this.lines.push(line);
		this.taken = line;
		this.draw();
	}

	/**
	 * THE TICK a line carries (Use — absent or 1 on, 0 off; the filter's): unticked, the line stays and is not used.
	 * @param {any} line
	 */
	useOf(line) {
		return this.flagCell(line.Use !== 0, (checked) => { line.Use = checked ? 1 : 0; });
	}

	/** The line taken removed, the next one taken. */
	remove() {
		const at = this.lines.indexOf(this.taken);
		if (at < 0)
			return;
		this.lines.splice(at, 1);
		this.taken = this.lines[Math.min(at, this.lines.length - 1)] ?? null;
		this.draw();
	}

	/** @param {number} step */
	move(step) {
		if (moveIn(this.lines, this.taken, step))
			this.draw();
	}
}

/** The sort: a field, ascending or descending (CompositionOrderLine {Use, Field, Ascending 1 / 0}). */
export class SortEditor extends LineEditor {
	/** @param {SettingsFieldTree} fields */
	constructor(fields) {
		super(fields, [['', 40, true], [_('Field'), 190], [_('Direction'), 120]]);
	}

	/** @param {Field} field */
	lineOf(field) {
		return { NodeType: 'CompositionOrderLine', Field: field.path, Ascending: 1 };
	}

	/** @param {any} line */
	cells(line) {
		return [
			this.useOf(line),
			this.fieldCell(String(line.Field ?? ''), '', (field) => { line.Field = field.path; }),
			this.wordCell([[1, _('Ascending')], [0, _('Descending')]], line.Ascending === 0 ? 0 : 1,
				(ascending) => { line.Ascending = ascending; }),
		];
	}
}

// How a grouping line unfolds (ibQueryDimUnfold) — said when drawn, in the person's language.
const unfolds = () => [_('Elements'), _('Elements and hierarchy'), _('Hierarchy only')];

/** The grouping: a field and how it unfolds (CompositionGroupLine {Use, Field, Kind}). */
export class GroupEditor extends LineEditor {
	/**
	 * @param {SettingsFieldTree} fields
	 * @param {() => void} [changed] what the lines group by changed — a level's title follows it
	 */
	constructor(fields, changed = () => {}) {
		super(fields, [['', 40, true], [_('Field'), 170], [_('Kind'), 160]]);
		this.changed = changed;
	}

	/** @param {Field} field */
	lineOf(field) {
		return { NodeType: 'CompositionGroupLine', Field: field.path, Kind: 0 };
	}

	/** @param {any} line */
	cells(line) {
		return [
			this.useOf(line),
			this.fieldCell(String(line.Field ?? ''), '', (field) => { line.Field = field.path; }),
			this.wordCell(unfolds().map((caption, at) => [at, caption]), Number(line.Kind ?? 0), (kind) => { line.Kind = kind; }),
		];
	}

	draw() {
		super.draw();
		this.changed();
	}
}

/** A list of fields (CompositionField {Path}) — those a rule of the conditional appearance dresses. */
export class FieldListEditor extends LineEditor {
	/**
	 * @param {SettingsFieldTree} fields
	 */
	constructor(fields) {
		super(fields, [[_('Field'), 240]]);
	}

	/** @param {Field} field */
	lineOf(field) {
		return { NodeType: 'CompositionField', Path: field.path };
	}

	/** @param {any} line */
	cells(line) {
		return [this.fieldCell(String(line.Path ?? ''), '', (field) => { line.Path = field.path; })];
	}
}

// What a selected line is (ibSelectedFieldKind): a field, «Auto» — what the storey above chose, in this place — or a
// GROUP: a title, a placement and lines of its own, as a table's column group.
const SelectedKind = Object.freeze({ Field: 0, Auto: 1, Group: 2 });
// How a group lays its lines (ibColumnGroupKind), in the words a table's column group uses; a new one is vertical, as a
// table's new group is.
const placements = () => [_('Horizontal'), _('Vertical'), _('In cell')];
const vertical = 1;

/**
 * The fields a storey shows (CompositionField {Use, Path, Kind — absent for a field, 1 for «Auto», 2 for a group; a
 * group's Title, Placement and its own lines under Selected}) — a TREE, as the thin client's (composerSettings.cpp,
 * ibSelectedListModel): a group holds lines, groups nest, and a line is carried by the mouse into a group, out of it,
 * within it.
 */
export class SelectedFieldsEditor extends LineEditor {
	/** @param {SettingsFieldTree} fields */
	constructor(fields) {
		super(fields, [[_('Use'), 80, true], [_('Field'), 170], [_('Title'), 110], [_('Placement'), 90]], ViewMode.Tree);
		/** @type {any} the line carried by the mouse */
		this.carried = null;
		this.list?.enableDragRow((row) => { this.carried = row?.key ?? null; });
		// A LINE CARRIED, AND A FIELD FROM THE TREE, land by the line under the pointer — past the last one, at the end; the
		// commands are about it too.
		const table = /** @type {HTMLElement} */ (this.list?.element);
		table.addEventListener('dragover', (event) => {
			if (this.carried === null && !this.fields.dragged)
				return;
			event.preventDefault();
			event.stopPropagation();
			this.showLanding(event);
		});
		table.addEventListener('dragleave', () => this.showLanding(null));
		table.addEventListener('drop', (event) => {
			event.preventDefault();
			event.stopPropagation();
			this.showLanding(null);
			const { line, zone } = this.landingOf(event);
			const run = line !== null ? runOf(line, this.lines) : null;
			if (run === null)
				this.land(this.lines, this.lines.length);
			else if (zone === 'into')
				this.land(linesOf(line), Infinity);
			else
				this.land(run, run.indexOf(line) + (zone === 'after' ? 1 : 0));
		});
		table.addEventListener('contextmenu', (event) => {
			this.taken = this.list?.rowUnder(event.target)?.row.key ?? null;
			this.draw();
			this.offerMenu(event);
		});
	}

	tools() {
		const [add, remove, ...rest] = super.tools();
		return [add,
			{ picture: Picture.Folder, help: _('Columns under one title: side by side, one under another, or in one cell'),
				press: () => this.addGroup() },
			{ picture: Picture.GoDirUp, help: _('Everything the level above shows, in this place'), press: () => this.addAuto() },
			remove, { picture: Picture.ClipboardCopy, help: _('Copy'), press: () => this.copy() }, ...rest];
	}

	/** The tree: a group open on its lines. */
	rows() {
		/** @returns {import('../table/rowsTable.js').TableRow} */
		const row = (/** @type {any} */ line) => ({ key: line, open: true, cells: this.cells(line),
			rows: line.Kind === SelectedKind.Group ? (line.Selected?.NodeChildren ?? []).map(row) : undefined });
		return this.lines.map(row);
	}

	/** @param {Field} field */
	lineOf(field) {
		return { NodeType: 'CompositionField', Path: field.path };
	}

	/**
	 * A new line where the cursor says (the thin client's InsertFieldSetRow): into the group taken, at its end; after
	 * any other line taken, among its own; at the end of the table with none.
	 * @param {any} line
	 */
	append(line) {
		const taken = this.taken;
		if (taken?.Kind === SelectedKind.Group) {
			this.put(line, linesOf(taken), Infinity);
			return;
		}
		const run = taken !== null ? runOf(taken, this.lines) : null;
		if (run !== null)
			this.put(line, run, run.indexOf(taken) + 1);
		else
			this.put(line, this.lines, this.lines.length);
	}

	/** The line taken removed — the one that took its place taken, the one before it, or its group. */
	remove() {
		const run = this.taken !== null ? runOf(this.taken, this.lines) : null;
		if (run === null)
			return;
		const at = run.indexOf(this.taken);
		run.splice(at, 1);
		this.taken = run[Math.min(at, run.length - 1)] ?? ownerOf(run, this.lines);
		this.draw();
	}

	/**
	 * Within its own group — out of one and into another is the mouse's.
	 * @param {number} step
	 */
	move(step) {
		const run = this.taken !== null ? runOf(this.taken, this.lines) : null;
		if (run !== null && moveIn(run, this.taken, step))
			this.draw();
	}

	/** A group, titled so it reads as one before anything is in it. */
	addGroup() {
		this.append({ NodeType: 'CompositionField', Kind: SelectedKind.Group, Title: _('Group'), Placement: vertical });
	}

	/** «Auto» — one at most, anywhere in the tree: a second says nothing the first did not. */
	addAuto() {
		if (!inherits(this.lines))
			this.append({ NodeType: 'CompositionField', Kind: SelectedKind.Auto });
	}

	/** The line taken, again, after it — a group whole. */
	copy() {
		const run = this.taken !== null ? runOf(this.taken, this.lines) : null;
		if (run !== null)
			this.put(structuredClone(this.taken), run, run.indexOf(this.taken) + 1);
	}

	/**
	 * @param {any} line
	 * @param {any[]} run
	 * @param {number} index past the end — the end
	 */
	put(line, run, index) {
		run.splice(Math.min(index, run.length), 0, line);
		this.taken = line;
		this.draw();
	}

	/**
	 * What the mouse carried, put at `index` of `run`: a line of the table moved there, a field of the tree added there.
	 * @param {any[]} run
	 * @param {number} index
	 */
	land(run, index) {
		const field = this.fields.dragged;
		if (this.carried !== null)
			this.carry(this.carried, run, index);
		else if (field)
			this.put(this.lineOf(field), run, index);
	}

	/**
	 * A line moved to `index` of `run` — a group never into itself, nor into a group under it: it would hang off a line
	 * it took away with it.
	 * @param {any} line
	 * @param {any[]} run
	 * @param {number} index
	 */
	carry(line, run, index) {
		if (line.Kind === SelectedKind.Group && holds(line, run))
			return;
		const from = runOf(line, this.lines);
		if (from === null)
			return;
		const at = from.indexOf(line);
		if (from === run && (index === at || index === at + 1))
			return;   // where it already is
		from.splice(at, 1);
		this.put(line, run, from === run && index > at ? index - 1 : index);
	}

	/**
	 * A line of the tree: its field — or «Auto», or a group with its title and its placement.
	 * @param {any} line
	 */
	cells(line) {
		const use = this.useOf(line);   // every line has one — a field, «Auto» and a group alike
		if (line.Kind === SelectedKind.Auto)
			return [use, _('Auto'), '', ''];
		if (line.Kind !== SelectedKind.Group)
			return [use, this.fieldCell(String(line.Path ?? ''), '', (field) => { line.Path = field.path; }), '', ''];
		// An empty title is a choice — the group then draws no heading band.
		return [use, _('Group'),
			this.translatedCell(_('Title'), String(line.Title ?? ''), (title) => {
				line.Title = title;
				this.draw();
			}),
			this.wordCell(placements().map((caption, at) => [at, caption]), Number(line.Placement ?? vertical),
				(kind) => { line.Placement = kind; })];
	}

	/**
	 * Where what the mouse carries would land: the line under the pointer and the place about it; none — past the last.
	 * @param {DragEvent} event
	 */
	landingOf(event) {
		const under = this.list?.rowUnder(event.target) ?? null;
		return under === null ? { line: null, zone: '', element: null }
			: { line: under.row.key, zone: zoneOf(event, under.element, under.row.key), element: under.element };
	}

	/** …shown on that line; null — nowhere. @param {DragEvent | null} event */
	showLanding(event) {
		const { element = null, zone = '' } = event !== null ? this.landingOf(event) : {};
		for (const marked of this.element.querySelectorAll('.drop-before, .drop-after, .drop-into'))
			marked.classList.remove('drop-before', 'drop-after', 'drop-into');
		element?.classList.add(`drop-${zone}`);
	}

	/**
	 * The tools' commands where the person pressed — the thin client's context menu of the list.
	 * @param {MouseEvent} event
	 */
	offerMenu(event) {
		const onLine = this.taken !== null;
		/** @type {[string, () => void, boolean?][]} each what it does, and whether it may be pressed now */
		const commands = [
			[_('Add field'), () => this.add(this.fields.taken ?? null)],
			[_('Add group'), () => this.addGroup()],
			[_('Add "Auto"'), () => this.addAuto(), !inherits(this.lines)],
			[_('Delete'), () => this.remove(), onLine],
			[_('Copy'), () => this.copy(), onLine],
			[_('Move up'), () => this.move(-1), onLine],
			[_('Move down'), () => this.move(1), onLine],
		];
		popupMenu(event, commands.map(([caption, , enabled], at) => ({ Id: at, Caption: caption, Enabled: enabled })),
			(id) => id !== null && commands[id][1]());
	}
}

/**
 * A group's own lines — made when one is put in.
 * @param {any} group
 * @returns {any[]}
 */
function linesOf(group) {
	return (group.Selected ??= {}).NodeChildren ??= [];
}

/**
 * The run that holds a line, searched down from `lines`; null — none.
 * @param {any} line
 * @param {any[]} lines
 * @returns {any[] | null}
 */
function runOf(line, lines) {
	if (lines.includes(line))
		return lines;
	for (const one of lines) {
		const run = one.Kind === SelectedKind.Group ? runOf(line, one.Selected?.NodeChildren ?? []) : null;
		if (run !== null)
			return run;
	}
	return null;
}

/**
 * The group whose lines `run` is, searched down from `lines`; null — the table's own.
 * @param {any[]} run
 * @param {any[]} lines
 * @returns {any}
 */
function ownerOf(run, lines) {
	for (const one of lines) {
		if (one.Kind !== SelectedKind.Group)
			continue;
		const own = one.Selected?.NodeChildren ?? [];
		if (own === run)
			return one;
		const deeper = ownerOf(run, own);
		if (deeper !== null)
			return deeper;
	}
	return null;
}

/**
 * Is `run` a group's own lines, or a group's under it?
 * @param {any} group
 * @param {any[]} run
 * @returns {boolean}
 */
function holds(group, run) {
	const own = group.Selected?.NodeChildren ?? [];
	return own === run || own.some((/** @type {any} */ one) => one.Kind === SelectedKind.Group && holds(one, run));
}

/**
 * Does the run hold «Auto», anywhere in its groups (the thin client's ibSelectedInherits)?
 * @param {any[]} lines
 * @returns {boolean}
 */
function inherits(lines) {
	return lines.some((line) => line.Kind === SelectedKind.Auto
		|| (line.Kind === SelectedKind.Group && inherits(line.Selected?.NodeChildren ?? [])));
}

/**
 * Where on a line the mouse lets go (the thin client's drop): the middle of a group — into it, at the end; the upper
 * part of any line — before it, the lower — after it.
 * @param {DragEvent} event
 * @param {Element} row
 * @param {any} line
 */
function zoneOf(event, row, line) {
	const box = row.getBoundingClientRect();
	const share = (event.clientY - box.top) / Math.max(1, box.height);
	if (line.Kind === SelectedKind.Group && share > 0.25 && share < 0.75)
		return 'into';
	return share < 0.5 ? 'before' : 'after';
}
