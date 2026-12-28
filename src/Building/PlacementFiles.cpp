#include "Building/BuildOutput.h"
#include "Building/PlacementStore.h"
#include "Runtime/EffectCommon.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

// Files of the placement store: one JSON per saved set, and _state.json with the recent objects and
// the working list while it has unsaved edits. The old single Placements.json becomes a set.

namespace Krypton::Building
{
	namespace
	{
		constexpr const char* kStateFile = "_state.json";

		nlohmann::json Vec(const RE::NiPoint3& a_v) { return nlohmann::json::array({ a_v.x, a_v.y, a_v.z }); }

		RE::NiPoint3 ReadVec(const nlohmann::json& a_j, const char* a_key)
		{
			RE::NiPoint3 v{};
			if (const auto it = a_j.find(a_key); it != a_j.end() && it->is_array() && it->size() == 3) {
				v = { (*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>() };
			}
			return v;
		}

		std::uint32_t ReadHex(const nlohmann::json& a_j, const char* a_key, std::uint32_t a_default)
		{
			const auto it = a_j.find(a_key);
			if (it == a_j.end()) {
				return a_default;
			}
			if (it->is_number_unsigned()) {
				return it->get<std::uint32_t>();
			}
			if (it->is_string()) {
				try {
					return static_cast<std::uint32_t>(std::stoul(it->get<std::string>(), nullptr, 16));
				} catch (...) {
				}
			}
			return a_default;
		}

		std::optional<Placement> ReadObject(const nlohmann::json& a_o)
		{
			Placement p;
			p.id = a_o.value("id", std::string{});
			p.baseSpec = a_o.value("base", std::string{});
			p.worldSpec = a_o.value("world", std::string{});
			p.cellSpec = a_o.value("cell", std::string{});
			p.pos = ReadVec(a_o, "pos");
			p.rotDeg = ReadVec(a_o, "rot");
			p.scale = a_o.value("scale", 1.0f);
			p.label = a_o.value("label", std::string{});
			p.set = a_o.value("set", std::string{});
			p.eslID = ReadHex(a_o, "esl", 0);
			if (p.id.empty() || p.baseSpec.empty() || (p.worldSpec.empty() == p.cellSpec.empty())) {
				logger::warn("[Placements] Skipped an entry without id, base or location: {}", a_o.dump());
				return std::nullopt;
			}
			return p;
		}

		nlohmann::json WriteObject(const Placement& a_p, bool a_withSet)
		{
			nlohmann::json o{ { "id", a_p.id }, { "base", a_p.baseSpec }, { "pos", Vec(a_p.pos) }, { "rot", Vec(a_p.rotDeg) }, { "scale", a_p.scale } };
			if (a_p.IsInterior()) {
				o["cell"] = a_p.cellSpec;
			} else {
				o["world"] = a_p.worldSpec;
			}
			if (!a_p.label.empty()) {
				o["label"] = a_p.label;
			}
			if (a_withSet && !a_p.set.empty()) {
				o["set"] = a_p.set;
			}
			if (a_p.eslID != 0) {
				o["esl"] = std::format("0x{:03X}", a_p.eslID);
			}
			return o;
		}

		bool WriteJson(const std::filesystem::path& a_path, const nlohmann::json& a_j)
		{
			try {
				std::filesystem::create_directories(a_path.parent_path());
				auto tmp = a_path;
				tmp += ".tmp";
				{
					std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
					out << a_j.dump(1, '\t');
					if (!out) {
						logger::error("[Placements] Could not write {} (disk full or no access?).", FormUtils::PathToUtf8(tmp));
						return false;
					}
				}
				std::filesystem::rename(tmp, a_path);
				logger::info("[Save] Wrote '{}' ({} bytes).", FormUtils::PathToUtf8(a_path), std::filesystem::file_size(a_path));
				return true;
			} catch (const std::exception& e) {
				logger::error("[Placements] Could not write {}: {}", FormUtils::PathToUtf8(a_path), e.what());
				return false;
			}
		}

		std::optional<nlohmann::json> ReadJson(const std::filesystem::path& a_path)
		{
			try {
				std::ifstream in(a_path, std::ios::binary);
				if (!in) {
					return std::nullopt;
				}
				return nlohmann::json::parse(in);
			} catch (const std::exception& e) {
				logger::error("[Placements] Could not read {}: {}", FormUtils::PathToUtf8(a_path), e.what());
				return std::nullopt;
			}
		}
	}

	std::filesystem::path PlacementStore::Folder()
	{
		return Runtime::GetKryptonDataDir() / "Placements";
	}

