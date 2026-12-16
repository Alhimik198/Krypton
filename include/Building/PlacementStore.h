#pragma once

// Objects placed with Krypton's build mode.
//
// The list lives in Data\SKSE\Plugins\Krypton\Placements.json (one entry per object: base form,
// cell, position, rotation, scale). Krypton creates the reference when the object's cell loads.
// Created references end up in the save game, so the SKSE co-save remembers which reference belongs
// to which entry: on the next load the same reference is reused (and moved to the JSON position if
// the file was edited) instead of a second copy being made. Entries removed from the JSON have their
// reference removed from the world.
//
// All functions run on the main thread unless noted.

namespace Krypton::Building
{
	struct Placement
	{
		std::string  id;         // stable key, written to JSON and to the co-save
		std::string  baseSpec;   // "0x123~Plugin.esp"
		std::string  worldSpec;  // exterior: worldspace spec, interior: empty
		std::string  cellSpec;   // interior: cell spec, exterior: empty
		RE::NiPoint3 pos{};
		RE::NiPoint3 rotDeg{};   // reference angles, degrees
		float        scale{ 1.0f };
		std::string  label;      // name shown in lists

		// Resolved at load (not saved).
		RE::FormID baseID{ 0 };
		RE::FormID worldID{ 0 };
		RE::FormID cellID{ 0 };

		bool IsInterior() const { return worldSpec.empty(); }
	};

	struct PlacedRow  // copy for the UI (render thread)
	{
		Placement  data;
		RE::FormID refID{ 0 };  // 0: not loaded / not created yet
	};

	class PlacementStore
	{
	public:
		static PlacementStore* GetSingleton();

		void Load();  // kDataLoaded

		// SKSE co-save (record 'PLAC').
		void OnSave(SKSE::SerializationInterface* a_intfc);
		void OnLoad(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version, std::uint32_t a_length);
		void OnRevert();

		// Creates / reuses / moves the references of every loaded cell (after a save is loaded).
		void SyncLoaded();
		void SyncCell(RE::TESObjectCELL* a_cell);
		void InstallCellEvents();
		// Off while a save is loading (the co-save is not read yet: syncing then would make copies).
		void SetReady(bool a_ready) { ready_.store(a_ready); }

		// Adds an entry (a new id when empty) and creates its reference if the cell is loaded.
		// Returns the id. Records an undo step unless a_recordUndo is false.
		std::string Add(Placement a_p, bool a_recordUndo = true);
		bool        Remove(const std::string& a_id, bool a_recordUndo = true);
		bool        SetTransform(const std::string& a_id, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rotDeg, float a_scale,
				   bool a_recordUndo = true);

		std::optional<std::string> FindByRef(RE::FormID a_refID) const;  // any thread
		std::optional<Placement>   Get(const std::string& a_id) const;   // any thread
		std::vector<PlacedRow>     Rows() const;                         // any thread
		std::size_t                Count() const;                        // any thread

		// Remove every placed reference from the world for this session (before uninstalling
		// Krypton: the save then has none of them). Placing again or a game restart turns it off.
		void SetSuspended(bool a_suspended);
		bool IsSuspended() const { return suspended_.load(); }

		// Recently placed base forms, newest first (build-mode hotbar).
		std::vector<RE::FormID> Recent() const;  // any thread
		void                    PushRecent(RE::FormID a_base);

		static std::filesystem::path FilePath();

	private:
		PlacementStore() = default;

		void        SaveFile() const;  // caller holds no lock
		void        ResolveLocked(Placement& a_p) const;
		RE::TESObjectCELL* FindLoadedCell(const Placement& a_p) const;
		RE::TESObjectREFR* LiveRef(const std::string& a_id, RE::FormID a_baseID) const;
		RE::FormID  Spawn(const Placement& a_p, RE::TESObjectCELL* a_cell);
		void        SyncOne(const Placement& a_p, RE::TESObjectCELL* a_cell);
		void        DestroyRef(RE::FormID a_refID);

		mutable std::mutex                          mutex_;
		std::vector<Placement>                      items_;
		std::unordered_map<std::string, RE::FormID> refOf_;   // id -> created reference
		std::vector<RE::FormID>                     recent_;  // base forms, newest first
		std::vector<std::string>                    recentSpecs_;  // as read from JSON, resolved lazily
		std::atomic<bool>                           suspended_{ false };
		std::atomic<bool>                           ready_{ false };
		bool                                        eventsInstalled_{ false };
		bool                                        loadFailed_{ false };  // keep references when the file could not be read
	};
}
