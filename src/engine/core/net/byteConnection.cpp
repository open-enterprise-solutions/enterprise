#include "byteConnection.h"

#include <algorithm>
#include <functional>
#include <system_error>

#include <asio/connect.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/serial_port.hpp>
#include <asio/write.hpp>

#include "core/core_exception.h"   // ibErrorText — why a wire failed, as a refusal here says it

namespace {

// What one answer may run to: a device that writes on and never ends its answer is not listened to for ever.
constexpr std::size_t kMaxAnswerBytes = 16 * 1024 * 1024;

} // namespace

struct ibByteConnectionState {

	struct ibStep {
		bool            m_done = false;
		std::error_code m_error;
		std::size_t     m_bytes = 0;
	};

	using ibUntil = std::chrono::steady_clock::time_point;
	using ibDone  = std::function<void(const std::error_code& error, std::size_t bytes)>;

	virtual ~ibByteConnectionState() = default;

	virtual bool IsOpen() const = 0;
	virtual void ReadSome(ibDone done) = 0;      // into m_buffer
	virtual void WriteAll(ibDone done) = 0;      // m_out
	virtual void Cancel() = 0;
	virtual void Close() = 0;

	// The step run until it is done or the time is up; false - it is not done.
	bool Run(const std::shared_ptr<ibStep>& step, ibUntil until)
	{
		while (!step->m_done) {
			m_io.restart();
			if (m_io.run_one_until(until) == 0)
				break;
		}
		return step->m_done;
	}

	static ibDone DoneOf(const std::shared_ptr<ibStep>& step)
	{
		return [step](const std::error_code& error, std::size_t bytes) {
			step->m_error = error;
			step->m_bytes = bytes;
			step->m_done = true;
		};
	}

	// THE CONNECTION LET GO — closed, and what it still owes its handlers run here: each writes into its own step.
	void LetGo()
	{
		Close();
		m_io.restart();
		m_io.poll();
	}

	// SOME BYTES MORE. A device that said nothing in the time allowed is still there to be asked again: the read is called back and the
	// connection stands, with whatever came at the last moment kept.
	ibByteConnectionError Receive(ibUntil until, std::string& error)
	{
		if (!IsOpen())
			return m_ended ? ibByteConnectionError::Closed : ibByteConnectionError::NotOpen;
		auto step = std::make_shared<ibStep>();
		ReadSome(DoneOf(step));
		const bool inTime = Run(step, until);
		if (!inTime) {
			Cancel();
			Run(step, std::chrono::steady_clock::now() + std::chrono::seconds(1));
			if (!step->m_done)
				LetGo();   // a wire that does not give its buffer back is no wire to go on with
		}
		m_in.append(m_buffer, step->m_bytes);
		if (step->m_bytes > 0)
			return ibByteConnectionError::None;
		if (!inTime)
			return ibByteConnectionError::Timeout;
		if (!step->m_error)
			return ibByteConnectionError::None;
		LetGo();
		if (step->m_error == asio::error::eof || step->m_error == asio::error::connection_reset) {
			m_ended = true;
			return ibByteConnectionError::Closed;
		}
		error = ibErrorText(step->m_error);
		return ibByteConnectionError::Lost;
	}

	asio::io_context m_io;
	std::string      m_in;            // read, and not asked for yet
	std::string      m_out;           // held until the write is told: a write given up on still has the wire reading it
	char             m_buffer[4096];
	bool             m_ended = false; // the other side closed it: an end, not a connection nobody opened
};

namespace {

// The conversation over either wire — Asio's socket and its serial port read and write alike.
template<class Wire>
struct ibWireState : ibByteConnectionState {

	ibWireState() : m_wire(m_io) {}

	virtual bool IsOpen() const override { return m_wire.is_open(); }
	virtual void ReadSome(ibDone done) override { m_wire.async_read_some(asio::buffer(m_buffer), std::move(done)); }
	virtual void WriteAll(ibDone done) override { asio::async_write(m_wire, asio::buffer(m_out), std::move(done)); }
	virtual void Cancel() override { std::error_code ignored; m_wire.cancel(ignored); }
	virtual void Close() override { std::error_code ignored; m_wire.close(ignored); }

