// PANES WITH A SASH BETWEEN EACH TWO, dragged to give the one what the other loses — the thin client's splitter: the start
// page's columns and cells, a settings window's structure over its pages and the fields beside a page's lines. Each pane
// has its share of what its parent has (styles/window.css, `.pane`).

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
	return panes.flatMap((pane, place) => place === 0 ? [pane] : [sash(panes[place - 1], pane, direction, atLeast), pane]);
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
 * The edge between two panes, dragged to give the one what the other loses. The shares become the panes' sizes as it is
 * taken: from then on they are what a resize of the window keeps in proportion, a person's drag with them.
 * @param {HTMLElement} before
 * @param {HTMLElement} after
 * @param {'horizontal' | 'vertical'} direction
 * @param {number} atLeast
 */
function sash(before, after, direction, atLeast) {
	const edge = document.createElement('div');
	edge.className = `sash ${direction}`;
	edge.setAttribute('role', 'separator');
	edge.setAttribute('aria-orientation', direction === 'horizontal' ? 'vertical' : 'horizontal');
	/** @param {Element} pane */
	const size = (pane) => direction === 'horizontal' ? pane.getBoundingClientRect().width : pane.getBoundingClientRect().height;
	/** @param {PointerEvent} event */
	const place = (event) => direction === 'horizontal' ? event.clientX : event.clientY;
	edge.addEventListener('pointerdown', (event) => {
		event.preventDefault();
		edge.setPointerCapture(event.pointerId);
		const from = place(event);
		const first = size(before);
		const both = first + size(after);
		// All measured before any is written: a share written moves the panes beside it.
		const panes = /** @type {HTMLElement[]} */ (Array.from(/** @type {HTMLElement} */ (edge.parentElement).children))
			.filter((pane) => pane.classList.contains('pane'));
		const sizes = panes.map(size);
		panes.forEach((pane, at) => share(pane, sizes[at]));
		/** @param {PointerEvent} moved */
		const drag = (moved) => {
			const given = Math.max(atLeast, Math.min(first + place(moved) - from, both - atLeast));
			share(before, given);
			share(after, both - given);
		};
		edge.addEventListener('pointermove', drag);
		edge.addEventListener('lostpointercapture', () => edge.removeEventListener('pointermove', drag), { once: true });
	});
	return edge;
}
