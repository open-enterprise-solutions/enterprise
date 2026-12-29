// KEYS PRESSED WHILE THE SERVER ANSWERS — held, and pressed in their order once the answer is on the page, as the thin
// client's are: its call holds the window, and the system keeps what is typed meanwhile. Here the page went on taking them. A
// code scanned after another stood behind the first, still in its field, and neither good was found; the letters typed after
// Insert went nowhere before the new line's cell was open, and what was left of the word found another good (2026-12-29).
//
// ⭐ HELD WHERE THE ANSWER DECIDES WHERE THEY GO: an act of the person's is out (Session.acts) — a button, a command, a text
// committed in the field they are still in (Control.isAwaited). A text committed as its field was left decides nothing of the
// field gone on to: that one is typed into at once, on a slow line too. So is a text of the page's own, in no form.
//
// Nothing typed ahead does what nobody has seen: a question come up since, or gone, lets the rest go, and so does Escape; and
// no button is pressed by a held key — a second Enter at a question went to the button it was asked by. A key of the
// browser's own is the browser's.

import { Control, EventKind } from '../controls/control.js';
import { Command } from '../docView/tabDocument.js';
import { editFocused, textFields } from './editFocused.js';

/** @typedef {import('../protocol/session.js').Session} Session */
/** @typedef {{said: KeyboardEventInit | null, text: string, over: Element[]}} HeldKey the key as it was pressed — none of a text put in
 *   with no key — the text it writes, and the questions up at the time */

// Pressed alone they are no key; the last three are a text still being put together.
const modifiers = ['Shift', 'Control', 'Alt', 'AltGraph', 'Meta', 'CapsLock', 'NumLock', 'Fn', 'Dead', 'Process', 'Unidentified'];
const ofBrowser = ['F5', 'F6', 'F11', 'F12'];
// With Ctrl: a page's keys, and an edit's; any other is the browser's or a command it is not worth waiting with.
const edits = new Map([['KeyA', Command.SelectAll], ['KeyC', Command.Copy], ['KeyX', Command.Cut], ['KeyV', Command.Paste]]);
const withCtrl = ['KeyS', 'KeyF', 'KeyZ', 'KeyY', 'Enter', 'NumpadEnter', 'Insert', 'Delete', 'Home', 'End', ...edits.keys()];

export class TypeAhead {
	/**
	 * @param {Session} session
	 * @param {() => Promise<void>} answered what was asked is answered, and on the page
	 */
	constructor(session, answered) {
		this.session = session;
		this.answered = answered;
		/** @type {HeldKey[]} */
		this.held = [];
		this.playing = false;
		/** a held key is being pressed now: what comes of it is its own */
		this.pressing = false;
		document.addEventListener('keydown', (event) => this.pressed(event), true);
		document.addEventListener('beforeinput', (event) => this.entered(/** @type {InputEvent} */ (event)), true);
	}

	/** On its way down, before anything on the page has it. @param {KeyboardEvent} event */
	pressed(event) {
		if (this.pressing || event.isComposing || !isHeldKey(event) || !this.waits())
			return;
		event.preventDefault();
		event.stopImmediatePropagation();
		if (event.key === 'Escape') {
			this.held = [];
			return;
		}
		if (event.repeat)
			return;   // a key held down is not one typed ahead
		const { key, code, location, ctrlKey, shiftKey, altKey, metaKey } = event;
		this.hold({ key, code, location, ctrlKey, shiftKey, altKey, metaKey }, writes(event) ? key : '');
	}

	/** A text put in with no key pressed: a phone's keyboard, a scanner that writes and does not press. @param {InputEvent} event */
	entered(event) {
		if (this.pressing || event.inputType !== 'insertText' || !event.data || !this.waits())
			return;
		event.preventDefault();
		event.stopImmediatePropagation();
		this.hold(null, event.data);
	}

	/** @param {KeyboardEventInit | null} said @param {string} text */
	hold(said, text) {
		this.held.push({ said, text, over: questions() });
		if (!this.playing)
			this.play();
	}

	/** What is typed now would go where the answer has yet to say. */
	waits() {
		if (this.playing)
			return true;   // …after those before it
		const { acts } = this.session;
		if (acts.length === 0)
			return false;
		if (!focused()?.matches(textFields))
			return true;
		const control = document.activeElement?.closest('[data-control]');
		return control instanceof Control && (control.isAwaited() || acts.some((act) => act !== EventKind.Change));
	}

	/** Each pressed once what the one before it asked for is answered. */
	async play() {
		this.playing = true;
		while (this.held.length > 0) {
			await this.answered().catch(() => {});   // …a frame that could not be drawn holds no keyboard
			const key = this.held.shift();
			const now = questions();
			if (key === undefined || now.length !== key.over.length || now.some((one) => !key.over.includes(one))) {
				this.held = [];
				break;
			}
			this.pressing = true;
			try {
				press(key);
			}
			finally {
				this.pressing = false;
			}
		}
		this.playing = false;
	}
}

