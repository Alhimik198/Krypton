#include "Assets/BsaIndex.h"

#include "Utils/FormUtils.h"

#include <array>
#include <cstring>

#include <lz4.h>
#include <lz4frame.h>
#include <zlib.h>

namespace Krypton::Assets
{
	namespace
	{
		constexpr std::uint32_t kBsaMagic = 0x00415342u;        // "BSA\0"
		constexpr std::uint32_t kFlagDirectoryNames = 0x0001u;
		constexpr std::uint32_t kFlagFileNames = 0x0002u;
		constexpr std::uint32_t kFlagDefaultCompressed = 0x0004u;
		constexpr std::uint32_t kFlagEmbedFileNames = 0x0100u;
		constexpr std::uint32_t kRawSizeCompressToggle = 0x40000000u;
		constexpr std::uint32_t kRawSizeMask = 0x3FFFFFFFu;
		constexpr std::uint32_t kMaxExtractBytes = 256u * 1024u * 1024u;

		struct Lz4FrameContextGuard
		{
			LZ4F_dctx* ctx{ nullptr };
			~Lz4FrameContextGuard()
			{
				if (ctx) {
					LZ4F_freeDecompressionContext(ctx);
				}
			}
		};

#pragma pack(push, 1)
		struct BsaHeader
		{
			std::uint32_t magic;
			std::uint32_t version;
			std::uint32_t folderOffset;
			std::uint32_t archiveFlags;
			std::uint32_t folderCount;
			std::uint32_t fileCount;
			std::uint32_t totalFolderNameLength;
			std::uint32_t totalFileNameLength;
			std::uint32_t fileFlags;
		};

		struct BsaFolderRecordV104
		{
			std::uint64_t nameHash;
			std::uint32_t count;
			std::uint32_t offset;
		};

		struct BsaFolderRecordV105
		{
			std::uint64_t nameHash;
			std::uint32_t count;
			std::uint32_t pad;
			std::uint64_t offset;
		};

		struct BsaFileRecord
		{
			std::uint64_t nameHash;
			std::uint32_t rawSize;
			std::uint32_t offset;
		};
#pragma pack(pop)

		static_assert(sizeof(BsaHeader) == 36);
		static_assert(sizeof(BsaFolderRecordV104) == 16);
		static_assert(sizeof(BsaFolderRecordV105) == 24);
		static_assert(sizeof(BsaFileRecord) == 16);

		struct FolderWorkItem
		{
			std::uint32_t count{ 0 };
			std::uint64_t offset{ 0 };
		};

		bool IsValidNifHeader(const std::vector<std::uint8_t>& a_data)
		{
			if (a_data.size() < 24) {
				return false;
			}
			const std::string_view head(reinterpret_cast<const char*>(a_data.data()), std::min<std::size_t>(a_data.size(), 40));
			return head.starts_with("Gamebryo File Format") || head.starts_with("NetImmerse File Format");
		}

		void AppendCommaList(std::string_view a_csv, std::vector<std::string>& a_out)
		{
			for (auto& token : FormUtils::Split(a_csv, ",")) {
				auto lower = FormUtils::ToLower(FormUtils::Trim(token));
				if (!lower.empty()) {
					a_out.push_back(std::move(lower));
				}
			}
		}

		void CollectIniArchiveLists(std::vector<std::string>& a_outIniOrder)
		{
			if (auto* ini = RE::INISettingCollection::GetSingleton()) {
				if (auto* s1 = ini->GetSetting("sResourceArchiveList:Archive"); s1 && s1->GetType() == RE::Setting::Type::kString) {
					if (const char* v = s1->GetString()) {
						AppendCommaList(v, a_outIniOrder);
					}
				}
				if (auto* s2 = ini->GetSetting("sResourceArchiveList2:Archive"); s2 && s2->GetType() == RE::Setting::Type::kString) {
					if (const char* v = s2->GetString()) {
						AppendCommaList(v, a_outIniOrder);
					}
				}
			}
			logger::info("[BsaIndex] INI Archive lists returned {} entries from INISettingCollection.", a_outIniOrder.size());
		}

		struct CandidateArchive
		{
			std::string           lowerFilename;
			std::string           displayName;
			std::filesystem::path realPath;
			std::string           ownerMod;
			int                   modPriority{ 0 };
		};

