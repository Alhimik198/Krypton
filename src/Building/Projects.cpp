#include "Assets/MeshVariantResolver.h"
#include "Building/BuildOutput.h"
#include "Building/EslWriter.h"
#include "Building/PlacementStore.h"
#include "Building/ProjectRules.h"
#include "Core/DataPlace.h"
#include "Core/MainTask.h"
#include "Core/SaveGuard.h"
#include "Items/ItemForge.h"
#include "Override/OverrideGenerator.h"
#include "Preview/PreviewSession.h"
#include "Runtime/BookmarkManager.h"
#include "Runtime/EffectCommon.h"
#include "Runtime/EffectShaderEngine.h"
#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"
#include "Runtime/SoundAttachEngine.h"
#include "Runtime/VfxAttachEngine.h"
#include "Runtime/TransformOverrideEngine.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

// Projects: the sets as the player sees them. Which one is in use, switching off, copies, moving objects between
// them, and the export as a mod of its own.

namespace Krypton::Building
{
	namespace
	{
		constexpr float         kCellSize = 4096.0f;
		constexpr std::uint32_t kEslLastID = 0xFFF;
		constexpr const char*   kNoFile = "This file does not exist.";
		constexpr const char*   kNoWrite = "Could not write the file. See Krypton.log.";

		std::string NewId()
		{
			static std::atomic<std::uint32_t> counter{ 0 };
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
			return std::format("c{:x}{:03x}", static_cast<std::uint64_t>(ms), counter.fetch_add(1) & 0xFFF);
		}

		bool SamePath(const std::filesystem::path& a, const std::filesystem::path& b)
		{
			const auto fold = [](const std::filesystem::path& p) {
				std::error_code ec;
				auto            s = std::filesystem::absolute(p, ec).lexically_normal().make_preferred().wstring();
				std::ranges::transform(s, s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
				return s;
			};
			return !a.empty() && !b.empty() && fold(a) == fold(b);
		}

		// Plugins of this name that Krypton wrote, other than a_mine. The one the game knows comes last.
		std::vector<std::filesystem::path> OldPlugins(const std::string& a_project, const std::filesystem::path& a_mine)
		{
			const auto                         file = PluginFileOf(a_project);
			const auto                         shown = Output::RealPath(std::filesystem::path{ "Data" } / file);
			std::vector<std::filesystem::path> out;
			for (const auto& p : { Output::PathFor(file), Output::RootFor(Output::Place::Overwrite) / file, Core::DataPlace::Root() / file, shown }) {
				if (!p.empty() && p.is_absolute() && !SamePath(p, a_mine) && std::ranges::none_of(out, [&](const auto& o) { return SamePath(o, p); }) && Esl::WrittenByKrypton(p)) {
					out.push_back(p);
				}
			}
			std::ranges::stable_partition(out, [&](const auto& p) { return !SamePath(p, shown); });
			return out;
		}

		std::filesystem::path ModFolder(const std::string& a_mod)
		{
			const auto mods = Core::DataPlace::ModsDir();
			return mods.empty() ? std::filesystem::path{ "Data" } : mods / std::filesystem::path{ std::u8string(a_mod.begin(), a_mod.end()) };
		}
	}

	std::string PlacementStore::Current() const
	{
		std::scoped_lock lk(mutex_);
		return current_;
	}

	std::string PlacementStore::SetCurrent(const std::string& a_name)
	{
		bool off = false;
		{
			std::scoped_lock lk(mutex_);
			const auto       it = sets_.find(a_name);
			if (it == sets_.end()) {
				return kNoFile;
			}
			off = it->second.off;
		}
		if (off) {
			if (auto err = SetProjectOff(a_name, false); !err.empty()) {
				return err;
			}
		}
		{
			std::scoped_lock lk(mutex_);
			current_ = a_name;
		}
		WriteState();
		logger::info("[Projects] In use: '{}'.", a_name);
		return {};
	}

	std::string PlacementStore::CreateProject(const std::string& a_name)
	{
		// Checked as a plugin: the export will need the name.
		if (auto err = ValidateSetName({ .name = a_name, .kind = SetKind::Esl, .isNew = true }); !err.empty()) {
			return err;
		}
		if (!WriteSetFile(a_name, SetData{})) {
			return kNoWrite;
		}
		{
			std::scoped_lock lk(mutex_);
			sets_[a_name] = SetData{};
			current_ = a_name;
		}
		WriteState();
		logger::info("[Projects] New project '{}'.", a_name);
		return {};
	}

	std::string PlacementStore::RenameProject(const std::string& a_from, const std::string& a_to)
	{
		if (auto err = ValidateSetName({ .name = a_to, .kind = SetKind::Esl, .isNew = true }); !err.empty()) {
			return err;
		}
		SetData set;
		{
			std::scoped_lock lk(mutex_);
			const auto       it = sets_.find(a_from);
			if (it == sets_.end()) {
				return kNoFile;
			}
			if (it->second.kind == SetKind::Esl || !it->second.mod.empty()) {
				return "This project has a plugin; the plugin's name stands in the load order. Copy the project under the new name instead.";
			}
			set = it->second;
		}
		for (auto& p : set.items) {
			p.set = a_to;
		}
		if (!WriteSetFile(a_to, set)) {
			return kNoWrite;
		}
		std::error_code ec;
		std::filesystem::remove(Folder() / (a_from + ".json"), ec);
		if (ec) {
			std::filesystem::remove(Folder() / (a_to + ".json"), ec);
			return "Could not delete the file. See Krypton.log.";
		}
		{
			std::scoped_lock lk(mutex_);
			sets_.erase(a_from);
			stamps_.erase(a_from);
			sets_[a_to] = std::move(set);
			for (auto& p : items_) {
				if (p.set == a_from) {
					p.set = a_to;
				}
			}
			for (auto& [spec, project] : claims_) {
				if (project == a_from) {
					project = a_to;
				}
			}
			for (auto& [id, project] : ruleOwner_) {
				if (project == a_from) {
					project = a_to;
				}
			}
			if (current_ == a_from) {
				current_ = a_to;
			}
		}
		++revertCount_;  // undo steps know the old name
		WriteState();
		logger::info("[Projects] '{}' is now '{}'.", a_from, a_to);
		return {};
	}

	std::string PlacementStore::SaveItemsOf(const std::string& a_name)
	{
		auto*       forge = Items::ItemForge::GetSingleton();
		std::string err;
		return Current() == a_name && forge->Dirty() && !forge->Save(err) ? err : std::string{};
	}

	std::string PlacementStore::CopyProject(const std::string& a_from, const std::string& a_to)
	{
		if (auto err = ValidateSetName({ .name = a_to, .kind = SetKind::Esl, .isNew = true }); !err.empty()) {
			return err;
		}
		if (auto err = SaveItemsOf(a_from); !err.empty()) {
			return err;
		}
		SetData               copy;
		std::set<std::string> mine;
		bool                  live = false;
		copy.rules = RulesOf(a_from);
		copy.off = copy.out = true;  // both on would put everything twice in the world
		{
			std::scoped_lock lk(mutex_);
			const auto       it = sets_.find(a_from);
			if (it == sets_.end()) {
				return kNoFile;
			}
			copy.items = it->second.items;
			copy.loose = it->second.loose;
			copy.edits = it->second.edits;  // for an export; switched on, the ones another project holds wait
			copy.heldEdits = it->second.heldEdits;
			live = !it->second.off && !it->second.lives;
			if (live) {
				std::erase_if(copy.items, [&](const Placement& p) { return !std::ranges::contains(items_, p.id, &Placement::id); });
				for (auto& p : copy.items) {
					p = *std::ranges::find(items_, p.id, &Placement::id);  // where it stands now
				}
				for (const auto& e : copy.edits) {
					mine.insert(Runtime::NormalizeSpecKey(e.refSpec));
				}
				for (const auto& [spec, project] : claims_) {
					if (project == a_from) {
						mine.insert(spec);
					}
				}
			}
		}
		if (live) {  // as they are in the world: what was made since the project's file was written is claimed only
			const auto  others = EditsOfOthers(a_from);
			std::size_t skipped = 0;
			copy.loose.clear();
			copy.edits = WorldEdits::Collect(copy.edits, skipped, [&](const std::string& a_spec) { return mine.contains(a_spec) && !others.contains(a_spec); }, &copy.loose);
		}
		JoinHeld(copy, true);
		std::map<std::string, std::string> newKey;  // rules of placed objects follow the copies
		for (auto& p : copy.items) {
			const auto old = FormUtils::ToLower(p.id);
			p.id = NewId();
			p.set = a_to;
			p.eslID = 0;
			newKey[old] = "placed:" + FormUtils::ToLower(p.id);
		}
		for (auto it = copy.rules.begin(); it != copy.rules.end();) {
			const auto placed = ProjectRules::PlacedOf(it->first);
			if (placed.empty()) {
				++it;
				continue;
			}
			const auto to = newKey.find(placed);
			const auto rule = to != newKey.end() ? ProjectRules::WithKey(nlohmann::json::parse(it->second), to->second) : nlohmann::json();
			it = copy.rules.erase(it);
			if (rule.is_object()) {
				copy.rules[ProjectRules::IdOf(rule)] = rule.dump();
			}
		}
		if (!WriteSetFile(a_to, copy)) {
			return kNoWrite;
		}
		{
			std::scoped_lock lk(mutex_);
			items_.insert(items_.end(), copy.items.begin(), copy.items.end());
			sets_[a_to] = std::move(copy);
		}
		WriteState();
		logger::info("[Projects] '{}' copied to '{}' (switched off).", a_from, a_to);
		return {};
	}

