// A FILTER, edited as the tree it is (the thin client's ibFilterEditor): the root and its groups join what is under
// them (And, Or, Not), a condition compares a field with a value — Use, Left value, Comparison, Right value; the root
// has no Use. A value is typed in its cell by the field's type, a reference chosen by the server. A new condition goes
// after the line taken (inside a group taken), its right side the TYPE'S OWN EMPTY — the line is whole once its field
// is picked, and a flag has no third state to show; a field of another type resets it, the same type keeps it. A line is
// copied, wrapped in a group of its own in its place, and a group lifted out into its lines (Copy, Group conditions,
// Ungroup — the thin client's tools). A comparison with a list has its values edited in a window of their own
// (valueList.js). A line the author made inaccessible is applied and never shown to the reader.
// The node edited is the setting's Filter: {Kind, NodeChildren — CompositionFilterNode: Node, Use, Display, Text, Kind,
// LPath / LText / LLeaf, RPath / RText / RLeaf, RValue (the value packed)}.

import { _ } from '../localization.js';
import { Picture } from '../protocol/pictures.js';
import { ViewMode } from '../table/table.js';
import { Type, emptyDate } from './fieldTree.js';
import { SettingsEditor, lineTools, moveIn } from './settingsEditor.js';
import { editValueList, listOf, valuesOf } from './valueList.js';

/** @typedef {import('./fieldTree.js').SettingsFieldTree} SettingsFieldTree */
/** @typedef {import('./fieldTree.js').Field} Field */
/** @typedef {import('./settingsEditor.js').Choose} Choose */

// What a filter line is, how a group joins, how a person meets it, what a condition compares (compositionDescription.h).
export const NodeKind = Object.freeze({ Condition: 0, Group: 1 });
// The words said when drawn, in the person's language.
const groupKinds = () => [_('And'), _('Or'), _('Not')];
const inaccessible = 2;
export const comparisons = () => [_('Equal'), _('Not equal'), _('Greater'), _('Less'), _('Greater or equal'),
	_('Less or equal'), _('Contains'), _('In list'), _('In group'), _('Filled'), _('Not filled'), _('Not in list'),
	_('Not in group'), _('In group from list'), _('Not in group from list')];
const filled = 9;
const notFilled = 10;
// …each denied one offered beside what it denies, as the thin client's list has them: the numbers are the order they came in.
const offeredComparisons = [0, 1, 2, 3, 4, 5, 6, 7, 11, 8, 12, 13, 14, filled, notFilled];

/**
 * Whether a comparison has a right side — «filled» asks the field alone (ibComparisonTakesValue).
 * @param {number} kind
 */
export function takesValue(kind) {
	return kind !== filled && kind !== notFilled;
}

/**
 * …and whether that side is a list (ibComparisonTakesList).
 * @param {number} kind
 */
export function takesList(kind) {
	return [7, 11, 13, 14].includes(kind);
}
// The node a line is written as — named, for the server to look up.
const filterNode = 'CompositionFilterNode';

export class FilterEditor extends SettingsEditor {
	/**
	 * @param {SettingsFieldTree} fields
	 * @param {Choose} choose
	 */
	constructor(fields, choose) {
		super(fields, [[_('Use'), 80, true], [_('Left value'), 130], [_('Comparison'), 110], [_('Right value'), 130]],
			ViewMode.Tree);
		this.choose = choose;
		/** @type {any} the filter edited — its root */
		this.root = { Kind: 0, NodeChildren: [] };
		const tools = lineTools(() => this.addCondition(this.fields.taken ?? null), () => this.removeLine(),
			(step) => this.moveLine(step));
		// The thin client's order: New item, New group, Copy, Delete | ↑ ↓ | Group conditions, Ungroup.
		tools.splice(1, 0,
			{ picture: Picture.Folder, help: _('New group (Ctrl+F9)'), key: 'Ctrl+F9', press: () => this.addGroup() },
			{ picture: Picture.ClipboardCopy, help: _('Copy (F9)'), key: 'F9', press: () => this.copyLine() });
		tools.push(null,
			{ picture: Picture.ListView, help: _('Group conditions'), press: () => this.groupLine() },
			{ picture: Picture.File, help: _('Ungroup'), press: () => this.ungroupLine() });
		this.build(tools);
	}

	/** The root, open on its groups and conditions; a line the author made inaccessible is applied, and never shown. */
	rows() {
		/** @returns {import('../table/rowsTable.js').TableRow} */
		const row = (/** @type {any} */ node, /** @type {any} */ parent) => ({ key: node, open: true, cells: this.cells(node, parent),
			rows: parent === null || node.Node === NodeKind.Group
				? (node.NodeChildren ?? []).filter((/** @type {any} */ one) => one.Display !== inaccessible).map((/** @type {any} */ one) => row(one, node))
				: undefined });
		return [row(this.root, null)];
	}

