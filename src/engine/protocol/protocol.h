#ifndef __PROTOCOL_PROTOCOL_H__
#define __PROTOCOL_PROTOCOL_H__

#include <cstring>   // std::strcmp — a method by its name

// THE PROTOCOL — the one place its names and numbers are written, for every side of it: the server's forms (frmserver),
// the thin client (frmclient) and, later, the web server, which tells a browser the same. Nothing here depends on
// anything — no wx, no engine type — so whoever speaks the protocol includes it and nothing comes with it. A number
// below is never renumbered; a new one takes the next. The wire itself is described in docs/public/client-protocol.md.
//
// TWO FILES, ONE NUMBERING. This one is what a client of the application speaks — the thin client, the browser; the
// studio speaks it too, and its own beside it: its debugger, its schemas and views, the questions asked while a
// application is written (protocolStudio.h). Every number stays here, the studio's with the rest — the wire has
// one numbering — and a mode refuses one it does not offer.
//
// THE WIRE'S NAMES — each written in the message that carries it: ibProtocol::ib<Part> — a method's call and answer, a
// request, a schema, a view, a form — and ib<Part>::ib<Sub>, a message inside it. A message lists every field it has,
// so a name two messages share is written in both. A name misspelt where it is used is not an error anywhere: the
// server skips a field it does not know and the client reads an absent one as its default, so a typo is a silence.
// Spelt here, it is a compile error — and so is a field taken from a message that has none of that name.
namespace ibProtocol {

	// The version of the protocol — the newest both sides here speak; a client names its own at login, and the two go on
	// with the older. Raised when a change needs it, never for a field added: an absent field is its default.
	//   1  a patch is from the frame last sent;
	//   2  …and its View from the view last sent for the tab active NOW, when the client was sent one; else from the
	//      last frame's, as in 1. A client keeps each tab's view, puts the one of the tab the patch makes active in
	//      place (keeping the view it holds when it has none for that tab), and applies the patch's View to it; a frame
	//      sent whole begins the store again — back on a tab, it is sent what changed there, not the whole form.
	//   3  …and a state event (ibEvent::IsStateEvent) its control's State does not list in Subscribed is held by the
	//      client, the latest of each kind per control, and carried by its next call, whatever it is, as Pending — which
	//      the server applies, in order, before the call itself.
	//   4  …and a reset fetch (Direction Reset) may name Before: the server reads up to that many rows ahead of the page
	//      too, puts them first, and answers Before — how many of the rows stand ahead of it. An answer without Before is
	//      a server below 4: the client reads them itself, a second fetch.
	//   5  …and a table's State may carry Rows with the Version: the first page, as fetch would give it (rows as children,
	//      End, Before, Pictures), so the frame that opens the tab need not be followed by a fetch. A server below 5, or
	//      one that omits Rows, is answered with fetch, as before.
	//   6  …and the studio's debugger rides the protocol (ibDebug): a second connection of the same client, bound to it by
	//      the key the first asks for, carries the debugger's commands, answered at once, and the server's `debug`
	//      notifications — a stop, the stack, the locals — sent as they happen, not as a frame.
	//   7  …and the assistant's MCP rides it the same way (ibMcp): a connection of its own, bound by a key of its own.
	//   8  …and a button says where its picture stands (its PictureLocation): left or right of its caption, or a TILE -
	//      its picture large over its caption, and its State's Note under them - and how it is drawn (its View): a
	//      button or a hyperlink. A client below 8 draws a button with its picture on the left.
	//   9  …and a view's reads ride the same way (ibFetch): a connection of their own, bound by a key of their own, so a
	//      list's rows or a report's part read in the background never hold the client's calls up; fetch is answered
	//      beside them, on the client's own connection as on that one.
	//  10  …and the server decides a control's place in its layout: its State's Stretch, the axes it takes, which a client
	//      lays it out by. Its Proportion, Stretch and Border… are not sent, nor read by a client of 10 — a client below
	//      10 finds none of what it laid out by, a server below 10 sends no Stretch and nothing is stretched.
	//  11  …and a login is two calls, whatever version a client speaks: connect makes the client and its session —
	//      anonymous, nobody's yet — and reads the names the login window offers in it; login names that Client and lets
	//      a person into it, once — refused, the client ends, and the next try connects again. `users` is gone. NoSession
	//      is 410: 401 is the login's alone, the name or the password. Two versions meet at connect: a client below 11
	//      that logs in without it is refused in words, and so is a server that does not take it. Two builds meet there
	//      too: each names its Platform, and another is refused. A person's login has three answers: let in, 401, and
	//      Failed with its words (403 — a start that refused — has said itself).
	//  12  …and a value changed that moves no row is said by its row alone (a table's State, Changed): the rows' Version stays,
	//      and a client that reads them by it alone does not see the change.
	inline constexpr int Version = 12;

	// WHAT A CLIENT ASKS THE SERVER. On the wire a method is a name, as JSON-RPC has it; in code it is a type: the server
	// reads the name once (MethodFromName) and nothing past it compares strings. A name is never changed; a new method
	// takes a new one. Every answer but logout's, fetch's, a schema's own and a file's is the client's frame. A method's
	// fields are its message's below.
	enum class ibMethod {
		Unknown,        // a name the protocol does not have
		Connect,        // ibLogin: the client and its session, anonymous, and the names the login window offers. Names no Client
		Login,          // ibLogin
		Logout,         // {Client}
		Frame,          // {Client} → the frame (ibFrame)
		Schema,         // ibSchema
		Execute,        // ibExecute
		Event,          // ibEvent
		Respond,        // ibRequest: the answer to the frame's Request
		Fetch,          // ibFetch
		Activate,       // {Client, Tab} — Tab: the tab's id, its node's id in the frame's Tabs
		Close,          // {Client, Tab}
		Upload,         // ibFile
		Download,       // ibFile
		Open,           // ibFile
		Command,        // {Client, Command} → the frame: a command of the frame's Menu done on the active tab's document
		                // (Command: ibFrame::ibCommand); one not enabled now is refused
		Presentation,   // ibPresentation
		Picture,        // ibPicture
		Debug,          // ibDebug — answered at once, never the frame
		Mcp,            // ibMcp — never the frame
		Addresses,      // ibServed: the base's web addresses, and the connection told each change — names no Client
		Serve,          // ibServed: a request to one of them, answered — names no Client, never the frame
	};

	// The name a method goes by on the wire.
	inline const char* MethodName(ibMethod method)
	{
		switch (method) {
		case ibMethod::Unknown:      return "";
		case ibMethod::Connect:      return "connect";
		case ibMethod::Login:        return "login";
		case ibMethod::Logout:       return "logout";
		case ibMethod::Frame:        return "frame";
		case ibMethod::Schema:       return "schema";
		case ibMethod::Execute:      return "execute";
		case ibMethod::Event:        return "event";
		case ibMethod::Respond:      return "respond";
		case ibMethod::Fetch:        return "fetch";
		case ibMethod::Activate:     return "activate";
		case ibMethod::Close:        return "close";
		case ibMethod::Upload:       return "upload";
		case ibMethod::Download:     return "download";
		case ibMethod::Open:         return "open";
		case ibMethod::Command:      return "command";
		case ibMethod::Presentation: return "presentation";
		case ibMethod::Picture:      return "picture";
		case ibMethod::Debug:        return "debug";
		case ibMethod::Mcp:          return "mcp";
		case ibMethod::Addresses:    return "addresses";
		case ibMethod::Serve:        return "serve";
		}
		return "";
	}

	// …and the method a name means; Unknown for a name the protocol does not have.
	inline ibMethod MethodFromName(const char* name)
	{
		for (int method = static_cast<int>(ibMethod::Connect); method <= static_cast<int>(ibMethod::Serve); ++method) {
			if (std::strcmp(name, MethodName(static_cast<ibMethod>(method))) == 0)
				return static_cast<ibMethod>(method);
		}
		return ibMethod::Unknown;
	}

	// WHY A CALL IS REFUSED — what a client branches on; the text beside it is for a person and may change. On the wire
	// it is the JSON-RPC error's code — in the body, never an HTTP status: a WebSocket's messages and a call in process
	// have none, and a refusal must arrive the same by every transport. (The envelope's own — a message that is not
	// JSON-RPC, a method name the protocol does not have — is JSON-RPC's code, said by the port; a call in process has no
	// envelope, and a method it does not have is NotFound.) The numbers are HTTP's by meaning, so a client's author reads
	// them without a table; where two reasons share one, the method tells them apart (only login is refused for the
	// password or the start).
	enum class ibRefusal : int {
		None         = 0,
		BadParameter = 400,   // a parameter missing or malformed: Data not bytes, a part over the limit, a new file without a Name
		LoginRefused = 401,   // login: the user or the password — the client ended with it. The ONLY 401: what asks a
		                      // person for them, so no other refusal may be it
		NoSession    = 410,   // no such client, its session is gone, nobody is let into it yet, or the connection closed
		                      // under the call — connect and log in anew (it was 401, and a server that closed the socket
		                      // on a client of another build read to it as a wrong password: 2026-12-14)
		NoRight      = 403,   // the person has no right to it
		StartRefused = 403,   // login: the application refused to start for this person
		NotFound     = 404,   // no such client's thing: schema, command, item, tab, file, part, request
		NotNow       = 409,   // offered, but not now: the active document does not take the command
		Failed       = 500,   // the server could not do it: a part not written, a frame not drawn; connect and a person's
		                      // login: whatever kept the person out that is not the name or the password, in words
		Exception    = 520,   // the engine raised it doing the call — its words, for the person: a read that failed
	};

	// THE ENVELOPE — JSON-RPC 2.0's own.
	namespace ibRpc {

		inline constexpr const char* Version = "jsonrpc";
		inline constexpr const char* Id      = "id";
		inline constexpr const char* Method  = "method";
		inline constexpr const char* Params  = "params";
		inline constexpr const char* Result  = "result";
		inline constexpr const char* Error   = "error";
		inline constexpr const char* Code    = "code";
		inline constexpr const char* Message = "message";
		// A packet's names of the types its nodes are of — a field per clsid, its digits the name and the type's name the
		// value (OES-RPC: a node carries its clsid, and only the answer knows the application's names).
		inline constexpr const char* Types   = "types";

		// What the server says unasked — a notification's method: a client's frame changed by itself (params: Client).
		inline constexpr const char* Changed = "changed";
		// …and the debugger's news, to the client's debug connection (params: Client, Event and its fields — ibDebug).
		inline constexpr const char* Debug   = "debug";
		// …and what the assistant's server says unasked, to the client's MCP connection (params: Client, Message — ibMcp).
		inline constexpr const char* Mcp     = "mcp";
		// …and the base's web addresses, whole, each time they change, to every connection that asked for them (params:
		// Addresses — ibServed).
		inline constexpr const char* Addresses = "addresses";

	}

	// A NODE, as the wire writes one — and a patch's own words.
	namespace ibNode {

		inline constexpr const char* Id            = "NodeId";
		inline constexpr const char* Type          = "NodeType";
		inline constexpr const char* Children      = "NodeChildren";
		inline constexpr const char* Raw           = "NodeRaw";
		inline constexpr const char* Removed       = "NodeRemoved";
		inline constexpr const char* RemovedIds    = "NodeRemovedIds";
		inline constexpr const char* Order         = "NodeOrder";
		inline constexpr const char* ChildrenWhole = "NodeChildrenWhole";

	}

