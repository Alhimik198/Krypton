#pragma once

// Item editing: stats of existing items, new items cloned from a template, and where items show up
// (leveled lists, containers, merchants, NPC inventories) plus their forge / temper recipes.
//
// Everything is kept as rules in SKSE\Plugins\Krypton\Krypton_Items.json and applied to the game's
// forms at kDataLoaded, so no plugin record is overwritten and nothing conflicts with the load order.
//
// A rule has an id like the other rules of projects (Building/ProjectRules.h): "item|base|<item>#<stat>"
// (or #name), "clone|base|<new item>", "loot|base|<item>><place>@<level>x<count>". There are three layers:
//   live   what the player works on now, saved or not; wins over
//   mod    the rules of exported projects whose mods are on;
//   held   clones of projects that are switched off or live in their mod: their forms are still made, so that
//          the ones in saves survive, but nothing in the world has them.
//
// Clones are real forms with FormIDs inside Krypton_Items.esl: an empty light plugin Krypton writes
// once and the user enables. The forms are created again from the rules on every launch (before any
// save is loaded), so items in inventories and containers survive saving and loading. Without the
// plugin enabled no clone can be made.
//
// Mutating calls queue their work on the game's main thread; readers may run on the render thread.

namespace Krypton::Items
{
	inline constexpr std::string_view kPlaceholderName = "Krypton_Items.esl";

	enum class Field : std::uint8_t
	{
		Weight,
		Value,
		Damage,       // weapon base damage
		Speed,        // weapon
		Reach,        // weapon
		Stagger,      // weapon
		CritDamage,   // weapon
		CritMult,     // weapon (percent multiplier)
		MinRange,     // ranged weapon
		MaxRange,     // ranged weapon
		ArmorRating,  // armor (as shown in game)
		AmmoDamage,   // arrows / bolts
		kCount
	};

	struct FieldInfo
	{
		Field       field;
		const char* key;      // json key
		const char* label;    // English; pass through Tr()
		const char* tooltip;  // English; pass through Tr()
		bool        integer;
		double      min;
		double      max;
	};

	std::span<const FieldInfo> Fields();
	const FieldInfo&           Info(Field a_field);

	// Item types Krypton edits and clones.
	std::span<const RE::FormType> ItemTypes();
	bool IsEditableItem(const RE::TESForm* a_form);

	bool                  Supports(const RE::TESForm* a_form, Field a_field);
	std::optional<double> Read(const RE::TESForm* a_form, Field a_field);

	// Where an item can be added.
	enum class TargetKind : std::uint8_t
	{
		LeveledList,
		Container,
		NPC
	};

	struct Distribution
	{
		std::string   item;    // form spec
		std::string   target;  // form spec (LVLI, CONT or NPC_)
		std::uint16_t level{ 1 };
		std::uint16_t count{ 1 };
	};

	struct CloneInfo
	{
		RE::FormID  formID{ 0 };
		RE::FormID  templateID{ 0 };
		std::string editorID;
		bool        sameLists{ true };   // also appears wherever the template appears
		bool        recipes{ true };     // copies of the template's forge / temper recipes
		std::size_t recipeCount{ 0 };
		bool        fromMod{ false };    // of an exported project: not to be changed here
	};

	// One place an item appears (read from the game, not only Krypton's rules).
	struct Appearance
	{
		RE::FormID    target{ 0 };
		TargetKind    kind{ TargetKind::LeveledList };
		std::uint16_t level{ 0 };
		std::uint16_t count{ 0 };
		bool          krypton{ false };    // added by a Krypton rule
		bool          inherited{ false };  // added because the clone's template is there
		std::string   rule;                // id of the player's own rule behind it, else empty
	};

	struct RecipeView
	{
		RE::FormID                                    formID{ 0 };
		std::string                                   bench;  // bench keyword EditorID
		std::uint16_t                                 made{ 1 };
		std::vector<std::pair<RE::FormID, std::int32_t>> needs;
		bool                                          krypton{ false };
	};

