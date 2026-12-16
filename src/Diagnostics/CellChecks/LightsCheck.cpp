#include "Diagnostics/CellChecks.h"

namespace Krypton::Diagnostics::CellChecks
{
	using UI::TrF;
	using UI::TrN;

	namespace
	{
		// The engine lights a surface with at most 4 shadow-casting and about 7 lights in total;
		// past that, lights flicker on and off as the camera moves.
		constexpr int   kMaxShadowLights = 4;
		constexpr int   kMaxLights = 7;
		constexpr float kOverlapFactor = 0.92f;  // radii have soft edges

		struct LightInfo
		{
			const ScannedRef* ref;
			float             radius;
			bool              shadow;
		};
	}

	void Lights(const CellScan& a_scan, CellReport& a_report)
	{
		std::vector<LightInfo> lights;
		for (const auto& r : a_scan.refs) {
			const auto* light = r.active && r.base ? r.base->As<RE::TESObjectLIGH>() : nullptr;
			if (!light) {
				continue;
			}
			float radius = static_cast<float>(light->data.radius);
			if (const auto* extra = r.ref->extraList.GetByType<RE::ExtraRadius>(); extra) {
				radius += extra->radius;
			}
			const bool shadow = light->data.flags.any(RE::TES_LIGHT_FLAGS::kOmniShadow, RE::TES_LIGHT_FLAGS::kHemiShadow,
				RE::TES_LIGHT_FLAGS::kSpotShadow);
			lights.push_back({ &r, std::max(radius, 1.0f), shadow });
		}
		a_report.lights = lights.size();

		std::size_t added = 0;
		for (std::size_t i = 0; i < lights.size() && added < kMaxIssuesPerCheck; ++i) {
			int shadows = lights[i].shadow ? 1 : 0;
			int total = 1;
			for (std::size_t j = 0; j < lights.size(); ++j) {
				if (i != j && lights[i].ref->pos.GetDistance(lights[j].ref->pos) < (lights[i].radius + lights[j].radius) * kOverlapFactor) {
					++total;
					shadows += lights[j].shadow ? 1 : 0;
				}
			}
			const bool shadowFail = lights[i].shadow && shadows > kMaxShadowLights;
			if (!shadowFail && total <= kMaxLights) {
				continue;
			}
			a_report.issues.push_back(MakeIssue(*lights[i].ref, shadowFail ? Severity::Critical : Severity::Warning, TrN("Light overlap"),
				{}, TrF("{} shadow lights and {} lights in total overlap here (the game handles {} and {}): lights will flicker.",
						shadows, total, kMaxShadowLights, kMaxLights)));
			++added;
		}
	}
}
