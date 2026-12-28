// A PAGE OF A SETTING — the fields beside its lines (the thin client's editors each have the field list on their
// left, shared by them all): the tools over a table, pressed or by their keys in it (the thin client's); a double
// click on a field takes it in, and so does the field dragged onto the lines. The table is the form's (rowsTable.js), as
// the thin client's cells of a setting are drawn and edited by its table's own renderer (ibFilterValueRenderer): what the
// lines are and what a line holds is the editor's; the cells a line is made of — a field, a choice of words, a flag, a
// value by its type, a reference chosen by the server — are here, one spelling for every editor.

import { _, language } from '../localization.js';
import { CommandBar } from '../controls/commandBar.js';
import { EventKind } from '../controls/control.js';
import { InputMask } from '../controls/inputMask.js';
import { TextEditor } from '../controls/textEditor.js';
import { editTranslate, readingOf, translated } from '../properties/translate.js';
import { Picture } from '../protocol/pictures.js';
import { RowsTable } from '../table/rowsTable.js';
import { ViewMode } from '../table/table.js';
import { dropUnder, makePopup, quickChoice } from '../window/popup.js';
import { split } from '../window/sash.js';
import { calculator, calendar } from '../window/simpleChoice.js';
import { chooseField } from './fieldChoice.js';
import { emptyDate, Type } from './fieldTree.js';
import { classOf, maskOf, numberText, textOf, valueOf } from './typedValue.js';

/** @typedef {import('./fieldTree.js').SettingsFieldTree} SettingsFieldTree */
/** @typedef {import('./fieldTree.js').Field} Field */
/** @typedef {import('../table/rowsTable.js').TableRow} TableRow */
/** @typedef {import('../table/rowsTable.js').TableCell} TableCell */
/** @typedef {import('../table/rowsTable.js').TableColumn} TableColumn */
/**
 * A tool over a page's lines: its picture (its id), what it does with its key, the key, the press; null — a separator.
 * @typedef {{picture: string, help: string, key?: string, press: () => void} | null} Tool
 */
/**
 * A value chosen by the server — the window's act: the type the cell stands on, written as a field's (one class as
 * `{Types: [{TypeId}]}`), the value in the cell, told back with what was chosen; false when the window is busy with
 * another act.
 * @typedef {(type: object, value: object | undefined,
 *   done: (value: object, presentation: string) => void) => boolean} Choose
 */

// The least a sash leaves the fields and the lines, the thin client's.
const paneAtLeast = 120;

export class SettingsEditor {
	/**
	 * @param {SettingsFieldTree} fields the window's fields
	 * @param {TableColumn[]} columns
	 * @param {number} [view] how its lines are shown (ViewMode)
	 */
	constructor(fields, columns, view = ViewMode.List) {
		this.fields = fields;
		this.columns = columns;
		this.view = view;
		/** @type {RowsTable | null} its lines — made by `build` */
		this.list = null;
		/** @type {any} the line taken — the row's the cursor stands on */
		this.taken = null;
		/** @type {HTMLElement} the page — made by `build`, once the editor knows its tools */
		this.element = document.createElement('div');
		fields.listen(() => this.draw());
	}

	/**
	 * The lines as the table shows them, each known by the line itself.
	 * @returns {TableRow[]}
	 */
	rows() {
		return [];
	}

	/** The lines drawn again, the cursor on the one taken. */
	draw() {
		this.list?.show(this.rows(), this.taken ?? undefined);
	}

	/**
	 * A field taken in by a double click on it.
	 * @param {Field} field
	 */
	pick(field) {
	}

