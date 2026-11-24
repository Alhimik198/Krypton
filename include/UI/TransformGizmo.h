#pragma once

#include "Preview/PreviewSession.h"

namespace Krypton::UI
{
	// Interactive 3D viewport gizmo (Move / Rotate / Scale) rendered over the 3D scene
	// via ImGui::GetBackgroundDrawList(), intercepting LMB drag before scene picking.
	class TransformGizmo
	{
	public:
		enum class GizmoMode
		{
			Off = 0,
			Move = 1,
			Rotate = 2,
			Scale = 3
		};

		enum class GizmoSpace
		{
			World = 0,
			Local = 1
		};

		enum class GizmoHandle
		{
			None = 0,
			AxisX,
			AxisY,
			AxisZ,
			PlaneXY,
			ScreenFree,
			ScaleUniform
		};

		static TransformGizmo* GetSingleton();

		void       SetMode(GizmoMode a_mode) { mode_ = a_mode; }
		GizmoMode  GetMode() const { return mode_; }

		void       SetSpace(GizmoSpace a_space) { space_ = a_space; }
		GizmoSpace GetSpace() const { return space_; }

		void SetPinVisible(bool a_pin) { pinVisible_ = a_pin; }
		bool IsPinVisible() const { return pinVisible_; }

		void SetSnapEnabled(bool a_snap) { snapEnabled_ = a_snap; }
		bool IsSnapEnabled() const { return snapEnabled_; }

		void  SetSnapMoveStep(float a_step) { snapMoveStep_ = std::max(0.1f, a_step); }
		float GetSnapMoveStep() const { return snapMoveStep_; }

		void  SetSnapRotStep(float a_deg) { snapRotDeg_ = std::max(1.0f, a_deg); }
		float GetSnapRotStep() const { return snapRotDeg_; }

		void  SetSnapScaleStep(float a_step) { snapScaleStep_ = std::max(0.01f, a_step); }
		float GetSnapScaleStep() const { return snapScaleStep_; }

		void NotifyTransformTabOpen(bool a_open) { transformTabVisible_ = a_open; }
		bool IsDragging() const { return dragging_; }
		bool IsHoveredOrDragging() const { return dragging_ || hoveredHandle_ != GizmoHandle::None; }

		bool GetLiveDragRule(RE::FormID a_refID, Runtime::TransformRule& a_out) const;

		// Renders gizmo visuals and processes mouse input. Returns true when hovered or dragging
		// so OverlayRenderer suppresses scene click-picking behind the gizmo.
		bool RenderAndHandleInput(
			const Preview::SessionSnapshot& a_snap,
			float                           a_viewportW,
			float                           a_viewportH,
			bool                            a_canInteract);

		void ResetDrag();

	private:
		TransformGizmo() = default;

		void DispatchTransformPreview(const Runtime::TransformRule& a_rule, bool a_force, bool a_commit);

		GizmoMode  mode_{ GizmoMode::Move };
		GizmoSpace space_{ GizmoSpace::World };
		bool       transformTabVisible_{ false };
		bool       pinVisible_{ false };
		bool       snapEnabled_{ false };
		float      snapMoveStep_{ 5.0f };
		float      snapRotDeg_{ 15.0f };
		float      snapScaleStep_{ 0.1f };

		bool                   dragging_{ false };
		GizmoHandle            activeHandle_{ GizmoHandle::None };
		GizmoHandle            hoveredHandle_{ GizmoHandle::None };
		RE::FormID             dragRefID_{ 0 };
		ImVec2                 dragStartMouse_{};
		Runtime::TransformRule dragStartRule_{};
		Runtime::TransformRule dragCurrentRule_{};

		RE::NiPoint3 dragAxisWorld_{};
		RE::NiPoint3 dragBasisXWorld_{};
		RE::NiPoint3 dragBasisYWorld_{};
		ImVec2       dragOrigin2D_{};
		ImVec2       dragAxisScreen_{};
		ImVec2       dragBasisX2D_{};
		ImVec2       dragBasisY2D_{};
		float        dragArmLen_{ 50.0f };
		float        dragPrevAngle_{ 0.0f };
		float        dragAccumAngle_{ 0.0f };
		float        dragAngleSign_{ 1.0f };
		RE::NiPoint3 dragCamRight_{};
		RE::NiPoint3 dragCamUp_{};
		float        dragPxPerUnit_{ 1.0f };
		bool         dragDispatchedPreview_{ false };

		std::atomic<bool> taskPending_{ false };
	};
}
