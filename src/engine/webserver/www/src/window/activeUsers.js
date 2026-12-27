// ACTIVE USERS (schema 2) — the thin client's window (frmclient/win/dlgs/activeUser.cpp), drawn the same way: who works in
// the base and the locks they hold, a table under a tab each, read again while the window is up. Ending a session and
// releasing a lock are the studio's: here both are only shown.

import { dispose, showWhenDrawn } from '../controls/control.js';
import { _ } from '../localization.js';
import { tabGroup } from '../settings/settingsWindow.js';
import { RowsTable } from '../table/rowsTable.js';

/** @typedef {import('../protocol/session.js').Session} Session */
/** @typedef {import('../protocol/pictures.js').Pictures} Pictures */
/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

const schema = 2;

// How long after an answer the next is asked for: after, so a slow line has one reading on its way, never several.
const readAgain = 1000;

/** @typedef {import('../table/rowsTable.js').TableColumn} TableColumn */

// The columns and their widths, the thin client's as the page's font takes them.
const userColumns = () => /** @type {TableColumn[]} */ ([[_('User'), 170], [_('Program'), 155], [_('Type'), 70], [_('Started'), 145],
	[_('Computer'), 125], [_('State'), 140]]);
const lockColumns = () => /** @type {TableColumn[]} */ ([[_('Namespace'), 180], [_('Key'), 200], [_('Mode'), 70], [_('User'), 100],
	[_('Acquired'), 140]]);

/**
 * @param {Session} session
 * @param {Pictures} pictures
 * @param {(error: Error) => void} refused  a refusal, told to the person
 */
export async function showActiveUsers(session, pictures, refused) {
	const read = () => session.call('schema', { Schema: schema });
	const answer = await read();
	await pictures.fetchFor(answer).catch(() => {});
	const dialog = /** @type {any} */ (document.createElement('wa-dialog'));
	dialog.label = _('Active users');
	dialog.className = 'active-users';
	const pages = [document.createElement('div'), document.createElement('div')];
	for (const page of pages)
		page.className = 'active-users-page';
	dialog.append(tabGroup([['users', _('Users'), pages[0]], ['locks', _('Locks'), pages[1]]]));
	document.body.append(dialog);
	const users = new RowsTable(pages[0], pictures, userColumns());
	const locks = new RowsTable(pages[1], pictures, lockColumns());
	const show = (/** @type {ProtocolNode} */ shown) => {
		users.show((shown.Sessions?.NodeChildren ?? []).map((one) => ({ key: one.Session, picture: shown.Picture,
			cells: [one.User, one.Program, one.Type, one.Started, one.Computer, one.Activity].map((text) => String(text ?? '')) })));
		locks.show((shown.Locks?.NodeChildren ?? []).map((one) => ({ key: one.Lock,
			cells: [one.Namespace, one.Key, one.Mode, one.User, one.Acquired].map((text) => String(text ?? '')) })));
	};
	show(answer);

	/** @type {ReturnType<typeof setTimeout> | undefined} the next reading — none once the window is closed */
	let timer = setTimeout(refresh, readAgain);
	async function refresh() {
		try {
			show(await read());
			if (timer !== undefined)
				timer = setTimeout(refresh, readAgain);
		}
		catch (error) {
			if (timer === undefined)
				return;
			// What it shows would stand there as if it were so now.
			dialog.open = false;
			refused(/** @type {Error} */ (error));
		}
	}
	dialog.addEventListener('wa-after-hide', () => {
		clearTimeout(timer);
		timer = undefined;
		dispose(dialog);
	});
	showWhenDrawn(dialog);
}
