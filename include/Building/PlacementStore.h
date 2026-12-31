#pragma once

#include "Building/WorldEdits.h"

// Objects placed with Krypton's build mode.
//
// Placed objects belong to a named set, saved either as a JSON file
// (Data\SKSE\Plugins\Krypton\Placements\<name>.json, Krypton creates the references when their cell
// loads) or as a light plugin (Data\<name>.esp, plus the same JSON next to Krypton's files so the
// plugin can be rewritten). Objects of a set whose plugin is active in the load order come from the
// plugin itself; until it is active Krypton creates them like JSON objects.
//
// Earlier versions wrote <name>.esl. Such a set is read as before and its next save writes <name>.esp
// with the same object ids. While the old .esl is still enabled its objects are used, or hidden when
// the .esp has them too, so nothing stands twice.
//
// Edits are not written to the sets right away: placing, moving and removing change the working
// list, kept in Placements\_state.json until the user saves them to a set or reverts them.
//
// Created references end up in the save game, so the SKSE co-save remembers which reference belongs
// to which entry: on the next load the same reference is reused (and moved to the saved position)
// instead of a second copy being made. Entries no longer listed have their reference removed.
//
// A set is what the player sees as a project. One project is in use: new objects and changes of existing objects go
// to it. A project can be switched off (Krypton then takes all of it out of the world: objects, changes of existing
// objects and rules; its own file holds them until it is switched on) and exported as a mod of its
// own: a folder of Mod Organizer with the plugin. While that plugin is loaded its objects are used and Krypton makes
// none of its own; objects added since stay with Krypton until the next export.
//
// Until the plugin has been seen loaded once, Krypton goes on showing everything. From then on the project lives in the
// mod: its changes of existing objects leave Krypton's common rule files (the plugin carries them), and with the mod
// switched off neither the objects nor the changes are there, until the player asks for them back. (Projects.cpp)
//
// All functions run on the main thread unless noted.

namespace Krypton::Building
{
	enum class SetKind
	{
		Json,
		Esl
	};

	struct Placement
	{
		std::string   id;         // stable key, written to JSON and to the co-save
		std::string   baseSpec;   // "0x123~Plugin.esp"
		std::string   worldSpec;  // exterior: worldspace spec, interior: empty
		std::string   cellSpec;   // interior: cell spec, exterior: empty
		RE::NiPoint3  pos{};
		RE::NiPoint3  rotDeg{};   // reference angles, degrees
		float         scale{ 1.0f };
		std::string   label;      // name shown in lists
		std::string   set;        // saved set it belongs to; empty: new, not saved yet
		std::uint32_t eslID{ 0 }; // ESL sets: the reference's id in the plugin (0x800-0xFFF)

		// Resolved at load (not saved).
		RE::FormID baseID{ 0 };
		RE::FormID worldID{ 0 };
		RE::FormID cellID{ 0 };

		bool IsInterior() const { return worldSpec.empty(); }
		bool SamePose(const Placement& a_o) const;
	};

	struct PlacedRow  // copy for the UI (render thread)
	{
		Placement  data;
		RE::FormID refID{ 0 };  // 0: not loaded / not created yet
		bool       changed{ false };  // moved since the last save
		bool       off{ false };      // its project is switched off
	};

	struct SetInfo  // any thread copy
	{
		std::string   name;
		SetKind       kind{ SetKind::Json };
		std::size_t   count{ 0 };
		bool          pluginActive{ false };  // ESL: <name>.esp is loaded by the game this session
		bool          legacyActive{ false };  // ESL: so is the <name>.esl an earlier version wrote
		std::uint32_t nextID{ 0x800 };
		std::size_t   edits{ 0 };  // changes of existing objects it carries
		std::size_t   rules{ 0 };  // light, VFX, material, shader, sound and model rules
		bool          off{ false };
		std::string   mod;               // exported to this mod, empty: never
		bool          modStale{ false };  // changed since the export
		bool          lives{ false };     // in the mod: its plugin has been seen loaded
		bool          modOff{ false };    // lives in the mod and the mod is off
	};