	class ItemForge
	{
	public:
		static ItemForge* GetSingleton();

		void LoadRules();  // main thread, before the projects are read
		void SetModRules(const std::vector<std::string>& a_rules);  // JSON texts, before OnDataLoaded()
		// Main thread, once: applies the rules.
		void OnDataLoaded();

		// ---- Rules, for projects ---- (main thread; what is saved, not what is only tried)
		static bool                IsKind(std::string_view a_kind);  // "item", "clone", "loot"
		std::vector<std::string>   SavedRules() const;               // ids
		std::optional<std::string> ReadRule(const std::string& a_id) const;  // JSON text
		bool                       PutRule(const std::string& a_json, std::string& a_err);
		bool                       DropRule(const std::string& a_id, std::string& a_err);
		// The clone a rule about an item is about ("clone|base|..."), or empty.
		static std::string         CloneOf(const std::string& a_id);
		// Writes an empty light plugin, the home of FormIDs of new items. One of Krypton's that is there stays.
		static std::string         WriteEmptyPlugin(const std::filesystem::path& a_path);

		bool PlaceholderLoaded() const { return placeholderBase_ != 0; }
		// Writes the empty Krypton_Items.esl (once). Returns the path it went to, empty on failure.
		std::filesystem::path CreatePlaceholder(std::string& a_err);
		bool                  PlaceholderFileExists() const;

		// ---- Stats ---- (queued to the main thread)
		void SetField(RE::FormID a_form, Field a_field, double a_value);
		void SetName(RE::FormID a_form, std::string a_name);
		void ResetField(RE::FormID a_form, Field a_field);
		void ResetName(RE::FormID a_form);
		void ResetAll(RE::FormID a_form);

		std::optional<double>      Original(RE::FormID a_form, Field a_field) const;
		std::optional<std::string> OriginalName(RE::FormID a_form) const;
		bool                       IsEdited(RE::FormID a_form, Field a_field) const;
		bool                       IsNameEdited(RE::FormID a_form) const;
		std::size_t                EditCount(RE::FormID a_form) const;  // fields + name
		std::vector<RE::FormID>    EditedForms() const;

		// ---- Clones ----
		// Main thread. Returns the new form or 0 (a_err says why).
		RE::FormID Clone(RE::FormID a_template, const std::string& a_editorID, const std::string& a_name,
			bool a_sameLists, bool a_recipes, std::string& a_err);
		void                   DeleteClone(RE::FormID a_clone);  // queued
		void                   SetCloneOptions(RE::FormID a_clone, bool a_sameLists, bool a_recipes);  // queued
		bool                   IsClone(RE::FormID a_form) const;
		bool                   IsGoneClone(RE::FormID a_form) const;  // made in this session, in use no more
		std::optional<CloneInfo> GetClone(RE::FormID a_form) const;
		std::vector<CloneInfo> Clones() const;
		std::size_t            FreeCloneSlots() const;
		bool                   EditorIDTaken(std::string_view a_editorID) const;

		// ---- Distribution ----
		void                      AddDistribution(Distribution a_rule);  // queued
		void                      RemoveDistribution(const std::string& a_rule);  // queued
		std::vector<Appearance>   Appearances(RE::FormID a_item) const;  // reads game data
		std::vector<RecipeView>   Recipes(RE::FormID a_item) const;

		// ---- Persistence ----
		bool        Dirty() const { return dirty_.load(); }
		bool        Save(std::string& a_err, std::string* a_note = nullptr);  // a_note: what stays in another project (translated)
		void        Discard();  // queued: back to what is saved
		void        Reload();   // main thread: the file was replaced (a backup)
		std::uint32_t ListRevision() const { return listRevision_.load(); }  // changes with clones and loot
		std::string SpecOf(const RE::TESForm* a_form) const;
		RE::FormID  Resolve(std::string_view a_spec) const;

