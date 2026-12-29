#include "Building/Clearance.h"
#include "Building/PlacementStore.h"
#include "Runtime/EffectCommon.h"
#include "Runtime/TransformOverrideEngine.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"
#include "World/WorldLayers.h"

// The check shown in the save window before writing: what goes where, which cells the plugin copies and
// who else changes them, objects standing on the navmesh, its size limit and its master plugins.

namespace Krypton::Building
{
	namespace
	{
		constexpr float         kCellSize = 4096.0f;
		constexpr std::uint32_t kEslLast = 0xFFF;
		constexpr std::size_t   kListMax = 6;

		RE::TESObjectCELL* CellOf(const Placement& a_p)
		{
			if (a_p.IsInterior()) {
				return RE::TESForm::LookupByID<RE::TESObjectCELL>(a_p.cellID);
			}
			auto* world = RE::TESForm::LookupByID<RE::TESWorldSpace>(a_p.worldID);
			if (!world) {
				return nullptr;
			}
			const auto x = static_cast<std::int16_t>(std::floor(a_p.pos.x / kCellSize));
			const auto y = static_cast<std::int16_t>(std::floor(a_p.pos.y / kCellSize));
			const auto it = world->cellMap.find(RE::CellID(y, x));
			return it != world->cellMap.end() ? it->second : nullptr;
		}

		std::string CellLabel(const RE::TESObjectCELL* a_cell)
		{
			if (const auto edid = FormUtils::GetEditorID(a_cell); !edid.empty()) {
				return edid;
			}
			if (const char* n = a_cell->GetName(); n && *n) {
				return n;
			}
			if (auto* xy = const_cast<RE::TESObjectCELL*>(a_cell)->GetCoordinates(); xy && !a_cell->IsInteriorCell()) {
				return std::format("({}, {})", xy->cellX, xy->cellY);
			}
			return FormUtils::FormatHexFormID(a_cell->GetFormID());
		}
	}

