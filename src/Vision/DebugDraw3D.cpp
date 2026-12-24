#include "Vision/DebugDraw3D.h"
#include "Vision/DebugDraw3DInternal.h"

namespace Krypton::Vision::DebugDraw3D
{
	using Detail::AnyScreenInViewport;
	using Detail::ClipPolyToNear;
	using Detail::ClipSegmentToNear;
	using Detail::ClipToScreen;
	using Detail::ClipVec;
	using Detail::kNearClipW;
	using Detail::WorldToClip;

	CameraProj BuildCameraProj(RE::NiCamera* a_cam, float a_viewW, float a_viewH)
	{
		CameraProj proj{};
		if (!a_cam || a_viewW <= 1.0f || a_viewH <= 1.0f) {
			return proj;
		}
		std::memcpy(proj.worldToCam, a_cam->GetRuntimeData().worldToCam, sizeof(proj.worldToCam));
		proj.port = a_cam->GetRuntimeData2().port;
		proj.viewW = a_viewW;
		proj.viewH = a_viewH;

		const auto  portArr = std::bit_cast<std::array<float, 4>>(proj.port);
		// portArr layout: [0]=left, [1]=right, [2]=top, [3]=bottom
		const float wSpan = portArr[1] - portArr[0];
		const float hSpan = portArr[2] - portArr[3];
		proj.portScaleX = (0.5f * wSpan) * a_viewW;
		proj.portBiasX = (portArr[0] + 0.5f * wSpan) * a_viewW;
		proj.portScaleY = -(0.5f * hSpan) * a_viewH;
		proj.portBiasY = (1.0f - (portArr[3] + 0.5f * hSpan)) * a_viewH;
		proj.valid = true;
		return proj;
	}

	bool ProjectPoint(const CameraProj& a_proj, const RE::NiPoint3& a_pt, ImVec2& a_outScreen)
	{
		if (!a_proj.valid) return false;
		const ClipVec c = WorldToClip(a_proj, a_pt);
		if (c.w <= kNearClipW) return false;
		const ImVec2 s = ClipToScreen(a_proj, c);
		if (s.x < -a_proj.viewW * 0.35f || s.x > a_proj.viewW * 1.35f ||
			s.y < -a_proj.viewH * 0.35f || s.y > a_proj.viewH * 1.35f) {
			return false;
		}
		a_outScreen = s;
		return true;
	}

