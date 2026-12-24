#include "Vision/RefMetrics.h"
#include "UI/Localization.h"

#include <RE/E/ExtraLight.h>
#include <RE/E/ExtraLightData.h>
#include <RE/E/ExtraRadius.h>
#include <RE/G/GameSettingCollection.h>
#include <RE/H/HighProcessData.h>
#include <RE/I/InventoryChanges.h>
#include <RE/I/InventoryEntryData.h>
#include <RE/N/NiLight.h>
#include <RE/T/TESObjectLIGH.h>

namespace Krypton::Vision
{
	void RefMetrics::ResolveLightMetrics(
		const RE::TESObjectREFR* a_ref,
		const RE::TESObjectLIGH* a_lb,
		float&                   a_outRadius,
		RE::NiPoint3&            a_outPos,
		bool&                    a_outCustomPos)
	{
		a_outRadius = 0.0f;
		a_outCustomPos = false;
		if (!a_ref) {
			return;
		}
		a_outPos = a_ref->GetPosition();

		if (const auto* el = a_ref->extraList.GetByType<RE::ExtraLight>(); el && el->lightData && el->lightData->light) {
			const auto* niLight = el->lightData->light.get();
			const auto& lrd = niLight->GetLightRuntimeData();
			if (lrd.radius.x > 1.0f) {
				a_outRadius = lrd.radius.x;
			}
			if (niLight->world.translate.Length() > 0.1f) {
				a_outPos = niLight->world.translate;
				a_outCustomPos = true;
			}
		}

		if (a_outRadius <= 1.0f && a_lb) {
			float r = static_cast<float>(a_lb->data.radius);
			if (const auto* er = a_ref->extraList.GetByType<RE::ExtraRadius>(); er) {
				r = std::max(1.0f, r + er->radius);
			}
			a_outRadius = r * std::max(a_ref->GetScale(), 0.05f);
		}
	}

