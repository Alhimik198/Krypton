#include "Frameworks/RuleMatch.h"
#include "Frameworks/RuleSources.h"
#include "Utils/FormUtils.h"

// Keyword Item Distributor: "Keyword = Keyword|Type|Filters|Traits|Chance".

namespace Krypton::Frameworks::Sources
{
	namespace
	{
		struct Rule
		{
			std::string  file;
			std::string  keywordSpec;
			RE::FormID   keyword{ 0 };
			std::string  typeName;
			std::string  filters, traits, chance;
		};

		class KidSource final : public RuleSource
		{
		public:
			const char* Name() const override { return "KID"; }
			std::size_t FileCount() const override { return files_; }
			std::size_t RuleCount() const override { return rules_.size(); }

			void Load(const std::filesystem::path& a_dataDir) override
			{
				const auto paths = FilesWithSuffix(a_dataDir, "_KID.ini");
				files_ = paths.size();
				for (const auto& path : paths) {
					const auto file = FormUtils::PathToUtf8(path.filename());
					ForEachIniAssignment(path, [&](std::string_view a_key, std::string_view a_value) {
						auto f = SplitFields(a_value, '|');
						if (!FormUtils::IEquals(a_key, "Keyword") || f.size() < 2 || f[0].empty()) return;
						f.resize(5);
						const auto type = ParseRecordType(f[1]);
						byType_[type].push_back(rules_.size());  // None = every type
						rules_.push_back({ file, f[0], ResolveAnyFormSpec(f[0]), f[1], f[2], f[3], f[4] });
					});
				}
			}

			void Match(const TargetContext& a_ctx, std::vector<RuleHit>& a_out, std::size_t a_max) const override
			{
				for (const auto type : { a_ctx.primaryType, RE::FormType::None }) {
					const auto it = byType_.find(type);
					if (it == byType_.end()) continue;
					for (const auto idx : it->second) {
						if (a_out.size() >= a_max) return;
						const auto& r = rules_[idx];
						std::string why;
						if (!EvalCompoundFilter(r.filters, [&](std::string_view a_atom, std::string& a_why) { return MatchFormAtom(a_ctx, a_atom, a_why); }, why)) {
							continue;
						}
						std::string details = std::format("chance {}%", r.chance.empty() ? "100" : r.chance);
						if (!r.traits.empty() && !FormUtils::IEquals(r.traits, "NONE")) details += " | traits " + r.traits;
						a_out.push_back({ "KID", r.file, std::format("Keyword += {}", FormLabel(r.keyword, r.keywordSpec)),
							why.empty() ? "type " + r.typeName : std::format("type {} | {}", r.typeName, why), details,
							r.keyword != 0 && a_ctx.keywordIDs.contains(r.keyword) });
					}
				}
			}

		private:
			std::vector<Rule>                                         rules_;
			std::unordered_map<RE::FormType, std::vector<std::size_t>> byType_;
			std::size_t                                               files_{ 0 };
		};
	}

	std::unique_ptr<RuleSource> MakeKid() { return std::make_unique<KidSource>(); }
}
