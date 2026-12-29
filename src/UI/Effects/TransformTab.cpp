#include "UI/EffectsCommon.h"
#include "Building/PlacementStore.h"

namespace Krypton::UI::EffectsTabs
{
	using namespace Detail;

	// =============================================================================================
	// Position (transform)
	// =============================================================================================
	void DrawTransformTab(const Preview::SessionSnapshot& a_snap)
	{
		TransformGizmo::GetSingleton()->NotifyTransformTabOpen(true);

		const auto&                   r = a_snap.report;
		auto*                         gizmo = TransformGizmo::GetSingleton();
		static RE::FormID             s_lastRefID = 0;
		static bool                   s_lastDirty = false;
		static Runtime::TransformRule s_edited{};
		static int                    s_suppress = 0;

		static std::uint32_t s_outer = 0;
		if (std::exchange(s_outer, a_snap.outerEdits) != a_snap.outerEdits || s_lastRefID != r.refFormID) {
			s_lastRefID = r.refFormID;
			s_edited = a_snap.activeTransform;
			s_lastDirty = a_snap.transDirty;
			s_suppress = 0;
		} else if (Runtime::TransformRule dragRule; gizmo->GetLiveDragRule(r.refFormID, dragRule)) {
			s_edited = dragRule;
			s_suppress = 2;
		} else if (s_suppress > 0) {
			--s_suppress;
			if (!a_snap.transDirty && s_lastDirty) {
				s_edited = a_snap.activeTransform;
			}
		} else if (!a_snap.transDirty) {
			s_edited = a_snap.activeTransform;
		}
		s_lastDirty = a_snap.transDirty;

		const bool placed = Building::PlacementStore::GetSingleton()->FindByRef(r.refFormID).has_value();
		if (placed) {
			ImGui::TextColored(kMuted, "%s", Tr("Placed with Krypton: Save writes the new position to Placements.json."));
		} else if (r.refBosSpec.empty() || !r.isSafeToSwap) {
			ImGui::TextColored(kWarn, "%s", r.safetyWarning.empty() ? Tr("Position changes of temporary objects and actors cannot be saved.") :
			                                                           Widgets::TranslateStatus(r.safetyWarning).c_str());
		}

		if (a_snap.transDirty) {
			ImGui::TextColored(kWarn, "%s", Tr("Unsaved preview. Press Save below to keep it."));
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Discard tab##trUndo"))) {
				s_suppress = 4;
				Queue([]() { Session()->RevertActiveTransform(); });
			}
		} else if (a_snap.hasSavedTransForTarget) {
			ImGui::TextColored(kGood, "%s", Tr("Saved position (applied on every load)."));
		} else {
			ImGui::TextColored(kMuted, "%s", Tr("Original position. Drag the arrows in the world or type numbers below."));
		}
		ImGui::Separator();

		// Gizmo mode
		ImGui::TextColored(kAccent, "%s", Tr("Handles in the world:"));
		const struct
		{
			const char*               lbl;
			const char*               key;
			TransformGizmo::GizmoMode mode;
		} kModes[] = {
			{ Tr("Move"), "W", TransformGizmo::GizmoMode::Move },
			{ Tr("Rotate"), "E", TransformGizmo::GizmoMode::Rotate },
			{ Tr("Scale"), "R", TransformGizmo::GizmoMode::Scale },
			{ Tr("Off"), "Q", TransformGizmo::GizmoMode::Off },
		};
		for (const auto& m : kModes) {
			ImGui::SameLine(0.0f, 5.0f);
			if (Widgets::Chip(std::format("{} ({})##gzMode", m.lbl, m.key).c_str(), gizmo->GetMode() == m.mode)) {
				gizmo->SetMode(m.mode);
			}
		}
		const bool isLocal = (gizmo->GetSpace() == TransformGizmo::GizmoSpace::Local);
		ImGui::TextColored(kMuted, "%s", Tr("Axes:"));
		ImGui::SameLine();
		if (Widgets::Chip(Tr("World##gzW"), !isLocal, Tr("Arrows follow the world axes (north / east / up)."))) {
			gizmo->SetSpace(TransformGizmo::GizmoSpace::World);
		}
		ImGui::SameLine(0.0f, 3.0f);
		if (Widgets::Chip(Tr("Object##gzL"), isLocal, Tr("Arrows follow the object's own rotation."))) {
			gizmo->SetSpace(TransformGizmo::GizmoSpace::Local);
		}
		ImGui::SameLine(0.0f, 12.0f);
		bool pin = gizmo->IsPinVisible();
		if (ImGui::Checkbox(Tr("Always show##gzPin"), &pin)) {
			gizmo->SetPinVisible(pin);
		}
		Widgets::Tooltip(Tr("Keep the handles visible even when another tab is open."));
		ImGui::SameLine();
		bool snap = gizmo->IsSnapEnabled();
		if (ImGui::Checkbox(Tr("Snap to steps##gzSnap"), &snap)) {
			gizmo->SetSnapEnabled(snap);
		}
		Widgets::Tooltip(Tr("Move / rotate / scale in fixed steps (set below). Holding Ctrl while dragging does the same; Shift drags finely."));

		bool changed = false;
		bool isLiveDrag = false;
		bool commitNeeded = false;

