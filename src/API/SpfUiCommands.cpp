#include "API/SpfBridge.h"

#include "UI/OverlayRenderer.h"
#include "UI/ScriptPointer.h"
#include "UI/UiItems.h"
#include "Utils/FormUtils.h"

// ui, pointer, text and key: whatever has no command of its own is reached by reading the drawn windows
// and clicking in them.

namespace Krypton::API::SpfBridge
{
	namespace
	{
		using UI::OverlayRenderer;
		using UI::ScriptPointer;
		using UI::UiItems;
		using Step = ScriptPointer::Step;

		void NeedPanel()
		{
			if (!OverlayRenderer::GetSingleton()->IsVisible()) {
				Fail("window_closed", "the panel is closed");
			}
		}

		std::string CleanName(const std::string& a_name)
		{
			const auto at = a_name.find("###");
			return at == std::string::npos ? a_name : at == 0 ? a_name.substr(3) : a_name.substr(0, at);
		}

		// Plays the steps, one a frame, and tells where the pointer ended.
		json Play(std::vector<Step> a_steps)
		{
			const auto count = a_steps.size();
			OnRender([steps = std::move(a_steps)]() mutable -> json {
				NeedPanel();
				auto* p = ScriptPointer::GetSingleton();
				if (p->Busy()) {
					Fail("busy", "the last command is still going on");
				}
				p->Queue(std::move(steps));
				return {};
			});
			const bool done = WaitFor(3000ms + 50ms * count, &OnRender, []() {
				return !ScriptPointer::GetSingleton()->Busy() || !OverlayRenderer::GetSingleton()->IsVisible();
			});
			return OnRender([done]() {
				const auto* p = ScriptPointer::GetSingleton();
				const auto& s = p->Get();
				return json{ { "done", done }, { "panel", OverlayRenderer::GetSingleton()->IsVisible() }, { "x", Num(s.pos.x) }, { "y", Num(s.pos.y) },
					{ "held", p->Held() }, { "window", CleanName(s.window) }, { "item", s.item }, { "active", s.active }, { "text_field", s.textField }, { "popup", s.popup } };
			});
		}

		int Mods(const json& a_args)
		{
			int                mods = 0;
			std::istringstream in(FormUtils::ToLower(Text(a_args, "mods").value_or("")));
			for (std::string m; std::getline(in, m, '+');) {
				m = FormUtils::Trim(m);
				if (m == "ctrl") mods |= ImGuiMod_Ctrl;
				else if (m == "shift") mods |= ImGuiMod_Shift;
				else if (m == "alt") mods |= ImGuiMod_Alt;
				else if (!m.empty()) Fail("bad_args", "'mods' is made of ctrl, shift and alt, as \"ctrl+shift\"");
			}
			return mods;
		}

		std::optional<ImVec2> Point(const json& a_args, const char* a_x, const char* a_y)
		{
			const auto x = Number(a_args, a_x, 0.0f, 1.0f), y = Number(a_args, a_y, 0.0f, 1.0f);
			if (x.has_value() != y.has_value()) {
				Fail("bad_args", std::format("'{}' and '{}' go together", a_x, a_y));
			}
			return x ? std::optional{ ImVec2(*x, *y) } : std::nullopt;
		}

		json Pointer(const json& a_args, std::size_t)
		{
			const auto pos = Point(a_args, "x", "y"), to = Point(a_args, "to_x", "to_y");
			const auto action = Text(a_args, "action").value_or("move");
			const auto amount = static_cast<int>(Integer(a_args, "amount", -50, 50).value_or(-1));
			const int  mods = Mods(a_args);

			if (action == "release") {
				OnRender([]() -> json {
					ScriptPointer::GetSingleton()->Release();
					return {};
				});
				return { { "done", true }, { "held", false } };
			}
			std::vector<Step> steps;
			steps.push_back({ .pos = pos, .mods = mods });  // it is there a frame before anything is pressed
			steps.push_back({});
			const auto press = [&](int a_button, bool a_down) { steps.push_back({ .button = a_button, .down = a_down }); };
			const auto click = [&](int a_button) {
				press(a_button, true);
				press(a_button, false);
			};
			if (action == "click") {
				click(0);
			} else if (action == "double") {
				click(0);
				click(0);
			} else if (action == "right") {
				click(1);
			} else if (action == "middle") {
				click(2);
			} else if (action == "wheel") {
				for (int i = 0; i < std::abs(amount); ++i) {
					steps.push_back({ .wheel = amount > 0 ? 1.0f : -1.0f });
				}
			} else if (action == "drag") {
				if (!pos || !to) {
					Fail("bad_args", "'drag' goes from x, y to to_x, to_y");
				}
				press(0, true);
				for (int i = 1; i <= 10; ++i) {
					const float t = static_cast<float>(i) / 10.0f;
					steps.push_back({ .pos = ImVec2(pos->x + (to->x - pos->x) * t, pos->y + (to->y - pos->y) * t) });
				}
				steps.push_back({});
				press(0, false);
			} else if (action != "move") {
				Fail("bad_args", "'action' must be one of: move, click, double, right, middle, drag, wheel, release");
			}
			if (mods) {
				steps.push_back({ .mods = 0 });
			}
			return Play(std::move(steps));
		}

		json TypeText(const json& a_args, std::size_t)
		{
			const auto text = Text(a_args, "text");
			if (!text || text->empty()) {
				Fail("bad_args", "'text' is missing");
			}
			OnRender([]() -> json {
				NeedPanel();
				auto* p = ScriptPointer::GetSingleton();
				if (!p->Held() || !p->Get().textField) {
					Fail("no_field", "click a text field first (pointer), then type");
				}
				return {};
			});
			std::vector<Step> steps;
			if (Flag(a_args, "replace").value_or(false)) {
				steps.push_back({ .mods = ImGuiMod_Ctrl });
				steps.push_back({ .down = true, .key = ImGuiKey_A });
				steps.push_back({ .down = false, .key = ImGuiKey_A });
				steps.push_back({ .mods = 0 });
			}
			steps.push_back({ .text = *text });
			return Play(std::move(steps));
		}

