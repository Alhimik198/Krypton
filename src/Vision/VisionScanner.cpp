#include "Vision/VisionScanner.h"
#include "Core/MainTask.h"
#include "BOS/BOSRuntimeTracker.h"
#include "Preview/PreviewSession.h"
#include "Vision/VisionConfig.h"
#include "Vision/RefMetrics.h"
#include "Utils/FormUtils.h"
#include "Vision/AiLosRaycaster.h"
#include "Vision/NavMeshCollector.h"
#include "Vision/VisionEntryBuilder.h"

#include <RE/E/ExtraEnableStateParent.h>
#include <RE/E/ExtraLinkedRef.h>
#include <RE/E/ExtraMapMarker.h>
#include <RE/E/ExtraMultiBoundRef.h>
#include <RE/E/ExtraOcclusionPlaneRefData.h>
#include <RE/E/ExtraPrimitive.h>
#include <RE/E/ExtraRoomRefData.h>
#include <RE/E/ExtraSound.h>
#include <RE/E/ExtraTeleport.h>
#include <RE/G/GridCellArray.h>
#include <RE/P/ProcessLists.h>
#include <RE/S/Sky.h>
#include <RE/T/TESObjectLIGH.h>
#include <RE/V/VirtualMachine.h>

// Collects what the active view modes show: runs on the main thread a few times a second, within the
// modes' distance, and publishes a snapshot for the overlay. Ported from X-Ray.

namespace Krypton::Vision
{
	namespace
	{
		// Modes gathered here per reference. The others have their own readers.
		constexpr bool IsEntryMode(VisionMode a_mode)
		{
			return a_mode != VisionMode::NavMesh && a_mode != VisionMode::PluginColors && a_mode != VisionMode::Audio;
		}

		struct ShadowLight
		{
			RE::FormID   id;
			RE::NiPoint3 pos;
			float        radius;
		};

		// Skyrim draws at most 4 shadow lights on one object; lights that overlap with 4 or more others flicker.
		std::unordered_set<RE::FormID> FindShadowConflicts(const std::vector<ShadowLight>& a_lights)
		{
			std::unordered_set<RE::FormID> out;
			for (const auto& a : a_lights) {
				const auto n = std::ranges::count_if(a_lights, [&](const ShadowLight& b) {
					return a.id != b.id && a.pos.GetDistance(b.pos) < (a.radius + b.radius) * 0.92f;
				});
				if (n >= 4) {
					out.insert(a.id);
				}
			}
			return out;
		}
	}

	VisionScanner* VisionScanner::GetSingleton()
	{
		static VisionScanner instance;
		return &instance;
	}

	void VisionScanner::RequestScanIfDue(bool a_panelOpen)
	{
		const auto* cfgMgr = VisionConfig::GetSingleton();
		if (!cfgMgr->NeedsScan() || (!a_panelOpen && !cfgMgr->IsHudOverlayActive())) {
			return;
		}

		RE::NiPoint3 curPos{};
		float        curYaw = 0.0f;
		bool         moved = true;
		if (const auto* player = RE::PlayerCharacter::GetSingleton(); player) {
			curPos = player->GetPosition();
			curYaw = player->GetAngleZ();
			moved = (curPos.GetDistance(lastScanPos_) > 20.0f) || (std::abs(curYaw - lastScanYaw_) > 0.05f);
		}

		const auto now = std::chrono::steady_clock::now();
		const bool fastAiLos = !a_panelOpen && cfgMgr->IsAiLosRayActive();
		const int  baseInterval = a_panelOpen ? 500 : (fastAiLos ? (moved ? 220 : 450) : (moved ? 400 : 850));
		const auto lastUs = lastScanDurationUs_.load(std::memory_order_relaxed);
		const int  intervalMs = std::clamp(static_cast<int>(lastUs / 40), baseInterval, 2500);
		if (now - lastScanTime_ < std::chrono::milliseconds(intervalMs)) {
			return;
		}
		if (scanPending_.exchange(true, std::memory_order_acq_rel)) {
			return;
		}
		lastScanTime_ = now;
		lastScanPos_ = curPos;
		lastScanYaw_ = curYaw;
		Core::QueueMainTask([this]() {
			ScanNow();
			scanPending_.store(false, std::memory_order_release);
		});
	}

