// THE TEXT EDITOR — the driver both a field and a table's cell type into, as the thin client's (ibTextCtrl): the
// text, and inside its frame the buttons its control was saved with, in the desktop's order: Select (three dots), Clear
// (a cross), Open (a magnifying glass) — the engine's pictures of them, the desktop's own (Picture.SelectButton…), drawn
// as large as the line is tall. It looks the same wherever it stands. What the text means, and when it goes back, is its owner's.
//
// Under a mask (setMask) a key, a deletion, a paste is the mask's (inputMask.js replace) before the browser's: what the
// mask does not take does not go in, a position deleted is blanked, the literals stay — as the thin client's editor.

import { EventKind } from './control.js';
import { InputMask } from './inputMask.js';
import { sideButton } from './sideButton.js';
import { _ } from '../localization.js';
import { Picture } from '../protocol/pictures.js';

export class TextEditor {
	/**
	 * @param {{multiline?: boolean, password?: boolean, picture?: (id: string) => string}} [kind] decided as it is made;
	 *     `picture` — a picture's URL by its id, as its owner's context gives it (the buttons' pictures)
	 */
	constructor({ multiline = false, password = false, picture = () => '' } = {}) {
		/** a picture's URL by its id */
		this.picture = picture;
		this.field = /** @type {any} */ (document.createElement(multiline ? 'wa-textarea' : 'wa-input'));
		this.field.setAttribute('size', 's');
		if (!multiline && password)
			this.field.setAttribute('type', 'password');
		// …as large as the form makes it, and no corner to pull it by, as the desktop's
		if (multiline)
			this.field.setAttribute('resize', 'none');
		this.multiline = multiline;
		/** @type {(kind: number) => void} a button pressed: the event its owner sends */
		this.onButton = () => {};
		/** what the buttons stand in: the field's end, or over the right side of one of several lines, which has no such place */
		this.side = this.field;
		if (multiline) {
			this.side = document.createElement('div');
			this.side.slot = 'hint';
			this.side.className = 'side-buttons';
			this.field.append(this.side);
		}
		/** @type {{[kind: string]: HTMLButtonElement}} */
		this.buttons = {
			ButtonSelect: this.sideButton(Picture.SelectButton, _('Select'), EventKind.Select),
			ButtonClear: this.sideButton(Picture.ClearButton, _('Clear'), EventKind.Clear),
			ButtonOpen: this.sideButton(Picture.OpenButton, _('Open'), EventKind.Open),
		};

		/** what can be typed into it — an empty one: anything */
		this.mask = new InputMask();
		/** @type {{masked: string, caret: number}[]} the text before each masked edit — the browser's history knows none */
		this.toUndo = [];
		/** @type {{masked: string, caret: number}[]} …and before each undo, to be done again */
		this.toRedo = [];
		/** a masked edit not yet said by a change event: the browser says one only of what it typed itself */
		this.edited = false;
		/** @type {((typed: string) => void) | null} the text as it is typed, told after a pause — what it may be is answered (showChoices) */
		this.onAutoComplete = null;
		/** @type {(place: number) => void} one of what the text may be picked, by its place */
		this.onPick = () => {};
		/** the pause, in milliseconds — the server's when it says one */
		this.wait = 300;
		/** @type {ReturnType<typeof setTimeout> | undefined} */
		this.pause = undefined;
		/** the text told and not answered yet; none — typed on since, or answered */
		this.asked = '';
		/** @type {HTMLElement | null} the list under the text, shown for the text as it stands alone */
		this.list = null;
		this.field.addEventListener('input', () => {
			this.hideChoices();   // another text: what was offered was of the one before
			if (this.onAutoComplete !== null)
				this.pause = setTimeout(() => {
					this.asked = this.field.value ?? '';
					if (this.asked !== '')
						this.onAutoComplete?.(this.asked);
				}, this.wait);
		});
		// The list's keys first, on the way down: its owner takes Enter and Escape for the edit's.
		this.field.addEventListener('keydown', (/** @type {KeyboardEvent} */ event) => {
			if (this.listKey(event)) {
				event.preventDefault();
				event.stopImmediatePropagation();
			}
		}, true);
		this.field.addEventListener('blur', () => this.hideChoices());
		this.field.addEventListener('beforeinput', (/** @type {InputEvent} */ event) => this.maskInput(event));
		this.field.addEventListener('change', () => { this.edited = false; });
		// Enter commits at either owner (a field, a cell): what was typed is said by it, not again when the field is left.
		this.field.addEventListener('keydown', (/** @type {KeyboardEvent} */ key) => {
			if (key.key === 'Enter' && !this.multiline)
				this.edited = false;
		});
		this.field.addEventListener('blur', () => {
			if (this.edited) {
				this.edited = false;
				this.field.dispatchEvent(new Event('change', { bubbles: true }));
			}
		});
		// A double click under a mask selects the run the caret stands in — a day, a month, a number's whole part or its
		// fraction (inputMask.js getRun), as the thin client's editor; to the browser a date is one word. The browser
		// selects its word on the second press, and is stopped there.
		this.field.addEventListener('mousedown', (/** @type {MouseEvent} */ event) => {
			const native = this.field.input;
			if (event.detail !== 2 || this.multiline || !native)
				return;
			const run = this.mask.getRun(native.value, native.selectionStart ?? 0);
			if (run === null)
				return;   // no mask, or no run here: the browser's word
			event.preventDefault();
			native.setSelectionRange(run.first, run.last + 1);
		});
	}