	std::string PlacementStore::SetProjectOff(const std::string& a_name, bool a_off)
	{
		SetData set;
		{
			std::scoped_lock lk(mutex_);
			const auto       it = sets_.find(a_name);
			if (it == sets_.end()) {
				return kNoFile;
			}
			if (it->second.off == a_off) {
				return {};
			}
			if (a_off && (!ActivePlugins(a_name).empty() || (it->second.lives && ModOnLocked(a_name)))) {
				return "The game has the plugin of this project loaded: switch its mod off in Mod Organizer.";
			}
			set = it->second;
			switchNotes_.erase(a_name);
		}
		if (auto err = a_off ? SaveItemsOf(a_name) : std::string{}; !err.empty()) {
			return err;
		}
		if (set.lives) {  // its rules and changes left the common files long ago
			set.off = a_off;
			set.out = false;
			if (!WriteSetFile(a_name, set)) {
				return kNoWrite;
			}
			std::scoped_lock lk(mutex_);
			sets_[a_name].off = a_off;
			sets_[a_name].out = false;
			if (a_off && current_ == a_name) {
				current_.clear();
			}
		} else if (auto err = a_off ? SwitchOut(a_name) : SwitchIn(a_name); !err.empty()) {
			return err;
		}
		WriteState();
		SyncLoaded();
		Core::QueueMainTask([a_off]() {  // after the changes TakeOut() has queued
			if (a_off) {
				GetSingleton()->RaiseHeld();
			}
			GetSingleton()->KeepEdits();
		});
		logger::info("[Projects] '{}' switched {}.", a_name, a_off ? "off" : "on");
		return {};
	}

	std::string PlacementStore::SwitchNote(const std::string& a_name) const
	{
		std::scoped_lock lk(mutex_);
		const auto       it = switchNotes_.find(a_name);
		return it != switchNotes_.end() ? it->second : std::string{};
	}

	std::map<std::string, std::string> PlacementStore::EditsOfOthers(const std::string& a_name) const
	{
		std::map<std::string, std::string> out;
		std::scoped_lock                   lk(mutex_);
		for (const auto& [name, set] : sets_) {
			if (name != a_name && !IsDark(name, set)) {
				for (const auto& e : set.edits) {
					out.try_emplace(Runtime::NormalizeSpecKey(e.refSpec), name);
				}
			}
		}
		for (const auto& [spec, project] : claims_) {
			if (const auto s = sets_.find(project); project != a_name && s != sets_.end() && !IsDark(s->first, s->second)) {
				out.try_emplace(spec, project);
			}
		}
		return out;
	}

	// Rules and changes of existing objects go from the common files into the project's own file, which is written
	// first: cut short, they are in both. Also for one that an earlier version switched off and left in the world.
	std::string PlacementStore::SwitchOut(const std::string& a_name)
	{
		auto       rules = RulesOf(a_name);
		const auto others = EditsOfOthers(a_name);
		SetData    set;
		std::set<std::string> mine;
		{
			std::scoped_lock lk(mutex_);
			set = sets_.at(a_name);
			for (const auto& [spec, project] : claims_) {
				if (project == a_name) {
					mine.insert(spec);
				}
			}
		}
		if (set.mod.empty()) {
			for (const auto& [id, text] : set.rules) {  // could not be put back when it was switched on: a plugin was missing
				if (!ProjectRules::Read(id)) {
					rules.try_emplace(id, text);
				}
			}
		}
		for (const auto& e : set.edits) {
			mine.insert(Runtime::NormalizeSpecKey(e.refSpec));
		}
		std::size_t            skipped = 0;
		std::vector<WorldEdit> loose;
		auto                   now = WorldEdits::Collect(set.edits, skipped, [&](const std::string& a_spec) { return mine.contains(a_spec) && !others.contains(a_spec); }, &loose);
		SetData                taken{ .items = set.items, .edits = now };
		taken.edits.insert(taken.edits.end(), loose.begin(), loose.end());
		std::set<std::string> have;
		for (const auto& e : taken.edits) {
			have.insert(Runtime::NormalizeSpecKey(e.refSpec));
		}
		for (auto& e : set.edits) {
			// Another project has it in the world, or this is a copy whose original is gone. Else the player took it back.
			if (const auto key = Runtime::NormalizeSpecKey(e.refSpec); !have.contains(key) && (set.off || others.contains(key))) {
				now.push_back(std::move(e));
			}
		}
		WorldEdits::AvoidOwnSource(now, a_name);
		set.edits = std::move(now);
		set.loose = std::move(loose);
		std::erase_if(set.heldEdits, [&](const WorldEdit& e) { return have.contains(Runtime::NormalizeSpecKey(e.refSpec)); });
		JoinHeld(set, true);  // waited for another project all the time
		set.heldRules.clear();  // RulesOf() has them
		set.rules = std::move(rules);
		set.off = set.out = true;
		if (!WriteSetFile(a_name, set)) {
			return kNoWrite;
		}
		{
			std::scoped_lock lk(mutex_);
			sets_[a_name] = set;
			if (current_ == a_name) {
				current_.clear();
			}
		}
		TakeOut(a_name, taken);
		std::vector<std::string> own;
		{
			std::scoped_lock lk(mutex_);
			for (const auto& [id, project] : ruleOwner_) {
				if (project == a_name) {
					own.push_back(id);
				}
			}
			std::erase_if(claims_, [&](const auto& kv) { return kv.second == a_name && have.contains(kv.first); });
		}
		// A new rule for the same object is for the project in use then, not for this one.
		std::erase_if(own, [](const std::string& id) { return ProjectRules::Read(id).has_value(); });
		std::scoped_lock lk(mutex_);
		for (const auto& id : own) {
			ruleOwner_.erase(id);
		}
		return {};
	}

	static std::string RuleName(const std::string& a_id, const std::string& a_text)
	{
		const auto j = nlohmann::json::parse(a_text, nullptr, false);
		const auto name = j.is_object() ? j.value("name", std::string{}) : std::string{};
		return name.empty() ? a_id : std::format("{}: {}", a_id.substr(0, a_id.find('|')), name);
	}

	// And back. What another project changed in the meantime stays with that one.
	std::string PlacementStore::SwitchIn(const std::string& a_name)
	{
		const auto others = EditsOfOthers(a_name);
		SetData    set;
		{
			std::scoped_lock lk(mutex_);
			set = sets_.at(a_name);
		}
		std::set<std::string> kept;  // for the player: what stays as it is now, and whose it is
		const auto            keep = [&](const std::string& a_what, const std::string& a_project) {
			kept.insert(a_project.empty() ? UI::TrF("{} (changed since)", a_what) : UI::TrF("{} (project \"{}\")", a_what, a_project));
		};
		const auto before = set.edits.size() + set.loose.size();
		for (auto* list : { &set.edits, &set.loose }) {
			for (const auto& e : *list) {
				const auto o = others.find(Runtime::NormalizeSpecKey(e.refSpec));
				if (o != others.end() || (e.moved && Runtime::TransformOverrideEngine::GetSingleton()->FindPersistentRecord(e.refSpec))) {
					keep(e.label.empty() ? e.refSpec : e.label, o != others.end() ? o->second : std::string{});
				}
			}
			std::erase_if(*list, [&](const WorldEdit& e) {
				const bool taken = others.contains(Runtime::NormalizeSpecKey(e.refSpec));
				if (taken) {
					set.heldEdits.push_back(e);
				}
				return taken;
			});
		}
		const auto  lostEdits = before - set.edits.size() - set.loose.size();
		std::size_t lostRules = 0;
		SetData     back{ .rules = set.rules, .edits = set.edits };
		back.edits.insert(back.edits.end(), set.loose.begin(), set.loose.end());
		{
			std::scoped_lock lk(mutex_);
			lostRules = std::erase_if(back.rules, [&](const auto& kv) {
				const auto o = ruleOwner_.find(kv.first);
				if (o == ruleOwner_.end() || o->second == a_name) {
					return false;
				}
				keep(RuleName(kv.first, kv.second), o->second);
				set.heldRules[kv.first] = kv.second;
				return true;
			});
		}
		for (const auto& [id, text] : back.rules) {
			if (const auto now = ProjectRules::Read(id); now && now->dump() != text) {
				keep(RuleName(id, text), {});
			}
		}
		if (lostEdits + lostRules > 0) {
			logger::info("[Projects] '{}': {} change(s) of existing objects and {} rule(s) belong to another project now and stay there.", a_name, lostEdits, lostRules);
		}
		if (auto err = PutBack(back); !err.empty()) {
			return err;
		}
		RescanPlacedRules();
		const auto loose = std::exchange(set.loose, {});
		if (set.mod.empty()) {
			set.rules = back.rules;
			std::erase_if(set.rules, [](const auto& kv) { return ProjectRules::Read(kv.first).has_value(); });
		} else {
			set.modStale |= lostEdits + lostRules > 0;
		}
		set.off = set.out = false;
		if (!WriteSetFile(a_name, set)) {
			return kNoWrite;
		}
		std::vector<std::string> own;
		for (const auto& [id, text] : back.rules) {
			if (ProjectRules::PlacedOf(id).empty() && ProjectRules::Read(id)) {
				own.push_back(id);
			}
		}
		{
			std::scoped_lock lk(mutex_);
			sets_[a_name] = set;
			if (!kept.empty()) {
				constexpr std::size_t kShown = 6;
				std::string           names;
				std::size_t           n = 0;
				for (const auto& k : kept) {
					if (n++ == kShown) {
						names += UI::TrF("; {} more", kept.size() - kShown);
						break;
					}
					names += (names.empty() ? "" : "; ") + k;
				}
				switchNotes_[a_name] = UI::TrF("Changed elsewhere while the project was off, so its own version did not come back: {}.", names);
				logger::info("[Projects] '{}': not brought back: {}", a_name, names);
			}
			for (const auto& id : own) {
				ruleOwner_[id] = a_name;
			}
			for (const auto& e : set.edits) {
				claims_.erase(Runtime::NormalizeSpecKey(e.refSpec));  // PutBack() gave them to the project in use
			}
			for (const auto& e : loose) {
				claims_[Runtime::NormalizeSpecKey(e.refSpec)] = a_name;  // unsaved, as before
			}
		}
		ShowRules(back.rules);
		return {};
	}

