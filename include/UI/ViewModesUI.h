#pragma once

// View modes UI: the "View modes" section (which modes are on, their filters, options and legends),
// its toolbar switch, and the modes that Krypton draws itself. Settings: Vision/VisionConfig.h.

namespace Krypton::Preview
{
	struct SessionSnapshot;
}

namespace Krypton::Vision
{
	struct VisionFrameData;
	struct VisionSettings;
}

namespace Krypton::UI
{
	struct PanelContext;

	void RegisterViewModePanels();

	// Opens the section with one mode's settings unfolded (quick links from other sections).
	void OpenViewMode(int a_mode);  // Vision::VisionMode as int

	// The modes over the scene. Render thread.
	namespace ViewModes
	{
		// Every game frame, also when nothing is drawn: starts and stops what the modes need.
		// a_onScreen: the world itself can be seen (panel open, or no pause, menu or loading screen).
		void Tick(bool a_panelOpen, bool a_onScreen);
		void Draw(const Preview::SessionSnapshot& a_snap, float a_viewW, float a_viewH, bool a_panelOpen);
		// The sound source, light or marker of the shown modes under this screen point, or 0.
		RE::FormID MarkerAt(float a_x, float a_y);
	}

	namespace Radar
	{
		void Draw(const Vision::VisionFrameData& a_frame, const Vision::VisionSettings& a_cfg, const PanelContext& a_ctx, bool a_panelOpen);
	}

	// The list inside the Sounds mode's settings.
	namespace SoundFinder
	{
		void Draw(const PanelContext& a_ctx, const Vision::VisionFrameData& a_frame);
	}

	// Plugin colors: objects near the player glow in the color of their plugin. Render thread.
	namespace PluginHighlight
	{
		void DrawOptions();  // rows inside the mode's settings
		void DrawOverlay(float a_viewW, float a_viewH);
		// Every frame, also when nothing is drawn: takes the glow off once the mode is no longer shown.
		void ReleaseIfOff(bool a_panelOpen);

		struct Glowing
		{
			RE::FormID   ref{ 0 };
			std::string  plugin;
			RE::NiPoint3 pos{};
			float        dist{ 0.0f };
		};
		std::vector<Glowing> Found();  // any thread: what the last collection lit, nearest first
	}
}