	// THE CONNECT, THE LOGIN, and what every call names. connect {[Mode][, Protocol][, Platform]} → Client, Protocol,
	// Platform, Users, Locale[, Logo][, Icon]: the client and its session, anonymous — asked nothing but its login and its
	// logout until a person is let in — and the names the login window offers, read in it. Mode: ibMode, Workspace when absent; Protocol:
	// the newest version the client speaks, 1 when absent — answered with the one both speak; Platform: the platform's
	// version with its build (GetPlatformVersion, core/build.h) — another is refused (Failed), and the client compares the
	// server's the same; the browser's page names its web server's, and one that names none is compared by nobody.
	// login {Client, User, Password[, Features][, Read]} → Client, Protocol, Features, and the frame: the person let into
	// that client's session, once — refused, the client ends with its session, and the next try connects again. A
	// workspace whose window is on also gets Token, once. Features on the request names what the client accepts;
	// FeatureResume there opts into the idempotency slot. {Token[, Protocol]} and no User, only while that client is
	// detached, → the previous Client, Protocol, Features, and no frame (the next frame {Since} is the patch). A token
	// login does not return Token again.
	namespace ibLogin {

		inline constexpr const char* User          = "User";
		inline constexpr const char* Password      = "Password";
		inline constexpr const char* Mode          = "Mode";
		inline constexpr const char* Protocol      = "Protocol";
		inline constexpr const char* Platform      = "Platform";  // connect's and its answer's: the platform's version with
		                                                          // its build, "2.0.0.3164" — as ibFrame's Platform
		inline constexpr const char* Features      = "Features";
		inline constexpr const char* FeatureResume = "resume";    // the same-process window only. A client names it in
		                                                          // Features to opt into the idempotency slot.
		inline constexpr const char* Read          = "Read";      // the schemas the client reads at its start ({Schema}),
		inline constexpr const char* Schema        = "Schema";    // answered beside the frame, each with its Schema
		inline constexpr const char* Client        = "Client";
		inline constexpr const char* Token         = "Token";     // the bearer, once, in the password login's answer. The
		                                                          // database keeps its hash (docs/public/client-protocol.md)
		inline constexpr const char* Users         = "Users";     // connect's answer: the names the login window offers
		inline constexpr const char* Locale        = "Locale";    // connect's and the login's answer: the language the
		                                                          // client's own words are said in - the base's
		                                                          // (core/localization/dictionary.h)
		inline constexpr const char* Logo          = "Logo";      // connect's answer to a workspace: the application's own
		                                                          // picture to start with, in place of the platform's splash,
		inline constexpr const char* Icon          = "Icon";      // …and the one its window stands under - their bytes, as
		                                                          // ibPicture's Picture; absent where it has none
		inline constexpr const char* FullName      = "FullName";  // …and the person the session is, as the client greets
		                                                          // them: the user's full name, else their name; empty in a
		                                                          // base with no users
		// …and every call after it: {Client[, Since][, Pending]}.
		inline constexpr const char* Since         = "Since";
		inline constexpr const char* Pending       = "Pending";   // (protocol 3) the state events held since the last call,
		                                                          // in the order done — each as an event's params; applied first

		// THE MODE a client works in — login's Mode: which application's frame it gets. The desktop had a program per
		// mode; the server has one door, and a client's frame is made for one mode.
		enum class ibMode : int {
			Workspace = 1,  // the application, as the workspace runs it
			Studio    = 2,  // the application, as the studio edits it
			Testing   = 3,  // the application's scenarios, run (protocolTesting.h)
		};

	}

	// THE FRAME — the client's window as the server draws it, and the answer's own beside it. Tabs, each a node (ibTab),
	// ActiveTab — the one shown, by its node's id, View — its form (ibForm) or its own view (ibView); Request — what the
	// server asks the person (ibRequest). command {Command[, Name]} — a command of its Menu done on the active tab's
	// document; activate and close {Tab}.
	namespace ibFrame {

		inline constexpr const char* Frame      = "Frame";
		inline constexpr const char* Patch      = "Patch";
		inline constexpr const char* Messages   = "Messages";   // ibMessage each
		inline constexpr const char* Clear      = "Clear";
		inline constexpr const char* Exit       = "Exit";       // the client is to go — Exit done
		inline constexpr const char* Close      = "Close";      // the client to close as the person closes it — its [X], asking
		inline constexpr const char* Raise      = "Raise";      // the client's window raised — a debugger left its loop
		inline constexpr const char* Title      = "Title";
		inline constexpr const char* Status     = "Status";
		// Drawn small beside the title: the application's compatibility version and the platform build serving it.
		inline constexpr const char* Version    = "Version";
		inline constexpr const char* Platform   = "Platform";
		inline constexpr const char* Menu       = "Menu";       // ibMenu each
		inline constexpr const char* Tabs       = "Tabs";       // ibTab each
		inline constexpr const char* ActiveTab  = "ActiveTab";
		inline constexpr const char* View       = "View";
		inline constexpr const char* Schemas    = "Schemas";    // the schemas the client's application offers
		inline constexpr const char* Templates  = "Templates";  // what the client opens and makes documents of — ibFile each
		inline constexpr const char* Request    = "Request";
		inline constexpr const char* MetaData   = "MetaData";   // the studio's: its application's tree, the node itself its
		                                                        // root row (ibSchema::ibMetaData)
		// An event of the answer: the rows of each object a door acted on (an edit, a new object, the one the tree selects
		// after a removal, a form editor's own), each as schema Properties writes them — the client shows them without
		// reading them.
		inline constexpr const char* Properties = "Properties";
		// (Also on the frame, under the settings window's own name — ibRequest::ibListSettings::Chosen: a value chosen
		// for a cell no window asked for, event Select, as that window's question carries it: Choice, Value.)

		inline constexpr const char* Language   = "Language";
		inline constexpr const char* Tab        = "Tab";        // activate, close: the tab's id
		inline constexpr const char* Command    = "Command";    // command: ibCommand
		inline constexpr const char* Name       = "Name";       // …SaveAs: the file's name

		// A menu item: a command of a schema, done as `schema {Schema, Command}` does it; its children, a submenu.
		namespace ibMenu {

			inline constexpr const char* Title        = "Title";
			inline constexpr const char* Separator    = "Separator";
			inline constexpr const char* Schema       = "Schema";
			inline constexpr const char* Command      = "Command";        // …that schema's command
			inline constexpr const char* Shortcut     = "Shortcut";       // its default key — the user's own go over it, client-side
			inline constexpr const char* Enabled      = "Enabled";
			inline constexpr const char* Picture      = "Picture";        // a core picture, by its id — a command's its own
			                                                              // (core/picturePredefined.h: Undo, Save, Quit…)

		}

		// A tab: its node's id is the tab's id; Kind — the view it is drawn with (ibView::ibKind; absent — a form).
		namespace ibTab {

			inline constexpr const char* Title    = "Title";
			inline constexpr const char* Icon     = "Icon";
			inline constexpr const char* Locked   = "Locked";
			inline constexpr const char* Kind     = "Kind";
			inline constexpr const char* Parent   = "Parent";
			inline constexpr const char* File     = "File";       // the file its document was saved as (SaveAs)
			inline constexpr const char* Commands = "Commands";   // the commands its document takes now
			inline constexpr const char* ReadOnly = "ReadOnly";   // what it shows takes no edit (its document's IsEditable)
			inline constexpr const char* Formats  = "Formats";    // what its document saves as — Title, Mask each
			inline constexpr const char* Mask     = "Mask";
			// THE PAGES OF A FORM, on its tab: the form itself first — Title — and what stands beside it — Page, Title,
			// Enabled each; none, no strip. One open is a tab as well, with the Page it is and its Parent: the client shows it
			// in the parent's place and not among the tabs. One picked — event {Tab: the form's, Event: Page, Args {Page}}, no
			// Page for the form itself.
			inline constexpr const char* Pages    = "Pages";
			inline constexpr const char* Page     = "Page";
			inline constexpr const char* Enabled  = "Enabled";

		}

		// A message to the person — and its place, when it has one (a script's failure): File, the external data tool's
		// or report's (none: the application's), Module by its address, Line from 1; its line double-clicked opens it there.
		namespace ibMessage {

			inline constexpr const char* Level  = "Level";   // ibLevel
			inline constexpr const char* Text   = "Text";
			inline constexpr const char* File   = "File";
			inline constexpr const char* Module = "Module";
			inline constexpr const char* Line   = "Line";

			// How a message is meant.
			enum class ibLevel : int {
				Information = 1,
				Warning     = 2,
				Error       = 3,
			};

		}

		// The commands — `command {Command}`, each done by the server; those whose subject is the client's (the field under
		// the focus) the server asks back of it (ibRequest::ibEdit). Named here the ones this client names itself: a
		// document's, which its doc manager does through the server (Undo, Redo, Save — a tab's Commands say which its
		// document takes now), Exit, which closing its window is, CloseAll, which its Window menu's Close All is, and
		// those an Edit request names.
		enum class ibCommand : int {
			Undo      = 1,
			Redo      = 2,
			Save      = 3,
			Close     = 4,
			Exit      = 6,
			Cut       = 7,
			Copy      = 8,
			Paste     = 9,
			Delete    = 10,
			SelectAll = 11,
			SaveAs    = 12,   // {Name}: saved as a file of that name — the tab's File, taken down to where the person keeps it
			CloseAll  = 13,   // every tab but the locked ones closed in one call — one kept keeps the rest
		};

	}

	// A FILE, going up and down. upload {Name, Data} → File: a new temporary file, Data its first part; {File, Data} →
	// File: its next part (Data: its bytes, a Binary). download {File, Part} → Name, Part, Parts, Data — the file's part, from 0, of
	// how many there are. open {File} → the frame: the file opened by the template its name says (the frame's
	// Templates — Title, Mask, Extension, OnlyOpen, Picture each); {Extension} → the frame: a new document of the
	// template that opens that extension.
	namespace ibFile {

		inline constexpr const char* File      = "File";        // an uploaded file's id
		inline constexpr const char* Name      = "Name";
		inline constexpr const char* Data      = "Data";        // a part going up or down, its bytes
		inline constexpr const char* Part      = "Part";        // download's: the part asked for, from 0
		inline constexpr const char* Parts     = "Parts";       // …and how many the file has
		inline constexpr const char* Extension = "Extension";   // a template's; open's, without a File: the template a new
		                                                        // document is made of
		inline constexpr const char* Title     = "Title";
		inline constexpr const char* Mask      = "Mask";        // a template's: what files it offers, Title beside it
		inline constexpr const char* OnlyOpen  = "OnlyOpen";    // a template's: it opens a file, and makes no new document
		inline constexpr const char* Picture   = "Picture";

	}

	// ⭐ A PICTURE IS NAMED BY ITS ID, EVERYWHERE — an answer carries the id alone, and the picture is loaded by this,
	// apart: picture {Pictures} → Pictures: the pictures of those ids, each {Id, Picture} (the PNG's bytes, a Binary) — a
	// backend one by its number (a registered picture, a class's own: its class id), an application's by its guid and its
	// version, `<guid>#<version>` (a changed picture is another version); several at once,
	// asked by a client that has not got them and kept by it. One there is none of comes back empty, not refused. A
	// picture with no id of its own (a file's) is not asked for: the field that names it holds its PNG instead.
	namespace ibPicture {

		inline constexpr const char* Pictures = "Pictures";
		inline constexpr const char* Id       = "Id";
		inline constexpr const char* Picture  = "Picture";

	}

	// presentation {Value[, Format]} → Text: a value as a person reads it, the server formatting it — Value: as the
	// server serialises a value (a field's state carries one).
	namespace ibPresentation {

		inline constexpr const char* Value  = "Value";
		inline constexpr const char* Format = "Format";   // the codes Format() takes
		inline constexpr const char* Text   = "Text";

	}

	// execute {Command[, Type]} — an object of the application, as the navigation executes it.
	namespace ibExecute {

