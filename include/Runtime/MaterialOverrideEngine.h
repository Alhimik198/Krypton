#pragma once

#include "Runtime/ScopedRuleStore.h"

#include "Runtime/EffectCommon.h"

#include <nlohmann/json_fwd.hpp>
#include "Runtime/TextureSlots.h"

namespace Krypton::Runtime
{
	using TextureSlots = std::array<std::string, kTextureSlots>;  // "" = keep the model's texture

	struct SubMeshInfo
	{
		std::uint32_t index{ 0 };
		std::string   name;
		std::string   shaderKind;   // "Lighting", "Effect", "None"
		std::string   diffuseTex;
		bool          isCulled{ false };
		float         emissiveR{ 0.0f };
		float         emissiveG{ 0.0f };
		float         emissiveB{ 0.0f };
		float         emissiveMult{ 1.0f };
		float         specularR{ 1.0f };
		float         specularG{ 1.0f };
		float         specularB{ 1.0f };
		float         specularPower{ 30.0f };
		float         specularStrength{ 1.0f };
		float         envMapScale{ 1.0f };
		bool          hasEnvMap{ false };
		float         alpha{ 1.0f };
		bool          snowFlag{ false };
		bool          twoSided{ false };
		TextureSlots  textures;  // current texture set paths (Lighting only), "textures\\...\\x.dds"
		bool          pbr{ false };            // Community Shaders PBR (textures\pbr\...): other slot layout
		bool          maybeComplex{ false };   // environment map + mask: may be ENB Complex Material
		int           feature{ 0 };            // BSShaderMaterial::Feature of the lighting material
		std::string   effectTexture;           // Effect shader: its source texture
	};

	struct SubMeshOverride
	{
		std::int32_t shapeIndex{ -1 };   // -1 matches all if shapeName=="*"
		std::string  shapeName;
		bool         hidden{ false };
		bool         overrideEmissive{ false };
		float        emissiveR{ 1.0f };
		float        emissiveG{ 0.8f };
		float        emissiveB{ 0.4f };
		float        emissiveMult{ 2.0f };
		bool         overrideSpecular{ false };
		float        specularR{ 1.0f };
		float        specularG{ 1.0f };
		float        specularB{ 1.0f };
		float        specularPower{ 30.0f };
		float        specularStrength{ 1.0f };
		bool         overrideEnvMap{ false };
		float        envMapScale{ 1.0f };
		bool         overrideAlpha{ false };
		float        alpha{ 1.0f };
		bool         disableSnow{ false };
		bool         forceTwoSided{ false };
		TextureSlots textures;  // replaced texture paths ("" = keep); Lighting shader only
		// Switch the shader to use newly filled slots (glow map, height/parallax, environment map)
		// when the model's material is a plain one. Off: only the image changes.
		bool         linkShader{ true };
		// Texture coordinates: offset / scale, and a scroll speed (units per second, 0 = still).
		bool         overrideUV{ false };
		float        uvOffsetU{ 0.0f };
		float        uvOffsetV{ 0.0f };
		float        uvScaleU{ 1.0f };
		float        uvScaleV{ 1.0f };
		float        uvScrollU{ 0.0f };
		float        uvScrollV{ 0.0f };
		// When the part's edits are active (otherwise the part looks as in the model).
		EffectCondition condition{};
		bool         enabled{ true };

		bool HasTextures() const
		{
			return std::ranges::any_of(textures, [](const std::string& a_t) { return !a_t.empty(); });
		}
	};

	struct MaterialRule
	{
		EffectScope                  scope{ EffectScope::Reference };
		std::string                  key;
		RE::FormID                   formID{ 0 };
		std::string                  displayName;
		bool                         enabled{ true };
		std::vector<SubMeshOverride> parts;
	};

	// Non-destructive runtime material & mesh-part visibility editor (BSLightingShaderProperty /
	// BSEffectShaderProperty / SetAppCulled), keyed with per-3D-instance original snapshots.
	class MaterialOverrideEngine
	{
	public:
		static MaterialOverrideEngine* GetSingleton();

		void SetModRules(std::vector<MaterialRule> a_rules);  // the layer brought by mods, see Building/ProjectRules.h

		// One item of a rule as the rule file has it.
		static nlohmann::json ItemToJson(const SubMeshOverride& a_item);
		static SubMeshOverride ItemFromJson(const nlohmann::json& a_j);

		void Initialize();
		bool HasAnyRule() const { return hasAny_.load(std::memory_order_relaxed); }

