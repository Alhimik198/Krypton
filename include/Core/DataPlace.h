#pragma once

// Where Krypton keeps what the player makes: rules, build sets, backups, the BOS file. Two places to choose from
// under Mod Organizer: the Overwrite folder, or a mod folder of its own. Until the player chooses, everything
// stays where it is (files under Data, in whatever mod MO2 put them).
//
// The chosen place is the folder that holds the marker SKSE\Plugins\Krypton\Krypton_Home.json; it is found by
// looking through Overwrite and all mod folders, so it may be renamed or turned from Overwrite into a mod. Files
// are read and written by their real path: MO2 shows a new folder in Data only after a restart.
//
// Moving copies and compares every file, writes the marker last and leaves the old files alone. They are renamed
// to *.moved at the first start that shows the new place in Data.
//
// Plain file work, no game state: Init() runs at plugin load, before anything of Krypton's is read.

namespace Krypton::Core::DataPlace
{
	enum class State
	{
		Old,      // nothing chosen yet: under Data as before
		Ready,    // chosen and seen in Data (or no Mod Organizer: Data itself)
		Waiting,  // chosen, not in Data yet: MO2 has to show it (and the mod to be switched on)
		Off,      // the mod with the data is switched off: nothing is loaded and nothing written
		Conflict  // several places claim to be it and none is seen in Data: like Off
	};
	enum class Kind
	{
		Data,
		Overwrite,
		Mod
	};

	struct Layout
	{
		std::filesystem::path mods, overwrite;  // empty: no Mod Organizer
		std::filesystem::path data;             // the game's Data folder as the game sees it
		// Real path of a file under Data, empty when Data does not show it.
		std::function<std::filesystem::path(const std::filesystem::path& a_rel)> real;
	};

	struct Info
	{
		State                              state{ State::Old };
		Kind                               kind{ Kind::Data };
		std::filesystem::path              root;  // the real folder that stands for Data
		std::string                        mod;   // its name, for a mod folder
		std::vector<std::filesystem::path> others;  // further folders with a marker
		std::filesystem::path              hides;   // somebody else's file that Data shows instead of Krypton's BOS file
		bool                               canChoose{ false };
	};

	void Init(Layout a_layout);
	Info Get();  // any thread

	std::filesystem::path Root();         // see Info::root; Data while nothing is chosen
	std::filesystem::path WorkDir();      // ...\SKSE\Plugins\Krypton for rules and sets; a folder that does not exist while Off
	std::filesystem::path SettingsDir();  // the same for the settings of the panel, also while Off
	std::filesystem::path BosFile();
	bool                  CanWrite();  // false while Off: writers of rules and sets must refuse
	inline constexpr const char* kOffText = "The mod with Krypton's data is switched off in Mod Organizer: nothing can be saved.";

	// Copies everything to the other place and goes on there. Error text (English) or empty; after an error
	// nothing has changed. Main thread.
	std::string Move(Kind a_to, const std::string& a_modName);
	// Why this name cannot be used for a new mod folder, or empty.
	std::string CheckModName(const std::string& a_name);
	bool        IsFolderName(const std::string& a_name);
	std::filesystem::path ModsDir();  // Mod Organizer's mods, empty without it

	// Old files put aside by moves (*.moved) in Overwrite and all mods. Deleted only when the player says so.
	std::vector<std::filesystem::path> MovedFiles();
	std::size_t                        DeleteMoved();

	// The BOS file was written: an old copy that Data still shows is kept the same.
	void AfterBosWrite();

	// Once Base Object Swapper has read its files (a game was loaded): puts the old BOS file aside when it still
	// hides the new one. Overwrite wins over every mod, so at plugin load it cannot go: after the rename Data may
	// show no BOS file at all until the next start.
	void FinishLate();
}
