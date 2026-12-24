#pragma once

// View modes UI: the "View modes" section (which modes are on, their filters, options and legends),
// its toolbar switch, and the modes that Krypton draws itself. Settings: Vision/VisionConfig.h.

namespace Krypton::UI
{
	void RegisterViewModePanels();

	// Opens the section with one mode's settings unfolded (quick links from other sections).
	void OpenViewMode(int a_mode);  // Vision::VisionMode as int

	// Plugin colors: objects near the player glow in the color of their plugin. Render thread.
	namespace PluginHighlight
	{
		void DrawOptions();  // rows inside the mode's settings
		void DrawOverlay(float a_viewW, float a_viewH);
		// Every frame, also when nothing is drawn: takes the glow off once the mode is no longer shown.
		void ReleaseIfOff(bool a_panelOpen);
	}
}
