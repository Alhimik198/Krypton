#pragma once

#include "Assets/BsaIndex.h"

namespace Krypton::MO2
{
	// One mod folder of the build, in MO2 overwrite order.
	struct ModEntry
	{
		std::string           name;        // Folder name inside mod_directory
		std::filesystem::path path;        // Real absolute path of the mod folder
		int                   priority{ 0 };  // 0 = lowest (vanilla), higher = overwrites
		bool                  enabled{ true };
	};

	// A concrete asset file found in a mod folder or inside a mounted BSA archive.
	struct AssetProvider
	{
		std::string           modName;      // "Stock Game" for base game files
		std::filesystem::path realPath;     // Absolute path on disk (loose file or .bsa archive)
		int                   priority{ 0 };
		bool                  isWinner{ false };  // Highest priority -> what the game currently sees
		std::uintmax_t        fileSize{ 0 };

		bool                    isFromBsa{ false };
		std::string             bsaName;
		int                     bsaRank{ 0 };
		Assets::BsaFileLocation bsaLocation{};
	};

	enum class Source
	{
		NotResolved,
		ConfigIni,       // Data\SKSE\Plugins\Krypton.ini [MO2]
		Bridge,          // APIMoonSugar HTTP bridge (MO2 running)
		AutoDetected     // Walked up from module / game path
	};

	const char* SourceToString(Source a_src);

	// Static view of the MO2 build layout. Resolution order:
	//   1. Krypton.ini [MO2] overrides
	//   2. APIMoonSugar bridge (127.0.0.1:19000) when MO2 is running
	//   3. Auto-detection from the loaded module / game directory
	// Asset lookup is on-demand (probe each mod folder) so no multi-GB upfront scan happens.
	class ModIndex
	{
	public:
		static ModIndex* GetSingleton();

		void Initialize();
		bool IsReady() const { return ready_; }

		Source                       GetSource() const { return source_; }
		const std::filesystem::path& GetModsDir() const { return modsDir_; }
		// The mods and Overwrite folders alone, without reading any mod: for the plugin load, before Initialize().
		static std::pair<std::filesystem::path, std::filesystem::path> PeekFolders();
		const std::filesystem::path& GetProfileDir() const { return profileDir_; }
		const std::filesystem::path& GetOverwriteDir() const { return overwriteDir_; }
		const std::filesystem::path& GetGameDir() const { return gameDir_; }
		std::string                  GetProfileName() const { return profileName_; }
		std::size_t                  GetModCount() const { return mods_.size(); }
		std::size_t                  GetEnabledModCount() const;

		// Every mod folder providing a_relativePath ("meshes\\plants\\tree.nif"),
		// sorted highest priority first. Entry 0 is what the VFS currently serves.
		std::vector<AssetProvider> FindProviders(std::string_view a_relativePath) const;

		const std::vector<ModEntry>& GetMods() const { return mods_; }

	private:
		ModIndex() = default;

		bool LoadFromConfigIni();
		bool LoadFromBridge();
		bool AutoDetect();
		bool LoadModOrganizerIni(const std::filesystem::path& a_iniPath);
		void ResolveProfile();
		void LoadModList();

		bool                  ready_{ false };
		Source                source_{ Source::NotResolved };
		std::filesystem::path moIniPath_;
		std::filesystem::path modsDir_;
		std::filesystem::path profilesRoot_;
		std::filesystem::path profileDir_;
		std::filesystem::path overwriteDir_;
		std::filesystem::path gameDir_;
		std::string           profileName_;
		std::vector<ModEntry> mods_;

		// One lookup probes every enabled mod folder (~1400 file checks, ~30 ms),
		// so results are remembered for the session; cleared on re-initialisation.
		mutable std::mutex                                                  cacheMutex_;
		mutable std::unordered_map<std::string, std::vector<AssetProvider>> cache_;
	};
}
