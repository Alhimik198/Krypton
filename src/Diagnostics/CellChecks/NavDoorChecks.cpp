#include "Diagnostics/CellChecks.h"
#include "Utils/FormUtils.h"

namespace Krypton::Diagnostics::CellChecks
{
	using UI::Tr;
	using UI::TrF;
	using UI::TrN;

	namespace
	{
		constexpr float kDoorNavRadius = 280.0f;  // a NavMesh triangle this close lets NPCs use the door
		constexpr float kDoorNavHeight = 140.0f;

		Issue CellIssue(const CellScan& a_scan, const CellReport& a_report, Severity a_sev, const char* a_cat, std::string a_detail)
		{
			return Issue{ a_sev, a_cat, 0, a_report.cellName,  // about the cell, not a reference
				a_scan.cellChain.empty() ? std::string{} : a_scan.cellChain.back(), {}, std::move(a_detail) };
		}
	}

	void NavMesh(const CellScan& a_scan, CellReport& a_report)
	{
		if (a_scan.interior && a_scan.navCenters.empty()) {
			a_report.issues.push_back(CellIssue(a_scan, a_report, Severity::Critical, TrN("NavMesh"),
				Tr("This interior has no NavMesh: followers and NPCs cannot walk here.")));
		}
		if (a_scan.deletedTris > 0 || a_scan.overlappingTris > 0) {
			a_report.issues.push_back(CellIssue(a_scan, a_report, Severity::Warning, TrN("NavMesh"),
				TrF("{} deleted and {} overlapping NavMesh triangles in {} NavMeshes.", a_scan.deletedTris, a_scan.overlappingTris, a_scan.navMeshes)));
		}
	}

	void Doors(const CellScan& a_scan, CellReport& a_report)
	{
		std::size_t added = 0;
		for (const auto& r : a_scan.refs) {
			const auto* tp = r.active ? r.ref->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
			if (!tp || !tp->teleportData || added >= kMaxIssuesPerCheck) {
				continue;
			}
			++a_report.doors;
			const auto dest = tp->teleportData->linkedDoor.get();
			if (!dest || dest->IsDeleted()) {
				a_report.issues.push_back(MakeIssue(r, Severity::Critical, TrN("Load door"), {}, Tr("The door leads nowhere: its target door is missing or deleted.")));
				++added;
			} else {
				const auto* back = dest->extraList.GetByType<RE::ExtraTeleport>();
				const auto  backDoor = back && back->teleportData ? back->teleportData->linkedDoor.get() : RE::TESObjectREFRPtr{};
				const auto  backID = backDoor ? backDoor->GetFormID() : 0;
				if (backID != r.id) {
					a_report.issues.push_back(MakeIssue(r, Severity::Warning, TrN("Load door"), {},
						TrF("One-way door: target {} leads back to {} instead of this door.", FormUtils::FormatHexFormID(dest->GetFormID()),
							FormUtils::FormatHexFormID(backID))));
					++added;
				}
			}
			if (!a_scan.navCenters.empty()) {
				const bool reachable = std::ranges::any_of(a_scan.navCenters, [&](const RE::NiPoint3& c) {
					const float dx = c.x - r.pos.x;
					const float dy = c.y - r.pos.y;
					return dx * dx + dy * dy <= kDoorNavRadius * kDoorNavRadius && std::abs(c.z - r.pos.z) <= kDoorNavHeight;
				});
				if (!reachable) {
					a_report.issues.push_back(MakeIssue(r, Severity::Warning, TrN("Load door"), {},
						TrF("No NavMesh within {} units of the door: NPCs cannot use it.", static_cast<int>(kDoorNavRadius))));
					++added;
				}
			}
		}
	}
}
