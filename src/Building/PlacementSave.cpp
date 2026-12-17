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
		constexpr const wchar_t* kPendingExt = L".pending";

		std::filesystem::path DataDir() { return std::filesystem::path{ "Data" }; }

		std::optional<Esl::FormKey> KeyOf(const RE::TESForm* a_form)
		{
			auto* file = a_form && !a_form->IsDynamicForm() ? a_form->GetFile(0) : nullptr;
			if (!file) {
				return std::nullopt;
			}
			const auto id = a_form->GetFormID();
			return Esl::FormKey{ std::string{ file->GetFilename() }, file->IsLight() ? (id & 0xFFF) : (id & 0x00FFFFFF) };
		}

		std::string Winner(const RE::TESForm* a_form)
		{
			auto* file = a_form ? a_form->GetFile(-1) : nullptr;
			return file ? std::string{ file->GetFilename() } : std::string{};
		}

		std::string NameOf(const RE::TESForm* a_form)
		{
			const char* n = a_form ? a_form->GetName() : nullptr;
			return n ? n : "";
		}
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

	std::string PlacementStore::WriteEsl(const std::string& a_name, const SetData& a_set) const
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

		std::map<RE::FormID, std::size_t> cellIndex;
		std::map<RE::FormID, std::size_t> worldIndex;
		for (const auto& p : a_set.items) {
			auto* base = RE::TESForm::LookupByID(p.baseID);
			const auto baseKey = KeyOf(base);
			if (!baseKey) {
				return UI::TrF("The base object of '{}' ({}) is missing.", p.label, p.baseSpec);
			}
			RE::TESObjectCELL*  cell = nullptr;
			RE::TESWorldSpace*  world = nullptr;
			std::int32_t        x = 0, y = 0;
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
			}
			const auto cellKey = KeyOf(cell);
			if (!cellKey) {
				return UI::TrF("The cell of '{}' is not part of any plugin; it cannot be saved to an ESL.", p.label);
			}
			if (world && !worldIndex.contains(world->GetFormID())) {
				const auto worldKey = KeyOf(world);
				if (!worldKey) {
					return UI::TrF("The worldspace of '{}' is not part of any plugin.", p.label);
				}
				worldIndex[world->GetFormID()] = job.worlds.size();
				job.worlds.push_back({ *worldKey, Winner(world), NameOf(world) });
			}
			auto [it, added] = cellIndex.try_emplace(cell->GetFormID(), job.cells.size());
			if (added) {
				Esl::CellEntry c;
				c.cell = *cellKey;
				c.source = Winner(cell);
				c.name = NameOf(cell);
				c.interior = p.IsInterior();
				if (world) {
					c.world = *KeyOf(world);
				}
				c.x = x;
				c.y = y;
				job.cells.push_back(std::move(c));
			}
			job.cells[it->second].refs.push_back({ p.eslID, *baseKey, p.pos,
				{ RE::deg_to_rad(p.rotDeg.x), RE::deg_to_rad(p.rotDeg.y), RE::deg_to_rad(p.rotDeg.z) }, p.scale });
		}
		return Esl::Write(job);
	}
}
