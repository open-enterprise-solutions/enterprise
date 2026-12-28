// WHAT IS PRINTED ALONE — a sheet, a text: laid on the page by itself for the time of the print, and taken away after
// (window.css, `on-paper`) — asked by the page, or by the browser's own Print and its Ctrl+P. A view with nothing of the kind
// is printed as it stands on the screen.

/**
 * What goes on paper: its element, and its pages laid out once it stands in the document, its texts measurable.
 * @typedef {{element: HTMLElement, layOut?: () => void}} Printout
 */

/** @type {HTMLElement | null} what is on paper now */
let laid = null;

/** @param {Printout} printout */
function lay(printout) {
	takeAway();
	laid = printout.element;
	laid.classList.add('on-paper');
	document.body.append(laid);
	document.body.classList.add('printing');
	printout.layOut?.();
}

function takeAway() {
	laid?.remove();
	laid = null;
	document.body.classList.remove('printing');
}

/**
 * The browser's print dialog asked for a printout. Over once it is closed: the browser does not say whether it printed.
 * @param {Printout} printout
 */
export async function printAlone(printout) {
	// Its faces and its pictures come first: what comes with the dialog up is not printed.
	await document.fonts.ready;
	lay(printout);
	await Promise.all([...printout.element.querySelectorAll('img')].map((one) => one.decode().catch(() => {})));
	await new Promise((resolve) => {
		addEventListener('afterprint', resolve, { once: true });
		// After the frame is drawn: the dialog holds the page until it closes, where the browser has one that does.
		setTimeout(() => {
			print();
			resolve(undefined);
		}, 0);
	});
	takeAway();
}

/**
 * The browser's own Print over the window: the same printout the page would lay, laid as the browser starts.
 * @param {() => Printout | undefined} printoutOf
 */
export function layForBrowser(printoutOf) {
	addEventListener('beforeprint', () => {
		const printout = laid === null ? printoutOf() : undefined;
		if (printout !== undefined)
			lay(printout);
	});
	addEventListener('afterprint', takeAway);
}
