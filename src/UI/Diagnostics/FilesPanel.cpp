#include "Diagnostics/ObjectFiles.h"
#include "Diagnostics/RefJobCache.h"
#include "UI/DiagnosticsUI.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"

// "Files" section: the selected object's model and textures, whether the game finds them and which
// mods provide them.

namespace Krypton::UI::Diagnostics
{
	namespace
	{
		namespace D = Krypton::Diagnostics;

		D::RefJobCache<D::ObjectFiles> g_files;

		std::shared_ptr<const D::ObjectFiles> Current(const PanelContext& a_ctx)
		{
			return g_files.Get(a_ctx.snap.report.refFormID, &D::CheckObjectFiles);
		}

		int ProblemCount(const PanelContext& a_ctx)
		{
			const auto files = Current(a_ctx);
			return files ? static_cast<int>(files->issues.size()) : 0;
		}

		void DrawProviders(const D::FileRow& a_row)
		{
			if (a_row.providers.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", a_row.exists ? Tr("game archive") : "-");
				return;
			}
			const auto& win = a_row.providers.front();
			ImGui::BeginGroup();
			ImGui::TextColored(win.archive ? Theme::kBsaTint : Theme::kGood, "%s", win.source.c_str());
			if (a_row.providers.size() > 1) {
				ImGui::SameLine();
				ImGui::TextColored(Theme::kWarn, "+%zu", a_row.providers.size() - 1);
			}
			ImGui::EndGroup();
			if (ImGui::IsItemHovered()) {
				ImGui::BeginTooltip();
				ImGui::TextColored(Theme::kAccent, "%s", Tr("Mods with this file (the first one wins):"));
				for (const auto& p : a_row.providers) {
					ImGui::TextColored(p.winner ? Theme::kGood : Theme::kMuted, "%s %s", p.winner ? ">" : " ", p.source.c_str());
				}
				ImGui::EndTooltip();
			}
		}

		void DrawFileTable(const D::ObjectFiles& a_files, float a_height)
		{
			constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
			if (!ImGui::BeginTable("##files", 4, kFlags, ImVec2(0.0f, a_height))) {
				return;
			}
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn(Tr("Kind"), ImGuiTableColumnFlags_WidthFixed, 90.0f);
			ImGui::TableSetupColumn(Tr("File"), ImGuiTableColumnFlags_WidthStretch, 0.55f);
			ImGui::TableSetupColumn(Tr("Parts"), ImGuiTableColumnFlags_WidthStretch, 0.2f);
			ImGui::TableSetupColumn(Tr("Provided by"), ImGuiTableColumnFlags_WidthStretch, 0.25f);
			ImGui::TableHeadersRow();
			int id = 0;
			for (const auto& row : a_files.rows) {
				ImGui::PushID(id++);
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextColored(Theme::kMuted, "%s", Tr(row.kind));
				ImGui::TableNextColumn();
				ImGui::TextColored(row.exists ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : Theme::kBad, "%s%s", row.exists ? "" : "[!] ", row.path.c_str());
				if (row.path.starts_with("textures\\")) {
					Widgets::TexturePreviewTooltip(row.path, row.exists ? row.path : row.path + "\n" + Tr("The game cannot find this file."));
				} else if (!row.exists) {
					Widgets::Tooltip(Tr("The game cannot find this file."));
				}
				ImGui::TableNextColumn();
				ImGui::TextColored(Theme::kMuted, "%s", row.parts.c_str());
				ImGui::TableNextColumn();
				DrawProviders(row);
				ImGui::PopID();
			}
			ImGui::EndTable();
		}

		void Draw(const PanelContext& a_ctx)
		{
			const auto files = Current(a_ctx);
			if (ImGui::SmallButton(Tr("Check again"))) {
				D::ClearAssetCache();
				g_files.Invalidate();
			}
			Widgets::Tooltip(Tr("Reads the object's files again (after changing textures or installing a mod)."));
			ImGui::SameLine();
			if (!files) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Checking the object's files..."));
				return;
			}
			const auto missing = std::ranges::count_if(files->rows, [](const D::FileRow& r) { return !r.exists; });
			ImGui::TextColored(missing ? Theme::kBad : Theme::kGood, "%s",
				missing ? TrF("{} of {} files are missing", missing, files->rows.size()).c_str() : TrF("All {} files found", files->rows.size()).c_str());

			const float avail = ImGui::GetContentRegionAvail().y;
			const float issuesH = files->issues.empty() ? 0.0f : std::min(avail * 0.4f, 60.0f + 44.0f * static_cast<float>(files->issues.size()));
			DrawFileTable(*files, std::max(120.0f, avail - issuesH - (issuesH > 0.0f ? ImGui::GetFrameHeightWithSpacing() * 2.0f : 0.0f)));
			if (!files->issues.empty()) {
				Widgets::SectionTitle(Tr("Problems"));
				DrawIssueTable("objIssues", files->issues, a_ctx, 0.0f, false);
			}
		}
	}

	void RegisterFilesPanel()
	{
		PanelRegistry::GetSingleton()->Add({ .id = "FilesTab", .group = TrN("Object"), .title = TrN("Files"),
			.tooltip = TrN("The object's model and textures: missing files and which mod provides each one."),
			.order = 250, .needs = PanelNeeds::Target, .place = PanelPlace::More,
			.badge = &ProblemCount,
			.draw = &Draw });
	}
}
