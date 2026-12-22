#include "UI/HotkeyManager.h"
#include "Building/BuildMode.h"
#include "Core/PerfMonitor.h"
#include "Core/MainTask.h"
#include "Preview/PreviewSession.h"
#include "UI/InspectorUI.h"
#include "UI/OverlayRenderer.h"
#include "UI/Settings.h"
#include "Utils/FormUtils.h"

namespace Krypton::UI
{
	namespace
	{
		struct KeyAlias
		{
			const char*   name;
			std::uint32_t code;
		};

		constexpr KeyAlias kKeyAliases[] = {
			{ "f1", 0x3B },
			{ "f2", 0x3C },
			{ "f3", 0x3D },
			{ "f4", 0x3E },
			{ "f5", 0x3F },
			{ "f6", 0x40 },
			{ "f7", 0x41 },
			{ "f8", 0x42 },
			{ "f9", 0x43 },
			{ "f10", 0x44 },
			{ "f11", 0x57 },
			{ "f12", 0x58 },
			{ "insert", 0xD2 },
			{ "home", 0xC7 },
			{ "end", 0xCF },
			{ "pageup", 0xC9 },
			{ "pgup", 0xC9 },
			{ "pagedown", 0xD1 },
			{ "pgdn", 0xD1 },
			{ "pause", 0xC5 }
		};

		std::string_view StripInlineComment(std::string_view a_sv)
		{
			const auto semi = a_sv.find(';');
			const auto hash = a_sv.find('#');
			const auto cut = std::min(semi, hash);
			if (cut != std::string_view::npos) {
				a_sv = a_sv.substr(0, cut);
			}
			return a_sv;
		}
	}

	HotkeyManager* HotkeyManager::GetSingleton()
	{
		static HotkeyManager instance;
		return &instance;
	}

	std::optional<std::uint32_t> HotkeyManager::ParseKeySpec(std::string_view a_spec)
	{
		const auto cleaned = FormUtils::Trim(StripInlineComment(a_spec));
		if (cleaned.empty()) {
			return std::nullopt;
		}

		const auto lower = FormUtils::ToLower(cleaned);
		for (const auto& entry : kKeyAliases) {
			if (lower == entry.name) {
				return entry.code;
			}
		}

		try {
			std::size_t idx = 0;
			const auto  code = static_cast<std::uint32_t>(std::stoul(cleaned, &idx, 0));
			if (idx == cleaned.size() && code != 0) {
				return code;
			}
		} catch (...) {
		}
		return std::nullopt;
	}

	std::string HotkeyManager::FormatKeyCode(std::uint32_t a_code)
	{
		for (const auto& entry : kKeyAliases) {
			if (entry.code == a_code) {
				std::string upper = entry.name;
				for (char& ch : upper) {
					ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
				}
				return upper;
			}
		}
		return std::format("0x{:X}", a_code);
	}

	std::string HotkeyManager::GetToggleKeyName() const
	{
		return FormatKeyCode(keyToggle_);
	}

	void HotkeyManager::LoadIniConfig()
	{
		const std::filesystem::path cfgPath = std::filesystem::path("Data") / "SKSE" / "Plugins" / "Krypton.ini";
		std::error_code ec;
		if (!std::filesystem::exists(cfgPath, ec)) {
			return;
		}

		std::ifstream ifs(cfgPath);
		std::string   line;
		std::string   section;
		while (std::getline(ifs, line)) {
			const auto t = FormUtils::Trim(line);
			if (t.empty() || t[0] == ';' || t[0] == '#') {
				continue;
			}
			if (t.front() == '[') {
				const auto close = t.find(']');
				section = FormUtils::ToLower(FormUtils::Trim(
					close != std::string::npos ? std::string_view(t).substr(1, close - 1) : std::string_view(t).substr(1)));
				continue;
			}
			if (!section.empty() && section != "hotkeys") {
				continue;
			}

			const auto eq = t.find('=');
			if (eq == std::string::npos) {
				continue;
			}
			const auto key = FormUtils::ToLower(FormUtils::Trim(std::string_view(t).substr(0, eq)));
			if (key == "toggle") {
				if (const auto parsed = ParseKeySpec(std::string_view(t).substr(eq + 1)); parsed) {
					keyToggle_ = *parsed;
				} else {
					logger::warn("[HotkeyManager] Ignoring invalid toggle key value in {}.", FormUtils::PathToUtf8(cfgPath));
				}
			}
		}
		logger::info("[HotkeyManager] Toggle key from {}: {} (0x{:X})",
			FormUtils::PathToUtf8(cfgPath), GetToggleKeyName(), keyToggle_);
	}

	void HotkeyManager::Install()
	{
		if (installed_) {
			return;
		}
		LoadIniConfig();

		REL::Relocation<std::uintptr_t> target{ RELOCATION_ID(67315, 68617) };
		const auto                      site = target.address() + REL::Relocate(0x7B, 0x7B);
		// Patch only an intact CALL rel32: another plugin may already have replaced it with a JMP.
		if (*reinterpret_cast<const std::uint8_t*>(site) != 0xE8) {
			logger::error("[HotkeyManager] ProcessInputQueue call site 0x{:X} is not a CALL (byte 0x{:02X}); hotkeys disabled.",
				site, *reinterpret_cast<const std::uint8_t*>(site));
			return;
		}
		ProcessInputQueueHook::orig = SKSE::GetTrampoline().write_call<5>(site, ProcessInputQueueHook::thunk);
		installed_ = true;

		logger::info("[HotkeyManager] Installed ProcessInputQueue hook (Toggle={} / 0x{:X})",
			GetToggleKeyName(), keyToggle_);
	}

