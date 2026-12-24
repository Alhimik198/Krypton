#pragma once

namespace Krypton::BOS
{
	struct RuntimeObservation
	{
		RE::FormID    refFormID{ 0 };
		RE::FormID    originalBaseID{ 0 };
		RE::FormID    postBosBaseID{ 0 };
		RE::NiPoint3  originalPos{};
		RE::NiPoint3  originalRot{};
		std::uint16_t originalScale{ 100 };
		std::uint32_t originalFlags{ 0 };
		RE::NiPoint3  postBosPos{};
		RE::NiPoint3  postBosRot{};
		std::uint16_t postBosScale{ 100 };
		std::uint32_t postBosFlags{ 0 };
		bool          baseSwapped{ false };
		bool          transformChanged{ false };
		std::string   timestamp;
	};

	class BOSRuntimeTracker
	{
	public:
		static BOSRuntimeTracker* GetSingleton();

		void InstallHooks();
		bool AreHooksInstalled() const { return hooksInstalled_; }

		std::optional<RuntimeObservation> GetObservation(RE::FormID a_refFormID) const;

		// Runs a_fn over the whole map under one read lock. No engine calls inside.
		template <class Fn>
		void WithObservations(Fn&& a_fn) const
		{
			std::shared_lock lk(mutex_);
			a_fn(observations_);
		}

		std::uint64_t GetTotalInitItemsObserved() const { return totalInitItemsObserved_.load(); }
		std::uint64_t GetTotalBaseSwapsObserved() const { return totalBaseSwapsObserved_.load(); }
		std::uint64_t GetTotalTransformChangesObserved() const { return totalTransformChangesObserved_.load(); }
		void          LogSummary() const;

	private:
		BOSRuntimeTracker() = default;

		struct InitItemImplHook
		{
			static void thunk(RE::TESObjectREFR* a_ref);
			static inline REL::Relocation<decltype(thunk)> func;
			static inline constexpr std::size_t            idx{ 0x13 };
		};

		void RecordInitItem(
			RE::TESObjectREFR* a_ref,
			RE::FormID         a_preBaseID,
			const RE::NiPoint3& a_prePos,
			const RE::NiPoint3& a_preRot,
			std::uint16_t      a_preScale,
			std::uint32_t      a_preFlags);

		bool                                                  hooksInstalled_{ false };
		std::atomic<std::uint64_t>                            totalInitItemsObserved_{ 0 };
		std::atomic<std::uint64_t>                            totalBaseSwapsObserved_{ 0 };
		std::atomic<std::uint64_t>                            totalTransformChangesObserved_{ 0 };
		mutable std::shared_mutex                             mutex_;
		std::unordered_map<RE::FormID, RuntimeObservation>    observations_;
	};
}
