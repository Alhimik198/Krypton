#include "Vision/VisionConfig.h"
#include "Runtime/EffectCommon.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

namespace Krypton::Vision
{
	namespace
	{
		std::filesystem::path ConfigPath()
		{
			return Runtime::GetKryptonSettingsDir() / "Krypton_ViewModes.json";
		}

		std::int64_t NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// Every plain option by name. The main switch and the radar are left out: they always start off.
		template <class S, class F>
		void ForEachOption(S& a_s, F a_fn)
		{
			a_fn("showWhenMenuClosed", a_s.showWhenMenuClosed);
			a_fn("maxDistance", a_s.maxDistance);
			a_fn("fovOnly", a_s.fovOnly);
			a_fn("density", a_s.density);
			a_fn("maxObjects", a_s.maxObjects);
			a_fn("avoidOverlap", a_s.avoidOverlap);
			a_fn("showLeaderLines", a_s.showLeaderLines);
			a_fn("fillOpacity", a_s.fillOpacity);
			a_fn("boundsShowAxes", a_s.boundsShowAxes);
			a_fn("sceneGraphShowHidden", a_s.sceneGraphShowHidden);
			a_fn("aiFlatGroundMode", a_s.aiFlatGroundMode);
			a_fn("aiShowCone", a_s.aiShowCone);
			a_fn("aiShowMaxVision", a_s.aiShowMaxVision);
			a_fn("aiShowHearingDisc", a_s.aiShowHearingDisc);
			a_fn("aiShowBaselineHearing", a_s.aiShowBaselineHearing);
			a_fn("aiShowHearingSphere", a_s.aiShowHearingSphere);
			a_fn("aiShowDetectionBadge", a_s.aiShowDetectionBadge);
			a_fn("aiShowTargetLine", a_s.aiShowTargetLine);
			a_fn("aiShowLosRay", a_s.aiShowLosRay);
			a_fn("aiOnlySelectedNpc", a_s.aiOnlySelectedNpc);
			a_fn("aiProximityDistance", a_s.aiProximityDistance);
			a_fn("aiMaxNearbyNpcs", a_s.aiMaxNearbyNpcs);
			a_fn("audioShowDynamicSounds", a_s.audioShowDynamicSounds);
			a_fn("audioShowStaticRadii", a_s.audioShowStaticRadii);
			a_fn("audioShowInvisibleCores", a_s.audioShowInvisibleCores);
			a_fn("lightsShowRadii", a_s.lightsShowRadii);
			a_fn("lightsShowInvisibleCores", a_s.lightsShowInvisibleCores);
			a_fn("physicsShowAABB", a_s.physicsShowAABB);
			a_fn("physicsShowExactShapes", a_s.physicsShowExactShapes);
			a_fn("colorByPlugin", a_s.colorByPlugin);
			a_fn("radarZoom", a_s.radarZoom);
			a_fn("radarRotateWithPlayer", a_s.radarRotateWithPlayer);
			a_fn("worldShowCellGrid", a_s.worldShowCellGrid);
			a_fn("worldShowTelemetryHud", a_s.worldShowTelemetryHud);
			a_fn("linksShowTeleports", a_s.linksShowTeleports);
			a_fn("navMeshMaxDistance", a_s.navMeshMaxDistance);
			a_fn("navMeshMaxTriangles", a_s.navMeshMaxTriangles);
			a_fn("navMeshShowBorders", a_s.navMeshShowBorders);
			a_fn("navMeshShowCover", a_s.navMeshShowCover);
			a_fn("navMeshShowPortals", a_s.navMeshShowPortals);
			a_fn("pluginLastChange", a_s.pluginLastChange);
		}

		// Without the options that only the drawing reads: what is left decides what a scan collects.
		VisionSettings ScanPart(VisionSettings a_s)
		{
			const VisionSettings d;
			a_s.showWhenMenuClosed = d.showWhenMenuClosed;
			a_s.avoidOverlap = d.avoidOverlap;
			a_s.showLeaderLines = d.showLeaderLines;
			a_s.fillOpacity = d.fillOpacity;
			a_s.boundsShowAxes = d.boundsShowAxes;
			a_s.aiFlatGroundMode = d.aiFlatGroundMode;
			a_s.aiShowCone = d.aiShowCone;
			a_s.aiShowMaxVision = d.aiShowMaxVision;
			a_s.aiShowHearingDisc = d.aiShowHearingDisc;
			a_s.aiShowBaselineHearing = d.aiShowBaselineHearing;
			a_s.aiShowHearingSphere = d.aiShowHearingSphere;
			a_s.aiShowDetectionBadge = d.aiShowDetectionBadge;
			a_s.aiShowTargetLine = d.aiShowTargetLine;
			a_s.audioShowDynamicSounds = d.audioShowDynamicSounds;
			a_s.audioShowStaticRadii = d.audioShowStaticRadii;
			a_s.lightsShowRadii = d.lightsShowRadii;
			a_s.lightsShowInvisibleCores = d.lightsShowInvisibleCores;
			a_s.colorByPlugin = d.colorByPlugin;
			a_s.radarZoom = d.radarZoom;
			a_s.radarRotateWithPlayer = d.radarRotateWithPlayer;
			a_s.navMeshShowBorders = d.navMeshShowBorders;
			a_s.pluginLastChange = d.pluginLastChange;
			for (auto& l : a_s.layers) {
				l.fillOpacity = 0.0f;
				l.showGeometry = true;
			}
			return a_s;
		}

