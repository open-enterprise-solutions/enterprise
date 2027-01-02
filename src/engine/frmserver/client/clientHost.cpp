#include "clientHost.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include <cctype>
#include <cstring>

#include "backend/appData.h"
#include "backend/appHost.h"
#include "backend/backend_exception.h"   // ibBackendException — a value the application cannot make
#include "backend/backend_localization.h"   // the session's language — said with the frame
#include "backend/backend_picture.h"   // ibBackendPicture::GetServerPicture — a picture asked for by its id
#include "core/build.h"                // the platform version and build drawn beside the title
#include "core/core_exception.h"
#include "core/fdatetime.h"           // ibDateTime — a detached session's end, as this clock reads it
#include "core/formatString.h"        // ibFormatString — a value presented through Format()'s codes
#include "core/scopeGuard.h"          // ibON_BLOCK_EXIT_SET — a frame marked drawn for as long as it is
#include "frmserver/frmserver_exception.h"   // ibFrmServerException — an address the base has not registered
#include "frmserver/mcp/mcpServer.h"      // the person's assistant server
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaFormObject.h"   // ibBackendCommandItem::Execute
#include "backend/metaCollection/metaObjectMetadata.h"   // the application's root - its logo and its icon
#include "backend/rpc/rpcMessage.h"
#include "core/serialize/dataBuilder.h"
#include "backend/session/session.h"
#include "backend/session/sessionException.h"
#include "backend/session/sessionRegistry.h"   // an assistant's session from outside — CreateSession<T>, InstallUser
#include "backend/served/oauthServer.h"        // who signs in at the base's own assistant address
#include "backend/settings/settingsDownload.h"  // a file handed to a person, taken by its link
#include "core/fileKind.h"                      // …and announced as what it is
#include "backend/served/servedAddressRegistry.h"   // the base's web addresses — protocol `addresses` and `serve`
#include "backend/temp/tempStorage.h"   // the client's files
#include "backend/userInfo.h"           // users — the names the login window offers
#include "core/crypto/sessionToken.h"
#include "core/crypto/sha256.hpp"
#include "core/stringTokenizer.h"

#include "frmserver/docView/docManager.h"   // ibDocTemplate — what opens a file
#include "frmserver/visualView/visualHost.h"

#include "clientChildFrame.h"
#include "clientDebugger.h"
#include "clientFrame.h"
#include "clientInstance.h"
#include "backend/metadataSerialization.h"
#include "protocol/protocol.h"
#include "protocol/protocolStudio.h"   // ibProtocol::ibDebug
#include "clientPatch.h"
#include "protocolProfiler.h"   // a client's call told to a measurement

namespace {

std::mutex                                                s_hostsMutex;
std::map<const ibApplicationInstance*, ibClientHost*>     s_hosts;

// A connectionless instance (an HTTP login) nobody has heard from for this long is taken down. A client with a
// connection is ended when its connection drops (Disconnect), not by this limit.
constexpr std::chrono::minutes kIdleLimit(30);

// A CLIENT NOBODY WAS LET INTO (connect, and no login) goes after this long, whatever its connection — its ticket burns by
// time as by a refusal: a person at the login window has had theirs, and a session nobody logs into holds a place.
constexpr std::chrono::minutes kLoginLimit(10);

// The kind of web address a client's assistant is answered at (mcp {Command: Register}) — its name in the base's list.
const ibString kMcpKind = ibT("MCP");

std::int64_t NowMs()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// A CLIENT'S CALL TOLD TO A MEASUREMENT of the clients' calls while one runs (protocolProfiler.h): begun as it is made,
// answered as it goes. A call of no session (a login) is not told, nor its debugger's and its assistant's: they come
// beside the client's calls, not as one of them.
//
// ⭐ ITS BYTES ARE ITS NODES' (Max, 2026-11-15): its parameters and its result — or its refusal — each as the binary
// node it is, whichever road it came by: a JSON call's text is no measure of what the protocol carries.
class ibProfiledCall {
public:
	ibProfiledCall(const ibSession* session, ibProtocol::ibMethod method, const ibDataNode& params)
		: m_session(ibProtocolProfiler::IsRunning() && method != ibProtocol::ibMethod::Debug && method != ibProtocol::ibMethod::Mcp
			? session : nullptr), m_requestBytes(m_session != nullptr ? params.Weight() : 0) {
		if (m_session != nullptr)
			m_method = ibProtocolProfiler::EnterCall(m_session, ibString::FromUTF8(ibProtocol::MethodName(method)));
	}
	~ibProfiledCall() {
		if (m_session != nullptr)
			ibProtocolProfiler::LeaveCall(m_session, m_method, m_requestBytes, m_answerBytes);
	}

	ibProfiledCall(const ibProfiledCall&) = delete;
	ibProfiledCall& operator=(const ibProfiledCall&) = delete;

	void Answered(const ibDataNode& answer) {
		if (m_session == nullptr)
			return;
		const std::optional<ibDataNode> said = answer.FindChild(ibProtocol::ibRpc::Result);
		const std::optional<ibDataNode> refused = said ? std::nullopt : answer.FindChild(ibProtocol::ibRpc::Error);
		m_answerBytes = said ? said->Weight() : refused ? refused->Weight() : 0;
	}

private:
	const ibSession* const m_session;
	const ibString*        m_method = nullptr;   // its place (EnterCall) — which of the session's calls open it is
	const std::size_t      m_requestBytes;
	std::size_t            m_answerBytes = 0;
};

// backend.conf Resume, as milliseconds. The host is the process; a caller with no base still has a number.
std::int64_t ResumeWindowMs()
{
	const ibApplicationHost* const host = ibApplicationHost::Get();
	const std::size_t seconds = host != nullptr ? host->GetResumeSeconds() : 120;
	return static_cast<std::int64_t>(seconds) * 1000;
}

bool IsThinClient(const ibClientInstance& instance)
{
	const std::shared_ptr<ibSession> session = instance.ShareSession();
	return session != nullptr && session->GetKind() == ibSessionKind::Workspace;
}

// A socket to come back to, and a window that is on. An HTTP login has no connection, a studio is not kept,
// and Resume 0 drops the session at once — none of those is handed a token.
bool WindowFor(const void* connection, const ibClientInstance& instance)
{
	return connection != nullptr && IsThinClient(instance) && ResumeWindowMs() > 0;
}

// The public Client id is not the bearer of an attached socket. A detached client is reached by login {Token}
// only. An HTTP client is the one marked at login, not whatever currently has a null connection: a thin
// client's socket is also null while it is being dropped.
bool MayCall(bool connectionless, const void* bound, std::int64_t deadline, const void* connection)
{
	if (connectionless)
		return true;
	if (deadline != 0)
		return false;
	if (bound == nullptr)
		return false;
	return bound == connection;
}

// "detached until 15:04:07" — what Active users shows for the window, fitted to currentActivity.
ibString DetachedUntil(std::int64_t deadlineMs)
{
	// The instant read by this machine's zone: Active users reads a local clock.
	return ibString::Format(_("detached until %s"), ibDateTime::OfInstant(deadlineMs).Format(ibT("%H:%M:%S")));
}

bool AskedResume(const ibDataNode& params)
{
	auto features = params.FindField(ibProtocol::ibLogin::Features);
	if (!features || features->Kind() != ibDataKind::Array)
		return false;
	const ibString resume = ibProtocol::ibLogin::FeatureResume;
	for (const ibDataValue& item : features->AsArray()) {
		if (item.Kind() == ibDataKind::String && item.AsString() == resume)
			return true;
	}
	return false;
}

// ⭐ THE ENVELOPE AS A NODE — the packet's (OES-RPC: its bytes are what goes) and the JSON view's alike: the id — the
// request's verbatim, empty for one that could not be read — and then its result, or its refusal.
ibDataNode Answer(const ibDataValue& id)
{
	ibDataNode answer;
	answer.AddField(ibProtocol::ibRpc::Id, id);
	return answer;
}

ibDataNode Refused(const ibDataValue& id, std::int64_t code, const ibString& message)
{
	ibDataNode answer = Answer(id);
	ibDataNode& error = answer.Child(ibProtocol::ibRpc::Error);
	error.AddField(ibProtocol::ibRpc::Code, ibDataValue::Int(code));
	error.SetValue(ibProtocol::ibRpc::Message, message);
	return answer;
}

// …and what the server says unasked: the method where an answer's id stands, the client it is of named in its params.
ibMemoryBuffer Notification(const char* method, const ibDataNode& params, const ibString& client)
{
	ibDataNode note;
	note.SetValue(ibProtocol::ibRpc::Method, ibString(method));
	ibDataNode& said = note.Child(ibProtocol::ibRpc::Params);
	said = params;
	said.SetValue(ibProtocol::ibLogin::Client, client);
	ibRpcNameTypes(note);
	ibMemoryBuffer packet;
	ibBinaryProvider().Write(note, packet);
	return packet;
}

// ⭐ A CALL IS ITS BYTES: two nodes are the same when their bytes are (ibDataNode::operator==), so the params are hashed
// as they lie, in their packet. Walked field by field — every name made a text, every number printed — the digest of the
// thin client's whole sheet was 18 % of an edit (2026-11-16, load-million-rows.md § 12); and the walk left a node's type,
// its children, a date and a guid out of it. The method's characters as they lie: a digest is compared with one this
// process made, never with another's, so it needs no encoding of its own.
void CallDigest(const ibString& method, const ibDataNode& params, unsigned char out[32])
{
	ibSHA256 sha;
	sha.Update(reinterpret_cast<const unsigned char*>(method.c_str()), method.length() * sizeof(ibChar));
	ibMemoryBuffer packet;
	ibBinaryProvider().Write(params, packet);
	sha.Update(static_cast<const unsigned char*>(packet.GetData()), packet.GetDataLen());
	sha.Final(out);
}

bool IdLess(const ibDataValue& left, const ibDataValue& right)
{
	if (left.Kind() == ibDataKind::Number && right.Kind() == ibDataKind::Number)
		return left.AsNumber().Compare(right.AsNumber()) < 0;
	if (left.Kind() == ibDataKind::String && right.Kind() == ibDataKind::String)
		return left.AsString() < right.AsString();
	return false;
}

void OfferResume(ibDataNode& result, const ibString& id, int protocol, const ibString& token)
{
	result.SetValue(ibProtocol::ibLogin::Client, id);
	result.SetValue(ibProtocol::ibLogin::Protocol, protocol);
	result.AddField(ibProtocol::ibLogin::Features, ibDataValue::Array(std::vector<ibDataValue>{
		ibDataValue::String(ibProtocol::ibLogin::FeatureResume) }));
	if (!token.IsEmpty())
		result.SetValue(ibProtocol::ibLogin::Token, token);
}

// WHAT A CLIENT EXECUTES IS WHAT THE DESKTOP'S NAVIGATION DOES: an object of the application — a catalog, a
// document, a shared form, a command — found by its metadata id among the own objects of the application the
// client's session works in, and executed as a command item (enterprise's OnMenuItemClicked). An object's own forms
// are reached through the object: it hands out its form for the command type, the application's or the one the
// form builder makes.
const ibBackendCommandItem* FindCommand(const ibSession& session, const ibAppMetaId& metaId)
{
	const ibMetaDataApplicationBase* metaData = session.GetMetaData();
	return metaData != nullptr ? dynamic_cast<const ibBackendCommandItem*>(metaData->FindAnyObjectByFilter(metaId)) : nullptr;
}

// WHAT A SCHEMA SHOWS, asked on the client's session: what it lists may depend on the person's rights. Without the right
// to it, the person gets an error, not the schema; what it could not read is the person's refusal, in the base's words —
// an unreadable list is not an empty one (the users' ListAll throws it). The method Schema's, and a login's Read.
bool BuildSchema(const ibClientSchema& schema, const std::shared_ptr<ibSession>& session, const ibDataNode& args,
	ibDataNode& result, ibProtocol::ibRefusal& refusal, ibString& error)
{
	bool done = false;
	session->Submit([&schema, &session, &args, &result, &done, &refusal, &error]() {
		if (!schema.AccessRight(*session)) {
			refusal = ibProtocol::ibRefusal::NoRight;
			error = ibT("no right to this schema");
			return;
		}
		try {
			schema.Build(*session, args, result);
			done = true;
		}
		catch (const ibCoreException& err) {
			refusal = ibProtocol::ibRefusal::Exception;
			error = err.GetErrorDescription();
		}
	}).get();
	return done;
}

// …AND EVERY SCHEMA A LOGIN NAMES (its Read), each built as above, beside the frame of its start. A schema the person has
// no right to, or one that could not be read, is left out: the client asks for it, and is told why.
void BuildSchema(ibClientInstance& instance, const ibDataNode& params, ibDataNode& result)
{
	const auto reads = params.FindField(ibProtocol::ibLogin::Read);
	ibClientFrame* const frame = instance.GetFrame();
	const std::shared_ptr<ibSession> session = instance.ShareSession();
	if (!reads || reads->Kind() != ibDataKind::Array || frame == nullptr || session == nullptr)
		return;
	ibDataNode& answered = result.Child(ibProtocol::ibLogin::Read);
	for (const ibDataValue& read : reads->AsArray()) {
		if (read.Kind() != ibDataKind::Child || !read.AsChild())
			continue;
		const std::int32_t kind = read.AsChild()->GetValue<std::int32_t>(ibProtocol::ibLogin::Schema);
		const ibClientSchema* const schema = frame->GetDocumentManager()->FindSchema(static_cast<ibProtocol::ibSchema::ibKind>(kind));
		if (schema == nullptr)
			continue;
		ibDataNode built;
		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		ibString error;
		if (!BuildSchema(*schema, session, ibDataNode(), built, refusal, error))
			continue;
		built.SetValue(ibProtocol::ibLogin::Schema, kind);
		answered.AddChild(built);
	}
}

// THE MENU AS IT STANDS NOW: each item with what it does, a command with its name, default key and picture, and whether
// it is enabled now (the desktop's EVT_UPDATE_UI): a command by the active tab's document, a schema by its own right —
// the same questions a call of it is refused by.
void DrawMenu(ibClientFrame* frame, const std::vector<ibClientMenu::Item>& items, ibDataNode& node)
{
	const ibDocManager* const manager = frame->GetDocumentManager();
	for (const ibClientMenu::Item& item : items) {
		ibDataNode& child = node.AddChild(0, 0);
		if (item.kind == ibClientMenuItemKind::Separator) {
			child.SetValue(ibProtocol::ibFrame::ibMenu::Separator, true);
			continue;
		}

		bool enabled = true;
		if (item.kind == ibClientMenuItemKind::Command) {
			const auto found = manager->GetCommands().find(item.command);
			child.SetValue(ibProtocol::ibFrame::ibMenu::Command, static_cast<std::int32_t>(item.command));
			if (found != manager->GetCommands().end()) {
				child.SetValue(ibProtocol::ibFrame::ibMenu::Title, found->second.title);
				if (!found->second.shortcut.IsEmpty())
					child.SetValue(ibProtocol::ibFrame::ibMenu::Shortcut, found->second.shortcut);
				if (found->second.picture != 0)
					child.SetValue(ibProtocol::ibFrame::ibMenu::Picture, ibBackendPicture::SendPicture(found->second.picture));
			}
			enabled = found != manager->GetCommands().end() && frame->IsCommandEnabled(item.command);
		}
		else if (item.kind == ibClientMenuItemKind::Schema) {
			child.SetValue(ibProtocol::ibFrame::ibMenu::Schema, static_cast<std::int32_t>(item.schema));
			if (item.schemaCommand != ibProtocol::ibSchema::ibCommand{})
				child.SetValue(ibProtocol::ibFrame::ibMenu::Command, static_cast<std::int32_t>(item.schemaCommand));
			child.SetValue(ibProtocol::ibFrame::ibMenu::Title, item.title);
			// …the theme is the client's own window (ibKind::Style), no schema here: nothing of it for the roles to allow
			enabled = item.schema == ibProtocol::ibSchema::ibKind::Style || frame->IsSchemaAllowed(item.schema);
		}
		else {
			child.SetValue(ibProtocol::ibFrame::ibMenu::Title, item.title);
			DrawMenu(frame, item.items, child);
		}
		// Its own picture, its id alone — the client draws it from the core, as the backend does.
		if (item.picture != 0)
			child.SetValue(ibProtocol::ibFrame::ibMenu::Picture, ibBackendPicture::SendPicture(item.picture));
		if (enabled)
			child.SetValue(ibProtocol::ibFrame::ibMenu::Enabled, true);
	}
}

// The form a call is for: the one it names by its key (a cell of the start page), the active tab's otherwise.
ibValueForm* FormOfCall(const ibClientFrame* frame, const ibString& key)
{
	return key.IsEmpty() ? frame->ActiveForm() : ibFormVisualDocument::FindFormByGuid(ibGuid(key));
}

// WHAT THE PERSON DID — an Event call's {Control, Event[, Args][, Form][, Tab]}, or one the client held and a later call
// carries (Pending): to the control of the form it names, or to a tab's own view.
void DispatchEvent(ibClientFrame* frame, const ibDataNode& call)
{
	const ibProtocol::ibEvent::ibKind event = static_cast<ibProtocol::ibEvent::ibKind>(call.GetValue<std::int32_t>(ibProtocol::ibEvent::Event));
	const ibDataNode none;
	const auto found = call.FindChild(ibProtocol::ibEvent::Args);
	const ibDataNode& args = found ? *found : none;
	// A TAB'S OWN VIEW, named by the tab — what the person did in a text, not in a control of a form; by the tab, not the
	// active one, as it may be handed over when the tab is being closed.
	const std::int32_t tabId = call.GetValue<std::int32_t>(ibProtocol::ibEvent::Tab);
	ibClientChildFrame* const tab = tabId != 0 ? frame->Tab(frame->FindTab(tabId)) : nullptr;
	ibView* const view = tab != nullptr ? tab->GetView() : nullptr;
	if (view != nullptr && view->OnClientEvent(event, args))
		return;

	// ⭐ A CELL'S "..." — no control named: its value chosen by the frame, through the session's application, for a tab
	// whose view says no application of its own and for a window over the application's tree, which is no tab.
	if (event == ibProtocol::ibEvent::ibKind::Select && !call.FindField(ibProtocol::ibEvent::Control)) {
		frame->ChooseValue(args, frame->GetSession() != nullptr ? frame->GetSession()->GetMetaData() : nullptr);
		return;
	}
	if (tabId != 0)
		return;
	if (ibValueForm* const form = FormOfCall(frame, call.GetValue<ibString>(ibProtocol::ibEvent::Form)))
		form->DispatchEvent(call.GetValue<ibFormId>(ibProtocol::ibEvent::Control), event, args);
}

// ⭐ WHERE THE PERSON IS, held by the client (protocol 3, Pending) — the latest of each, in the order it came, done on its
// session before the call that carries it, whichever: a press reads the row the cursor stands on, a read's current row
// is the cursor's. One that fails is said in the journal; the call goes on.
void DispatchPending(ibClientInstance& instance, const ibDataNode& params)
{
	const auto pending = params.FindField(ibProtocol::ibLogin::Pending);
	if (!pending)
		return;
	ibClientFrame* const frame = instance.GetFrame();
	const std::shared_ptr<ibSession> session = instance.ShareSession();
	if (frame == nullptr || session == nullptr || pending->Kind() != ibDataKind::Array)
		return;
	session->Submit([frame, pending]() {
		for (const ibDataValue& held : pending->AsArray()) {
			if (held.Kind() != ibDataKind::Child || !held.AsChild())
				continue;
			try {
				DispatchEvent(frame, *held.AsChild());
			}
			catch (const std::exception& err) {
				ibJournalWarning(ibT("client"), ibT("a held event ended with an exception: %s"),
					ibString::FromUTF8(err.what()));
			}
			catch (...) {
				ibJournalWarning(ibT("client"), ibT("a held event ended with an exception"));
			}
		}
	}).get();
}

// ⭐ WHAT A FIELD SHOWS ONCE IT IS COMMITTED — the text typed (Change {Text}), whatever the client's copy of the frame says
// of it. Where the server shows another (a text refused leaves the value as it was, ibFieldViewInput::TextProcessing), the
// base this answer is patched from takes the typed text in the field's place, and the patch carries the server's: with no
// change to say, it left what was typed showing. Only then, and in this answer's base alone: a text the server shows as
// typed is told as any change is, and the copy the client holds and the frame kept here stay one (the kept ones altered,
// an accepted text was in no patch, and the next one of the field drew the copy's old text back). A field that shows a
// text only (its State's Text): a table's cell is its rows'.
void KeepCommitted(ibDataNode& base, const ibDataNode& drawn, const ibDataNode& call)
{
	const auto args = call.FindChild(ibProtocol::ibEvent::Args);
	const std::optional<ibDataValue> typed = args ? args->FindField(ibProtocol::ibEvent::Text) : std::nullopt;
	const ibFormId control = call.GetValue<ibFormId>(ibProtocol::ibEvent::Control);
	const auto event = static_cast<ibProtocol::ibEvent::ibKind>(call.GetValue<std::int32_t>(ibProtocol::ibEvent::Event));
	if (!typed || !control.IsOk() || event != ibProtocol::ibEvent::ibKind::Change)
		return;
	const ibString form = call.GetValue<ibString>(ibProtocol::ibEvent::Form);

	// The way to the field in a view — each step a child's place among its node's children — in the form named by its key
	// (a cell of the start page), the view's own when none is named.
	std::vector<std::size_t> way;
	const auto find = [&](const auto& self, const ibDataNode& node, bool inForm) -> bool {
		inForm = inForm || node.GetValue<ibString>(ibProtocol::ibForm::Key) == form;
		std::size_t place = 0;
		for (const ibDataNode& child : node.Children()) {
			way.push_back(place++);
			if ((inForm && child.GetMetaId() == control) || self(self, child, inForm))
				return true;
			way.pop_back();
		}
		return false;
	};
	// …and the node at its end: read, or as a handle to write where it lies (`node` a root or a handle). A handle is
	// taken of a part read out of a node as it is now — the way is read first, and nothing is written on it.
	const auto walk = [&way](ibDataNode& node) -> ibDataNode& {
		ibDataNode* at = &node;
		for (const std::size_t place : way) {
			std::size_t index = 0;
			for (const ibDataNode& child : at->Children()) {
				if (index++ == place) {
					at = &at->Handle(child);
					break;
				}
			}
		}
		return *at;
	};

	// The server's text — the same as typed, nothing to do.
	std::optional<ibDataNode> shown;
	if (const auto view = drawn.FindField(ibProtocol::ibFrame::View))
		shown = view->AsChild();
	if (!shown || !find(find, *shown, form.IsEmpty()))
		return;
	const auto state = walk(*shown).FindChild(ibProtocol::ibForm::ibState::State);
	if (!state || !state->Has(ibProtocol::ibForm::ibState::Text) || state->FindField(ibProtocol::ibForm::ibState::Text) == typed)
		return;

	// Another: the typed text in the base's field, where the base has it.
	std::optional<ibDataNode> was;
	if (const auto view = base.FindField(ibProtocol::ibFrame::View))
		was = view->AsChild();
	way.clear();
	if (!was || !find(find, *was, form.IsEmpty()))
		return;
	ibDataNode& field = walk(*was);
	const auto wasState = field.FindChild(ibProtocol::ibForm::ibState::State);
	if (!wasState || !wasState->Has(ibProtocol::ibForm::ibState::Text))
		return;
	field.Handle(*wasState).SetField(ibProtocol::ibForm::ibState::Text, *typed);
	base.SetField(ibProtocol::ibFrame::View, ibDataValue::Child(std::make_shared<ibDataNode>(*was)));
}

} // namespace

