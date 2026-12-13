#include "UI/PanelRegistry.h"
#include "UI/Localization.h"
#include "UI/Theme.h"

namespace Krypton::UI
{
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

	std::vector<const PanelDesc*> PanelRegistry::Visible(DockSide a_side, std::string_view a_parent, const PanelContext& a_ctx) const
	{
		std::vector<const PanelDesc*> out;
		for (const auto& p : panels_) {
			if (p.side != a_side || p.parent != a_parent) {
				continue;
			}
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

	void PanelRegistry::DrawTabs(DockSide a_side, std::string_view a_parent, const PanelContext& a_ctx) const
	{
		const auto list = Visible(a_side, a_parent, a_ctx);
		if (list.empty()) {
			return;
		}
		const std::string barId = std::format("##tabs_{}_{}", static_cast<int>(a_side), a_parent);
		if (!ImGui::BeginTabBar(barId.c_str(), ImGuiTabBarFlags_FittingPolicyScroll)) {
			return;
		}
		for (const auto* p : list) {
			const int  count = p->badge ? p->badge(a_ctx) : -1;
			const bool dirty = p->dirty ? p->dirty(a_ctx) : false;
			if (BeginStyledTab(Tr(p->title), p->id.c_str(), count, dirty, p->tooltip ? Tr(p->tooltip) : nullptr)) {
				if (p->draw) {
					p->draw(a_ctx);
				} else {
					DrawTabs(a_side, p->id, a_ctx);
				}
				ImGui::EndTabItem();
			}
		}
		ImGui::EndTabBar();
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
