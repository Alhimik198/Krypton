#include "Building/BuildOutput.h"
#include "Building/PlacementStore.h"
#include "Building/ProjectRules.h"
#include "Core/DataPlace.h"
#include "Core/MainTask.h"
#include "Runtime/EffectCommon.h"
#include "UI/Localization.h"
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
			if (!Core::DataPlace::CanWrite()) {
				return false;
			}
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
			return PlacementStore::Folder() / a_file;
		}
	}

	void PlacementStore::SetOutputPlace(int a_place)
	{
		Output::SetPlace(static_cast<Output::Place>(a_place));
		WriteState();
	}

	std::string PlacementStore::DeleteSet(const std::string& a_name, std::string& a_note, const ProjectContent& a_keep)
	{
		if (!Core::DataPlace::CanWrite()) {
			return Core::DataPlace::kOffText;
		}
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
				if (p.set == a_name && !a_keep.objects.contains(p.id)) {
					ids.push_back(p.id);
				}
			}
		}
		bool    exported = false;
		SetData gone;
		{
			std::scoped_lock lk(mutex_);
			exported = !sets_.at(a_name).mod.empty();  // the mod itself is the player's: it stays
			gone = sets_.at(a_name);
			if (exported && ModOnLocked(a_name)) {
				return "The game has the plugin of this set loaded.";
			}
		}
		if ((kind == SetKind::Esl || exported) && (IsPluginLoaded(PluginFileOf(a_name)) || IsPluginLoaded(LegacyPluginOf(a_name)))) {
			return "The game has the plugin of this set loaded.";
		}
		std::vector<std::filesystem::path> plugins;
		if (kind == SetKind::Esl) {
			const auto plugin = Output::PathFor(PluginFileOf(a_name));
			auto       pending = plugin;
			pending += Esl::kPendingExt;
			for (const auto& f : { pending, plugin }) {
				if (Esl::WrittenByKrypton(f)) {
					plugins.push_back(f);
				}
			}
		}
		std::error_code ec;
		SetData         keptBack;  // of a project that is off: what stays has to come back into the world first
		{
			// Kept, so that it can be brought back (Undelete), with its rules and changes as they are now.
			{
				gone.rules = RulesOf(a_name);
				std::map<std::string, std::string> claims;
				{
					std::scoped_lock lk(mutex_);
					claims = claims_;
				}
				if (!gone.off && !gone.lives) {
					std::set<std::string> mine;
					for (const auto& e : gone.edits) {
						mine.insert(Runtime::NormalizeSpecKey(e.refSpec));
					}
					std::size_t skipped = 0;
					gone.edits = WorldEdits::Collect(gone.edits, skipped, [&](const std::string& a_spec) {
						const auto c = claims.find(a_spec);
						return mine.contains(a_spec) || (c != claims.end() && c->second == a_name);
					});
				} else if (gone.off) {
					// Its own list stays as it is; what was made for it since and not saved goes along.
					std::size_t skipped = 0;
					for (auto& e : WorldEdits::Collect({}, skipped, [&](const std::string& a_spec) {
							 const auto c = claims.find(a_spec);
							 return c != claims.end() && c->second == a_name;
						 })) {
						std::erase_if(gone.edits, [&](const WorldEdit& o) { return Runtime::NormalizeSpecKey(o.refSpec) == Runtime::NormalizeSpecKey(e.refSpec); });
						gone.edits.push_back(std::move(e));
					}
				}
				if (gone.out) {
					for (const auto* list : { &gone.edits, &gone.loose }) {
						std::ranges::copy_if(*list, std::back_inserter(keptBack.edits), [&](const WorldEdit& e) { return a_keep.edits.contains(Runtime::NormalizeSpecKey(e.refSpec)); });
					}
					std::ranges::copy_if(gone.rules, std::inserter(keptBack.rules, keptBack.rules.end()), [&](const auto& kv) { return a_keep.rules.contains(kv.first); });
					std::erase_if(gone.loose, [&](const WorldEdit& e) { return a_keep.edits.contains(Runtime::NormalizeSpecKey(e.refSpec)); });
				}
				std::erase_if(gone.items, [&](const Placement& p) { return a_keep.objects.contains(p.id); });
				std::erase_if(gone.edits, [&](const WorldEdit& e) { return a_keep.edits.contains(Runtime::NormalizeSpecKey(e.refSpec)); });
				std::erase_if(gone.rules, [&](const auto& kv) { return a_keep.rules.contains(kv.first); });
				gone.heldRules.clear();  // RulesOf() has them
				auto whole = gone;  // what waited for another project was never in the world: for the file alone
				JoinHeld(whole, true);
				if (!WriteSetFile(a_name, whole)) {
					return "Could not write the file. See Krypton.log.";
				}
			}
			const auto dir = Folder() / "_deleted";
			std::filesystem::create_directories(dir, ec);
			std::filesystem::copy_file(WritePath(a_name + ".json"), dir / std::format("{} @{}.json", a_name, FormUtils::FormatFilenameTimestampNow()), ec);
			if (ec) {
				logger::error("[Placements] No copy of the deleted set '{}' could be kept: {}", a_name, ec.message());
				return "Could not delete the file. See Krypton.log.";
			}
		}
		const auto      mark = WritePath(a_name + kDeleteMark);
		if (!plugins.empty() && !(std::ofstream(mark, std::ios::trunc) << a_name)) {
			return "Could not delete the file. See Krypton.log.";  // nothing was done yet
		}
		if (std::filesystem::remove(WritePath(a_name + ".json"), ec); ec) {
			logger::error("[Placements] Could not delete the file of the set '{}': {}", a_name, ec.message());
			std::error_code ignored;
			std::filesystem::remove(mark, ignored);
			return "Could not delete the file. See Krypton.log.";
		}
		bool all = true;
		for (const auto& f : plugins) {
			if (std::filesystem::remove(f, ec); ec) {
				all = false;
				logger::info("[Placements] {} is in use ({}): it is deleted at the next game start.", FormUtils::PathToUtf8(f), ec.message());
			} else {
				logger::info("[Placements] Deleted {}.", FormUtils::PathToUtf8(f));
			}
		}
		if (all) {
			std::filesystem::remove(mark, ec);
		} else {
			a_note = UI::TrF("The game holds {} open: it is deleted at the next game start.", PluginFileOf(a_name));
		}
		for (const auto& id : ids) {
			Remove(id, false);
		}
		{
			std::scoped_lock lk(mutex_);
			for (auto& p : items_) {
				if (p.set == a_name) {  // kept: new and unsaved again
					p.set.clear();
					p.eslID = 0;
				}
			}
			std::erase_if(ruleOwner_, [&](const auto& kv) { return kv.second == a_name && a_keep.rules.contains(kv.first); });
			// What another project holds too is that one's (this may be a copy, or the change went over to the other).
			std::erase_if(gone.edits, [&](const WorldEdit& e) {
				const auto key = Runtime::NormalizeSpecKey(e.refSpec);
				if (const auto c = claims_.find(key); c != claims_.end()) {
					return c->second != a_name;
				}
				return std::ranges::any_of(sets_, [&](const auto& kv) {
					return kv.first != a_name && (gone.off || !kv.second.off) &&
					       std::ranges::any_of(kv.second.edits, [&](const WorldEdit& o) { return Runtime::NormalizeSpecKey(o.refSpec) == key; });
				});
			});
		}
		if (gone.out) {
			gone.edits.clear();  // not in the world; what is there on these objects was made since, by somebody else
		}
		TakeOut(a_name, gone);
		if (!keptBack.edits.empty() || !keptBack.rules.empty()) {
			if (auto err = PutBack(keptBack); !err.empty()) {
				logger::error("[Projects] Not everything kept of '{}' could be put back: {}", a_name, err);
			}
			std::scoped_lock lk(mutex_);
			for (const auto& e : keptBack.edits) {
				claims_.erase(Runtime::NormalizeSpecKey(e.refSpec));
			}
		}
		{
			std::scoped_lock lk(mutex_);
			sets_.erase(a_name);
			stamps_.erase(a_name);
			std::erase_if(claims_, [&](const auto& kv) { return kv.second == a_name; });
			std::erase_if(ruleOwner_, [&](const auto& kv) { return kv.second == a_name; });
			if (current_ == a_name) {
				current_.clear();  // the player chooses: what they make next must not go into a project by itself
			}
		}
		++revertCount_;  // undo steps of its objects would bring them back
		WriteState();
		Core::QueueMainTask([]() {
			GetSingleton()->RaiseHeld();
			GetSingleton()->KeepEdits();
		});
		if (!keptBack.rules.empty() || !keptBack.edits.empty()) {
			RescanPlacedRules();
			ShowRules(keptBack.rules);
		}
		logger::info("[Placements] Set '{}' deleted with {} object(s).", a_name, ids.size());
		return {};
	}

	bool PlacementStore::ReadSetFile(const std::filesystem::path& a_path, SetData& a_out) const
	{
		const auto j = ReadJson(a_path);
		if (!j || !j->is_object()) {
			return false;
		}
		try {
			a_out.stamp = j->value("stamp", std::string{});
			a_out.kind = j->value("kind", std::string{ "json" }) == "esl" ? SetKind::Esl : SetKind::Json;
			a_out.plugin = j->value("plugin", std::string{});
			a_out.off = j->value("off", false);
			a_out.out = a_out.off && j->value("out", false);
			a_out.mod = j->value("mod", std::string{});
			a_out.modStale = j->value("modStale", false);
			a_out.lives = j->value("lives", false);
			for (const auto& r : j->value("rules", nlohmann::json::array())) {
				if (const auto id = ProjectRules::IdOf(r); !id.empty()) {
					a_out.rules[id] = r.dump();
				}
			}
			for (const auto& r : j->value("heldRules", nlohmann::json::array())) {
				if (const auto id = ProjectRules::IdOf(r); !id.empty()) {
					a_out.heldRules[id] = r.dump();
				}
			}
			for (const auto& o : j->value("heldEdits", nlohmann::json::array())) {
				if (auto e = WorldEdits::FromJson(o, true); e) {
					a_out.heldEdits.push_back(std::move(*e));
				}
			}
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
			for (const auto& o : j->value("looseEdits", nlohmann::json::array())) {
				if (auto e = WorldEdits::FromJson(o, true); e) {
					a_out.loose.push_back(std::move(*e));
				}
			}
		} catch (const std::exception& e) {
			logger::error("[Placements] {} holds something unexpected: {}", FormUtils::PathToUtf8(a_path), e.what());
			return false;
		}
		return true;
	}

	bool PlacementStore::WriteSetFile(const std::string& a_name, const SetData& a_set) const
	{
		static std::atomic<std::uint32_t> s_count{ 0 };
		const auto stamp = std::format("{:x}-{:x}", std::chrono::system_clock::now().time_since_epoch().count(), s_count.fetch_add(1));
		nlohmann::json j;
		j["version"] = 2;
		j["stamp"] = stamp;
		j["kind"] = a_set.kind == SetKind::Esl ? "esl" : "json";
		if (a_set.kind == SetKind::Esl) {
			j["plugin"] = PluginFileOf(a_name);
		}
		if (a_set.off) {
			j["off"] = true;
			j["out"] = a_set.out;
		}
		if (!a_set.mod.empty()) {
			j["mod"] = a_set.mod;
			j["modStale"] = a_set.modStale;
			j["lives"] = a_set.lives;
			j["plugin"] = a_set.plugin;
		}
		if (a_set.kind == SetKind::Esl || a_set.nextID > 0x800) {
			j["nextID"] = std::format("0x{:03X}", a_set.nextID);
		}
		if (!a_set.rules.empty()) {
			auto& rules = j["rules"] = nlohmann::json::array();
			for (const auto& [id, text] : a_set.rules) {
				rules.push_back(nlohmann::json::parse(text));
			}
		}
		for (const auto& [id, text] : a_set.heldRules) {
			j["heldRules"].push_back(nlohmann::json::parse(text));
		}
		for (const auto& e : a_set.heldEdits) {
			j["heldEdits"].push_back(WorldEdits::ToJson(e));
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
		if (!a_set.loose.empty()) {
			auto& loose = j["looseEdits"] = nlohmann::json::array();
			for (const auto& e : a_set.loose) {
				loose.push_back(WorldEdits::ToJson(e));
			}
		}
		if (!WriteJson(WritePath(a_name + ".json"), j)) {
			return false;
		}
		std::scoped_lock lk(mutex_);
		stamps_[a_name] = stamp;
		return true;
	}

	bool PlacementStore::WriteState() const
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
			j["sets"] = stamps_;
			j["project"] = current_;
			if (!claims_.empty()) {
				j["claims"] = claims_;
			}
			if (!ruleOwner_.empty()) {
				j["rules"] = ruleOwner_;
			}
		}
		j["writeTo"] = Output::GetPlace() == Output::Place::KryptonMod ? "mod" : "overwrite";
		return WriteJson(WritePath(kStateFile), j);
	}

	bool PlacementStore::ReadState(std::vector<Placement>& a_items, std::vector<std::string>& a_recent, bool& a_unsaved,
		std::optional<std::map<std::string, std::string>>& a_stamps, std::map<std::string, std::string>& a_claims,
		std::map<std::string, std::string>& a_rules, std::string& a_current) const
	{
		a_unsaved = false;
		const auto path = Folder() / kStateFile;
		if (std::error_code ec; !std::filesystem::exists(path, ec)) {
			return true;
		}
		const auto j = ReadJson(path);
		if (!j || !j->is_object()) {
			Runtime::QuarantineBrokenConfig(path, "not readable");  // kept aside: it may be the only copy of unsaved edits
			return false;
		}
		try {
			if (const auto it = j->find("sets"); it != j->end() && it->is_object()) {
				a_stamps = it->get<std::map<std::string, std::string>>();
			}
			if (const auto it = j->find("claims"); it != j->end() && it->is_object()) {
				a_claims = it->get<std::map<std::string, std::string>>();
			}
			if (const auto it = j->find("rules"); it != j->end() && it->is_object()) {
				a_rules = it->get<std::map<std::string, std::string>>();
			}
			a_current = j->value("project", std::string{});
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
		} catch (const std::exception& e) {
			Runtime::QuarantineBrokenConfig(path, e.what());
			return false;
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
		std::set<std::string>          broken;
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
				broken.insert(path.stem().string());
				logger::error("[Placements] The set file {} cannot be read. Its objects are kept as they are and the file is not written over.",
					FormUtils::PathToUtf8(path));
			}
		}

		std::vector<Placement>   working;
		std::vector<std::string> recent;
		bool                     unsaved = false;
		std::optional<std::map<std::string, std::string>> known;  // stamps the state goes with; none: written by an earlier version
		std::map<std::string, std::string>                claims;
		std::map<std::string, std::string>                owners;
		std::string                                       current;
		failed |= !ReadState(working, recent, unsaved, known, claims, owners, current);

		std::size_t unresolved = 0;
		std::scoped_lock lk(mutex_);
		loadFailed_ = failed;
		sets_ = std::move(sets);
		broken_ = std::move(broken);
		claims_ = std::move(claims);
		std::erase_if(claims_, [&](const auto& kv) { return !sets_.contains(kv.second); });
		ruleOwner_ = std::move(owners);
		std::erase_if(ruleOwner_, [&](const auto& kv) { return !sets_.contains(kv.second) && !broken_.contains(kv.second); });
		current_ = sets_.contains(current) ? current : std::string{};  // never chosen by itself, also not the only one
		stamps_ = known.value_or(std::map<std::string, std::string>{});
		std::erase_if(stamps_, [&](const auto& kv) { return !sets_.contains(kv.first) && !broken_.contains(kv.first); });
		for (auto& [name, set] : sets_) {
			for (auto& p : set.items) {
				ResolveLocked(p);
			}
		}
		if (unsaved && known) {
			// Set files written after the state (it could not be written then): the file is right.
			for (const auto& [name, set] : sets_) {
				const auto it = known->find(name);
				if (it != known->end() ? it->second == set.stamp : set.stamp.empty()) {
					continue;
				}
				std::unordered_set<std::string> ids;
				for (const auto& p : set.items) {
					ids.insert(p.id);
				}
				std::erase_if(working, [&](const Placement& p) { return p.set == name || ids.contains(p.id); });
				working.insert(working.end(), set.items.begin(), set.items.end());
				logger::warn("[Placements] The set '{}' was saved after the list of unsaved edits: its file is used.", name);
			}
		}
		for (const auto& [name, set] : sets_) {
			stamps_[name] = set.stamp;
		}
		if (unsaved) {
			for (auto& p : working) {
				if (!p.set.empty() && !sets_.contains(p.set) && !broken_.contains(p.set)) {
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
