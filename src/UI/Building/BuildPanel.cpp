#include "Items/ItemForge.h"
#include "UI/DataPlaceUI.h"
#include "UI/ProjectUI.h"
#include "UI/ItemPanel.h"
#include "Building/BuildCatalog.h"
#include "Building/BuildMode.h"
#include "Building/BuildOutput.h"
#include "Building/Favorites.h"
#include "Building/PlacementStore.h"
#include "Core/MainTask.h"
#include "UI/BuildUI.h"
#include "BuildTiles.h"
#include "UI/DiagnosticsUI.h"
#include "UI/Localization.h"
#include "UI/ModelPreview.h"
#include "UI/PanelRegistry.h"
#include "UI/Settings.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "UI/ViewModesUI.h"
#include "Vision/VisionConfig.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

// "Build" section, in tabs: Objects (one browser over the catalog, favorites, objects used around
// here and recent ones, with the object in hand beside it), Placed, World view, Places, Options.
// It is the building mode of the right dock (PanelRegistry). The section's state is kept in the UI settings.

namespace Krypton::UI
{
	namespace
	{
		namespace B = Krypton::Building;
		using BuildTiles::DrawTile;
		using BuildTiles::EntryLabel;
		using BuildTiles::EntryTooltip;

		// Undo labels written by PlacementStore ("<prefix>: <name>"); listed so they get translated.
		[[maybe_unused]] constexpr const char* kStatusPrefixes[] = { TrN("Placed object"), TrN("Removed placed object"),
			TrN("Moved placed object"), TrN("Build edits were reverted since; nothing to do.") };

		enum class Source : int { All, Favorites, Around, Recent };
		enum class Sort : int { Default, Name, Plugin, Type, Size, Placed };

		struct Row
		{
			const B::CatalogEntry* e{ nullptr };
			std::size_t            count{ 0 };  // "Around here": how many stand there
		};

		struct View
		{
			char   query[128]{};
			char   pluginQuery[64]{};
			int    type{ -1 };    // index into BuildCatalog::Types(), -1 = all
			int    plugin{ -1 };  // index into BuildCatalog::Plugins(), -1 = all
			Source source{ Source::All };
			Sort   sort{ Sort::Default };
			bool   tiles{ true };
			float  radius{ 3000.0f };
			int    tab{ 0 };
			int    cursor{ -1 };  // keyboard selection in rows
			bool   scrollToCursor{ false };
			int    cols{ 1 };

			// "All" rows are cached (the catalog can hold tens of thousands of objects).
			std::string      lastQuery{ "\x01" };
			int              lastType{ -2 };
			int              lastPlugin{ -2 };
			Sort             lastSort{ static_cast<Sort>(-1) };
			std::vector<Row> allRows;
			std::vector<int> typeCounts;  // per type, within the plugin filter
			int              typeCountsPlugin{ -2 };

			// Persistence.
			bool                                  loaded{ false };
			bool                                  tabPending{ false };
			std::string                           pluginToRestore;
			std::string                           saved;
			std::chrono::steady_clock::time_point checkedAt{};
		};

		View g_view;

		// ---- state kept between game starts ----

		std::string StateJson(const View& a_v)
		{
			const auto& plugins = B::BuildCatalog::GetSingleton()->Plugins();
			const auto  types = B::BuildCatalog::Types();
			nlohmann::json j;
			j["tab"] = a_v.tab;
			j["source"] = static_cast<int>(a_v.source);
			j["sort"] = static_cast<int>(a_v.sort);
			j["tiles"] = a_v.tiles;
			j["tileScale"] = BuildTiles::TileScale();
			j["radius"] = a_v.radius;
			j["type"] = a_v.type >= 0 ? static_cast<int>(types[a_v.type]) : -1;
			j["plugin"] = a_v.plugin >= 0 && a_v.plugin < static_cast<int>(plugins.size()) ? plugins[a_v.plugin].name : a_v.pluginToRestore;
			return j.dump();
		}

		void LoadState(View& a_v)
		{
			a_v.loaded = true;
			const auto& text = Settings::GetSingleton()->Get().buildUi;
			if (text.empty()) {
				return;
			}
			try {
				const auto j = nlohmann::json::parse(text);
				a_v.tab = std::clamp(j.value("tab", 0), 0, 4);
				a_v.tabPending = true;
				a_v.source = static_cast<Source>(std::clamp(j.value("source", 0), 0, 3));
				a_v.sort = static_cast<Sort>(std::clamp(j.value("sort", 0), 0, 5));
				a_v.tiles = j.value("tiles", true);
				BuildTiles::SetTileScale(j.value("tileScale", 1.0f));
				a_v.radius = std::clamp(j.value("radius", 3000.0f), 500.0f, 8000.0f);
				const int  type = j.value("type", -1);
				const auto types = B::BuildCatalog::Types();
				for (int i = 0; i < static_cast<int>(types.size()); ++i) {
					if (static_cast<int>(types[i]) == type) {
						a_v.type = i;
					}
				}
				a_v.pluginToRestore = j.value("plugin", std::string{});
			} catch (...) {
			}
			a_v.saved = text;
		}

		void KeepState(View& a_v)
		{
			const auto now = std::chrono::steady_clock::now();
			if (now - a_v.checkedAt < std::chrono::seconds(1)) {
				return;
			}
			a_v.checkedAt = now;
			auto state = StateJson(a_v);
			if (state != a_v.saved) {
				a_v.saved = state;
				Settings::GetSingleton()->Edit().buildUi = std::move(state);
				Settings::GetSingleton()->SaveAsync();
			}
		}

		// ---- filters ----

		void ShowPlugin(const std::string& a_plugin)
		{
			const auto& plugins = B::BuildCatalog::GetSingleton()->Plugins();
			for (int i = 0; i < static_cast<int>(plugins.size()); ++i) {
				if (plugins[i].name == a_plugin) {
					g_view.plugin = i;
					g_view.type = -1;
					g_view.query[0] = '\0';
					g_view.source = Source::All;
					g_view.tab = 0;
					g_view.tabPending = true;
					return;
				}
			}
		}

