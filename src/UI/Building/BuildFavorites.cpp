#include "BuildTiles.h"
#include "Building/BuildMode.h"
#include "Building/Favorites.h"
#include "UI/Localization.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"

// "Favorites" of the Build section: objects collected in named groups. Tiles can be dragged onto
// another tile (new order, or another group) or onto a group's chip; chips have a right-click menu
// (rename, move, sort, delete).

namespace Krypton::UI::BuildTiles
{
	namespace
	{
		constexpr const char* kDragType = "KRYPTON_FAV";

		struct DragItem
		{
			RE::FormID base{ 0 };
		};

		struct View
		{
			std::string group;  // shown group; "" = all
			char        newGroup[48]{};
			char        rename[48]{};
		};

		View& V()
		{
			static View v;
			return v;
		}

		const char* GroupLabel(const std::string& a_name)
		{
			return a_name == B::Favorites::kDefaultGroup ? Tr(B::Favorites::kDefaultGroup) : a_name.c_str();
		}

		// Drops a dragged favourite before a_target in a_group (or at the end when a_target is 0).
		void DropInto(const std::string& a_group, RE::FormID a_target)
		{
			const auto* payload = ImGui::AcceptDragDropPayload(kDragType);
			if (!payload || payload->DataSize != sizeof(DragItem)) {
				return;
			}
			const auto dragged = static_cast<const DragItem*>(payload->Data)->base;
			auto*      fav = B::Favorites::GetSingleton();
			if (dragged == a_target) {
				return;
			}
			if (fav->GroupOf(dragged) != a_group) {
				fav->Add(dragged, a_group);
			}
			for (const auto& g : fav->Groups()) {
				if (g.name != a_group) {
					continue;
				}
				auto order = g.items;
				std::erase(order, dragged);
				const auto at = a_target ? std::ranges::find(order, a_target) : order.end();
				order.insert(at, dragged);
				fav->SetOrder(a_group, order);
			}
		}

