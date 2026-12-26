// The communicator — the client's side of the protocol (frmclient/communicator.h), against a connection scripted here:
// a server of another build is let go at connect, its ids stay monotonic when the socket drops and it logs in by
// token, a channel of its own opens again and a call it lost is not sent twice, what it holds goes with the next call,
// and a view's reads go on a connection of their own.
// How the server reads what it sent is tests/test_sessionFailover.cpp.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <functional>
#include <memory>
#include <vector>

#include "core/build.h"   // GetPlatformVersion — the build connect compares
#include "frmclient/communicator.h"
#include "protocol/connection.h"
#include "protocol/protocolNode.h"

namespace {

// A connection that fails one exchange, then accepts the login and the resent call.
class ScriptedConnection : public ibProtocolConnection {
public:
	std::vector<ibMemoryBuffer> sent;
	std::vector<bool>           fail;
	std::vector<ibMemoryBuffer> answers;
	int                         reconnects = 0;

	bool Exchange(const ibMemoryBuffer& request, ibProtocolNode& answer, ibProtocol::ibRefusal& refusal,
		ibString& error) override
	{
		sent.push_back(request);
		if (fail.empty()) {
			refusal = ibProtocol::ibRefusal::Failed;
			error = wxT("no script");
			return false;
		}
		const bool drop = fail.front();
		fail.erase(fail.begin());
		if (drop) {
			refusal = ibProtocol::ibRefusal::NoSession;
			error = wxT("the connection to the server is closed");
			return false;
		}
		// The packet scripted, read as a connection reads what came.
		const ibMemoryBuffer packet = answers.front();
		answers.erase(answers.begin());
		if (!ibProtocolNode::Read(packet, answer)) {
			refusal = ibProtocol::ibRefusal::Failed;
			error = wxT("the scripted answer is not a packet");
			return false;
		}
		return true;
	}
	bool Reconnect(ibString&) override
	{
		++reconnects;
		return true;
	}
	void Listen(std::function<void(const ibProtocolNode&)>) override {}
};

ibMemoryBuffer Answer(long long id, const ibProtocolNode& result)
{
	ibProtocolNode root;
	root.SetValue(ibProtocol::ibRpc::Id, id)
		.SetValue(ibProtocol::ibRpc::Result, result);
	ibMemoryBuffer packet;
	root.Write(packet);
	return packet;
}

// An answer written by hand, as its JSON view — the packet of it.
ibMemoryBuffer Packet(const ibString& text)
{
	ibProtocolNode node;
	EXPECT_TRUE(ibProtocolNode::Read(text, node)) << text.ToUtf8();
	ibMemoryBuffer packet;
	node.Write(packet);
	return packet;
}

ibProtocolNode NodeOf(const ibMemoryBuffer& packet)
{
	ibProtocolNode node;
	EXPECT_TRUE(ibProtocolNode::Read(packet, node));
	return node;
}

long long IdOf(const ibMemoryBuffer& packet)
{
	return NodeOf(packet).GetInt(ibProtocol::ibRpc::Id);
}

// connect's answer (protocol 11) — the client made, the version both speak, and the server's platform: the client's
// own, as a server of the same build names it.
ibMemoryBuffer ConnectAnswer(int protocol)
{
	ibProtocolNode connected;
	connected.SetValue(ibProtocol::ibLogin::Client, ibString(wxT("client-1")))
		.SetValue(ibProtocol::ibLogin::Protocol, protocol)
		.SetValue(ibProtocol::ibLogin::Platform, GetPlatformVersion());
	return Answer(1, connected);
}

// The client connected and let in, as a window starts it: connect, then the login.
bool LogIn(ibCommunicator& communicator, ibProtocolNode& result, ibProtocol::ibRefusal& refusal, ibString& error)
{
	std::vector<ibString> names;
	return communicator.Connect(ibProtocol::ibLogin::ibMode::Workspace, names, refusal, error)
		&& communicator.Login(wxT("user"), wxT("secret"), result, refusal, error);
}

} // namespace

