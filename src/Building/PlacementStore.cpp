#include "Building/PlacementStore.h"
#include "Building/ProjectRules.h"
#include "Core/DataPlace.h"
#include "History/EditHistory.h"
#include "Runtime/EffectCommon.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

#include <nlohmann/json.hpp>

// Data side of the placement store: the co-save record, add / remove / move with undo, and saving
// or reverting the unsaved edits. Files: PlacementFiles.cpp; the ESL: PlacementSave.cpp; creating
// and syncing references: PlacementSpawner.cpp.

namespace Krypton::Building
{
	namespace
	{
		constexpr std::uint32_t kRecordType = 'PLAC';
		constexpr std::uint32_t kRecordVersion = 1;
		// Places of these references and the ones still to be destroyed. A record of its own: a version of
		// Krypton that does not know it skips it and still reads the first one.
		constexpr std::uint32_t kSpotsType = 'PLSP';
		constexpr std::uint32_t kSpotsVersion = 1;

		void WriteText(SKSE::SerializationInterface* a_intfc, const std::string& a_text)
		{
			const auto len = static_cast<std::uint16_t>(std::min<std::size_t>(a_text.size(), 0xFFFF));
			a_intfc->WriteRecordData(len);
			a_intfc->WriteRecordData(a_text.data(), len);
		}

		std::string ReadText(SKSE::SerializationInterface* a_intfc)
		{
			std::uint16_t len = 0;
			a_intfc->ReadRecordData(len);
			std::string text(len, '\0');
			a_intfc->ReadRecordData(text.data(), len);
			return text;
		}

		// 0: none, or its plugin is not loaded any more.
		RE::FormID ReadForm(SKSE::SerializationInterface* a_intfc)
		{
			RE::FormID id = 0, now = 0;
			a_intfc->ReadRecordData(id);
			return id != 0 && a_intfc->ResolveFormID(id, now) ? now : 0;
		}
		constexpr std::size_t   kRecentMax = 9;
		constexpr std::uint32_t kEslLastID = 0xFFF;

		std::string NewId()
		{
			static std::atomic<std::uint32_t> counter{ 0 };
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
			return std::format("p{:x}{:03x}", static_cast<std::uint64_t>(ms), counter.fetch_add(1) & 0xFFF);
		}

		bool SameLocation(const Placement& a_l, const Placement& a_r)
		{
			return a_l.worldSpec == a_r.worldSpec && a_l.cellSpec == a_r.cellSpec;
		}
	}

	bool Placement::SamePose(const Placement& a_o) const
	{
		const auto close = [](float a, float b, float eps) { return std::abs(a - b) <= eps; };
		return SameLocation(*this, a_o) && baseSpec == a_o.baseSpec && pos.GetDistance(a_o.pos) <= 0.01f && close(rotDeg.x, a_o.rotDeg.x, 0.001f) &&
		       close(rotDeg.y, a_o.rotDeg.y, 0.001f) && close(rotDeg.z, a_o.rotDeg.z, 0.001f) && close(scale, a_o.scale, 1e-4f);
	}

	PlacementStore* PlacementStore::GetSingleton()
	{
		static PlacementStore instance;
		return &instance;
	}

	void PlacementStore::ResolveLocked(Placement& a_p) const
	{
		a_p.baseID = FormUtils::ResolveFormSpec(a_p.baseSpec);
		a_p.worldID = a_p.worldSpec.empty() ? 0 : FormUtils::ResolveFormSpec(a_p.worldSpec);
		a_p.cellID = a_p.cellSpec.empty() ? 0 : FormUtils::ResolveFormSpec(a_p.cellSpec);
	}

	std::vector<Placement> PlacementStore::SavedItemsLocked() const
	{
		std::vector<Placement> out;
		for (const auto& [name, set] : sets_) {
			out.insert(out.end(), set.items.begin(), set.items.end());
		}
		for (const auto& p : items_) {
			if (broken_.contains(p.set)) {
				out.push_back(p);  // its file cannot be read: this is the only copy
			}
		}
		return out;
	}

