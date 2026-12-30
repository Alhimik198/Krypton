#include "Building/ProjectRules.h"
#include "Building/PlacementStore.h"
#include "KryptonVersion.h"
#include "Runtime/EffectShaderEngine.h"
#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"
#include "Runtime/ModelSwapEngine.h"
#include "Runtime/SoundAttachEngine.h"
#include "Runtime/VfxAttachEngine.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

namespace Krypton::Building::ProjectRules
{
	namespace
	{
		using json = nlohmann::json;
		using Runtime::EffectScope;
		namespace fs = std::filesystem;

		thread_local int t_quiet = 0;

		std::mutex                         g_lock;
		std::map<std::string, std::string> g_fromMod;   // rule id -> project
		std::set<std::string>              g_projects;  // whose file was read
		std::vector<Conflict>              g_conflicts;
		std::vector<Conflict>              g_editConflicts;

		// What differs between the five engines with scoped rules.
		struct Light
		{
			static constexpr const char* kName = "light";
			using Engine = Runtime::EnbLightEngine;
			using Rule = Runtime::EnbLightRecord;
			static auto& Items(auto& r) { return r.emitters; }
		};
		struct Vfx
		{
			static constexpr const char* kName = "vfx";
			using Engine = Runtime::VfxAttachEngine;
			using Rule = Runtime::VfxRule;
			static auto& Items(auto& r) { return r.attachments; }
		};
		struct Material
		{
			static constexpr const char* kName = "material";
			using Engine = Runtime::MaterialOverrideEngine;
			using Rule = Runtime::MaterialRule;
			static auto& Items(auto& r) { return r.parts; }
		};
		struct Shader
		{
			static constexpr const char* kName = "shader";
			using Engine = Runtime::EffectShaderEngine;
			using Rule = Runtime::EffectShaderRule;
			static auto& Items(auto& r) { return r.shaders; }
		};
		struct Sound
		{
			static constexpr const char* kName = "sound";
			using Engine = Runtime::SoundAttachEngine;
			using Rule = Runtime::SoundRule;
			static auto& Items(auto& r) { return r.sounds; }
		};
		constexpr const char* kModel = "model";

		template <class Fn>
		void ForKinds(Fn&& a_fn)
		{
			a_fn(Light{});
			a_fn(Vfx{});
			a_fn(Material{});
			a_fn(Shader{});
			a_fn(Sound{});
		}

		const char* ScopeWord(EffectScope a_s) { return a_s == EffectScope::Reference ? "ref" : a_s == EffectScope::BaseForm ? "base" : "model"; }

		std::optional<EffectScope> ScopeOf(std::string_view a_word)
		{
			if (a_word == "ref") return EffectScope::Reference;
			if (a_word == "base") return EffectScope::BaseForm;
			if (a_word == "model") return EffectScope::ModelPath;
			return std::nullopt;
		}

		std::string Norm(EffectScope a_s, std::string_view a_key) { return a_s == EffectScope::ModelPath ? Runtime::NormalizeModelKey(a_key) : Runtime::NormalizeSpecKey(a_key); }

		std::string MakeId(std::string_view a_kind, EffectScope a_s, std::string_view a_key) { return std::format("{}|{}|{}", a_kind, ScopeWord(a_s), Norm(a_s, a_key)); }

		struct Parts
		{
			std::string kind, key;
			EffectScope scope{};
		};
		std::optional<Parts> Split(const std::string& a_id)
		{
			const auto a = a_id.find('|');
			const auto b = a == std::string::npos ? a : a_id.find('|', a + 1);
			if (b == std::string::npos) {
				return std::nullopt;
			}
			const auto s = ScopeOf(std::string_view(a_id).substr(a + 1, b - a - 1));
			return s ? std::optional{ Parts{ a_id.substr(0, a), a_id.substr(b + 1), *s } } : std::nullopt;
		}

