#include "UI/Localization.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>
#include <regex>

namespace Krypton::UI
{
	namespace
	{
		struct StrHash
		{
			using is_transparent = void;
			std::size_t operator()(std::string_view a_s) const noexcept { return std::hash<std::string_view>{}(a_s); }
		};
		using StringTable = std::unordered_map<std::string, std::string, StrHash, std::equal_to<>>;

		struct Language
		{
			LanguageInfo                 info;
			StringTable                  strings;
			std::vector<HelpSectionText> help;
		};

		// Loaded once and never modified afterwards, so translated pointers stay valid.
		std::once_flag                         s_loadOnce;
		std::vector<std::unique_ptr<Language>> s_languages;  // [0] = built-in English
		std::vector<LanguageInfo>              s_infos;
		std::atomic<const Language*>           s_active{ nullptr };

		std::mutex  s_cacheMutex;
		StringTable s_suffixCache;  // (code + '\x1f' + "Visible##id") -> "Видимое##id"

		std::filesystem::path LanguageDir()
		{
			return std::filesystem::path{ "Data" } / "SKSE" / "Plugins" / "Krypton" / "Languages";
		}

		// printf conversions and {} fields must match, or a translation could crash ImGui's
		// formatting or std::format. Mismatching entries are dropped (English is shown instead).
		std::vector<std::string> Placeholders(std::string_view a_s)
		{
			static const std::regex re(R"(%[-+ #0]*\d*(?:\.\d+)?(?:zu|llu|lld|ll[dux]|l[dux]|[dfsxXuci])|%%|\{[^{}]*\})");
			std::vector<std::string> out;
			const std::string        s(a_s);
			for (auto it = std::sregex_iterator(s.begin(), s.end(), re); it != std::sregex_iterator(); ++it) {
				out.push_back(it->str());
			}
			return out;
		}

		std::unique_ptr<Language> LoadFile(const std::filesystem::path& a_path)
		{
			std::ifstream in(a_path, std::ios::binary);
			if (!in) return nullptr;
			const nlohmann::json j = nlohmann::json::parse(in, nullptr, true, true);  // comments allowed

			auto lang = std::make_unique<Language>();
			lang->info.code = FormUtils::ToLower(j.value("code", FormUtils::PathToUtf8(a_path.stem())));
			lang->info.name = j.value("name", lang->info.code);
			lang->info.font = j.value("font", std::string{});
			if (const auto g = j.find("glyphs"); g != j.end()) {
				if (g->is_string()) lang->info.glyphs.push_back(FormUtils::ToLower(g->get<std::string>()));
				else if (g->is_array()) {
					for (const auto& v : *g) {
						if (v.is_string()) lang->info.glyphs.push_back(FormUtils::ToLower(v.get<std::string>()));
					}
				}
			}

			std::size_t dropped = 0;
			if (const auto s = j.find("strings"); s != j.end() && s->is_object()) {
				lang->strings.reserve(s->size());
				for (const auto& [en, tr] : s->items()) {
					if (!tr.is_string()) continue;
					auto text = tr.get<std::string>();
					if (text.empty()) continue;  // untranslated template entry
					if (Placeholders(en) != Placeholders(text)) {
						if (dropped++ < 10) {
							logger::warn("[Localization] {}: placeholders differ, entry ignored: \"{}\"", lang->info.code, en);
						}
						continue;
					}
					lang->strings.emplace(en, std::move(text));
				}
			}
			if (const auto h = j.find("help"); h != j.end() && h->is_array()) {
				for (const auto& sec : *h) {
					if (!sec.is_object()) continue;
					HelpSectionText t{ sec.value("title", std::string{}), sec.value("body", std::string{}) };
					if (!t.title.empty()) lang->help.push_back(std::move(t));
				}
			}
			lang->info.strings = lang->strings.size();
			logger::info("[Localization] Loaded language '{}' ({}) from {}: {} strings, {} help sections{}.",
				lang->info.code, lang->info.name, FormUtils::PathToUtf8(a_path.filename()), lang->strings.size(), lang->help.size(),
				dropped ? std::format(", {} ignored", dropped) : std::string{});
			return lang;
		}