	namespace
	{
		// Where a file of the Placements folder is written (see BuildOutput.h).
		std::filesystem::path WritePath(const std::string& a_file)
		{
			return Output::PathFor(std::filesystem::path{ "SKSE" } / "Plugins" / "Krypton" / "Placements" / a_file);
		}
	}

	void PlacementStore::SetOutputPlace(int a_place)
	{
		Output::SetPlace(static_cast<Output::Place>(a_place));
		WriteState();
	}

	std::string PlacementStore::DeleteSet(const std::string& a_name)
	{
		std::vector<std::string> ids;
		SetKind                  kind{};
		{
			std::scoped_lock lk(mutex_);
			const auto       it = sets_.find(a_name);
			if (it == sets_.end()) {
				return "This file does not exist.";
			}
			kind = it->second.kind;
			for (const auto& p : items_) {
				if (p.set == a_name) {
					ids.push_back(p.id);
				}
			}
		}
		if (kind == SetKind::Esl && (IsPluginLoaded(PluginFileOf(a_name)) || IsPluginLoaded(LegacyPluginOf(a_name)))) {
			return "The game has the plugin of this set loaded.";
		}
		std::vector<std::filesystem::path> files{ WritePath(a_name + ".json") };
		if (kind == SetKind::Esl) {
			const auto plugin = Output::PathFor(PluginFileOf(a_name));
			if (Esl::WrittenByKrypton(plugin)) {
				files.push_back(plugin);
			}
			if (auto pending = plugin; Esl::WrittenByKrypton(pending += Esl::kPendingExt)) {
				files.push_back(pending);
			}
		}
		for (const auto& f : files) {
			std::error_code ec;
			std::filesystem::remove(f, ec);
			if (ec) {
				logger::error("[Placements] Could not delete {}: {}", FormUtils::PathToUtf8(f), ec.message());
				return "Could not delete the file. See Krypton.log.";
			}
			logger::info("[Placements] Deleted {}.", FormUtils::PathToUtf8(f));
		}
		for (const auto& id : ids) {
			Remove(id, false);
		}
		{
			std::scoped_lock lk(mutex_);
			sets_.erase(a_name);
		}
		++revertCount_;  // undo steps of its objects would bring them back
		WriteState();
		logger::info("[Placements] Set '{}' deleted with {} object(s).", a_name, ids.size());
		return {};
	}

	bool PlacementStore::ReadSetFile(const std::filesystem::path& a_path, SetData& a_out) const
	{
		const auto j = ReadJson(a_path);
		if (!j) {
			return false;
		}
		a_out.kind = j->value("kind", std::string{ "json" }) == "esl" ? SetKind::Esl : SetKind::Json;
		a_out.plugin = j->value("plugin", std::string{});
		a_out.nextID = std::max<std::uint32_t>(0x800, ReadHex(*j, "nextID", 0x800));
		const auto name = a_path.stem().string();
		for (const auto& o : j->value("objects", nlohmann::json::array())) {
			if (auto p = ReadObject(o); p) {
				p->set = name;
				if (p->eslID >= a_out.nextID) {
					a_out.nextID = p->eslID + 1;
				}
				a_out.items.push_back(std::move(*p));
			}
		}
		for (const auto& o : j->value("worldEdits", nlohmann::json::array())) {
			if (auto e = WorldEdits::FromJson(o); e) {
				a_out.edits.push_back(std::move(*e));
			}
		}
		return true;
	}

	bool PlacementStore::WriteSetFile(const std::string& a_name, const SetData& a_set) const
	{
		nlohmann::json j;
		j["version"] = 2;
		j["kind"] = a_set.kind == SetKind::Esl ? "esl" : "json";
		if (a_set.kind == SetKind::Esl) {
			j["plugin"] = PluginFileOf(a_name);
			j["nextID"] = std::format("0x{:03X}", a_set.nextID);
		}
		auto& objs = j["objects"] = nlohmann::json::array();
		for (const auto& p : a_set.items) {
			objs.push_back(WriteObject(p, false));
		}
		if (!a_set.edits.empty()) {
			auto& edits = j["worldEdits"] = nlohmann::json::array();
			for (const auto& e : a_set.edits) {
				edits.push_back(WorldEdits::ToJson(e));
			}
		}
		return WriteJson(WritePath(a_name + ".json"), j);
	}

	void PlacementStore::WriteState() const
	{
		nlohmann::json j;
		j["version"] = 2;
		auto& recent = j["recent"] = nlohmann::json::array();
		{
			std::scoped_lock lk(mutex_);
			for (const auto id : recent_) {
				if (const auto spec = FormUtils::FormatBosFormSpec(RE::TESForm::LookupByID(id)); !spec.empty()) {
					recent.push_back(spec);
				}
			}
			const bool dirty = DirtyLocked();
			j["unsaved"] = dirty;
			if (dirty) {
				auto& objs = j["objects"] = nlohmann::json::array();
				for (const auto& p : items_) {
					objs.push_back(WriteObject(p, true));
				}
			}
		}
		j["writeTo"] = Output::GetPlace() == Output::Place::KryptonMod ? "mod" : "overwrite";
		WriteJson(WritePath(kStateFile), j);
	}

