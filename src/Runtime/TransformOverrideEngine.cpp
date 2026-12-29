#include "Runtime/TransformOverrideEngine.h"
#include "Building/PlacementStore.h"
#include "Core/SaveGuard.h"

#include "Runtime/Reference3DRefresher.h"
#include "Utils/FormUtils.h"

#include <RE/B/BSVisit.h>
#include <RE/B/bhkNiCollisionObject.h>
#include <RE/B/bhkRigidBody.h>
#include <RE/B/bhkWorld.h>
#include <RE/C/CollisionLayers.h>
#include <RE/H/hkVector4.h>
#include <RE/H/hkpMotion.h>
#include <RE/H/hkpRigidBody.h>
#include <nlohmann/json.hpp>

#include <cmath>

namespace Krypton::Runtime
{
	namespace
	{
		class GroundRayCollector
		{
		public:
			explicit GroundRayCollector(const RE::TESObjectREFR* a_ignoreRef) :
				ignoreRef_(a_ignoreRef)
			{}

			virtual void AddRayHit(const RE::hkpCdBody& a_body, const RE::hkpShapeRayCastCollectorOutput& a_hitInfo)
			{
				const RE::hkpCdBody* root = &a_body;
				while (root && root->parent) {
					root = root->parent;
				}
				if (!root) {
					return;
				}

				using GetAvFn = RE::NiAVObject* (*)(const RE::hkpCdBody*);
				static REL::Relocation<GetAvFn> getAv{ RELOCATION_ID(76160, 77988) };
				auto*                           av = getAv(root);
				for (auto* cur = av; cur != nullptr; cur = cur->parent) {
					if (auto* ref = cur->GetUserData(); ref && ref == ignoreRef_) {
						return;
					}
				}

				if (a_hitInfo.hitFraction < bestFraction_) {
					bestFraction_ = a_hitInfo.hitFraction;
					earlyOutHitFraction_ = a_hitInfo.hitFraction;
					hasHit_ = true;
				}
			}

			virtual ~GroundRayCollector() = default;

			bool  HasHit() const { return hasHit_; }
			float BestFraction() const { return bestFraction_; }

		private:
			float                      earlyOutHitFraction_{ 1.0f };
			std::uint32_t              pad0C_{ 0 };
			RE::hkpWorldRayCastOutput  rayHit_{};
			const RE::TESObjectREFR*   ignoreRef_{ nullptr };
			bool                       hasHit_{ false };
			float                      bestFraction_{ 1.0f };
		};

		bool IsDynamicMotionType(RE::hkpMotion::MotionType a_mt)
		{
			switch (a_mt) {
			case RE::hkpMotion::MotionType::kDynamic:
			case RE::hkpMotion::MotionType::kSphereInertia:
			case RE::hkpMotion::MotionType::kBoxInertia:
			case RE::hkpMotion::MotionType::kThinBoxInertia:
				return true;
			default:
				return false;
			}
		}

		const char* MotionTypeToString(RE::hkpMotion::MotionType a_mt)
		{
			switch (a_mt) {
			case RE::hkpMotion::MotionType::kInvalid: return "kInvalid";
			case RE::hkpMotion::MotionType::kDynamic: return "kDynamic";
			case RE::hkpMotion::MotionType::kSphereInertia: return "kSphereInertia";
			case RE::hkpMotion::MotionType::kBoxInertia: return "kBoxInertia";
			case RE::hkpMotion::MotionType::kKeyframed: return "kKeyframed";
			case RE::hkpMotion::MotionType::kFixed: return "kFixed";
			case RE::hkpMotion::MotionType::kThinBoxInertia: return "kThinBoxInertia";
			case RE::hkpMotion::MotionType::kCharacter: return "kCharacter";
			default: return "Unknown";
			}
		}

		RE::bhkRigidBody* GetBhkRigidBody(RE::NiAVObject* a_obj)
		{
			if (!a_obj || !a_obj->collisionObject) {
				return nullptr;
			}
			auto* colObj = a_obj->collisionObject->AsBhkNiCollisionObject();
			return (colObj && colObj->body) ? colObj->body->AsBhkRigidBody() : nullptr;
		}

		RE::hkpRigidBody* GetHkpRigidBody(RE::bhkRigidBody* a_rb)
		{
			if (!a_rb || !a_rb->referencedObject) {
				return nullptr;
			}
			return static_cast<RE::hkpRigidBody*>(a_rb->referencedObject.get());
		}

		float AngularDiffDeg(float a_a, float a_b)
		{
			float d = std::fmod(a_a - a_b, 360.0f);
			if (d > 180.0f) {
				d -= 360.0f;
			} else if (d < -180.0f) {
				d += 360.0f;
			}
			return std::fabs(d);
		}

		bool IsRefAtTransform(const RE::TESObjectREFR* a_ref, const TransformRule& a_rule)
		{
			if (!a_ref) {
				return false;
			}
			const auto  pos = a_ref->GetPosition();
			const auto  rot = a_ref->GetAngle();
			const float curScaleRaw = static_cast<float>(a_ref->GetReferenceRuntimeData().refScale) / 100.0f;
			const float curScale = curScaleRaw > 0.01f ? curScaleRaw : 1.0f;
			const float wantScale = std::clamp(a_rule.scale, 0.05f, 10.0f);

			return std::fabs(pos.x - a_rule.posX) < 0.05f &&
				   std::fabs(pos.y - a_rule.posY) < 0.05f &&
				   std::fabs(pos.z - a_rule.posZ) < 0.05f &&
				   AngularDiffDeg(RE::rad_to_deg(rot.x), a_rule.rotX) < 0.08f &&
				   AngularDiffDeg(RE::rad_to_deg(rot.y), a_rule.rotY) < 0.08f &&
				   AngularDiffDeg(RE::rad_to_deg(rot.z), a_rule.rotZ) < 0.08f &&
				   std::fabs(curScale - wantScale) < 0.006f;
		}

		void SetRefPosAndAngleDirect(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rotRad)
		{
			using SetPosFn = void(RE::TESObjectREFR*, const RE::NiPoint3&);
			using SetAngFn = void(RE::TESObjectREFR*, const RE::NiPoint3&);
			static REL::Relocation<SetPosFn> setPos{ RELOCATION_ID(19363, 19790) };
			static REL::Relocation<SetAngFn> setAng{ RELOCATION_ID(19359, 19786) };
			setPos(a_ref, a_pos);
			setAng(a_ref, a_rotRad);
		}

		bool MoveToClean(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rotRad)
		{
			if (!a_ref) {
				return false;
			}
			auto* cell = a_ref->GetParentCell();
			auto* ws = a_ref->GetWorldspace();
			if (!cell && !ws) {
				SetRefPosAndAngleDirect(a_ref, a_pos, a_rotRad);
				a_ref->Update3DPosition(true);
				return true;
			}

			using MoveToFn = void(
				RE::TESObjectREFR*,
				const RE::ObjectRefHandle&,
				RE::TESObjectCELL*,
				RE::TESWorldSpace*,
				const RE::NiPoint3&,
				const RE::NiPoint3&);
			static REL::Relocation<MoveToFn> moveTo{ RELOCATION_ID(56227, 56626) };
			RE::ObjectRefHandle              emptyHandle{};
			moveTo(a_ref, emptyHandle, cell, ws, a_pos, a_rotRad);
			return true;
		}