	private:
		ItemForge() = default;

		struct Edit
		{
			std::map<Field, double>    values;
			std::optional<std::string> name;
		};
		struct CloneRule;
		struct Loot;
		struct Codec;  // rules from and to JSON
		using Rules = std::map<std::string, std::string>;  // id -> JSON text

		struct Delta  // one rule before and after a change; empty: no rule
		{
			std::string   id, before, after;
			std::uint32_t stamp{ 0 };
		};
		struct Made  // a form Krypton created for a clone
		{
			std::string key;
			RE::FormID  templateID{ 0 };
			std::vector<std::pair<RE::BGSConstructibleObject*, RE::BGSConstructibleObject*>> recipes;  // of the template, of the clone
		};
		struct Added  // one entry Krypton put into a list or container (to take it out again)
		{
			RE::FormID    target{ 0 };
			RE::FormID    item{ 0 };
			std::uint16_t level{ 0 };
			std::uint16_t count{ 0 };
			std::string   rule;  // of the player; empty: from a mod or next to a clone's template
			bool          inherited{ false };
		};

		// Main thread: puts new texts into the live rules, applies them and records an undo step.
		void        Change(std::string a_label, std::string a_mergeKey, const Rules& a_new);
		std::string Replay(const std::vector<Delta>& a_deltas, bool a_undo);
		void        EditItem(RE::FormID a_form, std::string a_merge, const std::function<bool(RE::TESForm*, Edit&)>& a_change);
		void        Applied(const std::vector<std::string>& a_ids);  // after live_ has changed
		void        QueueSync();
		void        Sync();  // main thread: makes the game's forms equal the rules
		void        SyncItemsLocked();
		bool        WriteFileLocked(const Rules& a_rules, std::string& a_err) const;
		void        SetDirtyLocked() { dirty_ = live_ != saved_; }

		static std::string Find(const Rules& a_rules, const std::string& a_id);
		std::string        LabelOf(RE::FormID a_form) const;
		void          CaptureOriginalLocked(RE::TESForm* a_form);
		RE::TESForm*  CreateCloneForm(RE::TESForm* a_template, RE::FormID a_id);
		RE::TESForm*  CreateRecipeCopy(RE::BGSConstructibleObject* a_src, RE::TESForm* a_made, RE::FormID a_id);
		Made*         EnsureCloneLocked(const CloneRule& a_rule);
		std::vector<RE::BGSConstructibleObject*> RecipesOfLocked(const RE::TESForm* a_item) const;  // without Krypton's copies
		void          RemoveAddedLocked();
		bool          AddEntryLocked(RE::TESForm* a_target, RE::TESBoundObject* a_item, std::uint16_t a_level, std::uint16_t a_count, std::string a_rule, bool a_inherited);
		std::uint32_t NextLocalLocked(std::set<std::uint32_t>& a_taken) const;
		std::set<std::uint32_t> TakenLocalsLocked() const;

		mutable std::recursive_mutex m_;
		Rules                        saved_, live_, mod_, held_;
		std::map<std::string, std::uint32_t> stamps_;  // ids changed past the undo journal
		std::map<RE::FormID, Edit>   edits_;           // as applied, all layers
		std::map<RE::FormID, std::map<Field, double>> origValues_;
		std::map<RE::FormID, std::string>             origNames_;
		std::map<RE::FormID, Made>   made_;
		std::set<RE::FormID>         madeRecipes_;
		std::vector<CloneInfo>       clones_;  // in use
		std::vector<Added>           added_;
		std::uint32_t                placeholderBase_{ 0 };  // 0xFExxx000
		std::uint32_t                nextLocal_{ 0x800 };    // numbers are not given twice while there are fresh ones
		std::atomic<std::uint32_t>   listRevision_{ 0 };
		std::atomic<bool>            dirty_{ false };
		std::atomic<bool>            syncQueued_{ false };
		bool                         loaded_{ false };
	};
}
