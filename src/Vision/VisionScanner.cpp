#include "Vision/VisionScanner.h"
#include "Core/MainTask.h"
#include "BOS/BOSRuntimeTracker.h"
#include "Preview/PreviewSession.h"
#include "Vision/VisionConfig.h"
#include "Vision/RefMetrics.h"
#include "Utils/FormUtils.h"
#include "Vision/ViewStats.h"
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

// Collects what the active view modes show, on the main thread, within the modes' distance, and publishes a
// snapshot for the overlay. The work is cut into steps of a couple of milliseconds, one per frame, so a scan
// never costs a whole frame. Between steps only form IDs are kept, never pointers to objects. After X-Ray.

namespace Krypton::Vision
{
	namespace
	{
		constexpr std::int64_t kStepBudgetUs = 2'000;       // scan work in one frame
		constexpr std::int64_t kHeavyStartUs = 500;         // a stage that cannot be cut starts only with the frame's budget nearly whole
		constexpr std::int64_t kJobTooOldUs = 3'000'000;    // a pause or a loading screen came in between: start over
		constexpr std::size_t  kMaxRadarObjects = 240;
		constexpr std::size_t  kMaxShadowLights = 256;
		constexpr std::size_t  kHavokNewTriangles = 450;    // read from the physics engine in one scan
		constexpr std::size_t  kHavokShownTriangles = 4000; // drawn every frame
		constexpr float        kRadarRange = 2600.0f;