		json Key(const json& a_args, std::size_t)
		{
			const auto name = Text(a_args, "name").value_or("");
			const int  mods = Mods(a_args);
			ImGuiKey   key = ImGuiKey_None;
			for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
				if (FormUtils::IEquals(ImGui::GetKeyName(static_cast<ImGuiKey>(k)), name)) {
					key = static_cast<ImGuiKey>(k);
				}
			}
			if (key == ImGuiKey_None || key >= ImGuiKey_MouseLeft) {
				Fail("bad_args", std::format("no such key '{}' (Enter, Escape, Delete, LeftArrow, F5, A...)", name));
			}
			std::vector<Step> steps;
			steps.push_back({ .mods = mods });
			steps.push_back({ .down = true, .key = key });
			steps.push_back({ .down = false, .key = key });
			steps.push_back({ .mods = 0 });
			// without a pointer of its own yet the keys would come with the mouse at 0, 0: start from the middle
			steps.front().pos = OnRender([]() { return json(ScriptPointer::GetSingleton()->Held()); }).get<bool>() ? std::nullopt : std::optional{ ImVec2(0.5f, 0.5f) };
			return Play(std::move(steps));
		}

		json Ui(const json& a_args, std::size_t a_room)
		{
			const auto filter = FormUtils::ToLower(Text(a_args, "filter").value_or(""));
			const auto window = FormUtils::ToLower(Text(a_args, "window").value_or(""));
			const bool texts = Flag(a_args, "texts").value_or(true);
			const auto offset = static_cast<std::size_t>(Integer(a_args, "offset", 0, 10000).value_or(0));
			const auto limit = static_cast<std::size_t>(Integer(a_args, "limit", 1, 1000).value_or(300));
			if (offset == 0) {  // the next pages go on with the same picture
				OnRender([]() -> json {
					NeedPanel();
					UiItems::GetSingleton()->Ask();
					return {};
				});
				if (!WaitFor(2000ms, &OnRender, []() { return !UiItems::GetSingleton()->Waiting(); })) {
					Fail("timeout", "no frame was drawn in time");
				}
			}
			return OnRender([=]() {
				const auto* ui = UiItems::GetSingleton();
				const auto  scr = ui->Screen();
				const float w = std::max(1.0f, scr.x), h = std::max(1.0f, scr.y);
				const auto  share = [](float a_v) { return std::round(static_cast<double>(a_v) * 10000.0) / 10000.0; };
				const auto  fits = [&](const std::string& a_window, const std::string& a_words) {
					return (window.empty() || FormUtils::ToLower(a_window).find(window) != std::string::npos) &&
					       (filter.empty() || FormUtils::ToLower(a_words).find(filter) != std::string::npos);
				};
				std::vector<json> lines;
				for (const auto& it : ui->Items()) {
					if (!fits(it.window, it.label + " " + it.text)) {
						continue;
					}
					json line{ { "text", it.text.empty() ? it.label : it.text }, { "id", it.id }, { "kind", it.input ? "input" : it.checkable ? "check" : "item" },
						{ "x", share((it.rect.x + it.rect.z) * 0.5f / w) }, { "y", share((it.rect.y + it.rect.w) * 0.5f / h) }, { "w", share((it.rect.z - it.rect.x) / w) },
						{ "h", share((it.rect.w - it.rect.y) / h) }, { "enabled", !it.disabled }, { "window", it.window } };
					if (!it.label.empty() && it.label != it.text) line["label"] = it.label;
					if (it.covered) line["covered"] = true;
					if (it.checkable) line["checked"] = it.checked;
					lines.push_back(std::move(line));
				}
				for (const auto& t : ui->Texts()) {
					if (texts && fits(t.window, t.text)) {
						lines.push_back({ { "text", t.text }, { "id", 0 }, { "kind", "text" }, { "x", share(t.pos.x / w) }, { "y", share(t.pos.y / h) }, { "window", t.window } });
					}
				}
				json        list = json::array();
				std::size_t used = 1024, at = offset;
				for (; at < lines.size() && list.size() < limit; ++at) {
					used += Dump(lines[at]).size() + 1;
					if (used > a_room && !list.empty()) {
						break;
					}
					list.push_back(std::move(lines[at]));
				}
				return json{ { "screen", json::array({ Num(scr.x), Num(scr.y) }) }, { "total", lines.size() }, { "offset", offset },
					{ "next_offset", at < lines.size() ? json(at) : json(nullptr) }, { "items", std::move(list) } };
			});
		}

		constexpr Command kCommands[] = {
			{ "ui", "What the open panel shows: every element one can click and the texts beside them.",
				R"({"filter":"str?","window":"str?","texts":"bool?","offset":"int?","limit":"int?"})", &Ui },
			{ "pointer", "A mouse for Krypton's panel and the scene behind it alone.",
				R"({"action":"str?","x":"float?","y":"float?","to_x":"float?","to_y":"float?","amount":"int?","mods":"str?"})", &Pointer },
			{ "text", "Type into the text field that was clicked.", R"({"text":"str","replace":"bool?"})", &TypeText },
			{ "key", "Press a key for Krypton's panel alone.", R"({"name":"str","mods":"str?"})", &Key },
		};
	}

	std::span<const Command> UiCommands() { return kCommands; }
}