		template <class K>
		json ToJson(const typename K::Rule& a_r)
		{
			json j{ { "kind", K::kName }, { "scope", ScopeWord(a_r.scope) }, { "key", a_r.key }, { "name", a_r.displayName }, { "items", json::array() } };
			for (const auto& i : K::Items(a_r)) {
				j["items"].push_back(K::Engine::ItemToJson(i));
			}
			if constexpr (std::is_same_v<K, Sound>) {
				if (a_r.muteOriginal) {
					j["muteOriginal"] = true;
				}
			}
			return j;
		}

		// nullopt: its plugin is not loaded here.
		template <class K>
		std::optional<typename K::Rule> FromJson(const json& a_j)
		{
			typename K::Rule r;
			r.scope = *ScopeOf(a_j.at("scope").template get<std::string>());
			r.key = Norm(r.scope, a_j.at("key").template get<std::string>());
			r.displayName = a_j.value("name", r.key);
			r.enabled = true;
			if (r.key.empty()) {
				return std::nullopt;
			}
			if (r.scope != EffectScope::ModelPath) {
				r.formID = FormUtils::ResolveFormSpec(r.key);
				if (r.formID == 0 && !Runtime::IsPlacedKey(r.key)) {
					return std::nullopt;
				}
			}
			for (const auto& i : a_j.value("items", json::array())) {
				auto item = K::Engine::ItemFromJson(i);
				if constexpr (std::is_same_v<K, Shader>) {
					if (item.shaderFormID == 0) continue;
				}
				if constexpr (std::is_same_v<K, Sound>) {
					if (item.soundFormID == 0) continue;
				}
				K::Items(r).push_back(std::move(item));
			}
			bool any = !K::Items(r).empty();
			if constexpr (std::is_same_v<K, Sound>) {
				r.muteOriginal = a_j.value("muteOriginal", false);
				any |= r.muteOriginal;
			}
			return any ? std::optional{ std::move(r) } : std::nullopt;
		}

		json ModelJson(const Runtime::MeshOverrideRecord& a_r)
		{
			return { { "kind", kModel }, { "scope", a_r.byReference ? "ref" : "base" }, { "key", Runtime::NormalizeSpecKey(a_r.spec) }, { "original", a_r.originalModel },
				{ "source", a_r.sourceMod }, { "target", a_r.targetModel } };
		}

		std::optional<Runtime::MeshOverrideRecord> ModelFrom(const json& a_j)
		{
			Runtime::MeshOverrideRecord r;
			r.spec = a_j.at("key").get<std::string>();
			r.formID = FormUtils::ResolveFormSpec(r.spec);
			r.originalModel = a_j.value("original", std::string{});
			r.sourceMod = a_j.value("source", std::string{});
			r.targetModel = a_j.value("target", std::string{});
			r.byReference = a_j.at("scope").get<std::string>() == "ref";
			return r.formID != 0 && !r.targetModel.empty() ? std::optional{ r } : std::nullopt;
		}

		fs::path Utf8(const std::string& a_s) { return fs::path{ std::u8string(a_s.begin(), a_s.end()) }; }
	}

	Quiet::Quiet() { ++t_quiet; }
	Quiet::~Quiet() { --t_quiet; }

	void Changed(const char* a_kind, int a_scope, std::string_view a_key, bool a_gone)
	{
		if (t_quiet == 0) {
			PlacementStore::GetSingleton()->ClaimRule(MakeId(a_kind, static_cast<EffectScope>(a_scope), a_key), a_gone);
		}
	}

	std::string IdOf(const json& a_rule)
	{
		if (!a_rule.is_object() || !a_rule.contains("kind") || !a_rule.contains("scope") || !a_rule.contains("key") || !a_rule["kind"].is_string() ||
			!a_rule["scope"].is_string() || !a_rule["key"].is_string()) {
			return {};
		}
		const auto s = ScopeOf(a_rule["scope"].get<std::string>());
		return s ? MakeId(a_rule["kind"].get<std::string>(), *s, a_rule["key"].get<std::string>()) : std::string{};
	}

	std::string PlacedOf(const std::string& a_id)
	{
		const auto p = Split(a_id);
		return p && p->scope == EffectScope::Reference && Runtime::IsPlacedKey(p->key) ? p->key.substr(7) : std::string{};
	}

