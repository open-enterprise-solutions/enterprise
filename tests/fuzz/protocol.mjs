// THE PROTOCOL GIVEN WHAT NO CLIENT OF OURS SAYS (docs/private/client-protocol-arc.md, § 5a). The server must refuse and
// live: what is looked for is a process gone, a call never answered, an answer or a patch that does not read, a refusal that
// names the inside of the server.
//
//   node tests/fuzz/protocol.mjs <ws://host:port/publication/client> <bytes|app|studio> [seed] [seconds] [user]
//
// bytes  - packets broken in their bytes: lengths, kinds, cuts, bits
// app    - an application's client at work at random: lists, objects, events of every kind, questions answered, a tenth of it spoiled
// studio - a studio's: the tree, the inspector, the form designer, modules, objects made, moved and removed under open tabs
//
// ⚠ ONLY ON A BASE MADE TO BE BROKEN: it writes, removes and posts. What reaches past the base is never asked: the debugger, the
// assistant, the base's dump, load and clear, its users, a run of the application.
//
// One seed is one run of choices. What is found is written with the calls before it to protocol-<layer>-<seed>.json in the
// folder it is run from, and the exit code is 1.

import fs from 'fs';
import zlib from 'zlib';
import { decode, encode, isPacket } from '../../src/engine/webserver/www/src/protocol/packet.js';
import { applyPatch } from '../../src/engine/webserver/www/src/protocol/patch.js';

const [url, layer = 'app', seedText = '1', secondsText = '20', user = ''] = process.argv.slice(2);
if (!/^wss?:/.test(url ?? '') || !['bytes', 'app', 'studio'].includes(layer)) {
	console.error('node protocol.mjs <ws://host:port/publication/client> <bytes|app|studio> [seed] [seconds] [user]');
	process.exit(2);
}
const seed = Number(seedText), until = Date.now() + Number(secondsText) * 1000;
const PROTOCOL = 11, HANG_MS = 12000, KEPT = 80;
const Mode = { Workspace: 1, Studio: 2 };

//*******************************************************************************************
//*                                  Choices, by the seed                                   *
//*******************************************************************************************

let state = (seed * 2654435761) >>> 0;
function random() {   // mulberry32
	state = (state + 0x6D2B79F5) >>> 0;
	let t = state;
	t = Math.imul(t ^ (t >>> 15), t | 1);
	t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
	return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
}
const below = (n) => Math.floor(random() * n);
const pick = (list) => list[below(list.length)];
const chance = (p) => random() < p;

const NUMBERS = [0, 1, -1, 2, 7, 150, 151, 255, 256, 32767, 65536, 2147483647, -2147483648, 4294967295, 2n ** 53n, 2n ** 62n,
	-(2n ** 63n), 2n ** 63n - 1n, 0.5, -1.5, 1e300, 1e-300];
const WORDS = ['', ' ', 'Name', 'a'.repeat(5000), '%s%s%n%d', "'; DROP", '\u0000x', '\ud800', '../../x', 'Ref.Ref.Ref',
	'\u0451'.repeat(300), '0', '-1', '99999999999999999999', '{', '[[[[', '&', 'NodeChildren', '\n\r\t'];

function nested(depth) {
	let node = { a: 1 };
	for (let i = 0; i < depth; ++i)
		node = chance(0.5) ? { NodeChildren: [node] } : { Value: node };
	return node;
}

function junk() {
	switch (below(9)) {
	case 0: return pick(NUMBERS);
	case 1: return pick(WORDS);
	case 2: return null;
	case 3: return chance(0.5);
	case 4: return Uint8Array.from({ length: below(64) }, () => below(256));
	case 5: return [];
	case 6: return Array.from({ length: below(40) }, () => pick(NUMBERS));
	case 7: return nested(below(200));
	default: return { NodeId: pick(NUMBERS), NodeType: Math.floor(random() * 1e15), Value: pick(WORDS) };
	}
}

// A value as it was, or spoiled somewhere in it: replaced, a field left out, renamed or added, a number moved, a list cut.
function spoil(value, p) {
	if (chance(p))
		return junk();
	if (typeof value === 'number' && chance(p))
		return value + pick([1, -1, 1000, -1000]);
	if (value === null || typeof value !== 'object' || value instanceof Uint8Array)
		return value;
	if (Array.isArray(value)) {
		const list = value.map((item) => spoil(item, p / 2));
		if (list.length > 0 && chance(p))
			chance(0.5) ? list.splice(below(list.length), 1) : list.push(pick(list));
		return list;
	}
	const node = {};
	for (const name of Object.keys(value)) {
		if (!chance(p / 2))
			node[chance(p / 4) ? pick(WORDS) : name] = spoil(value[name], p);
	}
	if (chance(p / 3))
		node[pick(['Extra', 'NodeRaw', 'Form', 'Tab', 'Id', 'Value', 'Args'])] = junk();
	return node;
}

