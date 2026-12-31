/*
The MIT License (MIT)
Copyright (c) 2014 Graeme Hill (http://graemehill.ca)
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
*/

#include "guid.h"

#include <cstring>   // std::memcmp — MSVC's headers bring it along, GCC's do not

#ifdef GUID_LIBUUID
// libuuid — the header is <uuid/uuid.h> (package uuid-dev / libuuid-devel). It was written
// as <guid/guid.h>, a path that exists nowhere; nothing caught it because this branch is
// selected only under __WXGTK__, and the GTK build had not been compiled in a long time.
#include <uuid/uuid.h>
#endif

#ifdef GUID_CFUUID
#include <CoreFoundation/CFUUID.h>
#endif

#ifdef GUID_WINDOWS
#include <objbase.h>
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <iomanip>
#include <string_view>

// overload << so that it's easy to convert to a string
std::ostream& operator<<(std::ostream& s, const ibGuid& guid)
{
	std::ios_base::fmtflags f(s.flags()); // politely don't leave the ostream in hex mode
	s << std::hex << std::setfill('0')
		<< std::setw(2) << (int)guid._bytes[0]
		<< std::setw(2) << (int)guid._bytes[1]
		<< std::setw(2) << (int)guid._bytes[2]
		<< std::setw(2) << (int)guid._bytes[3]
		<< "-"
		<< std::setw(2) << (int)guid._bytes[4]
		<< std::setw(2) << (int)guid._bytes[5]
		<< "-"
		<< std::setw(2) << (int)guid._bytes[6]
		<< std::setw(2) << (int)guid._bytes[7]
		<< "-"
		<< std::setw(2) << (int)guid._bytes[8]
		<< std::setw(2) << (int)guid._bytes[9]
		<< "-"
		<< std::setw(2) << (int)guid._bytes[10]
		<< std::setw(2) << (int)guid._bytes[11]
		<< std::setw(2) << (int)guid._bytes[12]
		<< std::setw(2) << (int)guid._bytes[13]
		<< std::setw(2) << (int)guid._bytes[14]
		<< std::setw(2) << (int)guid._bytes[15];
	s.flags(f);
	return s;
}

bool operator<(const ibGuid& lhs, const ibGuid& rhs)
{
	return lhs.bytes() < rhs.bytes();
}

template <typename I>
inline void hex_to_string(ibString& out, I& w, size_t hex_len = sizeof(I) << 1) {
	static const char* digits = "0123456789abcdef";
	for (size_t i = 0, j = (hex_len - 1) * 4; i < hex_len; ++i, j -= 4)
		out += static_cast<ibChar>(digits[(w >> j) & 0x0f]);
}

// convert to string using std::snprintf() and std::string
ibString ibGuid::str() const
{
	ibString out; out.reserve(36);
	hex_to_string(out, _bytes[0]);
	hex_to_string(out, _bytes[1]);
	hex_to_string(out, _bytes[2]);
	hex_to_string(out, _bytes[3]);
	out += ibT('-');
	hex_to_string(out, _bytes[4]);
	hex_to_string(out, _bytes[5]);
	out += ibT('-');
	hex_to_string(out, _bytes[6]);
	hex_to_string(out, _bytes[7]);
	out += ibT('-');
	hex_to_string(out, _bytes[8]);
	hex_to_string(out, _bytes[9]);
	out += ibT('-');
	hex_to_string(out, _bytes[10]);
	hex_to_string(out, _bytes[11]);
	hex_to_string(out, _bytes[12]);
	hex_to_string(out, _bytes[13]);
	hex_to_string(out, _bytes[14]);
	hex_to_string(out, _bytes[15]);
	return out;
}

// conversion operator for ibGuidImpl
ibGuid::operator ibGuidImpl() const noexcept
{
	ibGuidImpl guid;
	guid.m_data1 = _bytes[0] << 24 ^ _bytes[1] << 16 ^ _bytes[2] << 8 ^ _bytes[3];
	guid.m_data2 = _bytes[4] << 8 ^ _bytes[5];
	guid.m_data3 = _bytes[6] << 8 ^ _bytes[7];
	guid.m_data4[0] = (unsigned char)_bytes[8];
	guid.m_data4[1] = (unsigned char)_bytes[9];
	guid.m_data4[2] = (unsigned char)_bytes[10];
	guid.m_data4[3] = (unsigned char)_bytes[11];
	guid.m_data4[4] = (unsigned char)_bytes[12];
	guid.m_data4[5] = (unsigned char)_bytes[13];
	guid.m_data4[6] = (unsigned char)_bytes[14];
	guid.m_data4[7] = (unsigned char)_bytes[15];
	return guid;
}

// create a guid from vector of bytes
ibGuid::ibGuid(const std::array<unsigned char, 16>& bytes) noexcept : _bytes(bytes)
{
}

// create a guid from vector of bytes
ibGuid::ibGuid(const std::array<unsigned char, 16>&& bytes) noexcept : _bytes(std::move(bytes))
{
}

