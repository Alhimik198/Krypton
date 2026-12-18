#pragma once

#include "Building/BuildCatalog.h"
#include "UI/PanelRegistry.h"

// Internal to the Build section: catalog tiles and their right-click favourites menu.

namespace Krypton::UI::BuildTiles
{
	namespace B = Krypton::Building;

	std::string     EntryLabel(const B::CatalogEntry& a_e);
	void            EntryTooltip(const B::CatalogEntry& a_e, bool a_picture);
	// Picture + name; a click takes the object into the hand, a right-click opens FavoriteMenu.
	void            DrawTile(const B::CatalogEntry& a_e, float a_side, bool a_current, bool a_favorite,
		           const std::function<void()>& a_onItem = {});  // called while the tile is the last item (drag and drop)
	// Tiles in rows filling the width, inside a child of a_height (clipped: only visible rows are drawn).
	void            DrawTileGrid(const char* a_id, std::size_t a_count, float a_height, const std::function<void(std::size_t, float)>& a_tile);
	B::CatalogEntry EntryFor(RE::FormID a_base);  // catalog entry, or one made from the form

	// BuildFavorites.cpp
	void FavoriteMenu(RE::FormID a_base);  // menu items: add to a group / move / remove
	void DrawFavorites(const PanelContext& a_ctx);
	std::unordered_set<RE::FormID> FavoriteSet();  // every loaded favourite, for marking tiles

	// BuildExtras.cpp
	void DrawCellPalette();  // base objects already used around the player
	void DrawPlaces();       // saved spots to come back to
}
