// rowDrawing.js — which rows of the table stand drawn, and when they are drawn anew.
//
// In place of the grid's own, which drew every row on view again after every change and found its place by the NUMBER the row at
// the window's top had, and made the rows a scroll came to one at a time, each measured by a layout of the page of its own. A
// page read under a scroll is three changes - rows come after the last, rows gone from the front, the window put back - and was
// a sixth of a second; a scroll of a wide list was as much again, the browser meanwhile scrolling over what was drawn and past
// it: a freeze and a hole (Max, 2026-12-28). Here the rows drawn stay as they are when others come and go around them, and those
// a scroll comes to are made together and measured once.

/** @typedef {{handle: number, index: number, offset: number}} Standing a row, its number, and how far under its top the window's is */

export class RowDrawing {
	/**
	 * @param {any} table the grid
	 * @param {(top: number) => void} scrollTo the window set over its rows, no scroll of the person's
	 */
	constructor(table, scrollTo) {
		this.manager = table.rowManager;
		this.renderer = table.rowManager.renderer;
		this.scrollTo = scrollTo;
		/** @type {Standing | null} where the window stood before the changes held (once) */
		this.stood = null;
		/** @type {{row: any, element: HTMLElement}[]} …and the rows that were drawn then */
		this.drawn = [];
		/** by how many rows their numbers have moved since they were striped: a row keeps its stripe */
		this.moved = 0;
		const stripe = this.renderer.styleRow.bind(this.renderer);
		this.renderer.styleRow = (/** @type {any} */ row, /** @type {number} */ index) => stripe(row, index + this.moved);
		this.renderer.rerenderRows = (/** @type {(() => void) | undefined} */ change) => this.draw(change);
		this.renderer.scrollRows = (/** @type {number} */ top) => this.cover(top);
	}

	/**
	 * The rows changed, and drawn once after it: the window on the row it stood on, wherever that is among them now.
	 * @param {() => Promise<any>} change
	 */
	async once(change) {
		const { vDomTop, vDomBottom } = this.renderer;
		this.stood = this.standing();
		this.drawn = this.stood === null ? [] : this.renderer.rows().slice(vDomTop, vDomBottom + 1)
			.map((/** @type {any} */ row) => ({ row, element: row.getElement() }));
		this.manager.blockRedraw();
		try {
			await change();
		}
		finally {
			// Rows given anew are drawn from the top, when the grid is not told otherwise.
			if (this.manager.redrawBlockRestoreConfig)
				this.manager.redrawBlockRestoreConfig.renderInPosition = true;
			this.manager.restoreRedraw();
			this.stood = null;
			this.drawn = [];
		}
	}

	/** The first row on view. @returns {Standing | null} none is drawn */
	standing() {
		const { elementVertical: holder, vDomTop, vDomBottom } = this.renderer;
		const rows = this.renderer.rows();
		for (let index = Math.max(0, vDomTop); index <= vDomBottom && index < rows.length; index++) {
			const element = rows[index].getElement();
			if (element.offsetTop + element.offsetHeight > holder.scrollTop)
				return { handle: rows[index].data.handle, index, offset: holder.scrollTop - element.offsetTop };
		}
		return null;
	}

	/** @param {(() => void) | undefined} change what the grid changes in its rows as it draws them */
	draw(change) {
		const { renderer, manager } = this;
		const stood = this.stood ?? this.standing();
		const left = manager.scrollLeft;
		change?.();
		if (this.keep())
			return;
		const rows = renderer.rows();
		for (const row of rows)
			row.deinitializeHeight();
		if (rows.length === 0) {
			renderer.clear();
			manager.tableEmpty();
		}
		else {
			const found = stood === null ? 0 : rows.findIndex((/** @type {any} */ row) => row.data.handle === stood.handle);
			const index = found >= 0 ? found : Math.min(stood?.index ?? 0, rows.length - 1);
			this.moved += (stood?.index ?? index) - index;
			renderer._virtualRenderFill(index, true, 0);
			// The row where it stood - or, itself gone, the one in its place at the window's top.
			this.scrollTo(rows[index].getElement().offsetTop + (found >= 0 ? stood?.offset ?? 0 : 0));
		}
		renderer.scrollColumns(left);
	}

