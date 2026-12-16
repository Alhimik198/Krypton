#pragma once

// Build mode UI: the "Build" section (object catalog, recent objects, placed objects, settings),
// the toolbar switch and the on-screen hint bar shown while build mode is on.

namespace Krypton::UI
{
	void RegisterBuildPanels();

	namespace BuildHud
	{
		void Draw();  // render thread, while build mode is on
	}

	// "EditorID" (or name) of a base object from the build catalog; render-thread safe.
	std::string BuildLabel(RE::FormID a_base);
}
