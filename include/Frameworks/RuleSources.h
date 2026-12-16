#pragma once

#include "Frameworks/RuleTypes.h"

// Factories of the built-in rule sources (src/Frameworks/Sources). FrameworkRules.cpp lists them.

namespace Krypton::Frameworks::Sources
{
	std::unique_ptr<RuleSource> MakeSpid();               // Data\*_DISTR.ini
	std::unique_ptr<RuleSource> MakeKid();                // Data\*_KID.ini
	std::unique_ptr<RuleSource> MakeFlm();                // Data\*_FLM.ini
	std::unique_ptr<RuleSource> MakeCid();                // Data\*_CID.ini
	std::unique_ptr<RuleSource> MakeSkyPatcher();         // Data\SKSE\Plugins\SkyPatcher\<category>\**\*.ini
	std::unique_ptr<RuleSource> MakeInventoryInjector();  // Data\SKSE\Plugins\InventoryInjector\*.json
	std::unique_ptr<RuleSource> MakeLightPlacer();        // Data\LightPlacer\**\*.json
	std::unique_ptr<RuleSource> MakeSoundDistributor();   // Data\SoundDistributor\**\*.json
}