/** It is held while the server answers, and not a part of another key, the browser's own or a command's of the browser. @param {KeyboardEvent} event */
const isHeldKey = (event) => !modifiers.includes(event.key) && !ofBrowser.includes(event.key)
	&& (writes(event) || !(event.altKey || ((event.ctrlKey || event.metaKey) && !withCtrl.includes(event.code))));

/** It writes its character: no command's key — AltGr, which Windows says as Ctrl and Alt, writes one. @param {KeyboardEvent} event */
const writes = (event) => [...event.key].length === 1
	&& (event.getModifierState('AltGraph') || !(event.ctrlKey || event.altKey || event.metaKey));

/** What waits for the person's answer: a dialog, a menu asked for — not the words offered to a text being typed. */
const questions = () => [...document.querySelectorAll('wa-dialog[open], .popup-menu:not(.quick-choice):popover-open')];

/** The element the keys go to, the innermost: the field inside a component. @returns {HTMLElement | null} */
function focused() {
	let at = document.activeElement;
	while (at?.shadowRoot?.activeElement)
		at = at.shadowRoot.activeElement;
	return at instanceof HTMLElement ? at : null;
}

/**
 * A key pressed for the person: told to the page as the browser tells it, and, where nothing on the page took it, done as
 * the browser does it.
 * @param {HeldKey} key
 */
function press({ said, text }) {
	const at = focused() ?? document.body;
	if (said !== null && !at.dispatchEvent(new KeyboardEvent('keydown', { ...said, bubbles: true, cancelable: true, composed: true })))
		return;
	const { key = '', code = '', shiftKey = false } = said ?? {};
	if (key === 'Tab')
		focusNext(at, shiftKey ? -1 : 1);
	else if (text === '' && (said?.ctrlKey || said?.metaKey)) {
		const command = edits.get(code);
		if (command !== undefined)
			editFocused(command);
	}
	else if (!at.matches(textFields))
		return;
	else if (text !== '')
		edit(at, 'insertText', 'insertText', text);
	else if (key === 'Enter' && !(at instanceof HTMLInputElement))
		edit(at, 'insertLineBreak', 'insertLineBreak');
	else if (key === 'Backspace')
		edit(at, 'deleteContentBackward', 'delete');
	else if (key === 'Delete')
		edit(at, 'deleteContentForward', 'forwardDelete');
	else if (at instanceof HTMLInputElement || at instanceof HTMLTextAreaElement)
		moveCaret(at, key, shiftKey);
}

/**
 * An edit of the text in focus, told as the browser tells one a key made, which it does not of one a command makes: before
 * it — a mask takes it there (textEditor.js) — and, as the text is left, that it changed.
 * @param {HTMLElement} at
 * @param {string} inputType
 * @param {string} command
 * @param {string} [data]
 */
function edit(at, inputType, command, data) {
	if (!at.dispatchEvent(new InputEvent('beforeinput', { inputType, data, bubbles: true, cancelable: true, composed: true })))
		return;
	document.execCommand(command, false, data);
	if (edited.has(at))
		return;
	edited.add(at);
	const said = () => { edited.delete(at); };
	at.addEventListener('change', said, { once: true });
	at.addEventListener('blur', () => {
		if (edited.has(at))
			at.dispatchEvent(new Event('change', { bubbles: true }));
	}, { once: true });
}

/** @type {WeakSet<HTMLElement>} the texts edited here whose change has not been told */
const edited = new WeakSet();

/** @param {HTMLInputElement | HTMLTextAreaElement} at @param {string} key @param {boolean} shift */
function moveCaret(at, key, shift) {
	const start = at.selectionStart ?? 0, end = at.selectionEnd ?? 0;
	const back = key === 'ArrowLeft' || key === 'Home';
	if (!back && key !== 'ArrowRight' && key !== 'End')
		return;
	const from = shift ? (at.selectionDirection === 'backward' ? start : end) : back ? start : end;
	const to = key === 'Home' ? 0 : key === 'End' ? at.value.length
		: start !== end && !shift ? from : Math.max(0, Math.min(at.value.length, from + (back ? -1 : 1)));
	const other = !shift ? to : at.selectionDirection === 'backward' ? end : start;
	at.setSelectionRange(Math.min(to, other), Math.max(to, other), to < other ? 'backward' : 'forward');
}

/** The next element the Tab key stops at, a text in it taken whole. @param {HTMLElement} at @param {number} step */
function focusNext(at, step) {
	const stops = [...tabStops(questions().at(-1) ?? document.body)];
	const next = stops[(stops.indexOf(at) + step + stops.length) % stops.length];
	next?.focus();
	if (next instanceof HTMLInputElement && next.matches(textFields))
		next.select();
}

/** @param {Element} root @returns {Generator<HTMLElement>} */
function* tabStops(root) {
	for (const one of [...(root.shadowRoot?.children ?? []), ...root.children]) {
		if (one instanceof HTMLElement && one.shadowRoot === null && one.tabIndex >= 0 && !one.matches(':disabled, [inert]') && one.checkVisibility())
			yield one;
		yield* tabStops(one);
	}
}
