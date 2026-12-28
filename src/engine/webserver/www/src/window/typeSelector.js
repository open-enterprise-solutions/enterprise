// A TYPE DESCRIPTION EDITED — the types a value may hold and their qualifiers, as the thin client's type picker
// (ibShowTypeSelector, frmclient/win/dlgs/typeSelector.cpp): the types offered, each ticked or not — one, or several once
// Composite data type is ticked; under them the qualifiers of the type last pressed: a string's length (0 — no limit) and
// whether a shorter one is padded to it, a number's length, scale and sign, a date's fraction. The offer is the server's
// (Classes: Type — the class id, Name, Picture), in its order.
//
// THE REFERENCES UNDER THEIR FAMILY, as the thin's tree sorts them, by the id itself: a type of no metaobject — a
// primitive, a family (`CatalogRef`) — stands at the root, and a family is a type and a heading at once, its members
// below it; a reference whose family is not offered goes under a plain heading of the family's name where the server
// named it, at the root otherwise.
//
// The description travels in its stored form (ibTypeDescriptionMemory): Types — [{TypeId}], the class id as text (a
// 64-bit id is no JSON number); Precision, Scale, NonNegative; DateFraction (0 date, 1 date and time, 2 time); Length
// (0 — no limit), AllowedLength (0 variable, 1 fixed).

import { _ } from '../localization.js';
import { Type } from '../settings/fieldTree.js';
import { RowsTable } from '../table/rowsTable.js';
import { ViewMode } from '../table/table.js';
import { caption, checkBox, choice, numberInput, numberOf } from './inputs.js';

// The most a string's length and a number's digits may say (MAX_LENGTH_STRING, MAX_PRECISION_NUMBER — core/core.h), and
// the length a string takes back when its no-limit check goes off (ibQualifierString's).
const maxLength = 1024;
const maxPrecision = 32;
const defaultLength = 10;

// A class id read as the core reads it (core/clsid.h): the high byte its code — a static kind its own, below 0x10; a
// metaobject's value — a reference, an object… — the code of its kind and its metaclass, from 0x10 up to 0xF8, each kind
// a block of them, the references' 0x10–0x1F. Its application's metaId (the package and the metaId it counts) the low 56
// bits, ANY (0) in a family's.
const appMetaIdMask = 0xFFFFFFFFFFFFFFn;
/** @param {string} id */
const codeOf = (id) => Number(BigInt(id) >> 56n);
/** @param {string} id */
const isMetaValue = (id) => codeOf(id) >= 0x10 && codeOf(id) < 0xF8;
/** @param {string} id */
const isAny = (id) => isMetaValue(id) && (BigInt(id) & appMetaIdMask) === 0n;
/** @param {string} id */
const familyOf = (id) => String(BigInt(id) & ~appMetaIdMask);
/** @param {string} id */
const isReference = (id) => codeOf(id) >= 0x10 && codeOf(id) < 0x20;

/**
 * @param {Record<string, any>} stored the description now
 * @param {Record<string, any>[]} classes the types offered — Type, Name, Picture
 * @param {import('../protocol/pictures.js').Pictures} pictures
 * @returns {{element: HTMLElement, edited: () => Record<string, any>}}
 */
