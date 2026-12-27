// A LIST OF THE PLATFORM'S PARAMETERS — a line each, ticked or not, what it is called, its value (the thin client's
// ibParameterValuesDescription, which the appearance window and the other settings page both edit): none added, none
// left out — which ones is the kind's. A value is set in the table's cell, as its kind is (parameterCell); chosen,
// it is ticked (the kind may say otherwise of a value that means «as nobody said»); emptied, the parameter is
// forgotten; the tick keeps the value as it is, and an unticked one reads grey — kept, not applied. The node edited:
// {NodeChildren — <the kind's node>: Parameter, Use, Value (the value packed)}.

import { _ } from '../localization.js';
import { SettingsEditor } from './settingsEditor.js';

/** @typedef {import('../table/rowsTable.js').TableCell} TableCell */

export class ParameterValuesEditor extends SettingsEditor {
	/**
	 * @param {import('./fieldTree.js').SettingsFieldTree} fields
	 * @param {string} nodeType the node a parameter's line is written as
	 */
	constructor(fields, nodeType) {
		super(fields, [['', 40, true], [_('Parameter'), 190], [_('Value'), 230]]);
		this.nodeType = nodeType;
		/** @type {any} the values edited — a storey's own node, or a copy */
		this.values = { NodeChildren: [] };
		this.build([], false);
	}

	/**
	 * The values to edit, in place.
	 * @param {any} values {NodeChildren}
	 */
	show(values) {
		this.values = values;
		this.values.NodeChildren ??= [];
		this.draw();
	}

	rows() {
		return this.parameters().map(([parameter, caption]) => ({ key: parameter, cells: this.cells(parameter, caption) }));
	}

	/**
	 * The parameters listed, each with what it is called — said when drawn.
	 * @returns {[number, string][]}
	 */
	parameters() {
		return [];
	}

	/**
	 * A parameter's value in its cell.
	 * @param {number} parameter
	 * @param {string} caption what a window the cell opens is called
	 * @param {any} kept its value — undefined, none kept
	 * @param {(value: object | null, use?: boolean) => void} write a value set, packed — in force unless said; null — emptied
	 * @returns {TableCell}
	 */
	parameterCell(parameter, caption, kept, write) {
		return { text: String(kept ?? '') };
	}

	/**
	 * A parameter's line: its tick, what it is called, its value; grey while it is not ticked.
	 * @param {number} parameter
	 * @param {string} caption
	 * @returns {TableCell[]}
	 */
	cells(parameter, caption) {
		const said = this.find(parameter);
		const use = said?.Use === true;
		// The tick keeps the value as it is — a colour stays a colour; only the word «in force» changes.
		return [this.flagCell(use, (checked) => this.say(parameter, checked, said?.Value ?? {})), { text: caption, grey: !use },
			{ ...this.parameterCell(parameter, caption, said?.Value?.v,
				(value, inForce = value !== null) => this.say(parameter, inForce, value ?? {})), grey: !use }];
	}

	/**
	 * A person's word on a parameter (ibParameterValuesDescription::Say): unticked with nothing kept forgets it.
	 * @param {number} parameter
	 * @param {boolean} use
	 * @param {any} value the value packed — {} for none
	 */
	say(parameter, use, value) {
		const lines = this.values.NodeChildren;
		const at = lines.findIndex((/** @type {any} */ one) => Number(one.Parameter) === parameter);
		if (!use && Object.keys(value).length === 0) {
			if (at >= 0)
				lines.splice(at, 1);
		}
		else if (at >= 0)
			Object.assign(lines[at], { Use: use, Value: value });
		else
			lines.push({ NodeType: this.nodeType, Parameter: parameter, Use: use, Value: value });
		this.draw();
	}

	/** @param {number} parameter */
	find(parameter) {
		return this.values.NodeChildren.find((/** @type {any} */ one) => Number(one.Parameter) === parameter);
	}
}
