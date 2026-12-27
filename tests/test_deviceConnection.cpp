// A device spoken to by a script — TCPConnection against a peer the test brings up on 127.0.0.1, and SerialPort where there is no
// port: what goes out is held against what the peer saw, what comes in against what it sent.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <chrono>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "backend/backend_exception.h"
#include "backend/system/value/valueBinaryData.h"
#include "backend/system/value/valueConnection.h"

// As in mcp/mcpServer.cpp, which says why: wx and cpp-httplib both alias ssize_t, and MSVC refuses the second.
#if defined(_WIN32) && !defined(_SSIZE_T_DEFINED)
#	define _SSIZE_T_DEFINED
#endif

#include <cpp-httplib/httplib.h>   // socket_t and what it takes to have one, on every system

namespace {

// THE DEVICE — one connection taken, and what it does with it.
class Device
{
public:
	explicit Device(std::function<void(socket_t)> talk)
	{
		m_listening = ::socket(AF_INET, SOCK_STREAM, 0);
		sockaddr_in at{};
		at.sin_family = AF_INET;
		at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		EXPECT_EQ(0, ::bind(m_listening, reinterpret_cast<sockaddr*>(&at), sizeof(at)));
		socklen_t size = sizeof(at);
		EXPECT_EQ(0, ::getsockname(m_listening, reinterpret_cast<sockaddr*>(&at), &size));
		EXPECT_EQ(0, ::listen(m_listening, 1));
		m_port = ntohs(at.sin_port);
		m_thread = std::thread([this, talk = std::move(talk)] {
			const socket_t one = ::accept(m_listening, nullptr, nullptr);
			talk(one);
			httplib::detail::close_socket(one);
		});
	}
	~Device()
	{
		m_thread.join();
		httplib::detail::close_socket(m_listening);
	}
	int Port() const { return m_port; }

private:
	socket_t    m_listening;
	int         m_port = 0;
	std::thread m_thread;
};

void Say(socket_t to, const std::string& bytes) { ::send(to, bytes.data(), static_cast<int>(bytes.size()), 0); }

// What came up to `mark`, or until the other side stopped.
std::string Heard(socket_t from, char mark)
{
	std::string heard;
	for (char c = 0; ::recv(from, &c, 1, 0) == 1;) {
		if (c == mark)
			break;
		heard += c;
	}
	return heard;
}

// A member of the value called as a script calls it, by its name.
ibValue Call(ibValue& object, const wxChar* name, std::vector<ibValue> arguments = {})
{
	arguments.resize(2);   // a frame of the declared arity: what is not given is empty
	std::vector<ibValue*> given;
	for (ibValue& argument : arguments)
		given.push_back(&argument);
	ibValue answer;
	EXPECT_TRUE(object.CallAsFunc(object.FindMethod(name), answer, given.data(), static_cast<long>(given.size()))) << ibString(name).ToStdString();
	return answer;
}

ibValuePtr<ibValueTcpConnection> Connected(int port, int timeout)
{
	ibValuePtr<ibValueTcpConnection> connection(new ibValueTcpConnection());
	ibValue host(ibString(wxT("127.0.0.1"))), at(port), wait(timeout);
	ibValue* given[] = { &host, &at, &wait };
	connection->Init(given, 3);
	return connection;
}

template <class Do>
ibString Refusal(Do call)
{
	try { call(); }
	catch (const ibBackendException& refusal) { return refusal.GetErrorDescription(); }
	return ibString();
}

} // namespace

