#include "Core/MainTask.h"

#include "Core/PerfMonitor.h"

namespace Krypton::Core
{
	void QueueMainTask(std::function<void()> a_fn, std::source_location a_loc)
	{
		if (!a_fn) {
			return;
		}
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			return;
		}
		// file_name() points at a string literal with static storage, safe to keep.
		const char*         file = a_loc.file_name();
		const std::uint32_t line = a_loc.line();
		tasks->AddTask([fn = std::move(a_fn), file, line]() {
			const auto t0 = PerfMonitor::NowUs();
			try {
				fn();
			} catch (const std::exception& e) {
				logger::error("[MainTask] {}:{} threw: {}", file, line, e.what());
			} catch (...) {
				logger::error("[MainTask] {}:{} threw an unknown exception", file, line);
			}
			PerfMonitor::GetSingleton()->RecordMainTask(file, line, static_cast<std::uint64_t>(PerfMonitor::NowUs() - t0));
		});
	}
}
