// A DIALOG MOVES BY ITS TITLE AND IS SIZED BY ITS BOTTOM RIGHT CORNER, as a window on a desktop is: every wa-dialog of
// the page, whoever made it — held from the document, so none has to ask. It stays inside the window and is never made
// smaller than it came up; what fills it grows with it by --oes-dialog-grown (styles/window.css). Opened again, it is
// centred again.

/** @type {WeakMap<HTMLElement, {x: number, y: number}>} how far a dialog's panel stands from where it opened */
const moved = new WeakMap();

/** @type {WeakMap<HTMLElement, {width: number, height: number}>} the size a dialog's panel came up with: the least it is made */
const smallest = new WeakMap();

/** How far from its bottom right corner a press still takes the corner, in pixels: the grip drawn there. */
const corner = 12;

/** A press on a dialog's title takes the dialog, a press on its corner its size. To be called once, as the page starts. */
export function moveDialogs() {
	document.addEventListener('pointerdown', (event) => {
		if (event.button !== 0)
			return;
		const path = /** @type {Element[]} */ (event.composedPath().filter((one) => one instanceof Element));
		const dialog = /** @type {HTMLElement | undefined} */ (path.find((one) => one.localName === 'wa-dialog'));
		const panel = /** @type {HTMLElement | null} */ (dialog?.shadowRoot?.querySelector('[part~="dialog"]') ?? null);
		if (dialog === undefined || panel === null)
			return;
		const box = panel.getBoundingClientRect();
		const fromRight = box.right - event.clientX;
		const fromBottom = box.bottom - event.clientY;
		if (fromRight >= 0 && fromRight <= corner && fromBottom >= 0 && fromBottom <= corner) {
			// Not a selection started under it.
			event.preventDefault();
			size(dialog, panel, event);
			return;
		}
		const header = path.find((one) => one.part.contains('header'));
		// The close button in the title is a button.
		if (header === undefined || path.some((one) => one.localName === 'wa-button'))
			return;
		drag(/** @type {HTMLElement} */ (header), panel, event);
	});
}

/**
 * The panel follows the pointer until it is let go, kept inside the window.
 * @param {HTMLElement} header
 * @param {HTMLElement} panel
 * @param {PointerEvent} press
 */
function drag(header, panel, press) {
	const from = moved.get(panel) ?? { x: 0, y: 0 };
	const box = panel.getBoundingClientRect();
	const room = {
		left: Math.min(0, -box.left), right: Math.max(0, innerWidth - box.right),
		up: Math.min(0, -box.top), down: Math.max(0, innerHeight - box.bottom),
	};
	const follow = (/** @type {PointerEvent} */ event) => {
		const x = from.x + Math.min(room.right, Math.max(room.left, event.clientX - press.clientX));
		const y = from.y + Math.min(room.down, Math.max(room.up, event.clientY - press.clientY));
		moved.set(panel, { x, y });
		panel.style.translate = `${x}px ${y}px`;
	};
	follows(header, press, follow);
}

/**
 * The panel's corner follows the pointer until it is let go: no smaller than it came up, no farther than the window's
 * edge. It stands centred, and grows on every side: its top left corner is put back where it was.
 * @param {HTMLElement} dialog
 * @param {HTMLElement} panel
 * @param {PointerEvent} press
 */
function size(dialog, panel, press) {
	const box = panel.getBoundingClientRect();
	const least = smallest.get(panel) ?? { width: box.width, height: box.height };
	smallest.set(panel, least);
	const follow = (/** @type {PointerEvent} */ event) => {
		const width = Math.max(least.width, Math.min(innerWidth - box.left, box.width + event.clientX - press.clientX));
		const height = Math.max(least.height, Math.min(innerHeight - box.top, box.height + event.clientY - press.clientY));
		panel.style.width = `${width}px`;
		panel.style.height = `${height}px`;
		// The size the panel took — its own max-width and max-height stand over the one asked.
		const now = panel.getBoundingClientRect();
		const at = moved.get(panel) ?? { x: 0, y: 0 };
		const x = at.x + box.left - now.left;
		const y = at.y + box.top - now.top;
		moved.set(panel, { x, y });
		panel.style.translate = `${x}px ${y}px`;
		// Whole pixels: what fills it never comes out taller than the room, and the body shows no scroll bar for it.
		dialog.style.setProperty('--oes-dialog-grown', `${Math.floor(now.height - least.height)}px`);
	};
	follows(panel, press, follow);
}

/**
 * The element takes the pointer it was pressed with and hands its moves on until it is let go.
 * @param {HTMLElement} element
 * @param {PointerEvent} press
 * @param {(event: PointerEvent) => void} follow
 */
function follows(element, press, follow) {
	const letGo = () => {
		element.removeEventListener('pointermove', follow);
		element.removeEventListener('pointerup', letGo);
		element.removeEventListener('pointercancel', letGo);
	};
	element.setPointerCapture(press.pointerId);
	element.addEventListener('pointermove', follow);
	element.addEventListener('pointerup', letGo);
	element.addEventListener('pointercancel', letGo);
}
