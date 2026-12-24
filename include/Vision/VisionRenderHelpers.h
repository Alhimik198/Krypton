#pragma once

#include "Vision/VisionConfig.h"
#include "UI/Theme.h"
#include "Utils/FormUtils.h"
#include "Vision/DebugDraw3D.h"
#include "Vision/VisionData.h"

namespace Krypton::Vision::RenderDetail
{
	inline ImU32 WithAlpha(ImU32 a_col, float a_alpha01) noexcept
	{
		const auto a = static_cast<std::uint32_t>(std::clamp(a_alpha01, 0.0f, 1.0f) * 255.0f);
		return (a_col & 0x00FFFFFFu) | (a << 24);
	}

	inline ImU32 ColorFromFloat3(const float a_rgb[3], float a_alpha01) noexcept
	{
		const auto r = static_cast<std::uint32_t>(std::clamp(a_rgb[0], 0.0f, 1.0f) * 255.0f);
		const auto g = static_cast<std::uint32_t>(std::clamp(a_rgb[1], 0.0f, 1.0f) * 255.0f);
		const auto b = static_cast<std::uint32_t>(std::clamp(a_rgb[2], 0.0f, 1.0f) * 255.0f);
		const auto a = static_cast<std::uint32_t>(std::clamp(a_alpha01, 0.0f, 1.0f) * 255.0f);
		return IM_COL32(r, g, b, a);
	}

	inline std::string_view ShortFileName(std::string_view a_path) noexcept
	{
		const auto slash = a_path.find_last_of("\\/");
		return (slash != std::string_view::npos) ? a_path.substr(slash + 1) : a_path;
	}

	inline ImU32 AccentForType(const VisionObjectEntry& a_e, const VisionSettings& a_cfg)
	{
		if (a_e.isSelected) return UI::Theme::kTargetRingCol32;
		if (a_cfg.modes[std::to_underlying(VisionMode::BosSwaps)] && a_e.hasBosSwap) {
			return a_e.bosBaseSwapped ? IM_COL32(180, 95, 255, 255) : IM_COL32(75, 225, 195, 255);
		}
		if (a_e.lightShadowConflict) return UI::Theme::kVisionRed32;
		if (a_cfg.colorByPlugin && !a_e.pluginName.empty()) {
			return FormUtils::PluginColor32(a_e.pluginName);
		}
		if (a_e.isInCombat) return UI::Theme::kVisionRed32;
		if (a_e.isActor) return UI::Theme::kVisionAmber32;
		if (a_e.formType == RE::FormType::Container) return UI::Theme::kVisionGreen32;
		if (a_e.formType == RE::FormType::Activator || a_e.formType == RE::FormType::Door) return UI::Theme::kVisionOrange32;
		if (a_e.formType == RE::FormType::Light) return UI::Theme::kVisionAmber32;
		if (a_e.formType == RE::FormType::IdleMarker) return UI::Theme::kVisionPurple32;
		return UI::Theme::kVisionCyan32;
	}

	void RenderBoundsOverlay(
		ImDrawList*                   a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&      a_entry,
		const VisionSettings&   a_cfg,
		float                         a_distFade,
		float                         a_layerAlpha);

	void RenderPhysicsOverlay(
		ImDrawList*                   a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&      a_entry,
		const VisionSettings&   a_cfg,
		float                         a_distFade,
		float                         a_layerAlpha);

	void RenderLightOverlay(
		ImDrawList*                   a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&      a_entry,
		const VisionSettings&   a_cfg,
		float                         a_distFade,
		float                         a_layerAlpha,
		bool                          a_panelOpen);

	void RenderSceneGraphOverlay(
		ImDrawList*                   a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&      a_entry,
		const VisionSettings&   a_cfg);

	void RenderAiPerceptionOverlay(
		ImDrawList*                   a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&      a_entry,
		const VisionSettings&   a_cfg,
		float                         a_distFade,
		float                         a_layerAlpha);

	// The Sounds mode: every source, then the short sounds being played.
	void RenderSoundSources(
		ImDrawList*                    a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionFrameData&         a_data,
		const VisionSettings&          a_cfg,
		RE::FormID                     a_selected,
		bool                           a_panelOpen);

	void RenderPlayingSounds(
		ImDrawList*                    a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionFrameData&         a_data,
		const VisionSettings&          a_cfg);

	// A point that can be clicked to select its reference: sound sources, invisible lights and markers
	// have no model for the usual picking. True when the mouse is over it. Cleared every frame.
	bool AddMarker(const ImVec2& a_px, RE::FormID a_ref, bool a_panelOpen);

	// Text on a dark plate, left edge at a_at, centered on its height.
	void Plate(ImDrawList* a_dl, const ImVec2& a_at, ImU32 a_col, const std::string& a_text);

	void RenderLinksOverlay(
		ImDrawList*                   a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&      a_entry,
		const VisionSettings&   a_cfg);
}
