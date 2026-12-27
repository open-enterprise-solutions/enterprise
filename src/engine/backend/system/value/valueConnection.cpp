#include "valueConnection.h"

#include "backend/backend_exception.h"
#include "backend/system/value/valueBinaryData.h"   // ibValueBinaryData — bytes, given and taken
#include "backend/system/value/valueTextFile.h"     // ibTextEncodingAt, ibCodePageOf — a text's bytes

#include <chrono>

namespace {

const int kMaxTimeout = 24 * 60 * 60;   // a day, as HTTPConnection's

// Whether an argument was given - asked of its type: a zero is an empty number, not a gap.
bool Given(ibValue** paParams, const long lSizeArray, const long at)
{
	return lSizeArray > at && paParams[at]->GetType() != ibValueTypes::TYPE_EMPTY;
}

std::string BytesOf(const ibMemoryBuffer& buffer)
{
	return std::string(static_cast<const char*>(buffer.GetData()), buffer.GetDataLen());
}

} // namespace

void ibDeviceTalk::BindNames(ibValue::ibMemberTable& helper)
{
	helper.AppendProp(ibT("Timeout"), true, true, ibNOT_FOUND);
	helper.AppendProp(ibT("LineSeparator"), true, true, ibNOT_FOUND);

	helper.AppendFunc(ibT("Write"), 1, ibT("Write(text : string)"));
	helper.AppendFunc(ibT("WriteLine"), 1, ibT("WriteLine(text : string)"));
	helper.AppendFunc(ibT("WriteBinaryData"), 1, ibT("WriteBinaryData(data : BinaryData)"));
	helper.AppendFunc(ibT("ReadLine"), ibT("ReadLine()"));
	helper.AppendFunc(ibT("ReadBinaryData"), 1, ibT("ReadBinaryData(length : number)"));
	helper.AppendFunc(ibT("IsOpen"), ibT("IsOpen()"));
	helper.AppendFunc(ibT("Close"), ibT("Close()"));
}

void ibDeviceTalk::Init(ibValue** paParams, const long lSizeArray, const long at)
{
	if (Given(paParams, lSizeArray, at))
		SetTimeout(static_cast<int>(paParams[at]->GetInteger()));
	m_encoding = ibTextEncodingAt(paParams, lSizeArray, at + 1);
}

void ibDeviceTalk::SetTimeout(int seconds)
{
	if (seconds < 1 || seconds > kMaxTimeout)
		ibBackendRuntimeException::Error(_("%s: the time allowed is 1 to %d seconds, and %d was given"), m_who, kMaxTimeout, seconds);
	m_timeout = seconds;
}

void ibDeviceTalk::Require(ibByteConnectionError result, const std::string& detail) const
{
	const ibString said = ibString::FromUTF8(detail);
	switch (result) {
	case ibByteConnectionError::None:
		return;
	case ibByteConnectionError::Opening:
		ibBackendRuntimeException::Error(_("%s: %s was not opened: %s"), m_who, m_address, said);
	case ibByteConnectionError::Timeout:
		ibBackendRuntimeException::Error(_("%s: %s did not answer within the %d s allowed"), m_who, m_address, m_timeout);
	case ibByteConnectionError::Closed:
		ibBackendRuntimeException::Error(_("%s: %s closed the connection"), m_who, m_address);
	case ibByteConnectionError::Lost:
		ibBackendRuntimeException::Error(_("%s: the connection with %s was lost: %s"), m_who, m_address, said);
	case ibByteConnectionError::Unended:
		ibBackendRuntimeException::Error(_("%s: %s writes on and its answer does not end - is LineSeparator what it ends one with?"), m_who, m_address);
	case ibByteConnectionError::NotOpen:
		ibBackendRuntimeException::Error(_("%s: the connection with %s is closed"), m_who, m_address);
	}
}

bool ibDeviceTalk::GetPropVal(const long lPropNum, ibValue& pvarPropVal) const
{
	switch (lPropNum) {
	case enTimeout:
		pvarPropVal = m_timeout;
		return true;
	case enLineSeparator:
		pvarPropVal = m_lineSeparator;
		return true;
	}
	return false;
}

bool ibDeviceTalk::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	switch (lPropNum) {
	case enTimeout:
		SetTimeout(static_cast<int>(varPropVal.GetInteger()));
		return true;
	case enLineSeparator:
		if (varPropVal.GetString().IsEmpty())
			ibBackendRuntimeException::Error(_("%s: a line ends with something - LineSeparator cannot be empty"), m_who);
		m_lineSeparator = varPropVal.GetString();
		return true;
	}
	return false;
}

void ibDeviceTalk::WriteBytes(ibByteConnection& wire, const std::string& bytes) const
{
	std::string detail;
	Require(wire.Write(bytes, std::chrono::seconds(m_timeout), detail), detail);
}

