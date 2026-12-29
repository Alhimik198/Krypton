#pragma once

namespace Krypton::MO2
{
	// One loose copy of an asset in a mod folder (or the overwrite folder).
	struct LooseFile
	{
		std::string           modName;
		std::filesystem::path realPath;  // absolute path on disk
		int                   priority{ 0 };
		std::uint32_t         fileSize{ 0 };
	};

	// In-memory index of the loose asset files of every enabled MO2 mod folder, so "which mods have
	// this file" and "does it exist" are hash lookups instead of probing ~1400 folders on disk.
	// Built on a worker thread after ModIndex resolves the layout; until it is ready, callers fall
	// back to their slow path (IsReady() == false). Only the asset roots in kRoots are walked.
	class LooseIndex
	{
	public:
		static LooseIndex* GetSingleton();

		struct Root
		{
			std::string           modName;
			std::filesystem::path path;
			int                   priority{ 0 };
		};

		// Replaces the index in the background. a_roots in any order; a higher priority wins.
		// A rebuild started later supersedes one still running.
		void RebuildAsync(std::vector<Root> a_roots);

		bool IsReady() const { return ready_.load(std::memory_order_acquire); }

		// a_relativePath like "textures\\x\\y.dds" (any case, either slash). Any thread.
		bool                   Contains(std::string_view a_relativePath) const;
		std::vector<LooseFile> Find(std::string_view a_relativePath) const;  // winner first

		// Winning files below one root of kRoots with this extension: path inside the root, mod. Any thread.
		std::vector<std::pair<std::string, std::string>> List(std::string_view a_root, std::string_view a_ext) const;

		std::size_t FileCount() const;

		// Lower-case, backslashes, no leading separator or "data\\" prefix.
		static std::string NormalizeKey(std::string_view a_path);

	private:
		LooseIndex() = default;

		struct Hit
		{
			std::int32_t  root{ -1 };  // index into roots_
			std::uint32_t size{ 0 };
			std::int32_t  next{ -1 };  // next (lower priority) hit for the same path in pool_
		};

		mutable std::shared_mutex                      mutex_;
		std::atomic<bool>                              ready_{ false };
		std::atomic<std::uint32_t>                     generation_{ 0 };
		std::vector<Root>                              roots_;
		std::vector<Hit>                               pool_;
		std::unordered_map<std::string, std::uint32_t> headByPath_;
	};
}
