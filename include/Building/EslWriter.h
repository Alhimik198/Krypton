#pragma once

// Writes a light plugin (.esp with the light flag 0x200, no plugin slot) holding placed objects as REFR
// records, and changes of existing references (moved, scaled, turned off) as overrides of their records.
//
// The file has no master flag (0x1) on purpose. The cells it copies name lights, water and image
// spaces of ordinary .esp mods, which so become its masters; a master-flagged plugin makes the game
// load those right before it and changes their place in the load order. An ordinary light .esp can
// simply go to the end of the list.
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
		bool        disable{ false };  // deleted: initially disabled, sunk below the world, no enable parent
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
		std::string              fileName;   // "MyHouse.esp"
		std::filesystem::path    outPath;    // where to write it
		std::filesystem::path    dataDir;    // where the source plugins are read from
		std::vector<std::string> loadOrder;  // every loaded plugin, in order (sorts the masters)
		std::vector<CellEntry>   cells;
		std::vector<WorldEntry>  worlds;
		std::uint32_t            nextID{ 0x800 };
		bool                     dryRun{ false };  // only fill the report: nothing is written
		// An exterior cell by its key (winning plugin, name, grid position), for a changed reference whose
		// record turns out to sit in another cell than the game says. Empty function or result: the cell
		// is copied from the reference's own source plugin.
		std::function<std::optional<CellEntry>(const FormKey&)> describeCell;
		// The cell of a worldspace at a grid position, for an object moved across a cell border. Empty
		// function or result: the object stays in the cell it came from.
		std::function<std::optional<CellEntry>(const FormKey& a_world, std::int32_t a_x, std::int32_t a_y)> cellAt;
	};

	struct Report
	{
		bool                     deferred{ false };  // waits as .pending (see Write)
		std::vector<std::string> masters;
		std::vector<std::string> sources;  // plugins whose version of a cell, worldspace or object was copied
	};

	// Returns an error text (English) or empty on success.
	// A file in use cannot be replaced: the plugin is then written next to it as <name>.esp.pending
	// and the report says deferred (ApplyPendingPlugins() puts it in place at the next game start).
	inline constexpr const wchar_t* kPendingExt = L".pending";
	std::string Write(const Job& a_job, Report* a_report = nullptr);

	// The plugins of a_needed that stand after a_plugin in a_loadOrder, in load order. Such a master is
	// not loaded in time, and such a mod's version of a record wins over the plugin's.
	std::vector<std::string> LoadedAfter(const std::vector<std::string>& a_loadOrder, const std::string& a_plugin,
		const std::vector<std::string>& a_needed);

	// True when the plugin file at a_path names Krypton as its author.
	bool WrittenByKrypton(const std::filesystem::path& a_path);
}
