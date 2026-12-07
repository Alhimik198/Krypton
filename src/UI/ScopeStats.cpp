#include "UI/ScopeStats.h"
#include "Core/MainTask.h"
#include "Utils/FormUtils.h"

namespace Krypton::UI
{
	namespace
	{
		std::mutex  s_mutex;
		RE::FormID  s_refID{ 0 };
		ScopeCounts s_counts{};
		bool        s_pending{ false };

		const char* ModelOf(const RE::TESBoundObject* a_base)
		{
			const auto* model = a_base ? a_base->As<RE::TESModel>() : nullptr;
			const char* path = model ? model->GetModel() : nullptr;
			return (path && *path) ? path : nullptr;
		}
	}

	ScopeCounts GetScopeCounts(RE::FormID a_refID)
	{
		std::scoped_lock lk(s_mutex);
		if (a_refID == 0) {
			return {};
		}
		if (s_refID == a_refID) {
			return s_counts;
		}
		if (!s_pending) {
			s_pending = true;
			Core::QueueMainTask([a_refID]() {
				ScopeCounts out;
				auto*       ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refID);
				auto*       base = ref ? ref->GetBaseObject() : nullptr;
				auto*       tes = RE::TES::GetSingleton();
				if (base && tes) {
					const char* model = ModelOf(base);  // same-count pass: no allocations per reference
					tes->ForEachReference([&](RE::TESObjectREFR* a_r) {
						if (const auto* b = a_r ? a_r->GetBaseObject() : nullptr; b) {
							if (b == base) {
								++out.sameBase;
							}
							const char* m = (b == base) ? model : ModelOf(b);
							if (model && m && (m == model || _stricmp(m, model) == 0)) {
								++out.sameModel;
							}
						}
						return RE::BSContainer::ForEachResult::kContinue;
					});
				}
				out.ready = true;
				std::scoped_lock lk2(s_mutex);
				s_refID = a_refID;
				s_counts = out;
				s_pending = false;
			});
		}
		return {};
	}
}