		std::optional<std::filesystem::path> ResolveFinalPath(const std::filesystem::path& a_path)
		{
			HANDLE h = ::CreateFileW(
				a_path.c_str(),
				0,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
				nullptr,
				OPEN_EXISTING,
				FILE_FLAG_BACKUP_SEMANTICS,
				nullptr);
			if (h == INVALID_HANDLE_VALUE) {
				return std::nullopt;
			}
			std::wstring buf(512, L'\0');
			DWORD        len = ::GetFinalPathNameByHandleW(h, buf.data(), static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED);
			if (len >= buf.size()) {
				buf.resize(len + 1, L'\0');
				len = ::GetFinalPathNameByHandleW(h, buf.data(), static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED);
			}
			::CloseHandle(h);
			if (len == 0 || len >= buf.size()) {
				return std::nullopt;
			}
			buf.resize(len);
			if (buf.starts_with(LR"(\\?\)")) {
				buf.erase(0, 4);
			}
			return std::filesystem::path(buf);
		}
	}

	BsaIndex* BsaIndex::GetSingleton()
	{
		static BsaIndex instance;
		return &instance;
	}

	std::string BsaIndex::NormalizeAssetPath(std::string_view a_path)
	{
		std::string s = FormUtils::ToLower(FormUtils::Trim(a_path));
		for (char& c : s) {
			if (c == '/') {
				c = '\\';
			}
		}
		while (!s.empty() && s.front() == '\\') {
			s.erase(s.begin());
		}
		return s;
	}

	void BsaIndex::Clear()
	{
		std::unique_lock lock(mutex_);
		ready_ = false;
		archives_.clear();
		entriesByPath_.clear();
		totalIndexedNifs_ = 0;
		conflictNifCount_ = 0;
	}

