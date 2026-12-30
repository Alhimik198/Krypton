#pragma once

#include "Runtime/ScopedRuleStore.h"

#include "Runtime/EffectCommon.h"

#include <nlohmann/json_fwd.hpp>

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
		bool                         muteOriginal{ false };  // silence the object's own constant sound
		std::vector<SoundAttachment> sounds;

		bool HasContent() const { return muteOriginal || !sounds.empty(); }
	};

	// Positional 3D sound emitter manager with browser catalog, live UI audition,
	// loop/category detection, condition gating, and BSSoundHandle lifecycle cleanup.
	class SoundAttachEngine
	{
	public:
		static SoundAttachEngine* GetSingleton();

		void SetModRules(std::vector<SoundRule> a_rules);  // the layer brought by mods, see Building/ProjectRules.h

		// One item of a rule as the rule file has it.
		static nlohmann::json ItemToJson(const SoundAttachment& a_item);
		static SoundAttachment ItemFromJson(const nlohmann::json& a_j);

		void Initialize();
		bool HasAnyRule() const { return hasAny_.load(std::memory_order_relaxed); }
		bool HasActiveSounds() const { return hasActiveHandles_.load(std::memory_order_relaxed); }
		bool HasConditionedRules() const { return hasConditioned_.load(std::memory_order_relaxed); }

		const std::vector<SoundCatalogEntry>& GetCatalog();

		// The object's own sound. The game keeps it in ExtraSound for five kinds of base objects only
		// (sound marker, activator, door, light, movable static); others cannot be silenced one by one.
		static bool CanMute(const RE::TESForm* a_base);
		bool        IsMuted(RE::FormID a_refID) const;
		bool        HasMutes() const { return hasMutes_.load(std::memory_order_relaxed); }
		// ~10 Hz while something is silenced (main thread): the game restarts these sounds on its own
		// when a cell attaches or a model is rebuilt.
		void EnforceMutes();
		void OnCellLoaded(RE::TESObjectCELL* a_cell);  // sound markers have no model to wait for

		bool ShouldApplyToRef(const RE::TESObjectREFR* a_ref) const;

		// The sound a rule adds to the object: the one playing now, else the first one switched on. 0 = none.
		struct AddedSound
		{
			RE::FormID descriptor{ 0 };
			bool       playing{ false };
		};
		AddedSound AddedTo(const RE::TESObjectREFR* a_ref) const;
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
		void                     SetMutedLocked(RE::TESObjectREFR* a_ref, bool a_mute);
		void                     UpdateActiveLocked();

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
		std::unordered_map<RE::FormID, std::uint32_t>          muted_;  // reference -> id of the silenced sound
		std::atomic<bool>                                      hasMutes_{ false };
		ScopedRuleStore<SoundRule>                       store_;  // previews + saved rules by scope
	};
}
