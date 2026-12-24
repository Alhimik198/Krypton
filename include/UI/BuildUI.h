#pragma once

// Build mode UI: the "Build" section (object catalog, recent objects, placed objects, settings),
// the toolbar switch and the on-screen hint bar shown while build mode is on.

namespace Krypton::UI
{
	struct PanelContext;

	void RegisterBuildPanels();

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

	// Navmesh and sound layers over the world (World/WorldLayers.h). Render thread.
	namespace WorldLayers
	{
		void DrawSection(const PanelContext& a_ctx);
		void DrawOverlay(float a_viewW, float a_viewH);
	}

	// "EditorID" (or name) of a base object from the build catalog; render-thread safe.
	std::string BuildLabel(RE::FormID a_base);
}
