#pragma once

#include "Runtime/ScopedRuleStore.h"

#include "Runtime/EffectCommon.h"

#include <nlohmann/json_fwd.hpp>

namespace Krypton::Runtime
{
	struct ShaderCatalogEntry
	{
		RE::FormID  formID{ 0 };
		std::string formSpec;
		std::string editorID;
		std::string plugin;
		std::string category;
		bool        hasFill{ true };
		bool        hasParticles{ false };
		float       r{ 1.0f };
		float       g{ 1.0f };
		float       b{ 1.0f };
	};

	struct ActiveShaderHit
	{
		RE::FormID  targetRefID{ 0 };
		std::string targetName;
		RE::FormID  shaderFormID{ 0 };
		std::string formSpec;
		std::string editorID;
		std::string plugin;
		float       distance{ 0.0f };
	};

	struct EffectShaderEntry
	{
		std::string     shaderSpec;
		std::string     shaderName;
		RE::FormID      shaderFormID{ 0 };
		EffectCondition condition{};
		bool            enabled{ true };
	};

	struct EffectShaderRule
	{
		EffectScope                    scope{ EffectScope::Reference };
		std::string                    key;
		RE::FormID                     formID{ 0 };
		std::string                    displayName;
		bool                           enabled{ true };
		std::vector<EffectShaderEntry> shaders;
	};

	// Manages persistent and preview attachment of native TESEffectShader overlays onto world refs.
	class EffectShaderEngine
	{
	public:
		static EffectShaderEngine* GetSingleton();

		void SetModRules(std::vector<EffectShaderRule> a_rules);  // the layer brought by mods, see Building/ProjectRules.h

		// One item of a rule as the rule file has it.
		static nlohmann::json ItemToJson(const EffectShaderEntry& a_item);
		static EffectShaderEntry ItemFromJson(const nlohmann::json& a_j);

		void Initialize();
		bool HasAnyRule() const { return hasAny_.load(std::memory_order_relaxed); }
		bool HasConditionedRules() const { return hasConditioned_.load(std::memory_order_relaxed); }

		const std::vector<ShaderCatalogEntry>& GetCatalog();
		static std::vector<ActiveShaderHit>    CollectActiveShaders(RE::TESObjectREFR* a_target, float a_nearbyRadius = 1200.0f);

		bool ShouldApplyToRef(const RE::TESObjectREFR* a_ref) const;
		bool ApplyToRef(RE::TESObjectREFR* a_ref);
		bool ApplyToHandle(RE::ObjectRefHandle a_handle);

		void OnConditionTick();
		void ClearRuntimeState();

		void RefreshAllLoaded();
		void RefreshMatchingLoaded(EffectScope a_scope, std::string_view a_key, RE::FormID a_formID);

		// Non-committing transient audition preview ("Show" button)
		bool       ShowAudition(RE::TESObjectREFR* a_ref, RE::FormID a_shaderID);
		void       StopAudition();
		RE::FormID GetAuditionShaderID() const;

		void                            SetPreviewRule(RE::FormID a_refID, const EffectShaderRule& a_rule);
		void                            ClearPreviewRule(RE::FormID a_refID);
		void                            ClearAllPreviews();
		std::optional<EffectShaderRule> GetPreviewRule(RE::FormID a_refID) const;

		bool SaveRecord(const EffectShaderRule& a_rule, std::string& a_outMessage);
		bool RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage);

		std::optional<EffectShaderRule> FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const;
		std::optional<EffectShaderRule> FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const;
		std::vector<EffectShaderRule>   GetAllRecords() const;
		std::size_t                     GetPersistentCount() const;

		bool LoadConfig();
		bool SaveConfig(std::string& a_outMessage);

		static std::filesystem::path GetConfigFilePath();

	private:
		EffectShaderEngine() = default;

		void                            EnsureCatalogBuilt();
		void                            RecomputeFastPathLocked();
		std::optional<EffectShaderRule> ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const;

		mutable std::shared_mutex                                   mutex_;
		std::atomic<bool>                                           hasAny_{ false };
		std::atomic<bool>                                           hasConditioned_{ false };
		std::atomic<bool>                                           catalogBuilt_{ false };
		std::vector<ShaderCatalogEntry>                             catalog_;
		std::unordered_map<RE::FormID, std::vector<RE::FormID>>     appliedByRef_;
		ScopedRuleStore<EffectShaderRule>                       store_;  // previews + saved rules by scope
		std::unordered_set<RE::FormID>                              trackedCondRefs_;
		RE::FormID                                                  auditionRefID_{ 0 };
		std::atomic<RE::FormID>                                     auditionShaderID_{ 0 };
	};
}