	void BsaIndex::Build(const std::vector<BuildSource>& a_vfsSources)
	{
		const auto t0 = std::chrono::steady_clock::now();

		// 1. Discover VFS-winning .bsa files across all enabled mod folders + Stock Game\Data.
		// Sort sources descending by priority so the first occurrence of a filename wins the VFS slot.
		std::vector<BuildSource> orderedSources = a_vfsSources;
		std::ranges::stable_sort(orderedSources, [](const BuildSource& a, const BuildSource& b) {
			return a.priority > b.priority;
		});

		std::unordered_map<std::string, CandidateArchive> winningBsas;
		std::size_t                                       totalBsaFilesSeen = 0;
		std::size_t                                       duplicateBsaNames = 0;

		std::error_code ec;
		for (const auto& src : orderedSources) {
			if (src.dataRoot.empty() || !std::filesystem::exists(src.dataRoot, ec)) {
				continue;
			}
			for (const auto& dirEntry : std::filesystem::directory_iterator(src.dataRoot, std::filesystem::directory_options::skip_permission_denied, ec)) {
				if (ec || !dirEntry.is_regular_file(ec)) {
					continue;
				}
				const auto filenamePath = dirEntry.path().filename();
				if (!FormUtils::IEquals(filenamePath.extension().string(), ".bsa")) {
					continue;
				}
				if (!src.expectedRealPrefix.empty()) {
					bool genuine = false;
					if (const auto real = ResolveFinalPath(dirEntry.path()); real) {
						const auto realLower = FormUtils::ToLower(FormUtils::PathToUtf8(*real));
						const auto prefixLower = FormUtils::ToLower(FormUtils::PathToUtf8(src.expectedRealPrefix));
						genuine = realLower.starts_with(prefixLower);
					}
					if (!genuine) {
						continue;
					}
				}
				++totalBsaFilesSeen;
				const std::string display = FormUtils::PathToUtf8(filenamePath);
				const std::string lower = FormUtils::ToLower(display);
				auto [it, inserted] = winningBsas.emplace(lower, CandidateArchive{
					lower,
					display,
					dirEntry.path(),
					src.modName,
					src.priority });
				if (!inserted) {
					++duplicateBsaNames;
					logger::info("[BsaIndex] BSA filename override: '{}' winner='{}' (prio={}) beats '{}' (prio={})",
						display,
						it->second.ownerMod,
						it->second.modPriority,
						src.modName,
						src.priority);
				}
			}
		}

		// 2. Determine mounted BSA rank matching Skyrim SE's archive loading rules:
		//    - INI sResourceArchiveList / sResourceArchiveList2 entries get base ranks (-10000 + idx)
		//    - Active plugins in TESDataHandler->files load <stem>.bsa (rank = 1000 + order*4)
		//      and <stem> - textures.bsa (rank = 1000 + order*4 + 1)
		struct RankedBsa
		{
			CandidateArchive candidate;
			int              rank{ 0 };
			std::string      reason;
		};
		std::unordered_map<std::string, RankedBsa> mounted;

		std::vector<std::string> iniOrder;
		CollectIniArchiveLists(iniOrder);
		for (std::size_t i = 0; i < iniOrder.size(); ++i) {
			auto candIt = winningBsas.find(iniOrder[i]);
			if (candIt == winningBsas.end()) {
				logger::debug("[BsaIndex] INI archive '{}' not present on disk/VFS (ok if unused).", iniOrder[i]);
				continue;
			}
			const int rank = -10000 + static_cast<int>(i);
			auto [mIt, mIns] = mounted.emplace(candIt->first, RankedBsa{
				candIt->second,
				rank,
				std::format("INI archive #{}", i) });
			if (!mIns && rank > mIt->second.rank) {
				mIt->second.rank = rank;
				mIt->second.reason = std::format("INI archive #{}", i);
			}
		}

		std::size_t activePluginCount = 0;
		if (auto* dataHandler = RE::TESDataHandler::GetSingleton()) {
			int pluginOrder = 0;
			for (const RE::TESFile* file : dataHandler->files) {
				if (!file || !file->fileName[0]) {
					continue;
				}
				++activePluginCount;
				std::string pluginName = file->fileName;
				std::string stem = pluginName;
				if (const auto dot = stem.rfind('.'); dot != std::string::npos) {
					stem.resize(dot);
				}
				const std::string lowerStem = FormUtils::ToLower(stem);

				const std::array<std::pair<std::string, int>, 2> suffixes{ {
					{ lowerStem + ".bsa", 0 },
					{ lowerStem + " - textures.bsa", 1 }
				} };

				for (const auto& [bsaKey, subRank] : suffixes) {
					auto candIt = winningBsas.find(bsaKey);
					if (candIt == winningBsas.end()) {
						continue;
					}
					const int         rank = 1000 + pluginOrder * 4 + subRank;
					const std::string reason = std::format("Plugin #{} '{}'", pluginOrder, pluginName);
					auto [mIt, mIns] = mounted.emplace(candIt->first, RankedBsa{ candIt->second, rank, reason });
					if (!mIns && rank > mIt->second.rank) {
						mIt->second.rank = rank;
						mIt->second.reason = reason;
					}
				}
				++pluginOrder;
			}
		} else {
			logger::warn("[BsaIndex] TESDataHandler unavailable during BsaIndex::Build — plugin-associated BSAs won't be ranked by load order.");
		}

		std::vector<RankedBsa> orderedMounted;
		orderedMounted.reserve(mounted.size());
		for (auto& [key, val] : mounted) {
			orderedMounted.push_back(std::move(val));
		}
		std::ranges::sort(orderedMounted, [](const RankedBsa& a, const RankedBsa& b) {
			return a.rank < b.rank;
		});

		// Log any unmounted BSAs present in enabled mods for build diagnostics.
		std::size_t unmountedCount = 0;
		for (const auto& [lower, cand] : winningBsas) {
			if (!mounted.contains(lower)) {
				++unmountedCount;
				logger::info("[BsaIndex] Unmounted BSA skipped (no INI entry or matching active plugin): '{}' (mod='{}', prio={})",
					cand.displayName, cand.ownerMod, cand.modPriority);
			}
		}

		// 3. Parse every mounted BSA for `meshes\*.nif` entries.
		std::vector<BsaArchiveInfo>                                newArchives;
		std::unordered_map<std::string, std::vector<CompactEntry>> newEntries;
		std::size_t                                                totalNifs = 0;

		newArchives.reserve(orderedMounted.size());
		for (std::size_t idx = 0; idx < orderedMounted.size(); ++idx) {
			const auto& rb = orderedMounted[idx];
			BsaArchiveInfo info;
			info.archiveName = rb.candidate.displayName;
			info.archivePath = rb.candidate.realPath;
			info.ownerMod = rb.candidate.ownerMod;
			info.sourceReason = rb.reason;
			info.modPriority = rb.candidate.modPriority;
			info.archiveRank = rb.rank;

			if (ParseArchiveNifs(static_cast<std::uint32_t>(newArchives.size()), info, newEntries)) {
				totalNifs += info.indexedNifs;
				logger::info("[BsaIndex] Mounted[{}] rank={} | '{}' | mod='{}' (prio={}) | via={} | v{} | flags=0x{:04X} | totalFiles={} | indexedNIFs={}",
					newArchives.size(),
					info.archiveRank,
					info.archiveName,
					info.ownerMod,
					info.modPriority,
					info.sourceReason,
					info.version,
					info.archiveFlags,
					info.totalFiles,
					info.indexedNifs);
				newArchives.push_back(std::move(info));
			}
		}

		// 4. Sort each path's providers by archiveRank descending and count BSA-vs-BSA conflicts.
		std::size_t conflicts = 0;
		for (auto& [path, list] : newEntries) {
			if (list.size() > 1) {
				++conflicts;
				std::ranges::stable_sort(list, [&](const CompactEntry& a, const CompactEntry& b) {
					return newArchives[a.archiveIndex].archiveRank > newArchives[b.archiveIndex].archiveRank;
				});
			}
		}

		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
		const auto mountedCount = newArchives.size();
		const auto uniquePathCount = newEntries.size();

		{
			std::unique_lock lock(mutex_);
			archives_ = std::move(newArchives);
			entriesByPath_ = std::move(newEntries);
			totalIndexedNifs_ = totalNifs;
			conflictNifCount_ = conflicts;
			ready_ = true;
		}

		logger::info("[BsaIndex] Index complete in {} ms: seenBSAs={} (filenameOverrides={}, unmounted={}), activePlugins={}, mountedBSAs={}, indexedNIFs={}, uniquePaths={}, bsaConflicts={}",
			ms,
			totalBsaFilesSeen,
			duplicateBsaNames,
			unmountedCount,
			activePluginCount,
			mountedCount,
			totalNifs,
			uniquePathCount,
			conflicts);
	}

