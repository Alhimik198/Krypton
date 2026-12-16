#include "UI/TransformGizmo.h"
#include "Building/PlacementStore.h"
#include "Core/MainTask.h"

#include "UI/Theme.h"

#include <cmath>
#include <numbers>

namespace Krypton::UI
{
	namespace
	{
		constexpr float kAxisHitRadiusPx = 12.0f;
		constexpr float kRingHitRadiusPx = 11.0f;
		constexpr float kCenterHitRadiusPx = 13.0f;

		RE::NiCamera* ResolveActiveNiCamera()
		{
			if (auto* cam = RE::Main::WorldRootCamera(); cam) {
				return cam;
			}
			if (const auto* pc = RE::PlayerCamera::GetSingleton(); pc && pc->cameraRoot) {
				RE::NiAVObject* obj = pc->cameraRoot.get();
				// Iterative small BFS over camera root children
				std::vector<RE::NiAVObject*> stack{ obj };
				while (!stack.empty()) {
					auto* cur = stack.back();
					stack.pop_back();
					if (!cur) continue;
					if (auto* nc = netimmerse_cast<RE::NiCamera*>(cur); nc) {
						return nc;
					}
					if (auto* node = cur->AsNode(); node) {
						for (const auto& ch : node->GetChildren()) {
							if (ch) stack.push_back(ch.get());
						}
					}
				}
			}
			return nullptr;
		}

		bool ProjectWorldPoint(
			RE::NiCamera*       a_cam,
			const RE::NiPoint3& a_pt,
			float               a_vw,
			float               a_vh,
			ImVec2&             a_outScreen,
			float&              a_outDepth)
		{
			if (!a_cam || a_vw <= 1.0f || a_vh <= 1.0f) {
				return false;
			}
			float sx = 0.0f, sy = 0.0f, sz = 0.0f;
			if (!RE::NiCamera::WorldPtToScreenPt3(a_cam->GetRuntimeData().worldToCam, a_cam->GetRuntimeData2().port,
					a_pt, sx, sy, sz, 1e-5f)) {
				return false;
			}
			if (sz <= 0.0f) {
				return false;
			}
			a_outScreen = ImVec2(sx * a_vw, (1.0f - sy) * a_vh);
			a_outDepth = sz;
			return true;
		}

		RE::NiPoint3 NormalizeVec(const RE::NiPoint3& a_v, const RE::NiPoint3& a_fallback = { 1.0f, 0.0f, 0.0f })
		{
			const float len = a_v.Length();
			if (len < 1e-5f) {
				return a_fallback;
			}
			return a_v / len;
		}

		RE::NiPoint3 CrossVec(const RE::NiPoint3& a, const RE::NiPoint3& b)
		{
			return {
				a.y * b.z - a.z * b.y,
				a.z * b.x - a.x * b.z,
				a.x * b.y - a.y * b.x
			};
		}

		// Rodrigues rotation of v around unit axis k by angleRad
		RE::NiPoint3 RotateAroundAxis(const RE::NiPoint3& a_v, const RE::NiPoint3& a_k, float a_rad)
		{
			const float c = std::cosf(a_rad);
			const float s = std::sinf(a_rad);
			return a_v * c + CrossVec(a_k, a_v) * s + a_k * (a_k.Dot(a_v) * (1.0f - c));
		}

		float DistPointToSegment2D(const ImVec2& p, const ImVec2& a, const ImVec2& b)
		{
			const float dx = b.x - a.x;
			const float dy = b.y - a.y;
			const float lenSq = dx * dx + dy * dy;
			if (lenSq < 1e-4f) {
				return std::hypotf(p.x - a.x, p.y - a.y);
			}
			const float t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / lenSq, 0.0f, 1.0f);
			const float px = a.x + t * dx;
			const float py = a.y + t * dy;
			return std::hypotf(p.x - px, p.y - py);
		}

		float Dist2D(const ImVec2& a, const ImVec2& b)
		{
			return std::hypotf(a.x - b.x, a.y - b.y);
		}

		bool PointInConvexQuad(const ImVec2& p, const ImVec2& a, const ImVec2& b, const ImVec2& c, const ImVec2& d)
		{
			auto cross2 = [](const ImVec2& o, const ImVec2& u, const ImVec2& v) {
				return (u.x - o.x) * (v.y - o.y) - (u.y - o.y) * (v.x - o.x);
			};
			const float s1 = cross2(p, a, b);
			const float s2 = cross2(p, b, c);
			const float s3 = cross2(p, c, d);
			const float s4 = cross2(p, d, a);
			const bool  hasNeg = (s1 < 0) || (s2 < 0) || (s3 < 0) || (s4 < 0);
			const bool  hasPos = (s1 > 0) || (s2 > 0) || (s3 > 0) || (s4 > 0);
			return !(hasNeg && hasPos);
		}

