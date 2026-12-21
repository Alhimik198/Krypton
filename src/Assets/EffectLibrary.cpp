#include "Assets/EffectLibrary.h"

#include "Assets/BsaIndex.h"
#include "Runtime/EffectCommon.h"
#include "Utils/FormUtils.h"

#include <RE/B/BGSMovableStatic.h>
#include <RE/B/BGSSoundDescriptorForm.h>
#include <RE/B/BGSStandardSoundDef.h>
#include <RE/B/BSEffectShaderProperty.h>
#include <RE/B/BSGeometry.h>
#include <RE/B/BSVisit.h>
#include <RE/N/NiParticleSystem.h>
#include <RE/T/TESSound.h>
#include <nlohmann/json.hpp>

namespace Krypton::Assets
{
	namespace
	{
		bool SceneHasVisualFxNodes(RE::NiAVObject* a_root)
		{
			if (!a_root) {
				return false;
			}
			bool found = false;
			RE::BSVisit::TraverseScenegraphObjects(a_root, [&](RE::NiAVObject* a_obj) -> RE::BSVisit::BSVisitControl {
				if (a_obj->name.c_str() && std::string_view(a_obj->name.c_str()).starts_with("Krypton_")) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				const auto* rtti = a_obj->GetRTTI();
				const bool  isBillboard = rtti && rtti->GetName() && std::string_view(rtti->GetName()) == "NiBillboardNode";
				// AsParticlesGeom is a virtual: no Address Library ID needed (RTTI_NiParticleSystem is absent on 1.6.1170).
				if (a_obj->AsParticlesGeom() != nullptr || isBillboard) {
					found = true;
					return RE::BSVisit::BSVisitControl::kStop;
				}
				if (auto* geo = netimmerse_cast<RE::BSGeometry*>(a_obj); geo) {
					if (auto* eff = geo->GetGeometryRuntimeData().shaderProperty.get();
						eff && netimmerse_cast<RE::BSEffectShaderProperty*>(eff) != nullptr) {
						found = true;
						return RE::BSVisit::BSVisitControl::kStop;
					}
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return found;
		}

		bool PathOrNameLooksLikeFx(std::string_view a_nifLower, std::string_view a_edidLower)
		{
			static constexpr std::array<std::string_view, 20> kTokens{
				"effects\\", "\\fx", "fx", "fire", "flame", "candle", "ember",
				"smoke", "mist", "steam", "dust", "glow", "mote", "orb",
				"spark", "drip", "beam", "fog", "magic", "particle"
			};
			for (const auto tok : kTokens) {
				if (a_nifLower.find(tok) != std::string::npos ||
					(!a_edidLower.empty() && a_edidLower.find(tok) != std::string::npos)) {
					return true;
				}
			}
			return false;
		}

		bool IsSoundLooping(const RE::BGSSoundDescriptorForm* a_desc)
		{
			if (!a_desc) {
				return false;
			}
			if (const auto* stdDef = skyrim_cast<const RE::BGSStandardSoundDef*>(a_desc->soundDescriptor); stdDef) {
				using Loop = RE::BGSStandardSoundDef::LengthCharacteristics::Looping;
				if (stdDef->lengthCharacteristics.looping.any(Loop::kLoop, Loop::kEnvelopeFast, Loop::kEnvelopeSlow)) {
					return true;
				}
			}
			const auto edid = FormUtils::ToLower(FormUtils::GetEditorID(a_desc));
			return edid.ends_with("lp") || edid.ends_with("lpm") ||
				   edid.find("loop") != std::string::npos || edid.find("amb") != std::string::npos;
		}
	}

	EffectLibrary* EffectLibrary::GetSingleton()
	{
		static EffectLibrary instance;
		return &instance;
	}

	std::filesystem::path EffectLibrary::GetLibraryFilePath()
	{
		return Runtime::GetKryptonDataDir() / "Krypton_Library.json";
	}

	void EffectLibrary::BuildBuiltins()
	{
		builtinVfx_ = {
			{ "Candle Flame",           "Fire",          "effects\\testcandleflame01.nif",             "Vanilla", true },
			{ "Fire + Embers",          "Fire",          "effects\\fxfirewithembers01.nif",            "Vanilla", true },
			{ "Fire + Embers (Lite)",   "Fire",          "effects\\fxfirewithembers01_lite.nif",       "Vanilla", true },
			{ "Blue Fire + Embers",     "Fire",          "effects\\c06fxfirebluewithembersheavy.nif",  "Vanilla", true },
			{ "Purple Nocturnal Fire",  "Fire",          "effects\\tg09nocturnalfxfirepurple.nif",     "Vanilla", true },
			{ "Dwemer Green Flame",     "Fire",          "effects\\fxdwegreenflamecalm.nif",           "Vanilla", true },
			{ "Smoke Wisps",            "Smoke & Steam", "effects\\ambient\\fxsmokewispslg1x1.nif",    "Vanilla", true },
			{ "Chimney Smoke",          "Smoke & Steam", "effects\\ambient\\fxsmokechimney01.nif",     "Vanilla", true },
			{ "Steam Billow",           "Smoke & Steam", "effects\\fxsteambillow.nif",                 "Vanilla", true },
			{ "Dwemer Steam Jet",       "Smoke & Steam", "effects\\fxdwesteam01.nif",                  "Vanilla", true },
			{ "Low Ground Mist",        "Mist & Fog",    "effects\\ambient\\fxmistlow01.nif",          "Vanilla", true },
			{ "Swirling Mist",          "Mist & Fog",    "effects\\ambient\\fxmistlowswirls01.nif",    "Vanilla", true },
			{ "Dust Light Beam",        "Sparks & Dust", "effects\\ambient\\fxambbeamdustbig00.nif",   "Vanilla", true },
			{ "Falling Dust",           "Sparks & Dust", "effects\\fxdustdrop01.nif",                  "Vanilla", true },
			{ "Spark Fountain",         "Sparks & Dust", "effects\\fxsparkfountain.nif",               "Vanilla", true },
			{ "Slow Water Drips",       "Sparks & Dust", "effects\\fxslowdrip01.nif",                  "Vanilla", true },
			{ "Azura Magic Cloud",      "Magic & Glow",  "effects\\fx_azuragoodmagiccloud.nif",        "Vanilla", true },
			{ "Meridia Crystal Glow",   "Magic & Glow",  "effects\\fxda09meridiacrystalglow.nif",      "Vanilla", true }
		};

		auto makeLightPreset = [](
			std::string_view a_name, std::string_view a_cat, Runtime::LightStyle a_style,
			float a_r, float a_g, float a_b, float a_inten, float a_rad,
			Runtime::LightAnimMode a_anim, float a_speed, float a_amp, float a_jit,
			float a_r2 = 1.0f, float a_g2 = 0.5f, float a_b2 = 0.2f) {
			LightPresetItem p;
			p.name = std::string(a_name);
			p.category = std::string(a_cat);
			p.builtin = true;
			p.emitter.name = p.name;
			p.emitter.style = a_style;
			p.emitter.colorR = a_r;
			p.emitter.colorG = a_g;
			p.emitter.colorB = a_b;
			p.emitter.intensity = a_inten;
			p.emitter.radius = a_rad;
			p.emitter.animMode = a_anim;
			p.emitter.animSpeed = a_speed;
			p.emitter.animAmplitude = a_amp;
			p.emitter.flickerJitter = a_jit;
			p.emitter.color2R = a_r2;
			p.emitter.color2G = a_g2;
			p.emitter.color2B = a_b2;
			p.emitter.enabled = true;
			return p;
		};

		builtinLights_ = {
			makeLightPreset("Torch",      "Fire",  Runtime::LightStyle::PureLight,    1.00f, 0.56f, 0.20f, 2.5f, 160.0f, Runtime::LightAnimMode::Flicker,    3.2f, 0.35f, 1.5f),
			makeLightPreset("Candle",     "Fire",  Runtime::LightStyle::GlowAndLight, 1.00f, 0.72f, 0.38f, 1.8f,  95.0f, Runtime::LightAnimMode::Flicker,    2.6f, 0.25f, 0.5f),
			makeLightPreset("Campfire",   "Fire",  Runtime::LightStyle::PureLight,    1.00f, 0.45f, 0.14f, 3.8f, 240.0f, Runtime::LightAnimMode::Flicker,    4.0f, 0.45f, 2.5f),
			makeLightPreset("Arcane",     "Magic", Runtime::LightStyle::GlowAndLight, 0.42f, 0.74f, 1.00f, 2.5f, 140.0f, Runtime::LightAnimMode::Pulse,      2.0f, 0.40f, 0.0f),
			makeLightPreset("Emerald",    "Magic", Runtime::LightStyle::GlowAndLight, 0.25f, 0.96f, 0.50f, 2.2f, 130.0f, Runtime::LightAnimMode::Pulse,      1.8f, 0.35f, 0.0f),
			makeLightPreset("Crimson",    "Mood",  Runtime::LightStyle::PureLight,    0.96f, 0.22f, 0.24f, 2.4f, 135.0f, Runtime::LightAnimMode::Static,     2.0f, 0.30f, 0.0f),
			makeLightPreset("Moonlight",  "Mood",  Runtime::LightStyle::PureLight,    0.66f, 0.80f, 1.00f, 1.6f, 200.0f, Runtime::LightAnimMode::Static,     1.0f, 0.20f, 0.0f),
			makeLightPreset("Warm White", "Mood",  Runtime::LightStyle::PureLight,    1.00f, 0.94f, 0.84f, 1.9f, 150.0f, Runtime::LightAnimMode::Static,     1.0f, 0.20f, 0.0f),
			makeLightPreset("Fire -> Ice","Magic", Runtime::LightStyle::GlowAndLight, 1.00f, 0.48f, 0.15f, 2.4f, 140.0f, Runtime::LightAnimMode::ColorCycle, 1.4f, 0.35f, 0.0f, 0.35f, 0.75f, 1.00f)
		};

		builtinMaterials_.clear();
		{
			MaterialPresetItem p{ "Warm Embers Glow", "Glow", {}, true };
			p.props.overrideEmissive = true;
			p.props.emissiveR = 1.0f; p.props.emissiveG = 0.62f; p.props.emissiveB = 0.22f;
			p.props.emissiveMult = 3.0f;
			builtinMaterials_.push_back(std::move(p));
		}
		{
			MaterialPresetItem p{ "Arcane Blue Glow", "Glow", {}, true };
			p.props.overrideEmissive = true;
			p.props.emissiveR = 0.35f; p.props.emissiveG = 0.72f; p.props.emissiveB = 1.0f;
			p.props.emissiveMult = 3.2f;
			builtinMaterials_.push_back(std::move(p));
		}
		{
			MaterialPresetItem p{ "Emerald Rune Glow", "Glow", {}, true };
			p.props.overrideEmissive = true;
			p.props.emissiveR = 0.24f; p.props.emissiveG = 0.95f; p.props.emissiveB = 0.48f;
			p.props.emissiveMult = 2.8f;
			builtinMaterials_.push_back(std::move(p));
		}
		{
			MaterialPresetItem p{ "Polished Metal", "Surface", {}, true };
			p.props.overrideSpecular = true;
			p.props.specularR = 1.0f; p.props.specularG = 0.98f; p.props.specularB = 0.92f;
			p.props.specularPower = 85.0f; p.props.specularStrength = 2.6f;
			p.props.overrideEnvMap = true; p.props.envMapScale = 2.4f;
			builtinMaterials_.push_back(std::move(p));
		}
		{
			MaterialPresetItem p{ "Ghostly Translucent", "Alpha", {}, true };
			p.props.overrideAlpha = true; p.props.alpha = 0.42f;
			p.props.overrideEmissive = true;
			p.props.emissiveR = 0.55f; p.props.emissiveG = 0.85f; p.props.emissiveB = 1.0f;
			p.props.emissiveMult = 1.8f;
			builtinMaterials_.push_back(std::move(p));
		}
		{
			MaterialPresetItem p{ "Disable Snow", "Flags", {}, true };
			p.props.disableSnow = true;
			builtinMaterials_.push_back(std::move(p));
		}
		{
			MaterialPresetItem p{ "Force Two-Sided", "Flags", {}, true };
			p.props.forceTwoSided = true;
			builtinMaterials_.push_back(std::move(p));
		}
		{
			MaterialPresetItem p{ "Hide Part", "Flags", {}, true };
			p.props.hidden = true;
			builtinMaterials_.push_back(std::move(p));
		}
	}

	void EffectLibrary::BuildFormVfxCatalog()
	{
		if (formVfxBuilt_) {
			return;
		}
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return;
		}

		std::vector<FormVfxCatalogEntry> built;
		std::unordered_set<std::string>  seenPaths;

		auto indexFormArray = [&](RE::FormType a_type, std::string_view a_kindLabel) {
			// Always use non-templated GetFormArray(FormType) which returns BSTArray<TESForm*>&.
			// Templated GetFormArray<T>() breaks on classes with non-zero TESForm base offsets
			// such as RE::BGSMovableStatic (TESFullName +0x00, TESObjectSTAT +0x20).
			const auto& forms = dh->GetFormArray(a_type);
			for (const RE::TESForm* form : forms) {
				if (!form || form->IsDeleted()) {
					continue;
				}
				const auto path = Runtime::NormalizeModelKey(FormUtils::GetModelPath(form));
				if (path.empty() || !seenPaths.insert(path).second) {
					continue;
				}
				FormVfxCatalogEntry entry;
				entry.nifPath = path;
				entry.displayName = FormUtils::GetDisplayName(form);
				entry.source = std::format("{} ({})", a_kindLabel, FormUtils::GetPluginName(form));
				entry.searchBlobLower = FormUtils::ToLower(entry.nifPath + " " + entry.displayName + " " + entry.source);
				built.push_back(std::move(entry));
			}
		};

		indexFormArray(RE::FormType::ArtObject, "ArtObject");
		indexFormArray(RE::FormType::MovableStatic, "MovableStatic");

		std::unique_lock lock(mutex_);
		formVfxCatalog_ = std::move(built);
		formVfxBuilt_ = true;
		logger::info("[EffectLibrary] Pre-indexed {} ArtObject/MovableStatic VFX NIF path(s).", formVfxCatalog_.size());
	}

	void EffectLibrary::Initialize()
	{
		BuildBuiltins();
		Load();
		BuildFormVfxCatalog();
		logger::info("[EffectLibrary] Initialized ({} builtin VFX, {} user VFX, {} favorite shaders, {} favorite sounds).",
			builtinVfx_.size(), userVfx_.size(), userShaders_.size(), userSounds_.size());
	}

	bool EffectLibrary::Load()
	{
		const auto      path = GetLibraryFilePath();
		std::error_code ec;
		if (!std::filesystem::exists(path, ec)) {
			return true;
		}
		std::ifstream ifs(path);
		if (!ifs) {
			return false;
		}
		try {
			nlohmann::json j;
			ifs >> j;
			if (!j.is_object()) {
				return false;
			}
			std::vector<VfxLibraryItem>     newVfx;
			std::vector<ShaderLibraryItem>  newShaders;
			std::vector<SoundLibraryItem>   newSounds;
			std::vector<LightPresetItem>    newLights;
			std::vector<MaterialPresetItem> newMaterials;

			if (j.contains("vfx") && j["vfx"].is_array()) {
				for (const auto& item : j["vfx"]) {
					if (!item.is_object()) {
						continue;
					}
					VfxLibraryItem v;
					v.nifPath = Runtime::NormalizeModelKey(item.value("nifPath", std::string{}));
					if (v.nifPath.empty()) {
						continue;
					}
					v.name = item.value("name", v.nifPath);
					v.category = item.value("category", std::string{ "Collected" });
					v.sourceMod = item.value("sourceMod", std::string{});
					v.builtin = false;
					newVfx.push_back(std::move(v));
				}
			}

			if (j.contains("shaders") && j["shaders"].is_array()) {
				for (const auto& item : j["shaders"]) {
					if (!item.is_object()) {
						continue;
					}
					ShaderLibraryItem s;
					s.formSpec = Runtime::NormalizeSpecKey(item.value("formSpec", std::string{}));
					if (s.formSpec.empty()) {
						continue;
					}
					s.name = item.value("name", s.formSpec);
					s.editorID = item.value("editorID", std::string{});
					s.plugin = item.value("plugin", std::string{});
					s.category = item.value("category", std::string{ "Collected" });
					s.formID = FormUtils::ResolveFormSpec(s.formSpec);
					newShaders.push_back(std::move(s));
				}
			}

			if (j.contains("sounds") && j["sounds"].is_array()) {
				for (const auto& item : j["sounds"]) {
					if (!item.is_object()) {
						continue;
					}
					SoundLibraryItem snd;
					snd.formSpec = Runtime::NormalizeSpecKey(item.value("formSpec", std::string{}));
					if (snd.formSpec.empty()) {
						continue;
					}
					snd.name = item.value("name", snd.formSpec);
					snd.editorID = item.value("editorID", std::string{});
					snd.plugin = item.value("plugin", std::string{});
					snd.category = item.value("category", std::string{ "Collected" });
					snd.isLooping = item.value("isLooping", false);
					snd.formID = FormUtils::ResolveFormSpec(snd.formSpec);
					newSounds.push_back(std::move(snd));
				}
			}

			if (j.contains("lights") && j["lights"].is_array()) {
				for (const auto& item : j["lights"]) {
					if (!item.is_object()) continue;
					LightPresetItem lp;
					lp.name = FormUtils::Trim(item.value("name", std::string{}));
					if (lp.name.empty()) continue;
					lp.category = item.value("category", std::string{ "Custom" });
					lp.builtin = false;
					auto& em = lp.emitter;
					em.name = lp.name;
					const auto stStr = item.value("style", std::string{ "pure" });
					em.style = FormUtils::IEquals(stStr, "glow") ? Runtime::LightStyle::GlowAndLight :
					           (FormUtils::IEquals(stStr, "dark") ? Runtime::LightStyle::Darkness : Runtime::LightStyle::PureLight);
					if (item.contains("color") && item["color"].is_array() && item["color"].size() >= 3) {
						em.colorR = item["color"][0].get<float>();
						em.colorG = item["color"][1].get<float>();
						em.colorB = item["color"][2].get<float>();
					}
					em.intensity = item.value("intensity", 2.0f);
					em.radius = item.value("radius", 120.0f);
					if (item.contains("offset") && item["offset"].is_array() && item["offset"].size() >= 3) {
						em.offsetX = item["offset"][0].get<float>();
						em.offsetY = item["offset"][1].get<float>();
						em.offsetZ = item["offset"][2].get<float>();
					}
					em.animMode = Runtime::EnbLightEngine::AnimModeFromString(item.value("anim", std::string{ "static" }));
					em.animSpeed = item.value("animSpeed", 3.0f);
					em.animAmplitude = item.value("animAmp", 0.35f);
					em.flickerJitter = item.value("jitter", 0.0f);
					if (item.contains("color2") && item["color2"].is_array() && item["color2"].size() >= 3) {
						em.color2R = item["color2"][0].get<float>();
						em.color2G = item["color2"][1].get<float>();
						em.color2B = item["color2"][2].get<float>();
					}
					em.condition.mode = Runtime::ConditionModeFromString(item.value("condition", std::string{ "always" }));
					em.condition.startHour = item.value("startHour", 19.0f);
					em.condition.endHour = item.value("endHour", 6.0f);
					em.enabled = true;
					newLights.push_back(std::move(lp));
				}
			}

			if (j.contains("materials") && j["materials"].is_array()) {
				for (const auto& item : j["materials"]) {
					if (!item.is_object()) continue;
					MaterialPresetItem mp;
					mp.name = FormUtils::Trim(item.value("name", std::string{}));
					if (mp.name.empty()) continue;
					mp.category = item.value("category", std::string{ "Custom" });
					mp.builtin = false;
					auto& ov = mp.props;
					ov.hidden = item.value("hidden", false);
					ov.overrideEmissive = item.value("overrideEmissive", false);
					if (item.contains("emissiveColor") && item["emissiveColor"].is_array() && item["emissiveColor"].size() >= 3) {
						ov.emissiveR = item["emissiveColor"][0].get<float>();
						ov.emissiveG = item["emissiveColor"][1].get<float>();
						ov.emissiveB = item["emissiveColor"][2].get<float>();
					}
					ov.emissiveMult = item.value("emissiveMult", 1.5f);
					ov.overrideSpecular = item.value("overrideSpecular", false);
					if (item.contains("specularColor") && item["specularColor"].is_array() && item["specularColor"].size() >= 3) {
						ov.specularR = item["specularColor"][0].get<float>();
						ov.specularG = item["specularColor"][1].get<float>();
						ov.specularB = item["specularColor"][2].get<float>();
					}
					ov.specularPower = item.value("specularPower", 30.0f);
					ov.specularStrength = item.value("specularStrength", 1.0f);
					ov.overrideEnvMap = item.value("overrideEnvMap", false);
					ov.envMapScale = item.value("envMapScale", 1.0f);
					ov.overrideAlpha = item.value("overrideAlpha", false);
					ov.alpha = item.value("alpha", 1.0f);
					ov.disableSnow = item.value("disableSnow", false);
					ov.forceTwoSided = item.value("forceTwoSided", false);
					ov.enabled = true;
					newMaterials.push_back(std::move(mp));
				}
			}

			std::set<std::string> hidden;
			if (const auto h = j.find("hiddenBuiltins"); h != j.end() && h->is_array()) {
				for (const auto& v : *h) {
					if (v.is_string()) {
						hidden.insert(FormUtils::ToLower(v.get<std::string>()));
					}
				}
			}

			std::unique_lock lock(mutex_);
			hiddenBuiltins_ = std::move(hidden);
			userVfx_ = std::move(newVfx);
			userShaders_ = std::move(newShaders);
			userSounds_ = std::move(newSounds);
			userLights_ = std::move(newLights);
			userMaterials_ = std::move(newMaterials);
			return true;
		} catch (const std::exception& e) {
			logger::error("[EffectLibrary] Parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
			return false;
		}
	}

	bool EffectLibrary::Save(std::string& a_outError)
	{
		nlohmann::json root;
		root["version"] = 2;
		root["vfx"] = nlohmann::json::array();
		root["shaders"] = nlohmann::json::array();
		root["sounds"] = nlohmann::json::array();
		root["lights"] = nlohmann::json::array();
		root["materials"] = nlohmann::json::array();

		{
			std::shared_lock lock(mutex_);
			root["hiddenBuiltins"] = std::vector<std::string>(hiddenBuiltins_.begin(), hiddenBuiltins_.end());
			for (const auto& v : userVfx_) {
				root["vfx"].push_back({
					{ "name", v.name },
					{ "category", v.category },
					{ "nifPath", v.nifPath },
					{ "sourceMod", v.sourceMod }
				});
			}
			for (const auto& s : userShaders_) {
				root["shaders"].push_back({
					{ "name", s.name },
					{ "formSpec", s.formSpec },
					{ "editorID", s.editorID },
					{ "plugin", s.plugin },
					{ "category", s.category }
				});
			}
			for (const auto& snd : userSounds_) {
				root["sounds"].push_back({
					{ "name", snd.name },
					{ "formSpec", snd.formSpec },
					{ "editorID", snd.editorID },
					{ "plugin", snd.plugin },
					{ "category", snd.category },
					{ "isLooping", snd.isLooping }
				});
			}
			for (const auto& lp : userLights_) {
				const auto& em = lp.emitter;
				nlohmann::json lj{
					{ "name", lp.name },
					{ "category", lp.category },
					{ "style", Runtime::EnbLightEngine::StyleToString(em.style) },
					{ "color", { em.colorR, em.colorG, em.colorB } },
					{ "intensity", em.intensity },
					{ "radius", em.radius },
					{ "offset", { em.offsetX, em.offsetY, em.offsetZ } },
					{ "anim", Runtime::EnbLightEngine::AnimModeToString(em.animMode) },
					{ "animSpeed", em.animSpeed },
					{ "animAmp", em.animAmplitude },
					{ "jitter", em.flickerJitter },
					{ "color2", { em.color2R, em.color2G, em.color2B } },
					{ "condition", Runtime::ConditionModeToString(em.condition.mode) }
				};
				if (em.condition.mode == Runtime::ConditionMode::CustomHours) {
					lj["startHour"] = em.condition.startHour;
					lj["endHour"] = em.condition.endHour;
				}
				root["lights"].push_back(std::move(lj));
			}
			for (const auto& mp : userMaterials_) {
				const auto& ov = mp.props;
				root["materials"].push_back({
					{ "name", mp.name },
					{ "category", mp.category },
					{ "hidden", ov.hidden },
					{ "overrideEmissive", ov.overrideEmissive },
					{ "emissiveColor", { ov.emissiveR, ov.emissiveG, ov.emissiveB } },
					{ "emissiveMult", ov.emissiveMult },
					{ "overrideSpecular", ov.overrideSpecular },
					{ "specularColor", { ov.specularR, ov.specularG, ov.specularB } },
					{ "specularPower", ov.specularPower },
					{ "specularStrength", ov.specularStrength },
					{ "overrideEnvMap", ov.overrideEnvMap },
					{ "envMapScale", ov.envMapScale },
					{ "overrideAlpha", ov.overrideAlpha },
					{ "alpha", ov.alpha },
					{ "disableSnow", ov.disableSnow },
					{ "forceTwoSided", ov.forceTwoSided }
				});
			}
		}

		return Runtime::WriteTextAtomicWithBackup(
			GetLibraryFilePath(),
			Runtime::GetKryptonBackupDir(),
			"Krypton_Library",
			root.dump(2),
			a_outError);
	}

	std::vector<VfxLibraryItem> EffectLibrary::GetVfxItems() const
	{
		std::shared_lock lock(mutex_);
		std::vector<VfxLibraryItem> out = userVfx_;
		for (const auto& v : builtinVfx_) {
			if (!hiddenBuiltins_.contains("vfx:" + FormUtils::ToLower(Runtime::NormalizeModelKey(v.nifPath)))) {
				out.push_back(v);
			}
		}
		return out;
	}

	bool EffectLibrary::AddVfxItem(const VfxLibraryItem& a_item, std::string& a_outMsg)
	{
		const std::string norm = Runtime::NormalizeModelKey(a_item.nifPath);
		if (norm.empty()) {
			a_outMsg = "Cannot add empty NIF path to library.";
			return false;
		}

		{
			std::unique_lock lock(mutex_);
			for (auto& existing : userVfx_) {
				if (existing.nifPath == norm) {
					existing.name = a_item.name.empty() ? existing.name : a_item.name;
					if (!a_item.sourceMod.empty()) {
						existing.sourceMod = a_item.sourceMod;
					}
					lock.unlock();
					if (!Save(a_outMsg)) {
						return false;
					}
					a_outMsg = std::format("Updated '{}' in VFX Library.", norm);
					return true;
				}
			}
			VfxLibraryItem copy = a_item;
			copy.nifPath = norm;
			copy.builtin = false;
			if (copy.name.empty()) {
				copy.name = std::filesystem::path(norm).filename().string();
			}
			if (copy.category.empty()) {
				copy.category = "Collected";
			}
			userVfx_.push_back(std::move(copy));
		}

		if (!Save(a_outMsg)) {
			return false;
		}
		a_outMsg = std::format("Saved '{}' to VFX Library.", norm);
		return true;
	}

	bool EffectLibrary::RemoveVfxItem(std::string_view a_nifPath, std::string& a_outMsg)
	{
		const std::string norm = Runtime::NormalizeModelKey(a_nifPath);
		bool              erased = false;
		{
			std::unique_lock lock(mutex_);
			erased = std::erase_if(userVfx_, [&](const VfxLibraryItem& v) { return v.nifPath == norm; }) > 0;
			if (!erased && std::ranges::any_of(builtinVfx_, [&](const VfxLibraryItem& v) { return FormUtils::IEquals(Runtime::NormalizeModelKey(v.nifPath), norm); })) {
				erased = hiddenBuiltins_.insert("vfx:" + FormUtils::ToLower(norm)).second;
			}
		}
		if (!erased) {
			a_outMsg = "Item not found in user VFX Library.";
			return false;
		}
		if (!Save(a_outMsg)) {
			return false;
		}
		a_outMsg = std::format("Removed '{}' from VFX Library.", norm);
		return true;
	}

	bool EffectLibrary::ContainsVfx(std::string_view a_nifPath) const
	{
		const std::string norm = Runtime::NormalizeModelKey(a_nifPath);
		std::shared_lock  lock(mutex_);
		return std::ranges::any_of(userVfx_, [&](const VfxLibraryItem& v) { return v.nifPath == norm; });
	}

	std::vector<ShaderLibraryItem> EffectLibrary::GetShaderFavorites() const
	{
		std::shared_lock lock(mutex_);
		return userShaders_;
	}

	bool EffectLibrary::AddShaderFavorite(const ShaderLibraryItem& a_item, std::string& a_outMsg)
	{
		const std::string spec = Runtime::NormalizeSpecKey(a_item.formSpec);
		if (spec.empty()) {
			a_outMsg = "Empty shader FormSpec.";
			return false;
		}
		{
			std::unique_lock lock(mutex_);
			for (auto& existing : userShaders_) {
				if (existing.formSpec == spec) {
					existing.name = a_item.name.empty() ? existing.name : a_item.name;
					lock.unlock();
					if (!Save(a_outMsg)) {
						return false;
					}
					a_outMsg = std::format("Updated shader '{}' in Library.", spec);
					return true;
				}
			}
			ShaderLibraryItem copy = a_item;
			copy.formSpec = spec;
			if (copy.name.empty()) {
				copy.name = copy.editorID.empty() ? spec : copy.editorID;
			}
			userShaders_.push_back(std::move(copy));
		}
		if (!Save(a_outMsg)) {
			return false;
		}
		a_outMsg = std::format("Saved shader '{}' to Library.", spec);
		return true;
	}

	bool EffectLibrary::RemoveShaderFavorite(std::string_view a_formSpec, std::string& a_outMsg)
	{
		const std::string spec = Runtime::NormalizeSpecKey(a_formSpec);
		bool              erased = false;
		{
			std::unique_lock lock(mutex_);
			erased = std::erase_if(userShaders_, [&](const ShaderLibraryItem& s) { return s.formSpec == spec; }) > 0;
		}
		if (!erased) {
			a_outMsg = "Shader not found in Library.";
			return false;
		}
		if (!Save(a_outMsg)) {
			return false;
		}
		a_outMsg = std::format("Removed shader '{}' from Library.", spec);
		return true;
	}

	bool EffectLibrary::ContainsShader(std::string_view a_formSpec) const
	{
		const std::string spec = Runtime::NormalizeSpecKey(a_formSpec);
		std::shared_lock  lock(mutex_);
		return std::ranges::any_of(userShaders_, [&](const ShaderLibraryItem& s) { return s.formSpec == spec; });
	}

	std::vector<SoundLibraryItem> EffectLibrary::GetSoundFavorites() const
	{
		std::shared_lock lock(mutex_);
		return userSounds_;
	}

	bool EffectLibrary::AddSoundFavorite(const SoundLibraryItem& a_item, std::string& a_outMsg)
	{
		const std::string spec = Runtime::NormalizeSpecKey(a_item.formSpec);
		if (spec.empty()) {
			a_outMsg = "Empty sound FormSpec.";
			return false;
		}
		{
			std::unique_lock lock(mutex_);
			for (auto& existing : userSounds_) {
				if (existing.formSpec == spec) {
					existing.name = a_item.name.empty() ? existing.name : a_item.name;
					lock.unlock();
					if (!Save(a_outMsg)) {
						return false;
					}
					a_outMsg = std::format("Updated sound '{}' in Library.", spec);
					return true;
				}
			}
			SoundLibraryItem copy = a_item;
			copy.formSpec = spec;
			if (copy.name.empty()) {
				copy.name = copy.editorID.empty() ? spec : copy.editorID;
			}
			userSounds_.push_back(std::move(copy));
		}
		if (!Save(a_outMsg)) {
			return false;
		}
		a_outMsg = std::format("Saved sound '{}' to Library.", spec);
		return true;
	}

	bool EffectLibrary::RemoveSoundFavorite(std::string_view a_formSpec, std::string& a_outMsg)
	{
		const std::string spec = Runtime::NormalizeSpecKey(a_formSpec);
		bool              erased = false;
		{
			std::unique_lock lock(mutex_);
			erased = std::erase_if(userSounds_, [&](const SoundLibraryItem& s) { return s.formSpec == spec; }) > 0;
		}
		if (!erased) {
			a_outMsg = "Sound not found in Library.";
			return false;
		}
		if (!Save(a_outMsg)) {
			return false;
		}
		a_outMsg = std::format("Removed sound '{}' from Library.", spec);
		return true;
	}

	bool EffectLibrary::ContainsSound(std::string_view a_formSpec) const
	{
		const std::string spec = Runtime::NormalizeSpecKey(a_formSpec);
		std::shared_lock  lock(mutex_);
		return std::ranges::any_of(userSounds_, [&](const SoundLibraryItem& s) { return s.formSpec == spec; });
	}

	std::vector<LightPresetItem> EffectLibrary::GetLightPresets() const
	{
		std::shared_lock             lock(mutex_);
		std::vector<LightPresetItem> out = userLights_;
		for (const auto& l : builtinLights_) {
			if (!hiddenBuiltins_.contains("light:" + FormUtils::ToLower(l.name))) {
				out.push_back(l);
			}
		}
		return out;
	}

	bool EffectLibrary::AddLightPreset(const LightPresetItem& a_item, std::string& a_outMsg)
	{
		const std::string name = FormUtils::Trim(a_item.name);
		if (name.empty()) {
			a_outMsg = "Preset name is empty.";
			return false;
		}
		{
			std::unique_lock lock(mutex_);
			for (auto& ex : userLights_) {
				if (FormUtils::IEquals(ex.name, name)) {
					ex.category = a_item.category.empty() ? ex.category : a_item.category;
					ex.emitter = a_item.emitter;
					ex.emitter.name = name;
					lock.unlock();
					if (!Save(a_outMsg)) return false;
					a_outMsg = std::format("Updated light preset '{}'.", name);
					return true;
				}
			}
			LightPresetItem copy = a_item;
			copy.name = name;
			copy.category = copy.category.empty() ? "Custom" : copy.category;
			copy.emitter.name = name;
			copy.emitter.enabled = true;
			copy.builtin = false;
			userLights_.push_back(std::move(copy));
		}
		if (!Save(a_outMsg)) return false;
		a_outMsg = std::format("Saved light preset '{}'.", name);
		return true;
	}

	bool EffectLibrary::RemoveLightPreset(std::string_view a_name, std::string& a_outMsg)
	{
		const std::string name = FormUtils::Trim(a_name);
		bool              erased = false;
		{
			std::unique_lock lock(mutex_);
			erased = std::erase_if(userLights_, [&](const LightPresetItem& p) { return FormUtils::IEquals(p.name, name); }) > 0;
			if (!erased && std::ranges::any_of(builtinLights_, [&](const LightPresetItem& p) { return FormUtils::IEquals(p.name, name); })) {
				erased = hiddenBuiltins_.insert("light:" + FormUtils::ToLower(name)).second;
			}
		}
		if (!erased) {
			a_outMsg = "Light preset not found.";
			return false;
		}
		if (!Save(a_outMsg)) return false;
		a_outMsg = std::format("Removed light preset '{}'.", name);
		return true;
	}

	std::vector<MaterialPresetItem> EffectLibrary::GetMaterialPresets() const
	{
		std::shared_lock                lock(mutex_);
		std::vector<MaterialPresetItem> out = userMaterials_;
		for (const auto& m : builtinMaterials_) {
			if (!hiddenBuiltins_.contains("material:" + FormUtils::ToLower(m.name))) {
				out.push_back(m);
			}
		}
		return out;
	}

	bool EffectLibrary::AddMaterialPreset(const MaterialPresetItem& a_item, std::string& a_outMsg)
	{
		const std::string name = FormUtils::Trim(a_item.name);
		if (name.empty()) {
			a_outMsg = "Preset name is empty.";
			return false;
		}
		{
			std::unique_lock lock(mutex_);
			for (auto& ex : userMaterials_) {
				if (FormUtils::IEquals(ex.name, name)) {
					ex.category = a_item.category.empty() ? ex.category : a_item.category;
					ex.props = a_item.props;
					ex.props.enabled = true;
					lock.unlock();
					if (!Save(a_outMsg)) return false;
					a_outMsg = std::format("Updated material preset '{}'.", name);
					return true;
				}
			}
			MaterialPresetItem copy = a_item;
			copy.name = name;
			copy.category = copy.category.empty() ? "Custom" : copy.category;
			copy.props.enabled = true;
			copy.builtin = false;
			userMaterials_.push_back(std::move(copy));
		}
		if (!Save(a_outMsg)) return false;
		a_outMsg = std::format("Saved material preset '{}'.", name);
		return true;
	}

	bool EffectLibrary::RemoveMaterialPreset(std::string_view a_name, std::string& a_outMsg)
	{
		const std::string name = FormUtils::Trim(a_name);
		bool              erased = false;
		{
			std::unique_lock lock(mutex_);
			erased = std::erase_if(userMaterials_, [&](const MaterialPresetItem& p) { return FormUtils::IEquals(p.name, name); }) > 0;
			if (!erased && std::ranges::any_of(builtinMaterials_, [&](const MaterialPresetItem& p) { return FormUtils::IEquals(p.name, name); })) {
				erased = hiddenBuiltins_.insert("material:" + FormUtils::ToLower(name)).second;
			}
		}
		if (!erased) {
			a_outMsg = "Material preset not found.";
			return false;
		}
		if (!Save(a_outMsg)) return false;
		a_outMsg = std::format("Removed material preset '{}'.", name);
		return true;
	}

	std::size_t EffectLibrary::HiddenBuiltinCount() const
	{
		std::shared_lock lock(mutex_);
		return hiddenBuiltins_.size();
	}

	bool EffectLibrary::RestoreBuiltins(std::string& a_outMsg)
	{
		std::size_t n = 0;
		{
			std::unique_lock lock(mutex_);
			n = hiddenBuiltins_.size();
			hiddenBuiltins_.clear();
		}
		if (n == 0) {
			a_outMsg = "No built-in entries are hidden.";
			return true;
		}
		if (!Save(a_outMsg)) {
			return false;
		}
		a_outMsg = std::format("Brought back {} built-in entries.", n);
		return true;
	}

	std::vector<NearbyFxHit> EffectLibrary::ScanTargetFx(RE::TESObjectREFR* a_target)
	{
		std::vector<NearbyFxHit> out;
		if (!a_target || a_target->IsDeleted() || a_target->IsPlayerRef()) {
			return out;
		}
		const auto* base = a_target->GetBaseObject();
		if (!base || base->IsDeleted()) {
			return out;
		}
		const auto nif = Runtime::NormalizeModelKey(FormUtils::GetModelPath(base));
		if (nif.empty()) {
			return out;
		}
		NearbyFxHit hit;
		hit.refFormID = a_target->GetFormID();
		hit.displayName = FormUtils::GetDisplayName(base);
		hit.nifPath = nif;
		hit.sourcePlugin = FormUtils::GetPluginName(base);
		hit.distance = 0.0f;
		hit.hasParticlesOrEffect = SceneHasVisualFxNodes(a_target->Get3D());
		out.push_back(std::move(hit));
		return out;
	}

	std::vector<NearbyFxHit> EffectLibrary::ScanNearbyFx(RE::TESObjectREFR* a_origin, float a_radius)
	{
		std::vector<NearbyFxHit> out;
		auto*                    tes = RE::TES::GetSingleton();
		if (!tes || !a_origin) {
			return out;
		}

		const auto                     originPos = a_origin->GetPosition();
		std::unordered_set<std::string> seen;

		tes->ForEachReferenceInRange(a_origin, a_radius, [&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (!a_ref || a_ref->IsDeleted() || a_ref->IsPlayerRef() || a_ref->Is(RE::FormType::ActorCharacter) || a_ref->IsDisabled()) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			const auto* base = a_ref->GetBaseObject();
			if (!base || base->IsDeleted()) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			const auto nif = Runtime::NormalizeModelKey(FormUtils::GetModelPath(base));
			if (nif.empty() || seen.contains(nif)) {
				return RE::BSContainer::ForEachResult::kContinue;
			}

			const auto edidLower = FormUtils::ToLower(FormUtils::GetEditorID(base));
			const bool hasFxNode = SceneHasVisualFxNodes(a_ref->Get3D());
			const bool nameMatch = PathOrNameLooksLikeFx(nif, edidLower);
			if (!hasFxNode && !nameMatch && !base->Is(RE::FormType::MovableStatic)) {
				return RE::BSContainer::ForEachResult::kContinue;
			}

			seen.insert(nif);
			NearbyFxHit hit;
			hit.refFormID = a_ref->GetFormID();
			hit.displayName = FormUtils::GetDisplayName(base);
			hit.nifPath = nif;
			hit.sourcePlugin = FormUtils::GetPluginName(base);
			hit.distance = originPos.GetDistance(a_ref->GetPosition());
			hit.hasParticlesOrEffect = hasFxNode;
			out.push_back(std::move(hit));
			return RE::BSContainer::ForEachResult::kContinue;
		});

		std::ranges::sort(out, [](const NearbyFxHit& a, const NearbyFxHit& b) {
			if (a.hasParticlesOrEffect != b.hasParticlesOrEffect) {
				return a.hasParticlesOrEffect > b.hasParticlesOrEffect;
			}
			return a.distance < b.distance;
		});
		return out;
	}

	std::vector<NearbySoundHit> EffectLibrary::ScanNearbySounds(RE::TESObjectREFR* a_origin, float a_radius)
	{
		std::vector<NearbySoundHit> out;
		auto*                       tes = RE::TES::GetSingleton();
		if (!tes || !a_origin) {
			return out;
		}

		const auto                      originPos = a_origin->GetPosition();
		std::unordered_set<RE::FormID>  seenSounds;

		auto tryAdd = [&](RE::TESObjectREFR* a_ref, RE::BGSSoundDescriptorForm* a_desc, std::string_view a_objName) {
			if (!a_desc || a_desc->IsDeleted() || a_desc->GetFormID() == 0 || !seenSounds.insert(a_desc->GetFormID()).second) {
				return;
			}
			const auto spec = Runtime::NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_desc));
			if (spec.empty()) {
				return;
			}
			NearbySoundHit hit;
			hit.refFormID = a_ref->GetFormID();
			hit.objectName = std::string(a_objName);
			hit.soundSpec = spec;
			hit.soundName = FormUtils::GetDisplayName(a_desc);
			hit.soundFormID = a_desc->GetFormID();
			hit.distance = originPos.GetDistance(a_ref->GetPosition());
			hit.isLooping = IsSoundLooping(a_desc);
			out.push_back(std::move(hit));
		};

		tes->ForEachReferenceInRange(a_origin, a_radius, [&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (!a_ref || a_ref->IsDeleted() || a_ref->IsDisabled()) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			auto* base = a_ref->GetBaseObject();
			if (!base || base->IsDeleted()) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			const auto objName = FormUtils::GetDisplayName(base);

			if (auto* snd = base->As<RE::TESSound>(); snd) {
				tryAdd(a_ref, snd->descriptor, objName);
			} else if (auto* light = base->As<RE::TESObjectLIGH>(); light) {
				tryAdd(a_ref, light->sound, objName);
			} else if (auto* acti = base->As<RE::TESObjectACTI>(); acti) {
				tryAdd(a_ref, acti->soundLoop ? acti->soundLoop : acti->soundActivate, objName);
			} else if (auto* mstt = base->As<RE::BGSMovableStatic>(); mstt) {
				tryAdd(a_ref, mstt->soundLoop, objName);
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});

		std::ranges::sort(out, [](const NearbySoundHit& a, const NearbySoundHit& b) {
			return a.distance < b.distance;
		});
		return out;
	}

	std::vector<VfxSearchHit> EffectLibrary::SearchGameVfxNifs(std::string_view a_query, std::size_t a_limit)
	{
		std::vector<VfxSearchHit>       out;
		std::unordered_set<std::string> seen;
		const std::string               needle = FormUtils::ToLower(FormUtils::Trim(a_query));
		auto*                           self = GetSingleton();

		// 1. Pre-indexed ArtObjects and MovableStatics (thread-safe snapshot; avoids render-thread TESDataHandler iteration
		//    and avoids the BGSMovableStatic multiple-inheritance offset bug in GetFormArray<T>()).
		{
			std::shared_lock lock(self->mutex_);
			for (const auto& entry : self->formVfxCatalog_) {
				if (!needle.empty() && entry.searchBlobLower.find(needle) == std::string::npos) {
					continue;
				}
				if (!seen.insert(entry.nifPath).second) {
					continue;
				}
				out.push_back({ entry.nifPath, entry.displayName, entry.source });
				if (out.size() >= a_limit) {
					return out;
				}
			}
		}

		// 2. BSA Index paths (defaulting to "effects" if query is empty)
		const std::string bsaQuery = needle.empty() ? std::string("effects\\") : needle;
		for (const auto& [path, src] : BsaIndex::GetSingleton()->SearchPaths(bsaQuery, a_limit)) {
			if (!seen.insert(path).second) {
				continue;
			}
			out.push_back({ path, std::filesystem::path(path).filename().string(), src });
			if (out.size() >= a_limit) {
				break;
			}
		}

		return out;
	}
}
