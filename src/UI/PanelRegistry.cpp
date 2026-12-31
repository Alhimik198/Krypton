#include "UI/PanelRegistry.h"
#include "Building/BuildMode.h"
#include "UI/Localization.h"
#include "UI/Theme.h"

namespace Krypton::UI
{
	namespace
	{
		const std::string kBuildId{ "BuildTab" };
		const std::string kItemsId{ "ItemTab" };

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
			if (p.place == PanelPlace::Build || p.place == PanelPlace::Items || p.place == PanelPlace::Window) {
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

	const PanelDesc* PanelRegistry::Find(std::string_view a_id) const
	{
		const auto it = std::ranges::find_if(panels_, [&](const PanelDesc& p) { return p.id == a_id; });
		return it != panels_.end() ? &*it : nullptr;
	}

	bool PanelRegistry::AboutObject(std::string_view a_id) const
	{
		const auto* p = Find(a_id);
		return p && (p->needs == PanelNeeds::Target || std::string_view(p->group) == "Object");
	}

	const std::string& PanelRegistry::Selected() const 
	{
		return mode_ == Mode::Build ? kBuildId : mode_ == Mode::Items ? kItemsId : selected_;
	}

	void PanelRegistry::Select(std::string_view a_id)
	{
		const auto* p = Find(a_id);
		if (p && p->place == PanelPlace::Build) {
			ToBuild();
		} else if (p && p->place == PanelPlace::Items) {
			ToItems(true);
		} else if (p && p->place == PanelPlace::Window) {
			windows_.emplace(a_id);
			focusWindow_ = a_id;
		} else {
			if (mode_ != Mode::Properties) {
				Leave(Mode::Properties, true);
			}
			selected_ = a_id;
		}
	}

	void PanelRegistry::SelectForTarget(std::string_view a_id)
	{
		lastTargetSection_ = a_id;
		if (mode_ != Mode::Properties) {
			ToProperties(true);
		}
		if (lastHadTarget_) {
			selected_ = a_id;
		}
	}

	void PanelRegistry::Leave(Mode a_to, bool a_back)
	{
		if (!a_back) {
			fromBuild_ = false;
			back_.reset();
		} else if (mode_ == Mode::Build) {
			fromBuild_ = true;
			back_.reset();
		} else if (mode_ != a_to) {
			back_ = mode_;
		}
		mode_ = a_to;
	}

	void PanelRegistry::ToBuild() { Leave(Mode::Build, false); }

	void PanelRegistry::ToItems(bool a_back)
	{
		if (mode_ == Mode::Items && a_back) {
			return;
		}
		Building::BuildMode::GetSingleton()->SetActive(false);  // nothing stays in the hand
		Leave(Mode::Items, a_back);
	}

	void PanelRegistry::GoBack()
	{
		const auto to = Back().value_or(Mode::Properties);
		const bool fromBuild = fromBuild_ && to != Mode::Build;
		switch (to) {
		case Mode::Build: ToBuild(); break;
		case Mode::Items: ToItems(false); break;
		default: ToProperties(false); break;
		}
		fromBuild_ = fromBuild;
	}

	void PanelRegistry::ToProperties(bool a_back)
	{
		Building::BuildMode::GetSingleton()->SetActive(false);  // nothing stays in the hand
		Leave(Mode::Properties, a_back);
		if (lastHadTarget_ && !AboutObject(selected_)) {
			selected_ = lastTargetSection_;
		}
	}

	void PanelRegistry::CloseWindow(std::string_view a_id)
	{
		if (const auto it = windows_.find(a_id); it != windows_.end()) {
			windows_.erase(it);
		}
	}

	bool PanelRegistry::Validate(const PanelContext& a_ctx)
	{
		const bool hasTarget = a_ctx.snap.active;
		const bool opened = opened_.exchange(false);
		if (opened) {
			Leave(Mode::Properties, false);
			selected_ = hasTarget ? lastTargetSection_ : std::string{};
			windows_.clear();
		}
		// Taking an object into the hand (also by a script) means building.
		const bool hand = Building::BuildMode::GetSingleton()->IsActive();
		if (hand && !handWasOn_) {
			ToBuild();
		}
		handWasOn_ = hand;

		if (hasTarget != lastHadTarget_) {
			lastHadTarget_ = hasTarget;
			if (hasTarget) {
				selected_ = lastTargetSection_;  // picking an object reopens the section used last time
			}
		}
		if (clicked_.exchange(false)) {
			clickFrames_ = 3;
		}
		if (clickFrames_ > 0) {
			--clickFrames_;
			if (hasTarget) {
				clickFrames_ = 0;
				if (mode_ == Mode::Items) {
					ToProperties(true);
				}
				if (!AboutObject(selected_)) {
					selected_ = lastTargetSection_;
				}
			}
		}
		const auto vis = Visible(a_ctx);
		const auto it = std::ranges::find_if(vis, [&](const PanelDesc* p) { return p->id == selected_; });
		if (it == vis.end()) {
			selected_ = vis.empty() ? std::string{} : vis.front()->id;
		} else if (hasTarget && (*it)->needs == PanelNeeds::Target) {
			lastTargetSection_ = selected_;
		}
		return opened;
	}

	void PanelRegistry::DrawTabs(const PanelContext& a_ctx)
	{
		std::vector<const PanelDesc*> tabs, more;
		for (const auto* p : Visible(a_ctx)) {
			// Without an object there are only a few sections: no list needed.
			(a_ctx.snap.active && p->place == PanelPlace::More ? more : tabs).push_back(p);
		}
		const auto  isDirty = [&](const PanelDesc* a_p) { return a_p->dirty && a_p->dirty(a_ctx); };
		const auto& style = ImGui::GetStyle();
		const float gap = 4.0f;
		const float avail = ImGui::GetContentRegionAvail().x;
		float       cell = more.empty() ? 0.0f : ImGui::CalcTextSize(Tr("More")).x;
		for (const auto* p : tabs) {
			cell = std::max(cell, ImGui::CalcTextSize(Tr(p->title)).x);
		}
		cell += ImGui::CalcTextSize(" *").x + style.FramePadding.x * 2.0f;
		const int   total = static_cast<int>(tabs.size()) + (more.empty() ? 0 : 1);
		const int   cols = std::clamp(static_cast<int>((avail + gap) / (cell + gap)), 1, std::max(1, total));
		const float width = std::floor((avail - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols));

		int        at = 0;
		const auto button = [&](const std::string& a_label, bool a_open, bool a_unsaved, int a_count) {
			if (at++ % cols != 0) {
				ImGui::SameLine(0.0f, gap);
			}
			ImGui::PushStyleColor(ImGuiCol_Text, a_unsaved && !a_open ? Theme::kWarn : (a_open || a_count > 0 ? Theme::kTabTextActive : Theme::kTabTextIdle));
			if (a_open) {
				Theme::PushActiveButtonStyle();
			} else if (a_count > 0) {
				ImGui::PushStyleColor(ImGuiCol_Button, Theme::kTabCountedBg);
			}
			const bool hit = ImGui::Button(a_label.c_str(), ImVec2(width, 0.0f));
			if (a_open) {
				Theme::PopActiveButtonStyle();
			} else if (a_count > 0) {
				ImGui::PopStyleColor();
			}
			ImGui::PopStyleColor();
			if (a_count > 0) {
				const auto   num = std::to_string(a_count);
				const float  size = ImGui::GetFontSize() * 0.72f;
				const ImVec2 max = ImGui::GetItemRectMax();
				const ImVec2 min = ImGui::GetItemRectMin();
				const float  w = ImGui::CalcTextSize(num.c_str()).x * 0.72f;
				ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), size, ImVec2(max.x - w - 4.0f, min.y), ImGui::GetColorU32(a_open ? Theme::kTabTextActive : Theme::kAccent), num.c_str());
			}
			return hit;
		};

		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
		for (const auto* p : tabs) {
			const int  count = p->badge ? p->badge(a_ctx) : 0;
			const bool dirty = isDirty(p);
			if (button(std::format("{}{}###tab_{}", Tr(p->title), dirty ? " *" : "", p->id), p->id == selected_, dirty, count)) {
				selected_ = p->id;
			}
			SectionTooltip(*p, count, dirty);
		}
		const PanelDesc* fromMore = nullptr;
		if (!more.empty()) {
			bool dirty = false;
			for (const auto* p : more) {
				dirty |= isDirty(p);
				if (p->id == selected_) {
					fromMore = p;
				}
			}
			if (button(std::format("{}{}###tab_More", Tr("More"), dirty ? " *" : ""), fromMore != nullptr, dirty, 0)) {
				ImGui::OpenPopup("##moreSections");
			}
		}
		ImGui::PopStyleVar();
		if (!more.empty() && ImGui::BeginPopup("##moreSections")) {
			for (const auto* p : more) {
				const int  count = p->badge ? p->badge(a_ctx) : 0;
				const bool dirty = isDirty(p);
				auto       label = std::string(Tr(p->title));
				if (count > 0) label += std::format("  ({})", count);
				if (dirty) label += "  *";
				if (ImGui::Selectable(std::format("{}###more_{}", label, p->id).c_str(), p == fromMore)) {
					selected_ = p->id;
				}
				SectionTooltip(*p, count, dirty);
			}
			ImGui::EndPopup();
		}
		if (fromMore) {
			ImGui::TextColored(Theme::kAccent, "%s", Tr(fromMore->title));
		}
	}