	bool BsaIndex::ParseArchiveNifs(
		std::uint32_t                                               a_archiveIndex,
		BsaArchiveInfo&                                             a_info,
		std::unordered_map<std::string, std::vector<CompactEntry>>& a_outMap)
	{
		a_info.indexedNifs = 0;
		return ParseArchiveFiles(a_info, "meshes", ".nif", [&](std::string&& a_path, std::uint32_t a_size, std::uint32_t a_off) {
			a_outMap[std::move(a_path)].push_back(CompactEntry{ a_archiveIndex, a_size, a_off });
			++a_info.indexedNifs;
		});
	}

	std::vector<std::pair<std::string, std::string>> BsaIndex::ListArchiveFiles(std::string_view a_root, std::string_view a_ext) const
	{
		std::vector<BsaArchiveInfo> archives;
		{
			std::shared_lock lock(mutex_);
			if (!ready_) {
				return {};
			}
			archives = archives_;
		}
		// archives_ is in mount order (lowest rank first): a later archive wins a shared path.
		std::unordered_map<std::string, std::string> winner;
		const std::size_t                            cut = a_root.size() + 1;
		for (auto& arc : archives) {
			const std::string label = arc.ownerMod.empty() ? arc.archiveName : arc.ownerMod;
			ParseArchiveFiles(arc, a_root, a_ext, [&](std::string&& a_path, std::uint32_t, std::uint32_t) {
				if (a_path.size() > cut) {
					winner[a_path.substr(cut)] = label;
				}
			});
		}
		std::vector<std::pair<std::string, std::string>> out;
		out.reserve(winner.size());
		for (auto& [k, v] : winner) {
			out.emplace_back(k, std::move(v));
		}
		return out;
	}

