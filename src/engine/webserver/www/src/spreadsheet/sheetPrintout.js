// A SHEET ON PAPER — as the desktop's printout lays it (ibGridEditorPrintout), by the document's print parameters
// (ibPrintParameters; their node holds what differs from the default): its paper, turn and margins are the page's, its scale
// as asked, a fit only ever smaller. Down, the browser pages it: a row is not cut across two, a break of the sheet's own
// starts a page, the frozen rows come again at the head of each (form.css). Across, a browser has no pages, so the columns
// past a page's width stand here on pages of their own, the same rows again: a band after a band, as the desktop's. A break
// never falls inside a merged cell unless the cell is wider than the page.

import { drawSheet, sheetGrid } from './sheet.js';

/** @typedef {import('./sheet.js').SheetNode} SheetNode */

// The paper by its name, upright, in millimetres (g_pageSizes).
export const pageSizes = Object.freeze({
	A3: [297, 420], A4: [210, 297], A5: [148, 210], A6: [105, 148], B4: [250, 353], B5: [176, 250], Letter: [216, 279],
	Legal: [216, 356], Executive: [184, 267], Tabloid: [279, 432],
});

// ibPrintScale, and the percents a scale takes.
export const PrintScale = Object.freeze({ Actual: 0, FitPage: 1, FitWidth: 2, FitHeight: 3, Percent: 4 });
export const [scalePercentMin, scalePercentMax] = [10, 400];
export const landscape = 1;

/** @type {Record<'pageWidth' | 'pageHeight' | 'orientation' | 'marginLeft' | 'marginTop' | 'marginRight' | 'marginBottom' | 'scale' | 'scalePercent', number>} */
const byDefault = { pageWidth: 210, pageHeight: 297, orientation: 0, marginLeft: 10, marginTop: 10, marginRight: 10,
	marginBottom: 10, scale: PrintScale.Actual, scalePercent: 100 };

/** @typedef {typeof byDefault} PrintParameters */

const pixelsPerMillimetre = 96 / 25.4;

/** What the node says, the default where it says nothing. @param {any} node @returns {PrintParameters} */
export function printParametersOf(node) {
	const parameters = /** @type {any} */ ({ ...byDefault });
	for (const name of Object.keys(byDefault))
		parameters[name] = Number(node?.[name] ?? parameters[name]);
	return parameters;
}

export class SheetPrintout {
	/**
	 * @param {SheetNode} sheet
	 * @param {any} parameters the node of its print parameters
	 * @param {(bytes: Uint8Array) => string} picture a picture's bytes as the URL it is drawn from
	 * @param {HTMLTableElement} [shown] the sheet as it stands on the screen: what is folded there is folded on paper
	 */
	constructor(sheet, parameters, picture, shown) {
		this.sheet = sheet;
		this.parameters = printParametersOf(parameters);
		this.table = drawSheet(sheet, { gridLines: false, labels: false, onCell: () => {}, picture });
		this.grid = /** @type {import('./sheet.js').SheetGrid} */ (sheetGrid(this.table));
		const folds = shown !== undefined ? sheetGrid(shown)?.folds ?? [] : [];
		if (folds.some((fold, at) => fold.collapsed !== this.grid.folds[at]?.collapsed)) {
			this.grid.folds.forEach((fold, at) => { fold.collapsed = folds[at]?.collapsed ?? fold.collapsed; });
			this.grid.turn();
		}

		const { pageWidth, pageHeight, orientation, marginLeft, marginTop, marginRight, marginBottom } = this.parameters;
		const [width, height] = orientation === landscape ? [pageHeight, pageWidth] : [pageWidth, pageHeight];
		// …never below a pixel: margins wider than a till roll leave a page
		this.room = { width: Math.max(1, (width - marginLeft - marginRight) * pixelsPerMillimetre),
			height: Math.max(1, (height - marginTop - marginBottom) * pixelsPerMillimetre) };
		const page = document.createElement('style');
		page.textContent = `@page { size: ${width}mm ${height}mm; margin: ${marginTop}mm ${marginRight}mm ${marginBottom}mm ${marginLeft}mm; }`;
		this.element = document.createElement('div');
		this.element.append(page, this.table);
	}

	/** Its pages across, once it is measured: a band of columns each, at the scale asked. */
	layOut() {
		this.grid.measureText([this.table]);
		this.grid.measureRows(this.grid.lines.keys());
		this.grid.placeDrawings();
		const scale = this.scale();
		const bands = this.bands(this.room.width / scale);
		const tables = [this.table, ...bands.slice(1).map(() => /** @type {HTMLTableElement} */ (this.table.cloneNode(true)))];
		tables.forEach((table, at) => {
			const [from, to] = bands[at];
			const band = document.createElement('div');
			band.className = 'print-band';
			band.style.zoom = String(scale);
			band.style.width = `${this.grid.widthOf(from, to)}px`;
			table.style.marginLeft = `${-this.grid.widthOf(0, from)}px`;
			band.append(table);
			this.element.append(band);
		});
	}

	/** The scale the sheet is drawn at (ibPrintParameters::GetScale). */
	scale() {
		const { scale, scalePercent } = this.parameters;
		const across = Math.min(1, this.room.width / Math.max(1, this.grid.widthOf(0, this.grid.colCount)));
		const down = Math.min(1, this.room.height / Math.max(1, this.table.getBoundingClientRect().height));
		switch (scale) {
		case PrintScale.FitPage: return Math.max(scalePercentMin / 100, Math.min(across, down));
		case PrintScale.FitWidth: return Math.max(scalePercentMin / 100, across);
		case PrintScale.FitHeight: return Math.max(scalePercentMin / 100, down);
		case PrintScale.Percent: return Math.max(scalePercentMin, scalePercent) / 100;
		default: return 1;
		}
	}

	/**
	 * The columns of each page across: as many as the room takes, a break of the sheet's own among them - its largest is the
	 * sheet's end, and breaks nothing.
	 * @param {number} room
	 * @returns {[number, number][]} from the first up to the one after the last
	 */
	bands(room) {
		/** @type {number[]} */
		const asked = this.sheet.cols?.breaks ?? [];
		const breaks = new Set(asked.filter((at) => at !== Math.max(...asked)));
		const starts = [0];
		// …half a pixel over is the fit's own rounding
		for (let col = 1; col < this.grid.colCount; col++) {
			const start = starts[starts.length - 1];
			if (col > start && (breaks.has(col) || this.grid.widthOf(start, col + 1) > room + 0.5))
				starts.push(this.breakAt(col, start));
		}
		return starts.map((start, at) => [start, starts[at + 1] ?? this.grid.colCount]);
	}

	/** Where a page may start for one wanted at `col`: before the cell merged over it, when that is past the last start. @param {number} col @param {number} start */
	breakAt(col, start) {
		let at = col;
		for (const cell of this.grid.byPlace.values()) {
			if (cell.col < at && cell.col + (cell.colSpan ?? 1) > at)
				at = cell.col;
		}
		return at > start ? at : col;
	}
}
