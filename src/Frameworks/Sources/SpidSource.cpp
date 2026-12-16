#include "Frameworks/RuleMatch.h"
#include "Frameworks/RuleSources.h"
#include "Utils/FormUtils.h"

// Spell Perk Item Distributor: "Type = Form|StringFilters|FormFilters|Level|Traits|Count|Chance".

namespace Krypton::Frameworks::Sources
{
	namespace
	{
		struct Rule
		{
			std::string file;
			std::string type;  // Spell, Perk, Item...
			std::string formSpec;
			RE::FormID  form{ 0 };
			std::string strings, forms, levels, traits, count, chance;
			bool        global{ false };  // no string / form filter: every NPC
		};

		const char* CanonicalType(std::string_view a_key)
		{
			static constexpr std::pair<std::string_view, const char*> kTypes[] = {
				{ "spell", "Spell" }, { "perk", "Perk" }, { "item", "Item" }, { "shout", "Shout" }, { "levspell", "LevSpell" },
				{ "package", "Package" }, { "outfit", "Outfit" }, { "keyword", "Keyword" }, { "deathitem", "DeathItem" },
				{ "faction", "Faction" }, { "sleepoutfit", "SleepOutfit" }, { "skin", "Skin" },
			};
			const auto low = FormUtils::ToLower(a_key);
			for (const auto& [k, v] : kTypes) {
				if (low == k) return v;
			}
			return nullptr;
		}

		bool None(const std::string& a_s) { return a_s.empty() || FormUtils::IEquals(a_s, "NONE"); }

		bool MatchLevels(const TargetContext& a_ctx, const std::string& a_expr)
		{
			if (None(a_expr)) {
				return true;
			}
			for (const auto& raw : FormUtils::Split(a_expr, ",")) {
				const auto c = FormUtils::Trim(raw);
				if (c.empty()) continue;
				if (c.find('(') != std::string::npos) return true;  // skill levels: not evaluated
				try {
					const auto slash = c.find('/');
					if (slash == std::string::npos) {
						if (a_ctx.actorLevel == std::stoi(c)) return true;
						continue;
					}
					const auto lo = FormUtils::Trim(std::string_view(c).substr(0, slash));
					const auto hi = FormUtils::Trim(std::string_view(c).substr(slash + 1));
					if (a_ctx.actorLevel >= (lo.empty() ? 0 : std::stoi(lo)) && a_ctx.actorLevel <= (hi.empty() ? 99999 : std::stoi(hi))) {
						return true;
					}
				} catch (...) {
					return true;
				}
			}
			return false;
		}

		bool MatchTraits(const TargetContext& a_ctx, const std::string& a_expr)
		{
			std::string unused;
			return None(a_expr) || EvalCompoundFilter(a_expr, [&](std::string_view a_atom, std::string&) {
				const auto t = FormUtils::ToLower(a_atom);
				if (t == "f" || t == "female") return a_ctx.isFemale;
				if (t == "m" || t == "male") return !a_ctx.isFemale;
				if (t == "u" || t == "unique") return a_ctx.isUnique;
				if (t == "s" || t == "summonable") return a_ctx.isSummonable;
				if (t == "c" || t == "child") return a_ctx.isChild;
				if (t == "l" || t == "teammate") return a_ctx.isTeammate;
				if (t == "d" || t == "dead") return a_ctx.isDead;
				return false;
			}, unused);
		}

		class SpidSource final : public RuleSource
		{
		public:
			const char* Name() const override { return "SPID"; }
			std::size_t FileCount() const override { return files_; }
			std::size_t RuleCount() const override { return rules_.size(); }

			void Load(const std::filesystem::path& a_dataDir) override
			{
				const auto paths = FilesWithSuffix(a_dataDir, "_DISTR.ini");
				files_ = paths.size();
				for (const auto& path : paths) {
					const auto file = FormUtils::PathToUtf8(path.filename());
					ForEachIniAssignment(path, [&](std::string_view a_key, std::string_view a_value) {
						const char* type = CanonicalType(a_key);
						if (!type) return;
						auto f = SplitFields(a_value, '|');
						f.resize(7);
						if (f[0].empty()) return;
						Rule r{ file, type, f[0], ResolveAnyFormSpec(f[0]), f[1], f[2], f[3], f[4], f[5], f[6] };
						r.global = None(r.strings) && None(r.forms);
						rules_.push_back(std::move(r));
					});
				}
				// Filtered rules first: they say more about why the object gets something.
				std::ranges::stable_partition(rules_, [](const Rule& r) { return !r.global; });
			}

			void Match(const TargetContext& a_ctx, std::vector<RuleHit>& a_out, std::size_t a_max) const override
			{
				if (!a_ctx.isActor) {
					return;
				}
				for (const auto& r : rules_) {
					if (a_out.size() >= a_max) return;
					std::string reason = r.global ? "all NPCs" : "";
					if (!r.global) {
						std::string byName, byForm;
						const bool names = EvalCompoundFilter(r.strings, [&](std::string_view a_atom, std::string& a_why) {
							const bool hit = MatchStringPattern(a_ctx, a_atom);
							if (hit) a_why = std::string(a_atom);
							return hit;
						}, byName);
						if (!names || !EvalCompoundFilter(r.forms, [&](std::string_view a_atom, std::string& a_why) { return MatchFormAtom(a_ctx, a_atom, a_why); }, byForm)) {
							continue;
						}
						reason = byName;
						if (!byForm.empty()) reason += reason.empty() ? byForm : " & " + byForm;
						if (reason.empty()) reason = "exclusion / trait filter";
					}
					if (!MatchLevels(a_ctx, r.levels) || !MatchTraits(a_ctx, r.traits)) {
						continue;
					}
					std::string details = std::format("chance {}%", None(r.chance) ? "100" : r.chance);
					if (!None(r.count) && r.count != "1") details += std::format(" | count {}", r.count);
					const bool applied = r.form != 0 && (a_ctx.appliedDistributedIDs.contains(r.form) || a_ctx.keywordIDs.contains(r.form));
					a_out.push_back({ "SPID", r.file, std::format("{} += {}", r.type, FormLabel(r.form, r.formSpec)), reason, details, applied });
				}
			}

		private:
			std::vector<Rule> rules_;
			std::size_t       files_{ 0 };
		};
	}

	std::unique_ptr<RuleSource> MakeSpid() { return std::make_unique<SpidSource>(); }
}
