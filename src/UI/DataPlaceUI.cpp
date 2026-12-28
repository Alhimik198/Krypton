#include "UI/DataPlaceUI.h"
#include "Core/DataPlace.h"
#include "Core/MainTask.h"
#include "UI/Localization.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"

#include <shellapi.h>

namespace Krypton::UI::DataPlaceUI
{
	namespace
	{
		namespace P = Core::DataPlace;

		struct State  // render thread
		{
			bool        open{ false };
			bool        mod{ false };
			bool        busy{ false };
			char        name[64]{ "Krypton Data" };
			std::string error;
			int         moved{ -1 };  // old files put aside, -1: not counted yet
		};
		State g;

		std::mutex                 g_lock;
		std::optional<std::string> g_result;  // main thread -> render thread
		std::optional<int>         g_moved;

		void CountMoved()
		{
			g.moved = -1;
			Core::QueueMainTask([]() {
				const auto       n = static_cast<int>(P::MovedFiles().size());
				std::scoped_lock lk(g_lock);
				g_moved = n;
			});
		}

		std::string Shown(std::filesystem::path a_p) { return FormUtils::PathToUtf8(a_p.make_preferred()); }

		// What is to be done now, or empty.
		std::string Todo(const P::Info& a_i)
		{
			switch (a_i.state) {
			case P::State::Old:
				return Tr("Krypton's data lie in the folder of another mod or in Data. Choose a safe place for them.");
			case P::State::Waiting:
				return a_i.kind == P::Kind::Mod ?
				           TrF("Switch the mod \"{}\" on in Mod Organizer (refresh the list with F5 if it is not there), leave it at the end and restart the game. Until then swapped models and new deletions may not work.", a_i.mod) :
				           std::string(Tr("The data were copied to Overwrite. Restart the game to finish."));
			case P::State::Off:
				return TrF("The mod \"{}\" with Krypton's data is switched off: the game runs without your changes and nothing can be saved.", a_i.mod);
			case P::State::Conflict:
				return Tr("Several folders hold Krypton's data and none of them is switched on. Switch on the right one and restart the game.");
			default:
				if (!a_i.hides.empty()) {
					return TrF("Another BOS file hides Krypton's: {}. Rename or remove it, otherwise deletions made with Krypton do not work.", Shown(a_i.hides));
				}
				return a_i.others.empty() ? std::string{} : TrF("Another folder holds an older copy of Krypton's data; it is not used: {}", Shown(a_i.others.front()));
			}
		}

		void OpenFolder()
		{
			std::error_code ec;
			auto            dir = P::SettingsDir();
			if (!std::filesystem::exists(dir, ec)) {
				dir = P::Root();
			}
			const auto full = std::filesystem::absolute(dir, ec);
			std::thread([full]() { ::ShellExecuteW(nullptr, L"open", full.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }).detach();
		}
	}

	bool IsOpen() { return g.open; }

	void DrawNotice()
	{
		const auto info = P::Get();
		if (!info.canChoose) {
			return;
		}
		const auto todo = Todo(info);
		if (todo.empty()) {
			return;
		}
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextColored(info.state == P::State::Off || info.state == P::State::Conflict ? Theme::kBad : Theme::kWarn, "%s", todo.c_str());
		ImGui::PopTextWrapPos();
		if (ImGui::SmallButton(Tr("Place of the data...##dpN"))) {
			g.open = true;
		}
		ImGui::Separator();
	}

	void DrawLine()
	{
		const auto info = P::Get();
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextUnformatted(Tr("Krypton keeps your work here:"));
		ImGui::TextColored(Theme::kMuted, "%s", Shown(P::SettingsDir()).c_str());
		ImGui::PopTextWrapPos();
		if (ImGui::SmallButton(Tr("Open folder##dp"))) {
			OpenFolder();
		}
		if (info.canChoose) {
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Place of the data...##dpL"))) {
				g.open = true;
			}
		}
	}