// converts a single hex char to a number (0 - 15)
inline unsigned char hexDigitToChar(char ch)
{
	// 0-9
	if (ch > 47 && ch < 58)
		return ch - 48;

	// a-f
	if (ch > 96 && ch < 103)
		return ch - 87;

	// A-F
	if (ch > 64 && ch < 71)
		return ch - 55;

	return 0;
}

inline bool isValidHexChar(char ch)
{
	// 0-9
	if (ch > 47 && ch < 58)
		return true;

	// a-f
	if (ch > 96 && ch < 103)
		return true;

	// A-F
	if (ch > 64 && ch < 71)
		return true;

	return false;
}

// converts the two hexadecimal characters to an unsigned char (a byte)
inline unsigned char hexPairToChar(char a, char b)
{
	return hexDigitToChar(a) * 16 + hexDigitToChar(b);
}

// create a guid from string
ibGuid::ibGuid(const std::string_view& fromString)
{
	char charOne = '\0';
	char charTwo = '\0';
	bool lookingForFirstChar = true;
	unsigned nextByte = 0;

	for (const char& ch : fromString)
	{
		if (ch == '-')
			continue;

		if (nextByte >= 16 || !isValidHexChar(ch))
		{
			// Invalid string so bail
			zeroify();
			return;
		}

		if (lookingForFirstChar)
		{
			charOne = ch;
			lookingForFirstChar = false;
		}
		else
		{
			charTwo = ch;
			auto byte = hexPairToChar(charOne, charTwo);
			_bytes[nextByte++] = byte;
			lookingForFirstChar = true;
		}
	}

	// if there were fewer than 16 bytes in the string then guid is bad
	if (nextByte < 16)
	{
		zeroify();
		return;
	}
}

// create a guid from string
ibGuid::ibGuid(const ibString& fromString)
{
	if (!parse(fromString, *this))
		zeroify();
}

bool ibGuid::parse(const ibString& text, ibGuid& guid)
{
	std::array<unsigned char, 16> bytes{};
	char charOne = '\0';
	char charTwo = '\0';
	bool lookingForFirstChar = true;
	unsigned nextByte = 0;

	for (const ibChar& ch : text)
	{
		if (ch == '-')
			continue;

		if (nextByte >= 16 || !isValidHexChar(ch))
			return false;

		if (lookingForFirstChar)
		{
			charOne = ch;
			lookingForFirstChar = false;
		}
		else
		{
			charTwo = ch;
			bytes[nextByte++] = hexPairToChar(charOne, charTwo);
			lookingForFirstChar = true;
		}
	}

	// if there were fewer than 16 bytes in the string then guid is bad
	if (nextByte < 16)
		return false;

	guid._bytes = bytes;
	return true;
}

ibGuid::ibGuid(const ibGuidImpl& guid) noexcept
{
	_bytes = {
		(unsigned char)((guid.m_data1 >> 24) & 0xFF),
		(unsigned char)((guid.m_data1 >> 16) & 0xFF),
		(unsigned char)((guid.m_data1 >> 8) & 0xFF),
		(unsigned char)((guid.m_data1) & 0xff),

		(unsigned char)((guid.m_data2 >> 8) & 0xFF),
		(unsigned char)((guid.m_data2) & 0xff),

		(unsigned char)((guid.m_data3 >> 8) & 0xFF),
		(unsigned char)((guid.m_data3) & 0xFF),

		(unsigned char)guid.m_data4[0],
		(unsigned char)guid.m_data4[1],
		(unsigned char)guid.m_data4[2],
		(unsigned char)guid.m_data4[3],
		(unsigned char)guid.m_data4[4],
		(unsigned char)guid.m_data4[5],
		(unsigned char)guid.m_data4[6],
		(unsigned char)guid.m_data4[7]
	};
}

// set all bytes to zero
void ibGuid::zeroify() noexcept
{
	std::fill(_bytes.begin(), _bytes.end(), static_cast<unsigned char>(0));
}

namespace {
// The first eight bytes in the order they weigh; the rest weigh as they lie.
constexpr unsigned char kValueOrder[8] = { 3, 2, 1, 0, 5, 4, 7, 6 };

// Compare two guids by their VALUE order — "is this guid greater or smaller". A GUID's first three fields
// (Data1 / Data2 / Data3) are stored little-endian, so a plain memcmp weighs their LOW byte first and gives a
// meaningless order. Compare byte-wise in the field-normalized (big-endian) sequence [3,2,1,0, 5,4, 7,6, 8..15]
// — the SAME byte order the stored _RRRef reference blob uses (identical field-swap), so an in-memory
// guid/reference sort matches server-side ORDER BY _RRRef. Fast: no copies/allocation, early-out on the first
// differing byte (Data1 usually decides in the first compare); the fixed Data4 tail rides one memcmp.
inline int guidValueCompare(const std::array<unsigned char, 16>& x, const std::array<unsigned char, 16>& y)
{
	for (int i = 0; i < 8; ++i) {
		const unsigned char a = x[kValueOrder[i]], b = y[kValueOrder[i]];
		if (a != b) return a < b ? -1 : 1;
	}
	return std::memcmp(&x[8], &y[8], 8);   // Data4 (node) is already in byte order
}
}

