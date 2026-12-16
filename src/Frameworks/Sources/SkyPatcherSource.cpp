#include "Frameworks/RuleMatch.h"
#include "Frameworks/RuleSources.h"
#include "Utils/FormUtils.h"

// SkyPatcher: Data\SKSE\Plugins\SkyPatcher\<category>\**\*.ini, one patch per line made of
// "key=value" directives separated by ':' (filterBy... keys select, the rest change the form).

namespace Krypton::Frameworks::Sources
{
	namespace
	{
		struct Filter
		{
			std::string key;  // lower-case
			std::string value;
		};

		struct Rule
		{
			std::string         file;
			std::vector<Filter> filters;
			std::string         operations;
			int                 levelMin{ -1 };
			int                 levelMax{ -1 };
			bool                hasLevels{ false };
		};

		bool IsDirectiveStart(std::string_view a_segment)
		{
			const auto eq = a_segment.find('=');
			if (eq == std::string_view::npos || eq == 0) return false;
			const auto key = FormUtils::Trim(a_segment.substr(0, eq));
			return !key.empty() && std::ranges::all_of(key, [](unsigned char c) { return std::isalnum(c) != 0 || c == '_'; });
		}

		// Splits at ':' only where a new "key=" starts (values may contain ':').
		std::vector<std::string> SplitDirectives(std::string_view a_line)
		{
			std::vector<std::string> out;
			std::size_t              start = 0;
			for (std::size_t colon = a_line.find(':'); colon != std::string_view::npos; colon = a_line.find(':', colon + 1)) {
				const auto next = a_line.find(':', colon + 1);
				if (IsDirectiveStart(a_line.substr(colon + 1, next == std::string_view::npos ? std::string_view::npos : next - colon - 1))) {
					if (auto seg = FormUtils::Trim(a_line.substr(start, colon - start)); !seg.empty()) out.push_back(std::move(seg));
					start = colon + 1;
				}
			}
			if (auto tail = FormUtils::Trim(a_line.substr(start)); !tail.empty()) out.push_back(std::move(tail));
			return out;
		}

		bool ParseLevels(std::string_view a_value, int& a_min, int& a_max)
		{
			const auto s = FormUtils::Trim(a_value);
			const auto sep = s.find_first_of("~/");
			try {
				if (sep == std::string::npos) {
					a_min = a_max = std::stoi(s);
					return true;
				}
				const auto lo = FormUtils::Trim(std::string_view(s).substr(0, sep));
				const auto hi = FormUtils::Trim(std::string_view(s).substr(sep + 1));
				a_min = lo.empty() ? -1 : std::stoi(lo);
				a_max = hi.empty() ? -1 : std::stoi(hi);
				return a_min >= 0 || a_max >= 0;
			} catch (...) {
				return false;
			}
		}

		std::vector<const char*> CategoriesFor(const TargetContext& a_ctx)
		{
			using FT = RE::FormType;
			std::vector<const char*> cats;
			switch (a_ctx.primaryType) {
			case FT::NPC:
			case FT::ActorCharacter: cats = { "npc", "race" }; break;
			case FT::Weapon: cats = { "weapon" }; break;
			case FT::Armor: cats = { "armor" }; break;
			case FT::Ammo: cats = { "ammo" }; break;
			case FT::Book: cats = { "book" }; break;
			case FT::Container: cats = { "container" }; break;
			case FT::Light: cats = { "light" }; break;
			case FT::Activator:
			case FT::TalkingActivator: cats = { "activator" }; break;
			case FT::Flora: cats = { "flora" }; break;
			case FT::Static:
			case FT::MovableStatic: cats = { "static" }; break;
			case FT::Ingredient: cats = { "ingredient" }; break;
			case FT::AlchemyItem: cats = { "ingestible" }; break;
			case FT::Spell: cats = { "spell" }; break;
			case FT::Scroll: cats = { "scroll" }; break;
			case FT::Enchantment: cats = { "enchantment" }; break;
			default: break;
			}
			cats.push_back("object");
			if (a_ctx.parentCellFormID != 0) cats.push_back("cell");
			return cats;
		}

		// Any (or, with a_all, every) comma-separated form / name in a_value matches.
		bool MatchList(const TargetContext& a_ctx, std::string_view a_value, bool a_all, std::string& a_why)
		{
			bool any = false;
			for (const auto& tok : FormUtils::Split(a_value, ",")) {
				std::string why;
				const bool  hit = MatchFormAtom(a_ctx, tok, why);
				if (a_all && !hit) return false;
				if (hit && !why.empty()) {
					a_why += a_why.empty() ? why : "," + why;
				}
				any |= hit;
			}
			return a_all || any;
		}