		void DrawGrid(const B::FavoriteGroup& a_g, RE::FormID a_current)
		{
			const float side = std::round(ImGui::GetFontSize() * 5.5f);
			const float gap = 6.0f;
			const int   cols = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (side + gap)));
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
			int col = 0;
			for (const auto id : a_g.items) {
				if (col++ % cols != 0) {
					ImGui::SameLine();
				}
				DrawTile(EntryFor(id), side, id == a_current, false, [&]() {
					if (ImGui::BeginDragDropSource()) {
						const DragItem item{ id };
						ImGui::SetDragDropPayload(kDragType, &item, sizeof(item));
						ImGui::TextUnformatted(EntryLabel(EntryFor(id)).c_str());
						ImGui::EndDragDropSource();
					}
					if (ImGui::BeginDragDropTarget()) {
						DropInto(a_g.name, id);
						ImGui::EndDragDropTarget();
					}
				});
			}
			ImGui::PopStyleVar();
		}

		void GroupChipMenu(const B::FavoriteGroup& a_g)
		{
			auto* fav = B::Favorites::GetSingleton();
			auto& v = V();
			if (ImGui::IsWindowAppearing()) {
				std::snprintf(v.rename, sizeof(v.rename), "%s", a_g.name.c_str());
			}
			ImGui::SetNextItemWidth(180.0f);
			if (ImGui::InputText("##rename", v.rename, sizeof(v.rename), ImGuiInputTextFlags_EnterReturnsTrue) && fav->RenameGroup(a_g.name, v.rename)) {
				if (v.group == a_g.name) {
					v.group = v.rename;
				}
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			ImGui::TextDisabled("%s", Tr("Enter: rename"));
			if (ImGui::MenuItem(Tr("Move left"))) {
				fav->MoveGroup(a_g.name, -1);
			}
			if (ImGui::MenuItem(Tr("Move right"))) {
				fav->MoveGroup(a_g.name, 1);
			}
			if (ImGui::MenuItem(Tr("Sort by name"))) {
				auto order = a_g.items;
				std::ranges::sort(order, [](RE::FormID l, RE::FormID r) {
					return FormUtils::ToLower(EntryLabel(EntryFor(l))) < FormUtils::ToLower(EntryLabel(EntryFor(r)));
				});
				fav->SetOrder(a_g.name, order);
			}
			if (ImGui::MenuItem(Tr("Sort by type"))) {
				auto order = a_g.items;
				std::ranges::stable_sort(order, [](RE::FormID l, RE::FormID r) {
					return static_cast<int>(EntryFor(l).type) < static_cast<int>(EntryFor(r).type);
				});
				fav->SetOrder(a_g.name, order);
			}
			ImGui::Separator();
			if (ImGui::MenuItem(Tr("Delete group"))) {
				fav->RemoveGroup(a_g.name);
				if (v.group == a_g.name) {
					v.group.clear();
				}
			}
			if (!a_g.items.empty()) {
				Widgets::Tooltip(Tr("Its objects move to the first group."));
			}
		}
	}

	std::unordered_set<RE::FormID> FavoriteSet()
	{
		std::unordered_set<RE::FormID> out;
		for (const auto& g : B::Favorites::GetSingleton()->Groups()) {
			out.insert(g.items.begin(), g.items.end());
		}
		return out;
	}

	void FavoriteMenu(RE::FormID a_base)
	{
		auto*      fav = B::Favorites::GetSingleton();
		const auto groups = fav->Groups();
		const auto current = fav->GroupOf(a_base);
		auto&      v = V();
		ImGui::TextDisabled("%s", EntryLabel(EntryFor(a_base)).c_str());
		if (ImGui::BeginMenu(current ? Tr("Move to group") : Tr("Add to favorites"))) {
			for (const auto& g : groups) {
				if (ImGui::MenuItem(GroupLabel(g.name), nullptr, current == g.name)) {
					fav->Add(a_base, g.name);
				}
			}
			if (groups.empty() && ImGui::MenuItem(Tr(B::Favorites::kDefaultGroup))) {
				fav->Add(a_base, B::Favorites::kDefaultGroup);
			}
			ImGui::Separator();
			ImGui::SetNextItemWidth(180.0f);
			if (ImGui::InputTextWithHint("##newGroup", Tr("New group, Enter"), v.newGroup, sizeof(v.newGroup), ImGuiInputTextFlags_EnterReturnsTrue) &&
				v.newGroup[0] != '\0') {
				fav->Add(a_base, v.newGroup);
				v.newGroup[0] = '\0';
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndMenu();
		}
		if (current && ImGui::MenuItem(Tr("Remove from favorites"))) {
			fav->Remove(a_base);
		}
		if (ImGui::MenuItem(Tr("Take into the hand"))) {
			B::BuildMode::GetSingleton()->SelectBase(a_base);
		}
	}

	void DrawFavorites(const PanelContext& a_ctx)
	{
		auto*      fav = B::Favorites::GetSingleton();
		const auto groups = fav->Groups();
		auto&      v = V();
		if (!v.group.empty() && std::ranges::none_of(groups, [&](const auto& g) { return g.name == v.group; })) {
			v.group.clear();
		}
		std::size_t total = 0;
		for (const auto& g : groups) {
			total += g.items.size();
		}
		if (!ImGui::CollapsingHeader(TrF("Favorites ({})###buildFav", total).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
			return;
		}

		// Group chips: click shows the group, drop a tile on one to move it there, right-click for more.
		if (Widgets::Chip(Tr("All##fav"), v.group.empty())) {
			v.group.clear();
		}
		for (const auto& g : groups) {
			ImGui::SameLine(0.0f, 4.0f);
			if (ImGui::GetContentRegionAvail().x < 100.0f) {
				ImGui::NewLine();
			}
			ImGui::PushID(g.name.c_str());
			if (Widgets::Chip(std::format("{} ({})", GroupLabel(g.name), g.items.size()).c_str(), v.group == g.name)) {
				v.group = v.group == g.name ? std::string{} : g.name;
			}
			if (ImGui::BeginDragDropTarget()) {
				DropInto(g.name, 0);
				ImGui::EndDragDropTarget();
			}
			if (ImGui::BeginPopupContextItem("##chipMenu")) {
				GroupChipMenu(g);
				ImGui::EndPopup();
			}
			ImGui::PopID();
		}
		ImGui::SameLine(0.0f, 8.0f);
		if (ImGui::SmallButton(Tr("+ Group"))) {
			ImGui::OpenPopup("##favNewGroup");
		}
		if (ImGui::BeginPopup("##favNewGroup")) {
			ImGui::SetNextItemWidth(200.0f);
			if (ImGui::IsWindowAppearing()) {
				ImGui::SetKeyboardFocusHere();
			}
			if (ImGui::InputTextWithHint("##name", Tr("Group name, Enter"), v.newGroup, sizeof(v.newGroup), ImGuiInputTextFlags_EnterReturnsTrue)) {
				if (fav->AddGroup(v.newGroup)) {
					v.group = FormUtils::Trim(v.newGroup);
				}
				v.newGroup[0] = '\0';
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
		fav->SetCurrentGroup(v.group);

		// Add the object selected in the world (Krypton's inspector selection).
		const RE::FormID selected = a_ctx.snap.active ? a_ctx.snap.activeBaseID : 0;
		ImGui::BeginDisabled(selected == 0);
		if (ImGui::SmallButton(Tr("Add the selected object"))) {
			fav->Add(selected, fav->CurrentGroup());
		}
		ImGui::EndDisabled();
		Widgets::Tooltip(selected ? TrF("Adds {} to {}.", EntryLabel(EntryFor(selected)), GroupLabel(fav->CurrentGroup())).c_str() :
		                            Tr("Select an object in the world first (or press Shift+C over it in build mode)."));

		if (total == 0) {
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s",
				Tr("Right-click an object in the catalog to add it, or press Shift+C over an object in the world while building."));
			ImGui::PopTextWrapPos();
			return;
		}
		const auto current = B::BuildMode::GetSingleton()->Base();
		for (const auto& g : groups) {
			if (!v.group.empty() && g.name != v.group) {
				continue;
			}
			if (v.group.empty()) {
				if (g.items.empty()) {
					continue;
				}
				ImGui::SeparatorText(GroupLabel(g.name));
			}
			ImGui::PushID(g.name.c_str());
			DrawGrid(g, current);
			ImGui::PopID();
		}
	}
}