// ⭐ ONE PLATFORM ON BOTH SIDES — a server of another build, or one older than the check that names none, is refused at
// connect as the server refuses a client of another build: both versions said, the client it made let go, and nothing
// more goes on it (2026-12-14; tests/test_sessionFailover.cpp is the server's side).
TEST(SessionFailoverClient, AServerOfAnotherBuildIsLetGo)
{
	const auto connected = [](const ibString& platform) {
		ibProtocolNode result;
		result.SetValue(ibProtocol::ibLogin::Client, ibString(wxT("client-1")))
			.SetValue(ibProtocol::ibLogin::Protocol, ibProtocol::Version);
		if (!platform.IsEmpty())
			result.SetValue(ibProtocol::ibLogin::Platform, platform);
		return Answer(1, result);
	};

	for (const ibString& platform : { ibString(wxT("0.0.0.1")), ibString() }) {
		auto script = std::make_unique<ScriptedConnection>();
		ScriptedConnection* const raw = script.get();
		raw->fail = { false, false };
		raw->answers = { connected(platform), Answer(2, ibProtocolNode()) };

		ibCommunicator communicator(std::move(script));
		std::vector<ibString> names;
		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		ibString error;
		EXPECT_FALSE(communicator.Connect(ibProtocol::ibLogin::ibMode::Workspace, names, refusal, error));
		EXPECT_EQ(refusal, ibProtocol::ibRefusal::Failed);
		EXPECT_NE(error.Find(GetPlatformVersion()), wxNOT_FOUND) << error;
		if (!platform.IsEmpty())
			EXPECT_NE(error.Find(platform), wxNOT_FOUND) << error;

		ASSERT_EQ(raw->sent.size(), 2u);
		EXPECT_EQ(NodeOf(raw->sent[1]).GetString(ibProtocol::ibRpc::Method), wxT("logout"));
		ibProtocolNode result;
		EXPECT_FALSE(communicator.Call(ibProtocol::ibMethod::Frame, ibProtocolNode(), result, refusal, error));
		EXPECT_EQ(refusal, ibProtocol::ibRefusal::NoSession);
		EXPECT_EQ(raw->sent.size(), 2u);
	}
}

TEST(SessionFailoverClient, IdsStayMonotonicAcrossReconnect)
{
	auto script = std::make_unique<ScriptedConnection>();
	ScriptedConnection* const raw = script.get();

	raw->fail = { false, false, true, false, false, false };
	// Features is a list of strings. The node writer has no string-list, so the password login's answer is the wire.
	raw->answers = {
		ConnectAnswer(2),
		Packet("{\"id\":2,\"result\":{\"Client\":\"client-1\",\"Token\":\"tok\","
			"\"Features\":[\"resume\"],\"Frame\":1,\"Title\":\"Home\"}}"),
		Answer(4, [&]() {
			ibProtocolNode resumed;
			resumed.SetValue(ibProtocol::ibLogin::Client, ibString(wxT("client-1")))
				.SetValue(ibProtocol::ibLogin::Protocol, 2);
			return resumed;
		}()),
		Answer(3, [&]() {
			ibProtocolNode frame;
			frame.SetValue(ibProtocol::ibFrame::Frame, 2).SetValue(ibProtocol::ibFrame::Title, ibString(wxT("Home")));
			return frame;
		}()),
		Answer(5, [&]() {
			ibProtocolNode frame;
			frame.SetValue(ibProtocol::ibFrame::Frame, 3).SetValue(ibProtocol::ibFrame::Title, ibString(wxT("Home")));
			return frame;
		}()),
	};

	ibCommunicator communicator(std::move(script));
	ibProtocolNode result;
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;

	ASSERT_TRUE(LogIn(communicator, result, refusal, error)) << error;

	ibProtocolNode params;
	ASSERT_TRUE(communicator.Call(ibProtocol::ibMethod::Frame, params, result, refusal, error)) << error;
	EXPECT_EQ(raw->reconnects, 1);
	ASSERT_GE(raw->sent.size(), 5u);
	// 0 connect, 1 password login, 2 the frame that dropped, 3 login {Token}, 4 the same frame again.
	EXPECT_EQ(IdOf(raw->sent[2]), 3);
	EXPECT_EQ(IdOf(raw->sent[3]), 4);
	EXPECT_EQ(IdOf(raw->sent[4]), 3);
	EXPECT_TRUE(NodeOf(raw->sent[3]).FindChild(ibProtocol::ibRpc::Params).Has(ibProtocol::ibLogin::Token));
	// The login named the Client connect made.
	EXPECT_EQ(NodeOf(raw->sent[1]).FindChild(ibProtocol::ibRpc::Params).GetString(ibProtocol::ibLogin::Client), wxT("client-1"));

	ASSERT_TRUE(communicator.Call(ibProtocol::ibMethod::Frame, params, result, refusal, error)) << error;
	EXPECT_EQ(IdOf(raw->sent.back()), 5);
}

