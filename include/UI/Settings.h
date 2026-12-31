#pragma once

namespace Krypton::UI
{
	// Interface preferences, edited from the in-panel Settings popup and stored in
	// Data/SKSE/Plugins/Krypton/Krypton_Settings.json (written from a worker thread).
	struct UiSettings
	{
		std::string language;              // "" = English (default); otherwise a code from Krypton/Languages/<code>.json
		float       uiScale{ 1.0f };       // 0.8 .. 1.6
		bool        freeLook{ true };      // hold RMB over the scene to walk / look around with the panel open
		bool        confirmDangerous{ true };
		bool        gizmoHotkeys{ true };  // W / E / R / Q switch gizmo mode
		bool        showToasts{ true };
		// Side panels (docked to the screen edges). Width 0 = automatic from the screen size.
		float       leftDockW{ 0.0f };
		float       rightDockW{ 0.0f };
		bool        leftDockOpen{ true };
		bool        rightDockOpen{ true };
		std::vector<std::string> recentRefs;  // most recent first, "spec|display name"
		int         itemSource{ 1 };  // Items: the list shown last (0 mods, 1 inventory, 2 clones)
		std::string buildUi;  // Build section state (tab, filters, tile size...), JSON text owned by BuildPanel
	};

	class Settings
	{
	public:
		static Settings* GetSingleton();

		void              Load();
		void              SaveAsync();
		const UiSettings& Get() const { return data_; }
		UiSettings&       Edit() { return data_; }  // call SaveAsync() afterwards

		// Applies the language from the settings (auto-detects on first run).
		void ApplyLanguage();

		void AddRecentRef(std::string_view a_spec, std::string_view a_name);

	private:
		Settings() = default;
		UiSettings data_;
		bool       loaded_{ false };
	};
}