	bool PlacementStore::DirtyLocked() const
	{
		std::size_t saved = 0;
		for (const auto& [name, set] : sets_) {
			saved += set.items.size();
		}
		if (saved != items_.size()) {
			return true;
		}
		for (const auto& p : items_) {
			const auto it = sets_.find(p.set);
			if (p.set.empty() || it == sets_.end()) {
				return true;
			}
			const auto& list = it->second.items;
			const auto  s = std::ranges::find(list, p.id, &Placement::id);
			if (s == list.end() || !s->SamePose(p)) {
				return true;
			}
		}
		return false;
	}

	void PlacementStore::AfterEdit() const
	{
		WriteState();
	}

	// ---- co-save ----

	void PlacementStore::OnSave(SKSE::SerializationInterface* a_intfc)
	{
		std::vector<std::pair<std::string, RE::FormID>> rows;
		{
			std::scoped_lock lk(mutex_);
			rows.assign(refOf_.begin(), refOf_.end());
		}
		if (!a_intfc->OpenRecord(kRecordType, kRecordVersion)) {
			return;
		}
		const auto count = static_cast<std::uint32_t>(rows.size());
		a_intfc->WriteRecordData(count);
		for (const auto& [id, ref] : rows) {
			const auto len = static_cast<std::uint16_t>(std::min<std::size_t>(id.size(), 0xFFFF));
			a_intfc->WriteRecordData(len);
			a_intfc->WriteRecordData(id.data(), len);
			a_intfc->WriteRecordData(ref);
		}

		std::vector<Leftover> spots;  // ref 0: only the place of a reference written above
		{
			std::scoped_lock lk(mutex_);
			for (const auto& [id, ref] : rows) {
				if (const auto it = spots_.find(id); it != spots_.end()) {
					spots.push_back({ id, 0, it->second });
				}
			}
			spots.insert(spots.end(), leftovers_.begin(), leftovers_.end());
		}
		if (!a_intfc->OpenRecord(kSpotsType, kSpotsVersion)) {
			return;
		}
		a_intfc->WriteRecordData(static_cast<std::uint32_t>(spots.size()));
		for (const auto& s : spots) {
			WriteText(a_intfc, s.id);
			a_intfc->WriteRecordData(s.ref);
			a_intfc->WriteRecordData(s.spot.base);
			a_intfc->WriteRecordData(s.spot.cell);
			a_intfc->WriteRecordData(s.spot.world);
			a_intfc->WriteRecordData(s.spot.x);
			a_intfc->WriteRecordData(s.spot.y);
		}
	}

	void PlacementStore::OnLoadSpots(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version)
	{
		if (a_version != kSpotsVersion) {
			return;
		}
		std::uint32_t count = 0;
		a_intfc->ReadRecordData(count);
		std::scoped_lock lk(mutex_);
		for (std::uint32_t i = 0; i < count; ++i) {
			Leftover      l{ .id = ReadText(a_intfc) };
			RE::FormID    raw = 0;
			a_intfc->ReadRecordData(raw);
			if (raw != 0 && !a_intfc->ResolveFormID(raw, l.ref)) {
				l.ref = 0;
			}
			l.spot.base = ReadForm(a_intfc);
			l.spot.cell = ReadForm(a_intfc);
			l.spot.world = ReadForm(a_intfc);
			if (!a_intfc->ReadRecordData(l.spot.x) || !a_intfc->ReadRecordData(l.spot.y)) {
				break;  // cut short
			}
			if (l.spot.base == 0 || (l.spot.cell == 0 && l.spot.world == 0)) {
				continue;
			}
			if (raw == 0) {
				spots_[l.id] = l.spot;
			} else if (l.ref != 0) {
				leftovers_.push_back(std::move(l));
			}
		}
		if (!leftovers_.empty()) {
			logger::info("[Placements] Co-save: {} reference(s) still to be removed when their place is loaded.", leftovers_.size());
		}
	}