namespace {

// A second connection whose socket can go: a dropped exchange closes it, as the real one's does.
class ScriptedChannel : public ScriptedConnection {
public:
	bool open = true;

	bool Exchange(const ibMemoryBuffer& request, ibProtocolNode& answer, ibProtocol::ibRefusal& refusal,
		ibString& error) override
	{
		const bool exchanged = ScriptedConnection::Exchange(request, answer, refusal, error);
		open = exchanged;
		return exchanged;
	}
	bool IsOpen() const override { return open; }
};

// …and the connection that hands those out, in order.
class ScriptedChannelOwner : public ScriptedConnection {
public:
	std::vector<std::unique_ptr<ibProtocolConnection>> channels;

	std::unique_ptr<ibProtocolConnection> OpenChannel(ibString& error) override
	{
		if (channels.empty()) {
			error = wxT("no script");
			return nullptr;
		}
		std::unique_ptr<ibProtocolConnection> channel = std::move(channels.front());
		channels.erase(channels.begin());
		return channel;
	}
};

ibMemoryBuffer ChannelKey(long long id, const ibString& key)
{
	ibProtocolNode result;
	result.SetValue(ibProtocol::ibMcp::Channel, key);
	return Answer(id, result);
}

ibMemoryBuffer McpAnswer(long long id, const ibString& message)
{
	ibProtocolNode result;
	result.SetValue(ibProtocol::ibMcp::Message, message).SetValue(ibProtocol::ibMcp::Status, 200);
	return Answer(id, result);
}

int McpCommandOf(const ibMemoryBuffer& packet)
{
	return static_cast<int>(NodeOf(packet).FindChild(ibProtocol::ibRpc::Params).GetInt(ibProtocol::ibMcp::Command));
}

} // namespace

TEST(SessionFailoverClient, AssistantChannelOpensAgainAndALostCallIsNotSentAgain)
{
	const int listen = static_cast<int>(ibProtocol::ibMcp::ibCommand::Listen);
	const int message = static_cast<int>(ibProtocol::ibMcp::ibCommand::Message);

	auto first = std::make_unique<ScriptedChannel>();
	ScriptedChannel* const firstRaw = first.get();
	firstRaw->fail = { false, true };
	firstRaw->answers = { McpAnswer(1, ibString()) };

	// The channel's ids go on across the connections, as the client's do.
	auto second = std::make_unique<ScriptedChannel>();
	ScriptedChannel* const secondRaw = second.get();
	secondRaw->fail = { false, false };
	secondRaw->answers = { McpAnswer(3, ibString()), McpAnswer(4, wxT("answered")) };

	auto script = std::make_unique<ScriptedChannelOwner>();
	ScriptedChannelOwner* const raw = script.get();
	raw->channels.push_back(std::move(first));
	raw->channels.push_back(std::move(second));
	raw->fail = { false, false, false, false };
	raw->answers = {
		ConnectAnswer(7),
		Packet("{\"id\":2,\"result\":{\"Client\":\"client-1\",\"Token\":\"tok\","
			"\"Features\":[\"resume\"],\"Frame\":1,\"Title\":\"Home\"}}"),
		ChannelKey(3, wxT("key-1")),
		ChannelKey(4, wxT("key-2")),
	};

	ibCommunicator communicator(std::move(script));
	ibProtocolNode result;
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	ASSERT_TRUE(LogIn(communicator, result, refusal, error)) << error;
	ASSERT_TRUE(communicator.ListenMcp([](const ibProtocolNode&) {}, refusal, error)) << error;

	ibProtocolNode params;
	params.SetValue(ibProtocol::ibMcp::Command, message);

	// The socket goes under the call: false, and the call was offered once.
	EXPECT_FALSE(communicator.Mcp(params, result, refusal, error));
	ASSERT_EQ(firstRaw->sent.size(), 2u);
	EXPECT_EQ(McpCommandOf(firstRaw->sent[0]), listen);
	EXPECT_EQ(McpCommandOf(firstRaw->sent[1]), message);
	EXPECT_EQ(raw->sent.size(), 3u);

	// The next call finds another connection, bound by a new key, and goes on that.
	ASSERT_TRUE(communicator.Mcp(params, result, refusal, error)) << error;
	EXPECT_EQ(result.GetString(ibProtocol::ibMcp::Message), wxT("answered"));
	ASSERT_EQ(secondRaw->sent.size(), 2u);
	EXPECT_EQ(McpCommandOf(secondRaw->sent[0]), listen);
	EXPECT_EQ(NodeOf(secondRaw->sent[0]).FindChild(ibProtocol::ibRpc::Params).GetString(ibProtocol::ibMcp::Channel), wxT("key-2"));
	EXPECT_EQ(McpCommandOf(secondRaw->sent[1]), message);
	EXPECT_EQ(raw->sent.size(), 4u);
}

