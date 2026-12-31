#include "Override/OverrideGenerator.h"
#include "Building/PlacementStore.h"
#include "Building/ProjectRules.h"
#include "BOS/BOSConfigParser.h"
#include "Runtime/EffectCommon.h"
#include "Utils/FormUtils.h"

namespace Krypton::Override
{
	namespace
	{
		constexpr std::string_view kEverywhere = "Forms|-KryptonNowhere";  // "not in a place that does not exist"
	}

	std::string SavedBosRule::TargetSpec() const
	{
		return FormUtils::Trim(std::string_view(rhsSpec).substr(0, rhsSpec.find_first_of(",|")));
	}

	std::filesystem::path OverrideGenerator::GetOutputIniPath()
	{
		return Runtime::GetBosFilePath();
	}

	std::filesystem::path OverrideGenerator::GetBackupDir()
	{
		return Runtime::GetKryptonBackupDir();
	}

	OverrideValidation OverrideGenerator::ValidateAndPreview(
		const BOS::InspectionReport& a_report,
		const BOS::VariantCandidate& a_chosen,
		OverrideMode                 a_mode,
		std::string_view             a_customConditions)
	{
		OverrideValidation v;

		if (!a_report.isSafeToSwap) {
			v.error = a_report.safetyWarning.empty() ? "Target reference is blocked for swap" : a_report.safetyWarning;
			return v;
		}

		const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_report.refFormID);
		const auto* origBase = RE::TESForm::LookupByID(a_report.originalBaseID);
		const auto* chosenForm = RE::TESForm::LookupByID(a_chosen.formID);

		if (!chosenForm || !chosenForm->IsBoundObject()) {
			v.error = "Chosen target form is missing or not a BoundObject";
			return v;
		}

		if (chosenForm->IsDynamicForm()) {
			v.error = "Dynamic target form (0xFF) cannot be serialized to BOS INI";
			return v;
		}

		const std::string rhs = FormUtils::FormatBosFormSpec(chosenForm);
		if (rhs.empty()) {
			v.error = "Failed to serialize target FormID~Plugin";
			return v;
		}
		v.rhsSpec = rhs;

		if (origBase && origBase->GetFormType() != chosenForm->GetFormType()) {
			v.warnings.push_back(std::format("FormType differs: {} -> {}",
				FormUtils::GetFormTypeName(origBase->GetFormType()),
				FormUtils::GetFormTypeName(chosenForm->GetFormType())));
		}

		if (a_mode == OverrideMode::ThisReference) {
			if (!ref || ref->IsDynamicForm()) {
				v.error = "Reference is dynamic (0xFF) or missing; cannot generate [References] rule";
				return v;
			}
			v.lhsSpec = FormUtils::FormatBosFormSpec(ref);
			if (v.lhsSpec.empty()) {
				v.error = "Failed to serialize reference FormID~Plugin";
				return v;
			}
			v.sectionHeader = "[References]";

			// Warn if another mod already has a [References] rule for this ref
			const auto existingRefRules = BOS::BOSConfigParser::GetSingleton()->GetReferenceRules(a_report.refFormID);
			for (const auto& er : existingRefRules) {
				if (!FormUtils::IEquals(er.sourceIni, FormUtils::PathToUtf8(GetOutputIniPath().filename()))) {
					v.warnings.push_back(std::format("Existing [References] rule in {} (check load/alphabet order on BOS 2.6)", er.sourceIni));
					break;
				}
			}
		} else {
			if (!origBase || origBase->IsDynamicForm()) {
				v.error = "Original Base Form is dynamic or missing";
				return v;
			}
			v.lhsSpec = FormUtils::FormatBosFormSpec(origBase);
			if (v.lhsSpec.empty()) {
				v.error = "Failed to serialize Original Base FormID~Plugin";
				return v;
			}

			if (a_mode == OverrideMode::CustomRule) {
				const std::string conds = FormUtils::Trim(a_customConditions);
				if (conds.empty()) {
					v.error = "Custom Rule requires at least one condition (Location/Cell/Region/Keyword)";
					return v;
				}
				v.sectionHeader = std::format("[Forms|{}]", conds);
			} else {
				// A conditional rule beats a plain one, whatever the file. One with a condition that always holds beats
				// those of the files before ours.
				const bool beaten = std::ranges::any_of(BOS::BOSConfigParser::GetSingleton()->GetFormRules(origBase->GetFormID()), [](const BOS::BOSRule& r) {
					return r.sectionType == BOS::BOSRule::SectionType::FormsConditional &&
					       (r.rawSection == kEverywhere || !FormUtils::IEquals(r.sourceIni, FormUtils::PathToUtf8(GetOutputIniPath().filename())));
				});
				v.sectionHeader = beaten ? std::format("[{}]", kEverywhere) : "[Forms]";
			}
			if (chosenForm == origBase) {
				// "X|X" alone is refused by Base Object Swapper. A list and a property that does nothing make it valid.
				v.rhsSpec = std::format("{0},{0}|flags(0x0)", rhs);
			}
		}

