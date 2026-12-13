#pragma once

#include "Preview/PreviewSession.h"

// Side-panel layout: the overlay is split into a top bar (menus + toolbar), a left dock, a right
// dock and a bottom bar (Save / Discard / status). The middle of the screen stays free for the game
// so objects can be clicked and the gizmo dragged.
//
// Everything that shows up in a dock or in the toolbar is registered here, so a new feature is one
// Add() call: give it an id, a side, an order and a draw function. Panels with a parent become
// nested tabs inside that parent (how "Effects" holds Light / VFX / Material / ...).
//
//   PanelRegistry::GetSingleton()->Add({ .id = "MyTool", .title = TrN(<english title>), .side = DockSide::Left,
//       .order = 300, .draw = [](const PanelContext& c) { ... } });
//
// Titles and tooltips are English; wrap them in TrN() so i18n_check picks them up, they are
// translated with Tr() when drawn (language can change at runtime).

namespace Krypton::UI
{
	enum class DockSide : std::uint8_t
	{
		Left,
		Right
	};

	// When a panel is offered.
	enum class PanelNeeds : std::uint8_t
	{
		Always,   // always listed
		Target,   // only while an object is selected
		NoTarget  // only while nothing is selected
	};

	struct PanelContext
	{
		const Preview::SessionSnapshot& snap;
		const std::string&              toggleKey;
	};

	struct PanelDesc
	{
		std::string id;      // stable; used as the ImGui tab id
		std::string parent;  // empty: top-level tab of the dock; otherwise id of the group panel
		const char* title{ "" };
		const char* tooltip{ nullptr };
		DockSide    side{ DockSide::Right };
		int         order{ 0 };  // ascending, left to right
		PanelNeeds  needs{ PanelNeeds::Always };

		std::function<int(const PanelContext&)>  badge;  // > 0: count shown in the tab
		std::function<bool(const PanelContext&)> dirty;  // true: tab marked "*"
		// Draws the panel body. Leave empty for a group: its children are drawn as nested tabs.
		std::function<void(const PanelContext&)> draw;
	};

	enum class ToolbarAlign : std::uint8_t
	{
		Left,
		Right
	};

	// One widget group in the toolbar row under the menus.
	struct ToolbarItem
	{
		std::string                              id;
		ToolbarAlign                             align{ ToolbarAlign::Left };
		int                                      order{ 0 };
		std::function<float(const PanelContext&)> width;  // Right-aligned items: width they need
		std::function<void(const PanelContext&)>  draw;
	};

	class PanelRegistry
	{
	public:
		static PanelRegistry* GetSingleton();

		// Replaces an entry with the same id. Render thread (or before the first frame).
		void Add(PanelDesc a_panel);
		void AddToolbar(ToolbarItem a_item);

		// Panels of a side and parent that are available now, sorted by order.
		std::vector<const PanelDesc*> Visible(DockSide a_side, std::string_view a_parent, const PanelContext& a_ctx) const;
		std::vector<const ToolbarItem*> Toolbar(ToolbarAlign a_align) const;

		// Draws the panels of a side/parent as a tab bar (groups recurse into nested tab bars).
		void DrawTabs(DockSide a_side, std::string_view a_parent, const PanelContext& a_ctx) const;

		// Tab with a count badge, "*" for unsaved changes and a tooltip. Shared with other tab bars.
		static bool BeginStyledTab(const char* a_label, const char* a_id, int a_count, bool a_dirty, const char* a_tooltip = nullptr);

	private:
		PanelRegistry() = default;

		std::vector<PanelDesc>   panels_;
		std::vector<ToolbarItem> toolbar_;
	};
}
