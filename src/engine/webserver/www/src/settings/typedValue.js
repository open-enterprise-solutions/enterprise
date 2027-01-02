// A VALUE BY ITS TYPE, AS A PERSON READS AND TYPES IT — a number as its type keeps it, a date in the platform's pattern, as
// the core's ibFormatString::FromTypeDesc and ibInputMask::FromTypeDesc give them (core/formatString.h, core/inputMask.h):
// a form's field is told both by the server, a settings window reads them off the type its fields came with. The type is
// a description as it is written ({Types [{TypeId}], Precision, Scale, NonNegative, DateFraction}); the value is packed
// ({t, v}).

import { numberSeparators } from '../localization.js';
import { Type, emptyDate } from './fieldTree.js';

// The patterns a date's fractions keep (ibDateFractions: the date, both, the time).
const datePatterns = ['dd.MM.yyyy', 'dd.MM.yyyy HH:mm:ss', 'HH:mm:ss'];
const dateAndTime = 1;

/**
 * The one class a type admits; undefined — several, or none said.
 * @param {any} type
 * @returns {string | undefined}
 */
export function classOf(type) {
	return type?.Types?.length === 1 ? String(type.Types[0].TypeId) : undefined;
}

/** @param {any} type */
function datePattern(type) {
	return datePatterns[type.DateFraction ?? dateAndTime] ?? datePatterns[dateAndTime];
}

/**
 * The mask what is typed goes through (inputMask.js); '' — none.
 * @param {any} type
 */
export function maskOf(type) {
	switch (classOf(type)) {
	case Type.Date:
		return `!${datePattern(type)}`;
	case Type.Number: {
		const { Precision: precision = 0, Scale: scale = 0 } = type;
		return precision === 0 ? ''
			: `!${type.NonNegative === true ? '' : '#'}${'9'.repeat(Math.max(1, precision - scale))}${scale > 0 ? `.${'9'.repeat(scale)}` : ''}`;
	}
	default:
		return '';
	}
}

/**
 * How a value reads.
 * @param {any} type
 * @param {any} value
 */
export function textOf(type, value) {
	if (value?.v === undefined || value.v === emptyDate)
		return '';
	switch (classOf(type)) {
	case Type.Date: {
		const [, yyyy, MM, dd, HH, mm, ss] = /^(\d+)-(\d+)-(\d+) (\d+):(\d+):(\d+)/.exec(String(value.v)) ?? [];
		return yyyy === undefined ? String(value.v) : datePattern(type).replace(/yyyy|MM|dd|HH|mm|ss/g, (part) => (/** @type {any} */ ({ yyyy, MM, dd, HH, mm, ss })[part]));
	}
	case Type.Number:
		return (type.Precision > 0 ? Number(value.v).toFixed(type.Scale ?? 0) : numberText(Number(value.v)))
			.replace('.', numberSeparators().decimal);
	default:
		return String(value.v);
	}
}

/**
 * The value a text typed says; undefined — none: a date typed in part, no number.
 * @param {any} type
 * @param {string} text
 */
export function valueOf(type, text) {
	const id = classOf(type);
	if (id === Type.Date) {
		if (!/\d/.test(text))
			return { t: id, v: emptyDate };
		/** @type {Record<string, string>} */
		const parts = { yyyy: '0001', MM: '01', dd: '01', HH: '00', mm: '00', ss: '00' };
		let whole = true;
		for (const part of datePattern(type).matchAll(/yyyy|MM|dd|HH|mm|ss/g)) {
			const typed = text.slice(part.index, part.index + part[0].length);
			if (/^\d+$/.test(typed) && typed.length === part[0].length)
				parts[part[0]] = typed;
			else if (typed.trim() !== '' || /yyyy|MM|dd/.test(part[0]))   // the time beside a date may be left out
				whole = false;
		}
		return whole ? { t: id, v: `${parts.yyyy}-${parts.MM}-${parts.dd} ${parts.HH}:${parts.mm}:${parts.ss}` } : undefined;
	}
	if (id === Type.Number) {
		const number = Number(text.trim().replace(',', '.'));
		return Number.isFinite(number) ? { t: id, v: number } : undefined;
	}
	return { t: id, v: text };
}

/**
 * A number in plain digits with a point, never with an exponent - what a calculator is given, not what is shown.
 * @param {number} number
 */
export function numberText(number) {
	const spelled = String(number);
	return /e/i.test(spelled) ? number.toFixed(20).replace(/\.?0+$/, '') : spelled;
}
