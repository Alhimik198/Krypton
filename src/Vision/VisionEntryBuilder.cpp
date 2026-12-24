#include "Vision/VisionEntryBuilder.h"
#include "BOS/BOSRuleResolver.h"
#include "Vision/RefMetrics.h"
#include "Utils/FormUtils.h"
#include "Vision/AiLosRaycaster.h"
#include "Vision/HavokShapeExtractor.h"
#include "UI/Localization.h"

#include <RE/A/ActiveEffect.h>
#include <RE/B/BGSExplosion.h>
#include <RE/B/BGSHazard.h>
#include <RE/B/BSAnimationGraphManager.h>
#include <RE/B/BSEffectShaderMaterial.h>
#include <RE/B/BSEffectShaderProperty.h>
#include <RE/B/BSGeometry.h>
#include <RE/B/BShkbAnimationGraph.h>
#include <RE/B/BSLightingShaderMaterialBase.h>
#include <RE/B/BSLightingShaderProperty.h>
#include <RE/B/BSShaderTextureSet.h>
#include <RE/B/BSVisit.h>
#include <RE/E/Effect.h>
#include <RE/E/EffectSetting.h>
#include <RE/E/Explosion.h>
#include <RE/E/ExtraAliasInstanceArray.h>
#include <RE/E/ExtraEnableStateParent.h>
#include <RE/E/ExtraLinkedRef.h>
#include <RE/E/ExtraMapMarker.h>
#include <RE/E/ExtraMultiBoundRef.h>
#include <RE/E/ExtraOcclusionPlaneRefData.h>
#include <RE/E/ExtraPrimitive.h>
#include <RE/E/ExtraRoomRefData.h>
#include <RE/E/ExtraTeleport.h>
#include <RE/H/Hazard.h>
#include <RE/H/hkbBehaviorGraph.h>
#include <RE/H/hkpRigidBody.h>
#include <RE/M/MagicTarget.h>
#include <RE/T/TESObjectLIGH.h>
#include <RE/T/TESObjectWEAP.h>
#include <RE/V/VirtualMachine.h>

// What the active view modes say about one reference. Main thread. Ported from X-Ray.

namespace Krypton::Vision
{
	using UI::Tr;
	using UI::TrF;
	using UI::TrN;

	namespace
	{
		std::string ShortTexName(const char* a_path)
		{
			if (!a_path || a_path[0] == '\0') return {};
			std::string_view sv(a_path);
			const auto slash = sv.find_last_of("\\/");
			if (slash != std::string_view::npos) {
				sv = sv.substr(slash + 1);
			}
			return std::string(sv);
		}

		void CollectCompactNodes(
			RE::NiAVObject*               a_obj,
			int                           a_parentIdx,
			bool                          a_includeHidden,
			std::size_t                   a_limit,
			std::vector<VisionNodePoint>& a_out)
		{
			if (!a_obj || a_out.size() >= a_limit) {
				return;
			}
			const bool hidden = a_obj->GetAppCulled();
			if (hidden && !a_includeHidden) {
				return;
			}
			const int myIdx = static_cast<int>(a_out.size());
			VisionNodePoint pt;
			pt.name = a_obj->name.c_str() && a_obj->name.c_str()[0] != '\0' ? a_obj->name.c_str() : "Node";
			pt.worldPos[0] = a_obj->world.translate.x;
			pt.worldPos[1] = a_obj->world.translate.y;
			pt.worldPos[2] = a_obj->world.translate.z;
			pt.parentIdx = a_parentIdx;
			pt.isHidden = hidden;
			pt.isGeometry = netimmerse_cast<RE::BSGeometry*>(a_obj) != nullptr;
			a_out.push_back(std::move(pt));

			if (auto* node = a_obj->AsNode(); node) {
				for (const auto& ch : node->GetChildren()) {
					if (ch) {
						CollectCompactNodes(ch.get(), myIdx, a_includeHidden, a_limit, a_out);
					}
				}
			}
		}
	}

	const char* MotionName(std::string_view a_type)
	{
		return a_type == "Dynamic"   ? Tr("dynamic") :
		       a_type == "Fixed"     ? Tr("fixed") :
		       a_type == "Keyframed" ? Tr("moved by animation") :
		       a_type == "Character" ? Tr("character") :
		                               Tr("moving");
	}

	const char* LightKindName(std::string_view a_flags)
	{
		return a_flags == "Flicker"      ? Tr("flickering") :
		       a_flags == "Pulse"        ? Tr("pulsing") :
		       a_flags.ends_with("Shadow") ? Tr("casts shadows") :
		                                   Tr("no shadows");
	}

	void BatchScriptCache::Query(const RE::TESForm* a_form, std::size_t& a_count, std::string& a_firstName) const
	{
		if (!valid || !a_form) return;
		const RE::VMHandle h = const_cast<RE::BSScript::IObjectHandlePolicy*>(policy)->GetHandleForObject(
			a_form->GetFormType(), a_form);
		if (h == 0 || h == static_cast<RE::VMHandle>(0xFFFF00000000ULL)) return;
		// Short per-object lock: never hold the VM's attachedScripts lock across a whole scan.
		RE::BSSpinLockGuard lk(vm->attachedScriptsLock);
		const auto it = vm->attachedScripts.find(h);
		if (it == vm->attachedScripts.end()) return;
		for (const auto& attached : it->second) {
			const auto* obj = attached.get();
			if (!obj) continue;
			const auto* ti = obj->GetTypeInfo();
			if (!ti) continue;
			++a_count;
			if (a_firstName.empty() && ti->GetName()) {
				a_firstName = ti->GetName();
			}
		}
	}

