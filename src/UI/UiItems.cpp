// the flags of an element's state exist only with this; the structures are the same either way
#define IMGUI_ENABLE_TEST_ENGINE
#include "UI/UiItems.h"

#include <imgui_internal.h>

namespace Krypton::UI
{
	namespace
	{
		std::string RootName(const ImGuiWindow* a_w)
		{
			if (!a_w) return {};
			const std::string_view n = (a_w->RootWindow ? a_w->RootWindow : a_w)->Name;
			const auto             at = n.find("###");
			return std::string(at == std::string_view::npos ? n : at == 0 ? n.substr(3) : n.substr(0, at));
		}
	}

	UiItems* UiItems::GetSingleton()
	{
		static UiItems instance;
		return &instance;
	}

	void UiItems::BeginFrame()
	{
		if (!asked_) return;
		asked_ = false;
		taking_ = true;
		items_.clear();
		texts_.clear();
		byId_.clear();
		ImGui::GetCurrentContext()->TestEngineHookItems = true;
	}

	void UiItems::OnItem(ImGuiContext& a_g, std::uint32_t a_id, ImVec4 a_box)
	{
		const auto* w = a_g.CurrentWindow;
		if (!taking_ || !a_id || !w || w->Hidden || w->SkipItems) return;
		if (a_id == w->ID || a_id == w->MoveId) return;  // the window itself, its title bar
		ImRect r(a_box.x, a_box.y, a_box.z, a_box.w);
		r.ClipWithFull(w->ClipRect);
		if (r.GetWidth() < 1.0f || r.GetHeight() < 1.0f || items_.size() >= 4000) return;
		if (!byId_.try_emplace(a_id, items_.size()).second) return;
		Item it;
		it.id = a_id;
		it.rect = ImVec4(r.Min.x, r.Min.y, r.Max.x, r.Max.y);
		it.window = RootName(w);
		it.disabled = (a_g.CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
		// what a click in its middle would reach
		ImGuiWindow* over = nullptr;
		ImGuiWindow* under = nullptr;
		ImGui::FindHoveredWindowEx(r.GetCenter(), false, &over, &under);
		it.covered = over && over->RootWindow != w->RootWindow;
		items_.push_back(std::move(it));
	}

	void UiItems::OnInfo(std::uint32_t a_id, const char* a_label, int a_flags)
	{
		const auto at = byId_.find(a_id);
		if (!taking_ || at == byId_.end()) return;
		auto& it = items_[at->second];
		if (a_label) it.label = std::string(a_label, ImGui::FindRenderedTextEnd(a_label));
		it.checkable |= (a_flags & ImGuiItemStatusFlags_Checkable) != 0;
		it.checked |= (a_flags & ImGuiItemStatusFlags_Checked) != 0;
		it.input |= (a_flags & ImGuiItemStatusFlags_Inputable) != 0;
	}

	void UiItems::OnText(ImVec2 a_pos, const char* a_from, const char* a_to, ImVec4 a_clip)
	{
		if (!taking_ || !a_from || texts_.size() >= 6000) return;
		std::string s(a_from, a_to ? a_to : a_from + std::strlen(a_from));
		if (s.find_first_not_of(" \t\r\n") == std::string::npos) return;
		if (a_pos.x > a_clip.z || a_pos.y > a_clip.w || a_pos.y + 4.0f < a_clip.y) return;
		// a shadow under the same words
		for (std::size_t i = texts_.size(), n = 0; i > 0 && n < 4; --i, ++n) {
			auto& t = texts_[i - 1];
			if (t.text == s && std::abs(t.pos.x - a_pos.x) <= 3.0f && std::abs(t.pos.y - a_pos.y) <= 3.0f) return;
		}
		const auto* g = ImGui::GetCurrentContext();
		texts_.push_back({ a_pos, RootName(g ? g->CurrentWindow : nullptr), std::move(s) });
	}

	void UiItems::EndFrame()
	{
		if (!taking_) return;
		taking_ = false;
		ImGui::GetCurrentContext()->TestEngineHookItems = false;
		screen_ = ImGui::GetIO().DisplaySize;
		// words on an element belong to it: to the smallest one of the same window they begin on
		std::vector<Words> rest;
		for (auto& t : texts_) {
			Item* best = nullptr;
			float area = FLT_MAX;
			for (auto& it : items_) {
				const auto& r = it.rect;
				if (t.pos.x < r.x - 1.0f || t.pos.x > r.z || t.pos.y < r.y - 3.0f || t.pos.y > r.w || it.window != t.window) continue;
				const float a = (r.z - r.x) * (r.w - r.y);
				if (a < area) {
					area = a;
					best = &it;
				}
			}
			if (!best) rest.push_back(std::move(t));
			else best->text += (best->text.empty() ? "" : " | ") + t.text;
		}
		texts_ = std::move(rest);
	}
}

// ---- what extern/imgui calls (IMGUI_ENABLE_TEST_ENGINE)
void ImGuiTestEngineHook_ItemAdd(ImGuiContext* a_ctx, ImGuiID a_id, const ImRect& a_bb, const ImGuiLastItemData*)
{
	Krypton::UI::UiItems::GetSingleton()->OnItem(*a_ctx, a_id, a_bb.ToVec4());
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID a_id, const char* a_label, ImGuiItemStatusFlags a_flags)
{
	Krypton::UI::UiItems::GetSingleton()->OnInfo(a_id, a_label, a_flags);
}
void        ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }
// ...and the one line added to ImDrawList::AddText
void KryptonTextHook(const ImVec2& a_pos, const char* a_from, const char* a_to, const ImVec4& a_clip)
{
	Krypton::UI::UiItems::GetSingleton()->OnText(a_pos, a_from, a_to, a_clip);
}
