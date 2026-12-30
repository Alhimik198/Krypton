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
	// The first a_maxChars characters (not bytes), with "..." when something was cut.
	std::string              TruncateUtf8(std::string_view a_str, std::size_t a_maxChars);
	std::string              PathToUtf8(const std::filesystem::path& a_path);

	const RE::TESFile* GetMasterFile(const RE::TESForm* a_form);
	const RE::TESFile* GetMasterFile(RE::FormID a_formID);
	std::string        GetPluginName(const RE::TESForm* a_form);
	// Builds the index behind GetEditorID on another thread, once: it takes about 0.1 s in a big load order.
	void PrepareEditorIDs();
	std::string        GetEditorID(const RE::TESForm* a_form);
	std::string        FormatBosFormSpec(const RE::TESForm* a_form);
	std::string        FormatBosFormSpec(RE::FormID a_formID);  // also for an object that is not in memory now
	std::string        FormatHexFormID(RE::FormID a_formID);

	RE::FormID         ResolveFormSpec(std::string_view a_spec);
	std::string        GetModelPath(const RE::TESForm* a_form);
	std::string        GetFormTypeName(RE::FormType a_type);
	std::string        GetDisplayName(const RE::TESForm* a_form);
	// Every plugin that defines or overrides the form, master first, winning override last.
	std::vector<std::string> GetFormOverrideChain(const RE::TESForm* a_form);
	std::size_t              GetFormOverrideCount(const RE::TESForm* a_form);  // plugins that carry the record, at least 1
	ImU32                    PluginColor32(std::string_view a_pluginName);     // stable color per plugin name

	bool IsSafeSwapTarget(const RE::TESObjectREFR* a_ref, std::string& a_outWarning);
}