	void PanelRegistry::DrawSection(const PanelContext& a_ctx)
	{
		const auto* p = Find(selected_);
		if (!p) {
			return;
		}
		ImGui::Separator();
		ImGui::BeginChild(("##section_" + p->id).c_str(), ImVec2(0.0f, std::max(160.0f, ImGui::GetContentRegionAvail().y)));
		if (p->draw) {
			p->draw(a_ctx);
		}
		ImGui::EndChild();
	}

	void PanelRegistry::DrawBuild(const PanelContext& a_ctx)
	{
		if (const auto* p = Find(kBuildId); p && p->draw) {
			p->draw(a_ctx);
		}
	}

	void PanelRegistry::DrawItems(const PanelContext& a_ctx)
	{
		if (const auto* p = Find(kItemsId); p && p->draw) {
			ImGui::BeginChild("##itemsMode", ImVec2(0.0f, std::max(160.0f, ImGui::GetContentRegionAvail().y)));
			p->draw(a_ctx);
			ImGui::EndChild();
		}
	}

	void PanelRegistry::DrawWindows(const PanelContext& a_ctx, const ImVec4& a_free)
	{
		for (const auto& p : panels_) {
			if (p.place != PanelPlace::Window || !WindowOpen(p.id)) {
				continue;
			}
			const float w = std::clamp((a_free.z - a_free.x) - 24.0f, 340.0f, 480.0f);
			const float h = std::max(260.0f, (a_free.w - a_free.y) * 0.7f);
			ImGui::SetNextWindowPos(ImVec2(a_free.x + 12.0f, a_free.y + 12.0f), ImGuiCond_FirstUseEver);
			ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
			ImGui::SetNextWindowSizeConstraints(ImVec2(320.0f, 200.0f), ImVec2(FLT_MAX, std::max(200.0f, a_free.w - a_free.y)));
			if (focusWindow_ == p.id) {
				ImGui::SetNextWindowFocus();
				ImGui::SetNextWindowCollapsed(false);
				focusWindow_.clear();
			}
			bool open = true;
			if (ImGui::Begin(std::format("{}###Krypton_{}", Tr(p.title), p.id).c_str(), &open) && p.draw) {
				p.draw(a_ctx);
			}
			ImGui::End();
			if (!open) {
				CloseWindow(p.id);
			}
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
