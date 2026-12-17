#include "Building/BuildCatalog.h"
#include "Building/BuildMode.h"
#include "Building/PlacementStore.h"
#include "Core/MainTask.h"
#include "UI/BuildUI.h"
#include "UI/DiagnosticsUI.h"
#include "UI/Localization.h"
#include "UI/ModelPreview.h"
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
			bool                     tiles{ true };
		};

		std::string EntryLabel(const B::CatalogEntry& a_e)
		{
			return a_e.editorID.empty() ? (a_e.name.empty() ? std::format("{:08X}", a_e.formID) : a_e.name) : a_e.editorID;
		}

		void EntryTooltip(const B::CatalogEntry& a_e, bool a_picture)
		{
			ImGui::BeginTooltip();
			if (a_picture) {
				if (const auto tex = ModelPreview::Thumbnail(a_e.formID); tex) {
					ImGui::Image(tex, ImVec2(160.0f, 160.0f));
				}
			}
			ImGui::TextColored(Theme::kAccent, "%s", EntryLabel(a_e).c_str());
			if (!a_e.name.empty()) {
				ImGui::TextUnformatted(a_e.name.c_str());
			}
			ImGui::TextColored(Theme::kMuted, "%s", std::format("{}  {:08X}  {}", Tr(B::BuildCatalog::TypeLabel(a_e.type)), a_e.formID, a_e.plugin).c_str());
			ImGui::TextColored(Theme::kMuted, "%s", a_e.model.c_str());
			ImGui::EndTooltip();
		}

		// One catalog tile: the model's picture with the object's name under it.
		void DrawTile(const B::CatalogEntry& a_e, float a_side, bool a_current)
		{
			const float  lineH = ImGui::GetTextLineHeight();
			const ImVec2 size{ a_side, a_side + lineH + 6.0f };
			const ImVec2 p0 = ImGui::GetCursorScreenPos();
			const ImVec2 p1{ p0.x + size.x, p0.y + size.y };
			ImGui::PushID(static_cast<int>(a_e.formID));
			if (ImGui::InvisibleButton("##tile", size)) {
				B::BuildMode::GetSingleton()->SelectBase(a_e.formID);
			}
			const bool hovered = ImGui::IsItemHovered();
			auto*      dl = ImGui::GetWindowDrawList();
			dl->AddRectFilled(p0, p1, ImGui::GetColorU32(hovered ? Theme::kFrameHover : Theme::kFrameBg), 4.0f);
			const ImVec2 i0{ p0.x + 3.0f, p0.y + 3.0f };
			const ImVec2 i1{ p1.x - 3.0f, p0.y + a_side - 3.0f };
			if (const auto tex = ModelPreview::Thumbnail(a_e.formID); tex) {
				dl->AddImage(tex, i0, i1);
			} else {
				const auto  info = ModelPreview::GetInfo(a_e.formID);
				const char* text = info.failed ? Tr("No preview") : "...";
				const auto  ts = ImGui::CalcTextSize(text);
				dl->AddText(ImVec2((i0.x + i1.x - ts.x) * 0.5f, (i0.y + i1.y - ts.y) * 0.5f), ImGui::GetColorU32(Theme::kMuted), text);
			}
			const auto label = EntryLabel(a_e);
			dl->PushClipRect(ImVec2(p0.x + 4.0f, p0.y), ImVec2(p1.x - 4.0f, p1.y), true);
			dl->AddText(ImVec2(p0.x + 4.0f, p0.y + a_side), ImGui::GetColorU32(a_current ? Theme::kAccent : ImVec4(0.85f, 0.86f, 0.88f, 1.0f)),
				label.c_str());
			dl->PopClipRect();
			if (a_current) {
				dl->AddRect(p0, p1, ImGui::GetColorU32(Theme::kAccent), 4.0f, 0, 2.0f);
			}
			if (hovered) {
				EntryTooltip(a_e, false);
			}
			ImGui::PopID();
		}

		void DrawTiles(const CatalogView& a_v, RE::FormID a_current)
		{
			const auto& all = B::BuildCatalog::GetSingleton()->Entries();
			if (!ImGui::BeginChild("##buildTiles", ImVec2(0.0f, 360.0f), ImGuiChildFlags_Borders)) {
				ImGui::EndChild();
				return;
			}
			const float side = std::round(ImGui::GetFontSize() * 6.5f);
			const float gap = 6.0f;
			const int   cols = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (side + gap)));
			const int   count = static_cast<int>(a_v.rows.size());
			const int   lines = (count + cols - 1) / cols;
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
			ImGuiListClipper clip;
			clip.Begin(lines, side + ImGui::GetTextLineHeight() + 6.0f + gap);
			while (clip.Step()) {
				for (int line = clip.DisplayStart; line < clip.DisplayEnd; ++line) {
					for (int col = 0; col < cols; ++col) {
						const int i = line * cols + col;
						if (i >= count) {
							break;
						}
						if (col > 0) {
							ImGui::SameLine();
						}
						const auto& e = all[a_v.rows[i]];
						DrawTile(e, side, e.formID == a_current);
					}
				}
			}
			ImGui::PopStyleVar();
			ImGui::EndChild();
		}

		// The object in hand, turned around in 3D, with its size.
		void DrawPreview()
		{
			const auto base = B::BuildMode::GetSingleton()->Base();
			if (!ImGui::CollapsingHeader(Tr("Preview###buildPreview"), ImGuiTreeNodeFlags_DefaultOpen)) {
				return;
			}
			if (base == 0) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Pick an object below to see it here."));
				return;
			}
			const float side = std::clamp(ImGui::GetContentRegionAvail().x * 0.45f, 160.0f, 300.0f);
			ModelPreview::Viewer(base, side);
			ImGui::SameLine();
			ImGui::BeginGroup();
			const auto* e = B::BuildCatalog::GetSingleton()->Find(base);
			ImGui::TextColored(Theme::kAccent, "%s", BuildLabel(base).c_str());
			if (e) {
				if (!e->name.empty() && e->name != e->editorID) {
					ImGui::TextUnformatted(e->name.c_str());
				}
				ImGui::TextColored(Theme::kMuted, "%s", std::format("{}  {:08X}", Tr(B::BuildCatalog::TypeLabel(e->type)), e->formID).c_str());
				ImGui::TextColored(Theme::kMuted, "%s", e->plugin.c_str());
			}
			if (const auto info = ModelPreview::GetInfo(base); info.ready && !info.failed) {
				ImGui::TextUnformatted(TrF("Size: {:.0f} x {:.0f} x {:.0f}", info.size.x, info.size.y, info.size.z).c_str());
				ImGui::TextColored(Theme::kMuted, "%s", TrF("{} triangles", info.triangles).c_str());
			}
			if (e) {
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextColored(Theme::kMuted, "%s", e->model.c_str());
				ImGui::PopTextWrapPos();
			}
			ImGui::EndGroup();
		}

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
			ImGui::SameLine();
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - 150.0f));
			if (Widgets::Chip(Tr("Tiles##bv"), v.tiles)) {
				v.tiles = true;
			}
			ImGui::SameLine(0.0f, 4.0f);
			if (Widgets::Chip(Tr("List##bv"), !v.tiles)) {
				v.tiles = false;
			}

			const auto& all = cat->Entries();
			const auto  current = B::BuildMode::GetSingleton()->Base();
			if (v.tiles) {
				DrawTiles(v, current);
				return;
			}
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
					const auto label = EntryLabel(e);
					if (ImGui::Selectable(label.c_str(), e.formID == current, ImGuiSelectableFlags_SpanAllColumns)) {
						B::BuildMode::GetSingleton()->SelectBase(e.formID);
					}
					if (ImGui::IsItemHovered()) {
						EntryTooltip(e, true);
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
			ImGui::TextColored(Theme::kMuted, "%s", TrF("Files: {}", FormUtils::PathToUtf8(B::PlacementStore::Folder())).c_str());
			if (rows.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Nothing placed yet."));
				return;
			}
			constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
			if (!ImGui::BeginTable("##buildPlacedT", 4, kFlags, ImVec2(0.0f, std::min(220.0f, 26.0f * (rows.size() + 1.5f))))) {
				return;
			}
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn(Tr("Object"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableSetupColumn(Tr("Where"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
			ImGui::TableSetupColumn(Tr("File"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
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
				if (row.data.set.empty()) {
					ImGui::TextColored(Theme::kWarn, "%s", Tr("not saved"));
				} else {
					ImGui::TextColored(row.changed ? Theme::kWarn : Theme::kMuted, "%s%s", row.data.set.c_str(), row.changed ? " *" : "");
					if (row.changed && ImGui::IsItemHovered()) {
						ImGui::SetTooltip("%s", Tr("Moved since the last save"));
					}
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
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s",
				Tr("Objects saved to JSON are created by Krypton when their cell loads. Objects saved to an ESL come from the plugin once it is "
				   "enabled in your mod manager."));
			ImGui::PopTextWrapPos();
			for (const auto& set : B::PlacementStore::GetSingleton()->Sets()) {
				if (set.kind == B::SetKind::Esl) {
					ImGui::BulletText("%s", TrF("{}.esl: {} objects, {}", set.name, set.count, set.pluginActive ? Tr("active") : Tr("not active yet")).c_str());
				}
			}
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
			BuildSave::DrawBar();
			auto* bm = B::BuildMode::GetSingleton();
			if (bm->IsActive()) {
				if (ImGui::Button(Tr("Put away (Esc)##bp"))) {
					bm->SetActive(false);
				}
				ImGui::SameLine();
				ImGui::TextColored(Theme::kMuted, "%s", Tr("The object in hand follows the mouse; click in the world to place it."));
			} else {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Pick an object below, then click in the world to place it."));
			}
			ImGui::Separator();
			DrawRecent();
			DrawPreview();
			DrawCatalog();
			DrawPlaced(a_ctx);
			PluginHighlight::DrawSection();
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
					if (on) {
						bm->SetActive(false);
					} else {
						PanelRegistry::GetSingleton()->Select("BuildTab");
					}
				}
				Widgets::Tooltip(on ? Tr("An object is in hand: click in the world to place it. Esc or this button puts it away.") :
				                      Tr("Build: pick an object in the catalog and place it in the world."));
			} });
	}
}
