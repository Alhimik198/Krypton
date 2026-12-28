#pragma once

#include "Runtime/ScopedRuleStore.h"

#include "Runtime/EffectCommon.h"

#include <nlohmann/json_fwd.hpp>

namespace Krypton::Runtime
{
	struct VfxAttachment
	{
		std::string     name{ "FX 1" };
		std::string     nifPath;   // Normalized lowercase relative to Data\meshes\, no "meshes\" prefix
		float           offsetX{ 0.0f };
		float           offsetY{ 0.0f };
		float           offsetZ{ 0.0f };
		float           rotX{ 0.0f };  // Degrees
		float           rotY{ 0.0f };  // Degrees
		float           rotZ{ 0.0f };  // Degrees
		float           scale{ 1.0f };
		EffectCondition condition{};
		bool            enabled{ true };
		std::string     attachNode;  // name of a NiNode in the object's model; empty = model root
		// Color of the effect's own shaders: multiplies effect-shader base color / lighting emissive.
		float tintR{ 1.0f };
		float tintG{ 1.0f };
		float tintB{ 1.0f };
		float brightness{ 1.0f };  // effect baseColorScale / lighting emissiveMult multiplier
		float alpha{ 1.0f };       // effect-shader opacity multiplier

		bool HasColorChange() const
		{
			const auto off = [](float v) { return std::fabs(v - 1.0f) > 0.001f; };
			return off(tintR) || off(tintG) || off(tintB) || off(brightness) || off(alpha);
		}
	};

	struct VfxRule
	{
		EffectScope                scope{ EffectScope::Reference };
		std::string                key;
		RE::FormID                 formID{ 0 };
		std::string                displayName;
		bool                       enabled{ true };
		std::vector<VfxAttachment> attachments;
	};

	// Non-destructive 3D NIF/particle attachment manager (fire, smoke, mist, spells, custom mod FX).
	class VfxAttachEngine
	{
	public:
		static constexpr std::string_view kVfxRootName = "Krypton_VfxRoot";
		static constexpr std::string_view kAuditionNodeName = "Krypton_Vfx_Audition";

		static VfxAttachEngine* GetSingleton();

		void SetModRules(std::vector<VfxRule> a_rules);  // the layer brought by mods, see Building/ProjectRules.h

		// One item of a rule as the rule file has it.
		static nlohmann::json ItemToJson(const VfxAttachment& a_item);
		static VfxAttachment ItemFromJson(const nlohmann::json& a_j);

		void Initialize();
		bool HasAnyRule() const { return hasAny_.load(std::memory_order_relaxed); }
		bool HasConditionedRules() const { return hasConditioned_.load(std::memory_order_relaxed); }

		bool ShouldAttachToRef(const RE::TESObjectREFR* a_ref) const;
		bool ApplyToRef(RE::TESObjectREFR* a_ref);
		bool ApplyToHandle(RE::ObjectRefHandle a_handle);

		void OnConditionTick();
		void ClearTrackedRefs();
		void RefreshAllLoaded();
		void RefreshMatchingLoaded(EffectScope a_scope, std::string_view a_key, RE::FormID a_formID);

		// Non-committing transient audition preview ("Show" button)
		bool        ShowAudition(RE::TESObjectREFR* a_ref, std::string_view a_nifPath);
		void        StopAudition();
		std::string GetAuditionNifPath() const;
		// True when the NIF could not be loaded on the last attempt (missing file, broken path in a plugin).
		bool        HasLoadFailed(std::string_view a_nifPath) const;

		// Named NiNodes of the object's model an effect can be attached to (model root excluded).
		static std::vector<std::string> ListAttachNodes(RE::TESObjectREFR* a_ref);

		void                   SetPreviewRule(RE::FormID a_refID, const VfxRule& a_rule);
		void                   ClearPreviewRule(RE::FormID a_refID);
		void                   ClearAllPreviews();
		std::optional<VfxRule> GetPreviewRule(RE::FormID a_refID) const;

		bool SaveRecord(const VfxRule& a_rule, std::string& a_outMessage);
		bool RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage);

		std::optional<VfxRule> FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const;
		std::optional<VfxRule> FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const;
		std::vector<VfxRule>   GetAllRecords() const;
		std::size_t            GetPersistentCount() const;

		bool LoadConfig();
		bool SaveConfig(std::string& a_outMessage);

		static std::filesystem::path GetConfigFilePath();

	private:
		VfxAttachEngine() = default;

		void                   RecomputeFastPathLocked();
		std::optional<VfxRule> ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const;
		RE::NiPointer<RE::NiNode> LoadPrototype(std::string_view a_normNif);

		mutable std::shared_mutex                              mutex_;
		std::atomic<bool>                                      hasAny_{ false };
		std::atomic<bool>                                      hasConditioned_{ false };
		std::unordered_map<std::string, RE::NiPointer<RE::NiNode>> protoCache_;
		// NIFs that failed to load: retried only after this many seconds, so a broken path
		// does not redo disk lookups / BSA extraction on every Load3D of a matching ref.
		std::unordered_map<std::string, std::chrono::steady_clock::time_point> protoFailedAt_;
		ScopedRuleStore<VfxRule>                       store_;  // previews + saved rules by scope
		std::unordered_set<RE::FormID>                         trackedCondRefs_;
		RE::FormID                                             auditionRefID_{ 0 };
		std::string                                            auditionNifPath_;
	};
}
