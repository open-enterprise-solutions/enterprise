#ifndef _CORE_MEMORY_COMPRESSION_H__
#define _CORE_MEMORY_COMPRESSION_H__

#include "core/core.h"

#include <cstddef>
#include <string>

class ibMemoryBuffer;

// BYTES PACKED IN ZLIB'S FORM (RFC 1950: a header, the deflated bytes, a checksum) — what a stored blob is kept in.
// A WebSocket message's raw deflate is another form, and another pair (ibDeflate / ibInflate, net/webSocketFrame.h) -
// made in this file's .cpp, by the same two loops over zlib.
//
// Each APPENDS to what it is given, so a caller writes its own header first. Inflate is false for bytes that are not
// a whole zlib stream — corrupt, cut short — and then what it appended is not a value.
//
// Tight — what is stored: a database charges per segment, and tight output saves segments too. Fast — what is kept in memory
// and unpacked soon: several times quicker to make, a fifth larger.
enum class ibDeflateLevel { Tight, Fast };
CORE_API bool ibZlibDeflate(const void* data, std::size_t size, ibMemoryBuffer& packed, ibDeflateLevel level = ibDeflateLevel::Tight);
CORE_API bool ibZlibInflate(const void* data, std::size_t size, ibMemoryBuffer& bytes);

// …and in gzip's form (RFC 1952): what a browser takes a file in (httpServer.cpp). `packed` holds nothing else.
CORE_API bool ibGzipDeflate(const std::string& bytes, std::string& packed);

#endif // _CORE_MEMORY_COMPRESSION_H__
