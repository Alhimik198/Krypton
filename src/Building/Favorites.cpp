#include "Building/Favorites.h"
#include "Building/BuildOutput.h"
#include "Runtime/EffectCommon.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

namespace Krypton::Building
{
	namespace
	{
		std::filesystem::path ReadPath() { return Runtime::GetKryptonDataDir() / "BuildFavorites.json"; }
		std::filesystem::path WritePath() { return Output::PathFor(std::filesystem::path{ "SKSE" } / "Plugins" / "Krypton" / "BuildFavorites.json"); }

		std::string SpecOf(RE::FormID a_base) { return FormUtils::FormatBosFormSpec(RE::TESForm::LookupByID(a_base)); }
	}

	Favorites* Favorites::GetSingleton()
	{
		static Favorites instance;
		return &instance;
	}

	void Favorites::Load()
	{
		std::vector<Group> groups;
		try {
			std::ifstream in(ReadPath(), std::ios::binary);
			if (in) {
				const auto j = nlohmann::json::parse(in);
				for (const auto& g : j.value("groups", nlohmann::json::array())) {
					Group group{ g.value("name", std::string{}), {} };
					if (group.name.empty()) {
						continue;
					}
					for (const auto& s : g.value("objects", nlohmann::json::array())) {
						if (s.is_string()) {
							group.specs.push_back(s.get<std::string>());
						}
					}
					groups.push_back(std::move(group));
				}
			}
		} catch (const std::exception& e) {
			logger::error("[Favorites] Could not read {}: {}", FormUtils::PathToUtf8(ReadPath()), e.what());
		}
		std::scoped_lock lk(lock_);
		groups_ = std::move(groups);
		logger::info("[Favorites] {} group(s) loaded.", groups_.size());
	}

	void Favorites::SaveLocked() const
	{
		nlohmann::json j;
		j["version"] = 1;
		auto& arr = j["groups"] = nlohmann::json::array();
		for (const auto& g : groups_) {
			arr.push_back({ { "name", g.name }, { "objects", g.specs } });
		}
		const auto path = WritePath();
		try {
			std::filesystem::create_directories(path.parent_path());
			auto tmp = path;
			tmp += ".tmp";
			{
				std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
				out << j.dump(1, '\t');
				if (!out) {
					logger::error("[Favorites] Could not write {}.", FormUtils::PathToUtf8(tmp));
					return;
				}
			}
			std::filesystem::rename(tmp, path);
			logger::info("[Save] Wrote '{}' ({} group(s)).", FormUtils::PathToUtf8(path), groups_.size());
		} catch (const std::exception& e) {
			logger::error("[Favorites] Could not write {}: {}", FormUtils::PathToUtf8(path), e.what());
		}
	}

	std::vector<Favorites::Group>::iterator Favorites::FindLocked(const std::string& a_name)
	{
		return std::ranges::find_if(groups_, [&](const Group& g) { return FormUtils::ToLower(g.name) == FormUtils::ToLower(a_name); });
	}

	std::vector<FavoriteGroup> Favorites::Groups() const
	{
		std::scoped_lock           lk(lock_);
		std::vector<FavoriteGroup> out;
		for (const auto& g : groups_) {
			FavoriteGroup v{ g.name, {} };
			for (const auto& s : g.specs) {
				if (const auto id = FormUtils::ResolveFormSpec(s); id != 0) {
					v.items.push_back(id);
				}
			}
			out.push_back(std::move(v));
		}
		return out;
	}

	std::optional<std::string> Favorites::GroupOf(RE::FormID a_base) const
	{
		const auto spec = SpecOf(a_base);
		std::scoped_lock lk(lock_);
		for (const auto& g : groups_) {
			if (std::ranges::find(g.specs, spec) != g.specs.end()) {
				return g.name;
			}
		}
		return std::nullopt;
	}

	std::size_t Favorites::Count() const
	{
		std::scoped_lock lk(lock_);
		std::size_t      n = 0;
		for (const auto& g : groups_) {
			n += g.specs.size();
		}
		return n;
	}

