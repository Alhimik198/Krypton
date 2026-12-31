#pragma once

#include <nlohmann/json_fwd.hpp>

// Rules in projects: light, VFX, material (and texture), shader, sound, swapped models, items (stats, new items,
// loot: Items/ItemForge.h) and swapped objects (Base Object Swapper).
//
// The rules a player works on stay in Krypton's common files; a project only knows which of them are its own
// (PlacementStore). The export writes their content into the mod, SKSE\Plugins\Krypton\Projects\<project>.json. The
// files of all mods that are on form a second layer in the engines: for one scope and key there is one rule, the
// working one if it exists, so a rule never applies twice.
//
// A rule is named by "<kind>|<scope>|<key>", e.g. "light|ref|0x1a2b~skyrim.esm". Main thread.

namespace Krypton::Building::ProjectRules
{
	// An engine saved or removed a working rule. Any thread that saves rules.
	void Changed(const char* a_kind, int a_scope, std::string_view a_key, bool a_gone);  // a_scope: Runtime::EffectScope
	void ChangedId(const std::string& a_id, bool a_gone);
	std::string SwapId(std::string_view a_section, std::string_view a_lhs);  // of a line in Krypton's BOS file
	// No Changed() while it lives: rules are moved about, not made.
	class Quiet
	{
	public:
		Quiet();
		~Quiet();
	};

	std::string                   IdOf(const nlohmann::json& a_rule);  // empty: not a rule
	std::string                   PlacedOf(const std::string& a_id);   // the placement a rule is about, or empty
	nlohmann::json                WithKey(nlohmann::json a_rule, const std::string& a_key);
	// A rule about new items or for them, with the plugin of the exported mod in place of Krypton_Items.esl.
	bool                          AboutNewItem(const std::string& a_rule);
	nlohmann::json                ForPlugin(const nlohmann::json& a_rule, const std::string& a_plugin);
	std::vector<std::string>      Working();                          // ids of all rules in the common files
	std::optional<nlohmann::json> Read(const std::string& a_id);      // from the common files
	bool                          Put(const nlohmann::json& a_rule, std::string& a_error);  // into them
	bool                          Drop(const std::string& a_id);                            // out of them

	// Shows what applies now on every loaded object these rules are about, also after they are gone.
	void ShowNow(const std::vector<std::string>& a_ids);

	std::filesystem::path FileIn(const std::filesystem::path& a_mod, const std::string& a_project);
	bool                  IsOurs(const std::filesystem::path& a_mod, const std::string& a_project);
	// Writes the rules of a project (and the models they need) into the mod; without rules the file goes.
	std::string Write(const std::filesystem::path& a_mod, const std::string& a_project, const std::vector<nlohmann::json>& a_rules, std::size_t& a_models);

	void        LoadMods();                              // kDataLoaded, after the engines
	bool        Present(const std::string& a_project);   // its file was among them
	std::string FromMod(const std::string& a_id);        // the project whose file has this rule, or empty

	// Two mods change the same thing in one way: the first is used. Any thread.
	struct Conflict
	{
		std::string kind;  // "light", "vfx"...
		std::string name;
		std::string used;  // projects
		std::string ignored;
	};
	std::vector<Conflict> Conflicts();
	void                  SetEditConflicts(std::vector<Conflict> a_list);  // the same for moved and deleted objects

	std::size_t ModCount(std::string_view a_kind);                              // rules of the second layer
}