		inline constexpr const char* Command = "Command";
		inline constexpr const char* Type    = "Type";

	}

	// fetch {Control, Request[, Form]} → what the control's Fetch writes: a table's rows, a sheet; {Tab, Request} — a
	// tab's own view's (ibView).
	namespace ibFetch {

		inline constexpr const char* Tab     = "Tab";
		inline constexpr const char* Control = "Control";
		inline constexpr const char* Form    = "Form";      // the Key of the form drawn, when it is not the tab's own
		inline constexpr const char* Request = "Request";
		// (protocol 9) the reads' own connection, bound as the debugger's is: fetch {Command: Channel} on the client's
		// connection → Channel, a key; fetch {Command: Listen, Channel} on a second connection of the same client binds
		// that one. No Command — a read, on either.
		inline constexpr const char* Command = "Command";
		inline constexpr const char* Channel = "Channel";   // Channel's answer, Listen's key

		enum class ibCommand : int {
			Channel = 1,   // → Channel
			Listen  = 2,   // {Channel}
		};

	}

	// THE ASSISTANT'S MCP (protocol 7) — protocol inside the protocol: the client's end only carries it, and what a message
	// means is the server's (frmserver/mcp). On a connection of its own, so a tool working does not hold the window up, and
	// bound as the debugger's is: mcp {Command: Channel} on the client's connection → Channel, a key; mcp {Command: Listen,
	// Channel} on a second connection of the same client binds that one — from then on mcp {Command: Message} is answered
	// on it and it is sent what the server says unasked, `mcp {Client, Message}`. Refused NoRight to a person whose roles
	// do not give the assistant (ibSchema::ibMcpServer). The client's session answers: their rights, their application.
	// …OR AT A WEB ADDRESS — the browser's way, having no port of its own: mcp {Command: Register} makes the session an
	// entry among the base's web addresses (ibServed, the kind MCP), answered on every web server that publishes the base
	// while the session lives, to a request presenting the token. What is not given is drawn; both are answered, for the
	// person to keep and give again next time. One per client: a second replaces the first; Unregister takes it off.
	// Registered, the person's server runs as it does with the client's port listening (the assistant window is there);
	// taken off, it stops.
	namespace ibMcp {

		inline constexpr const char* Command         = "Command";
		inline constexpr const char* Channel         = "Channel";          // Channel's answer, Listen's key
		inline constexpr const char* Message         = "Message";          // the JSON text, as MCP wrote it; empty - the headers alone asked of
		inline constexpr const char* ProtocolVersion = "ProtocolVersion";  // a Message's: the HTTP header it came with, MCP-Protocol-Version
		inline constexpr const char* Method          = "Method";           // …Mcp-Method
		inline constexpr const char* Name            = "Name";             // …Mcp-Name
		inline constexpr const char* Status          = "Status";           // a Message's answer: the HTTP status to carry it with
		inline constexpr const char* Path            = "Path";             // Register's: the address under the publication, mcp/<…>
		inline constexpr const char* Token           = "Token";            // …and what a request to it presents, Authorization: Bearer — 64 hex

		enum class ibCommand : int {
			Channel    = 1,    // → Channel
			Listen     = 2,    // {Channel}
			Message    = 3,    // {Message, ProtocolVersion, Method, Name} → {Message, Status}
			Register   = 4,    // {[Path, Token]} → {Path, Token}
			Unregister = 5,    // {}
		};

	}

	// THE ADDRESSES A BASE ANSWERS ON A WEB SERVER (core/net/servedAddress.h) — what the web server mounts under a
	// publication, and the requests that come there. Neither method names a Client: the web server is the transport,
	// and who is asking is the request's to say (its Authorization), the entry's kind decides.
	//   addresses {} → Addresses, each {Id, Path} — and the connection is SUBSCRIBED by the call itself: it is sent the
	//                  notification `addresses {Addresses}`, the whole list, each time the list changes; the list replaces
	//                  the one it holds. A connection with no notifier (an HTTP POST) is only answered.
	//   serve {Address, Prefix, Method, Path, Query, Headers, Body} → {Status, Headers, Body} — the request as it came,
	//                  handed to the entry's kind; the answer as the kind made it. An Address that names nothing is a
	//                  Status of 404, not a refusal: what a web server says.
	namespace ibServed {

		inline constexpr const char* Addresses = "Addresses";
		inline constexpr const char* Id        = "Id";        // an entry's identity, a guid's text
		inline constexpr const char* Path      = "Path";      // under the publication, no slash at either end: es/desk
		inline constexpr const char* Address   = "Address";   // serve: the entry asked, its Id
		inline constexpr const char* Prefix    = "Prefix";    // serve: the address up to the entry's path and the path (/trade/es/desk)
		inline constexpr const char* Method    = "Method";    // serve: as written — GET, POST, PUT
		inline constexpr const char* Query     = "Query";     // serve: as written, after the '?'
		inline constexpr const char* Headers   = "Headers";   // serve and its answer: a child each, Name and Value
		inline constexpr const char* Name      = "Name";
		inline constexpr const char* Value     = "Value";
		inline constexpr const char* Body      = "Body";      // serve and its answer: the bytes, as they are
		inline constexpr const char* Secure    = "Secure";    // serve: true when it came over TLS — https in what is answered
		inline constexpr const char* Status    = "Status";    // serve's answer: the HTTP status

	}

	// WHAT A PERSON DID WITH A CONTROL of a view — event {Control, Event[, Args][, Form]}, the control named by its
	// ControlId; Form: the Key of the form drawn, when it is not the tab's own (a start page's cell). {Tab, Event, Args} —
	// a tab's own view's (ibView), its Args that view's. A TABLE'S CELL IS A FIELD ON A ROW: the field's events name the
	// cell — Row (a handle) and Column (the column's control id) — and mean what they mean on a form's field.
	namespace ibEvent {

		inline constexpr const char* Tab      = "Tab";
		inline constexpr const char* Control  = "Control";
		inline constexpr const char* Form     = "Form";
		inline constexpr const char* Event    = "Event";      // ibKind
		inline constexpr const char* Args     = "Args";
		// …the Args a control's event carries:
		inline constexpr const char* Id       = "Id";         // Command, Action: the command's
		inline constexpr const char* Member   = "Member";     // Change: a switch's item, by its place among its Choices; one
		                                                      // offered for a text being typed (Text), by its place there
		inline constexpr const char* Text     = "Text";       // Change, Search, Find
		inline constexpr const char* Down     = "Down";       // Find: looked for below the current row (false — above it)
		inline constexpr const char* MatchCase = "MatchCase"; // Find: the case as written (false — aside)
		inline constexpr const char* WholeWord = "WholeWord"; // Find: the text a word of its own, not part of a longer one
		inline constexpr const char* Value    = "Value";      // Change: the value with its type, when the field holds one
		inline constexpr const char* Checked  = "Checked";    // Toggle
		inline constexpr const char* Page     = "Page";       // Page: the page picked, by its control id
		inline constexpr const char* Position = "Position";   // Move: the place it is dragged to; Change: where a slider
		                                                      // was let go
		inline constexpr const char* Holder   = "Holder";     // Move: the group a column now stands in — 0, the table
		inline constexpr const char* Row      = "Row";        // a table's row, by its handle; a spreadsheet's, from 1
		inline constexpr const char* Rows     = "Rows";       // Row: the rows picked out with it, by their handles, in the
		                                                      // order they stand; absent — that row alone
		inline constexpr const char* Column   = "Column";     // a table's column, by its control id
		inline constexpr const char* Col      = "Col";        // a spreadsheet's column, from 1
		inline constexpr const char* Width    = "Width";      // Resize: the width it asks for
		inline constexpr const char* PrintParameters = "PrintParameters"; // PageSetup: how it goes on paper
		                                                      // (ibPrintParametersMemory::WriteNode)

		enum class ibKind : int {
			Focus   = 1,    // the control became the active one
			Command = 2,    // an entry of its command bar pressed (Id — the entry's, on the bar or in a submenu), or of
			                // a button's group (Id — the one its Members wrote)
			Press   = 3,    // a button pressed: its command runs
			Input   = 4,    // typing started in a field: nothing committed, the object is modified; in a cell — its editor opened
			Change  = 5,    // a field's text committed (Text) — a cell's, and its edit is over
			Select  = 6,    // a field's Select button
			Open    = 7,    // the value opened: a field's Open button, a caption's link; a table's row (Row, no Column) —
			                // double-click / Enter
			Clear   = 8,    // a field's Clear button
			Toggle  = 9,    // a check box toggled (Checked)
			Page    = 10,   // a notebook page picked (Page: its control id)
			Move    = 11,   // dragged to another place: a notebook page's tab (Position); a table's column (Column, Holder:
			                // the group or 0, Position)
			Row     = 12,   // a table's cursor moved (Row: its handle; Column — across to that column), or the rows
			                // picked out with it changed (Rows, where the table takes several: ibTable::SelectionMode)
			Sort    = 13,   // a table's column header clicked (Column: its control id)
			Cell    = 14,   // a spreadsheet cell clicked (Row, Col)
			Resize  = 15,   // a table column's edge dragged (Column, Width: the width it asks for)
			Action  = 16,   // one of the control's own commands, picked in its context menu (Id: the command's — a table's
			                // standard commands, its State's ContextMenu)
			Search  = 17,   // the search field of its command bar typed into (Text: what it holds now — empty, nothing is
			                // looked for)
			Find    = 18,   // Find pressed over it (Text, Down, MatchCase, WholeWord): a table's next cell holding the text becomes
			                // the current one — nothing narrowed, the cursor put on it (CurrentRow, CurrentColumn)
			PageSetup = 19, // a spreadsheet's Page Setup in the print window (PrintParameters — how it goes on paper
			                // now): the document takes it, printed or not, and keeps it under its print parameters' key
			AutoComplete = 20, // the text as it stands while it is typed (Text), after a pause — from a field subscribed to it, a
			                // cell of a column that is: the answer's State says what it may be (AutoComplete)
		};

		// The word an event goes by where it is written by hand (an assistant's call), as MethodName is a method's — the
		// wire carries the number.
		inline const char* KindName(ibKind event)
		{
			switch (event) {
			case ibKind::Focus:        return "Focus";
			case ibKind::Command:      return "Command";
			case ibKind::Press:        return "Press";
			case ibKind::Input:        return "Input";
			case ibKind::Change:       return "Change";
			case ibKind::Select:       return "Select";
			case ibKind::Open:         return "Open";
			case ibKind::Clear:        return "Clear";
			case ibKind::Toggle:       return "Toggle";
			case ibKind::Page:         return "Page";
			case ibKind::Move:         return "Move";
			case ibKind::Row:          return "Row";
			case ibKind::Sort:         return "Sort";
			case ibKind::Cell:         return "Cell";
			case ibKind::Resize:       return "Resize";
			case ibKind::Action:       return "Action";
			case ibKind::Search:       return "Search";
			case ibKind::Find:         return "Find";
			case ibKind::PageSetup:    return "PageSetup";
			case ibKind::AutoComplete: return "AutoComplete";
			}
			return "";
		}

		// …and the event a word means; 0 for a word that is none.
		inline ibKind KindFromName(const char* name)
		{
			for (int event = static_cast<int>(ibKind::Focus); event <= static_cast<int>(ibKind::AutoComplete); ++event) {
				if (std::strcmp(name, KindName(static_cast<ibKind>(event))) == 0)
					return static_cast<ibKind>(event);
			}
			return static_cast<ibKind>(0);
		}

