#pragma once

namespace Krypton::Core
{
	// Lightweight always-on profiler (ported from X-Ray).
	//
	// It answers one question: "did Krypton cause this hitch?". Krypton spends time on
	// the game's main thread in three ways, and all three are measured:
	//   - SKSE tasks it queues (Core::QueueMainTask, attributed to file:line),
	//   - engine hooks it installs (Load3D, InitItemImpl, input, overlay render),
	//   - its own overlay rendering inside Renderer::End.
	// Hooks also run on streaming worker threads; that time is reported separately,
	// because it does not stall a frame directly (but lock waits there can).
	class PerfMonitor
	{
	public:
		enum class Hook : std::uint8_t
		{
			Load3D = 0,
			InitItemImpl,
			InputQueue,
			Overlay,
			Count
		};

		static PerfMonitor* GetSingleton();

		static std::int64_t NowUs() noexcept;
		static const char*  HookName(Hook a_hook) noexcept;

		// Called at the very top of Krypton's Renderer::End hook, once per game frame.
		void OnFrame() noexcept;

		void RecordMainTask(const char* a_file, std::uint32_t a_line, std::uint64_t a_us) noexcept;
		void RecordHook(Hook a_hook, std::uint64_t a_us, RE::FormID a_formID = 0) noexcept;

		// RAII timer for a hook body.
		class ScopedHook
		{
		public:
			explicit ScopedHook(Hook a_hook, RE::FormID a_formID = 0) noexcept :
				hook_(a_hook), formID_(a_formID), t0_(NowUs()) {}
			~ScopedHook()
			{
				const auto total = NowUs() - t0_;
				GetSingleton()->RecordHook(hook_, static_cast<std::uint64_t>((std::max)(total - excludedUs_, std::int64_t{ 0 })), formID_);
			}
			void SetFormID(RE::FormID a_id) noexcept { formID_ = a_id; }
			// Time spent in the game's original function, which is not Krypton's cost.
			void Exclude(std::int64_t a_us) noexcept { excludedUs_ += a_us; }
			ScopedHook(const ScopedHook&) = delete;
			ScopedHook& operator=(const ScopedHook&) = delete;

		private:
			Hook         hook_;
			RE::FormID   formID_;
			std::int64_t t0_;
			std::int64_t excludedUs_{ 0 };
		};

	private:
		PerfMonitor() = default;

		struct TaskStat
		{
			const char*   file{ nullptr };
			std::uint32_t line{ 0 };
			std::uint64_t us{ 0 };
			std::uint32_t count{ 0 };
		};

		static constexpr std::size_t kHookCount = static_cast<std::size_t>(Hook::Count);

		struct HookCounters
		{
			std::atomic<std::uint64_t> frameMainUs{ 0 };    // main thread, current frame
			std::atomic<std::uint32_t> frameMainCalls{ 0 };
			std::atomic<std::uint64_t> winMainUs{ 0 };      // main thread, current summary window
			std::atomic<std::uint64_t> winWorkerUs{ 0 };    // other threads, current summary window
			std::atomic<std::uint64_t> winCalls{ 0 };
			std::atomic<std::uint64_t> winMaxUs{ 0 };
		};

		bool IsMainThread() const noexcept;
		void ReportHitch(std::int64_t a_gapUs, std::vector<TaskStat>& a_tasks,
			const std::array<std::uint64_t, kHookCount>& a_hookUs,
			const std::array<std::uint32_t, kHookCount>& a_hookCalls);
		void MaybeLogSummary(std::int64_t a_nowUs);

		std::atomic<std::uint32_t> mainThreadId_{ 0 };
		std::atomic<std::int64_t>  lastFrameUs_{ 0 };

		std::mutex            taskMutex_;
		std::vector<TaskStat> frameTasks_;
		std::atomic<bool>     hasFrameTasks_{ false };
		std::atomic<std::uint64_t> winTaskUs_{ 0 };
		std::atomic<std::uint64_t> winTaskCount_{ 0 };

		std::array<HookCounters, kHookCount> hooks_{};

		// Main thread only (OnFrame / ReportHitch).
		std::int64_t  winStartUs_{ 0 };
		std::uint64_t winFrames_{ 0 };
		std::int64_t  lastHitchLogUs_{ 0 };
		std::uint32_t extHitchDetailed_{ 0 };
		std::uint32_t extHitchCount_{ 0 };
		double        extHitchSumMs_{ 0.0 };
		double        extHitchMaxMs_{ 0.0 };
		std::int64_t  extHitchFirstUs_{ 0 };
		std::int64_t  extHitchPrevUs_{ 0 };
		double        extHitchIntervalSumMs_{ 0.0 };
		std::uint32_t extHitchIntervals_{ 0 };
	};
}