//*******************************************************************************************
//*                                     What is found                                       *
//*******************************************************************************************

const last = [], found = [], codes = new Map(), odd = new Map(), slow = [];
let calls = 0;

const plain = (key, value) => typeof value === 'bigint' ? `${value}n`
	: value instanceof Uint8Array ? { hex: Buffer.from(value).toString('hex') } : value;
const text = (value, length = 400) => JSON.stringify(value, plain)?.slice(0, length);

function note(call) {
	last.push(call);
	if (last.length > KEPT)
		last.shift();
}

function report(what) {
	found.push(what);
	fs.writeFileSync(`protocol-${layer}-${seed}.json`, JSON.stringify({ what, layer, seed, last }, plain, 1));
	console.log('FOUND ' + what);
}

// A refusal in the words of the C++ library, of the system or of the database: an error nobody meant for a person.
const INSIDE = /subscript|bad.?alloc|invalid (map|vector|string)|access violation|0xC0000|std::|unknown error|map<|assert|SQL error/i;

//*******************************************************************************************
//*                                      The socket                                         *
//*******************************************************************************************

let socket = null, lastId = 0;
const waiting = new Map();

function open() {
	return new Promise((resolve, reject) => {
		const one = new WebSocket(url);
		one.binaryType = 'arraybuffer';
		const late = setTimeout(() => reject(new Error('the socket is not opened')), 8000);
		one.onopen = () => { clearTimeout(late); socket = one; resolve(); };
		one.onerror = () => {};
		one.onclose = (closed) => {
			clearTimeout(late);
			if (socket === one)
				socket = null;
			for (const answered of waiting.values())
				answered({ closed: closed.reason || String(closed.code) });
			waiting.clear();
			reject(new Error('closed ' + closed.code));
		};
		one.onmessage = (message) => {
			try {
				let bytes = new Uint8Array(message.data);
				if (!isPacket(bytes))
					bytes = new Uint8Array(zlib.inflateRawSync(bytes));
				const answer = decode(bytes);
				waiting.get(answer.id)?.(answer);
				waiting.delete(answer.id);
			}
			catch (error) {
				report('an answer that does not read: ' + error.message);
			}
		};
	});
}

async function call(method, params) {
	if (socket === null)
		await open();
	const id = ++lastId;
	note([method, params]);
	++calls;
	const began = performance.now();
	const answer = await new Promise((resolve) => {
		const late = setTimeout(() => { waiting.delete(id); resolve({ hang: true }); }, HANG_MS);
		waiting.set(id, (answered) => { clearTimeout(late); resolve(answered); });
		socket.send(encode({ id, method, params }));
	});
	const took = performance.now() - began;
	if (answer.hang)
		report(`no answer in ${HANG_MS} ms: ${method} ${text(params)}`);
	else if (took > 2500)
		slow.push(`${Math.round(took)} ms ${method} ${text(params, 200)}`);

	const code = answer.error ? answer.error.code : answer.closed ? 'closed' : answer.hang ? 'hang' : 'ok';
	codes.set(code, (codes.get(code) ?? 0) + 1);
	const said = String(answer.error?.message ?? '');
	if (INSIDE.test(said))
		odd.set(`${code} ${said.slice(0, 160)}`, `${method} ${text(params, 240)}`);
	return answer;
}

//*******************************************************************************************
//*                                      The session                                        *
//*******************************************************************************************

let client = null, frame = null;
const views = new Map();

function take(answer) {
	if (answer?.Frame === undefined)
		return;
	try {
		if (answer.Patch !== undefined && frame !== null) {
			const active = answer.Patch.ActiveTab ?? frame.ActiveTab;
			if (views.has(active))
				frame.View = views.get(active);
			else if (active !== frame.ActiveTab && frame.View !== undefined)
				frame.View = structuredClone(frame.View);
			applyPatch(frame, answer.Patch);
			frame.Frame = answer.Frame;
		}
		else {
			frame = { ...answer };
			views.clear();
		}
		if (frame.View !== undefined)
			views.set(frame.ActiveTab, frame.View);
	}
	catch (error) {
		report('a patch that does not apply: ' + error.message);
		frame = null;
	}
}