		// Numbers (always visible)
		Widgets::SectionTitle(Tr("Exact values"));
		float pos3[3]{ s_edited.posX, s_edited.posY, s_edited.posZ };
		if (ImGui::DragFloat3(Tr("Position X Y Z##trP3"), pos3, 0.5f, 0.0f, 0.0f, "%.1f")) {
			s_edited.posX = pos3[0];
			s_edited.posY = pos3[1];
			s_edited.posZ = pos3[2];
			s_edited.hasTransform = s_edited.enabled = changed = true;
			if (ImGui::IsItemActive()) isLiveDrag = true;
		}
		if (ImGui::IsItemDeactivatedAfterEdit()) commitNeeded = true;
		Widgets::Tooltip(Tr("Drag to change, or double-click to type a number."));
		float rot3[3]{ s_edited.rotX, s_edited.rotY, s_edited.rotZ };
		if (ImGui::DragFloat3(Tr("Rotation X Y Z##trR3"), rot3, 0.5f, -180.0f, 180.0f, "%.1f°")) {
			s_edited.rotX = rot3[0];
			s_edited.rotY = rot3[1];
			s_edited.rotZ = rot3[2];
			s_edited.hasTransform = s_edited.enabled = changed = true;
			if (ImGui::IsItemActive()) isLiveDrag = true;
		}
		if (ImGui::IsItemDeactivatedAfterEdit()) commitNeeded = true;
		if (ImGui::DragFloat(Tr("Size##trSc"), &s_edited.scale, 0.01f, 0.05f, 10.0f, "%.2fx")) {
			s_edited.hasTransform = s_edited.enabled = changed = true;
			if (ImGui::IsItemActive()) isLiveDrag = true;
		}
		if (ImGui::IsItemDeactivatedAfterEdit()) commitNeeded = true;

		if (a_snap.transActive || a_snap.transDirty || a_snap.hasSavedTransForTarget) {
			bool on = s_edited.enabled;
			if (ImGui::Checkbox(Tr("Position change is on##trEnApp"), &on)) {
				s_edited.enabled = on;
				changed = true;
			}
			Widgets::Tooltip(Tr("Switch the whole position change off / on without deleting it."));
		}

		// Physics
		Widgets::SectionTitle(Tr("Physics"));
		bool frozen = s_edited.staticLock;
		if (ImGui::Checkbox(Tr("Freeze physics##trSL"), &frozen)) {
			s_edited.staticLock = frozen;
			s_edited.enabled = changed = true;
		}
		Widgets::Tooltip(Tr("Loose items (plates, books...) can no longer be knocked over. Furniture and buildings are always fixed anyway."));
		ImGui::SameLine(0.0f, 16.0f);
		bool noCol = s_edited.disableCollision;
		if (ImGui::Checkbox(Tr("No collision##trCol"), &noCol)) {
			s_edited.disableCollision = noCol;
			s_edited.enabled = changed = true;
		}
		Widgets::Tooltip(Tr("Characters and the camera pass through the object. It stays clickable in Krypton."));

		if (ImGui::Button(Tr("Put on the ground##trSnap"))) {
			s_suppress = 4;
			Queue([]() { Session()->SnapActiveToGround(); });
		}
		Widgets::Tooltip(Tr("Drop the object straight down until it touches the surface below."));
		ImGui::SameLine();
		const bool hasAny = a_snap.transActive || a_snap.transDirty || a_snap.hasSavedTransForTarget;
		ImGui::BeginDisabled(!hasAny);
		if (ImGui::Button(Tr("Back to the original position##trVanilla"))) {
			auto reset = []() {
				s_suppress = 4;
				Queue([]() { Session()->RemoveActiveTransform(); });
			};
			if (a_snap.hasSavedTransForTarget) {
				Widgets::Confirm(Tr("Remove the saved position?"),
					Tr("The object returns to where the game plugins put it, and the saved position rule is deleted."), Tr("Remove"), reset);
			} else {
				reset();
			}
		}
		ImGui::EndDisabled();
		Widgets::Tooltip(a_snap.hasSavedTransForTarget ? Tr("Deletes the saved position rule (asks first).") : Tr("Undo all moves of this object."));

		if (ImGui::CollapsingHeader(Tr("Snap steps##trNum"))) {
			float mvStep = gizmo->GetSnapMoveStep();
			float rtStep = gizmo->GetSnapRotStep();
			float scStep = gizmo->GetSnapScaleStep();
			ImGui::SetNextItemWidth(90.0f);
			if (ImGui::DragFloat(Tr("move##trSM"), &mvStep, 0.5f, 0.1f, 200.0f, "%.1f")) gizmo->SetSnapMoveStep(mvStep);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(90.0f);
			if (ImGui::DragFloat(Tr("rotate##trSR"), &rtStep, 1.0f, 1.0f, 90.0f, "%.0f°")) gizmo->SetSnapRotStep(rtStep);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(90.0f);
			if (ImGui::DragFloat(Tr("size##trSS"), &scStep, 0.02f, 0.01f, 2.0f, "%.2f")) gizmo->SetSnapScaleStep(scStep);
		}

		ImGui::Spacing();
		ImGui::TextColored(kMuted, "%s", TrF("Now: X {:.1f}  Y {:.1f}  Z {:.1f}  |  {:.1f}° {:.1f}° {:.1f}°  |  x{:.2f}", s_edited.posX, s_edited.posY,
			s_edited.posZ, s_edited.rotX, s_edited.rotY, s_edited.rotZ, s_edited.scale).c_str());

		if (changed || commitNeeded) {
			s_suppress = 4;
			const auto copy = s_edited;
			const bool live = isLiveDrag && !commitNeeded;
			Queue([copy, live]() { Session()->PreviewTransform(copy, live); });
		}
	}
}
