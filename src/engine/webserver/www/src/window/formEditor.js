// CHANGE FORM — the person arranges the form they are in, as the thin client's window (ibDialogFormEditor) over the
// server's question (FormEditor): the form's controls a tree — a sizer's item not shown, its control in its place — and
// the one taken shows in a property grid what the server lets a person arrange of it, its sizer item's with it (the
// question's Controls, the rows of each by its id); Up and Down move it among its siblings — its item, when it stands in
// one. What is changed is queued. Apply hands over the form as it stands (Act Apply, Controls: each control by its id,
// its place among its siblings, its rows' values); the server applies it, draws the form anew and asks again — the
// window stays, the queue empty. Save keeps the arrangement for the person — what is queued applied first: it means the
// form as it stands; Restore drops it, the default coming back on the next open — each said in a line beside them, a
// refusal in a box. OK applies and closes; Cancel, Escape and × close — answered with no Act.

import { showWhenDrawn } from '../controls/control.js';
import { _, labelText } from '../localization.js';
import { PropertyGrid } from '../properties/propertyGrid.js';
import { Picture } from '../protocol/pictures.js';
import { RowsTable } from '../table/rowsTable.js';
import { ViewMode } from '../table/table.js';

/** @typedef {import('./questions.js').Questions} Questions */
/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */
/** @typedef {{id: number, type: string, title: string, children: Arranged[]}} Arranged a control, where it stands now */

// What the window does (ibRequest::ibFormEditor::ibAct), and how a save or a reset went (ibFormSettingsResult).
const Act = Object.freeze({ Apply: 1, Save: 2, Reset: 3 });
const Result = Object.freeze({ Ok: 0, NoStorage: 1, NoAddress: 2, Refused: 3 });
// Closing, the act waited on done — OK pressed with something queued, or the window closed while an act was answered.
const close = 'close';

export class FormEditor {
	/**
	 * Over the form the person is in (Questions.formOf).
	 * @param {Questions} questions what it is asked through
	 * @param {ProtocolNode} request
	 */
	constructor(questions, request) {
		this.questions = questions;
		this.request = request;
		/** @type {Arranged} */
		this.arranged = arranged(questions.formOf() ?? {});
		/** @type {Map<number, ProtocolNode[]>} a control's id → its rows */
		this.rows = new Map();
		/** @type {Map<ProtocolNode, number>} a row → the id of the control it is of */
		this.holders = new Map();
		/** @type {Map<string, ProtocolNode>} the rows changed and not applied, by control and name — each as changed */
		this.queue = new Map();
		/** whether a control was moved since the form was applied */
		this.moved = false;
		/** @type {number | null} the act whose answer the window waits for — the server asks again when it is done */
		this.waiting = null;
		/** @type {number | typeof close | null} what follows an Apply when the server asks again — a Save, or closing */
		this.then = null;
		/** @type {number} the control taken */
		this.taken = this.arranged.id;
		this.grid = new PropertyGrid((row, changed) => this.changed(row, changed));
		this.dialog = this.build();
		document.body.append(this.dialog);
		this.ask(request);
		showWhenDrawn(this.dialog);
	}

	/** The window, its parts empty. */
	build() {
		const dialog = /** @type {any} */ (document.createElement('wa-dialog'));
		dialog.className = 'form-editor';
		dialog.label = _('Form editor');
		const tools = document.createElement('div');
		tools.className = 'command-bar';
		this.up = this.tool(Picture.MoveUp, _('Up control'), () => this.move(-1));
		this.down = this.tool(Picture.MoveDown, _('Down control'), () => this.move(1));
		tools.append(this.up, this.down);
		const holder = document.createElement('div');
		holder.className = 'table-holder';
		this.tree = new RowsTable(holder, this.questions.pictures, [['', 240]],
			{ view: ViewMode.Tree, lines: false, take: (row) => this.show(row.key) });
		// The thin client's menu over a control: Alt+Up, Alt+Down — before the table takes the arrows for its cursor.
		holder.addEventListener('keydown', (/** @type {KeyboardEvent} */ event) => {
			if (!event.altKey || (event.key !== 'ArrowUp' && event.key !== 'ArrowDown'))
				return;
			event.preventDefault();
			event.stopPropagation();
			this.move(event.key === 'ArrowUp' ? -1 : 1);
		}, true);
		const main = document.createElement('div');
		main.className = 'form-editor-main';
		main.append(holder, this.grid.element);
		// Save and Restore stand apart from OK, Apply, Cancel: they are not about this window's edit but whether the
		// arrangement outlives it.
		const setting = document.createElement('div');
		setting.className = 'form-editor-setting';
		this.save = this.button(_('Save setting'), () => this.queued() ? this.applyThen(Act.Save) : this.act(Act.Save));
		this.reset = this.button(_('Restore default setting'), () => this.act(Act.Reset));
		this.status = document.createElement('span');
		this.status.className = 'form-editor-status';
		setting.append(this.save, this.reset, this.status);
		this.ok = this.button(labelText('&OK'), () => this.queued() ? this.applyThen(close) : this.close(), 'brand');
		this.apply = this.button(_('Apply'), () => this.act(Act.Apply));
		this.cancel = this.button(_('Cancel'), () => this.close());
		for (const button of [this.ok, this.cancel, this.apply])
			button.slot = 'footer';
		dialog.append(tools, main, setting, this.ok, this.cancel, this.apply);
		// Enter is OK's, but on another button — a cell takes its own.
		dialog.addEventListener('keydown', (/** @type {KeyboardEvent} */ event) => {
			if (event.key === 'Enter' && !event.composedPath().some((node) => node instanceof Element && node.localName === 'wa-button')) {
				event.preventDefault();
				this.ok.click();
			}
		});
		dialog.addEventListener('wa-hide', (/** @type {Event} */ event) => {
			if (event.target !== dialog || dialog.answered)
				return;
			// An act on its way is answered first: the window closes when the server asks again.
			if (this.waiting !== null) {
				event.preventDefault();
				this.then = close;
				return;
			}
			this.close();
		});
		return dialog;
	}

