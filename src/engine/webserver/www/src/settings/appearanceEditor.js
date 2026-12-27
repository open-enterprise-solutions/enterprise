// THE APPEARANCE WINDOW — how a value is shown, as the list of the PLATFORM's parameters (the thin client's
// ibEditAppearance; parameterValuesEditor.js — the line, the tick, the rule): a colour `r,g,b`, a font, one of the sheet's
// three alignments, a text in the language in force; chosen, a value is ticked. A
// report's field and a rule of the conditional appearance both carry one. The node edited is the one the server wrote:
// {NodeChildren — CompositionAppearance: Parameter, Use, Value (the value packed)}.

import { _, language } from '../localization.js';
import { colourPicker, fontChoice, fontText } from '../properties/runtime.js';
import { readingOf } from '../properties/translate.js';
import { Type } from './fieldTree.js';
import { ParameterValuesEditor } from './parameterValuesEditor.js';
import { editWindow } from './settingsWindow.js';
import { dropUnder, makePopup } from '../window/popup.js';


// The platform's parameters (ibAppearanceParameter), in the order its window lists them (ibAppearanceParameters), each
// with what it is called there — said when drawn.
const Parameter = Object.freeze({ Format: 0, BackgroundColour: 1, TextColour: 2, Font: 3, HorizontalAlignment: 4, Text: 5,
	MarkNegative: 6, Visible: 7, ReadOnly: 8 });
const parameters = () => /** @type {[number, string][]} */ ([
	[Parameter.BackgroundColour, _('Background colour')], [Parameter.TextColour, _('Text colour')],
	[Parameter.Font, _('Font')], [Parameter.HorizontalAlignment, _('Horizontal alignment')],
	[Parameter.Format, _('Format')], [Parameter.MarkNegative, _('Mark negative')], [Parameter.Text, _('Text')],
	[Parameter.Visible, _('Visible')], [Parameter.ReadOnly, _('Read only')],
]);
// …those said Yes or No — a flag; ticked with none kept, Yes (the engine reads it so).
const isFlag = (/** @type {number} */ parameter) => parameter === Parameter.MarkNegative
	|| parameter === Parameter.Visible || parameter === Parameter.ReadOnly;
// The types a value is packed as, by their ids as Type has them: the engine's Colour (VL_COLOR) and Font (VL_FONT), the
// sheet's SpreadsheetHorizontalAlignment (EN_SHOAL) — its members the sheet's own numbers.
const ValueType = Object.freeze({ Colour: '215820108143635031', Font: '155522846696186765',
	Alignment: '373501727169334788' });
const alignments = () => /** @type {[number, string][]} */ ([[0, _('Left')], [0x0900, _('Center')], [0x0200, _('Right')]]);

/**
 * What a cell shows for an appearance (ibAppearanceSummary): its ticked parameters, `Font: Arial, 9pt`, joined by
 * commas — not `;`, a format is written with those. Empty when nothing is set.
 * @param {any} appearance {NodeChildren} — none at all, nothing set
 */
export function appearanceText(appearance) {
	const said = appearance?.NodeChildren ?? [];
	return parameters()
		.map(([parameter, caption]) => [said.find((/** @type {any} */ one) => Number(one.Parameter) === parameter), caption])
		.filter(([one]) => one?.Use === true)
		.map(([one, caption]) => `${caption}: ${valueText(Number(one.Parameter), one.Value)}`)
		.join(', ');
}

export class AppearanceEditor extends ParameterValuesEditor {
	/** @param {import('./fieldTree.js').SettingsFieldTree} fields */
	constructor(fields) {
		super(fields, 'CompositionAppearance');
	}

	/**
	 * An appearance edited in a window of its own, changed in place on OK; false — cancelled, or nothing changed.
	 * @param {any} appearance {NodeChildren}
	 * @returns {Promise<boolean>}
	 */
	async edit(appearance) {
		const before = JSON.stringify(appearance.NodeChildren ?? []);
		this.show(structuredClone(appearance));
		if (!await editWindow(_('Appearance'), 'appearance-window', this.element))
			return false;
		const edited = this.values.NodeChildren;
		if (JSON.stringify(edited) === before)
			return false;
		appearance.NodeChildren = edited;
		return true;
	}

	parameters() {
		return parameters();
	}

	/**
	 * A flag and an alignment by their words, a text in every language; a colour and a font chosen under the cell.
	 * @param {number} parameter
	 * @param {string} caption
	 * @param {any} kept
	 * @param {(value: object | null) => void} write
	 */
	parameterCell(parameter, caption, kept, write) {
		const clear = () => write(null);
		const text = valueText(parameter, { v: kept });
		if (isFlag(parameter))
			return this.wordCell([[1, _('Yes')], [0, _('No')]], kept === false ? 0 : 1, (yes) => write({ t: Type.Boolean, v: yes === 1 }));
		switch (parameter) {
			case Parameter.BackgroundColour:
			case Parameter.TextColour:
				return { text, clear, choose: (under) => {
					const picker = colourPicker(String(kept ?? ''), (value) => {
						popup.hidePopover();
						write({ t: ValueType.Colour, v: value });
					});
					const { popup } = makePopup('colour-choice', () => {});
					popup.append(picker);
					dropUnder(popup, under);
					picker.showPicker();
				} };
			case Parameter.Font:
				return { text, clear, choose: (under) => {
					const { popup } = makePopup('font-choice', () => {});
					const fields = fontChoice(String(kept ?? ''), (value) => write({ t: ValueType.Font, v: value }));
					popup.append(...fields);
					dropUnder(popup, under);
					fields[0].focus();
				} };
			case Parameter.HorizontalAlignment:
				return { ...this.wordCell(alignments(), Number(kept ?? -1), (value) => write({ t: ValueType.Alignment, v: value })), clear };
			default:
				return { ...this.translatedCell(caption, String(kept ?? ''), (raw) => write(raw !== '' ? { t: Type.String, v: raw } : null)), clear };
		}
	}
}

/**
 * A parameter's value as it reads — a colour's numbers, a font as the form editor says it, an alignment's word, a text
 * in the language in force.
 * @param {number} parameter
 * @param {any} value the value packed
 */
function valueText(parameter, value) {
	const kept = value?.v;
	if (isFlag(parameter))
		return kept === false ? _('No') : _('Yes');
	if (kept === undefined)
		return '';
	if (parameter === Parameter.Font)
		return fontText(String(kept));
	if (parameter === Parameter.HorizontalAlignment)
		return alignments().find(([id]) => id === Number(kept))?.[1] ?? '';
	if (parameter === Parameter.Format || parameter === Parameter.Text)
		return readingOf(String(kept), language());
	return String(kept);
}
