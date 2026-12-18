#include "Building/BuildMode.h"
#include "UI/BuildUI.h"
#include "UI/DiagnosticsUI.h"
#include "UI/Localization.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "World/WorldLayers.h"

#include <RE/B/BSNavmesh.h>

// "World layers" of the Build section and their drawing over the scene: the navmesh (green: walkable,
// red edges: where it ends, yellow: joins the next navmesh) and sound sources with their hearing
// radius (inner ring: full volume, outer ring: silent beyond it).

namespace Krypton::UI::WorldLayers
{
	namespace
	{
		namespace W = Krypton::World;
		using TF = RE::BSNavmeshTriangle::TriangleFlag;

		struct Projector
		{
			RE::NiCamera* cam{ nullptr };
			float         w{ 0 };
			float         h{ 0 };

			bool operator()(const RE::NiPoint3& a_p, ImVec2& a_out) const
			{
				float sx = 0, sy = 0, sz = 0;
				if (!RE::NiCamera::WorldPtToScreenPt3(cam->GetRuntimeData().worldToCam, cam->GetRuntimeData2().port, a_p, sx, sy, sz, 1e-5f) || sz <= 0.0f) {
					return false;
				}
				a_out = ImVec2(sx * w, (1.0f - sy) * h);
				return true;
			}
		};

		ImU32 TriColor(const W::NavTri& a_t)
		{
			if (a_t.door) {
				return IM_COL32(255, 160, 40, 70);
			}
			if (a_t.obstacle) {
				return IM_COL32(230, 70, 60, 60);
			}
			if (a_t.flags & static_cast<std::uint16_t>(TF::kPreferred)) {
				return IM_COL32(70, 150, 255, 60);
			}
			if (a_t.flags & static_cast<std::uint16_t>(TF::kNoLargeCreatures)) {
				return IM_COL32(190, 110, 255, 55);
			}
			return IM_COL32(70, 220, 110, 45);
		}

		// A horizontal circle around a_c, drawn in pieces (parts behind the camera are left out).
		void Ring(ImDrawList* a_dl, const Projector& a_proj, const RE::NiPoint3& a_c, float a_r, ImU32 a_col, float a_thick)
		{
			if (a_r <= 1.0f) {
				return;
			}
			constexpr int kSeg = 40;
			ImVec2        prev{};
			bool          havePrev = false;
			for (int i = 0; i <= kSeg; ++i) {
				const float  a = static_cast<float>(i) / kSeg * 2.0f * std::numbers::pi_v<float>;
				ImVec2       p;
				const bool   ok = a_proj({ a_c.x + std::cos(a) * a_r, a_c.y + std::sin(a) * a_r, a_c.z }, p);
				if (ok && havePrev) {
					a_dl->AddLine(prev, p, a_col, a_thick);
				}
				prev = p;
				havePrev = ok;
			}
		}

		// The build-mode ruler: a line between its ends (the second follows the cursor until set).
		void DrawRuler(ImDrawList* a_dl, const Projector& a_proj, const Building::BuildMode& a_bm)
		{
			const auto ruler = a_bm.GetRuler();
			if (!ruler.on || ruler.points == 0) {
				return;
			}
			const auto         r = a_bm.GetResult();
			const RE::NiPoint3 end = ruler.points == 2 ? ruler.b : r.cursorPos;
			ImVec2             pa, pb;
			const bool         okA = a_proj(ruler.a, pa);
			const bool         okB = a_proj(end, pb);
			const ImU32        col = IM_COL32(255, 230, 80, 255);
			if (okA) {
				a_dl->AddCircleFilled(pa, 4.0f, col);
			}
			if (okB) {
				a_dl->AddCircleFilled(pb, 4.0f, col);
			}
			if (okA && okB) {
				a_dl->AddLine(pa, pb, IM_COL32(0, 0, 0, 160), 4.0f);
				a_dl->AddLine(pa, pb, col, 2.0f);
				// The height part, as a vertical line from the lower end.
				const bool   aLow = ruler.a.z <= end.z;
				RE::NiPoint3 corner = aLow ? RE::NiPoint3{ ruler.a.x, ruler.a.y, end.z } : RE::NiPoint3{ end.x, end.y, ruler.a.z };
				ImVec2       pc;
				if (std::abs(end.z - ruler.a.z) > 4.0f && a_proj(corner, pc)) {
					a_dl->AddLine(aLow ? pa : pb, pc, IM_COL32(120, 200, 255, 200), 1.0f);
					a_dl->AddLine(pc, aLow ? pb : pa, IM_COL32(120, 200, 255, 120), 1.0f);
				}
				const float len = (end - ruler.a).Length();
				const auto  text = std::format("{:.0f} ({:.2f} m)", len, len * 0.01428f);
				const ImVec2 mid((pa.x + pb.x) * 0.5f, (pa.y + pb.y) * 0.5f - 18.0f);
				a_dl->AddText(ImVec2(mid.x + 1.0f, mid.y + 1.0f), IM_COL32(0, 0, 0, 220), text.c_str());
				a_dl->AddText(mid, col, text.c_str());
			}
		}

