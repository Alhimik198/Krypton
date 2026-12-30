#pragma once

#include "BOS/BOSConfigParser.h"
#include "BOS/BOSRuntimeTracker.h"

namespace Krypton::BOS
{
	enum class Certainty
	{
		ConfirmedRuntimeAndINI,
		ConfirmedRuntimeOnly,
		InferredFromINI,
		CandidateOnly,
		Unobserved
	};

	const char* CertaintyToString(Certainty a_c);

	struct VariantCandidate
	{
		RE::FormID  formID{ 0 };
		std::string editorID;
		std::string displayName;
		std::string pluginName;
		std::string bosSpec;
		std::string modelPath;
		std::string sourceIni;
		std::string section;
		std::string rawRule;
		std::string conditionsStr;
		std::string chanceStr;
		int         lineNumber{ 0 };
		bool        isOriginal{ false };
		bool        isRuntimeApplied{ false };
		bool        isAppliedHistory{ false };
		bool        conditionsMatched{ true };
		Certainty   certainty{ Certainty::CandidateOnly };
	};

	struct InspectionReport
	{
		RE::FormID  refFormID{ 0 };
		std::string refBosSpec;
		std::string refRuleKey;  // Runtime::RefKey: also for objects placed with Krypton
		std::string refPluginName;
		std::string refFormType;
		std::string objectDisplayName;

		RE::FormID  originalBaseID{ 0 };
		std::string originalBaseSpec;
		std::string originalBasePlugin;
		std::string originalBaseEditorID;

		RE::FormID  currentBaseID{ 0 };
		std::string currentBaseSpec;
		std::string currentBasePlugin;
		std::string currentBaseEditorID;
		std::string currentModelPath;

		bool                           isBosSwapped{ false };
		bool                           runtimeTrackerObserved{ false };
		Certainty                      swapCertainty{ Certainty::Unobserved };
		std::optional<BOSRule>         appliedRule;
		std::vector<BOSRule>           matchingRules;
		std::vector<VariantCandidate>  appliedHistory;  // List A
		std::vector<VariantCandidate>  allCandidates;   // List B
		std::string                    safetyWarning;
		bool                           isSafeToSwap{ true };
	};

	// What Base Object Swapper makes of an object with the rules as they are in the files now.
	struct BosOutcome
	{
		RE::FormID             baseID{ 0 };
		bool                   sure{ true };  // false: a mod picks by chance, only a restart shows what
		std::optional<BOSRule> rule;          // nullopt: no rule, the object of the plugin
	};

	class BOSRuleResolver
	{
	public:
		static BOSRuleResolver* GetSingleton();

		InspectionReport Resolve(RE::TESObjectREFR* a_ref) const;
		BosOutcome       Predict(const RE::TESObjectREFR* a_ref) const;
		static RE::FormID PluginBaseOf(const RE::TESObjectREFR* a_ref);  // before any swap
		bool             EvaluateConditions(const BOSRule& a_rule, const RE::TESObjectREFR* a_ref, const RE::TESForm* a_base) const;

	private:
		BOSRuleResolver() = default;

		static bool EvaluateSingleCondition(std::string_view a_cond, const RE::TESObjectREFR* a_ref, const RE::TESForm* a_base);
		static VariantCandidate MakeCandidateFromForm(const RE::TESForm* a_form);
	};
}