		bool ShouldApplyToRef(const RE::TESObjectREFR* a_ref) const;
		bool ApplyToRef(RE::TESObjectREFR* a_ref);
		bool ApplyToHandle(RE::ObjectRefHandle a_handle);

		static std::vector<SubMeshInfo> InspectSubMeshes(RE::TESObjectREFR* a_ref);

		// Blinks one part of the model for about a second so the user sees which part a list row is.
		// Main thread; TickFlash() is driven from the overlay's 50 ms tick while IsFlashing().
		void FlashSubMesh(RE::FormID a_refID, std::uint32_t a_index);
		void TickFlash();
		bool IsFlashing() const { return flashActive_.load(std::memory_order_relaxed); }

		// UV scrolling: advanced every frame while some applied part scrolls. Main thread.
		bool HasScrolling() const { return hasScrolling_.load(std::memory_order_relaxed); }
		void OnScrollTick(float a_elapsedSeconds);

		// Parts with a day / night / interior condition: re-applied when the condition flips. Main thread.
		bool HasConditionedRules() const { return hasConditioned_.load(std::memory_order_relaxed); }
		void OnConditionTick();

		void RefreshAllLoaded();
		void RefreshMatchingLoaded(EffectScope a_scope, std::string_view a_key, RE::FormID a_formID);

		void ClearOriginalsForRef(RE::FormID a_refID);
		void ClearAllOriginals();

		void                       SetPreviewRule(RE::FormID a_refID, const MaterialRule& a_rule);
		void                       ClearPreviewRule(RE::FormID a_refID);
		void                       ClearAllPreviews();
		std::optional<MaterialRule> GetPreviewRule(RE::FormID a_refID) const;

		bool SaveRecord(const MaterialRule& a_rule, std::string& a_outMessage);
		bool RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage);

		std::optional<MaterialRule> FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const;
		std::optional<MaterialRule> FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const;
		std::vector<MaterialRule>   GetAllRecords() const;
		std::size_t                 GetPersistentCount() const;

		bool LoadConfig();
		bool SaveConfig(std::string& a_outMessage);

		static std::filesystem::path GetConfigFilePath();

	private:
		MaterialOverrideEngine() = default;

		struct OriginalGeoState
		{
			std::uint32_t                    index{ 0 };
			bool                             wasCulled{ false };
			std::uint64_t                    origFlags{ 0 };
			float                            origPropAlpha{ 1.0f };
			bool                             hadEmissiveColor{ false };
			bool                             weAllocEmissive{ false };
			RE::NiColor                      origEmissive{};
			float                            origEmissiveMult{ 1.0f };
			bool                             hadAlphaProp{ false };
			bool                             texSwapped{ false };  // a texture set was replaced: restore needs SetupGeometry
			// Private uncached clone (hashKey = -1, never registered in Skyrim's global shader material hash table).
			RE::BSShaderMaterial*            origMaterialClone{ nullptr };
		};

		struct CapturedRefOriginals
		{
			std::uintptr_t                rootPtr{ 0 };
			std::vector<OriginalGeoState> geos;
		};

		void                        RecomputeFastPathLocked();
		std::optional<MaterialRule> ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const;
		static void                 ReleaseSnapshot(CapturedRefOriginals& a_snap);

		struct FlashState
		{
			RE::NiPointer<RE::BSGeometry>         geo;
			bool                                  origCulled{ false };
			std::chrono::steady_clock::time_point start{};
		};
		FlashState        flash_;
		std::atomic<bool> flashActive_{ false };

		struct ScrollEntry
		{
			RE::FormID                    refID{ 0 };
			RE::NiPointer<RE::BSGeometry> geo;
			float                         baseU{ 0.0f }, baseV{ 0.0f };
			float                         speedU{ 0.0f }, speedV{ 0.0f };
		};
		std::vector<ScrollEntry> scrolls_;  // main thread only
		std::atomic<bool>        hasScrolling_{ false };

		std::unordered_map<RE::FormID, std::uint64_t> condState_;  // ref -> bitmask of parts whose condition held; main thread
		std::atomic<bool>                             hasConditioned_{ false };

		mutable std::shared_mutex                                mutex_;
		std::atomic<bool>                                        hasAny_{ false };
		std::unordered_map<RE::FormID, CapturedRefOriginals>     originalsByRef_;
		ScopedRuleStore<MaterialRule>                       store_;  // previews + saved rules by scope
	};
}
