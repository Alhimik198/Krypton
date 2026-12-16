#pragma once

#include "Diagnostics/AuditTypes.h"
#include "UI/PanelRegistry.h"

// Sections built on the diagnostics: "Files" and "Mod rules" for the selected object, "Cell check"
// for the player's cell. Each lives in its own file under src/UI/Diagnostics and registers itself
// through RegisterDiagnosticsPanels().

namespace Krypton::UI::Diagnostics
{
	void RegisterDiagnosticsPanels();

	void RegisterFilesPanel();
	void RegisterRulesPanel();
	void RegisterCellCheckPanel();

	// Shared widgets.
	ImVec4 SeverityColor(Krypton::Diagnostics::Severity a_severity);
	// Table of issues with severity filter chips. a_selectable: rows with a reference get a "Select"
	// button (off when the issues are all about the selected object).
	void DrawIssueTable(const char* a_id, const std::vector<Krypton::Diagnostics::Issue>& a_issues, const PanelContext& a_ctx, float a_height,
		bool a_selectable);
	// Selects the reference (asking first when there are unsaved changes).
	void SelectReference(const PanelContext& a_ctx, RE::FormID a_ref);
}
