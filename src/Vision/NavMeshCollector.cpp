#include "Vision/NavMeshCollector.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

#include <RE/B/BSMultiBound.h>
#include <RE/B/BSMultiBoundAABB.h>
#include <RE/B/BSMultiBoundNode.h>
#include <RE/B/BSMultiBoundOBB.h>
#include <RE/B/BSNavmesh.h>
#include <RE/E/ExtraOcclusionPlaneRefData.h>
#include <RE/E/ExtraOcclusionShape.h>
#include <RE/E/ExtraPrimitive.h>
#include <RE/E/ExtraRoomRefData.h>
#include <RE/G/GridCellArray.h>
#include <RE/N/NavMesh.h>

namespace Krypton::Vision
{
	namespace
	{
		std::vector<RE::TESObjectCELL*> GatherNearbyAttachedCells(const RE::NiPoint3& a_playerPos, float a_maxDist)
		{
			std::vector<RE::TESObjectCELL*> out;
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) return out;

			if (auto* pCell = player->GetParentCell(); pCell && pCell->IsInteriorCell()) {
				out.push_back(pCell);
				return out;
			}

			auto* tes = RE::TES::GetSingleton();
			if (!tes || !tes->gridCells || !tes->gridCells->cells) {
				if (auto* pCell = player->GetParentCell(); pCell) {
					out.push_back(pCell);
				}
				return out;
			}

			const auto len = tes->gridCells->length;
			if (len > 25) return out;