		void CollectNonKryptonNodes(RE::NiAVObject* a_obj, std::vector<RE::NiAVObject*>& a_out)
		{
			if (!a_obj) {
				return;
			}
			if (const char* nm = a_obj->name.c_str(); nm && std::string_view(nm).starts_with("Krypton_")) {
				return;
			}
			a_out.push_back(a_obj);
			if (auto* node = a_obj->AsNode(); node) {
				for (const auto& ch : node->GetChildren()) {
					if (ch) {
						CollectNonKryptonNodes(ch.get(), a_out);
					}
				}
			}
		}

		TransformRule ParseTransformJson(const nlohmann::json& a_j)
		{
			TransformRule r;
			r.refSpec = NormalizeSpecKey(a_j.value("refSpec", std::string{}));
			r.refFormID = r.refSpec.empty() ? 0 : FormUtils::ResolveFormSpec(r.refSpec);
			r.displayName = a_j.value("displayName", r.refSpec);
			r.hasTransform = a_j.value("hasTransform", false);
			if (a_j.contains("pos") && a_j["pos"].is_array() && a_j["pos"].size() >= 3) {
				r.posX = a_j["pos"][0].get<float>();
				r.posY = a_j["pos"][1].get<float>();
				r.posZ = a_j["pos"][2].get<float>();
			}
			if (a_j.contains("rot") && a_j["rot"].is_array() && a_j["rot"].size() >= 3) {
				r.rotX = a_j["rot"][0].get<float>();
				r.rotY = a_j["rot"][1].get<float>();
				r.rotZ = a_j["rot"][2].get<float>();
			}
			r.scale = a_j.value("scale", 1.0f);
			r.staticLock = a_j.value("staticLock", false);
			r.disableCollision = a_j.value("disableCollision", false);
			r.hasOriginal = a_j.value("hasOriginal", false);
			if (a_j.contains("origPos") && a_j["origPos"].is_array() && a_j["origPos"].size() >= 3) {
				r.origPosX = a_j["origPos"][0].get<float>();
				r.origPosY = a_j["origPos"][1].get<float>();
				r.origPosZ = a_j["origPos"][2].get<float>();
			}
			if (a_j.contains("origRot") && a_j["origRot"].is_array() && a_j["origRot"].size() >= 3) {
				r.origRotX = a_j["origRot"][0].get<float>();
				r.origRotY = a_j["origRot"][1].get<float>();
				r.origRotZ = a_j["origRot"][2].get<float>();
			}
			r.origScale = a_j.value("origScale", 1.0f);
			r.enabled = a_j.value("enabled", true);
			return r;
		}

		nlohmann::json SerializeTransformJson(const TransformRule& a_r)
		{
			nlohmann::json obj;
			obj["refSpec"] = a_r.refSpec;
			obj["displayName"] = a_r.displayName;
			obj["hasTransform"] = a_r.hasTransform;
			obj["pos"] = { a_r.posX, a_r.posY, a_r.posZ };
			obj["rot"] = { a_r.rotX, a_r.rotY, a_r.rotZ };
			obj["scale"] = a_r.scale;
			obj["staticLock"] = a_r.staticLock;
			obj["disableCollision"] = a_r.disableCollision;
			obj["hasOriginal"] = a_r.hasOriginal;
			if (a_r.hasOriginal) {
				obj["origPos"] = { a_r.origPosX, a_r.origPosY, a_r.origPosZ };
				obj["origRot"] = { a_r.origRotX, a_r.origRotY, a_r.origRotZ };
				obj["origScale"] = a_r.origScale;
			}
			obj["enabled"] = a_r.enabled;
			return obj;
		}
	}

	TransformOverrideEngine* TransformOverrideEngine::GetSingleton()
	{
		static TransformOverrideEngine instance;
		return &instance;
	}

	std::filesystem::path TransformOverrideEngine::GetConfigFilePath()
	{
		return GetKryptonDataDir() / "Krypton_Transforms.json";
	}

	void TransformOverrideEngine::Initialize()
	{
		LoadConfig();
		logger::info("[TransformOverrideEngine] Initialized ({} saved transform rule(s)).", GetPersistentCount());
	}

