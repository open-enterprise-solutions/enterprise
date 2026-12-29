#ifndef __BYTE_CODE_FORMAT_H__
#define __BYTE_CODE_FORMAT_H__

#include <cstdint>

// Whether this engine may run a compiled module.
//
// Written into every AOT blob (byteCodeAOT.cpp) and into the bytecode cache
// key, beside the build-time hash of compiler/ and system/ (byteCodeCache.cpp).
// A row from another number is not found, so the module is compiled again.
//
// Bump it when an opcode is added, removed or renumbered, or when an
// existing instruction changes what it does. Each bump is recorded in
// byteCodeAOT.cpp. tests/test_byteCodeFormat.cpp fails when the opcode
// list in codeDef.h moves and this number does not. That test is the
// second guard: the hash moves by itself when those sources move, and
// this number is what a person sets when the meaning changes.
//
// 37: OPER_CALL_CLOSURE left the opcode list (a lambda takes cells, not frames).
// 38: an operand is two int32, a class id a constant, an instruction's source a number in the blob's table of them.
// 39: OPER_LINQ_WINDOW joined the opcode list (an ordered query's skip / take cut after the order).
// 40: OPER_LINQ_LOCK joined the opcode list (a block's `lock`, before its outermost loop).
// 41: a dynamic class id's layout — metaclass 8 bits, package 24, metaId 32 (a class id is a constant of the blob).
// 42: OPER_SET_TYPE of an assignment stands before its LET and names the variable (m_param3); a bound object is typed;
//     an item of `x in (…)` is OPER_IN.
// 43: an instruction's source is counted from 1, and 0 is none (an instruction of no text).
constexpr std::uint16_t kAOTFormatVersion = 43;

#endif // __BYTE_CODE_FORMAT_H__
