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

	std::vector<std::pair<RE::FormID, std::size_t>> AroundHere(float a_radius)
	{
		auto&      p = P();
		const auto now = std::chrono::steady_clock::now();
		if (now - p.at > std::chrono::milliseconds(1500) && !p.pending.exchange(true)) {
			p.at = now;
			Core::QueueMainTask([a_radius]() {
				CollectPalette(a_radius);
				P().pending.store(false);
			});
		}
		std::vector<std::pair<RE::FormID, std::size_t>> out;
		std::scoped_lock                                lk(p.lock);
		out.reserve(p.items.size());
		for (const auto& it : p.items) {
			out.emplace_back(it.base, it.count);
		}
		return out;
	}

	void DrawPlaces()
	{
		auto& pl = Pl();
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
