#include "Building/BuildCatalog.h"
#include "Building/BuildMode.h"
#include "Building/PlacementStore.h"
#include "UI/BuildUI.h"
#include "UI/InspectorUI.h"
#include "UI/OverlayRenderer.h"
#include "UI/Localization.h"
#include "UI/ModelPreview.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"

// Hint bar at the bottom of the screen while build mode is on: the object in hand, its pose, the
// recent objects on keys 1-9 and the controls.

namespace Krypton::UI
{
	std::string BuildLabel(RE::FormID a_base)
	{
		if (const auto* e = Building::BuildCatalog::GetSingleton()->Find(a_base); e) {
			return e->editorID.empty() ? (e->name.empty() ? std::format("{:08X}", e->formID) : e->name) : e->editorID;
		}
		return a_base ? std::format("{:08X}", a_base) : std::string{};
	}

	namespace BuildHud
	{
		namespace
		{
			float g_lineEnd{ 0.0f };  // where a line of the hint bar has to end

			// Starts a new line when the next words do not fit.
			void Fit(float a_width)
			{
				if (ImGui::GetCursorPosX() > ImGui::GetStyle().WindowPadding.x + 1.0f && ImGui::GetCursorPosX() + a_width > g_lineEnd) {
					ImGui::NewLine();
				}
			}

			void Key(const char* a_key, const char* a_what)
			{
				Fit(ImGui::CalcTextSize(a_key).x + ImGui::CalcTextSize(a_what).x + 4.0f);
				ImGui::TextColored(Theme::kAccent, "%s", a_key);
				ImGui::SameLine(0.0f, 4.0f);
				ImGui::TextColored(Theme::kMuted, "%s", a_what);
				ImGui::SameLine(0.0f, 14.0f);
			}
		}

		// The bounds of the object in hand, over everything: shows where it is also when the model is
		// behind a wall, too dark, or the object has none. False: it is outside the view.
		bool DrawBox(const Building::BuildMode::Result& a_r)
		{
			auto* cam = RE::Main::WorldRootCamera();
			if (!cam) {
				return true;
			}
			const auto&          b = a_r.box;
			const auto&          size = ImGui::GetIO().DisplaySize;
			std::array<ImVec2, 8> p{};
			std::array<bool, 8>   ok{};
			bool                  seen = false;
			for (int i = 0; i < 8; ++i) {
				const auto c = b.center + b.axis[0] * ((i & 1) ? b.half.x : -b.half.x) + b.axis[1] * ((i & 2) ? b.half.y : -b.half.y) +
				               b.axis[2] * ((i & 4) ? b.half.z : -b.half.z);
				float x = 0, y = 0, z = 0;
				ok[i] = RE::NiCamera::WorldPtToScreenPt3(cam->GetRuntimeData().worldToCam, cam->GetRuntimeData2().port, c, x, y, z, 1e-5f) && z > 0.0f;
				p[i] = ImVec2(x * size.x, (1.0f - y) * size.y);
				seen |= ok[i] && x >= 0.0f && x <= 1.0f && y >= 0.0f && y <= 1.0f;
			}
			const ImU32 col = a_r.onSurface && a_r.overlapRef == 0 ? IM_COL32(110, 230, 140, 200) : IM_COL32(255, 170, 70, 220);
			auto*       dl = ImGui::GetBackgroundDrawList();
			for (int i = 0; i < 8; ++i) {
				for (const int bit : { 1, 2, 4 }) {
					if (!(i & bit) && ok[i] && ok[i | bit]) {
						// The edges it stands on are thicker.
						dl->AddLine(p[i], p[i | bit], col, (i & 4) == 0 && bit != 4 ? 2.5f : 1.2f);
					}
				}
			}
			return seen;
		}

