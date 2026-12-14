#include "UI/PanelRegistry.h"
#include "UI/Localization.h"
#include "UI/Theme.h"

namespace Krypton::UI
{
	namespace
	{
		std::string SectionLabel(const PanelDesc& a_p, int a_count, bool a_dirty)
		{
			std::string s = Tr(a_p.title);
			if (a_count > 0) s += std::format("  ({})", a_count);
			if (a_dirty) s += "  *";
			return s;
		}

		void SectionTooltip(const PanelDesc& a_p, int a_count, bool a_dirty)
		{
			if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
				return;
			}
			std::string tip = a_p.tooltip ? Tr(a_p.tooltip) : "";
			if (a_count > 0) tip += (tip.empty() ? "" : "\n") + TrF("{} active on this object", a_count);
			if (a_dirty) tip += (tip.empty() ? "" : "\n") + std::string(Tr("* = unsaved changes in this tab"));
			if (!tip.empty()) ImGui::SetTooltip("%s", tip.c_str());
		}
	}

	PanelRegistry* PanelRegistry::GetSingleton()
	{
		static PanelRegistry s_instance;
		return &s_instance;
	}

	void PanelRegistry::Add(PanelDesc a_panel)
	{
		std::erase_if(panels_, [&](const PanelDesc& p) { return p.id == a_panel.id; });
		panels_.push_back(std::move(a_panel));
		std::stable_sort(panels_.begin(), panels_.end(), [](const PanelDesc& a, const PanelDesc& b) { return a.order < b.order; });
	}

	void PanelRegistry::AddToolbar(ToolbarItem a_item)
	{
		std::erase_if(toolbar_, [&](const ToolbarItem& t) { return t.id == a_item.id; });
		toolbar_.push_back(std::move(a_item));
		std::stable_sort(toolbar_.begin(), toolbar_.end(), [](const ToolbarItem& a, const ToolbarItem& b) { return a.order < b.order; });
	}

	std::vector<const PanelDesc*> PanelRegistry::Visible(const PanelContext& a_ctx) const
	{
		std::vector<const PanelDesc*> out;
		for (const auto& p : panels_) {
			if ((p.needs == PanelNeeds::Target && !a_ctx.snap.active) || (p.needs == PanelNeeds::NoTarget && a_ctx.snap.active)) {
				continue;
			}
			out.push_back(&p);
		}
		return out;
	}

	std::vector<const ToolbarItem*> PanelRegistry::Toolbar(ToolbarAlign a_align) const
	{
		std::vector<const ToolbarItem*> out;
		for (const auto& t : toolbar_) {
			if (t.align == a_align) {
				out.push_back(&t);
			}
		}
		return out;
	}

	void PanelRegistry::Validate(const PanelContext& a_ctx)
	{
		const bool hasTarget = a_ctx.snap.active;
		if (hasTarget != lastHadTarget_) {
			lastHadTarget_ = hasTarget;
			if (hasTarget) {
				selected_ = lastTargetSection_;  // picking an object reopens the section used last time
			}
		}
		const auto vis = Visible(a_ctx);
		const auto it = std::ranges::find_if(vis, [&](const PanelDesc* p) { return p->id == selected_; });
		if (it == vis.end()) {
			selected_ = vis.empty() ? std::string{} : vis.front()->id;
		} else if (hasTarget && (*it)->needs == PanelNeeds::Target) {
			lastTargetSection_ = selected_;
		}
	}

	void PanelRegistry::DrawNavigator(const PanelContext& a_ctx)
	{
		const auto  vis = Visible(a_ctx);
		const char* group = nullptr;
		for (const auto* p : vis) {
			if (!group || std::string_view(group) != p->group) {
				group = p->group;
				if (group && group[0] != '\0') {
					ImGui::Spacing();
					ImGui::SeparatorText(Tr(group));
				}
			}
			const int  count = p->badge ? p->badge(a_ctx) : -1;
			const bool dirty = p->dirty ? p->dirty(a_ctx) : false;
			const bool sel = p->id == selected_;

			ImGui::PushID(p->id.c_str());
			ImGui::PushStyleColor(ImGuiCol_Text, dirty ? Theme::kWarn : (sel ? Theme::kTabTextActive : Theme::kTabTextIdle));
			if (ImGui::Selectable(std::format("{}{}##nav", Tr(p->title), dirty ? "  *" : "").c_str(), sel,
					ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, ImGui::GetFrameHeight()))) {
				Select(p->id);
			}
			ImGui::PopStyleColor();
			SectionTooltip(*p, count, dirty);
			if (count > 0) {
				const std::string num = std::to_string(count);
				const float       w = ImGui::CalcTextSize(num.c_str()).x;
				ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - w - 6.0f);
				ImGui::TextColored(Theme::kAccent, "%s", num.c_str());
			}
			ImGui::PopID();
		}
	}

	void PanelRegistry::DrawAccordion(const PanelContext& a_ctx)
	{
		const auto vis = Visible(a_ctx);
		const auto selIt = std::ranges::find_if(vis, [&](const PanelDesc* p) { return p->id == selected_; });
		const int  selIdx = selIt == vis.end() ? -1 : static_cast<int>(selIt - vis.begin());
		const float headerH = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;

		for (int i = 0; i < static_cast<int>(vis.size()); ++i) {
			const auto* p = vis[i];
			const int   count = p->badge ? p->badge(a_ctx) : -1;
			const bool  dirty = p->dirty ? p->dirty(a_ctx) : false;
			const bool  isSel = i == selIdx;

			ImGui::SetNextItemOpen(isSel, ImGuiCond_Always);
			ImGui::PushStyleColor(ImGuiCol_Text, dirty ? Theme::kWarn : (isSel ? Theme::kTabTextActive : Theme::kTabTextIdle));
			if (isSel) {
				ImGui::PushStyleColor(ImGuiCol_Header, Theme::kTabCountedBg);
			}
			const std::string label = SectionLabel(*p, count, dirty) + "###acc_" + p->id;
			const bool        open = ImGui::CollapsingHeader(label.c_str());
			ImGui::PopStyleColor(isSel ? 2 : 1);
			SectionTooltip(*p, count, dirty);

			if (open && !isSel) {
				Select(p->id);  // opened by a click: it becomes the section shown next frame
				continue;
			}
			if (!isSel || !open) {
				continue;
			}
			// The open section gets the height left after the headers below it, so its lists and
			// tables size themselves as in a window of their own.
			const float reserve = static_cast<float>(vis.size() - 1 - i) * headerH;
			const float bodyH = std::max(160.0f, ImGui::GetContentRegionAvail().y - reserve);
			ImGui::BeginChild(("##accBody_" + p->id).c_str(), ImVec2(0.0f, bodyH));
			if (p->draw) {
				p->draw(a_ctx);
			}
			ImGui::EndChild();
		}
	}

	bool PanelRegistry::BeginStyledTab(const char* a_label, const char* a_id, int a_count, bool a_dirty, const char* a_tooltip)
	{
		std::string title = a_label;
		if (a_count > 0) title += std::format(" ({})", a_count);
		if (a_dirty) title += " *";
		title += "###";
		title += a_id;

		const bool highlight = (a_count > 0 || a_dirty);
		ImGui::PushStyleColor(ImGuiCol_Text, a_dirty ? Theme::kWarn : (highlight ? Theme::kTabTextActive : Theme::kTabTextIdle));
		if (highlight) {
			ImGui::PushStyleColor(ImGuiCol_Tab, Theme::kTabCountedBg);
		}
		const bool openTab = ImGui::BeginTabItem(title.c_str());
		ImGui::PopStyleColor(highlight ? 2 : 1);
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
			std::string tip = a_tooltip ? a_tooltip : "";
			if (a_count > 0) tip += (tip.empty() ? "" : "\n") + TrF("{} active on this object", a_count);
			if (a_dirty) tip += (tip.empty() ? "" : "\n") + std::string(Tr("* = unsaved changes in this tab"));
			if (!tip.empty()) ImGui::SetTooltip("%s", tip.c_str());
		}
		return openTab;
	}
}