	void VisionScanner::ForceScan()
	{
		forceGeoRebuild_ = true;
		if (scanPending_.exchange(true, std::memory_order_acq_rel)) {
			return;
		}
		Core::QueueMainTask([this]() {
			ScanNow();
			scanPending_.store(false, std::memory_order_release);
		});
	}

	void VisionScanner::Clear()
	{
		lastScanCellID_ = 0;
		{
			std::scoped_lock lk(mutex_);
			fixedHavokCache_.clear();
			frameData_ = std::make_shared<const VisionFrameData>();
		}
	}

	std::shared_ptr<const VisionFrameData> VisionScanner::GetSnapshot() const
	{
		std::scoped_lock lk(mutex_);
		return frameData_;
	}

	void VisionScanner::ScanNow()
	{
		const auto t0 = std::chrono::steady_clock::now();
		const auto cfg = VisionConfig::GetSingleton()->GetVision();
		if (!VisionConfig::GetSingleton()->NeedsScan()) {
			Clear();
			return;
		}

		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* tes = RE::TES::GetSingleton();
		if (!player || !tes) {
			return;
		}

		const auto       session = Preview::PreviewSession::GetSingleton()->GetSnapshot();
		const RE::FormID selectedID = session.active ? session.report.refFormID : 0;

		const auto playerPos = player->GetPosition();
		auto* cam = RE::Main::WorldRootCamera();

		struct Candidate
		{
			RE::TESObjectREFR* ref;
			float              dist;
			bool               selected;
			bool               priorityLayer;
			bool               isActor;
			std::uint32_t      matchedModeMask;
		};
		std::vector<Candidate>                candidates;
		std::vector<Candidate>                bosFallbackRefs;
		std::vector<RadarPoi>                 radarPois;
		std::vector<ShadowLight>              shadowLights;
		std::unordered_set<RE::FormID>        seenIDs;

		const bool  showBosLayer = cfg.masterEnabled && cfg.modes[std::to_underlying(VisionMode::BosSwaps)];
		const bool  showAudioLayer = cfg.masterEnabled && cfg.modes[std::to_underlying(VisionMode::Audio)];
		const bool  showAiLayer = cfg.masterEnabled && cfg.modes[std::to_underlying(VisionMode::AIPerception)];
		const bool  showLightsLayer = cfg.masterEnabled && cfg.modes[std::to_underlying(VisionMode::Lights)];
		const bool  showTriggersLayer = cfg.masterEnabled && cfg.modes[std::to_underlying(VisionMode::TriggersZones)];
		const bool  showLinksLayer = cfg.masterEnabled && cfg.modes[std::to_underlying(VisionMode::ReferenceLinks)];
		const bool  showOccLayer = cfg.masterEnabled && cfg.modes[std::to_underlying(VisionMode::OcclusionRooms)];
		const bool  needLightCheck = showLightsLayer || cfg.showRadar;
		const auto* bosTracker = showBosLayer ? BOS::BOSRuntimeTracker::GetSingleton() : nullptr;

		std::array<float, static_cast<std::size_t>(VisionMode::Count)> layerDistSq{};
		float maxActiveLayerDist = 0.0f;
		if (cfg.masterEnabled) {
			for (std::size_t m = 0; m < layerDistSq.size(); ++m) {
				if (!cfg.modes[m]) continue;
				const float d = std::clamp(cfg.EffectiveLayerDistance(static_cast<VisionMode>(m)), 100.0f, 15000.0f);
				layerDistSq[m] = d * d;
				if (IsEntryMode(static_cast<VisionMode>(m))) {
					maxActiveLayerDist = std::max(maxActiveLayerDist, d);
				}
			}
		}
		float scanRange = maxActiveLayerDist;
		if (cfg.showRadar) {
			scanRange = std::max(scanRange, 2600.0f);
		}
		scanRange = std::clamp(scanRange, 300.0f, 15000.0f);
		const float maxVisDistSq = maxActiveLayerDist * maxActiveLayerDist;

		constexpr std::uint32_t kPriorityLayerMask =
			(1u << std::to_underlying(VisionMode::AIPerception)) |
			(1u << std::to_underlying(VisionMode::Lights));
		constexpr std::uint32_t kBosBit = 1u << std::to_underlying(VisionMode::BosSwaps);

		AiDetectionContext aiCtx{};
		if (showAiLayer) {
			aiCtx = RefMetrics::CaptureAiDetectionContext();
		}

		// Only the navmesh or the sounds are on: nothing to look for among the references.
		const bool wantRefs = maxActiveLayerDist > 0.0f || cfg.showRadar;
		if (wantRefs) tes->ForEachReferenceInRange(player, scanRange, [&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (!a_ref || a_ref->IsPlayerRef() || a_ref->IsDeleted()) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			const RE::FormID   fid = a_ref->GetFormID();
			const bool         isSel = (fid == selectedID);
			const auto         p = a_ref->GetPosition();
			const float        dx = p.x - playerPos.x;
			const float        dy = p.y - playerPos.y;
			const float        dz = p.z - playerPos.z;
			const float        distSq = dx * dx + dy * dy + dz * dz;

			// Early distance exit before any string allocations or FormType lookups
			if (!cfg.showRadar && cfg.masterEnabled && !isSel && distSq > maxVisDistSq) {
				return RE::BSContainer::ForEachResult::kContinue;
			}

			const auto* base = a_ref->GetBaseObject();
			const auto  ft = base ? base->GetFormType() : a_ref->GetFormType();
			const bool  isActorRef = (ft == RE::FormType::ActorCharacter || ft == RE::FormType::NPC ||
			                          a_ref->GetFormType() == RE::FormType::ActorCharacter);
			const bool isLightRef = needLightCheck && ((ft == RE::FormType::Light) || (base && base->As<RE::TESObjectLIGH>() != nullptr));
			bool       isTriggerOrMarkerRef = false;
			if (showTriggersLayer) {
				isTriggerOrMarkerRef =
					(ft == RE::FormType::IdleMarker || ft == RE::FormType::PlacedHazard ||
					 ft == RE::FormType::Explosion || ft == RE::FormType::Hazard) ||
					a_ref->extraList.HasType<RE::ExtraPrimitive>() ||
					a_ref->extraList.HasType<RE::ExtraMapMarker>() ||
					a_ref->extraList.HasType<RE::ExtraRoomRefData>() ||
					a_ref->extraList.HasType<RE::ExtraOcclusionPlaneRefData>();
			}
			bool hasLinkRef = false;
			if (showLinksLayer) {
				hasLinkRef =
					a_ref->extraList.HasType<RE::ExtraEnableStateParent>() ||
					a_ref->extraList.HasType<RE::ExtraLinkedRef>() ||
					a_ref->extraList.HasType<RE::ExtraTeleport>();
			}
			bool isOccRef = false;
			if (showOccLayer) {
				isOccRef =
					a_ref->extraList.HasType<RE::ExtraRoomRefData>() ||
					a_ref->extraList.HasType<RE::ExtraOcclusionPlaneRefData>() ||
					a_ref->extraList.HasType<RE::ExtraMultiBoundRef>();
			}

			const std::uint8_t objTypeBit = ClassifyFormTypeBit(ft);
			std::uint32_t      matchedModeMask = 0;
			if (cfg.masterEnabled) {
				for (std::size_t m = 0; m < static_cast<std::size_t>(VisionMode::Count); ++m) {
					if (!cfg.modes[m]) continue;
					const auto mode = static_cast<VisionMode>(m);
					if (!IsEntryMode(mode)) continue;
					if (distSq > layerDistSq[m]) continue;

					if ((cfg.layers[m].typeMask & objTypeBit) == 0) continue;
					if (mode == VisionMode::Lights && !isLightRef) continue;
					if (mode == VisionMode::AIPerception && !isActorRef) continue;
					if (mode == VisionMode::TriggersZones && !isTriggerOrMarkerRef && !isActorRef) continue;
					if (mode == VisionMode::ReferenceLinks && !hasLinkRef) continue;
					if (mode == VisionMode::OcclusionRooms && !isOccRef) continue;

					matchedModeMask |= (1u << m);
				}
			}

			if (isLightRef && !a_ref->IsDisabled() && shadowLights.size() < 256) {
				const auto* lb = base ? base->As<RE::TESObjectLIGH>() : nullptr;
				if (lb && lb->data.flags.any(RE::TES_LIGHT_FLAGS::kOmniShadow, RE::TES_LIGHT_FLAGS::kHemiShadow, RE::TES_LIGHT_FLAGS::kSpotShadow)) {
					float        radius = 0.0f;
					RE::NiPoint3 at = p;
					bool         custom = false;
					RefMetrics::ResolveLightMetrics(a_ref, lb, radius, at, custom);
					shadowLights.push_back({ fid, custom ? at : p, radius });
				}
			}

			const bool isPriorityLayer = (matchedModeMask & kPriorityLayerMask) != 0;

			if (cfg.showRadar && !a_ref->IsDisabled() && radarPois.size() < 240) {
				auto*       actor = isActorRef ? a_ref->As<RE::Actor>() : nullptr;
				const auto* lb = (isLightRef && base) ? base->As<RE::TESObjectLIGH>() : nullptr;
				const bool  isDoor = (ft == RE::FormType::Door);
				const bool  isCont = (ft == RE::FormType::Container);
				const bool  isSound = !isActorRef && World::SoundDescriptorOf(base) != nullptr;
				if (actor || lb || isDoor || isCont || isSel ||
					ft == RE::FormType::Sound || a_ref->extraList.HasType<RE::ExtraMapMarker>()) {
					RadarPoi poi;
					poi.refFormID = fid;
					poi.displayName = FormUtils::GetDisplayName(a_ref);
					if (cfg.density >= 2) {
						poi.editorID = base ? FormUtils::GetEditorID(base) : FormUtils::GetEditorID(a_ref);
					}
					poi.formTypeName = FormUtils::GetFormTypeName(ft);
					poi.formType = ft;
					poi.pluginName = FormUtils::GetPluginName(a_ref);
					poi.worldPos[0] = p.x; poi.worldPos[1] = p.y; poi.worldPos[2] = p.z;
					poi.facingYaw = a_ref->GetAngleZ();
					poi.distance = std::sqrt(distSq);
					poi.isSelected = isSel;
					if (cfg.density >= 2) {
						poi.overrideCount = std::max(
							FormUtils::GetFormOverrideCount(a_ref),
							base ? FormUtils::GetFormOverrideCount(base) : std::size_t{ 1 });
					}
					if (actor) {
						poi.isActor = true;
						poi.isInCombat = actor->IsInCombat();
						if (!poi.isInCombat && distSq < 1800.0f * 1800.0f) {
							poi.isHostile = actor->IsHostileToActor(player);
						}
					}
					if (lb) {
						poi.isLight = true;
						RE::NiPoint3 lPos{};
						bool         customPos = false;
						RefMetrics::ResolveLightMetrics(a_ref, lb, poi.lightRadius, lPos, customPos);
						poi.lightShadow = lb->data.flags.any(
							RE::TES_LIGHT_FLAGS::kOmniShadow, RE::TES_LIGHT_FLAGS::kHemiShadow, RE::TES_LIGHT_FLAGS::kSpotShadow);
					}
					poi.isSound = isSound;
					poi.isDoor = isDoor;
					poi.isContainer = isCont;
					radarPois.push_back(std::move(poi));
				}
			}

			bool bosDeferred = false;
			if (cfg.masterEnabled) {
				if (!isSel) {
					if (a_ref->IsDisabled() || matchedModeMask == 0) {
						return RE::BSContainer::ForEachResult::kContinue;
					}
					if (matchedModeMask == kBosBit) {
						bosDeferred = true;
					}
					if (cfg.fovOnly && !isPriorityLayer && cam) {
						float sx = 0.0f, sy = 0.0f, sz = 0.0f;
						if (!RE::NiCamera::WorldPtToScreenPt3(cam->GetRuntimeData().worldToCam, cam->GetRuntimeData2().port,
								p, sx, sy, sz, 1e-5f) ||
							sz <= 0.0f || sx < -0.15f || sx > 1.15f || sy < -0.15f || sy > 1.15f) {
							return RE::BSContainer::ForEachResult::kContinue;
						}
					}
				}
			} else {
				return RE::BSContainer::ForEachResult::kContinue;
			}

			if (bosDeferred) {
				if (bosFallbackRefs.size() < 512) {
					bosFallbackRefs.push_back({ a_ref, std::sqrt(distSq), isSel, isPriorityLayer, isActorRef, matchedModeMask });
				}
				return RE::BSContainer::ForEachResult::kContinue;
			}

			if (!isPriorityLayer && !isSel && candidates.size() >= 550) {
				return RE::BSContainer::ForEachResult::kContinue;
			}

			if (seenIDs.insert(fid).second) {
				candidates.push_back({ a_ref, std::sqrt(distSq), isSel, isPriorityLayer, isActorRef, matchedModeMask });
			}
			const std::size_t hardStop = cfg.showRadar ? 1600u : 1200u;
			return candidates.size() >= hardStop ? RE::BSContainer::ForEachResult::kStop : RE::BSContainer::ForEachResult::kContinue;
		});

		const auto shadowConflicts = FindShadowConflicts(shadowLights);
		for (auto& poi : radarPois) {
			poi.lightConflict = shadowConflicts.contains(poi.refFormID);
		}

		std::size_t            cap = 0;
		std::vector<BosLiteInfo> topBos;
		if (cfg.masterEnabled && maxActiveLayerDist > 0.0f) {
			auto* playerCell = player->GetParentCell();
			auto addPriorityRef = [&](RE::FormID a_id) {
				if (a_id == 0 || seenIDs.contains(a_id)) return;
				if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id); ref && !ref->IsDeleted()) {
					const float dist = playerPos.GetDistance(ref->GetPosition());
					const bool sameCellOrNear = (ref->GetParentCell() == playerCell) || ref->Is3DLoaded() || (dist <= 12000.0f);
					if (!sameCellOrNear) {
						return;
					}
					seenIDs.insert(a_id);
					const auto* rBase = ref->GetBaseObject();
					const auto  rFt = rBase ? rBase->GetFormType() : ref->GetFormType();
					const bool  rActor = (rFt == RE::FormType::ActorCharacter || rFt == RE::FormType::NPC || ref->As<RE::Actor>() != nullptr);
					candidates.push_back({ ref, dist, true, true, rActor, 0xFFFFFFFFu });
				}
			};
			addPriorityRef(selectedID);