namespace {

// A state event as the client's host makes one — {Control, Event, Args}.
ibProtocolNode StateEvent(int control, ibProtocol::ibEvent::ibKind event, const char* name = nullptr, int value = 0, int column = 0)
{
	ibProtocolNode args;
	if (name != nullptr)
		args.SetValue(name, value);
	if (column != 0)
		args.SetValue(ibProtocol::ibEvent::Column, column);
	ibProtocolNode node;
	node.SetValue(ibProtocol::ibEvent::Control, control)
		.SetValue(ibProtocol::ibEvent::Event, static_cast<int>(event))
		.SetValue(ibProtocol::ibEvent::Args, args);
	return node;
}

std::vector<ibProtocolNode> PendingOf(const ibMemoryBuffer& packet)
{
	return NodeOf(packet).FindChild(ibProtocol::ibRpc::Params).GetList(ibProtocol::ibLogin::Pending);
}

// The login's answer, after connect's: the first frame.
ibMemoryBuffer LoginAnswer()
{
	return Packet(wxT("{\"id\":2,\"result\":{\"Client\":\"client-1\",\"Frame\":1,\"Title\":\"Home\"}}"));
}

ibMemoryBuffer FrameAnswer(long long id, int number)
{
	ibProtocolNode frame;
	frame.SetValue(ibProtocol::ibFrame::Frame, number).SetValue(ibProtocol::ibFrame::Title, ibString(wxT("Home")));
	return Answer(id, frame);
}

} // namespace

