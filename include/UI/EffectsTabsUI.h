#pragma once

#include "Preview/PreviewSession.h"

namespace Krypton::UI::EffectsTabs
{
	void DrawTransformTab(const Preview::SessionSnapshot& a_snap);
	void DrawEnbLightTab(const Preview::SessionSnapshot& a_snap);
	void DrawVfxTab(const Preview::SessionSnapshot& a_snap);
	void DrawMaterialsTab(const Preview::SessionSnapshot& a_snap);
	void DrawTexturesTab(const Preview::SessionSnapshot& a_snap);  // shares the material rule
	void DrawShadersTab(const Preview::SessionSnapshot& a_snap);
	void DrawSoundsTab(const Preview::SessionSnapshot& a_snap);
}
