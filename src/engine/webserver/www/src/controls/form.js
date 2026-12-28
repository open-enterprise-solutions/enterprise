// THE FORM — the root of a tab's view (ClientForm): its command bar on top, its controls under it laid as its
// orientation says. Its caption is the tab's, drawn by the window; its Key is what every event of its controls names
// it by. It is the container the narrow screen is measured on (styles/form.css): its width, not the window's, decides
// when a row folds into a column.
//
// The controls are drawn in a window of their own under the bar, as the thin client's are (ibVisualHostClient,
// m_contentWindow): they fill it while they fit and scroll in it when they do not, and the bar stays where it is.
//
// THE ACTIVE CONTROL IS PUT WHERE THE FOCUS GOES (ibVisualHostView::OnChildFocus): the first control on the way up
// from what took the focus, told to the server once, as it changes (Focus) — what Save as, Print and the Edit menu act
// on there. A focus outside every control (the command bar) leaves it where it was.

import { Control, EventKind, defineControl, placeChildren, reconcileChildren } from './control.js';
import { CommandBar } from './commandBar.js';
import { alignLabels } from './labels.js';

/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */

// A box's orientation (wxHORIZONTAL).
const horizontal = 4;

class ClientForm extends Control {
	// Its own ground, the style's form background - what its controls with none of their own stand on.
	/** @type {[string, string]} */
	static platformBackground = ['rgb(238,242,246)', 'var(--oes-form-bg)'];

	/** @param {ProtocolNode} node */
	build(node) {
		this.bar = new CommandBar(this);
		this.content = document.createElement('div');
		this.content.className = 'content';
		this.append(this.bar.element, this.content);
		/** @type {Control | null} */
		this.activeControl = null;
		/** how many times the server took the person into a control, as the last frame said */
		this.activeVersion = 0;
		this.content.addEventListener('focusin', (event) => {
			let element = /** @type {Element | null} */ (event.target);
			while (element !== null && element !== this.content && !(element instanceof Control))
				element = element.parentElement;
			if (element instanceof Control)
				this.setActiveControl(element);
		});
		// ⭐ A KEY PRESSED ANYWHERE IN THE FORM — caught on the way down, before the control with the focus has it: the
		// command whose key it is run where it stands — the form's bar, a control's bar, a button — so an author's key goes
		// over a standard one a control knows, a table's Insert (ibVisualHostClient::OnCharHook). Its controls are the
		// elements reconcile placed (data-control) — the thin client's m_controls — not every element under them: a table's
		// rows are thousands.
		this.addEventListener('keydown', (event) => {
			const run = this.processAccelEvent(event)
				|| [...this.content.querySelectorAll('[data-control]')].some((element) => element instanceof Control && element.processAccelEvent(event));
			if (run) {
				event.preventDefault();
				event.stopPropagation();
			}
		}, true);
		// …and its label columns again wherever what they are read off moves: the form shown (a tab behind another drawn it
		// with no place on the page), its components come, the window resized (labels.js).
		this.resized = new ResizeObserver(() => alignLabels(this));
		this.resized.observe(this.content);
		this.update(node);
	}

	dispose() {
		this.resized.disconnect();
	}

	/**
	 * The control the person is in, told to the server as it changes (ibValueForm::SetActiveControl).
	 * @param {Control} control
	 */
	setActiveControl(control) {
		if (control === this.activeControl)
			return;
		this.activeControl = control;
		control.send(EventKind.Focus);
	}

	/** Enter in a one-line field: the form's main button pressed, the first of them that can be. */
	pressDefault() {
		[...this.content.querySelectorAll('oes-button')].some((button) => {
			const one = /** @type {any} */ (button);
			return one.isDefault === true && one.press();
		});
	}

	/** @param {ProtocolNode} node */
	update(node) {
		this.setAttribute('orient', node.Orient === horizontal ? 'horizontal' : 'vertical');
		this.bar.update(this.state(node).CommandBar);
		// …after its controls are drawn: the one named may be new.
		queueMicrotask(() => this.updateActiveControl(node));
		return true;
	}

	/**
	 * The control code took the person into, when the server says it anew (ibValueForm::SetActiveControl). A form still
	 * arriving takes no focus: the control is given it as the form comes up (ClientWindow::focusView).
	 * @param {ProtocolNode} node
	 */
	updateActiveControl(node) {
		const { ActiveControl = 0, ActiveVersion = 0 } = this.state(node);
		if (ActiveVersion === this.activeVersion)
			return;
		this.activeVersion = ActiveVersion;
		const control = this.content.querySelector(`[data-control="${ActiveControl}"]`);
		if (control instanceof Control) {
			this.activeControl = control;
			control.takeFocus();
		}
	}

	/**
	 * Its controls in its content, each placed there as every holder places what it holds (placeChildren), and the label
	 * columns over them once they are all drawn — the thin client lines them up after every update of the form too
	 * (ibVisualHostClient::AlignLabels).
	 * @param {ProtocolNode} node
	 */
	drawChildren(node) {
		reconcileChildren(this.content, node.NodeChildren ?? [], this.context);
		placeChildren(this.content, node);
		alignLabels(this);
	}
}

defineControl('ClientForm', ClientForm);
