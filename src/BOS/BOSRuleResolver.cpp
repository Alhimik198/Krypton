#include "BOS/BOSRuleResolver.h"
#include "Runtime/BaseFormManager.h"
#include "Runtime/EffectCommon.h"
#include "Utils/FormUtils.h"

namespace Krypton::BOS
{
	const char* CertaintyToString(Certainty a_c)
	{
		switch (a_c) {
		case Certainty::ConfirmedRuntimeAndINI:
			return "Confirmed (Runtime + INI)";
		case Certainty::ConfirmedRuntimeOnly:
			return "Confirmed (Runtime Hook)";
		case Certainty::InferredFromINI:
			return "Inferred from INI";
		case Certainty::CandidateOnly:
			return "Candidate Only";
		case Certainty::Unobserved:
			return "Not Swapped / Unobserved";
		default:
			return "Unknown";
		}
	}

	BOSRuleResolver* BOSRuleResolver::GetSingleton()
	{
		static BOSRuleResolver instance;
		return &instance;
	}

	bool BOSRuleResolver::EvaluateSingleCondition(std::string_view a_cond, const RE::TESObjectREFR* a_ref, const RE::TESForm* a_base)
	{
		if (!a_ref) {
			return false;
		}
		const std::string cond = FormUtils::Trim(a_cond);
		if (cond.empty()) {
			return true;
		}

		const auto* cell = a_ref->GetParentCell();
		if (!cell) {
			cell = a_ref->GetSaveParentCell();
		}
		const auto* world = a_ref->GetWorldspace();
		const auto* loc = cell ? cell->GetLocation() : nullptr;
		if (!loc) {
			loc = a_ref->GetEditorLocation();
		}

		if (const auto formID = FormUtils::ResolveFormSpec(cond); formID != 0) {
			if (const auto* form = RE::TESForm::LookupByID(formID); form) {
				switch (form->GetFormType()) {
				case RE::FormType::Location:
					{
						const auto* targetLoc = form->As<RE::BGSLocation>();
						return loc && targetLoc && (loc == targetLoc || loc->IsParent(targetLoc));
					}
				case RE::FormType::Region:
					{
						const auto* targetReg = form->As<RE::TESRegion>();
						if (cell && targetReg) {
							if (const auto* xRegList = cell->extraList.GetByType<RE::ExtraRegionList>(); xRegList && xRegList->list) {
								for (const auto* r : *xRegList->list) {
									if (r == targetReg) {
										return true;
									}
								}
							}
						}
						return false;
					}
				case RE::FormType::Keyword:
					{
						const auto* kw = form->As<RE::BGSKeyword>();
						if (!kw) {
							return false;
						}
						if (loc && loc->HasKeyword(kw)) {
							return true;
						}
						if (a_ref->HasKeyword(kw)) {
							return true;
						}
						if (a_base) {
							if (const auto* kwForm = a_base->As<RE::BGSKeywordForm>(); kwForm && kwForm->HasKeyword(kw)) {
								return true;
							}
						}
						return false;
					}
				case RE::FormType::Cell:
					return cell == form;
				case RE::FormType::WorldSpace:
					{
						const auto* targetWorld = form->As<RE::TESWorldSpace>();
						return world && targetWorld && (world == targetWorld || world->parentWorld == targetWorld);
					}
				default:
					return false;
				}
			}
		}

		// String fallback (Cell EditorID / Location Keyword String / Base Keyword String)
		if (cell) {
			const auto cellEdid = FormUtils::GetEditorID(cell);
			if (!cellEdid.empty() && FormUtils::IEquals(cellEdid, cond)) {
				return true;
			}
		}
		if (loc && loc->HasKeywordString(cond)) {
			return true;
		}
		if (a_base) {
			if (const auto* kwForm = a_base->As<RE::BGSKeywordForm>(); kwForm && kwForm->HasKeywordString(cond)) {
				return true;
			}
		}
		return false;
	}

	bool BOSRuleResolver::EvaluateConditions(const BOSRule& a_rule, const RE::TESObjectREFR* a_ref, const RE::TESForm* a_base) const
	{
		for (const auto& neg : a_rule.negConditions) {
			if (EvaluateSingleCondition(neg, a_ref, a_base)) {
				return false;
			}
		}
		if (!a_rule.posConditions.empty()) {
			const bool anyPos = std::any_of(a_rule.posConditions.begin(), a_rule.posConditions.end(), [&](const auto& pos) {
				return EvaluateSingleCondition(pos, a_ref, a_base);
			});
			if (!anyPos) {
				return false;
			}
		}
		return true;
	}

