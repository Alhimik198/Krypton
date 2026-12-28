#include "MO2/ModIndex.h"
#include "MO2/BridgeClient.h"
#include "MO2/LooseIndex.h"
#include "Utils/FormUtils.h"

namespace Krypton::MO2
{
	namespace
	{
		std::filesystem::path Utf8ToPath(std::string_view a_utf8)
		{
			if (a_utf8.empty()) {
				return {};
			}
			const int wide = ::MultiByteToWideChar(CP_UTF8, 0, a_utf8.data(), static_cast<int>(a_utf8.size()), nullptr, 0);
			if (wide <= 0) {
				return std::filesystem::path(std::string(a_utf8));
			}
			std::wstring buf(static_cast<std::size_t>(wide), L'\0');
			::MultiByteToWideChar(CP_UTF8, 0, a_utf8.data(), static_cast<int>(a_utf8.size()), buf.data(), wide);
			return std::filesystem::path(buf);
		}

		// ModOrganizer.ini stores paths either plainly or as @ByteArray(x:\\escaped\\path)
		std::string UnwrapMoValue(std::string_view a_raw)
		{
			auto value = FormUtils::Trim(a_raw);
			constexpr std::string_view kByteArray = "@ByteArray(";
			if (value.starts_with(kByteArray) && value.ends_with(")")) {
				value = value.substr(kByteArray.size(), value.size() - kByteArray.size() - 1);
			}
			if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
				value = value.substr(1, value.size() - 2);
			}

			// Collapse the doubled backslashes Qt writes inside @ByteArray().
			std::string out;
			out.reserve(value.size());
			for (std::size_t i = 0; i < value.size(); ++i) {
				if (value[i] == '\\' && i + 1 < value.size() && value[i + 1] == '\\') {
					out.push_back('\\');
					++i;
				} else {
					out.push_back(value[i]);
				}
			}
			return out;
		}

		std::optional<std::string> ReadIniKey(const std::filesystem::path& a_path, std::string_view a_key)
		{
			std::ifstream file(a_path);
			if (!file) {
				return std::nullopt;
			}
			std::string line;
			while (std::getline(file, line)) {
				const auto eq = line.find('=');
				if (eq == std::string::npos) {
					continue;
				}
				if (FormUtils::IEquals(FormUtils::Trim(std::string_view(line).substr(0, eq)), a_key)) {
					return UnwrapMoValue(std::string_view(line).substr(eq + 1));
				}
			}
			return std::nullopt;
		}