// A walk down a list is one record: the latest of each state event per control, in the order they were last done, goes
// with the next call — and only with it.
TEST(SubscribedEventsClient, HeldEventsGoWithTheNextCall)
{
	auto script = std::make_unique<ScriptedConnection>();
	ScriptedConnection* const raw = script.get();
	raw->fail = { false, false, false, false };
	raw->answers = { ConnectAnswer(3), LoginAnswer(), FrameAnswer(3, 2), FrameAnswer(4, 3) };

	ibCommunicator communicator(std::move(script));
	ibProtocolNode result;
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	ASSERT_TRUE(LogIn(communicator, result, refusal, error)) << error;

	for (int row = 1; row <= 100; ++row)
		EXPECT_TRUE(communicator.Hold(StateEvent(7, ibProtocol::ibEvent::ibKind::Row, ibProtocol::ibEvent::Row, row)));
	for (int focus = 0; focus < 5; ++focus)
		EXPECT_TRUE(communicator.Hold(StateEvent(3, ibProtocol::ibEvent::ibKind::Focus)));
	EXPECT_TRUE(communicator.Hold(StateEvent(7, ibProtocol::ibEvent::ibKind::Resize, "Width", 80, 21)));
	EXPECT_TRUE(communicator.Hold(StateEvent(7, ibProtocol::ibEvent::ibKind::Resize, "Width", 90, 22)));
	EXPECT_TRUE(communicator.Hold(StateEvent(7, ibProtocol::ibEvent::ibKind::Resize, "Width", 120, 21)));
	EXPECT_TRUE(communicator.Hold(StateEvent(7, ibProtocol::ibEvent::ibKind::Row, ibProtocol::ibEvent::Row, 500)));

	ibProtocolNode params;
	ASSERT_TRUE(communicator.Call(ibProtocol::ibMethod::Frame, params, result, refusal, error)) << error;
	ASSERT_EQ(raw->sent.size(), 3u);
	const std::vector<ibProtocolNode> pending = PendingOf(raw->sent[2]);
	ASSERT_EQ(pending.size(), 4u);
	EXPECT_EQ(pending[0].GetInt(ibProtocol::ibEvent::Event), static_cast<int>(ibProtocol::ibEvent::ibKind::Focus));
	EXPECT_EQ(pending[0].GetInt(ibProtocol::ibEvent::Control), 3);
	// Each column's width is its own: 22's stays, 21's is the later one.
	EXPECT_EQ(pending[1].FindChild(ibProtocol::ibEvent::Args).GetInt(ibProtocol::ibEvent::Column), 22);
	EXPECT_EQ(pending[2].FindChild(ibProtocol::ibEvent::Args).GetInt(ibProtocol::ibEvent::Column), 21);
	EXPECT_EQ(pending[2].FindChild(ibProtocol::ibEvent::Args).GetInt("Width"), 120);
	EXPECT_EQ(pending[3].GetInt(ibProtocol::ibEvent::Event), static_cast<int>(ibProtocol::ibEvent::ibKind::Row));
	EXPECT_EQ(pending[3].FindChild(ibProtocol::ibEvent::Args).GetInt(ibProtocol::ibEvent::Row), 500);

	// Taken once.
	ASSERT_TRUE(communicator.Call(ibProtocol::ibMethod::Frame, params, result, refusal, error)) << error;
	EXPECT_TRUE(PendingOf(raw->sent.back()).empty());
}

// THE FRAME READ BESIDE THE WINDOW is the window's to take: read, it leaves the one kept as it was; taken, it does not go
// over a later one a call brought meanwhile.
TEST(FrameBesideTheWindow, IsTakenUnlessALaterOneCame)
{
	auto script = std::make_unique<ScriptedConnection>();
	ScriptedConnection* const raw = script.get();
	raw->fail = { false, false, false, false, false };
	raw->answers = { ConnectAnswer(3), LoginAnswer(), FrameAnswer(3, 2), FrameAnswer(4, 3), FrameAnswer(5, 4) };

	ibCommunicator communicator(std::move(script));
	ibProtocolNode result, second, fourth;
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	ASSERT_TRUE(LogIn(communicator, result, refusal, error)) << error;

	ASSERT_TRUE(communicator.Frame(second, refusal, error)) << error;
	EXPECT_EQ(communicator.GetFrameNumber(), 1) << "read, not taken";
	ASSERT_TRUE(communicator.Call(ibProtocol::ibMethod::Frame, ibProtocolNode(), result, refusal, error)) << error;
	EXPECT_EQ(communicator.GetFrameNumber(), 3);
	communicator.Take(second);
	EXPECT_EQ(communicator.GetFrameNumber(), 3) << "a later one came";

	ASSERT_TRUE(communicator.Frame(fourth, refusal, error)) << error;
	communicator.Take(fourth);
	EXPECT_EQ(communicator.GetFrameNumber(), 4);
}

// A server of protocol 2 would never hear a held event: the client sends it at once.
TEST(SubscribedEventsClient, NothingHeldBelowProtocol3)
{
	auto script = std::make_unique<ScriptedConnection>();
	ScriptedConnection* const raw = script.get();
	raw->fail = { false, false, false };
	raw->answers = { ConnectAnswer(2), LoginAnswer(), FrameAnswer(3, 2) };

	ibCommunicator communicator(std::move(script));
	ibProtocolNode result;
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	EXPECT_FALSE(communicator.Hold(StateEvent(7, ibProtocol::ibEvent::ibKind::Row, ibProtocol::ibEvent::Row, 1)));
	ASSERT_TRUE(LogIn(communicator, result, refusal, error)) << error;
	EXPECT_FALSE(communicator.Hold(StateEvent(7, ibProtocol::ibEvent::ibKind::Row, ibProtocol::ibEvent::Row, 1)));

	ibProtocolNode params;
	ASSERT_TRUE(communicator.Call(ibProtocol::ibMethod::Frame, params, result, refusal, error)) << error;
	EXPECT_TRUE(PendingOf(raw->sent.back()).empty());
}