	std::vector<std::string> PlacementStore::HeldItemRules() const
	{
		std::vector<std::string> out;
		std::scoped_lock         lk(mutex_);
		for (const auto& [name, set] : sets_) {
			auto rules = set.rules;
			rules.insert(set.heldRules.begin(), set.heldRules.end());
			for (const auto& [id, text] : rules) {
				if ((id.starts_with("clone|") || id.starts_with("item|")) && ProjectRules::AboutNewItem(id)) {
					out.push_back(text);
				}
			}
		}
		return out;
	}

	std::unordered_set<std::string> PlacementStore::HeldModels() const
	{
		std::unordered_set<std::string> out;
		std::scoped_lock                lk(mutex_);
		for (const auto& [name, set] : sets_) {
			auto rules = set.rules;
			rules.insert(set.heldRules.begin(), set.heldRules.end());
			for (const auto& [id, text] : rules) {
				if (!id.starts_with("model|")) {
					continue;
				}
				if (const auto j = nlohmann::json::parse(text, nullptr, false); j.is_object()) {
					out.insert(FormUtils::ToLower(Assets::MeshVariantResolver::NormalizeModelPath(j.value("target", std::string{}))));
				}
			}
		}
		return out;
	}

	std::string PlacementStore::MoveToProject(const std::vector<std::string>& a_ids, const std::string& a_name)
	{
		std::map<std::string, SetData> sets;
		std::vector<Placement>         items;
		std::set<std::string>          from;
		std::vector<std::string>       moved;
		{
			std::scoped_lock lk(mutex_);
			if (!sets_.contains(a_name)) {
				return kNoFile;
			}
			sets = sets_;
			items = items_;
			for (const auto& p : items) {
				if (std::ranges::contains(a_ids, p.id) && broken_.contains(p.set)) {
					return "The file of this name is damaged and cannot be read. Repair or remove it first; Krypton does not write over it.";
				}
			}
		}
		auto& target = sets[a_name];
		for (auto& p : items) {
			if (p.set == a_name || !std::ranges::contains(a_ids, p.id)) {
				continue;
			}
			if (const auto it = sets.find(p.set); it != sets.end()) {
				std::erase_if(it->second.items, [&](const Placement& s) { return s.id == p.id; });
				// Its rules, if the old project keeps them for its mod.
				for (auto r = it->second.rules.begin(); r != it->second.rules.end();) {
					if (ProjectRules::PlacedOf(r->first) != FormUtils::ToLower(p.id)) {
						++r;
						continue;
					}
					std::string msg;
					if ((it->second.lives || it->second.out) && !ProjectRules::Read(r->first) && !ProjectRules::Put(nlohmann::json::parse(r->second), msg)) {
						return msg;
					}
					r = it->second.rules.erase(r);
				}
				it->second.modStale |= !it->second.mod.empty();
				from.insert(p.set);
			}
			p.set = a_name;
			p.eslID = 0;  // a number of the other plugin
			if (target.kind == SetKind::Esl) {
				if (target.nextID > kEslLastID) {
					return "The plugin is full: a light plugin holds at most 2048 objects. Save the rest to another file.";
				}
				p.eslID = target.nextID++;
			}
			target.items.push_back(p);
			moved.push_back(p.id);
		}
		if (moved.empty()) {
			return {};
		}
		target.modStale |= !target.mod.empty();

		// The target first: cut short, an object is in both files rather than in none.
		std::string              note;
		std::vector<std::string> order{ a_name };
		order.insert(order.end(), from.begin(), from.end());
		for (const auto& n : order) {
			auto& set = sets[n];
			if (set.kind == SetKind::Esl) {
				WorldEdits::AvoidOwnSource(set.edits, n);
				if (auto err = WriteEsl(n, set, note); !err.empty()) {
					return err;
				}
			}
			if (!WriteSetFile(n, set)) {
				return kNoWrite;
			}
		}
		std::vector<RE::FormID> ofPlugins;
		{
			std::scoped_lock lk(mutex_);
			for (const auto& id : moved) {
				const auto it = refOf_.find(id);
				if (it == refOf_.end()) {
					continue;
				}
				if (const auto* ref = RE::TESForm::LookupByID(it->second); ref && !ref->IsDynamicForm()) {
					ofPlugins.push_back(it->second);
					refOf_.erase(it);
				}
			}
			sets_ = std::move(sets);
			items_ = std::move(items);
			lastSaveNote_ = std::move(note);
		}
		for (const auto id : ofPlugins) {
			DestroyRef(id, true, {});  // of an unloaded cell: HideDropped does it there
		}
		RescanPlacedRules();
		WriteState();
		SyncLoaded();
		// At once, as when an object is placed, and with a line in the log for each.
		for (const auto& id : moved) {
			const auto p = Get(id);
			auto*      cell = p ? FindLoadedCell(*p) : nullptr;
			if (!cell) {
				continue;
			}
			SyncOne(*p, cell);
			const auto* ref = LiveRef(id, p->baseID);
			logger::info("[Projects] {} '{}' in '{}': {}.", id, p->label, a_name,
				ref ? std::format("shown as {:08X}{}", ref->GetFormID(), ref->IsDisabled() ? " (disabled)" : "") : std::string{ "NOT shown" });
		}
		logger::info("[Projects] {} object(s) moved to '{}'.", moved.size(), a_name);
		return {};
	}

	bool PlacementStore::AwayLocked(const std::string& a_set) const
	{
		const auto it = sets_.find(a_set);
		return it != sets_.end() && (it->second.off || (it->second.lives && !ModOnLocked(a_set)));
	}

	bool PlacementStore::ModOnLocked(const std::string& a_set) const
	{
		const auto it = sets_.find(a_set);
		if (it == sets_.end()) {
			return false;
		}
		return it->second.plugin.empty() ? ProjectRules::Present(a_set) : !ActivePlugins(a_set).empty();
	}

	std::map<std::string, std::string> PlacementStore::RulesOf(const std::string& a_name) const
	{
		std::map<std::string, std::string> out;
		std::vector<std::string>           own;
		{
			std::scoped_lock lk(mutex_);
			const auto       it = sets_.find(a_name);
			if (it == sets_.end()) {
				return out;
			}
			// Exported ones have left the common files once the project lives in its mod; a copy that is switched off
			// only has these. One that nobody holds any more was removed.
			for (const auto& [id, text] : it->second.rules) {
				const auto placed = ProjectRules::PlacedOf(id);
				if (!placed.empty() ? (it->second.lives || it->second.off) && std::ranges::contains(it->second.items, placed, [](const Placement& p) { return FormUtils::ToLower(p.id); }) :
									  it->second.lives || it->second.out || (it->second.off && ruleOwner_.contains(id))) {
					out[id] = text;
				}
			}
			for (const auto& [id, project] : ruleOwner_) {
				if (project == a_name) {
					own.push_back(id);
				}
			}
			for (const auto& id : placedRules_) {
				if (SetOfLocked(ProjectRules::PlacedOf(id)) == a_name) {
					own.push_back(id);
				}
			}
		}
		for (const auto& id : own) {
			if (const auto r = ProjectRules::Read(id); r) {
				out[id] = r->dump();
			}
		}
		std::scoped_lock lk(mutex_);
		if (const auto it = sets_.find(a_name); it != sets_.end()) {
			out.insert(it->second.heldRules.begin(), it->second.heldRules.end());
		}
		return out;
	}

	void PlacementStore::JoinHeld(SetData& a_set, bool a_whole)
	{
		std::vector<WorldEdit> rest;
		for (auto& e : a_set.heldEdits) {
			const auto same = [&](const WorldEdit& o) { return Runtime::NormalizeSpecKey(o.refSpec) == Runtime::NormalizeSpecKey(e.refSpec); };
			if (std::ranges::any_of(a_set.edits, same) || std::ranges::any_of(a_set.loose, same)) {
				continue;
			}
			const bool complete = !e.source.empty() && !e.cellSpec.empty();
			(complete ? a_set.edits : a_whole ? a_set.loose : rest).push_back(std::move(e));
		}
		a_set.heldEdits = std::move(rest);
	}

	void PlacementStore::HoldForeign(const std::string& a_name, SetData& a_set) const
	{
		const auto others = EditsOfOthers(a_name);
		std::erase_if(a_set.edits, [&](const WorldEdit& e) {
			const bool taken = others.contains(Runtime::NormalizeSpecKey(e.refSpec));
			if (taken) {
				a_set.heldEdits.push_back(e);
			}
			return taken;
		});
		std::scoped_lock lk(mutex_);
		for (const auto& [id, text] : a_set.rules) {
			if (const auto o = ruleOwner_.find(id); o != ruleOwner_.end() && o->second != a_name) {
				a_set.heldRules[id] = text;
			}
		}
	}