	AiDetectionContext RefMetrics::CaptureAiDetectionContext()
	{
		AiDetectionContext ctx{};

		if (auto* gmst = RE::GameSettingCollection::GetSingleton(); gmst) {
			auto readFloat = [&](const char* a_name, float a_default) -> float {
				if (const auto* s = gmst->GetSetting(a_name); s && s->GetType() == RE::Setting::Type::kFloat) {
					return s->GetFloat();
				}
				return a_default;
			};
			ctx.sneakMaxDist = std::clamp(readFloat("fSneakMaxDistance", 2500.0f), 250.0f, 8192.0f);
			ctx.sneakExtDistMult = std::clamp(readFloat("fSneakExteriorDistanceMult", 2.1f), 0.1f, 5.0f);
			const float rawCone = readFloat("fDetectionViewCone", 190.0f);
			ctx.viewConeDeg = (rawCone <= 3.2f) ? (rawCone * (180.0f / 3.14159265f)) : rawCone;
			ctx.viewConeDeg = std::clamp(ctx.viewConeDeg, 15.0f, 355.0f);
			ctx.distExp = std::clamp(readFloat("fSneakDistanceAttenuationExponent", 2.0f), 0.25f, 6.0f);
			ctx.sneakBaseValue = readFloat("fSneakBaseValue", -35.0f);
			ctx.sneakSkillMult = readFloat("fSneakSkillMult", 0.5f);
			ctx.lightMult = std::max(0.0f, readFloat("fSneakLightMult", 0.33f));
			ctx.lightExtMult = std::max(0.0f, readFloat("fSneakLightExteriorMult", 1.0f));
			ctx.lightMoveMult = std::max(0.0f, readFloat("fSneakLightMoveMult", 0.01f));
			ctx.lightRunMult = std::max(0.0f, readFloat("fSneakLightRunMult", 0.2f));
			ctx.soundsMult = std::max(0.0f, readFloat("fSneakSoundsMult", 1.0f));
			ctx.soundLosMult = std::clamp(readFloat("fSneakSoundLosMult", 0.3f), 0.0f, 2.0f);
			ctx.equipWeightBase = std::max(0.0f, readFloat("fSneakEquippedWeightBase", 12.0f));
			ctx.equipWeightMult = std::max(0.0f, readFloat("fSneakEquippedWeightMult", 0.5f));
			ctx.runningMult = std::max(0.0f, readFloat("fSneakRunningMult", 2.0f));
		}

		if (auto* player = RE::PlayerCharacter::GetSingleton(); player) {
			ctx.playerSneaking = player->IsSneaking();
			ctx.playerRunning = player->IsRunning();
			ctx.playerAttacking = player->IsAttacking();
			ctx.playerCasting = (player->WhoIsCasting() != 0);
			if (const auto* st = player->AsActorState(); st) {
				ctx.playerSprinting = st->IsSprinting() || static_cast<bool>(st->actorState1.sprinting);
				ctx.playerMoving = (st->actorState1.movingBack || st->actorState1.movingForward ||
				                    st->actorState1.movingLeft || st->actorState1.movingRight ||
				                    st->actorState1.walking || st->actorState1.running || st->actorState1.sprinting);
			}
			if (auto* av = player->AsActorValueOwner(); av) {
				ctx.playerSneak = av->GetActorValue(RE::ActorValue::kSneak);
				ctx.playerInvis = av->GetActorValue(RE::ActorValue::kInvisibility) > 0.0f;
				ctx.playerMuffleMult = std::clamp(av->GetActorValue(RE::ActorValue::kMovementNoiseMult), 0.0f, 3.0f);
			}
			const auto* proc = player->GetActorRuntimeData().currentProcess;
			if (proc && proc->high) {
				ctx.playerLight = std::clamp(proc->high->lightLevel, 0.0f, 300.0f);
			}
			float wornW = 0.0f;
			if (auto* inv = player->GetInventoryChanges(true); inv && inv->entryList) {
				for (const auto* entry : *inv->entryList) {
					if (entry && entry->object && entry->countDelta > 0 && entry->object->IsArmor() && entry->IsWorn()) {
						wornW += std::max(0.0f, entry->object->GetWeight());
					}
				}
			}
			ctx.playerWornWeight = wornW;
		}
		return ctx;
	}
	AiDetectionMetrics RefMetrics::ComputeActorDetection(RE::Actor* a_actor, const AiDetectionContext& a_ctx)
	{
		AiDetectionMetrics m{};
		m.visionConeDeg = a_ctx.viewConeDeg;
		m.halfFovRad = std::clamp(a_ctx.viewConeDeg * 0.5f * (3.14159265f / 180.0f), 0.15f, 3.05f);
		m.playerSneakSkill = a_ctx.playerSneak;
		m.playerLightLevel = a_ctx.playerLight;
		m.playerMuffleMult = a_ctx.playerMuffleMult;
		m.playerInvisible = a_ctx.playerInvis;

		if (!a_actor) {
			return m;
		}

		const auto* cell = a_actor->GetParentCell();
		const bool  isInterior = cell && cell->IsInteriorCell();
		m.visionMaxRange = std::clamp(a_ctx.sneakMaxDist * (isInterior ? 1.0f : a_ctx.sneakExtDistMult), 250.0f, 8192.0f);

		float blindness = 0.0f;
		if (auto* av = a_actor->AsActorValueOwner(); av) {
			m.npcSneakSkill = av->GetActorValue(RE::ActorValue::kSneak);
			blindness = std::clamp(av->GetActorValue(RE::ActorValue::kBlindness), 0.0f, 100.0f);
		}
		m.npcBlind = (blindness >= 100.0f);

		const float bodyYaw = a_actor->GetAngleZ();
		m.gazeYawRad = bodyYaw;
		const auto* proc = a_actor->GetActorRuntimeData().currentProcess;
		if (proc && proc->high) {
			const auto* hi = proc->high;
			m.npcDetectionMod = hi->detectionModifier;
			m.npcDetectAlert = hi->detectAlert;

			using HT = RE::HighProcessData::HEAD_TRACK_TYPE;
			constexpr std::array<HT, 6> kTrackOrder{
				HT::kCombat, HT::kDialogue, HT::kAction, HT::kProcedure, HT::kScript, HT::kDefault
			};
			const auto actorPos = a_actor->GetPosition();
			for (const auto slot : kTrackOrder) {
				const auto idx = static_cast<std::size_t>(slot);
				if (!hi->headTracked[idx]) continue;
				if (const auto tgt = hi->headTrackTarget[idx].get(); tgt && !tgt->IsDeleted()) {
					const auto  tp = tgt->GetPosition();
					const float dx = tp.x - actorPos.x;
					const float dy = tp.y - actorPos.y;
					if (dx * dx + dy * dy > 4.0f) {
						const float     tgtYaw = std::atan2(dx, dy);
						float           diff = tgtYaw - bodyYaw;
						constexpr float kPi = 3.14159265f;
						while (diff > kPi) diff -= 2.0f * kPi;
						while (diff < -kPi) diff += 2.0f * kPi;
						if (std::abs(diff) <= 75.0f * (kPi / 180.0f)) {
							m.gazeYawRad = tgtYaw;
						}
						break;
					}
				}
			}
		}

		const float baseThreshold = -(a_ctx.sneakBaseValue + m.npcDetectionMod +
		                              a_ctx.sneakSkillMult * (m.npcSneakSkill - a_ctx.playerSneak));

		auto solveRange = [&](float a_factor, float a_threshold) -> float {
			if (a_factor <= 0.01f) {
				return 0.0f;
			}
			if (a_threshold <= 0.0f) {
				return m.visionMaxRange;
			}
			if (a_factor <= a_threshold) {
				return 0.0f;
			}
			const float ratio = std::clamp(a_threshold / a_factor, 0.0f, 1.0f);
			return std::clamp(m.visionMaxRange * (1.0f - std::pow(ratio, 1.0f / a_ctx.distExp)), 0.0f, m.visionMaxRange);
		};

		// 1. Visual detection range
		const float blindMult = 1.0f - (blindness * 0.01f);
		if (a_ctx.playerInvis || m.npcBlind) {
			m.visionEffectiveRange = 0.0f;
		} else if (!a_ctx.playerSneaking) {
			m.visionEffectiveRange = m.visionMaxRange * blindMult;
		} else {
			const float lMult = a_ctx.lightMult * (isInterior ? 1.0f : a_ctx.lightExtMult) +
			                    (a_ctx.playerRunning ? a_ctx.lightRunMult : (a_ctx.playerMoving ? a_ctx.lightMoveMult : 0.0f));
			const float visFactor = a_ctx.playerLight * lMult * blindMult;
			m.visionEffectiveRange = solveRange(visFactor, baseThreshold);
		}

		// 2. Hearing radius (360-degree acoustic propagation: live state + always-visible baseline sensitivity)
		const float armorNoise = a_ctx.equipWeightBase + a_ctx.equipWeightMult * a_ctx.playerWornWeight;
		float       moveNoise = 0.0f;
		if (a_ctx.playerMoving) {
			const float speedMult = a_ctx.playerSprinting
			                            ? (a_ctx.runningMult * 1.65f)
			                            : (a_ctx.playerRunning ? a_ctx.runningMult : 1.0f);
			moveNoise = armorNoise * speedMult * a_ctx.playerMuffleMult;
		} else {
			// Motionless character generates minimal passive equipment noise
			moveNoise = armorNoise * (a_ctx.playerSneaking ? 0.10f : 0.25f) * a_ctx.playerMuffleMult;
		}
		if (a_ctx.playerAttacking) {
			moveNoise += 42.0f;
		}
		if (a_ctx.playerCasting) {
			moveNoise += 32.0f;
		}
		const float soundFactorLos = a_ctx.soundsMult * moveNoise;
		const float soundFactorNoLos = soundFactorLos * a_ctx.soundLosMult;
		m.playerNoiseLevel = soundFactorLos;

		const float hearThresh = a_ctx.playerSneaking ? baseThreshold : std::max(0.0f, -a_ctx.sneakBaseValue - m.npcDetectionMod);
		m.hearingRange = solveRange(soundFactorLos, hearThresh);
		m.hearingRangeNoLos = solveRange(soundFactorNoLos, hearThresh);

		const float refNoise = std::max(armorNoise * a_ctx.runningMult, 48.0f);
		const float refFactor = a_ctx.soundsMult * refNoise;
		float       baseHear = solveRange(refFactor, hearThresh);
		if (baseHear < 140.0f) {
			const float floorR = std::clamp(
				220.0f + (m.npcSneakSkill - a_ctx.playerSneak) * 1.5f + m.npcDetectionMod * 3.0f,
				110.0f, 450.0f);
			baseHear = std::max(baseHear, floorR);
		}
		m.hearingBaselineRange = baseHear;
		return m;
	}