		bool Passes(const View& a_v, const B::CatalogEntry& a_e, const std::string& a_needle)
		{
			if (a_v.type >= 0 && a_e.type != B::BuildCatalog::Types()[a_v.type]) {
				return false;
			}
			if (a_v.plugin >= 0 && a_e.pluginIndex != a_v.plugin) {
				return false;
			}
			return a_needle.empty() || a_e.haystack.find(a_needle) != std::string::npos;
		}

		bool Filtering(const View& a_v)
		{
			return a_v.type >= 0 || a_v.plugin >= 0 || !FormUtils::Trim(a_v.query).empty();
		}

		void SortRows(std::vector<Row>& a_rows, Sort a_sort)
		{
			const auto name = [](const Row& r) -> const std::string& { return r.e->editorID.empty() ? r.e->name : r.e->editorID; };
			const auto byName = [&](const Row& a, const Row& b) { return _stricmp(name(a).c_str(), name(b).c_str()) < 0; };
			switch (a_sort) {
			case Sort::Name:
				std::ranges::stable_sort(a_rows, byName);
				break;
			case Sort::Plugin:
				std::ranges::stable_sort(a_rows, [&](const Row& a, const Row& b) {
					return a.e->pluginIndex != b.e->pluginIndex ? a.e->pluginIndex < b.e->pluginIndex : byName(a, b);
				});
				break;
			case Sort::Type:
				std::ranges::stable_sort(a_rows, [](const Row& a, const Row& b) { return static_cast<int>(a.e->type) < static_cast<int>(b.e->type); });
				break;
			case Sort::Size:
				{
					// Only models already looked at (thumbnail drawn) have a size; the rest go last.
					std::unordered_map<RE::FormID, float> volume;
					for (const auto& r : a_rows) {
						const auto info = ModelPreview::GetInfo(r.e->formID);
						volume[r.e->formID] = info.ready && !info.failed ? info.size.x * info.size.y * info.size.z : -1.0f;
					}
					std::ranges::stable_sort(a_rows, [&](const Row& a, const Row& b) { return volume[a.e->formID] > volume[b.e->formID]; });
					break;
				}
			case Sort::Placed:
				{
					std::unordered_map<RE::FormID, int> placed;
					for (const auto& row : B::PlacementStore::GetSingleton()->Rows()) {
						++placed[row.data.baseID];
					}
					std::ranges::stable_sort(a_rows, [&](const Row& a, const Row& b) { return placed[a.e->formID] > placed[b.e->formID]; });
					break;
				}
			default:
				break;
			}
		}

		void RefreshAll(View& a_v)
		{
			if (a_v.lastQuery == a_v.query && a_v.lastType == a_v.type && a_v.lastPlugin == a_v.plugin && a_v.lastSort == a_v.sort) {
				return;
			}
			a_v.lastQuery = a_v.query;
			a_v.lastType = a_v.type;
			a_v.lastPlugin = a_v.plugin;
			a_v.lastSort = a_v.sort;
			a_v.allRows.clear();
			const auto  needle = FormUtils::ToLower(FormUtils::Trim(a_v.query));
			for (const auto& e : B::BuildCatalog::GetSingleton()->Entries()) {
				if (a_v.type < 0 && e.type == RE::FormType::Sound) {
					continue;  // nothing to see or to hold: listed when their type is chosen
				}
				if (Passes(a_v, e, needle)) {
					a_v.allRows.push_back({ &e, 0 });
				}
			}
			SortRows(a_v.allRows, a_v.sort);  // Default = the catalog's name order
			a_v.cursor = a_v.allRows.empty() ? -1 : std::min(a_v.cursor, static_cast<int>(a_v.allRows.size()) - 1);
		}

		// Rows of the current source (pointer to the cached list for "All").
		const std::vector<Row>& CurrentRows(View& a_v, std::vector<Row>& a_scratch)
		{
			auto* cat = B::BuildCatalog::GetSingleton();
			if (a_v.source == Source::All) {
				RefreshAll(a_v);
				return a_v.allRows;
			}
			const auto needle = FormUtils::ToLower(FormUtils::Trim(a_v.query));
			const auto add = [&](RE::FormID a_id, std::size_t a_count) {
				if (const auto* e = cat->Find(a_id); e && Passes(a_v, *e, needle)) {
					a_scratch.push_back({ e, a_count });
				}
			};
			switch (a_v.source) {
			case Source::Favorites:
				for (const auto& g : B::Favorites::GetSingleton()->Groups()) {
					for (const auto id : g.items) {
						add(id, 0);
					}
				}
				break;
			case Source::Around:
				for (const auto& [id, n] : BuildTiles::AroundHere(a_v.radius)) {
					add(id, n);
				}
				break;
			case Source::Recent:
				for (const auto id : B::PlacementStore::GetSingleton()->Recent()) {
					add(id, 0);
				}
				break;
			default:
				break;
			}
			if (a_v.sort != Sort::Default) {
				SortRows(a_scratch, a_v.sort);
			}
			return a_scratch;
		}

		const std::vector<int>& TypeCounts(View& a_v)
		{
			if (a_v.typeCountsPlugin == a_v.plugin && !a_v.typeCounts.empty()) {
				return a_v.typeCounts;
			}
			a_v.typeCountsPlugin = a_v.plugin;
			const auto types = B::BuildCatalog::Types();
			a_v.typeCounts.assign(types.size() + 1, 0);  // last = all
			for (const auto& e : B::BuildCatalog::GetSingleton()->Entries()) {
				if (a_v.plugin >= 0 && e.pluginIndex != a_v.plugin) {
					continue;
				}
				a_v.typeCounts.back() += e.type == RE::FormType::Sound ? 0 : 1;
				for (std::size_t i = 0; i < types.size(); ++i) {
					if (types[i] == e.type) {
						++a_v.typeCounts[i];
						break;
					}
				}
			}
			return a_v.typeCounts;
		}

		// ---- filter bar ----

