#pragma once

namespace Krypton::UI::AssetBrowser
{
	// A browsable copy of the game's virtual Data\meshes folder: every .nif from the enabled MO2
	// mods, Overwrite, the game folder and the mounted BSA archives (the winning provider is shown).
	// Built once on a worker thread the first time the browser is opened.
	struct Callbacks
	{
		std::function<void(const std::string& a_rel)>                                 preview;    // click a row
		std::function<void(const std::string& a_rel, const std::string& a_name)>     attach;     // "Attach"
		std::function<bool(const std::string& a_rel)>                                 inLibrary;  // star state
		std::function<void(const std::string& a_rel, const std::string& a_name, const std::string& a_source)> toggleLibrary;
		std::function<bool(const std::string& a_rel)>                                 isPreviewing;
	};

	void DrawMeshBrowser(const char* a_id, float a_height, const Callbacks& a_cb);

	// Same browser for other asset folders. Textures: Data\textures *.dds, a row click calls
	// a_cb.preview(pathRelativeToTextures); the "Kind" column guesses the slot from the file suffix.
	enum class Kind
	{
		Meshes,
		Textures
	};
	void DrawBrowser(Kind a_kind, const char* a_id, float a_height, const Callbacks& a_cb);

	// Slot a texture file is most likely for, from its suffix (_n normal, _g glow, ...). English, pass through Tr().
	const char* TextureSlotHint(std::string_view a_rel);

	// Rebuilds the index (after mods were changed in MO2 and Krypton's indexes were reloaded).
	void Invalidate();
}