	VisionObjectEntry BuildVisionEntry(
		RE::TESObjectREFR*                              a_ref,
		float                                           a_dist,
		bool                                            a_isSelected,
		std::uint32_t                                   a_matchedModeMask,
		bool                                            a_aiDetectorEligible,
		const BosLiteInfo*                              a_bosObs,
		const AiDetectionContext&            a_aiCtx,
		const VisionSettings&                     a_cfg,
		const BatchScriptCache&                         a_scriptCache,
		const std::unordered_set<RE::FormID>&           a_shadowConflicts,
		FixedShapeCache&  a_fixedHavokCache,
		std::size_t&                                    a_newHavokTris,
		std::size_t&                                    a_shownHavokTris,
		int&                                            a_aiDetBudget,
		const RE::PlayerCharacter*                      a_player,
		const RE::NiPoint3&                             a_playerEyePos,
		int&                                            a_aiLosBudget)
	{
		const auto modeOn = [&](VisionMode m) {
			const auto idx = static_cast<std::size_t>(m);
			if (!a_cfg.modes[idx]) {
				return false;
			}
			if (a_isSelected || a_matchedModeMask == 0) {
				return true;
			}
			return (a_matchedModeMask & (1u << idx)) != 0;
		};
		const auto modeLabelsOn = [&](VisionMode m) {
			if (a_isSelected) {
				return true;
			}
			return a_cfg.layers[static_cast<std::size_t>(m)].showLabels;
		};

		VisionObjectEntry e;
		const auto* base = a_ref->GetBaseObject();
		const auto  ft = base ? base->GetFormType() : a_ref->GetFormType();

		e.refFormID = a_ref->GetFormID();
		e.baseFormID = base ? base->GetFormID() : 0;
		e.displayName = FormUtils::GetDisplayName(a_ref);
		if (a_cfg.density >= 2) {
			e.editorID = base ? FormUtils::GetEditorID(base) : FormUtils::GetEditorID(a_ref);
		}
		e.pluginName = FormUtils::GetPluginName(a_ref);
		if (a_cfg.density >= 2 || modeOn(VisionMode::ScriptsOverrides)) {
			e.overrideCount = std::max(
				FormUtils::GetFormOverrideCount(a_ref),
				base ? FormUtils::GetFormOverrideCount(base) : std::size_t{ 1 });
		}
		e.formType = ft;
		e.formTypeName = FormUtils::GetFormTypeName(ft);
		e.distance = a_dist;
		e.isSelected = a_isSelected;
		e.matchedModeMask = a_matchedModeMask;
		e.aiDetectorEligible = a_aiDetectorEligible;
		e.isDisabled = a_ref->IsDisabled();
		e.is3DLoaded = a_ref->Is3DLoaded() && (a_ref->Get3D() != nullptr);
		e.scale = a_ref->GetScale();

		const auto pos = a_ref->GetPosition();
		e.worldPos[0] = pos.x;
		e.worldPos[1] = pos.y;
		e.worldPos[2] = pos.z;
		e.anchorPos[0] = pos.x;
		e.anchorPos[1] = pos.y;
		e.anchorPos[2] = pos.z + 32.0f;

		const auto bMin = a_ref->GetBoundMin();
		const auto bMax = a_ref->GetBoundMax();
		if (bMax.x > bMin.x || bMax.y > bMin.y || bMax.z > bMin.z) {
			e.hasBounds = true;
			e.boundMin[0] = bMin.x;
			e.boundMin[1] = bMin.y;
			e.boundMin[2] = bMin.z;
			e.boundMax[0] = bMax.x;
			e.boundMax[1] = bMax.y;
			e.boundMax[2] = bMax.z;
		}
		if (auto* node = a_ref->Get3D(); node) {
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					e.rotMatrix[r][c] = node->world.rotate.entry[r][c];
				}
			}
			const float zTop = node->worldBound.center.z + std::min(node->worldBound.radius * 0.65f, 160.0f);
			e.anchorPos[0] = node->worldBound.center.x;
			e.anchorPos[1] = node->worldBound.center.y;
			e.anchorPos[2] = std::max(pos.z + 18.0f, zTop);
		} else {
			RE::NiMatrix3 rotMat;
			const auto ang = a_ref->GetAngle();
			rotMat.SetEulerAnglesXYZ(ang.x, ang.y, ang.z);
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					e.rotMatrix[r][c] = rotMat.entry[r][c];
				}
			}
		}

		// Scene Graph
		if (modeOn(VisionMode::SceneGraph)) {
			if (auto* root3D = a_ref->Get3D(); root3D) {
				const std::size_t nodeCap = a_cfg.density == 0 ? 8 : (a_cfg.density == 1 ? 20 : 48);
				CollectCompactNodes(root3D, -1, a_cfg.sceneGraphShowHidden, nodeCap, e.sceneNodes);
			}
		}

		// Physics & Precision-style Actor/Weapon Capsules
		if (modeOn(VisionMode::Physics)) {
			if (auto* root3D = a_ref->Get3D(); root3D) {
				if (auto* col = root3D->GetCollisionObject(); col) {
					if (auto* rb = col->GetRigidBody(); rb && rb->referencedObject) {
						auto* hkpRb = static_cast<RE::hkpRigidBody*>(rb->referencedObject.get());
						if (hkpRb) {
							e.hasPhysics = true;
							e.physicsMass = hkpRb->motion.GetMass();
							const float invScale = 1.0f / std::max(RE::bhkWorld::GetWorldScale(), 1e-4f);
							const auto* lv = reinterpret_cast<const float*>(&hkpRb->motion.linearVelocity.quad);
							e.physicsVelocity[0] = lv[0] * invScale;
							e.physicsVelocity[1] = lv[1] * invScale;
							e.physicsVelocity[2] = lv[2] * invScale;
							e.physicsSpeed = std::sqrt(e.physicsVelocity[0] * e.physicsVelocity[0] +
							                           e.physicsVelocity[1] * e.physicsVelocity[1] +
							                           e.physicsVelocity[2] * e.physicsVelocity[2]);
							const auto layer = static_cast<std::uint8_t>(hkpRb->collidable.broadPhaseHandle.collisionFilterInfo.GetCollisionLayer());
							e.physicsLayer = RefMetrics::GetCollisionLayerName(layer);
							switch (hkpRb->motion.type.get()) {
							case RE::hkpMotion::MotionType::kDynamic: e.physicsMotionType = "Dynamic"; break;
							case RE::hkpMotion::MotionType::kKeyframed: e.physicsMotionType = "Keyframed"; break;
							case RE::hkpMotion::MotionType::kFixed: e.physicsMotionType = "Fixed"; break;
							case RE::hkpMotion::MotionType::kCharacter: e.physicsMotionType = "Character"; break;
							default: e.physicsMotionType = "Inertia"; break;
							}
							bool overLimit = false;
							if (a_cfg.physicsShowExactShapes) {
								const bool        isFixed = (hkpRb->motion.type.get() == RE::hkpMotion::MotionType::kFixed);
								const std::size_t wanted = (a_isSelected || a_dist < 800.0f) ? 256 : 72;
								const auto        read = [&](HavokWireData& a_out) {
									const std::size_t cap = std::min(wanted, a_newHavokTris);
									HavokShapeExtractor::ExtractRigidBodyGeometry(rb, a_out, cap);
									a_newHavokTris -= std::min(a_newHavokTris, a_out.triangles.size());
									return cap;
								};
								if (isFixed) {
									// The shapes are in world space: an object moved with Krypton needs new ones.
									const FixedShapeKey key{ pos, a_ref->GetAngle(), e.scale };
									auto                it = a_fixedHavokCache.find(e.refFormID);
									const bool          same = it != a_fixedHavokCache.end() && it->second.key == key;
									// A shape that was cut short is read again when more of it may be shown.
									const bool complete = same && (!it->second.shapes.truncated || it->second.cap >= wanted);
									if (!complete && a_newHavokTris > (same ? it->second.cap : 0)) {
										FixedShapes fresh{ key, {}, 0 };
										fresh.cap = read(fresh.shapes);
										if (a_fixedHavokCache.size() >= 512 && it == a_fixedHavokCache.end()) {
											a_fixedHavokCache.clear();
										}
										it = a_fixedHavokCache.insert_or_assign(e.refFormID, std::move(fresh)).first;
									}
									if (it != a_fixedHavokCache.end() && it->second.key == key) {
										e.physicsShapes = it->second.shapes;
									}
								} else if (a_newHavokTris > 0) {
									read(e.physicsShapes);
								}
								// Every triangle is drawn every frame: beyond the limit an object gets a box.
								const auto tris = e.physicsShapes.triangles.size();
								if (tris > a_shownHavokTris && !a_isSelected) {
									e.physicsShapes = {};
									overLimit = true;
								} else {
									a_shownHavokTris -= std::min(a_shownHavokTris, tris);
								}
							}
							if (a_cfg.physicsShowAABB || overLimit) {
								RE::hkAabb aabb{};
								rb->GetAabbWorldspace(aabb);
								const auto* mn = reinterpret_cast<const float*>(&aabb.min.quad);
								const auto* mx = reinterpret_cast<const float*>(&aabb.max.quad);
								if (mx[0] >= mn[0] && mx[1] >= mn[1] && mx[2] >= mn[2]) {
									e.physicsHasAabb = true;
									e.physicsAabbMin[0] = mn[0] * invScale;
									e.physicsAabbMin[1] = mn[1] * invScale;
									e.physicsAabbMin[2] = mn[2] * invScale;
									e.physicsAabbMax[0] = mx[0] * invScale;
									e.physicsAabbMax[1] = mx[1] * invScale;
									e.physicsAabbMax[2] = mx[2] * invScale;
								}
							}
						}
					}
				}

				if (auto* actor = a_ref->As<RE::Actor>(); actor) {
					const float sc = std::clamp(e.scale, 0.4f, 3.0f);
					if (e.physicsShapes.capsules.empty()) {
						HavokCapsulePrim bodyCap{};
						bodyCap.a[0] = pos.x; bodyCap.a[1] = pos.y; bodyCap.a[2] = pos.z + 18.0f * sc;
						bodyCap.b[0] = pos.x; bodyCap.b[1] = pos.y; bodyCap.b[2] = pos.z + 112.0f * sc;
						bodyCap.radius = 22.0f * sc;
						e.weaponCapsules.push_back(bodyCap);
					}
					for (bool left : { false, true }) {
						const auto* eq = actor->GetEquippedObject(left);
						const auto* weap = eq ? eq->As<RE::TESObjectWEAP>() : nullptr;
						if (!weap || weap->IsBow() || weap->IsCrossbow() || weap->IsStaff()) {
							continue;
						}
						const char* boneName = left ? "WeaponLeft" : "WEAPON";
						auto* wNode = root3D->GetObjectByName(boneName);
						if (!wNode && left) {
							wNode = root3D->GetObjectByName("SHIELD");
						}
						if (!wNode) {
							continue;
						}
						const float reachLen = std::clamp(weap->GetReach() * 70.0f, 35.0f, 220.0f);
						const auto& wt = wNode->world.translate;
						const auto& wr = wNode->world.rotate;
						HavokCapsulePrim wc{};
						wc.a[0] = wt.x; wc.a[1] = wt.y; wc.a[2] = wt.z;
						wc.b[0] = wt.x + wr.entry[0][1] * reachLen;
						wc.b[1] = wt.y + wr.entry[1][1] * reachLen;
						wc.b[2] = wt.z + wr.entry[2][1] * reachLen;
						wc.radius = 11.0f;
						e.weaponCapsules.push_back(wc);
					}
				}
			}
		}

		// Material
		if (modeOn(VisionMode::Material)) {
			if (auto* root3D = a_ref->Get3D(); root3D) {
				RE::BSVisit::TraverseScenegraphGeometries(root3D, [&](RE::BSGeometry* a_geo) -> RE::BSVisit::BSVisitControl {
					if (!a_geo) return RE::BSVisit::BSVisitControl::kContinue;
					++e.subMeshCount;
					if (const auto* tri = a_geo->AsTriShape(); tri) {
						e.triangleCount += tri->GetTrishapeRuntimeData().triangleCount;
					}
					if (!e.hasMaterial) {
						if (auto* sp = a_geo->GetGeometryRuntimeData().shaderProperty.get(); sp) {
							e.hasMaterial = true;
							e.materialAlpha = sp->alpha;
							if (auto* lp = netimmerse_cast<RE::BSLightingShaderProperty*>(sp); lp) {
								e.shaderType = "Lighting";
								if (auto* mb = lp->material ? static_cast<RE::BSLightingShaderMaterialBase*>(lp->material) : nullptr; mb) {
									const auto feat = mb->GetFeature();
									e.hasParallax = (feat == RE::BSShaderMaterial::Feature::kParallax ||
									                 feat == RE::BSShaderMaterial::Feature::kParallaxOcc ||
									                 feat == RE::BSShaderMaterial::Feature::kMultilayerParallax);
									switch (feat) {
									case RE::BSShaderMaterial::Feature::kDefault: e.shaderFeature = "Default"; break;
									case RE::BSShaderMaterial::Feature::kEnvironmentMap: e.shaderFeature = "EnvMap"; break;
									case RE::BSShaderMaterial::Feature::kGlowMap: e.shaderFeature = "GlowMap"; break;
									case RE::BSShaderMaterial::Feature::kParallax: e.shaderFeature = "Parallax"; break;
									case RE::BSShaderMaterial::Feature::kParallaxOcc: e.shaderFeature = "ParallaxOcc"; break;
									case RE::BSShaderMaterial::Feature::kMultilayerParallax: e.shaderFeature = "MultiParallax"; break;
									case RE::BSShaderMaterial::Feature::kFaceGen: e.shaderFeature = "FaceGen"; break;
									default: e.shaderFeature = "Other"; break;
									}
									if (auto ts = mb->GetTextureSet(); ts) {
										e.diffuseTex = ShortTexName(ts->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse));
										e.normalTex = ShortTexName(ts->GetTexturePath(RE::BSTextureSet::Texture::kNormal));
									}
								}
							} else if (auto* ep = netimmerse_cast<RE::BSEffectShaderProperty*>(sp); ep) {
								e.shaderType = "Effect";
								e.shaderFeature = "EffectShader";
								if (auto* em = ep->material ? static_cast<RE::BSEffectShaderMaterial*>(ep->material) : nullptr; em) {
									e.diffuseTex = ShortTexName(em->sourceTexturePath.c_str());
									e.normalTex = ShortTexName(em->greyscaleTexturePath.c_str());
								}
							} else {
								e.shaderType = "Shader";
							}
						}
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
		}

		// AI & Perception (proximity-gated expensive raycasts/detection; full detail on eligible or selected NPCs)
		if (auto* actor = a_ref->As<RE::Actor>(); actor) {
			e.isActor = true;
			e.isInCombat = actor->IsInCombat();
			if (modeOn(VisionMode::AIPerception)) {
				e.hasAI = true;
				if (const auto* st = actor->AsActorState(); st) {
					e.aiAlerted = st->IsWeaponDrawn();
				}
				const bool needAiSolve = a_aiDetectorEligible || a_isSelected || modeLabelsOn(VisionMode::AIPerception);
				if (needAiSolve) {
					if (const auto* pkg = actor->GetCurrentPackage(); pkg) {
						e.aiPackage = FormUtils::GetDisplayName(pkg);
					} else {
						e.aiPackage = "";
					}
					if (a_aiDetBudget > 0 || a_isSelected) {
						if (a_aiDetBudget > 0) --a_aiDetBudget;
						if (auto* player = RE::PlayerCharacter::GetSingleton(); player && actor != player) {
							e.detectionLevel = actor->RequestDetectionLevel(player);
						}
					}

					const auto aiMet = RefMetrics::ComputeActorDetection(actor, a_aiCtx);
					e.visionMaxRange = aiMet.visionMaxRange;
					e.detectionRadius = aiMet.visionEffectiveRange;
					e.visionConeDeg = aiMet.visionConeDeg;
					e.detectionHalfFovRad = aiMet.halfFovRad;
					e.hearingRange = aiMet.hearingRange;
					e.hearingRangeNoLos = aiMet.hearingRangeNoLos;
					e.hearingBaselineRange = aiMet.hearingBaselineRange;
					e.playerLightLevel = aiMet.playerLightLevel;
					e.playerNoiseLevel = aiMet.playerNoiseLevel;
					e.playerMuffleMult = aiMet.playerMuffleMult;
					e.npcSneakSkill = aiMet.npcSneakSkill;
					e.playerSneakSkill = aiMet.playerSneakSkill;
					e.npcDetectionMod = aiMet.npcDetectionMod;
					e.playerInvisible = aiMet.playerInvisible;
					e.npcBlind = aiMet.npcBlind;
					e.npcDetectAlert = aiMet.npcDetectAlert;
					if (!e.aiAlerted && aiMet.npcDetectAlert) {
						e.aiAlerted = true;
					}

					RE::NiAVObject* headNode = nullptr;
					if (auto* root3D = actor->Get3D(); root3D) {
						headNode = root3D->GetObjectByName("NPC Head [Head]");
					}
					if (headNode) {
						e.eyePos[0] = headNode->world.translate.x;
						e.eyePos[1] = headNode->world.translate.y;
						e.eyePos[2] = headNode->world.translate.z + 6.0f;
					} else {
						const float sc = std::clamp(e.scale, 0.4f, 3.0f);
						e.eyePos[0] = pos.x;
						e.eyePos[1] = pos.y;
						e.eyePos[2] = pos.z + 115.0f * sc;
					}
					e.facingDir[0] = std::sinf(aiMet.gazeYawRad);
					e.facingDir[1] = std::cosf(aiMet.gazeYawRad);
					e.facingDir[2] = 0.0f;

					if (auto tgt = actor->GetActorRuntimeData().currentCombatTarget.get(); tgt) {
						e.hasTarget = true;
						const auto tp = tgt->GetPosition();
						e.targetPos[0] = tp.x;
						e.targetPos[1] = tp.y;
						e.targetPos[2] = tp.z + 90.0f;
						e.targetName = FormUtils::GetDisplayName(tgt.get());
					}

					if (a_cfg.aiShowLosRay && (a_aiDetectorEligible || a_isSelected) &&
						a_player && actor != a_player && (a_aiLosBudget > 0 || a_isSelected)) {
						const float losLimit = std::min(4096.0f, std::max(e.visionMaxRange, std::max(e.hearingRange, e.hearingBaselineRange)) + 256.0f);
						if (a_dist <= losLimit) {
							if (a_aiLosBudget > 0) --a_aiLosBudget;
							const auto los = CastNpcToPlayerLos(
								actor,
								{ e.eyePos[0], e.eyePos[1], e.eyePos[2] },
								a_player,
								a_playerEyePos);
							e.hasLosResult = los.valid;
							e.losBlocked = los.blocked;
							e.losTargetPos[0] = los.targetPos[0];
							e.losTargetPos[1] = los.targetPos[1];
							e.losTargetPos[2] = los.targetPos[2];
							e.losHitPos[0] = los.hitPos[0];
							e.losHitPos[1] = los.hitPos[1];
							e.losHitPos[2] = los.hitPos[2];
							e.losHitDist = los.hitDistance;
							e.losObstacleFormID = los.obstacleFormID;
							e.losObstacleName = los.obstacleName;
							e.losObstacleLayer = los.obstacleLayer;
						}
					}
				}
			}
		}

		// Animation
		if (modeOn(VisionMode::Animation)) {
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
			if (a_ref->GetAnimationGraphManager(mgr) && mgr && !mgr->graphs.empty()) {
				e.hasAnimation = true;
				const auto activeIdx = mgr->GetRuntimeData().activeGraph;
				const auto& g = (activeIdx < mgr->graphs.size()) ? mgr->graphs[activeIdx] : mgr->graphs[0];
				if (g) {
					if (g->projectName.c_str()) e.animProject = g->projectName.c_str();
					std::int32_t iState = 0;
					float speed = 0.0f;
					const bool hasState = a_ref->GetGraphVariableInt("iState", iState);
					const bool hasSpeed = a_ref->GetGraphVariableFloat("Speed", speed);
					e.animSummary = std::format("{}{}",
						hasState ? TrF("state {} ", iState) : "",
						hasSpeed ? TrF("speed {:.1f}", speed) : std::string(g->behaviorGraph && g->behaviorGraph->isActive ? Tr("active") : Tr("idle")));
				}
			}
			if (auto* root3D = a_ref->Get3D(); root3D) {
				for (auto* ctrl = root3D->GetControllers(); ctrl != nullptr; ctrl = ctrl->next.get()) {
					++e.animControllerCount;
				}
			}
		}

		// World & Cells
		if (modeOn(VisionMode::WorldCells)) {
			e.hasLOD = (a_ref->formFlags & RE::TESForm::RecordFlags::kVisibleWhenDistant) != 0;
			e.hasOcclusion = a_ref->extraList.HasType<RE::ExtraMultiBoundRef>() ||
			                 a_ref->extraList.HasType<RE::ExtraOcclusionPlaneRefData>();
			if (auto* cell = a_ref->GetParentCell(); cell) {
				e.cellName = FormUtils::GetDisplayName(cell);
				if (!cell->IsInteriorCell()) {
					if (const auto* ext = cell->GetCoordinates(); ext) {
						e.gridX = ext->cellX;
						e.gridY = ext->cellY;
					}
				}
			}
		}

		// Reference Links & Door Teleports
		if (modeOn(VisionMode::ReferenceLinks)) {
			if (const auto* ep = a_ref->extraList.GetByType<RE::ExtraEnableStateParent>(); ep) {
				if (auto pRef = ep->parent.get(); pRef) {
					e.hasEnableParent = true;
					const auto pp = pRef->GetPosition();
					e.enableParentPos[0] = pp.x;
					e.enableParentPos[1] = pp.y;
					e.enableParentPos[2] = pp.z;
					e.enableParentName = FormUtils::GetDisplayName(pRef.get());
				}
			}
			if (const auto* lrExtra = a_ref->extraList.GetByType<RE::ExtraLinkedRef>(); lrExtra) {
				for (const auto& item : lrExtra->linkedRefs) {
					if (!item.refr) continue;
					const auto lp = item.refr->GetPosition();
					e.linkedRefs.push_back({
						item.keyword ? FormUtils::GetDisplayName(item.keyword) : "",
						FormUtils::GetDisplayName(item.refr),
						{ lp.x, lp.y, lp.z }
					});
				}
			} else if (auto* lr = a_ref->GetLinkedRef(nullptr); lr) {
				const auto lp = lr->GetPosition();
				e.linkedRefs.push_back({ "", FormUtils::GetDisplayName(lr), { lp.x, lp.y, lp.z } });
			}
			if (a_cfg.linksShowTeleports) {
				if (const auto* tp = a_ref->extraList.GetByType<RE::ExtraTeleport>(); tp && tp->teleportData) {
					if (auto dest = tp->teleportData->linkedDoor.get(); dest) {
						e.hasTeleport = true;
						const auto dp = dest->GetPosition();
						e.teleportPos[0] = dp.x;
						e.teleportPos[1] = dp.y;
						e.teleportPos[2] = dp.z;
						if (const auto* dc = dest->GetParentCell(); dc) {
							e.teleportDestName = std::format("{} ({})", FormUtils::GetDisplayName(dc), FormUtils::GetDisplayName(dest.get()));
						} else {
							e.teleportDestName = FormUtils::GetDisplayName(dest.get());
						}
					}
				}
			}
		}

		// Lights & Radii
		if (modeOn(VisionMode::Lights)) {
			if (const auto* lb = base ? base->As<RE::TESObjectLIGH>() : nullptr; lb) {
				e.hasLight = true;
				e.isInvisibleLight = !e.is3DLoaded || FormUtils::GetModelPath(lb).empty();
				RE::NiPoint3 lPos{};
				bool         customPos = false;
				RefMetrics::ResolveLightMetrics(a_ref, lb, e.lightRadius, lPos, customPos);
				if (customPos) {
					e.hasCustomLightPos = true;
					e.lightPos[0] = lPos.x;
					e.lightPos[1] = lPos.y;
					e.lightPos[2] = lPos.z;
				}
				e.lightColor[0] = static_cast<float>(lb->data.color.red) / 255.0f;
				e.lightColor[1] = static_cast<float>(lb->data.color.green) / 255.0f;
				e.lightColor[2] = static_cast<float>(lb->data.color.blue) / 255.0f;
				e.lightFade = lb->fade;
				e.lightShadow = lb->data.flags.any(
					RE::TES_LIGHT_FLAGS::kOmniShadow, RE::TES_LIGHT_FLAGS::kHemiShadow, RE::TES_LIGHT_FLAGS::kSpotShadow);
				e.lightShadowConflict = a_shadowConflicts.contains(e.refFormID);
				if (lb->data.flags.all(RE::TES_LIGHT_FLAGS::kOmniShadow)) e.lightFlags = "OmniShadow";
				else if (lb->data.flags.all(RE::TES_LIGHT_FLAGS::kHemiShadow)) e.lightFlags = "HemiShadow";
				else if (lb->data.flags.all(RE::TES_LIGHT_FLAGS::kSpotShadow)) e.lightFlags = "SpotShadow";
				else if (lb->data.flags.all(RE::TES_LIGHT_FLAGS::kFlicker)) e.lightFlags = "Flicker";
				else if (lb->data.flags.all(RE::TES_LIGHT_FLAGS::kPulse)) e.lightFlags = "Pulse";
				else e.lightFlags = "Point";
			}
		}

		// Triggers, Markers & Active Effect Radii
		if (modeOn(VisionMode::TriggersZones)) {
			if (a_ref->extraList.HasType<RE::ExtraPrimitive>()) {
				e.isTriggerOrMarker = true;
				e.markerCategory = Tr("Trigger");
			} else if (ft == RE::FormType::IdleMarker) {
				e.isTriggerOrMarker = true;
				e.markerCategory = Tr("Idle marker");
			} else if (a_ref->extraList.HasType<RE::ExtraMapMarker>()) {
				e.isTriggerOrMarker = true;
				e.markerCategory = Tr("Map marker");
			} else if (a_ref->extraList.HasType<RE::ExtraRoomRefData>() || a_ref->extraList.HasType<RE::ExtraOcclusionPlaneRefData>()) {
				e.isTriggerOrMarker = true;
				e.markerCategory = Tr("Room or occlusion plane");
			}
		}

		if (modeOn(VisionMode::Lights) || modeOn(VisionMode::TriggersZones) || modeOn(VisionMode::AIPerception)) {
			if (ft == RE::FormType::PlacedHazard) {
				float hRad = 0.0f;
				if (const auto* haz = a_ref->As<RE::Hazard>(); haz) {
					hRad = haz->GetHazardRuntimeData().radius;
				}
				if (hRad <= 1.0f && base) {
					if (const auto* bgh = base->As<RE::BGSHazard>(); bgh) hRad = bgh->data.radius;
				}
				if (hRad > 1.0f) {
					e.hasEffectRadius = true;
					e.effectRadius = hRad;
					e.effectLabel = Tr("Hazard");
				}
			} else if (ft == RE::FormType::Explosion) {
				float xRad = 0.0f;
				if (const auto* expl = a_ref->As<RE::Explosion>(); expl) {
					xRad = expl->GetExplosionRuntimeData().radius;
				}
				if (xRad <= 1.0f && base) {
					if (const auto* bge = base->As<RE::BGSExplosion>(); bge) xRad = bge->data.radius;
				}
				if (xRad > 1.0f) {
					e.hasEffectRadius = true;
					e.effectRadius = xRad;
					e.effectLabel = Tr("Explosion");
				}
			} else if (const auto* bgh = base ? base->As<RE::BGSHazard>() : nullptr; bgh && bgh->data.radius > 1.0f) {
				e.hasEffectRadius = true;
				e.effectRadius = bgh->data.radius;
				e.effectLabel = Tr("Hazard");
			} else if (auto* actor = a_ref->As<RE::Actor>(); actor) {
				if (auto* mt = actor->AsMagicTarget(); mt) {
					if (auto* list = mt->GetActiveEffectList(); list) {
						float       maxEffR = 0.0f;
						std::string maxEffName;
						for (const auto* ae : *list) {
							if (!ae || ae->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled)) {
								continue;
							}
							float effR = 0.0f;
							if (ae->effect && ae->effect->effectItem.area > 0) {
								effR = static_cast<float>(ae->effect->effectItem.area) * 21.333f;
							}
							const auto* baseEff = ae->GetBaseObject();
							if (effR <= 1.0f && baseEff &&
								baseEff->GetArchetype() == RE::EffectArchetypes::ArchetypeID::kCloak &&
								ae->magnitude > 1.0f) {
								effR = ae->magnitude * 21.333f;
							}
							if (effR > maxEffR) {
								maxEffR = effR;
								maxEffName = baseEff ? FormUtils::GetDisplayName(baseEff) : Tr("Effect");
							}
						}
						if (maxEffR > 1.0f) {
							e.hasEffectRadius = true;
							e.effectRadius = maxEffR;
							e.effectLabel = std::move(maxEffName);
						}
					}
				}
			}
		}

		// Scripts, Locks, Aliases & Overrides
		if (modeOn(VisionMode::ScriptsOverrides)) {
			a_scriptCache.Query(a_ref, e.scriptCount, e.firstScriptName);
			if (base) {
				a_scriptCache.Query(base, e.scriptCount, e.firstScriptName);
			}
			if (const auto* aliasArr = a_ref->extraList.GetByType<RE::ExtraAliasInstanceArray>(); aliasArr) {
				e.aliasCount = aliasArr->aliases.size();
			}
			if (const auto* lk = a_ref->GetLock(); lk && lk->IsLocked()) {
				e.lockSummary = RefMetrics::FormatLockLevel(lk->GetLockLevel(a_ref));
			}
		}

		// BOS Swaps
		if (modeOn(VisionMode::BosSwaps) && a_bosObs && a_bosObs->hasSwap) {
			e.hasBosSwap = true;
			e.bosBaseSwapped = a_bosObs->baseSwapped;
			e.bosTransformChanged = a_bosObs->transformChanged;
			if (a_isSelected) {  // reads the rules, too slow for every object
				if (const auto rep = BOS::BOSRuleResolver::GetSingleton()->Resolve(a_ref); rep.appliedRule) {
					e.bosIniName = rep.appliedRule->sourceIni;
				}
			}
		}

		// Card lines are made here, once per scan, so drawing them costs no formatting.
		auto pushCardLine = [&](const std::string& a_line) { e.cardLines.push_back(FormUtils::TruncateUtf8(a_line, 60)); };
		auto ensureTitle = [&]() {
			if (e.cardLines.empty()) {
				pushCardLine(e.overrideCount > 1 ? TrF("{} [{} plugins]", e.displayName, e.overrideCount) : e.displayName);
			}
		};
		const auto card = [&](VisionMode m) { return modeOn(m) && modeLabelsOn(m); };

		if (card(VisionMode::ObjectInfo)) {
			ensureTitle();
			const std::string hexID = FormUtils::FormatHexFormID(e.refFormID);
			const bool        ownName = !e.editorID.empty() && !FormUtils::IEquals(e.editorID, e.displayName);
			pushCardLine(std::format("{} | {} | {} | {:.0f}", e.formTypeName, ownName ? e.editorID : e.pluginName, hexID, e.distance));
			if (a_cfg.density >= 2) {
				pushCardLine(TrF("Plugin: {} | Base: {}", e.pluginName, FormUtils::FormatHexFormID(e.baseFormID)));
			}
		}

		if (card(VisionMode::Physics) && e.hasPhysics) {
			ensureTitle();
			pushCardLine(TrF("Physics: {}, {:.1f} kg, speed {:.0f}, layer {}", MotionName(e.physicsMotionType), e.physicsMass, e.physicsSpeed, e.physicsLayer));
		}

		if (card(VisionMode::Material) && e.hasMaterial) {
			ensureTitle();
			pushCardLine(TrF("Shader: {} ({}), {} part(s), {} triangles", e.shaderType, e.shaderFeature, e.subMeshCount, e.triangleCount));
			if (a_cfg.density >= 1 && !e.diffuseTex.empty()) {
				pushCardLine(TrF("Texture: {}", e.diffuseTex));
			}
			if (a_cfg.density >= 2 && !e.normalTex.empty()) {
				pushCardLine(TrF("Normal map: {}", e.normalTex));
			}
		}

		if (card(VisionMode::AIPerception) && e.hasAI && (a_aiDetectorEligible || a_isSelected)) {
			ensureTitle();
			pushCardLine(TrF("{}, detection {:+}: {}",
				e.isInCombat ? Tr("in combat") : (e.aiAlerted ? Tr("alerted") : Tr("calm")), e.detectionLevel,
				e.detectionLevel > 0 ? Tr("sees you") : Tr("does not see you")));
			if (e.playerInvisible || e.npcBlind) {
				pushCardLine(TrF("Sight: up to {:.0f}, but {}", e.visionMaxRange, e.playerInvisible ? Tr("you are invisible") : Tr("the NPC is blind")));
			} else {
				pushCardLine(TrF("Sight: {:.0f} of {:.0f}, {:.0f} degrees, your light {:.0f}",
					e.detectionRadius, e.visionMaxRange, e.visionConeDeg, e.playerLightLevel));
			}
			pushCardLine(e.playerMuffleMult <= 0.01f ?
							 TrF("Hearing: muffled (usually {:.0f}), your noise {:.1f}", e.hearingBaselineRange, e.playerNoiseLevel) :
							 TrF("Hearing: {:.0f} (usually {:.0f}), your noise {:.1f}", e.hearingRange, e.hearingBaselineRange, e.playerNoiseLevel));
			if (a_cfg.density >= 1) {
				pushCardLine(TrF("Sneak: NPC {:.0f}, you {:.0f}", e.npcSneakSkill, e.playerSneakSkill));
				if (!e.aiPackage.empty()) {
					pushCardLine(TrF("Package: {}", e.aiPackage));
				}
			}
			if (a_cfg.aiShowLosRay && e.hasLosResult) {
				pushCardLine(e.losBlocked ?
								 TrF("Line of sight: blocked at {:.0f} by {}", e.losHitDist, e.losObstacleName.empty() ? e.losObstacleLayer : e.losObstacleName) :
								 std::string(Tr("Line of sight: clear")));
			}
		}

		if (card(VisionMode::Animation) && e.hasAnimation) {
			ensureTitle();
			pushCardLine(TrF("Animation: {} ({})", e.animProject.empty() ? std::string(Tr("graph")) : e.animProject, e.animSummary));
			if (e.animControllerCount > 0) {
				pushCardLine(TrF("{} model controller(s)", e.animControllerCount));
			}
		}

		if (card(VisionMode::WorldCells)) {
			ensureTitle();
			std::string flags = e.is3DLoaded ? Tr("loaded") : Tr("no model");
			if (e.hasLOD) {
				flags += std::string(", ") + Tr("visible when distant");
			}
			if (e.hasOcclusion) {
				flags += std::string(", ") + Tr("in a room or occlusion plane");
			}
			pushCardLine(std::format("{} ({}, {}): {}", e.cellName, e.gridX, e.gridY, flags));
		}

		if (card(VisionMode::ReferenceLinks) && (e.hasEnableParent || !e.linkedRefs.empty() || e.hasTeleport)) {
			ensureTitle();
			if (e.hasEnableParent) {
				pushCardLine(TrF("Enable parent: {}", e.enableParentName));
			}
			if (!e.linkedRefs.empty()) {
				const auto& first = e.linkedRefs.front();
				pushCardLine(TrF("Linked ({}): {}", e.linkedRefs.size(), first.keyword.empty() ? first.targetName : first.keyword + " -> " + first.targetName));
			}
			if (e.hasTeleport) {
				pushCardLine(TrF("Leads to: {}", e.teleportDestName));
			}
		}

		if (card(VisionMode::Lights) && e.hasLight) {
			ensureTitle();
			pushCardLine(TrF("Light: radius {:.0f}, fade {:.2f}, {}", e.lightRadius, e.lightFade, LightKindName(e.lightFlags)));
			if (e.lightShadowConflict) {
				pushCardLine(Tr("More than 4 shadow lights overlap here: shadows may flicker"));
			}
		}

		if (e.hasEffectRadius && (card(VisionMode::Lights) || card(VisionMode::TriggersZones) || card(VisionMode::AIPerception))) {
			ensureTitle();
			pushCardLine(TrF("Area effect: {}, radius {:.0f}", e.effectLabel, e.effectRadius));
		}

		if (card(VisionMode::TriggersZones) && e.isTriggerOrMarker) {
			ensureTitle();
			pushCardLine(e.markerCategory);
		}

		if (card(VisionMode::ScriptsOverrides) && (e.scriptCount > 0 || e.aliasCount > 0 || e.overrideCount > 1 || !e.lockSummary.empty())) {
			ensureTitle();
			if (e.scriptCount > 0) {
				pushCardLine(TrF("Scripts: {} ({})", e.scriptCount, e.firstScriptName));
			}
			if (e.aliasCount > 0) {
				pushCardLine(TrF("Quest aliases: {}", e.aliasCount));
			}
			if (!e.lockSummary.empty()) {
				pushCardLine(TrF("Lock: {}", e.lockSummary));
			}
		}

		if (card(VisionMode::BosSwaps) && e.hasBosSwap) {
			ensureTitle();
			std::string line = e.bosBaseSwapped ? (e.bosTransformChanged ? Tr("BOS: object swapped and moved") : Tr("BOS: object swapped")) : Tr("BOS: moved");
			if (!e.bosIniName.empty()) {
				line += std::format(" ({})", e.bosIniName);
			}
			pushCardLine(line);
		}

		return e;
	}
}