		std::int64_t NowUs()
		{
			return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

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

	enum class Stage : std::uint8_t
	{
		References = 0,
		RadarObjects,
		Objects,
		Sounds,
		World,
		NavMesh,
		Volumes,
		Done
	};

	struct VisionScanner::Job
	{
		struct Object
		{
			RE::FormID    id{ 0 };
			float         dist{ 0.0f };
			bool          selected{ false };
			bool          isActor{ false };
			std::uint32_t modes{ 0 };
			BosLiteInfo   bos;
		};

		struct RadarObject
		{
			RE::FormID id{ 0 };
			float      dist{ 0.0f };
			bool       selected{ false };
		};

		VisionSettings cfg;
		VisionFrameData out;
		Stage          stage{ Stage::References };
		std::size_t    next{ 0 };  // where the current stage goes on
		RE::FormID     selectedID{ 0 };
		RE::FormID     cellID{ 0 };
		RE::NiPoint3   playerPos;

		std::vector<Object>            objects;
		std::vector<RadarObject>       radar;
		std::unordered_set<RE::FormID> shadowConflicts;

		AiDetectionContext aiCtx{};
		RE::NiPoint3       playerEyePos;
		std::size_t        havokNew{ kHavokNewTriangles };
		std::size_t        havokShown{ kHavokShownTriangles };
		int                aiDetBudget{ 12 };
		int                aiLosBudget{ 16 };
		int                nearbyAiCount{ 0 };

		std::int64_t  startedUs{ 0 };
		std::uint64_t spentUs{ 0 };
		std::uint32_t frames{ 0 };

		bool ModeOn(VisionMode a_mode) const { return cfg.masterEnabled && cfg.modes[std::to_underlying(a_mode)]; }

		bool Wants(Stage a_stage) const
		{
			switch (a_stage) {
			case Stage::References:
				return cfg.showRadar || EntryDistance() > 0.0f;
			case Stage::RadarObjects:
				return !radar.empty();
			case Stage::Objects:
				return !objects.empty();
			case Stage::Sounds:
				return ModeOn(VisionMode::Audio);
			case Stage::NavMesh:
				return cfg.showRadar || ModeOn(VisionMode::NavMesh);
			case Stage::Volumes:
				return cfg.showRadar || ModeOn(VisionMode::OcclusionRooms) || ModeOn(VisionMode::TriggersZones);
			default:
				return true;
			}
		}

		float LayerDistance(VisionMode a_mode) const { return std::clamp(cfg.EffectiveLayerDistance(a_mode), 100.0f, 15000.0f); }

		// The farthest any mode that looks at objects reaches; 0 when there is none.
		float EntryDistance() const
		{
			float out = 0.0f;
			for (std::size_t m = 0; m < cfg.modes.size(); ++m) {
				const auto mode = static_cast<VisionMode>(m);
				if (ModeOn(mode) && IsEntryMode(mode)) {
					out = std::max(out, LayerDistance(mode));
				}
			}
			return out;
		}
	};

	VisionScanner::VisionScanner() = default;
	VisionScanner::~VisionScanner() = default;

	VisionScanner* VisionScanner::GetSingleton()
	{
		static VisionScanner instance;
		return &instance;
	}

	bool VisionScanner::IsDue(bool a_panelOpen)
	{
		RE::NiPoint3 curPos{};
		float        curYaw = 0.0f;
		bool         moved = true;
		if (const auto* player = RE::PlayerCharacter::GetSingleton(); player) {
			curPos = player->GetPosition();
			curYaw = player->GetAngleZ();
			moved = (curPos.GetDistance(lastScanPos_) > 20.0f) || (std::abs(curYaw - lastScanYaw_) > 0.05f);
		}

		const auto now = std::chrono::steady_clock::now();
		if (!forced_) {
			const bool fastAiLos = !a_panelOpen && VisionConfig::GetSingleton()->IsAiLosRayActive();
			const int  baseInterval = a_panelOpen ? 500 : (fastAiLos ? (moved ? 220 : 450) : (moved ? 400 : 850));
			const auto lastUs = lastScanDurationUs_.load(std::memory_order_relaxed);
			// Not more than about 2.5% of the main thread's time.
			const int intervalMs = std::clamp(static_cast<int>(lastUs / 25), baseInterval, 2500);
			if (now - lastScanTime_ < std::chrono::milliseconds(intervalMs)) {
				return false;
			}
		}
		forced_ = false;
		lastScanTime_ = now;
		lastScanPos_ = curPos;
		lastScanYaw_ = curYaw;
		return true;
	}

	void VisionScanner::Update(bool a_panelOpen, bool a_force)
	{
		forced_ = forced_ || a_force;
		if (stepPending_.load(std::memory_order_acquire)) {
			return;
		}
		// A running scan is always finished first, so that a dragged slider cannot keep it from ending.
		if (!jobRunning_.load(std::memory_order_acquire) && !IsDue(a_panelOpen)) {
			return;
		}
		stepPending_.store(true, std::memory_order_release);
		Core::QueueMainTask([this]() {
			struct Release
			{
				std::atomic<bool>& flag;
				~Release() { flag.store(false, std::memory_order_release); }
			} release{ stepPending_ };
			Step();
		});
	}

	void VisionScanner::Clear()
	{
		job_.reset();
		jobRunning_.store(false, std::memory_order_release);
		lastScanCellID_ = 0;
		fixedHavokCache_.clear();
		std::scoped_lock lk(mutex_);
		frameData_ = std::make_shared<const VisionFrameData>();
	}

	std::shared_ptr<const VisionFrameData> VisionScanner::GetSnapshot() const
	{
		std::scoped_lock lk(mutex_);
		return frameData_;
	}

	bool VisionScanner::Begin()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !RE::TES::GetSingleton()) {
			return false;
		}
		auto job = std::make_unique<Job>();
		job->startedUs = NowUs();
		job->cfg = VisionConfig::GetSingleton()->GetVision();
		const auto session = Preview::PreviewSession::GetSingleton()->GetSnapshot();
		job->selectedID = session.active ? session.report.refFormID : 0;
		job->playerPos = player->GetPosition();

		auto& out = job->out;
		out.playerPos[0] = job->playerPos.x;
		out.playerPos[1] = job->playerPos.y;
		out.playerPos[2] = job->playerPos.z;
		out.playerYaw = player->GetAngleZ();
		if (const auto* cell = player->GetParentCell(); cell) {
			out.cellName = FormUtils::GetDisplayName(cell);
			job->cellID = cell->GetFormID();
		}
		if (job->cellID != lastScanCellID_) {
			fixedHavokCache_.clear();
			lastScanCellID_ = job->cellID;
		}
		if (job->ModeOn(VisionMode::AIPerception)) {
			job->aiCtx = RefMetrics::CaptureAiDetectionContext();
			if (job->cfg.aiShowLosRay) {
				job->playerEyePos = ComputePlayerLosTargetPos(player);
			}
		}
		job_ = std::move(job);
		return true;
	}

