#include "Building/PlacementStore.h"
#include "Core/MainTask.h"

// World side of the placement store: finds the cell an entry belongs to, creates its reference
// there, keeps an existing one in place, and removes references whose entry is gone.

namespace Krypton::Building
{
	namespace
	{
		constexpr float kCellSize = 4096.0f;

		RE::NiPoint3 ToRad(const RE::NiPoint3& a_deg)
		{
			return { RE::deg_to_rad(a_deg.x), RE::deg_to_rad(a_deg.y), RE::deg_to_rad(a_deg.z) };
		}

		bool CellMatches(const Placement& a_p, RE::TESObjectCELL* a_cell)
		{
			if (!a_cell) {
				return false;
			}
			if (a_p.IsInterior()) {
				return a_cell->IsInteriorCell() && a_cell->GetFormID() == a_p.cellID;
			}
			auto* world = a_cell->IsInteriorCell() ? nullptr : a_cell->GetRuntimeData().worldSpace;
			auto* coords = world ? a_cell->GetCoordinates() : nullptr;
			if (!coords || world->GetFormID() != a_p.worldID) {
				return false;
			}
			return coords->cellX == static_cast<std::int32_t>(std::floor(a_p.pos.x / kCellSize)) &&
			       coords->cellY == static_cast<std::int32_t>(std::floor(a_p.pos.y / kCellSize));
		}

		void MoveRef(RE::TESObjectREFR* a_ref, RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rotRad)
		{
			using MoveToFn = void(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*, const RE::NiPoint3&,
				const RE::NiPoint3&);
			static REL::Relocation<MoveToFn> moveTo{ RELOCATION_ID(56227, 56626) };
			const RE::ObjectRefHandle        none{};
			moveTo(a_ref, none, a_cell, a_cell->IsInteriorCell() ? nullptr : a_cell->GetRuntimeData().worldSpace, a_pos, a_rotRad);
		}

		bool NeedsMove(RE::TESObjectREFR* a_ref, const Placement& a_p)
		{
			const auto  pos = a_ref->GetPosition();
			const auto  ang = a_ref->GetAngle();
			const auto  rot = ToRad(a_p.rotDeg);
			const auto  dAng = [](float a, float b) { return std::abs(std::remainder(a - b, 2.0f * std::numbers::pi_v<float>)); };
			return pos.GetDistance(a_p.pos) > 0.5f || dAng(ang.x, rot.x) > 0.002f || dAng(ang.y, rot.y) > 0.002f || dAng(ang.z, rot.z) > 0.002f ||
			       std::abs(a_ref->GetScale() - a_p.scale) > 0.001f;
		}

		struct CellLoadSink final : RE::BSTEventSink<RE::TESCellFullyLoadedEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESCellFullyLoadedEvent* a_ev, RE::BSTEventSource<RE::TESCellFullyLoadedEvent>*) override
			{
				if (a_ev && a_ev->cell) {
					const auto cellID = a_ev->cell->GetFormID();
					Core::QueueMainTask([cellID]() {
						if (auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(cellID); cell && cell->IsAttached()) {
							PlacementStore::GetSingleton()->SyncCell(cell);
						}
					});
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	void PlacementStore::InstallCellEvents()
	{
		if (eventsInstalled_) {
			return;
		}
		if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton(); holder) {
			static CellLoadSink sink;
			holder->AddEventSink<RE::TESCellFullyLoadedEvent>(&sink);
			eventsInstalled_ = true;
		}
	}