		// ⭐ AN EVENT THAT SAYS WHERE THE PERSON IS — the control in focus, the table's cursor, a notebook's page, typing begun,
		// a column's place and width. Nothing on the server has to run for it unless the server is subscribed to it (the State's
		// Subscribed), so it waits for the client's next call (protocol 3, Pending): a walk down a list with the arrow keys
		// is one record, not a call a row. Every other event is something done, and goes at once.
		inline bool IsStateEvent(ibKind event)
		{
			switch (event) {
			case ibKind::Focus:
			case ibKind::Input:
			case ibKind::Page:
			case ibKind::Row:
			case ibKind::Move:
			case ibKind::Resize:
				return true;
			default:
				return false;
			}
		}

	}

	// WHAT THE SERVER ASKS THE PERSON — the frame's Request, by its Kind; answered with respond {Id, Response}, the
	// Response that kind's message's.
	namespace ibRequest {

		inline constexpr const char* Id       = "Id";
		inline constexpr const char* Kind     = "Kind";       // ibKind
		inline constexpr const char* Response = "Response";

		enum class ibKind : int {
			Message          = 1,    // ibMessage
			Choice           = 2,    // ibChoice
			Edit             = 4,    // ibEdit
			File             = 5,    // ibFile
			// 6 was the window of what to enter on an object's basis: a submenu of its form's bar now.
			ViewMode         = 7,    // ibViewMode
			SavedSettings    = 8,    // ibSavedSettings
			Menu             = 9,    // ibMenu
			FormEditor       = 10,   // ibFormEditor
			ListSettings     = 11,   // ibListSettings
			SimpleChoice     = 12,   // ibSimpleChoice
			ComposerSettings = 13,   // ibComposerSettings
			Error            = 14,   // ibError
			Print            = 15,   // ibPrint
			Schedule         = 16,   // ibSchedule
			ApplyChange      = 17,   // ibApplyChange
			ObjectKind       = 18,   // ibObjectKind
			PredefinedSelector = 19, // ibPredefinedSelector
			Search           = 20,   // ibSearch
			TypeSelector     = 21,   // ibTypeSelector
			FieldChoice      = 22,   // ibFieldChoice
			Launch           = 23,   // ibLaunch
		};

		// Text, Caption, Style (ibStyle's flags) → Button (the ibStyle button pressed: Yes, No, OK, Cancel).
		namespace ibMessage {

			inline constexpr const char* Text    = "Text";
			inline constexpr const char* Caption = "Caption";
			inline constexpr const char* Style   = "Style";
			inline constexpr const char* Button  = "Button";

			// The buttons, the picture and the place - flags, and the button pressed as one of them. The numbers are
			// wx's (wxOK, wxYES … wx/defs.h): the desktop draws by them as they come, and the wire carried them before
			// they were named here.
			namespace ibStyle {

				inline constexpr int Centre          = 0x0001;
				inline constexpr int Yes             = 0x0002;
				inline constexpr int OK              = 0x0004;
				inline constexpr int No              = 0x0008;
				inline constexpr int Cancel          = 0x0010;
				inline constexpr int YesNo           = Yes | No;
				inline constexpr int NoDefault       = 0x0080;   // Enter answers No: what is asked cannot be undone
				inline constexpr int IconWarning     = 0x0100;
				inline constexpr int IconError       = 0x0200;
				inline constexpr int IconQuestion    = 0x0400;
				inline constexpr int IconInformation = 0x0800;

			}

		}

		// Caption and children Id, Caption, Picture, Selected → Id — one of those offered; none — cancelled. With Multiple →
		// Ids — those of them ticked. With Quick — no window: the desktop's quick choice, the items dropped under the field
		// pressed (a reference's, or those that match what was typed); none — dismissed.
		namespace ibChoice {

			inline constexpr const char* Caption  = "Caption";
			inline constexpr const char* Id       = "Id";
			inline constexpr const char* Picture  = "Picture";
			inline constexpr const char* Selected = "Selected";
			inline constexpr const char* Multiple = "Multiple";   // several may be chosen — answered with Ids
			inline constexpr const char* Ids      = "Ids";
			inline constexpr const char* Quick    = "Quick";      // dropped under the field pressed, not a window

		}

		// Command (ibFrame::ibCommand: Cut … SelectAll) — done to the field under the focus → nothing.
		namespace ibEdit {

			inline constexpr const char* Command = "Command";

		}

		// Caption and children Title, Mask — a file of the person's chosen, uploaded → File; none — cancelled. With File and
		// its Name — that one of the server's taken down where the person chose, offered under that name → Done; none —
		// cancelled. With Name alone — the PLACE the person keeps a file still to be made, asked before it is made (a
		// database dump: asked after it, the person waited through it unasked, Max 2026-12-17) → Place; none — cancelled.
		// With File and Place — taken down there, no dialog → Done. A Place is the client's own id for what the person
		// chose, good once: one it did not hand out takes nothing down.
		namespace ibFile {

			inline constexpr const char* Caption = "Caption";
			inline constexpr const char* Title   = "Title";
			inline constexpr const char* Mask    = "Mask";
			inline constexpr const char* File    = "File";
			inline constexpr const char* Name    = "Name";      // with File: the name it is offered under; alone: the place asked
			inline constexpr const char* Place   = "Place";
			inline constexpr const char* Done    = "Done";

		}

		// The desktop's wxTableViewModeDialog: Picture (the window's), Mode (ibForm::ibTable::ibViewMode) — the one in force
		// → Mode — the one chosen; none — cancelled.
		namespace ibViewMode {

			inline constexpr const char* Picture = "Picture";
			inline constexpr const char* Mode    = "Mode";

		}

		// The desktop's ibDialogSavedSettings: Mode, Key, Default and children Id, Caption — the shelf → Act, Id, Name —
		// done by the server, which asks again with the shelf as it now stands and Done; none — closed.
		namespace ibSavedSettings {

			inline constexpr const char* Mode    = "Mode";      // ibMode
			inline constexpr const char* Key     = "Key";
			inline constexpr const char* Default = "Default";   // the entry restored on open
			inline constexpr const char* Id      = "Id";
			inline constexpr const char* Caption = "Caption";
			inline constexpr const char* Act     = "Act";       // ibAct: what was done to the shelf
			inline constexpr const char* Name    = "Name";
			inline constexpr const char* Done    = "Done";      // the shelf asked again: how the act before went

			// What the window is opened for.
			enum class ibMode : int {
				Save    = 0,
				Restore = 1,
			};

			// What the window did to the shelf.
			enum class ibAct : int {
				Save    = 1,   // what is in force put into Id (none — a new entry), named Name
				Restore = 2,   // Id put in force
				Default = 3,   // Id restored on open (none — nothing)
				Rename  = 4,   // Id named Name
				Remove  = 5,   // Id dropped
			};

		}

		// The desktop's popup menu at the cursor: children Id, Caption, Checked, Enabled (false — greyed) and their own
		// children — a submenu → Id — the item picked; none — dismissed.
		namespace ibMenu {

			inline constexpr const char* Id      = "Id";
			inline constexpr const char* Caption = "Caption";
			inline constexpr const char* Checked = "Checked";
			inline constexpr const char* Enabled = "Enabled";

		}

		// The desktop's ibDialogFormEditor over the active tab's form, its controls as the frame has them: Picture,
		// HasSetting, Result (the act before's), Classes (Name, Picture) → Act — Apply with Controls (Control, Position and
		// the allowed properties — a saved form setting's shape) — done by the server, which asks again; none — closed.
		namespace ibFormEditor {

			inline constexpr const char* Picture    = "Picture";
			inline constexpr const char* HasSetting = "HasSetting";   // a setting of the person's is saved for this form
			inline constexpr const char* Result     = "Result";       // ibResult: how a save or a reset went
			inline constexpr const char* Classes    = "Classes";      // the classes a control may be made of
			inline constexpr const char* Name       = "Name";
			inline constexpr const char* Act        = "Act";          // ibAct
			inline constexpr const char* Controls   = "Controls";
			inline constexpr const char* Control    = "Control";
			inline constexpr const char* Position   = "Position";     // where a control stands among its siblings

			// What the editor did.
			enum class ibAct : int {
				Apply = 1,   // the form as Controls say it stands, put on
				Save  = 2,   // the person's arrangement saved for this form
				Reset = 3,   // …and dropped: the form comes back as the author made it on the next open
			};

			// How a save or a reset of a form's setting went (the server's ibFormSettingsResult).
			enum class ibResult : int {
				Ok        = 0,
				NoStorage = 1,   // no settings in this session
				NoAddress = 2,   // a form generated from its data — nothing to keep a setting under
				Refused   = 3,
			};

		}

		// The desktop's ibDialogListSettings over a table's model: Settings — the setting in force, as
		// ibSettingsDescriptionMemory writes it — Fields, its columns (children Name, Presentation, Id, Type — as
		// ibTypeDescriptionMemory writes it — Available, Picture), and References: which types are references and to what
		// (children Type — its class id as text — Targets, the metaobjects, and Value, its empty value as a value is written:
		// read as the server reads it, `CatalogRef.Goods.EmptyRef` in the studio; none for a family) → Settings — the
		// setting edited, which the server puts on and asks no more; Error beside the setting when it refused one; none —
		// cancelled. On the way: an Act (ibAct), asked again with what it brought.
		namespace ibListSettings {

			inline constexpr const char* Settings     = "Settings";
			inline constexpr const char* Fields       = "Fields";
			inline constexpr const char* Name         = "Name";
			inline constexpr const char* Presentation = "Presentation";   // how a field reads — its synonym; none: its name.
			                                                              // A value's: how it reads, as the server's GetString
			inline constexpr const char* Id           = "Id";
			inline constexpr const char* Type         = "Type";
			inline constexpr const char* Available    = "Available";      // a field the options of the base leave to it
			inline constexpr const char* Picture      = "Picture";
			inline constexpr const char* References   = "References";
			inline constexpr const char* Targets      = "Targets";        // the metaobjects a reference type points at
			inline constexpr const char* Expanded     = "Expanded";       // the fields of the targets a reference field opened on
			inline constexpr const char* Error        = "Error";          // why the server refused the setting it was given
			inline constexpr const char* Act          = "Act";            // ibAct
			inline constexpr const char* Choice       = "Choice";         // which choice a value answers — a number the client
			                                                              // took it by
			inline constexpr const char* Chosen       = "Chosen";         // a value chosen on the server's choice form: Value,
			                                                              // Choice
			inline constexpr const char* Value        = "Value";

			// What the window asked on the way.
			enum class ibAct : int {
				Expand = 1,   // a reference field opened: the fields of its Targets — asked again with Expanded, their fields
				              // (children as Fields') and their References
				Choose = 2,   // a value of a type of the server's chosen (Type — its class id as text, or, a cell that stands on
				              // no type yet — several, a family — its type whole as a field's, the type then asked here; Value —
				              // the one held, Choice — the number the client asks it under): its quick choice, or its choice form — a tab
				              // like any other, in the studio its declared values (ibPredefinedSelector); what is chosen
				              // comes back in the window's question as Chosen (Choice, and Value with its Presentation
				              // beside {t, v}), whenever it is
				Save   = 3,   // a report's alone — the whole composition put into a file of the person's, Settings — as the window has
				              // them now — its default ones
				Load   = 4,   // …and read from one: asked again as it was, or with Loaded (ibComposerSettings)
			};

		}

		// The desktop's ibTypeControlFactory::SimpleChoice under the field pressed: Value — its value with its type ({t, v}),
		// a number (the calculator) or a date (the calendar) → Value — the one chosen; none — dismissed.
		namespace ibSimpleChoice {

			inline constexpr const char* Value = "Value";

		}

		// The desktop's type picker over a field holding a type description (a characteristic's Type): Value — the
		// description now, as ibTypeDescriptionMemory writes it; Classes — the types it may take, each once, as the
		// application names and draws them (ibSchema::ibProperties: Type, Name, Picture) → Value — the description edited;
		// none — cancelled.
		namespace ibTypeSelector {