	json WithKey(json a_rule, const std::string& a_key)
	{
		a_rule["key"] = a_key;
		return a_rule;
	}

	std::vector<std::string> Working()
	{
		std::vector<std::string> out;
		ForKinds([&]<class K>(K) {
			for (const auto& r : K::Engine::GetSingleton()->GetAllRecords()) {
				out.push_back(MakeId(K::kName, r.scope, r.key));
			}
		});
		for (const auto& r : Runtime::ModelSwapEngine::GetSingleton()->GetPersistentRecords()) {
			out.push_back(MakeId(kModel, r.byReference ? EffectScope::Reference : EffectScope::BaseForm, r.spec));
		}
		return out;
	}

	std::optional<json> Read(const std::string& a_id)
	{
		const auto p = Split(a_id);
		if (!p) {
			return std::nullopt;
		}
		std::optional<json> out;
		ForKinds([&]<class K>(K) {
			if (p->kind == K::kName) {
				if (const auto r = K::Engine::GetSingleton()->FindPersistentRecord(p->scope, p->key); r) {
					out = ToJson<K>(*r);
				}
			}
		});
		if (p->kind == kModel) {
			for (const auto& r : Runtime::ModelSwapEngine::GetSingleton()->GetPersistentRecords()) {
				if (r.byReference == (p->scope == EffectScope::Reference) && Runtime::NormalizeSpecKey(r.spec) == p->key) {
					out = ModelJson(r);
				}
			}
		}
		return out;
	}

	bool Put(const json& a_rule, std::string& a_error)
	{
		const auto id = IdOf(a_rule);
		if (id.empty()) {
			return true;
		}
		const Quiet quiet;
		const auto  kind = a_rule["kind"].get<std::string>();
		bool        ok = true;
		try {
			ForKinds([&]<class K>(K) {
				if (kind == K::kName) {
					if (auto r = FromJson<K>(a_rule); r) {
						ok = K::Engine::GetSingleton()->SaveRecord(*r, a_error);
					} else {
						logger::warn("[Projects] {} cannot be put back: its plugin is not loaded.", id);
					}
				}
			});
			if (kind == kModel) {
				if (const auto r = ModelFrom(a_rule); r) {
					auto* eng = Runtime::ModelSwapEngine::GetSingleton();
					eng->SavePersistentOverride(*r);
					ok = eng->WritePatchFile(a_error);
					if (std::error_code ec; ok && !fs::exists(fs::path{ "Data" } / "meshes" / Utf8(r->targetModel), ec)) {
						eng->LoadPatchFile(true);  // makes the missing model again
					}
				}
			}
		} catch (const std::exception& e) {
			a_error = e.what();
			ok = false;
		}
		return ok;
	}

	bool Drop(const std::string& a_id)
	{
		const auto p = Split(a_id);
		if (!p) {
			return false;
		}
		const Quiet quiet;
		std::string msg;
		bool        ok = false;
		ForKinds([&]<class K>(K) {
			if (p->kind == K::kName) {
				ok = K::Engine::GetSingleton()->RemoveRecord(p->scope, p->key, msg);
			}
		});
		if (p->kind == kModel) {
			auto* eng = Runtime::ModelSwapEngine::GetSingleton();
			ok = eng->RemovePersistentOverride(FormUtils::ResolveFormSpec(p->key), p->scope == EffectScope::Reference) && eng->WritePatchFile(msg);
		}
		if (!ok) {
			logger::error("[Projects] {} stays in Krypton's files: {}", a_id, msg);
		}
		return ok;
	}

