#pragma once

#include "Runtime/EffectCommon.h"

namespace Krypton::Runtime
{
	struct PlayerBookmark
	{
		std::string key;          // Normalized rule key (refSpec, baseSpec, or modelPath)
		std::string displayName;
		std::string cellSpec;
		std::string cellEditorID;
		std::string cellName;
		std::string worldSpec;
		std::string worldName;
		bool        isInterior{ false };
		float       playerX{ 0.0f };
		float       playerY{ 0.0f };
		float       playerZ{ 0.0f };
		float       playerRotX{ 0.0f };  // Degrees
		float       playerRotZ{ 0.0f };  // Degrees

		// Optional pre-delete object transform so reverting [Transforms] flags(0x800) after restart restores Z.
		bool        hasObjOrigPos{ false };
		float       objOrigX{ 0.0f };
		float       objOrigY{ 0.0f };
		float       objOrigZ{ 0.0f };
		float       objOrigRotX{ 0.0f };
		float       objOrigRotY{ 0.0f };
		float       objOrigRotZ{ 0.0f };

		std::string savedAt;
	};

	// Stores safe player coordinates/cell at edit time so the user can teleport back to any
	// modified object without spawning inside geometry, plus pre-teleport return jumps.
	class BookmarkManager
	{
	public:
		static BookmarkManager* GetSingleton();

		void Initialize();
		bool LoadConfig();
		bool SaveConfig(std::string& a_outMessage);

		static std::filesystem::path GetConfigFilePath();
		static std::string           NormalizeBookmarkKey(std::string_view a_key);
		static std::string           GetCurrentPlayerCellLabel();

		// Calls Skyrim's native TESObjectREFR::MoveTo implementation (main thread only).
		static void MoveRefDirect(
			RE::TESObjectREFR*  a_ref,
			RE::TESObjectCELL*  a_cell,
			RE::TESWorldSpace*  a_world,
			const RE::NiPoint3& a_pos,
			const RE::NiPoint3& a_rotRad);

		void RecordCurrentPlayerLocation(
			std::string_view         a_key,
			std::string_view         a_displayName,
			const RE::TESObjectREFR* a_deletedObjForOrigPos = nullptr);

		std::optional<PlayerBookmark>                FindBookmark(std::string_view a_key) const;
		bool                                         RemoveBookmark(std::string_view a_key);
		// Forgets the places of objects placed with Krypton that are gone; a_have: their ids, lower-case.
		std::size_t                                  DropPlacedExcept(const std::set<std::string>& a_have);
		std::unordered_map<std::string, PlayerBookmark> GetAllBookmarksMap() const;
		std::size_t                                  GetBookmarkCount() const;

		bool        HasReturnLocation() const;
		std::string GetReturnLocationLabel() const;

		// Must be called on the Skyrim main thread.
		bool TeleportPlayerToKey(std::string_view a_key, bool& a_outCrossCell, std::string& a_outMessage);
		bool TeleportPlayerBack(bool& a_outCrossCell, std::string& a_outMessage);

	private:
		BookmarkManager() = default;

		static std::optional<PlayerBookmark> CapturePlayerLocationNow(
			std::string_view         a_key,
			std::string_view         a_displayName,
			const RE::TESObjectREFR* a_deletedObjForOrigPos);

		static bool TeleportPlayerToBookmark(
			const PlayerBookmark& a_bm,
			bool&                 a_outCrossCell,
			std::string&          a_outMessage);

		mutable std::shared_mutex                    mutex_;
		std::unordered_map<std::string, PlayerBookmark> byKey_;
		std::optional<PlayerBookmark>                preTeleportReturn_;
	};
}