// A VIEW'S READS GO ON A CONNECTION OF THEIR OWN (protocol 9): the key asked once on the client's, the reads after it on
// theirs — the window's connection carries none of them; what is held goes with whichever call comes next.
TEST(SessionFailoverClient, TheReadsGoOnAConnectionOfTheirOwn)
{
	const int listen = static_cast<int>(ibProtocol::ibFetch::ibCommand::Listen);
	const int channelCommand = static_cast<int>(ibProtocol::ibFetch::ibCommand::Channel);
	const auto readAnswer = [](long long id) {
		ibProtocolNode rows;
		rows.SetValue(ibProtocol::ibFetch::Control, 7);
		return Answer(id, rows);
	};

	auto channel = std::make_unique<ScriptedChannel>();
	ScriptedChannel* const channelRaw = channel.get();
	channelRaw->fail = { false, false, false };
	channelRaw->answers = { readAnswer(1), readAnswer(2), readAnswer(3) };

	auto script = std::make_unique<ScriptedChannelOwner>();
	ScriptedChannelOwner* const raw = script.get();
	raw->channels.push_back(std::move(channel));
	raw->fail = { false, false, false };
	raw->answers = { ConnectAnswer(9), LoginAnswer(), ChannelKey(3, wxT("key-1")) };

	ibCommunicator communicator(std::move(script));
	ibProtocolNode result;
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	ASSERT_TRUE(LogIn(communicator, result, refusal, error)) << error;

	ibProtocolNode read;
	read.SetValue(ibProtocol::ibFetch::Control, 7);

	// The first read opens the connection: the key on the client's, what was held with it — then bound, then read.
	EXPECT_TRUE(communicator.Hold(StateEvent(7, ibProtocol::ibEvent::ibKind::Row, ibProtocol::ibEvent::Row, 1)));
	ASSERT_TRUE(communicator.Fetch(read, result, refusal, error)) << error;
	ASSERT_EQ(raw->sent.size(), 3u);
	EXPECT_EQ(NodeOf(raw->sent[2]).FindChild(ibProtocol::ibRpc::Params).GetInt(ibProtocol::ibFetch::Command), channelCommand);
	EXPECT_EQ(PendingOf(raw->sent[2]).size(), 1u);
	ASSERT_EQ(channelRaw->sent.size(), 2u);
	const ibProtocolNode bound = NodeOf(channelRaw->sent[0]).FindChild(ibProtocol::ibRpc::Params);
	EXPECT_EQ(bound.GetInt(ibProtocol::ibFetch::Command), listen);
	EXPECT_EQ(bound.GetString(ibProtocol::ibFetch::Channel), wxT("key-1"));
	EXPECT_EQ(bound.GetString(ibProtocol::ibLogin::Client), wxT("client-1"));
	const ibProtocolNode first = NodeOf(channelRaw->sent[1]).FindChild(ibProtocol::ibRpc::Params);
	EXPECT_FALSE(first.Has(ibProtocol::ibFetch::Command));
	EXPECT_EQ(first.GetInt(ibProtocol::ibFetch::Control), 7);
	EXPECT_TRUE(PendingOf(channelRaw->sent[1]).empty());

	// The next finds it open — the client's connection is not asked; what was held since goes with the read itself.
	EXPECT_TRUE(communicator.Hold(StateEvent(7, ibProtocol::ibEvent::ibKind::Row, ibProtocol::ibEvent::Row, 2)));
	ASSERT_TRUE(communicator.Fetch(read, result, refusal, error)) << error;
	EXPECT_EQ(raw->sent.size(), 3u);
	ASSERT_EQ(channelRaw->sent.size(), 3u);
	const std::vector<ibProtocolNode> pending = PendingOf(channelRaw->sent[2]);
	ASSERT_EQ(pending.size(), 1u);
	EXPECT_EQ(pending[0].FindChild(ibProtocol::ibEvent::Args).GetInt(ibProtocol::ibEvent::Row), 2);
	EXPECT_EQ(result.GetInt(ibProtocol::ibFetch::Control), 7);
}

