#include "Building/BuildCatalog.h"
#include "Building/BuildMode.h"
#include "Building/PlacementStore.h"
#include "UI/BuildUI.h"
#include "UI/Localization.h"
#include "UI/Theme.h"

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
			void Key(const char* a_key, const char* a_what)
			{
				ImGui::TextColored(Theme::kAccent, "%s", a_key);
				ImGui::SameLine(0.0f, 4.0f);
				ImGui::TextColored(Theme::kMuted, "%s", a_what);
				ImGui::SameLine(0.0f, 14.0f);
			}
		}

		void Draw()
		{
			auto*      bm = Building::BuildMode::GetSingleton();
			const auto p = bm->GetParams();
			const auto r = bm->GetResult();
			const auto base = bm->Base();

			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y - 64.0f), ImGuiCond_Always,
				ImVec2(0.5f, 1.0f));
			ImGui::SetNextWindowBgAlpha(0.78f);
			constexpr auto kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
			                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
			if (!ImGui::Begin("##KryptonBuildHud", nullptr, kFlags)) {
				ImGui::End();
				return;
			}

			// Line 1: what is in hand and where it goes.
			if (base == 0) {
				ImGui::TextColored(Theme::kWarn, "%s", Tr("Build mode: pick an object in the Build section (or press C over an object)."));
			} else {
				ImGui::TextColored(Theme::kAccent, "%s", BuildLabel(base).c_str());
				ImGui::SameLine();
				const char* where = !r.hasPose ? Tr("Point at the world") : (r.onSurface ? Tr("On a surface") : Tr("In the air"));
				ImGui::TextColored(r.onSurface ? Theme::kGood : Theme::kWarn, "%s", where);
				ImGui::SameLine();
				ImGui::TextColored(Theme::kMuted, "%s", TrF("Turn {:.0f}° | Lift {:.0f} | Reach {:.0f}", p.yawDeg, p.lift, p.reach).c_str());
				if (p.snap || p.alignToSurface) {
					ImGui::SameLine();
					ImGui::TextColored(Theme::kGood, "%s%s%s", p.snap ? Tr("Grid") : "", p.snap && p.alignToSurface ? " + " : "",
						p.alignToSurface ? Tr("Follow slope") : "");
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
					ImGui::TextColored(cur ? Theme::kAccent : Theme::kMuted, "%zu %s", i + 1, label.c_str());
				}
			}

			// Line 3: controls.
			Key(Tr("LMB"), Tr("place"));
			Key(Tr("Wheel"), Tr("farther / closer"));
			Key(Tr("Shift+Wheel"), Tr("turn"));
			Key(Tr("Alt+Wheel"), Tr("up / down"));
			Key("Ctrl", Tr("fine steps"));
			Key("V", Tr("grid"));
			Key("N", Tr("follow slope"));
			Key("R", Tr("reset"));
			Key("C", Tr("take the same"));
			Key("X", Tr("remove placed"));
			Key("Esc", Tr("exit"));
			ImGui::NewLine();
			if (r.hoverRef != 0) {
				ImGui::TextColored(Theme::kMuted, "%s", TrF("Under the cursor: {}{}", BuildLabel(r.hoverBase), r.hoverPlaced ? Tr(" (placed with Krypton)") : "").c_str());
			}
			ImGui::End();
		}
	}
}
