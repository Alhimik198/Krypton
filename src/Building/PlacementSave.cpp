#include "Building/BuildOutput.h"
#include "Building/EslWriter.h"
#include "Building/PlacementStore.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

// Writing a plugin set: collects the cells, worldspaces and base objects from the game (main thread)
// and hands them to the ESL writer. A plugin the game has loaded this session is not overwritten
// (cells are read from it again when they load): the new version waits next to it until the next
// game start.

namespace Krypton::Building
{
	namespace
	{
		constexpr float kCellSize = 4096.0f;

		RE::TESObjectCELL* CellAt(RE::TESWorldSpace* a_world, std::int32_t a_x, std::int32_t a_y)
		{
			if (!a_world) {
				return nullptr;
			}
			const auto it = a_world->cellMap.find(RE::CellID(static_cast<std::int16_t>(a_y), static_cast<std::int16_t>(a_x)));
			return it != a_world->cellMap.end() ? it->second : nullptr;
		}
		using Esl::kPendingExt;

		std::filesystem::path DataDir() { return std::filesystem::path{ "Data" }; }

		using FormKeys::KeyOf;
		using FormKeys::NameOf;

		std::string KeyText(const Esl::FormKey& a_k) { return std::format("{:X}~{}", a_k.local, FormUtils::ToLower(a_k.file)); }
	}

	std::string PluginFileOf(const std::string& a_set) { return a_set + ".esp"; }
	std::string ItemsPluginOf(const std::string& a_set) { return a_set + "_Items.esl"; }
	std::string LegacyPluginOf(const std::string& a_set) { return a_set + ".esl"; }

	bool IsSetPlugin(std::string_view a_file, const std::string& a_set)
	{
		return FormUtils::IEquals(a_file, PluginFileOf(a_set)) || FormUtils::IEquals(a_file, LegacyPluginOf(a_set));
	}

