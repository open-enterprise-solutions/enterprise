// THE FIELDS OF THE PAGE'S OWN WINDOWS — a number, a choice, a box to tick, the word beside one: the browser's, dressed by
// window.css.

/**
 * @param {number} min
 * @param {number} max
 * @param {number} [value]
 */
export function numberInput(min, max, value) {
	const input = document.createElement('input');
	input.type = 'number';
	input.min = String(min);
	input.max = String(max);
	if (value !== undefined)
		input.value = String(value);
	return input;
}

/**
 * A number field's value, whole and within its bounds.
 * @param {HTMLInputElement} input
 */
export function numberOf(input) {
	return Math.max(Number(input.min), Math.min(Number(input.max), Math.trunc(Number(input.value) || 0)));
}

/**
 * @param {string[]} captions
 * @param {number} [selected]
 */
export function choice(captions, selected = 0) {
	const select = document.createElement('select');
	for (const text of captions)
		select.append(new Option(text));
	select.selectedIndex = selected;
	return select;
}

export function checkBox() {
	const input = document.createElement('input');
	input.type = 'checkbox';
	return input;
}

/** @param {string} text */
export function caption(text) {
	const element = document.createElement('span');
	element.textContent = text;
	return element;
}