		// Fine-tuning of the object in hand: exact turn / tilt / size / height and, once pinned, its
		// offset from the pinned spot.
		void DrawAdjust()
		{
			auto*        bm = Building::BuildMode::GetSingleton();
			const auto   base = bm->Base();
			if (base == 0) {
				return;
			}
			auto         p = bm->GetParams();
			const auto   r = bm->GetResult();
			const ImVec4 area = InspectorUI::FreeArea();
			ImGui::SetNextWindowPos(ImVec2(area.z - 12.0f, area.y + 12.0f), ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
			ImGui::SetNextWindowBgAlpha(0.9f);
			constexpr auto kFlags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoFocusOnAppearing;
			if (!ImGui::Begin(std::format("{}###KryptonBuildInHand", Tr("Object in hand")).c_str(), nullptr, kFlags)) {
				ImGui::End();
				return;
			}
			if (const auto tex = ModelPreview::Thumbnail(base); tex) {
				ImGui::Image(tex, ImVec2(72.0f, 72.0f));
				ImGui::SameLine();
			}
			ImGui::BeginGroup();
			ImGui::TextColored(Theme::kAccent, "%s", BuildLabel(base).c_str());
			if (const auto info = ModelPreview::GetInfo(base); info.ready && !info.failed) {
				ImGui::TextColored(Theme::kMuted, "%s",
					TrF("Size: {:.0f} x {:.0f} x {:.0f}", info.size.x * p.scale, info.size.y * p.scale, info.size.z * p.scale).c_str());
			}
			ImGui::EndGroup();
			bool       changed = false;
			const auto field = [](const char* a_label) {
				ImGui::TextUnformatted(a_label);
				ImGui::SameLine(110.0f);
				ImGui::SetNextItemWidth(220.0f);
			};

			bool pinned = p.pinned;
			if (ImGui::Checkbox(Tr("Pinned in place (F)"), &pinned)) {
				bm->SetPinned(pinned);
				p = bm->GetParams();
			}
			Widgets::Tooltip(Tr("A pinned object no longer follows the mouse: move it with the arrows, PgUp/PgDn or the fields below, then place it."));
			if (p.pinned) {
				field(Tr("Offset"));
				changed |= ImGui::DragFloat3("##bOffset", &p.offset.x, 1.0f, -100000.0f, 100000.0f, "%.1f");
			} else {
				field(Tr("Reach"));
				changed |= ImGui::SliderFloat("##bReach", &p.reach, 150.0f, 6000.0f, "%.0f");
			}
			field(Tr("Lift"));
			changed |= ImGui::DragFloat("##bLift", &p.lift, 1.0f, -100000.0f, 100000.0f, "%.1f");
			field(Tr("Turn"));
			changed |= ImGui::DragFloat("##bYaw", &p.yawDeg, 1.0f, -360.0f, 720.0f, "%.1f°");
			ImGui::BeginDisabled(p.alignToSurface);
			field(Tr("Tilt X / Y"));
			changed |= ImGui::DragFloat2("##bTilt", &p.pitchDeg, 1.0f, -180.0f, 180.0f, "%.1f°");
			ImGui::EndDisabled();
			if (p.alignToSurface) {
				Widgets::Tooltip(Tr("Tilt follows the slope while \"Follow slope\" is on."));
			}
			field(Tr("Size"));
			changed |= ImGui::DragFloat("##bScale", &p.scale, 0.01f, 0.01f, 10.0f, "%.2f");
			changed |= ImGui::Checkbox(Tr("Grid (V)"), &p.snap);
			ImGui::SameLine();
			changed |= ImGui::Checkbox(Tr("Follow slope (N)"), &p.alignToSurface);
			changed |= ImGui::Checkbox(Tr("Line up with objects (B)"), &p.snapToObjects);
			Widgets::Tooltip(Tr("While the object follows the mouse, its sides line up with a nearby object's when they come close, and its turn "
			                    "is squared to it."));
			if (changed) {
				bm->EditParams([&](Building::BuildMode::Params& a_p) {
					a_p.offset = p.offset;
					a_p.reach = p.reach;
					a_p.lift = p.lift;
					a_p.yawDeg = p.yawDeg;
					a_p.pitchDeg = p.pitchDeg;
					a_p.rollDeg = p.rollDeg;
					a_p.scale = p.scale;
					a_p.snap = p.snap;
					a_p.alignToSurface = p.alignToSurface;
					a_p.snapToObjects = p.snapToObjects;
				});
			}

			ImGui::BeginDisabled(!r.hasPose);
			if (Widgets::PrimaryButton(Tr("Place (Enter)"))) {
				bm->RequestPlace();
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			if (ImGui::Button(Tr("Drop (G)"))) {
				bm->DropToFloor();
			}
			Widgets::Tooltip(Tr("Lower or raise the object until it rests on the highest thing under it, and pin it there."));
			ImGui::SameLine();
			if (ImGui::Button(Tr("Reset (R)"))) {
				bm->ResetPose();
			}
			if (r.overlapRef != 0) {
				ImGui::TextColored(Theme::kWarn, "%s", TrF("Runs into {}", BuildLabel(r.overlapBase)).c_str());
			}
			if (r.onNavmesh) {
				ImGui::TextColored(Theme::kWarn, "%s", Tr("Stands on the navmesh: NPCs will walk into it."));
				Widgets::Tooltip(Tr("The navmesh is where NPCs walk. It does not change when objects are placed; only the Creation Kit rebuilds it."));
			}
			if (r.hasPose) {
				ImGui::TextColored(Theme::kMuted, "%s", std::format("X {:.0f}  Y {:.0f}  Z {:.0f}", r.pos.x, r.pos.y, r.pos.z).c_str());
			}
			ImGui::End();
		}

		void Draw()
		{
			auto*      bm = Building::BuildMode::GetSingleton();
			const auto p = bm->GetParams();
			const auto r = bm->GetResult();
			const auto base = bm->Base();

			// Between the docks and above the bottom bar, so nothing there is covered.
			const ImVec4 area = InspectorUI::FreeArea();
			const float  width = area.z - area.x;
			ImGui::SetNextWindowPos(ImVec2((area.x + area.z) * 0.5f, area.w - 8.0f), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
			g_lineEnd = std::max(260.0f, width - 16.0f - ImGui::GetStyle().WindowPadding.x);
			static bool s_all = true;
			static bool s_chosen = false;
			if (!s_chosen) {
				s_all = width >= 1000.0f;  // a narrow screen begins with the short list
			}
			if (ImGui::IsKeyPressed(ImGuiKey_H, false) && !ImGui::GetIO().WantTextInput && !OverlayRenderer::GetSingleton()->IsFreeLook()) {
				s_all = !s_all;
				s_chosen = true;
			}
			ImGui::SetNextWindowBgAlpha(0.78f);
			constexpr auto kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
			                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
			if (!ImGui::Begin("##KryptonBuildHud", nullptr, kFlags)) {
				ImGui::End();
				return;
			}

			// Line 1: what is in hand and where it goes.
			if (base == 0) {
				ImGui::PushTextWrapPos(g_lineEnd);
				ImGui::TextColored(Theme::kWarn, "%s", Tr("Empty hand: click a placed object to pick it up, C takes a copy of any object, Space finds a new one."));
				ImGui::PopTextWrapPos();
			} else {
				if (bm->IsMoving()) {
					ImGui::TextColored(Theme::kGood, "%s", Tr("Moving:"));
					ImGui::SameLine();
				}
				ImGui::TextColored(Theme::kAccent, "%s", BuildLabel(base).c_str());
				ImGui::SameLine();
				if (r.hasPose && !DrawBox(r)) {
					ImGui::TextColored(Theme::kBad, "%s", p.pinned ? Tr("Out of view: F brings it back to the mouse") : Tr("Out of view"));
					ImGui::SameLine();
				}
				const char* where = !r.hasPose ? Tr("Point at the world") : (r.onSurface ? Tr("On a surface") : Tr("In the air"));
				ImGui::TextColored(r.onSurface ? Theme::kGood : Theme::kWarn, "%s", where);
				ImGui::SameLine();
				ImGui::TextColored(Theme::kMuted, "%s", TrF("Turn {:.0f}° | Lift {:.0f} | Size {:.2f}", p.yawDeg, p.lift, p.scale).c_str());
				if (p.pinned) {
					ImGui::SameLine();
					ImGui::TextColored(Theme::kAccent, "%s", Tr("Pinned"));
				}
				if (p.snap || p.alignToSurface) {
					ImGui::SameLine();
					ImGui::TextColored(Theme::kGood, "%s%s%s", p.snap ? Tr("Grid") : "", p.snap && p.alignToSurface ? " + " : "",
						p.alignToSurface ? Tr("Follow slope") : "");
				}
				if (r.snapRef != 0) {
					ImGui::SameLine();
					ImGui::TextColored(Theme::kGood, "%s", Tr("Lined up"));
				}
				if (r.overlapRef != 0) {
					ImGui::SameLine();
					ImGui::TextColored(Theme::kWarn, "%s", Tr("Overlaps another object"));
				}
				if (r.onNavmesh) {
					ImGui::SameLine();
					ImGui::TextColored(Theme::kWarn, "%s", Tr("On the navmesh"));
				}
				if (!r.hasModel && r.hasPose) {
					ImGui::SameLine();
					ImGui::TextColored(Theme::kMuted, "%s", Tr("(no model to preview)"));
				}
			}

			// Line 2: recent objects on 1-9.
			const auto recent = Building::PlacementStore::GetSingleton()->Recent();
			if (!recent.empty()) {
				for (std::size_t i = 0; i < recent.size(); ++i) {
					if (i > 0) {
						ImGui::SameLine(0.0f, 10.0f);
					}
					const bool cur = recent[i] == base;
					auto       label = BuildLabel(recent[i]);
					if (label.size() > 22) {
						label = label.substr(0, 20) + "..";
					}
					Fit(ImGui::CalcTextSize(label.c_str()).x + 24.0f);
					ImGui::TextColored(cur ? Theme::kAccent : Theme::kMuted, "%zu %s", i + 1, label.c_str());
				}
			}

			// Controls.
			Key(Tr("LMB / Enter"), base == 0 ? Tr("pick up") : Tr("place"));
			Key(Tr("LMB + drag"), Tr("turn, then place"));
			Key(Tr("Wheel"), Tr("turn"));
			if (!s_all) {
				Key(Tr("Shift+Wheel"), Tr("up / down"));
				Key("E", Tr("move a placed object"));
				Key(Tr("Space"), Tr("find an object"));
				Key("Ctrl+Z / Y", Tr("undo / redo"));
				Key("Esc", bm->IsMoving() ? Tr("leave it where it was") : (p.pinned ? Tr("release") : Tr("put away")));
				Key("H", Tr("all keys"));
			} else {
			Key(Tr("Shift+Wheel"), Tr("up / down"));
			Key(Tr("Alt+Wheel"), Tr("farther / closer"));
			Key(Tr("F / MMB"), p.pinned ? Tr("release") : Tr("pin in place"));
			Key(Tr("Arrows, PgUp/PgDn"), Tr("move"));
			Key("+ / -", Tr("size"));
			Key("Ctrl", Tr("fine steps"));
			Key("E", Tr("move a placed object"));
			Key("V", Tr("grid"));
			Key("N", Tr("follow slope"));
			Key("B", p.snapToObjects ? Tr("line up: on") : Tr("line up: off"));
			Key("G", Tr("drop"));
			Key("R", Tr("reset"));
			Key("C", Tr("take the same"));
			Key("Shift+C", Tr("to favorites"));
			Key("X", Tr("remove placed"));
			Key(Tr("Space"), Tr("find an object"));
			Key("M", Tr("ruler"));
			Key("Ctrl+Z / Y", Tr("undo / redo"));
			Key(Tr("Hold RMB"), Tr("walk; LMB still places"));
			Key("Esc", bm->IsMoving() ? Tr("leave it where it was") : (p.pinned ? Tr("release") : Tr("put away")));
			Key("H", Tr("fewer keys"));
			}
			ImGui::NewLine();
			if (const auto ruler = bm->GetRuler(); ruler.on) {
				ImGui::TextColored(Theme::kAccent, "%s", Tr("Ruler: click two points (M or Esc to stop)."));
				if (ruler.points > 0) {
					const RE::NiPoint3 end = ruler.points == 2 ? ruler.b : r.cursorPos;
					const RE::NiPoint3 d = end - ruler.a;
					const float        len = d.Length();
					const float        flat = std::sqrt(d.x * d.x + d.y * d.y);
					ImGui::SameLine();
					ImGui::TextColored(Theme::kGood, "%s",
						TrF("{:.0f} units ({:.2f} m) | flat {:.0f} | height {:+.0f}", len, len * 0.01428f, flat, d.z).c_str());
				}
			}
			if (r.hoverRef != 0) {
				ImGui::TextColored(Theme::kMuted, "%s", TrF("Under the cursor: {}{}", BuildLabel(r.hoverBase), r.hoverPlaced ? Tr(" (placed with Krypton)") : "").c_str());
				if (r.hoverSize.x > 0.0f) {
					ImGui::SameLine();
					ImGui::TextColored(Theme::kMuted, "%s", TrF("{:.0f} x {:.0f} x {:.0f}", r.hoverSize.x, r.hoverSize.y, r.hoverSize.z).c_str());
				}
			}
			ImGui::End();
			DrawAdjust();
		}
	}
}
