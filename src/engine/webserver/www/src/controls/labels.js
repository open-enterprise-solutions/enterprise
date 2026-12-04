// THE LABEL COLUMNS — the fields' labels of the form lined up, through every group, frame and page: the thin client's
// pass (frmclient/visualView/labelGrid.cpp, ibLabelGrid, AlignLabels), over the controls drawn. A column of the grid is
// the labels that end at one x — where the furthest of them ends, whatever frames they stand in — so the fields after
// them start at one x.
// ⭐ ONE UNDER ANOTHER, NOT SIDE BY SIDE (Max, 2026-12-03: "as in the other platform"): a column — a vertical box, a
// notebook's page — puts what it holds in the column it stands in, through the layouts in it; a row puts its first in
// it, and each that follows lines up its own: its label right after what stands before it, its field its own width; a
// grid's cells of one column of it line up together. A layout says otherwise by its ThroughAlign: Use, it joins the
// column it stands in; DontUse, it lines up its own; Auto, it joins — unless it is a column standing in a row: columns
// side by side line up each their own.
// Before: a row laid what it held out in the grid's columns one after another, and the fields followed in their row took
// the widest frame of their column — a field second in a row stood where the one above it ended, stretched to its width.
//
// A control says whether it takes part and how wide its label's text is (Control.calculateLabelSize), and takes the
// width its label is drawn at (applyLabelSize). Where it stands is read off the page, so the pass runs again whenever
// that can move: the form drawn, its content resized — a tab shown, its components come — and a page of a notebook shown
// (form.js, pages.js). A control not drawn (a page behind its tab) stands where what holds it does, until it is shown.
//
// Not by CSS grid: it was tried in the old web client and given up — a grid loses what the layouts say of their
// controls' places, all of which are flex (placeChildren, control.js; docs/private/web/label-alignment.md).

import { controlsIn } from './control.js';
import { effectiveColsCount } from './layout.js';

/** @typedef {import('./control.js').Control} Control */
/** @typedef {Control[]} LabelColumn */

// What a layout says of its labels (ibProtocol::ibForm::ibProperty::ibThroughAlign).
const ThroughAlign = Object.freeze({ Auto: 0, Use: 1, DontUse: 2 });

/**
 * The columns of a form, from its own box, aligned.
 * @param {Control} form
 */
export function alignLabels(form) {
	/** @type {LabelColumn[]} */
	const columns = [[]];
	addHolder(form, isRow(form), 0, columns);

	// Each as it asks first, its own label: so the first column stands where it stands, and a label alone in its column
	// keeps its own.
	for (const column of columns) {
		for (const control of column)
			control.applyLabelSize(0);
	}

	// …then each column of more than one, in the order they were made: a column opened in a row stands after the one its
	// row stands in, so where it starts is where that one ends — read after it.
	for (const column of columns) {
		if (column.length < 2)
			continue;
		const lefts = column.map((control) => leftOf(control));
		let end = 0;
		column.forEach((control, idx) => {
			end = Math.max(end, lefts[idx] + (control.calculateLabelSize() ?? 0));
		});
		column.forEach((control, idx) => control.applyLabelSize(end - lefts[idx]));
	}
}

/**
 * What a holder holds, from the column it stands in: one under another in that column, in a row the first shown there
 * and the rest each in one of its own (ibLabelGrid::Add).
 * @param {Control} holder
 * @param {boolean} row
 * @param {number} column
 * @param {LabelColumn[]} columns every column of the form
 */
function addHolder(holder, row, column, columns) {
	let first = true;
	for (const child of controlsIn(holder)) {
		// Hidden — a field, a group — it takes no place.
		if (child.hidden)
			continue;
		addControl(child, !row || first ? column : addColumn(columns), row, columns);
		first = false;
	}
}

/**
 * A control's labels, in the column it stands in, in a holder laid out as a row or not (ibValueFrame::CollectLabelGrid).
 * @param {Control} control
 * @param {number} column
 * @param {boolean} row
 * @param {LabelColumn[]} columns
 */
function addControl(control, column, row, columns) {
	if (control.calculateLabelSize() !== null)
		columns[column].push(control);

	if (control.localName !== 'oes-layout') {
		addHolder(control, isRow(control), column, columns);
		return;
	}

	// A layout — in the column it stands in, or in one of its own, as its ThroughAlign says (ibValueLayout::
	// CollectLabelGrid).
	const grid = control.getAttribute('grouping') === 'grid';
	const through = control.node.ThroughAlign ?? ThroughAlign.Auto;
	const apart = through === ThroughAlign.DontUse || (through === ThroughAlign.Auto && row && !grid && !isRow(control));
	const own = apart ? addColumn(columns) : column;
	if (!grid) {
		addHolder(control, isRow(control), own, columns);
		return;
	}

	// …a grid's cells as the page draws them, a hidden one taking no cell: those of its first column in the column it
	// stands in, those of each other column one under another in one of that column's own — side by side in their row
	const children = controlsIn(control).filter((child) => !child.hidden);
	const cols = effectiveColsCount(control.node, children.length);
	const cells = [own];
	children.forEach((child, idx) => {
		while (cells.length <= idx % cols)
			cells.push(addColumn(columns));
		addControl(child, cells[idx % cols], true, columns);
	});
}

/**
 * A column of its own, apart from the others: its number (ibLabelGrid::AddColumn).
 * @param {LabelColumn[]} columns
 */
function addColumn(columns) {
	columns.push([]);
	return columns.length - 1;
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

/** A holder laid out as a row; the form, a layout and a page say how they lay out (orient). @param {Element} element */
function isRow(element) {
	return element.getAttribute('orient') === 'horizontal';
}
