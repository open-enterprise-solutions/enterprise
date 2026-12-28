// THE LOGIN — as the thin client's start: a base with no users lets the person in at once; one with users asks for the
// name among those it offers (connect read them) and the password. A name or a password refused is said in the form, and
// the person tries again with the password typed anew, on a client connected anew — the refused one went with it.
// Any other refusal is no name to ask for: it is thrown, and the page says it in the form's place (main.js) — a login
// window over a base that cannot start read as a wrong password (the demo, 2026-12-04). Its words are said in the
// base's language, which came with the names.

import { _ } from '../localization.js';
import { Refusal } from '../protocol/connection.js';
import { hideSplash } from './splash.js';

/** @typedef {import('../protocol/session.js').Session} Session */

/**
 * The login, asking the person until the session is logged in.
 * @param {HTMLElement} root
 * @param {Session} session
 * @param {string} publication the base's name in the address
 * @param {string[]} users the names the base offers (Session.connect)
 * @returns {Promise<void>}
 */
export async function logIn(root, session, publication, users) {
	if (users.length === 0) {
		await session.login('', '');
		return;
	}
	return new Promise((resolve, reject) => {
		const form = document.createElement('form');
		form.className = 'login';
		const heading = document.createElement('h1');
		heading.textContent = `${_('Authentication to information base')} · ${publication}`;

		const user = /** @type {any} */ (document.createElement('wa-select'));
		user.label = _('User');
		user.setAttribute('name', 'user');
		for (const name of users) {
			const option = /** @type {any} */ (document.createElement('wa-option'));
			option.value = name;
			option.textContent = name;
			user.append(option);
		}
		user.value = users[0];

		const password = /** @type {any} */ (document.createElement('wa-input'));
		password.label = _('Password');
		password.setAttribute('type', 'password');
		password.setAttribute('password-toggle', '');
		password.setAttribute('autocomplete', 'current-password');

		const refusal = document.createElement('p');
		refusal.className = 'refusal';
		refusal.setAttribute('role', 'alert');

		const enter = document.createElement('wa-button');
		enter.setAttribute('type', 'submit');
		enter.setAttribute('variant', 'brand');
		enter.textContent = _('Log in');

		form.append(heading, user, password, refusal, enter);
		form.addEventListener('submit', async (event) => {
			event.preventDefault();
			refusal.textContent = '';
			enter.setAttribute('loading', '');
			try {
				// A client a refused login ended is connected again first: a client is let into once.
				if (session.client === null)
					await session.connect();
				await session.login(user.value ?? '', password.value ?? '');
				resolve();
			}
			catch (error) {
				// …and a refusal of anything else ends the asking, as the thin client's loop ends.
				if (!(error instanceof Refusal) || error.code !== 401) {
					reject(error);
					return;
				}
				refusal.textContent = /** @type {Error} */ (error).message;
				password.value = '';
				password.focus?.();
			}
			finally {
				enter.removeAttribute('loading');
			}
		});
		root.replaceChildren(form);
		password.focus?.();
		hideSplash();
	});
}
