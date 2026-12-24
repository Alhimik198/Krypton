#include "Vision/NavPathfinder.h"
#include "UI/Localization.h"

#include <RE/B/BSNavmesh.h>
#include <RE/G/GridCellArray.h>
#include <RE/N/NavMesh.h>

#include <queue>

namespace Krypton::Vision
{
	namespace
	{
		struct MeshNode
		{
			const RE::BSNavmesh* nm{ nullptr };
			std::uint32_t        meshID{ 0 };
		};

		float PointDistSq2DPlusZ(const RE::NiPoint3& a_a, const RE::NiPoint3& a_b)
		{
			const float dx = a_a.x - a_b.x;
			const float dy = a_a.y - a_b.y;
			const float dz = a_a.z - a_b.z;
			return dx * dx + dy * dy + dz * dz * 4.0f;
		}
	}

	NavPathfinder* NavPathfinder::GetSingleton()
	{
		static NavPathfinder instance;
		return &instance;
	}

	void NavPathfinder::Clear()
	{
		std::scoped_lock lk(mutex_);
		lastResult_ = {};
		hasActivePath_.store(false, std::memory_order_release);
	}

	NavPathResult NavPathfinder::GetLastResult() const
	{
		std::scoped_lock lk(mutex_);
		return lastResult_;
	}

	NavPathResult NavPathfinder::ComputeWalkPath(const RE::NiPoint3& a_start, const RE::NiPoint3& a_goal)
	{
		NavPathResult res{};
		res.valid = true;
		res.startPos[0] = a_start.x; res.startPos[1] = a_start.y; res.startPos[2] = a_start.z;
		res.goalPos[0] = a_goal.x; res.goalPos[1] = a_goal.y; res.goalPos[2] = a_goal.z;
		res.closestReachedPos[0] = a_start.x; res.closestReachedPos[1] = a_start.y; res.closestReachedPos[2] = a_start.z;

		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			res.problem = UI::TrN("No game is loaded.");
			std::scoped_lock lk(mutex_);
			lastResult_ = res;
			hasActivePath_.store(true, std::memory_order_release);
			return res;
		}

		std::vector<RE::TESObjectCELL*> cells;
		if (auto* pCell = player->GetParentCell(); pCell) {
			if (pCell->IsInteriorCell()) {
				cells.push_back(pCell);
			} else if (auto* tes = RE::TES::GetSingleton(); tes && tes->gridCells && tes->gridCells->cells && tes->gridCells->length <= 25) {
				const auto pPos = player->GetPosition();
				for (std::uint32_t x = 0; x < tes->gridCells->length; ++x) {
					for (std::uint32_t y = 0; y < tes->gridCells->length; ++y) {
						auto* c = tes->gridCells->GetCell(x, y);
						if (!c || !c->IsAttached() || c->IsInteriorCell()) continue;
						if (const auto* ext = c->GetCoordinates(); ext) {
							const float cx = (static_cast<float>(ext->cellX) + 0.5f) * 4096.0f;
							const float cy = (static_cast<float>(ext->cellY) + 0.5f) * 4096.0f;
							if (std::abs(cx - pPos.x) <= 5000.0f && std::abs(cy - pPos.y) <= 5000.0f) {
								cells.push_back(c);
							}
						}
					}
				}
			} else {
				cells.push_back(pCell);
			}
		}

		std::vector<MeshNode>                        meshes;
		std::unordered_map<std::uint32_t, std::size_t> idToMeshIdx;
		for (auto* cell : cells) {
			const auto* nmArr = cell->GetRuntimeData().navMeshes;
			if (!nmArr) continue;
			for (const auto& nmPtr : nmArr->navMeshes) {
				auto* nm = const_cast<RE::BSNavmesh*>(static_cast<const RE::BSNavmesh*>(nmPtr.get()));
				if (!nm || nm->triangles.empty() || nm->vertices.empty()) continue;
				const std::uint32_t id = nm->QNavmeshID();
				const std::size_t   mIdx = meshes.size();
				meshes.push_back({ nm, id });
				idToMeshIdx.emplace(id, mIdx);
			}
		}

		if (meshes.empty()) {
			res.problem = UI::TrN("No navmesh is loaded here.");
			std::scoped_lock lk(mutex_);
			lastResult_ = res;
			hasActivePath_.store(true, std::memory_order_release);
			return res;
		}