	Wire m_wire;
};

using ibTcpState = ibWireState<asio::ip::tcp::socket>;

struct ibSerialState : ibWireState<asio::serial_port> {

	// One of its settings, given to the port at once where it is open and kept for when it is.
	template<class Option>
	bool Set(Option& kept, const Option& option, std::string& error)
	{
		std::error_code refused;
		if (m_wire.is_open())
			m_wire.set_option(option, refused);
		if (refused) {
			error = ibErrorText(refused);
			return false;
		}
		kept = option;
		return true;
	}

	asio::serial_port_base::character_size m_dataBits{ 8 };
	asio::serial_port_base::parity         m_parity{ asio::serial_port_base::parity::none };
	asio::serial_port_base::stop_bits      m_stopBits{ asio::serial_port_base::stop_bits::one };
};

} // namespace

ibByteConnection::ibByteConnection(std::unique_ptr<ibByteConnectionState> state) : m_state(std::move(state)) {}

ibByteConnection::~ibByteConnection()
{
	m_state->LetGo();
}

bool ibByteConnection::IsOpen() const { return m_state->IsOpen(); }

void ibByteConnection::Close()
{
	m_state->LetGo();
	m_state->m_in.clear();
	m_state->m_ended = false;
}

ibByteConnectionError ibByteConnection::Write(const std::string& bytes, std::chrono::seconds wait, std::string& error)
{
	ibByteConnectionState& state = *m_state;
	if (!state.IsOpen())
		return ibByteConnectionError::NotOpen;
	state.m_out = bytes;
	auto step = std::make_shared<ibByteConnectionState::ibStep>();
	state.WriteAll(ibByteConnectionState::DoneOf(step));
	const bool inTime = state.Run(step, std::chrono::steady_clock::now() + wait);
	if (inTime && !step->m_error)
		return ibByteConnectionError::None;
	// How much of it the device took nobody knows: the next message would go on from the middle of this one.
	if (inTime)
		error = ibErrorText(step->m_error);
	Close();
	return inTime ? ibByteConnectionError::Lost : ibByteConnectionError::Timeout;
}

ibByteConnectionError ibByteConnection::ReadTo(const std::string& mark, std::string& bytes, std::chrono::seconds wait, std::string& error)
{
	ibByteConnectionState& state = *m_state;
	bytes.clear();
	const auto until = std::chrono::steady_clock::now() + wait;
	for (std::size_t searched = 0;;) {
		const std::size_t at = state.m_in.find(mark, searched);
		if (at != std::string::npos) {
			bytes = state.m_in.substr(0, at);
			state.m_in.erase(0, at + mark.size());
			return ibByteConnectionError::None;
		}
		if (state.m_in.size() > kMaxAnswerBytes) {
			Close();
			return ibByteConnectionError::Unended;
		}
		searched = state.m_in.size() >= mark.size() ? state.m_in.size() - mark.size() + 1 : 0;   // a mark may come in two pieces
		const ibByteConnectionError read = state.Receive(until, error);
		if (read == ibByteConnectionError::None)
			continue;
		if (read == ibByteConnectionError::Closed && !state.m_in.empty()) {
			bytes = std::move(state.m_in);
			state.m_in.clear();
			return ibByteConnectionError::None;
		}
		return read;
	}
}

ibByteConnectionError ibByteConnection::Read(std::size_t length, std::string& bytes, std::chrono::seconds wait, std::string& error)
{
	ibByteConnectionState& state = *m_state;
	bytes.clear();
	const auto until = std::chrono::steady_clock::now() + wait;
	while (state.m_in.size() < std::max<std::size_t>(length, 1)) {
		const ibByteConnectionError read = state.Receive(until, error);
		if (read != ibByteConnectionError::None)
			return read;
	}
	const std::size_t taken = length > 0 ? length : state.m_in.size();
	bytes = state.m_in.substr(0, taken);
	state.m_in.erase(0, taken);
	return ibByteConnectionError::None;
}