	void DrawLine3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_a,
		const RE::NiPoint3& a_b,
		ImU32               a_col,
		float               a_thickness)
	{
		if (!a_dl || !a_proj.valid || (a_col >> 24) == 0) return;
		ClipVec ca = WorldToClip(a_proj, a_a);
		ClipVec cb = WorldToClip(a_proj, a_b);
		if (!ClipSegmentToNear(ca, cb)) return;

		const ImVec2 pts[2] = { ClipToScreen(a_proj, ca), ClipToScreen(a_proj, cb) };
		if (!AnyScreenInViewport(pts, 2, a_proj.viewW, a_proj.viewH)) return;
		a_dl->AddLine(pts[0], pts[1], a_col, a_thickness);
	}

	void DrawArrow3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_from,
		const RE::NiPoint3& a_to,
		ImU32               a_col,
		float               a_thickness,
		const char*         a_label)
	{
		if (!a_dl || !a_proj.valid) return;
		ClipVec ca = WorldToClip(a_proj, a_from);
		ClipVec cb = WorldToClip(a_proj, a_to);
		if (!ClipSegmentToNear(ca, cb)) return;

		const ImVec2 sa = ClipToScreen(a_proj, ca);
		const ImVec2 sb = ClipToScreen(a_proj, cb);
		const ImVec2 pts[2] = { sa, sb };
		if (!AnyScreenInViewport(pts, 2, a_proj.viewW, a_proj.viewH)) return;

		a_dl->AddLine(sa, sb, a_col, a_thickness);
		a_dl->AddCircleFilled(sa, 3.0f, a_col, 8);
		a_dl->AddCircleFilled(sb, 3.5f, a_col, 8);

		const float dx = sb.x - sa.x;
		const float dy = sb.y - sa.y;
		const float len = std::sqrt(dx * dx + dy * dy);
		if (len > 14.0f) {
			const float  ux = dx / len;
			const float  uy = dy / len;
			const float  px = -uy;
			const float  py = ux;
			const float  headLen = 11.0f;
			const float  headHalfW = 5.0f;
			const ImVec2 tip(sb.x - ux * 3.0f, sb.y - uy * 3.0f);
			const ImVec2 left(tip.x - ux * headLen + px * headHalfW, tip.y - uy * headLen + py * headHalfW);
			const ImVec2 right(tip.x - ux * headLen - px * headHalfW, tip.y - uy * headLen - py * headHalfW);
			a_dl->AddTriangleFilled(tip, left, right, a_col);

			if (a_label && a_label[0] != '\0' && len > 45.0f) {
				const ImVec2 mid((sa.x + sb.x) * 0.5f, (sa.y + sb.y) * 0.5f);
				const ImVec2 tsz = ImGui::CalcTextSize(a_label);
				const ImVec2 bmin(mid.x - tsz.x * 0.5f - 5.0f, mid.y - tsz.y * 0.5f - 2.0f);
				const ImVec2 bmax(mid.x + tsz.x * 0.5f + 5.0f, mid.y + tsz.y * 0.5f + 2.0f);
				a_dl->AddRectFilled(bmin, bmax, IM_COL32(12, 16, 22, 200), 4.0f);
				a_dl->AddRect(bmin, bmax, (a_col & 0x00FFFFFFu) | 0x99000000u, 4.0f);
				a_dl->AddText(ImVec2(bmin.x + 5.0f, bmin.y + 2.0f), a_col, a_label);
			}
		}
	}

	void DrawFilledTriangle3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_p0,
		const RE::NiPoint3& a_p1,
		const RE::NiPoint3& a_p2,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness)
	{
		if (!a_dl || !a_proj.valid) return;
		const ClipVec in[3] = {
			WorldToClip(a_proj, a_p0),
			WorldToClip(a_proj, a_p1),
			WorldToClip(a_proj, a_p2)
		};
		ClipVec   clipped[8]{};
		const int n = ClipPolyToNear(in, 3, clipped, 8);
		if (n < 3) return;

		ImVec2 screenPts[8]{};
		for (int i = 0; i < n; ++i) {
			screenPts[i] = ClipToScreen(a_proj, clipped[i]);
		}
		if (!AnyScreenInViewport(screenPts, n, a_proj.viewW, a_proj.viewH)) return;

		if ((a_fillCol >> 24) > 0) {
			a_dl->AddConvexPolyFilled(screenPts, n, a_fillCol);
		}
		if ((a_edgeCol >> 24) > 0) {
			a_dl->AddPolyline(screenPts, n, a_edgeCol, ImDrawFlags_Closed, a_thickness);
		}
	}

	void DrawNavTriangle3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_p0,
		const RE::NiPoint3& a_p1,
		const RE::NiPoint3& a_p2,
		ImU32               a_fillCol,
		ImU32               a_wireCol,
		std::uint8_t        a_borderMask,
		std::uint8_t        a_linkMask,
		ImU32               a_borderCol,
		ImU32               a_linkCol)
	{
		if (!a_dl || !a_proj.valid) return;
		const ClipVec c0 = WorldToClip(a_proj, a_p0);
		const ClipVec c1 = WorldToClip(a_proj, a_p1);
		const ClipVec c2 = WorldToClip(a_proj, a_p2);

		if (c0.w >= kNearClipW && c1.w >= kNearClipW && c2.w >= kNearClipW) {
			const ImVec2 s[3] = {
				ClipToScreen(a_proj, c0),
				ClipToScreen(a_proj, c1),
				ClipToScreen(a_proj, c2)
			};
			if (!AnyScreenInViewport(s, 3, a_proj.viewW, a_proj.viewH)) return;
			if ((a_fillCol >> 24) > 0) a_dl->AddTriangleFilled(s[0], s[1], s[2], a_fillCol);
			if ((a_wireCol >> 24) > 0) a_dl->AddPolyline(s, 3, a_wireCol, ImDrawFlags_Closed, 1.0f);
			if (a_borderMask != 0) {
				if (a_borderMask & 1u) a_dl->AddLine(s[0], s[1], a_borderCol, 1.8f);
				if (a_borderMask & 2u) a_dl->AddLine(s[1], s[2], a_borderCol, 1.8f);
				if (a_borderMask & 4u) a_dl->AddLine(s[2], s[0], a_borderCol, 1.8f);
			}
			if (a_linkMask != 0) {
				if (a_linkMask & 1u) a_dl->AddLine(s[0], s[1], a_linkCol, 2.2f);
				if (a_linkMask & 2u) a_dl->AddLine(s[1], s[2], a_linkCol, 2.2f);
				if (a_linkMask & 4u) a_dl->AddLine(s[2], s[0], a_linkCol, 2.2f);
			}
			return;
		}

		const ClipVec in[3] = { c0, c1, c2 };
		ClipVec       clipped[8]{};
		const int     n = ClipPolyToNear(in, 3, clipped, 8);
		if (n >= 3) {
			ImVec2 screenPts[8]{};
			for (int i = 0; i < n; ++i) screenPts[i] = ClipToScreen(a_proj, clipped[i]);
			if (AnyScreenInViewport(screenPts, n, a_proj.viewW, a_proj.viewH)) {
				if ((a_fillCol >> 24) > 0) a_dl->AddConvexPolyFilled(screenPts, n, a_fillCol);
				if ((a_wireCol >> 24) > 0) a_dl->AddPolyline(screenPts, n, a_wireCol, ImDrawFlags_Closed, 1.0f);
			}
		}
		if (a_borderMask != 0) {
			if (a_borderMask & 1u) DrawLine3D(a_dl, a_proj, a_p0, a_p1, a_borderCol, 1.8f);
			if (a_borderMask & 2u) DrawLine3D(a_dl, a_proj, a_p1, a_p2, a_borderCol, 1.8f);
			if (a_borderMask & 4u) DrawLine3D(a_dl, a_proj, a_p2, a_p0, a_borderCol, 1.8f);
		}
		if (a_linkMask != 0) {
			if (a_linkMask & 1u) DrawLine3D(a_dl, a_proj, a_p0, a_p1, a_linkCol, 2.2f);
			if (a_linkMask & 2u) DrawLine3D(a_dl, a_proj, a_p1, a_p2, a_linkCol, 2.2f);
			if (a_linkMask & 4u) DrawLine3D(a_dl, a_proj, a_p2, a_p0, a_linkCol, 2.2f);
		}
	}

	void DrawFilledQuad3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_p0,
		const RE::NiPoint3& a_p1,
		const RE::NiPoint3& a_p2,
		const RE::NiPoint3& a_p3,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness)
	{
		if (!a_dl || !a_proj.valid) return;
		const ClipVec in[4] = {
			WorldToClip(a_proj, a_p0),
			WorldToClip(a_proj, a_p1),
			WorldToClip(a_proj, a_p2),
			WorldToClip(a_proj, a_p3)
		};
		ClipVec   clipped[10]{};
		const int n = ClipPolyToNear(in, 4, clipped, 10);
		if (n < 3) return;

		ImVec2 screenPts[10]{};
		for (int i = 0; i < n; ++i) {
			screenPts[i] = ClipToScreen(a_proj, clipped[i]);
		}
		if (!AnyScreenInViewport(screenPts, n, a_proj.viewW, a_proj.viewH)) return;

		if ((a_fillCol >> 24) > 0) {
			a_dl->AddConvexPolyFilled(screenPts, n, a_fillCol);
		}
		if ((a_edgeCol >> 24) > 0) {
			a_dl->AddPolyline(screenPts, n, a_edgeCol, ImDrawFlags_Closed, a_thickness);
		}
	}

	void DrawFilledBox3D(
		ImDrawList*        a_dl,
		const CameraProj&  a_proj,
		const RE::NiPoint3 a_corners[8],
		ImU32              a_fillCol,
		ImU32              a_edgeCol,
		float              a_thickness)
	{
		if (!a_dl || !a_proj.valid) return;

		static constexpr int kFaces[6][4] = {
			{ 0, 1, 2, 3 }, { 4, 5, 6, 7 }, { 0, 1, 5, 4 },
			{ 2, 3, 7, 6 }, { 1, 2, 6, 5 }, { 3, 0, 4, 7 }
		};
		static constexpr int kEdges[12][2] = {
			{ 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 },
			{ 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 },
			{ 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 }
		};

		ImVec2 scr[8]{};
		int    inFrontCount = 0;
		float  minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
		for (int i = 0; i < 8; ++i) {
			const ClipVec c = WorldToClip(a_proj, a_corners[i]);
			if (c.w >= kNearClipW) {
				++inFrontCount;
				scr[i] = ClipToScreen(a_proj, c);
				minX = std::min(minX, scr[i].x);
				minY = std::min(minY, scr[i].y);
				maxX = std::max(maxX, scr[i].x);
				maxY = std::max(maxY, scr[i].y);
			}
		}

		if (inFrontCount == 0) {
			return;
		}

		if (inFrontCount == 8) {
			if (maxX < -a_proj.viewW * 0.5f || minX > a_proj.viewW * 1.5f ||
				maxY < -a_proj.viewH * 0.5f || minY > a_proj.viewH * 1.5f) {
				return;
			}
			if ((a_fillCol >> 24) > 0) {
				ScopedNoAAFill noAA(a_dl);
				for (const auto& f : kFaces) {
					const ImVec2 quad[4] = { scr[f[0]], scr[f[1]], scr[f[2]], scr[f[3]] };
					a_dl->AddConvexPolyFilled(quad, 4, a_fillCol);
				}
			}
			if ((a_edgeCol >> 24) > 0) {
				for (const auto& e : kEdges) {
					a_dl->AddLine(scr[e[0]], scr[e[1]], a_edgeCol, a_thickness);
				}
			}
			return;
		}

		if ((a_fillCol >> 24) > 0) {
			ScopedNoAAFill noAA(a_dl);
			for (const auto& f : kFaces) {
				DrawFilledQuad3D(a_dl, a_proj,
					a_corners[f[0]], a_corners[f[1]], a_corners[f[2]], a_corners[f[3]],
					a_fillCol, 0, 0.0f);
			}
		}
		if ((a_edgeCol >> 24) > 0) {
			for (const auto& e : kEdges) {
				DrawLine3D(a_dl, a_proj, a_corners[e[0]], a_corners[e[1]], a_edgeCol, a_thickness);
			}
		}
	}

	void DrawFilledAABB3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_min,
		const RE::NiPoint3& a_max,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness)
	{
		const RE::NiPoint3 c[8] = {
			{ a_min.x, a_min.y, a_min.z }, { a_max.x, a_min.y, a_min.z },
			{ a_max.x, a_max.y, a_min.z }, { a_min.x, a_max.y, a_min.z },
			{ a_min.x, a_min.y, a_max.z }, { a_max.x, a_min.y, a_max.z },
			{ a_max.x, a_max.y, a_max.z }, { a_min.x, a_max.y, a_max.z }
		};
		DrawFilledBox3D(a_dl, a_proj, c, a_fillCol, a_edgeCol, a_thickness);
	}

	void DrawFilledOBB3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_center,
		const RE::NiPoint3& a_halfExtents,
		const float         a_rot[3][3],
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness)
	{
		auto toWorld = [&](float lx, float ly, float lz) -> RE::NiPoint3 {
			return {
				a_center.x + a_rot[0][0] * lx + a_rot[0][1] * ly + a_rot[0][2] * lz,
				a_center.y + a_rot[1][0] * lx + a_rot[1][1] * ly + a_rot[1][2] * lz,
				a_center.z + a_rot[2][0] * lx + a_rot[2][1] * ly + a_rot[2][2] * lz
			};
		};
		const float        hx = a_halfExtents.x;
		const float        hy = a_halfExtents.y;
		const float        hz = a_halfExtents.z;
		const RE::NiPoint3 c[8] = {
			toWorld(-hx, -hy, -hz), toWorld(+hx, -hy, -hz), toWorld(+hx, +hy, -hz), toWorld(-hx, +hy, -hz),
			toWorld(-hx, -hy, +hz), toWorld(+hx, -hy, +hz), toWorld(+hx, +hy, +hz), toWorld(-hx, +hy, +hz)
		};
		DrawFilledBox3D(a_dl, a_proj, c, a_fillCol, a_edgeCol, a_thickness);
	}

	void DrawCellSector3D(
		ImDrawList*       a_dl,
		const CameraProj& a_proj,
		float             a_minX,
		float             a_minY,
		float             a_maxX,
		float             a_maxY,
		float             a_groundZ,
		float             a_wallHeight,
		ImU32             a_fillCol,
		ImU32             a_wallCol,
		ImU32             a_edgeCol,
		const char*       a_label)
	{
		if (!a_dl || !a_proj.valid) return;

		const float        topZ = a_groundZ + a_wallHeight;
		const RE::NiPoint3 sectorCorners[8] = {
			{ a_minX, a_minY, a_groundZ }, { a_maxX, a_minY, a_groundZ },
			{ a_maxX, a_maxY, a_groundZ }, { a_minX, a_maxY, a_groundZ },
			{ a_minX, a_minY, topZ },      { a_maxX, a_minY, topZ },
			{ a_maxX, a_maxY, topZ },      { a_minX, a_maxY, topZ }
		};
		bool anyInFront = false;
		bool anyLeftOK = false, anyRightOK = false, anyTopOK = false, anyBotOK = false;
		for (const auto& sc : sectorCorners) {
			const ClipVec c = WorldToClip(a_proj, sc);
			if (c.w >= kNearClipW) {
				anyInFront = true;
				const ImVec2 sp = ClipToScreen(a_proj, c);
				if (sp.x >= -a_proj.viewW * 0.5f) anyRightOK = true;
				if (sp.x <= a_proj.viewW * 1.5f) anyLeftOK = true;
				if (sp.y >= -a_proj.viewH * 0.5f) anyBotOK = true;
				if (sp.y <= a_proj.viewH * 1.5f) anyTopOK = true;
			}
		}
		if (!anyInFront || !anyLeftOK || !anyRightOK || !anyTopOK || !anyBotOK) {
			return;
		}

		const bool  hasWalls = a_wallHeight > 1.0f && (a_wallCol >> 24) > 0;
		const int   kSub = hasWalls ? 4 : 2;
		const float dx = (a_maxX - a_minX) / static_cast<float>(kSub);
		const float dy = (a_maxY - a_minY) / static_cast<float>(kSub);

		if ((a_fillCol >> 24) > 0) {
			ScopedNoAAFill noAA(a_dl);
			for (int ix = 0; ix < kSub; ++ix) {
				for (int iy = 0; iy < kSub; ++iy) {
					const float x0 = a_minX + static_cast<float>(ix) * dx;
					const float y0 = a_minY + static_cast<float>(iy) * dy;
					const float x1 = x0 + dx;
					const float y1 = y0 + dy;
					DrawFilledQuad3D(a_dl, a_proj,
						{ x0, y0, a_groundZ }, { x1, y0, a_groundZ },
						{ x1, y1, a_groundZ }, { x0, y1, a_groundZ },
						a_fillCol, (a_edgeCol & 0x00FFFFFFu) | 0x26000000u, 0.8f);
				}
			}
		}

		if (hasWalls) {
			for (int i = 0; i < kSub; ++i) {
				const float t0 = static_cast<float>(i);
				const float t1 = static_cast<float>(i + 1);
				DrawFilledQuad3D(a_dl, a_proj,
					{ a_minX + t0 * dx, a_minY, a_groundZ }, { a_minX + t1 * dx, a_minY, a_groundZ },
					{ a_minX + t1 * dx, a_minY, topZ }, { a_minX + t0 * dx, a_minY, topZ },
					a_wallCol, a_edgeCol, 1.4f);
				DrawFilledQuad3D(a_dl, a_proj,
					{ a_minX + t0 * dx, a_maxY, a_groundZ }, { a_minX + t1 * dx, a_maxY, a_groundZ },
					{ a_minX + t1 * dx, a_maxY, topZ }, { a_minX + t0 * dx, a_maxY, topZ },
					a_wallCol, a_edgeCol, 1.4f);
				DrawFilledQuad3D(a_dl, a_proj,
					{ a_minX, a_minY + t0 * dy, a_groundZ }, { a_minX, a_minY + t1 * dy, a_groundZ },
					{ a_minX, a_minY + t1 * dy, topZ }, { a_minX, a_minY + t0 * dy, topZ },
					a_wallCol, a_edgeCol, 1.4f);
				DrawFilledQuad3D(a_dl, a_proj,
					{ a_maxX, a_minY + t0 * dy, a_groundZ }, { a_maxX, a_minY + t1 * dy, a_groundZ },
					{ a_maxX, a_minY + t1 * dy, topZ }, { a_maxX, a_minY + t0 * dy, topZ },
					a_wallCol, a_edgeCol, 1.4f);
			}
		}

		if (a_label && a_label[0] != '\0') {
			const RE::NiPoint3 center{ (a_minX + a_maxX) * 0.5f, (a_minY + a_maxY) * 0.5f, a_groundZ + a_wallHeight * 0.6f };
			ImVec2             cpx{};
			if (ProjectPoint(a_proj, center, cpx)) {
				const ImVec2 sz = ImGui::CalcTextSize(a_label);
				const ImVec2 bmin(cpx.x - sz.x * 0.5f - 6.0f, cpx.y - sz.y * 0.5f - 3.0f);
				const ImVec2 bmax(cpx.x + sz.x * 0.5f + 6.0f, cpx.y + sz.y * 0.5f + 3.0f);
				a_dl->AddRectFilled(bmin, bmax, IM_COL32(12, 16, 22, 200), 4.0f);
				a_dl->AddRect(bmin, bmax, a_edgeCol, 4.0f);
				a_dl->AddText(ImVec2(bmin.x + 6.0f, bmin.y + 3.0f), a_edgeCol, a_label);
			}
		}
	}
}
