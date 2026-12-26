#ifndef __CLIENT_OUTLINE_H__
#define __CLIENT_OUTLINE_H__

// THE OUTLINE — a frame read as a person reads the window: a line a control, with the id an event names it by, what
// it is called, what it shows and what it is not (hidden, off, read-only); a table's columns and rows, a sheet's text.
// For whoever reads a frame rather than draws it (an assistant): the frame itself says everything the controls were
// saved with, two hundred kilobytes of it for a start page, and what the window shows is a few of them.
//
// ⚠ READ BY THE PROTOCOL AND NOTHING ELSE, as any client reads it: the frame as a packet carries it, its types named in
// `types` (ibRpcNameTypes), the words protocol.h's. No control of the server's is known here.

#include <functional>
#include <optional>

#include "core/fstring.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode — what a frame is

#include "frmserver/frmserver.h"

// WHAT THE FRAME LEAVES TO BE READ APART — a list's rows, a sheet: `params` as the protocol's `fetch` takes them, less the
// client. None given — such a table and such a sheet are said to be left out.
using ibClientFrameFetcher = std::function<bool(const ibDataNode& params, ibDataNode& fetched)>;

FRMSERVER_API ibString ibClientFrameOutline(const ibDataNode& frame, const ibClientFrameFetcher& fetcher = ibClientFrameFetcher());

// …and WHAT CAN BE DONE IN IT — the events each kind of control on it takes, a line a kind, by their words
// (ibProtocol::ibEvent::KindName): who reads the window for the first time knows from it how to press.
FRMSERVER_API ibString ibClientFrameCalls(const ibDataNode& frame);

// …and one control of it, whole: by its id, in the form of that key — a start page holds several, and their ids meet —
// or in the first form that has it.
FRMSERVER_API std::optional<ibDataNode> ibClientFrameFindControl(const ibDataNode& frame, const ibString& formKey, std::int64_t controlId);

#endif
