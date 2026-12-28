#include "Runtime/MaterialOverrideEngine.h"
#include "Building/ProjectRules.h"

#include "Runtime/EnbLightEngine.h"
#include "Runtime/VfxAttachEngine.h"
#include "Utils/FormUtils.h"

#include <RE/B/BSEffectShaderMaterial.h>
#include <RE/B/BSEffectShaderProperty.h>
#include <RE/B/BSGeometry.h>
#include <RE/B/BSLightingShaderMaterialBase.h>
#include <RE/B/BSLightingShaderMaterialEnvmap.h>
#include <RE/B/BSLightingShaderMaterialMultiLayerParallax.h>
#include <RE/B/BSLightingShaderProperty.h>
#include <RE/B/BSVisit.h>
#include <RE/N/NiAlphaProperty.h>
#include <nlohmann/json.hpp>

namespace Krypton::Runtime
{
	namespace
	{
		bool IsUnderKryptonNode(const RE::NiAVObject* a_obj)
		{
			for (const auto* cur = a_obj; cur != nullptr; cur = cur->parent) {
				if (const char* nm = cur->name.c_str(); nm) {
					const std::string_view sv{ nm };
					if (sv.starts_with("Krypton_")) {
						return true;
					}
				}
			}
			return false;
		}

		// Shader flags (own emit, two-sided, snow) pick the shader technique when the render passes
		// are built. The property caches the state those passes were built for: clearing the passes
		// alone kept the old technique, so a glow switched on here never showed. Invalidating the
		// cached state makes the renderer rebuild them with the new flags (as PapyrusExtender does).
		// SetupGeometry/FinishSetupGeometry are not called: re-running them on a live property
		// undid the material edits.
		void RebuildShader([[maybe_unused]] RE::BSGeometry* a_geo, RE::BSShaderProperty* a_sp)
		{
			a_sp->lastRenderPassState = std::numeric_limits<std::int32_t>::max();
			a_sp->DoClearRenderPasses();
		}

