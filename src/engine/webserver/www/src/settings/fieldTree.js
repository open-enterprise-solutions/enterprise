// THE FIELDS A SETTING IS MADE OF, as the server describes them (the thin client's ibSettingsFieldTree): each by its
// name, its presentation, its type, its picture; a field reads as its whole path (Counterparty.Code). A reference
// field opens on the fields of what it points at — asked of the server the first time (the window's act, Expand
// with its Targets), which asks again with them (Expanded, and their References). One tree a window holds, shown in
// a pane beside every editor that takes a field from it — the form's table as a tree (rowsTable.js); a reference's fields
// come, every pane and every editor drawn again.

import { Picture } from '../protocol/pictures.js';
import { RowsTable } from '../table/rowsTable.js';
import { ViewMode } from '../table/table.js';

/** @typedef {import('../protocol/pictures.js').Pictures} Pictures */
/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */
/**
 * A field offered — and, once a reference is opened, the fields of what it points at under it.
 * A field's `type` is its type whole, as the server described it — what a cell of several types puts back to the server
 * to be chosen by (the thin client's ChooseValue); `types` — the class ids in it.
 * @typedef {{name: string, path: string, presentation: string, title: string, id: number, picture: string,
 *   type: ProtocolNode | undefined, types: string[], children: Field[] | null}} Field
 */

// The primitive types a value is typed in for (their class ids, as the wire names them).
export const Type = Object.freeze({
	Boolean: '134625395325936544', Number: '104754294576172486', Date: '95855587264049108', String: '125750747597698322',
	ValueList: '194587978813636349',
});
// A date no one set, as the wire reads it (packet.js, dateText) — and takes it back, as the calendar sends one.
export const emptyDate = '0001-01-01 00:00:00';

export class SettingsFieldTree {
	/**
	 * @param {Pictures} pictures
	 * @param {ProtocolNode} request the window's question: its Fields and References
	 * @param {(field: Field, targets: number[]) => void} expand asks the server for a reference's fields
	 */
	constructor(pictures, request, expand) {
		this.pictures = pictures;
		this.expand = expand;
		/** @type {Map<string, ProtocolNode>} a reference type → what it points at (Targets) and its empty value */
		this.references = new Map();
		this.takeReferences(request.References);
		/** @type {Field[]} */
		this.fields = this.fieldsOf(request.Fields, null);
		/** @type {Set<string>} the paths a report sums, in small letters — a field of theirs wears the resource's picture */
		this.resources = new Set();
		/** @type {Field | null} the field taken in the panes */
		this.taken = null;
		/** @type {Field | null} the field being dragged out of a pane */
		this.dragged = null;
		/** @type {Map<HTMLElement, RowsTable>} the panes and their tables */
		this.panes = new Map();
		/** @type {(() => void)[]} what is drawn again with them — the editors' lines, which name the fields */
		this.listeners = [];
	}

	/** @param {ProtocolNode | undefined} references */
	takeReferences(references) {
		for (const one of references?.NodeChildren ?? [])
			this.references.set(String(one.Type), one);
	}

	/**
	 * @param {ProtocolNode | undefined} fields as the server describes them
	 * @param {Field | null} parent
	 * @returns {Field[]}
	 */
	fieldsOf(fields, parent) {
		return (fields?.NodeChildren ?? []).filter((one) => one.Available !== false).map((one) => {
			const name = String(one.Name ?? '');
			const presentation = String(one.Presentation || name);
			return {
				name,
				path: parent !== null ? `${parent.path}.${name}` : name,
				// Its own line in the tree reads as itself — a presentation may hold a dot of its own («Unit, abbr.»).
				presentation,
				// A field reads as its whole path — which of two it is, a value reached through a reference shows.
				title: parent !== null ? `${parent.title}.${presentation}` : presentation,
				id: Number(one.Id ?? -1),
				picture: one.Picture,
				type: one.Type,
				types: (one.Type?.Types ?? []).map((/** @type {any} */ type) => String(type.TypeId)),
				children: null,
			};
		});
	}

	/** @param {Field} field */
	isReference(field) {
		return field.types.some((type) => this.references.has(type));
	}

