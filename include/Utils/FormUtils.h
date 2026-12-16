#pragma once

namespace Krypton::FormUtils
{
	std::string              Trim(std::string_view a_str);
	std::vector<std::string> Split(std::string_view a_str, std::string_view a_delim);
	std::string              ToLower(std::string_view a_str);
	bool                     IEquals(std::string_view a_a, std::string_view a_b);
	bool                     EndsWithIgnoreCase(std::string_view a_str, std::string_view a_suffix);
	std::string              FormatTimestampNow();
	std::string              FormatDateTimeNow();
	std::string              FormatFilenameTimestampNow();
	std::string              PathToUtf8(const std::filesystem::path& a_path);

	const RE::TESFile* GetMasterFile(const RE::TESForm* a_form);
	std::string        GetPluginName(const RE::TESForm* a_form);
	std::string        GetEditorID(const RE::TESForm* a_form);
	std::string        FormatBosFormSpec(const RE::TESForm* a_form);
	std::string        FormatHexFormID(RE::FormID a_formID);

	RE::FormID         ResolveFormSpec(std::string_view a_spec);
	std::string        GetModelPath(const RE::TESForm* a_form);
	std::string        GetFormTypeName(RE::FormType a_type);
	std::string        GetDisplayName(const RE::TESForm* a_form);
	// Every plugin that defines or overrides the form, master first, winning override last.
	std::vector<std::string> GetFormOverrideChain(const RE::TESForm* a_form);

	bool IsSafeSwapTarget(const RE::TESObjectREFR* a_ref, std::string& a_outWarning);
}
