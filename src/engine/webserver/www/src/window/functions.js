// ALL FUNCTIONS (schema 1) — the objects the person may open, grouped by kind, each by its Item, every kind open as the
// thin client's (ExpandAll); one picked is opened as the navigation opens it: schema {Schema 1, Command 1 Open, Args
// {Item, Type}}, Type 100 — the object's default. An application has hundreds of them: the search over the tree
// narrows it as it is typed.

import { dispose, showWhenDrawn } from '../controls/control.js';
import { _ } from '../localization.js';
import { RowsTable } from '../table/rowsTable.js';
import { ViewMode } from '../table/table.js';

/** @typedef {import('../protocol/session.js').Session} Session */
/** @typedef {import('../protocol/pictures.js').Pictures} Pictures */

const schema = 1;
const open = 1;
const byDefault = 100;

/**
 * @param {Session} session
 * @param {Pictures} pictures
 * @param {(error: Error) => void} refused  a refusal, told to the person
 */
export async function showFunctions(session, pictures, refused) {
	const answer = await session.call('schema', { Schema: schema });
	await pictures.fetchFor(answer).catch(() => {});
	const dialog = /** @type {any} */ (document.createElement('wa-dialog'));
	dialog.label = _('All operations');
	dialog.className = 'functions';
	/** @type {import('../table/rowsTable.js').TableRow[]} the kinds, each open on its objects; one with none the person may open is left out */
	const kinds = (answer.Groups?.NodeChildren ?? []).map((group) => ({ key: `kind ${group.Title}`, picture: group.Icon, open: true,
		cells: [group.Title ?? ''], rows: (group.NodeChildren ?? []).map((one) => ({ key: one.Item, picture: one.Icon, cells: [one.Title ?? ''] })) }));
	const holder = document.createElement('div');
	holder.className = 'table-holder';
	const tree = new RowsTable(holder, pictures, [['', 360]], { view: ViewMode.Tree, lines: false, activate: async (row) => {
		if (row.rows !== undefined)
			return;
		dialog.open = false;
		await session.call('schema', { Schema: schema, Command: open, Args: { Item: Number(row.key), Type: byDefault } }).catch(refused);
	} });
	const search = /** @type {any} */ (document.createElement('wa-input'));
	search.setAttribute('type', 'search');
	search.setAttribute('placeholder', _('Search'));
	search.setAttribute('aria-label', _('Search'));
	search.setAttribute('autofocus', '');
	const nothing = document.createElement('p');
	nothing.className = 'nothing-found';
	nothing.textContent = _('Not found');
	nothing.hidden = true;
	const show = () => {
		const shown = narrowed(kinds, search.value ?? '');
		tree.show(shown);
		nothing.hidden = shown.length > 0;
	};
	search.addEventListener('input', show);
	show();
	dialog.append(search, holder, nothing);
	dialog.addEventListener('wa-after-hide', () => dispose(dialog));
	showWhenDrawn(dialog);
}

/**
 * The kinds narrowed to the objects whose title holds the text, in any case; a kind with none of them is left out, an
 * empty text leaves them all.
 * @param {import('../table/rowsTable.js').TableRow[]} kinds
 * @param {string} text
 */
function narrowed(kinds, text) {
	const wanted = text.trim().toLocaleLowerCase();
	return kinds.map((kind) => ({ ...kind, rows: kind.rows?.filter((one) => String(one.cells[0]).toLocaleLowerCase().includes(wanted)) }))
		.filter((kind) => (kind.rows?.length ?? 0) > 0);
}