		std::vector<RE::BSGeometry*> CollectTargetGeometries(RE::TESObjectREFR* a_ref)
		{
			std::vector<RE::BSGeometry*> out;
			auto*                        root3D = a_ref ? a_ref->Get3D() : nullptr;
			if (!root3D) {
				return out;
			}
			RE::BSVisit::TraverseScenegraphGeometries(root3D, [&](RE::BSGeometry* a_geo) -> RE::BSVisit::BSVisitControl {
				if (a_geo && !IsUnderKryptonNode(a_geo)) {
					out.push_back(a_geo);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return out;
		}

		const SubMeshOverride* FindMatchingOverride(
			const MaterialRule& a_rule,
			std::uint32_t       a_shapeIdx,
			std::string_view    a_shapeName)
		{
			const SubMeshOverride* wildcard = nullptr;
			for (const auto& ov : a_rule.parts) {
				if (!ov.enabled) {
					continue;
				}
				if (ov.shapeIndex >= 0 && static_cast<std::uint32_t>(ov.shapeIndex) == a_shapeIdx) {
					return &ov;
				}
				if (!ov.shapeName.empty() && ov.shapeName != "*" && !a_shapeName.empty() &&
					FormUtils::IEquals(ov.shapeName, a_shapeName)) {
					return &ov;
				}
				if (ov.shapeIndex < 0 && ov.shapeName == "*") {
					wildcard = &ov;
				}
			}
			return wildcard;
		}

		// No skyrim_cast on AE 1.6.1170: RTTI casts of shader classes return null there (every part
		// showed "no shader" and only Hide worked). NiObjects use netimmerse_cast (NiRTTI); materials
		// are not NiObjects, so check their type instead.
		RE::BSLightingShaderMaterialBase* LightingMaterialOf(RE::BSShaderMaterial* a_mat)
		{
			return a_mat && a_mat->GetType() == RE::BSShaderMaterial::Type::kLighting ?
			           static_cast<RE::BSLightingShaderMaterialBase*>(a_mat) :
			           nullptr;
		}

		RE::BSShaderMaterial* CloneUncachedMaterial(RE::BSShaderMaterial* a_src)
		{
			if (!a_src) {
				return nullptr;
			}
			auto* clone = a_src->Create();
			if (!clone) {
				return nullptr;
			}
			clone->CopyMembers(a_src);
			// Mark uncached so Skyrim's global BSShaderMaterial table never indexes or tracks this blueprint.
			clone->hashKey = static_cast<std::uint32_t>(-1);
			clone->unk30 = 0;
			return clone;
		}

		// The snapshot clone is owned by the snapshot alone: restores always go through
		// SetMaterial(clone, true), which gives the property its own copy. Sharing it with
		// SetMaterial(clone, false) left the property pointing at memory deleted here when
		// the snapshot was released (rule removed, preview cancelled, 3D reloaded).
		void DestroyUncachedClone(RE::BSShaderMaterial*& a_clone)
		{
			if (a_clone) {
				// BSIntrusiveRefCounted defines TES_HEAP_REDEFINE_NEW(), freeing on Skyrim's heap
				// without calling RemoveMaterial on the global shader material hash table.
				delete a_clone;
				a_clone = nullptr;
			}
		}

		// After a material with another texture set is put on a live property, the geometry has to be
		// set up again so the renderer binds the new textures (what SKSE SetNodeTextureSet and
		// PapyrusExtender do).
		void RefreshGeometry(RE::BSGeometry* a_geo, RE::BSLightingShaderProperty* a_lp)
		{
			a_lp->SetupGeometry(a_geo);
			a_lp->FinishSetupGeometry(a_geo);
		}

		// Texture paths are stored relative to Data ("textures\\a\\b.dds"); accept them with or
		// without the "textures\\" prefix and with forward slashes.
		std::string NormalizeTexturePath(std::string a_path)
		{
			std::ranges::replace(a_path, '/', '\\');
			while (!a_path.empty() && (a_path.front() == '\\' || a_path.front() == ' ')) a_path.erase(0, 1);
			std::string lower = a_path;
			std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (lower.starts_with("data\\")) {
				a_path.erase(0, 5);
				lower.erase(0, 5);
			}
			if (!a_path.empty() && !lower.starts_with("textures\\")) {
				a_path = "textures\\" + a_path;
			}
			return a_path;
		}

		void ApplyUV(RE::BSShaderMaterial* a_mat, const SubMeshOverride& a_ov)
		{
			for (int k = 0; k < 2; ++k) {
				a_mat->texCoordOffset[k] = RE::NiPoint2{ a_ov.uvOffsetU, a_ov.uvOffsetV };
				a_mat->texCoordScale[k] = RE::NiPoint2{ a_ov.uvScaleU != 0.0f ? a_ov.uvScaleU : 1.0f, a_ov.uvScaleV != 0.0f ? a_ov.uvScaleV : 1.0f };
			}
		}

		// Which material feature the filled texture slots need (only from a plain material: switching
		// between special materials, or away from one, breaks the model).
		RE::BSShaderMaterial::Feature WantedFeature(const RE::BSLightingShaderMaterialBase* a_base, const SubMeshOverride& a_ov)
		{
			using F = RE::BSShaderMaterial::Feature;
			const F cur = a_base->GetFeature();
			if (!a_ov.linkShader || !a_ov.HasTextures() || cur != F::kDefault) {
				return cur;
			}
			if (!a_ov.textures[TexSlot::kGlow].empty()) return F::kGlowMap;
			if (!a_ov.textures[TexSlot::kHeight].empty()) return F::kParallax;
			if (!a_ov.textures[TexSlot::kCube].empty()) return F::kEnvironmentMap;
			return cur;
		}

		// Shader flags that go with a material feature switched on by WantedFeature().
		std::uint64_t FlagsForFeature(RE::BSShaderMaterial::Feature a_feature)
		{
			using F = RE::BSShaderMaterial::Feature;
			using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
			switch (a_feature) {
			case F::kGlowMap: return std::to_underlying(Flag::kGlowMap) | std::to_underlying(Flag::kOwnEmit);
			case F::kParallax: return std::to_underlying(Flag::kParallax);
			case F::kEnvironmentMap: return std::to_underlying(Flag::kEnvMap);
			default: return 0;
			}
		}

		// Returns shader flags the caller must add (feature switched for new texture slots).
		std::uint64_t CloneLightingMaterialAndApply(
			RE::BSLightingShaderProperty* a_lp,
			RE::BSShaderMaterial*         a_baseSrc,
			const SubMeshOverride&        a_ov)
		{
			RE::BSShaderMaterial* rawSrc = a_baseSrc ? a_baseSrc : a_lp->material;
			auto*                 curBase = rawSrc ? LightingMaterialOf(rawSrc) : nullptr;
			if (!curBase) {
				if (a_ov.overrideAlpha) {
					a_lp->SetMaterialAlpha(std::clamp(a_ov.alpha, 0.0f, 1.0f));
				}
				return 0;
			}

			const auto                        wanted = WantedFeature(curBase, a_ov);
			RE::BSLightingShaderMaterialBase* sample = nullptr;
			std::uint64_t                     addFlags = 0;
			if (wanted != curBase->GetFeature()) {
				// Another material class (e.g. glow map): new material with the shared base members.
				if (sample = RE::BSLightingShaderMaterialBase::CreateMaterial(wanted); sample) {
					sample->CopyBaseMembers(curBase);
					sample->hashKey = static_cast<std::uint32_t>(-1);
					sample->unk30 = 0;
					addFlags = FlagsForFeature(wanted);
				}
			}
			if (!sample) {
				sample = static_cast<RE::BSLightingShaderMaterialBase*>(CloneUncachedMaterial(curBase));
			}
			if (!sample) {
				return 0;
			}

			if (a_ov.overrideSpecular) {
				sample->specularColor.red = std::clamp(a_ov.specularR, 0.0f, 1.0f);
				sample->specularColor.green = std::clamp(a_ov.specularG, 0.0f, 1.0f);
				sample->specularColor.blue = std::clamp(a_ov.specularB, 0.0f, 1.0f);
				sample->specularPower = std::clamp(a_ov.specularPower, 1.0f, 250.0f);
				sample->specularColorScale = std::clamp(a_ov.specularStrength, 0.0f, 10.0f);
			}
			if (a_ov.overrideAlpha) {
				sample->materialAlpha = std::clamp(a_ov.alpha, 0.0f, 1.0f);
			}
			if (a_ov.overrideUV) {
				ApplyUV(sample, a_ov);
			}
			if (a_ov.overrideEnvMap) {
				const auto feat = sample->GetFeature();
				if (feat == RE::BSShaderMaterial::Feature::kEnvironmentMap) {
					static_cast<RE::BSLightingShaderMaterialEnvmap*>(sample)->envMapScale =
						std::clamp(a_ov.envMapScale, 0.0f, 10.0f);
				} else if (feat == RE::BSShaderMaterial::Feature::kMultilayerParallax) {
					static_cast<RE::BSLightingShaderMaterialMultiLayerParallax*>(sample)->envmapScale =
						std::clamp(a_ov.envMapScale, 0.0f, 10.0f);
				}
			}

			if (a_ov.HasTextures()) {
				// New texture set: the model's paths with the replaced slots swapped in. Loaded by the
				// game's texture manager (from loose files or BSAs); a frame or two of the old texture is normal.
				if (auto* newSet = RE::BSShaderTextureSet::Create(); newSet) {
					RE::BSTextureSet* src = curBase->textureSet.get();
					for (std::uint32_t t = 0; t < kTextureSlots; ++t) {
						const auto        slot = static_cast<RE::BSTextureSet::Texture>(t);
						const std::string repl = a_ov.textures[t].empty() ? std::string{} : NormalizeTexturePath(a_ov.textures[t]);
						const char*       orig = src ? src->GetTexturePath(slot) : nullptr;
						newSet->SetTexturePath(slot, !repl.empty() ? repl.c_str() : (orig ? orig : ""));
					}
					sample->ClearTextures();
					sample->OnLoadTextureSet(0, newSet);
				}
			}

			a_lp->SetMaterial(sample, true);
			if (a_ov.overrideAlpha) {
				a_lp->SetMaterialAlpha(std::clamp(a_ov.alpha, 0.0f, 1.0f));
			}
			if (a_lp->material != sample) {
				delete sample;
			}
			return addFlags;
		}

		SubMeshOverride ParsePartJson(const nlohmann::json& a_j)
		{
			SubMeshOverride ov;
			ov.shapeIndex = a_j.value("shapeIndex", -1);
			ov.shapeName = a_j.value("shapeName", std::string{});
			ov.hidden = a_j.value("hidden", false);
			ov.overrideEmissive = a_j.value("overrideEmissive", false);
			if (a_j.contains("emissiveColor") && a_j["emissiveColor"].is_array() && a_j["emissiveColor"].size() >= 3) {
				ov.emissiveR = a_j["emissiveColor"][0].get<float>();
				ov.emissiveG = a_j["emissiveColor"][1].get<float>();
				ov.emissiveB = a_j["emissiveColor"][2].get<float>();
			}
			ov.emissiveMult = a_j.value("emissiveMult", 1.5f);
			ov.overrideSpecular = a_j.value("overrideSpecular", false);
			if (a_j.contains("specularColor") && a_j["specularColor"].is_array() && a_j["specularColor"].size() >= 3) {
				ov.specularR = a_j["specularColor"][0].get<float>();
				ov.specularG = a_j["specularColor"][1].get<float>();
				ov.specularB = a_j["specularColor"][2].get<float>();
			}
			ov.specularPower = a_j.value("specularPower", 30.0f);
			ov.specularStrength = a_j.value("specularStrength", 1.0f);
			ov.overrideEnvMap = a_j.value("overrideEnvMap", false);
			ov.envMapScale = a_j.value("envMapScale", 1.0f);
			ov.overrideAlpha = a_j.value("overrideAlpha", false);
			ov.alpha = a_j.value("alpha", 1.0f);
			ov.disableSnow = a_j.value("disableSnow", false);
			ov.forceTwoSided = a_j.value("forceTwoSided", false);
			if (const auto t = a_j.find("textures"); t != a_j.end() && t->is_array()) {
				for (std::size_t s = 0; s < kTextureSlots && s < t->size(); ++s) {
					if ((*t)[s].is_string()) {
						ov.textures[s] = (*t)[s].get<std::string>();
					}
				}
			}
			ov.linkShader = a_j.value("linkShader", true);
			if (const auto uv = a_j.find("uv"); uv != a_j.end() && uv->is_object()) {
				ov.overrideUV = true;
				const auto pair = [&](const char* a_key, float& a_u, float& a_v) {
					if (const auto it = uv->find(a_key); it != uv->end() && it->is_array() && it->size() >= 2) {
						a_u = (*it)[0].get<float>();
						a_v = (*it)[1].get<float>();
					}
				};
				pair("offset", ov.uvOffsetU, ov.uvOffsetV);
				pair("scale", ov.uvScaleU, ov.uvScaleV);
				pair("scroll", ov.uvScrollU, ov.uvScrollV);
			}
			ov.condition.mode = ConditionModeFromString(a_j.value("condition", "always"));
			ov.condition.startHour = a_j.value("startHour", 19.0f);
			ov.condition.endHour = a_j.value("endHour", 6.0f);
			ov.enabled = a_j.value("enabled", true);
			return ov;
		}

		nlohmann::json SerializePartJson(const SubMeshOverride& a_ov)
		{
			auto j = nlohmann::json{
				{ "shapeIndex", a_ov.shapeIndex },
				{ "shapeName", a_ov.shapeName },
				{ "hidden", a_ov.hidden },
				{ "overrideEmissive", a_ov.overrideEmissive },
				{ "emissiveColor", { a_ov.emissiveR, a_ov.emissiveG, a_ov.emissiveB } },
				{ "emissiveMult", a_ov.emissiveMult },
				{ "overrideSpecular", a_ov.overrideSpecular },
				{ "specularColor", { a_ov.specularR, a_ov.specularG, a_ov.specularB } },
				{ "specularPower", a_ov.specularPower },
				{ "specularStrength", a_ov.specularStrength },
				{ "overrideEnvMap", a_ov.overrideEnvMap },
				{ "envMapScale", a_ov.envMapScale },
				{ "overrideAlpha", a_ov.overrideAlpha },
				{ "alpha", a_ov.alpha },
				{ "disableSnow", a_ov.disableSnow },
				{ "forceTwoSided", a_ov.forceTwoSided },
				{ "enabled", a_ov.enabled }
			};
			if (a_ov.HasTextures()) {
				j["textures"] = a_ov.textures;  // 8 slots, "" = keep
				j["linkShader"] = a_ov.linkShader;
			}
			if (a_ov.overrideUV) {
				j["uv"] = { { "offset", { a_ov.uvOffsetU, a_ov.uvOffsetV } }, { "scale", { a_ov.uvScaleU, a_ov.uvScaleV } },
					{ "scroll", { a_ov.uvScrollU, a_ov.uvScrollV } } };
			}
			if (!a_ov.condition.IsUnconditional()) {
				j["condition"] = ConditionModeToString(a_ov.condition.mode);
				if (a_ov.condition.mode == ConditionMode::CustomHours) {
					j["startHour"] = a_ov.condition.startHour;
					j["endHour"] = a_ov.condition.endHour;
				}
			}
			return j;
		}
	}

	MaterialOverrideEngine* MaterialOverrideEngine::GetSingleton()
	{
		static MaterialOverrideEngine instance;
		return &instance;
	}

	std::filesystem::path MaterialOverrideEngine::GetConfigFilePath()
	{
		return GetKryptonDataDir() / "Krypton_Materials.json";
	}

	void MaterialOverrideEngine::Initialize()
	{
		LoadConfig();
		logger::info("[MaterialOverrideEngine] Initialized ({} saved material rule(s)).", GetPersistentCount());
	}

	void MaterialOverrideEngine::ReleaseSnapshot(CapturedRefOriginals& a_snap)
	{
		for (auto& gs : a_snap.geos) {
			DestroyUncachedClone(gs.origMaterialClone);
		}
		a_snap.geos.clear();
		a_snap.rootPtr = 0;
	}

	void MaterialOverrideEngine::ClearOriginalsForRef(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		if (auto it = originalsByRef_.find(a_refID); it != originalsByRef_.end()) {
			ReleaseSnapshot(it->second);
			originalsByRef_.erase(it);
		}
	}

	void MaterialOverrideEngine::ClearAllOriginals()
	{
		std::unique_lock lock(mutex_);
		const std::size_t count = originalsByRef_.size();
		for (auto& [id, snap] : originalsByRef_) {
			ReleaseSnapshot(snap);
		}
		originalsByRef_.clear();
		if (count > 0) {
			logger::info("[MaterialOverrideEngine] Cleared {} original material snapshot(s).", count);
		}
	}

	void MaterialOverrideEngine::RecomputeFastPathLocked()
	{
		hasAny_.store(
			!store_.Empty(),
			std::memory_order_relaxed);
	}

	std::optional<MaterialRule> MaterialOverrideEngine::ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const
	{
		return store_.Resolve(a_ref);
	}

	void MaterialOverrideEngine::FlashSubMesh(RE::FormID a_refID, std::uint32_t a_index)
	{
		if (flash_.geo) {
			flash_.geo->SetAppCulled(flash_.origCulled);
			flash_.geo.reset();
		}
		auto*      ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refID);
		const auto geos = CollectTargetGeometries(ref);
		if (a_index >= geos.size()) {
			flashActive_.store(false);
			return;
		}
		flash_.geo.reset(geos[a_index]);
		flash_.origCulled = geos[a_index]->GetAppCulled();
		flash_.start = std::chrono::steady_clock::now();
		flashActive_.store(true);
		TickFlash();
	}

	void MaterialOverrideEngine::TickFlash()
	{
		if (!flash_.geo) {
			flashActive_.store(false);
			return;
		}
		const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - flash_.start).count();
		if (t >= 1.0f) {
			flash_.geo->SetAppCulled(flash_.origCulled);
			flash_.geo.reset();
			flashActive_.store(false);
			return;
		}
		// 4 blinks: hidden / shown every 125 ms (a hidden part is shown instead).
		const bool flip = (static_cast<int>(t / 0.125f) % 2) == 0;
		flash_.geo->SetAppCulled(flip ? !flash_.origCulled : flash_.origCulled);
	}

