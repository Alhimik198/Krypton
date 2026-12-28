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

	// Key of a rule for one object. An object placed with Krypton has no number that lasts until it is exported, so its
	// rules are kept by its id in the project: "placed:<id>". The export writes them with the plugin's number.
	bool        IsPlacedKey(std::string_view a_key);
	std::string PlacedKeyOf(const RE::TESObjectREFR* a_ref);  // empty: not placed with Krypton
	std::string RefKey(const RE::TESObjectREFR* a_ref);       // the placed key, else the normalized spec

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

	// Where Krypton keeps everything the player makes (Core/DataPlace.h). No other code builds this path itself.
	// Languages come with the mod and are read from Data.
	std::filesystem::path GetKryptonDataDir();
	std::filesystem::path GetKryptonSettingsDir();  // the panel's own settings
	std::filesystem::path GetBosFilePath();  // zz_Krypton_SWAP.ini, read by Base Object Swapper from Data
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

	// Rules whose form cannot be resolved this session (plugin disabled, renamed or removed).
	// They are kept verbatim and written back on every save, so a temporarily missing plugin
	// never costs the user their edits. Items are stored as serialized JSON objects.
	class HeldRules
	{
	public:
		void Clear()
		{
			std::scoped_lock lk(m_);
			items_.clear();
		}
		void Add(std::string a_json)
		{
			std::scoped_lock lk(m_);
			items_.push_back(std::move(a_json));
		}
		std::vector<std::string> Snapshot() const
		{
			std::scoped_lock lk(m_);
			return items_;
		}
		std::size_t Count() const
		{
			std::scoped_lock lk(m_);
			return items_.size();
		}

	private:
		mutable std::mutex       m_;
		std::vector<std::string> items_;
	};

	// Moves an unreadable config aside (<name>.broken-<timestamp><ext>) so the next save cannot
	// overwrite the user's only copy with an empty rule set. Returns the new path (empty on failure).
	std::filesystem::path QuarantineBrokenConfig(const std::filesystem::path& a_path, std::string_view a_reason);
}
