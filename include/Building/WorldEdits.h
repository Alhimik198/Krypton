#pragma once

#include "Building/EslWriter.h"

#include <nlohmann/json_fwd.hpp>

// Changes Krypton made to objects that come from plugins (moved / turned / scaled with the Position
// tab, removed with "Delete object"), so an ESL set can carry them as overrides of those references.
// Krypton keeps applying them itself at runtime; the ESL makes them part of the load order.
//
// A reference whose cell is not loaded is not in memory: what the ESL needs about it (the plugin that
// wins it, its cell) is read while it is loaded and kept in the set file for later saves.

namespace Krypton::Building
{
	struct WorldEdit
	{
		std::string  refSpec;  // "0x123~Skyrim.esm"
		std::string  label;
		bool         moved{ false };
		bool         disable{ false };
		RE::NiPoint3 pos{};
		RE::NiPoint3 rotDeg{};
		float        scale{ 1.0f };
		bool         staticLock{ false };  // no plugin holds these two: Krypton does it, as long as the project is there
		bool         noCollision{ false };

		std::string source;     // plugin whose version of the reference wins
		std::string name;       // map marker name, if any
		std::string cellSpec;   // the cell the record sits in
		std::string worldSpec;  // exterior only
		bool        persistentCell{ false };
	};

	namespace FormKeys
	{
		std::optional<Esl::FormKey> KeyOf(const RE::TESForm* a_form);  // defining plugin + object id
		std::optional<Esl::FormKey> FromSpec(std::string_view a_spec);  // "0x123~Plugin.esp"
		std::string                 Winner(const RE::TESForm* a_form);  // plugin whose version wins
		std::vector<std::string>    Others(const RE::TESForm* a_form);  // the other plugins holding it, last loaded first
		std::string                 NameOf(const RE::TESForm* a_form);

		// The plugins to copy a form from for the set a_set, best first: the winner, then the others.
		// Without the set's own plugin: it loads last and wins what it carries, and copying from itself
		// would keep old versions of the other mods' records for ever.
		std::vector<std::string> Sources(const RE::TESForm* a_form, const std::string& a_set);
	}

	namespace WorldEdits
	{
		struct Counts
		{
			std::size_t moved{ 0 };
			std::size_t hidden{ 0 };
			std::size_t Total() const { return moved + hidden; }
		};
		Counts Count();  // any thread (re-read every few seconds)

		// Main thread. a_previous: what a set already holds (used for references not loaded now).
		// a_wanted (optional): only the changes it says yes to, by normalized spec. a_left (optional): the skipped ones.
		std::vector<WorldEdit> Collect(const std::vector<WorldEdit>& a_previous, std::size_t& a_skipped,
			const std::function<bool(const std::string&)>& a_wanted = {}, std::vector<WorldEdit>* a_left = nullptr);

		// Main thread. Edits whose source is the set's own plugin get the next one that holds the object.
		void AvoidOwnSource(std::vector<WorldEdit>& a_edits, const std::string& a_set);

		nlohmann::json           ToJson(const WorldEdit& a_e);
		bool                     Same(const std::vector<WorldEdit>& a, const std::vector<WorldEdit>& b);
		std::optional<WorldEdit> FromJson(const nlohmann::json& a_j, bool a_loose = false);  // loose: without source and cell too
	}
}
