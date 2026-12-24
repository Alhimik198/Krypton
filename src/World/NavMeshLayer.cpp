#include "Building/Clearance.h"
#include "World/WorldLayers.h"

#include <RE/B/BSNavmesh.h>
#include <RE/G/GridCellArray.h>
#include <RE/N/NavMesh.h>

// Whether an object stands on the navmesh of the loaded cells. Drawing it: Vision/NavMeshCollector.

namespace Krypton::World
{
	namespace
	{
		constexpr float kCellSize = 4096.0f;

		std::vector<RE::TESObjectCELL*> CellsAround(const RE::NiPoint3& a_center, float a_maxDist)
		{
			std::vector<RE::TESObjectCELL*> out;
			auto*                           player = RE::PlayerCharacter::GetSingleton();
			auto*                           here = player ? player->GetParentCell() : nullptr;
			if (here && here->IsInteriorCell()) {
				out.push_back(here);
				return out;
			}
			auto* tes = RE::TES::GetSingleton();
			if (!tes || !tes->gridCells || tes->gridCells->length > 25) {
				if (here) {
					out.push_back(here);
				}
				return out;
			}
			const auto  len = tes->gridCells->length;
			const float reach = a_maxDist + kCellSize * 0.8f;
			for (std::uint32_t x = 0; x < len; ++x) {
				for (std::uint32_t y = 0; y < len; ++y) {
					auto* cell = tes->gridCells->GetCell(x, y);
					if (!cell || !cell->IsAttached()) {
						continue;
					}
					if (const auto* c = cell->GetCoordinates(); c) {
						const float cx = (static_cast<float>(c->cellX) + 0.5f) * kCellSize;
						const float cy = (static_cast<float>(c->cellY) + 0.5f) * kCellSize;
						if (std::abs(cx - a_center.x) > reach || std::abs(cy - a_center.y) > reach) {
							continue;
						}
					}
					out.push_back(cell);
				}
			}
			return out;
		}

		template <class Fn>
		void ForEachNavmesh(const std::vector<RE::TESObjectCELL*>& a_cells, const Fn& a_fn)
		{
			for (auto* cell : a_cells) {
				const auto* arr = cell ? cell->GetRuntimeData().navMeshes : nullptr;
				if (!arr) {
					continue;
				}
				for (const auto& ptr : arr->navMeshes) {
					if (const auto* nm = ptr.get(); nm && !nm->vertices.empty() && !nm->triangles.empty()) {
						a_fn(*nm);
					}
				}
			}
		}
	}

	bool NavmeshUnder(const Building::Box& a_box)
	{
		const float bottom = a_box.Bottom();
		const float top = a_box.Top();
		if (top - bottom < 12.0f) {
			return false;  // rugs, plates: NPCs walk over them anyway
		}
		// Footprint of the box, as its corners' 2D hull is a parallelogram: test points in its local frame.
		const auto inside = [&](const RE::NiPoint3& a_p) {
			const RE::NiPoint3 d = a_p - a_box.center;
			return std::abs(d.Dot(a_box.axis[0])) <= a_box.half.x * 0.8f && std::abs(d.Dot(a_box.axis[1])) <= a_box.half.y * 0.8f;
		};
		bool found = false;
		ForEachNavmesh(CellsAround(a_box.center, a_box.Radius() + 256.0f), [&](const RE::BSNavmesh& a_nm) {
			if (found) {
				return;
			}
			const auto& verts = a_nm.vertices;
			for (const auto& t : a_nm.triangles) {
				if (t.vertices[0] >= verts.size() || t.vertices[1] >= verts.size() || t.vertices[2] >= verts.size()) {
					continue;
				}
				const auto&        a = verts[t.vertices[0]].location;
				const auto&        b = verts[t.vertices[1]].location;
				const auto&        c = verts[t.vertices[2]].location;
				const RE::NiPoint3 centroid{ (a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f };
				if (centroid.z < bottom - 40.0f || centroid.z > bottom + 40.0f) {
					continue;  // a floor above or below
				}
				// The box's middle over the triangle (big triangles), or a corner of the triangle under the box.
				const auto side = [](float px, float py, const RE::NiPoint3& p, const RE::NiPoint3& q) {
					return (q.x - p.x) * (py - p.y) - (q.y - p.y) * (px - p.x);
				};
				const RE::NiPoint3 pa{ a.x, a.y, a.z }, pb{ b.x, b.y, b.z }, pc{ c.x, c.y, c.z };
				const float        s0 = side(a_box.center.x, a_box.center.y, pa, pb);
				const float        s1 = side(a_box.center.x, a_box.center.y, pb, pc);
				const float        s2 = side(a_box.center.x, a_box.center.y, pc, pa);
				const bool         over = (s0 >= 0 && s1 >= 0 && s2 >= 0) || (s0 <= 0 && s1 <= 0 && s2 <= 0);
				if (over || inside(centroid) || inside(pa) || inside(pb) || inside(pc)) {
					found = true;
					return;
				}
			}
		});
		return found;
	}
}
