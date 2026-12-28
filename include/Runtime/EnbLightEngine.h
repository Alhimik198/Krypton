#pragma once

#include "Runtime/ScopedRuleStore.h"

#include "Runtime/EffectCommon.h"

#include <nlohmann/json_fwd.hpp>

namespace Krypton::Runtime
{
	using LightScope = EffectScope;

	enum class LightStyle
	{
		PureLight = 0,     // Near-invisible billboard: white RGB, almost transparent texture -> ENB light, no visible halo
		GlowAndLight = 1,  // Soft halo sprite using textures\effects\fxglowwhite01dark.dds + ENB light
		Darkness = 2       // textures\black.dds: ENB takes the light colour from the texture -> "black light" darkens the area
	};

	enum class LightAnimMode
	{
		Static = 0,
		Flicker = 1,
		Pulse = 2,
		ColorCycle = 3
	};

	struct EnbEmitter
	{
		std::string     name{ "Light 1" };
		LightStyle      style{ LightStyle::PureLight };
		float           offsetX{ 0.0f };
		float           offsetY{ 0.0f };
		float           offsetZ{ 20.0f };
		float           colorR{ 1.0f };
		float           colorG{ 0.72f };
		float           colorB{ 0.38f };
		float           intensity{ 2.0f };
		float           radius{ 120.0f };
		LightAnimMode   animMode{ LightAnimMode::Static };
		float           animSpeed{ 3.0f };
		float           animAmplitude{ 0.35f };
		float           flickerJitter{ 0.0f };
		float           color2R{ 1.0f };
		float           color2G{ 0.42f };
		float           color2B{ 0.12f };
		EffectCondition condition{};
		bool            enabled{ true };
	};

	struct EnbLightRecord
	{
		LightScope              scope{ LightScope::Reference };
		std::string             key;           // "0xLocal~Plugin.esp" for Ref/Base, or normalized lowercase TESModel path for ModelPath
		RE::FormID              formID{ 0 };   // Resolved runtime FormID for Reference/BaseForm
		std::string             displayName;
		bool                    enabled{ true };
		std::vector<EnbEmitter> emitters;
	};

	// Manages non-destructive attachment of multi-point animated/conditioned ENB ComplexParticleLights
	// onto in-world 3D scene graphs (no engine 4-light limit, live preview & JSON persistence).
	class EnbLightEngine
	{
	public:
		static constexpr std::string_view kLightNodeName = "Krypton_EnbLightRoot";
		static constexpr std::string_view kAuditionNodeName = "Krypton_EnbLight_Audition";

		static EnbLightEngine* GetSingleton();

		void SetModRules(std::vector<EnbLightRecord> a_rules);  // the layer brought by mods, see Building/ProjectRules.h

		// One item of a rule as the rule file has it.
		static nlohmann::json ItemToJson(const EnbEmitter& a_item);
		static EnbEmitter ItemFromJson(const nlohmann::json& a_j);

		// Generates/validates internal minimal SSE ENB NIF templates, registers them with
		// BSResource / BSModelDB, and loads Krypton_Lights.json. Main thread only.
		void Initialize();

		bool IsReady() const { return templatesReady_; }
		bool HasAnyLight() const { return hasAnyLight_.load(std::memory_order_relaxed); }
		bool HasAnimatedLights() const { return hasAnimated_.load(std::memory_order_relaxed); }
		bool HasConditionedLights() const { return hasConditioned_.load(std::memory_order_relaxed); }

		// Clones the internal preloaded NiAlphaProperty with smooth SrcAlpha/InvSrcAlpha blending.
		RE::NiPointer<RE::NiAlphaProperty> CloneDefaultAlphaProperty() const;

		// Fast predicate safe to call from Load3D hook.
		bool ShouldAttachToRef(const RE::TESObjectREFR* a_ref) const;

		// Applies (or detaches) the effective light rule onto `a_ref`'s loaded 3D. Main thread only.
		bool ApplyToRef(RE::TESObjectREFR* a_ref);
		bool ApplyToHandle(RE::ObjectRefHandle a_handle);

		// Updates animated emitters (~20Hz) and time/cell conditions (~1Hz). Main thread only.
		void OnAnimationTick(float a_elapsedSec);
		void OnConditionTick();
		void ClearTrackedRefs();

		// Re-evaluates all currently loaded world references or a filtered subset. Main thread only.
		// Lights hanging on the object's model right now: world position and whether hidden. Main thread.
		std::vector<std::pair<RE::NiPoint3, bool>> Attached(RE::TESObjectREFR* a_ref) const;
		void RefreshAllLoaded();
		void RefreshMatchingLoaded(LightScope a_scope, std::string_view a_key, RE::FormID a_formID);

		// Non-committing transient preset audition ("Show" toggle)
		bool        ShowAuditionEmitter(RE::TESObjectREFR* a_ref, std::string_view a_label, const EnbEmitter& a_emitter);
		void        StopAudition();
		std::string GetAuditionPresetName() const;

		// --- Transient live preview (by RefID, lost on revert / close / load) ---
		void                          SetPreviewLight(RE::FormID a_refID, const EnbLightRecord& a_record);
		void                          ClearPreviewLight(RE::FormID a_refID);
		void                          ClearAllPreviews();
		std::optional<EnbLightRecord> GetPreviewLight(RE::FormID a_refID) const;

		// --- Persistent storage (Data\SKSE\Plugins\Krypton\Krypton_Lights.json) ---
		bool SaveRecord(const EnbLightRecord& a_record, std::string& a_outMessage);
		bool RemoveRecord(LightScope a_scope, std::string_view a_key, std::string& a_outMessage);

		std::optional<EnbLightRecord> FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const;
		std::optional<EnbLightRecord> FindPersistentRecord(LightScope a_scope, std::string_view a_key) const;
		std::vector<EnbLightRecord>   GetAllRecords() const;
		std::size_t                   GetPersistentCount() const;

		bool LoadConfig();
		bool SaveConfig(std::string& a_outMessage);

		static std::filesystem::path GetConfigFilePath();
		static std::filesystem::path GetBackupDir();
		static const char*           ScopeToString(LightScope a_scope);
		static const char*           StyleToString(LightStyle a_style);
		static const char*           AnimModeToString(LightAnimMode a_mode);
		static LightAnimMode         AnimModeFromString(std::string_view a_str);

		// Pure byte-level builder for minimal SSE ENB Particle Light NIF templates (5 blocks).
		static std::vector<std::uint8_t> BuildMinimalEnbNif(std::string_view a_texturePath);

	private:
		EnbLightEngine() = default;

		void                          RecomputeFastPathLocked();
		std::optional<EnbLightRecord> ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const;

		mutable std::shared_mutex                       mutex_;
		bool                                            templatesReady_{ false };
		std::atomic<bool>                               hasAnyLight_{ false };
		std::atomic<bool>                               hasAnimated_{ false };
		std::atomic<bool>                               hasConditioned_{ false };
		RE::NiPointer<RE::NiNode>                       pureProto_;
		RE::NiPointer<RE::NiNode>                       glowProto_;
		RE::NiPointer<RE::NiNode>                       darkProto_;
		ScopedRuleStore<EnbLightRecord>                       store_;  // previews + saved rules by scope
		std::unordered_set<RE::FormID>                  trackedAnimRefs_;
		std::unordered_set<RE::FormID>                  trackedCondRefs_;
		RE::FormID                                      auditionRefID_{ 0 };
		std::string                                     auditionPresetName_;
	};
}