		// Precompute triangle centroids and find start/goal triangles
		struct NodeKey
		{
			std::uint32_t meshIdx;
			std::uint16_t triIdx;
		};
		auto packKey = [](std::uint32_t m, std::uint16_t t) -> std::uint64_t {
			return (static_cast<std::uint64_t>(m) << 16) | t;
		};
		auto triCenter = [&](std::uint32_t m, std::uint16_t t, RE::NiPoint3& outC) -> bool {
			const auto* nm = meshes[m].nm;
			if (t >= nm->triangles.size()) return false;
			const auto& tri = nm->triangles[t];
			if (tri.triangleFlags.all(RE::BSNavmeshTriangle::TriangleFlag::kDeleted)) return false;
			if (tri.vertices[0] >= nm->vertices.size() || tri.vertices[1] >= nm->vertices.size() || tri.vertices[2] >= nm->vertices.size()) {
				return false;
			}
			const auto& a = nm->vertices[tri.vertices[0]].location;
			const auto& b = nm->vertices[tri.vertices[1]].location;
			const auto& c = nm->vertices[tri.vertices[2]].location;
			outC = { (a.x + b.x + c.x) * (1.0f / 3.0f), (a.y + b.y + c.y) * (1.0f / 3.0f), (a.z + b.z + c.z) * (1.0f / 3.0f) };
			return true;
		};

		float         bestStartD2 = 340.0f * 340.0f;
		float         bestGoalD2 = 340.0f * 340.0f;
		std::uint64_t startKey = UINT64_MAX;
		std::uint64_t goalKey = UINT64_MAX;
		RE::NiPoint3  goalTriPos{};

		for (std::uint32_t mi = 0; mi < meshes.size(); ++mi) {
			const auto nTris = meshes[mi].nm->triangles.size();
			for (std::uint16_t ti = 0; ti < nTris; ++ti) {
				RE::NiPoint3 c;
				if (!triCenter(mi, ti, c)) continue;
				const float ds = PointDistSq2DPlusZ(c, a_start);
				if (ds < bestStartD2) {
					bestStartD2 = ds;
					startKey = packKey(mi, ti);
				}
				const float dg = PointDistSq2DPlusZ(c, a_goal);
				if (dg < bestGoalD2) {
					bestGoalD2 = dg;
					goalKey = packKey(mi, ti);
					goalTriPos = c;
				}
			}
		}

		if (startKey == UINT64_MAX || goalKey == UINT64_MAX) {
			res.problem = startKey == UINT64_MAX ? UI::TrN("The start is not on the navmesh.") : UI::TrN("The goal is not on the navmesh.");
			std::scoped_lock lk(mutex_);
			lastResult_ = res;
			hasActivePath_.store(true, std::memory_order_release);
			return res;
		}

		// Build lookup for cross-mesh portal edges: (meshIdx, triIdx) -> list of neighbor keys
		std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> portalLinks;
		for (std::uint32_t mi = 0; mi < meshes.size(); ++mi) {
			const auto* nm = meshes[mi].nm;
			for (const auto& ee : nm->extraEdgeInfo) {
				const auto otherIt = idToMeshIdx.find(ee.portal.otherMeshID);
				if (otherIt == idToMeshIdx.end()) continue;
				// Note: in BSNavmeshEdgeExtraInfo, `portal.triangle` is the target triangle in otherMeshID;
				// find owning triangle on this mesh that sits within 90u? Alternatively scan local link flags -> nearest other tri!
				const auto   otherMi = static_cast<std::uint32_t>(otherIt->second);
				RE::NiPoint3 otherC;
				if (!triCenter(otherMi, ee.portal.triangle, otherC)) continue;

				// Also connect any local edge-link triangle within 180u (safe symmetric portal link)
				for (std::uint16_t ti = 0; ti < nm->triangles.size(); ++ti) {
					const auto& t = nm->triangles[ti];
					using TF = RE::BSNavmeshTriangle::TriangleFlag;
					if (!t.triangleFlags.any(TF::kEdge0_Link, TF::kEdge1_Link, TF::kEdge2_Link)) continue;
					RE::NiPoint3 lc;
					if (!triCenter(mi, ti, lc)) continue;
					if (lc.GetDistance(otherC) <= 220.0f) {
						const auto kA = packKey(mi, ti);
						const auto kB = packKey(otherMi, ee.portal.triangle);
						portalLinks[kA].push_back(kB);
						portalLinks[kB].push_back(kA);
					}
				}
			}
		}

		// A* search
		struct PQItem
		{
			float         f;
			std::uint64_t key;
			bool operator>(const PQItem& o) const noexcept { return f > o.f; }
		};
		std::priority_queue<PQItem, std::vector<PQItem>, std::greater<PQItem>> pq;
		std::unordered_map<std::uint64_t, float>                               gScore;
		std::unordered_map<std::uint64_t, std::uint64_t>                       cameFrom;
		std::unordered_map<std::uint64_t, RE::NiPoint3>                        centerCache;

