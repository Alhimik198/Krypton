#pragma once

#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"

namespace Krypton::Assets
{
	struct LightPresetItem
	{
		std::string         name;
		std::string         category;
		Runtime::EnbEmitter emitter{};
		bool                builtin{ false };
	};

	struct MaterialPresetItem
	{
		std::string              name;
		std::string              category;
		Runtime::SubMeshOverride props{};
		bool                     builtin{ false };
	};

	struct VfxLibraryItem
	{
		std::string name;
		std::string category;
		std::string nifPath;    // Normalized without "meshes\" prefix
		std::string sourceMod;  // "Vanilla", mod/plugin name, or BSA name
		bool        builtin{ false };
	};

	struct ShaderLibraryItem
	{
		std::string name;
		std::string formSpec;   // 0xLocal~Plugin.esp
		std::string editorID;
		std::string plugin;
		std::string category;
		RE::FormID  formID{ 0 };
	};

	struct SoundLibraryItem
	{
		std::string name;
		std::string formSpec;
		std::string editorID;
		std::string plugin;
		std::string category;
		bool        isLooping{ false };
		RE::FormID  formID{ 0 };
	};

	struct NearbyFxHit
	{
		RE::FormID  refFormID{ 0 };
		std::string displayName;
		std::string nifPath;
		std::string sourcePlugin;
		float       distance{ 0.0f };
		bool        hasParticlesOrEffect{ false };
	};

	struct NearbySoundHit
	{
		RE::FormID  refFormID{ 0 };
		std::string objectName;
		std::string soundSpec;
		std::string soundName;
		RE::FormID  soundFormID{ 0 };
		float       distance{ 0.0f };
		bool        isLooping{ false };
	};

	struct VfxSearchHit
	{
		std::string nifPath;
		std::string displayName;
		std::string source;
	};

	// Manages user-collected + built-in preset libraries of VFX NIFs, EffectShaders, and 3D Sounds
	// persisted in Data\SKSE\Plugins\Krypton\Krypton_Library.json.
	class EffectLibrary
	{
	public:
		static EffectLibrary* GetSingleton();

		void Initialize();
		bool Load();
		bool Save(std::string& a_outError);

		static std::filesystem::path GetLibraryFilePath();

		// --- VFX NIF items ---
		std::vector<VfxLibraryItem> GetVfxItems() const;
		bool                        AddVfxItem(const VfxLibraryItem& a_item, std::string& a_outMsg);
		bool                        RemoveVfxItem(std::string_view a_nifPath, std::string& a_outMsg);
		bool                        ContainsVfx(std::string_view a_nifPath) const;

		// --- Favorite EffectShaders ---
		std::vector<ShaderLibraryItem> GetShaderFavorites() const;
		bool                           AddShaderFavorite(const ShaderLibraryItem& a_item, std::string& a_outMsg);
		bool                           RemoveShaderFavorite(std::string_view a_formSpec, std::string& a_outMsg);
		bool                           ContainsShader(std::string_view a_formSpec) const;

		// --- Favorite Sounds ---
		std::vector<SoundLibraryItem> GetSoundFavorites() const;
		bool                          AddSoundFavorite(const SoundLibraryItem& a_item, std::string& a_outMsg);
		bool                          RemoveSoundFavorite(std::string_view a_formSpec, std::string& a_outMsg);
		bool                          ContainsSound(std::string_view a_formSpec) const;

		// --- Light Presets ---
		std::vector<LightPresetItem> GetLightPresets() const;
		bool                         AddLightPreset(const LightPresetItem& a_item, std::string& a_outMsg);
		bool                         RemoveLightPreset(std::string_view a_name, std::string& a_outMsg);

		// --- Material Presets ---
		std::vector<MaterialPresetItem> GetMaterialPresets() const;
		bool                            AddMaterialPreset(const MaterialPresetItem& a_item, std::string& a_outMsg);
		bool                            RemoveMaterialPreset(std::string_view a_name, std::string& a_outMsg);

		// Built-in entries can't be deleted, but Remove* hides them (kept in the library file);
		// these count and bring back the hidden ones.
		std::size_t HiddenBuiltinCount() const;
		bool        RestoreBuiltins(std::string& a_outMsg);

		// --- In-world Collectors & Catalog Search ---
		// ScanNearby* / ScanTargetFx require the Skyrim main thread.
		// SearchGameVfxNifs queries pre-indexed forms + BsaIndex and is safe from any thread.
		static std::vector<NearbyFxHit>    ScanNearbyFx(RE::TESObjectREFR* a_origin, float a_radius = 1200.0f);
		static std::vector<NearbyFxHit>    ScanTargetFx(RE::TESObjectREFR* a_target);
		static std::vector<NearbySoundHit> ScanNearbySounds(RE::TESObjectREFR* a_origin, float a_radius = 1500.0f);
		static std::vector<VfxSearchHit>   SearchGameVfxNifs(std::string_view a_query, std::size_t a_limit = 150);

	private:
		EffectLibrary() = default;

		struct FormVfxCatalogEntry
		{
			std::string nifPath;
			std::string displayName;
			std::string source;
			std::string searchBlobLower;
		};

		void BuildBuiltins();
		void BuildFormVfxCatalog();

		mutable std::shared_mutex        mutex_;
		std::vector<VfxLibraryItem>      builtinVfx_;
		std::vector<VfxLibraryItem>      userVfx_;
		std::vector<ShaderLibraryItem>   userShaders_;
		std::vector<SoundLibraryItem>    userSounds_;
		std::vector<LightPresetItem>     builtinLights_;
		std::vector<LightPresetItem>     userLights_;
		std::vector<MaterialPresetItem>  builtinMaterials_;
		std::vector<MaterialPresetItem>  userMaterials_;
		std::vector<FormVfxCatalogEntry> formVfxCatalog_;
		std::set<std::string>            hiddenBuiltins_;  // "vfx:<nif>", "light:<name>", "material:<name>" (lower case)
		bool                             formVfxBuilt_{ false };
	};
}
