#pragma once

#include "Vision/VisionConfig.h"
#include "Vision/VisionData.h"

namespace Krypton::Vision
{
	class VisionRenderer
	{
	public:
		static void Render(
			const VisionFrameData&      a_data,
			const VisionSettings& a_cfg,
			float                       a_viewW,
			float                       a_viewH,
			bool                        a_panelOpen,
			RE::FormID                  a_selected);

		// The sound source, light or marker drawn under this screen point in the last frame, or 0.
		static RE::FormID MarkerAt(float a_x, float a_y);

		static std::uint64_t GetLastRenderUs() noexcept;
		static int           GetLastVtxCount() noexcept;
	};
}