	bool BsaIndex::ParseArchiveFiles(
		BsaArchiveInfo&                                                        a_info,
		std::string_view                                                       a_root,
		std::string_view                                                       a_ext,
		const std::function<void(std::string&&, std::uint32_t, std::uint32_t)>& a_onEntry)
	{
		std::error_code   ec;
		const auto        diskSize = std::filesystem::file_size(a_info.archivePath, ec);
		if (ec || diskSize < sizeof(BsaHeader)) {
			logger::warn("[BsaIndex] Failed to stat BSA '{}': {}", FormUtils::PathToUtf8(a_info.archivePath), ec.message());
			return false;
		}

		std::ifstream in(a_info.archivePath, std::ios::binary);
		if (!in) {
			logger::warn("[BsaIndex] Failed to open BSA '{}'.", FormUtils::PathToUtf8(a_info.archivePath));
			return false;
		}

		BsaHeader hdr{};
		if (!in.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) {
			logger::warn("[BsaIndex] Failed to read header from BSA '{}'.", a_info.archiveName);
			return false;
		}

		if (hdr.magic != kBsaMagic || (hdr.version != 103u && hdr.version != 104u && hdr.version != 105u)) {
			logger::warn("[BsaIndex] Unsupported BSA header in '{}': magic=0x{:08X}, version={}.",
				a_info.archiveName, hdr.magic, hdr.version);
			return false;
		}

		a_info.version = hdr.version;
		a_info.archiveFlags = hdr.archiveFlags;
		a_info.fileFlags = hdr.fileFlags;
		a_info.totalFiles = hdr.fileCount;

		if ((hdr.archiveFlags & kFlagDirectoryNames) == 0 || (hdr.archiveFlags & kFlagFileNames) == 0) {
			logger::warn("[BsaIndex] Skipping BSA '{}' because directory or file name tables are absent (flags=0x{:08X}).",
				a_info.archiveName, hdr.archiveFlags);
			return false;
		}

		if (hdr.folderCount == 0 || hdr.fileCount == 0) {
			return true;
		}

		std::vector<FolderWorkItem> folders;
		folders.reserve(hdr.folderCount);

		in.seekg(static_cast<std::streamoff>(hdr.folderOffset), std::ios::beg);
		if (!in) {
			logger::warn("[BsaIndex] Seek failed for folder records in '{}'.", a_info.archiveName);
			return false;
		}

		if (hdr.version >= 105u) {
			std::vector<BsaFolderRecordV105> recs(hdr.folderCount);
			if (!in.read(reinterpret_cast<char*>(recs.data()), static_cast<std::streamsize>(recs.size() * sizeof(BsaFolderRecordV105)))) {
				logger::warn("[BsaIndex] Truncated v105 folder table in '{}'.", a_info.archiveName);
				return false;
			}
			for (const auto& r : recs) {
				folders.push_back({ r.count, r.offset });
			}
		} else {
			std::vector<BsaFolderRecordV104> recs(hdr.folderCount);
			if (!in.read(reinterpret_cast<char*>(recs.data()), static_cast<std::streamsize>(recs.size() * sizeof(BsaFolderRecordV104)))) {
				logger::warn("[BsaIndex] Truncated v103/104 folder table in '{}'.", a_info.archiveName);
				return false;
			}
			for (const auto& r : recs) {
				folders.push_back({ r.count, r.offset });
			}
		}

		struct ParsedRecord
		{
			std::uint32_t folderIndex{ 0 };
			std::uint32_t rawSize{ 0 };
			std::uint32_t offset{ 0 };
		};

		std::vector<std::string>  folderNames;
		std::vector<bool>         folderWanted;
		std::vector<ParsedRecord> records;
		folderNames.resize(folders.size());
		folderWanted.assign(folders.size(), false);
		records.reserve(hdr.fileCount);

		std::uint64_t maxEndOfFileRecords = static_cast<std::uint64_t>(in.tellg());

		for (std::uint32_t fi = 0; fi < folders.size(); ++fi) {
			const auto& f = folders[fi];
			if (f.offset < hdr.totalFileNameLength) {
				logger::warn("[BsaIndex] Corrupt folder offset in '{}' at folder {}.", a_info.archiveName, fi);
				return false;
			}
			const std::uint64_t blockOffset = f.offset - hdr.totalFileNameLength;
			if (blockOffset >= diskSize) {
				logger::warn("[BsaIndex] Out-of-bounds folder block offset in '{}' at folder {}.", a_info.archiveName, fi);
				return false;
			}
			in.seekg(static_cast<std::streamoff>(blockOffset), std::ios::beg);

			std::uint8_t nameLen = 0;
			if (!in.read(reinterpret_cast<char*>(&nameLen), 1)) {
				logger::warn("[BsaIndex] Failed reading folder name length in '{}'.", a_info.archiveName);
				return false;
			}
			std::string rawName(nameLen, '\0');
			if (nameLen > 0 && !in.read(rawName.data(), nameLen)) {
				logger::warn("[BsaIndex] Failed reading folder name in '{}'.", a_info.archiveName);
				return false;
			}
			while (!rawName.empty() && rawName.back() == '\0') {
				rawName.pop_back();
			}

			std::string normFolder = NormalizeAssetPath(rawName);
			const bool  wanted = normFolder == a_root ||
			                    (normFolder.size() > a_root.size() && normFolder.starts_with(a_root) && normFolder[a_root.size()] == '\\');
			folderNames[fi] = std::move(normFolder);
			folderWanted[fi] = wanted;

			std::vector<BsaFileRecord> fileRecs(f.count);
			if (f.count > 0 && !in.read(reinterpret_cast<char*>(fileRecs.data()), static_cast<std::streamsize>(fileRecs.size() * sizeof(BsaFileRecord)))) {
				logger::warn("[BsaIndex] Failed reading file records in '{}'.", a_info.archiveName);
				return false;
			}

			const auto pos = in.tellg();
			if (pos > 0 && static_cast<std::uint64_t>(pos) > maxEndOfFileRecords) {
				maxEndOfFileRecords = static_cast<std::uint64_t>(pos);
			}

			for (const auto& fr : fileRecs) {
				records.push_back({ fi, fr.rawSize, fr.offset });
			}
		}

		if (maxEndOfFileRecords + hdr.totalFileNameLength > diskSize) {
			logger::warn("[BsaIndex] File name table extends past EOF in '{}'.", a_info.archiveName);
			return false;
		}

		in.seekg(static_cast<std::streamoff>(maxEndOfFileRecords), std::ios::beg);
		std::string fileNameBlock(hdr.totalFileNameLength, '\0');
		if (hdr.totalFileNameLength > 0 && !in.read(fileNameBlock.data(), hdr.totalFileNameLength)) {
			logger::warn("[BsaIndex] Failed reading filename block from '{}'.", a_info.archiveName);
			return false;
		}

		// Match NUL-terminated filenames sequentially against the parsed file records.
		std::size_t cursor = 0;
		for (std::size_t ri = 0; ri < records.size(); ++ri) {
			if (cursor >= fileNameBlock.size()) {
				logger::warn("[BsaIndex] Filename block ended early in '{}' (record {}/{}).",
					a_info.archiveName, ri, records.size());
				break;
			}
			const auto   nul = fileNameBlock.find('\0', cursor);
			const auto   end = (nul == std::string::npos) ? fileNameBlock.size() : nul;
			std::string_view fileView(fileNameBlock.data() + cursor, end - cursor);
			cursor = (nul == std::string::npos) ? fileNameBlock.size() : (nul + 1);

			const auto& rec = records[ri];
			if (!folderWanted[rec.folderIndex]) {
				continue;
			}

			std::string lowerFile = NormalizeAssetPath(fileView);
			if (!lowerFile.ends_with(a_ext)) {
				continue;
			}

			std::string fullAsset = folderNames[rec.folderIndex].empty() ?
										lowerFile :
										std::format("{}\\{}", folderNames[rec.folderIndex], lowerFile);

			a_onEntry(std::move(fullAsset), rec.rawSize, rec.offset);
		}

		return true;
	}