		float SnapValue(float a_val, float a_step)
		{
			if (a_step <= 1e-5f) {
				return a_val;
			}
			return std::round(a_val / a_step) * a_step;
		}

		float WrapAngleDeg(float a_deg)
		{
			while (a_deg > 180.0f) a_deg -= 360.0f;
			while (a_deg < -180.0f) a_deg += 360.0f;
			return a_deg;
		}

		void ComputeLocalOrWorldAxes(
			const Runtime::TransformRule& a_rule,
			TransformGizmo::GizmoSpace    a_space,
			RE::NiPoint3&                 a_outX,
			RE::NiPoint3&                 a_outY,
			RE::NiPoint3&                 a_outZ)
		{
			if (a_space == TransformGizmo::GizmoSpace::World) {
				a_outX = { 1.0f, 0.0f, 0.0f };
				a_outY = { 0.0f, 1.0f, 0.0f };
				a_outZ = { 0.0f, 0.0f, 1.0f };
				return;
			}
			RE::NiMatrix3 rotMat;
			rotMat.SetEulerAnglesXYZ(
				RE::deg_to_rad(a_rule.rotX),
				RE::deg_to_rad(a_rule.rotY),
				RE::deg_to_rad(a_rule.rotZ));
			a_outX = NormalizeVec({ rotMat.entry[0][0], rotMat.entry[1][0], rotMat.entry[2][0] }, { 1.0f, 0.0f, 0.0f });
			a_outY = NormalizeVec({ rotMat.entry[0][1], rotMat.entry[1][1], rotMat.entry[2][1] }, { 0.0f, 1.0f, 0.0f });
			a_outZ = NormalizeVec({ rotMat.entry[0][2], rotMat.entry[1][2], rotMat.entry[2][2] }, { 0.0f, 0.0f, 1.0f });
		}

		ImU32 HandleColor(TransformGizmo::GizmoHandle a_handle, bool a_hot)
		{
			if (a_hot) {
				return IM_COL32(255, 148, 42, 255);  // Vivid burnt orange highlight
			}
			switch (a_handle) {
			case TransformGizmo::GizmoHandle::AxisX: return IM_COL32(236, 76, 76, 235);
			case TransformGizmo::GizmoHandle::AxisY: return IM_COL32(72, 206, 112, 235);
			case TransformGizmo::GizmoHandle::AxisZ: return IM_COL32(74, 158, 255, 235);
			case TransformGizmo::GizmoHandle::PlaneXY: return IM_COL32(232, 107, 26, 170);
			case TransformGizmo::GizmoHandle::ScreenFree:
			case TransformGizmo::GizmoHandle::ScaleUniform: return IM_COL32(238, 118, 34, 240);
			default: return IM_COL32(235, 235, 235, 220);
			}
		}

