#pragma once

#include "Preview/PreviewSession.h"

namespace Krypton::UI
{
	class InspectorUI
	{
	public:
		static void Render();
		static void RegisterSections();  // render thread; done by the first Render at the latest

		// Toggle key / [X]: closes the panel, asking first when there are unsaved previews.
		// Thread-safe (sets a flag picked up by the next Render).
		static void RequestClose();

		// Runs a_switch now, or after asking "save / discard" when the current object has unsaved
		// previews (switching objects would otherwise throw them away silently). Render thread.
		static void GuardedSwitch(const Preview::SessionSnapshot& a_snap, std::function<void()> a_switch);

		static bool HasUnsaved(const Preview::SessionSnapshot& a_snap);

		// The part of the screen between the bars and docks: left, top, right, bottom. Render thread.
		static ImVec4 FreeArea();
	};
}