	std::string RefMetrics::GetCollisionLayerName(std::uint8_t a_layer)
	{
		switch (static_cast<RE::COL_LAYER>(a_layer)) {
		case RE::COL_LAYER::kUnidentified: return "Unidentified";
		case RE::COL_LAYER::kStatic: return "Static";
		case RE::COL_LAYER::kAnimStatic: return "AnimStatic";
		case RE::COL_LAYER::kTransparent: return "Transparent";
		case RE::COL_LAYER::kClutter: return "Clutter";
		case RE::COL_LAYER::kWeapon: return "Weapon";
		case RE::COL_LAYER::kProjectile: return "Projectile";
		case RE::COL_LAYER::kSpell: return "Spell";
		case RE::COL_LAYER::kBiped: return "Biped";
		case RE::COL_LAYER::kTrees: return "Trees";
		case RE::COL_LAYER::kProps: return "Props";
		case RE::COL_LAYER::kWater: return "Water";
		case RE::COL_LAYER::kTrigger: return "Trigger";
		case RE::COL_LAYER::kTerrain: return "Terrain";
		case RE::COL_LAYER::kTrap: return "Trap";
		case RE::COL_LAYER::kNonCollidable: return "NonCollidable";
		case RE::COL_LAYER::kCloudTrap: return "CloudTrap";
		case RE::COL_LAYER::kGround: return "Ground";
		case RE::COL_LAYER::kPortal: return "Portal";
		case RE::COL_LAYER::kDebrisSmall: return "DebrisSmall";
		case RE::COL_LAYER::kDebrisLarge: return "DebrisLarge";
		case RE::COL_LAYER::kAcousticSpace: return "AcousticSpace";
		case RE::COL_LAYER::kActorZone: return "ActorZone";
		case RE::COL_LAYER::kProjectileZone: return "ProjectileZone";
		case RE::COL_LAYER::kGasTrap: return "GasTrap";
		case RE::COL_LAYER::kShellCasting: return "ShellCasting";
		case RE::COL_LAYER::kTransparentSmall: return "TransparentSmall";
		case RE::COL_LAYER::kInvisibleWall: return "InvisibleWall";
		case RE::COL_LAYER::kTransparentSmallAnim: return "TranspSmallAnim";
		case RE::COL_LAYER::kWard: return "Ward";
		case RE::COL_LAYER::kCharController: return "CharController";
		case RE::COL_LAYER::kStairHelper: return "StairHelper";
		case RE::COL_LAYER::kDeadBip: return "DeadBip";
		case RE::COL_LAYER::kBipedNoCC: return "BipedNoCC";
		case RE::COL_LAYER::kAvoidBox: return "AvoidBox";
		case RE::COL_LAYER::kCollisionBox: return "CollisionBox";
		case RE::COL_LAYER::kCameraSphere: return "CameraSphere";
		case RE::COL_LAYER::kDoorDetection: return "DoorDetection";
		case RE::COL_LAYER::kConeProjectile: return "ConeProjectile";
		case RE::COL_LAYER::kCameraPick: return "CameraPick";
		case RE::COL_LAYER::kItemPick: return "ItemPick";
		case RE::COL_LAYER::kLOS: return "LOS";
		case RE::COL_LAYER::kPathPick: return "PathPick";
		case RE::COL_LAYER::kSpellExplosion: return "SpellExplosion";
		case RE::COL_LAYER::kDroppingPick: return "DroppingPick";
		default: return std::format("Layer({})", a_layer);
		}
	}

	std::string RefMetrics::FormatLockLevel(RE::LOCK_LEVEL a_level)
	{
		switch (a_level) {
		case RE::LOCK_LEVEL::kUnlocked: return UI::Tr("Unlocked");
		case RE::LOCK_LEVEL::kVeryEasy: return UI::Tr("Novice");
		case RE::LOCK_LEVEL::kEasy: return UI::Tr("Apprentice");
		case RE::LOCK_LEVEL::kAverage: return UI::Tr("Adept");
		case RE::LOCK_LEVEL::kHard: return UI::Tr("Expert");
		case RE::LOCK_LEVEL::kVeryHard: return UI::Tr("Master");
		case RE::LOCK_LEVEL::kRequiresKey: return UI::Tr("needs a key");
		default: return UI::Tr("Unknown");
		}
	}
}
