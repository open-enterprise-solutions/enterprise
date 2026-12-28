// WHAT IS DONE WITH A SHEET FROM THE WINDOW — the menu and the tools the desktop's window takes from the sheet it shows
// (ibSpreadsheetEditView::CreateMenuBar, OnCreateToolbar), and the menu under the pointer over it (ibGridEditor::
// OnMouseRightDown). All of it acts on the cells taken; what changes the sheet is on while it takes edits. Its areas are a
// template's, made in the studio.

import { Command } from '../docView/tabDocument.js';
import { _ } from '../localization.js';
import { Picture } from '../protocol/pictures.js';
import { editWindow } from '../settings/settingsWindow.js';
import { editCellProperties } from './cellProperties.js';
import { caption, checkBox, numberInput, numberOf } from '../window/inputs.js';
import { editFocused } from '../window/editFocused.js';
import { chooseFile } from '../window/files.js';

/** @typedef {import('./spreadsheet.js').Spreadsheet} Spreadsheet */
/** @typedef {import('./sheetDraft.js').Axis} Axis */
/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

// The zooms the desktop's tool offers, and Ctrl with the wheel steps by.
export const zooms = [0.5, 0.75, 1, 1.25, 1.5, 1.75, 2, 2.25];

// What a drawing shows (ibSpreadsheetDrawingType), and a picture whole in its box, its sides kept (ibPictureSize).
const Drawing = Object.freeze({ Picture: 0, Line: 1, Rectangle: 2 });
const proportional = 1;

/** @param {Spreadsheet} box */
function commandsOf(box) {
	const Enabled = !box.readOnly;
	/** An item that changes the sheet by the block taken last. */
	const edit = (/** @type {string} */ Title, /** @type {(draft: import('./sheetDraft.js').SheetDraft, block: import('./selection.js').Block) => void} */ make,
		/** @type {string} */ picture = '') => ({ Title, Picture: picture, Enabled, done: () => {
		const block = box.selection.blocks().at(-1);
		if (block !== undefined)
			box.change((draft) => make(draft, block));
	} });
	const draw = (/** @type {string} */ Title, /** @type {number} */ type) => ({ Title, Enabled, done: () => insertDrawing(box, type) });
	return {
		freezeRow: edit(_('Freeze row'), (draft, block) => draft.freeze(block.top, 0)),
		freezeColumn: edit(_('Freeze column'), (draft, block) => draft.freeze(0, block.left)),
		freeze: edit(_('Freeze row/col table'), (draft, block) => draft.freeze(block.bottom, block.right), Picture.Freeze),
		addRowBreak: edit(_('Add brake row'), (draft, block) => draft.addBreak('rows', block.top, box.lastLine('rows'))),
		addColumnBreak: edit(_('Add brake column'), (draft, block) => draft.addBreak('cols', block.left, box.lastLine('cols'))),
		deleteRowBreak: edit(_('Delete brake row'), (draft, block) => draft.deleteBreak('rows', block.top)),
		deleteColumnBreak: edit(_('Delete brake column'), (draft, block) => draft.deleteBreak('cols', block.left)),
		borderLeft: edit(_('Left border'), (draft, block) => draft.border(block, ['left'])),
		borderTop: edit(_('Top border'), (draft, block) => draft.border(block, ['top'])),
		borderRight: edit(_('Right border'), (draft, block) => draft.border(block, ['right'])),
		borderBottom: edit(_('Bottom border'), (draft, block) => draft.border(block, ['bottom'])),
		borderAll: edit(_('Border all'), (draft, block) => draft.border(block, ['left', 'top', 'right', 'bottom'], { each: true })),
		borderAround: edit(_('Border around'), (draft, block) => draft.border(block, ['left', 'top', 'right', 'bottom'])),
		borderNone: edit(_('No border'), (draft, block) => draft.border(block, ['left', 'top', 'right', 'bottom'], { each: true, drawn: false })),
		picture: draw(_('Picture...'), Drawing.Picture),
		line: draw(_('Line', 'drawing border'), Drawing.Line),
		rectangle: draw(_('Rectangle'), Drawing.Rectangle),
		groupRows: edit(_('Group rows'), (draft, block) => draft.group('rows', block.top, block.bottom)),
		ungroupRows: edit(_('Ungroup rows'), (draft, block) => draft.ungroup('rows', block.top, block.bottom)),
		groupColumns: edit(_('Group columns'), (draft, block) => draft.group('cols', block.left, block.right)),
		ungroupColumns: edit(_('Ungroup columns'), (draft, block) => draft.ungroup('cols', block.left, block.right)),
		merge: edit(_('Merge cells'), (draft, block) => draft.merge(block), Picture.MergeCells),
		properties: { Title: _('Properties'), Enabled, done: () => editCellProperties(box) },
		editable: { Title: _('Editable'), Enabled: box.takesEdits, Checked: !box.readOnly, done: () => box.enableEditing(box.readOnly) },
		showCells: { Title: _('Show cells'), Picture: Picture.ShowCells, Checked: box.gridLines, done: () => box.show({ gridLines: !box.gridLines }) },
		showHeaders: { Title: _('Show headers'), Picture: Picture.ShowHeaders, Checked: box.headers, done: () => box.show({ headers: !box.headers }) },
	};
}

