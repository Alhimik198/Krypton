#pragma once

// What Krypton's windows hold in one frame: every element one can click, with its place and its words, and the
// texts beside them. For scripts (SPF's `ui`), which cannot read ImGui's windows any other way. It costs nothing
// until asked: the marks ImGui has for its tests (IMGUI_ENABLE_TEST_ENGINE, extern/imgui) are looked at in the
// asked frame only. On the thread that draws.

namespace Krypton::UI
{
	class UiItems
	{
	public:
		struct Item
		{
			std::uint32_t id{ 0 };
			ImVec4        rect{};  // px: x0, y0, x1, y1, the part that is seen
			std::string   window;  // the window it stands in (not the child)
			std::string   label;   // ImGui's own, without "##..."
			std::string   text;    // the words drawn on it
			bool          disabled{ false }, checkable{ false }, checked{ false }, input{ false };
			bool          covered{ false };  // another window lies over its middle
		};
		struct Words
		{
			ImVec2      pos{};
			std::string window, text;
		};

		static UiItems* GetSingleton();

		void Ask() noexcept { asked_ = true; }
		bool Waiting() const noexcept { return asked_ || taking_; }
		const std::vector<Item>&  Items() const noexcept { return items_; }
		const std::vector<Words>& Texts() const noexcept { return texts_; }  // those on no element
		ImVec2                    Screen() const noexcept { return screen_; }

		void BeginFrame();  // before ImGui::NewFrame
		void EndFrame();    // before ImGui::Render

		// from ImGui
		void OnItem(ImGuiContext& a_g, std::uint32_t a_id, ImVec4 a_box);
		void OnInfo(std::uint32_t a_id, const char* a_label, int a_flags);
		void OnText(ImVec2 a_pos, const char* a_from, const char* a_to, ImVec4 a_clip);

	private:
		UiItems() = default;
		bool               asked_{ false };
		bool               taking_{ false };
		std::vector<Item>  items_;
		std::vector<Words> texts_;
		ImVec2             screen_{};
		std::unordered_map<std::uint32_t, std::size_t> byId_;
	};
}
