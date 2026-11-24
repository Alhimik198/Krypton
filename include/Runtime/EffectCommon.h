#pragma once

namespace Krypton::Runtime
{
	enum class EffectScope
	{
		Reference = 0,
		BaseForm = 1,
		ModelPath = 2
	};

	enum class ConditionMode
	{
		Always = 0,
		NightOnly = 1,
		DayOnly = 2,
		InteriorOnly = 3,
		ExteriorOnly = 4,
		CustomHours = 5
	};

	struct EffectCondition
	{
		ConditionMode mode{ ConditionMode::Always };
		float         startHour{ 19.0f };
		float         endHour{ 6.0f };

		bool IsUnconditional() const { return mode == ConditionMode::Always; }
		bool operator==(const EffectCondition&) const = default;
	};

	const char*                  ScopeToString(EffectScope a_scope);
	std::optional<EffectScope>   ScopeFromString(std::string_view a_str);
	const char*                  ConditionModeToString(ConditionMode a_mode);
	ConditionMode                ConditionModeFromString(std::string_view a_str);
	bool                         EvaluateCondition(const EffectCondition& a_cond, const RE::TESObjectREFR* a_ref);

	std::string NormalizeModelKey(std::string_view a_modelPath);
	std::string NormalizeSpecKey(std::string_view a_spec);

	std::string ResolveKeyForRef(
		EffectScope              a_scope,
		const RE::TESObjectREFR* a_ref,
		RE::FormID*              a_outFormID = nullptr);

	bool RefMatchesRule(
		const RE::TESObjectREFR* a_ref,
		EffectScope              a_scope,
		std::string_view         a_normKey,
		RE::FormID               a_formID);

	struct BackupEntry
	{
		std::filesystem::path filePath;
		std::string           fileName;
		std::string           prefix;
		std::string           targetDisplay;
		std::string           timestampLabel;
		std::uintmax_t        sizeBytes{ 0 };
		std::int64_t          sortEpochMs{ 0 };
	};

	std::filesystem::path GetKryptonDataDir();
	std::filesystem::path GetKryptonBackupDir();

	std::filesystem::path    ResolveTargetPathForBackupPrefix(std::string_view a_prefix);
	std::vector<BackupEntry> ListBackups();
	std::size_t              PruneBackupsForPrefix(
					 const std::filesystem::path& a_backupDir,
					 std::string_view             a_prefix,
					 std::size_t                  a_keepCount = 20);
	std::size_t PruneAllBackups(std::size_t a_keepPerPrefix = 15);
	bool        RestoreBackupFile(
			   const std::filesystem::path& a_backupPath,
			   std::string_view             a_prefix,
			   std::string&                 a_outMessage);

	bool WriteTextAtomicWithBackup(
		const std::filesystem::path& a_path,
		const std::filesystem::path& a_backupDir,
		std::string_view             a_backupPrefix,
		std::string_view             a_content,
		std::string&                 a_outError);
}
