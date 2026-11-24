#pragma once

#include "Preview/PreviewSession.h"

namespace Krypton::UI::ObjectOverview
{
	struct ObjectEffectCounts
	{
		int variants{ 0 };
		int transform{ 0 };
		int light{ 0 };
		int vfx{ 0 };
		int material{ 0 };
		int shader{ 0 };
		int sound{ 0 };
		int total{ 0 };
	};

	// Computes per-section and total active/unsaved overrides and effects on the inspected object.
	ObjectEffectCounts GetObjectEffectCounts(const Preview::SessionSnapshot& a_snap);

	// Total number of active/unsaved overrides and effects on the currently inspected object.
	int CountObjectEffects(const Preview::SessionSnapshot& a_snap);

	// Draws the unified Global Object Overview tab showing every effect applied to the target,
	// with per-item Enable/Disable and Remove controls plus batch Save All / Stop Preview.
	void DrawObjectOverviewTab(const Preview::SessionSnapshot& a_snap);
}
