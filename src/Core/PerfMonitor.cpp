#include "Core/PerfMonitor.h"

namespace Krypton::Core
{
	namespace
	{
		constexpr std::int64_t  kHitchGapUs = 250'000;        // a frame took longer than 250 ms
		constexpr std::int64_t  kSuspendGapUs = 30'000'000;   // no frames for 30 s: minimized / paused
		constexpr std::uint64_t kSlowTaskUs = 30'000;         // one Krypton main-thread task > 30 ms
		constexpr std::uint64_t kSlowMainHookUs = 30'000;     // one hook call on the main thread > 30 ms
		constexpr std::uint64_t kSlowWorkerHookUs = 250'000;  // one hook call on a worker thread > 250 ms
		constexpr std::int64_t  kSummaryPeriodUs = 60'000'000;
		constexpr std::int64_t  kExtSummaryPeriodUs = 60'000'000;
		constexpr std::uint32_t kExtDetailedHitches = 5;

		std::string_view BaseName(const char* a_path) noexcept
		{
			if (!a_path) return "?";
			std::string_view s(a_path);
			const auto       pos = s.find_last_of("\\/");
			return pos == std::string_view::npos ? s : s.substr(pos + 1);
		}

		void UpdateMax(std::atomic<std::uint64_t>& a_max, std::uint64_t a_val) noexcept
		{
			auto cur = a_max.load(std::memory_order_relaxed);
			while (a_val > cur && !a_max.compare_exchange_weak(cur, a_val, std::memory_order_relaxed)) {
			}
		}

		bool IsLoadingOrMainMenu()
		{
			auto* ui = RE::UI::GetSingleton();
			return !ui || ui->IsMenuOpen(RE::MainMenu::MENU_NAME) || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		}

		double Ms(std::uint64_t a_us) noexcept { return static_cast<double>(a_us) / 1000.0; }
	}

	PerfMonitor* PerfMonitor::GetSingleton()
	{
		static PerfMonitor instance;
		return &instance;
	}