		v.commentLine = std::format("; Krypton | {} -> {} | {}",
			a_report.originalBaseEditorID.empty() ? a_report.originalBaseSpec : a_report.originalBaseEditorID,
			a_chosen.editorID.empty() ? v.rhsSpec : a_chosen.editorID,
			FormUtils::FormatDateTimeNow());
		v.ruleLine = std::format("{}|{}", v.lhsSpec, v.rhsSpec);
		v.previewText = std::format("{}\n{}\n{}", v.sectionHeader, v.commentLine, v.ruleLine);
		v.valid = true;
		return v;
	}

	namespace
	{
		bool ModifyIniRule(
			const std::filesystem::path& a_iniPath,
			const std::filesystem::path& a_backupDir,
			std::string_view             a_sectionHeader,
			std::string_view             a_lhsSpec,
			std::string_view             a_commentLine,
			std::string_view             a_ruleLine,
			bool                         a_removeOnly,
			bool&                        a_outFound,
			std::string&                 a_outError)
		{
			a_outFound = false;
			std::error_code ec;

			if (a_removeOnly && !std::filesystem::exists(a_iniPath, ec)) {
				a_outError = "Override INI does not exist.";
				return false;
			}

			if (a_iniPath.has_parent_path()) {
				std::filesystem::create_directories(a_iniPath.parent_path(), ec);
			}

			std::vector<std::string> lines;
			if (std::filesystem::exists(a_iniPath, ec)) {
				std::ifstream ifs(a_iniPath);
				std::string   line;
				while (std::getline(ifs, line)) {
					if (!line.empty() && line.back() == '\r') {
						line.pop_back();
					}
					lines.push_back(std::move(line));
				}
			} else {
				lines.push_back("; Krypton BOS Runtime Editor Override INI");
				lines.push_back("; Generated automatically - compatible with Base Object Swapper");
				lines.push_back("");
			}

			const std::string targetSecLower = FormUtils::ToLower(a_sectionHeader);
			const std::string lhsLower = FormUtils::ToLower(a_lhsSpec);

			bool        inTargetSection = false;
			bool        foundSection = false;
			bool        replaced = false;
			std::size_t sectionEndIdx = lines.size();

			for (std::size_t i = 0; i < lines.size(); ++i) {
				const std::string trimmed = FormUtils::Trim(lines[i]);
				if (!trimmed.empty() && trimmed.front() == '[' && trimmed.back() == ']') {
					if (inTargetSection) {
						sectionEndIdx = i;
						inTargetSection = false;
					}
					if (FormUtils::ToLower(trimmed) == targetSecLower) {
						foundSection = true;
						inTargetSection = true;
						sectionEndIdx = i + 1;
					}
					continue;
				}

				if (inTargetSection && !trimmed.empty() && trimmed[0] != ';' && trimmed[0] != '#') {
					sectionEndIdx = i + 1;
					const auto pipe = trimmed.find('|');
					if (pipe != std::string::npos) {
						const auto existingLhs = FormUtils::ToLower(FormUtils::Trim(trimmed.substr(0, pipe)));
						if (existingLhs == lhsLower) {
							a_outFound = true;
							if (a_removeOnly) {
								lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(i));
								if (i > 0) {
									const auto prev = FormUtils::Trim(lines[i - 1]);
									if (!prev.empty() && prev[0] == ';') {
										lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(i - 1));
									}
								}
							} else {
								lines[i] = std::string(a_ruleLine);
							}
							replaced = true;
							break;
						}
					}
				}
			}

			if (a_removeOnly) {
				if (!a_outFound) {
					a_outError = std::format("No {} rule found for {} in {}", a_sectionHeader, a_lhsSpec, FormUtils::PathToUtf8(a_iniPath));
					return false;
				}
			} else if (!replaced) {
				if (foundSection) {
					std::vector<std::string> insertBlock = { std::string(a_commentLine), std::string(a_ruleLine) };
					lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(sectionEndIdx), insertBlock.begin(), insertBlock.end());
				} else {
					if (!lines.empty() && !FormUtils::Trim(lines.back()).empty()) {
						lines.emplace_back("");
					}
					lines.emplace_back(a_sectionHeader);
					lines.emplace_back(a_commentLine);
					lines.emplace_back(a_ruleLine);
				}
			}

			std::ostringstream oss;
			for (const auto& l : lines) {
				oss << l << "\r\n";
			}
			return Runtime::WriteTextAtomicWithBackup(
				a_iniPath,
				a_backupDir,
				"zz_Krypton_SWAP",
				oss.str(),
				a_outError);
		}
	}

	bool OverrideGenerator::SaveOverride(
		const BOS::InspectionReport& a_report,
		const BOS::VariantCandidate& a_chosen,
		OverrideMode                 a_mode,
		std::string_view             a_customConditions,
		std::string&                 a_outMessage)
	{
		const auto val = ValidateAndPreview(a_report, a_chosen, a_mode, a_customConditions);
		if (!val.valid) {
			a_outMessage = val.error;
			logger::error("[OverrideGenerator] Validation failed: {}", val.error);
			return false;
		}

		const auto iniPath = GetOutputIniPath();
		bool       existed = false;
		if (!ModifyIniRule(iniPath, GetBackupDir(), val.sectionHeader, val.lhsSpec, val.commentLine, val.ruleLine, false, existed, a_outMessage)) {
			return false;
		}

		a_outMessage = std::format("{} -> {}", val.lhsSpec, val.rhsSpec);
		logger::info("[OverrideGenerator] {}", a_outMessage);
		Building::ProjectRules::ChangedId(Building::ProjectRules::SwapId(val.sectionHeader, val.lhsSpec), false);
		return true;
	}

	bool OverrideGenerator::SaveDisableTransform(
		RE::TESObjectREFR* a_ref,
		std::string&       a_outMessage)
	{
		if (!a_ref) {
			a_outMessage = "Cannot persist delete rule: target reference is null.";
			return false;
		}
		if (a_ref->IsDynamicForm()) {
			a_outMessage = "Cannot persist BOS transform for dynamic (0xFF...) reference.";
			return false;
		}

		const std::string refSpec = FormUtils::FormatBosFormSpec(a_ref);
		if (refSpec.empty()) {
			a_outMessage = std::format("Failed to resolve plugin-relative FormSpec for Ref {}", FormUtils::FormatHexFormID(a_ref->GetFormID()));
			return false;
		}

		const auto        pos = a_ref->GetPosition();
		const auto*       base = a_ref->GetBaseObject();
		const std::string display = base ? FormUtils::GetDisplayName(base) : FormUtils::GetDisplayName(a_ref);
		const std::string comment = std::format("; Deleted {} ({}) at {}", display, refSpec, FormUtils::FormatDateTimeNow());
		const std::string ruleLine = std::format("{}|posA({:.2f},{:.2f},-30000.0),flags(0x00000800)", refSpec, pos.x, pos.y);
		const auto        iniPath = GetOutputIniPath();

		bool existed = false;
		if (!ModifyIniRule(iniPath, GetBackupDir(), "[Transforms]", refSpec, comment, ruleLine, false, existed, a_outMessage)) {
			return false;
		}

		a_outMessage = std::format("Deleted: {}", display);
		logger::info("[OverrideGenerator] {}", a_outMessage);
		Building::PlacementStore::GetSingleton()->ClaimEdit(refSpec, false);
		return true;
	}

	bool OverrideGenerator::HandOverDelete(std::string_view a_refSpec, std::string& a_outMessage)
	{
		bool removed = false;
		if (!ModifyIniRule(GetOutputIniPath(), GetBackupDir(), "[Transforms]", a_refSpec, "", "", true, removed, a_outMessage)) {
			logger::error("[OverrideGenerator] {} stays in the BOS file: {}", a_refSpec, a_outMessage);
			return false;
		}
		return true;
	}

	bool OverrideGenerator::TakeBackDelete(std::string_view a_refSpec, std::string_view a_label, const std::optional<RE::NiPoint3>& a_at, std::string& a_outMessage)
	{
		bool existed = false;
		return ModifyIniRule(GetOutputIniPath(), GetBackupDir(), "[Transforms]", std::string(a_refSpec),
			std::format("; Deleted {} ({}) at {}", a_label, a_refSpec, FormUtils::FormatDateTimeNow()), a_at ? std::format("{}|posA({:.2f},{:.2f},-30000.0),flags(0x00000800)", a_refSpec, a_at->x, a_at->y) : std::format("{}|flags(0x00000800)", a_refSpec), false, existed, a_outMessage);
	}

	bool OverrideGenerator::RemoveDisableTransform(
		std::string_view a_refBosSpec,
		std::string&     a_outMessage)
	{
		if (a_refBosSpec.empty()) {
			a_outMessage = "No RefSpec provided to undo delete rule.";
			return false;
		}

		const auto iniPath = GetOutputIniPath();
		bool       removed = false;
		if (!ModifyIniRule(iniPath, GetBackupDir(), "[Transforms]", a_refBosSpec, "", "", true, removed, a_outMessage)) {
			return false;
		}

		a_outMessage = std::format("Restored: {}", a_refBosSpec);
		logger::info("[OverrideGenerator] {}", a_outMessage);
		Building::PlacementStore::GetSingleton()->ClaimEdit(a_refBosSpec, true);
		return true;
	}

	std::vector<SavedBosRule> OverrideGenerator::ListSavedRules()
	{
		std::vector<SavedBosRule> out;
		const auto                iniPath = GetOutputIniPath();
		std::error_code           ec;
		if (!std::filesystem::exists(iniPath, ec)) {
			return out;
		}

		std::ifstream ifs(iniPath);
		if (!ifs.is_open()) {
			return out;
		}

		std::string line;
		std::string currentSection;
		std::string lastComment;
		while (std::getline(ifs, line)) {
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			const std::string t = FormUtils::Trim(line);
			if (t.empty()) {
				lastComment.clear();
				continue;
			}
			if (t[0] == ';' || t[0] == '#') {
				lastComment = FormUtils::Trim(std::string_view(t).substr(1));
				continue;
			}
			if (t.front() == '[' && t.back() == ']') {
				currentSection = t;
				lastComment.clear();
				continue;
			}
			const auto pipe = t.find('|');
			if (pipe == std::string::npos || currentSection.empty()) {
				lastComment.clear();
				continue;
			}

			SavedBosRule rule;
			rule.section = currentSection;
			rule.lhsSpec = FormUtils::Trim(std::string_view(t).substr(0, pipe));
			rule.rhsSpec = FormUtils::Trim(std::string_view(t).substr(pipe + 1));
			rule.comment = lastComment;
			rule.isDeleteTransform =
				FormUtils::IEquals(currentSection, "[Transforms]") &&
				FormUtils::ToLower(rule.rhsSpec).find("flags(0x00000800)") != std::string::npos;
			out.push_back(std::move(rule));
			lastComment.clear();
		}
		return out;
	}

	std::optional<SavedBosRule> OverrideGenerator::FindRule(std::string_view a_sectionHeader, std::string_view a_lhsSpec)
	{
		for (auto& r : ListSavedRules()) {
			if (FormUtils::IEquals(r.section, a_sectionHeader) && FormUtils::IEquals(r.lhsSpec, a_lhsSpec)) {
				return std::move(r);
			}
		}
		return std::nullopt;
	}

	bool OverrideGenerator::PutRule(std::string_view a_sectionHeader, std::string_view a_lhsSpec, const std::optional<SavedBosRule>& a_state, std::string& a_outMessage)
	{
		if (!a_state && !FindRule(a_sectionHeader, a_lhsSpec)) {
			return true;
		}
		bool existed = false;
		if (!ModifyIniRule(GetOutputIniPath(), GetBackupDir(), a_sectionHeader, a_lhsSpec, a_state ? "; " + a_state->comment : std::string{},
				a_state ? std::format("{}|{}", a_state->lhsSpec, a_state->rhsSpec) : std::string{}, !a_state, existed, a_outMessage)) {
			return false;
		}
		logger::info("[OverrideGenerator] {} {} -> {}", a_sectionHeader, a_lhsSpec, a_state ? a_state->rhsSpec : "no rule");
		Building::ProjectRules::ChangedId(Building::ProjectRules::SwapId(a_sectionHeader, a_lhsSpec), !a_state);
		return true;
	}

	bool OverrideGenerator::RemoveRule(
		std::string_view a_sectionHeader,
		std::string_view a_lhsSpec,
		std::string&     a_outMessage)
	{
		if (a_sectionHeader.empty() || a_lhsSpec.empty()) {
			a_outMessage = "Section header or rule target is empty.";
			return false;
		}

		const auto iniPath = GetOutputIniPath();
		bool       removed = false;
		if (!ModifyIniRule(iniPath, GetBackupDir(), a_sectionHeader, a_lhsSpec, "", "", true, removed, a_outMessage)) {
			return false;
		}

		a_outMessage = std::format("Saved change removed: {}", a_lhsSpec);
		logger::info("[OverrideGenerator] {}", a_outMessage);
		if (FormUtils::IEquals(a_sectionHeader, "[Transforms]")) {
			Building::PlacementStore::GetSingleton()->ClaimEdit(a_lhsSpec, true);
		} else {
			Building::ProjectRules::ChangedId(Building::ProjectRules::SwapId(a_sectionHeader, a_lhsSpec), true);
		}
		return true;
	}
}
