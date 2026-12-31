#include "UI/Settings.h"
#include "Runtime/EffectCommon.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

namespace Krypton::UI
{
	namespace
	{
		std::filesystem::path SettingsPath()
		{
			return Runtime::GetKryptonSettingsDir() / "Krypton_Settings.json";
		}
	}

	Settings* Settings::GetSingleton()
	{
		static Settings instance;
		return &instance;
	}

	void Settings::Load()
	{
		if (loaded_) {
			return;
		}
		loaded_ = true;
		try {
			std::ifstream in(SettingsPath(), std::ios::binary);
			if (!in) {
				return;
			}
			const auto j = nlohmann::json::parse(in, nullptr, true, true);
			data_.language = j.value("language", std::string{});
			data_.uiScale = std::clamp(j.value("uiScale", 1.0f), 0.8f, 1.6f);
			data_.freeLook = j.value("freeLook", true);
			data_.confirmDangerous = j.value("confirmDangerous", true);
			data_.gizmoHotkeys = j.value("gizmoHotkeys", true);
			data_.showToasts = j.value("showToasts", true);
			data_.leftDockW = std::clamp(j.value("leftDockW", 0.0f), 0.0f, 4000.0f);
			data_.rightDockW = std::clamp(j.value("rightDockW", 0.0f), 0.0f, 4000.0f);
			data_.leftDockOpen = j.value("leftDockOpen", true);
			data_.rightDockOpen = j.value("rightDockOpen", true);
			data_.itemSource = std::clamp(j.value("itemSource", 1), 0, 2);
			data_.buildUi = j.value("buildUi", std::string{});
			if (const auto r = j.find("recentRefs"); r != j.end() && r->is_array()) {
				for (const auto& v : *r) {
					if (v.is_string()) {
						data_.recentRefs.push_back(v.get<std::string>());
					}
				}
			}
		} catch (const std::exception& e) {
			logger::warn("[Settings] Could not read {}: {}", FormUtils::PathToUtf8(SettingsPath()), e.what());
		}
	}

	void Settings::SaveAsync()
	{
		nlohmann::json j;
		j["language"] = data_.language;
		j["uiScale"] = data_.uiScale;
		j["freeLook"] = data_.freeLook;
		j["confirmDangerous"] = data_.confirmDangerous;
		j["gizmoHotkeys"] = data_.gizmoHotkeys;
		j["showToasts"] = data_.showToasts;
		j["leftDockW"] = data_.leftDockW;
		j["rightDockW"] = data_.rightDockW;
		j["leftDockOpen"] = data_.leftDockOpen;
		j["rightDockOpen"] = data_.rightDockOpen;
		j["recentRefs"] = data_.recentRefs;
		j["itemSource"] = data_.itemSource;
		j["buildUi"] = data_.buildUi;
		std::thread([text = j.dump(2)]() {
			static std::mutex s_mutex;
			std::scoped_lock  lk(s_mutex);
			try {
				const auto      path = SettingsPath();
				std::error_code ec;
				std::filesystem::create_directories(path.parent_path(), ec);
				auto tmp = path;
				tmp += ".tmp";
				{
					std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
					if (!out) {
						logger::error("[Settings] Could not open {} for writing.", FormUtils::PathToUtf8(tmp));
						return;
					}
					out << text;
				}
				std::filesystem::rename(tmp, path, ec);
				if (ec) {
					logger::error("[Settings] Could not replace {}: {}", FormUtils::PathToUtf8(path), ec.message());
					std::filesystem::remove(tmp, ec);
				}
			} catch (const std::exception& e) {
				logger::error("[Settings] Could not save: {}", e.what());
			}
		}).detach();
	}

	void Settings::ApplyLanguage()
	{
		Load();
		// English unless the user picked another language in Settings > Language.
		SetLanguageCode(data_.language.empty() ? std::string("en") : data_.language);
	}

	void Settings::AddRecentRef(std::string_view a_spec, std::string_view a_name)
	{
		if (a_spec.empty()) {
			return;
		}
		std::string entry = std::format("{}|{}", a_spec, a_name);
		const auto  specPrefix = std::format("{}|", a_spec);
		std::erase_if(data_.recentRefs, [&](const std::string& e) { return e.starts_with(specPrefix); });
		data_.recentRefs.insert(data_.recentRefs.begin(), std::move(entry));
		if (data_.recentRefs.size() > 12) {
			data_.recentRefs.resize(12);
		}
		SaveAsync();
	}
}