// A terminal ends its messages with a zero: a line goes out with it and comes back up to it, however the wire cut it.
TEST(DeviceConnection, ALineIsWrittenAndReadByItsSeparator)
{
	std::string heard;
	Device terminal([&heard](socket_t wire) {
		heard = Heard(wire, '\0');
		Say(wire, "{\"error\"");
		std::this_thread::sleep_for(std::chrono::milliseconds(60));
		Say(wire, std::string(":false}\0{\"next\":1}\0tail", 23));
	});
	const ibValuePtr<ibValueTcpConnection> connection = Connected(terminal.Port(), 5);
	connection->SetPropVal(connection->FindProp(wxT("LineSeparator")), ibValue(ibString(ibChar(0))));
	Call(*connection, wxT("WriteLine"), { ibValue(ibString(wxT("{\"method\":\"PingDevice\"}"))) });
	EXPECT_EQ(Call(*connection, wxT("ReadLine")).GetString(), ibString(wxT("{\"error\":false}")));
	EXPECT_EQ(heard, "{\"method\":\"PingDevice\"}");
	EXPECT_EQ(Call(*connection, wxT("ReadLine")).GetString(), ibString(wxT("{\"next\":1}")));
	// …what it left unended is the last line, and then there is none — as a file ends.
	EXPECT_EQ(Call(*connection, wxT("ReadLine")).GetString(), ibString(wxT("tail")));
	EXPECT_EQ(Call(*connection, wxT("ReadLine")).GetType(), ibValueTypes::TYPE_EMPTY);
	EXPECT_FALSE(Call(*connection, wxT("IsOpen")).GetBoolean());
}

// A scale talks in bytes: so many asked for are so many given, the rest waiting; silence raises and the connection stands.
TEST(DeviceConnection, BytesAreReadByTheirLengthAndSilenceIsNotTheEnd)
{
	const char said[] = { 1, 0, static_cast<char>(0xFF), 0x7F, 2 };
	Device scale([&said](socket_t wire) {
		Heard(wire, '\x05');
		Say(wire, std::string(said, sizeof(said)));
		Heard(wire, '\x05');
		std::this_thread::sleep_for(std::chrono::milliseconds(1400));
		Say(wire, "!");
		Heard(wire, '\x05');
	});
	const ibValuePtr<ibValueTcpConnection> connection = Connected(scale.Port(), 1);
	const ibValue question(new ibValueBinaryData("\x05", 1));
	Call(*connection, wxT("WriteBinaryData"), { question });
	const ibValue weight = Call(*connection, wxT("ReadBinaryData"), { ibValue(3) });
	const ibValueBinaryData* const bytes = CastValue<ibValueBinaryData>(weight);
	ASSERT_NE(bytes, nullptr);
	ASSERT_EQ(bytes->GetLength(), 3u);
	EXPECT_EQ(0, memcmp(bytes->GetBuffer().GetData(), said, 3));
	EXPECT_EQ(CastValue<ibValueBinaryData>(Call(*connection, wxT("ReadBinaryData"))) != nullptr, true) << "what is left, with no length said";

	Call(*connection, wxT("WriteBinaryData"), { question });
	EXPECT_FALSE(Refusal([&] { Call(*connection, wxT("ReadBinaryData"), { ibValue(1) }); }).IsEmpty()) << "a second of silence, and a second allowed";
	EXPECT_TRUE(Call(*connection, wxT("IsOpen")).GetBoolean());
	const ibValue late = Call(*connection, wxT("ReadBinaryData"), { ibValue(1) });
	ASSERT_NE(CastValue<ibValueBinaryData>(late), nullptr);
	EXPECT_EQ(CastValue<ibValueBinaryData>(late)->GetLength(), 1u) << "asked again, it answers";
	Call(*connection, wxT("Close"));
	EXPECT_FALSE(Refusal([&] { Call(*connection, wxT("Write"), { ibValue(ibString(wxT("x"))) }); }).IsEmpty()) << "a closed one takes nothing";
}

// Nobody there is said at once, with whom it was.
TEST(DeviceConnection, NobodyThereIsRefusedByName)
{
	int port = 0;
	{
		Device gone([](socket_t) {});
		port = gone.Port();
		Connected(port, 5);
	}
	const ibString why = Refusal([&] { Connected(port, 5); });
	EXPECT_TRUE(why.Contains(ibString::Format(wxT("127.0.0.1:%d"), port))) << why.ToStdString();
	const ibString noPort = Refusal([] {
		ibValueSerialPort serial;
		ibValue name(ibString(wxT("NOSUCHPORT77")));
		ibValue* given[] = { &name };
		serial.Init(given, 1);
	});
	EXPECT_TRUE(noPort.Contains(wxT("NOSUCHPORT77"))) << noPort.ToStdString();
}