	/**
	 * The page: the fields beside the tools over the table — or the table alone, for a page that takes no field.
	 * @param {Tool[]} tools
	 * @param {boolean} [withFields]
	 */
	build(tools, withFields = true) {
		this.element.className = 'settings-page';
		/** @type {HTMLElement[]} */
		const panes = [];
		if (withFields) {
			const fields = document.createElement('div');
			fields.className = 'settings-fields';
			const title = document.createElement('div');
			title.className = 'settings-pane-title';
			title.textContent = _('Available fields');
			fields.append(title, this.fields.pane((field) => this.pick(field)));
			panes.push(fields);
		}
		const editor = document.createElement('div');
		editor.className = 'settings-editor';
		const holder = document.createElement('div');
		holder.className = 'table-holder';
		this.list = new RowsTable(holder, this.fields.pictures, this.columns,
			{ view: this.view, take: (row) => { this.taken = row.key; } });
		holder.addEventListener('keydown', (event) => {
			// A field's own keys stay its own: Delete in a text deletes text.
			if (/** @type {HTMLElement} */ (event.target).closest('.cell-editor') !== null)
				return;
			const key = `${event.ctrlKey ? 'Ctrl+' : ''}${event.shiftKey ? 'Shift+' : ''}${event.key}`;
			const tool = tools.find((one) => one?.key === key);
			if (!tool)
				return;
			event.preventDefault();
			tool.press();
		});
		if (tools.length > 0)
			editor.append(toolBar(tools, this.fields.pictures));
		editor.append(holder);
		// A field dragged from the tree and dropped on the lines joins them — the double click's verb, the thin
		// client's drop target on the right-hand pane of every page that takes a field.
		if (withFields) {
			editor.addEventListener('dragover', (event) => {
				if (this.fields.dragged)
					event.preventDefault();
			});
			editor.addEventListener('drop', (event) => {
				const field = this.fields.dragged;
				if (!field)
					return;
				event.preventDefault();
				this.pick(field);
			});
		}
		this.element.append(...split([...panes, editor], 'horizontal', paneAtLeast));
	}

	/**
	 * A flag in its cell.
	 * @param {boolean} checked
	 * @param {(checked: boolean) => void} changed
	 * @returns {TableCell}
	 */
	flagCell(checked, changed) {
		return { checked, write: (mark) => {
			changed(mark);
			this.draw();
		} };
	}

	/**
	 * One of a few words, chosen from their list.
	 * @param {[number, string][]} words each its number and how it is said
	 * @param {number} value
	 * @param {(value: number) => void} changed
	 * @param {string} [text] what the cell says where that is not the word alone
	 * @returns {TableCell}
	 */
	wordCell(words, value, changed, text = words.find(([id]) => id === value)?.[1] ?? '') {
		const items = words.map(([id, caption]) => ({ Id: id, Caption: caption, Selected: id === value }));
		return { text, choose: (under) => {
			quickChoice(items, under, (id) => {
				if (id === null)
					return;
				changed(id);
				this.draw();
			});
		} };
	}

	/**
	 * A TEXT IN EVERY LANGUAGE (translate.js): typed for the language in force, the others kept; Select opens them all.
	 * @param {string} title what their window is called
	 * @param {string} raw
	 * @param {(raw: string) => void} changed
	 * @returns {TableCell}
	 */
	translatedCell(title, raw, changed) {
		return { text: readingOf(raw, language()), write: (typed) => changed(translated(raw, typed)), choose: async () => {
			const edited = await editTranslate(title, raw);
			if (edited !== null && edited !== raw)
				changed(edited);
		} };
	}

	/**
	 * The field of a line, chosen from every field known; one the setting names and the source no longer offers is said as
	 * it read when it was set.
	 * @param {string} path
	 * @param {string} text
	 * @param {(field: Field) => void} chosen
	 * @returns {TableCell}
	 */
	fieldCell(path, text, chosen) {
		return { text: this.fields.titleOf(path, text), choose: async () => {
			const field = await chooseField(this.fields, path);
			if (field === null)
				return;
			chosen(field);
			this.draw();
		} };
	}

	/**
	 * A value in its cell, typed by its type: a flag; a number and a date through the mask their type gives, a calculator
	 * and a calendar under Select; a text; a reference — how it reads, chosen by the server; any other type — a
	 * characteristic's, whose values are of the types it lists — as a reference, by the type of the value held (the thin
	 * client's), else its own; a type of several — as a reference too, the type asked by the server when none is held.
	 * @param {any} type a description as it is written ({Types, …})
	 * @param {any} value the packed value
	 * @param {string} text how a reference reads
	 * @param {(value: object | undefined, text: string) => void} write
	 * @param {Choose} choose
	 * @returns {TableCell}
	 */
	valueCell(type, value, text, write, choose) {
		const id = classOf(type);
		const take = (/** @type {any} */ taken, said = '') => {
			write(taken, said);
			this.draw();
		};
		// The kind's empty value — what «none» is here, as a new line's; a cell of several types has none: cleared, it
		// stands on no type again.
		const empty = id !== undefined ? this.fields.emptyOf(id) ?? {} : undefined;
		const clear = () => take(empty);
		switch (id) {
		case Type.Boolean:
			return { checked: value?.v === true, write: (checked) => take({ t: id, v: checked }) };
		case Type.String:
			return { text: String(value?.v ?? ''), write: (typed) => take({ t: id, v: typed }), clear };
		case Type.Number:
		case Type.Date:
			return { text: textOf(type, value), mask: maskOf(type), clear,
				write: (typed) => {
					const read = valueOf(type, typed);
					if (read !== undefined)
						take(read);
				},
				choose: (under) => {
					const { popup, pick } = makePopup('simple-choice', (chosen) => {
						if (chosen !== null)
							take({ t: id, v: chosen });
					});
					popup.append(id === Type.Number ? calculator(numberText(Number(value?.v ?? 0)), (chosen) => pick(Number(chosen)))
						: calendar(value?.v === emptyDate ? '' : String(value?.v ?? ''), (chosen) => pick(chosen || emptyDate)));
					dropUnder(popup, under);
				} };
		default: {
			const one = id !== undefined && !this.fields.references.has(id) ? value?.t ?? id : id;
			return { text, clear, choose: () => {
				choose(one !== undefined ? { Types: [{ TypeId: one }] } : type, value ?? empty, take);
			} };
		}
		}
	}
}

