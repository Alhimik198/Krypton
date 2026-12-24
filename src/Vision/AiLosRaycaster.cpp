#include "Vision/AiLosRaycaster.h"
#include "Vision/RefMetrics.h"
#include "Utils/FormUtils.h"

namespace Krypton::Vision
{
	namespace
	{
		bool IsBlockingLosLayer(RE::COL_LAYER a_layer) noexcept
		{
			switch (a_layer) {
			case RE::COL_LAYER::kUnidentified:
			case RE::COL_LAYER::kStatic:
			case RE::COL_LAYER::kAnimStatic:
			case RE::COL_LAYER::kTrees:
			case RE::COL_LAYER::kProps:
			case RE::COL_LAYER::kTerrain:
			case RE::COL_LAYER::kTrap:
			case RE::COL_LAYER::kGround:
			case RE::COL_LAYER::kPortal:
			case RE::COL_LAYER::kDebrisLarge:
			case RE::COL_LAYER::kLOS:
				return true;
			default:
				return false;
			}
		}

		RE::NiAVObject* NiAVObjectFromCdBody(const RE::hkpCdBody* a_body)
		{
			using Fn = RE::NiAVObject* (*)(const RE::hkpCdBody*);
			static REL::Relocation<Fn> fn{ RELOCATION_ID(76160, 77988) };
			return a_body ? fn(a_body) : nullptr;
		}

		RE::TESObjectREFR* ResolveRefCheckingEndpoints(
			RE::NiAVObject*       a_av,
			const RE::NiAVObject* a_npc3D,
			const RE::NiAVObject* a_player3D,
			const RE::Actor*      a_npc,
			const RE::Actor*      a_player,
			bool&                 a_outSkipHit)
		{
			a_outSkipHit = false;
			for (auto* cur = a_av; cur != nullptr; cur = cur->parent) {
				if ((a_npc3D && cur == a_npc3D) || (a_player3D && cur == a_player3D)) {
					a_outSkipHit = true;
					return nullptr;
				}
				if (auto* ref = cur->GetUserData(); ref) {
					if (ref == a_npc || ref == a_player || ref->IsPlayerRef() || ref->IsDisabled() || ref->IsDeleted()) {
						a_outSkipHit = true;
						return nullptr;
					}
					return ref;
				}
			}
			return nullptr;
		}

		class LosRayCollector
		{
		public:
			LosRayCollector(
				const RE::NiAVObject* a_npc3D,
				const RE::NiAVObject* a_player3D,
				const RE::Actor*      a_npc,
				const RE::Actor*      a_player) noexcept :
				npc3D_(a_npc3D),
				player3D_(a_player3D),
				npc_(a_npc),
				player_(a_player)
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

				const auto* collidable = static_cast<const RE::hkpCollidable*>(root);
				const auto  layer = collidable->broadPhaseHandle.collisionFilterInfo.GetCollisionLayer();
				if (!IsBlockingLosLayer(layer)) {
					return;
				}

				if (a_hitInfo.hitFraction >= earlyOutHitFraction_) {
					return;
				}

				auto* av = NiAVObjectFromCdBody(root);
				bool  skipHit = false;
				auto* ref = av ? ResolveRefCheckingEndpoints(av, npc3D_, player3D_, npc_, player_, skipHit) : nullptr;
				if (skipHit) {
					return;
				}

				earlyOutHitFraction_ = a_hitInfo.hitFraction;
				bestFraction_ = a_hitInfo.hitFraction;
				bestLayer_ = layer;
				bestRef_ = ref;
				hasHit_ = true;
			}

			virtual ~LosRayCollector() = default;

			bool                 HasHit() const noexcept { return hasHit_; }
			float                BestFraction() const noexcept { return bestFraction_; }
			RE::COL_LAYER        BestLayer() const noexcept { return bestLayer_; }
			RE::TESObjectREFR*   BestRef() const noexcept { return bestRef_; }

