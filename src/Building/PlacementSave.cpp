#include "Building/BuildOutput.h"
#include "Building/EslWriter.h"
#include "Building/PlacementStore.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

// Writing an ESL set: collects the cells, worldspaces and base objects from the game (main thread)
// and hands them to the ESL writer. A plugin the game has loaded this session is not overwritten
// (cells are read from it again when they load): the new version waits next to it until the next
// game start.

namespace Krypton::Building
{
	namespace
	{
		constexpr float kCellSize = 4096.0f;
		using Esl::kPendingExt;

		std::filesystem::path DataDir() { return std::filesystem::path{ "Data" }; }

		using FormKeys::KeyOf;
		using FormKeys::NameOf;
		using FormKeys::Winner;

		std::string KeyText(const Esl::FormKey& a_k) { return std::format("{:X}~{}", a_k.local, FormUtils::ToLower(a_k.file)); }
	}

	void ApplyPendingPlugins()
	{
		// Runs before the mod layout is read: real paths come from the files themselves.
		std::error_code ec;
		for (const auto& entry : std::filesystem::directory_iterator(PlacementStore::Folder(), ec)) {
			if (entry.path().extension() != L".json") {
				continue;
			}
			auto pendingVirtual = DataDir() / (entry.path().stem().wstring() + L".esl");
			pendingVirtual += kPendingExt;
			const auto pending = Output::RealPath(pendingVirtual);
			if (pending.empty()) {
				continue;
			}
			auto plugin = pending;
			plugin.replace_extension();  // X.esl.pending -> X.esl, next to it
			if (::MoveFileExW(pending.c_str(), plugin.c_str(), MOVEFILE_REPLACE_EXISTING)) {
				logger::info("[ESL] Updated {} with the version saved last session.", FormUtils::PathToUtf8(plugin));
			} else {
				logger::error("[ESL] Could not put {} in place (error {}).", FormUtils::PathToUtf8(pending), ::GetLastError());
			}
		}
	}