		void DoLoad()
		{
			auto en = std::make_unique<Language>();
			en->info.code = "en";
			en->info.name = "English";
			s_languages.push_back(std::move(en));

			std::error_code ec;
			const auto      dir = LanguageDir();
			if (std::filesystem::is_directory(dir, ec)) {
				std::vector<std::filesystem::path> files;
				for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
					const auto& p = e.path();
					const auto  name = FormUtils::PathToUtf8(p.filename());
					if (!e.is_regular_file(ec) || name.starts_with("_") || FormUtils::ToLower(FormUtils::PathToUtf8(p.extension())) != ".json") {
						continue;
					}
					files.push_back(p);
				}
				std::ranges::sort(files);
				for (const auto& p : files) {
					try {
						auto lang = LoadFile(p);
						if (!lang || lang->info.code.empty() || lang->info.code == "en") continue;
						const bool dup = std::ranges::any_of(s_languages, [&](const auto& l) { return l->info.code == lang->info.code; });
						if (dup) {
							logger::warn("[Localization] Duplicate language code '{}' in {} - skipped.", lang->info.code, FormUtils::PathToUtf8(p.filename()));
							continue;
						}
						s_languages.push_back(std::move(lang));
					} catch (const std::exception& ex) {
						logger::error("[Localization] Failed to read {}: {}", FormUtils::PathToUtf8(p.filename()), ex.what());
					}
				}
			} else {
				logger::info("[Localization] No language folder ({}); English only.", FormUtils::PathToUtf8(dir));
			}

			for (const auto& l : s_languages) s_infos.push_back(l->info);
			s_active.store(s_languages.front().get(), std::memory_order_release);
		}

		const Language* Active()
		{
			LoadLanguages();
			return s_active.load(std::memory_order_acquire);
		}
	}

	void LoadLanguages()
	{
		std::call_once(s_loadOnce, [] {
			try {
				DoLoad();
			} catch (...) {
				if (s_languages.empty()) {
					auto en = std::make_unique<Language>();
					en->info.code = "en";
					en->info.name = "English";
					s_languages.push_back(std::move(en));
					s_infos.push_back(s_languages.front()->info);
				}
				s_active.store(s_languages.front().get(), std::memory_order_release);
			}
		});
	}

	const std::vector<LanguageInfo>& GetLanguages()
	{
		LoadLanguages();
		return s_infos;
	}

	std::string GetLanguageCode()
	{
		const auto* l = Active();
		return l ? l->info.code : std::string{ "en" };
	}

	bool IsEnglish() noexcept
	{
		const auto* l = s_active.load(std::memory_order_acquire);
		return !l || l->info.code == "en";
	}

	std::string SetLanguageCode(std::string_view a_code)
	{
		LoadLanguages();
		const auto code = FormUtils::ToLower(FormUtils::Trim(a_code));
		for (const auto& l : s_languages) {
			if (l->info.code == code) {
				s_active.store(l.get(), std::memory_order_release);
				return l->info.code;
			}
		}
		if (!code.empty() && code != "en") {
			logger::warn("[Localization] Language '{}' not found in {} - using English.", code, FormUtils::PathToUtf8(LanguageDir()));
		}
		s_active.store(s_languages.front().get(), std::memory_order_release);
		return "en";
	}

	const std::vector<HelpSectionText>* GetLanguageHelp()
	{
		const auto* l = Active();
		return (l && !l->help.empty()) ? &l->help : nullptr;
	}

	const char* Tr(const char* a_en)
	{
		if (!a_en) return a_en;
		const auto* lang = s_active.load(std::memory_order_acquire);
		if (!lang || lang->strings.empty()) {
			return a_en;
		}
		const std::string_view full(a_en);
		const auto             idPos = full.find("##");
		if (idPos == std::string_view::npos) {
			const auto it = lang->strings.find(full);
			return it != lang->strings.end() ? it->second.c_str() : a_en;
		}
		const auto it = lang->strings.find(full.substr(0, idPos));
		if (it == lang->strings.end()) {
			return a_en;
		}
		std::string key = lang->info.code;
		key += '\x1f';
		key += full;
		std::scoped_lock lk(s_cacheMutex);
		if (const auto c = s_suffixCache.find(key); c != s_suffixCache.end()) {
			return c->second.c_str();  // node-based map: element addresses are stable
		}
		std::string out(it->second);
		out.append(full.substr(idPos));
		return s_suffixCache.emplace(std::move(key), std::move(out)).first->second.c_str();
	}
}
