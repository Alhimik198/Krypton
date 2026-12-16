#pragma once

#include "Diagnostics/AuditTypes.h"
#include "Runtime/MaterialOverrideEngine.h"

// Building blocks shared by the object and cell checks: does an asset exist in the game's virtual
// file system, which mods provide it, and is a model part's shader set up with the textures its
// feature needs.

namespace Krypton::Diagnostics
{
	// "textures\\a\\b.dds" from "a/b.dds", "Data\\Textures\\a\\b.dds" etc.: lower-case, backslashes,
	// a_root ("meshes", "textures") prefixed when the path has no asset root.
	std::string NormalizeAssetPath(std::string_view a_path, std::string_view a_root);

	// True when the game would find the file (BSA or loose). In-memory indexes first, then one
	// open through the game's file system, remembered. Main thread (the fallback opens a stream).
	bool AssetExists(std::string_view a_path, std::string_view a_root);
	void ClearAssetCache();

	struct Provider
	{
		std::string source;  // mod name, or "<archive>" when only the game's archives have it
		bool        winner{ false };
		bool        archive{ false };
	};

	// Mods with the file, winner first. Empty when MO2 is not resolved or the loose index is still
	// being built. Any thread.
	std::vector<Provider> FindProviders(std::string_view a_path, std::string_view a_root);

	// Texture slots a lighting feature needs but the part leaves empty, as translated sentences.
	// Skipped for PBR parts, whose slots mean something else.
	std::vector<std::string> ShaderSetupProblems(const Runtime::SubMeshInfo& a_part);
}
