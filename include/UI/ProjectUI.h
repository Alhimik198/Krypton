#pragma once

// Projects in the panel: which one is in use (toolbar), what can be done with one, and the export window. Render thread.

namespace Krypton::UI::ProjectUI
{
	void DrawPicker();                               // toolbar: "Project: name", opens the list
	void DrawActions(const std::string& a_project);  // buttons for one project
	void OpenExport(const std::string& a_project);
	void DrawWindows();
	bool IsOpen();  // a window or question of this file has the panel
}