ibClientHost::ibClientHost(ibApplicationInstance* applicationInstance, unsigned route)
	: m_applicationInstance(applicationInstance), m_route(route)
{
	{
		std::lock_guard<std::mutex> lock(s_hostsMutex);
		s_hosts[applicationInstance] = this;
	}
	m_round = std::thread(&ibClientHost::RoundBody, this);
}

ibClientHost::~ibClientHost()
{
	{
		std::lock_guard<std::mutex> lock(s_hostsMutex);
		s_hosts.erase(m_applicationInstance);
	}
	{
		std::lock_guard<std::mutex> lock(m_roundMutex);
		m_stop = true;
	}
	m_roundSignal.notify_all();
	if (m_round.joinable())
		m_round.join();

	// No connection is told the web addresses any more.
	if (m_addressListening != 0) {
		if (ibServedAddressRegistry* const registry = ibApplicationInstance::GetServedAddressRegistry(m_applicationInstance))
			registry->Forget(m_addressListening);
	}

	// Every client goes — each its own session's teardown (ibClientInstance::OnExit).
	std::map<ibString, std::shared_ptr<Client>> clients;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		clients.swap(m_clients);
	}
	for (auto& entry : clients) {
		StopMcpServer(*entry.second);
		entry.second->instance->OnExit();
	}

	// …and every assistant from outside: its grant stays — it is the base's, and the assistant comes back with it.
	std::vector<ibString> assistants;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const auto& entry : m_assistants)
			assistants.push_back(entry.first);
	}
	for (const ibString& id : assistants)
		RemoveAssistant(id, false);
}

ibClientHost* ibClientHost::Find(const ibApplicationInstance* applicationInstance)
{
	std::lock_guard<std::mutex> lock(s_hostsMutex);
	auto it = s_hosts.find(applicationInstance);
	return it != s_hosts.end() ? it->second : nullptr;
}

ibMcpServer* ibClientHost::GetMcpServer(const ibSession* session)
{
	ibClientHost* const host = session != nullptr ? Find(session->GetApplicationInstance()) : nullptr;
	if (host == nullptr)
		return nullptr;

	if (const std::shared_ptr<Client> client = host->FindClient(session))
		return host->GetMcpServer(*client);

	// …or an assistant's from outside: its server was made with its session.
	std::lock_guard<std::mutex> lock(host->m_mutex);
	for (const auto& entry : host->m_assistants) {
		if (entry.second->session.Get() == session)
			return entry.second->server.get();
	}
	return nullptr;
}

bool ibClientHost::CaptureFrame(const ibSession* session, ibDataNode& state)
{
	const ibClientHost* const host = session != nullptr ? Find(session->GetApplicationInstance()) : nullptr;
	const std::shared_ptr<Client> client = host != nullptr ? host->FindClient(session) : nullptr;
	if (client == nullptr)
		return false;

	std::lock_guard<std::mutex> lock(host->m_mutex);
	if (client->sent.IsEmpty())
		return false;
	state = client->GetLastFrame(ibNOT_FOUND);
	return true;
}

ibDataNode ibClientHost::Client::GetLastFrame(std::int32_t tab) const
{
	ibDataNode given = sent.Get();
	auto kept = views.find(tab);
	if (kept == views.end())
		kept = views.find(given.GetValue<std::int32_t>(ibProtocol::ibFrame::ActiveTab));
	if (kept != views.end()) {
		const ibDataNode view = kept->second.Get();
		for (const auto& field : view.Fields())
			given.AddField(field.first, field.second);
	}
	return given;
}

ibMcpServer* ibClientHost::GetMcpServer(Client& client)
{
	std::lock_guard<std::mutex> lock(client.mcpMutex);
	if (client.mcpServer == nullptr) {
		const std::shared_ptr<ibSession> session = client.instance->ShareSession();
		if (session == nullptr)
			return nullptr;
		client.mcpServer = std::make_unique<ibMcpServer>(ib::ClientHostCtorToken{ m_applicationInstance }, session.get());
	}
	return client.mcpServer.get();
}

void ibClientHost::StopMcpServer(Client& client)
{
	// In the client's session: what it lets go of is that session's, and a thread going through here may be nobody's.
	const std::shared_ptr<ibSession> session = client.instance->ShareSession();
	const ibSessionScope inThisSession(session.get());
	std::lock_guard<std::mutex> lock(client.mcpMutex);
	if (client.mcpServer != nullptr)
		client.mcpServer->Stop();
}

std::shared_ptr<ibClientHost::Assistant> ibClientHost::GetAssistant(const ibGuid& grant, const ibGuid& user, const ibString& address)
{
	const ibString id = grant.str();
	const std::lock_guard<std::mutex> making(m_assistantMaking);
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const auto found = m_assistants.find(id);
		if (found != m_assistants.end())
			return found->second;
	}

	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry(m_applicationInstance);
	if (registry == nullptr)
		return nullptr;
	ibSessionHolder holder = m_applicationInstance->CreateSession<ibSession>(ibSessionKind::Assistant,
		ibGuid(ibGuid::newGuid()).str(), address);
	if (!holder)
		return nullptr;
	ibSession* const session = holder.Get();
	// ⭐ ON THE SESSION'S OWN WORKER — the account let in and the session brought up (ibSessionRegistry::Attach: its
	// runtime built, the application's session module run), as an HTTP service's request's is. THE ACCOUNT AS THE BASE HAS
	// IT NOW: the grant names it, and one taken off since lets nobody in — the grant goes with it. A grant given in a base
	// with no users names nobody, and holds only while the base has none: let in with no name, as open access is
	// (ibAccessObject::AccessRight).
	bool admitted = false;
	session->Submit([&]() {
		admitted = user.isValid() ? registry->Attach(session, user) : registry->Attach(session, ibEmptyString, ibEmptyString);
	}).get();
	if (!admitted) {
		if (ibOAuthServer* const oauth = ibApplicationInstance::GetOAuthServer(m_applicationInstance))
			oauth->Withdraw(grant);
		return nullptr;
	}

	auto assistant = std::make_shared<Assistant>();
	assistant->grant = grant;
	assistant->server = std::make_unique<ibMcpServer>(ib::ClientHostCtorToken{ m_applicationInstance }, session);
	assistant->session = std::move(holder);
	assistant->usedMs.store(NowMs());
	std::lock_guard<std::mutex> lock(m_mutex);
	m_assistants[id] = assistant;
	return assistant;
}

void ibClientHost::RemoveAssistant(const ibString& id, bool withdrawn)
{
	std::shared_ptr<Assistant> assistant;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const auto found = m_assistants.find(id);
		if (found == m_assistants.end())
			return;
		assistant = found->second;
		m_assistants.erase(found);
	}
	if (withdrawn) {
		// On a thread that works for the base — the round's works for none.
		const ibApplicationInstanceScope working(m_applicationInstance);
		if (ibOAuthServer* const oauth = ibApplicationInstance::GetOAuthServer(m_applicationInstance))
			oauth->Withdraw(assistant->grant);
	}
	// Its server stopped in its session — what it lets go of is that session's — and gone before the session goes,
	// with the last call still holding it.
	const ibSessionScope inThisSession(assistant->session.Get());
	assistant->server->Stop();
}

std::shared_ptr<ibClientHost::Client> ibClientHost::FindClient(const ibString& id) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	auto it = m_clients.find(id);
	return it != m_clients.end() ? it->second : nullptr;
}

std::shared_ptr<ibClientHost::Client> ibClientHost::FindClient(const ibSession* session) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	for (const auto& entry : m_clients) {
		if (entry.second->instance->ShareSession().get() == session)
			return entry.second;
	}
	return nullptr;
}

void ibClientHost::RemoveClient(const ibString& id)
{
	std::shared_ptr<Client> client;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_clients.find(id);
		if (it == m_clients.end())
			return;
		client = it->second;
		m_clients.erase(it);
	}
	StopMcpServer(*client);
	client->instance->OnExit();
}

std::shared_ptr<ibClientHost::Client> ibClientHost::FindByDigest(const unsigned char* digest) const
{
	// Every digest is compared. A match does not stop the walk: the compare itself does not stop early either.
	std::shared_ptr<Client> found;
	std::lock_guard<std::mutex> lock(m_mutex);
	for (const auto& entry : m_clients) {
		const bool same = entry.second->hasToken && ibSessionToken::DigestEqual(entry.second->tokenDigest, digest);
		if (same)
			found = entry.second;
	}
	return found;
}

bool ibClientHost::ResumeByToken(const ibDataNode& params, ibDataNode& result, ibProtocol::ibRefusal& refusal, ibString& error,
	const void* connection)
{
	unsigned char raw[ibSessionToken::kBytes];
	unsigned char digest[ibSessionToken::kDigest];
	// The route it ends in was the cluster's to read; the bearer is the hex.
	ibString token;
	unsigned route = 0;
	ibSessionToken::SplitRoute(params.GetValue<ibString>(ibProtocol::ibLogin::Token), token, route);
	// A token refused names no client this socket may take back — its session gone, as for any call: no question of a
	// password, which only the login's own refusal asks.
	const auto refuse = [&refusal, &error](const ibString& text) {
		refusal = ibProtocol::ibRefusal::NoSession;
		error = text;
	};
	if (!ibSessionToken::ParseHex(token, raw) || !ibSessionToken::Hash(raw, ibSessionToken::kBytes, digest)) {
		refuse(ibT("the login was refused"));
		return false;
	}

	const std::shared_ptr<Client> client = FindByDigest(digest);
	if (!client) {
		refuse(ibT("the login was refused"));
		return false;
	}

	ibString id;
	bool expired = false;
	bool rebound = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const auto& entry : m_clients) {
			if (entry.second == client)
				id = entry.first;
		}
		if (id.IsEmpty()) {
			refuse(ibT("the login was refused"));
			return false;
		}
		const std::int64_t deadline = client->resumeDeadlineMs.load(std::memory_order_acquire);
		// Attached: the token must not move the session onto another socket. Only the window (deadline set,
		// and not yet passed) rebinds. An expired window closes the client below.
		if (deadline == 0) {
			refuse(ibT("the login was refused"));
			return false;
		}
		if (NowMs() >= deadline)
			expired = true;
		else {
			client->connection.store(connection, std::memory_order_release);
			client->resumeDeadlineMs.store(0, std::memory_order_release);
			client->instance->Touch();
			rebound = true;
		}
	}
	if (rebound) {
		if (std::shared_ptr<ibSession> session = client->instance->ShareSession())
			session->SetActivity(ibT("idle"));
	}
	if (expired) {
		RemoveClient(id);
		refuse(ibT("the login was refused"));
		return false;
	}

	// The previous client. Not a frame: Client::frame is left where the last answer put it.
	OfferResume(result, id, client->protocol, ibString());
	return true;
}

bool ibClientHost::RememberToken(Client& client, ibDataNode& result, ibProtocol::ibRefusal& refusal, ibString& error)
{
	const std::vector<unsigned char> raw = ibSessionToken::Generate();
	if (raw.size() != ibSessionToken::kBytes) {
		refusal = ibProtocol::ibRefusal::Failed;
		error = ibT("the token could not be drawn");
		return false;
	}
	unsigned char digest[ibSessionToken::kDigest];
	if (!ibSessionToken::Hash(raw.data(), raw.size(), digest)) {
		refusal = ibProtocol::ibRefusal::Failed;
		error = ibT("the token could not be drawn");
		return false;
	}
	const ibString hash = ibSessionToken::Hex(digest, ibSessionToken::kDigest);
	// Into the session's row by the registry, which writes the row's every other column too. A row held, or a
	// registry busy past its wait, is a login to repeat, not a server that failed.
	const std::shared_ptr<ibSession> session = client.instance->ShareSession();
	try {
		if (!session || !session->SetTokenHash(hash)) {
			refusal = ibProtocol::ibRefusal::NotNow;
			error = ibT("the token could not be stored");
			return false;
		}
	}
	catch (const ibCoreException& err) {
		// The base refused the write itself: no wait mends it, and the person reads the base's own words.
		refusal = ibProtocol::ibRefusal::Exception;
		error = err.GetErrorDescription();
		return false;
	}

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		std::memcpy(client.tokenDigest, digest, ibSessionToken::kDigest);
		client.hasToken = true;
	}
	// The plaintext, once, on this answer, ending in this server's route. It is not kept.
	result.SetValue(ibProtocol::ibLogin::Token,
		ibSessionToken::WithRoute(ibSessionToken::Hex(raw.data(), raw.size()), m_route));
	return true;
}