	void PlacementStore::RaiseHeld()
	{
		std::vector<std::string> names;
		{
			std::scoped_lock lk(mutex_);
			for (const auto& [name, set] : sets_) {
				if (!set.off && !set.lives && !(set.heldRules.empty() && set.heldEdits.empty())) {
					names.push_back(name);
				}
			}
		}
		for (const auto& name : names) {
			const auto others = EditsOfOthers(name);
			SetData    set, back;
			{
				std::scoped_lock lk(mutex_);
				set = sets_.at(name);
				for (const auto& [id, text] : set.heldRules) {
					if (!ruleOwner_.contains(id)) {
						back.rules[id] = text;
					}
				}
			}
			std::erase_if(back.rules, [](const auto& kv) { return ProjectRules::Read(kv.first).has_value(); });
			for (const auto& e : set.heldEdits) {
				if (!others.contains(Runtime::NormalizeSpecKey(e.refSpec)) && !Runtime::TransformOverrideEngine::GetSingleton()->FindPersistentRecord(e.refSpec)) {
					back.edits.push_back(e);
				}
			}
			if (back.rules.empty() && back.edits.empty()) {
				continue;
			}
			if (auto err = PutBack(back); !err.empty()) {
				logger::error("[Projects] What '{}' had waiting could not be put in use: {}", name, err);
				continue;
			}
			std::erase_if(set.heldRules, [&](const auto& kv) { return back.rules.contains(kv.first); });
			std::erase_if(set.heldEdits, [&](const WorldEdit& e) { return std::ranges::contains(back.edits, e.refSpec, &WorldEdit::refSpec); });
			set.edits.insert(set.edits.end(), back.edits.begin(), back.edits.end());
			std::vector<std::string> own;
			for (const auto& [id, text] : back.rules) {
				if (!ProjectRules::Read(id)) {  // a plugin is missing: kept in the project's file
					set.rules[id] = text;
				} else if (ProjectRules::PlacedOf(id).empty()) {
					own.push_back(id);
				}
			}
			WriteSetFile(name, set);
			{
				std::scoped_lock lk(mutex_);
				sets_[name] = set;
				for (const auto& id : own) {
					ruleOwner_[id] = name;
				}
				for (const auto& e : back.edits) {
					claims_.erase(Runtime::NormalizeSpecKey(e.refSpec));  // PutBack() gave them to the project in use
				}
			}
			WriteState();
			RescanPlacedRules();
			SyncLoaded();
			ShowRules(back.rules);
			logger::info("[Projects] '{}': {} rule(s) and {} change(s) of existing objects are in use now, no other project holds them any more.", name, back.rules.size(),
				back.edits.size());
		}
	}

	std::string PlacementStore::SetOfLocked(const std::string& a_id) const
	{
		const auto it = std::ranges::find(items_, a_id, [](const Placement& p) { return FormUtils::ToLower(p.id); });
		return it != items_.end() ? it->set : std::string{};
	}

	RE::FormID PlacementStore::RefOf(const std::string& a_id) const
	{
		std::scoped_lock lk(mutex_);
		for (const auto& [id, ref] : refOf_) {
			if (FormUtils::IEquals(id, a_id)) {
				return ref;
			}
		}
		return 0;
	}

	std::string PlacementStore::PluginKeyOf(const std::string& a_id) const
	{
		std::scoped_lock lk(mutex_);
		const auto       it = std::ranges::find(items_, a_id, [](const Placement& p) { return FormUtils::ToLower(p.id); });
		return it != items_.end() && it->eslID != 0 && !it->set.empty() ? FormUtils::ToLower(std::format("0x{:x}~{}", it->eslID, PluginFileOf(it->set))) : std::string{};
	}

	void PlacementStore::RescanPlacedRules()
	{
		std::set<std::string> found;
		for (auto& id : ProjectRules::Working()) {
			if (!ProjectRules::PlacedOf(id).empty()) {
				found.insert(std::move(id));
			}
		}
		std::scoped_lock lk(mutex_);
		placedRules_ = std::move(found);
	}

	// Rules of objects that are in no project and not in the working list any more. Not at the removal itself,
	// which can be undone until the next save or start.
	void PlacementStore::DropOrphanRules()
	{
		std::vector<std::string> gone;
		std::set<std::string>    have;
		{
			std::scoped_lock lk(mutex_);
			if (loadFailed_ || !broken_.empty() || (sets_.empty() && items_.empty())) {  // nothing read at all: do not judge by that
				return;
			}
			for (const auto& p : items_) {
				have.insert(FormUtils::ToLower(p.id));
			}
			for (const auto& [name, set] : sets_) {
				for (const auto& p : set.items) {
					have.insert(FormUtils::ToLower(p.id));
				}
			}
			for (const auto& id : placedRules_) {
				if (!have.contains(ProjectRules::PlacedOf(id))) {
					gone.push_back(id);
				}
			}
			for (const auto& id : gone) {
				placedRules_.erase(id);
			}
		}
		for (const auto& id : gone) {
			const auto rule = ProjectRules::Read(id);
			ProjectRules::Drop(id);
			logger::info("[Projects] {} went with its object. It was: {}", id, rule ? rule->dump() : "-");
		}
		Runtime::BookmarkManager::GetSingleton()->DropPlacedExcept(have);
	}

