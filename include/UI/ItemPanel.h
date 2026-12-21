#pragma once

// "Item" section (stats, clones, loot lists, recipes). See src/UI/Items/ItemPanel.cpp.
namespace Krypton::UI::ItemPanel
{
	void Register();
	void Open(RE::FormID a_item);  // selects the item and shows the section
}