	void PlacementStore::OnLoad(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version, std::uint32_t)
	{
		if (a_version != kRecordVersion) {
			return;
		}
		std::uint32_t count = 0;
		a_intfc->ReadRecordData(count);
		std::unordered_map<std::string, RE::FormID> map;
		for (std::uint32_t i = 0; i < count; ++i) {
			std::uint16_t len = 0;
			a_intfc->ReadRecordData(len);
			std::string id(len, '\0');
			a_intfc->ReadRecordData(id.data(), len);
			RE::FormID ref = 0;
			a_intfc->ReadRecordData(ref);
			RE::FormID resolved = 0;
			if (a_intfc->ResolveFormID(ref, resolved) && resolved != 0) {
				map[id] = resolved;
			}
		}
		std::scoped_lock lk(mutex_);
		refOf_ = std::move(map);
		for (const auto& p : items_) {  // for a save of an earlier version; 'PLSP' follows and is more exact
			if (refOf_.contains(p.id) && p.baseID != 0) {
				spots_[p.id] = { p.baseID, p.IsInterior() ? p.cellID : 0, p.IsInterior() ? 0 : p.worldID, p.pos.x, p.pos.y };
			}
		}
		logger::info("[Placements] Co-save: {} placed reference(s) known.", refOf_.size());
	}

	void PlacementStore::OnRevert()
	{
		std::scoped_lock lk(mutex_);
		refOf_.clear();
		spots_.clear();
		leftovers_.clear();
		suspended_.store(false);
	}

	// ---- queries ----

	std::optional<std::string> PlacementStore::FindByRef(RE::FormID a_refID) const
	{
		if (a_refID == 0) {
			return std::nullopt;
		}
		std::scoped_lock lk(mutex_);
		for (const auto& [id, ref] : refOf_) {
			if (ref == a_refID) {
				return id;
			}
		}
		return std::nullopt;
	}

	std::optional<Placement> PlacementStore::Get(const std::string& a_id) const
	{
		std::scoped_lock lk(mutex_);
		const auto       it = std::ranges::find(items_, a_id, &Placement::id);
		return it != items_.end() ? std::optional{ *it } : std::nullopt;
	}

	std::vector<PlacedRow> PlacementStore::Rows() const
	{
		std::scoped_lock       lk(mutex_);
		std::vector<PlacedRow> out;
		out.reserve(items_.size());
		for (const auto& p : items_) {
			const auto it = refOf_.find(p.id);
			PlacedRow  row{ p, it != refOf_.end() ? it->second : 0 };
			if (const auto s = sets_.find(p.set); s != sets_.end()) {
				const auto saved = std::ranges::find(s->second.items, p.id, &Placement::id);
				row.changed = saved == s->second.items.end() || !saved->SamePose(p);
				row.off = AwayLocked(p.set);
			}
			out.push_back(std::move(row));
		}
		return out;
	}

	std::vector<SetInfo> PlacementStore::Sets() const
	{
		std::scoped_lock     lk(mutex_);
		std::vector<SetInfo> out;
		for (const auto& [name, set] : sets_) {
			const auto active = ActivePlugins(name);
			std::size_t rules = std::ranges::count_if(ruleOwner_, [&](const auto& kv) { return kv.second == name; });
			rules += std::ranges::count_if(placedRules_, [&](const std::string& id) { return !set.rules.contains(id) && SetOfLocked(ProjectRules::PlacedOf(id)) == name; });
			if (!set.lives && !set.off) {
				rules += std::ranges::count_if(set.rules, [&](const auto& kv) { return placedRules_.contains(kv.first); });
			}
			if (set.lives || set.off) {
				rules += std::ranges::count_if(set.rules, [&](const auto& kv) {
					const auto o = ruleOwner_.find(kv.first);
					return o == ruleOwner_.end() || o->second != name;
				});
			}
			out.push_back({ name, set.kind, set.items.size(), std::ranges::contains(active, PluginFileOf(name)),
				std::ranges::contains(active, LegacyPluginOf(name)), set.nextID, set.edits.size() + set.loose.size() + set.heldEdits.size(), rules + set.heldRules.size(), set.off, set.mod, set.modStale, set.lives, set.lives && !ModOnLocked(name) });
		}
		return out;
	}

	std::string PlacementStore::LastSaveNote() const
	{
		std::scoped_lock lk(mutex_);
		return lastSaveNote_;
	}

	std::vector<std::string> PlacementStore::LastSaveFiles() const
	{
		std::scoped_lock lk(mutex_);
		return lastSaveFiles_;
	}

