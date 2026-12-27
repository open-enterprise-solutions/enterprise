// THE OTHER SETTINGS PAGE — how a report behaves as a whole (the thin client's ibOutputParametersEditor; the line, the
// tick, the rule — parameterValuesEditor.js): its theme, its heading — the title, and whether the title, the filter
// and the parameters are printed under it — and the totals it closes with. The page after Conditional appearance, on the report and on each storey
// under it; a storey lists the theme alone (ibOutputParameterScope::Node — it has no heading to title). A theme is one
// of the platform's palettes, a mode one of three words — «Auto», what the report does when nobody said, is not ticked.
// The node edited: a storey's OutputParameters {NodeChildren — CompositionOutputParameter: Parameter, Use, Value — a
// theme's id, a title's text, a mode's number}.

import { _ } from '../localization.js';
import { Type } from './fieldTree.js';
import { ParameterValuesEditor } from './parameterValuesEditor.js';

// The platform's parameters (ibOutputParameter), in the order its page lists them (ibOutputParameters), each with what
// it is called there — said when drawn.
const Parameter = Object.freeze({ Theme: 0, Title: 1, ShowTitle: 2, ShowFilter: 3, ShowParameters: 4,
	ShowGrandTotal: 5, ShowRowTotals: 6 });
const parameters = () => /** @type {[number, string][]} */ ([
	[Parameter.Theme, _('Theme')], [Parameter.Title, _('Title')], [Parameter.ShowTitle, _('Show title')],
	[Parameter.ShowFilter, _('Show filter')], [Parameter.ShowParameters, _('Show parameters')],
	[Parameter.ShowGrandTotal, _('Show grand total')], [Parameter.ShowRowTotals, _('Show row totals')],
]);
// The palettes (ibCompositionThemes), by their ids, and the three words for whether a part is printed (ibShowMode).
const themes = () => /** @type {[string, string][]} */ ([['Meadow', _('Meadow')], ['Neutral', _('Neutral')],
	['Sea', _('Sea')], ['Sand', _('Sand')], ['BlackAndWhite', _('Black and white')]]);
const modes = () => /** @type {[number, string][]} */ ([[0, _('Auto')], [1, _('Show')], [2, _('Do not show')]]);
const auto = 0;

export class OutputParametersEditor extends ParameterValuesEditor {
	/** @param {import('./fieldTree.js').SettingsFieldTree} fields */
	constructor(fields) {
		super(fields, 'CompositionOutputParameter');
		/** the report's own — the whole list; a storey under it lists the theme alone */
		this.wholeReport = true;
	}

	/**
	 * @param {any} values {NodeChildren}
	 * @param {boolean} [wholeReport]
	 */
	show(values, wholeReport = true) {
		this.wholeReport = wholeReport;
		super.show(values);
	}

	parameters() {
		return this.wholeReport ? parameters() : parameters().filter(([parameter]) => parameter === Parameter.Theme);
	}

	/**
	 * A theme by its name — none kept, nothing (what stands is the storey above's); a title in every language; a mode by its
	 * word — none kept, «Auto», which is not in force: it is what the report does when nobody said.
	 * @param {number} parameter
	 * @param {string} caption
	 * @param {any} kept
	 * @param {(value: object | null, use?: boolean) => void} write
	 */
	parameterCell(parameter, caption, kept, write) {
		const clear = () => write(null);
		if (parameter === Parameter.Theme) {
			return { ...this.wordCell(themes().map(([, title], at) => [at, title]), themes().findIndex(([id]) => id === kept),
				(at) => write({ t: Type.String, v: themes()[at][0] })), clear };
		}
		if (parameter === Parameter.Title)
			return { ...this.translatedCell(caption, String(kept ?? ''), (title) => write(title !== '' ? { t: Type.String, v: title } : null)), clear };
		return this.wordCell(modes(), Number(kept ?? auto), (mode) => write({ t: Type.Number, v: mode }, mode !== auto));
	}
}
