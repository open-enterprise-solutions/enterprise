#include "ioThreads.h"
#include "ioThreadsState.h"

ibIoThreads::ibIoThreads(std::size_t threads) :
	m_state(std::make_unique<ibIoThreadsState>())
{
	if (threads != 0)
		Start(threads);
}

ibIoThreads::~ibIoThreads()
{
	Stop();
}

void ibIoThreads::Start(std::size_t threads)
{
	ibIoThreadsState& state = *m_state;
	state.m_work.emplace(asio::make_work_guard(state.m_io));
	for (std::size_t i = 0; i < threads; ++i) {
		state.m_threads.emplace_back([&state]() {
			// A handler that throws is not the end of the threads that carry every connection.
			for (;;) {
				try {
					state.m_io.run();
					return;
				}
				catch (...) {
				}
			}
		});
	}
}

void ibIoThreads::Stop()
{
	ibIoThreadsState& state = *m_state;
	state.m_work.reset();
	state.m_io.stop();
	for (std::thread& thread : state.m_threads)
		thread.join();
	state.m_threads.clear();
}
