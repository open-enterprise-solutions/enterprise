// PAGE SETUP — how a sheet goes on paper: the paper, its turn, the margins in millimetres, the scale — the desktop's window of
// the same fields (ibPrintParametersDialog). The printer, the copies and the pages are the browser's print dialog's.

import { _, labelText } from '../localization.js';
import { PrintScale, landscape, pageSizes, printParametersOf, scalePercentMax, scalePercentMin } from '../spreadsheet/sheetPrintout.js';
import { caption, choice, numberInput, numberOf } from './inputs.js';

/** @typedef {import('../spreadsheet/sheetPrintout.js').PrintParameters} PrintParameters */

/**
 * @param {import('./questions.js').Questions} questions the window's dialogs
 * @param {any} node the print parameters as the document has them
 * @param {(parameters: PrintParameters) => void} take what OK gives
 */
export function showPageSetup(questions, node, take) {
	const held = printParametersOf(node);
	const names = Object.keys(pageSizes);
	const sizes = Object.values(pageSizes);
	const paper = choice([...names, _('Custom')]);
	const width = numberInput(1, 5000, held.pageWidth);
	const height = numberInput(1, 5000, held.pageHeight);
	const orientation = choice([_('Portrait'), _('Landscape')], held.orientation === landscape ? 1 : 0);
	const left = numberInput(0, 1000, held.marginLeft);
	const top = numberInput(0, 1000, held.marginTop);
	const right = numberInput(0, 1000, held.marginRight);
	const bottom = numberInput(0, 1000, held.marginBottom);
	const scale = choice([_('No scaling'), _('Fit to one page'), _('Fit to page width'), _('Fit to page height'), _('Percent')],
		held.scale);
	const percent = numberInput(scalePercentMin, scalePercentMax, held.scalePercent);

	// The paper is the name its millimetres have, Custom where none has them; a name chosen is its millimetres.
	const name = () => {
		const known = sizes.findIndex((size) => size[0] === numberOf(width) && size[1] === numberOf(height));
		paper.selectedIndex = known >= 0 ? known : names.length;
	};
	paper.addEventListener('change', () => {
		const size = sizes[paper.selectedIndex];
		if (size !== undefined)
			[width.value, height.value] = [String(size[0]), String(size[1])];
	});
	width.addEventListener('input', name);
	height.addEventListener('input', name);
	const scaled = () => { percent.disabled = scale.selectedIndex !== PrintScale.Percent; };
	scale.addEventListener('change', scaled);
	name();
	scaled();

	const fields = document.createElement('div');
	fields.className = 'page-setup';
	/** @type {[string, HTMLElement][]} */
	const rows = [[_('Paper:'), paper], [_('Width, mm:'), width], [_('Height, mm:'), height], [_('Orientation:'), orientation],
		[_('Left margin, mm:'), left], [_('Top margin, mm:'), top], [_('Right margin, mm:'), right], [_('Bottom margin, mm:'), bottom],
		[_('Scale:'), scale], [_('Percent:'), percent]];
	for (const [text, field] of rows) {
		field.setAttribute('aria-label', text);
		fields.append(caption(text), field);
	}

	const dialog = questions.dialog(_('Page Setup'), '', [
		{ caption: labelText('&OK'), preferred: true, answer: async () => {
			take({ pageWidth: numberOf(width), pageHeight: numberOf(height), orientation: orientation.selectedIndex,
				marginLeft: numberOf(left), marginTop: numberOf(top), marginRight: numberOf(right), marginBottom: numberOf(bottom),
				scale: scale.selectedIndex, scalePercent: numberOf(percent) });
			return {};
		} },
		{ caption: _('Cancel'), answer: {} },
	], null);
	dialog.querySelector('.text')?.replaceWith(fields);
}
