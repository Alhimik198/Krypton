#pragma once

namespace Krypton::BOS
{
	struct BOSRule
	{
		enum class SectionType
		{
			References,
			Forms,
			FormsConditional,
			Transforms
		};

		SectionType              sectionType{ SectionType::Forms };
		std::string              sourceIni;
		std::string              fullPath;
		int                      lineNumber{ 0 };
		std::string              rawSection;
		std::string              rawLine;
		std::vector<std::string> posConditions;
		std::vector<std::string> negConditions;
		RE::FormID               sourceFormID{ 0 };
		std::string              sourceSpec;
		std::vector<RE::FormID>  targetFormIDs;
		std::vector<std::string> targetSpecs;
		std::string              propertiesSpec;
		std::string              chanceSpec;
	};

	class BOSConfigParser
	{
	public:
		static BOSConfigParser* GetSingleton();

		void LoadAll(const std::filesystem::path& a_dataDir = "Data");

		std::vector<BOSRule> GetReferenceRules(RE::FormID a_refFormID) const;
		std::vector<BOSRule> GetFormRules(RE::FormID a_baseFormID) const;
		std::vector<BOSRule> GetTransformRules(RE::FormID a_formID) const;
		// The game started with a swap rule of Krypton for this reference or base object: what it was given then is ours.
		bool                 HadOwnAtStart(RE::FormID a_formID) const;
		std::vector<BOSRule> GetRulesTargeting(RE::FormID a_targetFormID) const;

		std::size_t GetIniCount() const;
		std::size_t GetRuleCount() const;
		std::vector<std::string> GetLoadedIniNames() const;

	private:
		BOSConfigParser() = default;

		void ParseFile(const std::filesystem::path& a_path);
		static std::string StripWeightSuffix(std::string_view a_token);

		mutable std::shared_mutex                       mutex_;
		std::optional<std::unordered_set<RE::FormID>>   ownAtStart_;  // set by the first LoadAll()
		std::vector<std::string>                        loadedInis_;
		std::vector<BOSRule>                            rules_;
		std::unordered_map<RE::FormID, std::vector<std::size_t>> refRules_;
		std::unordered_map<RE::FormID, std::vector<std::size_t>> formRules_;
		std::unordered_map<RE::FormID, std::vector<std::size_t>> transformRules_;
		std::unordered_map<RE::FormID, std::vector<std::size_t>> targetIndex_;
	};
}