		void DrawPluginPicker(View& a_v, float a_width)
		{
			const auto& plugins = B::BuildCatalog::GetSingleton()->Plugins();
			if (a_v.plugin >= static_cast<int>(plugins.size())) {
				a_v.plugin = -1;
			}
			const auto  current = a_v.plugin < 0 ? std::string(Tr("All plugins")) :
			                                       std::format("{} ({})", plugins[a_v.plugin].name, plugins[a_v.plugin].count);
			const float clearW = a_v.plugin >= 0 ? ImGui::GetFrameHeight() + 4.0f : 0.0f;
			if (ImGui::Button(std::format("{}  v###bpPlugin", current).c_str(), ImVec2(std::max(60.0f, a_width - clearW), 0.0f))) {
				a_v.pluginQuery[0] = '\0';
				ImGui::OpenPopup("##bpPluginList");
			}
			Widgets::Tooltip(Tr("Show only the objects a plugin brings"));
			if (a_v.plugin >= 0) {
				ImGui::SameLine(0.0f, 4.0f);
				if (ImGui::Button("x##bpPluginClear", ImVec2(ImGui::GetFrameHeight(), 0.0f))) {
					a_v.plugin = -1;
				}
				Widgets::Tooltip(Tr("All plugins"));
			}
			ImGui::SetNextWindowSizeConstraints(ImVec2(320.0f, 0.0f), ImVec2(560.0f, 480.0f));
			if (!ImGui::BeginPopup("##bpPluginList")) {
				return;
			}
			if (ImGui::IsWindowAppearing()) {
				ImGui::SetKeyboardFocusHere();
			}
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputTextWithHint("##bpPluginFind", Tr("Find a plugin"), a_v.pluginQuery, sizeof(a_v.pluginQuery));
			const auto needle = FormUtils::ToLower(FormUtils::Trim(a_v.pluginQuery));
			int        pick = -2;
			if (ImGui::BeginChild("##bpPluginRows", ImVec2(0.0f, 360.0f))) {
				if (needle.empty() && ImGui::Selectable(TrF("All plugins ({})", B::BuildCatalog::GetSingleton()->Entries().size()).c_str(), a_v.plugin < 0)) {
					pick = -1;
				}
				for (int i = 0; i < static_cast<int>(plugins.size()); ++i) {
					const auto& p = plugins[i];
					if (!needle.empty() && p.lower.find(needle) == std::string::npos) {
						continue;
					}
					ImGui::PushID(i);
					if (ImGui::Selectable(p.name.c_str(), a_v.plugin == i)) {
						pick = i;
					}
					ImGui::PopID();
					const auto n = std::to_string(p.count);
					ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(n.c_str()).x);
					ImGui::TextColored(Theme::kMuted, "%s", n.c_str());
				}
				// Enter takes the first match.
				if (!needle.empty() && ImGui::IsKeyPressed(ImGuiKey_Enter)) {
					for (int i = 0; i < static_cast<int>(plugins.size()); ++i) {
						if (plugins[i].lower.find(needle) != std::string::npos) {
							pick = i;
							break;
						}
					}
				}
			}
			ImGui::EndChild();
			if (pick >= -1) {
				a_v.plugin = pick;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}

		void DrawTypeCombo(View& a_v, float a_width)
		{
			const auto  types = B::BuildCatalog::Types();
			const auto& counts = TypeCounts(a_v);
			const auto  label = [&](int i) {
				return i < 0 ? TrF("All types ({})", counts.back()) : std::format("{} ({})", Tr(B::BuildCatalog::TypeLabel(types[i])), counts[i]);
			};
			ImGui::SetNextItemWidth(a_width);
			if (ImGui::BeginCombo("##bpType", label(a_v.type).c_str(), ImGuiComboFlags_HeightLarge)) {
				for (int i = -1; i < static_cast<int>(types.size()); ++i) {
					if (i >= 0 && counts[i] == 0 && a_v.type != i) {
						continue;  // nothing of this type in the plugin
					}
					ImGui::PushID(i);
					if (ImGui::Selectable(label(i).c_str(), a_v.type == i)) {
						a_v.type = i;
					}
					ImGui::PopID();
				}
				ImGui::EndCombo();
			}
			Widgets::Tooltip(Tr("Type of object. Sounds are only listed when chosen here: they have no model."));
		}

		void DrawSortCombo(View& a_v, float a_width)
		{
			const char* names[] = { a_v.source == Source::Around ? TrN("Most used here") :
			                        a_v.source == Source::Recent ? TrN("Newest first") :
			                        a_v.source == Source::Favorites ? TrN("Favorites order") : TrN("Name"),
				TrN("Name"), TrN("Plugin (load order)"), TrN("Type"), TrN("Size (models seen)"), TrN("Most placed by you") };
			ImGui::SetNextItemWidth(a_width);
			if (ImGui::BeginCombo("##bpSort", TrF("Sort: {}", Tr(names[static_cast<int>(a_v.sort)])).c_str())) {
				for (int i = 0; i < 6; ++i) {
					if (i == 1 && a_v.source == Source::All) {
						continue;  // the default already is by name
					}
					if (ImGui::Selectable(Tr(names[i]), static_cast<int>(a_v.sort) == i)) {
						a_v.sort = static_cast<Sort>(i);
						a_v.lastSort = static_cast<Sort>(-1);
					}
				}
				ImGui::EndCombo();
			}
			Widgets::Tooltip(Tr("Size is known for models whose picture was already drawn."));
		}

		// ---- grids ----

		void Take(const B::CatalogEntry& a_e)
		{
			B::BuildMode::GetSingleton()->SelectBase(a_e.formID);
		}

		void CountBadge(std::size_t a_n)
		{
			const ImVec2 at = ImGui::GetItemRectMin();
			const auto   text = std::format("x{}", a_n);
			const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
			auto*        dl = ImGui::GetWindowDrawList();
			dl->AddRectFilled(ImVec2(at.x + 2.0f, at.y + 2.0f), ImVec2(at.x + ts.x + 8.0f, at.y + ts.y + 4.0f), IM_COL32(10, 12, 14, 200), 3.0f);
			dl->AddText(ImVec2(at.x + 5.0f, at.y + 3.0f), IM_COL32(235, 235, 235, 255), text.c_str());
		}

