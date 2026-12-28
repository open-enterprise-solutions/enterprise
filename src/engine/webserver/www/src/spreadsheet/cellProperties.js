// HOW THE CELLS TAKEN LOOK — the properties of a cell the desktop's inspector shows (ibPropertyGridEditorSpreadsheet), in a
// window of its own: the look of the first of them, and what is changed in it given to all of them. What a cell means to a
// template — its parameter, how it is filled — is the studio's.

import { _ } from '../localization.js';
import { PropertyGrid } from '../properties/propertyGrid.js';
import '../properties/runtime.js';
import { editWindow } from '../settings/settingsWindow.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

/** @param {[number, string][]} members */
const choices = (members) => members.map(([Id, Title]) => ({ Id, Title }));

/**
 * A cell's properties as a property grid's rows: Name — the cell's own field, Value — what it holds, or the sheet's default.
 * @param {import('./sheet.js').SheetNode} cell
 * @param {string} address
 * @returns {ProtocolNode[]}
 */
function rowsOf(cell, address) {
	const row = (/** @type {string} */ Class, /** @type {string} */ Name, /** @type {string} */ Title, /** @type {any} */ standard,
		/** @type {[number, string][]} */ members = []) => ({ Class, Name, Title, Value: cell[Name] ?? standard, NodeChildren: choices(members) });
	return [
		{ Title: _('General'), NodeChildren: [
			{ Class: 'ibPropertyString', Name: '', Title: _('Name'), Value: address, ReadOnly: true },
			row('ibPropertyBoolean', 'readOnly', _('Read only'), false),
		] },
		{ Title: _('Alignment'), NodeChildren: [
			row('ibPropertyEnum', 'fit', _('Fit mode'), 4, [[4, _('Auto')], [5, _('Clip')], [6, _('Wrap')], [7, _('Mask', 'text placement')]]),
			row('ibPropertyEnum', 'alignHorz', _('Horizontal'), 0, [[0, _('Left')], [0x0900, _('Center')], [0x0200, _('Right')]]),
			row('ibPropertyEnum', 'alignVert', _('Vertical'), 0x0900, [[0, _('Top')], [0x0900, _('Center')], [0x0400, _('Bottom')]]),
			row('ibPropertyEnum', 'orient', _('Orientation text'), 4, [[4, _('Horizontal')], [8, _('Vertical')]]),
		] },
		{ Title: _('Appearance'), NodeChildren: [
			row('ibPropertyFont', 'font', _('Font'), ''),
			row('ibPropertyColour', 'background', _('Background colour'), ''),
			row('ibPropertyColour', 'textColour', _('Text colour'), ''),
		] },
	];
}

/** @param {import('./spreadsheet.js').Spreadsheet} box */
export async function editCellProperties(box) {
	const blocks = box.selection.blocks();
	const last = blocks.at(-1);
	if (last === undefined)
		return;
	const first = box.selection.grid.byPlace.get(`${last.top}:${last.left}`) ?? {};
	const corner = `R${last.top + 1}C${last.left + 1}`, far = `R${last.bottom + 1}C${last.right + 1}`;
	/** @type {Record<string, any>} */
	const changed = {};
	const grid = new PropertyGrid((row, now) => { changed[row.Name ?? ''] = now.Value; });
	grid.show(rowsOf(first, corner === far ? corner : `${corner}:${far}`));
	if (!await editWindow(_('Properties'), 'cell-properties', grid.element) || Object.keys(changed).length === 0)
		return;
	box.change((draft) => {
		for (const block of blocks) {
			for (let row = block.top; row <= block.bottom; row++) {
				for (let col = block.left; col <= block.right; col++) {
					const cell = draft.cell(row, col);
					for (const [name, value] of Object.entries(changed)) {
						// An empty colour or font is the sheet's: a cell says nothing of it.
						if (value === '')
							delete cell[name];
						else
							cell[name] = value;
					}
				}
			}
		}
	});
}