		// Under MO2 the game process reads through USVFS, so probing
		// <gameDir>\Data\meshes\... succeeds even when that folder does not exist
		// on disk: the virtualiser answers with the winning mod's file. That made
		// every lookup report a phantom "<Base Game (loose)>" conflict and copied
		// duplicates of winning files into overwrite. Asking Windows for the final
		// path of an open handle gives the real location and settles it.
		std::optional<std::filesystem::path> ResolveRealPath(const std::filesystem::path& a_path)
		{
			HANDLE handle = ::CreateFileW(a_path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
				nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
			if (handle == INVALID_HANDLE_VALUE) {
				return std::nullopt;
			}

			std::wstring buffer(1024, L'\0');
			auto         length = ::GetFinalPathNameByHandleW(handle, buffer.data(),
				static_cast<DWORD>(buffer.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
			if (length > buffer.size()) {
				buffer.resize(length);
				length = ::GetFinalPathNameByHandleW(handle, buffer.data(),
					static_cast<DWORD>(buffer.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
			}
			::CloseHandle(handle);

			if (length == 0 || length > buffer.size()) {
				return std::nullopt;
			}
			buffer.resize(length);

			// Strip the \\?\ prefix Windows prepends.
			constexpr std::wstring_view kPrefix = LR"(\\?\)";
			std::wstring_view            view{ buffer };
			if (view.starts_with(kPrefix)) {
				view.remove_prefix(kPrefix.size());
			}
			return std::filesystem::path(view);
		}

		bool DirExists(const std::filesystem::path& a_path)
		{
			if (a_path.empty()) {
				return false;
			}
			std::error_code ec;
			return std::filesystem::is_directory(a_path, ec);
		}
	}

	const char* SourceToString(Source a_src)
	{
		switch (a_src) {
		case Source::ConfigIni:    return "Krypton.ini";
		case Source::Bridge:       return "APIMoonSugar Bridge";
		case Source::AutoDetected: return "Auto-detected";
		default:                   return "Not resolved";
		}
	}

	ModIndex* ModIndex::GetSingleton()
	{
		static ModIndex singleton;
		return &singleton;
	}

	std::size_t ModIndex::GetEnabledModCount() const
	{
		return static_cast<std::size_t>(std::ranges::count_if(mods_, [](const ModEntry& m) { return m.enabled; }));
	}

	void ModIndex::Initialize()
	{
		// Always re-resolve: this is what the "Reload MO2 index" button and the
		// `index` console command call, and an early return made both no-ops.
		ready_ = false;
		source_ = Source::NotResolved;
		mods_.clear();
		modsDir_.clear();
		profilesRoot_.clear();
		profileDir_.clear();
		overwriteDir_.clear();
		profileName_.clear();
		{
			std::scoped_lock lock(cacheMutex_);
			cache_.clear();
		}

		try {
			if (LoadFromConfigIni()) {
				source_ = Source::ConfigIni;
			} else if (LoadFromBridge()) {
				source_ = Source::Bridge;
			} else if (AutoDetect()) {
				source_ = Source::AutoDetected;
			} else {
				logger::warn("[ModIndex] Could not locate the MO2 build layout. "
							 "Mesh variant browsing is disabled. Set [MO2] ModsPath / ProfilePath "
							 "in Data\\SKSE\\Plugins\\Krypton.ini to enable it.");
				return;
			}

			ResolveProfile();
			LoadModList();

			ready_ = !modsDir_.empty() && !mods_.empty();

			{
				std::scoped_lock lock(cacheMutex_);
				cache_.clear();
			}

			logger::info("[ModIndex] Source={} | Mods dir='{}' | Profile='{}' | Mods={} (enabled={}) | Overwrite='{}'",
				SourceToString(source_),
				FormUtils::PathToUtf8(modsDir_),
				profileName_,
				mods_.size(),
				GetEnabledModCount(),
				FormUtils::PathToUtf8(overwriteDir_));

			std::vector<Assets::BsaIndex::BuildSource> bsaSources;
			bsaSources.reserve(mods_.size() + 2);
			for (const auto& mod : mods_) {
				if (mod.enabled && !mod.path.empty()) {
					bsaSources.push_back({ mod.name, mod.path, mod.priority, {} });
				}
			}
			if (!overwriteDir_.empty()) {
				bsaSources.push_back({ "<Overwrite>", overwriteDir_, (std::numeric_limits<int>::max)(), {} });
			}
			if (!gameDir_.empty()) {
				bsaSources.push_back({ "<Base Game (BSA)>", gameDir_ / "Data", 0, gameDir_ });
			}
			Assets::BsaIndex::GetSingleton()->Build(bsaSources);

			// Loose files are indexed in the background; FindProviders probes the folders until then.
			std::vector<LooseIndex::Root> looseRoots;
			looseRoots.reserve(mods_.size() + 1);
			for (const auto& mod : mods_) {
				if (mod.enabled && !mod.path.empty()) {
					looseRoots.push_back({ mod.name, mod.path, mod.priority });
				}
			}
			if (!overwriteDir_.empty()) {
				looseRoots.push_back({ "<Overwrite>", overwriteDir_, (std::numeric_limits<int>::max)() });
			}
			LooseIndex::GetSingleton()->RebuildAsync(std::move(looseRoots));
		} catch (const std::exception& e) {
			logger::error("[ModIndex] Initialization failed: {}", e.what());
		} catch (...) {
			logger::error("[ModIndex] Initialization failed (unknown exception).");
		}
	}

	std::pair<std::filesystem::path, std::filesystem::path> ModIndex::PeekFolders()
	{
		ModIndex look;
		try {
			if (!look.LoadFromConfigIni() && !look.AutoDetect()) {
				return {};
			}
		} catch (const std::exception& e) {
			logger::error("[ModIndex] Looking for Mod Organizer failed: {}", e.what());
			return {};
		}
		if (look.overwriteDir_.empty() && !look.modsDir_.empty() && DirExists(look.modsDir_.parent_path() / "overwrite")) {
			look.overwriteDir_ = look.modsDir_.parent_path() / "overwrite";
		}
		return { look.modsDir_, look.overwriteDir_ };
	}

	bool ModIndex::LoadFromConfigIni()
	{
		const std::filesystem::path cfg{ "Data\\SKSE\\Plugins\\Krypton.ini" };
		std::error_code             ec;
		if (!std::filesystem::exists(cfg, ec)) {
			return false;
		}

		// An explicit ModOrganizer.ini path is enough on its own.
		if (const auto moIni = ReadIniKey(cfg, "ModOrganizerIni"); moIni && !moIni->empty()) {
			if (LoadModOrganizerIni(Utf8ToPath(*moIni))) {
				return true;
			}
		}

		const auto modsPath = ReadIniKey(cfg, "ModsPath");
		if (!modsPath || modsPath->empty()) {
			return false;
		}
		modsDir_ = Utf8ToPath(*modsPath);
		if (!DirExists(modsDir_)) {
			logger::warn("[ModIndex] [MO2] ModsPath from Krypton.ini does not exist: '{}'", *modsPath);
			modsDir_.clear();
			return false;
		}

		if (const auto profilePath = ReadIniKey(cfg, "ProfilePath"); profilePath && !profilePath->empty()) {
			profileDir_ = Utf8ToPath(*profilePath);
		}
		if (const auto overwritePath = ReadIniKey(cfg, "OverwritePath"); overwritePath && !overwritePath->empty()) {
			overwriteDir_ = Utf8ToPath(*overwritePath);
		}
		if (const auto gamePath = ReadIniKey(cfg, "GamePath"); gamePath && !gamePath->empty()) {
			gameDir_ = Utf8ToPath(*gamePath);
		}

		// modpack\mods -> modpack\profiles
		if (profileDir_.empty()) {
			profilesRoot_ = modsDir_.parent_path() / "profiles";
		}
		return true;
	}

	bool ModIndex::LoadFromBridge()
	{
		const auto paths = BridgeClient::QueryPaths();
		if (!paths.ok) {
			return false;
		}

		logger::info("[ModIndex] APIMoonSugar bridge answered on port {} (version {}).", paths.port, paths.bridgeVersion);

		modsDir_ = Utf8ToPath(paths.modsDir);
		profileDir_ = Utf8ToPath(paths.profileDir);
		overwriteDir_ = Utf8ToPath(paths.overwriteDir);
		gameDir_ = Utf8ToPath(paths.gameDir);
		profileName_ = paths.profileName;

		if (!DirExists(modsDir_)) {
			logger::warn("[ModIndex] Bridge returned an unusable mods dir ('{}'); falling back.", paths.modsDir);
			modsDir_.clear();
			profileDir_.clear();
			return false;
		}
		if (profilesRoot_.empty()) {
			profilesRoot_ = modsDir_.parent_path() / "profiles";
		}
		return true;
	}

	bool ModIndex::AutoDetect()
	{
		std::error_code ec;

		// Candidate roots: our own module path (virtualised, may resolve inside the
		// deployed mod folder) and the real game directory.
		std::vector<std::filesystem::path> seeds;

		wchar_t buf[MAX_PATH]{};
		HMODULE self{ nullptr };
		if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCWSTR>(&UnwrapMoValue), &self) &&
			::GetModuleFileNameW(self, buf, MAX_PATH)) {
			seeds.emplace_back(std::filesystem::path(buf).parent_path());
		}
		if (::GetModuleFileNameW(nullptr, buf, MAX_PATH)) {
			seeds.emplace_back(std::filesystem::path(buf).parent_path());
		}
		seeds.emplace_back(std::filesystem::current_path(ec));

		for (const auto& seed : seeds) {
			if (seed.empty()) {
				continue;
			}
			// Walk up to 8 levels looking for a `mods` + `profiles` sibling pair,
			// or an MO root holding ModOrganizer.ini.
			std::filesystem::path cur = seed;
			for (int depth = 0; depth < 8 && !cur.empty(); ++depth) {
				if (DirExists(cur / "mods") && DirExists(cur / "profiles")) {
					modsDir_ = cur / "mods";
					profilesRoot_ = cur / "profiles";
					if (DirExists(cur / "overwrite")) {
						overwriteDir_ = cur / "overwrite";
					}
					logger::info("[ModIndex] Auto-detected MO2 modpack root: '{}'", FormUtils::PathToUtf8(cur));
					return true;
				}
				// Sibling layout: <root>\MO\ModOrganizer.ini + <root>\modpack\mods
				for (const auto& moDirName : { "MO", "ModOrganizer", "mo2" }) {
					const auto candidate = cur / moDirName / "ModOrganizer.ini";
					if (std::filesystem::exists(candidate, ec) && LoadModOrganizerIni(candidate)) {
						return true;
					}
				}
				if (std::filesystem::exists(cur / "ModOrganizer.ini", ec) && LoadModOrganizerIni(cur / "ModOrganizer.ini")) {
					return true;
				}
				const auto parent = cur.parent_path();
				if (parent == cur) {
					break;
				}
				cur = parent;
			}
		}
		return false;
	}

	bool ModIndex::LoadModOrganizerIni(const std::filesystem::path& a_iniPath)
	{
		std::error_code ec;
		if (!std::filesystem::exists(a_iniPath, ec)) {
			logger::warn("[ModIndex] ModOrganizer.ini not found: '{}'", FormUtils::PathToUtf8(a_iniPath));
			return false;
		}

		// Same rules as MO2 itself: base_directory defaults to the ini's folder, the other folders
		// default to <base>\mods|profiles|overwrite and may use %BASE_DIR% or be relative to base.
		// A stock portable instance writes none of these keys at all.
		std::filesystem::path baseDir = a_iniPath.parent_path();
		if (const auto base = ReadIniKey(a_iniPath, "base_directory"); base && !base->empty()) {
			baseDir = Utf8ToPath(*base);
		}
		const auto resolveDir = [&](std::string_view a_key, std::string_view a_default) {
			auto value = ReadIniKey(a_iniPath, a_key);
			if (!value || value->empty()) {
				return baseDir / Utf8ToPath(a_default);
			}
			std::string v = *value;
			constexpr std::string_view kBaseToken = "%BASE_DIR%";
			for (auto pos = v.find(kBaseToken); pos != std::string::npos; pos = v.find(kBaseToken)) {
				v.replace(pos, kBaseToken.size(), FormUtils::PathToUtf8(baseDir));
			}
			auto path = Utf8ToPath(v);
			return path.is_relative() ? baseDir / path : path;
		};

		const auto resolved = resolveDir("mod_directory", "mods");
		if (!DirExists(resolved)) {
			logger::warn("[ModIndex] '{}': mods folder '{}' does not exist.",
				FormUtils::PathToUtf8(a_iniPath), FormUtils::PathToUtf8(resolved));
			return false;
		}

		moIniPath_ = a_iniPath;
		modsDir_ = resolved;
		profilesRoot_ = resolveDir("profiles_directory", "profiles");
		overwriteDir_ = resolveDir("overwrite_directory", "overwrite");
		if (const auto game = ReadIniKey(a_iniPath, "gamePath"); game && !game->empty()) {
			gameDir_ = Utf8ToPath(*game);
		}
		if (const auto sel = ReadIniKey(a_iniPath, "selected_profile"); sel && !sel->empty()) {
			profileName_ = *sel;
		}

		logger::info("[ModIndex] Parsed '{}' (profile='{}', mods='{}').", FormUtils::PathToUtf8(a_iniPath), profileName_,
			FormUtils::PathToUtf8(modsDir_));
		return true;
	}

	void ModIndex::ResolveProfile()
	{
		std::error_code ec;

		if (!profileDir_.empty() && DirExists(profileDir_)) {
			profileName_ = FormUtils::PathToUtf8(profileDir_.filename());
			return;
		}
		if (profilesRoot_.empty() || !DirExists(profilesRoot_)) {
			return;
		}

		if (!profileName_.empty()) {
			const auto candidate = profilesRoot_ / Utf8ToPath(profileName_);
			if (DirExists(candidate)) {
				profileDir_ = candidate;
				return;
			}
		}

		// No usable hint: take the profile whose modlist.txt was touched last.
		std::filesystem::path                        best;
		std::filesystem::file_time_type              bestTime{};
		for (const auto& entry : std::filesystem::directory_iterator(profilesRoot_, ec)) {
			if (ec || !entry.is_directory(ec)) {
				continue;
			}
			const auto modlist = entry.path() / "modlist.txt";
			if (!std::filesystem::exists(modlist, ec)) {
				continue;
			}
			const auto when = std::filesystem::last_write_time(modlist, ec);
			if (ec) {
				continue;
			}
			if (best.empty() || when > bestTime) {
				best = entry.path();
				bestTime = when;
			}
		}
		if (!best.empty()) {
			profileDir_ = best;
			profileName_ = FormUtils::PathToUtf8(best.filename());
			logger::info("[ModIndex] Picked profile '{}' (most recent modlist.txt).", profileName_);
		}
	}

	void ModIndex::LoadModList()
	{
		mods_.clear();
		if (modsDir_.empty()) {
			return;
		}

		// Priority 0 is reserved for the base game's loose files.
		if (gameDir_.empty()) {
			// Best effort: SkyrimSE.exe lives in the (stock) game folder.
			wchar_t buf[MAX_PATH]{};
			if (::GetModuleFileNameW(nullptr, buf, MAX_PATH)) {
				gameDir_ = std::filesystem::path(buf).parent_path();
			}
		}

		std::vector<std::pair<std::string, bool>> listed;  // name, enabled — top line first

		const auto modlist = profileDir_.empty() ? std::filesystem::path{} : profileDir_ / "modlist.txt";
		std::error_code ec;
		if (!modlist.empty() && std::filesystem::exists(modlist, ec)) {
			std::ifstream file(modlist);
			std::string   line;
			while (std::getline(file, line)) {
				auto trimmed = FormUtils::Trim(line);
				if (trimmed.empty() || trimmed.front() == '#') {
					continue;
				}
				const char marker = trimmed.front();
				// '*' marks unmanaged/Creation Club entries — they own no mod folder.
				if (marker == '*') {
					continue;
				}
				auto name = FormUtils::Trim(std::string_view(trimmed).substr(1));
				if (name.empty() || name.ends_with("_separator")) {
					continue;
				}
				listed.emplace_back(std::move(name), marker == '+');
			}
		} else {
			logger::warn("[ModIndex] No modlist.txt found; falling back to an alphabetical scan of '{}' "
						 "(overwrite order will be approximate).",
				FormUtils::PathToUtf8(modsDir_));
			std::vector<std::string> names;
			for (const auto& entry : std::filesystem::directory_iterator(modsDir_, ec)) {
				if (!ec && entry.is_directory(ec)) {
					names.push_back(FormUtils::PathToUtf8(entry.path().filename()));
				}
			}
			std::ranges::sort(names);
			// Alphabetical: last wins, so reverse into "top line first" order.
			for (auto it = names.rbegin(); it != names.rend(); ++it) {
				listed.emplace_back(*it, true);
			}
		}

		// modlist.txt is stored highest-priority-first; invert into ascending priority.
		const int count = static_cast<int>(listed.size());
		mods_.reserve(listed.size());
		for (int i = 0; i < count; ++i) {
			const auto& [name, enabled] = listed[static_cast<std::size_t>(i)];
			ModEntry entry;
			entry.name = name;
			entry.path = modsDir_ / Utf8ToPath(name);
			entry.priority = count - i;  // top line -> highest number
			entry.enabled = enabled;
			if (DirExists(entry.path)) {
				mods_.push_back(std::move(entry));
			}
		}

		logger::info("[ModIndex] Loaded {} mod folders from '{}'.", mods_.size(), FormUtils::PathToUtf8(modlist));
	}

	std::vector<AssetProvider> ModIndex::FindProviders(std::string_view a_relativePath) const
	{
		std::vector<AssetProvider> out;
		if (!ready_ || a_relativePath.empty()) {
			return out;
		}

		// Normalise to backslashes without a leading separator.
		std::string rel{ a_relativePath };
		std::ranges::replace(rel, '/', '\\');
		while (!rel.empty() && rel.front() == '\\') {
			rel.erase(rel.begin());
		}
		if (rel.empty()) {
			return out;
		}

		const auto cacheKey = FormUtils::ToLower(rel);
		{
			std::scoped_lock lock(cacheMutex_);
			if (const auto it = cache_.find(cacheKey); it != cache_.end()) {
				return it->second;
			}
		}

		const auto relPath = Utf8ToPath(rel);
		std::error_code ec;

		const bool indexed = LooseIndex::GetSingleton()->IsReady();  // read once: it can turn ready mid-call
		if (indexed) {
			// Overwrite and every enabled mod folder, from the in-memory index.
			for (auto& f : LooseIndex::GetSingleton()->Find(rel)) {
				AssetProvider p;
				p.modName = std::move(f.modName);
				p.realPath = std::move(f.realPath);
				p.priority = f.priority;
				p.fileSize = f.fileSize;
				out.push_back(std::move(p));
			}
		} else if (!overwriteDir_.empty()) {
			// The overwrite folder always sits on top of every mod.
			const auto candidate = overwriteDir_ / relPath;
			if (std::filesystem::is_regular_file(candidate, ec)) {
				AssetProvider p;
				p.modName = "<Overwrite>";
				p.realPath = candidate;
				p.priority = std::numeric_limits<int>::max();
				p.fileSize = std::filesystem::file_size(candidate, ec);
				out.push_back(std::move(p));
			}
		}

		for (const auto& mod : mods_) {
			if (indexed) {
				break;  // the index already listed the mod folders
			}
			if (!mod.enabled) {
				continue;
			}
			const auto candidate = mod.path / relPath;
			if (!std::filesystem::is_regular_file(candidate, ec)) {
				continue;
			}
			AssetProvider p;
			p.modName = mod.name;
			p.realPath = candidate;
			p.priority = mod.priority;
			p.fileSize = std::filesystem::file_size(candidate, ec);
			out.push_back(std::move(p));
		}

		// Base game loose files sit below every mod — but only when they are really
		// there. Vanilla assets live in BSAs, so a hit here is almost always USVFS
		// handing us a mod's file under the game's Data path.
		if (!gameDir_.empty()) {
			const auto candidate = gameDir_ / "Data" / relPath;
			if (std::filesystem::is_regular_file(candidate, ec)) {
				bool genuine = false;
				if (const auto real = ResolveRealPath(candidate); real) {
					const auto realStr = FormUtils::ToLower(FormUtils::PathToUtf8(*real));
					const auto gameStr = FormUtils::ToLower(FormUtils::PathToUtf8(gameDir_));
					genuine = realStr.starts_with(gameStr);
					if (!genuine) {
						logger::debug("[ModIndex] Ignoring virtualised '{}' — it really lives at '{}'.",
							FormUtils::PathToUtf8(candidate), FormUtils::PathToUtf8(*real));
					}
				}
				if (genuine) {
					AssetProvider p;
					p.modName = "<Base Game (loose)>";
					p.realPath = candidate;
					p.priority = 0;
					p.fileSize = std::filesystem::file_size(candidate, ec);
					out.push_back(std::move(p));
				}
			}
		}

		const auto bsaHits = Assets::BsaIndex::GetSingleton()->FindProviders(a_relativePath);
		const std::size_t looseCount = out.size();
		for (const auto& hit : bsaHits) {
			AssetProvider p;
			p.modName = hit.ownerMod;
			p.realPath = hit.archivePath;
			p.priority = hit.modPriority;
			p.fileSize = hit.fileSize;
			p.isFromBsa = true;
			p.bsaName = hit.archiveName;
			p.bsaRank = hit.archiveRank;
			p.bsaLocation = hit;
			out.push_back(std::move(p));
		}

		// Archive Invalidation: loose files always outrank BSA entries; within each
		// tier sort descending by MO2 priority (loose) or SSE archive rank (BSA).
		std::ranges::stable_sort(out, [](const AssetProvider& a, const AssetProvider& b) {
			if (a.isFromBsa != b.isFromBsa) {
				return !a.isFromBsa;
			}
			if (!a.isFromBsa) {
				return a.priority > b.priority;
			}
			return a.bsaRank > b.bsaRank;
		});
		if (!out.empty()) {
			out.front().isWinner = true;
			const auto& win = out.front();
			logger::info("[ModIndex] Resolve '{}': providers={} (loose={}, bsa={}) | WINNER={} '{}'{}",
				a_relativePath,
				out.size(),
				looseCount,
				bsaHits.size(),
				win.isFromBsa ? "BSA" : "LOOSE",
				win.modName,
				win.isFromBsa ?
					std::format(" [{} rank={}]", win.bsaName, win.bsaRank) :
					std::format(" [prio={}]", win.priority));
		} else {
			logger::info("[ModIndex] Resolve '{}': 0 providers in loose mods, Stock Game, or mounted BSAs.", a_relativePath);
		}

		{
			std::scoped_lock lock(cacheMutex_);
			cache_.insert_or_assign(cacheKey, out);
		}
		return out;
	}
}