	RE::TESObjectCELL* PlacementStore::FindLoadedCell(const Placement& a_p) const
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes || a_p.baseID == 0) {
			return nullptr;
		}
		RE::TESObjectCELL* found = nullptr;
		tes->ForEachCell([&](RE::TESObjectCELL* a_cell) {
			if (!found && a_cell->IsAttached() && CellMatches(a_p, a_cell)) {
				found = a_cell;
			}
		});
		return found;
	}

	RE::TESObjectREFR* PlacementStore::LiveRef(const std::string& a_id, RE::FormID a_baseID) const
	{
		RE::FormID refID = 0;
		{
			std::scoped_lock lk(mutex_);
			if (const auto it = refOf_.find(a_id); it != refOf_.end()) {
				refID = it->second;
			}
		}
		auto* ref = refID ? RE::TESForm::LookupByID<RE::TESObjectREFR>(refID) : nullptr;
		// Created ids are reused after a reference is deleted: check it is still ours.
		if (!ref || ref->IsDeleted() || !ref->GetBaseObject() || ref->GetBaseObject()->GetFormID() != a_baseID) {
			return nullptr;
		}
		return ref;
	}

	std::vector<std::string> PlacementStore::ActivePlugins(const std::string& a_set) const
	{
		std::vector<std::string> out;
		const auto               it = sets_.find(a_set);
		auto*                    dh = RE::TESDataHandler::GetSingleton();
		const bool damaged = broken_.contains(a_set);  // its kind is unknown: a plugin of its name tells
		if (!dh || (!damaged && (it == sets_.end() || (it->second.kind != SetKind::Esl && it->second.mod.empty())))) {
			return out;
		}
		for (auto& name : { PluginFileOf(a_set), LegacyPluginOf(a_set) }) {
			if (IsPluginLoaded(name)) {
				out.push_back(name);
			}
		}
		return out;
	}

	std::vector<RE::TESObjectREFR*> PlacementStore::PluginRefs(const Placement& a_p) const
	{
		std::vector<RE::TESObjectREFR*> out;
		if (a_p.eslID == 0 || a_p.set.empty()) {
			return out;
		}
		std::vector<std::string> plugins;
		{
			std::scoped_lock lk(mutex_);
			plugins = ActivePlugins(a_p.set);
		}
		for (const auto& name : plugins) {
			auto* ref = RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESObjectREFR>(a_p.eslID, name);
			// The plugin loaded this session may be older than the set (added after it was written).
			if (ref && !ref->IsDeleted() && ref->GetBaseObject() && ref->GetBaseObject()->GetFormID() == a_p.baseID) {
				out.push_back(ref);
			}
		}
		return out;
	}

	RE::FormID PlacementStore::Spawn(const Placement& a_p, RE::TESObjectCELL* a_cell)
	{
		auto* base = RE::TESForm::LookupByID<RE::TESBoundObject>(a_p.baseID);
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!base || !dh) {
			return 0;
		}
		auto* world = a_cell->IsInteriorCell() ? nullptr : a_cell->GetRuntimeData().worldSpace;
		const auto handle = dh->CreateReferenceAtLocation(base, a_p.pos, ToRad(a_p.rotDeg), a_cell, world, nullptr, nullptr, {}, false, true);
		auto       ref = handle.get();
		if (!ref) {
			logger::warn("[Placements] Could not create {} ('{}').", a_p.id, a_p.label);
			return 0;
		}
		if (std::abs(a_p.scale - 1.0f) > 0.001f) {
			ref->SetScale(a_p.scale);
		}
		return ref->GetFormID();
	}

	void PlacementStore::SyncOne(const Placement& a_p, RE::TESObjectCELL* a_cell)
	{
		if (a_p.baseID == 0) {
			return;
		}
		{
			RE::FormID gone = 0;
			bool       off = false;
			{
				std::scoped_lock lk(mutex_);
				if (AwayLocked(a_p.set)) {
					off = true;
					if (const auto it = refOf_.find(a_p.id); it != refOf_.end()) {
						gone = it->second;
						refOf_.erase(it);
					}
				}
			}
			if (off) {
				DestroyRef(gone, false, a_p.id);
				return;
			}
		}
		const auto standsHere = [&] {  // called under the lock
			spots_[a_p.id] = { a_p.baseID, a_p.IsInterior() ? a_p.cellID : 0, a_p.IsInterior() ? 0 : a_p.worldID, a_p.pos.x, a_p.pos.y };
		};
		// Objects of an active plugin come from it: drop a copy Krypton created before.
		if (const auto refs = PluginRefs(a_p); !refs.empty()) {
			auto* ref = refs.front();
			for (std::size_t i = 1; i < refs.size(); ++i) {
				if (!refs[i]->IsDisabled()) {
					logger::warn("[Placements] {} '{}' is in {} and in {}: {:08X} from the old .esl is hidden.", a_p.id, a_p.label,
						PluginFileOf(a_p.set), LegacyPluginOf(a_p.set), refs[i]->GetFormID());
					refs[i]->Disable();
				}
			}
			RE::FormID old = 0;
			bool       fresh = false;
			{
				std::scoped_lock lk(mutex_);
				auto&            slot = refOf_[a_p.id];
				if (slot != 0 && slot != ref->GetFormID()) {
					old = slot;
				}
				if (slot != ref->GetFormID()) {
					fresh = true;
				}
				slot = ref->GetFormID();
				standsHere();
			}
			if (fresh) {
				Freshen(a_p.id);
			}
			DestroyRef(old, false, a_p.id);
			if (ref->IsDisabled()) {
				ref->Enable(false);
			}
			if (NeedsMove(ref, a_p)) {
				if (std::abs(ref->GetScale() - a_p.scale) > 0.001f) {
					ref->SetScale(a_p.scale);
				}
				logger::info("[Placements] {} '{}' ({:08X}) is put back: {:.1f} units away.", a_p.id, a_p.label, ref->GetFormID(), ref->GetPosition().GetDistance(a_p.pos));
				MoveRef(ref, a_cell, a_p.pos, ToRad(a_p.rotDeg));
				ref->Update3DPosition(true);
				Freshen(a_p.id);
			}
			return;
		}
		if (suspended_.load()) {
			return;
		}
		if (auto* ref = LiveRef(a_p.id, a_p.baseID); ref) {
			{
				std::scoped_lock lk(mutex_);
				standsHere();
			}
			if (ref->IsDisabled()) {
				ref->Enable(false);
			}
			if (NeedsMove(ref, a_p)) {
				if (std::abs(ref->GetScale() - a_p.scale) > 0.001f) {
					ref->SetScale(a_p.scale);
				}
				logger::info("[Placements] {} '{}' ({:08X}) is put back: {:.1f} units away.", a_p.id, a_p.label, ref->GetFormID(), ref->GetPosition().GetDistance(a_p.pos));
				MoveRef(ref, a_cell, a_p.pos, ToRad(a_p.rotDeg));
				ref->Update3DPosition(true);
				Freshen(a_p.id);
			}
			return;
		}
		if (const auto refID = Spawn(a_p, a_cell); refID != 0) {
			{
				std::scoped_lock lk(mutex_);
				refOf_[a_p.id] = refID;
				standsHere();
			}
			Freshen(a_p.id);
		}
	}

	void PlacementStore::SyncCell(RE::TESObjectCELL* a_cell)
	{
		if (!a_cell || !ready_.load()) {
			return;
		}
		SweepLeftovers(a_cell);
		if (suspended_.load()) {
			return;
		}
		HideDropped(a_cell);
		std::vector<Placement> here;
		{
			std::scoped_lock lk(mutex_);
			for (const auto& p : items_) {
				if (CellMatches(p, a_cell)) {
					here.push_back(p);
				}
			}
		}
		for (const auto& p : here) {
			SyncOne(p, a_cell);
		}
	}

	void PlacementStore::HideDropped(RE::TESObjectCELL* a_cell)
	{
		std::vector<std::pair<std::string, std::uint32_t>> gone;  // plugin, object id
		{
			std::scoped_lock lk(mutex_);
			if (loadFailed_) {
				return;
			}
			for (const auto& [name, set] : sets_) {
				const auto plugins = ActivePlugins(name);
				if (plugins.empty()) {
					continue;
				}
				std::unordered_set<std::uint32_t> have;
				for (const auto& p : items_) {
					if (p.set == name) {
						have.insert(p.eslID);
					}
				}
				for (std::uint32_t id = 0x800; id < set.nextID; ++id) {
					if (!have.contains(id)) {
						for (const auto& f : plugins) {
							gone.emplace_back(f, id);
						}
					}
				}
			}
		}
		for (const auto& [file, id] : gone) {
			auto* ref = RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESObjectREFR>(id, file);
			if (ref && ref->GetParentCell() == a_cell && !ref->IsDisabled() && !ref->IsDeleted()) {
				logger::info("[Placements] {:08X} of {} is no longer in its project: hidden.", ref->GetFormID(), file);
				ref->Disable();
			}
		}
	}

	void PlacementStore::SyncLoaded()
	{
		// References the co-save knows but the JSON no longer lists: the entry was deleted from the file.
		std::vector<std::pair<std::string, RE::FormID>> orphans;
		{
			std::scoped_lock                lk(mutex_);
			std::unordered_set<std::string> ids;
			if (loadFailed_) {
				ids.reserve(refOf_.size());
				for (const auto& [id, ref] : refOf_) {
					ids.insert(id);  // unreadable file: treat every known reference as still wanted
				}
			}
			for (const auto& p : items_) {
				ids.insert(p.id);
			}
			for (auto it = refOf_.begin(); it != refOf_.end();) {
				if (!ids.contains(it->first)) {
					orphans.emplace_back(*it);
					it = refOf_.erase(it);
				} else {
					++it;
				}
			}
		}
		for (const auto& [id, ref] : orphans) {
			DestroyRef(ref, true, id);
		}
		if (!orphans.empty()) {
			logger::info("[Placements] Removed {} reference(s) whose entry is no longer listed.", orphans.size());
		}
		if (auto* tes = RE::TES::GetSingleton(); tes) {
			tes->ForEachCell([this](RE::TESObjectCELL* a_cell) {
				if (a_cell->IsAttached()) {
					SyncCell(a_cell);
				}
			});
		}
	}

	void PlacementStore::DestroyRef(RE::FormID a_refID, bool a_pluginToo, const std::string& a_id)
	{
		if (a_refID == 0) {
			return;
		}
		const bool created = (a_refID >> 24) == 0xFF;
		auto*      ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refID);
		if (!ref) {
			// The game drops references of unloaded cells from memory and reads them again from the save.
			if (a_id.empty() || (!created && !a_pluginToo)) {
				return;
			}
			std::scoped_lock lk(mutex_);
			const auto       it = spots_.find(a_id);
			if (it == spots_.end()) {
				logger::warn("[Placements] {} ({:08X}) is not loaded and its place is not known: it may stay in the world.", a_id, a_refID);
				return;
			}
			std::erase_if(leftovers_, [&](const Leftover& l) { return l.ref == a_refID; });
			leftovers_.push_back({ a_id, a_refID, it->second });
			logger::info("[Placements] {} ({:08X}) is not loaded: it is removed when its place is.", a_id, a_refID);
			return;
		}
		if (ref->IsDeleted()) {
			return;
		}
		if (ref->IsDynamicForm()) {
			ref->Disable();
			ref->SetDelete(true);
		} else if (a_pluginToo && FindByRef(a_refID) == std::nullopt) {
			ref->Disable();  // a reference of one of our plugins: only hidden, the plugin still has it
		}
	}

	void PlacementStore::SweepLeftovers(RE::TESObjectCELL* a_cell)
	{
		std::vector<Leftover> all;
		{
			std::scoped_lock lk(mutex_);
			if (leftovers_.empty()) {
				return;
			}
			all.swap(leftovers_);
		}
		std::vector<Leftover> later;
		for (auto& l : all) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(l.ref);
			if (!ref) {
				Placement at;
				at.cellID = l.spot.cell;
				at.worldID = l.spot.world;
				at.worldSpec = l.spot.cell != 0 ? "" : "x";  // tells indoors from outdoors
				at.pos = { l.spot.x, l.spot.y, 0.0f };
				if (CellMatches(at, a_cell)) {
					logger::info("[Placements] {} ({:08X}) is not in its place any more: nothing to remove.", l.id, l.ref);
				} else {
					later.push_back(std::move(l));
				}
				continue;
			}
			// Created ids are reused: only what is still the thing in the place Krypton put it.
			const auto* cell = ref->GetParentCell();
			const auto* world = ref->GetWorldspace();
			const bool  same = ref->GetBaseObject() && ref->GetBaseObject()->GetFormID() == l.spot.base &&
			                  (l.spot.cell != 0 ? cell && cell->GetFormID() == l.spot.cell : world && world->GetFormID() == l.spot.world);
			const bool wanted = FindByRef(l.ref).has_value() || (!ref->IsDynamicForm() && Get(l.id).has_value());
			if (!same || wanted || ref->IsDeleted()) {
				logger::info("[Placements] {} ({:08X}) is left alone: {}.", l.id, l.ref, wanted ? "it is in use again" : "it is gone or something else now");
				continue;
			}
			logger::info("[Placements] {} ({:08X}) removed: its place is loaded now.", l.id, l.ref);
			DestroyRef(l.ref, true, {});
		}
		if (!later.empty()) {
			std::scoped_lock lk(mutex_);
			leftovers_.insert(leftovers_.end(), later.begin(), later.end());
		}
	}

	void PlacementStore::SetSuspended(bool a_suspended)
	{
		if (suspended_.exchange(a_suspended) == a_suspended) {
			return;
		}
		if (!a_suspended) {
			SyncLoaded();
			return;
		}
		std::vector<std::pair<std::string, RE::FormID>> refs;
		{
			std::scoped_lock lk(mutex_);
			refs.assign(refOf_.begin(), refOf_.end());
			refOf_.clear();
		}
		for (const auto& [id, ref] : refs) {
			DestroyRef(ref, false, id);
		}
		logger::info("[Placements] Removed {} placed reference(s) from the world for this session.", refs.size());
	}
}
