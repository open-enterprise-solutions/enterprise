// A REPORT'S SETTINGS — what its reader sets (the server's question ComposerSettings, the thin client's
// ibDialogComposerSettings on the reader's road): the STRUCTURE as a tree — the report, its outputs (a table's two
// axes, Rows and Columns), the groupings on them, each inside the one before — and the settings of
// the line taken under it: the parameters the author left for the reader (the report's own), what the grouping
// groups by (a level's), the fields shown, the filter, the sort, the conditional appearance, the other settings. A
// setting of the report reaches every output; a level's is its own. The setting goes back whole — the structure is
// part of it — with the reader's parameter values as its own lines (Name, Value).
//
// The node format (core/description/compositionDescription.cpp): Settings {SelectedFields, Filter, Order, Group,
// ConditionalAppearance, OutputParameters, Structure {CompositionOutput: Use, Name, OutputKind (0 grouping, 1 table),
// Selected, Filter, Order, ConditionalAppearance, OutputParameters, Rows / Columns {CompositionLevel: Use, LevelKind
// (0 grouping, 1 detail records), Group, Selected, Filter, Order, ConditionalAppearance, OutputParameters, Children
// {…}}}, CompositionParameter children: Name, Expression, Value}. Use — absent or 1 on, 0 off: kept, not output.

import { _, language } from '../localization.js';
import { readingOf } from '../properties/translate.js';
import { Picture } from '../protocol/pictures.js';
import { ConditionalAppearanceEditor } from '../settings/conditionalAppearanceEditor.js';
import { Type } from '../settings/fieldTree.js';
import { FilterEditor } from '../settings/filterEditor.js';
import { GroupEditor, SelectedFieldsEditor, SortEditor } from '../settings/lineEditor.js';
import { OutputParametersEditor } from '../settings/outputParametersEditor.js';
import { SettingsEditor, lineTools, moveIn, toolBar } from '../settings/settingsEditor.js';
import { SettingsWindow, editWindow, tabGroup, withoutEmpty } from '../settings/settingsWindow.js';
import { RowsTable } from '../table/rowsTable.js';
import { ViewMode } from '../table/table.js';
import { split } from './sash.js';

/** @typedef {import('./questions.js').Questions} Questions */
/** @typedef {import('../protocol/patch.js').ProtocolNode} ProtocolNode */
/** @typedef {import('../settings/settingsEditor.js').Choose} Choose */
/** @typedef {import('../settings/fieldTree.js').SettingsFieldTree} SettingsFieldTree */
/**
 * A line of the structure: what it is, what it is known by, the node it edits, the run it stands in (moved and deleted
 * there), the output it belongs to, the lines under it.
 * @typedef {{kind: 'report' | 'output' | 'axis' | 'level', key: any, node: any, lines: any[] | null, output: any,
 *   axis?: string, under: StructureLine[]}} StructureLine
 */

// What an output is (ibCompositionOutputKind), and what a level is (ibCompositionLevelKind).
const OutputKind = Object.freeze({ Grouping: 0, Table: 1 });
const LevelKind = Object.freeze({ Grouping: 0, Details: 1 });

// The least the sash leaves the structure and the settings under it, the thin client's.
const paneAtLeast = 90;

export class ComposerSettings extends SettingsWindow {
	/**
	 * @param {Questions} questions what it is asked through
	 * @param {ProtocolNode} request
	 */
	constructor(questions, request) {
		super(questions, request);
		const composition = request.Composition ?? {};
		titleFields(this.fields, composition);
		this.fields.resources = new Set((composition.NodeChildren ?? []).filter((/** @type {any} */ one) => one.NodeType === 'CompositionResource')
			.map((/** @type {any} */ one) => String(one.Path ?? '').toLowerCase()));
		const choose = this.choose.bind(this);
		/** @type {ProtocolNode[]} the parameters the author left for the reader */
		this.declared = (composition.NodeChildren ?? [])
			.filter((/** @type {any} */ one) => one.NodeType === 'CompositionParameter' && Number(one.ForUser) === 1);
		this.parameters = new ParametersEditor(this.fields, choose);
		this.grouping = new GroupEditor(this.fields, () => this.groupingChanged());
		/** a grouping being made, in the window it is composed in before it is added */
		this.groupingForm = new GroupEditor(this.fields);
		this.selected = new SelectedFieldsEditor(this.fields);
		this.filter = new FilterEditor(this.fields, choose);
		this.sort = new SortEditor(this.fields);
		this.appearance = new ConditionalAppearanceEditor(this.fields, choose);
		this.outputParameters = new OutputParametersEditor(this.fields);
		/** @type {StructureLine} the line taken — its settings are under the structure */
		this.taken = this.structure();
		/** @type {string | undefined} the page on show — kept as another line is taken, where that line has it */
		this.page = undefined;
		/** @type {string[]} the pages the line taken has */
		this.pageNames = [];
		this.holder = document.createElement('div');
		this.holder.className = 'table-holder';
		this.list = new RowsTable(this.holder, this.fields.pictures, [[_('Use'), 130, true], [_('Structure'), 220], [_('Field'), 260]],
			{ view: ViewMode.Tree, take: (row) => this.take(row.line) });
		this.header = document.createElement('div');
		this.header.className = 'settings-header';
		this.pages = document.createElement('div');
		this.pages.className = 'settings-node';
		this.tools = this.fileButtons();
		this.open(_('Data composer settings'), 'composer-settings');
		this.take(this.taken);
	}