	void MaterialOverrideEngine::OnScrollTick(float a_elapsedSeconds)
	{
		std::erase_if(scrolls_, [](const ScrollEntry& e) { return !e.geo || !e.geo->parent; });  // 3D unloaded
		for (auto& e : scrolls_) {
			auto* prop = e.geo->GetGeometryRuntimeData().shaderProperty.get();
			auto* mat = prop ? prop->material : nullptr;
			if (!mat) {
				continue;
			}
			// The property owns a unique copy of the material (SetMaterial(..., true)): safe to animate.
			const float u = e.baseU + std::fmod(e.speedU * a_elapsedSeconds, 1.0f);
			const float v = e.baseV + std::fmod(e.speedV * a_elapsedSeconds, 1.0f);
			mat->texCoordOffset[0] = RE::NiPoint2{ u, v };
			mat->texCoordOffset[1] = RE::NiPoint2{ u, v };
		}
		hasScrolling_.store(!scrolls_.empty(), std::memory_order_relaxed);
	}

	void MaterialOverrideEngine::OnConditionTick()
	{
		std::vector<std::pair<RE::FormID, std::uint64_t>> refs(condState_.begin(), condState_.end());
		for (const auto& [refID, lastMask] : refs) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(refID);
			if (!ref || !ref->Get3D()) {
				condState_.erase(refID);
				continue;
			}
			std::optional<MaterialRule> eff;
			{
				std::shared_lock lock(mutex_);
				eff = ResolveEffectiveLocked(ref);
			}
			if (!eff) {
				condState_.erase(refID);
				continue;
			}
			std::uint64_t mask = 0;
			const auto    geos = CollectTargetGeometries(ref);
			for (std::uint32_t i = 0; i < geos.size(); ++i) {
				const std::string_view name = geos[i]->name.c_str() ? geos[i]->name.c_str() : "";
				if (const auto* ov = FindMatchingOverride(*eff, i, name); ov && !ov->condition.IsUnconditional() &&
																		  EvaluateCondition(ov->condition, ref)) {
					mask |= (1ull << std::min<std::uint32_t>(i, 63));
				}
			}
			if (mask != lastMask) {
				ApplyToRef(ref);  // updates condState_
			}
		}
		hasConditioned_.store(!condState_.empty(), std::memory_order_relaxed);
	}

