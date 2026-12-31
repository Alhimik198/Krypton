#include "Runtime/EffectCommon.h"
#include "Building/PlacementStore.h"
#include "Core/DataPlace.h"

#include "Utils/FormUtils.h"

namespace Krypton::Runtime
{
	const char* ScopeToString(EffectScope a_scope)
	{
		switch (a_scope) {
		case EffectScope::Reference:
			return "reference";
		case EffectScope::BaseForm:
			return "base";
		case EffectScope::ModelPath:
			return "model";
		default:
			return "reference";
		}
	}

	std::optional<EffectScope> ScopeFromString(std::string_view a_str)
	{
		const auto lower = FormUtils::ToLower(FormUtils::Trim(a_str));
		if (lower == "reference" || lower == "ref") {
			return EffectScope::Reference;
		}
		if (lower == "base" || lower == "baseform" || lower == "form") {
			return EffectScope::BaseForm;
		}
		if (lower == "model" || lower == "modelpath" || lower == "nif") {
			return EffectScope::ModelPath;
		}
		return std::nullopt;
	}

	const char* ConditionModeToString(ConditionMode a_mode)
	{
		switch (a_mode) {
		case ConditionMode::Always:
			return "always";
		case ConditionMode::NightOnly:
			return "night";
		case ConditionMode::DayOnly:
			return "day";
		case ConditionMode::InteriorOnly:
			return "interior";
		case ConditionMode::ExteriorOnly:
			return "exterior";
		case ConditionMode::CustomHours:
			return "hours";
		default:
			return "always";
		}
	}

	ConditionMode ConditionModeFromString(std::string_view a_str)
	{
		const auto lower = FormUtils::ToLower(FormUtils::Trim(a_str));
		if (lower == "night" || lower == "nightonly") {
			return ConditionMode::NightOnly;
		}
		if (lower == "day" || lower == "dayonly") {
			return ConditionMode::DayOnly;
		}
		if (lower == "interior" || lower == "interioronly") {
			return ConditionMode::InteriorOnly;
		}
		if (lower == "exterior" || lower == "exterioronly") {
			return ConditionMode::ExteriorOnly;
		}
		if (lower == "hours" || lower == "customhours") {
			return ConditionMode::CustomHours;
		}
		return ConditionMode::Always;
	}

	bool EvaluateCondition(const EffectCondition& a_cond, const RE::TESObjectREFR* a_ref)
	{
		if (a_cond.mode == ConditionMode::Always) {
			return true;
		}

		if (a_cond.mode == ConditionMode::InteriorOnly || a_cond.mode == ConditionMode::ExteriorOnly) {
			const auto* cell = a_ref ? a_ref->GetParentCell() : nullptr;
			if (!cell) {
				return true;
			}
			const bool isInterior = cell->IsInteriorCell();
			return a_cond.mode == ConditionMode::InteriorOnly ? isInterior : !isInterior;
		}

		const auto* cal = RE::Calendar::GetSingleton();
		if (!cal) {
			return true;
		}
		float hour = cal->GetHour();
		while (hour < 0.0f) {
			hour += 24.0f;
		}
		while (hour >= 24.0f) {
			hour -= 24.0f;
		}

		if (a_cond.mode == ConditionMode::NightOnly) {
			return hour >= 19.0f || hour < 6.0f;
		}
		if (a_cond.mode == ConditionMode::DayOnly) {
			return hour >= 6.0f && hour < 19.0f;
		}
		if (a_cond.mode == ConditionMode::CustomHours) {
			const float start = std::clamp(a_cond.startHour, 0.0f, 24.0f);
			const float end = std::clamp(a_cond.endHour, 0.0f, 24.0f);
			if (std::fabs(start - end) < 0.01f) {
				return true;
			}
			if (start < end) {
				return hour >= start && hour < end;
			}
			return hour >= start || hour < end;
		}
		return true;
	}

	std::string NormalizeModelKey(std::string_view a_modelPath)
	{
		std::string s = FormUtils::ToLower(FormUtils::Trim(a_modelPath));
		std::ranges::replace(s, '/', '\\');
		while (!s.empty() && s.front() == '\\') {
			s.erase(s.begin());
		}
		if (s.starts_with("meshes\\")) {
			s.erase(0, 7);
		}
		return s;
	}

	std::string NormalizeSpecKey(std::string_view a_spec)
	{
		return FormUtils::ToLower(FormUtils::Trim(a_spec));
	}