	TransformRule TransformOverrideEngine::CaptureFromRef(const RE::TESObjectREFR* a_ref)
	{
		TransformRule r;
		if (!a_ref) {
			return r;
		}
		r.refSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_ref));
		r.refFormID = a_ref->GetFormID();
		r.displayName = FormUtils::GetDisplayName(a_ref->GetBaseObject() ? static_cast<const RE::TESForm*>(a_ref->GetBaseObject()) : a_ref);

		const auto pos = a_ref->GetPosition();
		const auto rot = a_ref->GetAngle();
		const float sc = static_cast<float>(a_ref->GetReferenceRuntimeData().refScale) / 100.0f;
		const float clampedSc = sc > 0.01f ? sc : 1.0f;

		r.posX = pos.x;
		r.posY = pos.y;
		r.posZ = pos.z;
		r.rotX = RE::rad_to_deg(rot.x);
		r.rotY = RE::rad_to_deg(rot.y);
		r.rotZ = RE::rad_to_deg(rot.z);
		r.scale = clampedSc;

		r.hasOriginal = true;
		r.origPosX = r.posX;
		r.origPosY = r.posY;
		r.origPosZ = r.posZ;
		r.origRotX = r.rotX;
		r.origRotY = r.rotY;
		r.origRotZ = r.rotZ;
		r.origScale = r.scale;
		return r;
	}

	void TransformOverrideEngine::RecomputeFastPathLocked()
	{
		hasAny_.store(!previewByRef_.empty() || !byRefKey_.empty() || !modByRefKey_.empty(), std::memory_order_relaxed);
	}

	std::optional<TransformRule> TransformOverrideEngine::ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref, bool a_withMods) const
	{
		if (!a_ref || a_ref->IsPlayerRef() || a_ref->Is(RE::FormType::ActorCharacter)) {
			return std::nullopt;
		}
		if (const auto it = previewByRef_.find(a_ref->GetFormID()); it != previewByRef_.end()) {
			return it->second;
		}
		const auto spec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_ref));
		if (!spec.empty()) {
			if (const auto it = byRefKey_.find(spec); it != byRefKey_.end()) {
				// One that only freezes the object or its collision stays with Krypton; the position is the mod's.
				if (const auto mod = a_withMods && !it->second.hasTransform ? modByRefKey_.find(spec) : modByRefKey_.end(); mod != modByRefKey_.end()) {
					auto both = mod->second;
					both.staticLock = it->second.staticLock;
					both.disableCollision = it->second.disableCollision;
					return both;
				}
				return it->second;
			}
			if (const auto it = modByRefKey_.find(spec); a_withMods && it != modByRefKey_.end()) {
				return it->second;
			}
		}
		return std::nullopt;
	}

	void TransformOverrideEngine::ApplyPreLoad3D(RE::TESObjectREFR* a_ref)
	{
		if (!hasAny_.load(std::memory_order_relaxed) || !a_ref || a_ref->IsDeleted() ||
			a_ref->IsPlayerRef() || a_ref->Is(RE::FormType::ActorCharacter)) {
			return;
		}

		std::optional<TransformRule> eff;
		bool                         needCaptureVirgin = false;
		const RE::FormID             refID = a_ref->GetFormID();
		{
			std::shared_lock lock(mutex_);
			eff = ResolveEffectiveLocked(a_ref);
			if (eff && eff->enabled && eff->hasTransform) {
				needCaptureVirgin = !virginTransformByRef_.contains(refID);
			}
		}

		if (!eff || !eff->enabled || !eff->hasTransform) {
			return;
		}

		if (needCaptureVirgin) {
			VirginTransform vt;
			vt.valid = true;
			if (eff->hasOriginal) {
				vt.posX = eff->origPosX;
				vt.posY = eff->origPosY;
				vt.posZ = eff->origPosZ;
				vt.rotX = eff->origRotX;
				vt.rotY = eff->origRotY;
				vt.rotZ = eff->origRotZ;
				vt.scale = eff->origScale;
			} else {
				const auto  pos = a_ref->GetPosition();
				const auto  rot = a_ref->GetAngle();
				const float curSc = static_cast<float>(a_ref->GetReferenceRuntimeData().refScale) / 100.0f;
				vt.posX = pos.x;
				vt.posY = pos.y;
				vt.posZ = pos.z;
				vt.rotX = RE::rad_to_deg(rot.x);
				vt.rotY = RE::rad_to_deg(rot.y);
				vt.rotZ = RE::rad_to_deg(rot.z);
				vt.scale = curSc > 0.01f ? curSc : 1.0f;
			}
			std::unique_lock lock(mutex_);
			if (!virginTransformByRef_.contains(refID)) {
				virginTransformByRef_[refID] = vt;
			}
		}

		const float clampedScale = std::clamp(eff->scale, 0.05f, 10.0f);
		a_ref->data.location = RE::NiPoint3{ eff->posX, eff->posY, eff->posZ };
		a_ref->data.angle = RE::NiPoint3{
			RE::deg_to_rad(eff->rotX),
			RE::deg_to_rad(eff->rotY),
			RE::deg_to_rad(eff->rotZ)
		};
		a_ref->GetReferenceRuntimeData().refScale =
			static_cast<std::uint16_t>(std::clamp(std::lround(clampedScale * 100.0f), 5L, 1000L));

		logger::info("[TransformOverrideEngine] PreLoad3D Ref={} ('{}') -> pos=({:.1f},{:.1f},{:.1f}) rot=({:.1f},{:.1f},{:.1f}) scale={:.2f}",
			FormUtils::FormatHexFormID(refID),
			eff->displayName,
			eff->posX, eff->posY, eff->posZ,
			eff->rotX, eff->rotY, eff->rotZ,
			clampedScale);
	}

	TransformOverrideEngine::OrigPhysicsSnapshot TransformOverrideEngine::EnsurePhysicsSnapshot(
		RE::TESObjectREFR*                  a_ref,
		RE::NiAVObject*                     a_root,
		const std::vector<RE::NiAVObject*>& a_nodes)
	{
		const RE::FormID     refID = a_ref->GetFormID();
		const std::uintptr_t rootAddr = reinterpret_cast<std::uintptr_t>(a_root);

		{
			std::shared_lock lock(mutex_);
			if (const auto it = origPhysicsByRef_.find(refID); it != origPhysicsByRef_.end() && it->second.rootPtr == rootAddr) {
				return it->second;
			}
		}

		OrigPhysicsSnapshot fresh;
		fresh.rootPtr = rootAddr;
		const float sc = static_cast<float>(a_ref->GetReferenceRuntimeData().refScale) / 100.0f;
		fresh.loadedRefScale = sc > 0.01f ? sc : 1.0f;

		RE::COL_LAYER             firstLayer = RE::COL_LAYER::kUnidentified;
		RE::hkpMotion::MotionType firstMotion = RE::hkpMotion::MotionType::kInvalid;

		for (std::uint32_t i = 0; i < a_nodes.size(); ++i) {
			auto* bhkRb = GetBhkRigidBody(a_nodes[i]);
			auto* hkpRb = GetHkpRigidBody(bhkRb);
			if (!bhkRb || !hkpRb) {
				continue;
			}

			const auto* collidable = hkpRb->GetCollidable();
			const auto  layer = collidable ? collidable->GetCollisionLayer() : a_nodes[i]->GetCollisionLayer();
			const auto  motion = hkpRb->motion.type.get();

			BodyOrigState bs;
			bs.nodeIndex = i;
			bs.origLayer = layer;
			bs.origMotion = motion;
			fresh.bodies.push_back(bs);
			fresh.hasAnyBody = true;
			if (IsDynamicMotionType(motion)) {
				fresh.hasDynamicBody = true;
			}
			if (firstLayer == RE::COL_LAYER::kUnidentified) {
				firstLayer = layer;
			}
			if (firstMotion == RE::hkpMotion::MotionType::kInvalid) {
				firstMotion = motion;
			}
		}

		{
			std::unique_lock lock(mutex_);
			if (const auto it = origPhysicsByRef_.find(refID); it != origPhysicsByRef_.end() && it->second.rootPtr == rootAddr) {
				return it->second;
			}
			origPhysicsByRef_[refID] = fresh;
			if (const auto it = motionFrozenRootByRef_.find(refID); it != motionFrozenRootByRef_.end() && it->second != rootAddr) {
				motionFrozenRootByRef_.erase(it);
			}
			if (const auto it = colDisabledRootByRef_.find(refID); it != colDisabledRootByRef_.end() && it->second != rootAddr) {
				colDisabledRootByRef_.erase(it);
			}
		}

		const auto* base = a_ref->GetBaseObject();
		logger::info("[TransformOverrideEngine] Captured physics Ref={} ('{}', baseType={}) | bodies={} dynamic={} origLayer={} origMotion={} refScale={:.2f}",
			FormUtils::FormatHexFormID(refID),
			FormUtils::GetDisplayName(base ? static_cast<const RE::TESForm*>(base) : a_ref),
			base ? static_cast<std::uint32_t>(base->GetFormType()) : static_cast<std::uint32_t>(a_ref->GetFormType()),
			fresh.bodies.size(),
			fresh.hasDynamicBody,
			static_cast<std::uint32_t>(firstLayer),
			MotionTypeToString(firstMotion),
			fresh.loadedRefScale);

		return fresh;
	}

	void TransformOverrideEngine::ApplyMotionState(
		RE::TESObjectREFR*                  a_ref,
		const std::vector<RE::NiAVObject*>& a_nodes,
		const OrigPhysicsSnapshot&          a_snap,
		bool                                a_wantFrozen)
	{
		if (!a_ref || !a_snap.hasDynamicBody) {
			return;
		}

		bool inWorld = false;
		for (const auto& b : a_snap.bodies) {
			if (b.nodeIndex < a_nodes.size()) {
				if (auto* rb = GetBhkRigidBody(a_nodes[b.nodeIndex]); rb && rb->GetWorld1() != nullptr) {
					inWorld = true;
					break;
				}
			}
		}
		if (!inWorld) {
			return;
		}

		const RE::FormID refID = a_ref->GetFormID();
		bool             wasFrozen = false;
		{
			std::shared_lock lock(mutex_);
			const auto       it = motionFrozenRootByRef_.find(refID);
			wasFrozen = (it != motionFrozenRootByRef_.end() && it->second == a_snap.rootPtr);
		}

		if (a_wantFrozen == wasFrozen) {
			return;
		}

		const RE::hkVector4 zeroVel{ 0.0f, 0.0f, 0.0f, 0.0f };
		for (const auto& b : a_snap.bodies) {
			if (!IsDynamicMotionType(b.origMotion) || b.nodeIndex >= a_nodes.size() || !a_nodes[b.nodeIndex]) {
				continue;
			}
			if (auto* rb = GetBhkRigidBody(a_nodes[b.nodeIndex]); rb && rb->GetWorld1() != nullptr) {
				rb->SetLinearVelocity(zeroVel);
				rb->SetAngularVelocity(zeroVel);
			}
		}

		if (a_wantFrozen) {
			for (const auto& b : a_snap.bodies) {
				if (IsDynamicMotionType(b.origMotion) && b.nodeIndex < a_nodes.size() && a_nodes[b.nodeIndex]) {
					a_nodes[b.nodeIndex]->SetMotionType(
						RE::hkpMotion::MotionType::kKeyframed, false, false, false);
				}
			}
			std::unique_lock lock(mutex_);
			motionFrozenRootByRef_[refID] = a_snap.rootPtr;
		} else {
			for (const auto& b : a_snap.bodies) {
				if (IsDynamicMotionType(b.origMotion) && b.nodeIndex < a_nodes.size() && a_nodes[b.nodeIndex]) {
					a_nodes[b.nodeIndex]->SetMotionType(
						b.origMotion, false, false, true);
				}
			}
			std::unique_lock lock(mutex_);
			motionFrozenRootByRef_.erase(refID);
		}
	}

	void TransformOverrideEngine::ApplyCollisionState(
		RE::TESObjectREFR*                  a_ref,
		RE::NiAVObject*                     a_root,
		const std::vector<RE::NiAVObject*>& a_nodes,
		const OrigPhysicsSnapshot&          a_snap,
		bool                                a_wantNonCollidable,
		bool                                a_ruleDisablesCollision)
	{
		if (!a_ref || !a_root) {
			return;
		}

		const RE::FormID refID = a_ref->GetFormID();
		{
			std::unique_lock lock(mutex_);
			if (a_ruleDisablesCollision) {
				collisionDisabledRefs_.insert(refID);
			} else {
				collisionDisabledRefs_.erase(refID);
			}
		}

		if (!a_snap.hasAnyBody) {
			return;
		}

		bool inWorld = false;
		for (const auto& b : a_snap.bodies) {
			if (b.nodeIndex < a_nodes.size()) {
				if (auto* rb = GetBhkRigidBody(a_nodes[b.nodeIndex]); rb && rb->GetWorld1() != nullptr) {
					inWorld = true;
					break;
				}
			}
		}
		if (!inWorld) {
			if (!a_wantNonCollidable) {
				std::unique_lock lock(mutex_);
				colDisabledRootByRef_.erase(refID);
			}
			return;
		}

		bool isCurrentlyDisabled = false;
		{
			std::shared_lock lock(mutex_);
			const auto       it = colDisabledRootByRef_.find(refID);
			isCurrentlyDisabled = (it != colDisabledRootByRef_.end() && it->second == a_snap.rootPtr);
		}

		if (a_wantNonCollidable == isCurrentlyDisabled) {
			return;
		}

		if (a_wantNonCollidable) {
			// NiAVObject::SetCollisionLayer already recurses down the entire subtree in SkyrimSE.
			a_root->SetCollisionLayer(RE::COL_LAYER::kNonCollidable);
			std::unique_lock lock(mutex_);
			colDisabledRootByRef_[refID] = a_snap.rootPtr;
		} else {
			RE::COL_LAYER uniformLayer = RE::COL_LAYER::kUnidentified;
			bool          isUniform = true;
			for (const auto& b : a_snap.bodies) {
				if (b.origLayer == RE::COL_LAYER::kUnidentified || b.origLayer == RE::COL_LAYER::kNonCollidable) {
					continue;
				}
				if (uniformLayer == RE::COL_LAYER::kUnidentified) {
					uniformLayer = b.origLayer;
				} else if (uniformLayer != b.origLayer) {
					isUniform = false;
					break;
				}
			}

			if (isUniform && uniformLayer != RE::COL_LAYER::kUnidentified) {
				a_root->SetCollisionLayer(uniformLayer);
			} else {
				for (const auto& b : a_snap.bodies) {
					if (b.nodeIndex < a_nodes.size() && a_nodes[b.nodeIndex] &&
						b.origLayer != RE::COL_LAYER::kUnidentified &&
						a_nodes[b.nodeIndex]->GetCollisionLayer() != b.origLayer) {
						a_nodes[b.nodeIndex]->SetCollisionLayer(b.origLayer);
					}
				}
			}

			std::unique_lock lock(mutex_);
			colDisabledRootByRef_.erase(refID);
		}
	}

	bool TransformOverrideEngine::SnapToGround(RE::TESObjectREFR* a_ref, TransformRule& a_inOutRule)
	{
		if (!a_ref || a_ref->IsPlayerRef()) {
			return false;
		}
		auto* cell = a_ref->GetParentCell();
		auto* world = cell ? cell->GetbhkWorld() : nullptr;
		if (!world) {
			return false;
		}

		const RE::NiPoint3 start{ a_inOutRule.posX, a_inOutRule.posY, a_inOutRule.posZ + 25.0f };
		const RE::NiPoint3 end{ a_inOutRule.posX, a_inOutRule.posY, a_inOutRule.posZ - 600.0f };
		const float        havokScale = RE::bhkWorld::GetWorldScale();

		RE::bhkPickData pickData;
		pickData.rayInput.from = start * havokScale;
		pickData.rayInput.to = end * havokScale;

		GroundRayCollector collector(a_ref);
		pickData.closestRayHitCollector = reinterpret_cast<RE::hkpClosestRayHitCollector*>(&collector);
		world->PickObject(pickData);
		if (!collector.HasHit()) {
			return false;
		}

		const float hitZ = start.z + (end.z - start.z) * collector.BestFraction();
		float       bottomOffset = 0.0f;
		if (const auto* base = a_ref->GetBaseObject(); base) {
			if (const auto* bo = base->As<RE::TESBoundObject>(); bo && bo->boundData.boundMin.z < 0) {
				bottomOffset = -static_cast<float>(bo->boundData.boundMin.z) * std::clamp(a_inOutRule.scale, 0.05f, 10.0f);
			}
		}
		a_inOutRule.posZ = hitZ + bottomOffset;
		a_inOutRule.hasTransform = true;
		return true;
	}

	std::vector<RE::FormID> TransformOverrideEngine::GetCollisionDisabledRefIDs() const
	{
		std::shared_lock lock(mutex_);
		return std::vector<RE::FormID>(collisionDisabledRefs_.begin(), collisionDisabledRefs_.end());
	}

	bool TransformOverrideEngine::ShouldApplyToRef(const RE::TESObjectREFR* a_ref) const
	{
		if (!hasAny_.load(std::memory_order_relaxed) || !a_ref) {
			return false;
		}
		std::shared_lock lock(mutex_);
		const auto       eff = ResolveEffectiveLocked(a_ref);
		return eff.has_value() && eff->enabled && eff->HasAnyEffect();
	}

	bool TransformOverrideEngine::ApplyToRef(RE::TESObjectREFR* a_ref, bool a_isLiveDrag)
	{
		if (!a_ref || a_ref->IsDeleted() || a_ref->IsDisabled() ||
			a_ref->IsPlayerRef() || a_ref->Is(RE::FormType::ActorCharacter)) {
			return false;
		}
		auto* root = a_ref->Get3D();
		if (!root) {
			return false;
		}

		const RE::FormID refID = a_ref->GetFormID();
		std::optional<TransformRule> effective;
		VirginTransform              virgin{};
		bool                         wasTouchedByUs = false;
		{
			std::shared_lock lock(mutex_);
			if (inCommitRefs_.contains(refID)) {
				return false;
			}
			effective = ResolveEffectiveLocked(a_ref);
			if (const auto vit = virginTransformByRef_.find(refID); vit != virginTransformByRef_.end()) {
				virgin = vit->second;
			}
			wasTouchedByUs =
				appliedRefs_.contains(refID) ||
				motionFrozenRootByRef_.contains(refID) ||
				colDisabledRootByRef_.contains(refID) ||
				collisionDisabledRefs_.contains(refID) ||
				dragSuppressedColRefs_.contains(refID);
		}

		if ((!effective || !effective->enabled || !effective->HasAnyEffect()) && !wasTouchedByUs) {
			return false;
		}
		if ((effective && (effective->hasTransform || effective->hasOriginal)) || virgin.valid) {
			// MoveTo / SetPosition / SetAngle below mark the ref as moved; keep that out of the save.
			Core::SaveGuard::Track(refID, Core::SaveGuard::kTransformBits);
		}

		std::vector<RE::NiAVObject*> nodes;
		CollectNonKryptonNodes(root, nodes);
		OrigPhysicsSnapshot snap = EnsurePhysicsSnapshot(a_ref, root, nodes);

		auto zeroDynamicVelocities = [](const std::vector<RE::NiAVObject*>& a_n, const OrigPhysicsSnapshot& a_s) {
			if (!a_s.hasDynamicBody) {
				return;
			}
			const RE::hkVector4 zeroVel{ 0.0f, 0.0f, 0.0f, 0.0f };
			for (const auto& b : a_s.bodies) {
				if (!IsDynamicMotionType(b.origMotion) || b.nodeIndex >= a_n.size() || !a_n[b.nodeIndex]) {
					continue;
				}
				if (auto* rb = GetBhkRigidBody(a_n[b.nodeIndex]); rb && rb->GetWorld1() != nullptr) {
					rb->SetLinearVelocity(zeroVel);
					rb->SetAngularVelocity(zeroVel);
				}
			}
		};

		// Case 1: Restore / revert
		if (!effective || !effective->enabled || !effective->HasAnyEffect()) {
			if (!wasTouchedByUs) {
				return false;
			}

			TransformRule restore{};
			bool          hasRestoreTransform = false;
			if (effective && effective->hasOriginal) {
				restore.posX = effective->origPosX;
				restore.posY = effective->origPosY;
				restore.posZ = effective->origPosZ;
				restore.rotX = effective->origRotX;
				restore.rotY = effective->origRotY;
				restore.rotZ = effective->origRotZ;
				restore.scale = effective->origScale;
				restore.hasTransform = true;
				hasRestoreTransform = true;
			} else if (virgin.valid) {
				restore.posX = virgin.posX;
				restore.posY = virgin.posY;
				restore.posZ = virgin.posZ;
				restore.rotX = virgin.rotX;
				restore.rotY = virgin.rotY;
				restore.rotZ = virgin.rotZ;
				restore.scale = virgin.scale;
				restore.hasTransform = true;
				hasRestoreTransform = true;
			}

			{
				std::unique_lock lock(mutex_);
				appliedRefs_.erase(refID);
				dragSuppressedColRefs_.erase(refID);
			}

			ApplyCollisionState(a_ref, root, nodes, snap, false, false);

			const float clampedRestoreScale = std::clamp(restore.scale, 0.05f, 10.0f);
			const bool  needRestoreMove = hasRestoreTransform && !IsRefAtTransform(a_ref, restore);
			const bool  scaleChanged = hasRestoreTransform && (std::fabs(snap.loadedRefScale - clampedRestoreScale) > 0.006f);
			bool        queuedScaleRebuild = false;

			if (needRestoreMove || scaleChanged) {
				zeroDynamicVelocities(nodes, snap);
				const RE::NiPoint3 pos{ restore.posX, restore.posY, restore.posZ };
				const RE::NiPoint3 rotRad{
					RE::deg_to_rad(restore.rotX),
					RE::deg_to_rad(restore.rotY),
					RE::deg_to_rad(restore.rotZ)
				};
				a_ref->GetReferenceRuntimeData().refScale =
					static_cast<std::uint16_t>(std::clamp(std::lround(clampedRestoreScale * 100.0f), 5L, 1000L));

				{
					std::unique_lock lock(mutex_);
					inCommitRefs_.insert(refID);
				}
				MoveToClean(a_ref, pos, rotRad);
				{
					std::unique_lock lock(mutex_);
					inCommitRefs_.erase(refID);
				}

				if (auto* rootAfter = a_ref->Get3D(); rootAfter) {
					std::vector<RE::NiAVObject*> nodesAfter;
					CollectNonKryptonNodes(rootAfter, nodesAfter);
					auto snapAfter = EnsurePhysicsSnapshot(a_ref, rootAfter, nodesAfter);
					zeroDynamicVelocities(nodesAfter, snapAfter);
					ApplyMotionState(a_ref, nodesAfter, snapAfter, false);
					ApplyCollisionState(a_ref, rootAfter, nodesAfter, snapAfter, false, false);

					if (scaleChanged && reinterpret_cast<std::uintptr_t>(rootAfter) == snap.rootPtr) {
						{
							std::unique_lock lock(mutex_);
							origPhysicsByRef_[refID].loadedRefScale = clampedRestoreScale;
						}
						Reference3DRefresher::GetSingleton()->Request(a_ref->GetHandle(), "transform restore scale rebuild");
						queuedScaleRebuild = true;
					}
				} else {
					std::unique_lock lock(mutex_);
					origPhysicsByRef_.erase(refID);
					motionFrozenRootByRef_.erase(refID);
					colDisabledRootByRef_.erase(refID);
				}
			} else {
				ApplyMotionState(a_ref, nodes, snap, false);
			}

			if (!effective) {
				std::unique_lock lock(mutex_);
				virginTransformByRef_.erase(refID);
			}

			logger::info("[TransformOverrideEngine] Reverted Ref={} | moved={} scaleRebuild={} dynamicBodies={}",
				FormUtils::FormatHexFormID(refID),
				needRestoreMove,
				queuedScaleRebuild,
				snap.hasDynamicBody);
			return true;
		}

		// Record baseline transform once before any mutation so unsaved preview reverts always work.
		if (!virgin.valid) {
			VirginTransform vt;
			vt.valid = true;
			if (effective->hasOriginal) {
				vt.posX = effective->origPosX;
				vt.posY = effective->origPosY;
				vt.posZ = effective->origPosZ;
				vt.rotX = effective->origRotX;
				vt.rotY = effective->origRotY;
				vt.rotZ = effective->origRotZ;
				vt.scale = effective->origScale;
			} else {
				const auto  pos = a_ref->GetPosition();
				const auto  rot = a_ref->GetAngle();
				const float curSc = static_cast<float>(a_ref->GetReferenceRuntimeData().refScale) / 100.0f;
				vt.posX = pos.x;
				vt.posY = pos.y;
				vt.posZ = pos.z;
				vt.rotX = RE::rad_to_deg(rot.x);
				vt.rotY = RE::rad_to_deg(rot.y);
				vt.rotZ = RE::rad_to_deg(rot.z);
				vt.scale = curSc > 0.01f ? curSc : 1.0f;
			}
			std::unique_lock lock(mutex_);
			if (!virginTransformByRef_.contains(refID)) {
				virginTransformByRef_[refID] = vt;
			}
		}

		const float clampedScale = std::clamp(effective->scale, 0.05f, 10.0f);

		// Case 2: Live drag preview (60fps gizmo / ImGui slider drag) — NEVER call MoveHavok(true) or MoveTo_Impl
		if (a_isLiveDrag) {
			{
				std::unique_lock lock(mutex_);
				appliedRefs_.insert(refID);
				dragSuppressedColRefs_.insert(refID);
			}

			ApplyCollisionState(a_ref, root, nodes, snap, true, effective->disableCollision);
			ApplyMotionState(a_ref, nodes, snap, true);

			if (effective->hasTransform) {
				const RE::NiPoint3 pos{ effective->posX, effective->posY, effective->posZ };
				const RE::NiPoint3 rotRad{
					RE::deg_to_rad(effective->rotX),
					RE::deg_to_rad(effective->rotY),
					RE::deg_to_rad(effective->rotZ)
				};
				SetRefPosAndAngleDirect(a_ref, pos, rotRad);
				a_ref->GetReferenceRuntimeData().refScale =
					static_cast<std::uint16_t>(std::clamp(std::lround(clampedScale * 100.0f), 5L, 1000L));
				a_ref->Update3DPosition(true);

				if (std::fabs(root->local.scale - clampedScale) > 0.0005f) {
					root->local.scale = clampedScale;
					RE::NiUpdateData ud{};
					ud.flags = RE::NiUpdateData::Flag::kDirty;
					root->Update(ud);
				}
			}
			return true;
		}

		// Case 3: Commit / discrete apply (drag release, toggle button, Snap to Ground, Save, Load3D post-task, kPostLoadGame)
		bool wasDragging = false;
		{
			std::unique_lock lock(mutex_);
			appliedRefs_.insert(refID);
			wasDragging = dragSuppressedColRefs_.erase(refID) > 0;
		}

		const bool wantFrozen = effective->staticLock || effective->disableCollision;
		const bool needMove = effective->hasTransform && (wasDragging || !IsRefAtTransform(a_ref, *effective));
		const bool scaleChanged = effective->hasTransform && (std::fabs(snap.loadedRefScale - clampedScale) > 0.006f);

		if (needMove || scaleChanged) {
			// Restore collision layer cleanly before MoveTo_Impl so Havok broadphase removes the body via its original filter.
			ApplyCollisionState(a_ref, root, nodes, snap, false, effective->disableCollision);
			zeroDynamicVelocities(nodes, snap);

			const RE::NiPoint3 pos{ effective->posX, effective->posY, effective->posZ };
			const RE::NiPoint3 rotRad{
				RE::deg_to_rad(effective->rotX),
				RE::deg_to_rad(effective->rotY),
				RE::deg_to_rad(effective->rotZ)
			};
			a_ref->GetReferenceRuntimeData().refScale =
				static_cast<std::uint16_t>(std::clamp(std::lround(clampedScale * 100.0f), 5L, 1000L));

			{
				std::unique_lock lock(mutex_);
				inCommitRefs_.insert(refID);
			}
			MoveToClean(a_ref, pos, rotRad);
			{
				std::unique_lock lock(mutex_);
				inCommitRefs_.erase(refID);
			}

			if (auto* rootAfter = a_ref->Get3D(); rootAfter) {
				std::vector<RE::NiAVObject*> nodesAfter;
				CollectNonKryptonNodes(rootAfter, nodesAfter);
				auto snapAfter = EnsurePhysicsSnapshot(a_ref, rootAfter, nodesAfter);
				zeroDynamicVelocities(nodesAfter, snapAfter);
				ApplyMotionState(a_ref, nodesAfter, snapAfter, wantFrozen);
				ApplyCollisionState(a_ref, rootAfter, nodesAfter, snapAfter, effective->disableCollision, effective->disableCollision);

				bool queuedScaleRebuild = false;
				if (scaleChanged && reinterpret_cast<std::uintptr_t>(rootAfter) == snap.rootPtr) {
					{
						std::unique_lock lock(mutex_);
						origPhysicsByRef_[refID].loadedRefScale = clampedScale;
					}
					Reference3DRefresher::GetSingleton()->Request(a_ref->GetHandle(), "transform scale rebuild");
					queuedScaleRebuild = true;
				}
				logger::info("[TransformOverrideEngine] Committed Ref={} ('{}') | pos=({:.1f},{:.1f},{:.1f}) rot=({:.1f},{:.1f},{:.1f}) scale={:.2f} staticLock={} disableCol={} dynamic={} scaleRebuild={}",
					FormUtils::FormatHexFormID(refID),
					effective->displayName,
					pos.x, pos.y, pos.z,
					effective->rotX, effective->rotY, effective->rotZ,
					clampedScale,
					effective->staticLock,
					effective->disableCollision,
					snapAfter.hasDynamicBody,
					queuedScaleRebuild);
			} else {
				std::unique_lock lock(mutex_);
				origPhysicsByRef_.erase(refID);
				motionFrozenRootByRef_.erase(refID);
				colDisabledRootByRef_.erase(refID);
				if (effective->disableCollision) {
					collisionDisabledRefs_.insert(refID);
				} else {
					collisionDisabledRefs_.erase(refID);
				}
				logger::info("[TransformOverrideEngine] Committed Ref={} ('{}') | 3D queued for reload (scale={:.2f}, disableCol={})",
					FormUtils::FormatHexFormID(refID),
					effective->displayName,
					clampedScale,
					effective->disableCollision);
			}
		} else {
			ApplyMotionState(a_ref, nodes, snap, wantFrozen);
			ApplyCollisionState(a_ref, root, nodes, snap, effective->disableCollision, effective->disableCollision);
		}
		if (wantFrozen) {
			StartHold(refID);
		}
		return true;
	}

	void TransformOverrideEngine::StartHold(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		holds_[a_refID].until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
		hasHolds_.store(true, std::memory_order_relaxed);
	}

	void TransformOverrideEngine::TickHolds()
	{
		std::vector<std::pair<RE::FormID, Hold>> list;
		{
			std::shared_lock lock(mutex_);
			list.assign(holds_.begin(), holds_.end());
		}
		const auto now = std::chrono::steady_clock::now();
		for (auto& [id, hold] : list) {
			// True: done with this one.
			const auto look = [&]() {
				auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
				if (!ref || ref->IsDeleted() || ref->IsDisabled() || now > hold.until) {
					return true;
				}
				std::optional<TransformRule> rule;
				bool                         dragged = false;
				std::uintptr_t               offRoot = 0;
				{
					std::shared_lock lock(mutex_);
					rule = ResolveEffectiveLocked(ref);
					dragged = dragSuppressedColRefs_.contains(id);
					if (const auto it = colDisabledRootByRef_.find(id); it != colDisabledRootByRef_.end()) {
						offRoot = it->second;
					}
				}
				if (!rule || !rule->enabled || !(rule->staticLock || rule->disableCollision)) {
					return true;
				}
				auto* root = ref->Get3D();
				if (dragged || !root) {
					hold.since = {};
					return false;
				}
				std::vector<RE::NiAVObject*> nodes;
				CollectNonKryptonNodes(root, nodes);
				bool any = false, loose = false;
				for (auto* node : nodes) {
					auto* body = GetBhkRigidBody(node);
					auto* havok = GetHkpRigidBody(body);
					if (!havok) {
						continue;
					}
					if (!body->GetWorld1()) {  // not in the physics world yet
						hold.since = {};
						return false;
					}
					any = true;
					loose |= IsDynamicMotionType(havok->motion.type.get());
				}
				if (!any) {
					return false;
				}
				const bool wrong = loose || (rule->disableCollision && offRoot != reinterpret_cast<std::uintptr_t>(root)) ||
				                   (rule->hasTransform && !IsRefAtTransform(ref, *rule));
				if (!wrong) {
					if (hold.since == std::chrono::steady_clock::time_point{}) {
						hold.since = now;
					}
					return now - hold.since > std::chrono::seconds(2);
				}
				hold.since = {};
				if (++hold.corrections > 5) {
					logger::warn("[TransformOverrideEngine] {:08X} ('{}') does not stay as its rule wants it.", id, rule->displayName);
					return true;
				}
				const auto z = ref->GetPosition().z;
				if (loose) {
					// The game made the body anew or freed it: what is noted about it no longer counts.
					EnsurePhysicsSnapshot(ref, root, nodes);
					std::unique_lock lock(mutex_);
					motionFrozenRootByRef_.erase(id);
				}
				ApplyToRef(ref, false);
				logger::info("[TransformOverrideEngine] {:08X} ('{}') held again: it was {}, z {:.1f}, wanted {:.1f}.", id, rule->displayName,
					loose ? "loose" : "out of place", z, rule->hasTransform ? rule->posZ : z);
				return false;
			};
			const bool       done = look();
			std::unique_lock lock(mutex_);
			if (done) {
				holds_.erase(id);
			} else if (const auto it = holds_.find(id); it != holds_.end()) {
				it->second = hold;
			}
		}
		std::unique_lock lock(mutex_);
		hasHolds_.store(!holds_.empty(), std::memory_order_relaxed);
	}

	bool TransformOverrideEngine::ApplyToHandle(RE::ObjectRefHandle a_handle, bool a_isLiveDrag)
	{
		auto  ptr = a_handle.get();
		auto* ref = ptr.get();
		return ref ? ApplyToRef(ref, a_isLiveDrag) : false;
	}

	void TransformOverrideEngine::RefreshAllLoaded()
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes) {
			return;
		}
		std::size_t applied = 0;
		tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (a_ref && a_ref->Get3D() && ApplyToRef(a_ref, false)) {
				++applied;
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		if (applied > 0) {
			logger::info("[TransformOverrideEngine] RefreshAllLoaded: updated {} ref(s).", applied);
		}
	}

	void TransformOverrideEngine::ClearRuntimeState()
	{
		std::unique_lock lock(mutex_);
		virginTransformByRef_.clear();
		origPhysicsByRef_.clear();
		motionFrozenRootByRef_.clear();
		colDisabledRootByRef_.clear();
		appliedRefs_.clear();
		collisionDisabledRefs_.clear();
		dragSuppressedColRefs_.clear();
		inCommitRefs_.clear();
		holds_.clear();
		hasHolds_.store(false, std::memory_order_relaxed);
	}

	void TransformOverrideEngine::SetPreviewRule(RE::FormID a_refID, const TransformRule& a_rule)
	{
		if (a_refID == 0) {
			return;
		}
		std::unique_lock lock(mutex_);
		previewByRef_[a_refID] = a_rule;
		RecomputeFastPathLocked();
	}

	void TransformOverrideEngine::ClearPreviewRule(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		previewByRef_.erase(a_refID);
		RecomputeFastPathLocked();
	}

	void TransformOverrideEngine::ClearAllPreviews()
	{
		std::unique_lock lock(mutex_);
		previewByRef_.clear();
		RecomputeFastPathLocked();
	}

	std::optional<TransformRule> TransformOverrideEngine::GetPreviewRule(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = previewByRef_.find(a_refID); it != previewByRef_.end()) {
			return it->second;
		}
		return std::nullopt;
	}

	bool TransformOverrideEngine::SaveRecord(const TransformRule& a_rule, std::string& a_outMessage)
	{
		TransformRule norm = a_rule;
		norm.refSpec = NormalizeSpecKey(norm.refSpec);
		if (norm.refSpec.empty()) {
			a_outMessage = "Cannot save transform: dynamic or invalid reference FormSpec.";
			return false;
		}
		if (norm.refFormID == 0) {
			norm.refFormID = FormUtils::ResolveFormSpec(norm.refSpec);
		}
		if (!norm.HasAnyEffect()) {
			// Nothing in it and nothing saved before: there is nothing to remove either.
			if (!FindPersistentRecord(norm.refSpec)) {
				a_outMessage = "Nothing to save: the list is empty and there is no saved rule.";
				logger::info("[Save] {} ({})", a_outMessage, norm.refSpec);
				return true;
			}
			return RemoveRecord(norm.refSpec, a_outMessage);
		}

		{
			std::unique_lock lock(mutex_);
			byRefKey_[norm.refSpec] = norm;
			RecomputeFastPathLocked();
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Saved transform{}{} for '{}' to {}",
			norm.staticLock ? " + Static Lock" : "",
			norm.disableCollision ? " + No Collision" : "",
			norm.refSpec,
			FormUtils::PathToUtf8(GetConfigFilePath()));
		logger::info("[TransformOverrideEngine] {}", a_outMessage);
		Building::PlacementStore::GetSingleton()->ClaimEdit(norm.refSpec, false);
		return true;
	}

	bool TransformOverrideEngine::HandOver(std::string_view a_refSpec)
	{
		const std::string            key = NormalizeSpecKey(a_refSpec);
		std::optional<TransformRule> old;
		{
			std::unique_lock lock(mutex_);
			const auto       it = byRefKey_.find(key);
			if (it == byRefKey_.end() || it->second.staticLock || it->second.disableCollision) {
				return false;
			}
			old = it->second;
			byRefKey_.erase(it);
			RecomputeFastPathLocked();
		}
		std::string msg;
		if (!SaveConfig(msg)) {
			logger::error("[TransformOverrideEngine] {} stays: {}", key, msg);
			std::unique_lock lock(mutex_);
			byRefKey_[key] = *old;
			RecomputeFastPathLocked();
			return false;
		}
		std::unique_lock lock(mutex_);
		virginTransformByRef_.erase(old->refFormID != 0 ? old->refFormID : FormUtils::ResolveFormSpec(key));
		return true;
	}

	void TransformOverrideEngine::SetModRules(std::vector<TransformRule> a_rules)
	{
		std::unique_lock lock(mutex_);
		modByRefKey_.clear();
		for (auto& r : a_rules) {
			if (auto key = NormalizeSpecKey(r.refSpec); !key.empty()) {
				r.refSpec = key;
				modByRefKey_[std::move(key)] = std::move(r);
			}
		}
		RecomputeFastPathLocked();
	}

	bool TransformOverrideEngine::RemoveRecord(std::string_view a_refSpec, std::string& a_outMessage)
	{
		const std::string normSpec = NormalizeSpecKey(a_refSpec);
		std::optional<TransformRule> oldRule;
		{
			std::unique_lock lock(mutex_);
			if (auto it = byRefKey_.find(normSpec); it != byRefKey_.end()) {
				oldRule = it->second;
				byRefKey_.erase(it);
			}
			RecomputeFastPathLocked();
		}
		if (!oldRule) {
			a_outMessage = std::format("No saved transform rule for '{}'.", normSpec);
			return false;
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		Building::PlacementStore::GetSingleton()->ClaimEdit(normSpec, true);

		const RE::FormID id = oldRule->refFormID != 0 ? oldRule->refFormID : FormUtils::ResolveFormSpec(normSpec);
		if (id != 0) {
			if (oldRule->hasOriginal) {
				std::unique_lock lock(mutex_);
				if (!virginTransformByRef_.contains(id)) {
					VirginTransform vt;
					vt.valid = true;
					vt.posX = oldRule->origPosX;
					vt.posY = oldRule->origPosY;
					vt.posZ = oldRule->origPosZ;
					vt.rotX = oldRule->origRotX;
					vt.rotY = oldRule->origRotY;
					vt.rotZ = oldRule->origRotZ;
					vt.scale = oldRule->origScale;
					virginTransformByRef_[id] = vt;
				}
			}
			if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); ref) {
				ApplyToRef(ref, false);
			}
		}

		a_outMessage = std::format("Removed transform rule for '{}'.", normSpec);
		return true;
	}

	std::optional<TransformRule> TransformOverrideEngine::FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const
	{
		std::shared_lock lock(mutex_);
		return ResolveEffectiveLocked(a_ref, false);
	}

	std::optional<TransformRule> TransformOverrideEngine::FindPersistentRecord(std::string_view a_refSpec) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = byRefKey_.find(NormalizeSpecKey(a_refSpec)); it != byRefKey_.end()) {
			return it->second;
		}
		return std::nullopt;
	}

	std::vector<TransformRule> TransformOverrideEngine::GetAllRecords() const
	{
		std::vector<TransformRule> out;
		{
			std::shared_lock lock(mutex_);
			out.reserve(byRefKey_.size());
			for (const auto& [k, r] : byRefKey_) {
				out.push_back(r);
			}
		}
		std::ranges::sort(out, [](const TransformRule& a, const TransformRule& b) {
			return a.refSpec < b.refSpec;
		});
		return out;
	}

	std::size_t TransformOverrideEngine::GetPersistentCount() const
	{
		std::shared_lock lock(mutex_);
		return byRefKey_.size();
	}

	namespace
	{
		HeldRules g_heldRules;
	}

	bool TransformOverrideEngine::LoadConfig()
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
			if (!j.is_object() || !j.contains("transforms") || !j["transforms"].is_array()) {
				ifs.close();
				QuarantineBrokenConfig(path, "unexpected layout");
				return false;
			}
			std::unordered_map<std::string, TransformRule> newRef;
			std::size_t                                    loaded = 0;

			g_heldRules.Clear();
			for (const auto& item : j["transforms"]) {
				if (!item.is_object()) {
					continue;
				}
				auto rec = ParseTransformJson(item);
				if (rec.refSpec.empty() || rec.refFormID == 0) {
					if (!rec.refSpec.empty()) {
						g_heldRules.Add(item.dump());
					}
					continue;
				}
				newRef[rec.refSpec] = std::move(rec);
				++loaded;
			}

			{
				std::unique_lock lock(mutex_);
				byRefKey_ = std::move(newRef);
				RecomputeFastPathLocked();
			}
			logger::info("[TransformOverrideEngine] Loaded '{}': {} transform rule(s).", FormUtils::PathToUtf8(path), loaded);
			if (const auto held = g_heldRules.Count(); held > 0) {
				logger::warn("[TransformOverrideEngine] {} rule(s) kept on hold: their plugin is not loaded. They stay in the file and apply again once it is.", held);
			}
			return true;
		} catch (const std::exception& e) {
			logger::error("[TransformOverrideEngine] Parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
			ifs.close();
			QuarantineBrokenConfig(path, e.what());
			return false;
		}
	}

	bool TransformOverrideEngine::SaveConfig(std::string& a_outMessage)
	{
		const auto     all = GetAllRecords();
		nlohmann::json root;
		root["version"] = 1;
		root["transforms"] = nlohmann::json::array();

		for (const auto& rec : all) {
			root["transforms"].push_back(SerializeTransformJson(rec));
		}

		for (const auto& held : g_heldRules.Snapshot()) {
			try {
				root["transforms"].push_back(nlohmann::json::parse(held));
			} catch (...) {
			}
		}

		return WriteTextAtomicWithBackup(
			GetConfigFilePath(),
			GetKryptonBackupDir(),
			"Krypton_Transforms",
			root.dump(2),
			a_outMessage);
	}
}