	// Light, effects and so on for an object that was made or moved just now, also when its rule comes from a mod.
	void PlacementStore::Freshen(const std::string& a_id)
	{
		const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(RefOf(a_id));
		if (!ref || !(Runtime::EnbLightEngine::GetSingleton()->ShouldAttachToRef(ref) || Runtime::VfxAttachEngine::GetSingleton()->ShouldAttachToRef(ref) ||
						Runtime::MaterialOverrideEngine::GetSingleton()->ShouldApplyToRef(ref) || Runtime::EffectShaderEngine::GetSingleton()->ShouldApplyToRef(ref) ||
						Runtime::SoundAttachEngine::GetSingleton()->ShouldApplyToRef(ref))) {
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		std::erase_if(fresh_, [&](const Fresh& f) { return f.id == a_id; });
		fresh_.push_back({ a_id, now, now + std::chrono::seconds(20) });
		hasFresh_.store(true, std::memory_order_relaxed);
	}

	void PlacementStore::TickFresh()
	{
		const auto now = std::chrono::steady_clock::now();
		std::erase_if(fresh_, [&](Fresh& f) {
			if (now < f.next) {
				return false;
			}
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(RefOf(f.id));
			if (!ref || !ref->Get3D()) {
				return now > f.until;
			}
			Runtime::MaterialOverrideEngine::GetSingleton()->ApplyToRef(ref);
			Runtime::EnbLightEngine::GetSingleton()->ApplyToRef(ref);
			Runtime::VfxAttachEngine::GetSingleton()->ApplyToRef(ref);
			Runtime::EffectShaderEngine::GetSingleton()->ApplyToRef(ref);
			Runtime::SoundAttachEngine::GetSingleton()->ApplyToRef(ref);
			// Once more a little later: the game may still have been about to give a moved object a new model.
			f.next = now + std::chrono::seconds(2);
			return std::exchange(f.once, true);
		});
		hasFresh_.store(!fresh_.empty(), std::memory_order_relaxed);
	}

	std::string PlacementStore::RuleOwner(const std::string& a_id) const
	{
		std::scoped_lock lk(mutex_);
		if (const auto placed = ProjectRules::PlacedOf(a_id); !placed.empty()) {
			return SetOfLocked(placed);
		}
		const auto       it = ruleOwner_.find(a_id);
		return it != ruleOwner_.end() ? it->second : std::string{};
	}

	void PlacementStore::ClaimRule(const std::string& a_id, bool a_gone)
	{
		std::string            owner;
		std::optional<SetData> stale;
		{
			std::scoped_lock lk(mutex_);
			const auto       it = ruleOwner_.find(a_id);
			const auto       placed = ProjectRules::PlacedOf(a_id);
			if (!placed.empty()) {
				a_gone ? (void)placedRules_.erase(a_id) : (void)placedRules_.insert(a_id);
			}
			owner = !placed.empty() ? SetOfLocked(placed) : it != ruleOwner_.end() ? it->second : a_gone ? std::string{} : current_;
			if (const auto clone = ruleOwner_.find(Items::ItemForge::CloneOf(a_id)); it == ruleOwner_.end() && !a_gone && clone != ruleOwner_.end()) {
				owner = clone->second;  // the stats of a new item go with it
			}
			const auto s = sets_.find(owner);
			if (s == sets_.end()) {
				return;
			}
			if (!placed.empty()) {
				// goes with its object
			} else if (a_gone && !(s->second.lives && s->second.rules.contains(a_id))) {
				ruleOwner_.erase(a_id);
			} else {
				ruleOwner_[a_id] = owner;
			}
			if (!s->second.mod.empty() && !s->second.modStale) {
				s->second.modStale = true;
				stale = s->second;
			}
		}
		if (stale) {
			WriteSetFile(owner, *stale);
		}
		WriteState();
	}

	std::size_t PlacementStore::UnownedRules() const
	{
		const auto       all = ProjectRules::Working();
		std::scoped_lock lk(mutex_);
		return static_cast<std::size_t>(std::ranges::count_if(all, [&](const std::string& id) { return !ruleOwner_.contains(id) && ProjectRules::PlacedOf(id).empty(); }));
	}

	bool PlacementStore::IsDark(const std::string& a_name, const SetData& a_set)
	{
		return a_set.off || (a_set.lives && !IsPluginLoaded(PluginFileOf(a_name)) && !IsPluginLoaded(LegacyPluginOf(a_name)) && !ProjectRules::Present(a_name));
	}

	ProjectContent PlacementStore::ContentOf(const std::string& a_name) const
	{
		ProjectContent out;
		for (const auto& [id, text] : RulesOf(a_name)) {
			out.rules.insert(id);
		}
		std::scoped_lock lk(mutex_);
		for (const auto& p : items_) {
			if (p.set == a_name) {
				out.objects[p.id] = p.label;
			}
		}
		if (const auto it = sets_.find(a_name); it != sets_.end()) {
			for (const auto& e : it->second.edits) {
				out.edits[Runtime::NormalizeSpecKey(e.refSpec)] = e.label;
			}
			for (const auto& e : it->second.loose) {
				out.edits[Runtime::NormalizeSpecKey(e.refSpec)] = e.label.empty() ? e.refSpec : e.label;
			}
		}
		for (const auto& [spec, project] : claims_) {
			if (project == a_name) {
				out.edits.try_emplace(spec, spec);
			}
		}
		return out;
	}

	ProjectContent PlacementStore::NotSaved() const
	{
		ProjectContent   out;
		std::scoped_lock lk(mutex_);
		for (const auto& p : items_) {
			if (p.set.empty() || (!sets_.contains(p.set) && !broken_.contains(p.set))) {
				out.objects[p.id] = p.label;
			}
		}
		return out;
	}

	std::string PlacementStore::EditOwner(std::string_view a_spec) const
	{
		const auto       key = Runtime::NormalizeSpecKey(a_spec);
		std::scoped_lock lk(mutex_);
		if (const auto it = claims_.find(key); it != claims_.end()) {
			// Not saved yet and its project was switched off since: free for another one.
			if (const auto set = sets_.find(it->second); set != sets_.end() && !IsDark(set->first, set->second)) {
				return it->second;
			}
		}
		for (const auto& [name, set] : sets_) {
			if (!IsDark(name, set) && std::ranges::any_of(set.edits, [&](const WorldEdit& e) { return Runtime::NormalizeSpecKey(e.refSpec) == key; })) {
				return name;
			}
		}
		return {};
	}

	std::vector<std::string> PlacementStore::FrozenEdits(const std::string& a_name) const
	{
		std::vector<std::string> out;
		std::set<std::string>    seen;
		std::scoped_lock         lk(mutex_);
		const auto look = [&](const std::string& a_key, const std::string& a_label, bool a_frozen) {
			const auto r = Runtime::TransformOverrideEngine::GetSingleton()->FindPersistentRecord(a_key);
			if ((r ? r->staticLock || r->disableCollision : a_frozen) && seen.insert(a_key).second) {
				out.push_back(!a_label.empty() ? a_label : r && !r->displayName.empty() ? r->displayName : a_key);
			}
		};
		if (const auto it = sets_.find(a_name); it != sets_.end()) {
			for (const auto& e : it->second.edits) {
				if (!e.disable) {
					look(Runtime::NormalizeSpecKey(e.refSpec), e.label, e.staticLock || e.noCollision);
				}
			}
		}
		for (const auto& [spec, project] : claims_) {
			if (project == a_name) {
				look(spec, {}, false);
			}
		}
		return out;
	}

	static bool SamePlace(const WorldEdit& a_e, const Runtime::TransformRule& a_r)
	{
		const auto same = [](float a, float b) { return std::fabs(a - b) < 0.05f; };
		return a_r.hasTransform && same(a_e.pos.x, a_r.posX) && same(a_e.pos.y, a_r.posY) && same(a_e.pos.z, a_r.posZ) &&
		       same(a_e.rotDeg.x, a_r.rotX) && same(a_e.rotDeg.y, a_r.rotY) && same(a_e.rotDeg.z, a_r.rotZ) && same(a_e.scale, a_r.scale);
	}

	static Runtime::TransformRule RuleOf(const WorldEdit& e)
	{
		Runtime::TransformRule r;
		r.refSpec = Runtime::NormalizeSpecKey(e.refSpec);
		r.refFormID = FormUtils::ResolveFormSpec(e.refSpec);
		r.displayName = e.label;
		r.hasTransform = true;
		r.posX = e.pos.x;
		r.posY = e.pos.y;
		r.posZ = e.pos.z;
		r.rotX = e.rotDeg.x;
		r.rotY = e.rotDeg.y;
		r.rotZ = e.rotDeg.z;
		r.scale = e.scale;
		r.staticLock = e.staticLock;
		r.disableCollision = e.noCollision;
		return r;
	}

	void PlacementStore::SettleExports()
	{
		if (!Core::DataPlace::CanWrite()) {
			return;
		}
		// Switched off by an earlier version, which left rules and changes of existing objects in the world.
		std::vector<std::string> old;
		{
			std::scoped_lock lk(mutex_);
			for (const auto& [name, set] : sets_) {
				if (!loadFailed_ && set.off && !set.out && !set.lives) {
					old.push_back(name);
				}
			}
		}
		for (const auto& name : old) {
			const auto err = SwitchOut(name);
			logger::info("[Projects] '{}' is switched off: all of it is taken out of the game now. {}", name, err);
		}
		if (!old.empty()) {
			WriteState();
			Core::QueueMainTask([]() { GetSingleton()->KeepEdits(); });  // after the changes TakeOut() has queued
		}
		auto*                          engine = Runtime::TransformOverrideEngine::GetSingleton();
		std::map<std::string, SetData> ready, dark;
		{
			std::scoped_lock lk(mutex_);
			for (const auto& [name, set] : sets_) {
				// Exported in this session: the game still has the version from before.
				if (set.mod.empty() || exportedNow_.contains(name)) {
					continue;
				}
				if (!ModOnLocked(name)) {
					if (set.lives) {
						logger::info("[Projects] '{}' lives in the mod '{}', which is off: Krypton shows nothing of it.", name, set.mod);
						dark.emplace(name, set);
					}
					continue;
				}
				// Loaded from the mod, not from an older copy, and with everything the project has.
				const auto file = PluginFileOf(name);
				const bool fromMod = set.plugin.empty() || Core::DataPlace::ModsDir().empty() ||
				                     SamePath(Output::RealPath(std::filesystem::path{ "Data" } / file), ModFolder(set.mod) / file);
				// New items need the plugin that holds their FormIDs.
				const bool newItems = std::ranges::any_of(set.rules, [](const auto& kv) { return ProjectRules::AboutNewItem(kv.second); });
				if (fromMod && !set.modStale && (set.rules.empty() || ProjectRules::Present(name)) && (!newItems || IsPluginLoaded(ItemsPluginOf(name)))) {
					ready.emplace(name, set);
				}
			}
		}
		// Frozen objects: their rule used to stay behind in the common files. The project's list takes it over.
		const auto takeLocks = [&](const std::string& a_name, SetData& a_set) {
			bool more = false;
			for (auto& e : a_set.edits) {
				if (const auto r = e.moved ? engine->FindPersistentRecord(e.refSpec) : std::nullopt; r && SamePlace(e, *r)) {
					more |= e.staticLock != r->staticLock || e.noCollision != r->disableCollision;
					e.staticLock = r->staticLock;
					e.noCollision = r->disableCollision;
				}
			}
			if (more) {
				if (!WriteSetFile(a_name, a_set)) {
					return false;
				}
				std::scoped_lock lk(mutex_);
				sets_[a_name].edits = a_set.edits;
			}
			return true;
		};
		for (auto& [name, set] : dark) {
			if (!takeLocks(name, set)) {
				continue;
			}
			for (const auto& e : set.edits) {
				if (const auto r = e.moved ? engine->FindPersistentRecord(e.refSpec) : std::nullopt; r && (r->staticLock || r->disableCollision) && SamePlace(e, *r) &&
					engine->HandOver(e.refSpec)) {
					logger::info("[Projects] {} of '{}' is frozen no more: its mod is off.", e.refSpec, name);
				}
			}
		}
		bool changed = false;
		for (auto& [name, set] : ready) {
			if (!takeLocks(name, set)) {
				continue;
			}
			if (!set.lives) {
				set.lives = true;
				JoinHeld(set, false);
				set.heldRules.clear();  // set.rules has them since the export
				// The project's file first: from here on it is the only list of these changes.
				if (!WriteSetFile(name, set)) {
					continue;
				}
				std::scoped_lock lk(mutex_);
				sets_[name] = set;
				changed = true;
			}
			std::set<std::string> deleted;
			for (const auto& r : Override::OverrideGenerator::ListSavedRules()) {
				if (r.isDeleteTransform) {
					deleted.insert(Runtime::NormalizeSpecKey(r.lhsSpec));
				}
			}
			std::size_t handed = 0, rules = 0;
			std::set<std::string> newer, foreign;  // foreign: in the common files for another project, whose they stay
			{
				std::scoped_lock lk(mutex_);
				for (const auto& [other, s] : sets_) {
					if (other != name && !s.off && !s.lives) {
						for (const auto& e : s.edits) {
							foreign.insert(Runtime::NormalizeSpecKey(e.refSpec));
						}
					}
				}
				for (const auto& [id, owner] : ruleOwner_) {
					if (owner != name) {
						foreign.insert(id);
					}
				}
			}
			for (const auto& e : set.edits) {
				if (foreign.contains(Runtime::NormalizeSpecKey(e.refSpec))) {
					continue;
				}
				// Moved again after the export and not saved in the project yet: that stays Krypton's.
				if (const auto r = e.moved ? engine->FindPersistentRecord(e.refSpec) : std::nullopt; r && !SamePlace(e, *r)) {
					newer.insert(Runtime::NormalizeSpecKey(e.refSpec));
					logger::info("[Projects] {} of '{}' was moved since the export: the newer place is kept.", e.refSpec, name);
					continue;
				}
				bool done = e.moved && engine->HandOver(e.refSpec);
				if (e.disable && deleted.contains(Runtime::NormalizeSpecKey(e.refSpec))) {
					std::string msg;
					done |= Override::OverrideGenerator::HandOverDelete(e.refSpec, msg);
				}
				handed += done ? 1 : 0;
			}
			for (const auto& [id, text] : set.rules) {
				if (!foreign.contains(id) && ProjectRules::Read(id)) {  // unchanged since the export, or the project would be marked as changed
					rules += ProjectRules::Drop(id) ? 1 : 0;
				}
			}
			{
				std::scoped_lock lk(mutex_);
				for (const auto& e : set.edits) {
					if (const auto key = Runtime::NormalizeSpecKey(e.refSpec); !newer.contains(key)) {
						changed |= claims_.erase(key) > 0;
					}
				}
			}
			if (handed + rules > 0) {
				logger::info("[Projects] '{}' lives in the mod '{}': {} change(s) of existing objects and {} rule(s) are left to it.", name, set.mod, handed, rules);
			}
		}
		RescanPlacedRules();
		if (changed) {
			WriteState();
		}
	}

	void PlacementStore::KeepEdits()
	{
		std::vector<RE::FormID>             hidden;
		std::vector<Runtime::TransformRule> moved;
		for (const auto& r : Override::OverrideGenerator::ListSavedRules()) {
			if (r.isDeleteTransform) {
				hidden.push_back(FormUtils::ResolveFormSpec(r.lhsSpec));
			}
		}
		std::vector<ProjectRules::Conflict> conflicts;
		{
			struct From
			{
				std::string      project;
				const WorldEdit* edit;
			};
			std::map<std::string, From> winner;
			std::scoped_lock            lk(mutex_);
			// In load order: the last plugin wins, as in the game.
			std::vector<std::pair<std::uint32_t, std::string>> order;
			for (const auto& [name, set] : sets_) {
				if (set.lives && ModOnLocked(name)) {
					const auto  files = ActivePlugins(name);
					const auto* file = files.empty() ? nullptr : RE::TESDataHandler::GetSingleton()->LookupModByName(files.front());
					order.emplace_back(file ? (static_cast<std::uint32_t>(file->GetCompileIndex()) << 16) | file->GetSmallFileCompileIndex() : 0, name);
				}
			}
			std::ranges::sort(order);
			for (const auto& [at, name] : order) {
				for (const auto& e : sets_.at(name).edits) {
					auto& w = winner[Runtime::NormalizeSpecKey(e.refSpec)];
					if (w.edit) {
						logger::warn("[Projects] {} is changed by the mods of '{}' and '{}': the second one is used.", e.refSpec, w.project, name);
						conflicts.push_back({ UI::TrN("position or deletion"), e.label.empty() ? e.refSpec : e.label, name, w.project });
					}
					w = { name, &e };
				}
			}
			for (const auto& [key, w] : winner) {
				if (w.edit->disable) {
					hidden.push_back(FormUtils::ResolveFormSpec(w.edit->refSpec));
				} else if (w.edit->moved) {
					moved.push_back(RuleOf(*w.edit));
				}
			}
		}
		ProjectRules::SetEditConflicts(std::move(conflicts));
		if (!hidden.empty() || !moved.empty()) {
			logger::info("[Projects] After loading: {} deleted object(s) are kept hidden, {} moved by mods of projects kept in place.", hidden.size(), moved.size());
		}
		Core::SaveGuard::SetKeptHidden(std::move(hidden));
		Runtime::TransformOverrideEngine::GetSingleton()->SetModRules(std::move(moved));
	}

	void PlacementStore::ShowRules(const std::map<std::string, std::string>& a_rules)
	{
		std::vector<std::string> ids;
		for (const auto& [id, text] : a_rules) {
			ids.push_back(id);
		}
		ProjectRules::ShowNow(ids);
		Runtime::TransformOverrideEngine::GetSingleton()->RefreshAllLoaded();
	}

	// Rules and changes of existing objects a project holds, back into Krypton's common files.
	std::string PlacementStore::PutBack(const SetData& set)
	{
		// The rules first: cut short, they are in both places, with the same values.
		for (const auto& e : set.edits) {
			std::string msg;
			if (e.moved && !Runtime::TransformOverrideEngine::GetSingleton()->FindPersistentRecord(e.refSpec)) {  // one saved since is newer
				if (!Runtime::TransformOverrideEngine::GetSingleton()->SaveRecord(RuleOf(e), msg)) {
					return msg;
				}
			}
			if (e.disable) {
				auto*                       ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(FormUtils::ResolveFormSpec(e.refSpec));
				std::optional<RE::NiPoint3> at;
				if (ref) {
					at = ref->GetPosition();
				} else if (e.moved) {
					at = e.pos;
				}
				if (!Override::OverrideGenerator::TakeBackDelete(e.refSpec, e.label, at, msg)) {
					return msg;
				}
				if (ref && !ref->IsDisabled()) {  // BOS reads the line at the next start only
					ref->Disable();
					Core::SaveGuard::Track(ref->GetFormID(), Core::SaveGuard::kFormFlagsBits);
					Core::SaveGuard::MarkDeleted(ref->GetFormID());
				}
			}
		}
		for (const auto& [id, text] : set.rules) {
			if (!ProjectRules::Read(id)) {  // one saved since is newer
				std::string msg;
				if (!ProjectRules::Put(nlohmann::json::parse(text), msg)) {
					return msg;
				}
			}
		}
		return {};
	}

	// What a project has in the common files goes, and the world with it. Its own file has it all (DeleteSet).
	void PlacementStore::TakeOut(const std::string& a_name, const SetData& a_set)
	{
		std::vector<std::string> own;
		{
			std::scoped_lock lk(mutex_);
			for (const auto& [id, project] : ruleOwner_) {
				if (project == a_name) {
					own.push_back(id);
				}
			}
			for (const auto& id : placedRules_) {
				if (std::ranges::contains(a_set.items, ProjectRules::PlacedOf(id), [](const Placement& p) { return FormUtils::ToLower(p.id); })) {
					own.push_back(id);
				}
			}
		}
		std::size_t rules = 0;
		for (const auto& id : own) {
			if (ProjectRules::Read(id)) {
				rules += ProjectRules::Drop(id) ? 1 : 0;
			}
		}
		RescanPlacedRules();
		ProjectRules::ShowNow(own);
		std::set<std::string> deleted;
		for (const auto& r : Override::OverrideGenerator::ListSavedRules()) {
			if (r.isDeleteTransform) {
				deleted.insert(Runtime::NormalizeSpecKey(r.lhsSpec));
			}
		}
		auto* session = Preview::PreviewSession::GetSingleton();
		for (const auto& e : a_set.edits) {
			if (e.moved && Runtime::TransformOverrideEngine::GetSingleton()->FindPersistentRecord(e.refSpec)) {
				session->RevertSavedTransformRule(e.refSpec, false);  // no undo step: the project brings it back
			}
			if (e.disable && deleted.contains(Runtime::NormalizeSpecKey(e.refSpec))) {
				session->RevertSavedBosRule("[Transforms]", e.refSpec, true);
			}
		}
		logger::info("[Projects] '{}': {} rule(s) and {} change(s) of existing objects taken out.", a_name, rules, a_set.edits.size());
	}

	std::string PlacementStore::TakeBack(const std::string& a_name)
	{
		SetData set;
		{
			std::scoped_lock lk(mutex_);
			const auto       it = sets_.find(a_name);
			if (it == sets_.end()) {
				return kNoFile;
			}
			if (!it->second.lives) {
				return {};
			}
			if (ModOnLocked(a_name)) {
				return "The game has the plugin of this project loaded: switch its mod off in Mod Organizer.";
			}
			set = it->second;
		}
		HoldForeign(a_name, set);
		if (auto err = PutBack(set); !err.empty()) {
			return err;
		}
		RescanPlacedRules();
		set.lives = set.off = set.out = false;
		if (!WriteSetFile(a_name, set)) {
			return kNoWrite;
		}
		{
			std::scoped_lock lk(mutex_);
			sets_[a_name] = set;
			for (const auto& [id, text] : set.rules) {
				if (ProjectRules::PlacedOf(id).empty() && !set.heldRules.contains(id)) {
					ruleOwner_[id] = a_name;
				}
			}
			for (const auto& e : set.edits) {
				claims_.erase(Runtime::NormalizeSpecKey(e.refSpec));
			}
		}
		WriteState();
		SyncLoaded();
		ShowRules(set.rules);
		logger::info("[Projects] '{}' is shown by Krypton again.", a_name);
		return {};
	}

	std::vector<std::string> PlacementStore::Deleted() const
	{
		std::vector<std::pair<std::filesystem::file_time_type, std::string>> found;
		std::error_code                                                      ec;
		for (const auto& e : std::filesystem::directory_iterator(Folder() / "_deleted", ec)) {
			if (e.path().extension() == L".json") {
				std::error_code fec;
				found.emplace_back(e.last_write_time(fec), FormUtils::PathToUtf8(e.path().stem()));
			}
		}
		std::ranges::sort(found, std::greater{}, &std::pair<std::filesystem::file_time_type, std::string>::first);
		std::vector<std::string> out;
		for (auto& f : found) {
			out.push_back(std::move(f.second));
		}
		return out;
	}

	std::string PlacementStore::Undelete(const std::string& a_file)
	{
		const auto list = Deleted();
		if (!std::ranges::contains(list, a_file)) {
			return kNoFile;
		}
		const auto name = a_file.substr(0, a_file.rfind(" @"));
		if (auto err = ValidateSetName({ .name = name, .kind = SetKind::Json, .isNew = true }); !err.empty()) {
			return err;
		}
		const auto path = Folder() / "_deleted" / std::filesystem::path{ std::u8string(a_file.begin(), a_file.end()) += u8".json" };
		SetData    set;
		if (!ReadSetFile(path, set)) {
			return "The file of this name is damaged and cannot be read. Repair or remove it first; Krypton does not write over it.";
		}
		set.kind = SetKind::Json;  // a plugin an earlier version saved went with the project
		set.out = set.off && !set.lives;
		for (auto& p : set.items) {
			p.set = name;
		}
		if (!set.off && !set.lives) {
			HoldForeign(name, set);
		}
		if (!WriteSetFile(name, set)) {
			return kNoWrite;
		}
		{
			std::scoped_lock lk(mutex_);
			for (auto& p : set.items) {
				ResolveLocked(p);
			}
			for (const auto& [id, text] : set.rules) {
				if (!set.off && ProjectRules::PlacedOf(id).empty()) {
					ruleOwner_.try_emplace(id, name);
				}
			}
			std::erase_if(items_, [&](const Placement& p) { return std::ranges::contains(set.items, p.id, &Placement::id); });
			items_.insert(items_.end(), set.items.begin(), set.items.end());
			sets_[name] = std::move(set);
		}
		SetData back;
		{
			std::scoped_lock lk(mutex_);
			back = sets_[name];
		}
		if (!back.lives && !back.off) {
			if (auto err = PutBack(back); !err.empty()) {
				logger::error("[Projects] Not everything of '{}' could be put back: {}", name, err);
			}
			RescanPlacedRules();
			std::scoped_lock lk(mutex_);
			for (const auto& e : back.edits) {
				claims_.erase(Runtime::NormalizeSpecKey(e.refSpec));
			}
		}
		std::error_code ec;
		std::filesystem::remove(path, ec);
		WriteState();
		SyncLoaded();
		ShowRules(back.rules);
		logger::info("[Projects] Deleted project '{}' is back.", name);
		return {};
	}

	void PlacementStore::ClaimFor(std::string_view a_spec, const std::string& a_project)
	{
		std::scoped_lock lk(mutex_);
		const auto       key = Runtime::NormalizeSpecKey(a_spec);
		if (a_project.empty()) {
			claimFor_.erase(key);
		} else if (!key.empty()) {
			claimFor_[key] = a_project;
		}
	}

	void PlacementStore::ClaimEdit(std::string_view a_spec, bool a_gone)
	{
		const auto key = Runtime::NormalizeSpecKey(a_spec);
		if (key.empty()) {
			return;
		}
		{
			std::scoped_lock lk(mutex_);
			std::string      owner;
			for (const auto& [name, set] : sets_) {
				if (!IsDark(name, set) && std::ranges::any_of(set.edits, [&](const WorldEdit& e) { return Runtime::NormalizeSpecKey(e.refSpec) == key; })) {
					owner = name;
					break;
				}
			}
			const auto it = claims_.find(key);
			if (!owner.empty()) {
				claims_[key] = owner;  // its file is out of date now
			} else if (a_gone) {
				if (it == claims_.end()) {
					return;
				}
				claims_.erase(it);
			} else if (const auto asked = claimFor_.find(key); asked != claimFor_.end() && sets_.contains(asked->second)) {
				claims_[key] = asked->second;
			} else if (!current_.empty()) {
				claims_[key] = current_;
			} else {
				return;
			}
		}
		WriteState();
	}

	std::size_t PlacementStore::UnownedEdits() const
	{
		std::set<std::string> known;
		{
			std::scoped_lock lk(mutex_);
			for (const auto& [name, set] : sets_) {
				if (set.out) {
					continue;  // what is in the world on these objects is not from it
				}
				for (const auto& e : set.edits) {
					known.insert(Runtime::NormalizeSpecKey(e.refSpec));
				}
			}
			for (const auto& [spec, project] : claims_) {
				known.insert(spec);
			}
		}
		std::size_t skipped = 0;
		const auto  list = WorldEdits::Collect({}, skipped, [&](const std::string& a_spec) { return !known.contains(a_spec); });
		return list.size();
	}

	PlacementStore::ExportTarget PlacementStore::CheckExport(const ExportRequest& a_req, std::string& a_why) const
	{
		a_why.clear();
		if (Core::DataPlace::ModsDir().empty()) {
			return Esl::WrittenByKrypton(std::filesystem::path{ "Data" } / PluginFileOf(a_req.project)) || ProjectRules::IsOurs("Data", a_req.project) ? ExportTarget::Again : ExportTarget::New;
		}
		if (!Core::DataPlace::IsFolderName(a_req.mod)) {
			a_why = "This cannot be the name of a folder.";
			return ExportTarget::Taken;
		}
		const auto      dir = ModFolder(a_req.mod);
		std::error_code ec;
		if (SamePath(dir, Core::DataPlace::Root())) {
			a_why = "This mod holds Krypton's data. Take another name.";
			return ExportTarget::Taken;
		}
		if (!std::filesystem::exists(dir, ec) || std::filesystem::is_empty(dir, ec)) {
			return ExportTarget::New;
		}
		if (Esl::WrittenByKrypton(dir / PluginFileOf(a_req.project)) || ProjectRules::IsOurs(dir, a_req.project)) {
			return ExportTarget::Again;
		}
		a_why = "A mod of this name exists already.";
		return ExportTarget::Taken;
	}

	std::string PlacementStore::Export(const ExportRequest& a_req, std::string& a_note)
	{
		if (!Core::DataPlace::CanWrite()) {
			return Core::DataPlace::kOffText;
		}
		SetKind     kind{};
		std::string current;
		{
			std::scoped_lock lk(mutex_);
			const auto       it = sets_.find(a_req.project);
			if (it == sets_.end()) {
				return kNoFile;
			}
			kind = it->second.kind;
			current = current_;
		}
		std::string why;
		const auto  target = CheckExport(a_req, why);
		if (target == ExportTarget::Taken) {
			return why;
		}
		if (target == ExportTarget::Again && !a_req.again) {
			return "This mod holds an earlier export of the project. Confirm that it may be replaced.";
		}

		// A set an earlier version saved as .esp: from here on only the export writes its plugin. Otherwise the save
		// below would leave a waiting .esp that comes back at the next start and hides the mod's.
		struct KeepKind
		{
			PlacementStore* store;
			std::string     name;
			bool            armed;
			~KeepKind()
			{
				if (!armed) {
					return;
				}
				SetData set;
				{
					std::scoped_lock lk(store->mutex_);
					auto&            s = store->sets_[name];
					s.kind = SetKind::Esl;
					s.plugin = PluginFileOf(name);
					set = s;
				}
				store->WriteSetFile(name, set);
				store->WriteState();
			}
		} keepKind{ this, a_req.project, kind == SetKind::Esl };
		if (keepKind.armed) {
			std::scoped_lock lk(mutex_);
			sets_[a_req.project].kind = SetKind::Json;
		}

		// What is not saved yet. Objects that belong to no project go only to the one in use.
		SaveRequest save{ .name = a_req.project, .kind = kind, .isNew = false, .worldEdits = true, .others = false, .unowned = a_req.unowned };
		if (a_req.only) {
			save.only = a_req.project == current ? *a_req.only : std::set<std::string>{};
		} else if (current != a_req.project) {
			save.only.emplace();
		} else {
			save.worldEdits = a_req.unowned;
		}
		if (auto err = Save(save); !err.empty()) {
			return err;
		}
		if (auto err = SaveItemsOf(a_req.project); !err.empty()) {
			return err;
		}

		if (a_req.unownedRules) {
			const auto       all = ProjectRules::Working();
			std::scoped_lock lk(mutex_);
			for (const auto& id : all) {
				if (ProjectRules::PlacedOf(id).empty()) {
					ruleOwner_.try_emplace(id, a_req.project);
				}
			}
		}
		const auto rules = RulesOf(a_req.project);
		SetData    set;
		{
			std::scoped_lock lk(mutex_);
			set = sets_.at(a_req.project);
		}
		const auto waiting = set.heldEdits;
		JoinHeld(set, false);  // the mod has all of the project
		if (set.items.empty() && set.edits.empty() && rules.empty()) {
			return "The project is empty: there is nothing to export.";
		}
		for (auto& p : set.items) {
			if (p.eslID == 0) {
				if (set.nextID > kEslLastID) {
					return "The plugin is full: a light plugin holds at most 2048 objects. Save the rest to another file.";
				}
				p.eslID = set.nextID++;
			}
		}
		WorldEdits::AvoidOwnSource(set.edits, a_req.project);
		const auto file = PluginFileOf(a_req.project);
		const auto      dir = ModFolder(a_req.mod);
		const auto      plugin = dir / file;
		const auto      shown = Output::RealPath(std::filesystem::path{ "Data" } / file);  // the copy the game knows
		std::error_code ec;
		const bool      newFolder = !std::filesystem::exists(dir, ec);
		std::filesystem::create_directories(dir, ec);
		if (ec) {
			logger::error("[Projects] Could not make {}: {}", FormUtils::PathToUtf8(dir), ec.message());
			return kNoWrite;
		}
		// Rules alone need no plugin; one an earlier export wrote stays, without them it would keep old objects.
		const bool  hasPlugin = !set.items.empty() || !set.edits.empty() || Esl::WrittenByKrypton(plugin);
		bool        inUse = false;
		Esl::Report report;
		std::size_t models = 0;
		// New items get a plugin of their own: the numbers in the common one are given out by every player anew. What the
		// project needs of another one (the template of a clone, the object placed) goes along.
		auto       along = rules;
		const auto itemsFile = ItemsPluginOf(a_req.project);
		bool       newItems = false;
		{
			std::vector<std::string> look;
			for (const auto& [id, text] : along) {
				look.push_back(FormUtils::ToLower(text));
			}
			for (const auto& p : set.items) {
				look.push_back(FormUtils::ToLower(p.baseSpec));
			}
			const auto       mark = "~" + FormUtils::ToLower(Items::kPlaceholderName);
			while (!look.empty()) {
				const auto text = std::move(look.back());
				look.pop_back();
				for (auto at = text.find(mark); at != std::string::npos; at = text.find(mark, at + 1)) {
					newItems = true;
					const auto from = text.rfind("0x", at);
					if (from == std::string::npos) {
						continue;
					}
					const auto spec = text.substr(from, at - from + mark.size());
					std::vector<std::string> ids{ std::format("clone|base|{}", spec) };
					std::ranges::copy_if(Items::ItemForge::GetSingleton()->SavedRules(), std::back_inserter(ids),
						[&](const std::string& id) { return id.starts_with(std::format("item|base|{}#", spec)); });
					for (const auto& id : ids) {
						if (along.contains(id)) {
							continue;
						}
						if (const auto r = ProjectRules::Read(id); r) {
							along[id] = r->dump();
							look.push_back(FormUtils::ToLower(along[id]));
							logger::info("[Projects] {} goes along: something in '{}' needs it.", id, a_req.project);
						}
					}
				}
			}
		}
		std::map<std::string, nlohmann::json> byId;  // what was changed in the mod's own items wins over the older rule
		for (const auto& [id, text] : along) {
			auto rule = nlohmann::json::parse(text);
			if (const auto placed = ProjectRules::PlacedOf(id); !placed.empty()) {
				const auto p = std::ranges::find(set.items, placed, [](const Placement& i) { return FormUtils::ToLower(i.id); });
				if (p == set.items.end()) {
					continue;
				}
				rule = ProjectRules::WithKey(std::move(rule), FormUtils::ToLower(std::format("0x{:x}~{}", p->eslID, file)));
			}
			if (ProjectRules::AboutNewItem(text)) {
				rule = ProjectRules::ForPlugin(rule, itemsFile);
				byId.try_emplace(ProjectRules::IdOf(rule), rule);
			} else {
				byId.insert_or_assign(ProjectRules::IdOf(rule), rule);
			}
		}
		std::vector<nlohmann::json> list;
		for (auto& [id, rule] : byId) {
			list.push_back(std::move(rule));
		}
		if (newItems) {
			if (auto err = Items::ItemForge::WriteEmptyPlugin(dir / itemsFile); !err.empty()) {
				return err;
			}
		}
		if (hasPlugin) {
			Esl::Job   job;
			if (auto err = BuildJob(a_req.project, set, job); !err.empty()) {
				return err;
			}
			if (newItems) {
				const auto own = [&](std::string& a_file) {
					if (FormUtils::IEquals(a_file, Items::kPlaceholderName)) {
						a_file = itemsFile;
					}
				};
				std::ranges::for_each(job.loadOrder, own);
				for (auto& c : job.cells) {
					for (auto& r : c.refs) {
						own(r.base.file);
					}
				}
			}
			job.outPath = plugin;
			inUse = IsPluginLoaded(file) && SamePath(shown, plugin);
			if (inUse) {
				job.outPath += Esl::kPendingExt;
			}
			if (auto err = Esl::Write(job, &report); !err.empty()) {
				if (newFolder) {
					std::filesystem::remove(dir, ec);
				}
				return err;
			}

		}
		if (auto err = ProjectRules::Write(dir, a_req.project, list, models); !err.empty()) {
			return err;
		}
		if (hasPlugin) {
			// A plugin an earlier save wrote somewhere else hides the mod's (Overwrite wins over every mod). Looked for by
			// real paths: Data does not show a file made in this session.
			const auto olds = OldPlugins(a_req.project, plugin);
			for (const auto& old : olds) {
				auto waiting = old;
				waiting += Esl::kPendingExt;
				if (Esl::WrittenByKrypton(waiting)) {
					std::filesystem::remove(waiting, ec);
				}
				if (!SamePath(old, shown)) {  // the game does not know it
					auto aside = old;
					aside += L".moved";
					for (int n = 2; std::filesystem::exists(aside, ec) && n < 100; ++n) {
						aside = old;
						aside += std::format(L".moved{}", n);
					}
					std::filesystem::rename(old, aside, ec);
					if (!ec) {
						logger::info("[Projects] {} is put aside: the plugin is in the mod now.", FormUtils::PathToUtf8(old));
						continue;
					}
				}
				// The game holds it open: put aside at the next start, if the mod's plugin is there then.
				std::ofstream(Folder() / (a_req.project + kDeleteMark), std::ios::binary | std::ios::trunc)
					<< FormUtils::PathToUtf8(old) << '\n' << FormUtils::PathToUtf8(plugin);
				logger::info("[Projects] {} is put aside at the next game start: the plugin is in the mod now.", FormUtils::PathToUtf8(old));
			}
		}

		keepKind.armed = false;
		set.kind = SetKind::Json;
		set.plugin = hasPlugin ? file : std::string{};
		set.rules = rules;
		set.mod = Core::DataPlace::ModsDir().empty() ? std::string{ "Data" } : a_req.mod;
		set.modStale = false;
		if (set.mod != sets_.at(a_req.project).mod) {
			set.lives = false;  // another mod, not seen loaded yet
		}
		std::erase_if(set.edits, [&](const WorldEdit& e) { return std::ranges::contains(waiting, e.refSpec, &WorldEdit::refSpec); });
		set.heldEdits = waiting;  // here they go on waiting until the mod is in use
		if (!WriteSetFile(a_req.project, set)) {
			return kNoWrite;
		}
		{
			std::scoped_lock lk(mutex_);
			for (auto& p : items_) {
				if (const auto s = std::ranges::find(set.items, p.id, &Placement::id); s != set.items.end()) {
					p.eslID = s->eslID;
				}
			}
			sets_[a_req.project] = set;
			exportedNow_.insert(a_req.project);
		}
		WriteState();
		logger::info("[Projects] '{}' exported: {} object(s), {} change(s) of existing objects, {} rule(s), {} model(s) -> {}.", a_req.project, set.items.size(),
			set.edits.size(), rules.size(), models, FormUtils::PathToUtf8(dir));

		if (inUse || report.deferred) {
			a_note = UI::Tr("The game has this plugin open: the new version is put in place at the next game start.");
		} else if (IsPluginLoaded(file) && SamePath(shown, plugin)) {
			a_note = UI::Tr("Restart the game to load the new version.");
		} else if (!hasPlugin) {
			a_note = Core::DataPlace::ModsDir().empty() ? std::string(UI::Tr("Restart the game to load the new version.")) :
			                                              UI::TrF("In Mod Organizer: refresh the list (F5), switch the mod \"{}\" on and restart the game.", a_req.mod);
		} else if (Core::DataPlace::ModsDir().empty()) {
			a_note = UI::TrF("Enable {} in your mod manager and put it at the end of the load order.", file);
		} else {
			a_note = UI::TrF("In Mod Organizer: refresh the list (F5), switch the mod \"{}\" on, put {} at the end of the plugin list and restart the game. "
			                 "Until then Krypton shows the objects itself.", a_req.mod, file);
		}
		if (newItems && !IsPluginLoaded(itemsFile)) {
			a_note += "\n" + UI::TrF("New items: switch {} on as well, they live in it. After the restart they are items of the mod; the ones you carry already stay as they are.", itemsFile);
		}
		return {};
	}

	std::string PlacementStore::PlaceName(const Placement& a_p)
	{
		static std::mutex                                   s_lock;
		static std::unordered_map<std::string, std::string> s_names;
		const auto x = static_cast<std::int32_t>(std::floor(a_p.pos.x / kCellSize)), y = static_cast<std::int32_t>(std::floor(a_p.pos.y / kCellSize));
		const auto key = a_p.IsInterior() ? a_p.cellSpec : std::format("{}|{}|{}", a_p.worldSpec, x, y);
		const auto bare = a_p.IsInterior() ? a_p.cellSpec : a_p.worldSpec;
		{
			std::scoped_lock lk(s_lock);
			if (const auto it = s_names.find(key); it != s_names.end()) {
				return it->second;
			}
			s_names[key] = bare;
		}
		Core::QueueMainTask([key, bare, x, y, cellID = a_p.cellID, worldID = a_p.worldID]() {
			const auto nameOf = [](const RE::TESForm* a_form) {
				const char* n = a_form ? a_form->GetName() : nullptr;
				return n && *n ? std::string{ n } : FormUtils::GetEditorID(a_form);
			};
			std::string name;
			if (cellID != 0) {
				name = nameOf(RE::TESForm::LookupByID(cellID));
			} else if (auto* world = RE::TESForm::LookupByID<RE::TESWorldSpace>(worldID); world) {
				name = nameOf(world);
				const auto it = world->cellMap.find(RE::CellID(static_cast<std::int16_t>(y), static_cast<std::int16_t>(x)));
				const auto cell = it != world->cellMap.end() ? nameOf(it->second) : std::string{};
				name += cell.empty() ? std::format(" ({}, {})", x, y) : ": " + cell;
			}
			std::scoped_lock lk(s_lock);
			s_names[key] = name.empty() ? bare : name;
		});
		return bare;
	}
}
