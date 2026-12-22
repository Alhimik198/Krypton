#include "Building/SurfaceRay.h"

#include <RE/H/hkpAllRayHitCollector.h>

namespace Krypton::Building
{
	namespace
	{
		// Volumes nobody sees: resting an object on them would leave it hanging in the air.
		bool IsUnseenLayer(RE::COL_LAYER a_layer)
		{
			using L = RE::COL_LAYER;
			switch (a_layer) {
			case L::kTrigger:
			case L::kNonCollidable:
			case L::kCloudTrap:
			case L::kPortal:
			case L::kAcousticSpace:
			case L::kActorZone:
			case L::kProjectileZone:
			case L::kGasTrap:
			case L::kInvisibleWall:
			case L::kAvoidBox:
			case L::kCollisionBox:
			case L::kCameraSphere:
			case L::kDoorDetection:
			case L::kSpellExplosion:
				return true;
			default:
				return false;
			}
		}

		bool IsActorLayer(RE::COL_LAYER a_layer)
		{
			return a_layer == RE::COL_LAYER::kBiped || a_layer == RE::COL_LAYER::kCharController || a_layer == RE::COL_LAYER::kDeadBip ||
			       a_layer == RE::COL_LAYER::kBipedNoCC;
		}
	}

	SurfaceHit CastSurfaceRay(const RE::NiPoint3& a_origin, const RE::NiPoint3& a_dir, float a_maxDist, RE::FormID a_ignoreRef,
		float a_minDist)
	{
		SurfaceHit out;
		auto*      player = RE::PlayerCharacter::GetSingleton();
		auto*      cell = player ? player->GetParentCell() : nullptr;
		auto*      world = cell ? cell->GetbhkWorld() : nullptr;
		if (!world || a_maxDist <= 0.0f) {
			return out;
		}

		const float     scale = RE::bhkWorld::GetWorldScale();
		RE::bhkPickData pick{};
		pick.rayInput.from = a_origin * scale;
		pick.rayInput.to = (a_origin + a_dir * a_maxDist) * scale;
		pick.rayInput.enableShapeCollectionFilter = false;
		RE::CFilter filter{};
		player->GetCollisionFilterInfo(filter);  // keeps the player's system group: the ray ignores the player
		filter.SetCollisionLayer(RE::COL_LAYER::kProjectile);
		pick.rayInput.filterInfo = filter;

		RE::hkpAllRayHitCollector collector{};
		pick.allRayHitCollector = &collector;
		world->PickObject(pick);

		float best = std::numeric_limits<float>::max();
		for (const auto& h : collector.hits) {
			if (!h.HasHit() || h.hitFraction >= best || h.hitFraction * a_maxDist < a_minDist) {
				continue;
			}
			if (const auto layer = h.rootCollidable->GetCollisionLayer(); IsActorLayer(layer) || IsUnseenLayer(layer)) {
				continue;
			}
			auto* ref = RE::TESHavokUtilities::FindCollidableRef(*h.rootCollidable);
			if (ref && (ref->IsActor() || (a_ignoreRef != 0 && ref->GetFormID() == a_ignoreRef))) {
				continue;
			}
			best = h.hitFraction;
			alignas(16) float n[4];
			_mm_store_ps(n, h.normal.quad);
			out.hit = true;
			out.distance = a_maxDist * h.hitFraction;
			out.pos = a_origin + a_dir * out.distance;
			out.normal = { n[0], n[1], n[2] };
			out.ref = ref;
		}
		if (out.hit) {
			const float len = out.normal.Length();
			out.normal = len > 1e-4f ? out.normal / len : RE::NiPoint3{ 0.0f, 0.0f, 1.0f };
			if (out.normal.Dot(a_dir) > 0.0f) {
				out.normal = -out.normal;  // face the camera
			}
		}
		return out;
	}
}