	/** Every field known — those opened with them — in the order shown. */
	allFields() {
		/** @type {Field[]} */
		const all = [];
		const walk = (/** @type {Field[]} */ fields) => {
			for (const field of fields) {
				all.push(field);
				if (field.children !== null)
					walk(field.children);
			}
		};
		walk(this.fields);
		return all;
	}

	/** @param {string} path */
	fieldAt(path) {
		return this.allFields().find((field) => field.path === path);
	}

	/**
	 * How a field reads, by its path: its title when it is known, else the text it was set with, else the path.
	 * @param {string} path
	 * @param {string} [text]
	 */
	titleOf(path, text = '') {
		return this.fieldAt(path)?.title ?? (text || path);
	}

	/**
	 * A type's own empty, packed — False, 0, an empty text, an empty date, the empty reference of the kind (the thin
	 * client's AdjustValue); none for a type it does not know.
	 * @param {string} type
	 * @returns {object | undefined}
	 */
	emptyOf(type) {
		if (this.references.has(type)) {
			const { Presentation: _, ...reference } = this.references.get(type)?.Value ?? {};
			return reference;
		}
		const empty = /** @type {Record<string, any>} */ ({
			[Type.Boolean]: false, [Type.Number]: 0, [Type.String]: '', [Type.Date]: emptyDate,
		})[type];
		return empty !== undefined ? { t: type, v: empty } : undefined;
	}

	/**
	 * The server's answer to Expand: the field's own fields, and what their references point at.
	 * @param {Field} field
	 * @param {ProtocolNode} request asked again with Expanded and References
	 */
	opened(field, request) {
		this.takeReferences(request.References);
		field.children = this.fieldsOf(request.Expanded, field);
		this.pictures.fetchFor(request).catch(() => {}).then(() => this.draw());
	}

	/**
	 * A pane of the fields: a double click takes a field in, and so does one dragged out onto a page's lines (the thin client's
	 * same-process drag: what moved is what the tree remembers). A reference is opened on the fields of what it points at,
	 * asked of the server the first time.
	 * @param {(field: Field, open: () => void) => void} pick `open` — the reference opened, or closed, in the pane
	 * @param {string} [path] the field the cursor comes up on
	 */
	pane(pick, path) {
		const pane = document.createElement('div');
		pane.className = 'table-holder';
		const table = new RowsTable(pane, this.pictures, [['', 100]], { view: ViewMode.Tree, lines: false,
			take: (row) => { this.taken = row.key; },
			activate: (row) => pick(row.key, () => table.toggle(row)),
			expand: (row) => {
				if (row.key.children === null)
					this.expand(row.key, [...new Set(row.key.types.flatMap((/** @type {string} */ type) => this.references.get(type)?.Targets ?? []))]);
			},
			drag: (row) => { this.dragged = row?.key ?? null; } });
		this.panes.set(pane, table);
		if (path !== undefined)
			this.taken = this.fieldAt(path) ?? this.fields[0] ?? null;
		table.show(this.rows(), path !== undefined ? this.taken : undefined);
		return pane;
	}

	/** A pane let go with its window. @param {HTMLElement} pane */
	removePane(pane) {
		this.panes.delete(pane);
	}

	/**
	 * The fields as a pane's table shows them, a reference a folder of those of what it points at.
	 * @param {Field[]} [fields]
	 * @returns {import('../table/rowsTable.js').TableRow[]}
	 */
	rows(fields = this.fields) {
		return fields.map((field) => ({ key: field, cells: [field.presentation],
			// …one named with no drawing behind it, a predefined field's, wears a plain field's
			picture: this.resources.has(field.path.toLowerCase()) ? Picture.Resource
				: this.pictures.url(field.picture) !== '' ? field.picture : Picture.Value,
			rows: this.isReference(field) ? this.rows(field.children ?? []) : undefined }));
	}

	/** @param {() => void} listener drawn again with the panes */
	listen(listener) {
		this.listeners.push(listener);
	}

	/** Every pane drawn again, and what listens. */
	draw() {
		for (const table of this.panes.values())
			table.show(this.rows());
		for (const listener of this.listeners)
			listener();
	}
}