	bool IsPlacedKey(std::string_view a_key) { return a_key.starts_with("placed:"); }

	std::string PlacedKeyOf(const RE::TESObjectREFR* a_ref)
	{
		// Made by Krypton (FF...) or by the light plugin of its project (FE...).
		if (!a_ref || a_ref->GetFormID() < 0xFE000000) {
			return {};
		}
		const auto id = Building::PlacementStore::GetSingleton()->FindByRef(a_ref->GetFormID());
		return id ? "placed:" + FormUtils::ToLower(*id) : std::string{};
	}

	std::string RefKey(const RE::TESObjectREFR* a_ref)
	{
		auto key = PlacedKeyOf(a_ref);
		return key.empty() ? NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_ref)) : key;
	}

	std::string ResolveKeyForRef(
		EffectScope              a_scope,
		const RE::TESObjectREFR* a_ref,
		RE::FormID*              a_outFormID)
	{
		if (a_outFormID) {
			*a_outFormID = 0;
		}
		if (!a_ref) {
			return {};
		}

		if (a_scope == EffectScope::Reference) {
			if (a_outFormID) {
				*a_outFormID = a_ref->GetFormID();
			}
			return RefKey(a_ref);
		}

		const auto* base = a_ref->GetBaseObject();
		if (!base) {
			return {};
		}

		if (a_scope == EffectScope::BaseForm) {
			if (a_outFormID) {
				*a_outFormID = base->GetFormID();
			}
			return NormalizeSpecKey(FormUtils::FormatBosFormSpec(base));
		}

		return NormalizeModelKey(FormUtils::GetModelPath(base));
	}

	bool RefMatchesRule(
		const RE::TESObjectREFR* a_ref,
		EffectScope              a_scope,
		std::string_view         a_normKey,
		RE::FormID               a_formID)
	{
		if (!a_ref) {
			return false;
		}
		if (a_scope == EffectScope::Reference) {
			if (IsPlacedKey(a_normKey)) {
				return PlacedKeyOf(a_ref) == a_normKey;  // its form id changes from session to session
			}
			return (a_formID != 0 && a_ref->GetFormID() == a_formID) ||
				   (!a_normKey.empty() && NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_ref)) == a_normKey);
		}
		const auto* base = a_ref->GetBaseObject();
		if (!base) {
			return false;
		}
		if (a_scope == EffectScope::BaseForm) {
			return (a_formID != 0 && base->GetFormID() == a_formID) ||
				   (!a_normKey.empty() && NormalizeSpecKey(FormUtils::FormatBosFormSpec(base)) == a_normKey);
		}
		return !a_normKey.empty() && NormalizeModelKey(FormUtils::GetModelPath(base)) == a_normKey;
	}

	std::filesystem::path GetKryptonDataDir()
	{
		return Core::DataPlace::WorkDir();
	}

	std::filesystem::path GetBosFilePath() { return Core::DataPlace::BosFile(); }
	std::filesystem::path GetKryptonSettingsDir() { return Core::DataPlace::SettingsDir(); }

	std::filesystem::path GetKryptonBackupDir()
	{
		return GetKryptonDataDir() / "Backups";
	}

	namespace
	{
		struct KnownBackupSpec
		{
			const char* prefix;
			const char* targetDisplay;
			bool        inDataRoot;
		};

		constexpr KnownBackupSpec kBackupSpecs[] = {
			{ "zz_Krypton_SWAP", "zz_Krypton_SWAP.ini", true },
			{ "Krypton_Meshes", "Krypton_Meshes.ini", false },
			{ "Krypton_Lights", "Krypton_Lights.json", false },
			{ "Krypton_Vfx", "Krypton_Vfx.json", false },
			{ "Krypton_Materials", "Krypton_Materials.json", false },
			{ "Krypton_Shaders", "Krypton_Shaders.json", false },
			{ "Krypton_Sounds", "Krypton_Sounds.json", false },
			{ "Krypton_Transforms", "Krypton_Transforms.json", false },
			{ "Krypton_Items", "Krypton_Items.json", false },
			{ "Krypton_Library", "Krypton_Library.json", false },
			{ "Krypton_Bookmarks", "Krypton_Bookmarks.json", false }
		};

		std::string FormatFileTimeLabel(const std::filesystem::file_time_type& a_ft, std::int64_t& a_outEpochMs)
		{
			using namespace std::chrono;
			const auto sysTp = clock_cast<system_clock>(a_ft);
			a_outEpochMs = duration_cast<milliseconds>(sysTp.time_since_epoch()).count();
			const auto t = system_clock::to_time_t(sysTp);
			std::tm    tmBuf{};
			localtime_s(&tmBuf, &t);
			return std::format("{:04d}-{:02d}-{:02d} {:02d}:{:02d}:{:02d}",
				tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
				tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
		}

		std::string TryParseTimestampToken(std::string_view a_token, std::int64_t a_fallbackEpochMs, const std::filesystem::file_time_type& a_ft)
		{
			// New format: YYYYMMDD_HHMMSS or YYYYMMDD_HHMMSS_mmm
			if (a_token.size() >= 15 && a_token[8] == '_' &&
				std::all_of(a_token.begin(), a_token.begin() + 8, [](unsigned char c) { return std::isdigit(c) != 0; }) &&
				std::all_of(a_token.begin() + 9, a_token.begin() + 15, [](unsigned char c) { return std::isdigit(c) != 0; })) {
				return std::format("{}-{}-{} {}:{}:{}",
					a_token.substr(0, 4), a_token.substr(4, 2), a_token.substr(6, 2),
					a_token.substr(9, 2), a_token.substr(11, 2), a_token.substr(13, 2));
			}
			std::int64_t dummy = a_fallbackEpochMs;
			return FormatFileTimeLabel(a_ft, dummy);
		}

		bool ParseBackupFilename(
			std::string_view a_fileName,
			std::string&     a_outPrefix,
			std::string&     a_outTargetDisplay,
			std::string&     a_outToken)
		{
			if (!FormUtils::EndsWithIgnoreCase(a_fileName, ".bak")) {
				return false;
			}
			// Legacy format: Krypton_Meshes_<ts>.ini.bak
			if (a_fileName.starts_with("Krypton_Meshes_") && a_fileName.size() > 15) {
				a_outPrefix = "Krypton_Meshes";
				a_outTargetDisplay = "Krypton_Meshes.ini";
				const auto dotIni = a_fileName.find(".ini");
				a_outToken = dotIni != std::string_view::npos && dotIni > 15 ?
								 std::string(a_fileName.substr(15, dotIni - 15)) :
								 std::string{};
				return true;
			}

			// Standard format: <prefix>.<timestamp>.bak
			const auto withoutBak = a_fileName.substr(0, a_fileName.size() - 4);
			const auto dot = withoutBak.rfind('.');
			if (dot == std::string_view::npos || dot == 0) {
				return false;
			}
			a_outPrefix = std::string(withoutBak.substr(0, dot));
			a_outToken = std::string(withoutBak.substr(dot + 1));

			for (const auto& s : kBackupSpecs) {
				if (FormUtils::IEquals(a_outPrefix, s.prefix)) {
					a_outPrefix = s.prefix;
					a_outTargetDisplay = s.targetDisplay;
					return true;
				}
			}
			a_outTargetDisplay = a_outPrefix;
			return true;
		}
	}

	std::filesystem::path ResolveTargetPathForBackupPrefix(std::string_view a_prefix)
	{
		for (const auto& s : kBackupSpecs) {
			if (FormUtils::IEquals(a_prefix, s.prefix)) {
				return s.inDataRoot ?
						   GetBosFilePath() :
						   (GetKryptonDataDir() / s.targetDisplay);
			}
		}
		return {};
	}

	std::vector<BackupEntry> ListBackups()
	{
		std::vector<BackupEntry> out;
		const auto               dir = GetKryptonBackupDir();
		std::error_code          ec;
		if (!std::filesystem::exists(dir, ec)) {
			return out;
		}

		for (const auto& it : std::filesystem::directory_iterator(dir, ec)) {
			if (!it.is_regular_file(ec)) {
				continue;
			}
			const auto fname = FormUtils::PathToUtf8(it.path().filename());
			std::string prefix, targetDisp, token;
			if (!ParseBackupFilename(fname, prefix, targetDisp, token)) {
				continue;
			}
			BackupEntry entry;
			entry.filePath = it.path();
			entry.fileName = fname;
			entry.prefix = std::move(prefix);
			entry.targetDisplay = std::move(targetDisp);
			entry.sizeBytes = it.file_size(ec);
			const auto ftime = it.last_write_time(ec);
			if (!ec) {
				entry.timestampLabel = TryParseTimestampToken(token, 0, ftime);
				std::int64_t ms = 0;
				FormatFileTimeLabel(ftime, ms);
				entry.sortEpochMs = ms;
			}
			ec.clear();
			out.push_back(std::move(entry));
		}

		std::ranges::sort(out, [](const BackupEntry& a, const BackupEntry& b) {
			if (a.sortEpochMs != b.sortEpochMs) {
				return a.sortEpochMs > b.sortEpochMs;
			}
			return a.fileName > b.fileName;
		});
		return out;
	}

	std::size_t PruneBackupsForPrefix(
		const std::filesystem::path& a_backupDir,
		std::string_view             a_prefix,
		std::size_t                  a_keepCount)
	{
		if (a_prefix.empty()) {
			return 0;
		}
		std::error_code ec;
		if (!std::filesystem::exists(a_backupDir, ec)) {
			return 0;
		}

		std::vector<BackupEntry> matching;
		for (const auto& it : std::filesystem::directory_iterator(a_backupDir, ec)) {
			if (!it.is_regular_file(ec)) {
				continue;
			}
			const auto fname = FormUtils::PathToUtf8(it.path().filename());
			std::string prefix, targetDisp, token;
			if (!ParseBackupFilename(fname, prefix, targetDisp, token) || !FormUtils::IEquals(prefix, a_prefix)) {
				continue;
			}
			BackupEntry e;
			e.filePath = it.path();
			e.fileName = fname;
			const auto ftime = it.last_write_time(ec);
			if (!ec) {
				FormatFileTimeLabel(ftime, e.sortEpochMs);
			}
			ec.clear();
			matching.push_back(std::move(e));
		}

		if (matching.size() <= a_keepCount) {
			return 0;
		}

		std::ranges::sort(matching, [](const BackupEntry& a, const BackupEntry& b) {
			if (a.sortEpochMs != b.sortEpochMs) {
				return a.sortEpochMs > b.sortEpochMs;
			}
			return a.fileName > b.fileName;
		});

		std::size_t removed = 0;
		for (std::size_t i = a_keepCount; i < matching.size(); ++i) {
			if (std::filesystem::remove(matching[i].filePath, ec) && !ec) {
				++removed;
			}
			ec.clear();
		}
		return removed;
	}

	std::size_t PruneAllBackups(std::size_t a_keepPerPrefix)
	{
		const auto all = ListBackups();
		std::unordered_map<std::string, std::size_t> countsByPrefix;
		std::error_code                              ec;
		std::size_t                                  removed = 0;

		for (const auto& entry : all) {
			auto& cnt = countsByPrefix[FormUtils::ToLower(entry.prefix)];
			if (cnt < a_keepPerPrefix) {
				++cnt;
				continue;
			}
			if (std::filesystem::remove(entry.filePath, ec) && !ec) {
				++removed;
			}
			ec.clear();
		}
		if (removed > 0) {
			logger::info("[Backups] Pruned {} old backup file(s) (keeping {} per file).", removed, a_keepPerPrefix);
		}
		return removed;
	}

	bool RestoreBackupFile(
		const std::filesystem::path& a_backupPath,
		std::string_view             a_prefix,
		std::string&                 a_outMessage)
	{
		const auto targetPath = ResolveTargetPathForBackupPrefix(a_prefix);
		if (targetPath.empty()) {
			a_outMessage = std::format("Unknown backup target '{}'.", a_prefix);
			return false;
		}

		std::error_code ec;
		if (!std::filesystem::exists(a_backupPath, ec)) {
			a_outMessage = std::format("Backup file missing: '{}'.", FormUtils::PathToUtf8(a_backupPath));
			return false;
		}

		std::ifstream ifs(a_backupPath, std::ios::binary);
		if (!ifs) {
			a_outMessage = std::format("Cannot open backup '{}'.", FormUtils::PathToUtf8(a_backupPath));
			return false;
		}
		std::ostringstream ss;
		ss << ifs.rdbuf();
		const std::string content = ss.str();
		if (content.empty()) {
			a_outMessage = std::format("Refusing to restore empty backup '{}'.", FormUtils::PathToUtf8(a_backupPath.filename()));
			return false;
		}

		if (!WriteTextAtomicWithBackup(targetPath, GetKryptonBackupDir(), a_prefix, content, a_outMessage)) {
			return false;
		}

		a_outMessage = std::format("Restored {} from '{}'",
			FormUtils::PathToUtf8(targetPath.filename()),
			FormUtils::PathToUtf8(a_backupPath.filename()));
		logger::info("[Backups] {}", a_outMessage);
		return true;
	}

	static bool WriteTextAtomicImpl(
		const std::filesystem::path& a_path,
		const std::filesystem::path& a_backupDir,
		std::string_view             a_backupPrefix,
		std::string_view             a_content,
		std::string&                 a_outError)
	{
		std::error_code ec;
		if (a_path.has_parent_path()) {
			std::filesystem::create_directories(a_path.parent_path(), ec);
			if (ec) {
				a_outError = std::format("Cannot create '{}': {}", FormUtils::PathToUtf8(a_path.parent_path()), ec.message());
				return false;
			}
		}

		if (std::filesystem::exists(a_path, ec) && !a_backupDir.empty()) {
			std::filesystem::create_directories(a_backupDir, ec);
			if (!ec) {
				const auto bak = a_backupDir / std::format("{}.{}.bak", a_backupPrefix, FormUtils::FormatFilenameTimestampNow());
				std::filesystem::copy_file(a_path, bak, std::filesystem::copy_options::overwrite_existing, ec);
				if (ec) {
					logger::warn("[Backups] Failed creating backup '{}': {}", FormUtils::PathToUtf8(bak), ec.message());
				} else {
					PruneBackupsForPrefix(a_backupDir, a_backupPrefix, 20);
				}
			}
			ec.clear();
		}

		auto tmpPath = a_path;
		tmpPath += L".tmp";
		{
			std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
			if (!ofs) {
				a_outError = std::format("Failed opening '{}'.", FormUtils::PathToUtf8(tmpPath));
				return false;
			}
			ofs.write(a_content.data(), static_cast<std::streamsize>(a_content.size()));
			ofs.flush();
			if (!ofs.good()) {
				std::filesystem::remove(tmpPath, ec);
				a_outError = std::format("Failed writing '{}'.", FormUtils::PathToUtf8(a_path));
				return false;
			}
		}

		if (!::MoveFileExW(tmpPath.c_str(), a_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
			const auto err = ::GetLastError();
			std::filesystem::remove(tmpPath, ec);
			a_outError = std::format("Atomic replace failed for '{}' (Win32 error {}).", FormUtils::PathToUtf8(a_path), err);
			return false;
		}
		return true;
	}

	// Every rule / config file Krypton saves goes through here: one log line per write.
	bool WriteTextAtomicWithBackup(
		const std::filesystem::path& a_path,
		const std::filesystem::path& a_backupDir,
		std::string_view             a_backupPrefix,
		std::string_view             a_content,
		std::string&                 a_outError)
	{
		if (!Core::DataPlace::CanWrite()) {
			a_outError = Core::DataPlace::kOffText;
			return false;
		}
		std::error_code ec;
		const bool      existed = std::filesystem::exists(a_path, ec);
		if (!WriteTextAtomicImpl(a_path, a_backupDir, a_backupPrefix, a_content, a_outError)) {
			logger::error("[Save] FAILED to write '{}': {}", FormUtils::PathToUtf8(a_path), a_outError);
			return false;
		}
		logger::info("[Save] Wrote '{}' ({} bytes{}).", FormUtils::PathToUtf8(a_path), a_content.size(),
			existed ? (a_backupDir.empty() ? ", replaced" : ", previous version backed up") : ", new file");
		if (a_path == GetBosFilePath()) {
			Core::DataPlace::AfterBosWrite();
		}
		return true;
	}

	std::filesystem::path QuarantineBrokenConfig(const std::filesystem::path& a_path, std::string_view a_reason)
	{
		std::error_code ec;
		if (!std::filesystem::exists(a_path, ec)) {
			return {};
		}
		auto target = a_path;
		target.replace_filename(std::format("{}.broken-{}{}",
			FormUtils::PathToUtf8(a_path.stem()),
			FormUtils::FormatFilenameTimestampNow(),
			FormUtils::PathToUtf8(a_path.extension())));
		std::filesystem::rename(a_path, target, ec);
		if (ec) {
			logger::error("[Config] '{}' is unreadable ({}) and could not be moved aside: {}. "
						  "Saving a rule of this kind will overwrite it (a backup is still taken).",
				FormUtils::PathToUtf8(a_path), a_reason, ec.message());
			return {};
		}
		logger::error("[Config] '{}' is unreadable ({}); moved to '{}' so it is not overwritten. "
					  "Fix it and rename it back, or restore a backup.",
			FormUtils::PathToUtf8(a_path), a_reason, FormUtils::PathToUtf8(target.filename()));
		return target;
	}
}