	std::size_t PlacementStore::Count() const
	{
		std::scoped_lock lk(mutex_);
		return items_.size();
	}

	PendingInfo PlacementStore::Pending() const
	{
		std::scoped_lock lk(mutex_);
		PendingInfo      out;
		std::set<std::string> touched;
		std::unordered_set<std::string> present;
		for (const auto& p : items_) {
			present.insert(p.id);
			if (broken_.contains(p.set)) {
				continue;  // cannot be saved until its file is repaired
			}
			const auto s = sets_.find(p.set);
			if (p.set.empty() || s == sets_.end()) {
				++out.added;
				const auto key = FormUtils::ToLower(p.id);
				out.newRules += std::ranges::count_if(placedRules_, [&](const std::string& id) { return ProjectRules::PlacedOf(id) == key; });
				continue;
			}
			const auto saved = std::ranges::find(s->second.items, p.id, &Placement::id);
			if (saved == s->second.items.end()) {
				++out.added;
			} else if (!saved->SamePose(p)) {
				++out.moved;
				++out.bySet[p.set].moved;
				touched.insert(p.set);
			}
		}
		for (const auto& [name, set] : sets_) {
			for (const auto& p : set.items) {
				if (!present.contains(p.id)) {
					++out.removed;
					++out.bySet[name].removed;
					touched.insert(name);
				}
			}
		}
		out.edits = claims_.size();
		for (const auto& [spec, project] : claims_) {
			++out.bySet[project].edits;
		}
		out.touchedSets.assign(touched.begin(), touched.end());
		return out;
	}

	std::vector<RE::FormID> PlacementStore::Recent() const
	{
		std::scoped_lock lk(mutex_);
		return recent_;
	}

	void PlacementStore::PushRecent(RE::FormID a_base)
	{
		std::scoped_lock lk(mutex_);
		std::erase(recent_, a_base);
		recent_.insert(recent_.begin(), a_base);
		if (recent_.size() > kRecentMax) {
			recent_.resize(kRecentMax);
		}
	}

	// ---- edits ----

	std::string PlacementStore::Add(Placement a_p, bool a_recordUndo)
	{
		if (a_p.id.empty()) {
			a_p.id = NewId();
		}
		{
			std::scoped_lock lk(mutex_);
			ResolveLocked(a_p);
			std::erase_if(items_, [&](const Placement& p) { return p.id == a_p.id; });
			items_.push_back(a_p);
		}
		// Written before the reference is created, so a crash while creating it leaves a trace.
		logger::info("[Placements] Placing {} '{}' ({}).", a_p.id, a_p.label, a_p.baseSpec);
		PushRecent(a_p.baseID);
		suspended_.store(false);
		AfterEdit();
		if (auto* cell = FindLoadedCell(a_p); cell) {
			SyncOne(a_p, cell);
			if (!suspended_.load() && !LiveRef(a_p.id, a_p.baseID) && PluginRefs(a_p).empty()) {
				logger::error("[Placements] The game did not create a reference for {} '{}'.", a_p.id, a_p.label);
			}
		} else {
			logger::warn("[Placements] {} '{}': its cell is not loaded, the object appears when it is.", a_p.id, a_p.label);
		}
		if (a_recordUndo) {
			History::EditStep step;
			step.label = std::format("Placed object: {}", a_p.label);
			step.undo = Guard([id = a_p.id, label = a_p.label]() {
				GetSingleton()->Remove(id, false);
				return std::format("Removed placed object: {}", label);
			});
			step.redo = Guard([p = a_p]() {
				GetSingleton()->Add(p, false);
				return std::format("Placed object: {}", p.label);
			});
			History::EditHistory::GetSingleton()->Push(std::move(step));
		}
		logger::info("[Placements] Placed {} '{}' at ({:.0f}, {:.0f}, {:.0f}).", a_p.id, a_p.label, a_p.pos.x, a_p.pos.y, a_p.pos.z);
		return a_p.id;
	}

