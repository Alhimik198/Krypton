#include "Frameworks/FrameworkRules.h"
#include "Frameworks/RuleMatch.h"
#include "Frameworks/RuleSources.h"

namespace Krypton::Frameworks
{
	namespace
	{
		// Every supported framework. Order = order of the hits in the UI.
		std::vector<std::unique_ptr<RuleSource>> MakeSources()
		{
			std::vector<std::unique_ptr<RuleSource>> out;
			out.push_back(Sources::MakeSpid());
			out.push_back(Sources::MakeKid());
			out.push_back(Sources::MakeSkyPatcher());
			out.push_back(Sources::MakeFlm());
			out.push_back(Sources::MakeCid());
			out.push_back(Sources::MakeInventoryInjector());
			out.push_back(Sources::MakeLightPlacer());
			out.push_back(Sources::MakeSoundDistributor());
			return out;
		}
	}

	FrameworkRules* FrameworkRules::GetSingleton()
	{
		static FrameworkRules instance;
		return &instance;
	}

	void FrameworkRules::LoadAsync(std::filesystem::path a_dataDir)
	{
		if (loading_.exchange(true, std::memory_order_acq_rel)) {
			return;
		}
		std::thread([this, dataDir = std::move(a_dataDir)]() {
			const auto t0 = std::chrono::steady_clock::now();
			auto       sources = MakeSources();
			std::size_t files = 0, rules = 0;
			for (auto& s : sources) {
				try {
					s->Load(dataDir);
				} catch (const std::exception& e) {
					logger::warn("[FrameworkRules] {} configs could not be read: {}", s->Name(), e.what());
				}
				files += s->FileCount();
				rules += s->RuleCount();
			}
			{
				std::unique_lock lock(mutex_);
				sources_ = std::move(sources);
			}
			ready_.store(true, std::memory_order_release);
			loading_.store(false, std::memory_order_release);
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
			logger::info("[FrameworkRules] Read {} rules from {} framework config files in {} ms.", rules, files, ms);
		}).detach();
	}

	std::vector<RuleHit> FrameworkRules::FindRules(const RE::TESObjectREFR* a_ref, std::size_t a_maxHits) const
	{
		std::vector<RuleHit> out;
		if (!a_ref || !IsReady()) {
			return out;
		}
		const auto       ctx = BuildTargetContext(a_ref);
		std::shared_lock lock(mutex_);
		for (const auto& s : sources_) {
			s->Match(ctx, out, a_maxHits);
		}
		return out;
	}

	std::vector<SourceStats> FrameworkRules::Stats() const
	{
		std::vector<SourceStats> out;
		std::shared_lock         lock(mutex_);
		for (const auto& s : sources_) {
			if (s->FileCount() > 0) {
				out.push_back({ s->Name(), s->FileCount(), s->RuleCount() });
			}
		}
		return out;
	}
}
