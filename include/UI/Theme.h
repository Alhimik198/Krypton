#pragma once

namespace Krypton::UI::Theme
{
	// Dark Charcoal & Burnt Orange UI palette matching Krypton design language
	inline constexpr ImVec4 kWindowBg{ 0.067f, 0.071f, 0.078f, 0.955f };     // #111214 obsidian charcoal
	inline constexpr ImVec4 kCardBg{ 0.106f, 0.110f, 0.122f, 0.960f };       // #1B1C1F slate card
	inline constexpr ImVec4 kFrameBg{ 0.145f, 0.150f, 0.165f, 1.000f };      // #25262A input/button fill
	inline constexpr ImVec4 kFrameHover{ 0.195f, 0.200f, 0.220f, 1.000f };   // #323338 hover slate
	inline constexpr ImVec4 kFrameActive{ 0.240f, 0.245f, 0.270f, 1.000f };

	inline constexpr ImVec4 kOrange{ 0.910f, 0.420f, 0.102f, 1.000f };       // #E86B1A burnt orange primary
	inline constexpr ImVec4 kOrangeHover{ 0.960f, 0.495f, 0.180f, 1.000f };  // #F57E2E warm hover orange
	inline constexpr ImVec4 kOrangeActive{ 0.769f, 0.325f, 0.055f, 1.000f }; // #C4530E deep burnt orange

	inline constexpr ImVec4 kTabIdleBg{ 0.125f, 0.130f, 0.145f, 1.000f };
	inline constexpr ImVec4 kTabCountedBg{ 0.255f, 0.155f, 0.085f, 1.000f }; // Warm amber tint for inactive tabs with effects > 0
	inline constexpr ImVec4 kTabHoveredBg{ 0.620f, 0.295f, 0.090f, 1.000f };
	inline constexpr ImVec4 kTabSelectedBg{ 0.840f, 0.370f, 0.080f, 1.000f };
	inline constexpr ImVec4 kTabOverline{ 1.000f, 0.780f, 0.400f, 1.000f };
	inline constexpr ImVec4 kTabTextActive{ 1.000f, 0.990f, 0.970f, 1.000f }; // Pure warm white (crisp on orange & dark tabs)
	inline constexpr ImVec4 kTabTextIdle{ 0.840f, 0.855f, 0.880f, 1.000f };

	inline constexpr ImVec4 kAccent{ 0.960f, 0.545f, 0.210f, 1.000f };       // #F58B36 header/label warm amber
	inline constexpr ImVec4 kFormTint{ 0.960f, 0.675f, 0.365f, 1.000f };     // #F5AC5D warm sand/gold
	inline constexpr ImVec4 kBsaTint{ 0.945f, 0.560f, 0.260f, 1.000f };      // #F18F42 tangerine
	inline constexpr ImVec4 kMeshTint{ 0.520f, 0.860f, 0.560f, 1.000f };     // #85DB8F soft green
	inline constexpr ImVec4 kGood{ 0.340f, 0.840f, 0.480f, 1.000f };         // #57D67A emerald green
	inline constexpr ImVec4 kWarn{ 1.000f, 0.760f, 0.280f, 1.000f };         // #FFC247 amber warn
	inline constexpr ImVec4 kBad{ 0.920f, 0.330f, 0.300f, 1.000f };          // #EB544D coral red
	inline constexpr ImVec4 kMuted{ 0.580f, 0.605f, 0.645f, 1.000f };        // #949AA4 neutral gray

	inline constexpr ImVec4 kBtnGreen{ 0.190f, 0.490f, 0.280f, 0.950f };
	inline constexpr ImVec4 kBtnGreenHover{ 0.250f, 0.620f, 0.360f, 1.000f };
	inline constexpr ImVec4 kBtnDanger{ 0.560f, 0.170f, 0.170f, 0.920f };
	inline constexpr ImVec4 kBtnDangerHover{ 0.720f, 0.230f, 0.230f, 1.000f };

	inline constexpr ImU32 kRowSelectedCol32 = IM_COL32(108, 52, 18, 175);
	inline constexpr ImU32 kRowAppliedCol32 = IM_COL32(36, 78, 48, 165);
	inline constexpr ImU32 kTargetRingCol32 = IM_COL32(238, 118, 34, 240);
	inline constexpr ImU32 kTargetWarnCol32 = IM_COL32(255, 194, 71, 240);
	inline constexpr ImU32 kTargetGoodCol32 = IM_COL32(87, 214, 122, 240);

	// View modes over the world (from X-Ray)
	inline constexpr ImVec4 kCyan{ 0.235f, 0.855f, 0.960f, 1.000f };
	inline constexpr ImVec4 kPurple{ 0.720f, 0.520f, 0.980f, 1.000f };
	inline constexpr ImU32 kVisionGlassBg32 = IM_COL32(13, 18, 24, 212);
	inline constexpr ImU32 kVisionCyan32 = IM_COL32(60, 218, 245, 235);
	inline constexpr ImU32 kVisionTeal32 = IM_COL32(55, 230, 175, 230);
	inline constexpr ImU32 kVisionOrange32 = IM_COL32(245, 139, 54, 235);
	inline constexpr ImU32 kVisionAmber32 = IM_COL32(255, 198, 72, 235);
	inline constexpr ImU32 kVisionGreen32 = IM_COL32(87, 214, 122, 235);
	inline constexpr ImU32 kVisionRed32 = IM_COL32(238, 84, 77, 240);
	inline constexpr ImU32 kVisionPurple32 = IM_COL32(184, 132, 250, 235);
	inline constexpr ImU32 kVisionBlue32 = IM_COL32(95, 165, 255, 235);
	inline constexpr ImU32 kVisionMuted32 = IM_COL32(150, 160, 175, 200);

