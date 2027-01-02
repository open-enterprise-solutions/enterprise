// A NUMBER'S CALCULATOR AND A DATE'S CALENDAR — the thin client's simple choice (frmclient/visualView/ctrl/
// typeControl.cpp, ibTypeControlFactory::SimpleChoice), dropped under the field pressed. The server asks it from the
// field's Select (question 12, SimpleChoice) and takes the value chosen; the page only draws it.

import { _, labelText, language, numberSeparators } from '../localization.js';
import { choice, numberInput } from './inputs.js';

// The weeks a month can spread over.
const weeks = 6;

/** A date with no time of day and no zone. @param {number} year @param {number} month from 0 @param {number} day */
function dateOf(year, month, day) {
	const date = new Date(0);
	date.setUTCFullYear(year, month, day);
	return date;
}

/** The day a week begins on in the person's language (ibFirstWeekDay): 0 - Sunday. */
function firstWeekDay() {
	const locale = /** @type {any} */ (new Intl.Locale(language() || 'en'));
	return ((locale.getWeekInfo?.() ?? locale.weekInfo)?.firstDay ?? 1) % 7;
}

/**
 * A date's calendar: the month and the year over the month's days, the time under them, and OK. A press takes a day, the
 * arrows go between them, PageUp and PageDown between the months; a double press and Enter are OK too.
 * @param {string} value the field's date as the wire writes it, "yyyy-mm-dd hh:mm:ss"; "" — the empty date
 * @param {(chosen: string) => void} take called with the date chosen, written the same way
 * @returns {HTMLElement}
 */
