#include "Runtime/BookmarkManager.h"

#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

namespace Krypton::Runtime
{
	namespace
	{
		std::string ResolveCellDisplayName(RE::TESObjectCELL* a_cell, RE::TESWorldSpace* a_world)
		{
			if (!a_cell) {
				return a_world ? FormUtils::GetDisplayName(a_world) : std::string{ "Unknown" };
			}
			const auto fullName = FormUtils::GetDisplayName(a_cell);
			const auto edid = FormUtils::GetEditorID(a_cell);
			if (!fullName.empty() && !fullName.starts_with("0x")) {
				return fullName;
			}
			if (!edid.empty()) {
				return edid;
			}
			if (!a_cell->IsInteriorCell()) {
				const auto* coords = a_cell->GetCoordinates();
				const auto  worldName = a_world ? FormUtils::GetDisplayName(a_world) : std::string{ "Exterior" };
				if (coords) {
					return std::format("{} ({}, {})", worldName, coords->cellX, coords->cellY);
				}
				return worldName;
			}
			return FormUtils::FormatBosFormSpec(a_cell);
		}

		PlayerBookmark ParseBookmarkJson(const nlohmann::json& a_j)
		{
			PlayerBookmark bm;
			bm.key = BookmarkManager::NormalizeBookmarkKey(a_j.value("key", std::string{}));
			bm.displayName = a_j.value("displayName", bm.key);
			bm.cellSpec = NormalizeSpecKey(a_j.value("cellSpec", std::string{}));
			bm.cellEditorID = a_j.value("cellEditorID", std::string{});
			bm.cellName = a_j.value("cellName", std::string{});
			bm.worldSpec = NormalizeSpecKey(a_j.value("worldSpec", std::string{}));
			bm.worldName = a_j.value("worldName", std::string{});
			bm.isInterior = a_j.value("isInterior", false);
			if (a_j.contains("playerPos") && a_j["playerPos"].is_array() && a_j["playerPos"].size() >= 3) {
				bm.playerX = a_j["playerPos"][0].get<float>();
				bm.playerY = a_j["playerPos"][1].get<float>();
				bm.playerZ = a_j["playerPos"][2].get<float>();
			}
			bm.playerRotX = a_j.value("playerRotX", 0.0f);
			bm.playerRotZ = a_j.value("playerRotZ", 0.0f);

			bm.hasObjOrigPos = a_j.value("hasObjOrigPos", false);
			if (a_j.contains("objOrigPos") && a_j["objOrigPos"].is_array() && a_j["objOrigPos"].size() >= 3) {
				bm.objOrigX = a_j["objOrigPos"][0].get<float>();
				bm.objOrigY = a_j["objOrigPos"][1].get<float>();
				bm.objOrigZ = a_j["objOrigPos"][2].get<float>();
			}
			if (a_j.contains("objOrigRot") && a_j["objOrigRot"].is_array() && a_j["objOrigRot"].size() >= 3) {
				bm.objOrigRotX = a_j["objOrigRot"][0].get<float>();
				bm.objOrigRotY = a_j["objOrigRot"][1].get<float>();
				bm.objOrigRotZ = a_j["objOrigRot"][2].get<float>();
			}
			bm.savedAt = a_j.value("savedAt", std::string{});
			return bm;
		}

		nlohmann::json SerializeBookmarkJson(const PlayerBookmark& a_bm)
		{
			nlohmann::json j{
				{ "key", a_bm.key },
				{ "displayName", a_bm.displayName },
				{ "cellSpec", a_bm.cellSpec },
				{ "cellEditorID", a_bm.cellEditorID },
				{ "cellName", a_bm.cellName },
				{ "worldSpec", a_bm.worldSpec },
				{ "worldName", a_bm.worldName },
				{ "isInterior", a_bm.isInterior },
				{ "playerPos", { a_bm.playerX, a_bm.playerY, a_bm.playerZ } },
				{ "playerRotX", a_bm.playerRotX },
				{ "playerRotZ", a_bm.playerRotZ },
				{ "hasObjOrigPos", a_bm.hasObjOrigPos },
				{ "savedAt", a_bm.savedAt }
			};
			if (a_bm.hasObjOrigPos) {
				j["objOrigPos"] = { a_bm.objOrigX, a_bm.objOrigY, a_bm.objOrigZ };
				j["objOrigRot"] = { a_bm.objOrigRotX, a_bm.objOrigRotY, a_bm.objOrigRotZ };
			}
			return j;
		}
	}

	BookmarkManager* BookmarkManager::GetSingleton()
	{
		static BookmarkManager instance;
		return &instance;
	}

	std::filesystem::path BookmarkManager::GetConfigFilePath()
	{
		return GetKryptonDataDir() / "Krypton_Bookmarks.json";
	}

