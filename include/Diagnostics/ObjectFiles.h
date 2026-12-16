#pragma once

#include "Diagnostics/AssetCheck.h"

// File check of one object: its model and every texture its parts use, whether the game finds
// them, which mods provide them, and shader setups that miss a needed texture.

namespace Krypton::Diagnostics
{
	struct FileRow
	{
		std::string           path;     // normalized, e.g. "textures\\a\\b.dds"
		const char*           kind{ "" };  // "Model" or a texture slot name (English, TrN marked)
		std::string           parts;    // model parts using it, comma separated
		bool                  exists{ true };
		std::vector<Provider> providers;
	};

	struct ObjectFiles
	{
		bool                 valid{ false };
		std::vector<FileRow> rows;    // model first, then textures in slot order
		std::vector<Issue>   issues;  // critical first
	};

	// Main thread.
	ObjectFiles CheckObjectFiles(RE::TESObjectREFR* a_ref);
}
