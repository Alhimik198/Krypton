#pragma once

#include "UI/Localization.h"

#include <nlohmann/json_fwd.hpp>

// View modes: ways to look at the world (what each object is made of, what it sounds like, which
// plugin it comes from...). The modes, their filters and options live here and are kept in
// Data/SKSE/Plugins/Krypton/Krypton_ViewModes.json. Modes and options come from X-Ray (same author).

namespace Krypton::Vision
{
	enum class VisionMode : std::uint8_t
	{
		ObjectInfo = 0,
		SceneGraph,
		Physics,
		Material,
		AIPerception,
		Animation,
		Audio,
		WorldCells,
		ObjectBounds,
		ReferenceLinks,
		NavMesh,
		Lights,
		TriggersZones,
		OcclusionRooms,
		ScriptsOverrides,
		BosSwaps,
		PluginColors,  // Krypton: every object glows in the color of its plugin
		Count
	};

	constexpr const char* VisionModeName(VisionMode a_mode)
	{
		switch (a_mode) {
		case VisionMode::ObjectInfo: return UI::TrN("Object info");
		case VisionMode::SceneGraph: return UI::TrN("Model parts");
		case VisionMode::Physics: return UI::TrN("Physics");
		case VisionMode::Material: return UI::TrN("Materials");
		case VisionMode::AIPerception: return UI::TrN("What NPCs see and hear");
		case VisionMode::Animation: return UI::TrN("Animation");
		case VisionMode::Audio: return UI::TrN("Sounds");
		case VisionMode::WorldCells: return UI::TrN("Cells");
		case VisionMode::ObjectBounds: return UI::TrN("Object bounds");
		case VisionMode::ReferenceLinks: return UI::TrN("Links between objects");
		case VisionMode::NavMesh: return UI::TrN("Navmesh");
		case VisionMode::Lights: return UI::TrN("Lights");
		case VisionMode::TriggersZones: return UI::TrN("Triggers and markers");
		case VisionMode::OcclusionRooms: return UI::TrN("Rooms and occlusion");
		case VisionMode::ScriptsOverrides: return UI::TrN("Scripts and overrides");
		case VisionMode::BosSwaps: return UI::TrN("BOS swaps");
		case VisionMode::PluginColors: return UI::TrN("Plugin colors");
		default: return "Unknown";
		}
	}

	constexpr const char* VisionModeKey(VisionMode a_mode)
	{
		switch (a_mode) {
		case VisionMode::ObjectInfo: return "object_info";
		case VisionMode::SceneGraph: return "scene_graph";
		case VisionMode::Physics: return "physics";
		case VisionMode::Material: return "material";
		case VisionMode::AIPerception: return "ai_perception";
		case VisionMode::Animation: return "animation";
		case VisionMode::Audio: return "audio";
		case VisionMode::WorldCells: return "world_cells";
		case VisionMode::ObjectBounds: return "object_bounds";
		case VisionMode::ReferenceLinks: return "reference_links";
		case VisionMode::NavMesh: return "navmesh";
		case VisionMode::Lights: return "lights";
		case VisionMode::TriggersZones: return "triggers_zones";
		case VisionMode::OcclusionRooms: return "occlusion_rooms";
		case VisionMode::ScriptsOverrides: return "scripts_overrides";
		case VisionMode::BosSwaps: return "bos_swaps";
		case VisionMode::PluginColors: return "plugin_colors";
		default: return "unknown";
		}
	}

	enum class ObjectTypeBit : std::uint8_t
	{
		None       = 0,
		Statics    = 1u << 0,
		Actors     = 1u << 1,
		Containers = 1u << 2,
		Activators = 1u << 3,
		Items      = 1u << 4,
		Lights     = 1u << 5,
		Doors      = 1u << 6,
		Other      = 1u << 7,
		All        = 0xFFu
	};

	inline std::uint8_t ClassifyFormTypeBit(RE::FormType a_type) noexcept
	{
		switch (a_type) {
		case RE::FormType::Static:
		case RE::FormType::StaticCollection:
		case RE::FormType::MovableStatic:
		case RE::FormType::Tree:
		case RE::FormType::Flora:
		case RE::FormType::Furniture:
			return static_cast<std::uint8_t>(ObjectTypeBit::Statics);
		case RE::FormType::NPC:
		case RE::FormType::ActorCharacter:
			return static_cast<std::uint8_t>(ObjectTypeBit::Actors);
		case RE::FormType::Container:
			return static_cast<std::uint8_t>(ObjectTypeBit::Containers);
		case RE::FormType::Activator:
		case RE::FormType::TalkingActivator:
			return static_cast<std::uint8_t>(ObjectTypeBit::Activators);
		case RE::FormType::Misc:
		case RE::FormType::Weapon:
		case RE::FormType::Armor:
		case RE::FormType::Book:
		case RE::FormType::Ingredient:
		case RE::FormType::AlchemyItem:
		case RE::FormType::Ammo:
		case RE::FormType::SoulGem:
		case RE::FormType::KeyMaster:
		case RE::FormType::Scroll:
			return static_cast<std::uint8_t>(ObjectTypeBit::Items);
		case RE::FormType::Light:
			return static_cast<std::uint8_t>(ObjectTypeBit::Lights);
		case RE::FormType::Door:
			return static_cast<std::uint8_t>(ObjectTypeBit::Doors);
		default:
			return static_cast<std::uint8_t>(ObjectTypeBit::Other);
		}
	}