export function typeEditor(stored, classes, pictures) {
	const held = new Set((stored.Types ?? []).map((/** @type {any} */ one) => String(one.TypeId ?? '')));
	const named = new Map(classes.map((one) => [String(one.Type), one]));

	const element = document.createElement('div');
	element.className = 'type-selector';

	const composite = labelled(checkBox(), _('Composite data type'));
	composite.input.checked = held.size > 1;

	const holder = document.createElement('div');
	holder.className = 'table-holder';
	const list = new RowsTable(holder, pictures, [['', 56, true], ['', 240]],
		{ view: ViewMode.Tree, lines: false, take: (row) => show(row.key) });

	/** the types offered, in the server's order */
	const offered = classes.map((one) => String(one.Type));
	/** One type, unless several are allowed: the one ticked now is the one held. @param {string} id @param {boolean} checked */
	const tick = (id, checked) => {
		if (checked && !composite.input.checked)
			held.clear();
		if (checked)
			held.add(id);
		else
			held.delete(id);
		draw();
	};
	const draw = () => {
		/** @type {import('../table/rowsTable.js').TableRow[]} */
		const rows = [];
		/** @type {Map<string, import('../table/rowsTable.js').TableRow>} a family's row: its members go under it */
		const families = new Map();
		for (const one of classes) {
			const id = String(one.Type);
			/** @type {import('../table/rowsTable.js').TableRow} */
			const row = { key: id, picture: one.Picture, open: true,
				cells: [{ checked: held.has(id), write: (checked) => tick(id, checked) }, one.Name ?? ''] };
			if (!isMetaValue(id) || isAny(id)) {
				families.set(id, row);
				rows.push(row);
				continue;
			}
			const family = familyOf(id);
			const familyNamed = named.get(family);
			if (!families.has(family) && isReference(id) && familyNamed !== undefined) {
				const heading = { key: family, picture: one.Picture, open: true, cells: ['', familyNamed.Name ?? ''] };
				families.set(family, heading);
				rows.push(heading);
			}
			const over = families.get(family);
			if (over !== undefined)
				(over.rows ??= []).push(row);
			else
				rows.push(row);
		}
		list.show(rows);
	};
	draw();

	composite.input.addEventListener('change', () => {
		// Several no longer allowed: the first ticked is the one kept, as the thin takes it.
		if (composite.input.checked)
			return;
		const first = offered.find((id) => held.has(id));
		held.clear();
		if (first !== undefined)
			held.add(first);
		draw();
	});

	const length = numberInput(0, maxLength, stored.Length ?? defaultLength);
	const allowedLength = choice([_('Variable'), _('Fixed')], stored.AllowedLength ?? 0);
	const unlimited = labelled(checkBox(), _('Unlimited'));
	let lastLength = Number(stored.Length ?? 0) > 0 ? Number(stored.Length) : defaultLength;
	/** @param {boolean} noLimit */
	const holdUnlimited = (noLimit) => {
		unlimited.input.checked = noLimit;
		length.disabled = noLimit;
		allowedLength.disabled = noLimit;
	};
	holdUnlimited(Number(stored.Length ?? 0) === 0);
	length.addEventListener('change', () => {
		const value = numberOf(length);
		if (value > 0)
			lastLength = value;
		else
			allowedLength.selectedIndex = 0;
		holdUnlimited(value === 0);
	});
	unlimited.input.addEventListener('change', () => {
		const noLimit = unlimited.input.checked;
		length.value = String(noLimit ? 0 : lastLength);
		if (noLimit)
			allowedLength.selectedIndex = 0;
		holdUnlimited(noLimit);
	});

	const precision = numberInput(0, maxPrecision, stored.Precision ?? 10);
	const scale = numberInput(0, maxPrecision, stored.Scale ?? 0);
	const nonNegative = labelled(checkBox(), _('Non-negative'));
	nonNegative.input.checked = stored.NonNegative === true;
	// The scale never passes the length — the description's own rule (ibQualifierNumber::ScaleWithin): a length made
	// shorter takes the scale down with it, a scale beyond the length stops at it.
	const keepScale = () => {
		const digits = numberOf(precision);
		if (digits > 0 && numberOf(scale) > digits)
			scale.value = String(digits);
	};
	precision.addEventListener('change', keepScale);
	scale.addEventListener('change', keepScale);

	const fraction = choice([_('Date'), _('Date and time'), _('Time')], stored.DateFraction ?? 0);

	const stringLine = line(caption(_('Length:')), length, allowedLength, unlimited.label);
	const numberLine = line(caption(_('Length:')), precision, caption(_('Scale:')), scale, nonNegative.label);
	const dateLine = line(caption(_('Date format:')), fraction);

	// Only the qualifiers of the type last pressed are shown — the thin's rule: a reference has none of them.
	/** @param {string | undefined} id */
	const show = (id) => {
		stringLine.hidden = id !== Type.String;
		numberLine.hidden = id !== Type.Number;
		dateLine.hidden = id !== Type.Date;
	};
	show(offered.find((id) => held.has(id)));

	element.append(composite.label, holder, stringLine, numberLine, dateLine);
	return {
		element,
		edited: () => {
			const noLimit = unlimited.input.checked || numberOf(length) === 0;
			return {
				Types: offered.filter((id) => held.has(id)).map((id) => ({ TypeId: id })),
				Precision: numberOf(precision),
				Scale: numberOf(scale),
				NonNegative: nonNegative.input.checked,
				DateFraction: fraction.selectedIndex,
				Length: noLimit ? 0 : numberOf(length),
				AllowedLength: noLimit ? 0 : allowedLength.selectedIndex,
			};
		},
	};
}

/** @param {...(Node | string)} content */
function line(...content) {
	const element = document.createElement('div');
	element.className = 'type-selector-line';
	element.append(...content);
	return element;
}

/**
 * @param {HTMLInputElement} input
 * @param {string} text
 */
function labelled(input, text) {
	const label = document.createElement('label');
	label.append(input, text);
	return { label, input };
}