	void VisionScanner::Step()
	{
		const auto t0 = NowUs();
		// Whatever goes wrong below, the next step starts a new scan.
		auto job = std::move(job_);
		jobRunning_.store(false, std::memory_order_release);
		if (!VisionConfig::GetSingleton()->NeedsScan()) {
			Clear();
			return;
		}
		if (!RE::PlayerCharacter::GetSingleton() || !RE::TES::GetSingleton()) {
			return;
		}
		if (!job || t0 - job->startedUs > kJobTooOldUs) {
			if (!Begin()) {
				return;
			}
			job = std::move(job_);
		}

		const auto spent = [&]() { return NowUs() - t0; };
		while (job->stage != Stage::Done) {
			if (!job->Wants(job->stage)) {
				job->stage = static_cast<Stage>(std::to_underlying(job->stage) + 1);
				job->next = 0;
				continue;
			}
			const auto now = spent();
			const bool whole = job->stage != Stage::RadarObjects && job->stage != Stage::Objects && job->stage != Stage::World;
			if (now >= kStepBudgetUs || (whole && now > kHeavyStartUs)) {
				break;
			}
			const auto part = static_cast<ViewStats::Part>(std::to_underlying(job->stage));
			const bool finished = RunStage(*job, t0 + kStepBudgetUs);
			ViewStats::Add(part, static_cast<std::uint64_t>(spent() - now));
			if (finished) {
				job->stage = static_cast<Stage>(std::to_underlying(job->stage) + 1);
				job->next = 0;
			}
		}

		const auto us = static_cast<std::uint64_t>(spent());
		job->spentUs += us;
		++job->frames;
		ViewStats::AddStep(us);
		if (job->stage == Stage::Done) {
			Publish(*job);
			return;
		}
		job_ = std::move(job);
		jobRunning_.store(true, std::memory_order_release);
	}

	bool VisionScanner::RunStage(Job& a_job, std::int64_t a_deadlineUs)
	{
		switch (a_job.stage) {
		case Stage::References:
			GatherReferences(a_job);
			return true;
		case Stage::RadarObjects:
			return BuildRadarObjects(a_job, a_deadlineUs);
		case Stage::Objects:
			return BuildObjects(a_job, a_deadlineUs);
		case Stage::Sounds:
			World::SoundFiles::Prepare();
			a_job.out.sounds = World::CollectSounds(a_job.playerPos, a_job.LayerDistance(VisionMode::Audio), [&](RE::FormType a_type) {
				return a_job.cfg.LayerAcceptsType(VisionMode::Audio, a_type);
			});
			return true;
		case Stage::World:
			CollectWorld(a_job);
			return true;
		case Stage::NavMesh:
			UpdateNavMesh(a_job);
			return true;
		case Stage::Volumes:
			UpdateVolumes(a_job);
			return true;
		default:
			return true;
		}
	}

