#pragma once

#include <functional>
#include <source_location>

namespace Krypton::Core
{
	// Queues work onto the game's main thread (SKSE task interface) and times it.
	// Every Krypton main-thread job goes through here so PerfMonitor can attribute
	// frame hitches to the exact call site (file:line) that queued it.
	void QueueMainTask(std::function<void()> a_fn, std::source_location a_loc = std::source_location::current());
}