async function login() {
	frame = null;
	views.clear();
	for (let i = 0; i < 40; ++i) {   // a studio is one a base: the one before may still be leaving
		const connected = await call('connect', { Mode: layer === 'studio' ? Mode.Studio : Mode.Workspace, Protocol: PROTOCOL });
		client = connected.result?.Client ?? null;
		if (client !== null) {
			const entered = await call('login', { Client: client, User: user, Password: process.env.FUZZ_PASSWORD ?? '' });
			if (entered.result) {
				take(entered.result);
				return;
			}
		}
		await new Promise((resolve) => setTimeout(resolve, 400));
	}
	throw new Error('nobody is let in');
}

async function ask(method, params, p = 0) {
	const whole = { ...(p > 0 ? spoil(params, p) : params), Client: chance(0.002) ? junk() : client };
	if (frame !== null)
		whole.Since = frame.Frame;
	const answer = await call(method, whole);
	if (answer.result)
		take(answer.result);
	else if (answer.error?.code === 410 || answer.closed)
		await login();
	return answer;
}

// Every node of a tree that answers `is`, whatever it hangs in.
function nodes(tree, is, out = []) {
	if (tree !== null && typeof tree === 'object' && !(tree instanceof Uint8Array)) {
		if (!Array.isArray(tree) && is(tree))
			out.push(tree);
		for (const value of Object.values(tree))
			nodes(value, is, out);
	}
	return out;
}

const tabs = () => (frame?.Tabs?.NodeChildren ?? []).map((tab) => tab.NodeId);
const tab = () => chance(0.85) ? frame?.ActiveTab : pick([...tabs(), 0, 999]);

async function respond() {
	const request = frame.Request;
	const offered = nodes(request, (node) => node.NodeId !== undefined).map((node) => node.NodeId);
	await ask('respond', { Id: request.Id, Response: pick([{}, { Button: pick([1, 2, 4, 5101, 5102, 5103, 5104]) },
		{ Id: pick([...offered, 1]) }, { Name: 'Fuzz' + below(1e6), Id: 1 }]) }, 0.05);
	if (frame?.Request?.Id === request.Id)
		await ask('respond', { Id: request.Id, Response: null });
}

//*******************************************************************************************
//*                                       The layers                                        *
//*******************************************************************************************

const Command = { All: 100, Create: 150, List: 151, Select: 152 };
let objects = null, rows = [];

async function workAsApplication() {
	if (objects === null) {
		const all = await ask('schema', { Schema: 1 });
		objects = nodes(all.result, (node) => node.Item !== undefined).map((node) => node.Item);
		if (objects.length === 0)
			throw new Error('the application offers nothing to open');
	}
	const controls = nodes(frame?.View, (node) => node.NodeId !== undefined);
	const ids = controls.length > 0 ? controls.map((node) => node.NodeId) : [1];
	const table = pick([...controls.filter((node) => node.NodeType === 'Table'), { NodeId: pick(ids) }]).NodeId;
	const form = pick([undefined, undefined, frame?.View?.Key]);

	const what = below(100);
	if (what < 14 || tabs().length === 0)
		return ask('execute', { Command: pick(objects), Type: pick(Object.values(Command)) }, 0.05);
	if (what < 20 || tabs().length > 9)
		return ask('close', { Tab: tab() });
	if (what < 40) {
		const answer = await ask('fetch', { Control: table, Form: form, Request: { Direction: pick([0, 1, -1, 2]), Anchor: pick([...rows, 0, 1]),
			Count: pick([1, 40, 200, 0, -5]), Parent: pick([undefined, ...rows]) } }, 0.08);
		const read = (answer.result?.NodeChildren ?? []).map((row) => row.NodeId).filter((id) => id !== undefined);
		if (read.length > 0)
			rows = read.slice(0, 30);
		return answer;
	}
	if (what < 90)
		return ask('event', { Control: chance(0.4) ? table : pick(ids), Form: form, Tab: pick([undefined, tab()]), Event: 1 + below(19),
			Args: { Row: pick([...rows, 0]), Column: pick(ids), Text: pick(WORDS), Id: pick([...ids, 1, 2, 3, 10]),
				Value: chance(0.5) ? junk() : pick(WORDS), Checked: chance(0.5), Position: below(6), Holder: pick(ids), Width: pick(NUMBERS),
				Page: pick(ids), Down: true } }, 0.06);
	if (what < 94)
		return ask('command', { Command: 1 + below(12), Name: 'x.txt' }, 0.1);
	if (what < 97)
		return ask('activate', { Tab: tab() });
	return ask('schema', { Schema: pick([1, 2, 3, 4, 5, 11, 20]), Command: pick([undefined, undefined, 1]),
		Args: { Item: pick(objects), Type: Command.List, Id: 1 } }, 0.08);
}

