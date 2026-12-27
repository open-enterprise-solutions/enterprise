// A STATIC — a decoration, drawn as its View is: a text, its caption; a line, across or down as its orientation says; a picture,
// by its id. No value, no link (a value shown is a field's Label view, field.js).

import { Control, StaticView, defineControl } from './control.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

// The view as the page's styles name it; one this page does not know is a text.
const viewNames = ['text', 'line', 'picture'];

// A line's orientation (wxVERTICAL).
const vertical = 8;

class Static extends Control {
	/** @param {ProtocolNode} node */
	build(node) {
		this.view = node.View ?? StaticView.Text;
		this.setAttribute('view', viewNames[this.view] ?? 'text');
		if (this.view === StaticView.Picture) {
			this.image = document.createElement('img');
			this.image.alt = '';
			this.append(this.image);
		}
		this.update(node);
	}

	/** @param {ProtocolNode} node */
	update(node) {
		// The view is what it is built with.
		if ((node.View ?? StaticView.Text) !== this.view)
			return false;

		if (this.view === StaticView.Line)
			this.setAttribute('orient', node.Orient === vertical ? 'vertical' : 'horizontal');
		else if (this.view === StaticView.Picture)
			this.showPicture(this.context.picture(this.state(node).Picture));
		else
			this.textContent = this.state(node).Caption ?? '';
		return true;
	}

	/** @param {string} url '' - none: the place stays empty */
	showPicture(url) {
		const image = /** @type {HTMLImageElement} */ (this.image);
		if (url && image.getAttribute('src') !== url)
			image.src = url;
		else if (!url)
			image.removeAttribute('src');
	}
}

defineControl('Static', Static);
