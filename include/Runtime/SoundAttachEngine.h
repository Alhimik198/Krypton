#pragma once

#include "Runtime/EffectCommon.h"

namespace Krypton::Runtime
{
	struct SoundCatalogEntry
	{
		RE::FormID  formID{ 0 };
		std::string formSpec;
		std::string editorID;
		std::string plugin;
		std::string category;
		bool        isLooping{ false };
	};

	struct SoundAttachment
	{
		std::string     soundSpec;
		std::string     soundName;
		RE::FormID      soundFormID{ 0 };
		float           volume{ 1.0f };
		EffectCondition condition{};
		bool            enabled{ true };
	};

	struct SoundRule
	{
		EffectScope                  scope{ EffectScope::Reference };
		std::string                  key;
		RE::FormID                   formID{ 0 };
		std::string                  displayName;
		bool                         enabled{ true };
		std::vector<SoundAttachment> sounds;
	};

	// Positional 3D sound emitter manager with browser catalog, live UI audition,
	// loop/category detection, condition gating, and BSSoundHandle lifecycle cleanup.
	class SoundAttachEngine
	{
	public:
		static SoundAttachEngine* GetSingleton();

		void Initialize();
		bool HasAnyRule() const { return hasAny_.load(std::memory_order_relaxed); }
		bool HasActiveSounds() const { return hasActiveHandles_.load(std::memory_order_relaxed); }
		bool HasConditionedRules() const { return hasConditioned_.load(std::memory_order_relaxed); }

		const std::vector<SoundCatalogEntry>& GetCatalog();

		bool ShouldApplyToRef(const RE::TESObjectREFR* a_ref) const;
		bool ApplyToRef(RE::TESObjectREFR* a_ref);
		bool ApplyToHandle(RE::ObjectRefHandle a_handle);

		// Live UI audition controls (main thread only)
		void       TestPlaySound(RE::FormID a_descID, RE::ObjectRefHandle a_targetHandle, float a_volume = 1.0f);
		void       StopTestSound();
		bool       IsTestSoundPlaying() const;
		RE::FormID GetAuditionSoundID() const;

		// Periodic cleanup & condition check (~1 Hz, main thread only)
		void OnHygieneAndConditionTick();
		void StopAllSounds();

		void RefreshAllLoaded();
		void RefreshMatchingLoaded(EffectScope a_scope, std::string_view a_key, RE::FormID a_formID);

		void                     SetPreviewRule(RE::FormID a_refID, const SoundRule& a_rule);
		void                     ClearPreviewRule(RE::FormID a_refID);
		void                     ClearAllPreviews();
		std::optional<SoundRule> GetPreviewRule(RE::FormID a_refID) const;

		bool SaveRecord(const SoundRule& a_rule, std::string& a_outMessage);
		bool RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage);

		std::optional<SoundRule> FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const;
		std::optional<SoundRule> FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const;
		std::vector<SoundRule>   GetAllRecords() const;
		std::size_t              GetPersistentCount() const;

		bool LoadConfig();
		bool SaveConfig(std::string& a_outMessage);

		static std::filesystem::path GetConfigFilePath();

	private:
		SoundAttachEngine() = default;

		struct ActiveSoundSlot
		{
			RE::FormID        soundFormID{ 0 };
			RE::BSSoundHandle handle{};
			float             volume{ 1.0f };
		};

		void                     EnsureCatalogBuilt();
		void                     RecomputeFastPathLocked();
		std::optional<SoundRule> ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const;
		void                     StopRefSoundsLocked(RE::FormID a_refID);

		mutable std::shared_mutex                              mutex_;
		std::atomic<bool>                                      hasAny_{ false };
		std::atomic<bool>                                      hasActiveHandles_{ false };
		std::atomic<bool>                                      hasConditioned_{ false };
		std::atomic<bool>                                      catalogBuilt_{ false };
		std::vector<SoundCatalogEntry>                         catalog_;
		RE::BSSoundHandle                                      auditionHandle_{};
		std::atomic<RE::FormID>                                auditionDescID_{ 0 };
		std::unordered_map<RE::FormID, std::vector<ActiveSoundSlot>> activeSounds_;
		std::unordered_set<RE::FormID>                         trackedCondRefs_;
		std::unordered_map<RE::FormID, SoundRule>              previewByRef_;
		std::unordered_map<std::string, SoundRule>             byRefKey_;
		std::unordered_map<std::string, SoundRule>             byBaseKey_;
		std::unordered_map<std::string, SoundRule>             byModelKey_;
	};
}