	/** @param {Field} field */
	pick(field) {
		this.addCondition(field);
	}

	/**
	 * The filter to edit — a node's or the setting's own.
	 * @param {any} root {Kind, NodeChildren}
	 */
	show(root) {
		this.root = root;
		this.root.NodeChildren ??= [];
		this.taken = root;
		this.draw();
	}

	/**
	 * A filter line: the root and a group, how it joins; a condition, its three.
	 * @param {any} node
	 * @param {any} parent the group it stands in — none for the root
	 * @returns {(string | import('../table/rowsTable.js').TableCell)[]}
	 */
	cells(node, parent) {
		const kind = Number(node.Kind ?? 0);
		// The root has no Use: switched off, every line under it would read as set while nothing filters.
		const use = parent === null ? '' : this.flagCell(node.Use !== 0, (checked) => { node.Use = checked ? 1 : 0; });
		if (parent === null || node.Node === NodeKind.Group) {
			const joins = /** @type {[number, string][]} */ (groupKinds().map((caption, at) => [at, caption]));
			const joined = joins[kind]?.[1] ?? '';
			return [use, this.wordCell(joins, kind, (chosen) => { node.Kind = chosen; },
				parent === null ? `${_('Filter')} (${joined})` : joined), '', ''];
		}
		const left = this.fieldCell(String(node.LPath ?? ''), String(node.LText ?? ''), (field) => {
			const before = this.fields.fieldAt(String(node.LPath ?? ''))?.types[0];
			node.LPath = field.path;
			node.LText = field.title;
			node.LLeaf = field.id;
			// Another type — the value it was compared with means nothing: its type's own empty instead. The same type keeps
			// what was typed.
			if (field.types[0] !== before)
				this.takeEmpty(node, field);
		});
		const words = comparisons();
		const comparison = this.wordCell(offeredComparisons.map((at) => [at, words[at]]), kind, (chosen) => {
			node.Kind = chosen;
			this.fitValue(node);
		});
		if (!takesValue(kind))
			return [use, left, comparison, ''];
		const type = this.typeOf(node);
		// A list has a window of its own; what it holds is said, not typed.
		if (takesList(kind) && !node.RPath)
			return [use, left, comparison, { text: listOf(type, valuesOf(node.RValue)).Presentation,
				choose: async () => {
					const values = await editValueList(this.fields, type, valuesOf(node.RValue), this.choose);
					if (values === null)
						return;
					node.RValue = listOf(type, values);
					node.Use = 1;
					this.draw();
				},
				clear: () => {
					node.RValue = listOf(type, []);
					this.draw();
				} }];
		return [use, left, comparison, this.valueCell(type, node.RValue, String(node.RText || (node.RValue?.Presentation ?? '')), (value, text) => {
			// …how it reads said beside it as well: the thin client reads it there
			node.RValue = value !== undefined && text !== '' ? { ...value, Presentation: text } : value;
			node.RText = text;
		}, this.choose)];
	}

	/**
	 * The group a new line goes into — the one taken, or the one the line taken stands in — and where in it.
	 * @returns {{group: any, at: number}}
	 */
	placeForNew() {
		const taken = this.taken ?? this.root;
		if (taken === this.root || taken.Node === NodeKind.Group) {
			taken.NodeChildren ??= [];
			return { group: taken, at: taken.NodeChildren.length };
		}
		const parent = this.parentOf(taken) ?? this.root;
		return { group: parent, at: parent.NodeChildren.indexOf(taken) + 1 };
	}

	/**
	 * @param {any} node
	 * @returns {any} the group the line stands in
	 */
	parentOf(node) {
		/** @type {(group: any) => any} */
		const find = (group) => {
			for (const child of group.NodeChildren ?? []) {
				if (child === node)
					return group;
				const found = child.Node === NodeKind.Group ? find(child) : null;
				if (found !== null)
					return found;
			}
			return null;
		};
		return find(this.root);
	}

	/**
	 * A condition on the field — the one taken, or the first — added where the line taken is.
	 * @param {Field | null} field
	 */
	addCondition(field) {
		const chosen = field ?? this.fields.allFields()[0];
		if (chosen === undefined)
			return;
		const { group, at } = this.placeForNew();
		const node = { NodeType: filterNode, Node: NodeKind.Condition, Use: 1, Display: 0, Text: '', Kind: 0,
			LPath: chosen.path, LText: chosen.title, LLeaf: chosen.id, RPath: '', RText: '', RLeaf: -1 };
		this.takeEmpty(node, chosen);
		group.NodeChildren.splice(at, 0, node);
		this.taken = node;
		this.draw();
	}

