#pragma once

#include "Diagnostics/CellAudit.h"

// The individual cell checks (src/Diagnostics/CellChecks/*.cpp). Each one reads the scan and adds
// issues (and counters) to the report. Register a new one in kChecks in CellAudit.cpp.

namespace Krypton::Diagnostics::CellChecks
{
	inline constexpr std::size_t kMaxIssuesPerCheck = 250;

	void Files(const CellScan& a_scan, CellReport& a_report);      // missing models / textures, shader setup
	void Lights(const CellScan& a_scan, CellReport& a_report);     // too many overlapping (shadow) lights
	void NavMesh(const CellScan& a_scan, CellReport& a_report);    // missing / deleted / overlapping triangles
	void Doors(const CellScan& a_scan, CellReport& a_report);      // broken, one-way, no NavMesh nearby
	void Hazards(const CellScan& a_scan, CellReport& a_report);    // links to deleted refs, stacked duplicates

	// Issue for a scanned reference.
	inline Issue MakeIssue(const ScannedRef& a_ref, Severity a_sev, const char* a_category, std::string a_path, std::string a_detail)
	{
		return Issue{ a_sev, a_category, a_ref.id, a_ref.name, a_ref.plugin, std::move(a_path), std::move(a_detail) };
	}
}
