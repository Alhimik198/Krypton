#pragma once

#include "Core/MainTask.h"

namespace Krypton::Diagnostics
{
	// Result of a main-thread job about the selected reference, for UI code on the render thread.
	// Keeps only the latest reference: asking about another one (or after Invalidate) queues the job
	// again; until it finishes, Get() returns the previous result for that reference or nullptr.
	template <class T>
	class RefJobCache
	{
	public:
		using Job = std::function<T(RE::TESObjectREFR*)>;

		std::shared_ptr<const T> Get(RE::FormID a_ref, Job a_job)
		{
			std::scoped_lock lock(mutex_);
			if (a_ref != ref_ || (!result_ && !pending_)) {
				ref_ = a_ref;
				result_.reset();
				Start(std::move(a_job));
			}
			return result_;
		}

		void Invalidate()
		{
			std::scoped_lock lock(mutex_);
			result_.reset();
			pending_ = false;
			++generation_;
		}

		bool Pending() const
		{
			std::scoped_lock lock(mutex_);
			return pending_;
		}

	private:
		void Start(Job a_job)  // mutex_ held
		{
			pending_ = true;
			const auto gen = ++generation_;
			const auto ref = ref_;
			Core::QueueMainTask([this, gen, ref, job = std::move(a_job)]() {
				auto* refr = RE::TESForm::LookupByID<RE::TESObjectREFR>(ref);
				auto  result = std::make_shared<const T>(refr ? job(refr) : T{});
				std::scoped_lock lock(mutex_);
				if (gen == generation_ && ref == ref_) {
					result_ = std::move(result);
					pending_ = false;
				}
			});
		}

		mutable std::mutex       mutex_;
		RE::FormID               ref_{ 0 };
		std::shared_ptr<const T> result_;
		bool                     pending_{ false };
		std::uint32_t            generation_{ 0 };
	};
}
