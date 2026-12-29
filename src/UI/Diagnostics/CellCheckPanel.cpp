#include "Diagnostics/CellAudit.h"
#include "UI/DiagnosticsUI.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"

// "Cell check" section: one click checks the player's cell (or the loaded cells around the player
// outside) for missing files, flickering lights, NavMesh and door problems, deleted links and
// stacked duplicates; results can be exported.

namespace Krypton::UI::Diagnostics
{
	namespace
	{
		namespace D = Krypton::Diagnostics;

		void DrawSummary(const D::CellReport& a_rep)
		{
			ImGui::TextColored(Theme::kAccent, "%s (%s)", a_rep.cellName.c_str(), FormUtils::FormatHexFormID(a_rep.cellID).c_str());
			ImGui::SameLine();
			ImGui::TextColored(Theme::kMuted, "%s", a_rep.time.c_str());
			ImGui::TextColored(Theme::kMuted, "%s", TrF("{} objects{} | {} lights | {} load doors | {} NavMeshes ({} triangles){}", a_rep.refs,
				a_rep.truncated ? "+" : "", a_rep.lights, a_rep.doors, a_rep.navMeshes, a_rep.navTris,
				a_rep.interior ? std::string{} : std::string(" | ") + Tr("nearby cells included")).c_str());
			if (!a_rep.cellChain.empty()) {
				std::string chain;
				for (const auto& p : a_rep.cellChain) {
					chain += (chain.empty() ? "" : " > ") + p;
				}
				ImGui::TextColored(Theme::kMuted, "%s", TrF("Cell record edited by: {}", chain).c_str());
			}
		}

		void DrawPlugins(const D::CellReport& a_rep)
		{
			if (!ImGui::CollapsingHeader(TrF("Plugins with objects here ({})###cellPlugins", a_rep.plugins.size()).c_str())) {
				return;
			}
			if (ImGui::BeginTable("##cellPlugins", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0.0f, 160.0f))) {
				for (const auto& p : a_rep.plugins) {
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::Text("%zu", p.refs);
					ImGui::TableNextColumn();
					ImGui::TextColored(p.editsCell ? Theme::kAccent : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s", p.plugin.c_str());
					if (p.editsCell) {
						Widgets::Tooltip(Tr("Also edits the cell record itself (lighting, water, owner...)."));
					}
				}
				ImGui::EndTable();
			}
		}

		void Draw(const PanelContext& a_ctx)
		{
			auto*      audit = D::CellAudit::GetSingleton();
			const auto rep = audit->Latest();
			ImGui::BeginDisabled(audit->Pending());
			if (Widgets::PrimaryButton((std::string(audit->Pending() ? Tr("Checking...") : Tr("Check this cell")) + "###cellCheck").c_str())) {
				audit->Request();
			}
			ImGui::EndDisabled();
			Widgets::Tooltip(Tr("Checks the cell you are in (outside: the loaded cells around you). Takes a moment in big cells."));
			if (rep && rep->ran) {
				ImGui::SameLine();
				if (ImGui::Button(Tr("Export report"))) {
					std::filesystem::path json, txt;
					std::string           error;
					Widgets::Notify(audit->Export(json, txt, error) ? TrF("Report saved: {}", FormUtils::PathToUtf8(txt)) :
					                                                  TrF("Could not save the report: {}", error));
				}
				Widgets::Tooltip(Tr("Saves the report as .txt and .json in Data\\SKSE\\Plugins\\Krypton\\Audits."));
			}
			if (!rep || !rep->ran) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Not checked yet."));
				return;
			}
			DrawSummary(*rep);
			DrawPlugins(*rep);
			if (rep->issues.empty()) {
				ImGui::TextColored(Theme::kGood, "%s", Tr("No problems found."));
				return;
			}
			DrawIssueTable("cellIssues", rep->issues, a_ctx, 0.0f, true);
		}
	}

	void RegisterCellCheckPanel()
	{
		PanelRegistry::GetSingleton()->Add({ .id = "CellCheckTab", .group = TrN("Location"), .title = TrN("Cell check"),
			.tooltip = TrN("Find missing files, flickering lights, NavMesh and door problems in the cell you are in."),
			.order = 850, .place = PanelPlace::More,
			.badge = [](const PanelContext&) {
				const auto rep = D::CellAudit::GetSingleton()->Latest();
				return rep ? static_cast<int>(rep->issues.size()) : 0;
			},
			.draw = &Draw });
	}
}