	bool IsPluginLoaded(std::string_view a_file)
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		return dh && (dh->LookupLoadedLightModByName(a_file) || dh->LookupLoadedModByName(a_file));
	}

	std::string LegacyNote(const std::string& a_set, bool a_both)
	{
		const auto esp = PluginFileOf(a_set);
		const auto esl = LegacyPluginOf(a_set);
		return a_both ? UI::TrF("{} and the old {} are both enabled and hold the same objects. Krypton hides the second copies; disable {}.", esp, esl, esl) :
		                UI::TrF("The old {} is still enabled. Krypton now writes {}: disable the old one when you enable the new one.", esl, esp);
	}

	std::vector<std::string> PlacementStore::PluginWarnings(const std::string& a_set, const std::vector<std::string>& a_needed)
	{
		std::vector<std::string> out;
		auto*                    dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return out;
		}
		std::vector<std::string> order;
		for (auto* file : dh->files) {
			if (file) {
				order.emplace_back(file->GetFilename());
			}
		}
		const auto name = PluginFileOf(a_set);
		const bool active = IsPluginLoaded(name);
		if (!active) {
			// The needed plugin that loads last: the new one goes after it.
			std::string last;
			for (const auto& n : order) {
				if (std::ranges::any_of(a_needed, [&](const std::string& a_n) { return FormUtils::IEquals(a_n, n); })) {
					last = n;
				}
			}
			out.push_back(last.empty() ?
			                  UI::TrF("{} is not enabled in your mod manager. Enable it and put it at the end of the load order to have the game load these "
			                          "objects; until then Krypton places them itself.", name) :
			                  UI::TrF("{} is not enabled in your mod manager. Enable it and put it at the end of the load order (after {}) to have the "
			                          "game load these objects; until then Krypton places them itself.", name, last));
		} else if (const auto late = Esl::LoadedAfter(order, name, a_needed); !late.empty()) {
			constexpr std::size_t kMax = 6;
			std::string           list;
			for (std::size_t i = 0; i < late.size() && i < kMax; ++i) {
				list += (list.empty() ? "" : ", ") + late[i];
			}
			out.push_back(UI::TrF("{} loads before plugins it depends on or changes: {}. Move it to the end of the load order.", name,
				late.size() > kMax ? list + ", ..." : list));
		}
		if (IsPluginLoaded(LegacyPluginOf(a_set))) {
			out.push_back(LegacyNote(a_set, active));
		}
		return out;
	}

	void ApplyPendingPlugins()
	{
		// Runs before the mod layout is read: real paths come from the files themselves.
		std::error_code ec;
		for (const auto& entry : std::filesystem::directory_iterator(PlacementStore::Folder(), ec)) {
			if (entry.path().extension() == PlacementStore::kDeleteMark) {
				// A set deleted while the game held its plugin open.
				// The mark names only the set (it was deleted), or, on two lines, the old plugin and the one an export wrote
				// into a mod: the old one hides it and is put aside.
				std::string     text, newer;
				{
					std::ifstream in(entry.path(), std::ios::binary);
					std::getline(in, text);
					std::getline(in, newer);
				}
				const bool full = text.find(':') != std::string::npos;
				const auto plugin = full ? std::filesystem::path{ std::u8string(text.begin(), text.end()) } :
				                           Output::RealPath(DataDir() / (entry.path().stem().wstring() + L".esp"));
				std::error_code err;
				if (!newer.empty()) {
					const auto by = std::filesystem::path{ std::u8string(newer.begin(), newer.end()) };
					if (!Esl::WrittenByKrypton(by)) {
						logger::warn("[ESL] {} stays: the exported plugin {} is not there.", text, newer);
					} else if (Esl::WrittenByKrypton(plugin)) {
						auto aside = plugin;
						aside += L".moved";
						for (int n = 2; std::filesystem::exists(aside, err) && n < 100; ++n) {
							aside = plugin;
							aside += std::format(L".moved{}", n);
						}
						std::filesystem::rename(plugin, aside, err);
						if (err) {
							logger::error("[ESL] Could not put {} aside: {}. Trying again at the next start.", text, err.message());
							continue;
						}
						logger::info("[ESL] {} is put aside as {}: the project has its plugin in the mod now.", text, FormUtils::PathToUtf8(aside.filename()));
					}
					std::filesystem::remove(entry.path(), err);
					continue;
				}
				if (!plugin.empty() && Esl::WrittenByKrypton(plugin)) {
					if (std::filesystem::remove(plugin, err); err) {
						logger::error("[ESL] Could not delete {} of a deleted set: {}. Trying again at the next start.", FormUtils::PathToUtf8(plugin), err.message());
						continue;
					}
					logger::info("[ESL] Deleted {} of a set deleted last session.", FormUtils::PathToUtf8(plugin));
				}
				std::filesystem::remove(entry.path(), err);
				continue;
			}
			if (entry.path().extension() != L".json") {
				continue;
			}
			const auto waiting = [&](const wchar_t* a_ext) {
				auto path = DataDir() / (entry.path().stem().wstring() + a_ext);
				path += kPendingExt;
				return Output::RealPath(path);
			};
			if (const auto old = waiting(L".esl"); !old.empty()) {
				logger::warn("[ESL] {} was left by an earlier version and is not used: sets are saved as .esp now. Save the set again.",
					FormUtils::PathToUtf8(old));
			}
			const auto pending = waiting(L".esp");
			if (pending.empty()) {
				continue;
			}
			auto plugin = pending;
			plugin.replace_extension();  // X.esp.pending -> X.esp, next to it
			if (::MoveFileExW(pending.c_str(), plugin.c_str(), MOVEFILE_REPLACE_EXISTING)) {
				logger::info("[ESL] Updated {} with the version saved last session.", FormUtils::PathToUtf8(plugin));
			} else {
				logger::error("[ESL] Could not put {} in place (error {}).", FormUtils::PathToUtf8(pending), ::GetLastError());
			}
		}
	}

	std::string PlacementStore::BuildJob(const std::string& a_name, const SetData& a_set, Esl::Job& job) const
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return UI::TrN("The game data is not ready.");
		}
		job.fileName = PluginFileOf(a_name);
		job.dataDir = DataDir();
		job.outPath = Output::PathFor(job.fileName);
		job.nextID = a_set.nextID;
		// A set of an earlier version (.esl) gets its .esp now: never over somebody else's plugin.
		if (std::error_code ec; !FormUtils::IEquals(a_set.plugin, job.fileName) && std::filesystem::exists(job.dataDir / job.fileName, ec) &&
								!Esl::WrittenByKrypton(job.dataDir / job.fileName)) {
			return UI::TrF("Another plugin named {} is already in Data. Rename it, or save to a new file.", job.fileName);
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
				return UI::TrF("The cell of '{}' is not part of any plugin; it cannot be saved to a plugin.", a_what);
			}
			std::optional<Esl::FormKey> worldKey;
			if (a_world) {
				worldKey = KeyOf(a_world);
				if (!worldKey) {
					return UI::TrF("The worldspace of '{}' is not part of any plugin.", a_what);
				}
				if (worldIndex.try_emplace(KeyText(*worldKey), job.worlds.size()).second) {
					auto from = FormKeys::Sources(a_world, a_name);
					job.worlds.push_back({ *worldKey, from.empty() ? worldKey->file : from.front(), NameOf(a_world), std::move(from) });
				}
			}
			auto [it, added] = cellIndex.try_emplace(KeyText(*cellKey), job.cells.size());
			if (added) {
				Esl::CellEntry c;
				c.cell = *cellKey;
				c.fallbacks = FormKeys::Sources(a_cell, a_name);
				c.source = c.fallbacks.empty() ? cellKey->file : c.fallbacks.front();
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
				cell = CellAt(world, x, y);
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
		const auto describe = [a_name](RE::TESObjectCELL* a_cell) -> std::optional<Esl::CellEntry> {
			auto*      xy = a_cell && !a_cell->IsInteriorCell() ? a_cell->GetCoordinates() : nullptr;
			const auto key = xy ? KeyOf(a_cell) : std::nullopt;
			if (!key) {
				return std::nullopt;
			}
			Esl::CellEntry c;
			c.cell = *key;
			c.fallbacks = FormKeys::Sources(a_cell, a_name);
			c.source = c.fallbacks.empty() ? key->file : c.fallbacks.front();
			c.name = NameOf(a_cell);
			c.x = xy->cellX;
			c.y = xy->cellY;
			return c;
		};
		job.describeCell = [describe](const Esl::FormKey& a_key) {
			return describe(RE::TESForm::LookupByID<RE::TESObjectCELL>(FormUtils::ResolveFormSpec(std::format("0x{:X}~{}", a_key.local, a_key.file))));
		};
		job.cellAt = [describe](const Esl::FormKey& a_world, std::int32_t a_x, std::int32_t a_y) {
			return describe(CellAt(RE::TESForm::LookupByID<RE::TESWorldSpace>(FormUtils::ResolveFormSpec(std::format("0x{:X}~{}", a_world.local, a_world.file))), a_x, a_y));
		};
		return {};
	}

	std::string PlacementStore::WriteEsl(const std::string& a_name, const SetData& a_set, std::string& a_note) const
	{
		Esl::Job job;
		if (auto err = BuildJob(a_name, a_set, job); !err.empty()) {
			return err;
		}
		if (std::error_code ec; std::filesystem::exists(Folder() / (a_name + kDeleteMark), ec)) {
			std::filesystem::remove(Folder() / (a_name + kDeleteMark), ec);  // a set of this name again
		}
		const bool inUse = IsPluginLoaded(job.fileName);
		if (inUse) {
			job.outPath += kPendingExt;
		}
		const auto addNote = [&](const std::string& a_text) { a_note += (a_note.empty() ? "" : "\n") + a_text; };
		Esl::Report report;
		if (auto err = Esl::Write(job, &report); !err.empty()) {
			return err;
		}
		if (inUse || report.deferred) {
			addNote(UI::Tr("The game has this plugin open: the new version is put in place at the next game start."));
		}
		auto needed = report.masters;
		needed.insert(needed.end(), report.sources.begin(), report.sources.end());
		for (const auto& text : PluginWarnings(a_name, needed)) {
			logger::warn("[ESL] {}", text);
			addNote(text);
		}
		return {};
	}
}
