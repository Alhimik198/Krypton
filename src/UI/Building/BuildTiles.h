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
	B::CatalogEntry EntryFor(RE::FormID a_base);  // catalog entry, or one made from the form

	// Tile size shared by every grid; Ctrl+wheel over a grid changes it (call inside the grid's child).
	float TileSide();
	float TileScale();
	void  SetTileScale(float a_scale);  // 0.6 .. 2.0
	void  HandleTileZoom();

	// BuildPanel.cpp: catalog items of a tile's right-click menu (only this plugin, similar, copy...).
	void TileExtraMenu(const B::CatalogEntry& a_e);

	// BuildFavorites.cpp
	void FavoriteMenu(RE::FormID a_base);  // menu items: add to a group / move / remove
	void DrawFavorites(const PanelContext& a_ctx);  // group chips + grids, no header
	std::unordered_set<RE::FormID> FavoriteSet();  // every loaded favourite, for marking tiles

	// BuildExtras.cpp
	// Base objects already used around the player with how many there are, most used first
	// (collected again every 1.5 s; the whole cell indoors, within a_radius outdoors).
	std::vector<std::pair<RE::FormID, std::size_t>> AroundHere(float a_radius);
	void DrawPlaces();  // saved spots to come back to
}