		void Clamp(VisionSettings& a_s)
		{
			a_s.maxDistance = std::clamp(a_s.maxDistance, 300.0f, 10000.0f);
			a_s.density = std::clamp(a_s.density, 0, 2);
			a_s.maxObjects = std::clamp(a_s.maxObjects, 4, 150);
			a_s.fillOpacity = std::clamp(a_s.fillOpacity, 0.0f, 0.5f);
			a_s.aiProximityDistance = std::clamp(a_s.aiProximityDistance, 250.0f, 3000.0f);
			a_s.aiMaxNearbyNpcs = std::clamp(a_s.aiMaxNearbyNpcs, 1, 12);
			a_s.radarZoom = std::clamp(a_s.radarZoom, 0.35f, 5.0f);
			a_s.navMeshMaxDistance = std::clamp(a_s.navMeshMaxDistance, 400.0f, 6000.0f);
			a_s.navMeshMaxTriangles = std::clamp(a_s.navMeshMaxTriangles, 100, 6000);
			for (auto& l : a_s.layers) {
				l.maxDistance = std::clamp(l.maxDistance, 0.0f, 10000.0f);
				l.fillOpacity = std::clamp(l.fillOpacity, -1.0f, 0.5f);
			}
		}
	}

	VisionConfig* VisionConfig::GetSingleton()
	{
		static VisionConfig instance;
		return &instance;
	}

	void VisionConfig::Load()
	{
		std::scoped_lock lk(lock_);
		try {
			std::ifstream in(ConfigPath(), std::ios::binary);
			if (!in) {
				return;
			}
			const auto     j = nlohmann::json::parse(in, nullptr, true, true);
			VisionSettings s;
			ForEachOption(s, [&](const char* a_key, auto& a_value) { a_value = j.value(a_key, a_value); });
			if (const auto modes = j.find("modes"); modes != j.end() && modes->is_object()) {
				for (std::size_t i = 0; i < s.modes.size(); ++i) {
					const auto m = modes->find(VisionModeKey(static_cast<VisionMode>(i)));
					if (m == modes->end() || !m->is_object()) {
						continue;
					}
					auto& l = s.layers[i];
					s.modes[i] = m->value("on", false);
					l.typeMask = static_cast<std::uint8_t>(m->value("types", static_cast<int>(l.typeMask)));
					l.maxDistance = m->value("distance", l.maxDistance);
					l.fillOpacity = m->value("opacity", l.fillOpacity);
					l.showLabels = m->value("labels", l.showLabels);
					l.showGeometry = m->value("shapes", l.showGeometry);
				}
			}
			Clamp(s);
			settings_ = s;
			SyncLocked();
		} catch (const std::exception& e) {
			logger::warn("[ViewModes] Could not read {}: {}", FormUtils::PathToUtf8(ConfigPath()), e.what());
		}
	}

	void VisionConfig::SaveAsync()
	{
		dirty_.store(false);
		const auto     s = GetVision();
		nlohmann::json j;
		ForEachOption(s, [&](const char* a_key, const auto& a_value) { j[a_key] = a_value; });
		auto& modes = j["modes"];
		for (std::size_t i = 0; i < s.modes.size(); ++i) {
			const auto& l = s.layers[i];
			modes[VisionModeKey(static_cast<VisionMode>(i))] = {
				{ "on", s.modes[i] }, { "types", static_cast<int>(l.typeMask) }, { "distance", l.maxDistance },
				{ "opacity", l.fillOpacity }, { "labels", l.showLabels }, { "shapes", l.showGeometry }
			};
		}
		std::thread([text = j.dump(2)]() {
			static std::mutex s_mutex;
			std::scoped_lock  lk(s_mutex);
			try {
				const auto      path = ConfigPath();
				std::error_code ec;
				std::filesystem::create_directories(path.parent_path(), ec);
				auto tmp = path;
				tmp += ".tmp";
				{
					std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
					if (!(out << text) || !out.flush()) {
						logger::error("[ViewModes] Could not write {}.", FormUtils::PathToUtf8(tmp));
						return;
					}
				}
				std::filesystem::rename(tmp, path, ec);
				if (ec) {
					logger::error("[ViewModes] Could not replace {}: {}", FormUtils::PathToUtf8(path), ec.message());
					std::filesystem::remove(tmp, ec);
				}
			} catch (const std::exception& e) {
				logger::error("[ViewModes] Could not save: {}", e.what());
			}
		}).detach();
	}

