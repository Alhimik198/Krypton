#include "Runtime/BaseFormManager.h"
#include "Core/MainTask.h"
#include "Core/SaveGuard.h"
#include "Runtime/ObjectTransformManager.h"
#include "Runtime/Reference3DRefresher.h"
#include "Utils/FormUtils.h"

namespace Krypton::Runtime
{
	namespace
	{
		std::mutex                                 g_firstLock;
		std::unordered_map<RE::FormID, RE::FormID> g_first;  // reference -> its base before the first change
	}

	RE::FormID BaseFormManager::FirstBaseOf(RE::FormID a_refID)
	{
		std::scoped_lock lk(g_firstLock);
		const auto       it = g_first.find(a_refID);
		return it != g_first.end() ? it->second : 0;
	}

	void BaseFormManager::ApplyBaseFormAsync(
		RE::ObjectRefHandle a_handle,
		RE::FormID          a_newBaseID,
		CompletionFn        a_onComplete)
	{
		auto* taskIfc = SKSE::GetTaskInterface();
		if (!taskIfc) {
			if (a_onComplete) {
				a_onComplete(false, "SKSE TaskInterface unavailable");
			}
			return;
		}

		Core::QueueMainTask([a_handle, a_newBaseID, a_onComplete]() {
			auto refPtr = a_handle.get();
			auto* ref = refPtr.get();
			if (!ref) {
				logger::warn("[BaseFormManager] Ref handle became invalid before swap.");
				if (a_onComplete) {
					a_onComplete(false, "Target reference no longer valid");
				}
				return;
			}

			if (ref->As<RE::Actor>() || ref->IsPlayerRef()) {
				logger::warn("[BaseFormManager] Blocked actor swap for Ref {}", FormUtils::FormatHexFormID(ref->GetFormID()));
				if (a_onComplete) {
					a_onComplete(false, "Actor references cannot be swapped");
				}
				return;
			}

			auto* newBase = RE::TESForm::LookupByID<RE::TESBoundObject>(a_newBaseID);
			if (!newBase || !newBase->IsBoundObject()) {
				logger::error("[BaseFormManager] Invalid target base form {}", FormUtils::FormatHexFormID(a_newBaseID));
				if (a_onComplete) {
					a_onComplete(false, "Target base form invalid or not BoundObject");
				}
				return;
			}

			const auto prevBaseID = ref->GetBaseObject() ? ref->GetBaseObject()->GetFormID() : 0;
			const auto refID = ref->GetFormID();

			if (prevBaseID != 0) {
				std::scoped_lock lk(g_firstLock);
				g_first.try_emplace(refID, prevBaseID);
			}
			ref->SetObjectReference(newBase);
			// Previews and live BOS reverts must not pin the base object in the save.
			Core::SaveGuard::Track(refID, Core::SaveGuard::kBaseObjectBits);

			logger::info("[BaseFormManager] Ref {}: base {} -> {}, queueing 3D rebuild.",
				FormUtils::FormatHexFormID(refID),
				FormUtils::FormatHexFormID(prevBaseID),
				FormUtils::FormatHexFormID(a_newBaseID));

			Reference3DRefresher::GetSingleton()->Request(a_handle, "base form swap",
				[refID, a_newBaseID, a_onComplete](bool a_ok, const std::string& a_msg) {
					if (!a_ok) {
						logger::warn("[BaseFormManager] Ref {} -> {}: 3D rebuild said '{}'.",
							FormUtils::FormatHexFormID(refID),
							FormUtils::FormatHexFormID(a_newBaseID),
							a_msg);
					}
					if (a_onComplete) {
						a_onComplete(a_ok, a_msg);
					}
				});
		});
	}
}
