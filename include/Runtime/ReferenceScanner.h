#pragma once

namespace Krypton::Runtime
{
	struct ScanResult
	{
		RE::TESObjectREFR* ref{ nullptr };
		RE::NiPoint3       hitPos{};
		std::string        source;  // "Console", "HavokRayCast", "CrosshairPickData", "MousePick"
	};

	struct ScreenPickHit
	{
		RE::ObjectRefHandle handle;
		RE::FormID          formID{ 0 };
		RE::NiPoint3        hitPos{};
		float               distance{ 0.0f };
	};

	struct ScreenPickResult
	{
		std::vector<ScreenPickHit> hits;  // nearest-first, deduplicated by FormID
		RE::NiPoint3               rayOrigin{};
		RE::NiPoint3               rayDir{};
		bool                       cameraValid{ false };
	};

	class ReferenceScanner
	{
	public:
		static ScanResult       ScanTarget();
		static RE::TESObjectREFR* CastCrosshairRay(RE::NiPoint3& a_outHitPos, float a_maxDist = 4096.0f);
		static std::pair<RE::NiPoint3, RE::NiPoint3> GetCameraPose();

		// Converts 2D viewport pixel coordinates (top-left origin, matching ImGui MousePos/DisplaySize)
		// into a world-space ray using the active NiCamera::worldToCam projection matrix.
		static bool ScreenPointToWorldRay(
			float         a_mouseX,
			float         a_mouseY,
			float         a_viewportW,
			float         a_viewportH,
			RE::NiPoint3& a_outOrigin,
			RE::NiPoint3& a_outDir,
			bool          a_log = true);  // false for per-frame callers (the log flushes on every line)

		// Casts a Havok ray through the screen point and returns all pickable hits sorted nearest-first.
		static ScreenPickResult PickAtScreenPoint(
			float a_mouseX,
			float a_mouseY,
			float a_viewportW,
			float a_viewportH,
			float a_maxDist = 8192.0f);
	};
}
