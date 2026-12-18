#pragma once

#include "Building/Clearance.h"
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
			float pitchDeg{ 0.0f };    // tilt around X / Y (ignored while following the slope)
			float rollDeg{ 0.0f };
			float scale{ 1.0f };
			float lift{ 0.0f };        // extra height above the surface
			float reach{ 1200.0f };    // farthest placement distance from the camera
			bool  snap{ false };       // grid and 15 degree steps
			bool  alignToSurface{ false };
			bool  snapToObjects{ true };  // line faces up with nearby objects while following the mouse
			// Pinned: the object stops following the mouse and stays at anchor + offset, so it can be
			// fine-tuned with the keys / the adjust window before placing.
			bool         pinned{ false };
			RE::NiPoint3 anchor{};
			RE::NiPoint3 anchorUp{ 0.0f, 0.0f, 1.0f };
			bool         anchorOnSurface{ false };
			RE::NiPoint3 offset{};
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
			RE::NiPoint3 surfacePos{};  // where the object rests before lift / offset (the pin anchor)
			RE::NiPoint3 up{ 0.0f, 0.0f, 1.0f };
			RE::NiPoint3 viewFwd{ 0.0f, 1.0f, 0.0f };  // horizontal view direction (arrow keys move along it)
			RE::FormID   snapRef{ 0 };      // the object it lined up with
			RE::NiPoint3 snapDelta{};       // how far snapping moved it
			RE::FormID   overlapRef{ 0 };   // an object its box runs into
			RE::FormID   overlapBase{ 0 };
			bool         onNavmesh{ false };  // NPCs walk where it stands
			bool         cursorHit{ false };  // a surface is under the cursor (ruler points)
			RE::NiPoint3 cursorPos{};
			RE::NiPoint3 hoverSize{};  // width, depth, height of the object under the cursor (its bounds, scaled)
		};

		// Ruler (render thread): M turns it on; clicks then set its two ends instead of placing.
		struct Ruler
		{
			bool         on{ false };
			int          points{ 0 };  // 0: none yet, 1: first end set (the other follows the cursor), 2: both
			RE::NiPoint3 a{};
			RE::NiPoint3 b{};
		};
		Ruler GetRuler() const;
		void  SetRuler(bool a_on);

		Params GetParams() const;
		Result GetResult() const;
		void   EditParams(const std::function<void(Params&)>& a_fn);  // any thread

		// Any thread.
		void SetPinned(bool a_pin);  // pin at the current pose / let it follow the mouse again
		void ResetPose();            // turn, tilt, scale, lift and offset back to zero
		void RequestPlace();         // place the object in hand where it is now
		void Nudge(float a_forward, float a_right, float a_up);  // move the pinned object, camera-relative
		void DropToFloor();          // pin it resting on the highest support under its footprint

		// Render thread, every overlay frame while active. Reads mouse / keys, queues the ray and the
		// actions. Returns true: the scene click / wheel belongs to build mode.
		bool Frame(float a_mouseX, float a_mouseY, float a_viewW, float a_viewH, bool a_canInteract, bool a_freeLook);

		// Main thread.
		void OnGameLoad();

	private:
		BuildMode() = default;

		void Tick(float a_mx, float a_my, float a_vw, float a_vh);
		void PlaceCurrent();
		void CopyHovered();
		void RemoveHovered();
		void FavoriteHovered();
		void Message(std::string a_text);  // shown as a toast on the next frame (English, translated there)

		std::atomic<bool>       active_{ false };
		std::atomic<RE::FormID> base_{ 0 };
		std::atomic<bool>       tickPending_{ false };

		mutable std::mutex mutex_;
		Params             params_;
		Result             result_;
		std::string        message_;
		Ruler              ruler_;

		void DropNow();

		GhostModel ghost_;      // main thread
		Neighbors  neighbors_;  // main thread

		// Navmesh check, redone when the object moves (main thread).
		RE::NiPoint3 navCheckedAt_{};
		RE::FormID   navCheckedBase_{ 0 };
		bool         navUnder_{ false };
	};
}
