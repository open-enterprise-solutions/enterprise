// THE REGISTRATION JOURNAL — a tab the server opened (Kind AuditLog), as the thin client's (ibAuditLogDocument and its
// view): what the installation did — logins, writes, postings — read from the server page by page, newest first, by
// the filter over it: From and To (days, To inclusive), the Level from which («Audit only» at first), the Source, the
// User, a part of the Message. Apply and Refresh read it again from the top, Clear puts the filter back as it was,
// Live refresh reads it again every three seconds. A row's object — the row double-clicked, Enter, Open object — is
// opened by the server, where the application is: event Open {Ref, RefMeta} on the tab.
//
// Fetch {Tab, Request: {From, To, Level, User, Source, Search, Offset, Count}} → the rows, each {Time (ms), Level,
// Session, User, Host, Source, Event, Message, Ref, RefMeta}.

import { EventKind } from '../controls/control.js';
import { CommandBar } from '../controls/commandBar.js';
import { _ } from '../localization.js';
import { RowsTable } from '../table/rowsTable.js';
import { TabDocument, defineDocument } from './tabDocument.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */
/** @typedef {import('../window/window.js').ClientWindow} ClientWindow */

// The journal's kind of tab (ibView::ibKind).
const auditLog = 4;

// The rows read at once (ibAuditLogModel::kPageSize).
const pageSize = 200;

// The levels a person filters by, each with the least level it reads; «Audit only» at first. A level's own
// tag is no word: only the first and the last are translated.
/** @type {[string, number][]} */
const levels = [['All', -1], ['Info+', 0], ['Warn+', 1], ['Error+', 2], ['Audit only', 3]];
const auditOnly = 4;
const levelTags = ['INFO', 'WARN', 'ERROR', 'AUDIT'];
// The sources producers write — none: any.
const sources = ['', 'auth', 'session', 'record', 'document', 'metadata'];

// The tools, with the backend pictures the thin client's bar shows (g_picFilterSet, g_picFilterClear, g_picUpdateForm,
// g_picSelect — picture ids, past what a number keeps: as the wire carries them). Their words and the columns' are
// said when drawn, in the person's language.
const Tool = Object.freeze({ Apply: 1, Clear: 2, Refresh: 3, Open: 4 });
const tools = () => [
	{ Id: Tool.Apply, Caption: _('Apply'), Picture: '633900438294025713' },
	{ Id: Tool.Clear, Caption: _('Clear'), Picture: '633918030480077089' },
	{ Id: Tool.Refresh, Caption: _('Refresh'), Picture: '645726728081437019' },
	{ Separator: true },
	{ Id: Tool.Open, Caption: _('Open object'), Picture: '603586643630906693' },
];

// The columns, their widths the thin client's.
/** @returns {[string, number][]} */
const columns = () => [[_('Time'), 140], [_('Level'), 60], [_('User'), 120], [_('Source'), 80], [_('Event'), 100],
	[_('Message'), 320], [_('Ref'), 80]];

export class AuditLogDocument extends TabDocument {
	/**
	 * @param {ClientWindow} window
	 * @param {number} tab
	 */
	constructor(window, tab) {
		super(window, tab);
		this.from = dateInput();
		this.to = dateInput();
		this.level = choice(levels.map(([caption]) => _(caption)));
		this.source = choice(sources.map((source) => source || _('any')));
		this.user = textInput('8rem');
		this.search = textInput('');
		this.live = document.createElement('input');
		this.live.type = 'checkbox';
		/** @type {any} what the bar asks of its owner: the event of an entry pressed, a picture's URL */
		const owner = {
			send: (/** @type {number} */ _kind, /** @type {{Id: number}} */ args) => this.command(args.Id),
			context: { picture: (/** @type {string} */ id) => this.window.pictures.url(id) },
		};
		this.bar = new CommandBar(owner);
		/** @type {RowsTable} its rows, each with its entry of the journal */
		this.list = /** @type {any} */ (null);
		/** the filter the rows were read by */
		this.filter = {};
		/** @type {ReturnType<typeof setInterval> | 0} */
		this.timer = 0;
	}

	/** @param {ProtocolNode} _view */
	drawView(_view) {
		if (this.element !== null)
			return;
		this.element = document.createElement('div');
		this.element.className = 'audit-log';

		const strip = document.createElement('div');
		strip.className = 'audit-log-filter';
		/** @type {[string, HTMLElement][]} */
		const filters = [[_('From:'), this.from], [_('To:'), this.to], [_('Level:'), this.level],
			[_('Source:'), this.source], [_('User:'), this.user], [_('Search:'), this.search]];
		for (const [caption, input] of filters) {
			const label = document.createElement('label');
			label.append(caption, input);
			strip.append(label);
		}
		for (const input of [this.user, this.search]) {
			input.addEventListener('keydown', (event) => {
				if (event.key === 'Enter')
					this.reload();
			});
		}

		const toolbar = document.createElement('div');
		toolbar.className = 'audit-log-tools';
		const live = document.createElement('label');
		live.append(this.live, _('Live refresh (3 s)'));
		this.live.addEventListener('change', () => {
			clearInterval(this.timer);
			this.timer = this.live.checked ? setInterval(() => this.reload(), 3000) : 0;
		});
		toolbar.append(this.bar.element, live);

		this.element.append(strip, toolbar);
		this.window.views.append(this.element);
		this.list = new RowsTable(this.element, this.window.pictures, columns(),
			{ read: (offset) => this.loadPage(offset), activate: (row) => this.openObject(row.entry) });
		const bar = tools();
		this.window.pictures.fetchFor({ NodeChildren: bar.map((tool) => ({ Picture: tool.Picture })) })
			.catch(() => {})
			.then(() => this.bar.update({ NodeChildren: bar }));
		this.clear();
	}