	struct PendingInfo
	{
		std::size_t              added{ 0 };
		std::size_t              moved{ 0 };
		std::size_t              removed{ 0 };
		std::size_t              edits{ 0 };   // changes of existing objects made for a project and not saved in it yet
		std::vector<std::string> touchedSets;  // saved sets with moved / removed objects
		struct Of
		{
			std::size_t moved{ 0 }, removed{ 0 }, edits{ 0 };
			std::size_t All() const { return moved + removed + edits; }
		};
		std::map<std::string, Of> bySet;  // what waits in each saved set
		std::size_t               newRules{ 0 };  // rules on placed objects that are in no project yet
		bool Any() const { return added + moved + removed + edits > 0; }
		bool Objects() const { return added + moved + removed > 0; }
	};

	struct SaveRequest
	{
		std::string name;  // set name (file name without extension)
		SetKind     kind{ SetKind::Json };
		bool        isNew{ true };
		bool        worldEdits{ false };  // ESL: also write the changes of existing objects (WorldEdits.h)
		// When given, only the new objects with these ids go to the set and no other set is written; every
		// other unsaved edit stays unsaved.
		std::optional<std::set<std::string>> only;
		// With `only`: the changed existing objects to write (Runtime::NormalizeSpecKey of their specs).
		std::set<std::string> onlyEdits;
		bool                  others{ true };    // also what is unsaved in the other sets; false: they are left alone
		bool                  unowned{ false };  // also the changes of existing objects that belong to no project
	};

	// What the save window shows before writing (PlacementCheck.cpp).
	struct CheckLine
	{
		enum class Level
		{
			Info,
			Warn,
			Bad
		};
		Level       level{ Level::Info };
		std::string text;  // already translated
	};

	std::string PluginFileOf(const std::string& a_set);                      // "<name>.esp"
	std::string ItemsPluginOf(const std::string& a_set);                     // "<name>_Items.esl", home of an exported project's new items
	std::string LegacyPluginOf(const std::string& a_set);                    // "<name>.esl", written by earlier versions
	bool        IsSetPlugin(std::string_view a_file, const std::string& a_set);  // either of the two
	// Loaded by the game this session, as a light plugin or (its light flag removed by another program) a full one.
	bool        IsPluginLoaded(std::string_view a_file);
	// What to do about an old .esl that is still enabled (translated); a_both: the .esp is enabled as well.
	std::string LegacyNote(const std::string& a_set, bool a_both);

	// Plugin load (before the game reads plugins): a rewritten plugin that was in use when it was saved
	// was written next to it as <name>.esp.pending; this puts it in place. A waiting .esl is left alone.
	void ApplyPendingPlugins();

	struct ExportRequest
	{
		std::string project;
		std::string mod;               // folder name in Mod Organizer
		bool        again{ false };    // the mod holds an earlier export: replace its plugin
		bool        unowned{ false };  // first take the changes of existing objects that belong to no project
		bool        unownedRules{ false };  // the same for rules
		std::optional<std::set<std::string>> only;  // of the unsaved new objects take only these
	};

	// What a project holds, by name.
	struct ProjectContent
	{
		std::map<std::string, std::string> objects;  // placement id -> label
		std::map<std::string, std::string> edits;    // normalized spec -> label
		std::set<std::string>              rules;    // ids
		bool Empty() const { return objects.empty() && edits.empty() && rules.empty(); }
	};

	class PlacementStore
	{
	public:
		static PlacementStore* GetSingleton();

		void Load();  // kDataLoaded

		// SKSE co-save (record 'PLAC').
		void OnSave(SKSE::SerializationInterface* a_intfc);
		void OnLoad(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version, std::uint32_t a_length);
		void OnLoadSpots(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version);  // record 'PLSP', after 'PLAC'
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

		// Unsaved edits: write them to a set (new objects go to the requested one, moved / removed
		// objects of other sets to their own), or throw them away. Save returns an error text
		// (English, translated by the caller) or empty on success.
		std::string Save(const SaveRequest& a_req);
		std::string LastSaveNote() const;                             // any thread; extra info of the last save (translated)
		std::vector<std::string> LastSaveFiles() const;               // any thread; files the last save wrote, also when it failed later
		// Deletes a saved set: its objects from the world, its .json and the plugin Krypton wrote for it. Error text or
		// empty. The game holds every plugin in Data open, also a disabled one: such a plugin is deleted at the next
		// game start (Placements\<name>.delete asks for it) and a_note says so (translated).
		// a_keep: these stay in the world and belong to no project afterwards.
		std::string DeleteSet(const std::string& a_name, std::string& a_note, const ProjectContent& a_keep = {});
		ProjectContent ContentOf(const std::string& a_name) const;  // any thread
		ProjectContent NotSaved() const;  // any thread; only the new objects that are in no project
		static constexpr const char* kDeleteMark = ".delete";
		std::vector<CheckLine> Check(const SaveRequest& a_req) const;  // main thread; what a save would write and what to watch for
		void        Revert();
		PendingInfo Pending() const;                                   // any thread
		std::string ValidateSetName(const SaveRequest& a_req) const;  // any thread; "" when fine