void ibDeviceTalk::WriteText(ibByteConnection& wire, const ibString& text) const
{
	ibMemoryBuffer bytes;
	ibCodePageOf(m_encoding).Encode(text, m_who, bytes);
	WriteBytes(wire, BytesOf(bytes));
}

bool ibDeviceTalk::CallAsFunc(ibByteConnection& wire, const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams)
{
	switch (lMethodNum) {
	case enWrite:
		WriteText(wire, paParams[0]->GetString());
		return true;
	case enWriteLine:
		WriteText(wire, paParams[0]->GetString() + m_lineSeparator);
		return true;
	case enWriteBinaryData: {
		const ibValueBinaryData* const data = CastValue<ibValueBinaryData>(*paParams[0]);
		if (data == nullptr)
			ibBackendRuntimeException::Error(_("%s: WriteBinaryData takes a BinaryData - Write and WriteLine take a string"), m_who);
		WriteBytes(wire, BytesOf(data->GetBuffer()));
		return true;
	}
	case enReadLine: {
		const ibCodePage page = ibCodePageOf(m_encoding);
		ibMemoryBuffer mark;
		page.Encode(m_lineSeparator, m_who, mark);
		std::string line, detail;
		const ibByteConnectionError result = wire.ReadTo(BytesOf(mark), line, std::chrono::seconds(m_timeout), detail);
		if (result == ibByteConnectionError::Closed)
			return true;   // the other side is gone, and what it left is read: Undefined, as the end of a file is
		Require(result, detail);
		ibMemoryBuffer bytes;
		bytes.AppendData(line.data(), line.size());
		ibString text;
		if (!page.Decode(bytes, text))
			ibBackendRuntimeException::Error(_("%s: what %s answered is no text in the encoding given - ReadBinaryData takes it as it is"), m_who, m_address);
		pvarRetValue = text;
		return true;
	}
	case enReadBinaryData: {
		const long long length = paParams[0]->GetType() != ibValueTypes::TYPE_EMPTY ? paParams[0]->GetInteger() : 0;
		if (length < 0)
			ibBackendRuntimeException::Error(_("%s: a length is a number of bytes, and %s was given"), m_who, paParams[0]->GetString());
		std::string bytes, detail;
		const ibByteConnectionError result = wire.Read(static_cast<std::size_t>(length), bytes, std::chrono::seconds(m_timeout), detail);
		if (result == ibByteConnectionError::Closed)
			return true;
		Require(result, detail);
		const ibValuePtr<ibValueBinaryData> data(new ibValueBinaryData(bytes.data(), bytes.size()));
		pvarRetValue = data;
		return true;
	}
	case enIsOpen:
		pvarRetValue = wire.IsOpen();
		return true;
	case enClose:
		wire.Close();
		return true;
	}
	return false;
}

//////////////////////////////////////////////////////////////////////
// TCPConnection
//////////////////////////////////////////////////////////////////////

void ibValueTcpConnection_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendConstructor(2, ibT("TCPConnection(host : string, port : number)"));
	helper.AppendConstructor(3, ibT("TCPConnection(host : string, port : number, timeout : number)"));
	helper.AppendConstructor(4, ibT("TCPConnection(host : string, port : number, timeout : number, encoding : TextEncoding | string)"));

	ibDeviceTalk::BindNames(helper);
	helper.AppendProp(ibT("Host"), true, false, ibNOT_FOUND);
	helper.AppendProp(ibT("Port"), true, false, ibNOT_FOUND);
}

ibValueTcpConnection::ibValueTcpConnection()
	: ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true), m_talk(ibT("TCPConnection"))
{
}

ibValueTcpConnection::~ibValueTcpConnection() {}

bool ibValueTcpConnection::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray < 2)
		return false;
	m_host = paParams[0]->GetString();
	m_port = static_cast<int>(paParams[1]->GetInteger());
	if (m_host.IsEmpty())
		ibBackendRuntimeException::Error(_("TCPConnection: a host is a name or an address - '192.168.0.50' - and none was given"));
	if (m_port < 1 || m_port > 65535)
		ibBackendRuntimeException::Error(_("TCPConnection: the port is 1 to 65535, and %d was given"), m_port);
	m_talk.Init(paParams, lSizeArray, 2);
	m_talk.m_address = ibString::Format(ibT("%s:%d"), m_host, m_port);

	std::string detail;
	m_talk.Require(m_wire.Open(m_host.ToUtf8(), static_cast<std::uint16_t>(m_port), std::chrono::seconds(m_talk.m_timeout), detail), detail);
	return true;
}

bool ibValueTcpConnection::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum) {
	case enHost:
		pvarPropVal = m_host;
		return true;
	case enPort:
		pvarPropVal = m_port;
		return true;
	}
	return m_talk.GetPropVal(lPropNum, pvarPropVal);
}