	bool PlacementStore::Remove(const std::string& a_id, bool a_recordUndo)
	{
		std::optional<Placement> removed;
		RE::FormID               ref = 0;
		{
			std::scoped_lock lk(mutex_);
			if (const auto it = std::ranges::find(items_, a_id, &Placement::id); it != items_.end()) {
				removed = *it;
				items_.erase(it);
			}
			if (const auto it = refOf_.find(a_id); it != refOf_.end()) {
				ref = it->second;
				refOf_.erase(it);
			}
		}
		if (!removed) {
			return false;
		}
		logger::info("[Placements] Removing {} '{}' (ref {:08X}).", removed->id, removed->label, ref);
		DestroyRef(ref, true, a_id);
		AfterEdit();
		if (a_recordUndo) {
			History::EditStep step;
			step.label = std::format("Removed placed object: {}", removed->label);
			step.undo = Guard([p = *removed]() {
				GetSingleton()->Add(p, false);
				return std::format("Placed object: {}", p.label);
			});
			step.redo = Guard([id = removed->id, label = removed->label]() {
				GetSingleton()->Remove(id, false);
				return std::format("Removed placed object: {}", label);
			});
			History::EditHistory::GetSingleton()->Push(std::move(step));
		}
		return true;
	}

	bool PlacementStore::SetTransform(const std::string& a_id, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rotDeg, float a_scale,
		bool a_recordUndo)
	{
		std::optional<Placement> before;
		Placement                after;
		{
			std::scoped_lock lk(mutex_);
			if (const auto it = std::ranges::find(items_, a_id, &Placement::id); it != items_.end()) {
				before = *it;
				it->pos = a_pos;
				it->rotDeg = a_rotDeg;
				it->scale = a_scale;
				after = *it;
			}
		}
		if (!before) {
			return false;
		}
		if (a_recordUndo) {  // not the live steps of a drag
			logger::info("[Placements] Moved {} '{}' to ({:.0f}, {:.0f}, {:.0f}), scale {:.2f}.", a_id, after.label, a_pos.x, a_pos.y, a_pos.z, a_scale);
		}
		AfterEdit();
		if (auto* cell = FindLoadedCell(after); cell) {
			SyncOne(after, cell);
		}
		if (a_recordUndo) {
			History::EditStep step;
			step.label = std::format("Moved placed object: {}", after.label);
			step.undo = Guard([b = *before]() {
				GetSingleton()->SetTransform(b.id, b.pos, b.rotDeg, b.scale, false);
				return std::format("Moved placed object: {}", b.label);
			});
			step.redo = Guard([a = after]() {
				GetSingleton()->SetTransform(a.id, a.pos, a.rotDeg, a.scale, false);
				return std::format("Moved placed object: {}", a.label);
			});
			History::EditHistory::GetSingleton()->Push(std::move(step));
		}
		return true;
	}

	// ---- save / revert ----