		std::optional<std::string> FindByRef(RE::FormID a_refID) const;  // any thread
		std::optional<Placement>   Get(const std::string& a_id) const;   // any thread
		std::vector<PlacedRow>     Rows() const;                         // any thread
		std::vector<SetInfo>       Sets() const;                         // any thread
		std::size_t                Count() const;                        // any thread

		// ---- projects (Projects.cpp); error texts in English or empty ----
		std::string Current() const;  // the project in use, empty: none chosen. Any thread
		std::string SetCurrent(const std::string& a_name);  // also switches it on
		std::string CreateProject(const std::string& a_name);  // empty, in use at once
		std::string RenameProject(const std::string& a_from, const std::string& a_to);
		std::string CopyProject(const std::string& a_from, const std::string& a_to);  // the copy is switched off
		std::string SetProjectOff(const std::string& a_name, bool a_off);
		std::string SwitchNote(const std::string& a_name) const;  // what did not come back when it was switched on, in this session
		std::string MoveToProject(const std::vector<std::string>& a_ids, const std::string& a_name);  // written at once
		enum class ExportTarget
		{
			New,
			Again,  // holds an earlier export of this project
			Taken   // somebody else's, or not a name
		};
		ExportTarget CheckExport(const ExportRequest& a_req, std::string& a_why) const;  // any thread
		// Saves the project and writes its plugin into the mod. a_note: what is left to do (translated).
		std::string Export(const ExportRequest& a_req, std::string& a_note);
		// Before a game is loaded or started: exported projects whose plugin is loaded now live in their mod.
		void SettleExports();
		// After it: what must stay hidden or moved whatever the save says about it.
		void KeepEdits();
		void RaiseHeld();  // main thread: a project went; what others have waiting for the same things comes into use
		// A project that lives in its mod is shown by Krypton again.
		std::string TakeBack(const std::string& a_name);
		// Deleted projects are kept in Placements\_deleted.
		std::vector<std::string> Deleted() const;  // file names without extension, newest first
		std::string              Undelete(const std::string& a_file);
		// How many changes of existing objects belong to no project. Main thread.
		std::size_t UnownedEdits() const;
		std::size_t UnownedRules() const;
		// A rule was saved or removed (ProjectRules.h): it belongs to the project that has it, else to the one in use.
		void        ClaimRule(const std::string& a_id, bool a_gone);
		std::string RuleOwner(const std::string& a_id) const;  // any thread
		RE::FormID  RefOf(const std::string& a_id) const;       // any thread; the reference that shows it now, or 0
		std::string PluginKeyOf(const std::string& a_id) const;  // "0x801~house.esp" once exported, or empty
		std::vector<std::string>        HeldItemRules() const;  // JSON: new items of projects and their stats, also of those that are off
		std::unordered_set<std::string> HeldModels() const;  // model copies rules of projects name, lower-case, relative to meshes
		void        DropOrphanRules();    // rules of placed objects that are gone: after a save, and at the start
		void        RescanPlacedRules();  // after the rule files were read, or rules moved about
		// Effects on objects made a moment ago: applied once their model is there. Main thread.
		bool        HasFresh() const { return hasFresh_.load(std::memory_order_relaxed); }  // any thread
		void        TickFresh();
		// A change of an existing object was saved (or taken back): it belongs to the project that has it, else to the
		// one in use. a_spec as the rule files have it.
		void ClaimEdit(std::string_view a_spec, bool a_gone);
		// The project a change of this object belongs to; empty: none. One that is off, or whose mod is off, holds nothing. Any thread.
		std::string EditOwner(std::string_view a_spec) const;
		// Changes of a project that also freeze the object or switch its collision off, by label. Any thread.
		std::vector<std::string> FrozenEdits(const std::string& a_name) const;
		// The next change of this object is for that project, not for the one in use; an empty name takes it back.
		void ClaimFor(std::string_view a_spec, const std::string& a_project);
		// Name of the place an object stands in. Any thread; the first answer may be the bare id.
		static std::string PlaceName(const Placement& a_p);

