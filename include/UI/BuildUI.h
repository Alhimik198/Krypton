#pragma once

// Build mode UI: the "Build" section (object catalog, recent objects, placed objects, settings),
// the toolbar switch and the on-screen hint bar shown while build mode is on.

namespace Krypton::UI
{
	struct PanelContext;

	void RegisterBuildPanels();
	void ShowPlacedObjects(const std::string& a_project);  // opens Build > Placed, filtered; empty: all

	namespace BuildHud
	{
		void Draw();  // render thread, while build mode is on
	}

	// Space in build mode: a search box at the mouse to take another object. Render thread.
	namespace BuildQuick
	{
		void Draw();
		bool IsOpen();
	}

	namespace BuildSave
	{
		// "Unsaved edits" line with Save / Revert, and the save window it opens. Render thread.
		void DrawBar();
		void DrawDialog();
		bool IsOpen();
	}

	// Over the scene while building: radii of the object in hand and the ruler. Render thread.
	namespace BuildOverlay
	{
		void Draw(float a_viewW, float a_viewH);
	}

	// "EditorID" (or name) of a base object from the build catalog; render-thread safe.
	std::string BuildLabel(RE::FormID a_base);
}