void ibClientHost::Disconnect(const void* connection)
{
	if (connection == nullptr)
		return;

	// Who was on this socket, copied out before anyone is classified: a thin client stays, for Resume seconds;
	// every other kind ends as it always has. The host's destructor does not come through here — it ends them all.
	std::vector<std::shared_ptr<Client>> matched;
	std::vector<std::shared_ptr<Client>> transportGone;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_notifiers.erase(connection);
		m_addressConnections.erase(connection);
		for (const auto& entry : m_clients) {
			if (entry.second->connection.load(std::memory_order_acquire) == connection)
				matched.push_back(entry.second);
			// A debugger's connection takes nobody with it: its client is no longer told the debugger's news.
			if (entry.second->debugChannel.connection.load(std::memory_order_acquire) == connection)
				entry.second->debugChannel.connection.store(nullptr, std::memory_order_release);
			// …nor an assistant's: only nothing is listening to that person's server any more.
			if (entry.second->mcpChannel.connection.load(std::memory_order_acquire) == connection) {
				entry.second->mcpChannel.connection.store(nullptr, std::memory_order_release);
				transportGone.push_back(entry.second);
			}
			// …nor the reads': the client's next read opens another.
			if (entry.second->fetchChannel.connection.load(std::memory_order_acquire) == connection)
				entry.second->fetchChannel.connection.store(nullptr, std::memory_order_release);
		}
	}
	for (const std::shared_ptr<Client>& client : transportGone) {
		const std::shared_ptr<ibSession> session = client->instance->ShareSession();
		const ibSessionScope inThisSession(session.get());
		{
			std::lock_guard<std::mutex> lock(client->mcpMutex);
			// Unless the client has already opened another in its place: that one is listening.
			if (client->mcpServer != nullptr && client->mcpChannel.connection.load(std::memory_order_acquire) == nullptr)
				client->mcpServer->Listen(nullptr);
		}
		// The assistant window's menu item stands on it (ibSchemaAssistant::AccessRight).
		NotifyChanged(client->instance.get());
	}

	struct Held {
		std::shared_ptr<Client> client;
		bool                    grace = false;
	};
	std::vector<Held> held;
	held.reserve(matched.size());
	for (const std::shared_ptr<Client>& client : matched)
		held.push_back(Held{ client, WindowFor(client->connection.load(std::memory_order_acquire), *client->instance) });

	const std::int64_t deadline = NowMs() + ResumeWindowMs();
	std::vector<std::shared_ptr<Client>> gone;
	std::vector<std::shared_ptr<Client>> detaching;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const Held& one : held) {
			if (one.client->connection.load(std::memory_order_acquire) != connection)
				continue;   // returned already, on some other call
			ibString id;
			for (const auto& entry : m_clients) {
				if (entry.second == one.client)
					id = entry.first;
			}
			if (id.IsEmpty())
				continue;
			// …the window only for a client that has its token to come back with: one nobody was let into yet (connect,
			// its login to come) goes at once.
			if (one.grace && one.client->hasToken) {
				// The deadline first. A call that already sees the cleared connection still sees a
				// deadline, and only a client marked connectionless at login is callable with no connection.
				one.client->resumeDeadlineMs.store(deadline, std::memory_order_release);
				detaching.push_back(one.client);
			}
			else {
				gone.push_back(one.client);
				m_clients.erase(id);
			}
		}
	}
	for (const std::shared_ptr<Client>& client : detaching) {
		if (std::shared_ptr<ibSession> session = client->instance->ShareSession())
			session->SetActivity(DetachedUntil(deadline));
	}
	if (!detaching.empty()) {
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const std::shared_ptr<Client>& client : detaching) {
			// A resume that landed during the probe owns the client again.
			if (client->connection.load(std::memory_order_acquire) == connection
				&& client->resumeDeadlineMs.load(std::memory_order_acquire) != 0)
				client->connection.store(nullptr, std::memory_order_release);
		}
	}
	for (const std::shared_ptr<Client>& client : gone) {
		StopMcpServer(*client);
		client->instance->OnExit();
	}
}

bool ibClientHost::Connected(const void* connection) const
{
	if (connection == nullptr)
		return false;

	std::lock_guard<std::mutex> lock(m_mutex);
	for (const auto& it : m_clients) {
		if (it.second->connection == connection || it.second->debugChannel.connection == connection
			|| it.second->mcpChannel.connection == connection || it.second->fetchChannel.connection == connection)
			return true;
	}
	// …or a web server listens on it to the base's addresses: it logs nobody in, and stays.
	return m_addressConnections.contains(connection);
}

void ibClientHost::SetNotifier(const void* connection, std::function<void(const ibMemoryBuffer& packet)> notify)
{
	if (connection == nullptr)
		return;
	std::lock_guard<std::mutex> lock(m_mutex);
	if (notify)
		m_notifiers[connection] = std::move(notify);
	else
		m_notifiers.erase(connection);
}

void ibClientHost::NotifyChanged(const ibClientInstance* instance)
{
	std::shared_ptr<Client> client;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const auto& entry : m_clients) {
			if (entry.second->instance.get() == instance)
				client = entry.second;
		}
	}
	// …unless the call being answered carries it, or it is to be told already.
	if (client == nullptr || client->answering.load(std::memory_order_acquire)
		|| client->changed.exchange(true, std::memory_order_acq_rel))
		return;

	// ⭐ TOLD WHEN THE SESSION IS FREE, NOT NOW. The client asks for its frame at once and its window waits for the answer,
	// and only the session's worker can draw one: told in the middle of the session's work — an assistant's edit, an
	// application being applied — the window stood until that work ended, and asked again for each step of it
	// (2026-12-25: the studio stopped answering while an application was being built in it). Handed to the round, which
	// puts it behind the work under way: from here it would run at once, inside it (ibWorkerPool::Submit).
	{
		std::lock_guard<std::mutex> lock(m_roundMutex);
		m_changedClients.push_back(std::move(client));
	}
	m_roundSignal.notify_all();
}

void ibClientHost::SendChanged(Client& client)
{
	if (!client.changed.exchange(false, std::memory_order_acq_rel))
		return;   // a frame drawn since carried it (Run)

	// The client's id and how its connection is told — sent outside the lock: a transport's send may wait on its socket.
	ibString id;
	std::function<void(const ibMemoryBuffer& packet)> notify;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const auto& entry : m_clients) {
			if (entry.second.get() != &client)
				continue;
			const auto found = m_notifiers.find(client.connection.load(std::memory_order_acquire));
			if (found != m_notifiers.end()) {
				id = entry.first;
				notify = found->second;
			}
			break;
		}
	}
	if (!notify)
		return;

	// A notification — no id, no answer wanted: the client asks for its frame by itself.
	notify(Notification(ibProtocol::ibRpc::Changed, ibDataNode(), id));
}

void ibClientHost::NotifyDebug(const ibClientInstance* instance, const ibDataNode& event)
{
	NotifyChannel(instance, &Client::debugChannel, ibProtocol::ibRpc::Debug, event);
}

void ibClientHost::NotifyMcp(const ibClientInstance* instance, const ibString& message)
{
	ibDataNode params;
	params.SetValue(ibProtocol::ibMcp::Message, message);
	NotifyChannel(instance, &Client::mcpChannel, ibProtocol::ibRpc::Mcp, params);
}

void ibClientHost::NotifyChannel(const ibClientInstance* instance, Channel Client::* channel, const char* method,
	const ibDataNode& params)
{
	// As NotifyChanged — the id and the notifier taken under the lock, sent outside it; the channel's connection's, and
	// told whatever call is being answered: the news is no part of a frame.
	ibString id;
	std::function<void(const ibMemoryBuffer& packet)> notify;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const auto& [clientId, client] : m_clients) {
			if (client->instance.get() != instance)
				continue;
			const auto found = m_notifiers.find(((*client).*channel).connection.load(std::memory_order_acquire));
			if (found != m_notifiers.end()) {
				id = clientId;
				notify = found->second;
			}
			break;
		}
	}
	if (!notify)
		return;

	// The envelope written as NotifyChanged's — the method where an answer's id stands, which is how a connection tells
	// the news from an answer (ibProtocolConnectionServer).
	notify(Notification(method, params, id));
}

//*******************************************************************************************
//*                                        The door                                         *
//*******************************************************************************************

ibMemoryBuffer ibClientHost::Call(const ibMemoryBuffer& packet, const void* connection, const ibString& address)
{
	// The request's bytes checked and taken as the node they are — nothing parsed; the answer is the bytes it is written
	// into, handed back as they are.
	const std::int64_t reading = NowMs();
	ibRpcRequest request;
	ibString error;
	const std::optional<ibDataNode> answer = ibRpcParseRequest(packet, request, error)
		? Call(request, connection, address, NowMs() - reading, packet.GetDataLen())
		: Refused(ibDataValue(), static_cast<std::int64_t>(ibRpcError::Parse), error);
	ibMemoryBuffer bytes;
	if (answer)
		ibBinaryProvider().Write(*answer, bytes);
	return bytes;
}

ibString ibClientHost::Call(const ibString& text, const void* connection, const ibString& address)
{
	const std::int64_t reading = NowMs();
	ibRpcRequest request;
	ibString error;
	bool unknownType = false;
	std::optional<ibDataNode> answer = ibRpcParseRequest(text, request, error, unknownType)
		? Call(request, connection, address, NowMs() - reading, text.length())
		: Refused(ibDataValue(), static_cast<std::int64_t>(ibRpcError::Parse), error);
	if (!answer)
		return ibString();
	answer->SetValue(ibProtocol::ibRpc::Version, ibString(ibT("2.0")));
	return ibRpcRenderNode(*answer);
}

std::optional<ibDataNode> ibClientHost::Call(const ibRpcRequest& given, const void* connection, const ibString& address,
	std::int64_t read, std::size_t size)
{
	// ⭐⭐ A CALL'S TYPES ARE ITS SESSION'S (Max, 2026-10-15: the metadata is taken from the session). A node a client hands back
	// names its type by its clsid, or — read from a text (a JSON view, a clipboard's) — by a word (NodeType), and the word is
	// a class of the application the CALLER's session works in. This thread works for none yet: the thread's lookup
	// (activeMetaData) threw "works for no base" at every such call. So the words a request kept are looked up in the
	// application of that client's session (ibRpcLookupTypes) — a request that kept none is not written again.
	ibRpcRequest request = given;
	// Who calls, read once — and a Client that is no text is refused as any other malformed parameter: read past the guard
	// below, it ended the call with no answer at all, and whoever sent it waited for ever (2026-12-23).
	ibString callerId;
	try {
		callerId = request.m_params.GetValue<ibString>(ibProtocol::ibLogin::Client);
	}
	catch (const ibCoreException& err) {
		if (!request.WantsAnswer())
			return std::nullopt;
		return Refused(request.m_id, static_cast<std::int64_t>(ibProtocol::ibRefusal::BadParameter), err.GetErrorDescription());
	}
	const std::shared_ptr<Client> caller = FindClient(callerId);
	const std::shared_ptr<ibSession> session = caller != nullptr ? caller->instance->ShareSession() : nullptr;
	if (session != nullptr)
		ibRpcLookupTypes(request.m_params, session->GetMetaData());

	const ibProtocol::ibMethod method = ibProtocol::MethodFromName(request.m_method.ToUtf8().c_str());
	if (method == ibProtocol::ibMethod::Unknown) {
		if (!request.WantsAnswer())
			return std::nullopt;
		return Refused(request.m_id, static_cast<std::int64_t>(ibRpcError::MethodNotFound),
			ibString::Format(ibT("no method named '%s'"), request.m_method));
	}

	// THE LAST ANSWER OF A CLIENT THAT OPTED IN. The same id with the same method and params is the saved text,
	// and it is not run again. A different call under that id, or an older id, is refused and not run. A login
	// does not take the slot: the lost call is retried after login {Token}, with its own id. Who may call is
	// decided before the slot is read, so a detached client does not hand its last answer to whoever names it.
	// Nor does the debugger's, the assistant's or a read: answered at once beside the client's calls, by a connection of
	// their own, which each lets in itself (Debug, Mcp, Fetch).
	const bool tokenLogin = method == ibProtocol::ibMethod::Login
		&& !request.m_params.Has(ibProtocol::ibLogin::User)
		&& request.m_params.Has(ibProtocol::ibLogin::Token);
	struct Slot {
		std::shared_ptr<Client> client;
		bool                    owner = false;   // set only by the call that sets replyPending
		~Slot()
		{
			if (!owner || !client)
				return;
			std::lock_guard<std::mutex> lock(client->lock);
			client->replyPending = false;
			client->replyWait.notify_all();
		}
	} slot;
	unsigned char callDigest[32] = {};
	if (request.WantsAnswer() && !tokenLogin && method != ibProtocol::ibMethod::Login && method != ibProtocol::ibMethod::Debug
		&& method != ibProtocol::ibMethod::Mcp && method != ibProtocol::ibMethod::Fetch) {
		slot.client = FindClient(callerId);
		if (slot.client) {
			std::unique_lock<std::mutex> lock(slot.client->lock);
			if (!MayCall(slot.client->connectionless, slot.client->connection.load(std::memory_order_acquire),
				slot.client->resumeDeadlineMs.load(std::memory_order_acquire), connection)) {
				lock.unlock();
				slot.client.reset();
				return Refused(request.m_id, static_cast<std::int64_t>(ibProtocol::ibRefusal::NoSession), ibT("the client is not connected"));
			}
			if (slot.client->dedupe) {
				CallDigest(request.m_method, request.m_params, callDigest);
				for (;;) {
					if (slot.client->replyPending) {
						slot.client->replyWait.wait(lock);
						continue;
					}
					if (slot.client->hasReply && IdLess(request.m_id, slot.client->replyId)) {
						lock.unlock();
						slot.client.reset();
						return Refused(request.m_id, static_cast<std::int64_t>(ibProtocol::ibRefusal::BadParameter),
							ibT("the call id is older than the last one answered"));
					}
					if (slot.client->hasReply && slot.client->replyId == request.m_id) {
						const bool same = slot.client->hasReply == true
							&& std::memcmp(callDigest, slot.client->replyDigest, sizeof(callDigest)) == 0;
						if (same) {
							return slot.client->reply.Get();
						}
						lock.unlock();
						slot.client.reset();
						return Refused(request.m_id, static_cast<std::int64_t>(ibProtocol::ibRefusal::BadParameter),
							ibT("the call id was already answered for another call"));
					}
					slot.client->replyPending = true;
					slot.client->pendingId = request.m_id;
					slot.owner = true;
					break;
				}
			}
			else
				slot.client.reset();
		}
	}

	// ⭐ THE RESULT IS WRITTEN WHERE IT GOES — into its envelope, the bytes the answer is: nothing is copied into one after.
	ibDataNode answer = Answer(request.m_id);
	ibDataNode& result = answer.Child(ibProtocol::ibRpc::Result);
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	// …told to a measurement of the clients' calls.
	ibProfiledCall profiled(session.get(), method, request.m_params);
	ibJournalStopwatch took;
	took.Resume();
	// ⚠ A CALL IS ANSWERED, WHATEVER CAME OUT OF IT. What a method does not refuse itself — its session's worker
	// refused the task (no room for a stack, 2026-10-31) — went past the answer, and the client waited for ever.
	bool done = false;
	try {
		done = Call(method, request.m_params, result, refusal, error, connection, address);
	}
	catch (const std::exception& err) {
		refusal = ibProtocol::ibRefusal::Failed;
		error = ibString::FromUTF8(err.what());
	}
	catch (...) {
		refusal = ibProtocol::ibRefusal::Failed;
		error = ibT("the call ended with an exception");
	}
	took.Pause();

	// EACH CALL, A LINE — what a client asked, how long it took, why it was refused: the client's side of the work, in
	// order beside the engine's own, for a file base in the client's process as for the application server.
	if (done)
		ibJournalInfo(ibT("client"), ibT("%s: %lld ms"), request.m_method, took.Ms());
	else
		ibJournalWarning(ibT("client"), ibT("%s refused (%d) after %lld ms: %s"), request.m_method,
			static_cast<int>(refusal), took.Ms(), error);
	// …and before it, the request: read, and how long it was.
	ibJournalInfo(ibT("client"), ibT("  request read %lld ms, %zu long"), read, size);

	if (!request.WantsAnswer())
		return std::nullopt;

	// …and the answer: a refusal in place of the result, or the names of the types its nodes are beside it.
	const std::int64_t writing = NowMs();
	if (done) {
		ibRpcNameTypes(answer);
	}
	else {
		answer.RemoveField(ibProtocol::ibRpc::Result);
		ibDataNode& refused = answer.Child(ibProtocol::ibRpc::Error);
		refused.AddField(ibProtocol::ibRpc::Code, ibDataValue::Int(static_cast<std::int64_t>(refusal)));
		refused.SetValue(ibProtocol::ibRpc::Message, error);
	}
	ibJournalInfo(ibT("client"), ibT("  answer written %lld ms, %zu bytes"), NowMs() - writing, answer.Weight());
	profiled.Answered(answer);
	// A detached NoSession was not accepted, so it is not the call's answer. Anything else, including a refusal, is.
	// Only the call that owns the slot writes it: a lookup that returned the saved answer never did.
	if (slot.owner && slot.client && (done || refusal != ibProtocol::ibRefusal::NoSession)) {
		std::lock_guard<std::mutex> lock(slot.client->lock);
		slot.client->hasReply = true;
		slot.client->replyId = request.m_id;
		std::memcpy(slot.client->replyDigest, callDigest, sizeof(callDigest));
		slot.client->reply = answer;
	}
	return answer;
}