	std::vector<BsaFileLocation> BsaIndex::FindProviders(std::string_view a_relativeAssetPath) const
	{
		std::vector<BsaFileLocation> out;
		const std::string            key = NormalizeAssetPath(a_relativeAssetPath);

		std::shared_lock lock(mutex_);
		if (!ready_ || key.empty()) {
			return out;
		}

		const auto it = entriesByPath_.find(key);
		if (it == entriesByPath_.end()) {
			return out;
		}

		out.reserve(it->second.size());
		for (const auto& entry : it->second) {
			if (entry.archiveIndex >= archives_.size()) {
				continue;
			}
			const auto& arc = archives_[entry.archiveIndex];
			BsaFileLocation loc;
			loc.archiveIndex = entry.archiveIndex;
			loc.archiveName = arc.archiveName;
			loc.archivePath = arc.archivePath;
			loc.ownerMod = arc.ownerMod;
			loc.modPriority = arc.modPriority;
			loc.archiveRank = arc.archiveRank;
			loc.version = arc.version;
			loc.archiveFlags = arc.archiveFlags;
			loc.rawSize = entry.rawSize;
			loc.dataOffset = entry.dataOffset;
			loc.fileSize = static_cast<std::uint64_t>(entry.rawSize & kRawSizeMask);
			out.push_back(std::move(loc));
		}
		return out;
	}

	bool BsaIndex::ExtractToFile(
		const BsaFileLocation&       a_loc,
		const std::filesystem::path& a_destPath,
		std::string&                 a_outError)
	{
		const std::uint32_t blockSize = a_loc.rawSize & kRawSizeMask;
		const bool          defaultCompressed = (a_loc.archiveFlags & kFlagDefaultCompressed) != 0;
		const bool          toggleCompressed = (a_loc.rawSize & kRawSizeCompressToggle) != 0;
		const bool          isCompressed = defaultCompressed ^ toggleCompressed;

		if (blockSize == 0 || blockSize > kMaxExtractBytes) {
			a_outError = std::format("Invalid BSA record block size ({} bytes) in '{}'.", blockSize, a_loc.archiveName);
			logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
			return false;
		}

		std::ifstream in(a_loc.archivePath, std::ios::binary);
		if (!in) {
			a_outError = std::format("Failed to open BSA '{}'.", FormUtils::PathToUtf8(a_loc.archivePath));
			logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
			return false;
		}

		in.seekg(static_cast<std::streamoff>(a_loc.dataOffset), std::ios::beg);
		if (!in) {
			a_outError = std::format("Failed to seek to offset {} in '{}'.", a_loc.dataOffset, a_loc.archiveName);
			logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
			return false;
		}

		std::vector<std::uint8_t> raw(blockSize);
		if (!in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(blockSize))) {
			a_outError = std::format("Short read from BSA '{}' at offset {}.", a_loc.archiveName, a_loc.dataOffset);
			logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
			return false;
		}

		std::size_t cursor = 0;
		if ((a_loc.archiveFlags & kFlagEmbedFileNames) != 0) {
			if (cursor >= raw.size()) {
				a_outError = std::format("Missing embedded filename header in '{}'.", a_loc.archiveName);
				logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
				return false;
			}
			const std::uint8_t pathLen = raw[cursor++];
			if (cursor + pathLen > raw.size()) {
				a_outError = std::format("Truncated embedded filename header in '{}'.", a_loc.archiveName);
				logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
				return false;
			}
			cursor += pathLen;
		}