	bool PlacementStore::ReadState(std::vector<Placement>& a_items, std::vector<std::string>& a_recent, bool& a_unsaved) const
	{
		a_unsaved = false;
		const auto path = Folder() / kStateFile;
		if (std::error_code ec; !std::filesystem::exists(path, ec)) {
			return true;
		}
		const auto j = ReadJson(path);
		if (!j) {
			return false;
		}
		for (const auto& r : j->value("recent", nlohmann::json::array())) {
			if (r.is_string()) {
				a_recent.push_back(r.get<std::string>());
			}
		}
		a_unsaved = j->value("unsaved", false);
		Output::SetPlace(j->value("writeTo", std::string{}) == "mod" ? Output::Place::KryptonMod : Output::Place::Overwrite);
		if (a_unsaved) {
			for (const auto& o : j->value("objects", nlohmann::json::array())) {
				if (auto p = ReadObject(o); p) {
					a_items.push_back(std::move(*p));
				}
			}
		}
		return true;
	}

	void PlacementStore::MigrateLegacyFile() const
	{
		const auto oldPath = Runtime::GetKryptonDataDir() / "Placements.json";
		const auto newPath = Folder() / "Placements.json";  // as the game sees it
		std::error_code ec;
		if (!std::filesystem::exists(oldPath, ec) || std::filesystem::exists(newPath, ec)) {
			return;
		}
		const auto j = ReadJson(oldPath);
		if (!j) {
			return;
		}
		nlohmann::json set;
		set["version"] = 2;
		set["kind"] = "json";
		set["objects"] = j->value("objects", nlohmann::json::array());
		nlohmann::json state;
		state["version"] = 2;
		state["recent"] = j->value("recent", nlohmann::json::array());
		state["unsaved"] = false;
		if (WriteJson(WritePath("Placements.json"), set) && WriteJson(WritePath(kStateFile), state)) {
			auto done = oldPath;
			done += ".migrated";
			std::filesystem::rename(oldPath, done, ec);
			logger::info("[Placements] Moved Placements.json into Placements\\Placements.json (a set).");
		}
	}

	void PlacementStore::Load()
	{
		MigrateLegacyFile();

		std::map<std::string, SetData> sets;
		bool                           failed = false;
		std::error_code                ec;
		for (const auto& entry : std::filesystem::directory_iterator(Folder(), ec)) {
			const auto& path = entry.path();
			if (!entry.is_regular_file(ec) || FormUtils::ToLower(path.extension().string()) != ".json" || path.stem().string().starts_with('_')) {
				continue;
			}
			SetData data;
			if (ReadSetFile(path, data)) {
				sets[path.stem().string()] = std::move(data);
			} else {
				failed = true;
			}
		}

		std::vector<Placement>   working;
		std::vector<std::string> recent;
		bool                     unsaved = false;
		failed |= !ReadState(working, recent, unsaved);

		std::size_t unresolved = 0;
		std::scoped_lock lk(mutex_);
		loadFailed_ = failed;
		sets_ = std::move(sets);
		for (auto& [name, set] : sets_) {
			for (auto& p : set.items) {
				ResolveLocked(p);
			}
		}
		if (unsaved) {
			for (auto& p : working) {
				if (!p.set.empty() && !sets_.contains(p.set)) {
					p.set.clear();  // its set file is gone: the object counts as new
					p.eslID = 0;
				}
			}
			items_ = std::move(working);
		} else {
			items_ = SavedItemsLocked();
		}
		for (auto& p : items_) {
			ResolveLocked(p);
			unresolved += (p.baseID == 0 || (p.worldID == 0 && p.cellID == 0)) ? 1 : 0;
		}
		recent_.clear();
		for (const auto& s : recent) {
			if (const auto id = FormUtils::ResolveFormSpec(s); id != 0) {
				recent_.push_back(id);
			}
		}
		for (const auto& [name, set] : sets_) {
			if (const auto active = ActivePlugins(name); std::ranges::contains(active, LegacyPluginOf(name))) {
				logger::warn("[Placements] {}", LegacyNote(name, active.size() > 1));
			}
		}
		logger::info("[Placements] Loaded {} set(s), {} placed object(s) ({} with a missing plugin){}.", sets_.size(), items_.size(), unresolved,
			unsaved ? ", with unsaved edits" : "");
	}
}
