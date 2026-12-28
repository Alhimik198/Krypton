#pragma once

#include "Preview/PreviewSession.h"

// Layout: top bar (menus + toolbar), left dock (find an object + the section navigator), right dock
// (only the section picked on the left), bottom bar (Save / Discard / status). The middle of the screen stays free for the
// game, so objects can be clicked and the gizmo dragged.
//
// Every section is registered here, so a new feature is one Add() call: an id, a group (heading in
// the navigator), an order, when it is offered and a draw function. It then shows up in the
// navigator (with its count and unsaved mark) and in the right dock.
//
//   PanelRegistry::GetSingleton()->Add({ .id = "MyTool", .group = TrN(<group>), .title = TrN(<title>),
//       .order = 650, .needs = PanelNeeds::Target, .draw = [](const PanelContext& c) { ... } });
//
// Titles, groups and tooltips are English; wrap them in TrN() so i18n_check picks them up. They are
// translated with Tr() when drawn (the language can change at runtime).

namespace Krypton::UI
{
	// When a section is offered.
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
		std::string id;                  // stable; ImGui id and remembered selection
		const char* group{ "" };         // navigator heading (sections of one group sit together)
		const char* title{ "" };
		const char* tooltip{ nullptr };
		int         order{ 0 };          // ascending, top to bottom
		PanelNeeds  needs{ PanelNeeds::Always };

		std::function<int(const PanelContext&)>  badge;  // > 0: count shown next to the title
		std::function<bool(const PanelContext&)> dirty;  // true: marked "*" (unsaved changes)
		std::function<void(const PanelContext&)> draw;   // section body
	};

	enum class ToolbarAlign : std::uint8_t
	{
		Left,
		Right
	};

	// One widget group in the toolbar row under the menus.
	struct ToolbarItem
	{
		std::string                               id;
		ToolbarAlign                              align{ ToolbarAlign::Left };
		int                                       order{ 0 };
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

		// Sections available now, sorted by order.
		std::vector<const PanelDesc*>   Visible(const PanelContext& a_ctx) const;
		const std::vector<PanelDesc>&   All() const { return panels_; }
		std::vector<const ToolbarItem*> Toolbar(ToolbarAlign a_align) const;

		// The open section. Kept valid: falls back to the first available one.
		const std::string& Selected() const { return selected_; }
		void               Select(std::string_view a_id) { selected_ = a_id; }
		// The section to show for the object being picked (or the one already picked).
		void SelectForTarget(std::string_view a_id)
		{
			lastTargetSection_ = a_id;
			if (lastHadTarget_) {
				selected_ = a_id;
			}
		}
		void               Validate(const PanelContext& a_ctx);

		// Left dock: grouped list of sections with counts and unsaved marks.
		void DrawNavigator(const PanelContext& a_ctx);
		// Right dock: the selected section only, filling the free height. Its title line is a picker
		// of the sections when the navigator (left dock) is hidden.
		void DrawSection(const PanelContext& a_ctx, bool a_navigatorShown);

		// Tab with a count badge, "*" for unsaved changes and a tooltip (for tab bars inside sections).
		static bool BeginStyledTab(const char* a_label, const char* a_id, int a_count, bool a_dirty, const char* a_tooltip = nullptr);

	private:
		PanelRegistry() = default;

		std::vector<PanelDesc>   panels_;
		std::vector<ToolbarItem> toolbar_;
		std::string              selected_;
		std::string              lastTargetSection_{ "ObjectFxTab" };  // reopened when an object is picked
		bool                     lastHadTarget_{ false };
	};
}
