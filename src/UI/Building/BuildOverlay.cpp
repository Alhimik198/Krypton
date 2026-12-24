#include "Building/BuildMode.h"
#include "UI/BuildUI.h"
#include "UI/Localization.h"
#include "World/WorldLayers.h"

// What build mode draws over the scene: the sound and light radius of the object in hand and the ruler.

namespace Krypton::UI::BuildOverlay
{
	namespace
	{
		namespace W = Krypton::World;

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
	}

	void Draw(float a_viewW, float a_viewH)
	{
		auto* bm = Building::BuildMode::GetSingleton();
		if (!bm->IsActive()) {
			return;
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

		// The object in hand, if it makes a sound or light: its radius where it would be placed.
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
