#include "Building/BuildCatalog.h"
#include "Building/BuildMode.h"
#include "Building/PlacementStore.h"
#include "Core/MainTask.h"
#include "UI/BuildUI.h"
#include "UI/DiagnosticsUI.h"
#include "UI/Localization.h"
#include "UI/PanelRegistry.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"

// "Build" section: search the catalog of placeable objects, take one into the hand, see and manage
// the objects placed so far. The toolbar gets a Build switch.

namespace Krypton::UI
{
	namespace
	{
		namespace B = Krypton::Building;

		// Undo labels written by PlacementStore ("<prefix>: <name>"); listed so they get translated.
		[[maybe_unused]] constexpr const char* kStatusPrefixes[] = { TrN("Placed object"), TrN("Removed placed object"),
			TrN("Moved placed object") };

		struct CatalogView
		{
			char                     query[128]{};
			int                      type{ -1 };  // index into BuildCatalog::Types(), -1 = all
			std::string              lastQuery{ "\x01" };
			int                      lastType{ -2 };
			std::vector<std::size_t> rows;
		};

		void Refilter(CatalogView& a_v)
		{
			if (a_v.lastQuery == a_v.query && a_v.lastType == a_v.type) {
				return;
			}
			a_v.lastQuery = a_v.query;
			a_v.lastType = a_v.type;
			a_v.rows.clear();
			const auto& all = B::BuildCatalog::GetSingleton()->Entries();
			const auto  types = B::BuildCatalog::Types();
			const auto  needle = FormUtils::ToLower(FormUtils::Trim(a_v.query));
			for (std::size_t i = 0; i < all.size(); ++i) {
				if (a_v.type >= 0 && all[i].type != types[a_v.type]) {
					continue;
				}
				if (!needle.empty() && all[i].haystack.find(needle) == std::string::npos) {
					continue;
				}
				a_v.rows.push_back(i);
			}
		}

		void DrawCatalog()
		{
			static CatalogView v;
			auto*              cat = B::BuildCatalog::GetSingleton();
			cat->RequestBuild();
			if (!cat->IsReady()) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Collecting placeable objects..."));
				return;
			}
			Refilter(v);

			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputTextWithHint("##buildSearch", Tr("Name, EditorID, model, plugin or FormID"), v.query, sizeof(v.query));
			if (Widgets::Chip(Tr("All##bt"), v.type < 0)) {
				v.type = -1;
			}
			const auto types = B::BuildCatalog::Types();
			for (int i = 0; i < static_cast<int>(types.size()); ++i) {
				ImGui::SameLine(0.0f, 4.0f);
				if (ImGui::GetContentRegionAvail().x < 90.0f) {
					ImGui::NewLine();
				}
				ImGui::PushID(i);
				if (Widgets::Chip(Tr(B::BuildCatalog::TypeLabel(types[i])), v.type == i)) {
					v.type = v.type == i ? -1 : i;
				}
				ImGui::PopID();
			}
			ImGui::TextColored(Theme::kMuted, "%s", TrF("{} of {} objects. Click one to take it into the hand.", v.rows.size(), cat->Entries().size()).c_str());

