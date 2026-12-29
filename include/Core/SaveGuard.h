#pragma once

namespace Krypton::Core
{
	// Keeps Krypton's live edits out of save games.
	//
	// MoveTo / SetPosition, SetObjectReference and Disable() mark the reference as changed, so the
	// game writes its position, base object or disabled flag into the save. Krypton re-applies its
	// rules on every load anyway (Load3D hook, BOS ini), so the save copy only does harm: it pins the
	// edit forever, even after the rule is removed or Krypton is uninstalled.
	//
	// Every place that makes such a change calls Track(). Before each save (SKSE kSaveGame, sent
	// before the game serializes) the tracked change bits are removed, and they are put back on the
	// next main-thread task so the edit keeps surviving cell reloads within the session.
	class SaveGuard
	{
	public:
		static void Track(RE::FormID a_refID, std::uint32_t a_changeFlags);
		static void Untrack(RE::FormID a_refID, std::uint32_t a_changeFlags);
		static void OnBeforeSave();
		static std::size_t GetTrackedCount();

		// References deleted with Krypton this session. Their disable is written to a BOS ini, but
		// BOS only reads its inis at startup, so until the game restarts Krypton re-hides them itself:
		// on InitItemImpl (cell reloaded from the plugin) and after a save is loaded.
		static void MarkDeleted(RE::FormID a_refID);
		static void UnmarkDeleted(RE::FormID a_refID);
		static bool IsDeletedThisSession(RE::FormID a_refID);  // any thread, lock-free when empty
		static void ReapplyDeletes();                          // main thread

		// References a saved rule or the mod of a project hides. The plugin's "initially disabled" (and
		// BOS) does not count for a reference the loaded save has flags for, so they are hidden again
		// after the save has been read. Replaces the whole list; before a game is loaded.
		static void SetKeptHidden(std::vector<RE::FormID> a_refIDs);
		static bool MustBeHidden(RE::FormID a_refID);  // any thread: kept hidden or deleted this session
		static void Rehide(RE::FormID a_refID);        // main thread

		// Change bits for a moved / rotated / scaled reference.
		static constexpr std::uint32_t kTransformBits =
			RE::TESObjectREFR::ChangeFlags::kMoved |
			RE::TESObjectREFR::ChangeFlags::kHavokMoved |
			RE::TESObjectREFR::ChangeFlags::kScale;
		static constexpr std::uint32_t kBaseObjectBits = RE::TESObjectREFR::ChangeFlags::kBaseObject;
		static constexpr std::uint32_t kFormFlagsBits = RE::TESForm::ChangeFlags::kFlags;
	};
}
