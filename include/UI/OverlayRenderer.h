#pragma once

namespace Krypton::UI
{
	// Draws the ImGui overlay from inside the game's own render pipeline
	// (BSGraphics::Renderer::End + 0x9) so it composes cleanly with upscalers,
	// ENB and ReShade. Opening the overlay immediately switches mouse & keyboard
	// focus to the panel until closed by the same toggle hotkey or the X button.
	class OverlayRenderer
	{
	public:
		static OverlayRenderer* GetSingleton();

		// Hooked from SKSEPluginLoad, before other plugins' kDataLoaded hooks on the same call: the
		// hook installed first runs innermost, so Krypton draws last, above HUD overlays such as
		// EleriumUI. Until Activate() (kDataLoaded) the hook only passes the call on.
		void Install();
		void Activate() { active_.store(true, std::memory_order_release); }
		ID3D11DeviceContext* GetContext() const { return context_; }  // render thread (ImGui draw callbacks)
		ID3D11Device*        GetDevice() const { return device_; }
		bool IsInstalled() const { return hookInstalled_; }

		void SetVisible(bool a_visible);
		bool IsVisible() const { return visible_.load(); }

		// Thread-safe wheel accumulation from DirectInput hook -> render thread.
		void AddMouseWheel(float a_delta);

		// Main-thread control locking via RE::ControlMap::ToggleControls.
		void LockGameControls(bool a_lock);

		// Free look: while the right mouse button is held over the scene, the game gets mouse and
		// keyboard back (walk / look around) and the panel stays open. Main thread only.
		void SetFreeLook(bool a_on);
		bool IsFreeLook() const { return freeLook_.load(); }
		bool IsMouseOverUi() const { return mouseOverUi_.load(); }
		void ResetGameControlsOnLoad();

	private:
		OverlayRenderer() = default;

		struct EndFrameHook
		{
			static void thunk(std::uint32_t a_windowID);
			static inline REL::Relocation<decltype(thunk)> orig;
		};

		static LRESULT CALLBACK WndProcHook(HWND a_hwnd, UINT a_msg, WPARAM a_wParam, LPARAM a_lParam);

		bool InitImGui();
		void RenderFrame();
		void SaveUiIniAsync();  // needs the Krypton ImGui context current
		void LogDiagnostics(const char* a_stage);

		class ScopedContext
		{
		public:
			explicit ScopedContext(ImGuiContext* a_ours);
			~ScopedContext();
			ScopedContext(const ScopedContext&) = delete;
			ScopedContext& operator=(const ScopedContext&) = delete;

		private:
			ImGuiContext* previous_{ nullptr };
			bool          switched_{ false };
		};

		static inline WNDPROC origWndProc_{ nullptr };

		std::filesystem::path uiIniPath_;
		bool          hookInstalled_{ false };
		std::atomic<bool> active_{ false };
		bool          imguiInitialized_{ false };
		ImGuiContext* imguiContext_{ nullptr };
		int           imguiInitFailures_{ 0 };  // backend init failures; gives up after kMaxImGuiInitFailures

		std::atomic<bool>          visible_{ false };
		std::atomic<bool>          diagRequested_{ false };
		std::atomic<float>         pendingWheel_{ 0.0f };
		std::atomic<bool>          freeLook_{ false };
		std::atomic<bool>          mouseOverUi_{ false };
		std::atomic<bool>          flashTickPending_{ false };
		std::atomic<bool>          scrollTickPending_{ false };
		std::uint32_t              disabledControlFlags_{ 0 };

		std::atomic<std::uint64_t> frameCount_{ 0 };
		std::atomic<std::uint64_t> renderCount_{ 0 };
		std::uint64_t              lastDiagFrame_{ 0 };
		int                        lastVtxCount_{ 0 };
		UINT                       targetWidth_{ 0 };
		UINT                       targetHeight_{ 0 };
		bool                       usedFallbackRTV_{ false };

		HWND                 hwnd_{ nullptr };
		ID3D11Device*        device_{ nullptr };
		ID3D11DeviceContext* context_{ nullptr };

		std::chrono::steady_clock::time_point effectStartTime_{ std::chrono::steady_clock::now() };
		std::chrono::steady_clock::time_point lastAnimTick_{};
		std::chrono::steady_clock::time_point lastCondTick_{};
		std::chrono::steady_clock::time_point lastFreshTick_{};
		std::atomic<bool>                     animTickPending_{ false };
		std::atomic<bool>                     condTickPending_{ false };
	};
}