ibTcpConnection::ibTcpConnection() : ibByteConnection(std::make_unique<ibTcpState>()) {}

ibByteConnectionError ibTcpConnection::Open(const std::string& host, std::uint16_t port, std::chrono::seconds wait, std::string& error)
{
	Close();
	ibTcpState& state = static_cast<ibTcpState&>(*m_state);
	const auto until = std::chrono::steady_clock::now() + wait;

	asio::ip::tcp::resolver resolver(state.m_io);
	auto found = std::make_shared<ibByteConnectionState::ibStep>();
	auto places = std::make_shared<asio::ip::tcp::resolver::results_type>();
	resolver.async_resolve(host, std::to_string(port),
		[found, places](const std::error_code& resolved, const asio::ip::tcp::resolver::results_type& results) {
			*places = results;
			found->m_error = resolved;
			found->m_done = true;
		});
	if (!state.Run(found, until)) {
		resolver.cancel();
		state.LetGo();
		return ibByteConnectionError::Timeout;
	}
	if (found->m_error) {
		error = ibErrorText(found->m_error);
		return ibByteConnectionError::Opening;
	}

	auto connected = std::make_shared<ibByteConnectionState::ibStep>();
	asio::async_connect(state.m_wire, *places, [connected](const std::error_code& made, const asio::ip::tcp::endpoint&) {
		connected->m_error = made;
		connected->m_done = true;
	});
	if (!state.Run(connected, until)) {
		state.LetGo();
		return ibByteConnectionError::Timeout;
	}
	if (connected->m_error) {
		error = ibErrorText(connected->m_error);
		state.LetGo();
		return ibByteConnectionError::Opening;
	}
	std::error_code ignored;
	state.m_wire.set_option(asio::ip::tcp::no_delay(true), ignored);   // a question is a few bytes, and waits for nothing
	return ibByteConnectionError::None;
}

ibSerialConnection::ibSerialConnection() : ibByteConnection(std::make_unique<ibSerialState>()) {}

ibByteConnectionError ibSerialConnection::Open(const std::string& name, unsigned int baudRate, std::string& error)
{
	Close();
	ibSerialState& state = static_cast<ibSerialState&>(*m_state);
	std::error_code refused;
	state.m_wire.open(name, refused);
	if (!refused) state.m_wire.set_option(asio::serial_port_base::baud_rate(baudRate), refused);
	if (!refused) state.m_wire.set_option(state.m_dataBits, refused);
	if (!refused) state.m_wire.set_option(state.m_parity, refused);
	if (!refused) state.m_wire.set_option(state.m_stopBits, refused);
	if (!refused) state.m_wire.set_option(asio::serial_port_base::flow_control(asio::serial_port_base::flow_control::none), refused);
	if (!refused)
		return ibByteConnectionError::None;
	error = ibErrorText(refused);
	state.LetGo();
	return ibByteConnectionError::Opening;
}

bool ibSerialConnection::SetDataBits(unsigned int bits, std::string& error)
{
	ibSerialState& state = static_cast<ibSerialState&>(*m_state);
	return state.Set(state.m_dataBits, asio::serial_port_base::character_size(bits), error);
}

bool ibSerialConnection::SetParity(ibSerialParity parity, std::string& error)
{
	ibSerialState& state = static_cast<ibSerialState&>(*m_state);
	return state.Set(state.m_parity, asio::serial_port_base::parity(parity == ibSerialParity_Odd ? asio::serial_port_base::parity::odd
		: parity == ibSerialParity_Even ? asio::serial_port_base::parity::even : asio::serial_port_base::parity::none), error);
}

bool ibSerialConnection::SetStopBits(unsigned int bits, std::string& error)
{
	ibSerialState& state = static_cast<ibSerialState&>(*m_state);
	return state.Set(state.m_stopBits, asio::serial_port_base::stop_bits(bits == 2 ? asio::serial_port_base::stop_bits::two
		: asio::serial_port_base::stop_bits::one), error);
}
