#pragma once

#include "Runtime/ObjectTransformManager.h"

namespace Krypton::Runtime
{
	// One place that rebuilds a reference's 3D, used by both the form axis and the
	// asset axis.
	//
	// Two things this has to get right, both learned the hard way:
	//
	// 1. `Set3D(nullptr, true) + Load3D(false)` is NOT a rebuild. It creates a new
	//    NiAVObject and stores it, so Is3DLoaded() reports true, but the node is
	//    never attached to the cell's scene graph and InitHavok never runs — the
	//    object disappears from the world. Only engine-native paths are used here.
	//
	// 2. Steps must be spread over REAL frames. SKSE's AddTask queued from inside
	//    another task runs in the same ProcessTasks pass, so a nested chain of
	//    AddTask calls all executes within one frame: Disable() and Enable(false)
	//    landed 0 ms apart and a 20-step wait for the new 3D burned out instantly
	//    (255 of 255 swaps failed that way in the log). The state machine below is
	//    advanced by exactly one stage per rendered frame from OnFrameTick().
	class Reference3DRefresher
	{
	public:
		using CompletionFn = std::function<void(bool a_success, const std::string& a_message)>;

		static Reference3DRefresher* GetSingleton();

		// Safe to call from any thread; the work happens on the main thread.
		void Request(RE::ObjectRefHandle a_handle, std::string_view a_reason, CompletionFn a_onComplete = nullptr);

		// Called once per rendered frame (from the renderer's end-of-frame hook).
		// Queues at most one main-thread step, which is what makes one stage take
		// one real frame.
		void OnFrameTick();

		bool        IsBusy(RE::FormID a_refID) const;
		std::size_t GetPendingCount() const;

		// Diagnostics
		std::uint64_t GetCompletedCount() const { return completed_.load(); }
		std::uint64_t GetFailedCount() const { return failed_.load(); }

	private:
		Reference3DRefresher() = default;

		enum class Stage
		{
			Begin,         // snapshot, pick the path, start it
			AwaitEnable,   // Disable() issued last frame -> Enable(false) now
			Await3D        // wait for the engine to produce and attach the 3D
		};

		struct Job
		{
			RE::ObjectRefHandle handle;
			RE::FormID          refID{ 0 };
			std::string         reason;
			CompletionFn        onComplete;
			Stage               stage{ Stage::Begin };
			TransformSnapshot   snapshot{};
			int                 framesWaited{ 0 };
			bool                moveToPath{ false };
		};

		void Step();
		void Complete(Job& a_job, bool a_success, const std::string& a_message);

		static bool HasEnableStateLinks(const RE::TESObjectREFR* a_ref);

		mutable std::mutex                  mutex_;
		std::deque<Job>                     jobs_;    // active, one stage per frame
		std::unordered_map<RE::FormID, Job> queued_;  // newest pending request per ref
		std::unordered_set<RE::FormID>      active_;
		std::atomic<bool>                   stepInFlight_{ false };
		std::atomic<std::uint64_t>          completed_{ 0 };
		std::atomic<std::uint64_t>          failed_{ 0 };
	};
}
