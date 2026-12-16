#pragma once

#include "Frameworks/RuleTypes.h"

// Helpers shared by the rule sources: config parsing and matching a rule's filters to an object.

namespace Krypton::Frameworks
{
	// ---- Parsing ---------------------------------------------------------------------------------
	// Calls a_onLine(key, value) for every "key = value" line (';' comments and [sections] skipped).
	void ForEachIniAssignment(const std::filesystem::path& a_file, const std::function<void(std::string_view, std::string_view)>& a_onLine);
	// Splits on a_sep keeping empty fields ("a||b" -> "a", "", "b").
	std::vector<std::string> SplitFields(std::string_view a_text, char a_sep);
	// Data-relative files with a_suffix (case-insensitive) directly in a_dir, sorted by name.
	std::vector<std::filesystem::path> FilesWithSuffix(const std::filesystem::path& a_dir, std::string_view a_suffix);
	// a_onFile(relativeLowerPath, fullPath) for every file under a_dir ending in a_ext (".ini").
	void WalkConfigFiles(const std::filesystem::path& a_dir, std::string_view a_ext,
		const std::function<void(const std::string&, const std::filesystem::path&)>& a_onFile);
	std::string Truncate(std::string a_text, std::size_t a_max);

	// ---- Forms -----------------------------------------------------------------------------------
	// "0x123~Mod.esp", "Mod.esp|0x123", "0x00012345" or an EditorID; 0 when unknown. Memoized.
	RE::FormID   ResolveAnyFormSpec(std::string_view a_spec);
	RE::FormType ParseRecordType(std::string_view a_typeName);  // KID / InventoryInjector type names
	// "Name [EDID] (0x...)" for a resolved form, else the raw spec.
	std::string FormLabel(RE::FormID a_id, std::string_view a_rawSpec);

	// ---- Matching --------------------------------------------------------------------------------
	bool WildcardMatchI(std::string_view a_textLower, std::string_view a_patternLower);
	// "a+b,c+-d": ',' = OR, '+' = AND, '-' or "NOT " = negation. Empty / NONE passes. a_outReason
	// receives the matched atoms of the passing clause.
	bool EvalCompoundFilter(std::string_view a_expr, const std::function<bool(std::string_view, std::string&)>& a_matchAtom,
		std::string& a_outReason);
	// Name / EditorID / keyword wildcard.
	bool MatchStringPattern(const TargetContext& a_ctx, std::string_view a_pattern);
	// Plugin name, form (base, ref, race, class, faction, keyword...) or EditorID wildcard.
	bool MatchFormAtom(const TargetContext& a_ctx, std::string_view a_atom, std::string& a_outReason);

	// Main thread.
	TargetContext BuildTargetContext(const RE::TESObjectREFR* a_ref);
}
