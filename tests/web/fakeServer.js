// THE SERVER THE PAGE TALKS TO IN THE TESTS — a socket put in the place of WebSocket before the page starts: it takes the
// page's OES-RPC packets and answers with packets, by the page's own packet.js. It answers as frmserver's table does:
// the protocol's shape (docs/public/client-protocol.md) and a read by level, around a row, both ways (tableBox.cpp, Fetch).
// A scenario is `window.fakeScenario`, set before this script runs. What the page sent stands in `window.fake.calls`.

(() => {
	const scenario = window.fakeScenario ?? {};
	const packet = import('/pub/src/protocol/packet.js');

	// The events (ibEvent::ibKind) and the questions (ibRequest::ibKind) this server knows of.
	const Event = { Command: 2, Press: 3, Change: 5, Open: 7, Page: 10, Action: 16, Search: 17, AutoComplete: 20 };
	// The frame's own commands (ibFrame::ibCommand), done whatever the active tab takes: Quit and Close All.
	const exitCommand = 6;
	const closeAllCommand = 13;
	const messageRequest = 1;
	const viewModeRequest = 7;
	const viewModeCommand = 700;
	// A read's Direction that asks the folders a row lies in (ibTable::ibDirection::Ancestors).
	const ancestors = 2;
	// What a tab's view shows when it is no form (ibView::ibKind): the start page.
	const homePageKind = 16;
	// …and the registration journal.
	const auditLogKind = 4;
	// A message's buttons, wx's flags and codes alike.
	const yes = 0x02;
	const no = 0x08;
	const cancel = 0x10;

	/** The control of that id among the nodes and under them, or undefined. @param {any[]} nodes @param {number} id */
	function controlOf(nodes, id) {
		for (const node of nodes) {
			if (node.ControlId === id)
				return node;
			const under = controlOf(node.NodeChildren ?? [], id);
			if (under !== undefined)
				return under;
		}
		return undefined;
	}

	class FakeServer {
		constructor() {
			this.calls = [];
			this.frame = 0;
			this.latency = scenario.latency ?? 0;
			this.fetchLatency = scenario.fetchLatency ?? this.latency;
			this.loginLatency = scenario.loginLatency ?? this.latency;
			// A schema's command answered late - a save still on its way.
			this.commandLatency = scenario.commandLatency ?? this.latency;
			this.users = scenario.users ?? [];
			this.password = scenario.password ?? '';
			// The client connect made — none yet, or one a refused login ended.
			this.connected = false;
			this.title = scenario.title ?? 'Test base';
			/** @type {any[]} the forms open, a tab each */
			this.tabs = (scenario.tabs ?? []).map((tab, place) => ({ id: place + 1, ...tab }));
			this.active = this.tabs.length > 0 ? 1 : 0;
			// A question the scenario's server asks from the start: its Id, Kind and what the kind reads.
			this.request = scenario.request;
			this.nextRequest = 1;
			/** @type {Map<string, number[]>} the files put in the session's temporary storage, by the id given them */
			this.uploads = new Map();
			/** @type {Map<string, any>} the forms drawn, by their Key */
			this.forms = new Map();
		}

		/** The events the page sent of one kind, or every one. @param {number} [kind] */
		events(kind) {
			return this.calls.filter((call) => call.method === 'event' && (kind === undefined || call.params.Event === kind))
				.map((call) => call.params);
		}

		reads() {
			return this.calls.filter((call) => call.method === 'fetch').map((call) => call.params.Request);
		}

		tab() {
			return this.tabs.find((tab) => tab.id === this.active);
		}

		/** A tab opened from outside — as a row activated would open it. @param {any} tab */
		open(tab) {
			const id = Math.max(0, ...this.tabs.map((one) => one.id)) + 1;
			this.tabs.push({ id, ...tab });
			this.active = id;
			this.push();
		}

		/** The server moved: the page is told, and reads the frame. */
		push() {
			for (const socket of FakeSocket.open)
				socket.notify('changed');
		}

		answerFrame() {
			const tab = this.tab();
			return {
				Frame: ++this.frame,
				Title: this.title,
				...(scenario.numberLocale !== undefined ? { NumberLocale: scenario.numberLocale } : {}),
				Status: 'Ready',
				Menu: scenario.menu ?? {},
				// The schemas this server offers (ibFrame::Schemas): a scenario names them, when one is asked for by its number.
				...(scenario.schemaKinds !== undefined ? { Schemas: scenario.schemaKinds } : {}),
				// The documents File's New and Open make (ibFrame::Templates): a scenario's, each its Title and Extension.
				...(scenario.templates !== undefined ? { Templates: { NodeChildren: scenario.templates } } : {}),
				Tabs: { NodeChildren: this.tabs.map((one) => ({ NodeId: one.id, Title: one.title, Locked: one.locked === true,
					...(one.columns !== undefined ? { Kind: homePageKind } : {}),
					...(one.journal !== undefined ? { Kind: auditLogKind } : {}),
					// What stands beside its form (ibTab::Pages): a scenario's, the form's first; one open is a tab with the Page it is.
					...(one.pages !== undefined ? { Pages: { NodeChildren: one.pages.map((page) => ({ Page: page.page, Title: page.title,
						Enabled: page.enabled !== false })) } } : {}),
					...(one.page !== undefined ? { Page: one.page, Parent: one.parent } : {}),
					// The commands its document takes now (ibTab::Commands): a scenario's tab names them.
					...(one.commands !== undefined ? { Commands: one.commands } : {}) })) },
				ActiveTab: this.active,
				...(tab !== undefined ? { View: this.view(tab) } : {}),
				...(this.request !== undefined ? { Request: this.request } : {}),
			};
		}

		view(tab) {
			// The registration journal: the page draws its strip and its table itself, and reads the entries by their number.
			if (tab.journal !== undefined)
				return {};
			if (tab.columns === undefined)
				return this.form(tab);
			// The start page: a form of each cell by its own control ids and Key, as a tab's; a cell with none says why.
			return {
				...(tab.gravity !== undefined ? { Gravity: tab.gravity } : {}),
				Columns: { NodeChildren: tab.columns.map((cells, column) => ({
					NodeId: column + 1,
					NodeChildren: cells.map((cell, place) => ({
						NodeId: place + 1, Title: cell.title, Height: cell.height ?? 1,
						...(cell.table !== undefined
							? { View: this.form({ id: tab.id * 10 + column * 3 + place + 1, ...cell }) } : { Unavailable: cell.unavailable }),
					})),
				})) },
			};
		}

		/** A form, its table remembered under its Key: a read and an event name the form, not the tab. @param {any} tab */
		form(tab) {
			this.forms.set(`form${tab.id}`, tab);
			const table = tab.table;
			// The axes it takes as the server decides them (Stretch, wx's numbers): a table, Auto, both - and whether the person sizes it in its
			// room, even until a person sets it.
			const state = { ViewMode: table.viewMode, Version: table.version ?? 1, Stretch: 12, Resizable: table.resizable ?? true };
			// Only a row and a column the server moved to, each said once and never the client's own said back (tableBox.cpp,
			// m_clientRow) - the row again with a new Version, whose rows are handed out under other handles.
			if (table.currentRow !== undefined && (table.currentRow !== table.clientRow || state.Version !== table.clientVersion)) {
				state.CurrentRow = table.clientRow = table.currentRow;
				table.clientVersion = state.Version;
			}
			if (table.currentColumn !== undefined && table.currentColumn !== table.clientColumn)
				state.CurrentColumn = table.clientColumn = table.currentColumn;
			if (table.edit !== undefined)
				state.Edit = table.edit;
			// The rows written again in place since the table's version was told.
			if (table.changed !== undefined)
				state.Changed = { NodeChildren: table.changed.map((row) => this.rowNode(table, row)) };
			if (table.contextMenu !== undefined)
				state.ContextMenu = { NodeChildren: table.contextMenu };
			if (table.bar !== false)
				state.CommandBar = {
					// A table's `barEntries` stand after its View mode, as the server writes them.
					NodeChildren: [{ Id: viewModeCommand, Caption: 'View mode' }, ...(table.barEntries ?? [])],
					// What is looked for in it: the bar has a search field (`search`, its text).
					...(table.search !== undefined ? { Search: table.search } : {}),
				};
			return {
				NodeType: 'ClientForm', ControlId: tab.id * 100, Key: `form${tab.id}`,
				// A tab's `bar` is the form's own command bar: its entries as the server writes them; its `state` - the rest of it.
				State: { ...tab.state, ...(tab.bar !== undefined ? { CommandBar: { NodeChildren: tab.bar } } : {}) },
				// …and its `node` the form's own saved properties, its Orient say.
				...(tab.node ?? {}),
				// Laid as a saved form lays them: each control placed as its kind is (Auto), the table taking what is left.
				// A tab's `controls` are nodes as the server writes them, put first as they are.
				NodeChildren: [...(tab.controls ?? []), ...(tab.fields ?? []).map((field) => ({
					NodeType: 'Field', ControlId: field.id, HorizontalStretch: 0, VerticalStretch: 0,
					ButtonSelect: field.select ?? true, ButtonClear: field.clear ?? true,
					State: { Caption: field.caption, Text: field.text ?? '' },
					// A field's own saved properties as the server writes them - its colours, say.
					...(field.node ?? {}),
				})), {
					NodeType: 'Table', ControlId: table.id ?? 1, HorizontalStretch: 0, VerticalStretch: 0, Header: true,
					HeaderHeight: table.headerHeight ?? 1, Footer: table.footer === true, FooterHeight: table.footerHeight ?? 1,
					FreezeRow: 0, FreezeCol: 0, RowSelectionMode: table.selection ?? 1,
					// The table's own saved properties as the server writes them - its colours, say.
					...(table.node ?? {}),
					State: state,
					NodeChildren: table.columns,
				}],
			};
		}

		rowsOf(table, parent) {
			const all = table.rows;
			return table.viewMode === 2 ? all : all.filter((row) => (row.parent ?? 0) === parent);
		}

		/** A read as the server's Fetch: its level, from its Anchor which way, the rows ahead when asked. */
		fetch(table, request) {
			// The folders the Anchor lies in, from the top (Ancestors) — no level read.
			if (request.Direction === ancestors) {
				const folders = [];
				for (let at = table.rows.find((one) => one.id === request.Anchor); (at?.parent ?? 0) !== 0;) {
					at = table.rows.find((one) => one.id === at.parent);
					if (at !== undefined)
						folders.unshift(at);
				}
				return { NodeChildren: folders.map((one) => this.rowNode(table, one)) };
			}
			const rows = this.rowsOf(table, request.Parent ?? 0);
			const count = request.Count ?? 100;
			let from = 0;
			let to = 0;
			const at = rows.findIndex((row) => row.id === request.Anchor);
			if ((request.Direction ?? 0) > 0) {
				from = at + 1;
				to = from + count;
			}
			else if ((request.Direction ?? 0) < 0) {
				to = at;
				from = Math.max(0, to - count);
			}
			else {
				const before = request.Before ?? 0;
				const anchor = Math.max(0, at);
				from = Math.max(0, anchor - before);
				to = anchor + count;
			}
			const page = rows.slice(from, to);
			return {
				...(request.Direction === 0 || request.Direction === undefined ? { Before: Math.max(0, at) - from, ...(from === 0 ? { Begin: true } : {}) } : {}),
				...(to >= rows.length ? { End: true } : {}),
				...(table.answerCurrent !== undefined ? { CurrentRow: table.answerCurrent } : {}),
				NodeChildren: page.map((row) => this.rowNode(table, row)),
			};
		}

		/** A row as a read hands it out: its handle, whether it is a folder, its cells. */
		rowNode(table, row) {
			return {
				NodeId: row.id,
				Container: table.viewMode !== 2 && row.container === true,
				ReadOnly: row.readOnly ?? true,
				...(row.group ? { Group: row.group } : {}),
				// A cell is its text, or its fields as the server writes them (a boolean's Checked beside its Text).
				NodeChildren: Object.entries(row.cells).map(([column, cell]) => {
					const fields = typeof cell === 'object' ? cell : { Text: cell };
					return { NodeId: Number(column), ...fields,
						...(row.readOnly === false ? { Value: { t: 'string', v: fields.Text } } : {}) };
				}),
			};
		}

		handle(method, params) {
			// A client's call names the Client its connect gave: one with none, or another, is refused as frmserver refuses
			// it (ibClientHost::Call, NoSession, 410) — and so is one a refused login ended: the next try connects again. A
			// person's login is refused so as whatever else is no name or password: Failed, 500.
			if (method !== 'connect' && (params.Client !== 'test' || !this.connected))
				throw method === 'login' ? { code: 500, message: 'no such client: connect first' } : { code: 410, message: 'no such client' };
			// What the page held for this call is done first, as the server does it.
			for (const held of params.Pending ?? [])
				if (held.Event === Event.Page)
					this.showPage(held);
			switch (method) {
			// The language the client's own words are said in (the base's), when the scenario names one — the login window's
			// too.
			case 'connect':
				this.connected = true;
				return { Client: 'test', Protocol: params.Protocol, Users: this.users,
					...(scenario.locale !== undefined ? { Locale: scenario.locale } : {}),
					...(scenario.logo !== undefined ? { Logo: new TextEncoder().encode(scenario.logo) } : {}),
					...(scenario.icon !== undefined ? { Icon: new TextEncoder().encode(scenario.icon) } : {}) };
			case 'login':
				if (this.users.length > 0 && (!params.User || params.Password !== this.password)) {
					this.connected = false;
					throw { code: 401, message: 'The name or the password is wrong.' };
				}
				// A scenario may have the server refuse the start itself - a base whose write fails, say.
				if (scenario.loginRefusal !== undefined) {
					this.connected = false;
					throw scenario.loginRefusal;
				}
				return { Client: 'test', ...(scenario.locale !== undefined ? { Locale: scenario.locale } : {}),
					...this.answerFrame() };
			case 'frame':
			case 'activate':
				if (params.Tab !== undefined)
					this.active = params.Tab;
				return this.answerFrame();
			case 'close':
				if (this.tabs.find((tab) => tab.id === params.Tab)?.unsaved === true) {
					this.request = { Id: this.nextRequest++, Kind: messageRequest, Text: 'Save?', Style: yes | no | cancel };
					return this.answerFrame();
				}
				return this.closed(params.Tab);
			case 'command':
				// Quit lets the client go; Close All closes every tab that is not locked — the frame's, not a document's.
				if (params.Command === exitCommand)
					return { ...this.answerFrame(), Exit: true };
				if (params.Command === closeAllCommand) {
					this.tabs = this.tabs.filter((tab) => tab.locked === true);
					this.active = this.tabs.at(-1)?.id ?? 0;
					return this.answerFrame();
				}
				// On the active tab's document — refused when it does not take the command now, as frmserver refuses it
				// (ibClientHost::Call, NotNow).
				if (!(this.tab()?.commands ?? []).includes(params.Command))
					throw { code: 409, message: 'the active document does not take this command now' };
				// …with what it says to the person (Messages, Clear), when the scenario has it say something.
				return { ...this.answerFrame(), ...scenario.said?.[params.Command] };
			case 'fetch':
				// A spreadsheet's sheet: the tab's own, by the control that shows it - whole, or the part of a longer one asked.
				if (this.tab()?.sheets?.[params.Control] !== undefined) {
					const sheet = this.tab().sheets[params.Control];
					const { Anchor = 0, Count = Infinity } = params.Request ?? {};
					const rows = (sheet.cells ?? []).reduce((last, cell) => Math.max(last, cell.row + 1), 1);
					return { Sheet: rows <= Count ? sheet : { ...sheet, cells: sheet.cells.filter((cell) => cell.row >= Anchor && cell.row < Anchor + Count) },
						Rows: rows, Version: 1 };
				}
				if (params.Request?.Offset !== undefined)
					return { NodeChildren: this.tab().journal.slice(params.Request.Offset, params.Request.Offset + params.Request.Count) };
				return this.fetch((this.forms.get(params.Form) ?? this.tab()).table, params.Request);
			case 'event':
				return this.event(params);
			case 'respond':
				return this.respond(params);
			case 'schema':
				// A scenario may have the server refuse a schema's command - the base keeps no settings, say.
				if (params.Command !== undefined && scenario.schemaRefusal !== undefined)
					throw { code: 500, message: scenario.schemaRefusal };
				return scenario.schemas?.[params.Schema] ?? {};
			case 'mcp':
				return { Path: 'mcp/key', Token: 'token' };
			case 'picture':
				// The scenario's pictures, each its id and its PNG's bytes (an array of numbers in the scenario).
				return { Pictures: { NodeChildren: (scenario.pictures ?? []).filter((one) => params.Pictures?.includes(String(one.id)))
					.map((one) => ({ Id: String(one.id), Picture: Uint8Array.from(one.png) })) } };
			case 'open':
				// A document made of a template (Extension) or a file sent (File): what was asked stands in the calls.
				return this.answerFrame();
			case 'upload': {
				// The first part names the file and is answered its id; each next one names the id (ibProtocol::ibFile).
				const id = params.File ?? `upload${this.uploads.size + 1}`;
				this.uploads.set(id, [...(this.uploads.get(id) ?? []), ...(params.Data ?? [])]);
				return { File: id };
			}
			case 'download': {
				// The scenario's files, by their id: its Name and its bytes (an array of numbers), in one part.
				const file = scenario.files?.[params.File];
				if (file === undefined)
					throw { code: 404, message: 'no such file' };
				return { Name: file.name, Part: params.Part, Parts: 1, Data: Uint8Array.from(file.bytes) };
			}
			case 'logout':
				return {};
			default:
				throw { code: 400, message: `no method ${method}` };
			}
		}

		// A page picked is the notebook's active one in the next frame, as the server's (ibValueNotebook) - unless the scenario's
		// code shows one of its own (`showsPage`): then that one, told by another Version.
		showPage(params) {
			const notebook = controlOf(this.tab()?.controls ?? [], params.Control);
			if (notebook === undefined)
				return;
			const shown = scenario.showsPage;
			notebook.State = { ...notebook.State, ActivePage: shown ?? params.Args?.Page,
				Version: (notebook.State.Version ?? 0) + (shown !== undefined ? 1 : 0) };
		}

		event(params) {
			const table = this.tab()?.table;
			// A page of the tab's form: brought up when it is open, else opened under it - none named, the form itself.
			if (params.Event === Event.Page && params.Tab !== undefined) {
				const page = params.Args?.Page;
				const shown = page === undefined ? params.Tab
					: this.tabs.find((tab) => tab.page === page && tab.parent === params.Tab)?.id;
				if (shown !== undefined)
					this.active = shown;
				else {
					this.active = Math.max(...this.tabs.map((tab) => tab.id)) + 1;
					this.tabs.push({ id: this.active, page, parent: params.Tab,
						...this.tabs.find((tab) => tab.id === params.Tab).pages.find((one) => one.page === page).opens });
				}
			}
			else if (params.Event === Event.Command && params.Args?.Id === viewModeCommand)
				this.request = { Id: this.nextRequest++, Kind: viewModeRequest, Mode: table.viewMode };
			// A press the scenario answers with a change of that control's State (`onPress`: by the control's id), as a
			// server whose handler changed what the button says would: the next frame carries it.
			else if (params.Event === Event.Press && scenario.onPress?.[params.Control] !== undefined)
				Object.assign(controlOf(this.tab()?.controls ?? [], params.Control)?.State ?? {}, scenario.onPress[params.Control]);
			// …and so is a text committed in a field (`onChange`): a scanner's, which the server's handler empties for the next one.
			else if (params.Event === Event.Change && scenario.onChange?.[params.Control] !== undefined)
				Object.assign(controlOf(this.tab()?.controls ?? [], params.Control)?.State ?? {}, scenario.onChange[params.Control]);
			// A text area's text changed is the server's from then on: the next frame says it.
			else if (params.Event === Event.Change && typeof params.Args?.Text === 'string' && controlOf(this.tab()?.controls ?? [], params.Control)?.NodeType === 'TextArea')
				controlOf(this.tab().controls, params.Control).State.Text = params.Args.Text;
			else if (params.Event === Event.Page)
				this.showPage(params);
			// What a text being typed may be: a scenario's `completes`, the captions by the text - said in the State of the field or
			// of the cell's column.
			else if (params.Event === Event.AutoComplete) {
				const node = params.Args.Column !== undefined ? table.columns.find((one) => one.ControlId === params.Args.Column)
					: controlOf(this.tab()?.controls ?? [], params.Control);
				node.State = { ...node.State, AutoComplete: { Text: params.Args.Text,
					NodeChildren: (scenario.completes?.[params.Args.Text] ?? []).map((caption) => ({ Caption: caption })) } };
			}
			// What is looked for is held, and the bar offers now what the scenario says it does (`onSearch`: an entry's change,
			// by its Id), as a server whose list moved off its row would.
			else if (params.Event === Event.Search) {
				table.search = params.Args?.Text ?? '';
				table.barEntries = (table.barEntries ?? []).map((entry) => ({ ...entry, ...scenario.onSearch?.[entry.Id] }));
			}
			// A line made by a command (the scenario's `adds`: the command's Id and the line), current and begun from the column it
			// says, as the server's table answers Add.
			else if (scenario.adds !== undefined && params.Event === Event.Action && params.Args?.Id === scenario.adds.id) {
				table.rows = [...table.rows, scenario.adds.row];
				table.version = (table.version ?? 1) + 1;
				table.currentRow = scenario.adds.row.id;
				table.edit = { Row: scenario.adds.row.id, Column: scenario.adds.column };
			}
			else if (table !== undefined && scenario.opens !== undefined && params.Event === Event.Open && params.Args?.Column === undefined)
				this.tabs.push({ id: this.tabs.length + 1, ...scenario.opens }), this.active = this.tabs.length;
			return this.answerFrame();
		}

		closed(id) {
			this.tabs = this.tabs.filter((tab) => tab.id !== id);
			this.active = this.tabs.at(-1)?.id ?? 0;
			return this.answerFrame();
		}

		respond(params) {
			const table = this.tab().table;
			const asked = this.request;
			this.request = undefined;
			// The question a scenario asks once a place is answered (ibRequest::ibFile: the place asked first, then the
			// file made and taken down there) — carrying the Place the answer gave.
			if (scenario.thenRequest !== undefined && params.Response?.Place !== undefined) {
				this.request = { ...scenario.thenRequest, Id: this.nextRequest++, Place: params.Response.Place };
				return this.answerFrame();
			}
			// A value asked from a settings window (its Act Choose): the list, then the window's own question again with
			// the item picked in it (Chosen), or without one when the list was dismissed.
			if (scenario.quickChoice !== undefined && params.Response?.Act !== undefined) {
				this.choosing = { request: asked, choice: params.Response.Choice };
				this.request = { ...scenario.quickChoice, Id: this.nextRequest++ };
				return this.answerFrame();
			}
			if (this.choosing !== undefined) {
				const { request, choice } = this.choosing;
				const picked = scenario.quickChoice.NodeChildren.find((item) => item.Id === params.Response?.Id);
				this.choosing = undefined;
				this.request = { ...request,
					...(picked !== undefined ? { Chosen: { Choice: choice, Value: { ...picked.Value, Presentation: picked.Caption } } } : {}) };
				return this.answerFrame();
			}
			if (params.Response?.Button === no)
				return this.closed(this.active);
			if (params.Response?.Mode !== undefined && params.Response.Mode !== table.viewMode) {
				table.viewMode = params.Response.Mode;
				table.version = (table.version ?? 1) + 1;
			}
			return this.answerFrame();
		}
	}

	class FakeSocket {
		static open = new Set();

		constructor(address) {
			this.address = address;
			this.binaryType = 'arraybuffer';
			this.readyState = 0;
			FakeSocket.open.add(this);
			setTimeout(() => {
				this.readyState = 1;
				this.onopen?.({});
			}, scenario.connectLatency ?? 0);
		}

		async send(bytes) {
			const { decode, encode } = await packet;
			const message = decode(bytes);
			window.fake.calls.push({ method: message.method, params: message.params });
			let reply;
			try {
				reply = { id: message.id, result: window.fake.handle(message.method, message.params ?? {}) };
			}
			catch (refusal) {
				if (refusal.code === undefined)
					throw refusal;
				reply = { id: message.id, error: refusal };
			}
			const server = window.fake;
			// A start whose own work changed the frame after it was drawn (`changedAtLogin`: the title it has then): told
			// at once, the login's answer still on its way — as frmserver tells it (ibClientHost::NotifyChanged).
			if (message.method === 'login' && reply.result !== undefined && scenario.changedAtLogin !== undefined) {
				server.title = scenario.changedAtLogin;
				this.notify('changed');
			}
			const wait = message.method === 'fetch' ? server.fetchLatency : message.method === 'login' ? server.loginLatency
				: message.method === 'schema' && message.params?.Command !== undefined ? server.commandLatency : server.latency;
			setTimeout(() => this.onmessage?.({ data: encode(reply) }), wait);
		}

		async notify(method) {
			const { encode } = await packet;
			this.onmessage?.({ data: encode({ method, params: {} }) });
		}

		close(code = 1000, reason = '') {
			FakeSocket.open.delete(this);
			this.onclose?.({ code, reason });
		}
	}

	window.fake = new FakeServer();
	window.WebSocket = FakeSocket;
})();