	/**
	 * The type a condition's value is of: its field's, whole — a cell of one of several types stands on none until a value is
	 * chosen (the thin client's AdjustValue); a field not offered now (one under a reference not opened) — the value's own.
	 * @param {any} node
	 */
	typeOf(node) {
		return this.fields.fieldAt(String(node.LPath ?? ''))?.type ?? { Types: [{ TypeId: valuesOf(node.RValue)[0]?.t ?? Type.String }] };
	}

	/**
	 * A condition's right-hand side set to its field's type's own empty (the thin client's AdjustValue) — none for a field
	 * of several types, which has no one type to be the empty of.
	 * @param {any} node
	 * @param {Field} field
	 */
	takeEmpty(node, field) {
		const empty = field.types.length > 1 ? undefined : this.fields.emptyOf(field.types[0] ?? Type.String);
		node.RText = '';
		if (takesList(node.Kind))
			node.RValue = listOf(field.type, []);
		else if (empty !== undefined)
			node.RValue = empty;
		else
			delete node.RValue;
	}

	/**
	 * A condition's right-hand side made what its comparison takes: a value and a list, each into the other — the thin
	 * client's RightValue.
	 * @param {any} node
	 */
	fitValue(node) {
		const list = node.RValue?.t === Type.ValueList;
		if (node.RPath || takesList(node.Kind) === list)
			return;
		if (!list) {
			const { RText: text } = node;
			const empty = node.RValue === undefined || (text === '' && [undefined, '', 0, false, emptyDate].includes(node.RValue.v));
			node.RValue = listOf(this.typeOf(node), empty ? [] : [text !== '' ? { ...node.RValue, Presentation: text } : node.RValue]);
			node.RText = '';
			return;
		}
		const [first] = valuesOf(node.RValue);
		const field = this.fields.fieldAt(String(node.LPath ?? ''));
		if (first === undefined) {
			delete node.RValue;
			if (field !== undefined && field !== null)
				this.takeEmpty(node, field);
			return;
		}
		const { Presentation: text = '', ...value } = first;
		node.RValue = value;
		node.RText = text;
	}

	/** A group (And), added where the line taken is, taken itself. */
	addGroup() {
		const { group, at } = this.placeForNew();
		const node = { NodeType: filterNode, Node: NodeKind.Group, Use: 1, Display: 0, Text: '', Kind: 0,
			NodeChildren: [] };
		group.NodeChildren.splice(at, 0, node);
		this.taken = node;
		this.draw();
	}

	/** A copy of the line taken — a group with what is under it — added where a new line goes, taken. */
	copyLine() {
		const taken = this.taken;
		if (taken === null || taken === this.root)
			return;
		// Placed before it is made: the place is read from the line taken, which the copy is not.
		const { group, at } = this.placeForNew();
		const copy = structuredClone(taken);
		group.NodeChildren.splice(at, 0, copy);
		this.taken = copy;
		this.draw();
	}

	/** The line taken wrapped in a group (And) in its own place — the line stays taken (ibFilterEditor's Group conditions). */
	groupLine() {
		const taken = this.taken;
		const parent = taken !== null ? this.parentOf(taken) : null;
		if (parent === null)
			return;
		const group = { NodeType: filterNode, Node: NodeKind.Group, Use: 1, Display: 0, Text: '', Kind: 0,
			NodeChildren: [taken] };
		parent.NodeChildren.splice(parent.NodeChildren.indexOf(taken), 1, group);
		this.draw();
	}

	/** The group taken lifted out: its lines take its place, in their order — Group conditions undone; the root stays. */
	ungroupLine() {
		const taken = this.taken;
		const parent = taken !== null && taken.Node === NodeKind.Group ? this.parentOf(taken) : null;
		if (parent === null)
			return;
		const children = taken.NodeChildren ?? [];
		parent.NodeChildren.splice(parent.NodeChildren.indexOf(taken), 1, ...children);
		this.taken = children[0] ?? parent;
		this.draw();
	}

	/** The line taken removed — a group with what is under it. */
	removeLine() {
		const taken = this.taken;
		const parent = taken !== null ? this.parentOf(taken) : null;
		if (parent === null)
			return;
		const at = parent.NodeChildren.indexOf(taken);
		parent.NodeChildren.splice(at, 1);
		this.taken = parent.NodeChildren[Math.min(at, parent.NodeChildren.length - 1)] ?? parent;
		this.draw();
	}

	/**
	 * The line taken moved among the lines of its group.
	 * @param {number} step
	 */
	moveLine(step) {
		const taken = this.taken;
		const parent = taken !== null ? this.parentOf(taken) : null;
		if (parent !== null && moveIn(parent.NodeChildren, taken, step))
			this.draw();
	}
}