	/**
	 * The mask its text is typed through, the server's resolved; an empty one is none. A multi-line editor has none, as
	 * the thin client's.
	 * @param {InputMask} mask
	 */
	setMask(mask) {
		this.mask = mask;
	}

	/**
	 * The buttons shown, as its control's node names them.
	 * @param {{[saved: string]: any}} node
	 */
	showButtons(node) {
		const buttons = Object.entries(this.buttons);
		for (const [saved, button] of buttons)
			button.hidden = node[saved] !== true;
		this.field.style.setProperty('--oes-side-buttons', String(buttons.filter(([, button]) => !button.hidden).length));
	}

	/**
	 * Select and Clear out of reach where the value may not be written, as the thin client's (EnableSelectButton,
	 * EnableClearButton); Open stays: it only looks (#914).
	 * @param {boolean} enable
	 */
	enableButtons(enable) {
		this.buttons.ButtonSelect.disabled = !enable;
		this.buttons.ButtonClear.disabled = !enable;
	}

	/** The focus taken, the text selected, once the component is there to take them. */
	async focus() {
		await customElements.whenDefined(this.field.localName);
		await this.field.updateComplete;
		this.field.focus();
		this.field.select?.();
	}

	/**
	 * ⭐ WHAT THE TEXT BEING TYPED MAY BE (#758) — said by the State read, listed under it as the thin client's
	 * (ibTextCompleter): the focus and the keys stay in the text, the arrows walk the list, Enter picks the one marked, Escape
	 * closes it. Of another text than was told, or answered already, it is let be.
	 * @param {any} state
	 */
	showChoices(state) {
		const complete = state.AutoComplete;
		if (this.asked === '' || complete?.Text !== this.asked)
			return;
		this.asked = '';
		this.wait = complete.Wait ?? this.wait;
		const items = complete.NodeChildren ?? [];
		if (items.length === 0)
			return;
		const list = document.createElement('div');
		list.className = 'popup-menu quick-choice';
		list.popover = 'manual';
		items.forEach((/** @type {any} */ item, /** @type {number} */ place) => {
			const button = document.createElement('button');
			button.type = 'button';
			button.tabIndex = -1;
			button.textContent = item.Caption ?? '';
			// The text keeps the focus: leaving it would commit it beside the one picked.
			button.addEventListener('mousedown', (event) => event.preventDefault());
			button.addEventListener('click', () => this.pick(place));
			list.append(button);
		});
		this.list = list;
		(this.field.closest('wa-dialog') ?? document.body).append(list);
		list.showPopover();
		const under = this.field.getBoundingClientRect();
		list.style.minWidth = `${under.width}px`;
		const size = list.getBoundingClientRect();
		list.style.left = `${Math.max(0, Math.min(under.left, innerWidth - size.width))}px`;
		list.style.top = `${under.bottom + size.height <= innerHeight ? under.bottom : Math.max(0, under.top - size.height)}px`;
	}