		std::vector<std::uint8_t> decoded;
		std::string_view          codecLabel = "raw";

		if (!isCompressed) {
			decoded.assign(raw.begin() + static_cast<std::ptrdiff_t>(cursor), raw.end());
		} else {
			if (cursor + sizeof(std::uint32_t) > raw.size()) {
				a_outError = std::format("Missing uncompressed size prefix in '{}'.", a_loc.archiveName);
				logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
				return false;
			}
			std::uint32_t uncompSize = 0;
			std::memcpy(&uncompSize, raw.data() + cursor, sizeof(std::uint32_t));
			cursor += sizeof(std::uint32_t);

			if (uncompSize == 0 || uncompSize > kMaxExtractBytes) {
				a_outError = std::format("Invalid uncompressed size ({} bytes) in '{}'.", uncompSize, a_loc.archiveName);
				logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
				return false;
			}

			const std::uint8_t* compPtr = raw.data() + cursor;
			const std::size_t   compLen = raw.size() - cursor;
			decoded.resize(uncompSize);

			if (a_loc.version >= 105u) {
				const bool isLz4Frame =
					compLen >= 4 &&
					compPtr[0] == 0x04u && compPtr[1] == 0x22u && compPtr[2] == 0x4Du && compPtr[3] == 0x18u;

				if (isLz4Frame) {
					codecLabel = "lz4f";
					Lz4FrameContextGuard dctxGuard;
					const auto           createErr = LZ4F_createDecompressionContext(&dctxGuard.ctx, LZ4F_VERSION);
					if (LZ4F_isError(createErr) || !dctxGuard.ctx) {
						a_outError = std::format("LZ4F context init failed: {}", LZ4F_getErrorName(createErr));
						logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
						return false;
					}

					std::size_t srcOffset = 0;
					std::size_t dstOffset = 0;
					std::size_t hint = 1;
					while (hint != 0 && srcOffset < compLen) {
						std::size_t srcSize = compLen - srcOffset;
						std::size_t dstSize = decoded.size() - dstOffset;
						if (dstSize == 0) {
							a_outError = std::format("LZ4F output exceeded expected {} bytes from '{}'.", uncompSize, a_loc.archiveName);
							logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
							return false;
						}
						hint = LZ4F_decompress(
							dctxGuard.ctx,
							decoded.data() + dstOffset,
							&dstSize,
							compPtr + srcOffset,
							&srcSize,
							nullptr);
						if (LZ4F_isError(hint)) {
							a_outError = std::format("LZ4F decompress error in '{}': {}", a_loc.archiveName, LZ4F_getErrorName(hint));
							logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
							return false;
						}
						srcOffset += srcSize;
						dstOffset += dstSize;
						if (srcSize == 0 && dstSize == 0 && hint != 0) {
							a_outError = std::format("LZ4F stalled while reading frame from '{}'.", a_loc.archiveName);
							logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
							return false;
						}
					}

					if (dstOffset != uncompSize) {
						logger::warn("[BsaIndex] LZ4F decoded size mismatch in '{}': expected {}, got {} bytes.",
							a_loc.archiveName, uncompSize, dstOffset);
						decoded.resize(dstOffset);
					}
				} else {
					codecLabel = "lz4-block";
					const int written = LZ4_decompress_safe(
						reinterpret_cast<const char*>(compPtr),
						reinterpret_cast<char*>(decoded.data()),
						static_cast<int>(compLen),
						static_cast<int>(uncompSize));
					if (written < 0) {
						a_outError = std::format("LZ4 block decompress failed ({}) in '{}'.", written, a_loc.archiveName);
						logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
						return false;
					}
					decoded.resize(static_cast<std::size_t>(written));
				}
			} else {
				codecLabel = "zlib";
				uLongf     destLen = static_cast<uLongf>(uncompSize);
				const int  zres = uncompress(
					decoded.data(),
					&destLen,
					compPtr,
					static_cast<uLong>(compLen));
				if (zres != Z_OK) {
					a_outError = std::format("zlib decompress failed (code={}) in '{}'.", zres, a_loc.archiveName);
					logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
					return false;
				}
				decoded.resize(static_cast<std::size_t>(destLen));
			}
		}

		if (!IsValidNifHeader(decoded)) {
			a_outError = std::format("Extracted data from '{}' is not a valid NIF header ({} bytes).",
				a_loc.archiveName, decoded.size());
			logger::warn("[BsaIndex] ExtractToFile failed: {}", a_outError);
			return false;
		}

