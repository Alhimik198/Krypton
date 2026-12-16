#pragma once

// "Which runtime-distribution mods touch this object": SPID, KID, FLM, CID, SkyPatcher and the JSON
// frameworks (InventoryInjector, LightPlacer, SoundDistributor). Each framework is a RuleSource that
// parses its config files once (worker thread) and matches a TargetContext (main thread). A new
// framework is one RuleSource in src/Frameworks/Sources and one line in FrameworkRules.cpp.

namespace Krypton::Frameworks
{
	// One rule that applies (or may apply) to the selected object.
	struct RuleHit
	{
		const char* framework{ "" };  // "SPID", "KID", ...
		std::string file;             // config file, relative to its framework folder
		std::string action;           // what the rule does ("Keyword += ...")
		std::string reason;           // why it matches this object
		std::string details;          // chance, count, level range...
		bool        applied{ false };  // the result is visibly present on the object
	};

	// Everything the matchers look at, gathered once per object (main thread).
	struct TargetContext
	{
		RE::FormID   refFormID{ 0 };
		RE::FormID   baseFormID{ 0 };
		RE::FormType primaryType{ RE::FormType::None };
		std::string  displayNameLower;
		std::string  baseEdidLower;
		std::string  refEdidLower;
		std::string  basePluginLower;
		std::string  refPluginLower;
		std::string  modelPathLower;
		std::string  armorTypeLower;  // "light", "heavy", "clothing"

		std::vector<std::string>        keywordEdidsLower;
		std::unordered_set<std::string> keywordSetLower;
		std::unordered_set<RE::FormID>  keywordIDs;
		std::unordered_set<RE::FormID>  appliedDistributedIDs;  // spells, perks, outfit... on the actor

		RE::FormID  parentCellFormID{ 0 };
		RE::FormID  locationFormID{ 0 };

		bool        isActor{ false };
		int         actorLevel{ 0 };
		bool        isFemale{ false };
		bool        isUnique{ false };
		bool        isChild{ false };
		bool        isSummonable{ false };
		bool        isTeammate{ false };
		bool        isDead{ false };
		RE::FormID  raceFormID{ 0 };
		std::string raceEdidLower;
		RE::FormID  classFormID{ 0 };
		std::string classEdidLower;
		RE::FormID  combatStyleFormID{ 0 };
		RE::FormID  voiceTypeFormID{ 0 };
		std::string voiceTypeEdidLower;
		RE::FormID  defaultOutfitFormID{ 0 };

		std::unordered_set<RE::FormID> factionIDs;
		std::vector<std::string>       factionEdidsLower;
	};

	class RuleSource
	{
	public:
		virtual ~RuleSource() = default;

		virtual const char* Name() const = 0;
		// Worker thread, once after kDataLoaded. a_dataDir is the game's Data folder.
		virtual void Load(const std::filesystem::path& a_dataDir) = 0;
		// Main thread. Appends hits until a_out holds a_maxHits.
		virtual void Match(const TargetContext& a_ctx, std::vector<RuleHit>& a_out, std::size_t a_maxHits) const = 0;

		virtual std::size_t FileCount() const = 0;
		virtual std::size_t RuleCount() const = 0;
	};
}