	hideChoices() {
		clearTimeout(this.pause);
		this.asked = '';
		this.list?.remove();
		this.list = null;
	}

	/** @param {number} place */
	pick(place) {
		this.hideChoices();
		this.onPick(place);
	}

	/**
	 * A key while the list is down; false — the text's.
	 * @param {KeyboardEvent} event
	 */
	listKey(event) {
		if (this.list === null || event.ctrlKey || event.altKey || event.metaKey || event.shiftKey)
			return false;
		const items = [...this.list.children];
		const at = items.findIndex((item) => item.classList.contains('selected'));
		switch (event.key) {
		case 'ArrowDown':
		case 'ArrowUp': {
			const next = Math.max(0, Math.min(items.length - 1, at + (event.key === 'ArrowDown' ? 1 : -1)));
			items.forEach((item, place) => item.classList.toggle('selected', place === next));
			items[next].scrollIntoView({ block: 'nearest' });
			return true;
		}
		case 'Escape':
			this.hideChoices();
			return true;
		case 'Enter':
			if (at < 0) {
				this.hideChoices();
				return false;   // none marked: Enter commits the text
			}
			this.pick(at);
			return true;
		default:
			return false;
		}
	}

	/**
	 * A text in the field, not typed — no input event — and the selection in it, at once: the component draws its value
	 * later, and finding the text there already it leaves the selection be.
	 * @param {string} text
	 * @param {number} [start]
	 * @param {number} [end]
	 */
	changeValue(text, start = text.length, end = start) {
		const native = this.field.input ?? this.field.textarea;
		if (native)
			native.value = text;
		this.field.value = text;
		native?.setSelectionRange(start, end);
	}

	/**
	 * A key, a deletion, a paste, an undo — under a mask, the mask's: the browser's own edit is stopped and the mask's
	 * made in its place, said as typing is (input). A composition (an input method) cannot be stopped, and is let be.
	 * @param {InputEvent} event
	 */
	maskInput(event) {
		const native = this.field.input;
		if (this.mask.isEmpty() || this.multiline || event.isComposing || !native)
			return;
		const masked = native.value;
		const start = native.selectionStart ?? masked.length;
		const end = native.selectionEnd ?? start;
		const kind = event.inputType;

		if (kind === 'historyUndo' || kind === 'historyRedo') {
			event.preventDefault();
			const [taken, kept] = kind === 'historyUndo' ? [this.toUndo, this.toRedo] : [this.toRedo, this.toUndo];
			const step = taken.pop();
			if (step !== undefined) {
				kept.push({ masked, caret: start });
				this.changeValue(step.masked, step.caret);
				this.typed();
			}
			return;
		}

		// The range replaced, as the thin client's editor takes it: the selection, else the character the key deletes.
		let from = start;
		let to = end;
		let text = '';
		if (kind.startsWith('insert'))
			text = event.data ?? event.dataTransfer?.getData('text/plain') ?? '';
		else if (kind.startsWith('delete')) {
			if (from === to) {
				if (kind.includes('Backward'))
					from = Math.max(from - 1, 0);
				else
					to = Math.min(to + 1, masked.length);
			}
		}
		else
			return;   // a format — not a field's of one line
		event.preventDefault();
		if (kind.startsWith('insert') && text === '')
			return;   // a line break: the field has one line

		const edit = this.mask.replace(masked, from, to, text, start);
		if (edit === null)
			return;   // nothing of it the mask takes: the key is refused
		this.toUndo.push({ masked, caret: start });
		this.toRedo = [];
		this.changeValue(edit.masked, edit.caret);
		this.typed();
	}

	/** A masked edit made: said as typing is, and owed a change when the field is left. */
	typed() {
		this.edited = true;
		this.field.dispatchEvent(new Event('input', { bubbles: true, composed: true }));
	}

	/**
	 * @param {string} picture its picture's id
	 * @param {string} title
	 * @param {number} kind
	 */
	sideButton(picture, title, kind) {
		const button = sideButton(this.picture(picture), title, () => this.onButton(kind));
		this.side.append(button);
		return button;
	}
}