	struct VisionLayerConfig
	{
		std::uint8_t typeMask{ 0xFFu };
		float        maxDistance{ 0.0f };   // <= 0.0f -> inherit global VisionSettings::maxDistance
		float        fillOpacity{ -1.0f };  // < 0.0f  -> inherit global VisionSettings::fillOpacity
		bool         showLabels{ true };
		bool         showGeometry{ true };

		bool operator==(const VisionLayerConfig&) const = default;
	};

	constexpr VisionLayerConfig DefaultLayerConfig(VisionMode a_mode) noexcept
	{
		using B = ObjectTypeBit;
		const auto maskAdo = static_cast<std::uint8_t>(
			static_cast<std::uint8_t>(B::Activators) |
			static_cast<std::uint8_t>(B::Doors) |
			static_cast<std::uint8_t>(B::Other));
		switch (a_mode) {
		case VisionMode::AIPerception:
			return { static_cast<std::uint8_t>(B::Actors), 0.0f, -1.0f, false, true };
		case VisionMode::Lights:
			return { static_cast<std::uint8_t>(B::Lights), 0.0f, -1.0f, false, true };
		case VisionMode::Audio:
			return { 0xFFu, 0.0f, -1.0f, true, true };
		case VisionMode::PluginColors:
			return { 0xFFu, 0.0f, -1.0f, false, true };
		case VisionMode::Animation:
			return { static_cast<std::uint8_t>(static_cast<std::uint8_t>(B::Actors) | maskAdo), 0.0f, -1.0f, true, true };
		case VisionMode::NavMesh:
			return { 0xFFu, 3000.0f, -1.0f, true, true };
		case VisionMode::TriggersZones:
		case VisionMode::OcclusionRooms:
			return { maskAdo, 0.0f, -1.0f, true, true };
		default:
			return { 0xFFu, 0.0f, -1.0f, true, true };
		}
	}

	inline std::array<VisionLayerConfig, static_cast<std::size_t>(VisionMode::Count)> MakeDefaultLayerConfigs() noexcept
	{
		std::array<VisionLayerConfig, static_cast<std::size_t>(VisionMode::Count)> out{};
		for (std::size_t i = 0; i < out.size(); ++i) {
			out[i] = DefaultLayerConfig(static_cast<VisionMode>(i));
		}
		return out;
	}

	struct VisionSettings
	{
		bool  masterEnabled{ false };
		bool  showWhenMenuClosed{ false };
		float maxDistance{ 2500.0f };
		bool  fovOnly{ true };
		int   density{ 1 };  // 0 = Low, 1 = Medium, 2 = High
		int   maxObjects{ 48 };
		bool  avoidOverlap{ false };
		bool  showLeaderLines{ true };
		float fillOpacity{ 0.16f };  // Translucent fill for 3D sectors/volumes/navmesh (0.0 .. 0.50)

		// Independent layer toggles & per-layer object type / range / opacity / label / geometry filters
		std::array<bool, static_cast<std::size_t>(VisionMode::Count)> modes{
			false
		};
		std::array<VisionLayerConfig, static_cast<std::size_t>(VisionMode::Count)> layers{ MakeDefaultLayerConfigs() };

		// Per-mode sub-options
		bool  boundsShowAxes{ true };
		bool  sceneGraphShowHidden{ false };
		bool  aiFlatGroundMode{ true };
		bool  aiShowCone{ true };
		bool  aiShowMaxVision{ false };
		bool  aiShowHearingDisc{ true };
		bool  aiShowBaselineHearing{ true };
		bool  aiShowHearingSphere{ false };
		bool  aiShowDetectionBadge{ true };
		bool  aiShowTargetLine{ true };
		bool  aiShowLosRay{ false };
		bool  aiOnlySelectedNpc{ false };
		float aiProximityDistance{ 750.0f };
		int   aiMaxNearbyNpcs{ 4 };
		bool  audioShowDynamicSounds{ false };
		bool  audioShowStaticRadii{ false };
		bool  audioShowInvisibleCores{ true };
		bool  lightsShowRadii{ true };
		bool  lightsShowInvisibleCores{ true };
		bool  physicsShowAABB{ true };
		bool  physicsShowExactShapes{ true };
		bool  colorByPlugin{ false };
		bool  showRadar{ false };
		float radarZoom{ 1.5f };
		bool  radarRotateWithPlayer{ true };
		bool  worldShowCellGrid{ true };
		bool  worldShowTelemetryHud{ true };
		bool  linksShowTeleports{ true };
		float navMeshMaxDistance{ 3000.0f };
		int   navMeshMaxTriangles{ 2500 };
		bool  navMeshShowBorders{ true };
		bool  navMeshShowCover{ false };
		bool  navMeshShowPortals{ true };
		bool  pluginLastChange{ false };  // plugin colors: by the last plugin that changed the object, not the one that added it

