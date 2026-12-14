#pragma once

namespace Krypton::Assets
{
	struct BsaArchiveInfo
	{
		std::string           archiveName;
		std::filesystem::path archivePath;
		std::string           ownerMod;
		std::string           sourceReason;   // e.g. "INI sResourceArchiveList", "Plugin: Foo.esp"
		int                   modPriority{ 0 };
		int                   archiveRank{ 0 };
		std::uint32_t         version{ 0 };
		std::uint32_t         archiveFlags{ 0 };
		std::uint32_t         fileFlags{ 0 };
		std::uint32_t         totalFiles{ 0 };
		std::size_t           indexedNifs{ 0 };
	};

	struct BsaFileLocation
	{
		std::uint32_t         archiveIndex{ 0 };
		std::string           archiveName;
		std::filesystem::path archivePath;
		std::string           ownerMod;
		int                   modPriority{ 0 };
		int                   archiveRank{ 0 };
		std::uint32_t         version{ 0 };
		std::uint32_t         archiveFlags{ 0 };
		std::uint32_t         rawSize{ 0 };
		std::uint64_t         dataOffset{ 0 };
		std::uint64_t         fileSize{ 0 };  // Raw stored record byte size in the archive
	};

	// Lightweight read-only index of `meshes\*.nif` entries inside active SSE/LE BSA archives.
	// Built once during ModIndex::Initialize / Reload and queried by ModIndex::FindProviders.
	class BsaIndex
	{
	public:
		static BsaIndex* GetSingleton();

		struct BuildSource
		{
			std::string           modName;
			std::filesystem::path dataRoot;
			int                   priority{ 0 };
			std::filesystem::path expectedRealPrefix;  // Optional: filter USVFS leaks out of Stock Game\Data
		};

		void Build(const std::vector<BuildSource>& a_vfsSources);
		void Clear();

		// Look up every indexed BSA containing `a_relativeAssetPath` (e.g. "meshes\\clutter\\foo.nif").
		// Returned entries are sorted highest archiveRank first.
		std::vector<BsaFileLocation> FindProviders(std::string_view a_relativeAssetPath) const;

		// Searches indexed BSA paths by substring (case-insensitive) and returns
		// (modelPathWithoutMeshesPrefix, winningArchiveNameOrMod).
		std::vector<std::pair<std::string, std::string>> SearchPaths(
			std::string_view a_filter,
			std::size_t      a_maxResults = 200) const;

		// Every file under a_root (e.g. "textures") with extension a_ext (e.g. ".dds") in the mounted
		// archives, as (pathWithoutRootPrefix, winning archive label). Reads the archives' name tables
		// again (not kept in memory): call from a worker thread.
		std::vector<std::pair<std::string, std::string>> ListArchiveFiles(std::string_view a_root, std::string_view a_ext) const;

		// Every indexed NIF as (pathWithoutMeshesPrefix, winning archive label). Any thread.
		std::vector<std::pair<std::string, std::string>> ListAllPaths() const;

		// Point-extract a single NIF from its BSA into `a_destPath` atomically.
		static bool ExtractToFile(
			const BsaFileLocation&       a_loc,
			const std::filesystem::path& a_destPath,
			std::string&                 a_outError);

		bool                         IsReady() const;
		std::size_t                  GetArchiveCount() const;
		std::size_t                  GetIndexedNifCount() const;
		std::size_t                  GetUniqueNifCount() const;
		std::size_t                  GetConflictNifCount() const;
		std::vector<BsaArchiveInfo>  GetArchives() const;

		static std::string NormalizeAssetPath(std::string_view a_path);

	private:
		BsaIndex() = default;

		struct CompactEntry
		{
			std::uint32_t archiveIndex{ 0 };
			std::uint32_t rawSize{ 0 };
			std::uint64_t dataOffset{ 0 };
		};

		bool ParseArchiveNifs(
			std::uint32_t                                                    a_archiveIndex,
			BsaArchiveInfo&                                                  a_info,
			std::unordered_map<std::string, std::vector<CompactEntry>>&      a_outMap);

		// Reads the name tables of one archive; a_onEntry(fullPath, rawSize, offset) for every file
		// under a_root with extension a_ext.
		static bool ParseArchiveFiles(
			BsaArchiveInfo&                                                        a_info,
			std::string_view                                                       a_root,
			std::string_view                                                       a_ext,
			const std::function<void(std::string&&, std::uint32_t, std::uint32_t)>& a_onEntry);

		mutable std::shared_mutex                                   mutex_;
		bool                                                        ready_{ false };
		std::vector<BsaArchiveInfo>                                 archives_;
		std::unordered_map<std::string, std::vector<CompactEntry>>  entriesByPath_;
		std::size_t                                                 totalIndexedNifs_{ 0 };
		std::size_t                                                 conflictNifCount_{ 0 };
	};
}
