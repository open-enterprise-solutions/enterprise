// A DRAWING OVER THE CELLS TAKEN BY THE MOUSE, as the desktop's grid (ibGridEditor::ProcessOverCellsMouseEvent): a press takes
// it, a drag moves it, by an edge of it sizes it, Delete takes it away; a press beside it lets it go. Where it stands is
// kept by its corners - the cell each is in and how far into it (sheet.js).

import { sheetGrid } from './sheet.js';

// How near an edge is taken, and the least a drawing is left with, in pixels.
const near = 5;
const least = 4;

export class DrawingMover {
	/** @param {import('./spreadsheet.js').Spreadsheet} box */
	constructor(box) {
		this.box = box;
		/** the drawing taken, by its place among the sheet's; -1 — none */
		this.taken = -1;
		// Heard on the way down: the cell under a drawing is not taken by a press on it (selection.js).
		box.host.addEventListener('mousedown', (event) => {
			const element = this.under(event);
			this.take(element === null ? -1 : Number(element.dataset.drawing));
			if (element === null || event.button !== 0)
				return;
			event.preventDefault();
			event.stopPropagation();
			box.host.focus({ preventScroll: true });
			this.drag(element, event);
		}, true);
		box.host.addEventListener('mousemove', (event) => {
			const element = event.buttons === 0 ? this.under(event) : null;
			if (element !== null) {
				const { left, top, right, bottom } = this.edges(element, event);
				element.style.cursor = (left && top) || (right && bottom) ? 'nwse-resize' : (left && bottom) || (right && top) ? 'nesw-resize'
					: left || right ? 'ew-resize' : top || bottom ? 'ns-resize' : 'move';
			}
		});
	}

	/** The drawing under the pointer, on a sheet that takes edits. @param {MouseEvent} event @returns {HTMLElement | null} */
	under(event) {
		return this.box.readOnly ? null : /** @type {HTMLElement} */ (event.target).closest?.('.drawing') ?? null;
	}

	/** @param {number} at */
	take(at) {
		this.taken = at;
		this.mark();
	}

	/** The drawing taken marked - again once the sheet is drawn anew. */
	mark() {
		for (const element of /** @type {NodeListOf<HTMLElement>} */ (this.box.host.querySelectorAll('.drawing')))
			element.classList.toggle('taken', Number(element.dataset.drawing) === this.taken);
	}

	/** @param {HTMLElement} element @param {MouseEvent} event */
	edges(element, event) {
		const box = element.getBoundingClientRect();
		return { left: event.clientX - box.left <= near, right: box.right - event.clientX <= near,
			top: event.clientY - box.top <= near, bottom: box.bottom - event.clientY <= near };
	}

	/** @param {HTMLElement} element @param {MouseEvent} pressed */
	drag(element, pressed) {
		const grid = sheetGrid(/** @type {HTMLTableElement} */ (this.box.table));
		const at = this.taken;
		const drawing = this.box.sheet.drawings?.[at];
		if (grid === undefined || drawing === undefined)
			return;
		const held = this.edges(element, pressed);
		const whole = !held.left && !held.right && !held.top && !held.bottom;
		const from = grid.pointOf(drawing.from), to = grid.pointOf(drawing.to);
		let place = { left: from.x, top: from.y, right: to.x, bottom: to.y };
		const move = (/** @type {MouseEvent} */ event) => {
			const x = (event.clientX - pressed.clientX) / this.box.zoom, y = (event.clientY - pressed.clientY) / this.box.zoom;
			const left = whole || held.left ? Math.max(0, from.x + x) : from.x, top = whole || held.top ? Math.max(0, from.y + y) : from.y;
			place = whole ? { left, top, right: left + to.x - from.x, bottom: top + to.y - from.y }
				: { left: Math.min(left, to.x - least), top: held.top ? Math.min(top, to.y - least) : top,
					right: held.right ? Math.max(to.x + x, from.x + least) : to.x, bottom: held.bottom ? Math.max(to.y + y, from.y + least) : to.y };
			element.style.translate = `${place.left - from.x}px ${place.top - from.y}px`;
			element.style.width = `${place.right - place.left}px`;
			element.style.height = `${place.bottom - place.top}px`;
		};
		addEventListener('mousemove', move);
		addEventListener('mouseup', () => {
			removeEventListener('mousemove', move);
			if (place.left !== from.x || place.top !== from.y || place.right !== to.x || place.bottom !== to.y)
				this.box.change((draft) => draft.placeDrawing(at, grid.anchorAt(place.left, place.top), grid.anchorAt(place.right, place.bottom)));
		}, { once: true });
	}

	/** The drawing taken taken away; false - none is. */
	delete() {
		if (this.taken < 0)
			return false;
		const at = this.taken;
		this.taken = -1;
		this.box.change((draft) => draft.deleteDrawing(at));
		return true;
	}
}
