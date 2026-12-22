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
		std::vector<WorldEdit> Collect(const std::vector<WorldEdit>& a_previous, std::size_t& a_skipped);

		nlohmann::json           ToJson(const WorldEdit& a_e);
		std::optional<WorldEdit> FromJson(const nlohmann::json& a_j);
	}
}
