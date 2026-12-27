#ifndef __CORE_NET_IO_THREADS_H__
#define __CORE_NET_IO_THREADS_H__

// THE I/O THREADS — what core/net's connections are carried by (httpClient.h, webSocketRelay.h): a process that listens
// on nothing holds its own — the studio's debugger, a thin client's connection — and a server's are its port's
// (ibHttpServer::GetIoThreads). A socket waiting for its peer costs a buffer here, not a thread.
//
// ⚠ THE OWNER LETS ITS CLIENTS GO FIRST. A client's socket is these threads'; one that outlives them is closed on
// nothing. Whoever holds both declares this one before the clients, so it is the last to go.

#include <cstddef>
#include <memory>

#include "core/core.h"

// Asio's context and its threads, kept in core/net (ioThreadsState.h).
struct ibIoThreadsState;

class CORE_API ibIoThreads {
public:

	// `threads` — how many are started at once; none — they are later (Start), a server's once its port is open.
	explicit ibIoThreads(std::size_t threads = 1);
	// Stopped, if they still run.
	~ibIoThreads();

	ibIoThreads(const ibIoThreads&) = delete;
	ibIoThreads& operator=(const ibIoThreads&) = delete;

	void Start(std::size_t threads);
	// The threads joined: what was still waiting on them is let go.
	void Stop();

	// What a socket is made on — for core/net's own files.
	ibIoThreadsState& GetState() const { return *m_state; }

private:

	std::unique_ptr<ibIoThreadsState> m_state;
};

#endif
