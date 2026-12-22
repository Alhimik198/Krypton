#pragma once

// Item editing: stats of existing items, new items cloned from a template, and where items show up
// (leveled lists, containers, merchants, NPC inventories) plus their forge / temper recipes.
//
// Everything is kept as rules in SKSE\Plugins\Krypton\Krypton_Items.json and applied to the game's
// forms at kDataLoaded, so no plugin record is overwritten and nothing conflicts with the load order.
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
		int           ruleIndex{ -1 };     // into Distributions() when krypton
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

		// Main thread, once: reads the rules and applies them.
		void OnDataLoaded();

		bool PlaceholderLoaded() const { return placeholderIndex_ != 0xFFFF; }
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
		std::optional<CloneInfo> GetClone(RE::FormID a_form) const;
		std::vector<CloneInfo> Clones() const;
		std::size_t            FreeCloneSlots() const;
		bool                   EditorIDTaken(std::string_view a_editorID) const;

		// ---- Distribution ----
		void                      AddDistribution(Distribution a_rule);  // queued
		void                      RemoveDistribution(std::size_t a_index);  // queued
		std::vector<Distribution> Distributions() const;
		std::vector<Appearance>   Appearances(RE::FormID a_item) const;  // reads game data
		std::vector<RecipeView>   Recipes(RE::FormID a_item) const;

		// ---- Persistence ----
		bool        Dirty() const { return dirty_.load(); }
		bool        Save(std::string& a_err);
		void        Discard();  // queued: reloads the file and applies it
		std::string SpecOf(const RE::TESForm* a_form) const;
		RE::FormID  Resolve(std::string_view a_spec) const;

	private:
		ItemForge() = default;

		struct Edit
		{
			std::map<Field, double>    values;
			std::optional<std::string> name;
		};

		struct Clone_
		{
			std::uint32_t              local{ 0 };
			std::string                templateSpec;
			std::string                editorID;
			bool                       sameLists{ true };
			bool                       recipes{ true };
			std::vector<std::uint32_t> recipeLocals;  // persistent ids of the copied recipes
			bool                       deleted{ false };
			RE::FormID                 formID{ 0 };   // runtime
			RE::FormID                 templateID{ 0 };
			std::vector<RE::FormID>    recipeIDs;     // runtime
		};

		struct Added  // one entry Krypton put into a list or container (to take it out again)
		{
			RE::FormID    target{ 0 };
			RE::FormID    item{ 0 };
			std::uint16_t level{ 0 };
			std::uint16_t count{ 0 };
		};

		void LoadFile();
		void ApplyAll();         // main thread
		void UnapplyAll();       // main thread
		void ApplyEditLocked(RE::FormID a_form, const Edit& a_edit);
		void CaptureOriginalLocked(RE::TESForm* a_form);
		RE::TESForm* CreateCloneForm(RE::TESForm* a_template, RE::FormID a_id);
		RE::TESForm* CreateRecipeCopy(RE::BGSConstructibleObject* a_src, RE::TESForm* a_made, RE::FormID a_id);
		void ApplyCloneLocked(Clone_& a_clone);
		void ApplyDistributionsLocked();
		void RemoveAddedLocked();
		bool AddEntryLocked(RE::TESForm* a_target, RE::TESBoundObject* a_item, std::uint16_t a_level, std::uint16_t a_count);
		std::uint32_t NextLocalLocked() const;
		RE::FormID    IdFor(std::uint32_t a_local) const;

		mutable std::recursive_mutex m_;
		std::map<RE::FormID, Edit>   edits_;
		std::vector<std::string>     heldEdits_;  // json of edits for forms not loaded now
		std::map<RE::FormID, std::map<Field, double>> origValues_;
		std::map<RE::FormID, std::string>             origNames_;
		std::vector<Clone_>          clones_;
		std::vector<Distribution>    dist_;
		std::vector<Added>           added_;
		std::uint16_t                placeholderIndex_{ 0xFFFF };
		std::atomic<bool>            dirty_{ false };
		bool                         loaded_{ false };
	};
}