		// Remove every reference Krypton created from the world for this session (before uninstalling
		// Krypton: the save then has none of them). Placing again or a game restart turns it off.
		void SetSuspended(bool a_suspended);
		bool IsSuspended() const { return suspended_.load(); }

		// Recently placed base forms, newest first (build-mode hotbar).
		std::vector<RE::FormID> Recent() const;  // any thread
		void                    PushRecent(RE::FormID a_base);

		static std::filesystem::path Folder();  // Data\SKSE\Plugins\Krypton\Placements (as the game sees it)

		// Where new build files go (Building/BuildOutput.h); remembered in _state.json.
		void SetOutputPlace(int a_place);

	private:
		PlacementStore() = default;
		std::string SaveImpl(const SaveRequest& a_req);

		struct SetData
		{
			SetKind                kind{ SetKind::Json };
			std::string            plugin;  // ESL: the file its last save wrote (.esl: an earlier version did)
			std::uint32_t          nextID{ 0x800 };
			std::vector<Placement> items;  // as saved on disk
			std::map<std::string, std::string> rules;  // as exported: rule id -> JSON text
			std::vector<WorldEdit> edits;  // ESL: changes of existing objects
			std::string            stamp;  // new with every write of the set file, see WriteState()
			bool                   off{ false };
			bool                   out{ false };  // off, and its rules and edits are here alone, not in the common files
			std::vector<WorldEdit> loose;         // while out: unsaved changes of objects too far away to be saved whole
			std::map<std::string, std::string> heldRules;  // while on: another project has these in use; ours wait here
			std::vector<WorldEdit> heldEdits;
			std::string            mod;               // exported to this mod
			bool                   modStale{ false };  // changed since
			bool                   lives{ false };     // its plugin has been seen loaded from the mod
		};
		void HoldForeign(const std::string& a_name, SetData& a_set) const;  // what another project has in use waits in a_set
		static void JoinHeld(SetData& a_set, bool a_whole);  // and back; a_whole: incomplete edits go to loose, else they go on waiting

		// PlacementFiles.cpp
		bool ReadSetFile(const std::filesystem::path& a_path, SetData& a_out) const;
		bool WriteSetFile(const std::string& a_name, const SetData& a_set) const;
		// Recent list and, while there are unsaved edits, the working list, with the stamps of the set files it
		// goes with: a set file written later than the state (which could not be written then) wins at load.
		bool WriteState() const;
		bool ReadState(std::vector<Placement>& a_items, std::vector<std::string>& a_recent, bool& a_unsaved,
			std::optional<std::map<std::string, std::string>>& a_stamps,
			std::map<std::string, std::string>& a_claims, std::map<std::string, std::string>& a_rules, std::string& a_current) const;
		void MigrateLegacyFile() const;

		// PlacementSave.cpp
		// Collects what the writer needs from the game. Returns an error text or empty.
		std::string BuildJob(const std::string& a_name, const SetData& a_set, Esl::Job& a_job) const;
		std::string WriteEsl(const std::string& a_name, const SetData& a_set, std::string& a_note) const;
		// What keeps the plugin of a set from working as saved: disabled, too early in the load order for
		// a_needed (its masters and the mods it changes), or an old .esl still enabled. Translated.
		static std::vector<std::string> PluginWarnings(const std::string& a_set, const std::vector<std::string>& a_needed);

		// The set files hold every change of an existing object once: which other plugin set has which (by
		// normalized spec), as seen from the set a_target.
		std::string SaveItemsOf(const std::string& a_name);  // unsaved item changes, if this project is in use
		static bool IsDark(const std::string& a_name, const SetData& a_set);  // off, or it lives in a mod that is off
		static std::map<std::string, std::string> EditOwners(const std::map<std::string, SetData>& a_sets, const std::string& a_target);
		// Gathers the changes of existing objects for a save. Returns the other sets whose list changed.
		static std::vector<std::string> GatherEdits(std::map<std::string, SetData>& a_sets, const std::string& a_target, const SaveRequest& a_req,
			const std::map<std::string, std::string>& a_claims, std::size_t& a_skipped);