	void ShowNow(const std::vector<std::string>& a_ids)
	{
		std::unordered_set<RE::FormID> refs, bases;  // with another model
		for (const auto& id : a_ids) {
			const auto p = Split(id);
			if (!p) {
				continue;
			}
			const auto form = p->scope == EffectScope::ModelPath ? 0 : FormUtils::ResolveFormSpec(p->key);
			ForKinds([&]<class K>(K) {
				if (p->kind == K::kName) {
					K::Engine::GetSingleton()->RefreshMatchingLoaded(p->scope, p->key, form);
				}
			});
			if (p->kind == kModel && form != 0) {
				(p->scope == EffectScope::Reference ? refs : bases).insert(form);
			}
		}
		if (refs.empty() && bases.empty()) {
			return;
		}
		std::vector<RE::TESObjectREFR*> found;
		if (auto* tes = RE::TES::GetSingleton(); tes) {
			tes->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				if (a_ref && a_ref->Get3D() && (refs.contains(a_ref->GetFormID()) || (a_ref->GetBaseObject() && bases.contains(a_ref->GetBaseObject()->GetFormID())))) {
					found.push_back(a_ref);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}
		for (auto* ref : found) {
			std::string msg;
			Runtime::ModelSwapEngine::Refresh3D(ref, msg);
		}
	}

	fs::path FileIn(const fs::path& a_mod, const std::string& a_project) { return a_mod / "SKSE" / "Plugins" / "Krypton" / "Projects" / Utf8(a_project + ".json"); }

	bool IsOurs(const fs::path& a_mod, const std::string& a_project)
	{
		std::ifstream in(FileIn(a_mod, a_project), std::ios::binary);
		const auto    j = in ? json::parse(in, nullptr, false) : json();
		return j.is_object() && j.value("project", std::string{}) == a_project && j.contains("rules");
	}

	std::string Write(const fs::path& a_mod, const std::string& a_project, const std::vector<json>& a_rules, std::size_t& a_models)
	{
		constexpr const char* kFail = "Could not write the file. See Krypton.log.";
		const auto            path = FileIn(a_mod, a_project);
		std::error_code       ec;
		a_models = 0;
		if (a_rules.empty()) {
			if (IsOurs(a_mod, a_project)) {
				fs::remove(path, ec);
			}
			return {};
		}
		json out{ { "version", 1 }, { "project", a_project }, { "krypton", KRYPTON_VERSION_STRING }, { "rules", json::array() } };
		for (const auto& r : a_rules) {
			if (r.value("kind", std::string{}) == kModel) {
				// The game loads the model from Data: the mod has to bring it.
				const auto rel = fs::path{ "meshes" } / Utf8(r.value("target", std::string{}));
				const auto to = a_mod / rel;
				if (fs::exists(fs::path{ "Data" } / rel, ec)) {
					fs::create_directories(to.parent_path(), ec);
					fs::copy_file(fs::path{ "Data" } / rel, to, fs::copy_options::overwrite_existing, ec);
				}
				if (!fs::exists(to)) {
					logger::error("[Projects] The model {} could not be copied into the mod: {}", FormUtils::PathToUtf8(rel), ec.message());
					return kFail;
				}
				++a_models;
			}
			out["rules"].push_back(r);
		}
		fs::create_directories(path.parent_path(), ec);
		auto tmp = path;
		tmp += ".tmp";
		{
			std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
			f << out.dump(1, '\t');
			f.close();
			if (!f) {
				logger::error("[Projects] Could not write {}.", FormUtils::PathToUtf8(tmp));
				return kFail;
			}
		}
		fs::rename(tmp, path, ec);
		if (ec) {
			logger::error("[Projects] Could not write {}: {}", FormUtils::PathToUtf8(path), ec.message());
			return kFail;
		}
		return {};
	}

	std::vector<Conflict> Conflicts()
	{
		std::scoped_lock lk(g_lock);
		auto             out = g_conflicts;
		out.insert(out.end(), g_editConflicts.begin(), g_editConflicts.end());
		return out;
	}

	void SetEditConflicts(std::vector<Conflict> a_list)
	{
		std::scoped_lock lk(g_lock);
		g_editConflicts = std::move(a_list);
	}

	void LoadMods()
	{
		std::map<std::string, std::pair<std::string, json>> rules;  // id -> project, rule
		std::set<std::string>                               projects;
		std::vector<Conflict>                               conflicts;
		std::vector<fs::path>                               files;
		std::error_code                                     ec;
		for (const auto& e : fs::directory_iterator(fs::path{ "Data" } / "SKSE" / "Plugins" / "Krypton" / "Projects", ec)) {
			if (e.path().extension() == L".json") {
				files.push_back(e.path());
			}
		}
		std::ranges::sort(files);
		for (const auto& f : files) {
			try {
				std::ifstream in(f, std::ios::binary);
				const auto    j = json::parse(in);
				const auto    project = j.at("project").get<std::string>();
				for (const auto& r : j.at("rules")) {
					const auto id = IdOf(r);
					if (id.empty()) {
						continue;
					}
					if (const auto [it, added] = rules.try_emplace(id, project, r); !added) {
						logger::warn("[Projects] {} is in the mods of '{}' and '{}': the first one is used.", id, it->second.first, project);
						conflicts.push_back({ r.value("kind", std::string{}), r.value("name", r.value("key", std::string{})), it->second.first, project });
					}
				}
				projects.insert(project);
			} catch (const std::exception& e) {
				logger::error("[Projects] {} cannot be read: {}", FormUtils::PathToUtf8(f), e.what());
			}
		}
		std::size_t used = 0;
		const auto  each = [&](const char* a_kind, auto&& a_take) {
            for (const auto& [id, r] : rules) {
                if (r.second.value("kind", std::string{}) != a_kind) {
                    continue;
                }
                try {
                    if (a_take(r.second)) {
                        ++used;
                    } else {
                        logger::warn("[Projects] {} of '{}' is left out: something it needs is not loaded.", id, r.first);
                    }
                } catch (const std::exception& e) {
                    logger::error("[Projects] {} of '{}' is damaged: {}", id, r.first, e.what());
                }
            }
		};
		ForKinds([&]<class K>(K) {
			std::vector<typename K::Rule> list;
			each(K::kName, [&](const json& a_j) {
				auto r = FromJson<K>(a_j);
				if (r) list.push_back(std::move(*r));
				return r.has_value();
			});
			K::Engine::GetSingleton()->SetModRules(std::move(list));
		});
		std::vector<Runtime::MeshOverrideRecord> models;
		each(kModel, [&](const json& a_j) {
			const auto r = ModelFrom(a_j);
			if (!r || !fs::exists(fs::path{ "Data" } / "meshes" / Utf8(r->targetModel), ec)) {
				return false;
			}
			models.push_back(*r);
			return true;
		});
		Runtime::ModelSwapEngine::GetSingleton()->SetModRules(std::move(models));

		std::scoped_lock lk(g_lock);
		g_conflicts = std::move(conflicts);
		g_fromMod.clear();
		for (const auto& [id, r] : rules) {
			g_fromMod[id] = r.first;
		}
		g_projects = std::move(projects);
		if (!files.empty()) {
			logger::info("[Projects] Rules of {} mod(s): {} read, {} in use.", files.size(), rules.size(), used);
		}
	}

	bool Present(const std::string& a_project)
	{
		std::scoped_lock lk(g_lock);
		return g_projects.contains(a_project);
	}

	std::string FromMod(const std::string& a_id)
	{
		// A placed object: the mod has the rule under the number in its plugin.
		if (const auto placed = PlacedOf(a_id); !placed.empty()) {
			const auto key = PlacementStore::GetSingleton()->PluginKeyOf(placed);
			const auto p = Split(a_id);
			return key.empty() ? std::string{} : FromMod(MakeId(p->kind, EffectScope::Reference, key));
		}
		std::scoped_lock lk(g_lock);
		const auto       it = g_fromMod.find(a_id);
		return it != g_fromMod.end() ? it->second : std::string{};
	}

	std::size_t ModCount(std::string_view a_kind)
	{
		std::scoped_lock lk(g_lock);
		return std::ranges::count_if(g_fromMod, [&](const auto& kv) { return Split(kv.first) && kv.first.starts_with(std::string(a_kind) + "|"); });
	}
}