			auto computeCapAndSort = [&]() {
				std::ranges::sort(candidates, [](const Candidate& a, const Candidate& b) {
					if (a.selected != b.selected) return a.selected > b.selected;
					if (a.priorityLayer != b.priorityLayer) return a.priorityLayer > b.priorityLayer;
					return a.dist < b.dist;
				});
				cap = static_cast<std::size_t>(std::max(4, cfg.maxObjects));
			};

			if (bosTracker) {
				// Single shared_lock across all BOS checks for the scan batch (zero engine calls under lock)
				bosTracker->WithObservations([&](const auto& obsMap) {
					for (const auto& fb : bosFallbackRefs) {
						const RE::FormID fbID = fb.ref->GetFormID();
						if (obsMap.contains(fbID) && seenIDs.insert(fbID).second) {
							candidates.push_back(fb);
						}
					}
					computeCapAndSort();
					const std::size_t n = std::min(cap, candidates.size());
					topBos.resize(n);
					for (std::size_t i = 0; i < n; ++i) {
						if (const auto it = obsMap.find(candidates[i].ref->GetFormID()); it != obsMap.end()) {
							topBos[i] = { true, it->second.baseSwapped, it->second.transformChanged };
						}
					}
				});
			} else {
				computeCapAndSort();
			}
		}

		VisionFrameData out;
		out.playerPos[0] = playerPos.x;
		out.playerPos[1] = playerPos.y;
		out.playerPos[2] = playerPos.z;
		out.playerYaw = player->GetAngleZ();
		if (const auto* pc = player->GetParentCell(); pc) {
			out.cellName = FormUtils::GetDisplayName(pc);
		}
		out.radarPois = std::move(radarPois);
		out.totalCandidates = candidates.size();
		if (cfg.masterEnabled) {
			out.entries.reserve(std::min(cap, candidates.size()));
		}

		std::size_t        havokTriBudget = 450;
		int                aiDetBudget = 12;
		int                aiLosBudget = 16;
		const RE::NiPoint3 playerEyePos = (showAiLayer && cfg.aiShowLosRay) ? ComputePlayerLosTargetPos(player) : RE::NiPoint3{};

		const RE::FormID curCellID = player->GetParentCell() ? player->GetParentCell()->GetFormID() : 0;
		if (curCellID != lastScanCellID_) {
			fixedHavokCache_.clear();
			lastScanCellID_ = curCellID;
		}

		// Script info is only collected when the ScriptsOverrides layer is active
		const bool wantScripts = cfg.masterEnabled && cfg.modes[std::to_underlying(VisionMode::ScriptsOverrides)];
		int        nearbyAiCount = 0;
		auto       nextAiEligible = [&](const Candidate& c) -> bool {
			if (!showAiLayer || !c.isActor) {
				return false;
			}
			if (c.selected) {
				return true;
			}
			if (!cfg.aiOnlySelectedNpc && c.dist <= cfg.aiProximityDistance && nearbyAiCount < cfg.aiMaxNearbyNpcs) {
				++nearbyAiCount;
				return true;
			}
			return false;
		};

		BatchScriptCache scriptCache{};
		if (wantScripts) {
			if (auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton(); vm) {
				if (const auto* policy = vm->GetObjectHandlePolicy1(); policy) {
					scriptCache = { vm, policy, true };  // Query() locks per object
				}
			}
		}
		if (cfg.masterEnabled) {
			for (std::size_t i = 0; i < candidates.size() && i < cap; ++i) {
				const BosLiteInfo* bosPtr = (i < topBos.size()) ? &topBos[i] : nullptr;
				const bool         aiElig = nextAiEligible(candidates[i]);
				out.entries.push_back(BuildVisionEntry(
					candidates[i].ref, candidates[i].dist, candidates[i].selected, candidates[i].matchedModeMask, aiElig, bosPtr, aiCtx, cfg,
					scriptCache, shadowConflicts, fixedHavokCache_, havokTriBudget, aiDetBudget,
					player, playerEyePos, aiLosBudget));
			}
		}
		if (showAudioLayer) {
			World::SoundFiles::Prepare();
			out.sounds = World::CollectSounds(playerPos, std::sqrt(layerDistSq[std::to_underlying(VisionMode::Audio)]));
			std::erase_if(out.sounds, [&](const World::SoundSource& a_s) { return !cfg.LayerAcceptsType(VisionMode::Audio, a_s.baseType); });
		}

		// Multi-cell grid sectors (current cell + 8 surrounding exterior cells)
		if ((cfg.masterEnabled && cfg.modes[std::to_underlying(VisionMode::WorldCells)] && cfg.worldShowCellGrid) ||
			cfg.showRadar) {
			if (auto* cell = player->GetParentCell(); cell) {
				if (cell->IsInteriorCell()) {
					VisionCellSector sec;
					sec.valid = true;
					sec.isInterior = true;
					sec.isCurrent = true;
					sec.cellName = FormUtils::GetDisplayName(cell);
					sec.groundZ = playerPos.z - 20.0f;
					out.cellSectors.push_back(std::move(sec));
				} else if (const auto* ext = cell->GetCoordinates(); ext) {
					const float gz = playerPos.z - 16.0f;
					std::map<std::pair<int, int>, std::string> loadedNames;
					if (tes->gridCells && tes->gridCells->cells && tes->gridCells->length <= 25) {
						for (std::uint32_t gx = 0; gx < tes->gridCells->length; ++gx) {
							for (std::uint32_t gy = 0; gy < tes->gridCells->length; ++gy) {
								if (auto* gc = tes->gridCells->GetCell(gx, gy); gc && !gc->IsInteriorCell()) {
									if (const auto* gext = gc->GetCoordinates(); gext) {
										loadedNames[{ gext->cellX, gext->cellY }] = FormUtils::GetDisplayName(gc);
									}
								}
							}
						}
					}
					for (int dx = -1; dx <= 1; ++dx) {
						for (int dy = -1; dy <= 1; ++dy) {
							VisionCellSector sec;
							sec.valid = true;
							sec.isInterior = false;
							sec.isCurrent = (dx == 0 && dy == 0);
							sec.gridX = ext->cellX + dx;
							sec.gridY = ext->cellY + dy;
							if (const auto it = loadedNames.find({ sec.gridX, sec.gridY }); it != loadedNames.end()) {
								sec.cellName = it->second;
							}
							sec.minX = static_cast<float>(sec.gridX) * 4096.0f;
							sec.minY = static_cast<float>(sec.gridY) * 4096.0f;
							sec.maxX = sec.minX + 4096.0f;
							sec.maxY = sec.minY + 4096.0f;
							sec.groundZ = gz;
							out.cellSectors.push_back(std::move(sec));
						}
					}
				}
			}
		}

		// Throttled NavMesh & Spatial Volumes geometry cache (shared_ptr zero-copy per frame)
		const bool    navLayerOn = cfg.masterEnabled && cfg.modes[std::to_underlying(VisionMode::NavMesh)];
		const bool    wantNavMesh = navLayerOn || cfg.showRadar;
		const bool    wantVolumes = (cfg.masterEnabled && (cfg.modes[std::to_underlying(VisionMode::OcclusionRooms)] ||
		                                                   cfg.modes[std::to_underlying(VisionMode::TriggersZones)])) ||
		                            cfg.showRadar;
		if (wantNavMesh || wantVolumes) {
			auto*            pCell = player->GetParentCell();
			const RE::FormID cellID = pCell ? pCell->GetFormID() : 0;
			const float      movedDist = playerPos.GetDistance(cachedNavOrigin_);
			const int        kinds = (wantNavMesh ? 1 : 0) | (wantVolumes ? 2 : 0) | (navLayerOn ? 4 : 0);
			const bool       due = forceGeoRebuild_ || kinds != cachedKinds_ || (cellID != cachedCellID_) || (movedDist > 256.0f);
			if (due) {
				if (wantNavMesh) {
					auto nextNm = std::make_shared<VisionNavMeshData>();
					const int maxTris = navLayerOn ? cfg.navMeshMaxTriangles : std::min(cfg.navMeshMaxTriangles, 1200);
					const bool wantCover = navLayerOn && cfg.navMeshShowCover;
					const bool wantPortals = navLayerOn && cfg.navMeshShowPortals;
					NavMeshCollector::CollectNavMesh(
						playerPos, cfg.EffectiveLayerDistance(VisionMode::NavMesh), maxTris,
						wantCover, wantPortals, *nextNm);
					cachedNavMesh_ = std::move(nextNm);
				}
				if (wantVolumes) {
					auto nextVols = std::make_shared<std::vector<VisionVolumeBox>>();
					const float volDist = std::max(
						cfg.EffectiveLayerDistance(VisionMode::OcclusionRooms),
						cfg.EffectiveLayerDistance(VisionMode::TriggersZones));
					NavMeshCollector::CollectSpatialVolumes(pCell, playerPos, volDist, *nextVols);
					cachedVolumes_ = std::move(nextVols);
				}
				cachedCellID_ = cellID;
				cachedNavOrigin_ = playerPos;
				lastGeoScanTime_ = t0;
				cachedKinds_ = kinds;
				forceGeoRebuild_ = false;
			}
			if (wantNavMesh && cachedNavMesh_) {
				out.navMesh = cachedNavMesh_;
			}
			if (wantVolumes && cachedVolumes_) {
				out.volumes = cachedVolumes_;
			}
		}

		// Live Telemetry HUD snapshot (lightweight lock-free counts only, no VM lock or 1M handle loop)
		if (cfg.worldShowTelemetryHud) {
			if (const auto* pCell = player->GetParentCell(); pCell) {
				out.telemetry.cellName = FormUtils::GetDisplayName(pCell);
			}
			if (const auto* ws = player->GetWorldspace(); ws) {
				out.telemetry.worldspaceName = FormUtils::GetDisplayName(ws);
			}
			if (const auto* sky = RE::Sky::GetSingleton(); sky) {
				out.telemetry.weatherName = sky->currentWeather ? FormUtils::GetDisplayName(sky->currentWeather) : "";
				out.telemetry.gameHour = sky->currentGameHour;
			}
			if (const auto* pl = RE::ProcessLists::GetSingleton(); pl) {
				out.telemetry.highActors = pl->highActorHandles.size();
				out.telemetry.midHighActors = pl->middleHighActorHandles.size();
				out.telemetry.lowActors = pl->lowActorHandles.size();
			}
		}

		const auto t1 = std::chrono::steady_clock::now();
		out.scanDurationUs = static_cast<std::uint64_t>(
			std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
		lastScanDurationUs_.store(out.scanDurationUs, std::memory_order_relaxed);

		static std::uint64_t s_scanSeq = 0;
		out.scanSeq = ++s_scanSeq;
		auto nextFrame = std::make_shared<const VisionFrameData>(std::move(out));
		{
			std::scoped_lock lk(mutex_);
			frameData_ = std::move(nextFrame);
		}
	}
}