		RE::NiPoint3 startC{};
		triCenter(static_cast<std::uint32_t>(startKey >> 16), static_cast<std::uint16_t>(startKey & 0xFFFFu), startC);
		centerCache[startKey] = startC;
		gScore[startKey] = 0.0f;
		pq.push({ startC.GetDistance(goalTriPos), startKey });

		std::uint64_t closestKey = startKey;
		float         closestGoalDist = startC.GetDistance(goalTriPos);
		bool          reached = false;

		constexpr std::size_t kMaxVisits = 10000;
		while (!pq.empty() && res.visitedTriangles < kMaxVisits) {
			const auto cur = pq.top();
			pq.pop();
			if (cur.key == goalKey) {
				reached = true;
				break;
			}
			const float curG = gScore[cur.key];
			++res.visitedTriangles;

			const std::uint32_t curMi = static_cast<std::uint32_t>(cur.key >> 16);
			const std::uint16_t curTi = static_cast<std::uint16_t>(cur.key & 0xFFFFu);
			const RE::NiPoint3  curPos = centerCache[cur.key];
			const float         distToGoal = curPos.GetDistance(goalTriPos);
			if (distToGoal < closestGoalDist) {
				closestGoalDist = distToGoal;
				closestKey = cur.key;
			}

			const auto* nm = meshes[curMi].nm;
			const auto& tri = nm->triangles[curTi];

			auto tryNeighbor = [&](std::uint64_t nKey) {
				const std::uint32_t nMi = static_cast<std::uint32_t>(nKey >> 16);
				const std::uint16_t nTi = static_cast<std::uint16_t>(nKey & 0xFFFFu);
				RE::NiPoint3        nPos{};
				if (const auto cit = centerCache.find(nKey); cit != centerCache.end()) {
					nPos = cit->second;
				} else {
					if (!triCenter(nMi, nTi, nPos)) return;
					centerCache[nKey] = nPos;
				}
				const float tentativeG = curG + curPos.GetDistance(nPos);
				const auto  git = gScore.find(nKey);
				if (git == gScore.end() || tentativeG < git->second) {
					cameFrom[nKey] = cur.key;
					gScore[nKey] = tentativeG;
					pq.push({ tentativeG + nPos.GetDistance(goalTriPos), nKey });
				}
			};

			for (int e = 0; e < 3; ++e) {
				const std::uint16_t nb = tri.triangles[e];
				if (nb != 0xFFFF && nb < nm->triangles.size()) {
					tryNeighbor(packKey(curMi, nb));
				}
			}
			if (const auto pit = portalLinks.find(cur.key); pit != portalLinks.end()) {
				for (const auto nKey : pit->second) {
					tryNeighbor(nKey);
				}
			}
		}

		// Reconstruct path
		std::vector<RE::NiPoint3> rev;
		std::uint64_t             traceKey = reached ? goalKey : closestKey;
		while (traceKey != startKey) {
			rev.push_back(centerCache[traceKey]);
			const auto it = cameFrom.find(traceKey);
			if (it == cameFrom.end()) break;
			traceKey = it->second;
		}
		rev.push_back(startC);
		std::ranges::reverse(rev);

		res.pathPoints.reserve(rev.size() + 2);
		res.pathPoints.push_back({ a_start.x, a_start.y, a_start.z + 6.0f });
		for (const auto& pt : rev) {
			res.pathPoints.push_back({ pt.x, pt.y, pt.z + 8.0f });
		}
		if (reached) {
			res.pathPoints.push_back({ a_goal.x, a_goal.y, a_goal.z + 6.0f });
			res.closestReachedPos[0] = a_goal.x;
			res.closestReachedPos[1] = a_goal.y;
			res.closestReachedPos[2] = a_goal.z;
		} else if (!rev.empty()) {
			const auto& last = rev.back();
			res.closestReachedPos[0] = last.x;
			res.closestReachedPos[1] = last.y;
			res.closestReachedPos[2] = last.z;
		}

		for (std::size_t i = 1; i < res.pathPoints.size(); ++i) {
			res.pathLength += res.pathPoints[i - 1].GetDistance(res.pathPoints[i]);
		}
		res.reachable = reached;
		res.leftToGoal = closestGoalDist;

		std::scoped_lock lk(mutex_);
		lastResult_ = res;
		hasActivePath_.store(true, std::memory_order_release);
		return res;
	}
}