			inline constexpr const char* Value   = "Value";
			inline constexpr const char* Classes = "Classes";

		}

		// The settings window's field picker, alone, over a cell holding a field (a composition field — a settings table's):
		// Fields — the source's, as a settings window's (ibListSettings: Name, Presentation, Id, Type, Available, Picture),
		// References — which of their types are references, Path — the field held now → Value — the field chosen ({t, v});
		// none — closed. On the way: a reference opened, as a settings window's (ibListSettings::ibAct::Expand → Expanded).
		namespace ibFieldChoice {

			inline constexpr const char* Fields     = "Fields";
			inline constexpr const char* References = "References";
			inline constexpr const char* Path       = "Path";
			inline constexpr const char* Value      = "Value";

		}

		// The desktop's ibDialogComposerSettings over a report's model: as ibListSettings, and Composition — the composition
		// it arranges, as ibCompositionDescriptionMemory writes it; Fields — those its query offers (Presentation — the
		// caption its source gives one) → as ibListSettings; the report waits for Compose
		// (ibForm::ibSpreadsheet::ibComposeState::Outdated). On the way: the same acts (ibListSettings::ibAct).
		namespace ibComposerSettings {

			inline constexpr const char* Composition = "Composition";
			inline constexpr const char* Loaded      = "Loaded";   // the composition, and the setting beside it, are a file's, read just
			                                                       // now: the window shows them in place of its own, and OK takes them

		}

		// The desktop's ibDialogError over a script's failure: Picture (the window's), Text — the error with its call stack
		// → Act; none — closed, as Close window.
		namespace ibError {

			inline constexpr const char* Picture = "Picture";
			inline constexpr const char* Text    = "Text";
			inline constexpr const char* Act     = "Act";   // ibAct

			// What the person chose. The answers are CUMULATIVE, as the desktop's were: each one does what the one before
			// it does, and more.
			enum class ibAct : int {
				CloseWindow  = 1,   // the error kept in the messages
				GotoStudio = 2,   // …and sent to the studio debugging this base
				CloseProgram = 3,   // …and the client goes
			};

		}

		// The desktop's PrintSpreadsheetDocument over a script's sheet: Sheet — as a spreadsheet's fetch writes it,
		// PrintParameters — how the document says it goes on paper (ibPrintParametersMemory::WriteNode),
		// ShowPrintDlg — the system's printer dialog first, or straight to the printer, PrinterName — the document's
		// printer, empty for the machine's own → Done — whether it was printed (not: the dialog cancelled, or the printer
		// failed).
		namespace ibPrint {

			inline constexpr const char* Sheet = "Sheet";
			inline constexpr const char* PrintParameters = "PrintParameters";
			inline constexpr const char* ShowPrintDlg = "ShowPrintDlg";
			inline constexpr const char* PrinterName = "PrinterName";
			inline constexpr const char* Done  = "Done";

		}

		// The desktop's ibDialogJobSchedule over a form's schedule: Schedule — as ibJobScheduleDescriptionMemory writes it →
		// Schedule — the one edited (the form is modified); none — cancelled.
		namespace ibSchedule {

			inline constexpr const char* Schedule = "Schedule";

		}

		// A table's advanced search — a settings window over one condition, asked as one (IsSettingsRequest): Picture (the
		// window's), Fields — the columns it may look in, as a settings window's fields (ibListSettings: Name — its field,
		// Presentation — its header, Id — the column, Type; Value — what the current row holds in it, {t, v}, its
		// Presentation beside), References — which of their types are references, Column — the one the cursor stands on,
		// How → Column, How, Value — the
		// text looked for (Begins, Contains, Exact), or the value ({t, v}: Value); none — closed. A value of the server's
		// choosing is chosen on the way as a settings window's (ibListSettings::ibAct::Choose → Chosen).
		namespace ibSearch {

			inline constexpr const char* Picture    = "Picture";
			inline constexpr const char* Fields     = "Fields";
			inline constexpr const char* References = "References";
			inline constexpr const char* Column     = "Column";
			inline constexpr const char* Value      = "Value";
			inline constexpr const char* How        = "How";   // ibHow

			// How it is looked for.
			enum class ibHow : int {
				Begins   = 1,   // the text at the start of the field
				Contains = 2,   // the text anywhere in it
				Exact    = 3,   // the text the whole field
				Value    = 4,   // the value itself, of the column's type
			};

		}

	}

	// A DIALOG OF THE DESKTOP HELD AS DATA — `schema {Schema}` shows it, `schema {Schema, Command, Args}` does what was
	// picked in it; one the client's mode does not offer is refused, and with a Command the answer is the frame. Which
	// of them a client's application offers is the frame's Schemas.
	namespace ibSchema {

		inline constexpr const char* Schema  = "Schema";    // ibKind
		inline constexpr const char* Command = "Command";   // ibCommand, or the schema's own
		inline constexpr const char* Args    = "Args";

		enum class ibKind : int {
			AllFunctions = 1,    // ibAllFunctions
			ActiveUser   = 2,    // ibActiveUser
			Sections     = 3,    // ibSections
			About        = 4,    // ibAbout
			AuditLog     = 5,    // both modes': the registration journal — shows nothing; command Open opens its tab
			                     // (ibView::ibKind::AuditLog)
			Debugging    = 6,    // ibDebugging
			McpServer    = 7,    // ibMcpServer
			UserList     = 8,    // ibUserList
			MetaData     = 9,    // ibMetaData
			Properties   = 10,   // ibProperties
			Languages    = 11,   // ibLanguages
			Predefined   = 12,   // ibPredefined
			ObjectText   = 13,   // ibObjectText
			HomePage     = 14,   // ibHomePage
			Debugger     = 15,   // ibDebugger
			Database     = 16,   // the studio's base as a whole (Administration → Restore, Dump, Clear database) — shows
			                     // nothing; commands Load — restored from a file the person is asked for
			                     // (ibRequest::ibFile), every session of the base closed after; Save — the place asked
			                     // first (Place), then dumped and taken down there; Clear — asked first. Each said to the
			                     // person by the server
			Assistant    = 17,   // the studio's assistant window (Administration) — shows nothing; command Open opens its
			                     // tab (ibView::ibKind::Assistant). Allowed while the base's assistant access is running
			ApplicationCompare = 18, // ibApplicationCompare — the walk of two applications; command Merge applies the ops chosen
			Types        = 19,   // ibTypes
			Style        = 20,   // both modes': the theme the interface is painted in — the CLIENT'S, kept on its machine (Max,
			                     // 2026-11-24: "nothing is kept on the backend, the client decides as it starts"). The
			                     // server places it in Tools and answers nothing of it: a client shows its own window
			WebAddress   = 21,   // ibWebAddress (protocolStudio.h) — the studio's: what the base answers on a web server
			Scenarios    = 23,   // ibScenarios (protocolTesting.h) — the testing application's: the scenarios, run as whom
		};

		// A schema's own commands — `schema {Schema, Command, Args}`. All functions and Sections take the one: Open
		// {Item, Type} — an item they show, opened as the navigation opens it. Debugging takes Start and Stop; McpServer
		// takes them and Save; Active users, the studio's, Kick, Reload and Release; the users Save and Remove; the
		// studio's inspector (Properties) Save; its predefined values editor Create, Set and Remove; its texts
		// (ObjectText) Save, and so the home page (HomePage); the base (Database) Load, Save and Clear; the assistant window
		// (Assistant) Open; ApplicationCompare Merge; the web addresses (WebAddress) Create and Remove. The studio's tree has its own (ibMetaData::ibCommand), and so its debugger's store.
		enum class ibCommand : int {
			Open    = 1,
			Start   = 2,
			Stop    = 3,
			Save    = 4,
			Kick    = 5,
			Reload  = 6,
			Release = 7,
			Remove  = 8,
			Create  = 9,
			Set     = 10,
			Load    = 11,
			Clear   = 12,
			Merge   = 13,  // ApplicationCompare: apply selected Add/Delete/Replace ops
		};

		// The runtime's: Groups (Title, Icon) of items (Item, Title, Icon); command Open {Item, Type}.
		namespace ibAllFunctions {

			inline constexpr const char* Groups = "Groups";
			inline constexpr const char* Title  = "Title";
			inline constexpr const char* Icon   = "Icon";
			inline constexpr const char* Item   = "Item";
			inline constexpr const char* Type   = "Type";

		}

		// Both modes': Sessions (User, Program, Type, Started, Computer, Session, Activity, Picture) and Locks
		// (Namespace, Key, Mode, User, Acquired, Lock); the studio's commands Kick {Session} — that session closed,
		// Reload {Session} — its clients reloaded, Release {Lock} — that lock released by force.
		namespace ibActiveUser {

			inline constexpr const char* Icon        = "Icon";
			inline constexpr const char* Sessions    = "Sessions";
			inline constexpr const char* User        = "User";
			inline constexpr const char* Program     = "Program";
			inline constexpr const char* Type        = "Type";
			inline constexpr const char* Picture     = "Picture";
			inline constexpr const char* Started     = "Started";
			inline constexpr const char* Computer    = "Computer";
			inline constexpr const char* Session     = "Session";
			inline constexpr const char* Activity    = "Activity";
			inline constexpr const char* Locks       = "Locks";
			inline constexpr const char* Namespace   = "Namespace";
			inline constexpr const char* Key         = "Key";
			inline constexpr const char* Mode        = "Mode";
			inline constexpr const char* Acquired    = "Acquired";
			inline constexpr const char* Lock        = "Lock";

		}

		// The runtime's section panel: Sections (ibNode::Id, Title, Picture) with their Blocks (Column, Title, Picture,
		// Tooltip) of items (Item, Title, Icon, Type); command Open {Item, Type}.
		namespace ibSections {

			inline constexpr const char* Sections = "Sections";
			inline constexpr const char* Title    = "Title";
			inline constexpr const char* Picture  = "Picture";
			inline constexpr const char* Blocks   = "Blocks";
			inline constexpr const char* Column   = "Column";    // ibColumn
			inline constexpr const char* Tooltip  = "Tooltip";
			inline constexpr const char* Item     = "Item";
			inline constexpr const char* Icon     = "Icon";
			inline constexpr const char* Type     = "Type";

			// The column a block stands in.
			enum class ibColumn : int {
				Left  = 1,
				Right = 2,
			};

		}

		// Both modes': Build, Picture, Database, Program, User, UserLocale, Locale and Plugins (Name, Version). Locale is
		// the platform's language — the base's, else the process's; UserLocale the one the session is spoken to in — its
		// user's, else that one (ibSession::GetLocale). And what the application says of itself, each word only when it is
		// filled: Application — its caption, there while any other is, — BriefInformation, DetailedInformation, Copyright,
		// VendorInformationAddress and ApplicationInformationAddress. The application wrote them, so a client opens an address
		// of http or https alone and shows any other as the text it is.
		namespace ibAbout {

			inline constexpr const char* Build       = "Build";
			inline constexpr const char* Picture     = "Picture";
			inline constexpr const char* Database    = "Database";
			inline constexpr const char* Program     = "Program";
			inline constexpr const char* User        = "User";
			inline constexpr const char* UserLocale  = "UserLocale";
			inline constexpr const char* Locale      = "Locale";
			inline constexpr const char* Plugins     = "Plugins";
			inline constexpr const char* Name        = "Name";
			inline constexpr const char* Version     = "Version";