		void DrawTiles(View& a_v, const std::vector<Row>& a_rows, float a_height)
		{
			if (!ImGui::BeginChild("##bpTiles", ImVec2(0.0f, a_height), ImGuiChildFlags_Borders)) {
				ImGui::EndChild();
				return;
			}
			BuildTiles::HandleTileZoom();
			const float side = BuildTiles::TileSide();
			const float gap = 6.0f;
			const float rowH = side + ImGui::GetTextLineHeight() + 6.0f + gap;
			const int   cols = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (side + gap)));
			const int   count = static_cast<int>(a_rows.size());
			a_v.cols = cols;
			if (a_v.scrollToCursor && a_v.cursor >= 0) {
				const float y = static_cast<float>(a_v.cursor / cols) * rowH;
				const float h = ImGui::GetWindowHeight();
				if (y < ImGui::GetScrollY()) {
					ImGui::SetScrollY(y);
				} else if (y + rowH > ImGui::GetScrollY() + h) {
					ImGui::SetScrollY(y + rowH - h + 8.0f);
				}
				a_v.scrollToCursor = false;
			}
			const auto current = B::BuildMode::GetSingleton()->Base();
			const auto favorites = BuildTiles::FavoriteSet();
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
			ImGuiListClipper clip;
			clip.Begin((count + cols - 1) / cols, rowH);
			while (clip.Step()) {
				for (int line = clip.DisplayStart; line < clip.DisplayEnd; ++line) {
					for (int col = 0; col < cols && line * cols + col < count; ++col) {
						const int i = line * cols + col;
						if (col > 0) {
							ImGui::SameLine();
						}
						const auto& r = a_rows[i];
						DrawTile(*r.e, side, r.e->formID == current, favorites.contains(r.e->formID), [&]() {
							if (r.count > 0) {
								CountBadge(r.count);
							}
							if (i == a_v.cursor) {
								ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
									ImGui::GetColorU32(Theme::kWarn), 4.0f, 0, 2.0f);
							}
						});
					}
				}
			}
			ImGui::PopStyleVar();
			ImGui::EndChild();
		}

		void DrawList(View& a_v, const std::vector<Row>& a_rows, float a_height)
		{
			a_v.cols = 1;
			constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
			if (!ImGui::BeginTable("##bpList", 3, kFlags, ImVec2(0.0f, a_height))) {
				return;
			}
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn(Tr("Object"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableSetupColumn(Tr("Type"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
			ImGui::TableSetupColumn(Tr("Plugin"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
			ImGui::TableHeadersRow();
			const auto current = B::BuildMode::GetSingleton()->Base();
			if (a_v.scrollToCursor && a_v.cursor >= 0) {
				const float rowH = ImGui::GetTextLineHeightWithSpacing();
				const float y = static_cast<float>(a_v.cursor) * rowH;
				const float h = ImGui::GetWindowHeight() - rowH * 2.0f;
				if (y < ImGui::GetScrollY()) {
					ImGui::SetScrollY(y);
				} else if (y > ImGui::GetScrollY() + h) {
					ImGui::SetScrollY(y - h);
				}
				a_v.scrollToCursor = false;
			}
			ImGuiListClipper clip;
			clip.Begin(static_cast<int>(a_rows.size()));
			while (clip.Step()) {
				for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
					const auto& e = *a_rows[row].e;
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::PushID(static_cast<int>(e.formID));
					auto label = EntryLabel(e);
					if (a_rows[row].count > 0) {
						label = std::format("{}  x{}", label, a_rows[row].count);
					}
					if (ImGui::Selectable(label.c_str(), e.formID == current || row == a_v.cursor, ImGuiSelectableFlags_SpanAllColumns)) {
						Take(e);
					}
					if (ImGui::IsItemHovered()) {
						EntryTooltip(e, true);
					}
					if (ImGui::BeginPopupContextItem("##rowMenu")) {
						BuildTiles::FavoriteMenu(e.formID);
						BuildTiles::TileExtraMenu(e);
						ImGui::EndPopup();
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

		// ---- the object in hand ----

		void DrawPreviewBody(bool a_column)
		{
			const auto base = B::BuildMode::GetSingleton()->Base();
			if (base == 0) {
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Pick an object to see it here."));
				ImGui::PopTextWrapPos();
				return;
			}
			const float side = a_column ? std::min(ImGui::GetContentRegionAvail().x, 320.0f) :
			                              std::clamp(ImGui::GetContentRegionAvail().x * 0.45f, 160.0f, 300.0f);
			ModelPreview::Viewer(base, side);
			if (!a_column) {
				ImGui::SameLine();
			}
			ImGui::BeginGroup();
			const auto* e = B::BuildCatalog::GetSingleton()->Find(base);
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kAccent, "%s", BuildLabel(base).c_str());
			if (e) {
				if (!e->name.empty() && e->name != e->editorID) {
					ImGui::TextUnformatted(e->name.c_str());
				}
				ImGui::TextColored(Theme::kMuted, "%s", std::format("{}  {:08X}", Tr(B::BuildCatalog::TypeLabel(e->type)), e->formID).c_str());
				ImGui::TextColored(Theme::kMuted, "%s", e->plugin.c_str());
				if (ImGui::IsItemHovered()) {
					ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
				}
				if (ImGui::IsItemClicked()) {
					ShowPlugin(e->plugin);
				}
				Widgets::Tooltip(Tr("Click to list only the objects of this plugin in the catalog."));
			}
			if (const auto info = ModelPreview::GetInfo(base); info.ready && !info.failed) {
				ImGui::TextUnformatted(TrF("Size: {:.0f} x {:.0f} x {:.0f}", info.size.x, info.size.y, info.size.z).c_str());
				ImGui::TextColored(Theme::kMuted, "%s", TrF("{} triangles", info.triangles).c_str());
			}
			if (e) {
				ImGui::TextColored(Theme::kMuted, "%s", e->model.c_str());
			}
			ImGui::PopTextWrapPos();
			const auto group = B::Favorites::GetSingleton()->GroupOf(base);
			if (ImGui::SmallButton(group ? TrF("In favorites: {}##bpFav", *group).c_str() : Tr("Add to favorites...##bpFav"))) {
				ImGui::OpenPopup("##bpFavMenu");
			}
			if (ImGui::BeginPopup("##bpFavMenu")) {
				BuildTiles::FavoriteMenu(base);
				ImGui::EndPopup();
			}
			ImGui::EndGroup();
		}

		void DrawRecentChips()
		{
			const auto recent = B::PlacementStore::GetSingleton()->Recent();
			if (recent.empty()) {
				return;
			}
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Recent (keys 1-9 in build mode):"));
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

		// ---- the browser ----

		void DrawBrowser(View& a_v, const PanelContext& a_ctx)
		{
			auto* cat = B::BuildCatalog::GetSingleton();
			cat->RequestBuild();
			if (!cat->IsReady()) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Collecting placeable objects..."));
				return;
			}
			if (!a_v.pluginToRestore.empty()) {
				const auto& plugins = cat->Plugins();
				for (int i = 0; i < static_cast<int>(plugins.size()); ++i) {
					if (plugins[i].name == a_v.pluginToRestore) {
						a_v.plugin = i;
					}
				}
				a_v.pluginToRestore.clear();
			}

			static const auto allCount = std::ranges::count_if(cat->Entries(), [](const B::CatalogEntry& e) { return e.type != RE::FormType::Sound; });

			// Where the objects come from.
			const struct
			{
				Source      source;
				std::string label;
			} sources[] = {
				{ Source::All, TrF("All ({})##src", allCount) },
				{ Source::Favorites, TrF("Favorites ({})##src", B::Favorites::GetSingleton()->Count()) },
				{ Source::Around, Tr("Around here##src") },
				{ Source::Recent, Tr("Recent##src") },
			};
			for (std::size_t i = 0; i < std::size(sources); ++i) {
				if (i > 0) {
					ImGui::SameLine(0.0f, 4.0f);
				}
				if (Widgets::Chip(sources[i].label.c_str(), a_v.source == sources[i].source)) {
					a_v.source = sources[i].source;
					a_v.cursor = -1;
				}
			}
			if (a_v.source == Source::Around) {
				Widgets::Tooltip(Tr("Base objects already standing in this cell (indoors) or within the distance (outdoors), most used first."));
			}
			const auto  chipW = [](const char* a_text) { return ImGui::CalcTextSize(a_text, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f; };
			const float viewW = chipW(Tr("Tiles##bv")) + chipW(Tr("List##bv")) + 8.0f;
			ImGui::SameLine();
			if (ImGui::GetContentRegionAvail().x < viewW) {
				ImGui::NewLine();
			}
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - viewW));
			if (Widgets::Chip(Tr("Tiles##bv"), a_v.tiles)) {
				a_v.tiles = true;
			}
			ImGui::SameLine(0.0f, 4.0f);
			if (Widgets::Chip(Tr("List##bv"), !a_v.tiles)) {
				a_v.tiles = false;
			}

			// Search; Up/Down/PgUp/PgDn walk the results, Enter takes one.
			ImGui::SetNextItemWidth(-1.0f);
			const bool enter = ImGui::InputTextWithHint("##bpSearch", Tr("Search: name, EditorID, model, plugin or FormID (arrows + Enter)"), a_v.query,
				sizeof(a_v.query), ImGuiInputTextFlags_EnterReturnsTrue);
			const bool typing = ImGui::IsItemActive();
			if (ImGui::IsItemEdited()) {
				a_v.cursor = -1;
			}

			// Plugin, type, sort.
			const float avail = ImGui::GetContentRegionAvail().x;
			const float comboW = std::clamp(avail * 0.24f, 110.0f, 200.0f);
			DrawPluginPicker(a_v, avail - comboW * 2.0f - 8.0f);
			ImGui::SameLine(0.0f, 4.0f);
			DrawTypeCombo(a_v, comboW);
			ImGui::SameLine(0.0f, 4.0f);
			DrawSortCombo(a_v, comboW);

			if (a_v.source == Source::Around) {
				ImGui::SetNextItemWidth(200.0f);
				ImGui::SliderFloat(Tr("Distance outdoors##pal"), &a_v.radius, 500.0f, 8000.0f, "%.0f");
			}

			// Favorites without filters: the group view (drag and drop, group chips).
			if (a_v.source == Source::Favorites && !Filtering(a_v) && a_v.sort == Sort::Default) {
				if (ImGui::BeginChild("##bpFavs", ImVec2(0.0f, std::max(240.0f, ImGui::GetContentRegionAvail().y - 4.0f)), ImGuiChildFlags_Borders)) {
					BuildTiles::HandleTileZoom();
					BuildTiles::DrawFavorites(a_ctx);
				}
				ImGui::EndChild();
				return;
			}

			std::vector<Row> scratch;
			const auto&      rows = CurrentRows(a_v, scratch);
			const int        count = static_cast<int>(rows.size());
			if (a_v.cursor >= count) {
				a_v.cursor = count - 1;
			}
			if (typing && count > 0) {
				const int step = a_v.tiles ? a_v.cols : 1;
				const int page = a_v.tiles ? a_v.cols * 3 : 10;
				const auto move = [&](int a_delta) {
					a_v.cursor = std::clamp(a_v.cursor < 0 ? 0 : a_v.cursor + a_delta, 0, count - 1);
					a_v.scrollToCursor = true;
				};
				if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) move(step);
				if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) move(-step);
				if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) move(page);
				if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) move(-page);
				if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_RightArrow)) move(1);
				if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) move(-1);
			}
			if (enter && count > 0) {
				Take(*rows[std::max(0, a_v.cursor)].e);
			}

			const auto total = a_v.source == Source::All ? static_cast<std::size_t>(TypeCounts(a_v)[a_v.type < 0 ? TypeCounts(a_v).size() - 1 : a_v.type]) : rows.size();
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s",
				TrF("{} of {} objects. Click one to take it into the hand; Ctrl+wheel: tile size.", rows.size(), total).c_str());
			ImGui::PopTextWrapPos();
			if (rows.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s",
					a_v.source == Source::Around    ? Tr("Nothing placeable around here.") :
					a_v.source == Source::Recent    ? Tr("Nothing placed yet.") :
					a_v.source == Source::Favorites ? Tr("No favorites match.") :
					                                  Tr("Nothing matches."));
				if (a_v.source != Source::All && ImGui::Button(TrF("Search all ({})##bpAll", allCount).c_str())) {
					a_v.source = Source::All;
					a_v.cursor = -1;
				}
				return;
			}
			const float h = std::max(240.0f, ImGui::GetContentRegionAvail().y - 4.0f);
			if (a_v.tiles) {
				DrawTiles(a_v, rows, h);
			} else {
				DrawList(a_v, rows, h);
			}
		}

		void DrawObjectsTab(View& a_v, const PanelContext& a_ctx)
		{
			const float w = ImGui::GetContentRegionAvail().x;
			const float h = std::max(300.0f, ImGui::GetContentRegionAvail().y);
			if (w >= 720.0f) {
				// Two columns: the browser, and the object in hand beside it.
				const float right = std::clamp(w * 0.32f, 260.0f, 360.0f);
				if (ImGui::BeginChild("##bpLeft", ImVec2(w - right - 8.0f, h))) {
					DrawBrowser(a_v, a_ctx);
				}
				ImGui::EndChild();
				ImGui::SameLine(0.0f, 8.0f);
				if (ImGui::BeginChild("##bpRight", ImVec2(0.0f, h))) {
					DrawPreviewBody(true);
					ImGui::Separator();
					DrawRecentChips();
				}
				ImGui::EndChild();
				return;
			}
			DrawRecentChips();
			if (ImGui::CollapsingHeader(Tr("Preview###buildPreview"), ImGuiTreeNodeFlags_DefaultOpen)) {
				DrawPreviewBody(false);
			}
			if (ImGui::BeginChild("##bpBrowser", ImVec2(0.0f, h))) {
				DrawBrowser(a_v, a_ctx);
			}
			ImGui::EndChild();
		}

		std::string           g_placedFilter;  // project; empty: all, kNoProject: not saved yet
		std::set<std::string> g_placedPicked;  // object ids
		constexpr const char* kNoProject = "?";

		void DrawPlaced(const PanelContext& a_ctx)
		{
			auto*      store = B::PlacementStore::GetSingleton();
			const auto all = store->Rows();
			const auto sets = store->Sets();
			if (!g_placedFilter.empty() && g_placedFilter != kNoProject && std::ranges::find(sets, g_placedFilter, &B::SetInfo::name) == sets.end()) {
				g_placedFilter.clear();
			}

			// Which project's objects are listed, and what can be done with it.
			const auto filterName = g_placedFilter.empty() ? std::string(Tr("All projects")) : g_placedFilter == kNoProject ? std::string(Tr("Not saved yet")) : g_placedFilter;
			ImGui::SetNextItemWidth(std::min(ImGui::GetFontSize() * 18.0f, ImGui::GetContentRegionAvail().x));
			if (ImGui::BeginCombo("##plFilter", filterName.c_str())) {
				if (ImGui::Selectable(Tr("All projects"), g_placedFilter.empty())) {
					g_placedFilter.clear();
				}
				for (const auto& s : sets) {
					if (ImGui::Selectable(std::format("{}  ({}){}##plf_{}", s.name, s.count, s.off ? std::string("  ") + Tr("off") : std::string{}, s.name).c_str(), g_placedFilter == s.name)) {
						g_placedFilter = s.name;
					}
				}
				if (ImGui::Selectable(Tr("Not saved yet"), g_placedFilter == kNoProject)) {
					g_placedFilter = kNoProject;
				}
				ImGui::EndCombo();
			}
			if (!g_placedFilter.empty() && g_placedFilter != kNoProject) {
				ProjectUI::DrawActions(g_placedFilter);
			}

			std::vector<const B::PlacedRow*> rows;
			std::set<std::string>            ids;
			for (const auto& r : all) {
				if (g_placedFilter.empty() || (g_placedFilter == kNoProject ? r.data.set.empty() : r.data.set == g_placedFilter)) {
					rows.push_back(&r);
					ids.insert(r.data.id);
				}
			}
			std::erase_if(g_placedPicked, [&](const std::string& id) { return !ids.contains(id); });
			if (rows.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", all.empty() ? Tr("Nothing placed yet.") : Tr("No objects here."));
				return;
			}
			ImGui::Separator();
			if (ImGui::SmallButton(g_placedPicked.size() == rows.size() ? Tr("Select none##plA") : Tr("Select all##plA"))) {
				g_placedPicked = g_placedPicked.size() == rows.size() ? std::set<std::string>{} : ids;
			}
			ImGui::SameLine();
			ImGui::BeginDisabled(g_placedPicked.empty() || sets.empty());
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##plMove", TrF("Move {} selected to a project", g_placedPicked.size()).c_str())) {
				for (const auto& s : sets) {
					if (ImGui::Selectable(std::format("{}##plm_{}", s.name, s.name).c_str())) {
						Core::QueueMainTask([name = s.name, picked = std::vector<std::string>(g_placedPicked.begin(), g_placedPicked.end())]() {
							if (const auto err = B::PlacementStore::GetSingleton()->MoveToProject(picked, name); !err.empty()) {
								logger::error("[Projects] {}", err);
							}
						});
						g_placedPicked.clear();
					}
				}
				ImGui::EndCombo();
			}
			ImGui::EndDisabled();

			constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
			const float    height = std::clamp(ImGui::GetContentRegionAvail().y - 4.0f, 160.0f, ImGui::GetFrameHeightWithSpacing() * (rows.size() + 1.5f) + 160.0f);
			if (!ImGui::BeginTable("##buildPlacedT", 5, kFlags, ImVec2(0.0f, height))) {
				return;
			}
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("##pick", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
			ImGui::TableSetupColumn(Tr("Object"), ImGuiTableColumnFlags_WidthStretch, 1.6f);
			ImGui::TableSetupColumn(Tr("Where"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
			ImGui::TableSetupColumn(Tr("Project"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ "x" }));
			ImGui::TableHeadersRow();
			const auto cell = [](const ImVec4& a_color, const std::string& a_text) {  // cut texts are whole in the tooltip
				ImGui::TextColored(a_color, "%s", a_text.c_str());
				return ImGui::IsItemHovered();
			};
			for (std::size_t i = rows.size(); i-- > 0;) {  // newest first
				const auto& row = *rows[i];
				ImGui::PushID(row.data.id.c_str());
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				bool picked = g_placedPicked.contains(row.data.id);
				if (ImGui::Checkbox("##pick", &picked)) {
					picked ? (void)g_placedPicked.insert(row.data.id) : (void)g_placedPicked.erase(row.data.id);
				}
				ImGui::TableNextColumn();
				ImGui::BeginDisabled(row.refID == 0);
				if (ImGui::Selectable((row.data.label + "##sel").c_str())) {
					Diagnostics::SelectReference(a_ctx, row.refID);
				}
				ImGui::EndDisabled();
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					ImGui::SetTooltip("%s\n%s\n%s", row.data.label.c_str(), row.data.baseSpec.c_str(), row.refID ? Tr("Click to select it.") : Tr("Not loaded (far away)"));
				}
				ImGui::TableNextColumn();
				const auto place = B::PlacementStore::PlaceName(row.data);
				if (cell(row.refID ? Theme::kGood : Theme::kMuted, place)) {
					ImGui::SetTooltip("%s", std::format("{}\n{:.0f}, {:.0f}, {:.0f}\n{}", place, row.data.pos.x, row.data.pos.y, row.data.pos.z,
						row.off ? Tr("Its project is switched off") : row.refID ? Tr("Loaded nearby") : Tr("Not loaded (far away)")).c_str());
				}
				ImGui::TableNextColumn();
				if (row.data.set.empty()) {
					cell(Theme::kWarn, Tr("not saved"));
				} else if (cell(row.changed ? Theme::kWarn : Theme::kMuted, row.data.set + (row.changed ? " *" : ""))) {
					ImGui::SetTooltip("%s%s", row.data.set.c_str(), row.changed ? (std::string("\n") + Tr("Moved since the last save")).c_str() : "");
				}
				ImGui::TableNextColumn();
				// The next row moves under the mouse: the second click of a double click must not take it too.
				static double s_removedAt = -1.0;
				if (Widgets::DangerButton("x##pl", ImVec2(0, 0), true) && ImGui::GetTime() - s_removedAt > 0.6) {
					s_removedAt = ImGui::GetTime();
					Core::QueueMainTask([id = row.data.id]() { B::PlacementStore::GetSingleton()->Remove(id); });
				}
				Widgets::Tooltip(Tr("Remove"));
				ImGui::PopID();
			}
			ImGui::EndTable();
		}

		// The world view moved to its own section; these links open it, or switch a mode right here.
		void DrawViewLinks()
		{
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s",
				Tr("The ways to look at the world have their own window, View modes. They work while building too."));
			ImGui::PopTextWrapPos();
			auto* mgr = Vision::VisionConfig::GetSingleton();
			for (const auto mode : { Vision::VisionMode::PluginColors, Vision::VisionMode::NavMesh, Vision::VisionMode::Audio, Vision::VisionMode::Lights }) {
				const auto idx = static_cast<std::size_t>(mode);
				ImGui::PushID(static_cast<int>(idx));
				bool on = mgr->IsModeOn(mode);
				if (ImGui::Checkbox(Tr(Vision::VisionModeName(mode)), &on)) {
					auto cfg = mgr->GetVision();
					cfg.modes[idx] = on;
					cfg.masterEnabled |= on;
					mgr->SetVision(cfg);
				}
				ImGui::SameLine();
				if (ImGui::SmallButton(Tr("Settings##bpView"))) {
					OpenViewMode(static_cast<int>(idx));
				}
				ImGui::PopID();
			}
			if (ImGui::Button(Tr("Open View modes##bp"))) {
				OpenViewMode(-1);
			}
		}

		void DrawOptions()
		{
			auto* bm = B::BuildMode::GetSingleton();
			auto  p = bm->GetParams();
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s",
				Tr("Objects saved to JSON are created by Krypton when their cell loads. Objects saved to a plugin come from it once it is "
				   "enabled in your mod manager."));
			ImGui::PopTextWrapPos();
			for (const auto& set : B::PlacementStore::GetSingleton()->Sets()) {
				if (set.kind == B::SetKind::Esl) {
					ImGui::BulletText("%s", TrF("{}: {} objects, {}", B::PluginFileOf(set.name), set.count, set.pluginActive ? Tr("active") : Tr("not active yet")).c_str());
					if (set.legacyActive) {
						ImGui::PushTextWrapPos(0.0f);
						ImGui::TextColored(Theme::kWarn, "%s", B::LegacyNote(set.name, set.pluginActive).c_str());
						ImGui::PopTextWrapPos();
					}
				}
			}
			auto* store = B::PlacementStore::GetSingleton();
			bool  hidden = store->IsSuspended();
			if (ImGui::Checkbox(Tr("Take placed objects out of the world for this session"), &hidden)) {
				Core::QueueMainTask([hidden]() { B::PlacementStore::GetSingleton()->SetSuspended(hidden); });
			}
			Widgets::Tooltip(Tr("Before uninstalling Krypton: turn this on, then save the game. The save then holds none of the placed objects. "
			                    "They come back after a restart or when you place something."));

			ImGui::Separator();
			DataPlaceUI::DrawLine();

			ImGui::Separator();
			if (ImGui::Button(Tr("Delete saved thumbnails"))) {
				const auto n = ModelPreview::ClearSavedThumbnails();
				Widgets::Notify(TrF("Deleted {} saved thumbnails; they are drawn again.", n));
			}
			Widgets::Tooltip(Tr("Catalog pictures are kept between game starts. Delete them after changing models or textures."));
		}

		void Draw(const PanelContext& a_ctx)
		{
			auto& v = g_view;
			if (!v.loaded) {
				LoadState(v);
			}
			BuildSave::DrawBar();
			auto* bm = B::BuildMode::GetSingleton();
			if (bm->IsActive()) {
				if (ImGui::Button(Tr("Put away (Esc)##bp"))) {
					bm->SetActive(false);
				}
				ImGui::SameLine();
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Click in the world to place the object in hand. Space: find an object."));
				ImGui::PopTextWrapPos();
			} else {
				if (ImGui::Button(Tr("Move placed objects##bp"))) {
					bm->StartMoving();
				}
				Widgets::Tooltip(Tr("Click an object placed with Krypton to pick it up, then click where it should stand. Esc leaves it where it was."));
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextColored(Theme::kMuted, "%s", a_ctx.snap.active ? Tr("Pick an object, then click in the world to place it.") :
				                                                           Tr("Pick an object, then click in the world to place it. With an empty hand a click selects what is there."));
				ImGui::PopTextWrapPos();
			}
			if (a_ctx.snap.active) {
				if (Widgets::PrimaryButton(Tr("Properties##bpSel"))) {
					PanelRegistry::GetSingleton()->ToProperties(true);
				}
				Widgets::Tooltip(Tr("Light, sound, material and everything else of the selected object. From there you come back to this place in the catalog."));
				ImGui::SameLine();
				const auto& name = a_ctx.snap.report.objectDisplayName;
				ImGui::TextUnformatted(TrF("Selected: {}", name.empty() ? std::string(Tr("(unnamed object)")) : name).c_str());
			}

			const auto placed = B::PlacementStore::GetSingleton()->Count();
			const std::string tabs[] = { Tr("Objects###bpTab0"), TrF("Placed ({})###bpTab1", placed), Tr("World view###bpTab2"),
				Tr("Places###bpTab3"), Tr("Options###bpTab4") };
			if (ImGui::BeginTabBar("##bpTabs")) {
				for (int i = 0; i < 5; ++i) {
					const auto flags = v.tabPending && v.tab == i ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
					if (!ImGui::BeginTabItem(tabs[i].c_str(), nullptr, flags)) {
						continue;
					}
					if (!v.tabPending) {
						v.tab = i;
					}
					// Only what is under the tabs scrolls: the tabs themselves stay in sight.
					ImGui::BeginChild("##bpBody", ImVec2(0.0f, std::max(120.0f, ImGui::GetContentRegionAvail().y)));
					switch (i) {
					case 0: DrawObjectsTab(v, a_ctx); break;
					case 1: DrawPlaced(a_ctx); break;
					case 2: DrawViewLinks(); break;
					case 3: BuildTiles::DrawPlaces(); break;
					default: DrawOptions(); break;
					}
					ImGui::EndChild();
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}
			v.tabPending = false;
			KeepState(v);
		}
	}

	// Catalog items of a tile's right-click menu.
	void BuildTiles::TileExtraMenu(const B::CatalogEntry& a_e)
	{
		ImGui::Separator();
		if (Items::IsEditableItem(RE::TESForm::LookupByID(a_e.formID)) && ImGui::MenuItem(Tr("Item stats, clone, loot lists..."))) {
			ItemPanel::Open(a_e.formID);
		}
		if (!a_e.plugin.empty() && ImGui::MenuItem(TrF("Only objects from {}", a_e.plugin).c_str())) {
			ShowPlugin(a_e.plugin);
		}
		if (!a_e.model.empty()) {
			auto folder = FormUtils::ToLower(a_e.model);
			if (const auto cut = folder.find_last_of("\\/"); cut != std::string::npos) {
				folder.resize(cut + 1);
				if (ImGui::MenuItem(Tr("Similar objects (same model folder)"))) {
					std::snprintf(g_view.query, sizeof(g_view.query), "%s", folder.c_str());
					g_view.source = Source::All;
					g_view.plugin = -1;
					g_view.type = -1;
					g_view.tab = 0;
					g_view.tabPending = true;
				}
				Widgets::Tooltip(folder.c_str());
			}
		}
		if (ImGui::BeginMenu(Tr("Copy"))) {
			if (ImGui::MenuItem("FormID")) {
				ImGui::SetClipboardText(std::format("{:08X}", a_e.formID).c_str());
			}
			if (!a_e.editorID.empty() && ImGui::MenuItem("EditorID")) {
				ImGui::SetClipboardText(a_e.editorID.c_str());
			}
			if (!a_e.model.empty() && ImGui::MenuItem(Tr("Model path"))) {
				ImGui::SetClipboardText(a_e.model.c_str());
			}
			ImGui::EndMenu();
		}
	}

	void ShowPlacedObjects(const std::string& a_project)
	{
		g_placedFilter = a_project;
		g_view.tab = 1;
		g_view.tabPending = true;
		PanelRegistry::GetSingleton()->Select("BuildTab");
	}

	void RegisterBuildPanels()
	{
		auto* reg = PanelRegistry::GetSingleton();
		reg->Add({ .id = "BuildTab", .group = TrN("Location"), .title = TrN("Building"),
			.tooltip = TrN("Place new objects in the world: statics, furniture, clutter, lights..."),
			.order = 820, .place = PanelPlace::Build,
			.badge = [](const PanelContext&) { return static_cast<int>(B::PlacementStore::GetSingleton()->Count()); },
			.draw = &Draw });
		reg->AddToolbar({ .id = "project", .align = ToolbarAlign::Left, .order = 240, .draw = [](const PanelContext&) { ProjectUI::DrawPicker(); } });
	}
}
