#pragma once

#include "Vision/VisionData.h"

namespace Krypton::Vision
{
	class NavMeshCollector
	{
	public:
		static void CollectNavMesh(
			const RE::NiPoint3& a_playerPos,
			float               a_maxDist,
			int                 a_maxTris,
			bool                a_wantCover,
			bool                a_wantPortals,
			VisionNavMeshData&  a_out);

		static void CollectSpatialVolumes(
			RE::TESObjectCELL*            a_playerCell,
			const RE::NiPoint3&           a_playerPos,
			float                         a_maxDist,
			std::vector<VisionVolumeBox>& a_out);
	};
}