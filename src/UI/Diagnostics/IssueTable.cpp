#include "UI/DiagnosticsUI.h"
#include "UI/InspectorUI.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"

namespace Krypton::UI::Diagnostics
{
	using Krypton::Diagnostics::Issue;
	using Krypton::Diagnostics::Severity;

	void RegisterDiagnosticsPanels()
	{
		RegisterFilesPanel();
		RegisterRulesPanel();
		RegisterCellCheckPanel();
	}

	ImVec4 SeverityColor(Severity a_severity)
	{
		switch (a_severity) {
		case Severity::Critical: return Theme::kBad;
		case Severity::Warning: return Theme::kWarn;
		default: return Theme::kMuted;
		}
	}

	void SelectReference(const PanelContext& a_ctx, RE::FormID a_ref)
	{
		InspectorUI::GuardedSwitch(a_ctx.snap, [a_ref]() {
			Preview::PreviewSession::GetSingleton()->InspectByRefSpec(FormUtils::FormatHexFormID(a_ref));
		});
	}

	void DrawIssueTable(const char* a_id, const std::vector<Issue>& a_issues, const PanelContext& a_ctx, float a_height, bool a_selectable)
	{
		ImGui::PushID(a_id);
		// Severity filter, remembered per table.
		static std::unordered_map<ImGuiID, std::array<bool, 3>> s_show;
		auto& show = s_show.try_emplace(ImGui::GetID("show"), std::array<bool, 3>{ true, true, true }).first->second;
		std::array<int, 3> counts{};
		for (const auto& i : a_issues) {
			++counts[static_cast<std::size_t>(i.severity)];
		}
		for (const auto sev : { Severity::Critical, Severity::Warning, Severity::Info }) {
			const auto idx = static_cast<std::size_t>(sev);
			if (counts[idx] == 0) continue;
			if (Widgets::Chip(std::format("{}: {}##sev{}", Tr(Krypton::Diagnostics::SeverityName(sev)), counts[idx], idx).c_str(), show[idx])) {
				show[idx] = !show[idx];
			}
			ImGui::SameLine();
		}
		ImGui::NewLine();

		constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
		if (ImGui::BeginTable("##issues", 3, kFlags, ImVec2(0.0f, a_height))) {
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn(Tr("Problem"), ImGuiTableColumnFlags_WidthFixed, 130.0f);
			ImGui::TableSetupColumn(Tr("Object"), ImGuiTableColumnFlags_WidthStretch, 0.4f);
			ImGui::TableSetupColumn(Tr("Details"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
			ImGui::TableHeadersRow();
			int row = 0;
			for (const auto& i : a_issues) {
				if (!show[static_cast<std::size_t>(i.severity)]) continue;
				ImGui::PushID(row++);
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextColored(SeverityColor(i.severity), "%s", Tr(i.category));
				ImGui::TableNextColumn();
				const bool isRef = a_selectable && i.ref != 0;
				if (isRef && ImGui::SmallButton(Tr("Select"))) {
					SelectReference(a_ctx, i.ref);
				}
				if (isRef) {
					Widgets::Tooltip(Tr("Select this object in Krypton."));
					ImGui::SameLine();
				}
				ImGui::TextUnformatted(i.refName.empty() && i.ref ? FormUtils::FormatHexFormID(i.ref).c_str() : i.refName.c_str());
				if (i.ref != 0 && ImGui::IsItemHovered()) {
					ImGui::SetTooltip("%s\n%s", FormUtils::FormatHexFormID(i.ref).c_str(), i.plugin.c_str());
				}
				ImGui::TableNextColumn();
				ImGui::PushTextWrapPos(0.0f);
				if (!i.path.empty()) {
					ImGui::TextColored(Theme::kMuted, "%s", i.path.c_str());
				}
				ImGui::TextUnformatted(i.detail.c_str());
				ImGui::PopTextWrapPos();
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		ImGui::PopID();
	}
}
