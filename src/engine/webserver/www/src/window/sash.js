// PANES WITH A SASH BETWEEN EACH TWO, dragged to give the one what the other loses — the thin client's splitter: the start
// page's columns and cells, a settings window's structure over its pages and the fields beside a page's lines. Each pane
// has its share of what its parent has (styles/window.css, `.pane`); the one at the window's bottom has its own height,
// and what is over it takes the rest. Between two controls of a form the sash is their layout's (placeSashes,
// src/controls/control.js).

/**
 * The panes with a sash between each two.
 * @param {HTMLElement[]} panes
 * @param {'horizontal' | 'vertical'} direction the way the panes follow each other
 * @param {number} atLeast the least a sash leaves a pane
 * @returns {HTMLElement[]}
 */
export function split(panes, direction, atLeast) {
	for (const pane of panes)
		pane.classList.add('pane');
	return panes.flatMap((pane, place) => place === 0 ? [pane] : [sashBetween(panes[place - 1], pane, direction, atLeast), pane]);
}

/**
 * A pane's share of what its parent has to give.
 * @param {HTMLElement} pane
 * @param {number} value
 */
export function share(pane, value) {
	pane.style.setProperty('--share', String(value));
}

/**
 * A pane at the window's bottom with the sash over it, dragged up to make it taller: from a line or two to most of the
 * window.
 * @param {HTMLElement} pane
 * @returns {HTMLElement} the sash
 */
export function sashOver(pane) {
	return sash('vertical', () => {
		const height = pane.getBoundingClientRect().height;
		return (moved) => {
			pane.style.height = `${Math.max(48, Math.min(height - moved, innerHeight * 0.7))}px`;
		};
	});
}

/**
 * The sash between two panes: what the one gains the other loses. The shares become the panes' sizes as it is taken: from
 * then on they are what a resize of the window keeps in proportion, a person's drag with them.
 * @param {HTMLElement} before
 * @param {HTMLElement} after
 * @param {'horizontal' | 'vertical'} direction
 * @param {number} atLeast
 */
function sashBetween(before, after, direction, atLeast) {
	/** @param {Element} pane */
	const size = (pane) => direction === 'horizontal' ? pane.getBoundingClientRect().width : pane.getBoundingClientRect().height;
	return sash(direction, () => {
		const first = size(before);
		const both = first + size(after);
		// All measured before any is written: a share written moves the panes beside it.
		const panes = /** @type {HTMLElement[]} */ (Array.from(/** @type {HTMLElement} */ (before.parentElement).children))
			.filter((pane) => pane.classList.contains('pane'));
		const sizes = panes.map(size);
		panes.forEach((pane, at) => share(pane, sizes[at]));
		return (moved) => {
			const given = Math.max(atLeast, Math.min(first + moved, both - atLeast));
			share(before, given);
			share(after, both - given);
		};
	});
}

/**
 * The sash itself. Taken, it answers what is told how far it is dragged, in pixels right or down; let go of where it was
 * dragged to, it says so.
 * @param {'horizontal' | 'vertical'} direction the way the panes follow each other
 * @param {() => (moved: number) => void} taken
 * @param {() => void} [left]
 */
export function sash(direction, taken, left) {
	const edge = document.createElement('div');
	edge.className = `sash ${direction}`;
	edge.setAttribute('role', 'separator');
	edge.setAttribute('aria-orientation', direction === 'horizontal' ? 'vertical' : 'horizontal');
	/** @param {PointerEvent} event */
	const place = (event) => direction === 'horizontal' ? event.clientX : event.clientY;
	edge.addEventListener('pointerdown', (event) => {
		event.preventDefault();
		edge.setPointerCapture(event.pointerId);
		const from = place(event);
		const give = taken();
		let dragged = false;
		/** @param {PointerEvent} moved */
		const drag = (moved) => {
			dragged = true;
			give(place(moved) - from);
		};
		edge.addEventListener('pointermove', drag);
		edge.addEventListener('lostpointercapture', () => {
			edge.removeEventListener('pointermove', drag);
			if (dragged)
				left?.();
		}, { once: true });
	});
	return edge;
}