bool ibClientHost::Call(ibProtocol::ibMethod method, const ibDataNode& params, ibDataNode& result, ibProtocol::ibRefusal& refusal,
	ibString& error, const void* connection, const ibString& address)
{
	bool done = false;
	refusal = ibProtocol::ibRefusal::None;
	error.clear();
	// Why, and its text — said together by every refusal below.
	const auto refuse = [&refusal, &error](ibProtocol::ibRefusal why, const ibString& text) { refusal = why; error = text; };
	// THE PROCESS'S MEMORY LIMIT, asked here and not at the work: a refusal takes no fiber. Near it what is new — a client,
	// a window — is not let in; a little further nothing is done but leaving. Answers whether it refused.
	const auto refuseIfFull = [&refuse](bool (ibApplicationHost::*question)() const) {
		const ibApplicationHost* const host = ibApplicationHost::Get();
		if (host == nullptr || !(host->*question)())
			return false;
		refuse(ibProtocol::ibRefusal::NotNow, ibString::Format(ibT("the server is full: it is near its memory limit of %zu MB"), host->GetMemoryLimit()));
		return true;
	};
	// ⭐ A CLIENT NOBODY IS LET INTO YET (connect, its login not done) is asked nothing but its login and its logout: its
	// session is anonymous — no application, no rights. A call naming it is refused as a client not logged in.
	const auto anonymous = [this, &params]() {
		const std::shared_ptr<Client> named = FindClient(params.GetValue<ibString>(ibProtocol::ibLogin::Client));
		const std::shared_ptr<ibSession> session = named != nullptr ? named->instance->ShareSession() : nullptr;
		return session != nullptr && session->Auth() == ibAuthState::Anonymous;
	};

	if (method == ibProtocol::ibMethod::Unknown) {
		refuse(ibProtocol::ibRefusal::NotFound, ibT("no such method"));
	}
	else if (method != ibProtocol::ibMethod::Login && method != ibProtocol::ibMethod::Logout && anonymous()) {
		refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has not logged in"));
	}
	else if (method == ibProtocol::ibMethod::Login) {
		const bool byToken = !params.Has(ibProtocol::ibLogin::User)
			&& params.Has(ibProtocol::ibLogin::Token);
		if (byToken) {
			// The same client. No frame is drawn, and the frame number stays, so the next frame {Since} is a patch.
			done = ResumeByToken(params, result, refusal, error, connection);
		}
		else {
		// ⭐ THE CLIENT CONNECT MADE, ITS SESSION ANONYMOUS — a person let into it, once (ibSessionRegistry::Attach): the
		// login and the start run as work of their own, so a login or a start that asks the person something returns here
		// with the request. Whatever else it comes to, the client ends with it — the ticket burnt, the next try connects
		// again; only a client already in use is left as it is.
		const ibString id = params.GetValue<ibString>(ibProtocol::ibLogin::Client);
		const std::shared_ptr<Client> client = FindClient(id);
		// ⭐ TWO VERSIONS MEET AT CONNECT — a client below 11 logs in without it, naming no Client and its version among the
		// login's params: refused in words, which it says as they are, not as a client to connect (it cannot) or a password.
		if (client == nullptr && !params.Has(ibProtocol::ibLogin::Client) && params.Has(ibProtocol::ibLogin::Protocol)) {
			refuse(ibProtocol::ibRefusal::Failed, ibString::Format(
				_("This client is of an older build than the server (protocol %d, the server's %d): update the client."),
				params.GetValue<std::int32_t>(ibProtocol::ibLogin::Protocol), ibProtocol::Version));
		}
		else if (client == nullptr) {
			refuse(ibProtocol::ibRefusal::Failed, ibT("no such client: connect first"));
		}
		else {
			std::lock_guard<std::mutex> clientLock(client->lock);
			const std::shared_ptr<ibSession> session = client->instance->ShareSession();
			if (!MayCall(client->connectionless, client->connection.load(std::memory_order_acquire),
				client->resumeDeadlineMs.load(std::memory_order_acquire), connection)) {
				refuse(ibProtocol::ibRefusal::Failed, ibT("the client is not connected"));
			}
			// …its ticket burnt — a login refused it, the client on its way out: connect anew.
			else if (session == nullptr || session->Auth() == ibAuthState::AuthFailed) {
				refuse(ibProtocol::ibRefusal::Failed, ibT("the client has no session"));
			}
			else if (session->Auth() != ibAuthState::Anonymous) {
				refuse(ibProtocol::ibRefusal::Failed, ibT("the client has logged in already"));
			}
			else if (refuseIfFull(&ibApplicationHost::IsMemoryLimitNear)) {
				RemoveClient(id);
			}
			else {
			// …its time counted from the login now: the round does not take a client away while a person is let into it.
			client->instance->Touch();
			ibClientInstance* const instance = client->instance.get();
			// ⭐ THE LOGIN AND THE START, ONE WORK on the session's worker: a compile that fails says so in the frame's error
			// window, a question to the person, answered only from work this host runs. What the login came to is kept
			// beside the work — shared, since a work that waits for the person outlives this call.
			struct Opened {
				ibSession::OpenResult result = ibSession::OpenResult::Failed;
				ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
				ibString              error;
			};
			const auto opened = std::make_shared<Opened>();
			const ibString user = params.GetValue<ibString>(ibProtocol::ibLogin::User);
			const ibString password = params.GetValue<ibString>(ibProtocol::ibLogin::Password);
			done = Run(*client, [instance, user, password, opened](ibClientFrame*) {
				try {
					opened->result = instance->Open(user, password);
				}
				// Too many wrong passwords is still the password's. Anything else raised is no question of it, said as it
				// is: A REGISTRY THAT DID NOT ANSWER is a busy server, not a wrong name — read as a wrong password, it sent
				// people under load back to the login window to type a password nobody had questioned (2026-10-23, 300 people
				// at once).
				catch (const ibBackendSessionException& err) {
					opened->refusal = err.GetKind() == ibBackendSessionException::Kind::LoginThrottled
						? ibProtocol::ibRefusal::LoginRefused : ibProtocol::ibRefusal::Failed;
					opened->error = err.GetErrorDescription();
				}
				catch (const ibCoreException& err) {
					opened->refusal = ibProtocol::ibRefusal::Failed;
					opened->error = err.GetErrorDescription();
				}
				if (opened->result == ibSession::OpenResult::Authenticated)
					instance->Start();
			}, 0, result, refusal, error);
			if (client->instance->GetFrame() == nullptr && !client->unsettled.valid()) {
				// The login or the start refused the client — whatever the drawing after it met: a refused login ends the
				// session, and the frame's drawing then races its teardown.
				done = false;
				if (opened->refusal != ibProtocol::ibRefusal::None)
					refuse(opened->refusal, opened->error);
				else if (opened->result == ibSession::OpenResult::Failed)
					refuse(ibProtocol::ibRefusal::LoginRefused, _("Wrong user or password entered!"));
				// Cancelled — a failure the frame's error window said, read and answered — or a start that refused: the
				// person has seen what there was to see.
				else
					refuse(ibProtocol::ibRefusal::StartRefused, ibT("the start was refused"));
			}
			if (!done)
				RemoveClient(id);
			else if (!WindowFor(client->connection.load(std::memory_order_acquire), *client->instance)) {
				// No window: no token, and `resume` is not offered. The answer is the frame, as before.
				result.SetValue(ibProtocol::ibLogin::Client, id);
				result.SetValue(ibProtocol::ibLogin::Protocol, client->protocol);
			}
			else if (!RememberToken(*client, result, refusal, error)) {
				done = false;
				RemoveClient(id);
			}
			else {
				// THE VERSION BOTH SPEAK — the older of the two — and what the server offers beyond it. `resume` is
				// listed, so a client that does not know it never depends on it. Naming it on the request opts into
				// the slot. RememberToken has put Token on the answer, once.
				if (AskedResume(params))
					client->dedupe = true;
				OfferResume(result, id, client->protocol, result.GetValue<ibString>(ibProtocol::ibLogin::Token));
			}
			// WHAT THE CLIENT READS RIGHT AFTER ITS START, read in it (Read) — each schema it names, built as `schema`
			// would build it, beside the frame: the studio's debugger store was a call of its own at every start, for
			// an empty answer where the application has no debugger. Only once the start is done, not waiting.
			if (done && !client->unsettled.valid())
				BuildSchema(*client->instance, params, result);
			// The language the client's own words are said in: the session's — its user's, else the base's — as the server
			// says its own to it (ibSession::GetLocale).
			if (done)
				result.SetValue(ibProtocol::ibLogin::Locale, session->GetLocale());
			// …and the person the session is, as the client greets them: the user's full name, else their name - none in a
			// base with no users.
			if (done) {
				const ibUserInfo& user = session->GetUserInfo();
				result.SetValue(ibProtocol::ibLogin::FullName,
					!user.m_strUserFullName.IsEmpty() ? user.m_strUserFullName : user.m_strUserName);
			}
			}
		}
		}
	}
	else if (method == ibProtocol::ibMethod::Connect) {
		// ⭐ THE CLIENT AND ITS SESSION, ANONYMOUS (protocol 11) — made before anybody is let in, as the registry makes every
		// session (ibSessionRegistry::Connect): its row says "logging in", nobody is in it until the login lets a person in,
		// and it is asked nothing but that login and its logout. The names the login window offers are read IN it.
		std::int32_t protocol = 1;
		params.GetValue(ibProtocol::ibLogin::Protocol, protocol);
		std::int32_t mode = static_cast<std::int32_t>(ibProtocol::ibLogin::ibMode::Workspace);
		params.GetValue(ibProtocol::ibLogin::Mode, mode);
		// ⭐ ONE PLATFORM ON BOTH SIDES — a client names its version with its build, and another build is refused here, before
		// anything is made: the two meet at connect, and a client of another build was asked for a password forever
		// (2026-12-14). The browser's page names its web server's (src/platform.js); one that names none — a page no web
	// server served, a call over HTTP — is compared by nobody.
		const ibString platform = params.GetValue<ibString>(ibProtocol::ibLogin::Platform);
		if (protocol < 1) {
			refuse(ibProtocol::ibRefusal::Failed, ibString::Format(ibT("no protocol version %d"), protocol));
		}
		else if (!platform.IsEmpty() && platform != GetPlatformVersion()) {
			refuse(ibProtocol::ibRefusal::Failed, ibString::Format(
				_("The client's platform version is %s, the server's is %s: update the older of the two."), platform,
				GetPlatformVersion()));
		}
		else if (!refuseIfFull(&ibApplicationHost::IsMemoryLimitNear)) {
			auto client = std::make_shared<Client>();
			const ibString id = ibGuid(ibGuid::newGuid()).str();
			client->instance = std::make_shared<ibClientInstance>(m_applicationInstance, id, address, static_cast<ibProtocol::ibLogin::ibMode>(mode));
			client->connectionless = connection == nullptr;
			client->connection.store(connection, std::memory_order_relaxed);
			client->protocol = std::min(protocol, ibProtocol::Version);
			// THE SESSION AND ITS FRAME — false: none was made; thrown: refused before any login (another studio at work),
			// said as it is. Read as a wrong password, it opened the client's login window on a question nobody asked
			// (2026-10-20). A client refused here was never kept: it goes with this call, and its session with it.
			bool made = false;
			try {
				made = client->instance->CreateSession();
				if (!made)
					refuse(ibProtocol::ibRefusal::Failed, ibT("the session could not be made"));
			}
			catch (const ibCoreException& err) {
				refuse(ibProtocol::ibRefusal::Failed, err.GetErrorDescription());
			}
			if (made) {
				try {
					// The names, as the desktop's login window lists them — read with the thread working for the session, as
					// the login's search for the person is (ibSessionRegistry::Attach).
					std::vector<ibDataValue> names;
					{
						const ibSessionScope working(client->instance->ShareSession().get());
						for (const ibUserInfo::Brief& user : ibUserInfo::ListAll())
							names.push_back(ibDataValue::String(user.m_strUserName));

						// …and what the application is seen by, before a person is in: its own splash and its window's picture.
						// The studio is the platform's window and shows the platform's.
						// ⚠ THE BASE'S, held while it is read: the session has an application of its own only once somebody is let in
						// (ibSession::GetMetaData), and asked here it had none, so no picture was ever sent.
						ibMetaDataApplicationBase* const active = mode == static_cast<std::int32_t>(ibProtocol::ibLogin::ibMode::Workspace)
							? ibApplicationInstance::GetActiveMetaData(m_applicationInstance) : nullptr;
						const auto held = active != nullptr ? active->shared_from_this() : nullptr;
						if (const ibValueMetaObjectApplication* const root = held != nullptr ? active->GetRootMetaObject() : nullptr) {
							if (const ibPicture logo = root->GetLogoPicture(); logo.IsOk())
								result.SetValue(ibProtocol::ibLogin::Logo, logo.GetData());
							if (const ibPicture icon = root->GetIconPicture(); icon.IsOk())
								result.SetValue(ibProtocol::ibLogin::Icon, icon.GetData());
						}
					}
					{
						std::lock_guard<std::mutex> lock(m_mutex);
						m_clients[id] = client;
					}
					result.SetValue(ibProtocol::ibLogin::Client, id);
					result.SetValue(ibProtocol::ibLogin::Protocol, client->protocol);
					// …and the server's own platform, which the client compares as the server compared its.
					result.SetValue(ibProtocol::ibLogin::Platform, GetPlatformVersion());
					result.AddField(ibProtocol::ibLogin::Users, ibDataValue::Array(std::move(names)));
					// …and the language the login window speaks: the base's, as the login's answer names it.
					result.SetValue(ibProtocol::ibLogin::Locale, m_applicationInstance->GetLocale());
					done = true;
				}
				catch (const ibCoreException& err) {
					refuse(ibProtocol::ibRefusal::Failed, err.GetErrorDescription());
				}
			}
		}
	}
	else if (method == ibProtocol::ibMethod::Logout) {
		const std::shared_ptr<Client> client = FindClient(params.GetValue<ibString>(ibProtocol::ibLogin::Client));
		if (client == nullptr) {
			done = true;
		}
		else {
			bool allowed = false;
			{
				std::lock_guard<std::mutex> clientLock(client->lock);
				allowed = MayCall(client->connectionless, client->connection.load(std::memory_order_acquire),
					client->resumeDeadlineMs.load(std::memory_order_acquire), connection);
			}
			if (!allowed)
				refuse(ibProtocol::ibRefusal::NoSession, ibT("the client is not connected"));
			else {
				RemoveClient(params.GetValue<ibString>(ibProtocol::ibLogin::Client));
				done = true;
			}
		}
	}
	else if (method == ibProtocol::ibMethod::Addresses) {
		// The web server's — no client: it is the transport, and the list is the base's.
		done = Addresses(connection, result, refusal, error);
	}
	else if (method == ibProtocol::ibMethod::Serve) {
		done = Serve(params, address, result, refusal, error);
	}
	else if (method == ibProtocol::ibMethod::Debug) {
		// ⭐ BESIDE THE CLIENT'S CALLS, NOT AFTER THEM (protocol 6): not under the client's lock and with no frame — a step
		// is not queued behind a call waiting on the very stop it would let go.
		const std::shared_ptr<Client> client = FindClient(params.GetValue<ibString>(ibProtocol::ibLogin::Client));
		if (client == nullptr)
			refuse(ibProtocol::ibRefusal::NoSession, ibT("no such client"));
		else
			done = Debug(*client, params, result, refusal, error, connection);
	}
	else if (method != ibProtocol::ibMethod::Close && refuseIfFull(&ibApplicationHost::IsMemoryFull)) {
		// Said. Closing a window, as Logout above, is how the memory comes back.
	}
	else if (method == ibProtocol::ibMethod::Mcp) {
		// ⭐ BESIDE THE CLIENT'S CALLS, as the debugger's (protocol 7): a tool working does not hold the person's window up.
		const std::shared_ptr<Client> client = FindClient(params.GetValue<ibString>(ibProtocol::ibLogin::Client));
		if (client == nullptr)
			refuse(ibProtocol::ibRefusal::NoSession, ibT("no such client"));
		else
			done = Mcp(*client, params, result, refusal, error, connection);
	}
	else if (method == ibProtocol::ibMethod::Fetch) {
		// ⭐ BESIDE THE CLIENT'S CALLS, as the assistant's (protocol 9): a list's rows or a report's part read in the
		// background does not hold the person's window up — the frame it asks for meanwhile waits for none of it.
		const std::shared_ptr<Client> client = FindClient(params.GetValue<ibString>(ibProtocol::ibLogin::Client));
		if (client == nullptr)
			refuse(ibProtocol::ibRefusal::NoSession, ibT("no such client"));
		else
			done = Fetch(*client, params, result, refusal, error, connection);
	}
	else {
		const std::shared_ptr<Client> client = FindClient(params.GetValue<ibString>(ibProtocol::ibLogin::Client));
		if (client == nullptr) {
			refuse(ibProtocol::ibRefusal::NoSession, ibT("no such client"));
		}
		else {
			std::lock_guard<std::mutex> clientLock(client->lock);
			// Detached, or a socket that is not this client's: the public Client id is not the bearer.
			if (!MayCall(client->connectionless, client->connection.load(std::memory_order_acquire),
				client->resumeDeadlineMs.load(std::memory_order_acquire), connection)) {
				refuse(ibProtocol::ibRefusal::NoSession, ibT("the client is not connected"));
			}
			else {
			client->instance->Touch();
			DispatchPending(*client->instance, params);
			// The frame the client holds — the number it was last answered with; 0 or absent: none, the frame whole.
			const std::int32_t since = params.GetValue<std::int32_t>(ibProtocol::ibLogin::Since);

			if (method == ibProtocol::ibMethod::Frame) {
				done = Run(*client, nullptr, since, result, refusal, error);
			}
			else if (method == ibProtocol::ibMethod::Schema) {
				// Asked of the doc manager of the client's frame — what its application offers — and asked on the
				// client's session: what a schema lists, and what it acts on, may depend on the person's rights.
				const ibProtocol::ibSchema::ibKind kind = static_cast<ibProtocol::ibSchema::ibKind>(params.GetValue<std::int32_t>(ibProtocol::ibSchema::Schema));
				ibClientFrame* const frame = client->instance->GetFrame();
				std::shared_ptr<ibSession> session = client->instance->ShareSession();
				const ibClientSchema* const schema = frame != nullptr ? frame->GetDocumentManager()->FindSchema(kind) : nullptr;
				auto found = params.FindChild(ibProtocol::ibSchema::Args);
				const ibDataNode args = found ? *found : ibDataNode();
				if (frame == nullptr || session == nullptr) {
					refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
				}
				else if (schema == nullptr) {
					refuse(ibProtocol::ibRefusal::NotFound, ibT("no such schema"));
				}
				else if (!params.FindField(ibProtocol::ibSchema::Command)) {
					done = BuildSchema(*schema, session, args, result, refusal, error);
				}
				else {
					// What a person did in it: refused before anything is done, or the work that does it — run as the
					// client's work, so the answer is the frame, with what it opened.
					const std::int32_t command = params.GetValue<std::int32_t>(ibProtocol::ibSchema::Command);
					std::function<void()> work;
					session->Submit([schema, &session, command, &args, &work, &refuse, &refusal, &error]() {
						if (!schema->AccessRight(*session))
							refuse(ibProtocol::ibRefusal::NoRight, ibT("no right to this schema"));
						else
							work = schema->Command(*session, command, args, refusal, error);
					}).get();
					if (work)
						done = Run(*client, [work](ibClientFrame*) { work(); }, since, result, refusal, error);
				}
			}
			else if (method == ibProtocol::ibMethod::Execute) {
				// What the application does not have is refused here, to the client: an empty frame would say
				// nothing happened.
				const ibAppMetaId metaId = params.GetValue<std::int64_t>(ibProtocol::ibExecute::Command);   // a package's passes 2^32
				std::int32_t type = ibInterfaceCommandType::ibInterfaceCommandType_Default;
				params.GetValue(ibProtocol::ibExecute::Type, type);
				const std::shared_ptr<ibSession> session = client->instance->ShareSession();
				const ibBackendCommandItem* const command = session != nullptr ? FindCommand(*session, metaId) : nullptr;
				if (session == nullptr) {
					refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
				}
				else if (command == nullptr) {
					refuse(ibProtocol::ibRefusal::NotFound, ibString::Format(ibT("no command with id %lld"), static_cast<long long>(metaId)));
				}
				else if (!refuseIfFull(&ibApplicationHost::IsMemoryLimitNear)) {
					const ibInterfaceCommandType commandType = static_cast<ibInterfaceCommandType>(type);
					done = Run(*client, [command, commandType](ibClientFrame*) { command->Execute(commandType); }, since,
						result, refusal, error);
				}
			}
			else if (method == ibProtocol::ibMethod::Event) {
				done = Run(*client, [params](ibClientFrame* frame) { DispatchEvent(frame, params); }, since, result,
					refusal, error, params);
			}
			else if (method == ibProtocol::ibMethod::Activate || method == ibProtocol::ibMethod::Close) {
				// A TAB BY ITS ID — a position shifts the moment a tab closes. One the frame never had is refused before
				// anything is done (asked on the session, where the tabs are). ⭐ ONE CLOSED SINCE IS NO REFUSAL: code closed it as
				// the person did, and the frame answered shows it gone. Refused, a person closing a form that closed itself was told
				// "no tab 3" in a box, and the window stood till it was pressed (2026-12-26).
				const std::int32_t tabId = params.GetValue<std::int32_t>(ibProtocol::ibFrame::Tab);
				const bool activate = method == ibProtocol::ibMethod::Activate;
				ibClientFrame* const frame = client->instance->GetFrame();
				std::shared_ptr<ibSession> session = client->instance->ShareSession();
				bool found = false;
				if (frame != nullptr && session != nullptr)
					session->Submit([frame, tabId, &found]() {
						found = frame->FindTab(tabId) < frame->TabCount() || frame->IsTabClosed(tabId); }).get();
				if (frame == nullptr || session == nullptr)
					refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
				else if (!found)
					refuse(ibProtocol::ibRefusal::NotFound, ibString::Format(ibT("no tab %d"), tabId));
				else {
					done = Run(*client, [tabId, activate](ibClientFrame* frame) {
						const std::size_t tab = frame->FindTab(tabId);
						if (activate)
							frame->SetActiveTab(tab);
						else
							frame->CloseTab(tab);
					}, since, result, refusal, error);
				}
			}
			else if (method == ibProtocol::ibMethod::Respond) {
				// The response goes to the waiting work on the session's worker — the work runs the session's
				// tasks while it waits — and the call then settles on that work: it goes on from where it asked.
				ibClientFrame* const frame = client->instance->GetFrame();
				std::shared_ptr<ibSession> session = client->instance->ShareSession();
				const std::string requestId = std::string(params.GetValue<ibString>(ibProtocol::ibRequest::Id).utf8_str());
				auto found = params.FindChild(ibProtocol::ibRequest::Response);
				const ibDataNode response = found ? *found : ibDataNode();
				bool responded = false;
				if (frame != nullptr && session != nullptr)
					session->Submit([frame, &requestId, &response, &responded]() { responded = frame->Respond(requestId, response); }).get();
				if (!responded)
					refuse(ibProtocol::ibRefusal::NotFound, ibT("no such request is waiting"));
				else
					done = Run(*client, nullptr, since, result, refusal, error);
			}
			else if (method == ibProtocol::ibMethod::Presentation) {
				// A VALUE AS A PERSON READS IT — formatted here, where the application is (a reference's name is
				// its), on the client's session: a value the client holds itself (a date from its calendar, a value an
				// answer carried) is shown the way the server shows any other.
				std::shared_ptr<ibSession> session = client->instance->ShareSession();
				const auto value = params.FindChild(ibProtocol::ibPresentation::Value);
				const ibString format = params.GetValue<ibString>(ibProtocol::ibPresentation::Format);
				const ibMetaData* const metaData = session != nullptr ? session->GetMetaData() : nullptr;
				if (session == nullptr)
					refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
				else if (!value)
					refuse(ibProtocol::ibRefusal::BadParameter, ibT("a presentation needs a Value"));
				else if (metaData == nullptr)
					refuse(ibProtocol::ibRefusal::Failed, ibT("the session has no application"));
				else {
					ibString text;
					session->Submit([metaData, value, &format, &text, &done, &refuse]() {
						try {
							const ibValue presented = ibDeserializeValue(*value, metaData);
							// Two statements, not `?:` — ibString and wxString convert both ways, and clang refuses to pick.
							if (format.IsEmpty())
								text = presented.GetString();
							else
								text = ibFormatString::Parse(format).Apply(presented);
							done = true;
						}
						catch (const ibCoreException& err) {
							refuse(ibProtocol::ibRefusal::BadParameter, err.GetErrorDescription());
						}
					}).get();
					if (done)
						result.SetValue(ibProtocol::ibPresentation::Text, text);
				}
			}
			else if (method == ibProtocol::ibMethod::Picture) {
				// THE PICTURES OF THOSE IDS — an answer names a picture by its id alone (ibBackendPicture::SendPicture), and a
				// client that has not got it asks for it here, several at once: a backend one by its number, an application's
				// by the guid before its version (`<guid>#<version>`), of the session's application; made on the
				// session's worker. One there is none of comes back empty — the client keeps that too, and does not ask
				// again.
				std::shared_ptr<ibSession> session = client->instance->ShareSession();
				const auto asked = params.FindField(ibProtocol::ibPicture::Pictures);
				if (session == nullptr)
					refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
				else if (!asked || asked->Kind() != ibDataKind::Array)
					refuse(ibProtocol::ibRefusal::BadParameter, ibT("pictures are asked for by a list of their ids"));
				else {
					session->Submit([&session, asked, &result]() {
						const ibMetaData* const metaData = session->GetMetaData();
						ibDataNode& pictures = result.Child(ibProtocol::ibPicture::Pictures);
						for (const ibDataValue& id : asked->AsArray()) {
							const ibString text = id.AsString();
							unsigned long long number = 0;
							const ibPictureDescription picture = text.ToULongLong(&number)
								? ibPictureDescription(static_cast<ibPictureId>(number)) : ibPictureDescription(ibGuid(text.BeforeFirst(ibT('#'))));
							ibDataNode& sent = pictures.AddChild(0, 0);
							sent.AddField(ibProtocol::ibPicture::Id, id);
							sent.SetValue(ibProtocol::ibPicture::Picture, ibBackendPicture::GetServerPicture(picture, metaData).GetData());
						}
					}).get();
					done = true;
				}
			}
			else if (method == ibProtocol::ibMethod::Upload) {
				// A FILE COMES IN PARTS, each a call of its own, and none is held whole here: the first names the file
				// and is answered with its id, the rest name the id. Into the client's own temporary storage.
				std::shared_ptr<ibSession> session = client->instance->ShareSession();
				ibTempStorage* const storage = ibApplicationInstance::GetTempStorage(m_applicationInstance);
				// A part is bytes, or none (an empty file's only part).
				const ibDataValue sent = params.GetProperty(ibProtocol::ibFile::Data);
				const bool binary = sent.Kind() == ibDataKind::Empty || sent.Kind() == ibDataKind::Binary;
				const ibMemoryBuffer data = sent.Kind() == ibDataKind::Binary ? sent.AsBinary() : ibMemoryBuffer();
				ibString id = params.GetValue<ibString>(ibProtocol::ibFile::File);
				if (session == nullptr || storage == nullptr) {
					refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
				}
				else if (!binary) {
					refuse(ibProtocol::ibRefusal::BadParameter, ibT("Data is not bytes"));
				}
				else if (data.GetDataLen() > ibTempStorage::kPartSize) {
					refuse(ibProtocol::ibRefusal::BadParameter,
						ibString::Format(ibT("a part is at most %u bytes"), static_cast<unsigned int>(ibTempStorage::kPartSize)));
				}
				else {
					const ibGuid& owner = session->Identity().m_guid;
					const ibString name = params.GetValue<ibString>(ibProtocol::ibFile::Name);
					const bool made = id.IsEmpty();
					if (made)
						id = storage->Create(owner, name);
					else if (storage->GetName(owner, id).IsEmpty())
						id.clear();
					if (id.IsEmpty() && !made)
						refuse(ibProtocol::ibRefusal::NotFound, ibT("no such file"));
					else if (id.IsEmpty() && name.IsEmpty())
						refuse(ibProtocol::ibRefusal::BadParameter, ibT("a new file needs a Name"));
					else if (id.IsEmpty())
						refuse(ibProtocol::ibRefusal::Failed, ibT("the file was not made"));
					else if (data.GetDataLen() != 0 && !storage->WritePart(owner, id, storage->PartCount(owner, id), data.GetData(), data.GetDataLen()))
						refuse(ibProtocol::ibRefusal::Failed, ibT("the part was not written"));
					else {
						result.SetValue(ibProtocol::ibFile::File, id);
						done = true;
					}
				}
			}
			else if (method == ibProtocol::ibMethod::Download) {
				std::shared_ptr<ibSession> session = client->instance->ShareSession();
				const ibTempStorage* const storage = ibApplicationInstance::GetTempStorage(m_applicationInstance);
				const ibString id = params.GetValue<ibString>(ibProtocol::ibFile::File);
				const std::int32_t part = params.GetValue<std::int32_t>(ibProtocol::ibFile::Part);
				ibMemoryBuffer data;
				if (session == nullptr || storage == nullptr) {
					refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
				}
				else {
					const ibGuid& owner = session->Identity().m_guid;
					const ibString name = storage->GetName(owner, id);
					const int parts = storage->PartCount(owner, id);
					// An empty file has no parts, and its part 0 is nothing — it is answered, empty.
					if (name.IsEmpty())
						refuse(ibProtocol::ibRefusal::NotFound, ibT("no such file"));
					else if ((part != 0 || parts != 0) && !storage->ReadPart(owner, id, part, data))
						refuse(ibProtocol::ibRefusal::NotFound, ibT("no such part"));
					else {
						result.SetValue(ibProtocol::ibFile::Name, name);
						result.SetValue(ibProtocol::ibFile::Part, part);
						result.SetValue(ibProtocol::ibFile::Parts, static_cast<std::int32_t>(parts));
						result.SetValue(ibProtocol::ibFile::Data, data);
						done = true;
					}
				}
			}
			else if (method == ibProtocol::ibMethod::Open) {
				// THE DOC MANAGER OPENS IT, as the desktop's File → Open: the template the file's name says, a document
				// of it reading the file by its id (ibDocument::DoOpenDocument). Refused before anything is done when
				// the client has no such file, or nothing its application has reads it — asked on the session, whose
				// temporary storage the file is in.
				const ibString id = params.GetValue<ibString>(ibProtocol::ibFile::File);
				ibClientFrame* const frame = client->instance->GetFrame();
				std::shared_ptr<ibSession> session = client->instance->ShareSession();
				if (frame == nullptr || session == nullptr) {
					refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
				}
				else if (refuseIfFull(&ibApplicationHost::IsMemoryLimitNear)) {
					// Said.
				}
				else if (!params.FindField(ibProtocol::ibFile::File)) {
					// No file: a NEW document, as the desktop's File → New with a template picked — the template that
					// opens the Extension.
					const ibString extension = params.GetValue<ibString>(ibProtocol::ibFile::Extension);
					ibDocTemplate* temp = nullptr;
					session->Submit([frame, &extension, &temp, &refuse]() {
						// Asked of the templates by the extension itself — FindTemplateForPath reads a path as a temporary
						// file's id.
						for (ibDocTemplate* const candidate : frame->GetDocumentManager()->GetTemplatesVector()) {
							if (!extension.IsEmpty() && candidate->IsVisible() && candidate->FileMatchesTemplate(ibT("*.") + extension)) {
								temp = candidate;
								break;
							}
						}
						if (temp == nullptr)
							refuse(ibProtocol::ibRefusal::NotFound, ibString::Format(ibT("nothing here makes '%s'"), extension));
					}).get();
					if (refusal == ibProtocol::ibRefusal::None)
						done = Run(*client, [temp](ibClientFrame*) {
							if (ibDocument* const document = temp->CreateDocument(ibEmptyString, ibDOC_NEW)) {
								document->SetDocumentName(temp->GetDocumentName());
								if (!document->OnNewDocument())
									document->DeleteAllViews();
							}
						}, since, result, refusal, error);
				}
				else {
					session->Submit([frame, &id, &refuse]() {
						const ibTempFile file(id);
						const ibDocTemplate* const temp = file.IsOpened() ? frame->GetDocumentManager()->FindTemplateForPath(id) : nullptr;
						if (!file.IsOpened())
							refuse(ibProtocol::ibRefusal::NotFound, ibT("no such file"));
						else if (temp == nullptr || !temp->IsVisible())
							refuse(ibProtocol::ibRefusal::NotFound, ibString::Format(ibT("nothing here opens '%s'"), file.GetName()));
					}).get();
					if (refusal == ibProtocol::ibRefusal::None)
						done = Run(*client, [id](ibClientFrame* frame) { frame->GetDocumentManager()->CreateDocument(id); }, since,
							result, refusal, error);
				}
			}
			else if (method == ibProtocol::ibMethod::Command) {
				// One of the commands the client's application offers, on the active tab's document — refused before
				// anything is done when it offers no such command, or the document does not take it now (asked on
				// the session, where the document is).
				const ibDocCommand command = static_cast<ibDocCommand>(params.GetValue<std::int32_t>(ibProtocol::ibFrame::Command));
				const ibString name = params.GetValue<ibString>(ibProtocol::ibFrame::Name);   // Save as's: the file's
				ibClientFrame* const frame = client->instance->GetFrame();
				std::shared_ptr<ibSession> session = client->instance->ShareSession();
				bool enabled = false;
				if (frame == nullptr || session == nullptr)
					refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
				else if (!frame->GetDocumentManager()->GetCommands().contains(command))
					refuse(ibProtocol::ibRefusal::NotFound, ibT("no such command"));
				else {
					session->Submit([frame, command, &enabled]() { enabled = frame->IsCommandEnabled(command); }).get();
					if (!enabled)
						refuse(ibProtocol::ibRefusal::NotNow, ibT("the active document does not take this command now"));
					else if (command == ibDocCommand::SaveAs && name.IsEmpty())
						refuse(ibProtocol::ibRefusal::BadParameter, ibT("Save as needs a Name"));
					else
						done = Run(*client, [command, name](ibClientFrame* frame) { frame->DoCommand(command, name); }, since, result,
							refusal, error);
				}
			}
			}
		}
	}

	// A refusal always says why — one that slipped through unnamed is the server's failure, never «nothing».
	if (!done && refusal == ibProtocol::ibRefusal::None)
		refuse(ibProtocol::ibRefusal::Failed, error.IsEmpty() ? ibString(ibT("the call was not done")) : error);
	// ⭐ A PERSON'S LOGIN HAS THREE ANSWERS — let in; the name or the password (LoginRefused), which the client asks the person
	// again; and whatever else kept them out, in words (Failed): another build, a client gone, a full server, a base that
	// let nobody in. Its reasons went out as five numbers no client told apart, and the password's was one of them
	// (2026-12-14) — so what a shared step refused with (the memory limit, the work, the token's store) leaves as Failed
	// too. A start that refused (StartRefused) has said itself. A token's login is no person's: it takes a session back,
	// and one gone is NoSession.
	const bool personLogin = method == ibProtocol::ibMethod::Connect || (method == ibProtocol::ibMethod::Login
		&& (params.Has(ibProtocol::ibLogin::User) || !params.Has(ibProtocol::ibLogin::Token)));
	if (!done && personLogin && refusal != ibProtocol::ibRefusal::LoginRefused && refusal != ibProtocol::ibRefusal::StartRefused)
		refusal = ibProtocol::ibRefusal::Failed;
	return done;
}