export function calendar(value, take) {
	const held = /^(\d{4})-(\d\d)-(\d\d) (\d\d:\d\d:\d\d)$/.exec(value);
	// The empty date opens on today, as the desktop's calendar does.
	const today = new Date();
	let day = held !== null ? dateOf(Number(held[1]), Number(held[2]) - 1, Number(held[3]))
		: dateOf(today.getFullYear(), today.getMonth(), today.getDate());

	const first = firstWeekDay();
	/** @param {Intl.DateTimeFormatOptions} part */
	const named = (part) => new Intl.DateTimeFormat(language() || 'en', { ...part, timeZone: 'UTC' });
	const monthName = named({ month: 'long' });
	const weekDayName = named({ weekday: 'short' });

	const month = choice(Array.from({ length: 12 }, (item, at) => monthName.format(dateOf(2024, at, 1))));
	month.setAttribute('aria-label', _('Month'));
	const year = numberInput(1601, 9999);
	year.setAttribute('aria-label', _('Year'));
	const head = document.createElement('div');
	head.className = 'month';
	head.append(month, year);

	const days = document.createElement('div');
	days.className = 'days';
	days.tabIndex = 0;
	days.autofocus = true;
	days.setAttribute('role', 'group');
	// Of a week whose Sunday is the 7th of January 2024.
	for (let at = 0; at < 7; at++)
		days.append(cell('week-day', weekDayName.format(dateOf(2024, 0, 7 + first + at))));
	const cells = Array.from({ length: weeks * 7 }, () => cell('day'));
	days.append(...cells);

	const time = document.createElement('input');
	time.type = 'time';
	time.step = '1';
	time.value = held?.[4] ?? '00:00:00';
	time.setAttribute('aria-label', _('Time'));
	const ok = document.createElement('button');
	ok.type = 'submit';
	ok.textContent = labelText('&OK');
	const foot = document.createElement('div');
	foot.className = 'time';
	foot.append(time, ok);

	const form = document.createElement('form');
	form.className = 'calendar';
	form.append(head, days, foot);

	const lastDay = (/** @type {number} */ ofYear, /** @type {number} */ ofMonth) => dateOf(ofYear, ofMonth + 1, 0).getUTCDate();
	/** @param {Date} chosen */
	const show = (chosen) => {
		day = chosen;
		const [ofYear, ofMonth] = [day.getUTCFullYear(), day.getUTCMonth()];
		month.selectedIndex = ofMonth;
		if (Number(year.value) !== ofYear)
			year.value = String(ofYear);
		const before = (dateOf(ofYear, ofMonth, 1).getUTCDay() - first + 7) % 7;
		cells.forEach((one, at) => {
			const number = at - before + 1;
			const there = number >= 1 && number <= lastDay(ofYear, ofMonth);
			one.textContent = there ? String(number) : '';
			one.setAttribute('aria-pressed', String(there && number === day.getUTCDate()));
		});
	};
	/** The same day of another month, or its last. @param {number} ofYear @param {number} ofMonth */
	const turnTo = (ofYear, ofMonth) => {
		const to = dateOf(ofYear, ofMonth, 1);
		show(dateOf(to.getUTCFullYear(), to.getUTCMonth(), Math.min(day.getUTCDate(), lastDay(to.getUTCFullYear(), to.getUTCMonth()))));
	};
	month.addEventListener('change', () => turnTo(day.getUTCFullYear(), month.selectedIndex));
	year.addEventListener('input', () => {
		if (year.checkValidity() && year.value !== '')
			turnTo(Number(year.value), day.getUTCMonth());
	});
	days.addEventListener('mousedown', (event) => {
		const number = Number(/** @type {HTMLElement} */ (event.target).closest('.day')?.textContent ?? 0);
		if (number > 0)
			show(dateOf(day.getUTCFullYear(), day.getUTCMonth(), number));
	});
	days.addEventListener('dblclick', (event) => {
		if (/** @type {HTMLElement} */ (event.target).closest('.day')?.textContent)
			form.requestSubmit();
	});
	days.addEventListener('keydown', (event) => {
		/** @type {Record<string, number>} */
		const steps = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -7, ArrowDown: 7 };
		const [ofYear, ofMonth] = [day.getUTCFullYear(), day.getUTCMonth()];
		if (steps[event.key] !== undefined)
			show(dateOf(ofYear, ofMonth, day.getUTCDate() + steps[event.key]));
		else if (event.key === 'PageUp' || event.key === 'PageDown')
			turnTo(ofYear, ofMonth + (event.key === 'PageUp' ? -1 : 1));
		else if (event.key === 'Enter')
			form.requestSubmit();
		else
			return;
		event.preventDefault();
	});
	form.addEventListener('submit', (event) => {
		event.preventDefault();
		// Seconds left out when they are naught ("14:05"), and a time wiped clean.
		const at = `${time.value || '00:00'}:00`.slice(0, 8);
		take(`${String(day.getUTCFullYear()).padStart(4, '0')}-${pad(day.getUTCMonth() + 1)}-${pad(day.getUTCDate())} ${at}`);
	});
	show(day);
	return form;
}

/** @param {string} className @param {string} [text] */
function cell(className, text = '') {
	const element = document.createElement('span');
	element.className = className;
	element.textContent = text;
	if (className === 'day')
		element.setAttribute('role', 'button');
	return element;
}

// The operations a key opens, and the sign each is shown by above the figure it waits for.
const signs = { '+': '+', '-': '−', '*': '×', '/': '÷' };

/**
 * A number's pocket calculator: the field's value on the display, a figure keyed in or worked out, OK puts the result
 * into the field. It counts in exact decimals, as the thin client's ibNumber does — 0.1 + 0.2 is 0.3 — left to right
 * like any pocket calculator ("12 + 3 *" finishes 12 + 3 first), a result cut at ten places. Keys typed work as the
 * ones pressed; Enter finishes an open operation first, and only then takes the result. The point is the person's
 * language's on the display and on its key, and `.` in the texts given and taken.
 * @param {string} value the field's number, as text
 * @param {(chosen: string) => void} take called with the result, as text
 * @returns {HTMLElement}
 */