			inline constexpr const char* Application                   = "Application";
			inline constexpr const char* BriefInformation              = "BriefInformation";
			inline constexpr const char* DetailedInformation           = "DetailedInformation";
			inline constexpr const char* Copyright                     = "Copyright";
			inline constexpr const char* VendorInformationAddress      = "VendorInformationAddress";
			inline constexpr const char* ApplicationInformationAddress = "ApplicationInformationAddress";

		}

		// Debugging in the current session — the runtime's options: whether it is on, and whether it may be switched;
		// commands Start and Stop.
		namespace ibDebugging {

			inline constexpr const char* Debugging = "Debugging";   // the session's process listens for the studio
			inline constexpr const char* Allowed   = "Allowed";     // …and may be switched now: not on the application server,
			                                                        // not while a start waits for the studio

		}

		// The assistant access, the person's: Enabled, Address, Port, Token — where their client listens (it does the
		// listening: ibMcp), whether it does, and what a person hands their tool. Command Save {…} — kept as the person's;
		// a token not made yet is made here. A person's roles not giving the assistant — no such schema (AccessRight).
		namespace ibMcpServer {

			inline constexpr const char* Allowed  = "Allowed";
			inline constexpr const char* Running  = "Running";   // the person's server runs: a transport listens — the
			                                                     // client's port, or the browser's web address (ibMcp Register)

		}

		// Both modes': the application's Languages (Guid, Title, Code[, Default — true on the application's own
		// language, its DefaultLanguage; absent elsewhere]) — what a translated text is written in (the translation
		// window's boxes, a user's record's choice).
		namespace ibLanguages {

			inline constexpr const char* Tab       = "Tab";
			inline constexpr const char* Languages = "Languages";
			inline constexpr const char* Guid      = "Guid";
			inline constexpr const char* Title     = "Title";
			inline constexpr const char* Code      = "Code";
			inline constexpr const char* Default   = "Default";

		}

	}

	// A TAB'S OWN VIEW — what the client draws a tab with when it is not a form: the tab's Kind. Its View carries State
	// and the view's own; it is fetched by the tab (fetch {Tab, Request}), and what the person did goes back as
	// event {Tab, Event, Args}.
	namespace ibView {

		inline constexpr const char* State    = "State";
		inline constexpr const char* MetaData = "MetaData";   // an external file's tree (DataTool, Report): its rows,
		                                                      // as the frame's MetaData; its doors — schema MetaData with the Tab

		enum class ibKind : int {
			Form             = 1,
			Text             = 2,    // ibText
			Spreadsheet      = 3,    // ibForm::ibSpreadsheet
			AuditLog         = 4,    // ibAuditLog
			DataTool         = 5,    // the studio's tree of an external file — of a data tool, of a report: MetaData
			Report           = 6,
			Module           = 7,    // ibModule
			FormDesigner     = 8,    // ibFormDesigner
			Interface        = 9,    // ibCheckTree: a section's — the objects in it
			SharedAttribute  = 10,   // ibCheckTree: a shared attribute's — the objects that carry it
			FeatureOption    = 11,   // ibCheckTree: a feature option's — the objects and their fields and tables it hides
			                         // while off
			Role             = 12,   // ibCheckTree: a role's — every object that has rights, with its Roles
			Assistant        = 13,   // ibAssistant
			Composer         = 14,   // ibComposer
			Application      = 15,   // an application file (or the database's copy) browsed read-only: MetaData
			HomePage         = 16,   // ibHomePage: the start page — the forms the application places on it
			Profile          = 17,   // ibProfile: what a measurement measured — the tab its end opens
			ScenarioList     = 18,   // the scenarios attached to the base (protocolTesting.h) — read by the schema, nothing drawn
			Scenario         = 19,   // ibModule: the studio's of one scenario — its module, and {Scenario}: run from there
		};

		// Text, ReadOnly; what was typed handed back as event {Tab, Event: Change, Args: {Text}}.
		namespace ibText {

			inline constexpr const char* Text     = "Text";
			inline constexpr const char* ReadOnly = "ReadOnly";

		}

		// THE REGISTRATION JOURNAL — its rows fetched by the tab, newest first, by the filter {From, To, Level, User,
		// Session, Source, Event, Ref, Search, Offset, Count} — each row Time, Level (the core logger's), Session, User,
		// Host, Source, Event, Message, Ref, RefMeta; a row's object opened as event Open {Ref, RefMeta}.
		namespace ibAuditLog {

			inline constexpr const char* From    = "From";      // ms since the epoch, inclusive — 0: no bound
			inline constexpr const char* To      = "To";        // …exclusive
			inline constexpr const char* Level   = "Level";
			inline constexpr const char* User    = "User";
			inline constexpr const char* Session = "Session";
			inline constexpr const char* Source  = "Source";
			inline constexpr const char* Event   = "Event";
			inline constexpr const char* Search  = "Search";    // a part of the message
			inline constexpr const char* Offset  = "Offset";    // the rows skipped — Count read after them
			inline constexpr const char* Count   = "Count";
			inline constexpr const char* Time    = "Time";      // a row's: ms since the epoch
			inline constexpr const char* Host    = "Host";
			inline constexpr const char* Message = "Message";
			inline constexpr const char* Ref     = "Ref";       // …the object it is about: its guid
			inline constexpr const char* RefMeta = "RefMeta";   // …and its metaobject's application metaId (core/appMetaId.h) — 0: a user (sys_user)

		}

		// The studio's assistant window — the exchange with the assistant access: State {Waiting, Pending}, Rows — the
		// transcript, an entry a row (Text); what the person writes — event {Tab, Event: Change, Args: {Text}}.
		namespace ibAssistant {

			inline constexpr const char* Waiting = "Waiting";   // what the person sent has no answer yet
			inline constexpr const char* Pending = "Pending";   // the messages left for an assistant that none has collected
			inline constexpr const char* Rows    = "Rows";
			inline constexpr const char* Text    = "Text";

		}

		// The studio's editor of a report's composer — the composition panel: State {ReadOnly}, Composition — the
		// composer's description in its node form, Fields and References — what its query offers, as the settings
		// questions have them (Error — why it offers none); the fields of a text being edited, or of a reference's targets
		// — fetch {Tab, Request: {Kind (ibRequest), …}}; an edit — event {Tab, Event: Input}, what the panel holds — event
		// {Tab, Event: Change, Args: {Composition}}.
		namespace ibComposer {

			inline constexpr const char* ReadOnly    = "ReadOnly";
			inline constexpr const char* Composition = "Composition";
			inline constexpr const char* Fields      = "Fields";
			inline constexpr const char* References  = "References";
			inline constexpr const char* Error       = "Error";
			inline constexpr const char* Kind        = "Kind";
			inline constexpr const char* Text        = "Text";
			inline constexpr const char* Id          = "Id";
			inline constexpr const char* Targets     = "Targets";
			inline constexpr const char* Expanded    = "Expanded";
			// The classes a type cell may name — the fields', the parameters' and the primitive kinds — each once, as the
			// inspector names its choices' (ibSchema::ibProperties: Type, Name, Picture): the client has no application
			// to name a kind by.
			inline constexpr const char* Classes     = "Classes";
			// …and the types a parameter may be given (Kind Types: each a decimal class id, named in Classes) — the offer
			// the client's type picker shows.
			inline constexpr const char* Types       = "Types";
			// The types the query gives its parameters by their place in it — a period, a periodicity: rows {Name — the
			// parameter's, Type — as ibTypeDescriptionMemory writes it}; said with Fields.
			inline constexpr const char* ParameterTypes = "ParameterTypes";
			inline constexpr const char* Name        = "Name";
			inline constexpr const char* Type        = "Type";

			// WHAT A COMPOSER'S TAB IS ASKED — `fetch {Tab, Request: {Kind, …}}`, numbered past the form's
			// (ibFormDesigner::ibRequest). A cell's "..." is a settings window's Act Choose said to the tab — event {Tab,
			// Event: Select, Args: {Type, Value, Choice} (ibRequest::ibListSettings)}; the value chosen comes back with the
			// view, as the window's question carries it: State Chosen.
			enum class ibRequest : int {
				Fields = 21,   // {Text} — the fields that query text offers: Fields, References, Error — as the tab's view
				               // has them
				Expand = 22,   // {Targets} — a reference field opened: the fields of those targets, Expanded and their
				               // References — as a settings window's Act Expand has them asked again
				Source = 23,   // {Id, Text} — a dynamic list's fields: those of its main table (Id, optional) and what its
				               // query (Text, optional) adds — Fields, References, Error — as the desktop's list settings
				               // window reads them
				Types  = 28,   // {} — what a parameter may be given: Types, named in Classes — what the desktop's type picker
				               // asked its application for a reference-shaped field (GetTypesByFilter). Past the query
				               // constructor's, which a composer's tab answers too
				Check  = 29,   // {Text} — a parameter's expression compiled, not run: Error — why it does not compile;
				               // none — it does (the desktop panel's CheckExpression). Past the query constructor's
				               // (ibQueryConstructor::ibRequest, 24–27): the same tab answers both
				Save   = 30,   // {Composition} — the schema as the text a file keeps: Text, what JSONString writes of a
				               // CompositionSchema
				Load   = 31,   // {Text} — such a text read: Composition, or Error — why it is none
			};

		}

		// The start page a home page lays out, a tab's (Kind HomePage): Columns, the forms of each — Title, Icon, Height
		// (its weight in the column), View (the form, as a tab's) or Unavailable (why it is not); Gravity — the left
		// column's share of the width.
		namespace ibHomePage {

			inline constexpr const char* Columns     = "Columns";
			inline constexpr const char* Title       = "Title";
			inline constexpr const char* Icon        = "Icon";
			inline constexpr const char* Height      = "Height";
			inline constexpr const char* View        = "View";
			inline constexpr const char* Unavailable = "Unavailable";
			inline constexpr const char* Gravity     = "Gravity";

		}

	}

	// A FORM — a tab's form, its controls as the server writes them (visualView/): a node each, of its type (ibType), with
	// what it was saved with (ibProperty) beside its State, what the server reads it as now (ibState); and what the
	// person did with one, back by its id (ibEvent).
	namespace ibForm {

		inline constexpr const char* ControlId = "ControlId";
		inline constexpr const char* NextId    = "NextId";      // the form's: the next id it gives out, its elements' and its attributes'
		inline constexpr const char* Name      = "Name";
		inline constexpr const char* Expanded  = "Expanded";
		inline constexpr const char* Key       = "Key";         // the form's: what an event or a fetch names it by

		// A control's node's type (ibNode::Type): the server's names of its controls.
		namespace ibType {

			inline constexpr const char* ClientForm          = "ClientForm";
			inline constexpr const char* Layout              = "Layout";      // how it lays out is its Grouping, how it stands
			                                                                  // out its Accent
			inline constexpr const char* Field               = "Field";       // what it is for is its View (ibFieldView)
			inline constexpr const char* Static              = "Static";      // a decoration: what it shows is its View (ibStaticView)
			inline constexpr const char* Button              = "Button";
			inline constexpr const char* Table               = "Table";
			inline constexpr const char* TableColumn         = "TableColumn";
			inline constexpr const char* ColumnLayout        = "ColumnLayout";   // how its columns go is its Grouping
			inline constexpr const char* Spreadsheet         = "Spreadsheet";
			inline constexpr const char* TextArea            = "TextArea";
			inline constexpr const char* Pages               = "Pages";
			inline constexpr const char* Page                = "Page";
			inline constexpr const char* Html                = "Html";
			inline constexpr const char* Chart               = "Chart";

		}

		// What a control was saved with — its node's own fields, as its properties write them.
		namespace ibProperty {

