#pragma once

namespace Krypton::Vision::DebugDraw3D
{
	struct CameraProj
	{
		float             worldToCam[4][4]{};
		RE::NiRect<float> port{};
		float             viewW{ 0.0f };
		float             viewH{ 0.0f };
		float             portScaleX{ 0.0f };
		float             portBiasX{ 0.0f };
		float             portScaleY{ 0.0f };
		float             portBiasY{ 0.0f };
		bool              valid{ false };
	};

	struct ScopedNoAAFill
	{
		ImDrawList*     dl{ nullptr };
		ImDrawListFlags prevFlags{ ImDrawListFlags_None };

		explicit ScopedNoAAFill(ImDrawList* a_dl) noexcept : dl(a_dl)
		{
			if (dl) {
				prevFlags = dl->Flags;
				dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
			}
		}

		~ScopedNoAAFill() noexcept
		{
			if (dl) {
				dl->Flags = prevFlags;
			}
		}

		ScopedNoAAFill(const ScopedNoAAFill&) = delete;
		ScopedNoAAFill& operator=(const ScopedNoAAFill&) = delete;
	};

	CameraProj BuildCameraProj(RE::NiCamera* a_cam, float a_viewW, float a_viewH);

	bool ProjectPoint(const CameraProj& a_proj, const RE::NiPoint3& a_pt, ImVec2& a_outScreen);

	void DrawLine3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_a,
		const RE::NiPoint3& a_b,
		ImU32               a_col,
		float               a_thickness = 1.5f);

	void DrawArrow3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_from,
		const RE::NiPoint3& a_to,
		ImU32               a_col,
		float               a_thickness = 1.8f,
		const char*         a_label = nullptr);

	void DrawFilledTriangle3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_p0,
		const RE::NiPoint3& a_p1,
		const RE::NiPoint3& a_p2,
		ImU32               a_fillCol,
		ImU32               a_edgeCol = 0,
		float               a_thickness = 1.0f);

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
		ImU32               a_linkCol);

	void DrawFilledQuad3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_p0,
		const RE::NiPoint3& a_p1,
		const RE::NiPoint3& a_p2,
		const RE::NiPoint3& a_p3,
		ImU32               a_fillCol,
		ImU32               a_edgeCol = 0,
		float               a_thickness = 1.0f);

	void DrawFilledBox3D(
		ImDrawList*        a_dl,
		const CameraProj&  a_proj,
		const RE::NiPoint3 a_corners[8],
		ImU32              a_fillCol,
		ImU32              a_edgeCol,
		float              a_thickness = 1.3f);

	void DrawFilledAABB3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_min,
		const RE::NiPoint3& a_max,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness = 1.3f);

	void DrawFilledOBB3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_center,
		const RE::NiPoint3& a_halfExtents,
		const float         a_rot[3][3],
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness = 1.3f);

	void DrawFilledDisc3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_center,
		float               a_radius,
		int                 a_segments,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness = 1.3f);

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
		float               a_thickness = 1.6f,
		bool                a_drawGazeAxis = true);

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
		float               a_thickness = 1.5f);

	void DrawFilledSphere3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_center,
		float               a_radius,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness = 1.2f);

	void DrawFilledCapsule3D(
		ImDrawList*         a_dl,
		const CameraProj&   a_proj,
		const RE::NiPoint3& a_a,
		const RE::NiPoint3& a_b,
		float               a_radius,
		ImU32               a_fillCol,
		ImU32               a_edgeCol,
		float               a_thickness = 1.3f);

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
		const char*       a_label = nullptr);
}