/** @param {Spreadsheet} box @returns {ProtocolNode} */
export function sheetMenu(box) {
	const of = commandsOf(box);
	const separator = { Separator: true };
	return { Title: _('Spreadsheet'), NodeChildren: [
		{ Title: _('Freeze'), NodeChildren: [of.freezeRow, of.freezeColumn] },
		{ Title: _('Print brake'), NodeChildren: [of.addRowBreak, of.addColumnBreak, of.deleteRowBreak, of.deleteColumnBreak] },
		{ Title: _('Border'), NodeChildren: [of.borderLeft, of.borderTop, of.borderRight, of.borderBottom, separator, of.borderAll,
			of.borderAround, of.borderNone] },
		{ Title: _('Drawings'), NodeChildren: [of.picture, of.line, of.rectangle] },
		separator, of.showCells, of.showHeaders, of.editable,
		{ Title: _('Grouping'), NodeChildren: [of.groupRows, of.ungroupRows, separator, of.groupColumns, of.ungroupColumns] },
		separator, of.merge, of.properties,
	] };
}

/** The tools, left to right; null — a separator. @param {Spreadsheet} box @returns {(ProtocolNode | null)[]} */
export function sheetTools(box) {
	const of = commandsOf(box);
	return [of.merge, null, of.showCells, of.showHeaders, null, of.freeze];
}

/**
 * The menu under the pointer: what is done with the cells taken, and over a label with its rows or its columns.
 * @param {Spreadsheet} box
 * @param {Axis | undefined} axis whose label is under the pointer
 * @returns {{items: ProtocolNode[], done: (id: number) => void}}
 */
export function contextMenu(box, axis) {
	const Enabled = !box.readOnly;
	/** @type {[string, () => void, string, boolean?][]} */
	const commands = [
		[_('Copy'), () => editFocused(Command.Copy), Picture.ClipboardCopy, true],
		[_('Paste'), () => editFocused(Command.Paste), Picture.Paste],
		[_('Delete'), () => editFocused(Command.Delete), Picture.Delete],
	];
	if (axis !== undefined) {
		const [size, title, free] = axis === 'cols' ? [_('Column width...'), _('Column width'), _('Default column width')]
			: [_('Row height...'), _('Row height'), _('Auto row height')];
		const sized = (/** @type {number | undefined} */ given) => box.changeLines(axis, (draft, from, to) => draft.setSize(axis, from, to, given));
		commands.push([_('Hide'), () => sized(0), ''], [_('Display'), () => sized(undefined), ''],
			[size, async () => {
				const given = await askSize(title, free, box.sizeOf(axis));
				if (given !== null)
					sized(given === 0 ? undefined : given);
			}, '']);
		if (axis === 'cols')
			commands.push([_('Fit width to content'), () => box.changeLines(axis, (draft, from, to) => {
				for (let col = from; col <= to; col++)
					draft.setSize(axis, col, col, box.contentWidth(col));
			}), '']);
	}
	commands.push([_('Properties'), () => editCellProperties(box), '']);
	return { items: commands.map(([Caption, , Picture, always], Id) => ({ Id, Caption, Picture, Enabled: always === true || Enabled })),
		done: (id) => commands[id][1]() };
}

/**
 * A size asked: the desktop's window of a width or a height — a number, or a tick that gives it up.
 * @param {string} title
 * @param {string} free
 * @param {number} held
 * @returns {Promise<number | null>} 0 — given up; null — closed
 */
async function askSize(title, free, held) {
	const size = numberInput(1, 1000, held);
	size.setAttribute('aria-label', title);
	const given = checkBox();
	given.addEventListener('change', () => { size.disabled = given.checked; });
	const label = document.createElement('label');
	label.append(given, free);
	const fields = document.createElement('div');
	fields.className = 'page-setup';
	fields.append(caption(title), size, label);
	return await editWindow(title, 'size-window', fields) ? given.checked ? 0 : numberOf(size) : null;
}

/** @param {Spreadsheet} box @param {number} type */
async function insertDrawing(box, type) {
	const at = box.selection.anchor;
	if (at === null)
		return;
	const file = type === Drawing.Picture ? await chooseFile('image/*') : null;
	if (type === Drawing.Picture && file === null)
		return;
	const content = file !== null ? { size: proportional, picture: new Uint8Array(await file.arrayBuffer()) } : {};
	box.change((draft) => draft.addDrawing(type, at, content));
}
