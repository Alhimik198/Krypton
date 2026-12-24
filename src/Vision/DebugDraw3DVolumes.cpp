#include "Vision/DebugDraw3D.h"
#include "Vision/DebugDraw3DInternal.h"

#include <numbers>

namespace Krypton::Vision::DebugDraw3D
{
	using Detail::AnyScreenInViewport;
	using Detail::ClipToScreen;
	using Detail::ClipVec;
	using Detail::kNearClipW;
	using Detail::WorldToClip;

	namespace
	{
		struct CS
		{
			float c;
			float s;
		};

		template <std::size_t N>
		std::array<CS, N> MakeCircleLut()
		{
			std::array<CS, N> arr{};
			const float       step = (2.0f * std::numbers::pi_v<float>) / static_cast<float>(N);
			for (std::size_t i = 0; i < N; ++i) {
				const float a = static_cast<float>(i) * step;
				arr[i] = { std::cos(a), std::sin(a) };
			}
			return arr;
		}

		template <std::size_t NLat>
		std::array<CS, NLat + 1> MakeLatLut()
		{
			std::array<CS, NLat + 1> arr{};
			for (std::size_t i = 0; i <= NLat; ++i) {
				const float phi = -0.5f * std::numbers::pi_v<float> +
				                  (std::numbers::pi_v<float> * static_cast<float>(i)) / static_cast<float>(NLat);
				arr[i] = { std::cos(phi), std::sin(phi) };
			}
			return arr;
		}
	}

