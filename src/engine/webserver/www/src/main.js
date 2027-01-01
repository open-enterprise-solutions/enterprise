// THE PAGE — a publication's client in the browser. The base is the address's first segment; its socket stands beside
// the page. The page logs in, then draws the window the server answers with, and keeps drawing it as the answers come.

import { setBasePath } from '../vendor/webawesome/3.14.0/webawesome.loader.js';
import './controls/index.js';
import './docView/index.js';
// The application's property cells — a studio's page would import the studio's beside them (properties/index.js).
import './properties/runtime.js';
import { _, format, readDictionary } from './localization.js';
import { startAssistant } from './window/assistantAccess.js';
import { readLanguages } from './properties/translate.js';
import { Connection } from './protocol/connection.js';
import { Mode, Session } from './protocol/session.js';
import { Pictures } from './protocol/pictures.js';
import { logIn } from './window/login.js';
import { hideSplash, showBrand, showSplash } from './window/splash.js';
import { ClientWindow } from './window/window.js';
import { moveDialogs } from './window/dialogMove.js';
import { applyKeptTheme } from './window/theme.js';

// Where the standard controls load from: named here, for the library would take it from the page's address, and the files
// need not be beside it (index.html).
setBasePath(new URL('../vendor/webawesome/3.14.0', import.meta.url).pathname);

const root = /** @type {HTMLElement} */ (document.getElementById('client'));
// The base's name as a person reads it: the address carries it escaped (%D0%B1…), which is what the browser shows
// nowhere else — the title, the login and every box are said with the name.
const publication = decodeURIComponent(location.pathname.split('/').filter(Boolean)[0] ?? '');

async function start() {
	// Until the base is reached the page says in the browser's language only what it says with no base — an address
	// without a publication, a base not reached — as the thin client speaks the machine's before it has a base. The
	// splash says no word until the base names its language, as the thin client's has none: an English base's opening
	// said Russian in a Russian browser (2026-12-08). The page is painted in the theme chosen in this browser, the splash
	// too, as the thin client builds its window in the one chosen on its machine.
	//
	// Asked for as the base is reached, not before: it is the base's language too, mostly, and nothing is said meanwhile.
	const words = readDictionary(navigator.language);
	if (publication === '') {
		await words;
		root.textContent = _('No publication in the address: open /<publication>/.');
		hideSplash();
		return;
	}
	document.title = publication;
	applyKeptTheme();
	moveDialogs();
	const connection = Connection.beside(location);
	// The application's client — appworkspace's in the browser: its documents are those docView/index.js registers.
	const session = new Session(connection, Mode.Workspace);
	const pictures = new Pictures(session);
	// A base not reached, or a login refused for anything but the name and the password, is said in the window's place
	// and the page goes no further — ONE road, the thin client's message box at its start (ibFrontendMainFrame::Show).
	try {
		await connection.open();
		// The client and its session, anonymous, and the base's language before a word of the login is said: it comes with
		// the names its login window offers.
		const users = await session.connect();
		showBrand(pictures.url(session.logo), pictures.url(session.icon));
		await readDictionary(session.locale);
		showSplash(_('Logging in'));
		await logIn(root, session, publication, users);
		// …and the page's own words in the session's language once a person is in — the user's, else the base's — as the
		// login answers it and the server says its own (the thin client's Login): read only the base's, the page said its
		// «File» in English beside the server's «Administration» in Ukrainian to a Ukrainian user of an English base
		// (2026-12-18).
		await readDictionary(session.locale);
	}
	catch (error) {
		await words;
		root.textContent = `${publication}: ${format(_('Could not log in: %s'), /** @type {Error} */ (error).message)}`;
		hideSplash();
		return;
	}
	addEventListener('pagehide', () => session.logout());
	showSplash(_('Opening the window'));
	await readLanguages(session, session.frame);
	// The login's answer is the first frame: the session holds it, and the window draws it as it comes up.
	const clientWindow = new ClientWindow(root, session, pictures);
	if (session.frame !== null)
		await clientWindow.draw(session.frame);
	await clientWindow.settled();
	hideSplash();
	// The person's assistant access, started by itself when they left it on — as the thin client starts its port at login.
	await startAssistant(session);
	// What the forms and the dialogs to come are drawn with, not met yet: loaded now that nothing waits for it, by the loader's
	// own list - the first of each came up piece by piece, or late (Max, 2026-12-27).
	const components = document.createElement('div');
	components.hidden = true;
	components.dataset.waPreload = ['checkbox', 'dialog', 'divider', 'dropdown', 'dropdown-item', 'input', 'option', 'radio', 'radio-group',
		'select', 'slider', 'tab', 'tab-group', 'tab-panel', 'textarea'].map((name) => `wa-${name}`).join(' ');
	document.body.append(components);
}

start();