	std::string PlacementStore::ValidateSetName(const SaveRequest& a_req) const
	{
		if (!Core::DataPlace::CanWrite()) {
			return Core::DataPlace::kOffText;
		}
		const auto& n = a_req.name;
		if (n.empty()) {
			return UI::TrN("Enter a name.");
		}
		if (n.size() > 48 || n.front() == '_' || n.front() == ' ' || n.back() == ' ' ||
			!std::ranges::all_of(n, [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-' || c == ' '; })) {
			return UI::TrN("Use up to 48 Latin letters, digits, spaces, - and _ (not at the start).");
		}
		std::scoped_lock lk(mutex_);
		if (std::ranges::any_of(broken_, [&](const std::string& b) { return FormUtils::IEquals(b, n); })) {
			return UI::TrN("The file of this name is damaged and cannot be read. Repair or remove it first; Krypton does not write over it.");
		}
		const auto       it = std::ranges::find_if(sets_, [&](const auto& a_kv) { return FormUtils::ToLower(a_kv.first) == FormUtils::ToLower(n); });
		if (!a_req.isNew) {
			return it == sets_.end() ? UI::TrN("This file does not exist.") : "";
		}
		if (it != sets_.end()) {
			return UI::TrN("A file with this name already exists. Pick it under Existing file.");
		}
		if (a_req.kind == SetKind::Esl) {
			std::error_code ec;
			for (const char* ext : { ".esl", ".esp", ".esm" }) {
				if (std::filesystem::exists(std::filesystem::path{ "Data" } / (n + ext), ec)) {
					return UI::TrN("A plugin with this name is already in Data.");
				}
			}
		}
		return {};
	}

	std::string PlacementStore::Save(const SaveRequest& a_req)
	{
		const auto pending = Pending();
		std::string touched;
		for (const auto& n : pending.touchedSets) {
			touched += (touched.empty() ? "" : ", ") + n;
		}
		logger::info("[Placements] Save requested: target '{}' ({}, {} file), changes of existing objects: {}. Unsaved: {} new, {} moved, {} removed{}{}.",
			a_req.name, a_req.kind == SetKind::Esl ? "ESL" : "JSON", a_req.isNew ? "new" : "existing", a_req.worldEdits ? "yes" : "no",
			pending.added, pending.moved, pending.removed, touched.empty() ? "" : "; sets touched: ", touched);
		{
			std::scoped_lock lk(mutex_);
			lastSaveFiles_.clear();
		}
		const auto t0 = std::chrono::steady_clock::now();
		auto       err = SaveImpl(a_req);
		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
		if (err.empty()) {
			logger::info("[Placements] Save finished in {} ms.{}", ms, LastSaveNote().empty() ? std::string{} : " Note: " + LastSaveNote());
		} else {
			logger::error("[Placements] Save FAILED after {} ms: {}", ms, err);
		}
		return err;
	}

	std::string PlacementStore::SaveImpl(const SaveRequest& a_req)
	{
		if (auto err = ValidateSetName(a_req); !err.empty()) {
			return err;
		}
		std::map<std::string, SetData> sets;
		std::vector<Placement>         items;
		std::set<std::string>          broken;
		std::map<std::string, std::string> claims;
		std::string                    target = a_req.name;
		{
			std::scoped_lock lk(mutex_);
			claims = claims_;
			broken = broken_;
			sets = sets_;
			items = items_;
		}
		if (a_req.isNew) {
			sets[target] = SetData{ .kind = a_req.kind };
		} else {
			// The existing name with its stored case.
			for (const auto& [name, set] : sets) {
				if (FormUtils::ToLower(name) == FormUtils::ToLower(target)) {
					target = name;
				}
			}
		}

		// New objects go to the target; each object then lands in its set's new list.
		std::map<std::string, std::vector<Placement>> lists;
		const bool alone = a_req.only || !a_req.others;  // no other set is written
		const auto leftOut = [&](const Placement& a_p) {  // see SaveRequest::only
			if (broken.contains(a_p.set)) {
				return true;  // stays with its unreadable file
			}
			const bool fresh = a_p.set.empty() || !sets.contains(a_p.set);
			return fresh ? a_req.only && !a_req.only->contains(a_p.id) : alone && a_p.set != target;
		};
		for (auto& p : items) {
			if (leftOut(p)) {
				continue;
			}
			if (p.set.empty() || !sets.contains(p.set)) {
				p.set = target;
				p.eslID = 0;
			}
			auto& set = sets[p.set];
			if (set.kind == SetKind::Esl && p.eslID == 0) {
				if (set.nextID > kEslLastID) {
					return UI::TrN("The plugin is full: a light plugin holds at most 2048 objects. Save the rest to another file.");
				}
				p.eslID = set.nextID++;
			}
			lists[p.set].push_back(p);
		}

		// Changes of existing objects.
		std::string note;
		if (const auto kept = std::ranges::count_if(items, [&](const Placement& p) { return broken.contains(p.set); }); kept > 0) {
			note = UI::TrF("{} object(s) were left out: the file of their set is damaged.", kept);
		}
		std::vector<std::string> otherSets;
		const auto editsBefore = sets[target].edits;
		if (!a_req.only || a_req.worldEdits) {
			std::size_t skipped = 0;
			otherSets = GatherEdits(sets, target, a_req, claims, skipped);
			if (skipped) {
				note += (note.empty() ? "" : "\n") + UI::TrF("{} changed object(s) were left out: their cell is not loaded and they were never saved before. Visit them and "
				                                             "save again.", skipped);
			}
		}

		// Sets whose content changed.
		std::vector<std::string> changed;
		for (auto& [name, set] : sets) {
			if (alone && name != target) {
				continue;
			}
			auto& now = lists[name];
			bool  same = now.size() == set.items.size();
			for (std::size_t i = 0; same && i < now.size(); ++i) {
				same = now[i].id == set.items[i].id && now[i].SamePose(set.items[i]) && now[i].eslID == set.items[i].eslID;
			}
			set.items = std::move(now);
			const bool otherEdits = std::ranges::contains(otherSets, name) || (name == target && !WorldEdits::Same(editsBefore, set.edits));
			set.modStale |= !set.mod.empty() && (!same || otherEdits);
			if (!same || name == target || std::ranges::contains(otherSets, name)) {
				changed.push_back(name);
			}
		}

		// Plugins first. A failure later on names the files already written; the edits stay unsaved and get
		// the same ids again, so saving once more completes the set.
		std::vector<std::string> written;
		const auto wrote = [&](std::string a_file) {
			written.push_back(std::move(a_file));
			std::scoped_lock lk(mutex_);
			lastSaveFiles_ = written;
		};
		const auto failed = [&](const std::string& a_err, const std::string& a_file) {
			if (written.empty()) {
				return a_err;
			}
			std::string list;
			for (const auto& w : written) {
				list += (list.empty() ? "" : ", ") + w;
			}
			return UI::TrF("{} Not written: {}. Already written: {}. The edits are still unsaved: save again to finish.", UI::Tr(a_err.c_str()), a_file, list);
		};
		for (const auto& name : changed) {
			if (auto& set = sets[name]; set.kind == SetKind::Esl) {
				WorldEdits::AvoidOwnSource(set.edits, name);
				if (auto err = WriteEsl(name, set, note); !err.empty()) {
					return failed(err, PluginFileOf(name));
				}
				wrote(PluginFileOf(name));
				set.plugin = PluginFileOf(name);
			}
		}
		for (const auto& name : changed) {
			if (!WriteSetFile(name, sets[name])) {
				return failed(UI::TrN("Could not write the file. See Krypton.log."), name + ".json");
			}
			wrote(name + ".json");
		}
		{
			std::scoped_lock lk(mutex_);
			for (auto& [name, set] : sets) {
				logger::info("[Placements]   set '{}' ({}): {} object(s){}.", name, set.kind == SetKind::Esl ? "ESL" : "JSON", set.items.size(),
					set.edits.empty() ? std::string{} : std::format(", {} change(s) of existing objects", set.edits.size()));
				for (auto& p : set.items) {
					ResolveLocked(p);
				}
			}
			for (auto& p : items) {
				ResolveLocked(p);
			}
			std::erase_if(claims_, [&](const auto& kv) {
				if (std::ranges::contains(changed, kv.second) && !a_req.only) {
					return true;
				}
				return !sets[target].off && std::ranges::any_of(sets[target].edits, [&](const WorldEdit& e) { return Runtime::NormalizeSpecKey(e.refSpec) == kv.first; });
			});
			sets_ = std::move(sets);
			items_ = std::move(items);
			if (!a_req.only) {
				current_ = target;
			}
			lastSaveNote_ = std::move(note);
		}
		if (!WriteState()) {
			std::scoped_lock lk(mutex_);
			lastSaveNote_ += (lastSaveNote_.empty() ? "" : "\n") +
			                 std::string(UI::Tr("The set is saved, but the list of unsaved edits could not be written. The saved files win at the next start; edits not saved to a set may be lost."));
		}
		DropOrphanRules();
		{
			std::unique_lock lk(mutex_);
			const bool       off = sets_.at(target).off;
			lk.unlock();
			if (off) {
				SyncLoaded();  // the objects just saved into a project that is switched off
			}
		}
		logger::info("[Placements] Saved {} file(s): {}.", changed.size(), [&] {
			std::string s;
			for (const auto& n : changed) {
				s += (s.empty() ? "" : ", ") + n;
			}
			return s;
		}());
		return {};
	}

	std::map<std::string, std::string> PlacementStore::EditOwners(const std::map<std::string, SetData>& a_sets, const std::string& a_target)
	{
		std::set<std::string> mine;
		if (const auto it = a_sets.find(a_target); it != a_sets.end()) {
			for (const auto& e : it->second.edits) {
				mine.insert(Runtime::NormalizeSpecKey(e.refSpec));  // held twice by an earlier version: the target keeps it
			}
		}
		std::map<std::string, std::string> out;
		for (const auto& [name, set] : a_sets) {
			if (name == a_target || IsDark(name, set)) {
				continue;  // one that is switched off (a copy), or whose mod is off, claims nothing
			}
			for (const auto& e : set.edits) {
				if (const auto key = Runtime::NormalizeSpecKey(e.refSpec); !mine.contains(key)) {
					out.try_emplace(key, name);
				}
			}
		}
		return out;
	}

	std::vector<std::string> PlacementStore::GatherEdits(std::map<std::string, SetData>& a_sets, const std::string& a_target, const SaveRequest& a_req,
		const std::map<std::string, std::string>& a_claims, std::size_t& a_skipped)
	{
		const auto owners = EditOwners(a_sets, a_target);
		auto&      target = a_sets[a_target];
		std::set<std::string> mine;
		for (const auto& e : target.edits) {
			mine.insert(Runtime::NormalizeSpecKey(e.refSpec));
		}
		// Changes of a project that lives in its mod are in no rule file any more: the project's own list is the only one.
		const auto keepHanded = [](SetData& a_set, std::vector<WorldEdit> a_before) {
			if (!a_set.lives) {
				return;
			}
			for (auto& e : a_before) {
				const auto key = Runtime::NormalizeSpecKey(e.refSpec);
				if (std::ranges::none_of(a_set.edits, [&](const WorldEdit& n) { return Runtime::NormalizeSpecKey(n.refSpec) == key; })) {
					a_set.edits.push_back(std::move(e));
				}
			}
			std::ranges::sort(a_set.edits, {}, [](const WorldEdit& e) { return Runtime::NormalizeSpecKey(e.refSpec); });
		};
		if (target.off) {
			return {};  // its list stays as it is, e.g. a copy made for an export
		}
		const auto targetBefore = target.edits;
		const bool unowned = a_req.unowned || (!a_req.only && a_req.worldEdits);
		target.edits = WorldEdits::Collect(target.edits, a_skipped, [&](const std::string& a_spec) {
			if (owners.contains(a_spec)) {
				return false;
			}
			if (mine.contains(a_spec) || a_req.onlyEdits.contains(a_spec)) {
				return true;
			}
			const auto claim = a_claims.find(a_spec);
			return claim != a_claims.end() ? claim->second == a_target : unowned;
		});
		keepHanded(target, targetBefore);
		if (a_req.only || !a_req.others) {
			return {};
		}
		// The others keep theirs, brought up to date.
		std::vector<std::string> changed;
		for (auto& [name, set] : a_sets) {
			const bool claims = std::ranges::any_of(a_claims, [&](const auto& kv) { return kv.second == name; });
			if (name == a_target || set.off || (set.edits.empty() && !claims)) {
				continue;
			}
			std::size_t ignored = 0;
			auto        now = WorldEdits::Collect(set.edits, ignored, [&](const std::string& a_spec) {
                const auto it = owners.find(a_spec);
                if (it != owners.end()) {
                    return it->second == name;
                }
                const auto claim = a_claims.find(a_spec);  // made for it and not saved yet
                return claim != a_claims.end() && claim->second == name;
			});
			const auto before = std::exchange(set.edits, std::move(now));
			keepHanded(set, before);
			WorldEdits::AvoidOwnSource(set.edits, name);
			if (!WorldEdits::Same(before, set.edits)) {
				changed.push_back(name);
			}
		}
		return changed;
	}

	std::function<std::string()> PlacementStore::Guard(std::function<std::string()> a_fn) const
	{
		return [fn = std::move(a_fn), at = revertCount_.load()]() -> std::string {
			if (GetSingleton()->revertCount_.load() != at) {
				return "Build edits were reverted since; nothing to do.";
			}
			return fn();
		};
	}

	void PlacementStore::Revert()
	{
		++revertCount_;
		{
			std::scoped_lock lk(mutex_);
			items_ = SavedItemsLocked();
		}
		WriteState();
		SyncLoaded();
		logger::info("[Placements] Unsaved edits reverted.");
	}
}
