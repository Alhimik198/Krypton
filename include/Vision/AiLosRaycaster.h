#pragma once

namespace Krypton::Vision
{
	struct AiLosResult
	{
		bool        valid{ false };
		bool        blocked{ false };
		float       targetPos[3]{};
		float       hitPos[3]{};
		float       hitDistance{ 0.0f };
		RE::FormID  obstacleFormID{ 0 };
		std::string obstacleName;
		std::string obstacleLayer;
	};

	/// Computes the target head/eye world coordinates for LoS testing against the player.
	RE::NiPoint3 ComputePlayerLosTargetPos(const RE::PlayerCharacter* a_player);

	/// Casts a Havok visibility ray from an NPC's eye position to the player's eye position
	/// on the main thread, reporting the closest solid occluder (if any).
	AiLosResult CastNpcToPlayerLos(
		RE::Actor*                 a_npc,
		const RE::NiPoint3&        a_npcEye,
		const RE::PlayerCharacter* a_player,
		const RE::NiPoint3&        a_playerEye);
}
