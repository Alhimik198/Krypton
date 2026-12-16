#include "Frameworks/RuleMatch.h"
#include "Frameworks/RuleSources.h"
#include "Utils/FormUtils.h"

// Form List Manipulator ("FormList = List|Item,Item") and Container Item Distributor
// ("Container = Item|Count|Chance"). Both key their rules by a form, so matching is a lookup.

namespace Krypton::Frameworks::Sources
{
	namespace
	{
		struct Rule
		{
			std::string file;
			std::string action;
			std::string details;
		};

		// Rules indexed by the FormID or lower-case EditorID of the form they are about.
		class KeyedSource : public RuleSource
		{
		public:
			std::size_t FileCount() const override { return files_; }
			std::size_t RuleCount() const override { return rules_.size(); }

			void Match(const TargetContext& a_ctx, std::vector<RuleHit>& a_out, std::size_t a_max) const override
			{
				if (!Applies(a_ctx)) {
					return;
				}
				std::unordered_set<std::size_t> seen;
				auto emit = [&](const std::vector<std::size_t>* a_list, const char* a_reason) {
					for (const auto idx : a_list ? *a_list : std::vector<std::size_t>{}) {
						if (a_out.size() >= a_max) return;
						if (seen.insert(idx).second) {
							const auto& r = rules_[idx];
							a_out.push_back({ Name(), r.file, r.action, a_reason, r.details, false });
						}
					}
				};
				emit(Find(byID_, a_ctx.baseFormID), "base form");
				if (a_ctx.refFormID != a_ctx.baseFormID) emit(Find(byID_, a_ctx.refFormID), "reference");
				if (!a_ctx.baseEdidLower.empty()) emit(Find(byEdid_, a_ctx.baseEdidLower), "EditorID");
			}

		protected:
			virtual bool Applies(const TargetContext&) const { return true; }

			void Add(std::string_view a_keySpec, Rule a_rule)
			{
				const auto id = ResolveAnyFormSpec(a_keySpec);
				if (id != 0) {
					byID_[id].push_back(rules_.size());
				} else {
					byEdid_[FormUtils::ToLower(a_keySpec)].push_back(rules_.size());
				}
				rules_.push_back(std::move(a_rule));
			}

			std::size_t files_{ 0 };

		private:
			template <class Map, class Key>
			static const std::vector<std::size_t>* Find(const Map& a_map, const Key& a_key)
			{
				const auto it = a_map.find(a_key);
				return it != a_map.end() ? &it->second : nullptr;
			}

			std::vector<Rule>                                        rules_;
			std::unordered_map<RE::FormID, std::vector<std::size_t>>  byID_;
			std::unordered_map<std::string, std::vector<std::size_t>> byEdid_;
		};

		class FlmSource final : public KeyedSource
		{
		public:
			const char* Name() const override { return "FLM"; }

			void Load(const std::filesystem::path& a_dataDir) override
			{
				const auto paths = FilesWithSuffix(a_dataDir, "_FLM.ini");
				files_ = paths.size();
				for (const auto& path : paths) {
					const auto file = FormUtils::PathToUtf8(path.filename());
					ForEachIniAssignment(path, [&](std::string_view a_key, std::string_view a_value) {
						const auto f = SplitFields(a_value, '|');
						if (!FormUtils::IEquals(a_key, "FormList") || f.size() < 2) return;
						const auto listLabel = FormLabel(ResolveAnyFormSpec(f[0]), f[0]);
						for (const auto& raw : FormUtils::Split(f[1], ",")) {
							const auto item = FormUtils::Trim(raw);
							if (!item.empty()) {
								Add(item, { file, std::format("{} += {}", listLabel, item), {} });  // the object is added to the list
							}
						}
					});
				}
			}
		};

		class CidSource final : public KeyedSource
		{
		public:
			const char* Name() const override { return "CID"; }

			void Load(const std::filesystem::path& a_dataDir) override
			{
				const auto paths = FilesWithSuffix(a_dataDir, "_CID.ini");
				files_ = paths.size();
				for (const auto& path : paths) {
					const auto file = FormUtils::PathToUtf8(path.filename());
					ForEachIniAssignment(path, [&](std::string_view a_key, std::string_view a_value) {
						auto f = SplitFields(a_value, '|');
						f.resize(3);
						std::string details;
						if (!f[1].empty()) details = "count " + f[1];
						if (!f[2].empty()) details += (details.empty() ? "chance " : " | chance ") + f[2] + "%";
						Add(a_key, { file, std::format("Container += {}", FormLabel(ResolveAnyFormSpec(f[0]), f[0])), details });
					});
				}
			}

		protected:
			bool Applies(const TargetContext& a_ctx) const override { return a_ctx.primaryType == RE::FormType::Container; }
		};
	}

	std::unique_ptr<RuleSource> MakeFlm() { return std::make_unique<FlmSource>(); }
	std::unique_ptr<RuleSource> MakeCid() { return std::make_unique<CidSource>(); }
}