		void                   ResolveLocked(Placement& a_p) const;
		bool                   DirtyLocked() const;
		std::vector<Placement> SavedItemsLocked() const;
		std::vector<std::string> ActivePlugins(const std::string& a_set) const;  // loaded files of an ESL set, .esp first; caller holds the lock
		RE::TESObjectCELL*     FindLoadedCell(const Placement& a_p) const;
		RE::TESObjectREFR*     LiveRef(const std::string& a_id, RE::FormID a_baseID) const;
		std::vector<RE::TESObjectREFR*> PluginRefs(const Placement& a_p) const;  // from its plugin(s); the first is the one to use
		RE::FormID             Spawn(const Placement& a_p, RE::TESObjectCELL* a_cell);
		void                   SyncOne(const Placement& a_p, RE::TESObjectCELL* a_cell);
		std::string            PutBack(const SetData& a_set);
		void                   TakeOut(const std::string& a_name, const SetData& a_set);
		std::string            SwitchOut(const std::string& a_name);
		std::string            SwitchIn(const std::string& a_name);
		std::map<std::string, std::string> switchNotes_;  // project -> text, not saved
		std::map<std::string, std::string> EditsOfOthers(const std::string& a_name) const;  // spec -> the project that is on and has saved or claimed it
		static void            ShowRules(const std::map<std::string, std::string>& a_rules);
		std::string            SetOfLocked(const std::string& a_id) const;  // project of a placed object
		void                   Freshen(const std::string& a_id);
		bool                   ModOnLocked(const std::string& a_set) const;
		// The rules of a project with their present content.
		std::map<std::string, std::string> RulesOf(const std::string& a_name) const;
		bool                   AwayLocked(const std::string& a_set) const;  // switched off, or lives in a mod that is off
		void                   HideDropped(RE::TESObjectCELL* a_cell);  // objects a loaded plugin still has and its project no longer
		// a_id: the placement it showed. When its cell is unloaded the reference cannot be reached: it is
		// remembered (leftovers_) and goes when its cell is attached. Empty: not remembered.
		void                   DestroyRef(RE::FormID a_refID, bool a_pluginToo, const std::string& a_id);
		void                   SweepLeftovers(RE::TESObjectCELL* a_cell);
		void                   AfterEdit() const;  // writes the working list

		// Undo steps recorded before a Revert do nothing afterwards (the edits they undo are gone).
		std::function<std::string()> Guard(std::function<std::string()> a_fn) const;

		std::atomic<std::uint32_t>                  revertCount_{ 0 };
		std::string                                 lastSaveNote_;  // guarded by mutex_
		std::vector<std::string>                    lastSaveFiles_;  // guarded by mutex_
		mutable std::mutex                          mutex_;
		std::vector<Placement>                      items_;   // working list
		std::map<std::string, SetData>              sets_;    // saved sets by name
		std::set<std::string>                       broken_;  // sets whose file is there but cannot be read: never written, their objects stay theirs
		std::string                                 current_;  // project in use
		std::set<std::string>                       placedRules_;  // working rules about placed objects; they go with the object
		struct Fresh
		{
			std::string                           id;
			std::chrono::steady_clock::time_point next, until;
			bool                                  once{ false };  // applied already, a second time follows
		};
		std::vector<Fresh>                          fresh_;  // main thread
		std::atomic<bool>                           hasFresh_{ false };
		std::map<std::string, std::string>          ruleOwner_;  // rule id -> project
		std::set<std::string>                       exportedNow_;  // in this session: the game still has the older version
		std::map<std::string, std::string>          claims_;   // normalized spec of a changed existing object -> project, until saved
		std::map<std::string, std::string>          claimFor_;  // the same, asked for before the change is made
		mutable std::map<std::string, std::string>  stamps_;  // of the set files as last read or written
		std::unordered_map<std::string, RE::FormID> refOf_;   // id -> reference (created or the plugin's)
		struct Spot  // where a reference of ours stands: created ids are reused, so it must be recognised
		{
			RE::FormID base{ 0 }, cell{ 0 }, world{ 0 };
			float      x{ 0.0f }, y{ 0.0f };
		};
		struct Leftover
		{
			std::string id;
			RE::FormID  ref{ 0 };
			Spot        spot;
		};
		std::unordered_map<std::string, Spot>       spots_;      // of the references in refOf_
		std::vector<Leftover>                       leftovers_;  // to be destroyed when their cell is attached
		std::vector<RE::FormID>                     recent_;  // base forms, newest first
		std::atomic<bool>                           suspended_{ false };
		std::atomic<bool>                           ready_{ false };
		bool                                        eventsInstalled_{ false };
		bool                                        loadFailed_{ false };  // keep references when a file could not be read
	};
}
