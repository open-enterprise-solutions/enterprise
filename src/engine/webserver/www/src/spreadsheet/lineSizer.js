// A ROW'S OR A COLUMN'S EDGE DRAGGED ON ITS LABEL, as the desktop's grid: the pointer near it says so, the line follows it,
// and it is the line's size once let go. An edge is the line's before it, on both its sides; one with the button down past
// the line's start hides it.

import { sheetGrid } from './sheet.js';

/** @typedef {import('./sheetDraft.js').Axis} Axis */

// How near an edge is taken, in pixels.
const near = 4;

export class LineSizer {
	/**
	 * @param {HTMLElement} host the sheet's frame
	 * @param {(axis: Axis, at: number, size: number) => void} done
	 */
	constructor(host, done) {
		this.host = host;
		this.done = done;
		host.addEventListener('mousemove', (event) => {
			if (event.buttons === 0) {
				const edge = this.edgeUnder(event);
				host.style.cursor = edge === null ? '' : edge.axis === 'cols' ? 'col-resize' : 'row-resize';
			}
		});
		// Heard on the way down: a press on an edge takes no row and no column (selection.js).
		host.addEventListener('mousedown', (event) => {
			const edge = event.button === 0 ? this.edgeUnder(event) : null;
			if (edge === null)
				return;
			event.preventDefault();
			event.stopPropagation();
			this.drag(edge, event);
		}, true);
	}

	/**
	 * The edge near the pointer, and whose it is; null — none.
	 * @param {MouseEvent} event
	 * @returns {{axis: Axis, at: number} | null}
	 */
	edgeUnder(event) {
		const label = /** @type {HTMLElement} */ (event.target).closest?.('th.label');
		if (!(label instanceof HTMLElement))
			return null;
		const box = label.getBoundingClientRect();
		const { row, col } = label.dataset;
		const [at, from, to, pointer] = col !== undefined ? [Number(col), box.left, box.right, event.clientX]
			: [Number(row), box.top, box.bottom, event.clientY];
		if ((row === undefined) === (col === undefined))
			return null;
		const line = to - pointer <= near ? at : pointer - from <= near ? at - 1 : -1;
		return line < 0 ? null : { axis: col !== undefined ? 'cols' : 'rows', at: line };
	}

	/** @param {{axis: Axis, at: number}} edge @param {MouseEvent} pressed */
	drag({ axis, at }, pressed) {
		const grid = sheetGrid(/** @type {HTMLTableElement} */ (this.host.querySelector('table')));
		if (grid === undefined)
			return;
		const across = axis === 'cols';
		const zoom = Number(this.host.style.zoom) || 1;
		const held = across ? grid.widthOf(at, at + 1) : grid.heightOf(at);
		const from = across ? pressed.clientX : pressed.clientY;
		let size = held;
		const move = (/** @type {MouseEvent} */ event) => {
			size = Math.max(0, Math.round(held + ((across ? event.clientX : event.clientY) - from) / zoom));
			const line = across ? grid.columns[at] : grid.lines.get(at);
			if (line !== undefined)
				line.style[across ? 'width' : 'height'] = `${size}px`;
		};
		addEventListener('mousemove', move);
		addEventListener('mouseup', () => {
			removeEventListener('mousemove', move);
			if (size !== held)
				this.done(axis, at, size);
		}, { once: true });
	}
}