	std::int64_t PerfMonitor::NowUs() noexcept
	{
		return std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	const char* PerfMonitor::HookName(Hook a_hook) noexcept
	{
		switch (a_hook) {
		case Hook::Load3D: return "Load3D";
		case Hook::InitItemImpl: return "InitItemImpl";
		case Hook::InputQueue: return "Input";
		case Hook::Overlay: return "Overlay";
		default: return "?";
		}
	}

	bool PerfMonitor::IsMainThread() const noexcept
	{
		const auto id = mainThreadId_.load(std::memory_order_relaxed);
		return id != 0 && id == ::GetCurrentThreadId();
	}

	void PerfMonitor::RecordMainTask(const char* a_file, std::uint32_t a_line, std::uint64_t a_us) noexcept
	{
		winTaskUs_.fetch_add(a_us, std::memory_order_relaxed);
		winTaskCount_.fetch_add(1, std::memory_order_relaxed);
		try {
			std::scoped_lock lk(taskMutex_);
			bool merged = false;
			for (auto& t : frameTasks_) {
				if (t.line == a_line && t.file == a_file) {
					t.us += a_us;
					++t.count;
					merged = true;
					break;
				}
			}
			if (!merged && frameTasks_.size() < 64) {
				frameTasks_.push_back({ a_file, a_line, a_us, 1 });
			}
			hasFrameTasks_.store(true, std::memory_order_release);
		} catch (...) {
		}
		if (a_us >= kSlowTaskUs) {
			logger::warn("[PerfMonitor] Slow Krypton main-thread task {}:{} took {:.1f} ms",
				BaseName(a_file), a_line, Ms(a_us));
		}
	}

	void PerfMonitor::RecordHook(Hook a_hook, std::uint64_t a_us, RE::FormID a_formID) noexcept
	{
		const auto idx = static_cast<std::size_t>(a_hook);
		if (idx >= kHookCount) return;
		auto&      c = hooks_[idx];
		const bool main = IsMainThread();
		if (main) {
			c.frameMainUs.fetch_add(a_us, std::memory_order_relaxed);
			c.frameMainCalls.fetch_add(1, std::memory_order_relaxed);
			c.winMainUs.fetch_add(a_us, std::memory_order_relaxed);
		} else {
			c.winWorkerUs.fetch_add(a_us, std::memory_order_relaxed);
		}
		c.winCalls.fetch_add(1, std::memory_order_relaxed);
		UpdateMax(c.winMaxUs, a_us);

		if (a_hook == Hook::Overlay) return;  // overlay cost is reported per hitch / summary
		if ((main && a_us >= kSlowMainHookUs) || (!main && a_us >= kSlowWorkerHookUs)) {
			try {
				logger::warn("[PerfMonitor] Slow {} hook on {} thread: {:.1f} ms{}",
					HookName(a_hook), main ? "main" : "worker", Ms(a_us),
					a_formID ? std::format(" (Ref 0x{:08X})", a_formID) : std::string{});
			} catch (...) {
			}
		}
	}

	void PerfMonitor::OnFrame() noexcept
	{
		if (mainThreadId_.load(std::memory_order_relaxed) == 0) {
			mainThreadId_.store(::GetCurrentThreadId(), std::memory_order_relaxed);
		}

		const auto now = NowUs();
		const auto prev = lastFrameUs_.exchange(now, std::memory_order_relaxed);
		const auto gap = prev != 0 ? now - prev : 0;
		++winFrames_;

		std::vector<TaskStat> tasks;
		if (hasFrameTasks_.load(std::memory_order_acquire)) {
			try {
				std::scoped_lock lk(taskMutex_);
				tasks.swap(frameTasks_);
				hasFrameTasks_.store(false, std::memory_order_relaxed);
			} catch (...) {
			}
		}
		std::array<std::uint64_t, kHookCount> hookUs{};
		std::array<std::uint32_t, kHookCount> hookCalls{};
		for (std::size_t i = 0; i < kHookCount; ++i) {
			hookUs[i] = hooks_[i].frameMainUs.exchange(0, std::memory_order_relaxed);
			hookCalls[i] = hooks_[i].frameMainCalls.exchange(0, std::memory_order_relaxed);
		}

		try {
			if (gap > kHitchGapUs) {
				ReportHitch(gap, tasks, hookUs, hookCalls);
			}
			MaybeLogSummary(now);
		} catch (...) {
		}
	}

	void PerfMonitor::ReportHitch(std::int64_t a_gapUs, std::vector<TaskStat>& a_tasks,
		const std::array<std::uint64_t, kHookCount>& a_hookUs,
		const std::array<std::uint32_t, kHookCount>& a_hookCalls)
	{
		if (IsLoadingOrMainMenu()) {
			return;  // loading screens legitimately stall frames
		}
		const auto   now = NowUs();
		const double gapMs = static_cast<double>(a_gapUs) / 1000.0;
		if (a_gapUs > kSuspendGapUs) {
			logger::info("[PerfMonitor] No frames for {:.0f} s (game minimized, paused or suspended) - not counted as a hitch.", gapMs / 1000.0);
			return;
		}

		std::uint64_t taskUs = 0;
		for (const auto& t : a_tasks) taskUs += t.us;
		std::uint64_t hookUs = 0;
		for (const auto us : a_hookUs) hookUs += us;
		const double oursMs = Ms(taskUs + hookUs);
		const bool   ours = oursMs >= gapMs * 0.25;

		// Hitches Krypton did not cause are aggregated: a few are logged in full, then
		// one summary line per minute (count, average, period).
		if (!ours) {
			if (extHitchCount_ == 0) extHitchFirstUs_ = now;
			if (extHitchPrevUs_ != 0 && now - extHitchPrevUs_ < kExtSummaryPeriodUs) {
				extHitchIntervalSumMs_ += static_cast<double>(now - extHitchPrevUs_) / 1000.0;
				++extHitchIntervals_;
			}
			extHitchPrevUs_ = now;
			++extHitchCount_;
			extHitchSumMs_ += gapMs;
			extHitchMaxMs_ = (std::max)(extHitchMaxMs_, gapMs);
			if (now - extHitchFirstUs_ >= kExtSummaryPeriodUs) {
				const double avgInterval = extHitchIntervals_ ? extHitchIntervalSumMs_ / extHitchIntervals_ / 1000.0 : 0.0;
				logger::warn(
					"[PerfMonitor] {} hitches in the last {:.0f} s, avg {:.0f} ms, max {:.0f} ms{} -> not Krypton (game / other plugins / disk).",
					extHitchCount_, static_cast<double>(now - extHitchFirstUs_) / 1'000'000.0,
					extHitchSumMs_ / extHitchCount_, extHitchMaxMs_,
					avgInterval > 0.0 ? std::format(", roughly every {:.1f} s", avgInterval) : std::string{});
				extHitchCount_ = 0;
				extHitchSumMs_ = 0.0;
				extHitchMaxMs_ = 0.0;
				extHitchIntervalSumMs_ = 0.0;
				extHitchIntervals_ = 0;
			}
			if (extHitchDetailed_ >= kExtDetailedHitches) return;
			++extHitchDetailed_;
		}
		if (now - lastHitchLogUs_ < 1'000'000 && !ours) {
			return;
		}
		lastHitchLogUs_ = now;

		std::ranges::sort(a_tasks, [](const TaskStat& a, const TaskStat& b) { return a.us > b.us; });
		std::string top;
		for (std::size_t i = 0; i < a_tasks.size() && i < 4; ++i) {
			if (!top.empty()) top += ", ";
			top += std::format("{}:{}={:.1f}ms", BaseName(a_tasks[i].file), a_tasks[i].line, Ms(a_tasks[i].us));
			if (a_tasks[i].count > 1) top += std::format("(x{})", a_tasks[i].count);
		}
		std::string hooks;
		for (std::size_t i = 0; i < kHookCount; ++i) {
			if (a_hookCalls[i] == 0) continue;
			if (!hooks.empty()) hooks += ", ";
			hooks += std::format("{}={:.1f}ms(x{})", HookName(static_cast<Hook>(i)), Ms(a_hookUs[i]), a_hookCalls[i]);
		}
		logger::warn(
			"[PerfMonitor] Hitch: frame took {:.0f} ms. Krypton on the main thread: {:.1f} ms (tasks {:.1f} ms [{}], hooks [{}]) -> {}",
			gapMs, oursMs, Ms(taskUs), top.empty() ? "none" : top, hooks.empty() ? "none" : hooks,
			ours ? "CAUSED BY KRYPTON" : "not Krypton (game / other plugins / disk)");
	}

	void PerfMonitor::MaybeLogSummary(std::int64_t a_nowUs)
	{
		if (winStartUs_ == 0) {
			winStartUs_ = a_nowUs;
			return;
		}
		const auto span = a_nowUs - winStartUs_;
		if (span < kSummaryPeriodUs) {
			return;
		}
		const double secs = static_cast<double>(span) / 1'000'000.0;
		const auto   frames = winFrames_;
		winStartUs_ = a_nowUs;
		winFrames_ = 0;

		const auto    taskUs = winTaskUs_.exchange(0, std::memory_order_relaxed);
		const auto    taskCount = winTaskCount_.exchange(0, std::memory_order_relaxed);
		std::uint64_t mainUs = taskUs;
		std::string   hooks;
		for (std::size_t i = 0; i < kHookCount; ++i) {
			auto&      c = hooks_[i];
			const auto m = c.winMainUs.exchange(0, std::memory_order_relaxed);
			const auto w = c.winWorkerUs.exchange(0, std::memory_order_relaxed);
			const auto n = c.winCalls.exchange(0, std::memory_order_relaxed);
			const auto mx = c.winMaxUs.exchange(0, std::memory_order_relaxed);
			mainUs += m;
			if (n == 0) continue;
			if (!hooks.empty()) hooks += " | ";
			hooks += std::format("{} x{}: main {:.1f} ms, workers {:.1f} ms, max {:.1f} ms",
				HookName(static_cast<Hook>(i)), n, Ms(m), Ms(w), Ms(mx));
		}
		if (IsLoadingOrMainMenu() || frames == 0) {
			return;
		}
		const double fps = static_cast<double>(frames) / secs;
		const double frameMs = secs * 1000.0 / static_cast<double>(frames);
		const double mainPerFrameMs = Ms(mainUs) / static_cast<double>(frames);
		logger::info(
			"[PerfMonitor] Last {:.0f} s: {:.1f} FPS ({:.1f} ms/frame). Krypton main thread {:.2f} ms/frame = {:.1f}% "
			"(tasks x{} {:.1f} ms) | {}",
			secs, fps, frameMs, mainPerFrameMs, frameMs > 0.0 ? mainPerFrameMs / frameMs * 100.0 : 0.0,
			taskCount, Ms(taskUs), hooks.empty() ? "no hook calls" : hooks);
	}
}