	/**
	 * Asked again — the form as it stands after an act, whether it has a setting, how a save or a reset went.
	 * @param {ProtocolNode} request
	 */
	ask(request) {
		this.request = request;
		const form = this.questions.formOf();
		if (form !== null)
			this.arranged = arranged(form);
		this.rows.clear();
		this.holders.clear();
		for (const control of request.Controls?.NodeChildren ?? []) {
			const rows = control.NodeChildren ?? [];
			this.rows.set(control.Control, rows);
			for (const row of rows)
				this.holders.set(row, control.Control);
		}
		/** @type {Map<string, string>} a control's class → its picture */
		this.pictures = new Map((request.Classes?.NodeChildren ?? []).map((one) => [one.Name, one.Picture]));
		const acted = this.waiting;
		this.waiting = null;
		if (acted === Act.Apply) {
			this.queue.clear();
			this.moved = false;
		}
		const then = this.then;
		this.then = null;
		if (then === close) {
			this.close();
			return;
		}
		if (then === Act.Save) {
			this.act(Act.Save);
			return;
		}
		if (acted === Act.Save || acted === Act.Reset)
			this.said(acted, request.Result);
		if (find(this.arranged, this.taken) === null)
			this.taken = this.arranged.id;
		this.drawTree();
		this.show(this.taken);
	}

	/**
	 * An act of the window's answered — the form as it stands with an Apply; the server asks again when it is done.
	 * @param {number} act
	 */
	act(act) {
		/** @type {{Act: number, Controls?: object}} */
		const response = { Act: act };
		if (act === Act.Apply)
			response.Controls = { NodeChildren: this.written() };
		this.waiting = act;
		this.enable();
		this.questions.session.call('respond', { Id: this.request.Id, Response: response }).catch(() => {
			this.waiting = null;
			this.then = null;
			this.enable();
		});
	}

	/**
	 * What is queued applied, then the act that needs it — a Save of the form as it stands, or closing.
	 * @param {number | typeof close} then
	 */
	applyThen(then) {
		this.then = then;
		this.act(Act.Apply);
	}

	/** The window closed — answered with no Act. */
	close() {
		this.questions.answer(this.dialog, this.request, {});
	}

	/** Whether there is anything to apply. */
	queued() {
		return this.queue.size > 0 || this.moved;
	}

	/**
	 * A row's cell edited — queued.
	 * @param {ProtocolNode} row
	 * @param {ProtocolNode} changed the row as changed
	 */
	changed(row, changed) {
		this.queue.set(keyOf(this.holders.get(row), row.Name), changed);
		this.enable();
	}

	/**
	 * The control taken, its rows in the grid — its place in the sizer's among them.
	 * @param {number} id
	 */
	show(id) {
		this.taken = id;
		const found = find(this.arranged, id);
		const rows = found === null ? [] : this.rows.get(id) ?? [];
		/** @type {Map<ProtocolNode, ProtocolNode>} */
		const changed = new Map();
		for (const row of rows) {
			const queued = this.queue.get(keyOf(this.holders.get(row), row.Name));
			if (queued !== undefined)
				changed.set(row, queued);
		}
		this.grid.show(rows, changed);
		this.enable();
	}

	/**
	 * The control taken moved among its siblings.
	 * @param {number} step
	 */
	move(step) {
		const place = this.placeOf(this.taken);
		const to = place === null ? -1 : place.at + step;
		if (place === null || to < 0 || to >= place.siblings.length)
			return;
		[place.siblings[place.at], place.siblings[to]] = [place.siblings[to], place.siblings[place.at]];
		this.moved = true;
		this.drawTree();
		this.enable();
	}

	/**
	 * Where a control moves: its place among its parent's children.
	 * @param {number} id
	 * @returns {{siblings: Arranged[], at: number} | null}
	 */
	placeOf(id) {
		const found = find(this.arranged, id);
		if (found === null || found.parent === null)
			return null;
		return { siblings: found.parent.children, at: found.parent.children.indexOf(found.item) };
	}