	void DrawFilledDisc3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_center,
		float               a_radius,
		int                 a_segments,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness)
	{
		if (!a_dl || !a_proj.valid || a_radius <= 0.1f || a_segments < 6) return;
		const ClipVec centerClip = WorldToClip(a_proj, a_center);
		if (centerClip.w < -a_radius) return;

		if (centerClip.w > kNearClipW + a_radius) {
			const ImVec2 cScr = ClipToScreen(a_proj, centerClip);
			const float  scrR = (a_radius * a_proj.viewH) / centerClip.w;
			if (cScr.x + scrR < -32.0f || cScr.x - scrR > a_proj.viewW + 32.0f ||
				cScr.y + scrR < -32.0f || cScr.y - scrR > a_proj.viewH + 32.0f) {
				return;
			}
		}

		static const auto kDiscLut16 = MakeCircleLut<16>();
		static const auto kDiscLut24 = MakeCircleLut<24>();

		const CS* lut = nullptr;
		int       segs = std::clamp(a_segments, 6, 32);
		if (segs <= 16) {
			segs = 16;
			lut = kDiscLut16.data();
		} else {
			segs = 24;
			lut = kDiscLut24.data();
		}

		std::array<RE::NiPoint3, 24> worldPts{};
		std::array<ImVec2, 24>       screenPts{};
		bool                         allInFront = true;
		for (int i = 0; i < segs; ++i) {
			worldPts[i] = { a_center.x + lut[i].c * a_radius, a_center.y + lut[i].s * a_radius, a_center.z };
			const ClipVec c = WorldToClip(a_proj, worldPts[i]);
			if (c.w < kNearClipW) {
				allInFront = false;
			} else {
				screenPts[i] = ClipToScreen(a_proj, c);
			}
		}

		if (allInFront) {
			if (!AnyScreenInViewport(screenPts.data(), segs, a_proj.viewW, a_proj.viewH)) return;
			if ((a_fillCol >> 24) > 0) {
				ScopedNoAAFill noAA(a_dl);
				a_dl->AddConvexPolyFilled(screenPts.data(), segs, a_fillCol);
			}
			if ((a_edgeCol >> 24) > 0) {
				a_dl->AddPolyline(screenPts.data(), segs, a_edgeCol, ImDrawFlags_Closed, a_thickness);
			}
			return;
		}

		if ((a_fillCol >> 24) > 0) {
			ScopedNoAAFill noAA(a_dl);
			for (int i = 0; i < segs; ++i) {
				const int nxt = (i + 1) % segs;
				DrawFilledTriangle3D(a_dl, a_proj, a_center, worldPts[i], worldPts[nxt], a_fillCol, 0u, 0.0f);
			}
		}
		if ((a_edgeCol >> 24) > 0) {
			for (int i = 0; i < segs; ++i) {
				const int nxt = (i + 1) % segs;
				DrawLine3D(a_dl, a_proj, worldPts[i], worldPts[nxt], a_edgeCol, a_thickness);
			}
		}
	}

	void DrawGroundSector3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_origin,
		float               a_yawRad,
		float               a_halfFovRad,
		float               a_radius,
		int                 a_segments,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness,
		bool                a_drawGazeAxis)
	{
		if (!a_dl || !a_proj.valid || a_radius <= 1.0f) return;

		const ClipVec originClip = WorldToClip(a_proj, a_origin);
		if (originClip.w < -a_radius) return;
		if (originClip.w > kNearClipW + a_radius) {
			const ImVec2 oScr = ClipToScreen(a_proj, originClip);
			const float  scrR = (a_radius * a_proj.viewH) / originClip.w;
			if (oScr.x + scrR < -48.0f || oScr.x - scrR > a_proj.viewW + 48.0f ||
				oScr.y + scrR < -48.0f || oScr.y - scrR > a_proj.viewH + 48.0f) {
				return;
			}
		}

		const int   segs = std::clamp(a_segments, 4, 24);
		const float startYaw = a_yawRad - a_halfFovRad;
		const float step = (2.0f * a_halfFovRad) / static_cast<float>(segs);

		std::array<RE::NiPoint3, 26> worldPts{};
		std::array<ImVec2, 26>       screenPts{};
		bool                         allInFront = (originClip.w >= kNearClipW);
		worldPts[0] = a_origin;
		if (allInFront) {
			screenPts[0] = ClipToScreen(a_proj, originClip);
		}

		for (int i = 0; i <= segs; ++i) {
			const float ang = startYaw + static_cast<float>(i) * step;
			const int   idx = i + 1;
			worldPts[idx] = {
				a_origin.x + std::sinf(ang) * a_radius,
				a_origin.y + std::cosf(ang) * a_radius,
				a_origin.z
			};
			const ClipVec c = WorldToClip(a_proj, worldPts[idx]);
			if (c.w < kNearClipW) {
				allInFront = false;
			} else {
				screenPts[idx] = ClipToScreen(a_proj, c);
			}
		}

		const RE::NiPoint3 centerArc{
			a_origin.x + std::sinf(a_yawRad) * a_radius,
			a_origin.y + std::cosf(a_yawRad) * a_radius,
			a_origin.z
		};
		const ImU32 gazeCol = ((a_edgeCol >> 24) > 0)
		                          ? ((a_edgeCol & 0x00FFFFFFu) | (static_cast<ImU32>(((a_edgeCol >> 24) * 52u) / 100u) << 24))
		                          : 0u;

		if (allInFront) {
			if (!AnyScreenInViewport(screenPts.data(), segs + 2, a_proj.viewW, a_proj.viewH)) return;
			if ((a_fillCol >> 24) > 0) {
				ScopedNoAAFill noAA(a_dl);
				// Triangle fan handles >180 deg (e.g. 190 deg Skyrim AI cone) without concave poly artifacts
				for (int i = 1; i <= segs; ++i) {
					a_dl->AddTriangleFilled(screenPts[0], screenPts[i], screenPts[i + 1], a_fillCol);
				}
			}
			if ((a_edgeCol >> 24) > 0) {
				a_dl->AddPolyline(&screenPts[1], segs + 1, a_edgeCol, 0, a_thickness);
				a_dl->AddLine(screenPts[0], screenPts[1], a_edgeCol, a_thickness);
				a_dl->AddLine(screenPts[0], screenPts[segs + 1], a_edgeCol, a_thickness);
				if (a_drawGazeAxis) {
					const ClipVec midC = WorldToClip(a_proj, centerArc);
					if (midC.w >= kNearClipW) {
						a_dl->AddLine(screenPts[0], ClipToScreen(a_proj, midC), gazeCol, a_thickness * 0.72f);
					}
				}
			}
			return;
		}

		if ((a_fillCol >> 24) > 0) {
			ScopedNoAAFill noAA(a_dl);
			for (int i = 1; i <= segs; ++i) {
				DrawFilledTriangle3D(a_dl, a_proj, worldPts[0], worldPts[i], worldPts[i + 1], a_fillCol, 0u, 0.0f);
			}
		}
		if ((a_edgeCol >> 24) > 0) {
			for (int i = 1; i <= segs; ++i) {
				DrawLine3D(a_dl, a_proj, worldPts[i], worldPts[i + 1], a_edgeCol, a_thickness);
			}
			DrawLine3D(a_dl, a_proj, worldPts[0], worldPts[1], a_edgeCol, a_thickness);
			DrawLine3D(a_dl, a_proj, worldPts[0], worldPts[segs + 1], a_edgeCol, a_thickness);
			if (a_drawGazeAxis) {
				DrawLine3D(a_dl, a_proj, worldPts[0], centerArc, gazeCol, a_thickness * 0.72f);
			}
		}
	}

	void DrawFilledSector3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_apex,
		float               a_yawRad,
		float               a_halfFovRad,
		float               a_radius,
		float               a_groundZ,
		int                 a_segments,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness)
	{
		if (!a_dl || !a_proj.valid || a_radius <= 1.0f || a_segments < 2) return;

		const ClipVec apexClip = WorldToClip(a_proj, a_apex);
		if (apexClip.w < -a_radius) return;

		const int          segs = std::clamp(a_segments, 2, 18);
		const RE::NiPoint3 groundApex{ a_apex.x, a_apex.y, a_groundZ };
		const float        startYaw = a_yawRad - a_halfFovRad;
		const float        step = (2.0f * a_halfFovRad) / static_cast<float>(segs);

		const std::uint8_t fillA = static_cast<std::uint8_t>(a_fillCol >> 24);
		const ImU32        sideFillCol = (fillA > 0)
		                                     ? ((a_fillCol & 0x00FFFFFFu) | (static_cast<ImU32>(std::clamp<int>(fillA * 65 / 100, 8, 255)) << 24))
		                                     : 0u;
		const ImU32        curtainFillCol = (fillA > 0)
		                                        ? ((a_fillCol & 0x00FFFFFFu) | (static_cast<ImU32>(std::clamp<int>(fillA * 38 / 100, 6, 255)) << 24))
		                                        : 0u;

		std::array<RE::NiPoint3, 19> arcPts{};
		std::array<RE::NiPoint3, 19> eyeArcPts{};
		for (int i = 0; i <= segs; ++i) {
			const float ang = startYaw + static_cast<float>(i) * step;
			const float sx = std::sinf(ang) * a_radius;
			const float cy = std::cosf(ang) * a_radius;
			arcPts[i] = { a_apex.x + sx, a_apex.y + cy, a_groundZ };
			eyeArcPts[i] = { a_apex.x + sx, a_apex.y + cy, a_apex.z };
		}

		if (fillA > 0) {
			ScopedNoAAFill noAA(a_dl);
			for (int i = 1; i <= segs; ++i) {
				DrawFilledTriangle3D(a_dl, a_proj, groundApex, arcPts[i - 1], arcPts[i], a_fillCol, 0, 0.0f);
				if (std::abs(a_apex.z - a_groundZ) > 6.0f) {
					DrawFilledQuad3D(a_dl, a_proj, arcPts[i - 1], arcPts[i], eyeArcPts[i], eyeArcPts[i - 1], curtainFillCol, 0, 0.0f);
				}
			}
			DrawFilledTriangle3D(a_dl, a_proj, a_apex, groundApex, arcPts[0], sideFillCol, 0, 0.0f);
			DrawFilledTriangle3D(a_dl, a_proj, a_apex, arcPts[segs], groundApex, sideFillCol, 0, 0.0f);
		}

		for (int i = 1; i <= segs; ++i) {
			DrawLine3D(a_dl, a_proj, arcPts[i - 1], arcPts[i], a_edgeCol, a_thickness);
			if ((a_edgeCol >> 24) > 0) {
				const ImU32 upperCol = (a_edgeCol & 0x00FFFFFFu) | (static_cast<ImU32>(((a_edgeCol >> 24) * 50u) / 100u) << 24);
				DrawLine3D(a_dl, a_proj, eyeArcPts[i - 1], eyeArcPts[i], upperCol, a_thickness * 0.75f);
			}
		}

		const RE::NiPoint3 centerArc{
			a_apex.x + std::sinf(a_yawRad) * a_radius,
			a_apex.y + std::cosf(a_yawRad) * a_radius,
			a_groundZ
		};
		const ImU32 gazeCol = ((a_edgeCol >> 24) > 0)
		                          ? ((a_edgeCol & 0x00FFFFFFu) | (static_cast<ImU32>(((a_edgeCol >> 24) * 55u) / 100u) << 24))
		                          : 0u;
		DrawLine3D(a_dl, a_proj, groundApex, centerArc, gazeCol, a_thickness * 0.75f);
		DrawLine3D(a_dl, a_proj, a_apex, arcPts[0], a_edgeCol, a_thickness);
		DrawLine3D(a_dl, a_proj, a_apex, arcPts[segs], a_edgeCol, a_thickness);
		DrawLine3D(a_dl, a_proj, a_apex, eyeArcPts[0], a_edgeCol, a_thickness * 0.85f);
		DrawLine3D(a_dl, a_proj, a_apex, eyeArcPts[segs], a_edgeCol, a_thickness * 0.85f);
		DrawLine3D(a_dl, a_proj, groundApex, arcPts[0], a_edgeCol, a_thickness * 0.8f);
		DrawLine3D(a_dl, a_proj, groundApex, arcPts[segs], a_edgeCol, a_thickness * 0.8f);
		DrawLine3D(a_dl, a_proj, arcPts[0], eyeArcPts[0], a_edgeCol, a_thickness * 0.75f);
		DrawLine3D(a_dl, a_proj, arcPts[segs], eyeArcPts[segs], a_edgeCol, a_thickness * 0.75f);
	}

	void DrawFilledSphere3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_center,
		float               a_radius,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness)
	{
		if (!a_dl || !a_proj.valid || a_radius <= 1.0f) return;

		const ClipVec centerClip = WorldToClip(a_proj, a_center);
		if (centerClip.w < -a_radius) return;

		const bool camOutside = (centerClip.w > kNearClipW + a_radius);
		if (camOutside) {
			const ImVec2 cScr = ClipToScreen(a_proj, centerClip);
			const float  scrR = (a_radius * a_proj.viewH) / centerClip.w;
			if (cScr.x + scrR < -32.0f || cScr.x - scrR > a_proj.viewW + 32.0f ||
				cScr.y + scrR < -32.0f || cScr.y - scrR > a_proj.viewH + 32.0f) {
				return;
			}
		}

		constexpr int     kMaxSegs = 24;
		static const auto kSphereLut6 = MakeCircleLut<6>();
		static const auto kSphereLut8 = MakeCircleLut<8>();
		static const auto kSphereLut12 = MakeCircleLut<12>();
		static const auto kSphereLut16 = MakeCircleLut<16>();
		static const auto kSphereLut24 = MakeCircleLut<24>();
		static const auto kLatLut3 = MakeLatLut<3>();
		static const auto kLatLut4 = MakeLatLut<4>();
		static const auto kLatLut5 = MakeLatLut<5>();
		static const auto kLatLut6 = MakeLatLut<6>();

		const float        approxScreenR = (centerClip.w > kNearClipW) ? (a_radius * a_proj.viewH / centerClip.w) : (a_proj.viewH * 2.0f);
		const std::uint8_t fillA = static_cast<std::uint8_t>(a_fillCol >> 24);

		// Optimized translucent 3D UV-sphere shell: culls back hemisphere and skips full-viewport alpha overdraw
		if (fillA > 0 && camOutside && approxScreenR < a_proj.viewH * 1.15f) {
			const ImU32 shellFill = (a_fillCol & 0x00FFFFFFu) | (static_cast<ImU32>(std::clamp<int>(fillA, 6, 170)) << 24);
			const int   nLon = (approxScreenR < 26.0f) ? 6 : ((approxScreenR < 72.0f) ? 8 : ((approxScreenR < 200.0f) ? 12 : 16));
			const int   nLat = (approxScreenR < 26.0f) ? 3 : ((approxScreenR < 72.0f) ? 4 : ((approxScreenR < 200.0f) ? 5 : 6));
			const CS*   lonLut = (nLon == 6) ? kSphereLut6.data() : ((nLon == 8) ? kSphereLut8.data() : ((nLon == 12) ? kSphereLut12.data() : kSphereLut16.data()));
			const CS*   latLut = (nLat == 3) ? kLatLut3.data() : ((nLat == 4) ? kLatLut4.data() : ((nLat == 5) ? kLatLut5.data() : kLatLut6.data()));
			const float frontWLimit = centerClip.w + a_radius * 0.10f;

			std::array<RE::NiPoint3, 8 * 16> wVerts{};
			std::array<ImVec2, 8 * 16>       sVerts{};
			std::array<float, 8 * 16>        vClipW{};
			std::array<bool, 8 * 16>         vInFront{};
			for (int lat = 0; lat <= nLat; ++lat) {
				const float rRing = a_radius * latLut[lat].c;
				const float zOff = a_radius * latLut[lat].s;
				for (int lon = 0; lon < nLon; ++lon) {
					const int          idx = lat * nLon + lon;
					const RE::NiPoint3 wp{
						a_center.x + rRing * lonLut[lon].c,
						a_center.y + rRing * lonLut[lon].s,
						a_center.z + zOff
					};
					wVerts[idx] = wp;
					const ClipVec c = WorldToClip(a_proj, wp);
					vClipW[idx] = c.w;
					if (c.w >= kNearClipW) {
						vInFront[idx] = true;
						sVerts[idx] = ClipToScreen(a_proj, c);
					}
				}
			}

			ScopedNoAAFill noAA(a_dl);
			for (int lat = 0; lat < nLat; ++lat) {
				const int r0 = lat * nLon;
				const int r1 = (lat + 1) * nLon;
				for (int lon = 0; lon < nLon; ++lon) {
					const int nxt = (lon + 1) % nLon;
					const int i00 = r0 + lon;
					const int i01 = r0 + nxt;
					const int i10 = r1 + lon;
					const int i11 = r1 + nxt;

					if (camOutside &&
						vClipW[i00] > frontWLimit && vClipW[i01] > frontWLimit &&
						vClipW[i10] > frontWLimit && vClipW[i11] > frontWLimit) {
						continue;
					}

					if (lat == 0) {
						if (vInFront[i00] && vInFront[i10] && vInFront[i11]) {
							const ImVec2 pts[3] = { sVerts[i00], sVerts[i10], sVerts[i11] };
							if (AnyScreenInViewport(pts, 3, a_proj.viewW, a_proj.viewH)) {
								a_dl->AddTriangleFilled(pts[0], pts[1], pts[2], shellFill);
							}
						} else {
							DrawFilledTriangle3D(a_dl, a_proj, wVerts[i00], wVerts[i10], wVerts[i11], shellFill, 0u, 0.0f);
						}
					} else if (lat == nLat - 1) {
						if (vInFront[i00] && vInFront[i01] && vInFront[i10]) {
							const ImVec2 pts[3] = { sVerts[i00], sVerts[i01], sVerts[i10] };
							if (AnyScreenInViewport(pts, 3, a_proj.viewW, a_proj.viewH)) {
								a_dl->AddTriangleFilled(pts[0], pts[1], pts[2], shellFill);
							}
						} else {
							DrawFilledTriangle3D(a_dl, a_proj, wVerts[i00], wVerts[i01], wVerts[i10], shellFill, 0u, 0.0f);
						}
					} else {
						if (vInFront[i00] && vInFront[i01] && vInFront[i11] && vInFront[i10]) {
							const ImVec2 pts[4] = { sVerts[i00], sVerts[i01], sVerts[i11], sVerts[i10] };
							if (AnyScreenInViewport(pts, 4, a_proj.viewW, a_proj.viewH)) {
								a_dl->AddQuadFilled(pts[0], pts[1], pts[2], pts[3], shellFill);
							}
						} else {
							DrawFilledQuad3D(a_dl, a_proj, wVerts[i00], wVerts[i01], wVerts[i11], wVerts[i10], shellFill, 0u, 0.0f);
						}
					}
				}
			}
		}

		// Crisp XY / XZ / YZ meridian wireframes (2 planes for tiny cores to save vertices)
		if ((a_edgeCol >> 24) > 0) {
			const int segs = (approxScreenR < 44.0f) ? 8 : ((approxScreenR < 180.0f) ? 16 : 24);
			const int planeCount = (approxScreenR < 24.0f) ? 2 : 3;
			const CS* lut = (segs == 8) ? kSphereLut8.data() : ((segs == 16) ? kSphereLut16.data() : kSphereLut24.data());
			for (int plane = 0; plane < planeCount; ++plane) {
				std::array<RE::NiPoint3, kMaxSegs> worldPts{};
				std::array<ImVec2, kMaxSegs>       screenPts{};
				bool                               allInFront = true;
				for (int i = 0; i < segs; ++i) {
					const float  cs = lut[i].c * a_radius;
					const float  sn = lut[i].s * a_radius;
					RE::NiPoint3 p = a_center;
					if (plane == 0) {
						p.x += cs; p.y += sn;
					} else if (plane == 1) {
						p.x += cs; p.z += sn;
					} else {
						p.y += cs; p.z += sn;
					}
					worldPts[i] = p;
					const ClipVec c = WorldToClip(a_proj, p);
					if (c.w < kNearClipW) {
						allInFront = false;
					} else {
						screenPts[i] = ClipToScreen(a_proj, c);
					}
				}

				const float pThick = (plane == 0) ? a_thickness : (a_thickness * 0.85f);
				if (allInFront) {
					if (AnyScreenInViewport(screenPts.data(), segs, a_proj.viewW, a_proj.viewH)) {
						a_dl->AddPolyline(screenPts.data(), segs, a_edgeCol, ImDrawFlags_Closed, pThick);
					}
				} else {
					for (int i = 0; i < segs; ++i) {
						const int nxt = (i + 1) % segs;
						DrawLine3D(a_dl, a_proj, worldPts[i], worldPts[nxt], a_edgeCol, pThick);
					}
				}
			}
		}

		ImVec2 cpx{};
		if (ProjectPoint(a_proj, a_center, cpx) && (a_edgeCol >> 24) > 0) {
			a_dl->AddCircleFilled(cpx, 3.8f, a_edgeCol, 8);
		}
	}

	void DrawFilledCapsule3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_a,
		const RE::NiPoint3& a_b,
		float               a_radius,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness)
	{
		if (!a_dl || !a_proj.valid || a_radius <= 0.5f || ((a_edgeCol >> 24) == 0 && (a_fillCol >> 24) == 0)) return;

		RE::NiPoint3 axis{ a_b.x - a_a.x, a_b.y - a_a.y, a_b.z - a_a.z };
		const float  len = std::sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
		if (len < 0.5f) {
			DrawFilledSphere3D(a_dl, a_proj, a_a, a_radius, a_fillCol, a_edgeCol, a_thickness);
			return;
		}
		const RE::NiPoint3 midC{ (a_a.x + a_b.x) * 0.5f, (a_a.y + a_b.y) * 0.5f, (a_a.z + a_b.z) * 0.5f };
		const ClipVec      midClip = WorldToClip(a_proj, midC);
		if (midClip.w < -(len * 0.5f + a_radius)) return;

		axis.x /= len; axis.y /= len; axis.z /= len;
		const RE::NiPoint3 upCand = std::abs(axis.z) < 0.9f ? RE::NiPoint3{ 0.0f, 0.0f, 1.0f } : RE::NiPoint3{ 1.0f, 0.0f, 0.0f };
		RE::NiPoint3       u{
            axis.y * upCand.z - axis.z * upCand.y,
            axis.z * upCand.x - axis.x * upCand.z,
            axis.x * upCand.y - axis.y * upCand.x
		};
		const float uLen = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z);
		if (uLen < 1e-5f) return;
		u.x /= uLen; u.y /= uLen; u.z /= uLen;
		const RE::NiPoint3 v{
			axis.y * u.z - axis.z * u.y,
			axis.z * u.x - axis.x * u.z,
			axis.x * u.y - axis.y * u.x
		};

		constexpr int     kSegs = 10;
		static const auto kCapLut = MakeCircleLut<kSegs>();

		std::array<RE::NiPoint3, kSegs> ringA{}, ringB{};
		std::array<ImVec2, kSegs>       scrA{}, scrB{};
		bool                            allInFront = true;
		for (int i = 0; i < kSegs; ++i) {
			const float        c = kCapLut[i].c * a_radius;
			const float        s = kCapLut[i].s * a_radius;
			const RE::NiPoint3 off{ u.x * c + v.x * s, u.y * c + v.y * s, u.z * c + v.z * s };
			ringA[i] = { a_a.x + off.x, a_a.y + off.y, a_a.z + off.z };
			ringB[i] = { a_b.x + off.x, a_b.y + off.y, a_b.z + off.z };
			const ClipVec ca = WorldToClip(a_proj, ringA[i]);
			const ClipVec cb = WorldToClip(a_proj, ringB[i]);
			if (ca.w < kNearClipW || cb.w < kNearClipW) {
				allInFront = false;
			} else {
				scrA[i] = ClipToScreen(a_proj, ca);
				scrB[i] = ClipToScreen(a_proj, cb);
			}
		}

		const RE::NiPoint3 tipA{ a_a.x - axis.x * a_radius, a_a.y - axis.y * a_radius, a_a.z - axis.z * a_radius };
		const RE::NiPoint3 tipB{ a_b.x + axis.x * a_radius, a_b.y + axis.y * a_radius, a_b.z + axis.z * a_radius };
		const ClipVec      ctA = WorldToClip(a_proj, tipA);
		const ClipVec      ctB = WorldToClip(a_proj, tipB);
		if (ctA.w < kNearClipW || ctB.w < kNearClipW) {
			allInFront = false;
		}

		const std::uint8_t fillA = static_cast<std::uint8_t>(a_fillCol >> 24);
		const ImU32        shellFill = (fillA > 0)
		                                   ? ((a_fillCol & 0x00FFFFFFu) | (static_cast<ImU32>(std::clamp<int>((static_cast<int>(fillA) * 68) / 100, 8, 160)) << 24))
		                                   : 0u;

		if (allInFront) {
			if (!AnyScreenInViewport(scrA.data(), kSegs, a_proj.viewW, a_proj.viewH) &&
				!AnyScreenInViewport(scrB.data(), kSegs, a_proj.viewW, a_proj.viewH)) {
				return;
			}
			const ImVec2 sTipA = ClipToScreen(a_proj, ctA);
			const ImVec2 sTipB = ClipToScreen(a_proj, ctB);
			if (fillA > 0) {
				ScopedNoAAFill noAA(a_dl);
				for (int i = 0; i < kSegs; ++i) {
					const int nxt = (i + 1) % kSegs;
					a_dl->AddQuadFilled(scrA[i], scrA[nxt], scrB[nxt], scrB[i], shellFill);
					a_dl->AddTriangleFilled(sTipA, scrA[nxt], scrA[i], shellFill);
					a_dl->AddTriangleFilled(sTipB, scrB[i], scrB[nxt], shellFill);
				}
			}
			if ((a_edgeCol >> 24) > 0) {
				a_dl->AddPolyline(scrA.data(), kSegs, a_edgeCol, ImDrawFlags_Closed, a_thickness);
				a_dl->AddPolyline(scrB.data(), kSegs, a_edgeCol, ImDrawFlags_Closed, a_thickness);
				for (int i = 0; i < kSegs; i += 2) {
					a_dl->AddLine(scrA[i], scrB[i], a_edgeCol, a_thickness);
					a_dl->AddLine(scrA[i], sTipA, a_edgeCol, a_thickness * 0.85f);
					a_dl->AddLine(scrB[i], sTipB, a_edgeCol, a_thickness * 0.85f);
				}
			}
			return;
		}

		if (fillA > 0) {
			ScopedNoAAFill noAA(a_dl);
			for (int i = 0; i < kSegs; ++i) {
				const int nxt = (i + 1) % kSegs;
				DrawFilledQuad3D(a_dl, a_proj, ringA[i], ringA[nxt], ringB[nxt], ringB[i], shellFill, 0u, 0.0f);
				DrawFilledTriangle3D(a_dl, a_proj, tipA, ringA[nxt], ringA[i], shellFill, 0u, 0.0f);
				DrawFilledTriangle3D(a_dl, a_proj, tipB, ringB[i], ringB[nxt], shellFill, 0u, 0.0f);
			}
		}
		if ((a_edgeCol >> 24) > 0) {
			for (int i = 0; i < kSegs; ++i) {
				const int nxt = (i + 1) % kSegs;
				DrawLine3D(a_dl, a_proj, ringA[i], ringA[nxt], a_edgeCol, a_thickness);
				DrawLine3D(a_dl, a_proj, ringB[i], ringB[nxt], a_edgeCol, a_thickness);
			}
			for (int i = 0; i < kSegs; i += 2) {
				DrawLine3D(a_dl, a_proj, ringA[i], ringB[i], a_edgeCol, a_thickness);
				DrawLine3D(a_dl, a_proj, ringA[i], tipA, a_edgeCol, a_thickness * 0.85f);
				DrawLine3D(a_dl, a_proj, ringB[i], tipB, a_edgeCol, a_thickness * 0.85f);
			}
		}
	}
}
