// THE PICTURES — named by their id everywhere (a backend picture's number, an application picture's guid), never
// carried in an answer. The page asks for every id an answer names in one `picture` call before it draws it, and keeps
// them for the session: an id that has none is kept too, so it is not asked again (docs/public/client-protocol.md). An
// engine's picture comes as its drawing, an SVG's text, which the browser draws at whatever size the page shows it; an
// application's as its PNG. A picture with no id of its own (a file's) is its bytes themselves, in the field that names
// it: drawn as they are.

/** @typedef {import('./session.js').Session} Session */

// THE ENGINE'S STOCK PICTURES, BY THEIR IDS — the core's (core/picturePredefined.h, picture_to_clsid of their keys), as
// the wire says them; fixed, listed in docs/public/client-protocol.md. The page's own File, Edit and toolbar are drawn
// with them, as the thin client's with wx's stock ids, which the core answers.
export const Picture = Object.freeze({
	New: '645455583498007629', Open: '579522350370119469', CloseForm: '578857960503685103',
	Save: '639324940303605204', SaveAs: '607107136740286132', Print: '645234176492903564', Quit: '633285250358207106',
	Undo: '647948470173557467', Redo: '621101660022122845', Cut: '618972745364732263',
	ClipboardCopy: '644734463845928663', Paste: '620234044208301452', Delete: '600229403872771988',
	Find: '623288159307697294', User: '648010042577591598', Message: '618628109576914808',
	// …a sheet's own tools
	MergeCells: '596578174774574843', ShowCells: '635720699616508042', ShowHeaders: '600558066599937652', Freeze: '594670353952316222',
	// …what the settings windows' tools and tabs wear, as the thin client's
	Folder: '608023497926863201', ListView: '647982456668080016', File: '621525642168053511', GoDirUp: '624911103543382491',
	MoveUp: '580464331787922412', MoveDown: '638193090289842971',
	Filter: '633899338782397502', Sort: '640880749445706509', Grouping: '623175413002468635', Parameters: '578107799852808535',
	SelectedFields: '605978993548429283', FormatConstructor: '588334168269291107', Advanced: '642406480252963255',
	// …a field of theirs with no picture of its own, and one a report sums
	Value: '641393234826830222', Resource: '619445805232706145',
	// …and a field's buttons, as every client draws them (textEditor.js)
	SelectButton: '617745967297002885', OpenButton: '633805067821305535', ClearButton: '630791783177183604',
});

export class Pictures {
	/** @param {Session} session */
	constructor(session) {
		this.session = session;
		/** @type {Map<string, string>} id → the picture's URL, or '' when there is none of that id */
		this.known = new Map();
		/** @type {WeakMap<Uint8Array, string>} a field's picture → its URL, made once */
		this.given = new WeakMap();
	}

	/**
	 * The picture as an image to put beside a caption; '' — there is none of that id, or it has not come.
	 * @param {string} id
	 */
	image(id) {
		const url = this.url(id);
		if (!url)
			return '';
		const image = document.createElement('img');
		image.src = url;
		image.alt = '';
		return image;
	}

	/**
	 * Every id named in the node and under it (its Picture, Icon and …Picture fields), asked for at once.
	 * @param {any} node
	 */
	async fetchFor(node) {
		const wanted = new Set();
		collect(node, wanted);
		for (const id of this.known.keys())
			wanted.delete(id);
		if (wanted.size === 0)
			return;
		const answer = await this.session.call('picture', { Pictures: [...wanted] });
		for (const one of answer.Pictures?.NodeChildren ?? answer.Pictures ?? [])
			this.known.set(String(one.Id), urlOf(one.Picture));
		for (const id of wanted) {
			if (!this.known.has(id))
				this.known.set(id, '');
		}
	}

	/**
	 * The picture's URL to draw, '' when there is none or it has not come — a field's value: its id, or its bytes.
	 * @param {string | number | Uint8Array | undefined} picture
	 */
	url(picture) {
		if (picture instanceof Uint8Array) {
			let url = this.given.get(picture);
			if (url === undefined) {
				url = urlOf(picture);
				this.given.set(picture, url);
			}
			return url;
		}
		return picture === undefined || picture === null || picture === '' ? '' : this.known.get(String(picture)) ?? '';
	}
}

/**
 * A picture's bytes as a URL to draw — '' when there are none. The bytes say what they are, as the engine's ibPicture
 * reads them: an SVG's text begins with `<` (spaces aside), anything else is a PNG.
 * @param {unknown} bytes
 */
function urlOf(bytes) {
	if (!(bytes instanceof Uint8Array) || bytes.length === 0)
		return '';
	let at = 0;
	while (at < bytes.length && (bytes[at] === 0x20 || bytes[at] === 0x09 || bytes[at] === 0x0d || bytes[at] === 0x0a))
		++at;
	const type = bytes[at] === 0x3c ? 'image/svg+xml' : 'image/png';
	return URL.createObjectURL(new Blob([bytes], { type }));
}

/**
 * @param {any} node
 * @param {Set<string>} into
 */
function collect(node, into) {
	if (Array.isArray(node)) {
		for (const one of node)
			collect(one, into);
		return;
	}
	if (node === null || typeof node !== 'object' || node instanceof Uint8Array)
		return;
	for (const [name, value] of Object.entries(node)) {
		if ((name === 'Icon' || name.endsWith('Picture')) && (typeof value === 'string' || typeof value === 'number')) {
			if (value !== '' && value !== 0 && value !== '0')
				into.add(String(value));
		}
		else if (typeof value === 'object')
			collect(value, into);
	}
}