bool ibClientHost::Debug(Client& client, const ibDataNode& params, ibDataNode& result, ibProtocol::ibRefusal& refusal,
	ibString& error, const void* connection)
{
	const auto refuse = [&refusal, &error](ibProtocol::ibRefusal why, const ibString& text) { refusal = why; error = text; };
	const ibProtocol::ibDebug::ibCommand command = static_cast<ibProtocol::ibDebug::ibCommand>(params.GetValue<std::int32_t>(ibProtocol::ibDebug::Command));

	// The frame's debugger, the studio's — a client of another mode has none, and nothing of this is its.
	ibClientFrame* const frame = client.instance->GetFrame();
	ibClientDebugger* const debugger = frame != nullptr ? frame->GetDebugger() : nullptr;
	if (debugger == nullptr) {
		refuse(ibProtocol::ibRefusal::NotFound, ibT("the client has no debugger"));
		return false;
	}

	// Who holds the client — its login connection, as every call of it is let in (MayCall).
	const bool holder = MayCall(client.connectionless, client.connection.load(std::memory_order_acquire),
		client.resumeDeadlineMs.load(std::memory_order_acquire), connection);

	if (command == ibProtocol::ibDebug::ibCommand::Channel) {
		// THE KEY, drawn for the one who holds the client — what binds a connection to it is never given to whoever names it.
		// Its SHA-256 is kept until Listen takes it; the key itself goes on this answer, once.
		if (!holder) {
			refuse(ibProtocol::ibRefusal::NoSession, ibT("the client is not connected"));
			return false;
		}
		return DrawChannelKey(client.debugChannel, result, refusal, error);
	}

	if (command == ibProtocol::ibDebug::ibCommand::Listen)
		return BindChannel(client.debugChannel, params.GetValue<ibString>(ibProtocol::ibDebug::Channel), connection, refusal, error);

	// …the rest by the connection the debugger listens on, or by the client's own.
	if (!holder && (connection == nullptr || client.debugChannel.connection.load(std::memory_order_acquire) != connection)) {
		refuse(ibProtocol::ibRefusal::NoSession, ibT("the client is not connected"));
		return false;
	}
	client.instance->Touch();
	return debugger->Command(command, params, result, refusal, error);
}