	/**
	 * The rows drawn before the changes left where they are, when they still follow one another: others came and went around
	 * them, and only the room over and under them is another. Those of them that are gone are taken off.
	 * @returns {boolean} false: they are to be drawn anew
	 */
	keep() {
		const { renderer, stood } = this;
		const rows = renderer.rows();
		const here = new Map(rows.map((/** @type {any} */ row, /** @type {number} */ at) => [row, at]));
		const kept = this.drawn.filter((one) => here.has(one.row));
		const first = here.get(kept[0]?.row);
		if (stood === null || first === undefined || kept.some((one, n) => here.get(one.row) !== first + n))
			return false;
		const at = kept.findIndex((one) => one.row.data.handle === stood.handle);
		if (at < 0)
			return false;
		for (const one of this.drawn)
			if (!here.has(one.row))
				one.element.remove();
		this.moved += stood.index - (first + at);
		renderer.vDomTop = first;
		renderer.vDomBottom = first + kept.length - 1;
		this.pad(first * renderer.vDomRowHeight, (rows.length - 1 - renderer.vDomBottom) * renderer.vDomRowHeight);
		const top = kept[at].element.offsetTop + stood.offset;
		if (Math.abs(top - renderer.elementVertical.scrollTop) >= 1)
			this.scrollTo(top);
		this.cover(renderer.elementVertical.scrollTop);
		return true;
	}

	/**
	 * The window scrolled to `top`: a window more is drawn each way past it, filled up again once a quarter of it is used - a few
	 * rows at a time, for a frame has room for few - and no more than two are kept.
	 * @param {number} top
	 */
	cover(top) {
		const { renderer, manager } = this;
		const { elementVertical: holder, tableElement: body, vDomWindowBuffer: past } = renderer;
		renderer.scrollTop = top;
		const rows = renderer.rows();
		const view = holder.clientHeight;
		const over = top - renderer.vDomTopPad, under = body.offsetHeight - renderer.vDomBottomPad - top - view;
		if (over < -view || under < -view) {
			// Past all that is drawn - the bar dragged far: the rows that stand there.
			const left = manager.scrollLeft;
			renderer._virtualRenderFill(Math.floor(top / holder.scrollHeight * rows.length));
			renderer.scrollColumns(left);
			return;
		}
		if (over < 0.75 * past)
			this.add(true, past - over);
		if (under < 0.75 * past)
			this.add(false, past - under);
		if (over > 2 * past)
			renderer._removeTopRow(rows, over - past);
		if (under > 2 * past)
			renderer._removeBottomRow(rows, under - past);
	}

	/**
	 * Rows drawn beside those that are, made together and measured once.
	 * @param {boolean} above
	 * @param {number} room how much of them, in pixels
	 */
	add(above, room) {
		const { renderer } = this;
		const rows = renderer.rows();
		const count = Math.min(Math.ceil(room / renderer.vDomRowHeight), above ? renderer.vDomTop : rows.length - 1 - renderer.vDomBottom);
		if (count <= 0)
			return;
		const from = above ? renderer.vDomTop - count : renderer.vDomBottom + 1;
		const made = rows.slice(from, from + count);
		const drawn = document.createDocumentFragment();
		made.forEach((/** @type {any} */ row, /** @type {number} */ n) => {
			renderer.styleRow(row, from + n);
			row.initialize(false, true);
			if (!row.heightInitialized)
				row.clearCellHeight();
			drawn.append(row.getElement());
		});
		if (above)
			renderer.tableElement.prepend(drawn);
		else
			renderer.tableElement.append(drawn);
		const fresh = made.filter((/** @type {any} */ row) => { row.rendered(); return !row.heightInitialized; });
		fresh.forEach((/** @type {any} */ row) => row.calcHeight(true));
		fresh.forEach((/** @type {any} */ row) => row.setCellHeight());
		const height = made.reduce((/** @type {number} */ all, /** @type {any} */ row) => all + (row.getHeight() || renderer.vDomRowHeight), 0);
		if (above) {
			renderer.vDomTop = from;
			const stood = renderer.vDomTopPad;
			this.pad(from === 0 ? 0 : Math.max(0, stood - height), renderer.vDomBottomPad);
			// Rows taller or lower than they were reckoned: what is on view stays there.
			if (renderer.vDomTopPad + height !== stood)
				this.scrollTo(renderer.scrollTop + renderer.vDomTopPad + height - stood);
		}
		else {
			renderer.vDomBottom += count;
			this.pad(renderer.vDomTopPad, renderer.vDomBottom === rows.length - 1 ? 0 : Math.max(0, renderer.vDomBottomPad - height));
		}
	}

	/** The room over and under the rows drawn, of those that are not. @param {number} above @param {number} below */
	pad(above, below) {
		const { renderer } = this;
		renderer.vDomTopPad = above;
		renderer.vDomBottomPad = below;
		renderer.tableElement.style.paddingTop = `${above}px`;
		renderer.tableElement.style.paddingBottom = `${below}px`;
	}
}