bool ibGuid::operator > (const ibGuid& other) const noexcept
{
	return guidValueCompare(_bytes, other._bytes) > 0;
}

bool ibGuid::operator >= (const ibGuid& other) const noexcept
{
	return guidValueCompare(_bytes, other._bytes) >= 0;
}

bool ibGuid::operator < (const ibGuid& other) const noexcept
{
	return guidValueCompare(_bytes, other._bytes) < 0;
}

bool ibGuid::operator <= (const ibGuid& other) const noexcept
{
	return guidValueCompare(_bytes, other._bytes) <= 0;
}

// member swap function
void ibGuid::swap(ibGuid& other) noexcept
{
	_bytes.swap(other._bytes);
}

// Platform entropy source. Each body builds the canonical big-endian byte array. ibGuid stays a primitive: it mints
// guids, it does not know metaIds — a reference key is a pure guid, its type is the _RTRef column.

#ifdef GUID_LIBUUID
// linux (libuuid); works anywhere libuuid is available
static std::array<unsigned char, 16> RandomGuid()
{
	std::array<unsigned char, 16> data;
	static_assert(std::is_same_v<unsigned char[16], uuid_t>, "Wrong type!");
	uuid_generate(data.data());
	return data;
}
#endif

#ifdef GUID_CFUUID
// mac / ios
static std::array<unsigned char, 16> RandomGuid()
{
	auto newId = CFUUIDCreate(nullptr);
	auto bytes = CFUUIDGetUUIDBytes(newId);
	CFRelease(newId);

	return
	{ {
		bytes.byte0,
		bytes.byte1,
		bytes.byte2,
		bytes.byte3,
		bytes.byte4,
		bytes.byte5,
		bytes.byte6,
		bytes.byte7,
		bytes.byte8,
		bytes.byte9,
		bytes.byte10,
		bytes.byte11,
		bytes.byte12,
		bytes.byte13,
		bytes.byte14,
		bytes.byte15
	} };
}
#endif

#ifdef GUID_WINDOWS
// windows
static std::array<unsigned char, 16> RandomGuid()
{
	GUID newId = { 0 };
	::UuidCreate(&newId);

	return
	{
		(unsigned char)((newId.Data1 >> 24) & 0xFF),
		(unsigned char)((newId.Data1 >> 16) & 0xFF),
		(unsigned char)((newId.Data1 >> 8) & 0xFF),
		(unsigned char)((newId.Data1) & 0xff),

		(unsigned char)((newId.Data2 >> 8) & 0xFF),
		(unsigned char)((newId.Data2) & 0xff),

		(unsigned char)((newId.Data3 >> 8) & 0xFF),
		(unsigned char)((newId.Data3) & 0xFF),

		(unsigned char)newId.Data4[0],
		(unsigned char)newId.Data4[1],
		(unsigned char)newId.Data4[2],
		(unsigned char)newId.Data4[3],
		(unsigned char)newId.Data4[4],
		(unsigned char)newId.Data4[5],
		(unsigned char)newId.Data4[6],
		(unsigned char)newId.Data4[7]
	};
}
#endif

// newGuid returns the STORAGE form (ibGuidImpl), the field-swap in operator ibGuidImpl: it flows implicitly into an ibGuid.
//
// ⭐ GUID_TIME_BASED — ONE AFTER ANOTHER IN THE ORDER THEY WERE MADE, by the order guids are compared and stored in
// (kValueOrder). It is the key of a new object: documents of one kind entered at one second stand by their keys, and a random
// key made which of them came first a matter of luck — two receipts, both dated the start of the day, were taken in either
// order (2026-12-31). The milliseconds since 1970 lead, then a number that parts those of one millisecond:
// each is above the last this process made, whatever the clock does. The rest is random, as in any other. (Version 8 of
// RFC 9562 — a layout of one's own: the time does not lie in it as text would show it.)
ibGuidImpl ibGuid::newGuid(short version)
{
	std::array<unsigned char, 16> bytes = RandomGuid();
	if (version == GUID_TIME_BASED) {
		static std::atomic<std::uint64_t> s_last{ 0 };
		const std::uint64_t now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch()).count()) << 12;
		std::uint64_t last = s_last.load(std::memory_order_relaxed), made;
		do {
			made = now > last ? now : last + 1;
		} while (!s_last.compare_exchange_weak(last, made, std::memory_order_relaxed));

		for (int i = 0; i < 6; ++i)
			bytes[kValueOrder[i]] = static_cast<unsigned char>(made >> (52 - 8 * i));
		bytes[kValueOrder[6]] = static_cast<unsigned char>(made >> 4);
		bytes[kValueOrder[7]] = static_cast<unsigned char>(0x80 | (made & 0x0F));   // the version's four bits above the last of the number
	}
	return ibGuid{ std::move(bytes) };
}

#ifdef GUID_WINDOWS
#pragma comment( lib, "rpcrt4.lib" )
#endif