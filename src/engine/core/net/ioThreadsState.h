#ifndef __CORE_NET_IO_THREADS_STATE_H__
#define __CORE_NET_IO_THREADS_STATE_H__

// ASIO'S SIDE OF THE I/O THREADS (ioThreads.h) — for the files of core/net alone: a socket is made on its context.
// Whoever holds the threads hands on the threads, and knows nothing of Asio.

#include <optional>
#include <thread>
#include <vector>

#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>

#include "ioThreads.h"

struct ibIoThreadsState {
	asio::io_context                                                         m_io;
	std::optional<asio::executor_work_guard<asio::io_context::executor_type>> m_work;   // the context runs with nothing queued
	std::vector<std::thread>                                                 m_threads;
};

#endif
