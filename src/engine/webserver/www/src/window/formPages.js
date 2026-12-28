// THE PAGES OF A FORM — the strip over the form of an object: the form itself and what stands beside it, its files, a
// report on it, each a form of its own shown in the same tab. The server says which there are (the tab's Pages) and opens
// one when it is picked; one open is a tab with the Page it is and its Parent, which the strip of tabs leaves out
// (window.js). Text alone, the one on show underlined: a form's own notebook under it is drawn as tabs.

import { EventKind } from '../controls/control.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

/**
 * The tab in the strip of tabs a tab is shown under: a page's — its form's, any other — itself.
 * @param {ProtocolNode | undefined} tab
 * @returns {number | undefined}
 */
export const tabOver = (tab) => tab?.Page !== undefined ? tab.Parent : tab?.NodeId;

export class FormPages {
	/** @param {(call: any) => void} post what sends an event to the server */
	constructor(post) {
		this.post = post;
		this.element = document.createElement('div');
		this.element.className = 'form-pages';
		this.element.setAttribute('role', 'tablist');
		this.element.hidden = true;
		this.drawn = '';
	}

	/**
	 * Brought up to the frame, only when what it shows changed: drawn anew, a page under the pointer lost its hover.
	 * @param {ProtocolNode} frame
	 */
	draw(frame) {
		const tabs = frame.Tabs?.NodeChildren ?? [];
		const active = tabs.find((/** @type {ProtocolNode} */ tab) => tab.NodeId === frame.ActiveTab);
		const over = tabs.find((/** @type {ProtocolNode} */ tab) => tab.NodeId === tabOver(active));
		const pages = over?.Pages?.NodeChildren ?? [];
		const drawn = JSON.stringify([pages, over?.NodeId, active?.Page]);
		if (drawn === this.drawn)
			return;
		this.drawn = drawn;
		this.element.hidden = pages.length === 0;
		this.element.replaceChildren(...pages.map((/** @type {ProtocolNode} */ page) => {
			const button = document.createElement('button');
			button.type = 'button';
			button.setAttribute('role', 'tab');
			button.setAttribute('aria-selected', String(page.Page === active?.Page));
			button.textContent = page.Title ?? '';
			button.disabled = page.Enabled === false;
			button.addEventListener('click', () => {
				if (page.Page !== active?.Page)
					this.post({ Tab: over?.NodeId, Event: EventKind.Page, Args: page.Page !== undefined ? { Page: page.Page } : {} });
			});
			return button;
		}));
	}
}