/**
 * A cell standing alone, a field of a window: the editor every field and every cell of the page is typed into.
 * @param {TableCell} cell
 * @param {import('../protocol/pictures.js').Pictures} pictures
 * @returns {HTMLElement}
 */
export function cellField(cell, pictures) {
	if (cell.checked !== undefined)
		return checkbox(cell.checked, (checked) => cell.write?.(checked));
	const editor = new TextEditor({ picture: (id) => pictures.url(id) });
	const mask = InputMask.parse(cell.mask ?? '');
	const begun = mask.isEmpty() ? cell.text ?? '' : mask.apply(cell.text ?? '');
	editor.setMask(mask);
	editor.field.value = begun;
	editor.field.readonly = cell.write === undefined;
	editor.showButtons({ ButtonSelect: cell.choose !== undefined, ButtonClear: cell.clear !== undefined });
	editor.onButton = (kind) => {
		if (kind === EventKind.Select)
			cell.choose?.(editor.field.getBoundingClientRect());
		else
			cell.clear?.();
	};
	editor.field.addEventListener('change', () => {
		if (editor.field.value !== begun)
			cell.write?.(editor.field.value);
	});
	return editor.field;
}

/**
 * @param {boolean} checked
 * @param {(checked: boolean) => void} changed
 */
function checkbox(checked, changed) {
	const box = document.createElement('input');
	box.type = 'checkbox';
	box.checked = checked;
	box.addEventListener('change', () => changed(box.checked));
	return box;
}

/**
 * The tools as the page's command bar, their pictures alone, what each does under the pointer (the thin client's toolbar).
 * @param {Tool[]} tools
 * @param {import('../protocol/pictures.js').Pictures} pictures
 * @returns {HTMLElement}
 */
export function toolBar(tools, pictures) {
	const bar = new CommandBar(/** @type {any} */ ({
		send: (/** @type {number} */ _kind, /** @type {{Id: number}} */ args) => tools[args.Id]?.press(),
		context: { picture: (/** @type {string} */ id) => pictures.url(id) },
	}));
	bar.update({ NodeChildren: tools.map((tool, at) => tool === null ? { Separator: true }
		: { Id: at, Picture: tool.picture, Tooltip: tool.help }) });
	return bar.element;
}

/**
 * The tools every editor of lines has — added, deleted, moved; the thin client's keys.
 * @param {() => void} add
 * @param {() => void} remove
 * @param {(step: number) => void} move
 * @returns {Tool[]}
 */
export function lineTools(add, remove, move) {
	return [
		{ picture: Picture.New, help: _('New item (Ins)'), key: 'Insert', press: add },
		{ picture: Picture.Delete, help: _('Delete (Del)'), key: 'Delete', press: remove },
		null,
		{ picture: Picture.MoveUp, help: _('Move up (Ctrl+Shift+Up)'), key: 'Ctrl+Shift+ArrowUp', press: () => move(-1) },
		{ picture: Picture.MoveDown, help: _('Move down (Ctrl+Shift+Down)'), key: 'Ctrl+Shift+ArrowDown', press: () => move(1) },
	];
}

/**
 * A line moved among its siblings; false at an end.
 * @param {any[]} lines
 * @param {any} line
 * @param {number} step
 */
export function moveIn(lines, line, step) {
	const at = lines.indexOf(line);
	const to = at + step;
	if (at < 0 || to < 0 || to >= lines.length)
		return false;
	[lines[at], lines[to]] = [lines[to], lines[at]];
	return true;
}
