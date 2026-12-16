#include "Frameworks/RuleMatch.h"
#include "Utils/FastFileWalk.h"
#include "Utils/FormUtils.h"

namespace Krypton::Frameworks
{
	namespace
	{
		bool ParseHex(std::string_view a_text, std::uint32_t& a_out) noexcept
		{
			std::string s = FormUtils::Trim(a_text);
			if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
				s.erase(0, 2);
			}
			if (s.empty() || s.size() > 8 || !std::ranges::all_of(s, [](unsigned char c) { return std::isxdigit(c) != 0; })) {
				return false;
			}
			a_out = static_cast<std::uint32_t>(std::stoul(s, nullptr, 16));
			return true;
		}

		RE::FormID LookupInMod(std::uint32_t a_rawHex, std::string_view a_mod)
		{
			auto*       dh = RE::TESDataHandler::GetSingleton();
			const auto* mod = dh && !a_mod.empty() ? dh->LookupModByName(a_mod) : nullptr;
			if (!mod) {
				return 0;
			}
			const std::uint32_t local = mod->IsLight() ? (a_rawHex & 0x0FFFu) : (a_rawHex & 0x00FFFFFFu);
			return dh->LookupFormID(local, a_mod);
		}

		RE::FormID ResolveUncached(const std::string& s)
		{
			if (s.empty() || FormUtils::IEquals(s, "NONE") || FormUtils::IEquals(s, "ALL")) {
				return 0;
			}
			// "0x123~Mod.esp" and "Mod.esp|0x123".
			for (const auto [sep, idFirst] : { std::pair{ '~', true }, std::pair{ '|', false } }) {
				if (const auto at = s.find(sep); at != std::string::npos) {
					const auto    lhs = FormUtils::Trim(std::string_view(s).substr(0, at));
					const auto    rhs = FormUtils::Trim(std::string_view(s).substr(at + 1));
					std::uint32_t raw = 0;
					return ParseHex(idFirst ? lhs : rhs, raw) ? LookupInMod(raw, idFirst ? rhs : lhs) : 0;
				}
			}
			if (std::uint32_t raw = 0; ParseHex(s, raw) && RE::TESForm::LookupByID(raw)) {
				return raw;
			}
			const auto* form = RE::TESForm::LookupByEditorID(s);
			return form ? form->GetFormID() : 0;
		}
	}

	// ---- Parsing ---------------------------------------------------------------------------------

	void ForEachIniAssignment(const std::filesystem::path& a_file, const std::function<void(std::string_view, std::string_view)>& a_onLine)
	{
		std::ifstream in(a_file);
		std::string   line;
		while (std::getline(in, line)) {
			if (const auto semi = line.find(';'); semi != std::string::npos) {
				line.resize(semi);
			}
			const auto clean = FormUtils::Trim(line);
			const auto eq = clean.find('=');
			if (clean.empty() || clean.front() == '[' || eq == std::string::npos) {
				continue;
			}
			const auto key = FormUtils::Trim(std::string_view(clean).substr(0, eq));
			const auto value = FormUtils::Trim(std::string_view(clean).substr(eq + 1));
			if (!key.empty() && !value.empty()) {
				a_onLine(key, value);
			}
		}
	}

	std::vector<std::string> SplitFields(std::string_view a_text, char a_sep)
	{
		std::vector<std::string> out;
		std::size_t              start = 0;
		while (true) {
			const auto pos = a_text.find(a_sep, start);
			out.push_back(FormUtils::Trim(a_text.substr(start, pos == std::string_view::npos ? std::string_view::npos : pos - start)));
			if (pos == std::string_view::npos) {
				return out;
			}
			start = pos + 1;
		}
	}

	std::vector<std::filesystem::path> FilesWithSuffix(const std::filesystem::path& a_dir, std::string_view a_suffix)
	{
		std::vector<std::filesystem::path> out;
		std::error_code                    ec;
		for (std::filesystem::directory_iterator it(a_dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
			 !ec && it != end; it.increment(ec)) {
			std::error_code fec;
			if (it->is_regular_file(fec) && FormUtils::EndsWithIgnoreCase(FormUtils::PathToUtf8(it->path().filename()), a_suffix)) {
				out.push_back(it->path());
			}
		}
		std::ranges::sort(out, {}, [](const auto& p) { return FormUtils::ToLower(FormUtils::PathToUtf8(p.filename())); });
		return out;
	}

	void WalkConfigFiles(const std::filesystem::path& a_dir, std::string_view a_ext,
		const std::function<void(const std::string&, const std::filesystem::path&)>& a_onFile)
	{
		Utils::WalkFilesWin32(a_dir, "", [&](const std::string& a_rel, std::uint32_t) {
			if (a_rel.ends_with(a_ext)) {
				a_onFile(a_rel, a_dir / std::filesystem::path(std::u8string(a_rel.begin(), a_rel.end())));
			}
		});
	}

	std::string Truncate(std::string a_text, std::size_t a_max)
	{
		if (a_text.size() <= a_max) {
			return a_text;
		}
		std::size_t cut = a_max;
		while (cut > 0 && (static_cast<unsigned char>(a_text[cut]) & 0xC0) == 0x80) {
			--cut;  // do not split a UTF-8 sequence
		}
		a_text.resize(cut);
		return a_text + "...";
	}

	// ---- Forms -----------------------------------------------------------------------------------

	// Rules are matched on every inspected object and resolving "Mod.esp|0x123" walks the load
	// order, so results (misses too) are remembered: forms do not change after kDataLoaded.
	RE::FormID ResolveAnyFormSpec(std::string_view a_spec)
	{
		std::string s = FormUtils::Trim(a_spec);
		if (s.empty()) {
			return 0;
		}
		static std::shared_mutex                           s_mutex;
		static std::unordered_map<std::string, RE::FormID> s_cache;
		{
			std::shared_lock lock(s_mutex);
			if (const auto it = s_cache.find(s); it != s_cache.end()) {
				return it->second;
			}
		}
		const auto       id = ResolveUncached(s);
		std::unique_lock lock(s_mutex);
		if (s_cache.size() > 200000) {
			s_cache.clear();
		}
		s_cache.emplace(std::move(s), id);
		return id;
	}

	RE::FormType ParseRecordType(std::string_view a_typeName)
	{
		using FT = RE::FormType;
		static const std::unordered_map<std::string_view, FT> kTypes{
			{ "weapon", FT::Weapon }, { "weap", FT::Weapon }, { "armor", FT::Armor }, { "armo", FT::Armor }, { "ammo", FT::Ammo },
			{ "book", FT::Book }, { "container", FT::Container }, { "cont", FT::Container }, { "flora", FT::Flora }, { "flor", FT::Flora },
			{ "tree", FT::Tree }, { "furniture", FT::Furniture }, { "furn", FT::Furniture }, { "ingredient", FT::Ingredient },
			{ "ingr", FT::Ingredient }, { "light", FT::Light }, { "ligh", FT::Light }, { "misc", FT::Misc },
			{ "alchemy", FT::AlchemyItem }, { "alchemyitem", FT::AlchemyItem }, { "ingestible", FT::AlchemyItem }, { "alch", FT::AlchemyItem },
			{ "potion", FT::AlchemyItem }, { "food", FT::AlchemyItem }, { "scroll", FT::Scroll }, { "scrl", FT::Scroll },
			{ "soulgem", FT::SoulGem }, { "slgm", FT::SoulGem }, { "static", FT::Static }, { "stat", FT::Static },
			{ "activator", FT::Activator }, { "acti", FT::Activator }, { "door", FT::Door }, { "key", FT::KeyMaster },
			{ "keym", FT::KeyMaster }, { "keymaster", FT::KeyMaster }, { "spell", FT::Spell }, { "spel", FT::Spell },
			{ "enchantment", FT::Enchantment }, { "ench", FT::Enchantment }, { "magiceffect", FT::MagicEffect }, { "mgef", FT::MagicEffect },
			{ "race", FT::Race }, { "npc", FT::NPC }, { "npc_", FT::NPC }, { "actor", FT::NPC }, { "achr", FT::NPC },
			{ "leveleditem", FT::LeveledItem }, { "lvli", FT::LeveledItem }, { "location", FT::Location }, { "lctn", FT::Location },
		};
		const auto t = FormUtils::ToLower(FormUtils::Trim(a_typeName));
		const auto it = kTypes.find(t);
		return it != kTypes.end() ? it->second : FT::None;
	}

	std::string FormLabel(RE::FormID a_id, std::string_view a_rawSpec)
	{
		const auto* form = a_id ? RE::TESForm::LookupByID(a_id) : nullptr;
		if (!form) {
			return a_id ? std::format("{} ({})", a_rawSpec, FormUtils::FormatHexFormID(a_id)) : std::string(a_rawSpec);
		}
		const auto edid = FormUtils::GetEditorID(form);
		const auto name = FormUtils::GetDisplayName(form);
		if (!edid.empty() && !name.empty() && !FormUtils::IEquals(edid, name)) {
			return std::format("{} [{}] ({})", name, edid, FormUtils::FormatHexFormID(a_id));
		}
		return std::format("{} ({})", name.empty() ? edid : name, FormUtils::FormatHexFormID(a_id));
	}

	// ---- Matching --------------------------------------------------------------------------------

	bool WildcardMatchI(std::string_view a_text, std::string_view a_pattern)
	{
		if (a_pattern.empty()) {
			return false;
		}
		if (a_pattern.find('*') == std::string_view::npos) {
			return a_text == a_pattern;
		}
		std::size_t ti = 0, pi = 0, star = std::string_view::npos, mark = 0;
		while (ti < a_text.size()) {
			if (pi < a_pattern.size() && a_pattern[pi] == a_text[ti]) {
				++ti;
				++pi;
			} else if (pi < a_pattern.size() && a_pattern[pi] == '*') {
				star = pi++;
				mark = ti;
			} else if (star != std::string_view::npos) {
				pi = star + 1;
				ti = ++mark;
			} else {
				return false;
			}
		}
		while (pi < a_pattern.size() && a_pattern[pi] == '*') {
			++pi;
		}
		return pi == a_pattern.size();
	}

	bool EvalCompoundFilter(std::string_view a_expr, const std::function<bool(std::string_view, std::string&)>& a_matchAtom,
		std::string& a_outReason)
	{
		const auto expr = FormUtils::Trim(a_expr);
		if (expr.empty() || FormUtils::IEquals(expr, "NONE")) {
			return true;
		}
		for (const auto& orClause : FormUtils::Split(expr, ",")) {
			bool        passed = true;
			bool        any = false;
			std::string reasons;
			for (const auto& raw : FormUtils::Split(orClause, "+")) {
				auto atom = FormUtils::Trim(raw);
				bool negated = false;
				if (!atom.empty() && atom.front() == '-') {
					negated = true;
					atom = FormUtils::Trim(std::string_view(atom).substr(1));
				} else if (atom.size() > 4 && FormUtils::IEquals(std::string_view(atom).substr(0, 3), "NOT") &&
						   std::isspace(static_cast<unsigned char>(atom[3]))) {
					negated = true;
					atom = FormUtils::Trim(std::string_view(atom).substr(4));
				}
				if (atom.empty()) {
					continue;
				}
				any = true;
				std::string why;
				const bool  hit = a_matchAtom(atom, why);
				if (negated == hit) {
					passed = false;
					break;
				}
				if (!negated && !why.empty()) {
					reasons += reasons.empty() ? why : "+" + why;
				}
			}
			if (passed && any) {
				a_outReason = std::move(reasons);
				return true;
			}
		}
		return false;
	}

	bool MatchStringPattern(const TargetContext& a_ctx, std::string_view a_pattern)
	{
		const auto pat = FormUtils::ToLower(FormUtils::Trim(a_pattern));
		if (pat.empty()) {
			return false;
		}
		if (WildcardMatchI(a_ctx.displayNameLower, pat) || WildcardMatchI(a_ctx.baseEdidLower, pat) ||
			(!a_ctx.refEdidLower.empty() && WildcardMatchI(a_ctx.refEdidLower, pat))) {
			return true;
		}
		return std::ranges::any_of(a_ctx.keywordEdidsLower, [&](const std::string& kw) { return WildcardMatchI(kw, pat); });
	}

	bool MatchFormAtom(const TargetContext& a_ctx, std::string_view a_atom, std::string& a_outReason)
	{
		const auto atom = FormUtils::Trim(a_atom);
		const auto low = FormUtils::ToLower(atom);
		if (atom.empty()) {
			return false;
		}
		if (low.ends_with(".esp") || low.ends_with(".esm") || low.ends_with(".esl")) {
			const bool hit = a_ctx.basePluginLower == low || a_ctx.refPluginLower == low;
			if (hit) {
				a_outReason = std::format("mod {}", atom);
			}
			return hit;
		}
		if (const auto id = ResolveAnyFormSpec(atom); id != 0) {
			if (id == a_ctx.baseFormID || id == a_ctx.refFormID) {
				a_outReason = "FormID";
				return true;
			}
			const bool related = id == a_ctx.raceFormID || id == a_ctx.classFormID || id == a_ctx.combatStyleFormID ||
			                     id == a_ctx.voiceTypeFormID || id == a_ctx.defaultOutfitFormID || id == a_ctx.parentCellFormID ||
			                     id == a_ctx.locationFormID || a_ctx.factionIDs.contains(id) || a_ctx.keywordIDs.contains(id);
			if (related) {
				a_outReason = atom;
			}
			return related;
		}
		const bool hit = (!a_ctx.raceEdidLower.empty() && WildcardMatchI(a_ctx.raceEdidLower, low)) ||
		                 (!a_ctx.classEdidLower.empty() && WildcardMatchI(a_ctx.classEdidLower, low)) ||
		                 (!a_ctx.voiceTypeEdidLower.empty() && WildcardMatchI(a_ctx.voiceTypeEdidLower, low)) ||
		                 std::ranges::any_of(a_ctx.factionEdidsLower, [&](const std::string& f) { return WildcardMatchI(f, low); }) ||
		                 MatchStringPattern(a_ctx, low);
		if (hit) {
			a_outReason = atom;
		}
		return hit;
	}
}