			inline constexpr const char* Visible          = "Visible";
			inline constexpr const char* Enabled          = "Enabled";
			inline constexpr const char* Tooltip          = "Tooltip";
			inline constexpr const char* Orient           = "Orient";
			inline constexpr const char* MinimumSize      = "MinimumSize";
			inline constexpr const char* MaximumSize      = "MaximumSize";
			inline constexpr const char* Font             = "Font";
			inline constexpr const char* ForegroundColour = "ForegroundColour";
			inline constexpr const char* BackgroundColour = "BackgroundColour";
			inline constexpr const char* HorizontalStretch = "HorizontalStretch"; // any control's place in its layout
			inline constexpr const char* VerticalStretch   = "VerticalStretch";   // (ibStretch)
			inline constexpr const char* Grouping          = "Grouping";          // a layout's (ibLayoutGrouping)
			inline constexpr const char* Accent            = "Accent";            // a layout's (ibLayoutAccent)
			inline constexpr const char* HorizontalSpacing = "HorizontalSpacing"; // a layout's gaps (ibSpacing)
			inline constexpr const char* VerticalSpacing   = "VerticalSpacing";
			inline constexpr const char* ThroughAlign      = "ThroughAlign";      // a layout's titles (ibThroughAlign)
			inline constexpr const char* Rows             = "Rows";            // a layout's, its Grid
			inline constexpr const char* Cols             = "Cols";
			inline constexpr const char* TitleLocation    = "TitleLocation";   // ibTitleLocation
			inline constexpr const char* PictureLocation  = "PictureLocation"; // ibPictureLocation: a button's
			inline constexpr const char* View             = "View";            // ibButtonView: a button's; ibFieldView: a field's;
			                                                                   // ibColumnView: a table column's; ibStaticView: a
			                                                                   // static's
			inline constexpr const char* PasswordMode     = "PasswordMode";
			inline constexpr const char* MultilineMode    = "MultilineMode";
			inline constexpr const char* TexteditMode     = "TexteditMode";    // may it be typed into — off: its value is
			                                                                   // picked and cleared only (a field's, a column's)
			inline constexpr const char* ButtonSelect     = "ButtonSelect";
			inline constexpr const char* ButtonOpen       = "ButtonOpen";
			inline constexpr const char* ButtonClear      = "ButtonClear";
			inline constexpr const char* ColumnsCount     = "ColumnsCount";    // a switch's: its items', filled row by row; 0 — one row
			inline constexpr const char* Range            = "Range";           // a gauge's: the value it is full at
			inline constexpr const char* MinValue         = "MinValue";        // a slider's: its ends
			inline constexpr const char* MaxValue         = "MaxValue";
			inline constexpr const char* Value            = "Value";           // a gauge's, a slider's

			// Where a field's title stands (the server's ibTitleLocation); None — no title, its State's Caption empty.
			enum class ibTitleLocation : int {
				Left  = 1,
				Right = 2,
				None  = 3,
			};

			// Where a button's picture stands (the server's ibPictureLocation): Auto where the button puts it, on the left;
			// Tile, its picture large over its caption and its State's Note under them, the whole filling what its item
			// gives it.
			enum class ibPictureLocation : int {
				Auto  = 0,
				Left  = 1,
				Right = 2,
				Tile  = 3,
			};

			// How a button is drawn (the server's ibButtonView): a hyperlink has no face and no frame, its caption underlined.
			enum class ibButtonView : int {
				Button    = 0,
				Hyperlink = 1,
			};

			// What a field is for (the server's ibFieldView) — a MEANING, never a widget: each client draws it with its own.
			// Input: typed into; Flag: on or off; Label: shown, not edited; Switch: one of its Choices picked; Gauge: how
			// far a number has come of its Range; Slider: a number moved between its MinValue and MaxValue; Picture: a file
			// it holds, shown as the picture it is - its State's Picture the file's own bytes - with its name under it.
			enum class ibFieldView : int {
				Input  = 0,
				Flag   = 1,
				Label  = 2,
				Switch = 3,
				Gauge  = 4,
				Slider = 5,
				Picture = 6,
			};

			// What a table's column's cells are for (the server's ibColumnView) — a field's first three, by its numbers: a
			// cell typed into, its box toggled (Toggle), shown.
			enum class ibColumnView : int {
				Input = 0,
				Flag  = 1,
				Label = 2,
			};

			// How a layout lays out what is in it (the server's ibLayoutGrouping) — a MEANING, never a widget: Vertical, a
			// column; Horizontal, a row; HorizontalWrap, a row that wraps; Grid, cells of one size (Rows, Cols).
			enum class ibLayoutGrouping : int {
				Vertical       = 0,
				Horizontal     = 1,
				HorizontalWrap = 2,
				Grid           = 3,
			};

			// How a layout stands out from what is round it (the server's ibLayoutAccent): None, its title alone — no title,
			// not at all; Weak, its title over a line; Strong, a frame with its title on it; Fill, its title on a background
			// of its own. Whatever its accent, its State's Title, Enabled and Visible are a layout's.
			enum class ibLayoutAccent : int {
				None   = 0,
				Weak   = 1,
				Strong = 2,
				Fill   = 3,
			};

			// What a static shows (the server's ibStaticView) — a MEANING, never a widget: Text, its caption (State's
			// Caption), a heading or a note; Line, across or down (Orient); Picture, the State's Picture.
			enum class ibStaticView : int {
				Text    = 0,
				Line    = 1,
				Picture = 2,
			};

			// Whether a control takes the width (HorizontalStretch) or the height (VerticalStretch) there is (the server's
			// ibStretch) — by the form's axes, whichever way its layout lays out. Auto: as its kind does — a Table, a
			// Spreadsheet, a TextArea, an Html, a Chart and Pages both ways, a Static line along its Orient, a Layout
			// across the layout it stands in and along it where something shown in it stretches that way, the rest
			// neither; No, its own size; Yes, the room there is, shared evenly with the others that stretch along it. The
			// server decides it and sends the axes in the State's Stretch: a client lays a control out by that.
			enum class ibStretch : int {
				Auto = 0,
				No   = 1,
				Yes  = 2,
			};

			// The gap a layout keeps between what it holds, along one axis (the server's ibSpacing): Auto, the form's
			// ordinary one (Single); each control keeps half of it on each side.
			enum class ibSpacing : int {
				Auto   = 0,
				None   = 1,
				Half   = 2,
				Single = 3,
				Double = 4,
			};

			// Whether a layout's fields' titles line up with those around it (the server's ibThroughAlign): Auto, they do
			// unless it is a vertical layout standing in a row; Use, they do; DontUse, the layout lines up its own.
			enum class ibThroughAlign : int {
				Auto    = 0,
				Use     = 1,
				DontUse = 2,
			};

		}

		// What the server reads a control as now — its State, sent with the control and patched when it changes.
		namespace ibState {

			inline constexpr const char* State          = "State";
			inline constexpr const char* Subscribed     = "Subscribed";       // the events the server is subscribed to on
			                                                                  // it, by number: a state event is sent at once;
			                                                                  // a table's Open — the server answers the row's
			                                                                  // activation first, so no editor opens before it
			inline constexpr const char* Visible        = "Visible";
			inline constexpr const char* Stretch        = "Stretch";          // the axes it takes the room along in its
			                                                                  // holder, as the server decided them (wx's
			                                                                  // numbers: 4 across, 8 down, 12 both)
			inline constexpr const char* Resizable      = "Resizable";        // …and whether the person sizes it there: it takes
			                                                                  // the room both ways. Between two such in a row or
			                                                                  // a column that does not wrap the client puts a
			                                                                  // bar, and the shares it gives are the client's own
			inline constexpr const char* Enabled        = "Enabled";
			inline constexpr const char* ReadOnly       = "ReadOnly";
			inline constexpr const char* Tooltip        = "Tooltip";
			inline constexpr const char* Title          = "Title";
			inline constexpr const char* Caption        = "Caption";
			inline constexpr const char* Picture        = "Picture";
			inline constexpr const char* Representation = "Representation";   // ibRepresentation: a button's, a column's
			inline constexpr const char* Note           = "Note";             // a tile's: the line under its caption
			inline constexpr const char* Text           = "Text";
			inline constexpr const char* Value          = "Value";            // a field's value with its type
			inline constexpr const char* Mask           = "Mask";             // a field's input mask in effect, resolved
			                                                                  // (docs/private/input-mask.md); absent: none
			inline constexpr const char* AutoComplete   = "AutoComplete";     // a field's, a column's: what the text being typed
			                                                                  // may be — the Text it is said of, the Wait before
			                                                                  // the next is told (milliseconds; absent: the
			                                                                  // client's own), a child each, its Caption
			inline constexpr const char* Wait           = "Wait";
			inline constexpr const char* EditText       = "EditText";         // …and the text its editor starts from, where
			                                                                  // Text does not lay into the mask
			inline constexpr const char* Checked        = "Checked";
			inline constexpr const char* Selected       = "Selected";
			// A form's: the control code took the person into, by its id, and another number each time it does — so it is
			// told even where the same one is said again. Absent: code took them nowhere.
			inline constexpr const char* ActiveControl  = "ActiveControl";
			inline constexpr const char* ActiveVersion  = "ActiveVersion";
			inline constexpr const char* Choices        = "Choices";          // a switch's items as resolved: a child each,
			                                                                  // its Caption, Selected on the chosen one
			inline constexpr const char* Position       = "Position";         // a gauge's, a slider's: where the value
			                                                                  // stands between its ends, a whole number
			inline constexpr const char* Link           = "Link";
			inline constexpr const char* Page           = "Page";             // an HTML box's: the page it shows
			// …a form's:
			inline constexpr const char* Modified       = "Modified";
			inline constexpr const char* ViewOnly       = "ViewOnly";         // opened for viewing only
			inline constexpr const char* LockedBy       = "LockedBy";         // who holds its object's lock; absent: nobody

			// What a control shows (Auto is resolved by the server before it is written).
			enum class ibRepresentation : int {
				Auto           = 0,
				Text           = 1,
				Picture        = 2,
				PictureAndText = 3,
			};

		}

		// A COMMAND BAR — the State's CommandBar of a form, a table, a spreadsheet: its entries (Id, Caption, Picture,
		// Tooltip, Enabled, Default, Kind, Shortcut; a separator; a group's entries as its children, the same way, to any depth;
		// Position — one the author put on the bar itself), pressed back as event Command {Id}; a table's ContextMenu,
		// its standard commands, the same (Id, Caption, Picture,
		// Enabled, Shortcut, CurrentCell; a group — Kind, its commands as its children, a submenu), picked back as Action
		// {Id} after the cell it was opened on (Row {Row, Column}). Saved in its control's node's Layers
		// (ibValueWindowComposite::WriteData).
		// Search — a search field at the bar's end, holding that text; typed into, it goes back as event Search {Text}.
		// Absent: the bar has none.
		namespace ibCommandBar {

			inline constexpr const char* CommandBar = "CommandBar";
			inline constexpr const char* Layers     = "Layers";
			inline constexpr const char* Search     = "Search";
			inline constexpr const char* Id         = "Id";
			inline constexpr const char* Separator  = "Separator";
			inline constexpr const char* Caption    = "Caption";
			inline constexpr const char* Picture    = "Picture";
			inline constexpr const char* Tooltip    = "Tooltip";
			inline constexpr const char* Enabled    = "Enabled";
			inline constexpr const char* Default    = "Default";    // the bar's default command: drawn standing out
			inline constexpr const char* Checked    = "Checked";    // a command drawn pressed: the mode it turns on and off
			                                                        // is on (an item's Checked)
			inline constexpr const char* Kind       = "Kind";       // ibKind
			inline constexpr const char* Position   = "Position";   // a command or submenu of the bar's own: its place
			                                                        // among the bar's children (the studio selects it by it)
			inline constexpr const char* Shortcut   = "Shortcut";   // a command's key, as a menu writes it ("Ctrl+Alt+F"):
			                                                        // a table's menu command's — pressed on the table, it
			                                                        // is chosen; a bar's entry's — pressed anywhere in the
			                                                        // form, it is pressed
			inline constexpr const char* CurrentCell = "CurrentCell";   // a table's menu command about the cell the cursor
			                                                            // is on: the client adds the cell to its caption —
			                                                            // ": <column> - <the cell's text>"