	VariantCandidate BOSRuleResolver::MakeCandidateFromForm(const RE::TESForm* a_form)
	{
		VariantCandidate c;
		if (!a_form) {
			return c;
		}
		c.formID = a_form->GetFormID();
		c.editorID = FormUtils::GetEditorID(a_form);
		c.displayName = FormUtils::GetDisplayName(a_form);
		c.pluginName = FormUtils::GetPluginName(a_form);
		c.bosSpec = FormUtils::FormatBosFormSpec(a_form);
		c.modelPath = FormUtils::GetModelPath(a_form);
		return c;
	}

	RE::FormID BOSRuleResolver::PluginBaseOf(const RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) {
			return 0;
		}
		// Seen when the game loaded it, or before our own first change, or never changed.
		if (const auto obs = BOSRuntimeTracker::GetSingleton()->GetObservation(a_ref->GetFormID()); obs && obs->originalBaseID != 0) {
			return obs->originalBaseID;
		}
		if (const auto first = Runtime::BaseFormManager::FirstBaseOf(a_ref->GetFormID()); first != 0) {
			return first;
		}
		const auto* base = a_ref->GetBaseObject();
		return base ? base->GetFormID() : 0;
	}

	BosOutcome BOSRuleResolver::Predict(const RE::TESObjectREFR* a_ref) const
	{
		BosOutcome out;
		out.baseID = PluginBaseOf(a_ref);
		const auto* plugin = RE::TESForm::LookupByID(out.baseID);
		if (!a_ref || !plugin) {
			return out;
		}
		const auto* parser = BOSConfigParser::GetSingleton();
		const auto  refID = a_ref->GetFormID();
		const auto  ownName = FormUtils::PathToUtf8(Runtime::GetBosFilePath().filename());
		// The rules of other mods do not change while the game runs: without ours in the way at the start,
		// what the object was given then is what they give, chance included.
		RE::FormID given = 0;
		if (!parser->HadOwnAtStart(refID) && !parser->HadOwnAtStart(out.baseID)) {
			const auto obs = BOSRuntimeTracker::GetSingleton()->GetObservation(refID);
			given = obs && obs->postBosBaseID != 0 ? obs->postBosBaseID : out.baseID;
		}

		// Its order: references, conditional forms, forms; in each the last file by name first. Conditional ones of one
		// file go by the text of their condition.
		std::vector<BOSRule> refs = a_ref->IsDynamicForm() ? std::vector<BOSRule>{} : parser->GetReferenceRules(refID);
		std::vector<BOSRule> conditional, plain;
		for (auto& r : parser->GetFormRules(out.baseID)) {
			(r.sectionType == BOSRule::SectionType::FormsConditional ? conditional : plain).push_back(std::move(r));
		}
		std::ranges::stable_sort(refs, {}, &BOSRule::sourceIni);
		std::ranges::stable_sort(plain, {}, &BOSRule::sourceIni);
		std::ranges::stable_sort(conditional, {}, [](const BOSRule& r) { return r.sourceIni + "|" + r.rawSection; });

		for (const auto* list : { &refs, &conditional, &plain }) {
			for (auto it = list->rbegin(); it != list->rend(); ++it) {
				const auto& r = *it;
				if (r.targetFormIDs.empty() || (list == &conditional && !EvaluateConditions(r, a_ref, plugin))) {
					continue;
				}
				if (given != 0 && !FormUtils::IEquals(r.sourceIni, ownName)) {
					if (std::ranges::find(r.targetFormIDs, given) != r.targetFormIDs.end()) {
						return { given, true, r };
					}
					continue;  // not taken at the start: by its chance, or a leveled list
				}
				const auto open = r.chanceSpec.find('(');
				if (open != std::string::npos && std::strtof(r.chanceSpec.c_str() + open + 1, nullptr) < 100.0f) {
					out.sure = false;
					continue;
				}
				const bool one = std::ranges::all_of(r.targetFormIDs, [&](RE::FormID id) { return id == r.targetFormIDs.front(); });
				return { r.targetFormIDs.front(), out.sure && one, r };
			}
		}
		if (given != 0) {
			out.baseID = given;
		}
		return out;
	}

	InspectionReport BOSRuleResolver::Resolve(RE::TESObjectREFR* a_ref) const
	{
		InspectionReport report;
		if (!a_ref) {
			return report;
		}

		report.refFormID = a_ref->GetFormID();
		report.refBosSpec = FormUtils::FormatBosFormSpec(a_ref);
		report.refRuleKey = Runtime::RefKey(a_ref);
		report.refPluginName = FormUtils::GetPluginName(a_ref);
		report.isSafeToSwap = FormUtils::IsSafeSwapTarget(a_ref, report.safetyWarning);

		const auto* curBase = a_ref->GetBaseObject();
		if (!curBase) {
			return report;
		}

		report.currentBaseID = curBase->GetFormID();
		report.currentBaseSpec = FormUtils::FormatBosFormSpec(curBase);
		report.currentBasePlugin = FormUtils::GetPluginName(curBase);
		report.currentBaseEditorID = FormUtils::GetEditorID(curBase);
		report.currentModelPath = FormUtils::GetModelPath(curBase);
		report.refFormType = FormUtils::GetFormTypeName(curBase->GetFormType());
		report.objectDisplayName = FormUtils::GetDisplayName(curBase);

		const auto* tracker = BOSRuntimeTracker::GetSingleton();
		const auto  obs = tracker->GetObservation(report.refFormID);
		report.runtimeTrackerObserved = tracker->GetTotalInitItemsObserved() > 0;

		if (obs && obs->baseSwapped) {
			report.originalBaseID = obs->originalBaseID;
			report.isBosSwapped = true;
			report.swapCertainty = Certainty::ConfirmedRuntimeOnly;
		} else {
			report.originalBaseID = report.currentBaseID;
			report.isBosSwapped = false;
			report.swapCertainty = Certainty::Unobserved;
		}

		const auto* origForm = RE::TESForm::LookupByID(report.originalBaseID);
		if (!origForm) {
			origForm = curBase;
			report.originalBaseID = report.currentBaseID;
		}

		report.originalBaseSpec = FormUtils::FormatBosFormSpec(origForm);
		report.originalBasePlugin = FormUtils::GetPluginName(origForm);
		report.originalBaseEditorID = FormUtils::GetEditorID(origForm);

		const auto* parser = BOSConfigParser::GetSingleton();

		auto collectRulesForBase = [&](RE::FormID a_baseID, std::vector<BOSRule>& a_out) {
			auto r = parser->GetFormRules(a_baseID);
			a_out.insert(a_out.end(), r.begin(), r.end());
		};

		auto refRules = parser->GetReferenceRules(report.refFormID);
		std::vector<BOSRule> formRules;
		collectRulesForBase(report.originalBaseID, formRules);
		if (report.currentBaseID != report.originalBaseID) {
			collectRulesForBase(report.currentBaseID, formRules);
		}

		// Reverse graph lookup if runtime hook did not observe swap (e.g., plugin loaded late or hot-tested)
		std::vector<BOSRule> reverseRules;
		if (!report.isBosSwapped) {
			reverseRules = parser->GetRulesTargeting(report.currentBaseID);
			if (!reverseRules.empty()) {
				report.swapCertainty = Certainty::InferredFromINI;
			}
		}

		// Combine all matching rules in BOS precedence order: References -> FormsConditional -> Forms
		std::vector<BOSRule> condRules;
		std::vector<BOSRule> plainFormRules;
		for (const auto& r : formRules) {
			if (r.sectionType == BOSRule::SectionType::FormsConditional) {
				condRules.push_back(r);
			} else {
				plainFormRules.push_back(r);
			}
		}

		report.matchingRules.insert(report.matchingRules.end(), refRules.begin(), refRules.end());
		report.matchingRules.insert(report.matchingRules.end(), condRules.begin(), condRules.end());
		report.matchingRules.insert(report.matchingRules.end(), plainFormRules.begin(), plainFormRules.end());

		// Identify the applied rule matching post-BOS target (or current base)
		const RE::FormID checkTargetID = (obs && obs->baseSwapped) ? obs->postBosBaseID : report.currentBaseID;
		auto findAppliedIn = [&](const std::vector<BOSRule>& a_list, bool a_checkCond) -> std::optional<BOSRule> {
			for (auto it = a_list.rbegin(); it != a_list.rend(); ++it) {
				if (a_checkCond && !EvaluateConditions(*it, a_ref, origForm)) {
					continue;
				}
				if (std::find(it->targetFormIDs.begin(), it->targetFormIDs.end(), checkTargetID) != it->targetFormIDs.end()) {
					return *it;
				}
			}
			return std::nullopt;
		};

		if (report.isBosSwapped) {
			if (auto m = findAppliedIn(refRules, false)) {
				report.appliedRule = m;
			} else if (auto m2 = findAppliedIn(condRules, true)) {
				report.appliedRule = m2;
			} else if (auto m3 = findAppliedIn(plainFormRules, false)) {
				report.appliedRule = m3;
			}
			if (report.appliedRule) {
				report.swapCertainty = Certainty::ConfirmedRuntimeAndINI;
			}
		}

		// Build List A (Applied / Historical)
		{
			VariantCandidate origCand = MakeCandidateFromForm(origForm);
			origCand.sourceIni = "Original (ESP)";
			origCand.section = "Base";
			origCand.isOriginal = true;
			origCand.isAppliedHistory = true;
			origCand.certainty = Certainty::ConfirmedRuntimeOnly;
			report.appliedHistory.push_back(origCand);

			if (obs && obs->baseSwapped && obs->postBosBaseID != report.originalBaseID) {
				if (const auto* postForm = RE::TESForm::LookupByID(obs->postBosBaseID); postForm) {
					VariantCandidate postCand = MakeCandidateFromForm(postForm);
					postCand.isRuntimeApplied = true;
					postCand.isAppliedHistory = true;
					if (report.appliedRule) {
						postCand.sourceIni = report.appliedRule->sourceIni;
						postCand.section = report.appliedRule->rawSection;
						postCand.rawRule = report.appliedRule->rawLine;
						postCand.lineNumber = report.appliedRule->lineNumber;
						postCand.chanceStr = report.appliedRule->chanceSpec;
						postCand.certainty = Certainty::ConfirmedRuntimeAndINI;
					} else {
						postCand.sourceIni = "BOS Runtime Hook";
						postCand.section = "Runtime";
						postCand.certainty = Certainty::ConfirmedRuntimeOnly;
					}
					report.appliedHistory.push_back(std::move(postCand));
				}
			}
		}

		// Build List B (All Candidates, deduplicated by FormID)
		std::unordered_set<RE::FormID> seenIDs;
		auto addCandidate = [&](VariantCandidate a_cand) {
			if (a_cand.formID == 0 || seenIDs.contains(a_cand.formID)) {
				return;
			}
			const auto* f = RE::TESForm::LookupByID(a_cand.formID);
			if (!f || !f->IsBoundObject()) {
				return;
			}
			seenIDs.insert(a_cand.formID);
			report.allCandidates.push_back(std::move(a_cand));
		};

		// 1. Original first
		if (!report.appliedHistory.empty()) {
			addCandidate(report.appliedHistory[0]);
		}
		// 2. Runtime post-BOS second
		if (report.appliedHistory.size() > 1) {
			addCandidate(report.appliedHistory[1]);
		}
		// 3. Current base if changed later during preview/session
		if (report.currentBaseID != 0 && !seenIDs.contains(report.currentBaseID)) {
			VariantCandidate curCand = MakeCandidateFromForm(curBase);
			curCand.sourceIni = "Current In-World";
			curCand.section = "Runtime";
			curCand.certainty = Certainty::ConfirmedRuntimeOnly;
			addCandidate(std::move(curCand));
		}

		// 4. All targets from matching rules
		auto formatConds = [](const BOSRule& a_r) {
			std::string s;
			for (const auto& p : a_r.posConditions) {
				if (!s.empty()) s += ",";
				s += p;
			}
			for (const auto& n : a_r.negConditions) {
				if (!s.empty()) s += ",";
				s += "-" + n;
			}
			return s;
		};

		for (const auto& r : report.matchingRules) {
			const bool condOk = EvaluateConditions(r, a_ref, origForm);
			const auto condStr = formatConds(r);
			for (const auto tID : r.targetFormIDs) {
				const auto* tForm = RE::TESForm::LookupByID(tID);
				if (!tForm || !tForm->IsBoundObject()) {
					continue;
				}
				VariantCandidate vc = MakeCandidateFromForm(tForm);
				vc.sourceIni = r.sourceIni;
				vc.section = r.rawSection;
				vc.rawRule = r.rawLine;
				vc.lineNumber = r.lineNumber;
				vc.conditionsStr = condStr;
				vc.chanceStr = r.chanceSpec;
				vc.conditionsMatched = condOk;
				vc.certainty = (report.appliedRule && report.appliedRule->sourceIni == r.sourceIni &&
				                report.appliedRule->lineNumber == r.lineNumber && tID == checkTargetID)
				                   ? Certainty::ConfirmedRuntimeAndINI
				                   : Certainty::CandidateOnly;
				addCandidate(std::move(vc));
			}
		}

		// 5. Reverse graph neighbors (1-hop source forms from rules targeting current base)
		for (const auto& rev : reverseRules) {
			const auto* sForm = RE::TESForm::LookupByID(rev.sourceFormID);
			if (sForm && sForm->IsBoundObject()) {
				VariantCandidate vc = MakeCandidateFromForm(sForm);
				vc.sourceIni = rev.sourceIni + " (Reverse Source)";
				vc.section = rev.rawSection;
				vc.rawRule = rev.rawLine;
				vc.lineNumber = rev.lineNumber;
				vc.certainty = Certainty::InferredFromINI;
				addCandidate(std::move(vc));
			}
			for (const auto tID : rev.targetFormIDs) {
				const auto* tForm = RE::TESForm::LookupByID(tID);
				if (!tForm || !tForm->IsBoundObject()) {
					continue;
				}
				VariantCandidate vc = MakeCandidateFromForm(tForm);
				vc.sourceIni = rev.sourceIni + " (Sibling Target)";
				vc.section = rev.rawSection;
				vc.rawRule = rev.rawLine;
				vc.lineNumber = rev.lineNumber;
				vc.certainty = Certainty::CandidateOnly;
				addCandidate(std::move(vc));
			}
		}

		return report;
	}
}
