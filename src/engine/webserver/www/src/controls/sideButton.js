// A BUTTON INSIDE A FIELD, at its end: a field's own Select, Open and Clear, the lens of a bar's search. Its picture is drawn,
// not a character of a font, as large as the line is tall (form.css, .side-button).

/**
 * @param {string} url its picture's
 * @param {string} title
 * @param {() => void} press
 */
export function sideButton(url, title, press) {
	const button = document.createElement('button');
	button.type = 'button';
	button.slot = 'end';
	button.className = 'side-button';
	if (url) {
		const image = document.createElement('img');
		image.src = url;
		image.alt = '';
		button.append(image);
	}
	button.title = title;
	button.setAttribute('aria-label', title);
	// The focus stays where it is: a blur here would commit the field beside the button, and the two would race
	// for one value.
	button.addEventListener('mousedown', (event) => event.preventDefault());
	button.addEventListener('click', press);
	return button;
}