	content() {
		const structure = document.createElement('div');
		structure.className = 'settings-structure';
		const [, remove, separator, up, down] = lineTools(() => {}, () => this.removeNode(), (step) => this.moveNode(step));
		structure.append(toolBar([{ picture: Picture.New, help: _('Add grouping'), press: () => this.addGrouping() },
			{ picture: Picture.ListView, help: _('Add table (rows and columns)'), press: () => this.addTable() }, remove, separator,
			up, down], this.fields.pictures), this.holder);
		const settings = document.createElement('div');
		settings.className = 'settings-node-side';
		settings.append(this.header, this.pages);
		const main = document.createElement('div');
		main.className = 'settings-composer';
		main.append(...split([structure, settings], 'vertical', paneAtLeast));
		return main;
	}

	/** The setting as edited — an empty part of any node taken away: absence reads back as the storey above. */
	written() {
		const settings = structuredClone(this.settings);
		const parts = ['Filter', 'Order', 'ConditionalAppearance', 'OutputParameters'];
		withoutEmpty(settings, ['SelectedFields', 'Group', ...parts]);
		const levels = (/** @type {any} */ axis) => {
			for (const level of axis?.NodeChildren ?? []) {
				withoutEmpty(level, ['Selected', 'Group', ...parts]);
				levels(level.Children);
				withoutEmpty(level, ['Children']);
			}
		};
		for (const output of settings.Structure?.NodeChildren ?? []) {
			withoutEmpty(output, ['Selected', ...parts]);
			levels(output.Rows);
			levels(output.Columns);
			withoutEmpty(output, ['Rows', 'Columns']);
		}
		withoutEmpty(settings, ['Structure']);
		return settings;
	}

	// ---- the structure -------------------------------------------------------------------------------------------

	/** @returns {any[]} the outputs, the node made when there is none */
	outputs() {
		return ((this.settings.Structure ??= {}).NodeChildren ??= []);
	}

	/**
	 * The structure as its tree: the report, its outputs, a table's axes, the levels. An axis is a LADDER — a level contains
	 * the next one, so the run reads on screen as the nesting it is (the thin client's tree).
	 * @returns {StructureLine} the report's
	 */
	structure() {
		/** @returns {StructureLine[]} */
		const ladder = (/** @type {any[]} */ run, /** @type {any} */ output, at = 0) => at < run.length
			? [{ kind: 'level', key: run[at], node: run[at], lines: run, output, under: ladder(run, output, at + 1) }] : [];
		const outputs = this.outputs();
		return { kind: 'report', key: this.settings, node: this.settings, lines: null, output: null, under: outputs.map((output) => ({
			kind: 'output', key: output, node: output, lines: outputs, output,
			under: Number(output.OutputKind) === OutputKind.Table
				? ['Rows', 'Columns'].map((axis) => ({ kind: 'axis', key: output[axis] ??= {}, node: output, lines: null, output, axis,
					under: ladder(output[axis].NodeChildren ??= [], output) }))
				: ladder((output.Rows ??= {}).NodeChildren ??= [], output) })) };
	}

	/** Every line of the structure, in the order shown. */
	lines() {
		/** @returns {StructureLine[]} */
		const run = (/** @type {StructureLine} */ line) => [line, ...line.under.flatMap(run)];
		return run(this.structure());
	}

	/** The structure drawn, the cursor on the line taken. */
	drawStructure() {
		/** @returns {import('../table/rowsTable.js').TableRow} */
		const row = (/** @type {StructureLine} */ line) => ({ key: line.key, line, open: true, cells: this.cells(line),
			rows: line.under.length > 0 ? line.under.map(row) : undefined });
		this.list.show([row(this.structure())], this.taken.key);
	}