export function calculator(value, take) {
	const box = document.createElement('div');
	box.className = 'calculator';
	box.tabIndex = -1;
	box.autofocus = true;
	const operation = document.createElement('div');
	operation.className = 'operation';
	const display = document.createElement('output');
	display.className = 'display';

	/** the figure being typed, exactly as typed ("0.", "12.50") */
	let entry = '';
	/** the left side of the open operation, or the last result */
	let accumulator = decimal(value);
	/** @type {keyof typeof signs | ''} */
	let pending = '';
	/** what the display stands for: the last result, the figure being typed, or a division by zero */
	let state = 'result';

	/** @param {Decimal} initial */
	const reset = (initial) => {
		entry = '';
		accumulator = initial;
		pending = '';
		state = 'result';
	};
	const beginEntry = () => {
		if (state === 'error')
			reset(decimal('0'));
		if (state !== 'typing') {
			entry = '';
			state = 'typing';
		}
	};
	/** @param {number} digit */
	const digitKey = (digit) => {
		beginEntry();
		// A leading zero is not kept ("007" is 7), and typing has a length: the field it ends up in is a number of a
		// declared size.
		if (entry === '0')
			entry = '';
		else if (entry === '-0')
			entry = '-';
		if (entry.replace(/\D/g, '').length < 20)
			entry += String(digit);
	};
	const point = () => {
		beginEntry();
		if (entry.includes('.'))
			return;
		if (entry === '' || entry === '-')
			entry += '0';
		entry += '.';
	};
	const backspace = () => {
		if (state === 'error')
			reset(decimal('0'));
		if (state !== 'typing')
			return;   // a result is not typed text; there is nothing to take a character off
		entry = entry.slice(0, -1);
		if (entry === '-')
			entry = '';
	};
	const negate = () => {
		if (state === 'typing')
			entry = entry.startsWith('-') ? entry.slice(1) : `-${entry}`;
		else if (state === 'result')
			accumulator = { units: -accumulator.units, scale: accumulator.scale };
	};
	// The typed figure is taken: the right side of the open operation, or the value itself.
	const takeEntry = () => {
		const right = decimal(entry.endsWith('.') ? entry.slice(0, -1) : entry);
		entry = '';
		state = 'result';
		if (pending === '')
			accumulator = right;
		else if (pending === '/') {
			if (right.units === 0n) {
				state = 'error';
				return;
			}
			accumulator = divide(accumulator, right, 10);
		}
		else
			accumulator = round(pending === '*' ? multiply(accumulator, right)
				: add(accumulator, pending === '-' ? { units: -right.units, scale: right.scale } : right), 10);
	};
	// Two operators in a row ("12 + *") replace one another, they do not combine.
	/** @param {keyof typeof signs} op */
	const operator = (op) => {
		if (state === 'typing')
			takeEntry();
		if (state !== 'error')
			pending = op;
	};
	const equals = () => {
		if (state === 'typing')
			takeEntry();
		pending = '';
	};
	const ok = () => {
		equals();
		if (state === 'error')
			return;   // 12 / 0 is not a value to put into the field
		take(text(accumulator));
	};
	const separator = numberSeparators().decimal;
	const show = () => {
		display.value = state === 'error' ? _('Error') : (state === 'typing' ? (entry || '0') : text(accumulator)).replace('.', separator);
		operation.textContent = pending === '' ? '\u00a0' : signs[pending];
	};

	const keys = document.createElement('div');
	keys.className = 'keys';
	/**
	 * @param {string} label
	 * @param {() => void} action
	 */
	const key = (label, action) => {
		const button = document.createElement('button');
		button.type = 'button';
		button.textContent = label;
		button.addEventListener('click', () => {
			action();
			show();
			box.focus();
		});
		keys.append(button);
		return button;
	};
	key('C', () => reset(decimal('0')));
	key('⌫', backspace);
	key('±', negate);
	key(signs['/'], () => operator('/'));
	for (const [row, op] of /** @type {[number, keyof typeof signs][]} */ ([[2, '*'], [1, '-'], [0, '+']])) {
		for (let col = 0; col < 3; col++) {
			const digit = row * 3 + col + 1;
			key(String(digit), () => digitKey(digit));
		}
		key(signs[op], () => operator(op));
	}
	key('0', () => digitKey(0));
	key(separator, point);
	key('=', equals);
	key(labelText('&OK'), ok).className = 'ok';

	box.addEventListener('keydown', (event) => {
		const pressed = event.key;
		if (pressed === 'Enter') {
			if (pending !== '')
				equals();
			else {
				ok();
				event.preventDefault();
				return;
			}
		}
		else if (pressed === 'Backspace')
			backspace();
		else if (pressed === 'Delete')
			reset(decimal('0'));
		else if (/^\d$/.test(pressed))
			digitKey(Number(pressed));
		else if (pressed === '.' || pressed === ',')
			point();
		else if (pressed in signs)
			operator(/** @type {keyof typeof signs} */ (pressed));
		else if (pressed === '=')
			equals();
		else
			return;
		event.preventDefault();
		show();
	});

	box.append(operation, display, keys);
	show();
	return box;
}