bool ibValueTcpConnection::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	return m_talk.SetPropVal(lPropNum, varPropVal);
}

bool ibValueTcpConnection::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long /*lSizeArray*/)
{
	return m_talk.CallAsFunc(m_wire, lMethodNum, pvarRetValue, paParams);
}

//////////////////////////////////////////////////////////////////////
// SerialPort
//////////////////////////////////////////////////////////////////////

void ibValueSerialPort_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendConstructor(1, ibT("SerialPort(name : string)"));
	helper.AppendConstructor(2, ibT("SerialPort(name : string, baudRate : number)"));
	helper.AppendConstructor(3, ibT("SerialPort(name : string, baudRate : number, timeout : number)"));
	helper.AppendConstructor(4, ibT("SerialPort(name : string, baudRate : number, timeout : number, encoding : TextEncoding | string)"));

	ibDeviceTalk::BindNames(helper);
	helper.AppendProp(ibT("Name"), true, false, ibNOT_FOUND);
	helper.AppendProp(ibT("BaudRate"), true, false, ibNOT_FOUND);
	helper.AppendProp(ibT("DataBits"), true, true, ibNOT_FOUND);
	helper.AppendProp(ibT("Parity"), true, true, ibNOT_FOUND);
	helper.AppendProp(ibT("StopBits"), true, true, ibNOT_FOUND);
}

ibValueSerialPort::ibValueSerialPort()
	: ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true), m_talk(ibT("SerialPort"))
{
}

ibValueSerialPort::~ibValueSerialPort() {}

bool ibValueSerialPort::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray < 1)
		return false;
	m_name = paParams[0]->GetString();
	if (m_name.IsEmpty())
		ibBackendRuntimeException::Error(_("SerialPort: a port has a name - 'COM3', '/dev/ttyUSB0' - and none was given"));
	if (Given(paParams, lSizeArray, 1))
		m_baudRate = static_cast<int>(paParams[1]->GetInteger());
	if (m_baudRate < 1)
		ibBackendRuntimeException::Error(_("SerialPort: the speed is a number of bits a second, and %d was given"), m_baudRate);
	m_talk.Init(paParams, lSizeArray, 2);
	m_talk.m_address = m_name;

	std::string detail;
	m_talk.Require(m_wire.Open(m_name.ToUtf8(), static_cast<unsigned int>(m_baudRate), detail), detail);
	return true;
}

bool ibValueSerialPort::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum) {
	case enName:
		pvarPropVal = m_name;
		return true;
	case enBaudRate:
		pvarPropVal = m_baudRate;
		return true;
	case enDataBits:
		pvarPropVal = m_dataBits;
		return true;
	case enParity:
		pvarPropVal = ibValue::CreateEnumObject<ibValueEnumSerialParity>(m_parity);
		return true;
	case enStopBits:
		pvarPropVal = m_stopBits;
		return true;
	}
	return m_talk.GetPropVal(lPropNum, pvarPropVal);
}

bool ibValueSerialPort::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	std::string detail;
	switch (lPropNum) {
	case enDataBits: {
		const int bits = static_cast<int>(varPropVal.GetInteger());
		if (bits < 5 || bits > 8)
			ibBackendRuntimeException::Error(_("SerialPort: a byte is 5 to 8 bits, and %d was given"), bits);
		if (!m_wire.SetDataBits(static_cast<unsigned int>(bits), detail))
			break;
		m_dataBits = bits;
		return true;
	}
	case enParity: {
		const ibSerialParity parity = varPropVal.ConvertToEnumValue<ibSerialParity>();
		if (!m_wire.SetParity(parity, detail))
			break;
		m_parity = parity;
		return true;
	}
	case enStopBits: {
		const int bits = static_cast<int>(varPropVal.GetInteger());
		if (bits != 1 && bits != 2)
			ibBackendRuntimeException::Error(_("SerialPort: there is one stop bit or two, and %d was given"), bits);
		if (!m_wire.SetStopBits(static_cast<unsigned int>(bits), detail))
			break;
		m_stopBits = bits;
		return true;
	}
	default:
		return m_talk.SetPropVal(lPropNum, varPropVal);
	}
	ibBackendRuntimeException::Error(_("SerialPort: %s does not take it: %s"), m_name, ibString::FromUTF8(detail));
	return false;
}

bool ibValueSerialPort::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long /*lSizeArray*/)
{
	return m_talk.CallAsFunc(m_wire, lMethodNum, pvarRetValue, paParams);
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueTcpConnection, "TCPConnection", value_to_clsid("VL_TCPC"));
VALUE_TYPE_REGISTER(ibValueSerialPort, "SerialPort", value_to_clsid("VL_SERP"));
ENUM_TYPE_REGISTER(ibValueEnumSerialParity, "SerialParity", enum_to_clsid("EN_SRPR"));
