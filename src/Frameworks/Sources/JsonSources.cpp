#include "Frameworks/RuleMatch.h"
#include "Frameworks/RuleSources.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

// JSON-configured frameworks that pick objects by form, EditorID, keyword or model:
// InventoryInjector ({"rules":[{"match":{...},"assign":{...}}]}), LightPlacer and SoundDistributor
// ([{"models":[...],"forms":[...],"lights"/"sounds":...}] or {"rules":[...]}).

namespace Krypton::Frameworks::Sources
{
	namespace
	{
		struct Rule
		{
			std::string              file;
			RE::FormType             type{ RE::FormType::None };  // None = any
			std::vector<RE::FormID>  forms;
			std::vector<std::string> edids;     // lower-case, may hold '*'
			std::vector<std::string> keywords;  // lower-case, all required
			std::vector<std::string> models;    // lower-case, backslashes, may hold '*'
			std::string              action;

			bool Empty() const { return forms.empty() && edids.empty() && keywords.empty() && models.empty(); }
		};

		// Strings of a_obj[a_key], whether it is one string or an array of them.
		void ForStrings(const nlohmann::json& a_obj, const char* a_key, const std::function<void(std::string)>& a_fn)
		{
			const auto it = a_obj.find(a_key);
			if (it == a_obj.end()) return;
			if (it->is_string()) {
				a_fn(it->get<std::string>());
			} else if (it->is_array()) {
				for (const auto& v : *it) {
					if (v.is_string()) a_fn(v.get<std::string>());
				}
			}
		}

		void AddFormOrEdid(Rule& a_rule, const std::string& a_spec)
		{
			if (const auto id = ResolveAnyFormSpec(a_spec); id != 0) {
				a_rule.forms.push_back(id);
			} else {
				a_rule.edids.push_back(FormUtils::ToLower(a_spec));
			}
		}

		// Reason the rule picks the object, or nullopt. Every criterion the rule sets must hold.
		std::optional<std::string> Check(const TargetContext& a_ctx, const Rule& a_rule)
		{
			if (a_rule.type != RE::FormType::None && a_rule.type != a_ctx.primaryType) return std::nullopt;
			std::string why;
			if (!a_rule.forms.empty()) {
				if (std::ranges::find(a_rule.forms, a_ctx.baseFormID) == a_rule.forms.end() &&
					std::ranges::find(a_rule.forms, a_ctx.refFormID) == a_rule.forms.end()) {
					return std::nullopt;
				}
				why = "FormID";
			}
			if (!a_rule.edids.empty()) {
				const auto it = std::ranges::find_if(a_rule.edids, [&](const std::string& e) {
					return WildcardMatchI(a_ctx.baseEdidLower, e) || (!a_ctx.refEdidLower.empty() && WildcardMatchI(a_ctx.refEdidLower, e));
				});
				if (it == a_rule.edids.end()) return std::nullopt;
				why = "EditorID " + *it;
			}
			if (!a_rule.keywords.empty()) {
				if (!std::ranges::all_of(a_rule.keywords, [&](const std::string& k) { return a_ctx.keywordSetLower.contains(k); })) return std::nullopt;
				why = "keyword " + a_rule.keywords.front();
			}
			if (!a_rule.models.empty()) {
				const auto it = std::ranges::find_if(a_rule.models, [&](const std::string& m) {
					return !a_ctx.modelPathLower.empty() && WildcardMatchI(a_ctx.modelPathLower, m);
				});
				if (it == a_rule.models.end()) return std::nullopt;
				why = "model " + *it;
			}
			return why.empty() ? std::string("form type") : why;
		}

		class JsonSource : public RuleSource
		{
		public:
			std::size_t FileCount() const override { return files_; }
			std::size_t RuleCount() const override { return rules_.size(); }

			void Load(const std::filesystem::path& a_dataDir) override
			{
				WalkConfigFiles(Folder(a_dataDir), ".json", [&](const std::string& a_rel, const std::filesystem::path& a_full) {
					std::ifstream in(a_full);
					const auto    j = nlohmann::json::parse(in, nullptr, false);
					if (j.is_discarded()) return;
					++files_;
					Parse(a_rel, j);
				});
				for (std::size_t i = 0; i < rules_.size(); ++i) {
					for (const auto id : rules_[i].forms) byForm_[id].push_back(i);
					if (!rules_[i].edids.empty() || !rules_[i].keywords.empty() || !rules_[i].models.empty()) dynamic_.push_back(i);
				}
			}

			void Match(const TargetContext& a_ctx, std::vector<RuleHit>& a_out, std::size_t a_max) const override
			{
				std::unordered_set<std::size_t> seen;
				auto eval = [&](std::size_t a_idx) {
					if (a_out.size() >= a_max || !seen.insert(a_idx).second) return;
					const auto& r = rules_[a_idx];
					if (auto why = Check(a_ctx, r); why) {
						a_out.push_back({ Name(), r.file, r.action, std::move(*why), {}, false });
					}
				};
				for (const auto id : { a_ctx.baseFormID, a_ctx.refFormID }) {
					if (const auto it = byForm_.find(id); it != byForm_.end()) {
						for (const auto i : it->second) eval(i);
					}
				}
				for (const auto i : dynamic_) eval(i);
			}

