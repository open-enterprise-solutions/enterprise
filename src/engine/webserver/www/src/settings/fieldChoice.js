// A FIELD CHOSEN — the settings' fields as a tree in a window of its own, the cursor on the one held (the thin client's
// ibSettingsFieldTree::ChooseField): a double click takes a field, and opens a reference, which is a road to the fields of
// what it points at; OK takes the one under the cursor, a reference too. Over a cell of a settings window, and alone: the
// server's question FieldChoice, asked for a cell of a form that holds a field.

import { _ } from '../localization.js';
import { SettingsWindow, doneEvent, editWindow } from './settingsWindow.js';

/** @typedef {import('./fieldTree.js').Field} Field */
/** @typedef {import('./fieldTree.js').SettingsFieldTree} SettingsFieldTree */

// The class of a field as a value (ibValueCompositionField), as the wire names it.
const compositionField = '196320117812292885';

/** The tree of the fields, OK pressed by a double click on one. @param {SettingsFieldTree} fields @param {string} path */
function choicePane(fields, path) {
	const pane = fields.pane((field, open) => {
		if (fields.isReference(field))
			open();
		else
			pane.dispatchEvent(new CustomEvent(doneEvent, { bubbles: true }));
	}, path);
	return pane;
}

/**
 * @param {SettingsFieldTree} fields
 * @param {string} path the field held
 * @returns {Promise<Field | null>} null — none taken
 */
export async function chooseField(fields, path) {
	const before = fields.taken;
	const pane = choicePane(fields, path);
	const chosen = await editWindow(_('Select field'), 'field-choice', pane) ? fields.taken : null;
	fields.removePane(pane);
	fields.taken = before;
	return chosen;
}

export class FieldChoice extends SettingsWindow {
	/**
	 * @param {import('../window/questions.js').Questions} questions
	 * @param {import('../protocol/patch.js').ProtocolNode} request its Fields, References and Path
	 */
	constructor(questions, request) {
		super(questions, request);
		this.open(_('Select field'), 'field-choice');
	}

	content() {
		return choicePane(this.fields, String(this.request.Path ?? ''));
	}

	/** The field as a value; none taken — none. */
	response() {
		const field = this.fields.taken;
		return field === null ? {} : { Value: { t: compositionField, p: field.path, n: field.title, l: field.id } };
	}
}
