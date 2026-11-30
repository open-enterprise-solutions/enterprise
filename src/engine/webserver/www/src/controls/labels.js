// THE LABEL COLUMNS — ONE GRID OVER THE WHOLE FORM, through every group, frame and page: the thin client's pass
// (frmclient/visualView/labelGrid.cpp, ibLabelGrid, AlignLabels), over the controls drawn. A row lays what it holds
// out in the grid's columns one after another; a column — a vertical box, a group's frame, a notebook's page — puts what
// it holds in the column it stands in and takes as many as its longest row; a grid puts its cells in its columns. So the
// left column of a document's header stands under the form's fields, the fields second in its rows under the form's
// second, and its right column after both.
// A column is aligned laid out, left to right: the labels of a column end at one x — where the furthest of them ends,
// whatever frames they stand in — so the fields after them start at one x; and the fields of it with something after
// them in their row take its widest frame (the floor a width given to the field raises, --oes-min-width), so the next
// column starts at one x too. Read again before each: where a column stands is where the one before it ends.
// Before (2026-11-30, morning): a page and a group's frame started a column of their own, and a thing after the first in
// a row did — a group's fields stood off the form's by the frame's inset, the fields second in their rows at any x.
//
// A control says whether it takes part and how wide its label's text is (Control.calculateLabelSize), and takes the
// width its label is drawn at (applyLabelSize). Where it stands is read off the page, so the pass runs again whenever
// that can move: the form drawn, its content resized — a tab shown, its components come — and a page of a notebook shown
// (form.js, pages.js). A control not drawn (a page behind its tab) stands where what holds it does, until it is shown.
//
// Not by CSS grid: it was tried in the old web client and given up — a grid loses what the sizers' items say (their
// proportion, stretch, border), all of which are flex (docs/private/web/label-alignment.md).

import { Control } from './control.js';
import { effectiveColsCount } from './layout.js';

/** @typedef {{control: Control, followed: boolean}} LabelCell a label in a column of the grid, and whether a field
 * after it in its row starts where its frame ends */
/** @typedef {LabelCell[]} LabelColumn */

/**
 * The columns of a form, from its own box, aligned.
 * @param {Control} form
 */
export function alignLabels(form) {
	/** @type {LabelColumn[]} */
	const columns = [];
	placeLabels(form, 0, columns);

	// Each as it asks first, its own label and frame: so the first column stands where it stands.
	for (const column of columns) {
		for (const cell of column ?? []) {
			cell.control.applyLabelSize(0);
			cell.control.lookTarget.style.removeProperty('--oes-min-width');
		}
	}

	for (const column of columns) {
		if (column === undefined || column.length === 0)
			continue;
		const lefts = column.map((cell) => leftOf(cell.control));
		let end = 0;
		let frame = 0;
		column.forEach((cell, idx) => {
			end = Math.max(end, lefts[idx] + (cell.control.calculateLabelSize() ?? 0));
			if (cell.followed)
				frame = Math.max(frame, cell.control.lookTarget.getBoundingClientRect().width);
		});
		column.forEach((cell, idx) => {
			cell.control.applyLabelSize(end - lefts[idx]);
			if (!cell.followed)
				return;
			// …no wider than its author's most: a least above the most is the one drawn
			const most = parseFloat(getComputedStyle(cell.control.lookTarget).maxWidth);
			const floor = Number.isNaN(most) ? frame : Math.min(frame, most);
			cell.control.lookTarget.style.setProperty('--oes-min-width', `max(6rem, ${floor}px)`);
		});
	}
}

/**
 * Puts the labels of a control's tree in the grid's columns, from the one it stands in.
 * @param {Control} control
 * @param {number} column the column it stands in
 * @param {LabelColumn[]} columns every column of the form
 * @returns {number} how many columns it takes
 */
function placeLabels(control, column, columns) {
	// Hidden — a field, a group — it takes no place.
	if (control.hidden)
		return 0;

	let taken = 0;
	if (control.calculateLabelSize() !== null) {
		(columns[column] ??= []).push({ control, followed: false });
		taken = 1;
	}

	const children = controlsIn(control);
	if (control.getAttribute('view') === 'grid') {
		// …its cells in its columns, as the page draws them: a hidden one takes no cell
		const cols = effectiveColsCount(control.node, children.length);
		children.filter((child) => !child.hidden).forEach((child, idx) => {
			const cell = column + idx % cols;
			// …a cell with no label takes no column, as a row's item with none takes none
			const width = placeLabels(child, cell, columns);
			if (width !== 0)
				taken = Math.max(taken, cell - column + width);
		});
		return taken;
	}

	if (!isRow(control)) {
		for (const child of children)
			taken = Math.max(taken, placeLabels(child, column, columns));
		return taken;
	}

	// A row: a field is followed by the next that takes a column — unless the row stretches it, giving it its width.
	let next = column;
	/** @type {LabelCell | null} the field before */
	let before = null;
	for (const child of children) {
		const at = columns[next]?.length ?? 0;
		const width = placeLabels(child, next, columns);
		if (width === 0)
			continue;
		if (before !== null)
			before.followed = true;
		before = child.calculateLabelSize() !== null && (child.node.Proportion ?? 0) === 0 ? columns[next][at] : null;
		next += width;
	}
	return Math.max(taken, next - column);
}

/**
 * Where its left edge stands on the page; one not drawn (a page behind its tab) stands where what holds it does.
 * @param {Element} element
 */
function leftOf(element) {
	for (let at = /** @type {Element | null} */ (element); at !== null; at = at.parentElement) {
		if (at.getClientRects().length > 0)
			return at.getBoundingClientRect().left;
	}
	return 0;
}

/**
 * The controls directly under it — the nearest ones down its tree, whatever holds them (a notebook's tab panel).
 * @param {Element} element
 * @returns {Control[]}
 */
function controlsIn(element) {
	const found = [];
	for (const child of element.children) {
		if (child instanceof Control)
			found.push(child);
		else
			found.push(...controlsIn(child));
	}
	return found;
}

/** A box laid out as a row; the form, a sizer, a group and a page say how they lay out (orient). @param {Element} element */
function isRow(element) {
	return element.getAttribute('orient') === 'horizontal';
}
