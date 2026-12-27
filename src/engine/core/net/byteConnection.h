#ifndef __CORE_NET_BYTE_CONNECTION_H__
#define __CORE_NET_BYTE_CONNECTION_H__

// BYTES TO A DEVICE AND BACK — a payment terminal or a network scale over TCP, a scale or a till printer on a serial port. The wire is
// one or the other and the conversation is the same: something is written, and an answer read up to its mark or by its length.
// The caller's thread waits for each step within the time it allows, as the mail client's does (smtpClient.h).

#include "core/core.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

enum class ibByteConnectionError {
	None,
	Opening,    // the host is not found, nothing listens on the port, or no such port on this computer — its words in `error`
	Timeout,    // nobody answered within the time allowed
	Closed,     // the other side closed it, and there is nothing more to read
	Lost,       // the connection broke — its words in `error`
	Unended,    // an answer longer than any of them, its mark not met
	NotOpen,    // never opened, or closed
};

// How a serial port checks its bytes.
enum ibSerialParity {
	ibSerialParity_None,
	ibSerialParity_Odd,
	ibSerialParity_Even,
};

// The wire, its reads and its waits — Asio's, kept in the core (byteConnection.cpp).
struct ibByteConnectionState;

class CORE_API ibByteConnection {
public:

	virtual ~ibByteConnection();
	ibByteConnection(const ibByteConnection&) = delete;
	ibByteConnection& operator=(const ibByteConnection&) = delete;

	bool IsOpen() const;
	void Close();

	// All of `bytes`.
	ibByteConnectionError Write(const std::string& bytes, std::chrono::seconds wait, std::string& error);
	// What stands before `mark`; the mark is taken and not given. The other side gone, what it left is given, and then Closed.
	ibByteConnectionError ReadTo(const std::string& mark, std::string& bytes, std::chrono::seconds wait, std::string& error);
	// `length` bytes; 0 — what has come, one at least.
	ibByteConnectionError Read(std::size_t length, std::string& bytes, std::chrono::seconds wait, std::string& error);

protected:

	explicit ibByteConnection(std::unique_ptr<ibByteConnectionState> state);

	std::unique_ptr<ibByteConnectionState> m_state;
};

// A device on the network, by its host and port.
class CORE_API ibTcpConnection : public ibByteConnection {
public:

	ibTcpConnection();

	ibByteConnectionError Open(const std::string& host, std::uint16_t port, std::chrono::seconds wait, std::string& error);
};

// A device on a port of this computer: "COM3", "/dev/ttyUSB0". Eight data bits, no parity, one stop bit, until said otherwise —
// before it is opened or while it is open.
class CORE_API ibSerialConnection : public ibByteConnection {
public:

	ibSerialConnection();

	ibByteConnectionError Open(const std::string& name, unsigned int baudRate, std::string& error);

	// False where the port does not take it: its words in `error`.
	bool SetDataBits(unsigned int bits, std::string& error);
	bool SetParity(ibSerialParity parity, std::string& error);
	bool SetStopBits(unsigned int bits, std::string& error);
};

#endif