const Schema = { MetaData: 9, Properties: 10 };
const Tree = { Open: 1, Create: 2, Remove: 3, Move: 4, Copy: 5, Paste: 6 };
const Asked = { BoundControl: 11, CommandControl: 12, Rows: 13, Composition: 14, Attribute: 15, FormCommand: 16, Properties: 17, Form: 18,
	Control: 19, Editor: 20 };
const SCHEMAS = [2, 5, 11, 12, 13, 14, 15, 18, 19, 21];   // those that show and keep to the base (see the note at the top)
const CLASSES = ['Field', 'Static', 'Button', 'Layout', 'Table', 'Pages', 'Page', 'TableColumn', 'ColumnLayout', 'Spreadsheet', 'Chart',
	'Html', 'TextArea', 'CommandBarItem', 'Nope'];
const TEXTS = ['Procedure A()\n\tx = Data.', 'SELECT ', 'x = 1;\nx.', ...WORDS];
const made = [];

async function workAsStudio() {
	const metadata = nodes(frame?.MetaData, (node) => node.NodeId > 0 && node.Title);
	if (metadata.length === 0)
		return ask('frame', {});
	const any = () => pick(metadata).NodeId;
	const groups = nodes(frame.MetaData, (node) => node.Group).map((node) => node.Group);
	const forms = nodes(frame.MetaData, (node) => node.Title === 'Forms').flatMap((node) => node.NodeChildren ?? []).map((node) => node.NodeId);
	const element = () => pick([...made, 0, 1, 2, 3]);

	const what = below(100);
	if (tabs().length > 9 || (what >= 48 && what < 52))
		return ask('close', { Tab: tab() });
	if (what < 10 || tabs().length === 0)
		return ask('schema', { Schema: Schema.MetaData, Command: Tree.Open, Args: { Id: forms.length > 0 && chance(0.6) ? pick(forms) : any() } }, 0.03);
	if (what < 20)
		return ask('schema', { Schema: Schema.MetaData, Command: pick([Tree.Create, Tree.Create, Tree.Create, Tree.Remove, Tree.Move, Tree.Copy,
			Tree.Paste]), Args: { Type: pick(groups), Parent: any(), Id: any(), Position: below(9), File: pick(WORDS) } }, 0.05);
	if (what < 40) {
		const id = any();
		const shown = await ask('schema', { Schema: Schema.Properties, Args: { Id: id } });
		const property = pick(nodes(shown.result, (node) => node.Name !== undefined && node.Class !== undefined));
		return property === undefined ? shown : ask('schema', { Schema: Schema.Properties, Command: 4, Args: { Id: id, Name: property.Name,
			Value: chance(0.5) ? junk() : spoil(property.Value ?? 'x', 0.3) } }, 0.04);
	}
	if (what < 44)
		return ask('schema', { Schema: pick(SCHEMAS), Args: { Id: any(), Name: pick(WORDS), Query: 'Ca', Mode: 2, Guid: pick(WORDS) } }, 0.08);
	if (what < 48)
		return ask('activate', { Tab: tab() });
	if (what < 60)   // a module's: its names, its completion, the LINQ constructor
		return ask('fetch', { Tab: tab(), Request: { Kind: below(8), Text: pick(TEXTS), Position: pick([0, 5, 23, ...NUMBERS]), Open: chance(0.5),
			Probes: ['a.', 'b = '], Verdict: true } }, 0.05);
	if (what < 66)
		return ask('event', { Tab: tab(), Event: pick([2, 5, 6, 9]), Args: { Id: pick([1, 2, any()]), Checked: chance(0.5), Text: pick(WORDS),
			Form: pick([undefined, frame?.View?.State?.Opening?.Form, nested(20)]), Name: 'Read' } }, 0.05);

	const answer = await ask('fetch', { Tab: tab(), Request: pick([
		{ Kind: Asked.Control, Control: element(), Class: pick(CLASSES) },
		{ Kind: Asked.Control, Control: element(), Class: pick(CLASSES) },
		{ Kind: Asked.Rows, Control: element() },
		{ Kind: Asked.Attribute, Command: 1 + below(6), Attribute: element(), Name: pick(['Name', 'Type', 'Caption', 'Main']), Value: junk() },
		{ Kind: Asked.FormCommand, Command: 1 + below(6), FormCommand: element(), Name: 'Name', Value: junk() },
		{ Kind: Asked.Properties, Attribute: element(), Column: below(3) },
		{ Kind: Asked.Composition, Path: [{ Id: element() }], UnderList: true },
		{ Kind: Asked.BoundControl, Control: element(), Path: [{ Id: element() }, { Id: any() }] },
		{ Kind: Asked.CommandControl, Control: element(), Value: { CommandPath: [{ Id: any() }], Kind: below(5) } },
		{ Kind: Asked.Editor, Control: element(), Name: pick(['Source', 'ChoiceForm', 'Picture', 'Columns']) },
		{ Kind: Asked.Form },
	]) }, 0.05);
	for (const name of ['Selected', 'Attribute', 'FormCommand']) {
		if (answer.result?.[name] > 0)
			made.push(answer.result[name]);
	}
	made.splice(0, Math.max(0, made.length - 60));
	return answer;
}

