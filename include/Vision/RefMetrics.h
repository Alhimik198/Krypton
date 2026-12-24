#pragma once

// Numbers about a reference that several view modes need: light radii, what an NPC can see
// and hear, names of collision layers and lock levels. Main thread. Ported from X-Ray.

namespace Krypton::Vision
{
	struct AiDetectionContext
	{
		float sneakMaxDist{ 2500.0f };
		float sneakExtDistMult{ 2.1f };
		float viewConeDeg{ 190.0f };
		float distExp{ 2.0f };
		float sneakBaseValue{ -35.0f };
		float sneakSkillMult{ 0.5f };
		float lightMult{ 0.33f };
		float lightExtMult{ 1.0f };
		float lightMoveMult{ 0.01f };
		float lightRunMult{ 0.2f };
		float soundsMult{ 1.0f };
		float soundLosMult{ 0.3f };
		float equipWeightBase{ 12.0f };
		float equipWeightMult{ 0.5f };
		float runningMult{ 2.0f };

		float playerSneak{ 15.0f };
		float playerLight{ 50.0f };
		bool  playerInvis{ false };
		float playerMuffleMult{ 1.0f };
		float playerWornWeight{ 0.0f };
		bool  playerSneaking{ false };
		bool  playerRunning{ false };
		bool  playerMoving{ false };
		bool  playerSprinting{ false };
		bool  playerAttacking{ false };
		bool  playerCasting{ false };
	};

	struct AiDetectionMetrics
	{
		float visionMaxRange{ 2500.0f };
		float visionEffectiveRange{ 2500.0f };
		float visionConeDeg{ 190.0f };
		float halfFovRad{ 1.658063f };
		float hearingRange{ 0.0f };
		float hearingRangeNoLos{ 0.0f };
		float hearingBaselineRange{ 0.0f };
		float gazeYawRad{ 0.0f };
		float npcSneakSkill{ 15.0f };
		float playerSneakSkill{ 15.0f };
		float playerLightLevel{ 50.0f };
		float playerNoiseLevel{ 0.0f };
		float playerMuffleMult{ 1.0f };
		float npcDetectionMod{ 0.0f };
		bool  playerInvisible{ false };
		bool  npcBlind{ false };
		bool  npcDetectAlert{ false };
	};

	class RefMetrics
	{
	public:
		static void ResolveLightMetrics(const RE::TESObjectREFR* a_ref, const RE::TESObjectLIGH* a_lb, float& a_outRadius, RE::NiPoint3& a_outPos,
			bool& a_outCustomPos);
		static AiDetectionContext   CaptureAiDetectionContext();
		static AiDetectionMetrics   ComputeActorDetection(RE::Actor* a_actor, const AiDetectionContext& a_ctx);
		static std::string          GetCollisionLayerName(std::uint8_t a_layer);
		static std::string          FormatLockLevel(RE::LOCK_LEVEL a_level);
	};
}
