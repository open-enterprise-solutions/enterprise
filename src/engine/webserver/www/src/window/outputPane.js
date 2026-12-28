// THE OUTPUT — the thin client's bottom pane (ibOutputWindow in ibFloatingNotebook): a strip of tabs along the window's
// bottom, always there, and over it the page of the one open; a press on the tab opens the page and closes it. Messages is
// its one tab: what the application says to the person, each with its level's mark. A message opens it, and the focus stays
// where the person works. Its edge, the splitter's, is dragged to make it taller or shorter.

import { _ } from '../localization.js';
import { Picture } from '../protocol/pictures.js';
import { popupMenu } from './popup.js';
import { sashOver } from './sash.js';

/** @typedef {import('../protocol/pictures.js').Pictures} Pictures */

// A message's level (ibMessage::ibLevel), as its line is marked.
const information = 1;
/** @type {Record<number, string>} */
const levels = { 1: 'information', 2: 'warning', 3: 'error' };

// What its own menu does.
const Command = Object.freeze({ Copy: 1, SelectAll: 2, Clear: 3 });

export class OutputPane {
	/** @param {Pictures} pictures */
	constructor(pictures) {
		this.pictures = pictures;
		this.element = document.createElement('section');
		this.element.className = 'output';
		this.page = document.createElement('div');
		this.page.className = 'output-page';
		this.page.id = 'output-page';
		this.page.setAttribute('role', 'tabpanel');
		this.lines = document.createElement('div');
		this.lines.className = 'lines';
		this.lines.tabIndex = 0;
		this.lines.setAttribute('role', 'log');
		this.lines.setAttribute('aria-label', _('Messages'));
		this.lines.addEventListener('keydown', (event) => {
			// All of them, not all of the page.
			if ((event.ctrlKey || event.metaKey) && event.code === 'KeyA') {
				event.preventDefault();
				event.stopPropagation();
				getSelection()?.selectAllChildren(this.lines);
			}
		});
		this.lines.addEventListener('contextmenu', (event) => this.offerMenu(event));
		this.page.append(sashOver(this.page), this.lines);

		const strip = document.createElement('div');
		strip.className = 'output-tabs';
		strip.setAttribute('role', 'tablist');
		this.tab = document.createElement('div');
		this.tab.className = 'tab';
		this.tab.tabIndex = 0;
		this.tab.setAttribute('role', 'tab');
		this.tab.setAttribute('aria-controls', this.page.id);
		this.tab.addEventListener('click', () => this.show(Boolean(this.page.hidden)));
		this.tab.addEventListener('keydown', (event) => {
			if (event.key === 'Enter' || event.key === ' ') {
				event.preventDefault();
				this.show(Boolean(this.page.hidden));
			}
		});
		strip.append(this.tab);
		this.element.append(this.page, strip);
		this.show(false);
		this.drawTab();
	}

	/** The tab, its picture come. */
	drawTab() {
		const caption = document.createElement('span');
		caption.textContent = _('Messages');
		this.tab.replaceChildren(this.pictures.image(Picture.Message), caption);
	}

	/** The page open, or folded under its tab. @param {boolean} shown */
	show(shown) {
		this.page.hidden = !shown;
		this.tab.setAttribute('aria-selected', String(shown));
		if (shown)
			this.lines.scrollTop = this.lines.scrollHeight;
	}

	/**
	 * A message to the person, under those before it: the page opened on it, unless the person reads further up.
	 * @param {string} text
	 * @param {number} [level]
	 */
	say(text, level = information) {
		if (!text)
			return;
		const atEnd = this.page.hidden || this.lines.scrollTop + this.lines.clientHeight >= this.lines.scrollHeight - 4;
		const line = document.createElement('div');
		line.className = `message ${levels[level] ?? levels[information]}`;
		line.textContent = text;
		this.lines.append(line);
		if (this.page.hidden)
			this.show(true);
		else if (atEnd)
			this.lines.scrollTop = this.lines.scrollHeight;
	}

	/** The messages gone; the page stays as it is. */
	clear() {
		this.lines.replaceChildren();
	}

	/** @param {MouseEvent} event */
	offerMenu(event) {
		const selected = String(getSelection() ?? '');
		popupMenu(event, [
			{ Id: Command.Copy, Caption: _('Copy'), Picture: Picture.ClipboardCopy, Enabled: selected !== '' },
			{ Id: Command.SelectAll, Caption: _('Select all'), Enabled: this.lines.childElementCount > 0 },
			{ Id: Command.Clear, Caption: _('Clear'), Enabled: this.lines.childElementCount > 0 },
		], (id) => {
			if (id === Command.Copy)
				navigator.clipboard?.writeText(selected).catch(() => {});
			else if (id === Command.SelectAll)
				getSelection()?.selectAllChildren(this.lines);
			else if (id === Command.Clear)
				this.clear();
		}, (id) => this.pictures.url(id));
	}
}
