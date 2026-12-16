#include "Diagnostics/CellAudit.h"
#include "Core/MainTask.h"
#include "Diagnostics/CellChecks.h"
#include "Utils/FormUtils.h"

namespace Krypton::Diagnostics
{
	namespace
	{
		constexpr CellCheck kChecks[] = {
			&CellChecks::Files,
			&CellChecks::Lights,
			&CellChecks::NavMesh,
			&CellChecks::Doors,
			&CellChecks::Hazards,
		};

		constexpr std::size_t kMaxRefs = 2800;

		// The player's cell; outside also the attached neighbours within about one cell.
		void CollectCells(RE::PlayerCharacter* a_player, CellScan& a_scan)
		{
			a_scan.cells.push_back(a_scan.cell);
			if (a_scan.interior) {
				return;
			}
			auto* tes = RE::TES::GetSingleton();
			if (!tes || !tes->gridCells || tes->gridCells->length > 25) {
				return;
			}
			const auto pos = a_player->GetPosition();
			for (std::uint32_t x = 0; x < tes->gridCells->length; ++x) {
				for (std::uint32_t y = 0; y < tes->gridCells->length; ++y) {
					auto* c = tes->gridCells->GetCell(x, y);
					if (!c || c == a_scan.cell || !c->IsAttached() || c->IsInteriorCell()) {
						continue;
					}
					if (const auto* ext = c->GetCoordinates(); ext) {
						const float cx = (static_cast<float>(ext->cellX) + 0.5f) * 4096.0f;
						const float cy = (static_cast<float>(ext->cellY) + 0.5f) * 4096.0f;
						if (std::abs(cx - pos.x) <= 4600.0f && std::abs(cy - pos.y) <= 4600.0f) {
							a_scan.cells.push_back(c);
						}
					}
				}
			}
		}

		void CollectNavMesh(CellScan& a_scan)
		{
			using Flag = RE::BSNavmeshTriangle::TriangleFlag;
			for (auto* cell : a_scan.cells) {
				const auto* meshes = cell->GetRuntimeData().navMeshes;
				if (!meshes) {
					continue;
				}
				a_scan.navMeshes += meshes->navMeshes.size();
				for (const auto& nm : meshes->navMeshes) {
					if (!nm) {
						continue;
					}
					const auto& verts = nm->vertices;
					a_scan.navTris += nm->triangles.size();
					for (const auto& t : nm->triangles) {
						if (t.triangleFlags.all(Flag::kDeleted)) {
							++a_scan.deletedTris;
							continue;
						}
						if (t.triangleFlags.all(Flag::kOverlapping)) {
							++a_scan.overlappingTris;
						}
						if (t.vertices[0] >= verts.size() || t.vertices[1] >= verts.size() || t.vertices[2] >= verts.size()) {
							continue;
						}
						const auto& a = verts[t.vertices[0]].location;
						const auto& b = verts[t.vertices[1]].location;
						const auto& c = verts[t.vertices[2]].location;
						a_scan.navCenters.emplace_back((a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f);
					}
				}
			}
		}

		void CollectRefs(CellScan& a_scan)
		{
			std::unordered_set<RE::FormID> seen;
			for (auto* cell : a_scan.cells) {
				cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
					if (!a_ref || a_ref->IsPlayerRef() || !seen.insert(a_ref->GetFormID()).second) {
						return RE::BSContainer::ForEachResult::kContinue;
					}
					if (a_scan.refs.size() >= kMaxRefs) {
						a_scan.truncated = true;
						return RE::BSContainer::ForEachResult::kStop;
					}
					ScannedRef r;
					r.ref = a_ref;
					r.base = a_ref->GetBaseObject();
					r.id = a_ref->GetFormID();
					r.name = FormUtils::GetDisplayName(a_ref);
					r.plugin = FormUtils::GetPluginName(a_ref);
					r.pos = a_ref->GetPosition();
					r.active = !a_ref->IsDeleted() && !a_ref->IsDisabled();
					a_scan.refs.push_back(std::move(r));
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
		}

		std::vector<PluginStat> PluginStats(const CellScan& a_scan)
		{
			std::unordered_map<std::string, std::size_t> counts;
			for (const auto& r : a_scan.refs) {
				++counts[r.plugin];
			}
			const std::unordered_set<std::string> cellMods(a_scan.cellChain.begin(), a_scan.cellChain.end());
			std::vector<PluginStat>               out;
			for (const auto& [plugin, n] : counts) {
				out.push_back({ plugin, n, cellMods.contains(plugin) });
			}
			for (const auto& m : a_scan.cellChain) {
				if (!counts.contains(m)) {
					out.push_back({ m, 0, true });
				}
			}
			std::ranges::sort(out, [](const PluginStat& a, const PluginStat& b) {
				return a.refs != b.refs ? a.refs > b.refs : a.plugin < b.plugin;
			});
			return out;
		}
	}

	CellAudit* CellAudit::GetSingleton()
	{
		static CellAudit instance;
		return &instance;
	}

	void CellAudit::Request()
	{
		if (pending_.exchange(true, std::memory_order_acq_rel)) {
			return;
		}
		Core::QueueMainTask([this]() {
			auto report = std::make_shared<const CellReport>(Run());
			{
				std::scoped_lock lock(mutex_);
				latest_ = std::move(report);
			}
			pending_.store(false, std::memory_order_release);
		});
	}

	std::shared_ptr<const CellReport> CellAudit::Latest() const
	{
		std::scoped_lock lock(mutex_);
		return latest_;
	}

	CellReport CellAudit::Run()
	{
		const auto t0 = std::chrono::steady_clock::now();
		CellReport rep;
		rep.ran = true;
		rep.time = FormUtils::FormatDateTimeNow();

		auto* player = RE::PlayerCharacter::GetSingleton();
		CellScan scan;
		scan.cell = player ? player->GetParentCell() : nullptr;
		if (!scan.cell) {
			return rep;
		}
		scan.interior = scan.cell->IsInteriorCell();
		scan.cellChain = FormUtils::GetFormOverrideChain(scan.cell);
		CollectCells(player, scan);
		CollectNavMesh(scan);
		CollectRefs(scan);

		rep.cellID = scan.cell->GetFormID();
		rep.cellName = FormUtils::GetDisplayName(scan.cell);
		rep.interior = scan.interior;
		rep.refs = scan.refs.size();
		rep.navMeshes = scan.navMeshes;
		rep.navTris = scan.navTris;
		rep.truncated = scan.truncated;
		rep.cellChain = scan.cellChain;

		for (const auto check : kChecks) {
			check(scan, rep);
		}
		std::ranges::stable_sort(rep.issues, std::greater{}, &Issue::severity);
		rep.plugins = PluginStats(scan);

		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
		logger::info("[CellAudit] '{}' ({}): {} refs, {} issues in {} ms.", rep.cellName, FormUtils::FormatHexFormID(rep.cellID),
			rep.refs, rep.issues.size(), ms);
		return rep;
	}
}
