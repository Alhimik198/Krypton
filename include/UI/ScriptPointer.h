#pragma once

// A pointer and a keyboard of Krypton's own for scripts (API/SpfUiCommands.cpp): events for ImGui alone, one
// step a frame, only while the panel is open. Windows' cursor is neither moved nor pressed and the game sees
// nothing. The player's mouse has the pointer back once it moves, or after half a minute. Drawing thread.

namespace Krypton::UI
{
	class ScriptPointer
	{
	public:
		struct Step
		{
			std::optional<ImVec2> pos;           // of the screen, 0..1
			int                   button{ -1 };  // 0 left, 1 right, 2 middle
			bool                  down{ false };
			float                 wheel{ 0.0f };
			std::string           text;
			ImGuiKey              key{ ImGuiKey_None };  // down as `down` says
			std::optional<int>    mods;                  // ImGuiMod_ bits held from this step on
		};
		struct State
		{
			ImVec2        pos{};           // 0..1
			std::string   window;          // under the pointer; empty: the scene
			std::uint32_t item{ 0 }, active{ 0 };  // ImGui's ids
			bool          textField{ false };
			bool          popup{ false };
		};

		static ScriptPointer* GetSingleton();

		void         Queue(std::vector<Step> a_steps);
		bool         Busy() const { return !steps_.empty() || settle_ > 0; }
		bool         Held() const { return held_.load(std::memory_order_relaxed); }  // any thread
		const State& Get() const { return state_; }

		// Before ImGui::NewFrame. True: the pointer is the script's this frame, the real mouse is left out.
		bool Drive(ImGuiIO& a_io, bool a_visible, HWND a_window);
		void Read();     // before ImGui::Render
		void Release();  // lets go at the next frame

	private:
		void LetGo(ImGuiIO& a_io);

		std::atomic<bool>                     held_{ false };
		std::deque<Step>                      steps_;
		State                                 state_;
		int                                   settle_{ 0 };  // frames left until a click shows its effect
		std::array<bool, 3>                   down_{};
		std::vector<ImGuiKey>                 keys_;
		int                                   mods_{ 0 };
		POINT                                 real_{};
		std::chrono::steady_clock::time_point until_{};
	};
}