bool ibClientHost::Mcp(Client& client, const ibDataNode& params, ibDataNode& result, ibProtocol::ibRefusal& refusal,
	ibString& error, const void* connection)
{
	const auto refuse = [&refusal, &error](ibProtocol::ibRefusal why, const ibString& text) { refusal = why; error = text; };
	const ibProtocol::ibMcp::ibCommand command = static_cast<ibProtocol::ibMcp::ibCommand>(params.GetValue<std::int32_t>(ibProtocol::ibMcp::Command));

	// ⭐ IN THE CLIENT'S SESSION — held for the call, and bound: metadata, rights and the application answer as for the
	// person, whose connection this is. Held: a client going mid-call does not take the session from under a tool.
	const std::shared_ptr<ibSession> session = client.instance->ShareSession();
	ibClientFrame* const frame = client.instance->GetFrame();
	if (session == nullptr || frame == nullptr) {
		refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
		return false;
	}
	const ibSessionScope inThisSession(session.get());

	// The one question a menu item asks too (ibSchemaMcpServer::AccessRight): a person whose roles do not give the assistant
	// has no channel to it either.
	if (!frame->IsSchemaAllowed(ibProtocol::ibSchema::ibKind::McpServer)) {
		refuse(ibProtocol::ibRefusal::NoRight, ibT("the person's roles do not give the assistant"));
		return false;
	}

	if (command == ibProtocol::ibMcp::ibCommand::Channel) {
		if (!MayCall(client.connectionless, client.connection.load(std::memory_order_acquire),
			client.resumeDeadlineMs.load(std::memory_order_acquire), connection)) {
			refuse(ibProtocol::ibRefusal::NoSession, ibT("the client is not connected"));
			return false;
		}
		return DrawChannelKey(client.mcpChannel, result, refusal, error);
	}

	// ⭐ A WEB ADDRESS OF ITS OWN — the session's entry in the base's list, through the registry's one door: the one it had
	// taken off first, so a second replaces it. The token's digest is kept here, the entry there. And THE SERVER RAISED
	// with it, as the client's own transport raises it (Listen): it runs — the assistant window stands on that, the
	// metadata is watched; what it says unasked has no stream to go by, a request is answered and nothing listens
	// between them. Taken off, or refused, the server goes down with the address.
	if (command == ibProtocol::ibMcp::ibCommand::Register || command == ibProtocol::ibMcp::ibCommand::Unregister) {
		// Asked on the client's own connection, as Channel is: the Client id is no bearer.
		if (!MayCall(client.connectionless, client.connection.load(std::memory_order_acquire),
			client.resumeDeadlineMs.load(std::memory_order_acquire), connection)) {
			refuse(ibProtocol::ibRefusal::NoSession, ibT("the client is not connected"));
			return false;
		}
		ibServedAddressRegistry* const registry = ibApplicationInstance::GetServedAddressRegistry(m_applicationInstance);
		if (registry == nullptr) {
			refuse(ibProtocol::ibRefusal::NotNow, ibT("the base is not open"));
			return false;
		}
		ibMcpServer* const server = GetMcpServer(client);
		if (server == nullptr) {
			refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
			return false;
		}
		// Running or not: the assistant window's menu item stands on it (ibSchemaAssistant::AccessRight).
		const auto raise = [this, &client, server](bool up) {
			if (up)
				server->Listen([](const ibString&) {});
			else
				server->Listen(nullptr);
			NotifyChanged(client.instance.get());
		};
		// The token read, or drawn, before anything is taken off: a wrong one changes nothing.
		ibString token = params.GetValue<ibString>(ibProtocol::ibMcp::Token);
		unsigned char digest[ibSessionToken::kDigest] = {};
		if (command == ibProtocol::ibMcp::ibCommand::Register) {
			unsigned char raw[ibSessionToken::kBytes];
			if (token.IsEmpty()) {
				const std::vector<unsigned char> drawn = ibSessionToken::Generate();
				if (drawn.size() != ibSessionToken::kBytes) {
					refuse(ibProtocol::ibRefusal::Failed, ibT("the token could not be drawn"));
					return false;
				}
				std::memcpy(raw, drawn.data(), ibSessionToken::kBytes);
				token = ibSessionToken::Hex(raw, ibSessionToken::kBytes);
			}
			else if (!ibSessionToken::ParseHex(token, raw)) {
				refuse(ibProtocol::ibRefusal::BadParameter, ibT("a token is 64 hex characters"));
				return false;
			}
			if (!ibSessionToken::Hash(raw, ibSessionToken::kBytes, digest)) {
				refuse(ibProtocol::ibRefusal::Failed, ibT("the token could not be hashed"));
				return false;
			}
		}

		const ibGuid owner = session->Identity().m_guid;
		try {
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				client.hasMcpToken = false;
			}
			for (const ibServedAddress& entry : registry->GetServedAddressArray()) {
				if (entry.m_owner == owner && entry.m_kind == kMcpKind)
					registry->Unregister(entry.m_id);
			}
			if (command == ibProtocol::ibMcp::ibCommand::Unregister) {
				raise(false);
				return true;
			}

			ibServedAddress address;
			address.m_kind = kMcpKind;
			address.m_path = params.GetValue<ibString>(ibProtocol::ibMcp::Path);
			if (address.m_path.IsEmpty())
				address.m_path = ibT("mcp/") + ibGuid(ibGuid::newGuid()).str();
			address.m_owner = owner;
			registry->Register(address);
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				std::memcpy(client.mcpTokenDigest, digest, ibSessionToken::kDigest);
				client.hasMcpToken = true;
			}
			raise(true);
			result.SetValue(ibProtocol::ibMcp::Path, address.m_path);
			result.SetValue(ibProtocol::ibMcp::Token, token);
			return true;
		}
		catch (const ibCoreException& err) {
			raise(false);
			refuse(ibProtocol::ibRefusal::Failed, err.GetErrorDescription());
			return false;
		}
	}

	ibMcpServer* const server = GetMcpServer(client);
	if (server == nullptr) {
		refuse(ibProtocol::ibRefusal::NoSession, ibT("the client has no session"));
		return false;
	}

	if (command == ibProtocol::ibMcp::ibCommand::Listen) {
		if (!BindChannel(client.mcpChannel, params.GetValue<ibString>(ibProtocol::ibMcp::Channel), connection, refusal, error))
			return false;
		const ibClientInstance* const instance = client.instance.get();
		server->Listen([this, instance](const ibString& message) { NotifyMcp(instance, message); });
		// The assistant window's menu item stands on it (ibSchemaAssistant::AccessRight), and the login drew the menu before
		// any transport came.
		NotifyChanged(instance);
		return true;
	}

	if (command != ibProtocol::ibMcp::ibCommand::Message) {
		refuse(ibProtocol::ibRefusal::NotFound, ibT("the assistant has no such command"));
		return false;
	}
	if (connection == nullptr || client.mcpChannel.connection.load(std::memory_order_acquire) != connection) {
		refuse(ibProtocol::ibRefusal::NoSession, ibT("the client is not connected"));
		return false;
	}
	client.instance->Touch();

	std::int32_t status = 0;
	const ibString answer = server->Call(params.GetValue<ibString>(ibProtocol::ibMcp::Message),
		params.GetValue<ibString>(ibProtocol::ibMcp::ProtocolVersion), params.GetValue<ibString>(ibProtocol::ibMcp::Method),
		params.GetValue<ibString>(ibProtocol::ibMcp::Name), ibEmptyString, status);
	result.SetValue(ibProtocol::ibMcp::Message, answer);
	result.SetValue(ibProtocol::ibMcp::Status, status);
	return true;
}

bool ibClientHost::Fetch(Client& client, const ibDataNode& params, ibDataNode& result, ibProtocol::ibRefusal& refusal,
	ibString& error, const void* connection)
{
	bool done = false;
	const auto refuse = [&refusal, &error](ibProtocol::ibRefusal why, const ibString& text) { refusal = why; error = text; };
	const ibProtocol::ibFetch::ibCommand command = static_cast<ibProtocol::ibFetch::ibCommand>(params.GetValue<std::int32_t>(ibProtocol::ibFetch::Command));

	// Who holds the client — its login connection, as every call of it is let in (MayCall).
	const bool holder = MayCall(client.connectionless, client.connection.load(std::memory_order_acquire),
		client.resumeDeadlineMs.load(std::memory_order_acquire), connection);

	if (command == ibProtocol::ibFetch::ibCommand::Channel) {
		// THE KEY, drawn for the one who holds the client — what binds a connection to it is never given to whoever names it.
		// What its call carried is done first, as any call of the holder's.
		if (!holder) {
			refuse(ibProtocol::ibRefusal::NoSession, ibT("the client is not connected"));
			return false;
		}
		DispatchPending(*client.instance, params);
		return DrawChannelKey(client.fetchChannel, result, refusal, error);
	}

	if (command == ibProtocol::ibFetch::ibCommand::Listen)
		return BindChannel(client.fetchChannel, params.GetValue<ibString>(ibProtocol::ibFetch::Channel), connection, refusal, error);

	// …a read by the connection the reads come on, or by the client's own.
	if (!holder && (connection == nullptr || client.fetchChannel.connection.load(std::memory_order_acquire) != connection)) {
		refuse(ibProtocol::ibRefusal::NoSession, ibT("the client is not connected"));
		return false;
	}
	client.instance->Touch();
	DispatchPending(*client.instance, params);

	ibClientFrame* const frame = client.instance->GetFrame();
	const std::shared_ptr<ibSession> session = client.instance->ShareSession();
	const ibFormId controlId = params.GetValue<ibFormId>(ibProtocol::ibFetch::Control);
	const auto found = params.FindChild(ibProtocol::ibFetch::Request);
	const ibDataNode fetchRequest = found ? *found : ibDataNode();
	const ibString formKey = params.GetValue<ibString>(ibProtocol::ibFetch::Form);
	// A TAB'S OWN VIEW, named by the tab — a spreadsheet document's cells, not a control's of a form.
	const std::int32_t tabId = params.GetValue<std::int32_t>(ibProtocol::ibFetch::Tab);
	if (frame != nullptr && session != nullptr) {
		// A READ THAT FAILS IS REFUSED IN THE ENGINE'S WORDS — Fetch throws and leaves it to its caller, and this one let it
		// out of the call: the client was answered a bare 500 (a list whose query could not be read, 2026-10-28). The
		// person was told by the frame that read the list first (tableBox OnUpdate); a read after it is refused as the
		// engine's exception (Exception), which the client raises as its own.
		session->Submit([frame, controlId, &fetchRequest, &formKey, tabId, &result, &done, &refuse]() {
			try {
				if (tabId != 0) {
					ibClientChildFrame* const tab = frame->Tab(frame->FindTab(tabId));
					ibView* const view = tab != nullptr ? tab->GetView() : nullptr;
					done = view != nullptr && view->Fetch(fetchRequest, result);
				}
				else {
					ibValueForm* const form = FormOfCall(frame, formKey);
					ibValueFrame* const control = form != nullptr ? form->FindControlById(controlId) : nullptr;
					done = control != nullptr && control->Fetch(fetchRequest, result);
				}
			}
			catch (const ibCoreException& err) {
				refuse(ibProtocol::ibRefusal::Exception, err.GetErrorDescription());
			}
		}).get();
	}
	if (!done && refusal == ibProtocol::ibRefusal::None)
		refuse(ibProtocol::ibRefusal::NotFound, ibT("nothing to fetch there"));
	return done;
}

ibHttpResponse ibClientHost::AnswerMcp(const ibServedAddress& address, const ibHttpRequest& request, const ibString& prefix)
{
	ibHttpResponse response;
	const auto refuse = [&response](int status, const char* text) {
		response.m_status = status;
		response.SetContent(std::string("{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32000,\"message\":\"")
			+ text + "\"}}", "application/json");
		return response;
	};

	ibApplicationInstance* const applicationInstance = ibApplicationInstance::Get(false);
	ibClientHost* const host = Find(applicationInstance);

	// ⭐ A FILE AN ASSISTANT HANDED THE PERSON — <address>/files/<id>, taken by the browser its link is opened in (compose_run's
	// `file`, ibMcpServer). No bearer: a browser has none, and the id is the pass — sixteen random bytes, given only to an
	// assistant that was let in, good for a day (backend/settings/settingsDownload.h).
	const ibString filesPrefix = prefix + ibT("/files/");
	const ibString path = ibString::FromUTF8(request.m_path);
	if (path.StartsWith(filesPrefix)) {
		if (request.m_method != ibHttp::Get) {
			response.m_headers.emplace_back("Allow", ibHttp::Get);
			return refuse(405, "Only GET: a file here is taken, not given.");
		}
		ibString fileName;
		ibMemoryBuffer data;
		if (applicationInstance == nullptr || !ibRestoreDownload(ibGuid(path.Mid(filesPrefix.length())), fileName, data))
			return refuse(404, "No such file: its link was never given, or its day is over.");
		response.SetContent(std::string(static_cast<const char*>(data.GetData()), data.GetDataLen()), ibContentTypeOf(fileName));
		response.SetAttachment(fileName);
		return response;
	}

	// ⭐ THE BASE'S OWN ADDRESS — the administrator's, kept: an assistant from outside signs in at it (OAuth), and what
	// lies under it is the authorization server's, its documents and its doors.
	ibOAuthServer* const oauth = address.IsKept() ? ibApplicationInstance::GetOAuthServer(applicationInstance) : nullptr;
	if (address.IsKept() && (host == nullptr || oauth == nullptr))
		return refuse(503, "The base is not served here.");
	if (oauth != nullptr && ibString::FromUTF8(request.m_path).length() > prefix.length())
		return oauth->Answer(request, prefix);

	// ⭐ WHO IS ASKING — at the base's address, the grant its bearer was issued under and the assistant working through
	// it; at a person's, the client whose session owns the entry, and the token compared as its digest, in constant time.
	std::shared_ptr<Client> client;
	std::shared_ptr<Assistant> assistant;
	if (oauth != nullptr) {
		ibGuid grant, user;
		if (!oauth->Admit(request, grant, user))
			return ibOAuthServer::Unauthorized(request, prefix);
		try {
			assistant = host->GetAssistant(grant, user, request.m_address);
		}
		catch (const ibCoreException& err) {
			ibJournalError(ibT("mcp"), ibT("an assistant's session was not made: %s"), err.GetErrorDescription());
		}
		// …none: its account taken off since, the grant went with it — signed in again; else the base could not make it.
		if (assistant == nullptr)
			return oauth->Admit(request, grant, user) ? refuse(503, "The assistant's session could not be made.")
				: ibOAuthServer::Unauthorized(request, prefix);
		// …told to go (an administrator's kick): its grant goes with it, and it signs in again.
		if (assistant->session->IsForceExit()) {
			host->RemoveAssistant(grant.str(), true);
			return ibOAuthServer::Unauthorized(request, prefix);
		}
	}
	else {
		unsigned char raw[ibSessionToken::kBytes];
		unsigned char digest[ibSessionToken::kDigest];
		const ibString given = ibString::FromUTF8(request.GetHeader("authorization"));
		const bool read = given.StartsWith(ibT("Bearer "))
			&& ibSessionToken::ParseHex(given.Mid(7).Trim(true).Trim(false), raw)
			&& ibSessionToken::Hash(raw, ibSessionToken::kBytes, digest);
		bool authorised = false;
		if (host != nullptr) {
			std::lock_guard<std::mutex> lock(host->m_mutex);
			for (const auto& entry : host->m_clients) {
				const std::shared_ptr<ibSession> session = entry.second->instance->ShareSession();
				if (session != nullptr && session->Identity().m_guid == address.m_owner) {
					client = entry.second;
					authorised = read && client->hasMcpToken && ibSessionToken::DigestEqual(client->mcpTokenDigest, digest);
					break;
				}
			}
		}
		if (client == nullptr)
			return refuse(404, "The assistant's session is gone.");
		if (!authorised) {
			response.m_headers.emplace_back("WWW-Authenticate", "Bearer realm=\"OES\"");
			return refuse(401, "Unauthorized: this address requires an Authorization: Bearer <token> header - the token "
				"the person's assistant access shows beside the address.");
		}
	}

	// WHERE FROM — a page's request carries its Origin, a tool's none (frmclient/backend/mcp/mcpServer.cpp says why MCP
	// asks it): a page is answered only on the site it came from.
	// A host is ASCII on the wire (RFC 6454 § 6.1), and compared as the web server compares it, case aside.
	const std::string origin = request.GetHeader("origin");
	if (!origin.empty()) {
		const std::string::size_type scheme = origin.find("://");
		const std::string site = request.GetHeader("host");
		const auto same = [](char a, char b) {
			return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
		};
		if (scheme == std::string::npos || site.empty()
			|| !std::equal(origin.begin() + scheme + 3, origin.end(), site.begin(), site.end(), same))
			return refuse(403, "Origin not allowed");
	}

	// A POST IS A QUESTION; nothing listens here — what the server says unasked has no stream to go by (MCP: 405).
	if (request.m_method != ibHttp::Post) {
		response.m_headers.emplace_back("Allow", ibHttp::Post);
		return refuse(405, "Only POST: this address has no event stream.");
	}
	// The bytes are UTF-8, or the call is refused — the client's own transport says why.
	if (!ibIsUtf8(request.m_body))
		return refuse(400, "The request is not UTF-8.");

	// ⭐ IN THE SESSION IT WORKS IN — the grant's, or the client's as Mcp asks it — and its rights asked again: roles
	// change while a session lives. An assistant's from outside are External connection and Assistant; a person's, the
	// menu item's own question.
	const std::shared_ptr<ibSession> shared = client != nullptr ? client->instance->ShareSession() : nullptr;
	ibSession* const session = assistant != nullptr ? assistant->session.Get() : shared.get();
	ibClientFrame* const frame = client != nullptr ? client->instance->GetFrame() : nullptr;
	if (session == nullptr || (client != nullptr && frame == nullptr))
		return refuse(404, "The assistant's session is gone.");
	const ibSessionScope inThisSession(session);
	ibMcpServer* server = nullptr;
	if (assistant != nullptr) {
		const ibMetaDataApplicationBase* const metaData = session->GetMetaData();
		if (metaData == nullptr || !metaData->AccessRight_ExternalConnection() || !metaData->AccessRight_Assistant())
			return refuse(403, "The account's roles do not give External connection and Assistant.");
		server = assistant->server.get();
		assistant->usedMs.store(NowMs());
	}
	else {
		if (!frame->IsSchemaAllowed(ibProtocol::ibSchema::ibKind::McpServer))
			return refuse(403, "The person's roles do not give the assistant.");
		server = host->GetMcpServer(*client);
		if (server == nullptr)
			return refuse(404, "The assistant's session is gone.");
		client->instance->Touch();
	}

	std::int32_t status = 0;
	// …and where a file it hands the person is taken from: this address, as the caller reached it.
	const ibString answer = server->Call(request.GetText(), ibString::FromUTF8(request.GetHeader("mcp-protocol-version")),
		ibString::FromUTF8(request.GetHeader("mcp-method")), ibString::FromUTF8(request.GetHeader("mcp-name")),
		ibOAuthServer::AddressOf(request, prefix) + ibT("/files/"), status);
	response.m_status = status;
	if (!answer.IsEmpty())
		response.SetText(answer, "application/json");
	return response;
}