	void HotkeyManager::ProcessInputQueueHook::thunk(RE::BSTEventSource<RE::InputEvent*>* a_dispatcher, RE::InputEvent* const* a_events)
	{
		// Only Krypton's filtering is timed; orig() below dispatches to the whole game.
		std::optional<Core::PerfMonitor::ScopedHook> timer;
		timer.emplace(Core::PerfMonitor::Hook::InputQueue);
		auto callOrig = [&](RE::InputEvent* const* a_ev) {
			timer.reset();
			orig(a_dispatcher, a_ev);
		};

		if (!a_events) {
			callOrig(a_events);
			return;
		}

		auto* self = GetSingleton();
		auto* overlay = OverlayRenderer::GetSingleton();
		const bool overlayVisible = overlay->IsVisible();

		auto* ui = RE::UI::GetSingleton();
		const bool inMenu = ui && (ui->IsApplicationMenuOpen() ||
									  ui->IsItemMenuOpen() ||
									  ui->IsModalMenuOpen() ||
									  ui->GameIsPaused() ||
									  ui->IsMenuOpen(RE::Console::MENU_NAME) ||
									  ui->IsMenuOpen(RE::MainMenu::MENU_NAME) ||
									  ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME));

		// Never hijack keys while Skyrim menus are open unless our overlay itself is already active.
		if (inMenu && !overlayVisible) {
			callOrig(a_events);
			return;
		}

		RE::InputEvent* first = *a_events;
		RE::InputEvent* last = *a_events;
		std::size_t     keptCount = 0;

		for (auto* cur = *a_events; cur != nullptr; cur = cur->next) {
			bool suppress = false;

			if (auto* btn = cur->AsButtonEvent(); btn) {
				const auto dev = btn->GetDevice();
				const auto code = btn->GetIDCode();

				if (dev == RE::INPUT_DEVICE::kKeyboard && btn->IsDown() && code == self->keyToggle_) {
					if (overlayVisible) {
						// Asks first when there are unsaved previews (handled by the panel).
						InspectorUI::RequestClose();
					} else {
						Core::QueueMainTask([]() {
							Preview::PreviewSession::GetSingleton()->OpenPanel();
						});
					}
					suppress = true;
				} else if (overlayVisible && dev == RE::INPUT_DEVICE::kMouse &&
						   code == RE::BSWin32MouseDevice::Key::kRightButton) {
					// Hold RMB over the scene: walk and look around without closing the panel.
					if (btn->IsDown() && !overlay->IsMouseOverUi() && Settings::GetSingleton()->Get().freeLook) {
						overlay->SetFreeLook(true);
					} else if (btn->IsUp()) {
						overlay->SetFreeLook(false);
					}
					suppress = true;
				} else if (overlayVisible && dev == RE::INPUT_DEVICE::kMouse && overlay->IsFreeLook() &&
						   Building::BuildMode::GetSingleton()->IsActive() &&
						   (code == RE::BSWin32MouseDevice::Key::kLeftButton || code == RE::BSWin32MouseDevice::Key::kWheelUp ||
							   code == RE::BSWin32MouseDevice::Key::kWheelDown)) {
					// Building while walking: the click places instead of attacking, the wheel turns the object.
					if (btn->IsDown()) {
						if (code == RE::BSWin32MouseDevice::Key::kLeftButton) {
							Building::BuildMode::GetSingleton()->FreeLookClick();
						} else {
							overlay->AddMouseWheel(code == RE::BSWin32MouseDevice::Key::kWheelUp ? 1.0f : -1.0f);
						}
					}
					suppress = true;
				} else if (overlayVisible && dev == RE::INPUT_DEVICE::kMouse && btn->IsDown() && !overlay->IsFreeLook()) {
					if (code == RE::BSWin32MouseDevice::Key::kWheelUp) {
						overlay->AddMouseWheel(1.0f);
					} else if (code == RE::BSWin32MouseDevice::Key::kWheelDown) {
						overlay->AddMouseWheel(-1.0f);
					}
				}
			}

			// While the panel is open, lock all game input so mouse/keyboard stay exclusively in the overlay
			// (free look hands movement and camera back to the game).
			if (overlayVisible && !overlay->IsFreeLook()) {
				suppress = true;
			}

			if (suppress) {
				if (cur != last) {
					last->next = cur->next;
				} else {
					last = cur->next;
					first = cur->next;
				}
			} else {
				last = cur;
				++keptCount;
			}
		}

		if (keptCount == 0) {
			constexpr RE::InputEvent* const empty[] = { nullptr };
			callOrig(empty);
		} else {
			RE::InputEvent* const out[] = { first };
			callOrig(out);
		}
	}
}