			const float reach = a_maxDist + 3200.0f;
			for (std::uint32_t x = 0; x < len; ++x) {
				for (std::uint32_t y = 0; y < len; ++y) {
					auto* cell = tes->gridCells->GetCell(x, y);
					if (!cell || !cell->IsAttached()) continue;
					if (const auto* ext = cell->GetCoordinates(); ext) {
						const float cx = (static_cast<float>(ext->cellX) + 0.5f) * 4096.0f;
						const float cy = (static_cast<float>(ext->cellY) + 0.5f) * 4096.0f;
						const float dx = std::abs(cx - a_playerPos.x);
						const float dy = std::abs(cy - a_playerPos.y);
						if (dx <= reach && dy <= reach) {
							out.push_back(cell);
						}
					} else {
						out.push_back(cell);
					}
				}
			}
			return out;
		}
	}

	void NavMeshCollector::CollectNavMesh(
		const RE::NiPoint3& a_playerPos,
		float               a_maxDist,
		int                 a_maxTris,
		bool                a_wantCover,
		bool                a_wantPortals,
		VisionNavMeshData&  a_out)
	{
		a_out = {};
		const auto cells = GatherNearbyAttachedCells(a_playerPos, a_maxDist);
		if (cells.empty()) return;

		const float maxDistSq = a_maxDist * a_maxDist;
		const std::size_t maxTris = static_cast<std::size_t>(std::clamp(a_maxTris, 100, 8000));

		std::vector<VisionNavTri> allTris;
		allTris.reserve(std::min<std::size_t>(maxTris * 2, 4096));

		for (auto* cell : cells) {
			if (!cell) continue;
			const auto* nmArr = cell->GetRuntimeData().navMeshes;
			if (!nmArr) continue;

			for (const auto& nmPtr : nmArr->navMeshes) {
				const auto* nm = nmPtr.get();
				if (!nm) continue;
				++a_out.navMeshCount;

				const auto& verts = nm->vertices;
				const auto& tris = nm->triangles;
				a_out.totalCellTriangles += tris.size();
				if (verts.empty() || tris.empty()) continue;

				std::vector<std::uint16_t> doorTris;
				doorTris.reserve(nm->doorPortals.size());
				for (const auto& dp : nm->doorPortals) {
					doorTris.push_back(dp.owningTriangleIndex);
				}

				const auto* obstMap = nm->triangleToObstacleMap;

				for (std::size_t ti = 0; ti < tris.size(); ++ti) {
					const auto& t = tris[ti];
					const std::uint16_t i0 = t.vertices[0];
					const std::uint16_t i1 = t.vertices[1];
					const std::uint16_t i2 = t.vertices[2];
					if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) {
						continue;
					}

					const auto& p0 = verts[i0].location;
					const auto& p1 = verts[i1].location;
					const auto& p2 = verts[i2].location;
					const float cx = (p0.x + p1.x + p2.x) * (1.0f / 3.0f);
					const float cy = (p0.y + p1.y + p2.y) * (1.0f / 3.0f);
					const float cz = (p0.z + p1.z + p2.z) * (1.0f / 3.0f);
					const float dx = cx - a_playerPos.x;
					const float dy = cy - a_playerPos.y;
					const float dz = cz - a_playerPos.z;
					const float d2 = dx * dx + dy * dy + dz * dz;
					if (d2 > maxDistSq) continue;

					VisionNavTri nt{};
					nt.v[0][0] = p0.x; nt.v[0][1] = p0.y; nt.v[0][2] = p0.z + 2.5f;
					nt.v[1][0] = p1.x; nt.v[1][1] = p1.y; nt.v[1][2] = p1.z + 2.5f;
					nt.v[2][0] = p2.x; nt.v[2][1] = p2.y; nt.v[2][2] = p2.z + 2.5f;
					nt.flags = static_cast<std::uint16_t>(t.triangleFlags.underlying());
					nt.distSq = d2;

					using TF = RE::BSNavmeshTriangle::TriangleFlag;
					nt.linkEdge[0] = t.triangleFlags.all(TF::kEdge0_Link);
					nt.linkEdge[1] = t.triangleFlags.all(TF::kEdge1_Link);
					nt.linkEdge[2] = t.triangleFlags.all(TF::kEdge2_Link);
					nt.border[0] = (t.triangles[0] == 0xFFFF || t.triangles[0] >= tris.size()) && !nt.linkEdge[0];
					nt.border[1] = (t.triangles[1] == 0xFFFF || t.triangles[1] >= tris.size()) && !nt.linkEdge[1];
					nt.border[2] = (t.triangles[2] == 0xFFFF || t.triangles[2] >= tris.size()) && !nt.linkEdge[2];
					nt.isDoorPortal = !doorTris.empty() &&
					                  std::ranges::find(doorTris, static_cast<std::uint16_t>(ti)) != doorTris.end();
					if (obstMap && obstMap->find(static_cast<std::uint16_t>(ti)) != obstMap->end()) {
						nt.isObstacle = true;
					}

					if (nt.isDoorPortal && a_wantPortals && a_out.doorMarkers.size() < 96) {
						a_out.doorMarkers.push_back({
							{ cx, cy, cz + 28.0f },
							UI::Tr("Door")
						});
					}

					if (a_wantPortals && a_out.portalEdges.size() < 400) {
						for (int e = 0; e < 3; ++e) {
							if (!nt.linkEdge[e]) continue;
							const std::uint16_t extraIdx = t.triangles[e];
							if (extraIdx >= nm->extraEdgeInfo.size()) continue;
							const std::uint16_t vaIdx = t.vertices[e];
							const std::uint16_t vbIdx = t.vertices[(e + 1) % 3];
							if (vaIdx >= verts.size() || vbIdx >= verts.size()) continue;
							const auto& va = verts[vaIdx].location;
							const auto& vb = verts[vbIdx].location;
							VisionNavPortalEdge pe{};
							pe.a[0] = va.x; pe.a[1] = va.y; pe.a[2] = va.z + 3.5f;
							pe.b[0] = vb.x; pe.b[1] = vb.y; pe.b[2] = vb.z + 3.5f;
							pe.edgeType = static_cast<std::uint32_t>(nm->extraEdgeInfo[extraIdx].type.get());
							a_out.portalEdges.push_back(pe);
							if (a_out.portalEdges.size() >= 400) break;
						}
					}

					allTris.push_back(nt);
				}

				// Cover lies on two of a triangle's edges, 6 bits each: height, then left and right side. (The mesh's
				// coverArray does not hold the two ends of an edge.)
				if (a_wantCover) {
					for (const auto& t : tris) {
						const auto bits = static_cast<std::uint16_t>(t.traversalFlags.underlying());
						for (int e = 0; e < 2 && a_out.coverEdges.size() < 400; ++e) {
							const auto cover = static_cast<std::uint32_t>(bits >> (e * 6)) & 0x3Fu;
							if ((cover & 0xFu) == 0 || t.vertices[e] >= verts.size() || t.vertices[e + 1] >= verts.size()) continue;
							const auto& va = verts[t.vertices[e]].location;
							const auto& vb = verts[t.vertices[e + 1]].location;
							const float mx = (va.x + vb.x) * 0.5f - a_playerPos.x;
							const float my = (va.y + vb.y) * 0.5f - a_playerPos.y;
							const float mz = (va.z + vb.z) * 0.5f - a_playerPos.z;
							if (mx * mx + my * my + mz * mz > maxDistSq) continue;

							VisionNavCoverEdge outCe{};
							outCe.a[0] = va.x; outCe.a[1] = va.y; outCe.a[2] = va.z + 2.5f;
							outCe.b[0] = vb.x; outCe.b[1] = vb.y; outCe.b[2] = vb.z + 2.5f;
							outCe.height = std::clamp(static_cast<float>(cover & 0xFu) * 16.0f, 16.0f, 240.0f);
							outCe.left = (cover & 0x10u) != 0;
							outCe.right = (cover & 0x20u) != 0;
							a_out.coverEdges.push_back(outCe);
						}
					}
				}
			}
		}

		if (allTris.size() > maxTris) {
			std::ranges::nth_element(allTris, allTris.begin() + static_cast<std::ptrdiff_t>(maxTris),
				[](const VisionNavTri& a, const VisionNavTri& b) { return a.distSq < b.distSq; });
			allTris.resize(maxTris);
		}
		// Draw furthest first so closer translucent polygons layer naturally on top
		std::ranges::sort(allTris, [](const VisionNavTri& a, const VisionNavTri& b) {
			return a.distSq > b.distSq;
		});
		a_out.triangles = std::move(allTris);
	}

	void NavMeshCollector::CollectSpatialVolumes(
		RE::TESObjectCELL*            a_playerCell,
		const RE::NiPoint3&           a_playerPos,
		float                         a_maxDist,
		std::vector<VisionVolumeBox>& a_out)
	{
		a_out.clear();
		const auto cells = GatherNearbyAttachedCells(a_playerPos, a_maxDist);
		const float maxDistSq = a_maxDist * a_maxDist;

		for (auto* cell : cells) {
			if (!cell) continue;
			auto* ld = cell->GetRuntimeData().loadedData;
			if (ld) {
				for (auto& item : ld->multiboundRefMap) {
					const auto* mbNode = item.second.get();
					if (!mbNode) continue;
					const auto* mb = mbNode->GetRuntimeData().multiBound.get();
					if (!mb || !mb->data) continue;

					const auto shapeType = mb->data->GetType();
					if (shapeType == 2) {
						const auto* obb = static_cast<const RE::BSMultiBoundOBB*>(mb->data.get());
						const float dx = obb->center.x - a_playerPos.x;
						const float dy = obb->center.y - a_playerPos.y;
						const float dz = obb->center.z - a_playerPos.z;
						if (dx * dx + dy * dy + dz * dz > maxDistSq * 2.25f) continue;

						VisionVolumeBox box{};
						box.center[0] = obb->center.x;
						box.center[1] = obb->center.y;
						box.center[2] = obb->center.z;
						box.halfExtents[0] = std::max(obb->size.x, 8.0f);
						box.halfExtents[1] = std::max(obb->size.y, 8.0f);
						box.halfExtents[2] = std::max(obb->size.z, 8.0f);
						for (int r = 0; r < 3; ++r) {
							for (int c = 0; c < 3; ++c) {
								box.rot[r][c] = obb->rotation.entry[r][c];
							}
						}
						if (auto refPtr = item.first.get(); refPtr) {
							const bool isRoom = refPtr->extraList.HasType<RE::ExtraRoomRefData>();
							box.kind = isRoom ? 0 : 1;
							box.label = std::format("{}: {}", isRoom ? UI::Tr("Room") : UI::Tr("Volume"),
								FormUtils::GetDisplayName(refPtr.get()));
						} else {
							box.kind = 0;
							box.label = UI::Tr("Volume");
						}
						a_out.push_back(std::move(box));
					} else if (shapeType == 1) {
						const auto* aabb = static_cast<const RE::BSMultiBoundAABB*>(mb->data.get());
						const float dx = aabb->center.x - a_playerPos.x;
						const float dy = aabb->center.y - a_playerPos.y;
						const float dz = aabb->center.z - a_playerPos.z;
						if (dx * dx + dy * dy + dz * dz > maxDistSq * 2.25f) continue;

						VisionVolumeBox box{};
						box.center[0] = aabb->center.x;
						box.center[1] = aabb->center.y;
						box.center[2] = aabb->center.z;
						box.halfExtents[0] = std::max(aabb->size.x, 8.0f);
						box.halfExtents[1] = std::max(aabb->size.y, 8.0f);
						box.halfExtents[2] = std::max(aabb->size.z, 8.0f);
						box.rot[0][0] = 1.0f; box.rot[1][1] = 1.0f; box.rot[2][2] = 1.0f;
						box.kind = 0;
						box.label = UI::Tr("Volume");
						if (auto refPtr = item.first.get(); refPtr) {
							box.label = std::format("{}: {}", UI::Tr("Volume"), FormUtils::GetDisplayName(refPtr.get()));
						}
						a_out.push_back(std::move(box));
					}
					if (a_out.size() >= 64) break;
				}
			}
		}

		// Also scan reference-based Primitives, Occlusion Planes & Room/Portal volumes in range
		if (auto* tes = RE::TES::GetSingleton(); tes) {
			if (auto* player = RE::PlayerCharacter::GetSingleton(); player) {
				tes->ForEachReferenceInRange(player, a_maxDist, [&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
					if (!a_ref || a_ref->IsDeleted() || a_out.size() >= 128) {
						return a_out.size() >= 128 ? RE::BSContainer::ForEachResult::kStop : RE::BSContainer::ForEachResult::kContinue;
					}
					const bool hasPrim = a_ref->extraList.HasType<RE::ExtraPrimitive>();
					const bool hasOcc = a_ref->extraList.HasType<RE::ExtraOcclusionPlaneRefData>() ||
					                    a_ref->extraList.HasType<RE::ExtraOcclusionShape>();
					const bool hasRoom = a_ref->extraList.HasType<RE::ExtraRoomRefData>();
					if (!hasPrim && !hasOcc && !hasRoom) {
						return RE::BSContainer::ForEachResult::kContinue;
					}

					const auto bMin = a_ref->GetBoundMin();
					const auto bMax = a_ref->GetBoundMax();
					const float s = std::max(a_ref->GetScale(), 0.01f);
					float hx = (bMax.x - bMin.x) * 0.5f * s;
					float hy = (bMax.y - bMin.y) * 0.5f * s;
					float hz = (bMax.z - bMin.z) * 0.5f * s;
					if (hx < 4.0f && hy < 4.0f && hz < 4.0f) {
						hx = hy = hz = 32.0f;
					}

					const RE::NiPoint3 localMid{
						(bMin.x + bMax.x) * 0.5f * s,
						(bMin.y + bMax.y) * 0.5f * s,
						(bMin.z + bMax.z) * 0.5f * s
					};
					RE::NiMatrix3 rotMat{};
					if (const auto* n = a_ref->Get3D(); n) {
						rotMat = n->world.rotate;
					} else {
						const auto ang = a_ref->GetAngle();
						rotMat.SetEulerAnglesXYZ(ang.x, ang.y, ang.z);
					}
					const auto p = a_ref->GetPosition();
					VisionVolumeBox box{};
					box.center[0] = p.x + rotMat.entry[0][0] * localMid.x + rotMat.entry[0][1] * localMid.y + rotMat.entry[0][2] * localMid.z;
					box.center[1] = p.y + rotMat.entry[1][0] * localMid.x + rotMat.entry[1][1] * localMid.y + rotMat.entry[1][2] * localMid.z;
					box.center[2] = p.z + rotMat.entry[2][0] * localMid.x + rotMat.entry[2][1] * localMid.y + rotMat.entry[2][2] * localMid.z;
					box.halfExtents[0] = std::max(hx, 6.0f);
					box.halfExtents[1] = std::max(hy, 6.0f);
					box.halfExtents[2] = std::max(hz, 6.0f);
					for (int r = 0; r < 3; ++r) {
						for (int c = 0; c < 3; ++c) {
							box.rot[r][c] = rotMat.entry[r][c];
						}
					}
					box.kind = hasOcc ? 1 : (hasRoom ? 0 : 2);
					box.label = std::format("{}: {}",
						hasOcc ? UI::Tr("Occlusion plane") : (hasRoom ? UI::Tr("Room") : UI::Tr("Trigger")),
						FormUtils::GetDisplayName(a_ref));
					a_out.push_back(std::move(box));
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
		}
		(void)a_playerCell;
	}
}