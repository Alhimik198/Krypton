#include "UI/ScriptPointer.h"

#include <imgui_internal.h>

namespace Krypton::UI
{
	namespace
	{
		constexpr std::array kMods{ ImGuiMod_Ctrl, ImGuiMod_Shift, ImGuiMod_Alt };
	}

	ScriptPointer* ScriptPointer::GetSingleton()
	{
		static ScriptPointer s;
		return &s;
	}

	void ScriptPointer::Queue(std::vector<Step> a_steps)
	{
		if (!Held()) {
			::GetCursorPos(&real_);
		}
		held_.store(true, std::memory_order_relaxed);
		until_ = std::chrono::steady_clock::now() + 30s;
		settle_ = 3;
		for (auto& s : a_steps) {
			steps_.push_back(std::move(s));
		}
	}

	void ScriptPointer::Release() { until_ = {}; }

	void ScriptPointer::LetGo(ImGuiIO& a_io)
	{
		for (int b = 0; b < 3; ++b) {
			if (std::exchange(down_[static_cast<std::size_t>(b)], false)) {
				a_io.AddMouseButtonEvent(b, false);
			}
		}
		for (const auto k : keys_) {
			a_io.AddKeyEvent(k, false);
		}
		keys_.clear();
		for (const auto m : kMods) {
			if (mods_ & m) {
				a_io.AddKeyEvent(m, false);
			}
		}
		mods_ = 0;
		steps_.clear();
		settle_ = 0;
		held_.store(false, std::memory_order_relaxed);
	}

	bool ScriptPointer::Drive(ImGuiIO& a_io, bool a_visible, HWND a_window)
	{
		if (!Held()) {
			return false;
		}
		POINT      now{};
		const bool moved = steps_.empty() && ::GetForegroundWindow() == a_window && ::GetCursorPos(&now) &&
		                   (std::abs(now.x - real_.x) > 3 || std::abs(now.y - real_.y) > 3);
		if (!a_visible || moved || std::chrono::steady_clock::now() > until_) {
			LetGo(a_io);
			return false;
		}
		Step s;
		if (!steps_.empty()) {
			s = std::move(steps_.front());
			steps_.pop_front();
			::GetCursorPos(&real_);  // a mouse pushed while the script clicks takes over only by moving on
		} else if (settle_ > 0) {
			--settle_;
		}
		if (s.pos) {
			state_.pos = *s.pos;
		}
		a_io.AddMousePosEvent(state_.pos.x * a_io.DisplaySize.x, state_.pos.y * a_io.DisplaySize.y);
		if (s.mods) {
			for (const auto m : kMods) {
				if ((*s.mods & m) != (mods_ & m)) {
					a_io.AddKeyEvent(m, (*s.mods & m) != 0);
				}
			}
			mods_ = *s.mods;
		}
		if (s.button >= 0 && s.button < 3) {
			down_[static_cast<std::size_t>(s.button)] = s.down;
			a_io.AddMouseButtonEvent(s.button, s.down);
		}
		if (s.wheel != 0.0f) {
			a_io.AddMouseWheelEvent(0.0f, s.wheel);
		}
		if (s.key != ImGuiKey_None) {
			a_io.AddKeyEvent(s.key, s.down);
			std::erase(keys_, s.key);
			if (s.down) {
				keys_.push_back(s.key);
			}
		}
		if (!s.text.empty()) {
			a_io.AddInputCharactersUTF8(s.text.c_str());
		}
		return true;
	}

	void ScriptPointer::Read()
	{
		if (!Held()) {
			return;
		}
		const auto& g = *ImGui::GetCurrentContext();
		state_.window = g.HoveredWindow && g.HoveredWindow->RootWindow ? g.HoveredWindow->RootWindow->Name : "";
		state_.item = g.HoveredId ? g.HoveredId : g.HoveredIdPreviousFrame;
		state_.active = g.ActiveId;
		state_.textField = g.IO.WantTextInput;
		state_.popup = g.OpenPopupStack.Size > 0;
	}
}
