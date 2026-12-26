// THE LAYOUT — how a form lays its controls out, one control (docs/private/form-layout.md), as the desktop's sizers do:
// its Grouping says how — a column, a row, a row that wraps, a grid — and its Accent how it stands out from what is round
// it — its title alone, its title over a line, a frame with its title in it, its title on a ground of its own; a title it
// does not have is not drawn, nor its room kept. Each control in one takes its place by the form's axes — whether it
// takes the width and the height there is, the gap round it, half of its layout's: placed by the layout as it draws them
// (placeChildren). A grid's cells are all one size, as the desktop's are. A row folds into a column on a narrow screen
// (styles/form.css): a form drawn for a desktop still reads on a phone. A new Grouping or Accent is a new layout: update
// answers false, and the form draws it anew.

import { Control, LayoutAccent, LayoutGrouping, defineControl, isLayoutPlain, layoutGap } from './control.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

// Each as the page's styles name it; a grouping this page does not know is a column, an accent a frame — as the thin
// client draws them.
const groupingNames = ['vertical', 'horizontal', 'horizontal-wrap', 'grid'];
const accentNames = ['none', 'weak', 'strong', 'fill'];

// The legends drawn so far — each one's id, which its layout is named by to a reader of the screen.
let legends = 0;

class Layout extends Control {
	/** @param {ProtocolNode} node */
	build(node) {
		this.grouping = node.Grouping ?? LayoutGrouping.Vertical;
		this.accent = node.Accent ?? LayoutAccent.None;
		const grouping = groupingNames[this.grouping] ?? 'vertical';
		this.setAttribute('grouping', grouping);
		// …and which way it runs, as the form and a page say theirs (styles/form.css, labels.js); a grid's cells, neither.
		if (grouping !== 'grid')
			this.setAttribute('orient', grouping === 'vertical' ? 'vertical' : 'horizontal');
		this.setAttribute('accent', accentNames[this.accent] ?? 'strong');
		// Its title, whatever its accent — none drawn while it has none (styles/form.css).
		this.legend = document.createElement('div');
		this.legend.className = 'legend';
		this.legend.id = `oes-legend-${++legends}`;
		this.append(this.legend);
		this.update(node, {});
	}

	/**
	 * @param {ProtocolNode} node
	 * @param {ProtocolNode} previous
	 */
	update(node, previous) {
		// The grouping and the accent are what it is built with.
		if ((node.Grouping ?? LayoutGrouping.Vertical) !== this.grouping || (node.Accent ?? LayoutAccent.None) !== this.accent)
			return false;

		if (this.grouping === LayoutGrouping.Grid) {
			// Every column the same, a share of the width rather than its widest content - and never narrower than what
			// it holds (a 1fr track takes no less than its items' least width, styles/form.css): a form too narrow for
			// them all gives the wide one its width rather than drawing it over its neighbour, and scrolls. The rows
			// likewise. No Cols, and Rows given: as many columns as the items need in that many rows; Rows given, that
			// many rows, an empty one keeping its place - as the desktop's grid counts them.
			const rows = node.Rows ?? 0;
			this.style.gridTemplateColumns = `repeat(${effectiveColsCount(node, (node.NodeChildren ?? []).length)}, 1fr)`;
			this.style.gridTemplateRows = rows > 0 ? `repeat(${rows}, 1fr)` : '';
		}

		// The gaps between what it holds — a plain one's whole; a grid's and a wrapping row's else the rest of each of its two
		// over the least of them, which each keeps round it (placeChildren); any other's each of what it holds keeps.
		const plain = isLayoutPlain(node);
		const between = plain || this.grouping === LayoutGrouping.Grid || this.grouping === LayoutGrouping.HorizontalWrap;
		const x = layoutGap(node, 'HorizontalSpacing');
		const y = layoutGap(node, 'VerticalSpacing');
		const border = plain ? 0 : Math.min(x, y);
		this.style.columnGap = between ? `${2 * (x - border)}px` : '';
		this.style.rowGap = between ? `${2 * (y - border)}px` : '';

		// …named by it to a reader of the screen, a group, while it has one.
		const title = this.state(node).Title ?? '';
		this.legend.textContent = title;
		this.toggleAttribute('titled', title !== '');
		if (title !== '') {
			this.setAttribute('role', 'group');
			this.setAttribute('aria-labelledby', this.legend.id);
		}
		else {
			this.removeAttribute('role');
			this.removeAttribute('aria-labelledby');
		}
		return true;
	}

	// A Fill's ground is the content's, as a table's (the thin client's ibValueLayout::GetPlatformBackground).
	get platformBackground() {
		return this.accent === LayoutAccent.Fill ? fillBackground : super.platformBackground;
	}
}

// …in the light theme, and the theme's for it.
/** @type {[string, string]} */
const fillBackground = ['rgb(255,255,255)', 'var(--oes-panel-bg)'];

/**
 * A grid's columns (wxGridSizer::GetEffectiveColsCount): its Cols; none, and Rows given — as many as its items need in
 * that many rows; neither — one. Its label columns are counted by them (labels.js).
 * @param {ProtocolNode} node
 * @param {number} count the items it holds
 */
export function effectiveColsCount(node, count) {
	const cols = node.Cols ?? 0;
	const rows = node.Rows ?? 0;
	return Math.max(1, cols > 0 ? cols : rows > 0 ? Math.ceil(count / rows) : 1);
}

defineControl('Layout', Layout);