// A packet as a client writes it, broken in one to four places - and, mostly, its length said right after: past the first check.
const PACKETS = [
	{ id: 1, method: 'connect', params: { Mode: 1, Protocol: PROTOCOL } },
	{ id: 2, method: 'fetch', params: { Client: 'x', Control: 5, Request: { Direction: 0, Count: 40, List: [1, 'two', null, { a: [1.5] }],
		Data: Uint8Array.from([1, 2, 3]) } } },
	{ id: 3, method: 'event', params: { Client: 'x', Args: { Form: nested(6), Text: 'text' } } },
].map((message) => new Uint8Array(encode(message)));

async function sendBroken() {
	let bytes = Uint8Array.from(pick(PACKETS));
	const word = (at, value) => new DataView(bytes.buffer).setUint32(at, value, true);
	for (let times = 1 + below(4); times > 0; --times) {
		switch (below(5)) {
		case 0: bytes[below(bytes.length)] ^= 1 << below(8); break;
		case 1: bytes = bytes.slice(0, below(bytes.length)); break;
		case 2: if (bytes.length > 8) word(below((bytes.length - 4) / 2) * 2, pick([0, 1, 0x7fffffff, 0xffffffff, 0x80000000, bytes.length, bytes.length - 1, below(65536)])); break;
		case 3: {
			const at = below(bytes.length), longer = new Uint8Array(bytes.length + 8);
			longer.set(bytes);
			longer.copyWithin(at + 8, at, bytes.length);
			bytes = longer;
			break;
		}
		default: bytes[below(bytes.length)] = below(256);
		}
	}
	if (bytes.length > 12 && chance(0.7))
		word(8, bytes.length);
	if (socket === null)
		await open();
	note(['bytes', bytes]);
	++calls;
	socket.send(bytes);
	await new Promise((resolve) => socket?.bufferedAmount > 200000 ? setTimeout(resolve, 5) : setImmediate(resolve));
	if (calls % 400 === 0) {   // …and it still answers
		const connected = await call('connect', { Mode: Mode.Workspace, Protocol: PROTOCOL });
		if (connected.result?.Client)
			await call('logout', { Client: connected.result.Client });
	}
}

//*******************************************************************************************
//*                                        The run                                          *
//*******************************************************************************************

const began = Date.now();
try {
	if (layer !== 'bytes')
		await login();
	while (Date.now() < until) {
		if (layer === 'bytes')
			await sendBroken();
		else if (frame === null)
			await login();
		else if (frame.Request)
			await respond();
		else
			await (layer === 'studio' ? workAsStudio() : workAsApplication());
	}
}
catch (error) {
	report(`the server is gone or unreachable: ${error.message}; the last call: ${text(last.at(-1), 500)}`);
}

console.log(`${layer} seed ${seed}: ${calls} calls in ${Math.round((Date.now() - began) / 1000)} s; `
	+ [...codes].map(([code, times]) => `${code}: ${times}`).join(', '));
for (const [said, asked] of [...odd].slice(0, 12))
	console.log(`  ODD ${said} <- ${asked}`);
for (const line of slow.slice(0, 5))
	console.log('  SLOW ' + line);
if (client !== null && socket !== null)
	socket.send(encode({ id: ++lastId, method: 'logout', params: { Client: client } }));
setTimeout(() => process.exit(found.length > 0 ? 1 : 0), 300);
