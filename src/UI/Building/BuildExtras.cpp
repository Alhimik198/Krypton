#include "Building/BuildCatalog.h"
#include "Building/BuildMode.h"
#include "BuildTiles.h"
#include "Core/MainTask.h"
#include "Runtime/BookmarkManager.h"
#include "UI/Localization.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"

// Two small sections of the Build tab: the palette of base objects already used around the player
// ("more of the same"), and places: spots saved with the view direction, to come back to.

namespace Krypton::UI::BuildTiles
{
	namespace
	{
		// ---- palette ----

		struct PaletteItem
		{
			RE::FormID  base{ 0 };
			std::size_t count{ 0 };
		};

		struct Palette
		{
			std::mutex                            lock;
			std::vector<PaletteItem>              items;
			std::atomic<bool>                     pending{ false };
			std::chrono::steady_clock::time_point at{};
			float                                 radius{ 3000.0f };
			char                                  filter[64]{};
		};

		Palette& P()
		{
			static Palette p;
			return p;
		}

		void CollectPalette(float a_radius)
		{
			auto* tes = RE::TES::GetSingleton();
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* catalog = B::BuildCatalog::GetSingleton();
			if (!tes || !player || !catalog->IsReady()) {
				return;
			}
			std::unordered_map<RE::FormID, std::size_t> counts;
			const auto collect = [&](RE::TESObjectREFR* a_ref) {
				if (a_ref && a_ref != player && !a_ref->IsDisabled() && !a_ref->IsDeleted()) {
					if (auto* base = a_ref->GetBaseObject(); base && catalog->Find(base->GetFormID())) {
						++counts[base->GetFormID()];
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			};
			if (auto* cell = player->GetParentCell(); cell && cell->IsInteriorCell()) {
				cell->ForEachReference(collect);  // the whole room, however big
			} else {
				tes->ForEachReferenceInRange(player, a_radius, collect);
			}
			std::vector<PaletteItem> items;
			for (const auto& [base, n] : counts) {
				items.push_back({ base, n });
			}
			std::ranges::sort(items, [](const PaletteItem& a, const PaletteItem& b) { return a.count != b.count ? a.count > b.count : a.base < b.base; });
			std::scoped_lock lk(P().lock);
			P().items = std::move(items);
		}

		// ---- places ----

		constexpr std::string_view kPlacePrefix = "build-place:";

		struct Places
		{
			char        name[64]{};
			std::string message;
		};

		Places& Pl()
		{
			static Places p;
			return p;
		}

		std::mutex  g_placeMsgLock;
		std::string g_placeMsg;

		void SetPlaceMessage(std::string a_msg)
		{
			std::scoped_lock lk(g_placeMsgLock);
			g_placeMsg = std::move(a_msg);
		}
	}

	void DrawCellPalette()
	{
		auto& p = P();
		if (!ImGui::CollapsingHeader(Tr("Used around here###buildPalette"))) {
			return;
		}
		ImGui::TextColored(Theme::kMuted, "%s", Tr("Base objects already standing in this cell (indoors) or within the distance (outdoors), most used first."));
		const auto now = std::chrono::steady_clock::now();
		if (now - p.at > std::chrono::milliseconds(1500) && !p.pending.exchange(true)) {
			p.at = now;
			Core::QueueMainTask([r = p.radius]() {
				CollectPalette(r);
				P().pending.store(false);
			});
		}
		ImGui::SetNextItemWidth(160.0f);
		ImGui::SliderFloat(Tr("Distance##pal"), &p.radius, 500.0f, 8000.0f, "%.0f");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##palFilter", Tr("Filter"), p.filter, sizeof(p.filter));

		std::vector<PaletteItem> items;
		{
			std::scoped_lock lk(p.lock);
			items = p.items;
		}
		const auto filter = FormUtils::ToLower(p.filter);
		auto*      catalog = B::BuildCatalog::GetSingleton();
		std::vector<std::pair<const B::CatalogEntry*, std::size_t>> rows;
		for (const auto& it : items) {
			if (const auto* e = catalog->Find(it.base); e && (filter.empty() || e->haystack.find(filter) != std::string::npos)) {
				rows.emplace_back(e, it.count);
			}
		}
		if (rows.empty()) {
			ImGui::TextColored(Theme::kMuted, "%s", catalog->IsReady() ? Tr("Nothing placeable around here.") : Tr("The catalog is still loading..."));
			return;
		}
		const auto current = B::BuildMode::GetSingleton()->Base();
		const auto favorites = FavoriteSet();
		DrawTileGrid("##palTiles", rows.size(), 300.0f, [&](std::size_t a_i, float a_side) {
			const auto& [e, n] = rows[a_i];
			DrawTile(*e, a_side, e->formID == current, favorites.contains(e->formID), [n = n]() {
				const ImVec2 at = ImGui::GetItemRectMin();
				const auto   text = std::format("x{}", n);
				const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
				auto*        dl = ImGui::GetWindowDrawList();
				dl->AddRectFilled(ImVec2(at.x + 2.0f, at.y + 2.0f), ImVec2(at.x + ts.x + 8.0f, at.y + ts.y + 4.0f), IM_COL32(10, 12, 14, 200), 3.0f);
				dl->AddText(ImVec2(at.x + 5.0f, at.y + 3.0f), IM_COL32(235, 235, 235, 255), text.c_str());
			});
		});
	}

	void DrawPlaces()
	{
		auto& pl = Pl();
		if (!ImGui::CollapsingHeader(Tr("Places###buildPlaces"))) {
			return;
		}
		{
			std::scoped_lock lk(g_placeMsgLock);
			if (!g_placeMsg.empty()) {
				pl.message = std::move(g_placeMsg);
				g_placeMsg.clear();
			}
		}
		ImGui::TextColored(Theme::kMuted, "%s", Tr("Save where you stand and where you look, then come back with one click."));
		ImGui::SetNextItemWidth(220.0f);
		ImGui::InputTextWithHint("##placeName", Tr("Name of this place"), pl.name, sizeof(pl.name));
		ImGui::SameLine();
		ImGui::BeginDisabled(pl.name[0] == '\0');
		if (ImGui::Button(Tr("Save this place##bpl"))) {
			const std::string name = FormUtils::Trim(pl.name);
			Core::QueueMainTask([name]() {
				Runtime::BookmarkManager::GetSingleton()->RecordCurrentPlayerLocation(std::string{ kPlacePrefix } + name, name);
				SetPlaceMessage(UI::TrF("Saved place: {}", name));
			});
			pl.name[0] = '\0';
		}
		ImGui::EndDisabled();

		std::vector<Runtime::PlayerBookmark> list;
		for (auto& [key, bm] : Runtime::BookmarkManager::GetSingleton()->GetAllBookmarksMap()) {
			if (key.starts_with(kPlacePrefix)) {
				list.push_back(bm);
			}
		}
		std::ranges::sort(list, [](const auto& a, const auto& b) { return _stricmp(a.displayName.c_str(), b.displayName.c_str()) < 0; });
		if (list.empty()) {
			ImGui::TextColored(Theme::kMuted, "%s", Tr("No places saved yet."));
		}
		auto* bmgr = Runtime::BookmarkManager::GetSingleton();
		if (bmgr->HasReturnLocation()) {
			if (ImGui::SmallButton(Tr("Back to where I was##bpl"))) {
				Core::QueueMainTask([]() {
					bool        cross = false;
					std::string msg;
					Runtime::BookmarkManager::GetSingleton()->TeleportPlayerBack(cross, msg);
					SetPlaceMessage(msg);
				});
			}
			Widgets::Tooltip(bmgr->GetReturnLocationLabel().c_str());
		}
		for (const auto& bm : list) {
			ImGui::PushID(bm.key.c_str());
			if (ImGui::SmallButton(Tr("Go##bpl"))) {
				Core::QueueMainTask([key = bm.key]() {
					bool        cross = false;
					std::string msg;
					Runtime::BookmarkManager::GetSingleton()->TeleportPlayerToKey(key, cross, msg);
					SetPlaceMessage(msg);
				});
			}
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Delete##bpl"))) {
				Runtime::BookmarkManager::GetSingleton()->RemoveBookmark(bm.key);
			}
			ImGui::SameLine();
			ImGui::TextUnformatted(bm.displayName.c_str());
			ImGui::SameLine();
			const auto where = bm.isInterior ? (bm.cellName.empty() ? bm.cellEditorID : bm.cellName) : (bm.worldName.empty() ? bm.worldSpec : bm.worldName);
			ImGui::TextColored(Theme::kMuted, "%s", std::format("{}  {}", where, bm.savedAt).c_str());
			ImGui::PopID();
		}
		if (!pl.message.empty()) {
			ImGui::TextColored(Theme::kMuted, "%s", Tr(pl.message.c_str()));
		}
	}
}