		// True when every filter of the rule accepts the object; a_why lists what matched.
		bool MatchFilters(const TargetContext& a_ctx, const Rule& a_rule, std::string& a_why)
		{
			for (const auto& [key, value] : a_rule.filters) {
				if (key.find("excluded") != std::string::npos) {
					std::string unused;
					if (MatchList(a_ctx, value, false, unused)) return false;
				} else if (key == "filterbyarmortypes") {
					const auto types = FormUtils::Split(value, ",");
					if (!std::ranges::any_of(types, [&](const std::string& t) { return FormUtils::IEquals(FormUtils::Trim(t), a_ctx.armorTypeLower); })) return false;
					a_why += " | armor " + a_ctx.armorTypeLower;
				} else if (key == "filterbygender") {
					const bool female = FormUtils::IEquals(value, "female") || FormUtils::IEquals(value, "f");
					if (!a_ctx.isActor || female != a_ctx.isFemale) return false;
					a_why += a_ctx.isFemale ? " | female" : " | male";
				} else if (key == "filterbymodnames") {
					const auto mods = FormUtils::Split(value, ",");
					const auto it = std::ranges::find_if(mods, [&](const std::string& m) {
						const auto low = FormUtils::ToLower(FormUtils::Trim(m));
						return low == a_ctx.basePluginLower || low == a_ctx.refPluginLower;
					});
					if (it == mods.end()) return false;
					a_why += " | mod " + FormUtils::Trim(*it);
				} else {
					std::string hit;
					if (!MatchList(a_ctx, value, key == "filterbykeywords", hit)) return false;
					if (!hit.empty()) a_why += " | " + hit;
				}
			}
			return true;
		}

		class SkyPatcherSource final : public RuleSource
		{
		public:
			const char* Name() const override { return "SkyPatcher"; }
			std::size_t FileCount() const override { return files_; }
			std::size_t RuleCount() const override { return count_; }

			void Load(const std::filesystem::path& a_dataDir) override
			{
				WalkConfigFiles(a_dataDir / "SKSE" / "Plugins" / "SkyPatcher", ".ini", [&](const std::string& a_rel, const std::filesystem::path& a_full) {
					const auto slash = a_rel.find('\\');
					if (slash == std::string::npos) return;
					auto& bucket = byCategory_[a_rel.substr(0, slash)];
					++files_;
					std::ifstream in(a_full);
					for (std::string line; std::getline(in, line);) {
						if (const auto semi = line.find(';'); semi != std::string::npos) line.resize(semi);
						const auto clean = FormUtils::Trim(line);
						if (clean.empty() || clean.front() == '[') continue;
						if (auto rule = ParseLine(a_rel, clean); rule) {
							bucket.push_back(std::move(*rule));
							++count_;
						}
					}
				});
			}

			void Match(const TargetContext& a_ctx, std::vector<RuleHit>& a_out, std::size_t a_max) const override
			{
				for (const char* cat : CategoriesFor(a_ctx)) {
					const auto it = byCategory_.find(cat);
					if (it == byCategory_.end()) continue;
					for (const auto& r : it->second) {
						if (a_out.size() >= a_max) return;
						if (r.hasLevels && a_ctx.isActor &&
							((r.levelMin >= 0 && a_ctx.actorLevel < r.levelMin) || (r.levelMax >= 0 && a_ctx.actorLevel > r.levelMax))) {
							continue;
						}
						std::string why = std::string("category ") + cat;
						if (MatchFilters(a_ctx, r, why)) {
							a_out.push_back({ "SkyPatcher", r.file, r.operations, why,
								r.hasLevels ? std::format("level {}~{}", r.levelMin, r.levelMax) : std::string{}, false });
						}
					}
				}
			}

		private:
			static std::optional<Rule> ParseLine(const std::string& a_file, std::string_view a_line)
			{
				Rule        r{ a_file };
				std::string ops;
				for (const auto& d : SplitDirectives(a_line)) {
					const auto eq = d.find('=');
					if (eq == std::string::npos) continue;
					const auto key = FormUtils::Trim(std::string_view(d).substr(0, eq));
					const auto value = FormUtils::Trim(std::string_view(d).substr(eq + 1));
					const auto low = FormUtils::ToLower(key);
					if (low.empty() || value.empty()) continue;
					if (low.starts_with("filterby") || low == "filtertypes") {
						r.filters.push_back({ low, value });
					} else if (low == "levelrange") {
						r.hasLevels = ParseLevels(value, r.levelMin, r.levelMax);
					} else {
						ops += (ops.empty() ? "" : "; ") + key + "=" + value;
					}
				}
				if (ops.empty() && r.filters.empty()) return std::nullopt;
				r.operations = ops.empty() ? "<filter only>" : Truncate(ops, 220);
				return r;
			}

			std::unordered_map<std::string, std::vector<Rule>> byCategory_;
			std::size_t                                        files_{ 0 };
			std::size_t                                        count_{ 0 };
		};
	}

	std::unique_ptr<RuleSource> MakeSkyPatcher() { return std::make_unique<SkyPatcherSource>(); }
}