		private:
			float                        earlyOutHitFraction_{ 1.0f };
			std::uint32_t                pad0C_{ 0 };
			RE::hkpWorldRayCastOutput    rayHit_{};
			const RE::NiAVObject*        npc3D_{ nullptr };
			const RE::NiAVObject*        player3D_{ nullptr };
			const RE::Actor*             npc_{ nullptr };
			const RE::Actor*             player_{ nullptr };
			bool                         hasHit_{ false };
			float                        bestFraction_{ 1.0f };
			RE::COL_LAYER                bestLayer_{ RE::COL_LAYER::kUnidentified };
			RE::TESObjectREFR*           bestRef_{ nullptr };
		};
	}

	RE::NiPoint3 ComputePlayerLosTargetPos(const RE::PlayerCharacter* a_player)
	{
		if (!a_player) {
			return {};
		}
		if (auto* root3D = a_player->Get3D(); root3D) {
			if (auto* head = root3D->GetObjectByName("NPC Head [Head]"); head) {
				return { head->world.translate.x, head->world.translate.y, head->world.translate.z + 6.0f };
			}
		}
		const auto pos = a_player->GetPosition();
		return { pos.x, pos.y, pos.z + (a_player->IsSneaking() ? 78.0f : 115.0f) };
	}

	AiLosResult CastNpcToPlayerLos(
		RE::Actor*                 a_npc,
		const RE::NiPoint3&        a_npcEye,
		const RE::PlayerCharacter* a_player,
		const RE::NiPoint3&        a_playerEye)
	{
		AiLosResult out;
		out.targetPos[0] = a_playerEye.x;
		out.targetPos[1] = a_playerEye.y;
		out.targetPos[2] = a_playerEye.z;

		if (!a_npc || !a_player || !a_player->parentCell) {
			return out;
		}
		auto* physicsWorld = a_player->parentCell->GetbhkWorld();
		if (!physicsWorld) {
			return out;
		}

		const float totalDist = a_npcEye.GetDistance(a_playerEye);
		if (totalDist < 4.0f) {
			out.valid = true;
			out.hitDistance = totalDist;
			return out;
		}

		const RE::NiAVObject* npc3D = a_npc->Get3D();
		const RE::NiAVObject* player3D = (a_player->loadedData && a_player->loadedData->data3D) ?
		                                     a_player->loadedData->data3D.get() :
		                                     a_player->Get3D();

		const float    havokScale = RE::bhkWorld::GetWorldScale();
		RE::bhkPickData pickData;
		pickData.rayInput.from = a_npcEye * havokScale;
		pickData.rayInput.to = a_playerEye * havokScale;

		LosRayCollector collector(npc3D, player3D, a_npc, a_player);
		pickData.closestRayHitCollector = reinterpret_cast<RE::hkpClosestRayHitCollector*>(&collector);
		physicsWorld->PickObject(pickData);

		out.valid = true;
		if (collector.HasHit() && collector.BestFraction() < 0.999f) {
			const float frac = std::clamp(collector.BestFraction(), 0.0f, 1.0f);
			const RE::NiPoint3 hitPt = a_npcEye + (a_playerEye - a_npcEye) * frac;
			out.blocked = true;
			out.hitPos[0] = hitPt.x;
			out.hitPos[1] = hitPt.y;
			out.hitPos[2] = hitPt.z;
			out.hitDistance = totalDist * frac;
			out.obstacleLayer = RefMetrics::GetCollisionLayerName(static_cast<std::uint8_t>(collector.BestLayer()));

			if (auto* ref = collector.BestRef(); ref) {
				out.obstacleFormID = ref->GetFormID();
				out.obstacleName = FormUtils::GetDisplayName(ref);
			} else if (collector.BestLayer() == RE::COL_LAYER::kTerrain || collector.BestLayer() == RE::COL_LAYER::kGround) {
				out.obstacleName = "Terrain";
			} else {
				out.obstacleName = out.obstacleLayer;
			}
		} else {
			out.blocked = false;
			out.hitDistance = totalDist;
		}
		return out;
	}
}
