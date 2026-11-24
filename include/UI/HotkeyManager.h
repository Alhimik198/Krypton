#pragma once

namespace Krypton::UI
{
	class HotkeyManager
	{
	public:
		static HotkeyManager* GetSingleton();

		void Install();
		bool IsInstalled() const { return installed_; }

		std::uint32_t GetToggleKeyCode() const { return keyToggle_; }
		std::string   GetToggleKeyName() const;

		static std::optional<std::uint32_t> ParseKeySpec(std::string_view a_spec);
		static std::string                  FormatKeyCode(std::uint32_t a_code);

	private:
		HotkeyManager() = default;

		void LoadIniConfig();

		struct ProcessInputQueueHook
		{
			static void thunk(RE::BSTEventSource<RE::InputEvent*>* a_dispatcher, RE::InputEvent* const* a_events);
			static inline REL::Relocation<decltype(thunk)> orig;
		};

		bool          installed_{ false };
		std::uint32_t keyToggle_{ 0x3C };  // F2 default; configurable via Data\SKSE\Plugins\Krypton.ini [Hotkeys] toggle=
	};
}
