// THE VALUES A CONDITION COMPARES WITH, when it compares with a list («in list», «not in list», «in group from list»…) —
// the thin client's ibDialogValueList, a window over the settings: a line a value, each edited in the cell every settings
// table edits a value in, of the type of the field compared. A choice that gives several gives a line to each. A line of a
// field of several types that was given nothing is no value and does not go into the list.
//
// A list is packed as the engine's value list packs itself: {t, Presentation — how it reads, NodeChildren — an item each: the
// value with its own type, and how it reads beside it (Presentation)}.

import { _ } from '../localization.js';
import { Picture } from '../protocol/pictures.js';
import { Type } from './fieldTree.js';
import { SettingsEditor, lineTools, moveIn } from './settingsEditor.js';
import { editWindow } from './settingsWindow.js';
import { textOf } from './typedValue.js';

/** @typedef {import('./fieldTree.js').SettingsFieldTree} SettingsFieldTree */
/** @typedef {import('./settingsEditor.js').Choose} Choose */

/**
 * What is in a list; a value that is none — itself, and none for no value.
 * @param {any} value
 * @returns {any[]}
 */
export function valuesOf(value) {
	return value?.t === Type.ValueList ? value.NodeChildren ?? [] : value === undefined ? [] : [value];
}

/**
 * A list of these values, and how it reads: its items' presentations.
 * @param {any} type the type of the field compared, as it is written
 * @param {any[]} values
 */
export function listOf(type, values) {
	const items = values.map((value) => ({ ...value,
		Presentation: value.Presentation ?? textOf({ ...type, Types: [{ TypeId: value.t }] }, value) }));
	return { t: Type.ValueList, Presentation: items.map((item) => item.Presentation).join('; '), NodeChildren: items };
}

export class ValueListEditor extends SettingsEditor {
	/**
	 * @param {SettingsFieldTree} fields
	 * @param {any} type
	 * @param {any[]} values
	 * @param {Choose} choose
	 */
	constructor(fields, type, values, choose) {
		super(fields, [[_('Value'), 340]]);
		this.type = type;
		this.choose = choose;
		/** @type {{value: any}[]} */
		this.lines = values.map((value) => ({ value }));
		this.taken = this.lines[0] ?? null;
		const tools = lineTools(() => this.add(), () => this.remove(), (step) => this.move(step));
		tools.splice(1, 0, { picture: Picture.ClipboardCopy, help: _('Copy (F9)'), key: 'F9', press: () => this.copy() });
		this.build(tools, false);
		this.draw();
	}

	/** The list as it goes back. */
	values() {
		return this.lines.map((line) => line.value).filter((value) => value !== undefined);
	}

	rows() {
		return this.lines.map((line) => ({ key: line, cells: [
			this.valueCell(this.type, line.value, String(line.value?.Presentation ?? ''), (value, text) => this.write(line, value, text), this.choose),
		] }));
	}

	/**
	 * What was given to a line — a value, or several: those after the first stand under it.
	 * @param {{value: any}} line
	 * @param {any} value
	 * @param {string} text how a reference reads
	 */
	write(line, value, text) {
		if (value?.t !== Type.ValueList) {
			line.value = value !== undefined && text !== '' ? { ...value, Presentation: text } : value;
			return;
		}
		const [first, ...others] = valuesOf(value);
		if (first === undefined)
			return;
		line.value = first;
		this.lines.splice(this.lines.indexOf(line) + 1, 0, ...others.map((one) => ({ value: one })));
	}

	/** @param {{value: any}} line */
	insert(line) {
		this.lines.splice(this.taken === null ? this.lines.length : this.lines.indexOf(this.taken) + 1, 0, line);
		this.taken = line;
		this.draw();
	}

	/** A new line holds the empty value of the field's type, as a condition's new value does; of several types — none yet. */
	add() {
		const only = this.type.Types?.length === 1 ? String(this.type.Types[0].TypeId) : undefined;
		this.insert({ value: only !== undefined ? this.fields.emptyOf(only) : undefined });
	}

	copy() {
		if (this.taken !== null)
			this.insert({ value: structuredClone(this.taken.value) });
	}

	remove() {
		if (this.taken === null)
			return;
		const at = this.lines.indexOf(this.taken);
		this.lines.splice(at, 1);
		this.taken = this.lines[Math.min(at, this.lines.length - 1)] ?? null;
		this.draw();
	}

	/** @param {number} step */
	move(step) {
		if (this.taken !== null && moveIn(this.lines, this.taken, step))
			this.draw();
	}
}

/**
 * The window: the list it was given, edited; null — not taken.
 * @param {SettingsFieldTree} fields
 * @param {any} type
 * @param {any[]} values
 * @param {Choose} choose
 * @returns {Promise<any[] | null>}
 */
export async function editValueList(fields, type, values, choose) {
	const editor = new ValueListEditor(fields, type, structuredClone(values), choose);
	return await editWindow(_('Edit value list'), 'value-list-window', editor.element) ? editor.values() : null;
}