	/**
	 * A tool pressed.
	 * @param {number} tool (Tool)
	 */
	command(tool) {
		if (tool === Tool.Apply || tool === Tool.Refresh)
			this.reload();
		else if (tool === Tool.Clear)
			this.clear();
		else if (tool === Tool.Open)
			this.openObject(this.list.currentRow()?.entry);
	}

	/** The filter as it was first — the last seven days, «Audit only», nothing else — and the rows read by it. */
	clear() {
		const today = new Date();
		const weekAgo = new Date(today);
		weekAgo.setDate(today.getDate() - 7);
		this.from.value = dayText(weekAgo);
		this.to.value = dayText(today);
		this.level.selectedIndex = auditOnly;
		this.source.selectedIndex = 0;
		this.user.value = '';
		this.search.value = '';
		this.reload();
	}

	/** The filter as the strip says it (ReadFilter): days from midnight, To's day whole. */
	readFilter() {
		/**
		 * @param {HTMLInputElement} input
		 * @param {number} after the days after it
		 */
		const day = (input, after) => {
			if (input.value === '')
				return 0;
			const date = new Date(`${input.value}T00:00:00`);
			date.setDate(date.getDate() + after);
			return date.getTime();
		};
		return { From: day(this.from, 0), To: day(this.to, 1), Level: levels[this.level.selectedIndex]?.[1] ?? -1,
			Source: sources[this.source.selectedIndex] ?? '', User: this.user.value, Search: this.search.value };
	}

	/** Read again from the top, by the filter as the strip says it now. */
	reload() {
		this.filter = this.readFilter();
		this.list.reset();
	}

	/**
	 * The next page, after so many rows.
	 * @param {number} offset
	 */
	async loadPage(offset) {
		try {
			const answer = await this.window.session.call('fetch',
				{ Tab: this.tab, Request: { ...this.filter, Offset: offset, Count: pageSize } });
			return (answer?.NodeChildren ?? []).map(rowOf);
		}
		catch (error) {
			this.window.refused(/** @type {Error} */ (error));
			return [];
		}
	}

	/**
	 * The object an entry is about, opened by the server — an entry about none opens nothing.
	 * @param {ProtocolNode | undefined} entry
	 */
	openObject(entry) {
		if (!entry?.Ref)
			return;
		this.window.session.send({ Event: EventKind.Open, Args: { Ref: entry.Ref, RefMeta: entry.RefMeta ?? 0 },
			Tab: this.tab }).catch((error) => this.window.refused(error));
	}

	close() {
		clearInterval(this.timer);
		super.close();
	}
}
defineDocument(auditLog, AuditLogDocument);

/**
 * An entry of the journal as a row of the table.
 * @param {ProtocolNode} entry
 */
function rowOf(entry) {
	const ref = String(entry.Ref ?? '');
	return { entry, cells: [timeText(new Date(Number(entry.Time ?? 0))), levelTags[Number(entry.Level)] ?? '?', entry.User,
		entry.Source, entry.Event, entry.Message, ref === '' ? '' : `${ref.slice(0, 8)}...`].map((text) => String(text ?? '')) };
}

/** A day picked (the thin client's date picker, its century shown). */
function dateInput() {
	const input = document.createElement('input');
	input.type = 'date';
	return input;
}

/** @param {string} width — none: what is left */
function textInput(width) {
	const input = document.createElement('input');
	input.type = 'text';
	if (width !== '')
		input.style.width = width;
	return input;
}

/** @param {string[]} captions */
function choice(captions) {
	const select = document.createElement('select');
	for (const caption of captions)
		select.append(new Option(caption));
	return select;
}

/** A day as a date input holds it — the person's own, not UTC's. @param {Date} date */
function dayText(date) {
	const two = (/** @type {number} */ value) => String(value).padStart(2, '0');
	return `${date.getFullYear()}-${two(date.getMonth() + 1)}-${two(date.getDate())}`;
}

/** A row's time as the thin client writes it (%Y-%m-%d %H:%M:%S), the person's own. @param {Date} date */
function timeText(date) {
	const two = (/** @type {number} */ value) => String(value).padStart(2, '0');
	return `${dayText(date)} ${two(date.getHours())}:${two(date.getMinutes())}:${two(date.getSeconds())}`;
}
