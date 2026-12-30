#pragma once

// Where build mode writes its files (sets, state, ESLs, favorites).
//
// Under Mod Organizer the game sees one merged Data folder. A file that already exists is written
// where it really lives (so the copy the game reads is the one that changes); a new file goes to
// MO2's Overwrite folder or to Krypton's own mod folder, as the user chose. Without MO2 everything
// goes to Data. Any thread.

namespace Krypton::Building::Output
{
	enum class Place
	{
		Overwrite,
		KryptonMod
	};

	void  SetPlace(Place a_place);
	Place GetPlace();

	bool                  HasMO2();         // the mod layout is known (Overwrite folder found)
	std::filesystem::path KryptonModDir();  // real folder standing for Data in Krypton's mod; empty if unknown
	std::filesystem::path RootFor(Place a_place);  // real folder new files go to

	// Real path to write a_dataRel ("SKSE\\Plugins\\Krypton\\x.json", "MyHouse.esp") to.
	std::filesystem::path PathFor(const std::filesystem::path& a_dataRel);

	// Makes a folder below the (virtual) Data folder; true when it is there. MO2 sends the making of a folder to
	// Overwrite, which fails when the folder, or the one above it, exists only in some mod. Any other path: just made.
	bool MakeFolder(const std::filesystem::path& a_dir, std::string& a_outError);

	// Real location of a file seen through the game's Data folder; empty if it does not exist.
	std::filesystem::path RealPath(const std::filesystem::path& a_virtual);
}