	/**
	 * A line's cells, the thin client's: THE TICK an output and a level carry (Use — absent or 1 on, 0 off): unticked, it
	 * stays and is not output, a level with everything under it; what it is; the fields a level groups by, composed in the
	 * window its … opens.
	 * @param {StructureLine} line
	 * @returns {(string | import('../table/rowsTable.js').TableCell)[]}
	 */
	cells(line) {
		const level = line.kind === 'level';
		const use = {
			checked: line.node.Use !== 0,
			write: (/** @type {boolean} */ checked) => {
				line.node.Use = checked ? 1 : 0;
				this.drawStructure();
			},
		};
		return [level || line.kind === 'output' ? use : '', { text: this.nameOf(line), grey: !level },
			level ? { text: this.fieldsOf(line.node), choose: () => this.editGrouping(line) } : ''];
	}

	/**
	 * What a line of the structure is: the report; an output, by what it is and its name; an axis; a grouping, or the detail
	 * records.
	 * @param {StructureLine} line
	 */
	nameOf(line) {
		switch (line.kind) {
		case 'report':
			return _('Report');
		case 'output': {
			const kind = Number(line.node.OutputKind) === OutputKind.Table ? _('Table') : _('Output');
			return line.node.Name ? `${kind} - ${line.node.Name}` : kind;
		}
		case 'axis':
			return line.axis === 'Columns' ? _('Columns') : _('Rows');
		default:
			return (line.node.Group?.NodeChildren?.length ?? 0) > 0 ? _('Grouping') : _('Detail records');
		}
	}

	/** Every field a level groups by. @param {any} level */
	fieldsOf(level) {
		return (level.Group?.NodeChildren ?? []).map((/** @type {any} */ one) => this.fields.titleOf(String(one.Field ?? ''))).join(', ');
	}

	/** What the settings under the structure are of, and what they reach. */
	drawHeader() {
		const line = this.taken;
		const fields = line.kind === 'level' ? this.fieldsOf(line.node) : '';
		this.header.textContent = `${_('Settings of')}: ${this.nameOf(line)}${fields !== '' ? `: ${fields}` : ''}  `
			+ (line.kind === 'level' ? _('(this grouping only)') : line.kind === 'report' ? _('(applies to every output)') : '');
	}

	/**
	 * A line taken: its settings under the structure, over them what they reach.
	 * @param {StructureLine} line
	 */
	take(line) {
		this.taken = line;
		this.drawStructure();
		const node = line.node;
		const onLevel = line.kind === 'level';
		this.drawHeader();
		const picture = (/** @type {string} */ id) => this.questions.pictures.url(id);
		/** @type {[string, string, HTMLElement, string?][]} */
		const pages = [];
		if (line.kind === 'report' && this.declared.length > 0) {
			this.parameters.show(this.declared, this.settings);
			pages.push(['parameters', _('Parameters'), this.parameters.element, picture(Picture.Parameters)]);
		}
		if (onLevel) {
			this.grouping.show((node.Group ??= {}).NodeChildren ??= []);
			pages.push(['grouping', _('Grouping'), this.grouping.element, picture(Picture.Grouping)]);
		}
		// An axis holds levels and nothing else: it has no settings of its own.
		if (line.kind !== 'axis') {
			const selected = line.kind === 'report' ? 'SelectedFields' : 'Selected';
			this.selected.show((node[selected] ??= {}).NodeChildren ??= []);
			this.filter.show(node.Filter ??= { Kind: 0, NodeChildren: [] });
			this.sort.show((node.Order ??= {}).NodeChildren ??= []);
			this.appearance.show(node.ConditionalAppearance ??= { NodeChildren: [] });
			// The report's own lists its heading too; a storey under it, the theme alone.
			this.outputParameters.show(node.OutputParameters ??= { NodeChildren: [] }, line.kind === 'report');
			pages.push(['selected', _('Selected fields'), this.selected.element, picture(Picture.SelectedFields)],
				['filter', _('Filter'), this.filter.element, picture(Picture.Filter)],
				['sort', _('Sort'), this.sort.element, picture(Picture.Sort)],
				['appearance', _('Conditional appearance'), this.appearance.element, picture(Picture.FormatConstructor)],
				['output', _('Other settings'), this.outputParameters.element, picture(Picture.Advanced)]);
		}
		// The page on show stays where the line has it; one a line alone has - the report's parameters, a grouping's fields -
		// opens as it comes (the thin client's SyncParameterPage, SyncGroupingPage).
		const names = pages.map(([name]) => name);
		const come = names.find((name) => (name === 'parameters' || name === 'grouping') && !this.pageNames.includes(name));
		this.page = come ?? (names.includes(this.page ?? '') ? this.page : names[0]);
		this.pageNames = names;
		if (names.length === 0) {
			this.pages.replaceChildren();
			return;
		}
		const group = tabGroup(pages, this.page);
		group.addEventListener('wa-tab-show', (/** @type {any} */ event) => {
			this.page = event.detail?.name ?? this.page;
		});
		this.pages.replaceChildren(group);
	}

