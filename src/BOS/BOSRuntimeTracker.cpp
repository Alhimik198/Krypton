#include "BOS/BOSRuntimeTracker.h"
#include "Core/PerfMonitor.h"
#include "Core/SaveGuard.h"
#include "Runtime/BaseFormManager.h"
#include "Utils/FormUtils.h"

namespace Krypton::BOS
{
	BOSRuntimeTracker* BOSRuntimeTracker::GetSingleton()
	{
		static BOSRuntimeTracker instance;
		return &instance;
	}

	void BOSRuntimeTracker::InstallHooks()
	{
		if (hooksInstalled_) {
			return;
		}

		REL::Relocation<std::uintptr_t> vtbl{ RE::TESObjectREFR::VTABLE[0] };
		InitItemImplHook::func = vtbl.write_vfunc(InitItemImplHook::idx, InitItemImplHook::thunk);
		hooksInstalled_ = true;

		logger::info("[BOSRuntimeTracker] Installed TESObjectREFR::InitItemImpl outer vfunc hook (slot 0x{:X})",
			InitItemImplHook::idx);
	}

	void BOSRuntimeTracker::InitItemImplHook::thunk(RE::TESObjectREFR* a_ref)
	{
		Core::PerfMonitor::ScopedHook timer(Core::PerfMonitor::Hook::InitItemImpl, a_ref ? a_ref->GetFormID() : 0);
		RE::FormID    preBaseID = 0;
		RE::NiPoint3  prePos{};
		RE::NiPoint3  preRot{};
		std::uint16_t preScale = 100;
		std::uint32_t preFlags = 0;

		if (a_ref) {
			if (const auto* preBase = a_ref->GetBaseObject(); preBase) {
				preBaseID = preBase->GetFormID();
			}
			prePos = a_ref->GetPosition();
			preRot = a_ref->GetAngle();
			preScale = a_ref->GetReferenceRuntimeData().refScale;
			preFlags = a_ref->formFlags;
		}

		{
			const auto t0 = Core::PerfMonitor::NowUs();
			func(a_ref);
			timer.Exclude(Core::PerfMonitor::NowUs() - t0);
		}

		// Deleted with Krypton: hide it the way BOS would (BOS has not read a new ini yet).
		if (a_ref && Core::SaveGuard::MustBeHidden(a_ref->GetFormID())) {
			a_ref->formFlags |= RE::TESForm::RecordFlags::kDisabled;
		}

		if (a_ref && preBaseID != 0) {
			try {
				GetSingleton()->RecordInitItem(a_ref, preBaseID, prePos, preRot, preScale, preFlags);
			} catch (...) {
			}
		}
	}

	void BOSRuntimeTracker::RecordInitItem(
		RE::TESObjectREFR*  a_ref,
		RE::FormID          a_preBaseID,
		const RE::NiPoint3& a_prePos,
		const RE::NiPoint3& a_preRot,
		std::uint16_t       a_preScale,
		std::uint32_t       a_preFlags)
	{
		totalInitItemsObserved_.fetch_add(1, std::memory_order_relaxed);

		const auto* postBase = a_ref->GetBaseObject();
		if (!postBase) {
			return;
		}

		const auto postBaseID = postBase->GetFormID();
		const auto postPos = a_ref->GetPosition();
		const auto postRot = a_ref->GetAngle();
		const auto postScale = a_ref->GetReferenceRuntimeData().refScale;
		const auto postFlags = a_ref->formFlags;

		constexpr std::uint32_t kBosTrackedFlags =
			RE::TESForm::RecordFlags::kDisabled |
			RE::TESForm::RecordFlags::kDeleted |
			RE::TESForm::RecordFlags::kIgnored;

		const bool baseSwapped = (a_preBaseID != postBaseID);
		const bool transformChanged =
			(std::fabs(a_prePos.x - postPos.x) > 0.001f ||
			 std::fabs(a_prePos.y - postPos.y) > 0.001f ||
			 std::fabs(a_prePos.z - postPos.z) > 0.001f ||
			 std::fabs(a_preRot.x - postRot.x) > 0.001f ||
			 std::fabs(a_preRot.y - postRot.y) > 0.001f ||
			 std::fabs(a_preRot.z - postRot.z) > 0.001f ||
			 a_preScale != postScale ||
			 ((a_preFlags & kBosTrackedFlags) != (postFlags & kBosTrackedFlags)));

		if (!baseSwapped && !transformChanged) {
			return;
		}

		const auto refID = a_ref->GetFormID();

		if (baseSwapped) {
			totalBaseSwapsObserved_.fetch_add(1, std::memory_order_relaxed);
		}
		if (transformChanged) {
			totalTransformChangesObserved_.fetch_add(1, std::memory_order_relaxed);
		}

		RuntimeObservation obs;
		obs.refFormID = refID;
		obs.originalBaseID = a_preBaseID;
		obs.postBosBaseID = postBaseID;
		obs.originalPos = a_prePos;
		obs.originalRot = a_preRot;
		obs.originalScale = a_preScale;
		obs.originalFlags = a_preFlags;
		obs.postBosPos = postPos;
		obs.postBosRot = postRot;
		obs.postBosScale = postScale;
		obs.postBosFlags = postFlags;
		obs.baseSwapped = baseSwapped;
		obs.transformChanged = transformChanged;
		obs.timestamp = FormUtils::FormatTimestampNow();

		// Krypton has given this one another base since. That is no work of the rules read at the start: what those gave
		// it was the base before our first change.
		const auto first = Runtime::BaseFormManager::FirstBaseOf(refID);
		if (first != 0) {
			obs.originalBaseID = obs.postBosBaseID = first;
			obs.baseSwapped = false;
		}

		std::unique_lock lock(mutex_);
		// Preserve earliest pre-BOS original base if InitItemImpl fires multiple times on cell re-attach
		if (const auto it = observations_.find(refID); it != observations_.end()) {
			obs.originalBaseID = it->second.originalBaseID;
			if (first != 0) {
				obs.postBosBaseID = it->second.postBosBaseID;
			}
			obs.originalPos = it->second.originalPos;
			obs.originalRot = it->second.originalRot;
			obs.originalScale = it->second.originalScale;
			obs.originalFlags = it->second.originalFlags;
			obs.baseSwapped = (obs.originalBaseID != obs.postBosBaseID) || it->second.baseSwapped;
		}
		observations_[refID] = std::move(obs);
	}

	std::optional<RuntimeObservation> BOSRuntimeTracker::GetObservation(RE::FormID a_refFormID) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = observations_.find(a_refFormID); it != observations_.end()) {
			return it->second;
		}
		return std::nullopt;
	}

	void BOSRuntimeTracker::LogSummary() const
	{
		logger::info("[BOSRuntimeTracker] Summary: InitItems={}, BaseSwaps={}, TransformChanges={}",
			totalInitItemsObserved_.load(),
			totalBaseSwapsObserved_.load(),
			totalTransformChangesObserved_.load());
	}
}