	inline void PushActiveButtonStyle()
	{
		ImGui::PushStyleColor(ImGuiCol_Button, kOrange);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kOrangeHover);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, kOrangeActive);
	}

	inline void PopActiveButtonStyle()
	{
		ImGui::PopStyleColor(3);
	}

	inline void ApplyKryptonStyle(ImGuiStyle& a_style)
	{
		ImGui::StyleColorsDark(&a_style);

		a_style.WindowRounding = 10.0f;
		a_style.ChildRounding = 8.0f;
		a_style.FrameRounding = 6.0f;
		a_style.PopupRounding = 8.0f;
		a_style.ScrollbarRounding = 6.0f;
		a_style.GrabRounding = 6.0f;
		a_style.TabRounding = 6.0f;

		a_style.WindowPadding = ImVec2(12.0f, 10.0f);
		a_style.FramePadding = ImVec2(8.0f, 4.0f);
		a_style.CellPadding = ImVec2(6.0f, 4.0f);
		a_style.ItemSpacing = ImVec2(8.0f, 5.0f);
		a_style.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
		a_style.WindowBorderSize = 1.0f;
		a_style.ChildBorderSize = 1.0f;
		a_style.FrameBorderSize = 0.0f;
		a_style.TabBarBorderSize = 1.0f;
		a_style.ScrollbarSize = 11.0f;
		a_style.GrabMinSize = 10.0f;

		auto* c = a_style.Colors;
		c[ImGuiCol_Text] = ImVec4(0.949f, 0.953f, 0.961f, 1.00f);       // #F2F3F5
		c[ImGuiCol_TextDisabled] = kMuted;

		c[ImGuiCol_WindowBg] = kWindowBg;
		c[ImGuiCol_ChildBg] = kCardBg;
		c[ImGuiCol_PopupBg] = ImVec4(0.085f, 0.090f, 0.100f, 0.98f);

		c[ImGuiCol_Border] = ImVec4(0.180f, 0.190f, 0.215f, 0.90f);
		c[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);

		c[ImGuiCol_FrameBg] = kFrameBg;
		c[ImGuiCol_FrameBgHovered] = kFrameHover;
		c[ImGuiCol_FrameBgActive] = kFrameActive;

		c[ImGuiCol_TitleBg] = ImVec4(0.075f, 0.078f, 0.088f, 0.98f);
		c[ImGuiCol_TitleBgActive] = ImVec4(0.130f, 0.095f, 0.075f, 0.98f);
		c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.075f, 0.078f, 0.088f, 0.75f);

		c[ImGuiCol_MenuBarBg] = kCardBg;
		c[ImGuiCol_ScrollbarBg] = ImVec4(0.055f, 0.058f, 0.065f, 0.65f);
		c[ImGuiCol_ScrollbarGrab] = ImVec4(0.240f, 0.250f, 0.275f, 0.90f);
		c[ImGuiCol_ScrollbarGrabHovered] = kOrange;
		c[ImGuiCol_ScrollbarGrabActive] = kOrangeHover;

		c[ImGuiCol_CheckMark] = kOrangeHover;
		c[ImGuiCol_SliderGrab] = ImVec4(0.950f, 0.955f, 0.965f, 1.00f);  // White slider knob per ref screenshot
		c[ImGuiCol_SliderGrabActive] = kOrangeHover;

		c[ImGuiCol_Button] = kFrameBg;
		c[ImGuiCol_ButtonHovered] = ImVec4(0.320f, 0.180f, 0.095f, 0.92f);
		c[ImGuiCol_ButtonActive] = kOrangeActive;

		c[ImGuiCol_Header] = ImVec4(0.450f, 0.215f, 0.080f, 0.72f);
		c[ImGuiCol_HeaderHovered] = ImVec4(0.680f, 0.315f, 0.090f, 0.85f);
		c[ImGuiCol_HeaderActive] = kOrange;

		c[ImGuiCol_Separator] = ImVec4(0.195f, 0.205f, 0.230f, 0.85f);
		c[ImGuiCol_SeparatorHovered] = kOrangeHover;
		c[ImGuiCol_SeparatorActive] = kOrange;

		c[ImGuiCol_ResizeGrip] = ImVec4(0.910f, 0.420f, 0.102f, 0.35f);
		c[ImGuiCol_ResizeGripHovered] = kOrangeHover;
		c[ImGuiCol_ResizeGripActive] = kOrange;

		c[ImGuiCol_Tab] = kTabIdleBg;
		c[ImGuiCol_TabHovered] = kTabHoveredBg;
		c[ImGuiCol_TabSelected] = kTabSelectedBg;
		c[ImGuiCol_TabSelectedOverline] = kTabOverline;
		c[ImGuiCol_TabDimmed] = ImVec4(0.100f, 0.105f, 0.115f, 0.95f);
		c[ImGuiCol_TabDimmedSelected] = ImVec4(0.560f, 0.250f, 0.065f, 1.00f);

		c[ImGuiCol_TableHeaderBg] = ImVec4(0.135f, 0.140f, 0.155f, 1.00f);
		c[ImGuiCol_TableBorderStrong] = ImVec4(0.210f, 0.220f, 0.245f, 0.90f);
		c[ImGuiCol_TableBorderLight] = ImVec4(0.160f, 0.168f, 0.188f, 0.65f);
		c[ImGuiCol_TableRowBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
		c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.025f);

		c[ImGuiCol_TextSelectedBg] = ImVec4(0.910f, 0.420f, 0.102f, 0.38f);
		c[ImGuiCol_NavHighlight] = kOrangeHover;
	}
}