	/** What the grouping groups by changed: the level is the detail records while it groups by nothing. */
	groupingChanged() {
		if (this.taken.kind !== 'level')
			return;
		setGrouping(this.taken.node, this.taken.node.Group?.NodeChildren ?? []);
		this.drawStructure();
		this.drawHeader();
	}

	/**
	 * What a grouping groups by, composed in a window of its own (the thin client's grouping form): the fields welded into its
	 * one heading, each with its unfold — none is an answer too, the detail records, a node all the same. Cancelled — null.
	 * @param {any[]} lines
	 * @returns {Promise<any[] | null>}
	 */
	async composeGrouping(lines) {
		const composed = structuredClone(lines);
		this.groupingForm.show(composed);
		return await editWindow(_('Grouping'), 'grouping-window', this.groupingForm.element) ? composed : null;
	}

	/** A level's fields composed anew; its settings stay its own. @param {StructureLine} line */
	async editGrouping(line) {
		const composed = await this.composeGrouping(line.node.Group?.NodeChildren ?? []);
		if (composed === null)
			return;
		setGrouping(line.node, composed);
		this.take(line);
	}

	/**
	 * A grouping composed first, then added innermost on the run the line taken is on (the thin client's AxisForCommand): on
	 * the report, a new output unless the last holds nothing yet.
	 */
	async addGrouping() {
		const composed = await this.composeGrouping([]);
		if (composed === null)
			return;
		const level = setGrouping({ NodeType: 'CompositionLevel' }, composed);
		const line = this.taken;
		/** @type {any[]} */
		let run;
		if (line.kind === 'level' && line.lines !== null)
			run = line.lines;
		else if (line.kind === 'axis')
			run = line.node[line.axis ?? 'Rows'].NodeChildren;
		else if (line.kind === 'output')
			run = (line.node.Rows ??= {}).NodeChildren ??= [];
		else {
			const last = this.outputs().at(-1);
			const output = last !== undefined && isUntouched(last) ? last : this.addOutput();
			run = (output.Rows ??= {}).NodeChildren ??= [];
		}
		run.push(level);
		this.take(this.lines().find((one) => one.node === level) ?? this.taken);
	}

	/**
	 * A table — the other shape of output, its Rows and Columns there with it, neither deletable (the thin client's
	 * OnStructureAddTable): always a new output, but for a last grouping nobody has put anything in — a filled one
	 * would take its levels onto the rows of a shape nobody asked for. Its Rows taken: the first heading goes there.
	 */
	addTable() {
		const last = this.outputs().at(-1);
		const output = last !== undefined && Number(last.OutputKind) !== OutputKind.Table && isUntouched(last)
			? last : this.addOutput();
		output.OutputKind = OutputKind.Table;
		this.take(this.lines().find((one) => one.kind === 'axis' && one.node === output && one.axis === 'Rows')
			?? this.taken);
	}

	/** @returns {any} a grouping output added after the last */
	addOutput() {
		const output = { NodeType: 'CompositionOutput', Name: '', OutputKind: OutputKind.Grouping };
		this.outputs().push(output);
		return output;
	}

	/**
	 * The line taken removed (the thin client's OnStructureRemove): a level with every level under it — removing a
	 * grouping breaks the chain, and pulling the deeper ones up would make another report —, taken then what stood
	 * above it; an output whole, never the last — a composition always has one. The report and an axis stay.
	 */
	removeNode() {
		const line = this.taken;
		if (line.lines === null)
			return;
		if (line.kind === 'output') {
			if (line.lines.length < 2)
				return;
			const at = line.lines.indexOf(line.node);
			line.lines.splice(at, 1);
			const next = line.lines[Math.min(at, line.lines.length - 1)];
			this.take(this.lines().find((one) => one.kind === 'output' && one.node === next) ?? this.lines()[0]);
			return;
		}
		// What stood above it is the line before — the level it unfolded from, or the axis or output it hung under.
		const at = this.lines().findIndex((one) => one.key === line.key);
		line.lines.splice(line.lines.indexOf(line.node));
		this.take(this.lines()[at - 1]);
	}

