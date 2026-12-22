#pragma once

namespace Krypton::Building
{
	struct SurfaceHit
	{
		bool               hit{ false };
		RE::NiPoint3       pos{};
		RE::NiPoint3       normal{ 0.0f, 0.0f, 1.0f };
		float              distance{ 0.0f };
		RE::TESObjectREFR* ref{ nullptr };  // owner of the surface (null for terrain / unowned bodies); main thread, this frame only
	};

	// Havok ray against the world's collision (actors are skipped, so the player never blocks it).
	// a_ignoreRef: a reference it passes through. a_minDist: nearer hits do not count (a camera standing
	// inside something). Main thread.
	SurfaceHit CastSurfaceRay(const RE::NiPoint3& a_origin, const RE::NiPoint3& a_dir, float a_maxDist, RE::FormID a_ignoreRef = 0,
		float a_minDist = 0.0f);
}
