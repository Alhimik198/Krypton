#pragma once

#include "UI/Localization.h"

namespace Krypton::Runtime
{
	// Texture slots of a lighting material.
	inline constexpr std::size_t kTextureSlots = 8;

	// Slot indices in the order the model (.nif BSShaderTextureSet) and the material read them.
	// CommonLib's BSTextureSet::Texture names follow the TXST record's field labels instead (its
	// kGlowMap is 3, kEnvironment 5), which is not what the material samples, so Krypton uses these.
	namespace TexSlot
	{
		inline constexpr std::size_t kColor = 0;
		inline constexpr std::size_t kNormal = 1;
		inline constexpr std::size_t kGlow = 2;       // glow / skin tint
		inline constexpr std::size_t kHeight = 3;     // parallax
		inline constexpr std::size_t kCube = 4;       // environment (cube map)
		inline constexpr std::size_t kCubeMask = 5;   // environment mask (complex material)
		inline constexpr std::size_t kLayer = 6;      // multilayer inner / face tint
		inline constexpr std::size_t kBacklight = 7;  // backlight / specular

		// English name of a slot (TrN marked); translate with Tr() when shown.
		inline const char* Label(std::size_t a_slot)
		{
			static constexpr const char* kNames[kTextureSlots] = {
				UI::TrN("Color"), UI::TrN("Normal"), UI::TrN("Glow"), UI::TrN("Height"),
				UI::TrN("Reflection"), UI::TrN("Reflection mask"), UI::TrN("Layer"), UI::TrN("Backlight / shine")
			};
			return a_slot < kTextureSlots ? kNames[a_slot] : "?";
		}
	}
}