	std::string BookmarkManager::NormalizeBookmarkKey(std::string_view a_key)
	{
		std::string s = FormUtils::ToLower(FormUtils::Trim(a_key));
		std::ranges::replace(s, '/', '\\');
		if (s.starts_with("meshes\\")) {
			s.erase(0, 7);
		}
		return s;
	}

	std::string BookmarkManager::GetCurrentPlayerCellLabel()
	{
		const auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return {};
		}
		return ResolveCellDisplayName(player->GetParentCell(), player->GetWorldspace());
	}

	void BookmarkManager::MoveRefDirect(
		RE::TESObjectREFR*  a_ref,
		RE::TESObjectCELL*  a_cell,
		RE::TESWorldSpace*  a_world,
		const RE::NiPoint3& a_pos,
		const RE::NiPoint3& a_rotRad)
	{
		if (!a_ref) {
			return;
		}
		using MoveToFn = void (*)(
			RE::TESObjectREFR*,
			const RE::ObjectRefHandle&,
			RE::TESObjectCELL*,
			RE::TESWorldSpace*,
			const RE::NiPoint3&,
			const RE::NiPoint3&);
		REL::Relocation<MoveToFn> func{ RELOCATION_ID(56227, 56626) };
		const RE::ObjectRefHandle emptyHandle{};
		func(a_ref, emptyHandle, a_cell, a_world, a_pos, a_rotRad);
	}

	void BookmarkManager::Initialize()
	{
		LoadConfig();
		logger::info("[BookmarkManager] Initialized ({} saved player location bookmark(s)).", GetBookmarkCount());
	}

	std::optional<PlayerBookmark> BookmarkManager::CapturePlayerLocationNow(
		std::string_view         a_key,
		std::string_view         a_displayName,
		const RE::TESObjectREFR* a_deletedObjForOrigPos)
	{
		const auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return std::nullopt;
		}
		auto* cell = player->GetParentCell();
		auto* world = player->GetWorldspace();
		if (!cell && !world) {
			return std::nullopt;
		}

		const auto pos = player->GetPosition();
		const auto rot = player->GetAngle();

		PlayerBookmark bm;
		bm.key = NormalizeBookmarkKey(a_key);
		bm.displayName = a_displayName.empty() ? bm.key : std::string(a_displayName);
		bm.cellSpec = cell ? NormalizeSpecKey(FormUtils::FormatBosFormSpec(cell)) : std::string{};
		bm.cellEditorID = cell ? FormUtils::GetEditorID(cell) : std::string{};
		bm.cellName = ResolveCellDisplayName(cell, world);
		bm.worldSpec = world ? NormalizeSpecKey(FormUtils::FormatBosFormSpec(world)) : std::string{};
		bm.worldName = world ? FormUtils::GetDisplayName(world) : std::string{};
		bm.isInterior = cell ? cell->IsInteriorCell() : false;
		bm.playerX = pos.x;
		bm.playerY = pos.y;
		bm.playerZ = pos.z;
		bm.playerRotX = RE::rad_to_deg(rot.x);
		bm.playerRotZ = RE::rad_to_deg(rot.z);
		bm.savedAt = FormUtils::FormatDateTimeNow();

		if (a_deletedObjForOrigPos) {
			const auto opos = a_deletedObjForOrigPos->GetPosition();
			const auto orot = a_deletedObjForOrigPos->GetAngle();
			bm.hasObjOrigPos = true;
			bm.objOrigX = opos.x;
			bm.objOrigY = opos.y;
			bm.objOrigZ = opos.z;
			bm.objOrigRotX = RE::rad_to_deg(orot.x);
			bm.objOrigRotY = RE::rad_to_deg(orot.y);
			bm.objOrigRotZ = RE::rad_to_deg(orot.z);
		}
		return bm;
	}

	void BookmarkManager::RecordCurrentPlayerLocation(
		std::string_view         a_key,
		std::string_view         a_displayName,
		const RE::TESObjectREFR* a_deletedObjForOrigPos)
	{
		const std::string normKey = NormalizeBookmarkKey(a_key);
		if (normKey.empty()) {
			return;
		}
		auto captured = CapturePlayerLocationNow(normKey, a_displayName, a_deletedObjForOrigPos);
		if (!captured) {
			return;
		}

		bool shouldSave = true;
		{
			std::unique_lock lock(mutex_);
			if (const auto it = byKey_.find(normKey); it != byKey_.end()) {
				const auto& prev = it->second;
				if (!captured->hasObjOrigPos && prev.hasObjOrigPos) {
					captured->hasObjOrigPos = true;
					captured->objOrigX = prev.objOrigX;
					captured->objOrigY = prev.objOrigY;
					captured->objOrigZ = prev.objOrigZ;
					captured->objOrigRotX = prev.objOrigRotX;
					captured->objOrigRotY = prev.objOrigRotY;
					captured->objOrigRotZ = prev.objOrigRotZ;
				}
				const float dx = captured->playerX - prev.playerX;
				const float dy = captured->playerY - prev.playerY;
				const float dz = captured->playerZ - prev.playerZ;
				const bool  sameCell = (!captured->cellSpec.empty() && captured->cellSpec == prev.cellSpec) ||
									   (!captured->cellEditorID.empty() && FormUtils::IEquals(captured->cellEditorID, prev.cellEditorID));
				if (sameCell && (dx * dx + dy * dy + dz * dz) < 25.0f && a_deletedObjForOrigPos == nullptr) {
					shouldSave = false;
				}
			}
			if (shouldSave) {
				byKey_[normKey] = *captured;
			}
		}

		if (shouldSave) {
			std::string err;
			if (!SaveConfig(err)) {
				logger::warn("[BookmarkManager] Failed saving bookmark for '{}': {}", normKey, err);
			}
		}
	}

	std::optional<PlayerBookmark> BookmarkManager::FindBookmark(std::string_view a_key) const
	{
		const std::string normKey = NormalizeBookmarkKey(a_key);
		if (normKey.empty()) {
			return std::nullopt;
		}
		std::shared_lock lock(mutex_);
		if (const auto it = byKey_.find(normKey); it != byKey_.end()) {
			return it->second;
		}
		return std::nullopt;
	}

	std::unordered_map<std::string, PlayerBookmark> BookmarkManager::GetAllBookmarksMap() const
	{
		std::shared_lock lock(mutex_);
		return byKey_;
	}

	std::size_t BookmarkManager::GetBookmarkCount() const
	{
		std::shared_lock lock(mutex_);
		return byKey_.size();
	}

	bool BookmarkManager::HasReturnLocation() const
	{
		std::shared_lock lock(mutex_);
		return preTeleportReturn_.has_value();
	}

	std::string BookmarkManager::GetReturnLocationLabel() const
	{
		std::shared_lock lock(mutex_);
		return preTeleportReturn_ ? preTeleportReturn_->cellName : std::string{};
	}

	bool BookmarkManager::TeleportPlayerToBookmark(
		const PlayerBookmark& a_bm,
		bool&                 a_outCrossCell,
		std::string&          a_outMessage)
	{
		a_outCrossCell = false;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			a_outMessage = "Player reference is unavailable.";
			return false;
		}

		RE::TESObjectCELL* targetCell = nullptr;
		if (!a_bm.cellSpec.empty()) {
			if (const auto cid = FormUtils::ResolveFormSpec(a_bm.cellSpec); cid != 0) {
				targetCell = RE::TESForm::LookupByID<RE::TESObjectCELL>(cid);
			}
		}
		if (!targetCell && !a_bm.cellEditorID.empty()) {
			targetCell = RE::TESForm::LookupByEditorID<RE::TESObjectCELL>(a_bm.cellEditorID);
		}

		RE::TESWorldSpace* targetWorld = nullptr;
		if (!a_bm.worldSpec.empty()) {
			if (const auto wid = FormUtils::ResolveFormSpec(a_bm.worldSpec); wid != 0) {
				targetWorld = RE::TESForm::LookupByID<RE::TESWorldSpace>(wid);
			}
		}
		if (!targetCell && targetWorld) {
			targetCell = targetWorld->persistentCell;
		}
		if (!targetCell && !targetWorld) {
			a_outMessage = std::format("Cannot resolve target cell '{}' / '{}' (plugin unloaded?).",
				a_bm.cellName, a_bm.cellSpec);
			return false;
		}

		auto*       curCell = player->GetParentCell();
		auto*       curWorld = player->GetWorldspace();
		const auto  curPos = player->GetPosition();
		const float dx = curPos.x - a_bm.playerX;
		const float dy = curPos.y - a_bm.playerY;
		const float dz = curPos.z - a_bm.playerZ;
		const float distSq = dx * dx + dy * dy + dz * dz;

		a_outCrossCell = (curWorld != targetWorld) ||
						 (a_bm.isInterior && curCell != targetCell) ||
						 (curCell && curCell->IsInteriorCell() && !a_bm.isInterior) ||
						 (distSq > 8192.0f * 8192.0f);

		const RE::NiPoint3 dstPos{ a_bm.playerX, a_bm.playerY, a_bm.playerZ };
		const RE::NiPoint3 dstRot{ RE::deg_to_rad(a_bm.playerRotX), 0.0f, RE::deg_to_rad(a_bm.playerRotZ) };

		MoveRefDirect(player, targetCell, targetWorld, dstPos, dstRot);

		a_outMessage = std::format("Teleported to {} ({:.0f}, {:.0f}, {:.0f})",
			a_bm.cellName.empty() ? a_bm.cellSpec : a_bm.cellName,
			a_bm.playerX, a_bm.playerY, a_bm.playerZ);
		logger::info("[BookmarkManager] {} [key='{}', crossCell={}]", a_outMessage, a_bm.key, a_outCrossCell);
		return true;
	}

	bool BookmarkManager::RemoveBookmark(std::string_view a_key)
	{
		{
			std::unique_lock lock(mutex_);
			if (byKey_.erase(NormalizeBookmarkKey(a_key)) == 0) {
				return false;
			}
		}
		std::string msg;
		SaveConfig(msg);
		return true;
	}

	std::size_t BookmarkManager::DropPlacedExcept(const std::set<std::string>& a_have)
	{
		std::size_t dropped = 0;
		{
			std::unique_lock lock(mutex_);
			dropped = std::erase_if(byKey_, [&](const auto& kv) { return IsPlacedKey(kv.first) && !a_have.contains(kv.first.substr(7)); });
		}
		if (dropped > 0) {
			std::string msg;
			if (!SaveConfig(msg)) {
				logger::warn("[BookmarkManager] Bookmarks of removed objects stay in the file: {}", msg);
			}
			logger::info("[BookmarkManager] {} bookmark(s) went with their placed objects.", dropped);
		}
		return dropped;
	}

	bool BookmarkManager::TeleportPlayerToKey(std::string_view a_key, bool& a_outCrossCell, std::string& a_outMessage)
	{
		const auto bmOpt = FindBookmark(a_key);
		if (!bmOpt) {
			a_outCrossCell = false;
			a_outMessage = std::format("No saved player position bookmark for '{}'.", a_key);
			return false;
		}

		auto returnSnap = CapturePlayerLocationNow("__return__", "Return Location", nullptr);
		if (!TeleportPlayerToBookmark(*bmOpt, a_outCrossCell, a_outMessage)) {
			return false;
		}
		if (returnSnap) {
			std::unique_lock lock(mutex_);
			preTeleportReturn_ = std::move(returnSnap);
		}
		return true;
	}

	bool BookmarkManager::TeleportPlayerBack(bool& a_outCrossCell, std::string& a_outMessage)
	{
		std::optional<PlayerBookmark> ret;
		{
			std::shared_lock lock(mutex_);
			ret = preTeleportReturn_;
		}
		if (!ret) {
			a_outCrossCell = false;
			a_outMessage = "No pre-teleport return position saved.";
			return false;
		}
		if (!TeleportPlayerToBookmark(*ret, a_outCrossCell, a_outMessage)) {
			return false;
		}
		{
			std::unique_lock lock(mutex_);
			preTeleportReturn_.reset();
		}
		return true;
	}

	bool BookmarkManager::LoadConfig()
	{
		const auto      path = GetConfigFilePath();
		std::error_code ec;
		if (!std::filesystem::exists(path, ec)) {
			std::unique_lock lock(mutex_);
			byKey_.clear();
			return true;
		}
		std::ifstream ifs(path);
		if (!ifs) {
			return false;
		}
		try {
			nlohmann::json j;
			ifs >> j;
			if (!j.is_object() || !j.contains("bookmarks") || !j["bookmarks"].is_array()) {
				return false;
			}
			std::unordered_map<std::string, PlayerBookmark> loadedMap;
			for (const auto& item : j["bookmarks"]) {
				if (!item.is_object()) {
					continue;
				}
				auto bm = ParseBookmarkJson(item);
				if (!bm.key.empty()) {
					loadedMap[bm.key] = std::move(bm);
				}
			}
			const std::size_t count = loadedMap.size();
			{
				std::unique_lock lock(mutex_);
				byKey_ = std::move(loadedMap);
			}
			logger::info("[BookmarkManager] Loaded '{}': {} bookmark(s).", FormUtils::PathToUtf8(path), count);
			return true;
		} catch (const std::exception& e) {
			logger::error("[BookmarkManager] Parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
			return false;
		}
	}

	bool BookmarkManager::SaveConfig(std::string& a_outMessage)
	{
		std::vector<PlayerBookmark> all;
		{
			std::shared_lock lock(mutex_);
			all.reserve(byKey_.size());
			for (const auto& [k, bm] : byKey_) {
				all.push_back(bm);
			}
		}
		std::ranges::sort(all, [](const PlayerBookmark& a, const PlayerBookmark& b) {
			return a.key < b.key;
		});

		nlohmann::json root;
		root["version"] = 1;
		root["bookmarks"] = nlohmann::json::array();
		for (const auto& bm : all) {
			root["bookmarks"].push_back(SerializeBookmarkJson(bm));
		}

		return WriteTextAtomicWithBackup(
			GetConfigFilePath(),
			GetKryptonBackupDir(),
			"Krypton_Bookmarks",
			root.dump(2),
			a_outMessage);
	}
}