			const auto& all = cat->Entries();
			const auto  current = B::BuildMode::GetSingleton()->Base();
			constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
			if (!ImGui::BeginTable("##buildCatalog", 3, kFlags, ImVec2(0.0f, 260.0f))) {
				return;
			}
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn(Tr("Object"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableSetupColumn(Tr("Type"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
			ImGui::TableSetupColumn(Tr("Plugin"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
			ImGui::TableHeadersRow();
			ImGuiListClipper clip;
			clip.Begin(static_cast<int>(v.rows.size()));
			while (clip.Step()) {
				for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
					const auto& e = all[v.rows[row]];
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::PushID(static_cast<int>(e.formID));
					const auto label = e.editorID.empty() ? (e.name.empty() ? std::format("{:08X}", e.formID) : e.name) : e.editorID;
					if (ImGui::Selectable(label.c_str(), e.formID == current, ImGuiSelectableFlags_SpanAllColumns)) {
						B::BuildMode::GetSingleton()->SelectBase(e.formID);
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("%s\n%s\n%08X  %s", e.name.c_str(), e.model.c_str(), e.formID, e.plugin.c_str());
					}
					ImGui::PopID();
					ImGui::TableNextColumn();
					ImGui::TextColored(Theme::kMuted, "%s", Tr(B::BuildCatalog::TypeLabel(e.type)));
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(e.plugin.c_str());
				}
			}
			ImGui::EndTable();
		}

		void DrawRecent()
		{
			const auto recent = B::PlacementStore::GetSingleton()->Recent();
			if (recent.empty()) {
				return;
			}
			ImGui::TextColored(Theme::kAccent, "%s", Tr("Recent (keys 1-9 in build mode):"));
			const auto current = B::BuildMode::GetSingleton()->Base();
			for (std::size_t i = 0; i < recent.size(); ++i) {
				if (i > 0) {
					ImGui::SameLine(0.0f, 4.0f);
					if (ImGui::GetContentRegionAvail().x < 120.0f) {
						ImGui::NewLine();
					}
				}
				ImGui::PushID(static_cast<int>(i));
				if (Widgets::Chip(std::format("{} {}", i + 1, BuildLabel(recent[i])).c_str(), recent[i] == current)) {
					B::BuildMode::GetSingleton()->SelectBase(recent[i]);
				}
				ImGui::PopID();
			}
		}

		void DrawPlaced(const PanelContext& a_ctx)
		{
			auto*      store = B::PlacementStore::GetSingleton();
			const auto rows = store->Rows();
			if (!ImGui::CollapsingHeader(TrF("Placed objects ({})###buildPlaced", rows.size()).c_str())) {
				return;
			}
			ImGui::TextColored(Theme::kMuted, "%s", TrF("Saved in {}", FormUtils::PathToUtf8(B::PlacementStore::FilePath())).c_str());
			if (rows.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Nothing placed yet."));
				return;
			}
			constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
			if (!ImGui::BeginTable("##buildPlacedT", 3, kFlags, ImVec2(0.0f, std::min(220.0f, 26.0f * (rows.size() + 1.5f))))) {
				return;
			}
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn(Tr("Object"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableSetupColumn(Tr("Where"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
			ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 130.0f);
			ImGui::TableHeadersRow();
			for (std::size_t i = rows.size(); i-- > 0;) {  // newest first
				const auto& row = rows[i];
				ImGui::PushID(row.data.id.c_str());
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.data.label.c_str());
				ImGui::TableNextColumn();
				const auto& loc = row.data.IsInterior() ? row.data.cellSpec : row.data.worldSpec;
				ImGui::TextColored(row.refID ? Theme::kGood : Theme::kMuted, "%s", loc.c_str());
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("%s", std::format("{:.0f}, {:.0f}, {:.0f}\n{}", row.data.pos.x, row.data.pos.y, row.data.pos.z,
						row.refID ? Tr("Loaded nearby") : Tr("Not loaded (far away)")).c_str());
				}
				ImGui::TableNextColumn();
				ImGui::BeginDisabled(row.refID == 0);
				if (ImGui::SmallButton(Tr("Select##pl"))) {
					Diagnostics::SelectReference(a_ctx, row.refID);
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				if (Widgets::DangerButton(Tr("Remove##pl"), ImVec2(0, 0), true)) {
					Core::QueueMainTask([id = row.data.id]() { B::PlacementStore::GetSingleton()->Remove(id); });
				}
				ImGui::PopID();
			}
			ImGui::EndTable();
		}

		void DrawOptions()
		{
			auto* bm = B::BuildMode::GetSingleton();
			auto  p = bm->GetParams();
			if (!ImGui::CollapsingHeader(Tr("Build options###buildOpts"))) {
				return;
			}
			ImGui::TextColored(Theme::kMuted, "%s",
				Tr("Placed objects are stored by Krypton and created when their cell loads. Writing them into an ESL plugin comes in a later version."));
			auto* store = B::PlacementStore::GetSingleton();
			bool  hidden = store->IsSuspended();
			if (ImGui::Checkbox(Tr("Take placed objects out of the world for this session"), &hidden)) {
				Core::QueueMainTask([hidden]() { B::PlacementStore::GetSingleton()->SetSuspended(hidden); });
			}
			Widgets::Tooltip(Tr("Before uninstalling Krypton: turn this on, then save the game. The save then holds none of the placed objects. "
			                    "They come back after a restart or when you place something."));
		}

		void Draw(const PanelContext& a_ctx)
		{
			auto*      bm = B::BuildMode::GetSingleton();
			const bool on = bm->IsActive();
			if (on ? Widgets::PrimaryButton(Tr("Stop building##bp")) : ImGui::Button(Tr("Start building##bp"))) {
				bm->SetActive(!on);
			}
			ImGui::SameLine();
			ImGui::TextColored(Theme::kMuted, "%s", on ? Tr("The object in hand follows the mouse; click in the world to place it.") :
			                                               Tr("Pick an object below, then click in the world to place it."));
			ImGui::Separator();
			DrawRecent();
			DrawCatalog();
			DrawPlaced(a_ctx);
			DrawOptions();
		}
	}

	void RegisterBuildPanels()
	{
		auto* reg = PanelRegistry::GetSingleton();
		reg->Add({ .id = "BuildTab", .group = TrN("Location"), .title = TrN("Build"),
			.tooltip = TrN("Place new objects in the world: statics, furniture, clutter, lights..."),
			.order = 820,
			.badge = [](const PanelContext&) { return static_cast<int>(B::PlacementStore::GetSingleton()->Count()); },
			.draw = &Draw });
		reg->AddToolbar({ .id = "build", .align = ToolbarAlign::Left, .order = 250,
			.draw = [](const PanelContext&) {
				auto*      bm = B::BuildMode::GetSingleton();
				const bool on = bm->IsActive();
				if (on ? Widgets::PrimaryButton(Tr("Building##tb")) : ImGui::Button(Tr("Build##tb"))) {
					bm->SetActive(!on);
					if (!on) {
						PanelRegistry::GetSingleton()->Select("BuildTab");
					}
				}
				Widgets::Tooltip(on ? Tr("Build mode is on: click in the world to place the object in hand. Esc or this button turns it off.") :
				                      Tr("Build mode: place new objects in the world."));
			} });
	}
}