	void VisionConfig::MaybeSave()
	{
		if (dirty_.load(std::memory_order_relaxed) && NowMs() - dirtySinceMs_.load(std::memory_order_relaxed) > 1200) {
			SaveAsync();
		}
	}

	VisionSettings VisionConfig::GetVision() const
	{
		std::scoped_lock lk(lock_);
		return settings_;
	}

	void VisionConfig::SetVision(const VisionSettings& a_vision)
	{
		std::scoped_lock lk(lock_);
		PutLocked(a_vision);
		if (players_) {
			return;  // the panel used by a script: not the player's choice
		}
		dirtySinceMs_.store(NowMs());
		dirty_.store(true);
	}

	void VisionConfig::PutLocked(const VisionSettings& a_vision)
	{
		if (!(ScanPart(settings_) == ScanPart(a_vision))) {
			revision_.fetch_add(1);
		}
		settings_ = a_vision;
		SyncLocked();
	}

	void VisionConfig::SetScripted(const VisionSettings& a_vision)
	{
		if (dirty_.load()) {
			SaveAsync();  // what the player changed a moment ago
		}
		std::scoped_lock lk(lock_);
		if (!players_) {
			players_ = settings_;
		}
		auto s = a_vision;
		Clamp(s);
		PutLocked(s);
	}

	void VisionConfig::EndScripted()
	{
		std::scoped_lock lk(lock_);
		auto s = players_ ? *players_ : settings_;
		players_.reset();
		s.masterEnabled = false;
		s.showRadar = false;
		PutLocked(s);
	}

	bool VisionConfig::IsScripted() const
	{
		std::scoped_lock lk(lock_);
		return players_.has_value();
	}

	nlohmann::json VisionConfig::OptionsJson(const VisionSettings& a_s)
	{
		nlohmann::json j;
		ForEachOption(a_s, [&](const char* a_key, const auto& a_value) { j[a_key] = a_value; });
		return j;
	}

	bool VisionConfig::SetOption(VisionSettings& a_s, std::string_view a_name, const nlohmann::json& a_value)
	{
		bool done = false;
		ForEachOption(a_s, [&](const char* a_key, auto& a_field) {
			using T = std::decay_t<decltype(a_field)>;
			if (a_name != a_key || (std::is_same_v<T, bool> ? !a_value.is_boolean() : std::is_same_v<T, int> ? !a_value.is_number_integer() : !a_value.is_number())) {
				return;
			}
			a_field = a_value.get<T>();
			done = true;
		});
		return done;
	}

	void VisionConfig::SyncLocked()
	{
		std::uint32_t mask = 0;
		for (std::size_t i = 0; i < settings_.modes.size(); ++i) {
			mask |= settings_.modes[i] ? 1u << i : 0u;
		}
		modeMask_.store(mask);
		master_.store(settings_.masterEnabled);
		radar_.store(settings_.showRadar);
		keepActive_.store(settings_.showWhenMenuClosed);
		aiLos_.store(settings_.masterEnabled && settings_.aiShowLosRay && settings_.modes[static_cast<std::size_t>(VisionMode::AIPerception)]);
	}

	void VisionConfig::ApplyProfile(std::string_view a_profileName)
	{
		using M = VisionMode;
		static const std::unordered_map<std::string_view, std::vector<M>> kProfiles{
			{ "Overview", { M::ObjectInfo } },
			{ "Models and materials", { M::ObjectInfo, M::SceneGraph, M::Material, M::ObjectBounds } },
			{ "Collision and physics", { M::ObjectInfo, M::Physics, M::ObjectBounds } },
			{ "NPCs and stealth", { M::AIPerception, M::Animation } },
			{ "World", { M::WorldCells, M::ObjectBounds, M::ReferenceLinks } },
			{ "Paths", { M::NavMesh, M::WorldCells, M::ReferenceLinks } },
			{ "Light and rooms", { M::Lights, M::OcclusionRooms, M::TriggersZones } },
			{ "Mods and scripts", { M::ObjectInfo, M::ScriptsOverrides, M::PluginColors } },
			{ "Sounds only", { M::Audio } }
		};
		const auto it = kProfiles.find(a_profileName);
		if (it == kProfiles.end()) {
			return;
		}
		auto s = GetVision();
		s.modes.fill(false);
		for (const auto m : it->second) {
			s.modes[static_cast<std::size_t>(m)] = true;
		}
		s.masterEnabled = true;
		SetVision(s);
	}
}
