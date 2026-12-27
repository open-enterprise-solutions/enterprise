// A POPUP OVER THE WINDOW — a list, a calculator, a calendar dropped under what was pressed, as the thin client's transient
// windows: a press outside it or Escape dismisses it. The server's questions are asked through it (questions.js), and so is
// what a window of the page asks by itself (a comparison in a filter's line).

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

/**
 * The popup, not shown yet, and what answers it; dismissed, it answers null.
 * @param {string} className
 * @param {(answer: any) => void} answer
 */
export function makePopup(className, answer) {
	const popup = /** @type {any} */ (document.createElement('div'));
	popup.className = className;
	popup.popover = 'auto';
	/** @param {any} chosen */
	const pick = (chosen) => {
		popup.answered = true;
		popup.hidePopover();
		answer(chosen);
	};
	popup.addEventListener('toggle', (event) => {
		if (/** @type {ToggleEvent} */ (event).newState !== 'closed')
			return;
		if (!popup.answered)
			answer(null);
		popup.remove();
	});
	// Its own Escape: the dialog under it hears the key first and, waiting for this very answer, only swallows it.
	popup.addEventListener('keydown', (/** @type {KeyboardEvent} */ event) => {
		if (event.key !== 'Escape')
			return;
		event.preventDefault();
		event.stopPropagation();
		popup.hidePopover();
	});
	// Over a dialog it stands IN the dialog, the last opened: all that is outside a modal one is inert - the list a
	// settings window asked for was drawn over it and took no click (2026-12-23).
	([...document.querySelectorAll('wa-dialog[open]')].at(-1) ?? document.body).append(popup);
	return { popup, pick };
}

/**
 * A popup shown under what was pressed, its right edge on it (the thin client's); above it when there is no room below.
 * @param {any} popup
 * @param {DOMRect} under
 */
export function dropUnder(popup, under) {
	popup.showPopover();
	const size = popup.getBoundingClientRect();
	popup.style.left = `${Math.max(0, Math.min(under.right - size.width, innerWidth - size.width))}px`;
	popup.style.top = `${under.bottom + size.height <= innerHeight ? under.bottom : Math.max(0, under.top - size.height)}px`;
}

/**
 * A popup shown where the pointer is, kept inside the window.
 * @param {any} popup
 * @param {{x: number, y: number}} pointer
 */
export function dropAt(popup, pointer) {
	popup.showPopover();
	const size = popup.getBoundingClientRect();
	popup.style.left = `${Math.max(0, Math.min(pointer.x, innerWidth - size.width))}px`;
	popup.style.top = `${Math.max(0, Math.min(pointer.y, innerHeight - size.height))}px`;
}

/**
 * A menu where the person pressed, in the browser's own menu's place: the Id of the item picked; dismissed — null.
 * @param {MouseEvent} event
 * @param {ProtocolNode[]} items
 * @param {(id: number | null) => void} answer
 * @param {(id: string) => string} [picture] a picture's address, by its id
 */
export function popupMenu(event, items, answer, picture) {
	event.preventDefault();
	const show = () => {
		const { popup, pick } = makePopup('popup-menu', answer);
		popup.append(...menuItems(items, pick, picture));
		dropAt(popup, { x: event.clientX, y: event.clientY });
	};
	// Linux and macOS ask for the menu as the button goes down, Windows as it comes up: it opens once the button is up,
	// the release being what closes a menu opened under it.
	if (event.buttons === 0)
		show();
	else
		document.addEventListener('pointerup', () => setTimeout(show), { once: true, capture: true });
}

/**
 * A list dropped under what was pressed and as wide as it (the thin client's quick choice): a click or Enter picks one of
 * it, the arrows go between them; dismissed — null.
 * @param {ProtocolNode[]} items each its Id and Caption, the one held now Selected
 * @param {DOMRect} under
 * @param {(id: number | null) => void} answer
 */
export function quickChoice(items, under, answer) {
	const { popup, pick } = makePopup('popup-menu quick-choice', answer);
	const buttons = menuItems(items, pick);
	popup.append(...buttons);
	popup.addEventListener('keydown', (/** @type {KeyboardEvent} */ event) => {
		const step = event.key === 'ArrowDown' ? 1 : event.key === 'ArrowUp' ? -1 : 0;
		if (step === 0)
			return;
		event.preventDefault();
		const at = buttons.indexOf(/** @type {HTMLElement} */ (document.activeElement));
		buttons[Math.max(0, Math.min(buttons.length - 1, at + step))]?.focus();
	});
	popup.style.minWidth = `${under.width}px`;
	dropUnder(popup, under);
	const selected = items.findIndex((item) => item.Selected === true);
	buttons[selected]?.classList.add('selected');
	(buttons[selected] ?? buttons[0])?.focus();
	return popup;
}

/**
 * A menu's items, each its picture, its caption and its key: one greyed cannot be picked, one checked is the one in force of
 * a choice, one with items of its own is a submenu, opened in place.
 * @param {ProtocolNode[]} items
 * @param {(id: number) => void} pick
 * @param {(id: string) => string} [picture] a picture's address, by its id
 * @returns {HTMLElement[]}
 */
export function menuItems(items, pick, picture) {
	const said = (/** @type {ProtocolNode} */ item) => {
		const url = item.Picture ? picture?.(item.Picture) : '';
		if (!url)
			return [item.Caption ?? ''];
		const image = document.createElement('img');
		image.src = url;
		image.alt = '';
		return [image, item.Caption ?? ''];
	};
	return items.map((item) => {
		if ((item.NodeChildren?.length ?? 0) > 0) {
			const submenu = document.createElement('details');
			const summary = document.createElement('summary');
			summary.append(...said(item));
			submenu.append(summary, ...menuItems(item.NodeChildren ?? [], pick, picture));
			return submenu;
		}
		const button = document.createElement('button');
		button.type = 'button';
		button.append(...said(item));
		button.disabled = item.Enabled === false;
		if (item.Checked === true)
			button.classList.add('checked');
		if (item.Shortcut) {
			const key = document.createElement('span');
			key.className = 'shortcut';
			key.textContent = item.Shortcut;
			button.append(key);
		}
		button.addEventListener('click', () => pick(item.Id));
		return button;
	});
}