	void Favorites::Add(RE::FormID a_base, const std::string& a_group)
	{
		const auto spec = SpecOf(a_base);
		if (spec.empty()) {
			return;
		}
		const auto name = a_group.empty() ? std::string{ kDefaultGroup } : a_group;
		std::scoped_lock lk(lock_);
		for (auto& g : groups_) {
			std::erase(g.specs, spec);
		}
		auto it = FindLocked(name);
		if (it == groups_.end()) {
			groups_.push_back({ name, {} });
			it = std::prev(groups_.end());
		}
		it->specs.push_back(spec);
		SaveLocked();
	}

	void Favorites::Remove(RE::FormID a_base)
	{
		const auto       spec = SpecOf(a_base);
		std::scoped_lock lk(lock_);
		for (auto& g : groups_) {
			std::erase(g.specs, spec);
		}
		SaveLocked();
	}

	void Favorites::SetOrder(const std::string& a_group, const std::vector<RE::FormID>& a_items)
	{
		std::vector<std::string> loaded;
		for (const auto id : a_items) {
			if (auto s = SpecOf(id); !s.empty()) {
				loaded.push_back(std::move(s));
			}
		}
		std::scoped_lock lk(lock_);
		const auto       it = FindLocked(a_group);
		if (it == groups_.end()) {
			return;
		}
		// Keep entries of missing plugins at the end.
		std::vector<std::string> rest;
		for (const auto& s : it->specs) {
			if (std::ranges::find(loaded, s) == loaded.end()) {
				rest.push_back(s);
			}
		}
		std::erase_if(loaded, [&](const std::string& s) { return std::ranges::find(it->specs, s) == it->specs.end(); });
		loaded.insert(loaded.end(), rest.begin(), rest.end());
		it->specs = std::move(loaded);
		SaveLocked();
	}

	bool Favorites::AddGroup(const std::string& a_name)
	{
		const auto name = FormUtils::Trim(a_name);
		std::scoped_lock lk(lock_);
		if (name.empty() || FindLocked(name) != groups_.end()) {
			return false;
		}
		groups_.push_back({ name, {} });
		SaveLocked();
		return true;
	}

	bool Favorites::RenameGroup(const std::string& a_from, const std::string& a_to)
	{
		const auto       to = FormUtils::Trim(a_to);
		std::scoped_lock lk(lock_);
		const auto       it = FindLocked(a_from);
		if (to.empty() || it == groups_.end()) {
			return false;
		}
		if (const auto other = FindLocked(to); other != groups_.end() && other != it) {
			return false;
		}
		it->name = to;
		SaveLocked();
		return true;
	}

	void Favorites::RemoveGroup(const std::string& a_name)
	{
		std::scoped_lock lk(lock_);
		const auto       it = FindLocked(a_name);
		if (it == groups_.end()) {
			return;
		}
		auto specs = std::move(it->specs);
		groups_.erase(it);
		if (!specs.empty()) {
			if (groups_.empty()) {
				groups_.push_back({ kDefaultGroup, {} });
			}
			groups_.front().specs.insert(groups_.front().specs.end(), specs.begin(), specs.end());
		}
		SaveLocked();
	}

	void Favorites::SetCurrentGroup(std::string a_name)
	{
		std::scoped_lock lk(lock_);
		current_ = std::move(a_name);
	}

	std::string Favorites::CurrentGroup() const
	{
		std::scoped_lock lk(lock_);
		if (!current_.empty() && std::ranges::any_of(groups_, [&](const Group& g) { return g.name == current_; })) {
			return current_;
		}
		return groups_.empty() ? std::string{ kDefaultGroup } : groups_.front().name;
	}

	void Favorites::MoveGroup(const std::string& a_name, int a_delta)
	{
		std::scoped_lock lk(lock_);
		const auto       it = FindLocked(a_name);
		if (it == groups_.end()) {
			return;
		}
		const auto from = static_cast<int>(std::distance(groups_.begin(), it));
		const auto to = std::clamp(from + a_delta, 0, static_cast<int>(groups_.size()) - 1);
		if (from != to) {
			std::swap(groups_[from], groups_[to]);
			SaveLocked();
		}
	}
}