			// What an entry is.
			enum class ibKind : int {
				Command     = 0,   // a command: pressed, it runs
				QuickFilter = 1,   // a filter by a value: pressed, the server asks for the value
				Group       = 2,   // a group, a submenu: its entries are its children, each with its own Id — a command,
				                   // or a group of its own; the one pressed goes back by its Id
			};

		}

		// A button's group of commands — its State's Members: entries as a command bar's group has (ibCommandBar — Id,
		// Caption, Picture; a group of them Kind Group, its own under it), the one picked pressed back as a bar's is,
		// event Command {Id}. Shortcut — its command's key, as a menu writes it: pressed anywhere in the form, the button
		// is pressed. Default — drawn as the main one, and pressed by Enter in a one-line field of the form; Checked — drawn
		// pressed, the mode it turns on and off is on. As a command bar's entry has them.
		namespace ibButton {

			inline constexpr const char* Members  = "Members";
			inline constexpr const char* Shortcut = "Shortcut";
			inline constexpr const char* Default  = "Default";
			inline constexpr const char* Checked  = "Checked";

		}

		// A notebook: where its tabs are; its State's page selected; a page's State shows a picture on its tab.
		namespace ibNotebook {

			inline constexpr const char* OrientPage     = "OrientPage";       // ibTabLocation
			inline constexpr const char* ActivePage     = "ActivePage";       // by its control id; 0 — none
			// …another number each time the server shows a page the client does not (code chose it, the one picked is hidden):
			// it goes over one the person picked, and is told even where the frame before named the same page.
			inline constexpr const char* Version        = "Version";
			inline constexpr const char* PictureVisible = "PictureVisible";

			// Where the tabs are — the numbers a saved form holds (the server's ibTabLocation). None: no tabs, the
			// notebook is a panel showing its active page alone.
			enum class ibTabLocation : int {
				None   = 0,
				Top    = 1,
				Bottom = 8,
			};

		}

		// A TABLE: its columns (and their groups) in the view, its rows fetched — {Direction, Anchor, Parent, Count[,
		// Before]} → rows by their handles (Container, Group, ReadOnly, Picture — by its id) of cells by the columns' ids
		// (Text, Checked, Number, Value, the look), End, CurrentRow, Before.
		namespace ibTable {

			// …the table's node:
			inline constexpr const char* Header           = "Header";
			inline constexpr const char* HeaderHeight     = "HeaderHeight";
			inline constexpr const char* Footer           = "Footer";
			inline constexpr const char* FooterHeight     = "FooterHeight";
			inline constexpr const char* FreezeRow        = "FreezeRow";
			inline constexpr const char* FreezeCol        = "FreezeCol";
			inline constexpr const char* RowSelectionMode = "RowSelectionMode";
			inline constexpr const char* SelectionMode    = "SelectionMode";     // ibSelectionMode; one row when absent
			inline constexpr const char* HorizontalLines  = "HorizontalLines";   // a line between two rows; on when absent
			inline constexpr const char* VerticalLines    = "VerticalLines";     // …between two columns
			// …its State:
			inline constexpr const char* ViewMode         = "ViewMode";      // ibViewMode
			inline constexpr const char* ChoiceMode       = "ChoiceMode";
			inline constexpr const char* Version          = "Version";
			inline constexpr const char* Rows             = "Rows";          // (protocol 5) the first page — same shape as
			                                                                 // fetch (rows as children, End, Before, Pictures)
			inline constexpr const char* Changed          = "Changed";       // (protocol 12) the rows written again in place since
			                                                                 // the client was told their Version, by their
			                                                                 // handles, each as a read hands it out; the rest are
			                                                                 // as they were read
			inline constexpr const char* CurrentRow       = "CurrentRow";
			inline constexpr const char* CurrentColumn    = "CurrentColumn";
			inline constexpr const char* Edit             = "Edit";          // the cell whose editor is open: Row, Column
			inline constexpr const char* Row              = "Row";
			inline constexpr const char* Column           = "Column";
			inline constexpr const char* ContextMenu      = "ContextMenu";   // its standard commands (ibCommandBar's entries)
			// …a column's node, and its State:
			inline constexpr const char* Width            = "Width";
			inline constexpr const char* Chars            = "Chars";          // with no Width set: the characters its type
			                                                                  // needs — a client turns them into pixels
			inline constexpr const char* HeaderAlign      = "HeaderAlign";
			inline constexpr const char* FooterAlign      = "FooterAlign";
			inline constexpr const char* Resizable        = "Resizable";
			inline constexpr const char* Reorderable      = "Reorderable";
			inline constexpr const char* Mask             = "Mask";           // the input mask its cells are typed through,
			                                                                  // resolved; absent: none
			inline constexpr const char* EditText         = "EditText";       // once: the text a value the server wrote into its
			                                                                  // cell reads as — put into the cell's open editor;
			                                                                  // …and a cell's in a masked column, where its Text
			                                                                  // does not lay into the mask: what its editor starts from
			inline constexpr const char* Sortable         = "Sortable";
			inline constexpr const char* Sort             = "Sort";
			inline constexpr const char* HeaderPicture    = "HeaderPicture";
			inline constexpr const char* HeaderColour     = "HeaderColour";   // its title's colour, `r,g,b`
			inline constexpr const char* FooterText       = "FooterText";
			inline constexpr const char* FooterPicture    = "FooterPicture";
			// …a column group's node:
			inline constexpr const char* Grouping         = "Grouping";
			inline constexpr const char* ShowTitle        = "ShowTitle";
			// …the fetch:
			inline constexpr const char* Direction        = "Direction";   // ibDirection
			inline constexpr const char* Anchor           = "Anchor";
			inline constexpr const char* Parent           = "Parent";
			inline constexpr const char* Count            = "Count";
			inline constexpr const char* Before           = "Before";      // (protocol 4) a reset fetch's: the rows wanted ahead
			                                                               // of the page — answered with how many stand first
			inline constexpr const char* Begin            = "Begin";       // a reset's answer: no row stands before its rows
			inline constexpr const char* End              = "End";
			// …a row:
			inline constexpr const char* Container        = "Container";
			inline constexpr const char* Group            = "Group";
			inline constexpr const char* ReadOnly         = "ReadOnly";
			inline constexpr const char* Picture          = "Picture";
			// …a cell:
			inline constexpr const char* Text             = "Text";
			inline constexpr const char* Checked          = "Checked";
			inline constexpr const char* Number           = "Number";
			inline constexpr const char* Value            = "Value";            // its value with its type — in a cell that
			                                                                    // may be edited
			inline constexpr const char* TextColour       = "TextColour";       // its look, laid over the table's
			inline constexpr const char* BackgroundColour = "BackgroundColour";
			inline constexpr const char* Bold             = "Bold";
			inline constexpr const char* Italic           = "Italic";
			inline constexpr const char* Strikethrough    = "Strikethrough";
			inline constexpr const char* Underlined       = "Underlined";
			inline constexpr const char* Face             = "Face";
			inline constexpr const char* Size             = "Size";
			inline constexpr const char* Align            = "Align";            // ibAlign

			// How a table shows its rows.
			enum class ibViewMode : int {
				Tree         = 0,   // the whole hierarchy, a folder opened in place
				Hierarchical = 1,   // one level, a folder entered
				List         = 2,   // every row, flat
			};

			// How many rows are picked out at a time. Several: Ctrl adds a row and lets it go, Shift takes the rows from the
			// one the picking began at; they last until the rows are read anew (Version).
			enum class ibSelectionMode : int {
				SingleRow = 0,
				MultiRow  = 1,
			};

			// Which way a fetch reads from its Anchor.
			enum class ibDirection : int {
				Backward  = -1,   // the rows before it
				Reset     = 0,    // the page at it, read anew
				Forward   = 1,    // the rows after it
				Ancestors = 2,    // the folders it lies in, from the top: the model's BuildAncestorBreadcrumb, which a
				                  // client's data view asks to open a tree on it or enter its folder (a choice form opened
				                  // on a value in a folder). No Parent, no Count: each folder lies in the one before it.
				Shown     = 3,    // the rows handed out so far, each with its Parent: nothing is read, and neither the
				                  // cursor nor the folder moves — how a person's window is looked at from beside
			};

			// Where a cell's text stands.
			namespace ibAlign {

				inline constexpr const char* Left   = "Left";
				inline constexpr const char* Center = "Center";
				inline constexpr const char* Right  = "Right";

			}

		}

		// A SPREADSHEET: the version of the sheet on show in the view, the sheet fetched — Sheet, in the form a template is
		// stored in (the engine's ibSpreadsheetDescriptionMemory::WriteNode): whole, or its rows a part
		// at a time, fetch {Anchor, Count} — those rows, the columns' bands and the freeze, and the sheet's Rows; edited
		// here, it goes back the same way, event Change {Sheet} — a part with its Anchor and Count takes the place of
		// those rows; a cell clicked, Cell {Row, Col}. A tab's spreadsheet view (ibView::ibKind::Spreadsheet) is the same.
		namespace ibSpreadsheet {

			inline constexpr const char* Version      = "Version";
			inline constexpr const char* Sheet        = "Sheet";
			inline constexpr const char* ReadOnly     = "ReadOnly";       // the State's: the document takes no edits now
			inline constexpr const char* PrintParameters = "PrintParameters"; // the State's: how the document goes on paper
			inline constexpr const char* Anchor       = "Anchor";         // a part's: its first row, from 0
			inline constexpr const char* Count        = "Count";          // …and how many rows; none: the sheet whole
			inline constexpr const char* Rows         = "Rows";           // the fetch's: the rows the sheet shows, on to its pictures
			inline constexpr const char* ComposeState = "ComposeState";   // the State's: the sheet to its report (ibComposeState)
			inline constexpr const char* Error        = "Error";          // …and why the last compose gave no sheet (Refused)
			inline constexpr const char* GridLines    = "GridLines";      // the State's: its grid lines shown — a document's, as its sheet says
			inline constexpr const char* Headers      = "Headers";        // the State's: the labels round it shown — a document's, as its sheet says
			inline constexpr const char* GridArea     = "GridArea";       // the State's: its areas shown — a template's

			// What the sheet on show is to the report behind it.
			enum class ibComposeState : int {
				Composed  = 0,   // what was built, as the setting in force builds it (or nothing composed yet)
				Composing = 1,   // a compose is running; the sheet on show stays until it is delivered
				Outdated  = 2,   // the setting changed since the sheet was built — composed again when the person says so
				Refused   = 3,   // the last compose gave no sheet, Error says why; the one on show is the one before it
			};

		}

	}

	// WHERE A FILE BASE LIVES — what fileserver opens it by (fileserver/fileBase.h).
	namespace ibFileBase {

		inline constexpr const char* Name      = "Name";     // the base's — a web server's publication
		inline constexpr const char* Locale    = "Locale";
		inline constexpr const char* Directory = "Directory";
		inline constexpr const char* Create    = "Create";   // made there when there is none yet (the studio's)
		inline constexpr const char* Debug     = "Debug";    // the engine in the client's process brings its debug server up
		                                                     // (the studio's Start debugging)
		inline constexpr const char* Load      = "Load";     // an unload the base is made from as it opens (the studio's
		                                                     // --load-database): its Restore, a base with users refused

	}

}

#endif