		bool operator==(const VisionSettings&) const = default;

		float EffectiveLayerDistance(VisionMode a_mode) const noexcept
		{
			const auto& lc = layers[static_cast<std::size_t>(a_mode)];
			if (lc.maxDistance > 1.0f) {
				return lc.maxDistance;
			}
			return (a_mode == VisionMode::NavMesh) ? navMeshMaxDistance : maxDistance;
		}

		float EffectiveLayerOpacity(VisionMode a_mode) const noexcept
		{
			const auto& lc = layers[static_cast<std::size_t>(a_mode)];
			const float raw = (lc.fillOpacity >= 0.0f) ? lc.fillOpacity : fillOpacity;
			return std::clamp(raw, 0.0f, 0.50f);
		}

		bool LayerAcceptsType(VisionMode a_mode, RE::FormType a_type) const noexcept
		{
			return (layers[static_cast<std::size_t>(a_mode)].typeMask & ClassifyFormTypeBit(a_type)) != 0;
		}

		void ResetLayerConfig(VisionMode a_mode) noexcept
		{
			layers[static_cast<std::size_t>(a_mode)] = DefaultLayerConfig(a_mode);
			if (a_mode == VisionMode::NavMesh) {
				navMeshMaxDistance = layers[static_cast<std::size_t>(a_mode)].maxDistance;
			}
		}

		void ApplyMaskToAllLayers(std::uint8_t a_mask) noexcept
		{
			for (auto& lc : layers) {
				lc.typeMask = a_mask;
			}
		}
	};

	class VisionConfig
	{
	public:
		static VisionConfig* GetSingleton();

		void Load();       // once, at startup
		void SaveAsync();  // worker thread

		VisionSettings GetVision() const;
		// Saved to disk about a second after the last change (see MaybeSave).
		void SetVision(const VisionSettings& a_vision);
		void ApplyProfile(std::string_view a_profileName);
		// For scripts (API/SpfWorldCommands.cpp): shown at once, never written to disk. The first one keeps the
		// player's settings aside; EndScripted() puts them back with every mode off.
		void SetScripted(const VisionSettings& a_vision);
		void EndScripted();
		bool IsScripted() const;
		static nlohmann::json OptionsJson(const VisionSettings& a_s);
		// Sets one option by the name OptionsJson has. False: no such option, or a value of another kind.
		static bool SetOption(VisionSettings& a_s, std::string_view a_name, const nlohmann::json& a_value);
		// Render thread, every frame: writes pending changes once they settle.
		void MaybeSave();

		std::uint32_t Revision() const noexcept { return revision_.load(std::memory_order_relaxed); }  // grows when a change needs a new scan, not for looks alone

		// Lock-free checks for every frame.
		bool IsVisionOrRadarEnabled() const noexcept { return master_.load(std::memory_order_relaxed) || radar_.load(std::memory_order_relaxed); }
		// Whether something needs the world to be read (plugin colors read it themselves).
		bool NeedsScan() const noexcept
		{
			constexpr auto kOwn = 1u << static_cast<std::uint32_t>(VisionMode::PluginColors);
			return radar_.load(std::memory_order_relaxed) || (master_.load(std::memory_order_relaxed) && (modeMask_.load(std::memory_order_relaxed) & ~kOwn) != 0);
		}
		bool IsHudOverlayActive() const noexcept { return keepActive_.load(std::memory_order_relaxed) && IsVisionOrRadarEnabled(); }
		bool IsAiLosRayActive() const noexcept { return aiLos_.load(std::memory_order_relaxed); }
		bool IsModeOn(VisionMode a_mode) const noexcept
		{
			return master_.load(std::memory_order_relaxed) && (modeMask_.load(std::memory_order_relaxed) & (1u << static_cast<std::uint32_t>(a_mode))) != 0;
		}

	private:
		VisionConfig() = default;
		void SyncLocked();
		void PutLocked(const VisionSettings& a_vision);

		mutable std::mutex                    lock_;
		VisionSettings                        settings_;
		std::optional<VisionSettings>         players_;  // while a script shows its own
		std::atomic<bool>                     dirty_{ false };
		std::atomic<std::int64_t>             dirtySinceMs_{ 0 };
		std::atomic<bool>                     master_{ false };
		std::atomic<bool>                     radar_{ false };
		std::atomic<bool>                     keepActive_{ false };
		std::atomic<bool>                     aiLos_{ false };
		std::atomic<std::uint32_t>            modeMask_{ 0 };
		std::atomic<std::uint32_t>            revision_{ 1 };
	};
}
