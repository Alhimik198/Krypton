#pragma once

#include "Vision/DebugDraw3D.h"

namespace Krypton::Vision::DebugDraw3D::Detail
{
	struct ClipVec
	{
		float x, y, z, w;
	};

	inline constexpr float kNearClipW = 0.25f;

	inline ClipVec WorldToClip(const CameraProj& a_proj, const RE::NiPoint3& a_p) noexcept
	{
		const auto& m = a_proj.worldToCam;
		return {
			m[0][0] * a_p.x + m[0][1] * a_p.y + m[0][2] * a_p.z + m[0][3],
			m[1][0] * a_p.x + m[1][1] * a_p.y + m[1][2] * a_p.z + m[1][3],
			m[2][0] * a_p.x + m[2][1] * a_p.y + m[2][2] * a_p.z + m[2][3],
			m[3][0] * a_p.x + m[3][1] * a_p.y + m[3][2] * a_p.z + m[3][3]
		};
	}

	inline ImVec2 ClipToScreen(const CameraProj& a_proj, const ClipVec& a_c) noexcept
	{
		const float invW = 1.0f / a_c.w;
		const float ndcX = a_c.x * invW;
		const float ndcY = a_c.y * invW;
		return ImVec2(
			ndcX * a_proj.portScaleX + a_proj.portBiasX,
			ndcY * a_proj.portScaleY + a_proj.portBiasY);
	}

	inline bool ClipSegmentToNear(ClipVec& a_a, ClipVec& a_b) noexcept
	{
		const bool aIn = a_a.w >= kNearClipW;
		const bool bIn = a_b.w >= kNearClipW;
		if (!aIn && !bIn) {
			return false;
		}
		if (aIn && bIn) {
			return true;
		}
		const float denom = (a_b.w - a_a.w);
		if (std::abs(denom) < 1e-6f) {
			return false;
		}
		const float   t = (kNearClipW - a_a.w) / denom;
		const ClipVec hit{
			a_a.x + t * (a_b.x - a_a.x),
			a_a.y + t * (a_b.y - a_a.y),
			a_a.z + t * (a_b.z - a_a.z),
			kNearClipW
		};
		if (!aIn) {
			a_a = hit;
		} else {
			a_b = hit;
		}
		return true;
	}

	inline int ClipPolyToNear(const ClipVec* a_in, int a_inCount, ClipVec* a_out, int a_maxOut) noexcept
	{
		if (a_inCount < 3 || a_maxOut < a_inCount + 4) {
			return 0;
		}
		int     outCount = 0;
		ClipVec prev = a_in[a_inCount - 1];
		bool    prevIn = prev.w >= kNearClipW;

		for (int i = 0; i < a_inCount; ++i) {
			const ClipVec cur = a_in[i];
			const bool    curIn = cur.w >= kNearClipW;

			if (curIn != prevIn) {
				const float denom = cur.w - prev.w;
				if (std::abs(denom) > 1e-6f && outCount < a_maxOut) {
					const float t = (kNearClipW - prev.w) / denom;
					a_out[outCount++] = {
						prev.x + t * (cur.x - prev.x),
						prev.y + t * (cur.y - prev.y),
						prev.z + t * (cur.z - prev.z),
						kNearClipW
					};
				}
			}
			if (curIn && outCount < a_maxOut) {
				a_out[outCount++] = cur;
			}
			prev = cur;
			prevIn = curIn;
		}
		return outCount;
	}

	inline bool AnyScreenInViewport(const ImVec2* a_pts, int a_count, float a_vw, float a_vh) noexcept
	{
		float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
		for (int i = 0; i < a_count; ++i) {
			minX = std::min(minX, a_pts[i].x);
			minY = std::min(minY, a_pts[i].y);
			maxX = std::max(maxX, a_pts[i].x);
			maxY = std::max(maxY, a_pts[i].y);
		}
		return maxX >= -a_vw * 0.5f && minX <= a_vw * 1.5f &&
		       maxY >= -a_vh * 0.5f && minY <= a_vh * 1.5f;
	}
}