	/** The tree drawn from the form as it stands, the cursor on the control taken. */
	drawTree() {
		/** @returns {import('../table/rowsTable.js').TableRow} */
		const row = (/** @type {Arranged} */ control) => ({ key: control.id, picture: this.pictures?.get(control.type), open: true,
			cells: [control.title || '<empty caption>'], rows: control.children.length > 0 ? control.children.map(row) : undefined });
		this.tree.show([row(this.arranged)], this.taken);
	}

	/** The buttons alive by what there is to do; none while an act is answered. */
	enable() {
		const waiting = this.waiting !== null;
		const queued = this.queued();
		// Apply and Save act on the queue — alive exactly while there is something in it; Restore while there is a setting.
		this.apply.disabled = waiting || !queued;
		this.save.disabled = waiting || !queued;
		this.reset.disabled = waiting || this.request.HasSetting !== true;
		this.ok.disabled = waiting;
		const place = this.placeOf(this.taken);
		this.up.disabled = waiting || place === null || place.at === 0;
		this.down.disabled = waiting || place === null || place.at === place.siblings.length - 1;
	}

	/**
	 * How a save or a reset went: said in the line beside them, a refusal in a box.
	 * @param {number} act
	 * @param {number | undefined} result
	 */
	said(act, result) {
		if (result === Result.Ok) {
			this.status.textContent = act === Act.Save ? _('Setting saved.')
				: _('Setting cleared - the default layout returns on the next open.');
			return;
		}
		const text = act === Act.Reset ? _('The form setting could not be cleared.')
			// Not a failure: a form built from its data has nothing to key a setting by, and trying again never helps.
			: result === Result.NoAddress ? _('This form is generated from its data and cannot keep a setting of its own.')
				: result === Result.NoStorage ? _('Settings are not available in this session.')
					: _('The form setting could not be saved.');
		this.questions.dialog(_('Change form'), text, [{ caption: labelText('&OK'), answer: {}, preferred: true }], null);
	}

	/**
	 * The form as it stands: each control by its id — its place among its siblings, the form among none — with its rows'
	 * values, what is queued in place of what came (the thin client's WriteControl).
	 * @returns {ProtocolNode[]}
	 */
	written() {
		/** @type {ProtocolNode[]} */
		const controls = [];
		/** @param {Arranged} control @param {number} position */
		const write = (control, position) => {
			/** @type {ProtocolNode} */
			const node = { Control: control.id, Position: position };
			for (const row of this.rows.get(control.id) ?? [])
				node[row.Name] = (this.queue.get(keyOf(control.id, row.Name)) ?? row).Value;
			controls.push(node);
			control.children.forEach((child, at) => write(child, at));
		};
		write(this.arranged, -1);
		return controls;
	}

	/**
	 * @param {string} caption
	 * @param {() => void} press
	 * @param {string} [variant]
	 */
	button(caption, press, variant = 'neutral') {
		const button = /** @type {any} */ (document.createElement('wa-button'));
		button.setAttribute('variant', variant);
		button.setAttribute('size', 's');
		button.textContent = caption;
		button.addEventListener('click', press);
		return button;
	}

	/** …one of the bar over the tree, with its picture. @param {string} picture @param {string} caption @param {() => void} press */
	tool(picture, caption, press) {
		const button = this.button(caption, press);
		button.setAttribute('appearance', 'plain');
		const image = this.questions.pictures.image(picture);
		if (image !== '') {
			image.slot = 'start';
			button.append(image);
		}
		return button;
	}
}

/**
 * A form's view as the window arranges it: each control, its class, what a person reads it as (the thin client's
 * GetControlTitle — its Caption, a form's or a page's Title, a table's name; none — its class, a word of the dictionary),
 * its controls.
 * @param {ProtocolNode} node
 * @returns {Arranged}
 */
function arranged(node) {
	const state = node.State ?? {};
	const type = String(node.NodeType ?? '');
	const title = type === 'Table' ? `${_('Table')}: ${node.Name ?? ''}`
		: state.Caption || state.Title || node.Caption || node.Title || _(type);
	return {
		id: node.ControlId,
		type,
		title,
		children: (node.NodeChildren ?? []).filter((child) => child.ControlId !== undefined).map(arranged),
	};
}

/**
 * A control in the arrangement, and the one it stands in.
 * @param {Arranged} control
 * @param {number} id
 * @param {Arranged | null} [parent]
 * @returns {{item: Arranged, parent: Arranged | null} | null}
 */
function find(control, id, parent = null) {
	if (control.id === id)
		return { item: control, parent };
	for (const child of control.children) {
		const found = find(child, id, control);
		if (found !== null)
			return found;
	}
	return null;
}

/**
 * A row's place in the queue.
 * @param {number | undefined} control
 * @param {string} name
 */
function keyOf(control, name) {
	return `${control}/${name}`;
}
