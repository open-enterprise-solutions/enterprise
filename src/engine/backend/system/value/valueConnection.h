#ifndef __VALUE_CONNECTION_H__
#define __VALUE_CONNECTION_H__

// ⭐ A DEVICE, SPOKEN TO BY A SCRIPT — a payment terminal or a scale on the network, a scale or a till printer on a serial port:
//
//     terminal = New TCPConnection("192.168.0.50", 2000, 60);
//     terminal.LineSeparator = Chr(0);                      // what this terminal ends a message with
//     terminal.WriteLine(request);
//     answer = terminal.ReadLine();
//     terminal.Close();
//
//     scale = New SerialPort("COM3", 9600, 3);
//     scale.WriteBinaryData(question);
//     weight = scale.ReadBinaryData(8);
//
// The verbs are the text reader's and writer's (valueTextFile.h): a line is written with its separator and read up to it, and the
// other side gone, once what it left is read, is `Undefined`. A device talks in bytes as often as in words, so both go either way.
//
// ⚠ SILENCE RAISES, and the connection stands: a scale nobody has put anything on is asked again. The time allowed is each step's
// - an opening, a write, a read - 30 seconds unless said. The transport is the core's (core/net/byteConnection.h).

#include "backend/compiler/value.h"
#include "backend/system/systemEnum.h"

#include "core/net/byteConnection.h"   // ibSerialParity — an enumeration of the script's

#include <memory>
#include <string>

#pragma region enumeration
#include "backend/compiler/enumUnit.h"

class ibValueEnumSerialParity : public ibValueEnumeration<ibSerialParity> {
public:
	ibValueEnumSerialParity() : ibValueEnumeration() {}

	virtual void CreateEnumeration() override {
		AddEnumeration(ibSerialParity_None, ibT("None"), ibTRANSLATE("No parity"));
		AddEnumeration(ibSerialParity_Odd,  ibT("Odd"),  ibTRANSLATE("Odd"));
		AddEnumeration(ibSerialParity_Even, ibT("Even"), ibTRANSLATE("Even"));
	}
};
#pragma endregion

// THE CONVERSATION, the same over either wire: held by each of the two types, whose members begin with these.
class ibDeviceTalk {
public:

	enum Prop {
		enTimeout,
		enLineSeparator,
		enPropCount,
	};
	enum Func {
		enWrite,
		enWriteLine,
		enWriteBinaryData,
		enReadLine,
		enReadBinaryData,
		enIsOpen,
		enClose,
		enFuncCount,
	};

	// `who` — the type's name, for a refusal.
	explicit ibDeviceTalk(const ibString& who) : m_who(who) {}

	static void BindNames(ibValue::ibMemberTable& helper);
	bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) const;
	bool SetPropVal(const long lPropNum, const ibValue& varPropVal);
	bool CallAsFunc(ibByteConnection& wire, const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams);

	// The constructor's timeout and encoding, at `at` and after it.
	void Init(ibValue** paParams, const long lSizeArray, const long at);
	void SetTimeout(int seconds);
	// Raises unless it is None; `address` — whom it was to.
	void Require(ibByteConnectionError result, const std::string& detail) const;

	ibString m_address;
	int      m_timeout = 30;

private:
	void WriteText(ibByteConnection& wire, const ibString& text) const;
	void WriteBytes(ibByteConnection& wire, const std::string& bytes) const;

	ibString       m_who;
	ibString       m_lineSeparator = ibT("\r\n");
	ibTextEncoding m_encoding = ibTextEncoding_UTF8;
};

void ibValueTcpConnection_BindNames(ibValue::ibMemberTable& helper, const ibValue* ctx);

class BACKEND_API ibValueTcpConnection : public ibValueStaticMembers<&ibValueTcpConnection_BindNames> {
	enum Prop {
		enHost = ibDeviceTalk::enPropCount,
		enPort,
	};
public:

	ibValueTcpConnection();
	virtual ~ibValueTcpConnection();

	virtual bool IsEmpty() const override { return !m_wire.IsOpen(); }

	virtual bool Init() override { return false; }                                   // a connection to nowhere is not one
	virtual bool Init(ibValue** paParams, const long lSizeArray) override;           // New TCPConnection(host, port [, timeout [, encoding]])

	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

private:
	ibTcpConnection m_wire;
	ibDeviceTalk    m_talk;
	ibString        m_host;
	int             m_port = 0;
};

void ibValueSerialPort_BindNames(ibValue::ibMemberTable& helper, const ibValue* ctx);

class BACKEND_API ibValueSerialPort : public ibValueStaticMembers<&ibValueSerialPort_BindNames> {
	enum Prop {
		enName = ibDeviceTalk::enPropCount,
		enBaudRate,
		enDataBits,
		enParity,
		enStopBits,
	};
public:

	ibValueSerialPort();
	virtual ~ibValueSerialPort();

	virtual bool IsEmpty() const override { return !m_wire.IsOpen(); }

	virtual bool Init() override { return false; }
	virtual bool Init(ibValue** paParams, const long lSizeArray) override;           // New SerialPort(name [, baudRate [, timeout [, encoding]]])

	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

private:
	ibSerialConnection m_wire;
	ibDeviceTalk       m_talk;
	ibString           m_name;
	int                m_baudRate = 9600;
	int                m_dataBits = 8;
	ibSerialParity     m_parity = ibSerialParity_None;
	int                m_stopBits = 1;
};

#endif
