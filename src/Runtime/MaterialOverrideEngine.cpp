#include "Runtime/MaterialOverrideEngine.h"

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

		void CloneLightingMaterialAndApply(
			RE::BSLightingShaderProperty* a_lp,
			RE::BSShaderMaterial*         a_baseSrc,
			const SubMeshOverride&        a_ov)
		{
			RE::BSShaderMaterial* rawSrc = a_baseSrc ? a_baseSrc : a_lp->material;
			auto*                 curBase = rawSrc ? skyrim_cast<RE::BSLightingShaderMaterialBase*>(rawSrc) : nullptr;
			if (!curBase) {
				if (a_ov.overrideAlpha) {
					a_lp->SetMaterialAlpha(std::clamp(a_ov.alpha, 0.0f, 1.0f));
				}
				return;
			}

			auto* sample = static_cast<RE::BSLightingShaderMaterialBase*>(CloneUncachedMaterial(curBase));
			if (!sample) {
				return;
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

			a_lp->SetMaterial(sample, true);
			if (a_ov.overrideAlpha) {
				a_lp->SetMaterialAlpha(std::clamp(a_ov.alpha, 0.0f, 1.0f));
			}
			if (a_lp->material != sample) {
				delete sample;
			}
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
			ov.enabled = a_j.value("enabled", true);
			return ov;
		}

		nlohmann::json SerializePartJson(const SubMeshOverride& a_ov)
		{
			return nlohmann::json{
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
			!previewByRef_.empty() || !byRefKey_.empty() || !byBaseKey_.empty() || !byModelKey_.empty(),
			std::memory_order_relaxed);
	}

	std::optional<MaterialRule> MaterialOverrideEngine::ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const
	{
		if (!a_ref) {
			return std::nullopt;
		}
		if (const auto it = previewByRef_.find(a_ref->GetFormID()); it != previewByRef_.end()) {
			return it->second;
		}
		const auto refSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_ref));
		if (!refSpec.empty()) {
			if (const auto it = byRefKey_.find(refSpec); it != byRefKey_.end()) {
				return it->second;
			}
		}
		const auto* base = a_ref->GetBaseObject();
		if (base) {
			const auto baseSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(base));
			if (!baseSpec.empty()) {
				if (const auto it = byBaseKey_.find(baseSpec); it != byBaseKey_.end()) {
					return it->second;
				}
			}
			const auto modelKey = NormalizeModelKey(FormUtils::GetModelPath(base));
			if (!modelKey.empty()) {
				if (const auto it = byModelKey_.find(modelKey); it != byModelKey_.end()) {
					return it->second;
				}
			}
		}
		return std::nullopt;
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

			auto* effObj = geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get();
			if (auto* lp = effObj ? skyrim_cast<RE::BSLightingShaderProperty*>(effObj) : nullptr; lp) {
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
				if (auto* mat = lp->material ? skyrim_cast<RE::BSLightingShaderMaterialBase*>(lp->material) : nullptr; mat) {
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
			} else if (auto* ep = effObj ? skyrim_cast<RE::BSEffectShaderProperty*>(effObj) : nullptr; ep) {
				info.shaderKind = "Effect";
				info.alpha = ep->alpha;
				info.twoSided = ep->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTwoSided);
				if (ep->material && ep->material->GetType() == RE::BSShaderMaterial::Type::kEffect) {
					auto* em = static_cast<RE::BSEffectShaderMaterial*>(ep->material);
					info.emissiveR = em->baseColor.red;
					info.emissiveG = em->baseColor.green;
					info.emissiveB = em->baseColor.blue;
					info.emissiveMult = em->baseColorScale;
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
		const auto       refID = a_ref->GetFormID();
		const auto       rootAddr = reinterpret_cast<std::uintptr_t>(a_ref->Get3D());
		std::optional<MaterialRule> effective;
		bool                        hasOrig = false;
		{
			std::shared_lock lock(mutex_);
			effective = ResolveEffectiveLocked(a_ref);
			hasOrig = originalsByRef_.contains(refID);
		}
		if ((!effective || !effective->enabled || effective->parts.empty()) && !hasOrig) {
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
					auto* effObj = geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get();
					if (auto* sp = effObj ? skyrim_cast<RE::BSShaderProperty*>(effObj) : nullptr; sp) {
						sp->flags = static_cast<RE::BSShaderProperty::EShaderPropertyFlag>(gs.origFlags);
						sp->alpha = gs.origPropAlpha;
						if (gs.origMaterialClone) {
							sp->SetMaterial(gs.origMaterialClone, true);
						}
						if (auto* lp = skyrim_cast<RE::BSLightingShaderProperty*>(sp); lp) {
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
							geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty].reset();
						}
						sp->DoClearRenderPasses();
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
					gs.hadAlphaProp = geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty].get() != nullptr;
					auto* effObj = geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get();
					if (auto* sp = effObj ? skyrim_cast<RE::BSShaderProperty*>(effObj) : nullptr; sp) {
						gs.origFlags = sp->flags.underlying();
						gs.origPropAlpha = sp->alpha;
						gs.origMaterialClone = CloneUncachedMaterial(sp->material);
						if (auto* lp = skyrim_cast<RE::BSLightingShaderProperty*>(sp); lp) {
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

		for (std::uint32_t i = 0; i < geos.size(); ++i) {
			auto*                  geo = geos[i];
			const std::string_view shapeName = geo->name.c_str() ? geo->name.c_str() : "";
			const SubMeshOverride* ov = FindMatchingOverride(*effective, i, shapeName);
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
					auto* effObj = geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get();
					if (auto* sp = effObj ? skyrim_cast<RE::BSShaderProperty*>(effObj) : nullptr; sp) {
						sp->flags = static_cast<RE::BSShaderProperty::EShaderPropertyFlag>(orig->origFlags);
						sp->alpha = orig->origPropAlpha;
						if (orig->origMaterialClone) {
							sp->SetMaterial(orig->origMaterialClone, true);
						}
						if (auto* lp = skyrim_cast<RE::BSLightingShaderProperty*>(sp); lp) {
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
							geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty].reset();
						}
						sp->DoClearRenderPasses();
					}
				}
				continue;
			}

			geo->SetAppCulled(ov->hidden);

			auto* effObj = geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get();
			auto* sp = effObj ? skyrim_cast<RE::BSShaderProperty*>(effObj) : nullptr;
			if (!sp) {
				continue;
			}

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

			if (auto* lp = skyrim_cast<RE::BSLightingShaderProperty*>(sp); lp) {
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

				if (ov->overrideSpecular || ov->overrideEnvMap || ov->overrideAlpha) {
					CloneLightingMaterialAndApply(lp, orig ? orig->origMaterialClone : nullptr, *ov);
				} else if (orig && orig->origMaterialClone) {
					lp->SetMaterial(orig->origMaterialClone, true);
				}

				if (ov->overrideAlpha && ov->alpha < 0.999f) {
					if (!geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty].get()) {
						if (auto alphaProp = EnbLightEngine::GetSingleton()->CloneDefaultAlphaProperty(); alphaProp) {
							geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty] = alphaProp;
						}
					}
				} else if (orig && !orig->hadAlphaProp) {
					geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty].reset();
				}
			} else if (auto* ep = skyrim_cast<RE::BSEffectShaderProperty*>(sp); ep && ep->material &&
					   ep->material->GetType() == RE::BSShaderMaterial::Type::kEffect) {
				if (ov->overrideEmissive || ov->overrideAlpha) {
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
						ep->SetMaterial(sample, true);
						if (ep->material != sample) {
							delete sample;
						}
					}
				} else if (orig && orig->origMaterialClone) {
					ep->SetMaterial(orig->origMaterialClone, true);
				}
			}

			sp->DoClearRenderPasses();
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
		previewByRef_[a_refID] = a_rule;
		RecomputeFastPathLocked();
	}

	void MaterialOverrideEngine::ClearPreviewRule(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		previewByRef_.erase(a_refID);
		RecomputeFastPathLocked();
	}

	void MaterialOverrideEngine::ClearAllPreviews()
	{
		std::unique_lock lock(mutex_);
		previewByRef_.clear();
		RecomputeFastPathLocked();
	}

	std::optional<MaterialRule> MaterialOverrideEngine::GetPreviewRule(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = previewByRef_.find(a_refID); it != previewByRef_.end()) {
			return it->second;
		}
		return std::nullopt;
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
			return RemoveRecord(norm.scope, norm.key, a_outMessage);
		}

		{
			std::unique_lock lock(mutex_);
			switch (norm.scope) {
			case EffectScope::Reference: byRefKey_[norm.key] = norm; break;
			case EffectScope::BaseForm: byBaseKey_[norm.key] = norm; break;
			case EffectScope::ModelPath: byModelKey_[norm.key] = norm; break;
			}
			RecomputeFastPathLocked();
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Saved material override ({} part(s), {}) for '{}'.",
			norm.parts.size(), ScopeToString(norm.scope), norm.key);
		logger::info("[MaterialOverrideEngine] {}", a_outMessage);
		return true;
	}

	bool MaterialOverrideEngine::RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage)
	{
		const std::string normKey = a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		bool              removed = false;
		{
			std::unique_lock lock(mutex_);
			switch (a_scope) {
			case EffectScope::Reference: removed = byRefKey_.erase(normKey) > 0; break;
			case EffectScope::BaseForm: removed = byBaseKey_.erase(normKey) > 0; break;
			case EffectScope::ModelPath: removed = byModelKey_.erase(normKey) > 0; break;
			}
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
		return true;
	}

	std::optional<MaterialRule> MaterialOverrideEngine::FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const
	{
		std::shared_lock lock(mutex_);
		return ResolveEffectiveLocked(a_ref);
	}

	std::optional<MaterialRule> MaterialOverrideEngine::FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const
	{
		const std::string normKey = a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		std::shared_lock  lock(mutex_);
		switch (a_scope) {
		case EffectScope::Reference:
			if (const auto it = byRefKey_.find(normKey); it != byRefKey_.end()) return it->second;
			break;
		case EffectScope::BaseForm:
			if (const auto it = byBaseKey_.find(normKey); it != byBaseKey_.end()) return it->second;
			break;
		case EffectScope::ModelPath:
			if (const auto it = byModelKey_.find(normKey); it != byModelKey_.end()) return it->second;
			break;
		}
		return std::nullopt;
	}

	std::vector<MaterialRule> MaterialOverrideEngine::GetAllRecords() const
	{
		std::vector<MaterialRule> out;
		{
			std::shared_lock lock(mutex_);
			out.reserve(byRefKey_.size() + byBaseKey_.size() + byModelKey_.size());
			for (const auto& [k, r] : byRefKey_) out.push_back(r);
			for (const auto& [k, r] : byBaseKey_) out.push_back(r);
			for (const auto& [k, r] : byModelKey_) out.push_back(r);
		}
		std::ranges::sort(out, [](const MaterialRule& a, const MaterialRule& b) {
			return a.scope != b.scope ? static_cast<int>(a.scope) < static_cast<int>(b.scope) : a.key < b.key;
		});
		return out;
	}

	std::size_t MaterialOverrideEngine::GetPersistentCount() const
	{
		std::shared_lock lock(mutex_);
		return byRefKey_.size() + byBaseKey_.size() + byModelKey_.size();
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
				return false;
			}
			std::unordered_map<std::string, MaterialRule> newRef, newBase, newModel;
			std::size_t                                   loaded = 0;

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
					if (rec.formID == 0) {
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
				byRefKey_ = std::move(newRef);
				byBaseKey_ = std::move(newBase);
				byModelKey_ = std::move(newModel);
				RecomputeFastPathLocked();
			}
			logger::info("[MaterialOverrideEngine] Loaded '{}': {} material rule(s).", FormUtils::PathToUtf8(path), loaded);
			return true;
		} catch (const std::exception& e) {
			logger::error("[MaterialOverrideEngine] Parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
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

		return WriteTextAtomicWithBackup(
			GetConfigFilePath(),
			GetKryptonBackupDir(),
			"Krypton_Materials",
			root.dump(2),
			a_outMessage);
	}
}
