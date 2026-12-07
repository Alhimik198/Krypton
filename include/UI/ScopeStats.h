#pragma once

namespace Krypton::UI
{
	// How many loaded references a rule would touch, so scope choices can say "≈ N objects".
	// Counted on the main thread (TES::ForEachReference) once per inspected reference.
	struct ScopeCounts
	{
		bool ready{ false };
		int  sameBase{ 0 };   // loaded refs sharing the base form (including the target)
		int  sameModel{ 0 };  // loaded refs whose base uses the same NIF
	};

	ScopeCounts GetScopeCounts(RE::FormID a_refID);  // render thread; schedules a count when needed
}