	std::vector<CheckLine> PlacementStore::Check(const SaveRequest& a_req) const
	{
		using L = CheckLine::Level;
		std::vector<CheckLine> out;
		const auto             add = [&](L a_level, std::string a_text) { out.push_back({ a_level, std::move(a_text) }); };

		std::vector<Placement> fresh;   // new objects (go to the target)
		std::vector<Placement> target;  // what the target set will hold
		std::vector<WorldEdit> oldEdits;
		std::uint32_t          nextID = 0x800;
		SetKind                kind = a_req.kind;
		bool                   pluginLoaded = false;
		std::string            plugin;  // file the set was last saved to
		std::map<std::string, SetData> sets;    // copy, to see which set gets which change
		std::map<std::string, std::string> claims;
		std::string                    name = a_req.name;
		std::string                    damaged;
		{
			std::scoped_lock lk(mutex_);
			const auto       it = std::ranges::find_if(sets_, [&](const auto& kv) { return FormUtils::IEquals(kv.first, a_req.name); });
			if (!a_req.isNew && it != sets_.end()) {
				kind = it->second.kind;
				nextID = it->second.nextID;
				oldEdits = it->second.edits;
				plugin = it->second.plugin;
				pluginLoaded = std::ranges::contains(ActivePlugins(it->first), PluginFileOf(it->first));
			}
			sets = sets_;
			claims = claims_;
			if (it != sets_.end()) {
				name = it->first;
			}
			for (const auto& p : items_) {
				if (broken_.contains(p.set)) {
					damaged = p.set;
					continue;
				}
				if (p.set.empty() || !sets_.contains(p.set)) {
					if (a_req.only && !a_req.only->contains(p.id)) {
						continue;
					}
					fresh.push_back(p);
					target.push_back(p);
				} else if (it != sets_.end() && p.set == it->first) {
					target.push_back(p);
				}
			}
		}
		const bool esl = kind == SetKind::Esl;
		if (!damaged.empty()) {
			add(L::Warn, UI::TrF("The file of the set {} is damaged and cannot be read. Its objects are left out and the file is not written over.", damaged));
		}
		add(L::Info, UI::TrF("{} new object(s) go to {}.{}; the file will hold {}.", fresh.size(), a_req.name, esl ? "esp" : "json", target.size()));

		// Objects on the navmesh (only those near enough to be checked).
		std::size_t onNav = 0;
		for (const auto& p : fresh) {
			auto* base = RE::TESForm::LookupByID<RE::TESBoundObject>(p.baseID);
			if (base && World::NavmeshUnder(MakeBox(base, p.pos, { RE::deg_to_rad(p.rotDeg.x), RE::deg_to_rad(p.rotDeg.y), RE::deg_to_rad(p.rotDeg.z) }, p.scale))) {
				++onNav;
			}
		}
		if (onNav > 0) {
			add(L::Warn, UI::TrF("{} new object(s) stand on the navmesh: NPCs will walk into them until the navmesh is rebuilt in the Creation Kit.", onNav));
		}

		if (!esl) {
			add(L::Info, UI::Tr("JSON: no plugin slot is used; Krypton places the objects when their cell loads."));
			return out;
		}

		// ESL size.
		std::size_t needIDs = 0;
		for (const auto& p : target) {
			needIDs += p.eslID == 0 ? 1 : 0;
		}
		if (nextID + needIDs > kEslLast + 1) {
			add(L::Bad, UI::TrF("Too many objects: a light plugin holds at most 2048 and this one would need {}.", nextID - 0x800 + needIDs));
		}

		// Changes of existing objects.
		std::vector<WorldEdit> edits = oldEdits;
		if (a_req.worldEdits) {
			std::size_t skipped = 0;
			sets[name].kind = SetKind::Esl;
			const auto others = EditOwners(sets, name);
			const auto rewritten = GatherEdits(sets, name, a_req, claims, skipped);
			edits = sets[name].edits;
			std::map<std::string, std::size_t> stay;
			for (const auto& [other, set] : sets) {
				if (const auto n = std::ranges::count_if(set.edits, [&](const WorldEdit& e) {
						const auto o = others.find(Runtime::NormalizeSpecKey(e.refSpec));
						return o != others.end() && o->second == other;
					}); n > 0) {
					stay[other] = static_cast<std::size_t>(n);
				}
			}
			for (const auto& [other, n] : stay) {
				add(L::Info, UI::TrF("{} change(s) of existing objects stay in {}, where they were saved before.", n, PluginFileOf(other)));
			}
			for (const auto& other : rewritten) {
				add(L::Warn, UI::TrF("{} is written too: changes of existing objects it holds are different now.", PluginFileOf(other)));
			}
			if (skipped > 0) {
				add(L::Warn, UI::TrF("{} changed object(s) will be left out: their cell is not loaded and they were never saved before.", skipped));
			}
		}
		WorldEdits::AvoidOwnSource(edits, a_req.name);
		if (!edits.empty()) {
			std::size_t moved = 0, hidden = 0, byMods = 0;
			std::string modList, lockList;
			std::size_t locked = 0;
			for (const auto& e : edits) {
				if (const auto r = Runtime::TransformOverrideEngine::GetSingleton()->FindPersistentRecord(e.refSpec); r && !e.disable && (r->staticLock || r->disableCollision)) {
					if (++locked <= kListMax) {
						lockList += std::format("{}{}", lockList.empty() ? "" : ", ", e.label.empty() ? e.refSpec : e.label);
					}
				}
				(e.disable ? hidden : moved) += 1;
				const auto key = FormKeys::FromSpec(e.refSpec);
				if (key && !FormUtils::IEquals(key->file, e.source)) {
					if (++byMods <= kListMax) {
						modList += std::format("{}{} ({})", modList.empty() ? "" : ", ", e.label.empty() ? e.refSpec : e.label, e.source);
					}
				}
			}
			add(L::Info, UI::TrF("Changes of existing objects: {} moved, {} turned off (initially disabled).", moved, hidden));
			if (locked > 0) {
				add(L::Warn, UI::TrF("{} of them are frozen in place or have no collision. A plugin cannot hold that: it works only with Krypton and its saved change, "
				                     "without them the object can fall: {}", locked, lockList));
			}
			if (byMods > 0) {
				add(L::Warn, UI::TrF("{} of them are already changed by other mods; the plugin builds on those versions, so keep it after them in the "
				                     "load order: {}", byMods, modList));
			}
		} else if (a_req.worldEdits) {
			add(L::Info, UI::Tr("No changes of existing objects to write."));
		}

		// Cells the plugin copies, and the other plugins that change them.
		std::map<RE::FormID, RE::TESObjectCELL*> cells;
		for (const auto& p : target) {
			if (auto* c = CellOf(p); c) {
				cells.emplace(c->GetFormID(), c);
			}
		}
		for (const auto& e : edits) {
			if (auto* c = RE::TESForm::LookupByID<RE::TESObjectCELL>(FormUtils::ResolveFormSpec(e.cellSpec)); c) {
				cells.emplace(c->GetFormID(), c);
			}
		}
		std::size_t          shared = 0;
		std::string           sharedList;
		for (const auto& [id, cell] : cells) {
			const auto from = FormKeys::Sources(cell, a_req.name);
			if (from.empty()) {
				continue;
			}
			if (from.size() > 1) {
				if (++shared <= kListMax) {
					sharedList += std::format("{}{} ({})", sharedList.empty() ? "" : ", ", CellLabel(cell), from.front());
				}
			}
		}
		add(L::Info, UI::TrF("{} cell(s) are copied into the plugin from the plugins that win them now.", cells.size()));
		if (shared > 0) {
			add(L::Warn, UI::TrF("{} of these cells are changed by more than one plugin. The new plugin keeps the current winner's version (lighting, water, "
			                     "name); after changing the load order, save again: {}{}",
				shared, sharedList, shared > kListMax ? ", ..." : ""));
		}
		// The real writer without the writing: the masters also cover the lights, water and image spaces
		// the copied cells name.
		SetData would;
		would.kind = SetKind::Esl;
		would.plugin = plugin;
		would.items = target;
		would.edits = edits;
		Esl::Job    job;
		Esl::Report report;
		auto        err = BuildJob(a_req.name, would, job);
		if (err.empty()) {
			job.dryRun = true;
			err = Esl::Write(job, &report);
		}
		if (!err.empty()) {
			add(L::Bad, UI::TrF("Saving would fail: {}", UI::Tr(err.c_str())));
		}
		std::string mlist;
		for (const auto& m : report.masters) {
			mlist += (mlist.empty() ? "" : ", ") + m;
		}
		if (!mlist.empty()) {
			add(L::Info, UI::TrF("Master plugins it will need ({}): {}", report.masters.size(), mlist));
		}
		if (pluginLoaded) {
			add(L::Warn, UI::Tr("The game has this plugin loaded: the new version is put in place at the next game start."));
		}
		if (!a_req.isNew) {
			auto needed = report.masters;
			needed.insert(needed.end(), report.sources.begin(), report.sources.end());
			for (auto& text : PluginWarnings(a_req.name, needed)) {
				add(L::Warn, std::move(text));
			}
		}
		return out;
	}
}