		void SoundTooltip(const W::SoundSource& a_s)
		{
			ImGui::BeginTooltip();
			ImGui::TextColored(Theme::kAccent, "%s", a_s.label.c_str());
			ImGui::TextUnformatted(TrF("Sound: {}", a_s.sound.descriptorName).c_str());
			if (!a_s.sound.category.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", TrF("Category: {}", a_s.sound.category).c_str());
			}
			if (!a_s.sound.outputModel.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", TrF("Output: {}", a_s.sound.outputModel).c_str());
			}
			ImGui::TextUnformatted(TrF("Full volume within {:.0f}, silent beyond {:.0f}", a_s.sound.minRadius, a_s.sound.maxRadius).c_str());
			ImGui::TextColored(Theme::kMuted, "%s",
				TrF("{}, {} file(s), {:.1f} dB", a_s.sound.looping ? Tr("looping") : Tr("one-shot"), a_s.sound.files, -a_s.sound.staticDb).c_str());
			if (!a_s.plugin.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", a_s.plugin.c_str());
			}
			ImGui::EndTooltip();
		}
	}

	void DrawSection(const PanelContext& a_ctx)
	{
		auto* layers = W::WorldLayers::GetSingleton();
		auto  s = layers->Settings();
		if (!ImGui::CollapsingHeader(Tr("World layers###buildLayers"), ImGuiTreeNodeFlags_DefaultOpen)) {
			return;
		}
		bool changed = false;
		changed |= ImGui::Checkbox(Tr("Navmesh"), &s.navmesh);
		Widgets::Tooltip(Tr("Where NPCs can walk. Objects placed on it get in their way: NPCs walk into them until the navmesh is rebuilt "
		                    "in the Creation Kit."));
		ImGui::SameLine();
		ImGui::BeginDisabled(!s.navmesh);
		changed |= ImGui::Checkbox(Tr("Edges"), &s.navBorders);
		ImGui::EndDisabled();
		changed |= ImGui::Checkbox(Tr("Sound sources"), &s.sounds);
		Widgets::Tooltip(Tr("Sound markers and objects with a looping sound (torches, fires, doors...), with the radius they are heard in."));
		ImGui::SameLine();
		changed |= ImGui::Checkbox(Tr("Sounds being played"), &s.playing);
		Widgets::Tooltip(Tr("Short sounds as they play (steps, hits, voices). Turning this on hooks the game's sound object once per session."));
		ImGui::SetNextItemWidth(220.0f);
		changed |= ImGui::SliderFloat(Tr("Distance##wl"), &s.distance, 500.0f, 8000.0f, "%.0f");
		if (changed) {
			layers->SetSettings(s);
		}

		if (s.navmesh) {
			const auto nav = layers->Navmesh();
			ImGui::TextColored(Theme::kMuted, "%s", TrF("{} navmesh(es), {} of {} triangles shown", nav->meshes, nav->tris.size(), nav->total).c_str());
			const auto swatch = [](ImU32 a_col, const char* a_text) {
				const ImVec2 p = ImGui::GetCursorScreenPos();
				const float  sz = ImGui::GetTextLineHeight();
				ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x, p.y + 2), ImVec2(p.x + sz, p.y + sz - 2), a_col | IM_COL32(0, 0, 0, 255), 2.0f);
				ImGui::Dummy(ImVec2(sz, sz));
				ImGui::SameLine();
				ImGui::TextColored(Theme::kMuted, "%s", a_text);
				ImGui::SameLine(0.0f, 12.0f);
			};
			swatch(IM_COL32(70, 220, 110, 0), Tr("walkable"));
			swatch(IM_COL32(70, 150, 255, 0), Tr("preferred path"));
			swatch(IM_COL32(255, 160, 40, 0), Tr("door"));
			swatch(IM_COL32(190, 110, 255, 0), Tr("no large creatures"));
			swatch(IM_COL32(230, 70, 60, 0), Tr("edge / obstacle"));
			ImGui::NewLine();
		}
		if (s.sounds) {
			const auto sounds = layers->Sounds();
			ImGui::TextColored(Theme::kMuted, "%s", TrF("{} sound source(s) nearby", sounds->size()).c_str());
			constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
			if (!sounds->empty() && ImGui::BeginTable("##wlSounds", 4, kFlags, ImVec2(0.0f, std::min(200.0f, 24.0f * (sounds->size() + 1.5f))))) {
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableSetupColumn(Tr("Object"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
				ImGui::TableSetupColumn(Tr("Sound"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
				ImGui::TableSetupColumn(Tr("Radius"), ImGuiTableColumnFlags_WidthFixed, 70.0f);
				ImGui::TableSetupColumn("##sel", ImGuiTableColumnFlags_WidthFixed, 60.0f);
				ImGui::TableHeadersRow();
				for (const auto& src : *sounds) {
					ImGui::PushID(static_cast<int>(src.refID));
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextColored(src.marker ? Theme::kAccent : ImVec4(0.85f, 0.86f, 0.88f, 1.0f), "%s", src.label.c_str());
					if (ImGui::IsItemHovered()) {
						SoundTooltip(src);
					}
					ImGui::TableNextColumn();
					ImGui::TextColored(Theme::kMuted, "%s", src.sound.descriptorName.c_str());
					ImGui::TableNextColumn();
					ImGui::Text("%.0f", src.sound.maxRadius);
					ImGui::TableNextColumn();
					if (ImGui::SmallButton(Tr("Select##wl"))) {
						Diagnostics::SelectReference(a_ctx, src.refID);
					}
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Sound markers can be placed from the catalog (type Sound). The object in hand shows its own radius."));
			ImGui::PopTextWrapPos();
		}
	}

	void DrawOverlay(float a_viewW, float a_viewH)
	{
		auto*      layers = W::WorldLayers::GetSingleton();
		const auto s = layers->Settings();
		auto*      bm = Building::BuildMode::GetSingleton();
		const bool handSound = bm->IsActive();
		if (!s.navmesh && !s.sounds && !s.playing && !handSound) {
			return;
		}
		if (s.navmesh || s.sounds || s.playing) {
			layers->RequestRefresh();
		}
		auto* cam = RE::Main::WorldRootCamera();
		if (!cam || a_viewW <= 1.0f || a_viewH <= 1.0f) {
			return;
		}
		Projector proj;
		proj.cam = cam;
		proj.w = a_viewW;
		proj.h = a_viewH;
		auto* dl = ImGui::GetBackgroundDrawList();

		if (s.navmesh) {
			const auto nav = layers->Navmesh();
			for (const auto& t : nav->tris) {
				ImVec2 p[3];
				if (!proj(t.v[0], p[0]) || !proj(t.v[1], p[1]) || !proj(t.v[2], p[2])) {
					continue;
				}
				dl->AddTriangleFilled(p[0], p[1], p[2], TriColor(t));
				for (int e = 0; e < 3; ++e) {
					const ImVec2 a = p[e], b = p[(e + 1) % 3];
					if (s.navBorders && t.border[e]) {
						dl->AddLine(a, b, IM_COL32(240, 60, 50, 230), 2.0f);
					} else if (t.link[e]) {
						dl->AddLine(a, b, IM_COL32(255, 220, 60, 200), 1.5f);
					} else {
						dl->AddLine(a, b, IM_COL32(120, 255, 150, 50), 1.0f);
					}
				}
			}
		}

		const ImVec2 mouse = ImGui::GetIO().MousePos;
		const bool   mouseFree = !ImGui::GetIO().WantCaptureMouse;
		if (s.sounds) {
			const auto                sounds = layers->Sounds();
			const W::SoundSource*     hovered = nullptr;
			for (const auto& src : *sounds) {
				ImVec2 c;
				if (!proj(src.pos, c)) {
					continue;
				}
				const ImU32 col = src.marker ? IM_COL32(255, 170, 60, 255) : IM_COL32(110, 200, 255, 255);
				Ring(dl, proj, src.pos, src.sound.maxRadius, (col & 0x00FFFFFF) | IM_COL32(0, 0, 0, 70), 1.0f);
				Ring(dl, proj, src.pos, src.sound.minRadius, (col & 0x00FFFFFF) | IM_COL32(0, 0, 0, 150), 1.5f);
				dl->AddCircleFilled(c, 6.0f, IM_COL32(15, 16, 18, 210));
				dl->AddCircle(c, 6.0f, col, 16, 2.0f);
				dl->AddLine(ImVec2(c.x - 2.0f, c.y - 2.5f), ImVec2(c.x - 2.0f, c.y + 2.5f), col, 1.5f);
				dl->AddLine(ImVec2(c.x + 1.0f, c.y - 3.5f), ImVec2(c.x + 1.0f, c.y + 3.5f), col, 1.5f);
				if (mouseFree && !hovered && std::abs(mouse.x - c.x) < 9.0f && std::abs(mouse.y - c.y) < 9.0f) {
					hovered = &src;
				}
			}
			if (hovered) {
				SoundTooltip(*hovered);
			}
		}

		if (s.playing) {
			for (const auto& p : layers->Playing()) {
				ImVec2 c;
				if (!proj(p.pos, c)) {
					continue;
				}
				const float fade = std::clamp(1.0f - p.age / std::max(p.life, 0.1f), 0.15f, 1.0f);
				const auto  a = static_cast<int>(220.0f * fade);
				const ImU32 col = p.playing ? IM_COL32(120, 255, 200, a) : IM_COL32(180, 180, 190, a);
				const float pulse = std::fmod(p.age, 1.0f);
				Ring(dl, proj, p.pos, std::max(p.minRadius, 30.0f) * (0.5f + pulse), col, 1.5f);
				Ring(dl, proj, p.pos, p.maxRadius, (col & 0x00FFFFFF) | IM_COL32(0, 0, 0, a / 3), 1.0f);
				dl->AddCircleFilled(c, 3.5f, col);
				dl->AddText(ImVec2(c.x + 7.0f, c.y - 7.0f), col, p.name.c_str());
			}
		}

		// The object in hand, if it makes a sound or light: its radius where it would be placed.
		if (handSound) {
			const auto r = bm->GetResult();
			auto*      base = RE::TESForm::LookupByID(bm->Base());
			if (r.hasPose && base) {
				if (const auto info = W::SoundOf(base); info.valid) {
					Ring(dl, proj, r.pos, info.maxRadius, IM_COL32(255, 210, 90, 110), 1.0f);
					Ring(dl, proj, r.pos, info.minRadius, IM_COL32(255, 210, 90, 220), 2.0f);
				}
				if (auto* light = base->As<RE::TESObjectLIGH>(); light && light->data.radius > 0) {
					const auto& c = light->data.color;
					const ImU32 col = IM_COL32(std::max<int>(c.red, 60), std::max<int>(c.green, 60), std::max<int>(c.blue, 60), 200);
					const float radius = static_cast<float>(light->data.radius);
					Ring(dl, proj, r.pos, radius, col, 2.0f);
					Ring(dl, proj, r.pos, radius * 0.5f, (col & 0x00FFFFFF) | IM_COL32(0, 0, 0, 90), 1.0f);
					ImVec2 c2;
					if (proj(r.pos + RE::NiPoint3{ radius, 0.0f, 0.0f }, c2)) {
						dl->AddText(ImVec2(c2.x + 4.0f, c2.y - 8.0f), col, TrF("light {:.0f}", radius).c_str());
					}
				}
			}
			DrawRuler(dl, proj, *bm);
		}
	}
}