namespace {

// THE ASSISTANT'S WEB ADDRESS — a client's session's entry (mcp {Command: Register}), answered by that person's MCP
// server; or the base's own, the administrator's, kept, where an assistant from outside signs in as one of its users.
class ibServedMcp : public ibServedKind {
public:

	virtual ibHttpResponse Answer(const ibServedAddress& address, const ibHttpRequest& request, const ibString& prefix) const override
	{
		return ibClientHost::AnswerMcp(address, request, prefix);
	}

	// A session's lies under mcp/ — a session does not take a path another kind is offered (an HTTP service's es/…) — and
	// its token is the person's; the base's own lies where the administrator puts it.
	virtual void Check(const ibServedAddress& address) const override
	{
		if (!address.IsKept() && !address.m_path.StartsWith(ibT("mcp/")))
			ibFrmServerException::Error(_("The web address %s '%s' is not registered: a person's assistant address lies "
				"under mcp/, registered from their client's assistant access."), address.m_kind, address.m_path);
	}

	// The base's own, at mcp — what the administration's form offers.
	virtual std::vector<ibServedAddress> Offer() const override
	{
		ibServedAddress offer;
		offer.m_kind = kMcpKind;
		offer.m_path = ibT("mcp");
		return { offer };
	}
};

} // namespace

SERVED_KIND_REGISTER(ibServedMcp, "MCP");

//*******************************************************************************************
//*                                   The web addresses                                     *
//*******************************************************************************************

namespace {

// The list as the protocol writes it — each {Id, Path}.
ibDataValue AddressList(const std::vector<ibServedAddress>& addresses)
{
	std::vector<ibDataValue> items;
	for (const ibServedAddress& address : addresses) {
		auto item = std::make_shared<ibDataNode>();
		item->SetValue(ibProtocol::ibServed::Id, address.m_id.str());
		item->SetValue(ibProtocol::ibServed::Path, address.m_path);
		items.push_back(ibDataValue::Child(item));
	}
	return ibDataValue::Array(std::move(items));
}

// A request's words and an answer's go as the bytes they are written in (`serve`) — never read as text on the way.
std::string ReadBytes(const ibDataNode& node, const char* name)
{
	const ibMemoryBuffer bytes = node.GetValue<ibMemoryBuffer>(name);
	return std::string(static_cast<const char*>(bytes.GetData()), bytes.GetDataLen());
}

// A list of headers as the protocol writes it — a child each, Name and Value.
ibDataValue HeaderList(const std::vector<std::pair<std::string, std::string>>& headers)
{
	std::vector<ibDataValue> items;
	for (const auto& header : headers) {
		auto item = std::make_shared<ibDataNode>();
		item->SetValue(ibProtocol::ibServed::Name, ibMemoryBuffer(header.first.data(), header.first.size()));
		item->SetValue(ibProtocol::ibServed::Value, ibMemoryBuffer(header.second.data(), header.second.size()));
		items.push_back(ibDataValue::Child(item));
	}
	return ibDataValue::Array(std::move(items));
}

std::vector<std::pair<std::string, std::string>> ReadHeaders(const ibDataNode& node)
{
	std::vector<std::pair<std::string, std::string>> headers;
	if (const auto list = node.FindField(ibProtocol::ibServed::Headers)) {
		for (const ibDataValue& item : list->AsArray()) {
			if (const std::optional<ibDataNode> header = item.AsChild())
				headers.emplace_back(ReadBytes(*header, ibProtocol::ibServed::Name), ReadBytes(*header, ibProtocol::ibServed::Value));
		}
	}
	return headers;
}

} // namespace

bool ibClientHost::Addresses(const void* connection, ibDataNode& result, ibProtocol::ibRefusal& refusal, ibString& error)
{
	ibServedAddressRegistry* const registry = ibApplicationInstance::GetServedAddressRegistry(m_applicationInstance);
	if (registry == nullptr) {
		refusal = ibProtocol::ibRefusal::NotNow;
		error = ibT("the base is not open");
		return false;
	}
	// ⭐ THE CALL SUBSCRIBES — a connection that keeps itself open is told every change from now on; the registry is
	// listened to once, from the first such connection.
	if (connection != nullptr) {
		bool listen = false;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_notifiers.contains(connection))
				m_addressConnections.insert(connection);
			listen = m_addressListening == 0;
			if (listen)
				m_addressListening = ~std::uint64_t(0);   // claimed: a second call here does not listen twice
		}
		if (listen) {
			const std::uint64_t listening = registry->Listen([this](const std::vector<ibServedAddress>& addresses) {
				NotifyAddresses(addresses);
			});
			std::lock_guard<std::mutex> lock(m_mutex);
			m_addressListening = listening;
		}
	}
	result.AddField(ibProtocol::ibServed::Addresses, AddressList(registry->GetServedAddressArray()));
	return true;
}

void ibClientHost::NotifyAddresses(const std::vector<ibServedAddress>& addresses)
{
	std::vector<std::function<void(const ibMemoryBuffer& packet)>> notifiers;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const void* connection : m_addressConnections) {
			const auto found = m_notifiers.find(connection);
			if (found != m_notifiers.end())
				notifiers.push_back(found->second);
		}
	}
	if (notifiers.empty())
		return;
	// The envelope as Notification writes one, without a Client: the list is no client's.
	ibDataNode note;
	note.SetValue(ibProtocol::ibRpc::Method, ibString(ibProtocol::ibRpc::Addresses));
	note.Child(ibProtocol::ibRpc::Params).AddField(ibProtocol::ibServed::Addresses, AddressList(addresses));
	ibMemoryBuffer packet;
	ibBinaryProvider().Write(note, packet);
	for (const auto& notify : notifiers)
		notify(packet);
}

bool ibClientHost::Serve(const ibDataNode& params, const ibString& address, ibDataNode& result,
	ibProtocol::ibRefusal& refusal, ibString& error)
{
	ibServedAddressRegistry* const registry = ibApplicationInstance::GetServedAddressRegistry(m_applicationInstance);
	if (registry == nullptr) {
		refusal = ibProtocol::ibRefusal::NotNow;
		error = ibT("the base is not open");
		return false;
	}
	const ibString id = params.GetValue<ibString>(ibProtocol::ibServed::Address);
	const ibGuid entry(id);
	if (!entry.isValid()) {
		refusal = ibProtocol::ibRefusal::BadParameter;
		error = ibString::Format(ibT("'%s' is not an entry's id"), id);
		return false;
	}

	ibHttpRequest request;
	request.m_method = ReadBytes(params, ibProtocol::ibServed::Method);
	request.m_path = ReadBytes(params, ibProtocol::ibServed::Path);
	request.m_query = ReadBytes(params, ibProtocol::ibServed::Query);
	request.m_headers = ReadHeaders(params);
	request.m_body = ReadBytes(params, ibProtocol::ibServed::Body);
	request.m_secure = params.GetValue<bool>(ibProtocol::ibServed::Secure);
	request.m_address = address;

	// ⭐ ON THIS THREAD, WORKING FOR THE BASE — the kind makes what it needs of it (a session of its own for an HTTP
	// service's request); the thread is the transport's, as Users' is.
	ibHttpResponse response;
	{
		const ibApplicationInstanceScope working(m_applicationInstance);
		response = registry->Serve(entry, request, params.GetValue<ibString>(ibProtocol::ibServed::Prefix));
	}
	result.SetValue(ibProtocol::ibServed::Status, static_cast<std::int32_t>(response.m_status));
	result.AddField(ibProtocol::ibServed::Headers, HeaderList(response.m_headers));
	ibMemoryBuffer body;
	body.AppendData(response.m_body.data(), response.m_body.size());
	result.SetValue(ibProtocol::ibServed::Body, body);
	return true;
}

bool ibClientHost::DrawChannelKey(Channel& channel, ibDataNode& result, ibProtocol::ibRefusal& refusal, ibString& error)
{
	const std::vector<unsigned char> raw = ibSessionToken::Generate();
	unsigned char digest[ibSessionToken::kDigest];
	if (raw.size() != ibSessionToken::kBytes || !ibSessionToken::Hash(raw.data(), raw.size(), digest)) {
		refusal = ibProtocol::ibRefusal::Failed;
		error = ibT("the key could not be drawn");
		return false;
	}
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		std::memcpy(channel.digest, digest, ibSessionToken::kDigest);
		channel.hasKey = true;
	}
	// …ending in this server's route, as the token does: the second connection is carried to the same server.
	result.SetValue(ibProtocol::ibDebug::Channel,
		ibSessionToken::WithRoute(ibSessionToken::Hex(raw.data(), raw.size()), m_route));
	return true;
}

bool ibClientHost::BindChannel(Channel& channel, const ibString& given, const void* connection,
	ibProtocol::ibRefusal& refusal, ibString& error)
{
	// THE KEY PRESENTED, on the connection it binds — compared as its digest, in constant time, and taken: a key binds
	// once. A connection without a notifier is bound all the same, and is told nothing.
	unsigned char raw[ibSessionToken::kBytes];
	unsigned char digest[ibSessionToken::kDigest];
	ibString key;
	unsigned route = 0;
	ibSessionToken::SplitRoute(given, key, route);
	const bool read = connection != nullptr
		&& ibSessionToken::ParseHex(key, raw)
		&& ibSessionToken::Hash(raw, ibSessionToken::kBytes, digest);
	bool bound = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (read && channel.hasKey && ibSessionToken::DigestEqual(channel.digest, digest)) {
			channel.hasKey = false;
			channel.connection.store(connection, std::memory_order_release);
			bound = true;
		}
	}
	if (!bound) {
		refusal = ibProtocol::ibRefusal::NoSession;
		error = ibT("the channel was refused");
	}
	return bound;
}

//*******************************************************************************************
//*                                Running the client's work                                *
//*******************************************************************************************

bool ibClientHost::Run(Client& client, std::function<void(ibClientFrame*)> work, std::int32_t since, ibDataNode& result,
	ibProtocol::ibRefusal& refusal, ibString& error, const ibDataNode& call)
{
	std::shared_ptr<ibSession> session = client.instance->ShareSession();
	if (session == nullptr) {
		refusal = ibProtocol::ibRefusal::NoSession;
		error = ibT("the client has no session");
		return false;
	}

	// THE CALL'S PARTS, timed — the work (the script, the handlers), the frame drawn, the patch taken: where a slow call
	// spends its time, said beside the call's own line (a debug build's journal).
	const std::int64_t began = NowMs();
	client.answering.store(true, std::memory_order_release);

	if (work) {
		// ⭐ WHILE THE PERSON IS ASKED SOMETHING, a call still runs — inside the work that waits, which runs this
		// session's tasks: the desktop's modal loop, which runs the events of the windows over it (a choice form a
		// window opened). Which windows the person can reach while a window waits is the client's to say: its modal.
		// The call settles on its own work; the frame it is answered with is drawn on the same worker, behind the work
		// that asked.
		ibClientInstance* const instance = client.instance.get();
		client.unsettled = session->Submit([instance, work]() { work(instance->GetFrame()); }).share();
	}
	try {
		Settle(client);
	}
	catch (const std::exception& err) {
		client.answering.store(false, std::memory_order_release);
		refusal = ibProtocol::ibRefusal::Failed;
		error = ibString::FromUTF8(err.what());
		return false;
	}
	catch (...) {
		client.answering.store(false, std::memory_order_release);
		refusal = ibProtocol::ibRefusal::Failed;
		error = ibT("the client's work ended with an exception");
		return false;
	}
	const std::int64_t settled = NowMs();

	// ⭐ THE LOGIN OR THE START REFUSED IN THE WORK, after a question it asked (a failed compile's error window,
	// BeforeStart's own): the frame went, and the session with it. Nothing to draw — drawn on the session's worker, the
	// drawing met a session already gone, and the person read "the frame could not be drawn", then "the client has no
	// session" (2026-11-13). Answered as the server's Exit, an empty frame that says the client goes: it goes quietly,
	// the person has seen what there was to see. (Not StartRefused: on any call but the login it reads as NoRight, the
	// same code.) The login's own call reads the refusal from the login (ibMethod::Login).
	if (client.instance->GetFrame() == nullptr) {
		client.answering.store(false, std::memory_order_release);
		result.SetValue(ibProtocol::ibFrame::Exit, true);
		result.SetValue(ibProtocol::ibFrame::Frame, ++client.frame);
		return true;
	}

	// The frame drawn on the worker — inside the waiting work when it waits for a response (it runs the session's
	// tasks), after it otherwise; the tabs that closed go first — a choice form closed while its window waits among them.
	ibClientInstance* const instance = client.instance.get();
	ibDataNode drawn, events;
	bool drew = false;
	try {
		session->Submit([&client, instance, &drawn, &events, &drew]() {
			client.answering.store(false, std::memory_order_release);
			ibClientFrame* const frame = instance->GetFrame();
			if (frame == nullptr)
				return;
			client.changed.store(false, std::memory_order_release);   // what changed so far is in this frame
			frame->DrainPendingCloses();
			DrawFrame(frame, drawn, events);
			drew = true;
		}).get();
	}
	catch (...) {
		client.answering.store(false, std::memory_order_release);
		refusal = ibProtocol::ibRefusal::Failed;
		error = ibT("the frame could not be drawn");
		return false;
	}
	if (!drew)
		return true;
	const std::int64_t framed = NowMs();

	// ⭐ THE ANSWER IS NUMBERED, and a client that names the frame it holds (Since — the last number it was given)
	// is answered with the patch from it to this one; any other gets the frame whole. The events go beside either:
	// they are not state, and a message said twice is two messages, never «unchanged».
	//
	// ⭐ (protocol 2) A TAB'S VIEW IS PATCHED FROM ITS OWN — from the view the client was last sent for the tab active
	// now, not from the last frame's, which showed another tab when the client switched: back on a tab it is sent what
	// changed there, not the whole form again (8 KB → 153 B, 2026-10-06). A tab the client was never sent the view of
	// is patched from the last frame's, as in 1 — forms are alike, and the difference of two is a part of either
	// (25 KB for a list, not its 47). The frame the patch is taken from is the last one sent with that view in its
	// place; the client puts its own copy in place the same way.
	const std::int32_t active = drawn.GetValue<std::int32_t>(ibProtocol::ibFrame::ActiveTab);
	ibDataNode base;
	const bool fromLast = since != 0 && since == client.frame;
	if (fromLast) {
		base = client.GetLastFrame(active);
		// …and a field's text the call committed, where the server shows another (KeepCommitted).
		KeepCommitted(base, drawn, call);
	}
	ibDataNode patch;
	const bool patched = fromLast && ibClientFramePatch(base, drawn, patch);
	ibJournalInfo(ibT("client"), ibT("  work %lld ms, frame drawn %lld ms, %s %lld ms"), settled - began, framed - settled,
		patched ? ibT("patched") : ibT("sent whole"), NowMs() - framed);
	if (patched) {
		result.SetValue(ibProtocol::ibLogin::Since, since);
		result.Child(ibProtocol::ibFrame::Patch) = patch;
	}
	else {
		for (const auto& field : drawn.Fields())
			result.AddField(field.first, field.second);
	}
	for (const auto& field : events.Fields())
		result.AddField(field.first, field.second);
	result.SetValue(ibProtocol::ibFrame::Frame, ++client.frame);

	// …and the views kept as the client keeps them: this tab's is the one just sent; a frame sent whole begins the
	// store again; a tab gone takes its view with it. Each in bytes of its own: a part of the frame would keep all of it.
	ibDataNode sent, view;
	std::set<std::int32_t> open{ active };
	for (const auto& field : drawn.Fields())
		(field.first == ibProtocol::ibFrame::View ? view : sent).AddField(field.first, field.second);
	if (const auto tabs = drawn.FindChild(ibProtocol::ibFrame::Tabs))
		for (const ibDataNode& tab : tabs->Children())
			open.insert(static_cast<std::int32_t>(tab.GetMetaId()));

	std::lock_guard<std::mutex> lock(m_mutex);   // CaptureFrame reads them
	if (!patched || client.protocol < 2)
		client.views.clear();
	client.sent = sent;
	client.views[active] = view;
	std::erase_if(client.views, [&open](const auto& kept) { return !open.contains(kept.first); });
	return true;
}