	// Looks through every reference in range and keeps the nearest ones; names and details come later.
	void VisionScanner::GatherReferences(Job& a_job)
	{
		const auto& cfg = a_job.cfg;
		auto*       player = RE::PlayerCharacter::GetSingleton();
		const auto  playerPos = a_job.playerPos;
		const auto  selectedID = a_job.selectedID;
		auto*       cam = RE::Main::WorldRootCamera();

		struct Candidate
		{
			RE::TESObjectREFR* ref;
			float              dist;
			bool               selected;
			bool               priorityLayer;
			bool               isActor;
			std::uint32_t      modes;
		};
		std::vector<Candidate>        candidates;
		std::vector<Job::RadarObject> radar;
		std::vector<ShadowLight>      shadowLights;

		const bool  showTriggersLayer = a_job.ModeOn(VisionMode::TriggersZones);
		const bool  showLinksLayer = a_job.ModeOn(VisionMode::ReferenceLinks);
		const bool  showOccLayer = a_job.ModeOn(VisionMode::OcclusionRooms);
		const bool  needLightCheck = a_job.ModeOn(VisionMode::Lights) || cfg.showRadar;
		const auto* bosTracker = a_job.ModeOn(VisionMode::BosSwaps) ? BOS::BOSRuntimeTracker::GetSingleton() : nullptr;

		std::array<float, static_cast<std::size_t>(VisionMode::Count)> layerDistSq{};
		for (std::size_t m = 0; m < layerDistSq.size(); ++m) {
			if (a_job.ModeOn(static_cast<VisionMode>(m))) {
				const float d = a_job.LayerDistance(static_cast<VisionMode>(m));
				layerDistSq[m] = d * d;
			}
		}
		const float entryDist = a_job.EntryDistance();
		const float maxVisDistSq = entryDist * entryDist;
		const float scanRange = std::clamp(std::max(entryDist, cfg.showRadar ? kRadarRange : 0.0f), 300.0f, 15000.0f);

		constexpr std::uint32_t kPriorityLayerMask =
			(1u << std::to_underlying(VisionMode::AIPerception)) |
			(1u << std::to_underlying(VisionMode::Lights));
		constexpr std::uint32_t kBosBit = 1u << std::to_underlying(VisionMode::BosSwaps);

		RE::TES::GetSingleton()->ForEachReferenceInRange(player, scanRange, [&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (!a_ref || a_ref->IsPlayerRef() || a_ref->IsDeleted()) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			const RE::FormID fid = a_ref->GetFormID();
			const bool       isSel = (fid == selectedID);
			const auto       p = a_ref->GetPosition();
			const float      dx = p.x - playerPos.x;
			const float      dy = p.y - playerPos.y;
			const float      dz = p.z - playerPos.z;
			const float      distSq = dx * dx + dy * dy + dz * dz;
			if (!cfg.showRadar && !isSel && distSq > maxVisDistSq) {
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

			if (isLightRef && !a_ref->IsDisabled() && shadowLights.size() < kMaxShadowLights) {
				const auto* lb = base ? base->As<RE::TESObjectLIGH>() : nullptr;
				if (lb && lb->data.flags.any(RE::TES_LIGHT_FLAGS::kOmniShadow, RE::TES_LIGHT_FLAGS::kHemiShadow, RE::TES_LIGHT_FLAGS::kSpotShadow)) {
					float        radius = 0.0f;
					RE::NiPoint3 at = p;
					bool         custom = false;
					RefMetrics::ResolveLightMetrics(a_ref, lb, radius, at, custom);
					shadowLights.push_back({ fid, custom ? at : p, radius });
				}
			}

			if (cfg.showRadar && !a_ref->IsDisabled() &&
				(isActorRef || isLightRef || isSel || ft == RE::FormType::Door || ft == RE::FormType::Container ||
					ft == RE::FormType::Sound || a_ref->extraList.HasType<RE::ExtraMapMarker>())) {
				radar.push_back({ fid, std::sqrt(distSq), isSel });
			}

			const bool isPriorityLayer = (matchedModeMask & kPriorityLayerMask) != 0;
			if (!cfg.masterEnabled) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			if (!isSel) {
				if (matchedModeMask == 0 || a_ref->IsDisabled()) {
					return RE::BSContainer::ForEachResult::kContinue;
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
			candidates.push_back({ a_ref, std::sqrt(distSq), isSel, isPriorityLayer, isActorRef, matchedModeMask });
			return RE::BSContainer::ForEachResult::kContinue;
		});

		a_job.shadowConflicts = FindShadowConflicts(shadowLights);

		// The nearest objects, whatever order the engine lists them in.
		const auto radarCount = std::min(radar.size(), kMaxRadarObjects);
		std::ranges::partial_sort(radar, radar.begin() + static_cast<std::ptrdiff_t>(radarCount), [](const auto& a, const auto& b) {
			return a.selected != b.selected ? a.selected : a.dist < b.dist;
		});
		radar.resize(radarCount);
		a_job.radar = std::move(radar);

		if (entryDist <= 0.0f) {
			return;
		}
		if (selectedID != 0 && std::ranges::none_of(candidates, &Candidate::selected)) {
			if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(selectedID); ref && !ref->IsDeleted()) {
				const float dist = playerPos.GetDistance(ref->GetPosition());
				if (ref->GetParentCell() == player->GetParentCell() || ref->Is3DLoaded() || dist <= 12000.0f) {
					candidates.push_back({ ref, dist, true, true, ref->As<RE::Actor>() != nullptr, 0xFFFFFFFFu });
				}
			}
		}

		const auto pick = [&]() {
			const auto n = std::min(static_cast<std::size_t>(std::max(4, cfg.maxObjects)), candidates.size());
			std::ranges::partial_sort(candidates, candidates.begin() + static_cast<std::ptrdiff_t>(n), [](const Candidate& a, const Candidate& b) {
				if (a.selected != b.selected) return a.selected;
				if (a.priorityLayer != b.priorityLayer) return a.priorityLayer;
				return a.dist < b.dist;
			});
			a_job.out.totalCandidates = candidates.size();
			candidates.resize(n);
			a_job.objects.reserve(n);
			for (const auto& c : candidates) {
				a_job.objects.push_back({ c.ref->GetFormID(), c.dist, c.selected, c.isActor, c.modes, {} });
			}
		};
		if (bosTracker) {
			// One lock for the whole batch, no engine calls under it.
			bosTracker->WithObservations([&](const auto& a_seen) {
				std::erase_if(candidates, [&](const Candidate& c) { return c.modes == kBosBit && !c.selected && !a_seen.contains(c.ref->GetFormID()); });
				pick();
				for (auto& o : a_job.objects) {
					if (const auto it = a_seen.find(o.id); it != a_seen.end()) {
						o.bos = { true, it->second.baseSwapped, it->second.transformChanged };
					}
				}
			});
		} else {
			pick();
		}
		a_job.out.entries.reserve(a_job.objects.size());
	}

	bool VisionScanner::BuildRadarObjects(Job& a_job, std::int64_t a_deadlineUs)
	{
		const auto& cfg = a_job.cfg;
		auto*       player = RE::PlayerCharacter::GetSingleton();
		for (; a_job.next < a_job.radar.size(); ++a_job.next) {
			if (NowUs() >= a_deadlineUs) {
				return false;
			}
			const auto& item = a_job.radar[a_job.next];
			auto*       ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(item.id);
			if (!ref || ref->IsDeleted()) {
				continue;
			}
			const auto* base = ref->GetBaseObject();
			const auto  ft = base ? base->GetFormType() : ref->GetFormType();
			auto*       actor = ref->As<RE::Actor>();
			const auto* light = base ? base->As<RE::TESObjectLIGH>() : nullptr;
			const auto  p = ref->GetPosition();

			RadarPoi poi;
			poi.refFormID = item.id;
			poi.displayName = FormUtils::GetDisplayName(ref);
			poi.formTypeName = FormUtils::GetFormTypeName(ft);
			poi.formType = ft;
			poi.pluginName = FormUtils::GetPluginName(ref);
			poi.worldPos[0] = p.x;
			poi.worldPos[1] = p.y;
			poi.worldPos[2] = p.z;
			poi.facingYaw = ref->GetAngleZ();
			poi.distance = item.dist;
			poi.isSelected = item.selected;
			if (cfg.density >= 2) {
				poi.editorID = base ? FormUtils::GetEditorID(base) : FormUtils::GetEditorID(ref);
				poi.overrideCount = std::max(
					FormUtils::GetFormOverrideCount(ref),
					base ? FormUtils::GetFormOverrideCount(base) : std::size_t{ 1 });
			}
			if (actor) {
				poi.isActor = true;
				poi.isInCombat = actor->IsInCombat();
				poi.isHostile = !poi.isInCombat && item.dist < 1800.0f && actor->IsHostileToActor(player);
			}
			if (light) {
				poi.isLight = true;
				RE::NiPoint3 at{};
				bool         custom = false;
				RefMetrics::ResolveLightMetrics(ref, light, poi.lightRadius, at, custom);
				poi.lightShadow = light->data.flags.any(
					RE::TES_LIGHT_FLAGS::kOmniShadow, RE::TES_LIGHT_FLAGS::kHemiShadow, RE::TES_LIGHT_FLAGS::kSpotShadow);
				poi.lightConflict = a_job.shadowConflicts.contains(item.id);
			}
			poi.isSound = !actor && World::SoundDescriptorOf(base) != nullptr;
			poi.isDoor = ft == RE::FormType::Door;
			poi.isContainer = ft == RE::FormType::Container;
			a_job.out.radarPois.push_back(std::move(poi));
		}
		return true;
	}

	bool VisionScanner::BuildObjects(Job& a_job, std::int64_t a_deadlineUs)
	{
		const auto& cfg = a_job.cfg;
		auto*       player = RE::PlayerCharacter::GetSingleton();
		const bool  showAi = a_job.ModeOn(VisionMode::AIPerception);

		BatchScriptCache scripts{};
		if (a_job.ModeOn(VisionMode::ScriptsOverrides)) {
			if (auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton(); vm) {
				if (const auto* policy = vm->GetObjectHandlePolicy1(); policy) {
					scripts = { vm, policy, true };  // Query() locks per object
				}
			}
		}
		for (; a_job.next < a_job.objects.size(); ++a_job.next) {
			if (NowUs() >= a_deadlineUs) {
				return false;
			}
			const auto& o = a_job.objects[a_job.next];
			auto*       ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(o.id);
			if (!ref || ref->IsDeleted()) {
				continue;
			}
			bool detector = false;
			if (showAi && o.isActor) {
				if (o.selected) {
					detector = true;
				} else if (!cfg.aiOnlySelectedNpc && o.dist <= cfg.aiProximityDistance && a_job.nearbyAiCount < cfg.aiMaxNearbyNpcs) {
					++a_job.nearbyAiCount;
					detector = true;
				}
			}
			a_job.out.entries.push_back(BuildVisionEntry(
				ref, o.dist, o.selected, o.modes, detector, &o.bos, a_job.aiCtx, cfg, scripts, a_job.shadowConflicts,
				fixedHavokCache_, a_job.havokNew, a_job.havokShown, a_job.aiDetBudget, player, a_job.playerEyePos, a_job.aiLosBudget));
		}
		return true;
	}

	void VisionScanner::CollectWorld(Job& a_job)
	{
		const auto& cfg = a_job.cfg;
		auto&       out = a_job.out;
		auto*       player = RE::PlayerCharacter::GetSingleton();
		auto*       tes = RE::TES::GetSingleton();
		const auto  playerPos = a_job.playerPos;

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
	}

	// The navmesh and the volumes stay where they are: collected again after a change of the cell or of the
	// options they depend on, or once the player has walked on.
	void VisionScanner::UpdateNavMesh(Job& a_job)
	{
		const auto&       cfg = a_job.cfg;
		const bool        layer = a_job.ModeOn(VisionMode::NavMesh);
		const GeometryKey key{ a_job.cellID, cfg.EffectiveLayerDistance(VisionMode::NavMesh),
			layer ? cfg.navMeshMaxTriangles : std::min(cfg.navMeshMaxTriangles, 1200),
			layer && cfg.navMeshShowCover, layer && cfg.navMeshShowPortals };
		if (key != navKey_ || a_job.playerPos.GetDistance(navOrigin_) > (layer ? 256.0f : 512.0f)) {
			auto next = std::make_shared<VisionNavMeshData>();
			NavMeshCollector::CollectNavMesh(a_job.playerPos, key.distance, key.maxTriangles, key.cover, key.portals, *next);
			cachedNavMesh_ = std::move(next);
			navKey_ = key;
			navOrigin_ = a_job.playerPos;
		}
		a_job.out.navMesh = cachedNavMesh_;
	}

	void VisionScanner::UpdateVolumes(Job& a_job)
	{
		const auto&       cfg = a_job.cfg;
		const bool        layer = a_job.ModeOn(VisionMode::OcclusionRooms) || a_job.ModeOn(VisionMode::TriggersZones);
		const GeometryKey key{ a_job.cellID,
			std::max(cfg.EffectiveLayerDistance(VisionMode::OcclusionRooms), cfg.EffectiveLayerDistance(VisionMode::TriggersZones)) };
		if (key != volumesKey_ || a_job.playerPos.GetDistance(volumesOrigin_) > (layer ? 256.0f : 512.0f)) {
			auto next = std::make_shared<std::vector<VisionVolumeBox>>();
			NavMeshCollector::CollectSpatialVolumes(RE::PlayerCharacter::GetSingleton()->GetParentCell(), a_job.playerPos, key.distance, *next);
			cachedVolumes_ = std::move(next);
			volumesKey_ = key;
			volumesOrigin_ = a_job.playerPos;
		}
		a_job.out.volumes = cachedVolumes_;
	}

	void VisionScanner::Publish(Job& a_job)
	{
		static std::uint64_t s_scanSeq = 0;
		a_job.out.scanSeq = ++s_scanSeq;
		lastScanDurationUs_.store(a_job.spentUs, std::memory_order_relaxed);
		ViewStats::AddScan(a_job.frames, a_job.spentUs, a_job.out.entries.size());
		auto             next = std::make_shared<const VisionFrameData>(std::move(a_job.out));
		std::scoped_lock lk(mutex_);
		frameData_.swap(next);
	}
}
