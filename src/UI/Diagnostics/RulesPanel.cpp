#include "Diagnostics/RefJobCache.h"
#include "Frameworks/FrameworkRules.h"
#include "UI/DiagnosticsUI.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"

// "Mod rules" section: SPID / KID / SkyPatcher / FLM / CID / InventoryInjector / LightPlacer /
// SoundDistributor rules that apply to the selected object at runtime, so an edit that "does not
// stick" can be traced to the mod changing it after the plugins load.

namespace Krypton::UI::Diagnostics
{
	namespace
	{
		using Hits = std::vector<Frameworks::RuleHit>;

		Krypton::Diagnostics::RefJobCache<Hits> g_hits;

		std::shared_ptr<const Hits> Current(const PanelContext& a_ctx)
		{
			if (!Frameworks::FrameworkRules::GetSingleton()->IsReady()) {
				return nullptr;
			}
			return g_hits.Get(a_ctx.snap.report.refFormID, [](RE::TESObjectREFR* a_ref) {
				return Frameworks::FrameworkRules::GetSingleton()->FindRules(a_ref);
			});
		}

		void DrawSources()
		{
			std::string line;
			for (const auto& s : Frameworks::FrameworkRules::GetSingleton()->Stats()) {
				line += std::format("{}{}: {}", line.empty() ? "" : "   ", s.name, s.rules);
			}
			ImGui::TextColored(Theme::kMuted, "%s", line.empty() ? Tr("No SPID, KID, SkyPatcher or similar configs in this load order.") :
			                                                       TrF("Rules read: {}", line).c_str());
		}

		void Draw(const PanelContext& a_ctx)
		{
			if (!Frameworks::FrameworkRules::GetSingleton()->IsReady()) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Reading the SPID, KID, SkyPatcher... configs of the load order..."));
				return;
			}
			DrawSources();
			const auto hits = Current(a_ctx);
			if (ImGui::SmallButton(Tr("Check again##rules"))) {
				g_hits.Invalidate();
			}
			ImGui::SameLine();
			if (!hits) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Matching rules..."));
				return;
			}
			if (hits->empty()) {
				ImGui::TextColored(Theme::kGood, "%s", Tr("No runtime distribution rule targets this object."));
				return;
			}
			ImGui::TextColored(Theme::kAccent, "%s", TrF("{} rules may change this object after the game loads", hits->size()).c_str());
			Widgets::HelpMarker(Tr("Matched from the config files; chance and some filters (skills, conditions) are not evaluated, "
								   "so a rule can be listed without having applied. \"applied\" means its result is present now."));

			constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
			if (!ImGui::BeginTable("##rules", 4, kFlags, ImVec2(0.0f, 0.0f))) {
				return;
			}
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn(Tr("Mod"), ImGuiTableColumnFlags_WidthFixed, 110.0f);
			ImGui::TableSetupColumn(Tr("What it does"), ImGuiTableColumnFlags_WidthStretch, 0.45f);
			ImGui::TableSetupColumn(Tr("Why it matches"), ImGuiTableColumnFlags_WidthStretch, 0.35f);
			ImGui::TableSetupColumn(Tr("Details"), ImGuiTableColumnFlags_WidthStretch, 0.2f);
			ImGui::TableHeadersRow();
			int id = 0;
			for (const auto& h : *hits) {
				ImGui::PushID(id++);
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextColored(Theme::kAccent, "%s", h.framework);
				ImGui::TextColored(Theme::kMuted, "%s", h.file.c_str());
				ImGui::TableNextColumn();
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(h.action.c_str());
				ImGui::TableNextColumn();
				ImGui::TextColored(Theme::kMuted, "%s", h.reason.c_str());
				ImGui::TableNextColumn();
				if (h.applied) {
					ImGui::TextColored(Theme::kGood, "%s", Tr("applied"));
				}
				ImGui::TextColored(Theme::kMuted, "%s", h.details.c_str());
				ImGui::PopTextWrapPos();
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
	}

	void RegisterRulesPanel()
	{
		PanelRegistry::GetSingleton()->Add({ .id = "RulesTab", .group = TrN("Object"), .title = TrN("Mod rules"),
			.tooltip = TrN("SPID, KID, SkyPatcher, LightPlacer... rules that change this object while the game runs."),
			.order = 350, .needs = PanelNeeds::Target, .place = PanelPlace::More,
			.badge = [](const PanelContext& c) {
				const auto hits = Current(c);
				return hits ? static_cast<int>(hits->size()) : 0;
			},
			.draw = &Draw });
	}
}