		protected:
			virtual std::filesystem::path Folder(const std::filesystem::path& a_dataDir) const = 0;
			virtual void                  Parse(const std::string& a_file, const nlohmann::json& a_json) = 0;

			std::vector<Rule> rules_;

		private:
			std::unordered_map<RE::FormID, std::vector<std::size_t>> byForm_;
			std::vector<std::size_t>                                 dynamic_;
			std::size_t                                              files_{ 0 };
		};

		class InventoryInjectorSource final : public JsonSource
		{
		public:
			const char* Name() const override { return "InventoryInjector"; }

		protected:
			std::filesystem::path Folder(const std::filesystem::path& a_dataDir) const override { return a_dataDir / "SKSE" / "Plugins" / "InventoryInjector"; }

			void Parse(const std::string& a_file, const nlohmann::json& a_json) override
			{
				const auto rules = a_json.is_object() ? a_json.find("rules") : a_json.end();
				if (!a_json.is_object() || rules == a_json.end() || !rules->is_array()) return;
				for (const auto& item : *rules) {
					const auto match = item.is_object() ? item.find("match") : item.end();
					if (!item.is_object() || match == item.end() || !match->is_object()) continue;
					Rule r{ a_file };
					if (const auto t = match->find("formType"); t != match->end() && t->is_string()) r.type = ParseRecordType(t->get<std::string>());
					ForStrings(*match, "keywords", [&](std::string s) { r.keywords.push_back(FormUtils::ToLower(s)); });
					for (const char* k : { "editorIds", "editorIDs" }) ForStrings(*match, k, [&](std::string s) { r.edids.push_back(FormUtils::ToLower(s)); });
					ForStrings(*match, "models", [&](std::string s) { r.models.push_back(FormUtils::ToLower(s)); });
					for (const char* k : { "forms", "formIds", "formIDs" }) ForStrings(*match, k, [&](std::string s) { AddFormOrEdid(r, s); });
					if (const auto assign = item.find("assign"); assign != item.end() && assign->is_object()) {
						std::string act;
						for (const auto& [key, value] : assign->items()) {
							act += (act.empty() ? "" : ", ") + key + "=" + (value.is_string() ? value.get<std::string>() : value.dump());
						}
						r.action = Truncate(act, 200);
					} else {
						r.action = "InventoryInjector rule";
					}
					rules_.push_back(std::move(r));
				}
			}
		};

		// LightPlacer and SoundDistributor share one entry layout.
		class AttachSource final : public JsonSource
		{
		public:
			AttachSource(const char* a_name, const char* a_folder) :
				name_(a_name), folder_(a_folder) {}

			const char* Name() const override { return name_; }

		protected:
			std::filesystem::path Folder(const std::filesystem::path& a_dataDir) const override { return a_dataDir / folder_; }

			void Parse(const std::string& a_file, const nlohmann::json& a_json) override
			{
				const nlohmann::json* entries = a_json.is_array() ? &a_json : nullptr;
				if (a_json.is_object()) {
					if (const auto it = a_json.find("rules"); it != a_json.end() && it->is_array()) entries = &*it;
				}
				if (!entries) return;
				for (const auto& e : *entries) {
					if (!e.is_object()) continue;
					Rule r{ a_file };
					ForStrings(e, "models", [&](std::string s) {
						auto low = FormUtils::ToLower(s);
						std::ranges::replace(low, '/', '\\');
						r.models.push_back(std::move(low));
					});
					ForStrings(e, "forms", [&](std::string s) { AddFormOrEdid(r, s); });
					ForStrings(e, "keywords", [&](std::string s) { r.keywords.push_back(FormUtils::ToLower(s)); });
					if (r.Empty()) continue;
					if (const auto lights = e.find("lights"); lights != e.end() && lights->is_array()) {
						r.action = std::format("adds {} light(s)", lights->size());
					} else if (e.contains("sounds")) {
						r.action = "adds a sound";
					} else {
						r.action = std::format("{} entry", name_);
					}
					rules_.push_back(std::move(r));
				}
			}

		private:
			const char* name_;
			const char* folder_;
		};
	}

	std::unique_ptr<RuleSource> MakeInventoryInjector() { return std::make_unique<InventoryInjectorSource>(); }
	std::unique_ptr<RuleSource> MakeLightPlacer() { return std::make_unique<AttachSource>("LightPlacer", "LightPlacer"); }
	std::unique_ptr<RuleSource> MakeSoundDistributor() { return std::make_unique<AttachSource>("SoundDistributor", "SoundDistributor"); }
}
