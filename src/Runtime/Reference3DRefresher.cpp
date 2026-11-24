#include "Runtime/Reference3DRefresher.h"
#include "Core/MainTask.h"
#include "Runtime/TransformOverrideEngine.h"
#include "Utils/FormUtils.h"

namespace Krypton::Runtime
{
	namespace
	{
		// Real frames, not task-queue iterations: at 60 fps this is one second.
		constexpr int kMaxWaitFrames = 60;
	}

	Reference3DRefresher* Reference3DRefresher::GetSingleton()
	{
		static Reference3DRefresher instance;
		return &instance;
	}

	bool Reference3DRefresher::HasEnableStateLinks(const RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) {
			return false;
		}
		return a_ref->extraList.HasType<RE::ExtraEnableStateParent>() ||
			   a_ref->extraList.HasType<RE::ExtraEnableStateChildren>();
	}

	bool Reference3DRefresher::IsBusy(RE::FormID a_refID) const
	{
		std::scoped_lock lock(mutex_);
		return active_.contains(a_refID);
	}

	std::size_t Reference3DRefresher::GetPendingCount() const
	{
		std::scoped_lock lock(mutex_);
		return jobs_.size() + queued_.size();
	}

	void Reference3DRefresher::Request(RE::ObjectRefHandle a_handle, std::string_view a_reason, CompletionFn a_onComplete)
	{
		const auto  refPtr = a_handle.get();
		const auto* ref = refPtr.get();
		if (!ref) {
			if (a_onComplete) {
				a_onComplete(false, "Reference is no longer loaded");
			}
			return;
		}

		Job job;
		job.handle = a_handle;
		job.refID = ref->GetFormID();
		job.reason = std::string{ a_reason };
		job.onComplete = std::move(a_onComplete);

		std::scoped_lock lock(mutex_);
		if (active_.contains(job.refID)) {
			// Rapid F6/F7 cycling collapses to the newest request for this ref.
			queued_.insert_or_assign(job.refID, std::move(job));
			return;
		}
		active_.insert(job.refID);
		jobs_.push_back(std::move(job));
	}

	void Reference3DRefresher::OnFrameTick()
	{
		{
			std::scoped_lock lock(mutex_);
			if (jobs_.empty()) {
				return;
			}
		}

		// One queued step per frame. Without this guard a step queued from inside a
		// task would run in the same ProcessTasks pass and the whole state machine
		// would collapse into a single frame again.
		bool expected = false;
		if (!stepInFlight_.compare_exchange_strong(expected, true)) {
			return;
		}

		auto* taskIfc = SKSE::GetTaskInterface();
		if (!taskIfc) {
			stepInFlight_.store(false);
			return;
		}

		Core::QueueMainTask([this]() {
			try {
				Step();
			} catch (const std::exception& e) {
				logger::error("[Refresh3D] Step threw: {}", e.what());
			} catch (...) {
				logger::error("[Refresh3D] Step threw (unknown).");
			}
			stepInFlight_.store(false);
		});
	}

	void Reference3DRefresher::Step()
	{
		Job job;
		{
			std::scoped_lock lock(mutex_);
			if (jobs_.empty()) {
				return;
			}
			job = std::move(jobs_.front());
			jobs_.pop_front();
		}

		auto  refPtr = job.handle.get();
		auto* ref = refPtr.get();
		if (!ref) {
			Complete(job, false, "Reference unloaded during 3D refresh");
			return;
		}

		switch (job.stage) {
		case Stage::Begin:
		{
			job.snapshot = ObjectTransformManager::Capture(ref);
			const bool linked = HasEnableStateLinks(ref);
			job.moveToPath = linked || job.snapshot.wasDisabled;

			if (job.moveToPath) {
				// MoveTo_Impl: engine teardown + Load3D + cell attach + InitHavok,
				// leaving the disabled flag and the enable-state links alone.
				ref->SetPosition(job.snapshot.pos);
				job.stage = Stage::Await3D;
				logger::info("[Refresh3D] Ref {} ({}): MoveTo path (enableLinks={}, disabled={}).",
					FormUtils::FormatHexFormID(job.refID), job.reason, linked, job.snapshot.wasDisabled);
			} else {
				ref->Disable();
				job.stage = Stage::AwaitEnable;
				logger::info("[Refresh3D] Ref {} ({}): Disable issued, enabling next frame.",
					FormUtils::FormatHexFormID(job.refID), job.reason);
			}
			break;
		}

		case Stage::AwaitEnable:
			ref->Enable(false);
			job.stage = Stage::Await3D;
			break;

		case Stage::Await3D:
		{
			if (!ref->Is3DLoaded() || !ref->Get3D()) {
				if (++job.framesWaited >= kMaxWaitFrames) {
					logger::warn("[Refresh3D] Ref {} ({}): no 3D after {} frames — leaving it to the streamer.",
						FormUtils::FormatHexFormID(job.refID), job.reason, kMaxWaitFrames);
					Complete(job, false, "3D did not appear in time");
					return;
				}
				break;  // try again next frame
			}

			if (!TransformOverrideEngine::GetSingleton()->ShouldApplyToRef(ref)) {
				ObjectTransformManager::Restore(ref, job.snapshot);
			}

			auto*      node = ref->Get3D();
			const bool attached = node && node->parent != nullptr;
			const auto* base = ref->GetBaseObject();

			logger::info("[Refresh3D] Ref {} ({}): done after {} frame(s), attached={}, NIF='{}'.",
				FormUtils::FormatHexFormID(job.refID),
				job.reason,
				job.framesWaited,
				attached,
				base ? FormUtils::GetModelPath(base) : "");

			Complete(job, true, attached ? "3D rebuilt" : "3D rebuilt but not attached to the scene graph");
			return;
		}
		}

		// Not finished: back into the queue for the next frame.
		std::scoped_lock lock(mutex_);
		jobs_.push_back(std::move(job));
	}

	void Reference3DRefresher::Complete(Job& a_job, bool a_success, const std::string& a_message)
	{
		if (a_success) {
			completed_.fetch_add(1);
		} else {
			failed_.fetch_add(1);
		}

		if (a_job.onComplete) {
			a_job.onComplete(a_success, a_message);
		}

		std::scoped_lock lock(mutex_);
		if (const auto it = queued_.find(a_job.refID); it != queued_.end()) {
			jobs_.push_back(std::move(it->second));
			queued_.erase(it);
			// active_ stays set: the follow-up owns this reference now.
		} else {
			active_.erase(a_job.refID);
		}
	}
}
