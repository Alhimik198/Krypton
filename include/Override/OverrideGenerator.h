#pragma once

#include "BOS/BOSRuleResolver.h"

namespace Krypton::Override
{
	enum class OverrideMode
	{
		ThisReference,
		ThisBaseForm,
		CustomRule
	};

	struct OverrideValidation
	{
		bool                     valid{ false };
		std::string              error;
		std::vector<std::string> warnings;
		std::string              sectionHeader;
		std::string              lhsSpec;
		std::string              rhsSpec;
		std::string              commentLine;
		std::string              ruleLine;
		std::string              previewText;
	};

	struct SavedBosRule
	{
		std::string section;           // "[References]", "[Transforms]", "[Forms]"...
		std::string lhsSpec;
		std::string rhsSpec;
		std::string comment;
		bool        isDeleteTransform{ false };

		std::string TargetSpec() const;  // of a swap: the object alone, without what may follow it
	};

	class OverrideGenerator
	{
	public:
		static std::filesystem::path GetOutputIniPath();
		static std::filesystem::path GetBackupDir();

		static OverrideValidation ValidateAndPreview(
			const BOS::InspectionReport& a_report,
			const BOS::VariantCandidate& a_chosen,
			OverrideMode                 a_mode,
			std::string_view             a_customConditions);

		static bool SaveOverride(
			const BOS::InspectionReport& a_report,
			const BOS::VariantCandidate& a_chosen,
			OverrideMode                 a_mode,
			std::string_view             a_customConditions,
			std::string&                 a_outMessage);

		// Appends/updates `[Transforms]` `RefSpec|posA(x,y,-30000.0),flags(0x00000800)`
		// matching In-Game Patcher / BOS deletion semantics.
		static bool SaveDisableTransform(
			RE::TESObjectREFR* a_ref,
			std::string&       a_outMessage);

		// Removes a previously written disable transform for `a_ref` from `[Transforms]`.
		// A deletion carried by the plugin of an exported project leaves the BOS file, and comes back into it.
		static bool HandOverDelete(std::string_view a_refSpec, std::string& a_outMessage);
		static bool TakeBackDelete(std::string_view a_refSpec, std::string_view a_label, const std::optional<RE::NiPoint3>& a_at, std::string& a_outMessage);

		static bool RemoveDisableTransform(
			std::string_view a_refBosSpec,
			std::string&     a_outMessage);

		static std::vector<SavedBosRule>   ListSavedRules();
		static std::optional<SavedBosRule> FindRule(std::string_view a_sectionHeader, std::string_view a_lhsSpec);
		// Undo and redo: makes the rule equal a_state, nullopt = no rule.
		static bool PutRule(std::string_view a_sectionHeader, std::string_view a_lhsSpec, const std::optional<SavedBosRule>& a_state, std::string& a_outMessage);
		static bool RemoveRule(
			std::string_view a_sectionHeader,
			std::string_view a_lhsSpec,
			std::string&     a_outMessage);
	};
}