	/** @param {number} step */
	moveNode(step) {
		const line = this.taken;
		if (line.lines !== null && moveIn(line.lines, line.node, step))
			this.take(this.lines().find((one) => one.key === line.key) ?? line);
	}
}

/**
 * A level grouping by these fields: by none, it is the detail records.
 * @param {any} level
 * @param {any[]} lines
 */
function setGrouping(level, lines) {
	(level.Group ??= {}).NodeChildren = lines;
	level.LevelKind = lines.length > 0 ? LevelKind.Grouping : LevelKind.Details;
	return level;
}

/**
 * An output nobody has put anything in — no level on either axis; a command adding one takes it instead of a second.
 * @param {any} output
 */
function isUntouched(output) {
	return (output.Rows?.NodeChildren?.length ?? 0) === 0 && (output.Columns?.NodeChildren?.length ?? 0) === 0;
}

/**
 * The composition's fields titled as its author titled them (CompositionSelect: Path, UseTitle, Title) — a report's
 * fields come from its query, named, not presented.
 * @param {SettingsFieldTree} fields
 * @param {any} composition
 */
function titleFields(fields, composition) {
	const select = (composition.NodeChildren ?? []).find((/** @type {any} */ one) => one.NodeType === 'CompositionSelect');
	for (const info of select?.NodeChildren ?? []) {
		const field = fields.fields.find((one) => one.path === info.Path);
		// A field of the composition's own — the first storey: its path is its name, its title its presentation, read in
		// the session's language — a title is kept in every language it was written in (the desktop's ibTranslateString).
		if (field !== undefined && info.UseTitle === true && info.Title)
			field.title = field.presentation = readingOf(String(info.Title), language());
	}
}

/**
 * A name read out loud (core's ibTitleFromName): a capital starts a word, unless it stands inside a run of capitals;
 * one that holds a space is a title already.
 * @param {string} name
 */
function titleFromName(name) {
	if (name === '' || name.includes(' '))
		return name;
	return name.replace(/(?<=[a-z0-9])(?=[A-Z])|(?<=[A-Z])(?=[A-Z][a-z])/g, ' ');
}

/** The parameters the author left for the reader, a value each (the thin client's reader's parameter page). */
class ParametersEditor extends SettingsEditor {
	/**
	 * @param {SettingsFieldTree} fields
	 * @param {Choose} choose
	 */
	constructor(fields, choose) {
		super(fields, [[_('Parameter'), 190], [_('Value'), 260]]);
		this.choose = choose;
		/** @type {ProtocolNode[]} */
		this.declared = [];
		/** @type {any} the setting the values are written into */
		this.settings = {};
		this.build([], false);
	}

	rows() {
		return this.declared.map((declared) => {
			const name = String(declared.Name ?? '');
			// The reader's own where they set one, an empty one too; the author's otherwise. How it reads is said beside it
			// (Presentation) by whoever wrote it: a reference, a member of an enumeration has no other word here.
			const held = this.own(name)?.Value ?? declared.Value;
			const [first = { TypeId: held?.t ?? Type.String }] = declared.Type?.Types ?? [];
			return { key: declared, cells: [declared.Title ? readingOf(String(declared.Title), language()) : titleFromName(name),
				this.valueCell({ ...declared.Type, Types: [first] }, held, String(held?.Presentation ?? ''),
					(chosen, text) => this.write(name, chosen, text), this.choose)] };
		});
	}

	/**
	 * @param {ProtocolNode[]} declared
	 * @param {any} settings
	 */
	show(declared, settings) {
		this.declared = declared;
		this.settings = settings;
		this.draw();
	}

	/**
	 * The reader's own value of a parameter — a line of the setting — if they set one.
	 * @param {string} name
	 */
	own(name) {
		return (this.settings.NodeChildren ?? [])
			.find((/** @type {any} */ one) => one.NodeType === 'CompositionParameter' && one.Name === name);
	}

	/**
	 * A value the reader set, written as a variant's is: name and value, no declaration.
	 * @param {string} name
	 * @param {object} value
	 * @param {string} text how a reference reads — kept beside the value, as the server's store keeps it (ibStoreValue)
	 */
	write(name, value, text) {
		const said = text === '' ? value : { ...value, Presentation: text };
		const own = this.own(name);
		if (own !== undefined)
			own.Value = said;
		else {
			(this.settings.NodeChildren ??= [])
				.push({ NodeType: 'CompositionParameter', Name: name, Expression: '', Value: said });
		}
	}
}