	std::string PlacementStore::WriteEsl(const std::string& a_name, const SetData& a_set, std::string& a_note) const
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return UI::TrN("The game data is not ready.");
		}
		Esl::Job job;
		job.fileName = a_name + ".esl";
		job.dataDir = DataDir();
		job.outPath = Output::PathFor(job.fileName);
		job.nextID = a_set.nextID;
		const bool inUse = dh->LookupLoadedLightModByName(job.fileName) != nullptr;
		if (inUse) {
			job.outPath += kPendingExt;
		}
		for (auto* file : dh->files) {
			if (file) {
				job.loadOrder.emplace_back(file->GetFilename());
			}
		}

		std::map<std::string, std::size_t> cellIndex;
		std::map<std::string, std::size_t> worldIndex;
		// The job's entry for a cell (and its worldspace), added the first time.
		const auto entryFor = [&](RE::TESObjectCELL* a_cell, RE::TESWorldSpace* a_world, std::int32_t a_x, std::int32_t a_y, bool a_persistent,
								  const std::string& a_what) -> std::variant<std::size_t, std::string> {
			const auto cellKey = KeyOf(a_cell);
			if (!cellKey) {
				return UI::TrF("The cell of '{}' is not part of any plugin; it cannot be saved to an ESL.", a_what);
			}
			std::optional<Esl::FormKey> worldKey;
			if (a_world) {
				worldKey = KeyOf(a_world);
				if (!worldKey) {
					return UI::TrF("The worldspace of '{}' is not part of any plugin.", a_what);
				}
				if (worldIndex.try_emplace(KeyText(*worldKey), job.worlds.size()).second) {
					job.worlds.push_back({ *worldKey, Winner(a_world), NameOf(a_world), FormKeys::Others(a_world) });
				}
			}
			auto [it, added] = cellIndex.try_emplace(KeyText(*cellKey), job.cells.size());
			if (added) {
				Esl::CellEntry c;
				c.cell = *cellKey;
				c.source = Winner(a_cell);
				c.fallbacks = FormKeys::Others(a_cell);
				c.name = NameOf(a_cell);
				c.interior = a_world == nullptr;
				if (worldKey) {
					c.world = *worldKey;
				}
				c.x = a_x;
				c.y = a_y;
				c.persistentCell = a_persistent;
				job.cells.push_back(std::move(c));
			}
			return it->second;
		};

		for (const auto& p : a_set.items) {
			auto*      base = RE::TESForm::LookupByID(p.baseID);
			const auto baseKey = KeyOf(base);
			if (!baseKey) {
				return UI::TrF("The base object of '{}' ({}) is missing.", p.label, p.baseSpec);
			}
			RE::TESObjectCELL* cell = nullptr;
			RE::TESWorldSpace* world = nullptr;
			std::int32_t       x = 0, y = 0;
			if (p.IsInterior()) {
				cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(p.cellID);
			} else {
				world = RE::TESForm::LookupByID<RE::TESWorldSpace>(p.worldID);
				x = static_cast<std::int32_t>(std::floor(p.pos.x / kCellSize));
				y = static_cast<std::int32_t>(std::floor(p.pos.y / kCellSize));
				if (world) {
					if (const auto it = world->cellMap.find(RE::CellID(static_cast<std::int16_t>(y), static_cast<std::int16_t>(x)));
						it != world->cellMap.end()) {
						cell = it->second;
					}
				}
				if (!world) {
					return UI::TrF("The worldspace of '{}' is not part of any plugin.", p.label);
				}
			}
			const auto e = entryFor(cell, world, x, y, false, p.label);
			if (const auto* err = std::get_if<std::string>(&e)) {
				return *err;
			}
			job.cells[std::get<std::size_t>(e)].refs.push_back({ p.eslID, *baseKey, p.pos,
				{ RE::deg_to_rad(p.rotDeg.x), RE::deg_to_rad(p.rotDeg.y), RE::deg_to_rad(p.rotDeg.z) }, p.scale });
		}

		// Changes of existing objects: overrides of their references, in the cell their record sits in.
		for (const auto& w : a_set.edits) {
			auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(FormUtils::ResolveFormSpec(w.cellSpec));
			auto* world = w.worldSpec.empty() ? nullptr : RE::TESForm::LookupByID<RE::TESWorldSpace>(FormUtils::ResolveFormSpec(w.worldSpec));
			const auto refKey = FormKeys::FromSpec(w.refSpec);
			if (!cell || !refKey || (!w.worldSpec.empty() && !world)) {
				return UI::TrF("The cell of '{}' ({}) is missing.", w.label, w.refSpec);
			}
			std::int32_t x = 0, y = 0;
			if (world && !w.persistentCell) {
				if (const auto* xy = cell->GetCoordinates(); xy) {
					x = xy->cellX;
					y = xy->cellY;
				}
			}
			const auto e = entryFor(cell, world, x, y, w.persistentCell, w.label);
			if (const auto* err = std::get_if<std::string>(&e)) {
				return *err;
			}
			Esl::RefEntry r;
			r.isEdit = true;
			r.ref = *refKey;
			r.source = w.source;
			r.name = w.name;
			r.disable = w.disable;
			r.keepPose = w.disable || !w.moved;
			r.pos = w.pos;
			r.rotRad = { RE::deg_to_rad(w.rotDeg.x), RE::deg_to_rad(w.rotDeg.y), RE::deg_to_rad(w.rotDeg.z) };
			r.scale = w.scale;
			job.cells[std::get<std::size_t>(e)].refs.push_back(std::move(r));
		}
		job.describeCell = [](const Esl::FormKey& a_key) -> std::optional<Esl::CellEntry> {
			auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(FormUtils::ResolveFormSpec(std::format("0x{:X}~{}", a_key.local, a_key.file)));
			auto* xy = cell && !cell->IsInteriorCell() ? cell->GetCoordinates() : nullptr;
			if (!cell || !xy) {
				return std::nullopt;
			}
			Esl::CellEntry c;
			c.source = Winner(cell);
			c.fallbacks = FormKeys::Others(cell);
			c.name = NameOf(cell);
			c.x = xy->cellX;
			c.y = xy->cellY;
			return c;
		};
		const auto addNote = [&](const std::string& a_text) { a_note += (a_note.empty() ? "" : "\n") + a_text; };
		bool       deferred = inUse;
		if (auto err = Esl::Write(job, &deferred); !err.empty()) {
			return err;
		}
		if (deferred) {
			addNote(UI::TrN("The game has this plugin open: the new version is put in place at the next game start."));
		}
		if (!inUse && dh->LookupModByName(job.fileName)) {
			logger::warn("[ESL] {} is in Data but not enabled in the load order.", job.fileName);
			addNote(UI::TrF("{} is disabled in your mod manager: enable it to have the game load these objects.", job.fileName));
		}
		return {};
	}
}
