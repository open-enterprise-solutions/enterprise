// HTML — the page its State names, in a frame of its own: a sandbox with no scripts, so what an application
// writes there is shown and not run.

import { Control, defineControl } from './control.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

class Html extends Control {
	/** @param {ProtocolNode} node */
	build(node) {
		this.frame = document.createElement('iframe');
		this.frame.setAttribute('sandbox', '');
		this.frame.title = node.Name ?? '';
		this.append(this.frame);
		this.shown = undefined;
		this.update(node);
	}

	/** @param {ProtocolNode} node */
	update(node) {
		const page = this.state(node).Page ?? '';
		// Setting it reloads the frame: only a page that changed is set.
		if (page !== this.shown) {
			this.frame.srcdoc = page + this.defaultStyle();
			this.shown = page;
		}
		return true;
	}

	/** What the page looks like where it says nothing: on white, in the window's font - of no weight, whatever it says is over it. */
	defaultStyle() {
		const { fontFamily, fontSize } = getComputedStyle(document.body);   // the control stands in nothing drawn yet
		return `<style>:where(html) { background: #fff; color: #000; font: ${fontSize} ${fontFamily.replaceAll('<', '')}; }</style>`;
	}
}

defineControl('Html', Html);