		std::error_code ec;
		if (a_destPath.has_parent_path()) {
			std::filesystem::create_directories(a_destPath.parent_path(), ec);
			if (ec) {
				a_outError = std::format("Failed creating directory '{}': {}",
					FormUtils::PathToUtf8(a_destPath.parent_path()), ec.message());
				return false;
			}
		}

		auto tempPath = a_destPath;
		tempPath += L".tmp";
		{
			std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
			if (!out) {
				a_outError = std::format("Failed opening output file '{}'.", FormUtils::PathToUtf8(tempPath));
				return false;
			}
			out.write(reinterpret_cast<const char*>(decoded.data()), static_cast<std::streamsize>(decoded.size()));
			out.flush();
			if (!out.good()) {
				std::filesystem::remove(tempPath, ec);
				a_outError = std::format("Disk write failed for '{}'.", FormUtils::PathToUtf8(tempPath));
				return false;
			}
		}

		std::filesystem::rename(tempPath, a_destPath, ec);
		if (ec) {
			std::filesystem::remove(a_destPath, ec);
			ec.clear();
			std::filesystem::rename(tempPath, a_destPath, ec);
			if (ec) {
				std::filesystem::remove(tempPath, ec);
				a_outError = std::format("Failed finalizing extracted NIF '{}': {}", FormUtils::PathToUtf8(a_destPath), ec.message());
				return false;
			}
		}

		logger::info("[BsaIndex] Extracted from '{}' (mod='{}', rank={}, codec={}, compressed={} -> {} bytes) -> '{}'",
			a_loc.archiveName,
			a_loc.ownerMod,
			a_loc.archiveRank,
			codecLabel,
			blockSize,
			decoded.size(),
			FormUtils::PathToUtf8(a_destPath));

		return true;
	}

	bool BsaIndex::IsReady() const
	{
		std::shared_lock lock(mutex_);
		return ready_;
	}

	std::size_t BsaIndex::GetArchiveCount() const
	{
		std::shared_lock lock(mutex_);
		return archives_.size();
	}

	std::size_t BsaIndex::GetIndexedNifCount() const
	{
		std::shared_lock lock(mutex_);
		return totalIndexedNifs_;
	}

	std::size_t BsaIndex::GetUniqueNifCount() const
	{
		std::shared_lock lock(mutex_);
		return entriesByPath_.size();
	}

	std::size_t BsaIndex::GetConflictNifCount() const
	{
		std::shared_lock lock(mutex_);
		return conflictNifCount_;
	}

	std::vector<BsaArchiveInfo> BsaIndex::GetArchives() const
	{
		std::shared_lock lock(mutex_);
		return archives_;
	}

	std::vector<std::pair<std::string, std::string>> BsaIndex::ListAllPaths() const
	{
		std::vector<std::pair<std::string, std::string>> out;
		std::shared_lock                                 lock(mutex_);
		if (!ready_) {
			return out;
		}
		out.reserve(entriesByPath_.size());
		for (const auto& [path, list] : entriesByPath_) {
			if (list.empty()) {
				continue;
			}
			std::string rel = path;
			if (rel.starts_with("meshes\\")) {
				rel.erase(0, 7);
			}
			const auto& winArc = archives_[list.front().archiveIndex];
			out.emplace_back(std::move(rel), winArc.ownerMod.empty() ? winArc.archiveName : winArc.ownerMod);
		}
		return out;
	}

	std::vector<std::pair<std::string, std::string>> BsaIndex::SearchPaths(
		std::string_view a_filter,
		std::size_t      a_maxResults) const
	{
		std::vector<std::pair<std::string, std::string>> out;
		std::string needle = FormUtils::ToLower(FormUtils::Trim(a_filter));
		std::ranges::replace(needle, '/', '\\');

		std::shared_lock lock(mutex_);
		if (!ready_ || a_maxResults == 0) {
			return out;
		}

		out.reserve(std::min<std::size_t>(a_maxResults, 256));
		for (const auto& [path, list] : entriesByPath_) {
			if (list.empty()) {
				continue;
			}
			if (!needle.empty() && path.find(needle) == std::string::npos) {
				continue;
			}
			std::string rel = path;
			if (rel.starts_with("meshes\\")) {
				rel.erase(0, 7);
			}
			const auto& winArc = archives_[list.front().archiveIndex];
			std::string src = winArc.ownerMod.empty() ? winArc.archiveName : std::format("{} [{}]", winArc.archiveName, winArc.ownerMod);
			out.emplace_back(std::move(rel), std::move(src));
			if (out.size() >= a_maxResults) {
				break;
			}
		}

		std::ranges::sort(out, [](const auto& a, const auto& b) { return a.first < b.first; });
		return out;
	}
}