		void DrawFloatingPill(ImDrawList* a_dl, const ImVec2& a_pos, std::string_view a_text)
		{
			const ImVec2 sz = ImGui::CalcTextSize(a_text.data(), a_text.data() + a_text.size());
			const ImVec2 mn(a_pos.x + 14.0f, a_pos.y - sz.y - 14.0f);
			const ImVec2 mx(mn.x + sz.x + 14.0f, mn.y + sz.y + 8.0f);
			a_dl->AddRectFilled(mn, mx, IM_COL32(18, 19, 22, 230), 6.0f);
			a_dl->AddRect(mn, mx, IM_COL32(232, 107, 26, 240), 6.0f, 0, 1.5f);
			a_dl->AddText(ImVec2(mn.x + 7.0f, mn.y + 4.0f), IM_COL32(248, 248, 250, 255),
				a_text.data(), a_text.data() + a_text.size());
		}
	}

	TransformGizmo* TransformGizmo::GetSingleton()
	{
		static TransformGizmo instance;
		return &instance;
	}

	void TransformGizmo::ResetDrag()
	{
		dragging_ = false;
		activeHandle_ = GizmoHandle::None;
		hoveredHandle_ = GizmoHandle::None;
		dragRefID_ = 0;
		dragDispatchedPreview_ = false;
	}

	bool TransformGizmo::GetLiveDragRule(RE::FormID a_refID, Runtime::TransformRule& a_out) const
	{
		if (dragging_ && dragRefID_ == a_refID && a_refID != 0) {
			a_out = dragCurrentRule_;
			return true;
		}
		return false;
	}

	void TransformGizmo::DispatchTransformPreview(const Runtime::TransformRule& a_rule, bool a_force, bool a_commit)
	{
		if (!a_force && taskPending_.exchange(true, std::memory_order_acq_rel)) {
			return;
		}
		const Runtime::TransformRule copy = a_rule;
		const bool                   isLiveDrag = !a_commit;
		Core::QueueMainTask([this, copy, isLiveDrag]() {
			Preview::PreviewSession::GetSingleton()->PreviewTransform(copy, isLiveDrag);
			taskPending_.store(false, std::memory_order_release);
		});
	}

	bool TransformGizmo::RenderAndHandleInput(
		const Preview::SessionSnapshot& a_snap,
		float                           a_viewportW,
		float                           a_viewportH,
		bool                            a_canInteract)
	{
		const bool shouldShow =
			a_snap.active &&
			(a_snap.report.isSafeToSwap || Building::PlacementStore::GetSingleton()->FindByRef(a_snap.report.refFormID)) &&
			mode_ != GizmoMode::Off &&
			(transformTabVisible_ || pinVisible_);

		if (!shouldShow) {
			if (dragging_) {
				ResetDrag();
			} else {
				hoveredHandle_ = GizmoHandle::None;
			}
			return false;
		}

		if (dragging_ && dragRefID_ != a_snap.report.refFormID) {
			ResetDrag();
		}

		auto* cam = ResolveActiveNiCamera();
		if (!cam) {
			hoveredHandle_ = GizmoHandle::None;
			return false;
		}

		const Runtime::TransformRule& refRule =
			(dragging_ && dragRefID_ == a_snap.report.refFormID) ? dragCurrentRule_ : a_snap.activeTransform;

		RE::NiPoint3 origin{ refRule.posX, refRule.posY, refRule.posZ };
		if (origin.SqrLength() < 0.01f && a_snap.hasTargetWorldPos) {
			origin = a_snap.targetWorldPos;
		}

		ImVec2 orig2D{};
		float  origDepth = 0.0f;
		if (!ProjectWorldPoint(cam, origin, a_viewportW, a_viewportH, orig2D, origDepth)) {
			if (!dragging_) {
				hoveredHandle_ = GizmoHandle::None;
			}
			return dragging_;
		}

		const float camDist = (origin - cam->world.translate).Length();
		const float armLen = dragging_ ? dragArmLen_ : std::clamp(camDist * 0.17f, 12.0f, 220.0f);

		RE::NiPoint3 axX, axY, axZ;
		ComputeLocalOrWorldAxes(refRule, space_, axX, axY, axZ);

		ImDrawList* bg = ImGui::GetBackgroundDrawList();
		const ImGuiIO& io = ImGui::GetIO();
		const ImVec2   mouse = io.MousePos;
		const bool     lmbDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
		const bool     lmbClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
		const bool     fineMod = (::GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
		const bool     snapMod = snapEnabled_ || ((::GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
		const float    fineMult = fineMod ? 0.25f : 1.0f;

		// Stop active drag immediately if mouse button is released -> final Havok/MoveTo commit
		if (dragging_ && !lmbDown) {
			if (dragDispatchedPreview_) {
				DispatchTransformPreview(dragCurrentRule_, true, true);
			}
			dragging_ = false;
			activeHandle_ = GizmoHandle::None;
			dragDispatchedPreview_ = false;
		}

		hoveredHandle_ = GizmoHandle::None;
		std::string dragLabel;

		if (mode_ == GizmoMode::Move) {
			ImVec2 tipX{}, tipY{}, tipZ{};
			float  dX = 0.0f, dY = 0.0f, dZ = 0.0f;
			const bool okX = ProjectWorldPoint(cam, origin + axX * armLen, a_viewportW, a_viewportH, tipX, dX);
			const bool okY = ProjectWorldPoint(cam, origin + axY * armLen, a_viewportW, a_viewportH, tipY, dY);
			const bool okZ = ProjectWorldPoint(cam, origin + axZ * armLen, a_viewportW, a_viewportH, tipZ, dZ);

			// XY floor plane quad
			const float p0 = 0.22f * armLen;
			const float p1 = 0.44f * armLen;
			ImVec2 q0{}, q1{}, q2{}, q3{};
			float  qd = 0.0f;
			const bool okQuad =
				ProjectWorldPoint(cam, origin + axX * p0 + axY * p0, a_viewportW, a_viewportH, q0, qd) &&
				ProjectWorldPoint(cam, origin + axX * p1 + axY * p0, a_viewportW, a_viewportH, q1, qd) &&
				ProjectWorldPoint(cam, origin + axX * p1 + axY * p1, a_viewportW, a_viewportH, q2, qd) &&
				ProjectWorldPoint(cam, origin + axX * p0 + axY * p1, a_viewportW, a_viewportH, q3, qd);

			// Hit testing (only when not dragging and cursor is in scene)
			if (!dragging_ && a_canInteract) {
				if (Dist2D(mouse, orig2D) <= kCenterHitRadiusPx) {
					hoveredHandle_ = GizmoHandle::ScreenFree;
				} else if (okQuad && PointInConvexQuad(mouse, q0, q1, q2, q3)) {
					hoveredHandle_ = GizmoHandle::PlaneXY;
				} else {
					float bestDist = kAxisHitRadiusPx;
					if (okX) {
						const float d = DistPointToSegment2D(mouse, orig2D, tipX);
						if (d < bestDist) { bestDist = d; hoveredHandle_ = GizmoHandle::AxisX; }
					}
					if (okY) {
						const float d = DistPointToSegment2D(mouse, orig2D, tipY);
						if (d < bestDist) { bestDist = d; hoveredHandle_ = GizmoHandle::AxisY; }
					}
					if (okZ) {
						const float d = DistPointToSegment2D(mouse, orig2D, tipZ);
						if (d < bestDist) { bestDist = d; hoveredHandle_ = GizmoHandle::AxisZ; }
					}
				}

				if (hoveredHandle_ != GizmoHandle::None && lmbClicked) {
					dragging_ = true;
					activeHandle_ = hoveredHandle_;
					dragRefID_ = a_snap.report.refFormID;
					dragStartMouse_ = mouse;
					dragStartRule_ = refRule;
					dragStartRule_.hasTransform = true;
					dragStartRule_.enabled = true;
					dragCurrentRule_ = dragStartRule_;
					dragArmLen_ = armLen;
					dragOrigin2D_ = orig2D;
					dragBasisXWorld_ = axX;
					dragBasisYWorld_ = axY;
					dragBasisX2D_ = okX ? ImVec2(tipX.x - orig2D.x, tipX.y - orig2D.y) : ImVec2(1.0f, 0.0f);
					dragBasisY2D_ = okY ? ImVec2(tipY.x - orig2D.x, tipY.y - orig2D.y) : ImVec2(0.0f, -1.0f);
					if (activeHandle_ == GizmoHandle::AxisX) {
						dragAxisWorld_ = axX;
						dragAxisScreen_ = dragBasisX2D_;
					} else if (activeHandle_ == GizmoHandle::AxisY) {
						dragAxisWorld_ = axY;
						dragAxisScreen_ = dragBasisY2D_;
					} else if (activeHandle_ == GizmoHandle::AxisZ) {
						dragAxisWorld_ = axZ;
						dragAxisScreen_ = okZ ? ImVec2(tipZ.x - orig2D.x, tipZ.y - orig2D.y) : ImVec2(0.0f, -1.0f);
					} else if (activeHandle_ == GizmoHandle::ScreenFree) {
						const RE::NiPoint3 fwd = NormalizeVec(origin - cam->world.translate, { 0.0f, 1.0f, 0.0f });
						dragCamRight_ = NormalizeVec(CrossVec(fwd, { 0.0f, 0.0f, 1.0f }), { 1.0f, 0.0f, 0.0f });
						dragCamUp_ = NormalizeVec(CrossVec(dragCamRight_, fwd), { 0.0f, 0.0f, 1.0f });
						ImVec2 pr{};
						float  pd = 0.0f;
						if (ProjectWorldPoint(cam, origin + dragCamRight_ * 20.0f, a_viewportW, a_viewportH, pr, pd)) {
							dragPxPerUnit_ = std::max(0.25f, Dist2D(orig2D, pr) / 20.0f);
						} else {
							dragPxPerUnit_ = 2.0f;
						}
					}
					dragDispatchedPreview_ = false;
				}
			}

			// Active move drag update
			if (dragging_) {
				const ImVec2 dMouse(mouse.x - dragStartMouse_.x, mouse.y - dragStartMouse_.y);
				RE::NiPoint3 deltaWorld{};
				if (activeHandle_ == GizmoHandle::AxisX || activeHandle_ == GizmoHandle::AxisY || activeHandle_ == GizmoHandle::AxisZ) {
					const float lenSq = std::max(64.0f, dragAxisScreen_.x * dragAxisScreen_.x + dragAxisScreen_.y * dragAxisScreen_.y);
					const float t = (dMouse.x * dragAxisScreen_.x + dMouse.y * dragAxisScreen_.y) / lenSq;
					float       dist = t * dragArmLen_ * fineMult;
					if (snapMod) dist = SnapValue(dist, snapMoveStep_);
					deltaWorld = dragAxisWorld_ * dist;
					const char* axLbl = activeHandle_ == GizmoHandle::AxisX ? "X" : (activeHandle_ == GizmoHandle::AxisY ? "Y" : "Z");
					dragLabel = std::format("Move {}: {:+.1f}", axLbl, dist);
				} else if (activeHandle_ == GizmoHandle::PlaneXY) {
					const float det = dragBasisX2D_.x * dragBasisY2D_.y - dragBasisX2D_.y * dragBasisY2D_.x;
					if (std::abs(det) > 25.0f) {
						float tx = (dMouse.x * dragBasisY2D_.y - dMouse.y * dragBasisY2D_.x) / det;
						float ty = (dragBasisX2D_.x * dMouse.y - dragBasisX2D_.y * dMouse.x) / det;
						tx = std::clamp(tx, -25.0f, 25.0f) * dragArmLen_ * fineMult;
						ty = std::clamp(ty, -25.0f, 25.0f) * dragArmLen_ * fineMult;
						if (snapMod) {
							tx = SnapValue(tx, snapMoveStep_);
							ty = SnapValue(ty, snapMoveStep_);
						}
						deltaWorld = dragBasisXWorld_ * tx + dragBasisYWorld_ * ty;
						dragLabel = std::format("Move XY: {:+.1f}, {:+.1f}", tx, ty);
					}
				} else if (activeHandle_ == GizmoHandle::ScreenFree) {
					float uRight = (dMouse.x / dragPxPerUnit_) * fineMult;
					float uUp = (-dMouse.y / dragPxPerUnit_) * fineMult;
					if (snapMod) {
						uRight = SnapValue(uRight, snapMoveStep_);
						uUp = SnapValue(uUp, snapMoveStep_);
					}
					deltaWorld = dragCamRight_ * uRight + dragCamUp_ * uUp;
					dragLabel = std::format("Move: ({:+.1f}, {:+.1f}, {:+.1f})", deltaWorld.x, deltaWorld.y, deltaWorld.z);
				}

				if (std::hypot(dMouse.x, dMouse.y) >= 2.0f || dragDispatchedPreview_) {
					dragCurrentRule_.posX = dragStartRule_.posX + deltaWorld.x;
					dragCurrentRule_.posY = dragStartRule_.posY + deltaWorld.y;
					dragCurrentRule_.posZ = dragStartRule_.posZ + deltaWorld.z;
					dragCurrentRule_.hasTransform = true;
					dragCurrentRule_.enabled = true;
					dragDispatchedPreview_ = true;
					DispatchTransformPreview(dragCurrentRule_, false, false);
				}
			}

			// Draw Move Gizmo
			const GizmoHandle hot = dragging_ ? activeHandle_ : hoveredHandle_;
			if (okQuad) {
				const bool qHot = (hot == GizmoHandle::PlaneXY);
				bg->AddQuadFilled(q0, q1, q2, q3, qHot ? IM_COL32(245, 126, 46, 120) : IM_COL32(232, 107, 26, 48));
				bg->AddQuad(q0, q1, q2, q3, HandleColor(GizmoHandle::PlaneXY, qHot), qHot ? 2.2f : 1.3f);
			}

			auto drawAxisArrow = [&](bool ok, const ImVec2& tip, GizmoHandle h, const char* lbl) {
				if (!ok) return;
				const bool  isHot = (hot == h);
				const ImU32 col = HandleColor(h, isHot);
				const float thick = isHot ? 4.2f : 2.8f;
				bg->AddLine(orig2D, tip, IM_COL32(0, 0, 0, 175), thick + 2.2f);
				bg->AddLine(orig2D, tip, col, thick);

				const float dx = tip.x - orig2D.x;
				const float dy = tip.y - orig2D.y;
				const float len = std::hypot(dx, dy);
				if (len > 12.0f) {
					const float ux = dx / len, uy = dy / len;
					const float px = -uy, py = ux;
					const float headL = isHot ? 14.0f : 11.0f;
					const float headW = isHot ? 6.0f : 4.8f;
					const ImVec2 base(tip.x - ux * headL, tip.y - uy * headL);
					bg->AddTriangleFilled(tip, ImVec2(base.x + px * headW, base.y + py * headW),
						ImVec2(base.x - px * headW, base.y - py * headW), col);
					bg->AddText(ImVec2(tip.x + ux * 10.0f - 4.0f, tip.y + uy * 10.0f - 7.0f), col, lbl);
				}
			};
			drawAxisArrow(okX, tipX, GizmoHandle::AxisX, "X");
			drawAxisArrow(okY, tipY, GizmoHandle::AxisY, "Y");
			drawAxisArrow(okZ, tipZ, GizmoHandle::AxisZ, "Z");

			const bool cHot = (hot == GizmoHandle::ScreenFree);
			bg->AddCircleFilled(orig2D, cHot ? 9.5f : 7.5f, cHot ? IM_COL32(255, 140, 42, 240) : IM_COL32(24, 25, 29, 225), 20);
			bg->AddCircle(orig2D, cHot ? 9.5f : 7.5f, IM_COL32(232, 107, 26, 255), 20, 2.2f);
		} else if (mode_ == GizmoMode::Rotate) {
			constexpr int   kSegs = 48;
			const float     rad = armLen * 0.85f;
			const RE::NiPoint3 toCam = NormalizeVec(cam->world.translate - origin, { 0.0f, 0.0f, 1.0f });

			struct RingSpec
			{
				GizmoHandle  handle;
				RE::NiPoint3 axis;
				RE::NiPoint3 u;
				RE::NiPoint3 v;
			};
			const RingSpec rings[3] = {
				{ GizmoHandle::AxisX, axX, axY, axZ },
				{ GizmoHandle::AxisY, axY, axZ, axX },
				{ GizmoHandle::AxisZ, axZ, axX, axY }
			};

			ImVec2 ringPts[3][kSegs + 1]{};
			bool   ringPtOk[3][kSegs + 1]{};
			bool   ringPtFront[3][kSegs + 1]{};

			for (int ri = 0; ri < 3; ++ri) {
				for (int s = 0; s <= kSegs; ++s) {
					const float theta = (static_cast<float>(s) / static_cast<float>(kSegs)) * 2.0f * std::numbers::pi_v<float>;
					const RE::NiPoint3 offset = (rings[ri].u * std::cosf(theta) + rings[ri].v * std::sinf(theta)) * rad;
					ringPtFront[ri][s] = offset.Dot(toCam) >= -0.05f * rad;
					float depth = 0.0f;
					ringPtOk[ri][s] = ProjectWorldPoint(cam, origin + offset, a_viewportW, a_viewportH, ringPts[ri][s], depth);
				}
			}

			if (!dragging_ && a_canInteract) {
				float bestDist = kRingHitRadiusPx;
				for (int ri = 0; ri < 3; ++ri) {
					for (int s = 0; s < kSegs; ++s) {
						if (!ringPtOk[ri][s] || !ringPtOk[ri][s + 1]) continue;
						const float d = DistPointToSegment2D(mouse, ringPts[ri][s], ringPts[ri][s + 1]);
						if (d < bestDist) {
							bestDist = d;
							hoveredHandle_ = rings[ri].handle;
						}
					}
				}
				if (hoveredHandle_ != GizmoHandle::None && lmbClicked) {
					const int ri = hoveredHandle_ == GizmoHandle::AxisX ? 0 : (hoveredHandle_ == GizmoHandle::AxisY ? 1 : 2);
					dragging_ = true;
					activeHandle_ = hoveredHandle_;
					dragRefID_ = a_snap.report.refFormID;
					dragStartMouse_ = mouse;
					dragStartRule_ = refRule;
					dragStartRule_.hasTransform = true;
					dragStartRule_.enabled = true;
					dragCurrentRule_ = dragStartRule_;
					dragArmLen_ = armLen;
					dragOrigin2D_ = orig2D;
					dragPrevAngle_ = std::atan2f(mouse.y - orig2D.y, mouse.x - orig2D.x);
					dragAccumAngle_ = 0.0f;
					dragAngleSign_ = 1.0f;

					// Verify empirical screen-space rotation direction for +delta Euler angle
					const float epsDeg = 5.0f;
					RE::NiPoint3 probe = rings[ri].u * rad;
					RE::NiPoint3 probeRot = RotateAroundAxis(probe, rings[ri].axis, RE::deg_to_rad(epsDeg));
					ImVec2 s0{}, s1{};
					float  d0 = 0.0f, d1 = 0.0f;
					if (ProjectWorldPoint(cam, origin + probe, a_viewportW, a_viewportH, s0, d0) &&
						ProjectWorldPoint(cam, origin + probeRot, a_viewportW, a_viewportH, s1, d1)) {
						float da = std::atan2f(s1.y - orig2D.y, s1.x - orig2D.x) - std::atan2f(s0.y - orig2D.y, s0.x - orig2D.x);
						while (da > std::numbers::pi_v<float>) da -= 2.0f * std::numbers::pi_v<float>;
						while (da < -std::numbers::pi_v<float>) da += 2.0f * std::numbers::pi_v<float>;
						if (std::abs(da) > 1e-4f) {
							// Skyrim SetEulerAnglesXYZ applies opposite yaw sign on Z in display, keep consistent with mouse follow
							dragAngleSign_ = (da >= 0.0f) ? 1.0f : -1.0f;
						}
					}
					dragDispatchedPreview_ = false;
				}
			}

			if (dragging_) {
				const float curA = std::atan2f(mouse.y - dragOrigin2D_.y, mouse.x - dragOrigin2D_.x);
				float       stepA = curA - dragPrevAngle_;
				while (stepA > std::numbers::pi_v<float>) stepA -= 2.0f * std::numbers::pi_v<float>;
				while (stepA < -std::numbers::pi_v<float>) stepA += 2.0f * std::numbers::pi_v<float>;
				dragPrevAngle_ = curA;
				dragAccumAngle_ += RE::rad_to_deg(stepA) * fineMult * dragAngleSign_;

				float appliedDeg = dragAccumAngle_;
				if (snapMod) {
					appliedDeg = SnapValue(appliedDeg, snapRotDeg_);
				}

				if (std::abs(dragAccumAngle_) > 0.25f || dragDispatchedPreview_) {
					const int ri = activeHandle_ == GizmoHandle::AxisX ? 0 : (activeHandle_ == GizmoHandle::AxisY ? 1 : 2);
					const char* lbl = ri == 0 ? "X" : (ri == 1 ? "Y" : "Z");
					const float rad = RE::deg_to_rad(appliedDeg);

					RE::NiMatrix3 startMat;
					startMat.SetEulerAnglesXYZ(
						RE::deg_to_rad(dragStartRule_.rotX),
						RE::deg_to_rad(dragStartRule_.rotY),
						RE::deg_to_rad(dragStartRule_.rotZ));

					const RE::NiPoint3 c0 = RotateAroundAxis({ startMat.entry[0][0], startMat.entry[1][0], startMat.entry[2][0] }, rings[ri].axis, rad);
					const RE::NiPoint3 c1 = RotateAroundAxis({ startMat.entry[0][1], startMat.entry[1][1], startMat.entry[2][1] }, rings[ri].axis, rad);
					const RE::NiPoint3 c2 = RotateAroundAxis({ startMat.entry[0][2], startMat.entry[1][2], startMat.entry[2][2] }, rings[ri].axis, rad);

					RE::NiMatrix3 newMat;
					newMat.entry[0][0] = c0.x; newMat.entry[1][0] = c0.y; newMat.entry[2][0] = c0.z;
					newMat.entry[0][1] = c1.x; newMat.entry[1][1] = c1.y; newMat.entry[2][1] = c1.z;
					newMat.entry[0][2] = c2.x; newMat.entry[1][2] = c2.y; newMat.entry[2][2] = c2.z;

					float rx = 0.0f, ry = 0.0f, rz = 0.0f;
					newMat.ToEulerAnglesXYZ(rx, ry, rz);

					dragCurrentRule_ = dragStartRule_;
					dragCurrentRule_.rotX = WrapAngleDeg(RE::rad_to_deg(rx));
					dragCurrentRule_.rotY = WrapAngleDeg(RE::rad_to_deg(ry));
					dragCurrentRule_.rotZ = WrapAngleDeg(RE::rad_to_deg(rz));

					dragLabel = std::format("Rot {}: {:+.1f} deg", lbl, appliedDeg);
					dragDispatchedPreview_ = true;
					DispatchTransformPreview(dragCurrentRule_, false, false);
				}
			}

			const GizmoHandle hot = dragging_ ? activeHandle_ : hoveredHandle_;
			for (int ri = 0; ri < 3; ++ri) {
				const bool  isHot = (hot == rings[ri].handle);
				const ImU32 baseCol = HandleColor(rings[ri].handle, isHot);
				const ImU32 dimCol = (baseCol & 0x00FFFFFFu) | IM_COL32(0, 0, 0, isHot ? 140 : 65);
				for (int s = 0; s < kSegs; ++s) {
					if (!ringPtOk[ri][s] || !ringPtOk[ri][s + 1]) continue;
					const bool  front = ringPtFront[ri][s] && ringPtFront[ri][s + 1];
					const float thick = isHot ? (front ? 3.8f : 2.2f) : (front ? 2.6f : 1.4f);
					bg->AddLine(ringPts[ri][s], ringPts[ri][s + 1], front ? baseCol : dimCol, thick);
				}
			}
			bg->AddCircleFilled(orig2D, 4.5f, IM_COL32(238, 118, 34, 235), 16);
		} else if (mode_ == GizmoMode::Scale) {
			const float scalePreviewMult =
				(dragging_ && dragStartRule_.scale > 0.01f) ?
					std::clamp(dragCurrentRule_.scale / dragStartRule_.scale, 0.35f, 2.5f) :
					1.0f;
			const float drawArm = armLen * 0.85f * scalePreviewMult;

			ImVec2 tipX{}, tipY{}, tipZ{};
			float  d = 0.0f;
			const bool okX = ProjectWorldPoint(cam, origin + axX * drawArm, a_viewportW, a_viewportH, tipX, d);
			const bool okY = ProjectWorldPoint(cam, origin + axY * drawArm, a_viewportW, a_viewportH, tipY, d);
			const bool okZ = ProjectWorldPoint(cam, origin + axZ * drawArm, a_viewportW, a_viewportH, tipZ, d);

			if (!dragging_ && a_canInteract) {
				if (Dist2D(mouse, orig2D) <= 16.0f ||
					(okX && DistPointToSegment2D(mouse, orig2D, tipX) <= kAxisHitRadiusPx) ||
					(okY && DistPointToSegment2D(mouse, orig2D, tipY) <= kAxisHitRadiusPx) ||
					(okZ && DistPointToSegment2D(mouse, orig2D, tipZ) <= kAxisHitRadiusPx)) {
					hoveredHandle_ = GizmoHandle::ScaleUniform;
				}
				if (hoveredHandle_ == GizmoHandle::ScaleUniform && lmbClicked) {
					dragging_ = true;
					activeHandle_ = GizmoHandle::ScaleUniform;
					dragRefID_ = a_snap.report.refFormID;
					dragStartMouse_ = mouse;
					dragStartRule_ = refRule;
					dragStartRule_.hasTransform = true;
					dragStartRule_.enabled = true;
					dragCurrentRule_ = dragStartRule_;
					dragArmLen_ = armLen;
					dragDispatchedPreview_ = false;
				}
			}

			if (dragging_) {
				const float deltaPx = ((mouse.x - dragStartMouse_.x) - (mouse.y - dragStartMouse_.y)) * fineMult;
				float       newScale = std::clamp(dragStartRule_.scale * (1.0f + deltaPx / 180.0f), 0.05f, 10.0f);
				if (snapMod) {
					newScale = std::clamp(SnapValue(newScale, snapScaleStep_), 0.05f, 10.0f);
				}
				dragLabel = std::format("Scale: {:.2f}x", newScale);
				if (std::abs(deltaPx) >= 2.0f || dragDispatchedPreview_) {
					dragCurrentRule_.scale = newScale;
					dragCurrentRule_.hasTransform = true;
					dragCurrentRule_.enabled = true;
					dragDispatchedPreview_ = true;
					DispatchTransformPreview(dragCurrentRule_, false, false);
				}
			}

			const bool isHot = dragging_ || hoveredHandle_ == GizmoHandle::ScaleUniform;
			auto drawScaleStem = [&](bool ok, const ImVec2& tip, GizmoHandle h) {
				if (!ok) return;
				const ImU32 col = HandleColor(h, isHot);
				bg->AddLine(orig2D, tip, col, isHot ? 3.5f : 2.4f);
				bg->AddRectFilled(ImVec2(tip.x - 5.0f, tip.y - 5.0f), ImVec2(tip.x + 5.0f, tip.y + 5.0f), col, 2.0f);
			};
			drawScaleStem(okX, tipX, GizmoHandle::AxisX);
			drawScaleStem(okY, tipY, GizmoHandle::AxisY);
			drawScaleStem(okZ, tipZ, GizmoHandle::AxisZ);

			bg->AddCircleFilled(orig2D, isHot ? 12.0f : 9.5f, isHot ? IM_COL32(255, 148, 42, 220) : IM_COL32(232, 107, 26, 180), 24);
			bg->AddCircle(orig2D, isHot ? 12.0f : 9.5f, IM_COL32(255, 220, 170, 255), 24, 2.0f);
		}

		if (dragging_ && !dragLabel.empty()) {
			DrawFloatingPill(bg, mouse, dragLabel);
		}

		return dragging_ || hoveredHandle_ != GizmoHandle::None;
	}
}
