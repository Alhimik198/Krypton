#pragma once

// Writes a light plugin (.esl) holding placed objects as REFR records, and changes of existing
// references (moved, scaled, turned off) as overrides of their records.
//
// A reference must sit in its cell's group, so the plugin also carries an override of each cell
// (and, outdoors, of its worldspace). Those overrides are copied from the plugin that currently
// wins the record, with their form ids rewritten for the new master list, so lighting, water and
// the rest of the cell stay as the load order has them.
//
// Pure file work: no game state is read here (the caller collects it on the main thread).

namespace Krypton::Building::Esl
{
	struct FormKey
	{
		std::string   file;      // defining plugin, e.g. "Skyrim.esm"
		std::uint32_t local{ 0 };  // object id inside it (24 bits; 12 for light plugins)
	};

	struct RefEntry
	{
		std::uint32_t id{ 0 };  // object id in the new plugin (0x800-0xFFF)
		FormKey       base;
		RE::NiPoint3  pos{};
		RE::NiPoint3  rotRad{};
		float         scale{ 1.0f };

		// Change of an existing reference instead of a new one: its record is copied from the plugin
		// that wins it (every field kept), then the pose and / or the "initially disabled" flag change.
		bool        isEdit{ false };
		FormKey     ref;
		std::string source;
		std::string name;              // map marker name in the game's language (localized sources)
		bool        keepPose{ false };  // leave position, rotation and scale as the source has them
		bool        disable{ false };
	};

	struct CellEntry
	{
		FormKey               cell;
		std::string           source;  // plugin whose version of the cell wins
		std::string           name;    // cell name in the game's language (for localized sources)
		bool                  interior{ true };
		FormKey               world;   // exterior only
		std::int32_t          x{ 0 };
		std::int32_t          y{ 0 };
		bool                  persistentCell{ false };  // the worldspace's persistent cell (not in the grid)
		std::vector<std::string> fallbacks;                     // tried in order when source does not hold the cell
		std::vector<RefEntry> refs;
	};

	struct WorldEntry
	{
		FormKey     world;
		std::string source;
		std::string name;
		std::vector<std::string> fallbacks;
	};

	struct Job
	{
		std::string              fileName;   // "MyHouse.esl"
		std::filesystem::path    outPath;    // where to write it
		std::filesystem::path    dataDir;    // where the source plugins are read from
		std::vector<std::string> loadOrder;  // every loaded plugin, in order (sorts the masters)
		std::vector<CellEntry>   cells;
		std::vector<WorldEntry>  worlds;
		std::uint32_t            nextID{ 0x800 };
		// An exterior cell by its key (winning plugin, name, grid position), for a changed reference whose
		// record turns out to sit in another cell than the game says. Empty function or result: the cell
		// is copied from the reference's own source plugin.
		std::function<std::optional<CellEntry>(const FormKey&)> describeCell;
	};

	// Returns an error text (English) or empty on success.
	// A file in use cannot be replaced: the plugin is then written next to it as <name>.esl.pending
	// and a_deferred set (ApplyPendingPlugins() puts it in place at the next game start).
	inline constexpr const wchar_t* kPendingExt = L".pending";
	std::string Write(const Job& a_job, bool* a_deferred = nullptr);
}
