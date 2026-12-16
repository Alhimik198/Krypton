#pragma once

#include "Frameworks/RuleTypes.h"

namespace Krypton::Frameworks
{
	struct SourceStats
	{
		const char* name{ "" };
		std::size_t files{ 0 };
		std::size_t rules{ 0 };
	};

	// All rule sources: loads their configs once in the background, then answers "which rules match
	// this object".
	class FrameworkRules
	{
	public:
		static FrameworkRules* GetSingleton();

		// After kDataLoaded (forms must exist to resolve rule targets).
		void LoadAsync(std::filesystem::path a_dataDir = "Data");
		bool IsReady() const { return ready_.load(std::memory_order_acquire); }

		// Main thread.
		std::vector<RuleHit> FindRules(const RE::TESObjectREFR* a_ref, std::size_t a_maxHits = 200) const;

		std::vector<SourceStats> Stats() const;  // sources with at least one file

	private:
		FrameworkRules() = default;

		mutable std::shared_mutex                mutex_;
		std::vector<std::unique_ptr<RuleSource>> sources_;
		std::atomic<bool>                        ready_{ false };
		std::atomic<bool>                        loading_{ false };
	};
}
