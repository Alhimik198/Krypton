#pragma once

#include "Building/GhostModel.h"

namespace Krypton::Building
{
	// Build mode: the chosen base object follows the mouse as a see-through preview resting on the
	// surface under the cursor; a click places it (PlacementStore). Input is read on the render
	// thread (ImGui), the ray and the preview run on the main thread.
	class BuildMode
	{
	public:
		static BuildMode* GetSingleton();

		void       SetActive(bool a_active);  // any thread
		bool       IsActive() const { return active_.load(); }
		void       SelectBase(RE::FormID a_base);  // any thread; also turns build mode on
		RE::FormID Base() const { return base_.load(); }

		struct Params
		{
			float yawDeg{ 0.0f };
			float lift{ 0.0f };        // extra height above the surface
			float reach{ 1200.0f };    // farthest placement distance from the camera
			bool  snap{ false };       // grid and 15 degree steps
			bool  alignToSurface{ false };
		};
		struct Result
		{
			bool         onSurface{ false };
			bool         hasPose{ false };
			RE::NiPoint3 pos{};
			RE::NiPoint3 rotDeg{};
			RE::FormID   hoverRef{ 0 };
			RE::FormID   hoverBase{ 0 };
			bool         hoverPlaced{ false };  // the object under the cursor was placed with Krypton
			bool         hasModel{ false };
		};

		Params GetParams() const;
		Result GetResult() const;

		// Render thread, every overlay frame while active. Reads mouse / keys, queues the ray and the
		// actions. Returns true: the scene click / wheel belongs to build mode.
		bool Frame(float a_mouseX, float a_mouseY, float a_viewW, float a_viewH, bool a_canInteract, bool a_freeLook);

		// Main thread.
		void OnGameLoad();

	private:
		BuildMode() = default;

		void EditParams(const std::function<void(Params&)>& a_fn);
		void Tick(float a_mx, float a_my, float a_vw, float a_vh);
		void PlaceCurrent();
		void CopyHovered();
		void RemoveHovered();
		void Message(std::string a_text);  // shown as a toast on the next frame (English, translated there)

		std::atomic<bool>       active_{ false };
		std::atomic<RE::FormID> base_{ 0 };
		std::atomic<bool>       tickPending_{ false };

		mutable std::mutex mutex_;
		Params             params_;
		Result             result_;
		std::string        message_;

		GhostModel ghost_;  // main thread
	};
}