/** @param {number} part */
function pad(part) {
	return String(part).padStart(2, '0');
}

// AN EXACT DECIMAL — units over a power of ten, so a sum of tenths is a sum of tenths and not of the binary fractions
// nearest them. Enough of ibNumber for a calculator: add, multiply, divide cut at some places, and its shortest text.

/** @typedef {{units: bigint, scale: number}} Decimal the number units / 10^scale */

/**
 * A number read from its text; anything else is naught.
 * @param {string} spelled
 * @returns {Decimal}
 */
function decimal(spelled) {
	const parts = /^(-?)(\d*)(?:\.(\d*))?$/.exec(spelled.trim());
	if (parts === null)
		return { units: 0n, scale: 0 };
	const fraction = parts[3] ?? '';
	const units = BigInt(`${parts[2] || '0'}${fraction}`);
	return { units: parts[1] === '-' ? -units : units, scale: fraction.length };
}

/**
 * @param {Decimal} a
 * @param {number} scale not less than a's
 */
function unitsAt(a, scale) {
	return a.units * 10n ** BigInt(scale - a.scale);
}

/**
 * @param {Decimal} a
 * @param {Decimal} b
 * @returns {Decimal}
 */
function add(a, b) {
	const scale = Math.max(a.scale, b.scale);
	return { units: unitsAt(a, scale) + unitsAt(b, scale), scale };
}

/**
 * @param {Decimal} a
 * @param {Decimal} b
 * @returns {Decimal}
 */
function multiply(a, b) {
	return { units: a.units * b.units, scale: a.scale + b.scale };
}

/**
 * A quotient has no end in general (1 / 3): it is cut at the places given, the last one rounded half away from naught.
 * @param {Decimal} a
 * @param {Decimal} b not naught
 * @param {number} places
 * @returns {Decimal}
 */
function divide(a, b, places) {
	const tenfold = (a.units * 10n ** BigInt(b.scale + places + 1)) / (b.units * 10n ** BigInt(a.scale));
	return { units: halfAway(tenfold), scale: places };
}

/**
 * @param {Decimal} a
 * @param {number} places
 * @returns {Decimal}
 */
function round(a, places) {
	if (a.scale <= places)
		return a;
	return { units: halfAway(a.units / 10n ** BigInt(a.scale - places - 1)), scale: places };
}

/** A number of tenths, rounded half away from naught to whole units. @param {bigint} tenths */
function halfAway(tenths) {
	return (tenths + (tenths < 0n ? -5n : 5n)) / 10n;
}

/**
 * The shortest exact spelling: no trailing zeros after the point, no bare point, no "-0".
 * @param {Decimal} a
 */
function text(a) {
	const negative = a.units < 0n;
	const digits = (negative ? -a.units : a.units).toString().padStart(a.scale + 1, '0');
	const whole = digits.slice(0, digits.length - a.scale);
	const fraction = digits.slice(digits.length - a.scale).replace(/0+$/, '');
	const spelled = fraction === '' ? whole : `${whole}.${fraction}`;
	return negative && spelled !== '0' ? `-${spelled}` : spelled;
}