	void DrawWindow()
	{
		{
			std::scoped_lock lk(g_lock);
			if (g_moved) {
				g.moved = *g_moved;
				g_moved.reset();
			}
			if (g_result) {
				g.busy = false;
				g.error = std::move(*g_result);
				g_result.reset();
				if (g.error.empty()) {
					Widgets::Notify(Tr("The data were copied. The old files stay until the new place works."));
				}
			}
		}
		if (!g.open) {
			return;
		}
		const auto           info = P::Get();
		const ImGuiViewport* vp = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(std::min(ImGui::GetFontSize() * 38.0f, vp->WorkSize.x * 0.95f), 0.0f), ImGuiCond_Always);
		if (ImGui::Begin(std::format("{}###KryptonDataPlace", Tr("Where Krypton keeps your work")).c_str(), &g.open,
				ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
			if (ImGui::IsWindowAppearing()) {
				CountMoved();
			}
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextUnformatted(TrF("Now: {}", Shown(P::SettingsDir())).c_str());
			if (const auto todo = Todo(info); !todo.empty()) {
				ImGui::TextColored(Theme::kWarn, "%s", todo.c_str());
			}
			ImGui::Separator();
			ImGui::BeginDisabled(!P::CanWrite() || g.busy);
			if (ImGui::RadioButton(Tr("Overwrite of Mod Organizer"), !g.mod)) {
				g.mod = false;
			}
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Always on, nothing to switch on. Updates of mods do not touch it. Do not clear Overwrite by hand."));
			if (ImGui::RadioButton(Tr("A mod of its own"), g.mod)) {
				g.mod = true;
			}
			ImGui::TextColored(Theme::kMuted, "%s",
				Tr("Can be switched off to play or test without your changes. Switch it on once in Mod Organizer and restart; until then deletions and swapped models may not work."));
			std::string why;
			if (g.mod) {
				ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18.0f);
				ImGui::InputText("##dpName", g.name, sizeof(g.name));
				why = P::CheckModName(g.name);
				if (!why.empty()) {
					ImGui::TextColored(Theme::kBad, "%s", Tr(why.c_str()));
				}
			}
			ImGui::TextColored(Theme::kMuted, "%s", Tr("The files are copied and compared. The old ones stay and are renamed only after a start that uses the new place."));
			if (!g.error.empty()) {
				ImGui::TextColored(Theme::kBad, "%s", Widgets::TranslateStatus(g.error).c_str());
			}
			ImGui::PopTextWrapPos();
			ImGui::Separator();
			const bool same = info.state != P::State::Old && (g.mod ? info.kind == P::Kind::Mod && info.mod == g.name : info.kind == P::Kind::Overwrite);
			ImGui::BeginDisabled(!why.empty() || same);
			if (Widgets::PrimaryButton(g.busy ? Tr("Copying...") : Tr("Move here##dp"))) {
				g.busy = true;
				g.error.clear();
				Core::QueueMainTask([kind = g.mod ? P::Kind::Mod : P::Kind::Overwrite, name = std::string(g.name)]() {
					auto             err = P::Move(kind, name);
					std::scoped_lock lk(g_lock);
					g_result = std::move(err);
				});
			}
			ImGui::EndDisabled();
			ImGui::EndDisabled();
			if (g.moved > 0) {
				ImGui::SameLine();
				if (ImGui::Button(TrF("Delete {} old files...##dp", g.moved).c_str())) {
					Widgets::Ask(Tr("Delete the old files?"),
						TrF("{} files (*.moved) are left from moving the data. The new place works, so they are no longer needed. They cannot be brought back.", g.moved),
						{ Widgets::DialogChoice{ Tr("Delete"), []() {
							 Core::QueueMainTask([]() {
								 P::DeleteMoved();
								 const auto       n = static_cast<int>(P::MovedFiles().size());
								 std::scoped_lock lk(g_lock);
								 g_moved = n;
							 });
						 }, true, false } });
				}
			}
			ImGui::SameLine();
			if (ImGui::Button(Tr("Open folder##dpW"))) {
				OpenFolder();
			}
			if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput) {
				g.open = false;
			}
		}
		ImGui::End();
	}
}
