#pragma once

#include "Preview/PreviewSession.h"

// Layout: top bar (menus + toolbar), left dock (find an object, recent ones), right dock, bottom bar
// (Save / Discard / status). The middle of the screen stays free for the game, so objects can be
// clicked and the gizmo dragged.
//
// The right dock is in one of three modes. Properties: the sections of the selected object, all of them
// as buttons above the open one. Building: the catalog and everything for placing objects. Items: stats
// of weapons, armor and other items, which need no object in the world. The panel
// always opens in Properties. View modes have a window of their own and work in both.
//
// Every section is registered here, so a new feature is one Add() call: an id, a group, an order, a
// place, when it is offered and a draw function.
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

	// Where a section is shown.
	enum class PanelPlace : std::uint8_t
	{
		Main,   // a button of its own above the section
		More,   // in the list under "More" (rarely needed)
		Build,  // the building mode: fills the right dock
		Items,  // the items mode: fills the right dock
		Window  // a window over the scene, in either mode
	};

	struct PanelContext
	{
		const Preview::SessionSnapshot& snap;
		const std::string&              toggleKey;
	};

	struct PanelDesc
	{
		std::string id;                  // stable; ImGui id and remembered selection
		const char* group{ "" };         // what the section belongs to ("Object": the selected object)
		const char* title{ "" };
		const char* tooltip{ nullptr };
		int         order{ 0 };          // ascending
		PanelNeeds  needs{ PanelNeeds::Always };
		PanelPlace  place{ PanelPlace::Main };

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

		// Sections of the properties mode available now, sorted by order.
		std::vector<const PanelDesc*>   Visible(const PanelContext& a_ctx) const;
		const std::vector<PanelDesc>&   All() const { return panels_; }
		std::vector<const ToolbarItem*> Toolbar(ToolbarAlign a_align) const;

		// The open section; "BuildTab" in the building mode, "ItemTab" in the items mode.
		const std::string& Selected() const;
		// Shows a section wherever it lives: switches the mode, or opens its window.
		void Select(std::string_view a_id);
		// The section to show for the object being picked (or the one already picked).
		void SelectForTarget(std::string_view a_id);

		enum class Mode : std::uint8_t
		{
			Properties,
			Build,
			Items
		};
		Mode                CurrentMode() const { return mode_; }
		std::optional<Mode> Back() const { return back_ ? back_ : fromBuild_ ? std::optional{ Mode::Build } : std::nullopt; }  // where Back leads
		void                GoBack();
		void                ToBuild();
		// a_back: offer the way back; the object in hand is put away.
		void ToProperties(bool a_back);
		void ToItems(bool a_back);

		bool WindowOpen(std::string_view a_id) const { return windows_.contains(a_id); }
		void CloseWindow(std::string_view a_id);

		// Any thread.
		void OnPanelOpened() { opened_.store(true); }  // the next frame starts in Properties
		void OnSceneClick() { clicked_.store(true); }  // an object was clicked in the world: show its properties

		// Every frame before drawing. True: the panel has just been opened.
		bool Validate(const PanelContext& a_ctx);

		// Right dock, properties mode: the buttons of the sections, then the open one.
		void DrawTabs(const PanelContext& a_ctx);
		void DrawSection(const PanelContext& a_ctx);
		void DrawBuild(const PanelContext& a_ctx);
		void DrawItems(const PanelContext& a_ctx);
		// Sections with a window of their own. a_free: the part of the screen between the docks.
		void DrawWindows(const PanelContext& a_ctx, const ImVec4& a_free);

		// Tab with a count badge, "*" for unsaved changes and a tooltip (for tab bars inside sections).
		static bool BeginStyledTab(const char* a_label, const char* a_id, int a_count, bool a_dirty, const char* a_tooltip = nullptr);

	private:
		PanelRegistry() = default;

		const PanelDesc* Find(std::string_view a_id) const;
		void             Leave(Mode a_to, bool a_back);  // changes mode_ and the way back
		bool             AboutObject(std::string_view a_id) const;  // a section of the selected object

		std::vector<PanelDesc>   panels_;
		std::vector<ToolbarItem> toolbar_;
		std::string              selected_;
		std::string              lastTargetSection_{ "ObjectFxTab" };  // reopened when an object is picked
		bool                     lastHadTarget_{ false };
		Mode                     mode_{ Mode::Properties };
		// Two steps are enough: going round between Items and Properties replaces the first one.
		std::optional<Mode>      back_;               // Properties or Items
		bool                     fromBuild_{ false };  // building is at the start of the way
		int                      clickFrames_{ 0 };  // a click may come a frame before its object
		bool                     handWasOn_{ false };
		std::set<std::string, std::less<>> windows_;  // open ones
		std::string              focusWindow_;
		std::atomic<bool>        opened_{ false };
		std::atomic<bool>        clicked_{ false };
	};
}
