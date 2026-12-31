#pragma once

// The items mode (stats, clones, loot lists, recipes). See src/UI/Items/ItemPanel.cpp.
namespace Krypton::UI::ItemPanel
{
	void Register();
	void Open(RE::FormID a_item);  // selects the item and shows the mode, with a way back
	bool Unsaved();
	bool Save();     // tells the player how it went
	void Discard();  // queued
}