void ibClientHost::Settle(Client& client)
{
	if (!client.unsettled.valid())
		return;
	for (;;) {
		if (client.unsettled.wait_for(std::chrono::milliseconds(20)) == std::future_status::ready) {
			const std::shared_future<void> work = client.unsettled;
			client.unsettled = std::shared_future<void>();
			// A FAILURE OF THE WORK IS TOLD TO THE PERSON ONCE, in the frame's messages, which the client receives with
			// the frame: one a run met was said by it, where it happened (ProcessError); one no run met — a refusal under
			// a command with no code of the application in it, a document posted while another session holds it
			// (2026-11-15: Post pressed, nothing said) — is said here.
			try {
				work.get();
			}
			catch (const ibCoreException& err) {
				ibClientFrame* const frame = client.instance->GetFrame();
				if (!err.IsErrorHandled() && frame != nullptr)
					frame->Message(err.GetErrorDescription(), ibStatusMessage_Error);
				ibJournalInfo(ibT("client"), ibT("the client's work ended with an exception: %s"), err.GetErrorDescription());
			}
			// …and anything else told nobody — the worker refused the task, and it never ran (no room for a stack,
			// 2026-10-31): it goes to the caller, or the client is answered a frame as if the work were done.
			return;
		}
		ibClientFrame* const frame = client.instance->GetFrame();
		if (frame != nullptr && frame->HasPendingRequest())
			return;
	}
}

void ibClientHost::PackFrames(Client& client)
{
	// Packed beside, under the client's own lock — a call of it waits a moment; CaptureFrame, under m_mutex, does not.
	std::unique_lock<std::mutex> call(client.lock, std::try_to_lock);
	if (!call.owns_lock())
		return;
	ibKeptNode sent = client.sent;
	std::map<std::int32_t, ibKeptNode> views = client.views;
	sent.Pack();
	for (auto& [tab, view] : views)
		view.Pack();
	client.reply.Pack();

	std::lock_guard<std::mutex> lock(m_mutex);
	client.sent = std::move(sent);
	client.views = std::move(views);
}

void ibClientHost::DrawFrame(ibClientFrame* frame, ibDataNode& state, ibDataNode& events)
{
	// ⭐ WHILE IT IS DRAWN NOBODY CAN ANSWER: the answer this frame goes into waits for the drawing (ibClientFrame::DoRequest).
	ibON_BLOCK_EXIT_SET(frame->m_drawing, frame->m_drawing.load());
	frame->m_drawing = true;

	// Its parts timed — the menus, the tabs, the active view: what of a frame takes the time (a debug build's journal).
	const std::int64_t began = NowMs();
	state.SetValue(ibProtocol::ibFrame::Title, frame->GetTitle());
	state.SetValue(ibProtocol::ibFrame::Status, frame->GetStatusText());
	const ibMetaData* const metaData = frame->GetSession()->GetMetaData();
	// The versions drawn small beside the title: the application's compatibility version — the platform behaviour it runs
	// in — and the platform's own, its version and the build's number (core/build.h).
	state.SetValue(ibProtocol::ibFrame::Version, metaData != nullptr ? FormatVersion(metaData->GetVersion()) : ibString());
	state.SetValue(ibProtocol::ibFrame::Platform, GetPlatformVersion());
	// The language the session reads text in — drawn on its worker, so its own: a caption sent whole (an inspector's
	// Synonym) is read by the client in it, as the desktop's grid read it in the application's.
	state.SetValue(ibProtocol::ibFrame::Language, ibBackendLocalization::GetUserLanguage());
	// …and the one its numbers take: a mask, a calculator and a cell's editor draw the point the server writes and reads.
	const ibDictionary* const numbers = frame->GetSession()->GetNumberDictionary();
	state.SetValue(ibProtocol::ibFrame::NumberLocale, numbers != nullptr ? numbers->GetLanguage() : ibString());
	// The active tab by its id, as every tab is named on the wire; 0 — none.
	const ibClientChildFrame* const active = frame->Tab(frame->ActiveTab());
	state.SetValue(ibProtocol::ibFrame::ActiveTab, active != nullptr ? active->GetId() : 0);

	// What the client's application offers besides its tabs — the schemas its doc manager registered.
	std::vector<ibDataValue> schemas;
	for (const ibProtocol::ibSchema::ibKind kind : frame->GetDocumentManager()->GetSchemaKinds())
		schemas.push_back(ibDataValue::Int(static_cast<std::int64_t>(kind)));
	state.AddField(ibProtocol::ibFrame::Schemas, ibDataValue::Array(schemas));

	// …and the documents it opens from a file — the templates its doc manager registered that a person picks
	// (the desktop's File → Open filter and File → New): an uploaded file opens by the one its name matches, a new one is
	// made by its extension. The client registers these and no others, each with its picture by its id.
	ibDataNode& templates = state.Child(ibProtocol::ibFrame::Templates);
	for (const ibDocTemplate* const temp : frame->GetDocumentManager()->GetTemplatesVector()) {
		if (!temp->IsVisible())
			continue;
		ibDataNode& node = templates.AddChild(0, 0);
		node.SetValue(ibProtocol::ibFile::Title, temp->GetDescription());
		node.SetValue(ibProtocol::ibFile::Mask, temp->GetFileFilter());
		node.SetValue(ibProtocol::ibFile::Extension, temp->GetDefaultExtension());
		node.SetValue(ibProtocol::ibFile::Picture, ibBackendPicture::SendPicture(temp->GetPictureId()));
		if ((temp->GetFlags() & ibTEMPLATE_ONLY_OPEN) != 0)
			node.SetValue(ibProtocol::ibFile::OnlyOpen, true);
	}

	// …and its menus — the application's, beside the File and Edit of the client's own doc manager.
	DrawMenu(frame, frame->GetMenu().GetItems(), state.Child(ibProtocol::ibFrame::Menu));
	const std::int64_t menus = NowMs();

	// …and the mode's own part of it, beside the tabs — the studio's application tree; and a cell's value chosen for it.
	frame->OnDraw(state);
	frame->WriteChosen(state);
	const std::int64_t frameDrawn = NowMs();

	// ⚠ THE ACTIVE VIEW BEFORE THE TABS: drawing it puts its form's caption on its document (ibVisualHost::
	// UpdateVisualHost → SetCaption) — the tab's title. Drawn after them, a title changed by this answer (the form editor's
	// Apply) reached the tab one frame late.
	if (ibClientChildFrame* const tab = frame->Tab(frame->ActiveTab())) {
		if (ibView* const view = tab->GetView())
			view->OnDraw(state.Child(ibProtocol::ibFrame::View));
	}
	const std::int64_t viewDrawn = NowMs();

	// Each tab by its id (NodeId) — what activate and close name it by; their order is the frame's. With the commands its
	// document takes now: the client's doc manager enables its File and Edit by them, and asks nothing.
	ibDataNode& tabs = state.Child(ibProtocol::ibFrame::Tabs);
	for (std::size_t i = 0; i < frame->TabCount(); ++i) {
		ibClientChildFrame* const tab = frame->Tab(i);
		ibDataNode& node = tabs.AddChild(0, tab->GetId());
		node.SetValue(ibProtocol::ibFrame::ibTab::Title, tab->GetTitle());
		if (!tab->GetIcon().IsEmptyPicture())
			node.SetValue(ibProtocol::ibFrame::ibTab::Icon, ibBackendPicture::SendPicture(tab->GetIcon(), metaData));
		if (tab->IsLocked())
			node.SetValue(ibProtocol::ibFrame::ibTab::Locked, true);
		// What it shows takes no edit — the windows opened from it ask the client's application door, which reads this.
		if (tab->GetDocument() != nullptr && !tab->GetDocument()->IsEditable())
			node.SetValue(ibProtocol::ibFrame::ibTab::ReadOnly, true);
		// What its view shows, when it is no form — the client draws it with the view of its own it has for that.
		if (const ibView* const view = tab->GetView()) {
			if (view->GetViewKind() != ibProtocol::ibView::ibKind::Form)
				node.SetValue(ibProtocol::ibFrame::ibTab::Kind, static_cast<std::int32_t>(view->GetViewKind()));
			view->OnDrawTab(node);
		}
		// What its document saves as — the named lines of a file dialog, Title and Mask each, as Templates are — and its
		// file, once it has one: a file of the session's temporary storage the client takes down to where the person keeps
		// it (Save, Save as). Its document as Save as takes it: a form's active grid box's sheet, while it is that.
		if (const ibDocument* const document = frame->GetSaveAsDocument(i)) {
			const std::vector<ibString> lines = ibSplit(document->GetSaveFilter(), ibT('|'));
			if (lines.size() >= 2) {
				ibDataNode& formats = node.Child(ibProtocol::ibFrame::ibTab::Formats);
				// …and the name Save as offers the first time, as their own Title: the form's title — a cell's on the
				// start page, where the tab's says "Home page".
				const ibDocument* const shown = tab->GetDocument();
				if (const ibValueForm* const form = shown != nullptr ? shown->GetValueForm() : nullptr)
					formats.SetValue(ibProtocol::ibFrame::ibTab::Title, form->GetControlTitle());
				for (std::size_t line = 0; line + 1 < lines.size(); line += 2) {
					ibDataNode& format = formats.AddChild(0, 0);
					format.SetValue(ibProtocol::ibFrame::ibTab::Title, lines[line]);
					format.SetValue(ibProtocol::ibFrame::ibTab::Mask, lines[line + 1]);
				}
				if (document->GetDocumentSaved())
					node.SetValue(ibProtocol::ibFrame::ibTab::File, document->GetFilename());
			}
		}
		// The tab whose document owns this one's — the client raises it under that one, and it goes with it.
		if (const ibDocument* const owner = tab->GetDocument() != nullptr ? tab->GetDocument()->GetDocParent() : nullptr) {
			for (std::size_t j = 0; j < frame->TabCount(); ++j) {
				if (frame->Tab(j)->GetDocument() == owner)
					node.SetValue(ibProtocol::ibFrame::ibTab::Parent, frame->Tab(j)->GetId());
			}
		}

		std::vector<ibDataValue> commands;
		for (const auto& command : frame->GetDocumentManager()->GetCommands()) {
			if (frame->IsCommandEnabled(command.first, i))
				commands.push_back(ibDataValue::Int(static_cast<std::int64_t>(command.first)));
		}
		node.AddField(ibProtocol::ibFrame::ibTab::Commands, ibDataValue::Array(commands));
	}

	const std::int64_t tabsDrawn = NowMs();

	// THE EVENTS — what happened since the last answer, not what the frame is: apart, never patched.
	ibDataNode& messages = events.Child(ibProtocol::ibFrame::Messages);
	for (const ibClientFrame::PendingMessage& message : frame->DrainPendingMessages()) {
		ibDataNode& node = messages.AddChild(0, 0);
		node.SetValue(ibProtocol::ibFrame::ibMessage::Level, static_cast<std::int32_t>(message.level));
		node.SetValue(ibProtocol::ibFrame::ibMessage::Text, message.text);
		if (!message.docPath.IsEmpty()) {
			node.SetValue(ibProtocol::ibFrame::ibMessage::File, message.fileName);
			node.SetValue(ibProtocol::ibFrame::ibMessage::Module, message.docPath);
			node.SetValue(ibProtocol::ibFrame::ibMessage::Line, static_cast<std::int32_t>(message.line));
		}
	}
	if (frame->TakeClearPending())
		events.SetValue(ibProtocol::ibFrame::Clear, true);
	// Exit done — the client goes; its session goes when it logs out.
	if (frame->TakeExitPending())
		events.SetValue(ibProtocol::ibFrame::Exit, true);
	// Closed as the person closes it — the client takes its own [X] (CloseClient).
	if (frame->TakeClosePending())
		events.SetValue(ibProtocol::ibFrame::Close, true);
	// A debugger left its loop — the client's window raised, as the desktop's raised its own.
	if (frame->TakeRaisePending())
		events.SetValue(ibProtocol::ibFrame::Raise, true);
	// The inspector's rows of what a door acted on (ShowProperties) — each by its object's id and tab: the client shows
	// them without reading them again.
	std::vector<ibDataNode> shown = frame->TakeShownProperties();
	if (!shown.empty()) {
		ibDataNode& properties = events.Child(ibProtocol::ibFrame::Properties);
		for (const ibDataNode& rows : shown)
			properties.AddChild(rows);
	}

	if (frame->HasPendingRequest()) {
		const ibClientFrame::PendingRequest pending = frame->PeekPendingRequest();
		ibDataNode& request = state.Child(ibProtocol::ibFrame::Request);
		request = pending.request;
		request.SetValue(ibProtocol::ibRequest::Id, ibString::FromUTF8(pending.id.c_str()));
	}

	ibJournalInfo(ibT("client"), ibT("    the frame: menus %lld ms, its own %lld ms, tabs %lld ms, the view %lld ms"),
		menus - began, frameDrawn - menus, tabsDrawn - viewDrawn, viewDrawn - frameDrawn);
}

//*******************************************************************************************
//*                                        The round                                        *
//*******************************************************************************************

void ibClientHost::RoundBody()
{
	auto next = std::chrono::steady_clock::now() + std::chrono::seconds(1);
	for (;;) {
		std::vector<std::shared_ptr<Client>> changed;
		{
			std::unique_lock<std::mutex> lock(m_roundMutex);
			m_roundSignal.wait_until(lock, next, [this]() { return m_stop || !m_changedClients.empty(); });
			if (m_stop)
				return;
			changed.swap(m_changedClients);
		}

		// The clients whose frame changed by itself — told behind the work their session is at (NotifyChanged).
		for (const std::shared_ptr<Client>& client : changed) {
			if (const std::shared_ptr<ibSession> session = client->instance->ShareSession())
				(void)session->Submit([this, client]() { SendChanged(*client); });
		}

		// …and the rest once a second, whatever it was woken for.
		if (std::chrono::steady_clock::now() < next)
			continue;
		next = std::chrono::steady_clock::now() + std::chrono::seconds(1);

		std::vector<std::pair<ibString, std::shared_ptr<Client>>> clients;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			for (auto& entry : m_clients)
				clients.emplace_back(entry.first, entry.second);
		}

		const std::int64_t now = NowMs();
		for (auto& entry : clients) {
			ibClientInstance* const instance = entry.second->instance.get();
			const std::int64_t deadline = entry.second->resumeDeadlineMs.load(std::memory_order_acquire);
			const bool connectionless = entry.second->connectionless;
			// The window, not the idle limit: a detached thin client is ended when Resume has passed, and not before.
			if (deadline != 0 && now >= deadline) {
				RemoveClient(entry.first);
				continue;
			}
			// Only a connectionless client is idle: one whose socket is alive is someone at a window, however long
			// they think; a dropped socket already went through Disconnect (a window or removal).
			const bool idle = deadline == 0 && connectionless
				&& now - instance->LastActiveMs() > std::chrono::duration_cast<std::chrono::milliseconds>(kIdleLimit).count();
			// …and one nobody was let into, whatever its connection: counted from its connect, or from its login's start.
			const std::shared_ptr<ibSession> session = instance->ShareSession();
			const bool unclaimed = session != nullptr && session->Auth() == ibAuthState::Anonymous
				&& now - instance->LastActiveMs() > std::chrono::duration_cast<std::chrono::milliseconds>(kLoginLimit).count();
			// …and a client nobody calls for, TOLD TO GO (an administrator's kick, a debugger's Stop — ExitClient), goes
			// now: its Exit waits in the frame for a call. A connectionless one is called by nobody but the one who made
			// it, so its logout never came and the kicked session held the base until the idle limit (2026-11-14, five of
			// an assistant's clients); a detached one has no socket to be called over, and held it until its window passed
			// (2026-12-27). Its next call is refused as a client that has gone. One TOLD TO CLOSE (CloseClient) goes as
			// well when it is connectionless: it has no window to ask what it keeps — a detached one has, and comes back.
			ibClientFrame* const frame = connectionless || deadline != 0 ? instance->GetFrame() : nullptr;
			const bool exited = frame != nullptr
				&& (frame->TakeExitPending() || (connectionless && frame->TakeClosePending()));
			if (idle || unclaimed || exited) {
				RemoveClient(entry.first);
				continue;
			}
			PackFrames(*entry.second);

			// The forms' due idle handlers, handed to the session — they run where the forms' scripts run, in order
			// with everything else the session does, and not waited for here: so what they throw is said in the task,
			// nobody reading its future (the pool hands an exception to the future only).
			//
			// ⭐ ONE PASS AT A TIME. One was handed over every second whether or not the last had ended: two tills, each asking
			// a service that did not answer for two seconds, made a pass of four, thirty of them stood in the queue, and a
			// click behind them was answered in two and a half minutes (2026-12-27).
			std::future<void>& last = entry.second->idleHandlers;
			const bool ended = !last.valid() || last.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
			if (ended && session != nullptr && instance->GetFrame() != nullptr) {
				last = session->Submit([]() {
					try {
						ibFormVisualDocument::RunIdleHandlers();
					}
					catch (const std::exception& err) {
						ibJournalWarning(ibT("client"), ibT("an idle handler ended with an exception: %s"), ibString::FromUTF8(err.what()));
					}
					catch (...) {
						ibJournalWarning(ibT("client"), ibT("an idle handler ended with an exception"));
					}
				});
			}
		}

		// The assistants from outside: one idle too long goes, its grant kept — its next call makes a session anew; one
		// whose session was told to go (an administrator's kick) goes with its grant, and signs in again.
		std::vector<std::pair<ibString, bool>> ended;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			for (const auto& [id, assistant] : m_assistants) {
				if (assistant->session->IsForceExit())
					ended.emplace_back(id, true);
				else if (now - assistant->usedMs.load() > std::chrono::duration_cast<std::chrono::milliseconds>(kIdleLimit).count())
					ended.emplace_back(id, false);
			}
		}
		for (const auto& [id, withdrawn] : ended)
			RemoveAssistant(id, withdrawn);
	}
}