	std::vector<SubMeshInfo> MaterialOverrideEngine::InspectSubMeshes(RE::TESObjectREFR* a_ref)
	{
		std::vector<SubMeshInfo> out;
		const auto               geos = CollectTargetGeometries(a_ref);
		for (std::uint32_t i = 0; i < geos.size(); ++i) {
			auto*       geo = geos[i];
			SubMeshInfo info;
			info.index = i;
			info.name = (geo->name.c_str() && geo->name.c_str()[0] != '\0') ? geo->name.c_str() : std::format("Shape_{}", i);
			info.isCulled = geo->GetAppCulled();

			auto* effObj = geo->GetGeometryRuntimeData().shaderProperty.get();
			if (auto* lp = effObj ? netimmerse_cast<RE::BSLightingShaderProperty*>(effObj) : nullptr; lp) {
				info.shaderKind = "Lighting";
				info.alpha = lp->alpha;
				info.snowFlag = lp->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kSnow,
					RE::BSShaderProperty::EShaderPropertyFlag::kMultiIndexSnow);
				info.twoSided = lp->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTwoSided);
				if (lp->emissiveColor) {
					info.emissiveR = lp->emissiveColor->red;
					info.emissiveG = lp->emissiveColor->green;
					info.emissiveB = lp->emissiveColor->blue;
				}
				info.emissiveMult = lp->emissiveMult;
				if (auto* baseTex = lp->GetBaseTexture(); baseTex && baseTex->name.c_str()) {
					info.diffuseTex = baseTex->name.c_str();
				}
				if (auto* mat = lp->material ? LightingMaterialOf(lp->material) : nullptr; mat) {
					if (auto* set = mat->textureSet.get(); set) {
						for (std::uint32_t t = 0; t < kTextureSlots; ++t) {
							const char* path = set->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(t));
							info.textures[t] = path ? path : "";
							std::string lower = info.textures[t];
							std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
							info.pbr |= lower.find("\\pbr\\") != std::string::npos || lower.starts_with("pbr\\");
						}
					}
					info.feature = static_cast<int>(mat->GetFeature());
					info.maybeComplex = mat->GetFeature() == RE::BSShaderMaterial::Feature::kEnvironmentMap &&
					                    !info.textures[TexSlot::kCubeMask].empty();
					info.specularR = mat->specularColor.red;
					info.specularG = mat->specularColor.green;
					info.specularB = mat->specularColor.blue;
					info.specularPower = mat->specularPower;
					info.specularStrength = mat->specularColorScale;
					info.alpha = mat->materialAlpha;
					if (mat->GetFeature() == RE::BSShaderMaterial::Feature::kEnvironmentMap) {
						info.hasEnvMap = true;
						info.envMapScale = static_cast<RE::BSLightingShaderMaterialEnvmap*>(mat)->envMapScale;
					} else if (mat->GetFeature() == RE::BSShaderMaterial::Feature::kMultilayerParallax) {
						info.hasEnvMap = true;
						info.envMapScale = static_cast<RE::BSLightingShaderMaterialMultiLayerParallax*>(mat)->envmapScale;
					}
				}
			} else if (auto* ep = effObj ? netimmerse_cast<RE::BSEffectShaderProperty*>(effObj) : nullptr; ep) {
				info.shaderKind = "Effect";
				info.alpha = ep->alpha;
				info.twoSided = ep->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTwoSided);
				if (ep->material && ep->material->GetType() == RE::BSShaderMaterial::Type::kEffect) {
					auto* em = static_cast<RE::BSEffectShaderMaterial*>(ep->material);
					info.emissiveR = em->baseColor.red;
					info.emissiveG = em->baseColor.green;
					info.emissiveB = em->baseColor.blue;
					info.emissiveMult = em->baseColorScale;
					if (const char* src = em->sourceTexturePath.c_str(); src && src[0] != '\0') {
						info.effectTexture = src;
					}
				}
			} else {
				info.shaderKind = "None";
			}
			out.push_back(std::move(info));
		}
		return out;
	}

	bool MaterialOverrideEngine::ShouldApplyToRef(const RE::TESObjectREFR* a_ref) const
	{
		if (!hasAny_.load(std::memory_order_relaxed) || !a_ref) {
			return false;
		}
		std::shared_lock lock(mutex_);
		const auto       eff = ResolveEffectiveLocked(a_ref);
		return eff.has_value() && eff->enabled && !eff->parts.empty();
	}

	bool MaterialOverrideEngine::ApplyToRef(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref || a_ref->IsDeleted() || !a_ref->Get3D()) {
			return false;
		}
		// A part blink restores the culled state it saw when it started; stop it first, or a "Hide"
		// applied during the blink is undone when the blink ends.
		if (flash_.geo) {
			flash_.geo->SetAppCulled(flash_.origCulled);
			flash_.geo.reset();
			flashActive_.store(false);
		}
		const auto       refID = a_ref->GetFormID();
		const auto       rootAddr = reinterpret_cast<std::uintptr_t>(a_ref->Get3D());
		std::optional<MaterialRule> effective;
		bool                        hasOrig = false;
		{
			std::shared_lock lock(mutex_);
			effective = ResolveEffectiveLocked(a_ref);
			hasOrig = originalsByRef_.contains(refID);
		}
		if (!effective || !effective->enabled || effective->parts.empty()) {
			std::erase_if(scrolls_, [&](const ScrollEntry& e) { return e.refID == refID; });
			condState_.erase(refID);
			hasScrolling_.store(!scrolls_.empty(), std::memory_order_relaxed);
			hasConditioned_.store(!condState_.empty(), std::memory_order_relaxed);
		}
		if ((!effective || !effective->enabled || effective->parts.empty()) && !hasOrig) {
			if (effective) {
				logger::info("[MaterialOverrideEngine] Apply ref={:08X}: nothing to do (enabled={} parts={})",
					refID, effective->enabled, effective->parts.size());
			}
			return false;
		}

		const auto geos = CollectTargetGeometries(a_ref);

		// Check if we already captured originals for THIS exact 3D instance
		CapturedRefOriginals* snapPtr = nullptr;
		{
			std::unique_lock lock(mutex_);
			auto it = originalsByRef_.find(refID);
			if (it != originalsByRef_.end() && it->second.rootPtr != rootAddr) {
				ReleaseSnapshot(it->second);
				originalsByRef_.erase(it);
				it = originalsByRef_.end();
			}

			if ((!effective || !effective->enabled || effective->parts.empty())) {
				if (it == originalsByRef_.end()) {
					return false;
				}
				// Restore all captured originals back cleanly
				for (auto& gs : it->second.geos) {
					if (gs.index >= geos.size()) {
						continue;
					}
					auto* geo = geos[gs.index];
					geo->SetAppCulled(gs.wasCulled);
					auto* effObj = geo->GetGeometryRuntimeData().shaderProperty.get();
					if (auto* sp = effObj; sp) {
						sp->flags = static_cast<RE::BSShaderProperty::EShaderPropertyFlag>(gs.origFlags);
						sp->alpha = gs.origPropAlpha;
						if (gs.origMaterialClone) {
							sp->SetMaterial(gs.origMaterialClone, true);
						}
						if (auto* lp = netimmerse_cast<RE::BSLightingShaderProperty*>(sp); lp) {
							if (gs.texSwapped) {
								RefreshGeometry(geo, lp);
								gs.texSwapped = false;
							}
							lp->emissiveMult = gs.origEmissiveMult;
							if (gs.hadEmissiveColor) {
								if (!lp->emissiveColor) {
									lp->emissiveColor = RE::calloc<RE::NiColor>(1);
								}
								if (lp->emissiveColor) {
									*lp->emissiveColor = gs.origEmissive;
								}
							} else if (gs.weAllocEmissive && lp->emissiveColor) {
								RE::free(lp->emissiveColor);
								lp->emissiveColor = nullptr;
								gs.weAllocEmissive = false;
							}
						}
						if (!gs.hadAlphaProp) {
							geo->GetGeometryRuntimeData().alphaProperty.reset();
						}
						RebuildShader(geo, sp);
					}
				}
				ReleaseSnapshot(it->second);
				originalsByRef_.erase(it);
				return true;
			}

			if (it == originalsByRef_.end()) {
				CapturedRefOriginals fresh;
				fresh.rootPtr = rootAddr;
				fresh.geos.reserve(geos.size());
				for (std::uint32_t i = 0; i < geos.size(); ++i) {
					auto*            geo = geos[i];
					OriginalGeoState gs;
					gs.index = i;
					gs.wasCulled = geo->GetAppCulled();
					gs.hadAlphaProp = geo->GetGeometryRuntimeData().alphaProperty.get() != nullptr;
					auto* effObj = geo->GetGeometryRuntimeData().shaderProperty.get();
					if (auto* sp = effObj; sp) {
						gs.origFlags = sp->flags.underlying();
						gs.origPropAlpha = sp->alpha;
						gs.origMaterialClone = CloneUncachedMaterial(sp->material);
						if (auto* lp = netimmerse_cast<RE::BSLightingShaderProperty*>(sp); lp) {
							gs.origEmissiveMult = lp->emissiveMult;
							if (lp->emissiveColor) {
								gs.hadEmissiveColor = true;
								gs.origEmissive = *lp->emissiveColor;
							}
						}
					}
					fresh.geos.push_back(gs);
				}
				it = originalsByRef_.emplace(refID, std::move(fresh)).first;
			}
			snapPtr = &it->second;
		}

		// Diagnostics: one line per apply (rate-limited) with what was changed on which part.
		std::string diag;
		int         matched = 0;
		bool          anyConditioned = false;
		std::uint64_t condMask = 0;
		std::erase_if(scrolls_, [&](const ScrollEntry& e) { return e.refID == refID; });
		for (std::uint32_t i = 0; i < geos.size(); ++i) {
			auto*                  geo = geos[i];
			const std::string_view shapeName = geo->name.c_str() ? geo->name.c_str() : "";
			const SubMeshOverride* ov = FindMatchingOverride(*effective, i, shapeName);
			if (ov && !ov->condition.IsUnconditional()) {
				anyConditioned = true;
				if (EvaluateCondition(ov->condition, a_ref)) {
					condMask |= (1ull << std::min<std::uint32_t>(i, 63));
				} else {
					ov = nullptr;  // condition not met: the part looks as in the model
				}
			}
			OriginalGeoState*      orig = nullptr;
			{
				std::unique_lock lock(mutex_);
				if (auto it = originalsByRef_.find(refID); it != originalsByRef_.end() && i < it->second.geos.size()) {
					orig = &it->second.geos[i];
				}
			}

			if (!ov) {
				if (orig) {
					geo->SetAppCulled(orig->wasCulled);
					auto* effObj = geo->GetGeometryRuntimeData().shaderProperty.get();
					if (auto* sp = effObj; sp) {
						sp->flags = static_cast<RE::BSShaderProperty::EShaderPropertyFlag>(orig->origFlags);
						sp->alpha = orig->origPropAlpha;
						if (orig->origMaterialClone) {
							sp->SetMaterial(orig->origMaterialClone, true);
						}
						if (auto* lp = netimmerse_cast<RE::BSLightingShaderProperty*>(sp); lp) {
							if (orig->texSwapped) {
								RefreshGeometry(geo, lp);
								orig->texSwapped = false;
							}
							lp->emissiveMult = orig->origEmissiveMult;
							if (orig->hadEmissiveColor && lp->emissiveColor) {
								*lp->emissiveColor = orig->origEmissive;
							} else if (orig->weAllocEmissive && lp->emissiveColor) {
								RE::free(lp->emissiveColor);
								lp->emissiveColor = nullptr;
								orig->weAllocEmissive = false;
							}
						}
						if (!orig->hadAlphaProp) {
							geo->GetGeometryRuntimeData().alphaProperty.reset();
						}
						RebuildShader(geo, sp);
					}
				}
				continue;
			}

			geo->SetAppCulled(ov->hidden);
			++matched;

			auto* effObj = geo->GetGeometryRuntimeData().shaderProperty.get();
			auto* sp = effObj;
			if (!sp) {
				diag += std::format(" | #{} '{}' culled={} NO-SHADER(prop={})", i, shapeName, geo->GetAppCulled(), effObj != nullptr);
				continue;
			}
			const auto flagsBefore = sp->flags.underlying();

			// Start clean from original flags before toggling flags
			if (orig) {
				sp->flags = static_cast<RE::BSShaderProperty::EShaderPropertyFlag>(orig->origFlags);
				sp->alpha = orig->origPropAlpha;
			}

			if (ov->disableSnow) {
				sp->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kSnow, false);
				sp->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kMultiIndexSnow, false);
			}
			if (ov->forceTwoSided) {
				sp->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kTwoSided, true);
			}

			if (auto* lp = netimmerse_cast<RE::BSLightingShaderProperty*>(sp); lp) {
				if (ov->overrideEmissive) {
					if (!lp->emissiveColor) {
						lp->emissiveColor = RE::calloc<RE::NiColor>(1);
						if (orig) {
							orig->weAllocEmissive = true;
						}
					}
					if (lp->emissiveColor) {
						lp->emissiveColor->red = std::clamp(ov->emissiveR, 0.0f, 1.0f);
						lp->emissiveColor->green = std::clamp(ov->emissiveG, 0.0f, 1.0f);
						lp->emissiveColor->blue = std::clamp(ov->emissiveB, 0.0f, 1.0f);
					}
					lp->emissiveMult = std::clamp(ov->emissiveMult, 0.0f, 50.0f);
					lp->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kOwnEmit, ov->emissiveMult > 0.001f);
				} else if (orig) {
					lp->emissiveMult = orig->origEmissiveMult;
					if (orig->hadEmissiveColor && lp->emissiveColor) {
						*lp->emissiveColor = orig->origEmissive;
					} else if (orig->weAllocEmissive && lp->emissiveColor) {
						RE::free(lp->emissiveColor);
						lp->emissiveColor = nullptr;
						orig->weAllocEmissive = false;
					}
				}

				const bool wantTex = ov->HasTextures();
				if (ov->overrideSpecular || ov->overrideEnvMap || ov->overrideAlpha || ov->overrideUV || wantTex) {
					if (const auto addFlags = CloneLightingMaterialAndApply(lp, orig ? orig->origMaterialClone : nullptr, *ov); addFlags) {
						lp->flags = static_cast<RE::BSShaderProperty::EShaderPropertyFlag>(lp->flags.underlying() | addFlags);
						// Own-emit reads the emissive colour: a plain material may not have one.
						if ((addFlags & std::to_underlying(RE::BSShaderProperty::EShaderPropertyFlag::kOwnEmit)) && !ov->overrideEmissive) {
							if (!lp->emissiveColor) {
								lp->emissiveColor = RE::calloc<RE::NiColor>(1);
								if (orig) {
									orig->weAllocEmissive = true;
								}
							}
							if (lp->emissiveColor && lp->emissiveColor->red + lp->emissiveColor->green + lp->emissiveColor->blue < 0.01f) {
								*lp->emissiveColor = RE::NiColor{ 1.0f, 1.0f, 1.0f };
							}
							if (lp->emissiveMult < 0.01f) {
								lp->emissiveMult = 1.0f;
							}
						}
					}
				} else if (orig && orig->origMaterialClone) {
					lp->SetMaterial(orig->origMaterialClone, true);
				}
				if (wantTex || (orig && orig->texSwapped)) {
					RefreshGeometry(geo, lp);
				}
				if (orig) {
					orig->texSwapped = wantTex;
				}

				if (ov->overrideAlpha && ov->alpha < 0.999f) {
					if (!geo->GetGeometryRuntimeData().alphaProperty.get()) {
						if (auto alphaProp = EnbLightEngine::GetSingleton()->CloneDefaultAlphaProperty(); alphaProp) {
							geo->GetGeometryRuntimeData().alphaProperty = alphaProp;
						}
					}
				} else if (orig && !orig->hadAlphaProp) {
					geo->GetGeometryRuntimeData().alphaProperty.reset();
				}
			} else if (auto* ep = netimmerse_cast<RE::BSEffectShaderProperty*>(sp); ep && ep->material &&
					   ep->material->GetType() == RE::BSShaderMaterial::Type::kEffect) {
				if (ov->overrideEmissive || ov->overrideAlpha || ov->overrideUV) {
					RE::BSShaderMaterial* rawSrc = (orig && orig->origMaterialClone) ? orig->origMaterialClone : ep->material;
					if (auto* sample = static_cast<RE::BSEffectShaderMaterial*>(CloneUncachedMaterial(rawSrc)); sample) {
						if (ov->overrideEmissive) {
							sample->baseColor.red = std::clamp(ov->emissiveR, 0.0f, 1.0f);
							sample->baseColor.green = std::clamp(ov->emissiveG, 0.0f, 1.0f);
							sample->baseColor.blue = std::clamp(ov->emissiveB, 0.0f, 1.0f);
							sample->baseColorScale = std::clamp(ov->emissiveMult, 0.0f, 50.0f);
						}
						if (ov->overrideAlpha) {
							sample->baseColor.alpha = std::clamp(ov->alpha, 0.0f, 1.0f);
							ep->alpha = std::clamp(ov->alpha, 0.0f, 1.0f);
						}
						if (ov->overrideUV) {
							ApplyUV(sample, *ov);
						}
						ep->SetMaterial(sample, true);
						if (ep->material != sample) {
							delete sample;
						}
					}
				} else if (orig && orig->origMaterialClone) {
					ep->SetMaterial(orig->origMaterialClone, true);
				}
			}

			RebuildShader(geo, sp);
			if (ov->overrideUV && (ov->uvScrollU != 0.0f || ov->uvScrollV != 0.0f)) {
				scrolls_.push_back({ refID, RE::NiPointer<RE::BSGeometry>(geo), ov->uvOffsetU, ov->uvOffsetV, ov->uvScrollU, ov->uvScrollV });
			}
			{
				const auto* lpD = netimmerse_cast<RE::BSLightingShaderProperty*>(sp);
				diag += std::format(" | #{} '{}' {} culled={} flags {:X}->{:X} alpha={:.2f}",
					i, shapeName, lpD ? "Lighting" : (netimmerse_cast<RE::BSEffectShaderProperty*>(sp) ? "Effect" : "Other"),
					geo->GetAppCulled(), flagsBefore, sp->flags.underlying(), sp->alpha);
				if (lpD) {
					diag += std::format(" emit={}({:.2f},{:.2f},{:.2f})x{:.2f} mat={}",
						lpD->emissiveColor != nullptr,
						lpD->emissiveColor ? lpD->emissiveColor->red : 0.0f, lpD->emissiveColor ? lpD->emissiveColor->green : 0.0f,
						lpD->emissiveColor ? lpD->emissiveColor->blue : 0.0f, lpD->emissiveMult,
						lpD->material ? static_cast<int>(lpD->material->GetFeature()) : -1);
				}
			}
		}

		hasScrolling_.store(!scrolls_.empty(), std::memory_order_relaxed);
		if (anyConditioned) {
			condState_[refID] = condMask;
		} else {
			condState_.erase(refID);
		}
		hasConditioned_.store(!condState_.empty(), std::memory_order_relaxed);

		static std::chrono::steady_clock::time_point s_lastDiag{};
		const auto now = std::chrono::steady_clock::now();
		if (now - s_lastDiag > std::chrono::milliseconds(400)) {
			s_lastDiag = now;
			logger::info("[MaterialOverrideEngine] Apply ref={:08X}: rule={} enabled={} parts={} geos={} matched={}{}",
				refID, effective.has_value(), effective && effective->enabled, effective ? effective->parts.size() : 0,
				geos.size(), matched, diag);
		}
		return true;
	}

	bool MaterialOverrideEngine::ApplyToHandle(RE::ObjectRefHandle a_handle)
	{
		auto  ptr = a_handle.get();
		auto* ref = ptr.get();
		return ref ? ApplyToRef(ref) : false;
	}

	void MaterialOverrideEngine::RefreshAllLoaded()
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes) {
			return;
		}
		std::size_t applied = 0;
		tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (a_ref && a_ref->Get3D() && ApplyToRef(a_ref)) {
				++applied;
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		if (applied > 0) {
			logger::info("[MaterialOverrideEngine] RefreshAllLoaded: updated {} ref(s).", applied);
		}
	}

	void MaterialOverrideEngine::RefreshMatchingLoaded(EffectScope a_scope, std::string_view a_key, RE::FormID a_formID)
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes) {
			return;
		}
		const std::string normKey = a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (a_ref && a_ref->Get3D() && RefMatchesRule(a_ref, a_scope, normKey, a_formID)) {
				ApplyToRef(a_ref);
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
	}

	void MaterialOverrideEngine::SetPreviewRule(RE::FormID a_refID, const MaterialRule& a_rule)
	{
		if (a_refID == 0) {
			return;
		}
		std::unique_lock lock(mutex_);
		store_.preview[a_refID] = a_rule;
		RecomputeFastPathLocked();
	}

	void MaterialOverrideEngine::ClearPreviewRule(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		store_.preview.erase(a_refID);
		RecomputeFastPathLocked();
	}

	void MaterialOverrideEngine::ClearAllPreviews()
	{
		std::unique_lock lock(mutex_);
		store_.preview.clear();
		RecomputeFastPathLocked();
	}

	std::optional<MaterialRule> MaterialOverrideEngine::GetPreviewRule(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		return store_.FindPreview(a_refID);
	}

	bool MaterialOverrideEngine::SaveRecord(const MaterialRule& a_rule, std::string& a_outMessage)
	{
		MaterialRule norm = a_rule;
		norm.key = norm.scope == EffectScope::ModelPath ? NormalizeModelKey(norm.key) : NormalizeSpecKey(norm.key);
		if (norm.key.empty()) {
			a_outMessage = "Material rule key is empty.";
			return false;
		}
		if (norm.scope != EffectScope::ModelPath && norm.formID == 0) {
			norm.formID = FormUtils::ResolveFormSpec(norm.key);
		}
		if (norm.parts.empty()) {
			// Nothing in it and nothing saved before: there is nothing to remove either.
			if (!FindPersistentRecord(norm.scope, norm.key)) {
				a_outMessage = "Nothing to save: the list is empty and there is no saved rule.";
				logger::info("[Save] {} ({})", a_outMessage, norm.key);
				return true;
			}
			return RemoveRecord(norm.scope, norm.key, a_outMessage);
		}

		{
			std::unique_lock lock(mutex_);
			store_.PutSaved(norm);
			RecomputeFastPathLocked();
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Saved material override ({} part(s), {}) for '{}'.",
			norm.parts.size(), ScopeToString(norm.scope), norm.key);
		logger::info("[MaterialOverrideEngine] {}", a_outMessage);
		Building::ProjectRules::Changed("material", static_cast<int>(norm.scope), norm.key, false);
		return true;
	}

	bool MaterialOverrideEngine::RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage)
	{
		const std::string normKey = a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		bool              removed = false;
		{
			std::unique_lock lock(mutex_);
			removed = store_.EraseSaved(a_scope, normKey);
			RecomputeFastPathLocked();
		}
		if (!removed) {
			a_outMessage = std::format("No saved material rule for '{}'.", normKey);
			return false;
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Removed material rule '{}' ({}).", normKey, ScopeToString(a_scope));
		Building::ProjectRules::Changed("material", static_cast<int>(a_scope), normKey, true);
		return true;
	}

	std::optional<MaterialRule> MaterialOverrideEngine::FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const
	{
		std::shared_lock lock(mutex_);
		return ResolveEffectiveLocked(a_ref);
	}

	std::optional<MaterialRule> MaterialOverrideEngine::FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const
	{
		std::shared_lock lock(mutex_);
		return store_.FindSaved(a_scope, a_key);
	}

	std::vector<MaterialRule> MaterialOverrideEngine::GetAllRecords() const
	{
		std::shared_lock lock(mutex_);
		return store_.AllSaved();
	}

	std::size_t MaterialOverrideEngine::GetPersistentCount() const
	{
		std::shared_lock lock(mutex_);
		return store_.SavedCount();
	}

	namespace
	{
		HeldRules g_heldRules;
	}

	bool MaterialOverrideEngine::LoadConfig()
	{
		const auto      path = GetConfigFilePath();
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
			if (!j.is_object() || !j.contains("materials") || !j["materials"].is_array()) {
				ifs.close();
				QuarantineBrokenConfig(path, "unexpected layout");
				return false;
			}
			std::unordered_map<std::string, MaterialRule> newRef, newBase, newModel;
			std::size_t                                   loaded = 0;

			g_heldRules.Clear();
			for (const auto& item : j["materials"]) {
				if (!item.is_object()) {
					continue;
				}
				const auto scopeOpt = ScopeFromString(item.value("scope", "reference"));
				if (!scopeOpt) {
					continue;
				}
				MaterialRule rec;
				rec.scope = *scopeOpt;
				rec.key = rec.scope == EffectScope::ModelPath ?
							  NormalizeModelKey(item.value("key", std::string{})) :
							  NormalizeSpecKey(item.value("key", std::string{}));
				if (rec.key.empty()) {
					continue;
				}
				if (rec.scope != EffectScope::ModelPath) {
					rec.formID = FormUtils::ResolveFormSpec(rec.key);
					if (rec.formID == 0 && !IsPlacedKey(rec.key)) {
						g_heldRules.Add(item.dump());
						continue;
					}
				}
				rec.displayName = item.value("displayName", rec.key);
				rec.enabled = item.value("enabled", true);
				if (item.contains("parts") && item["parts"].is_array()) {
					for (const auto& pj : item["parts"]) {
						if (pj.is_object()) {
							rec.parts.push_back(ParsePartJson(pj));
						}
					}
				}
				if (rec.parts.empty()) {
					continue;
				}
				switch (rec.scope) {
				case EffectScope::Reference: newRef[rec.key] = std::move(rec); break;
				case EffectScope::BaseForm: newBase[rec.key] = std::move(rec); break;
				case EffectScope::ModelPath: newModel[rec.key] = std::move(rec); break;
				}
				++loaded;
			}

			{
				std::unique_lock lock(mutex_);
				store_.ReplaceSaved(std::move(newRef), std::move(newBase), std::move(newModel));
				RecomputeFastPathLocked();
			}
			logger::info("[MaterialOverrideEngine] Loaded '{}': {} material rule(s).", FormUtils::PathToUtf8(path), loaded);
			if (const auto held = g_heldRules.Count(); held > 0) {
				logger::warn("[MaterialOverrideEngine] {} rule(s) kept on hold: their plugin is not loaded. They stay in the file and apply again once it is.", held);
			}
			return true;
		} catch (const std::exception& e) {
			logger::error("[MaterialOverrideEngine] Parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
			ifs.close();
			QuarantineBrokenConfig(path, e.what());
			return false;
		}
	}

	bool MaterialOverrideEngine::SaveConfig(std::string& a_outMessage)
	{
		const auto     all = GetAllRecords();
		nlohmann::json root;
		root["version"] = 1;
		root["materials"] = nlohmann::json::array();

		for (const auto& rec : all) {
			nlohmann::json item;
			item["scope"] = ScopeToString(rec.scope);
			item["key"] = rec.key;
			item["displayName"] = rec.displayName;
			item["enabled"] = rec.enabled;
			item["parts"] = nlohmann::json::array();
			for (const auto& p : rec.parts) {
				item["parts"].push_back(SerializePartJson(p));
			}
			root["materials"].push_back(std::move(item));
		}

		for (const auto& held : g_heldRules.Snapshot()) {
			try {
				root["materials"].push_back(nlohmann::json::parse(held));
			} catch (...) {
			}
		}

		return WriteTextAtomicWithBackup(
			GetConfigFilePath(),
			GetKryptonBackupDir(),
			"Krypton_Materials",
			root.dump(2),
			a_outMessage);
	}

	nlohmann::json MaterialOverrideEngine::ItemToJson(const SubMeshOverride& a_item) { return SerializePartJson(a_item); }
	SubMeshOverride MaterialOverrideEngine::ItemFromJson(const nlohmann::json& a_j) { return ParsePartJson(a_j); }

	void MaterialOverrideEngine::SetModRules(std::vector<MaterialRule> a_rules)
	{
		std::unique_lock lock(mutex_);
		store_.ReplaceMods(std::move(a_rules));
		RecomputeFastPathLocked();
	}
}
