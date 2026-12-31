#include "UI/ProjectUI.h"
#include "Building/PlacementStore.h"
#include "Core/DataPlace.h"
#include "Core/MainTask.h"
#include "UI/BuildUI.h"
#include "UI/Localization.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"

#include <shellapi.h>

namespace Krypton::UI::ProjectUI
{
	namespace
	{
		namespace B = Krypton::Building;

		enum class Ask
		{
			None,
			New,
			Rename,
			Copy
		};
		struct NameWindow
		{
			Ask         what{ Ask::None };
			std::string project;
			char        name[49]{};
		};
		struct ExportWindow
		{
			bool        open{ false };
			bool        busy{ false };
			bool        unowned{ false };
			std::string project;
			char        mod[101]{};
			std::string error;
			std::string done;  // what is left to do, after a success
			int         unownedCount{ -1 };
			bool        unownedRules{ false };
			int         unownedRuleCount{ -1 };
		};
		NameWindow   g_name;
		ExportWindow g_export;

		std::mutex g_lock;  // main thread -> render thread
		struct Results
		{
			std::optional<std::string>                         error;
			std::optional<std::pair<std::string, std::string>> exported;  // error, note
			std::optional<std::pair<int, int>>                 unowned;  // changes, rules
		} g_results;

		std::string Message(const std::string& a_text) { return Widgets::TranslateStatus(a_text); }

		// Runs on the main thread; a non-empty text is shown as a message.
		void Do(std::function<std::string()> a_fn)
		{
			Core::QueueMainTask([fn = std::move(a_fn)]() {
				auto err = fn();
				if (!err.empty()) {
					std::scoped_lock lk(g_lock);
					g_results.error = std::move(err);
				}
			});
		}

		void AskName(Ask a_what, const std::string& a_project)
		{
			g_name.what = a_what;
			g_name.project = a_project;
			std::snprintf(g_name.name, sizeof(g_name.name), "%s", a_what == Ask::Rename ? a_project.c_str() : "");
		}

		std::optional<B::SetInfo> Info(const std::string& a_name)
		{
			for (auto& s : B::PlacementStore::GetSingleton()->Sets()) {
				if (s.name == a_name) {
					return s;
				}
			}
			return std::nullopt;
		}

		void OpenInExplorer(const std::filesystem::path& a_path)
		{
			std::error_code ec;
			const auto      full = std::filesystem::absolute(a_path, ec);
			std::thread([full]() { ::ShellExecuteW(nullptr, L"explore", full.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }).detach();
		}

		std::filesystem::path ModDir(const std::string& a_mod)
		{
			return Core::DataPlace::ModsDir() / std::filesystem::path{ std::u8string(a_mod.begin(), a_mod.end()) };
		}

		void DrawNameWindow()
		{
			if (g_name.what == Ask::None) {
				return;
			}
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
			ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 26.0f, 0.0f));
			bool        open = true;
			const char* title = g_name.what == Ask::New ? Tr("New project") : g_name.what == Ask::Rename ? Tr("Rename project") : Tr("Copy project");
			if (ImGui::Begin(std::format("{}###KryptonProjectName", title).c_str(), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
				ImGui::PushTextWrapPos(0.0f);
				if (g_name.what == Ask::Copy) {
					ImGui::TextColored(Theme::kMuted, "%s", Tr("The copy is switched off, otherwise every object would stand twice. Changes of existing objects are copied for an export; switched on here, they stay with the original."));
				}
				if (ImGui::IsWindowAppearing()) {
					ImGui::SetKeyboardFocusHere();
				}
				ImGui::SetNextItemWidth(-1.0f);
				const bool enter = ImGui::InputTextWithHint("##prName", Tr("Name"), g_name.name, sizeof(g_name.name), ImGuiInputTextFlags_EnterReturnsTrue);
				const std::string name = g_name.name;
				const auto why = B::PlacementStore::GetSingleton()->ValidateSetName({ .name = name, .kind = B::SetKind::Esl, .isNew = true });
				if (!why.empty() && !name.empty()) {
					ImGui::TextColored(Theme::kBad, "%s", Message(why).c_str());
				}
				ImGui::PopTextWrapPos();
				ImGui::BeginDisabled(!why.empty());
				if (Widgets::PrimaryButton(Tr("OK##pr")) || (enter && why.empty())) {
					Do([what = g_name.what, from = g_name.project, name]() {
						auto* st = B::PlacementStore::GetSingleton();
						return what == Ask::New ? st->CreateProject(name) : what == Ask::Rename ? st->RenameProject(from, name) : st->CopyProject(from, name);
					});
					open = false;
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				if (ImGui::Button(Tr("Cancel##pr")) || (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && ImGui::IsWindowFocused())) {
					open = false;
				}
			}
			ImGui::End();
			if (!open) {
				g_name.what = Ask::None;
			}
		}

		void StartExport(bool a_again)
		{
			auto& w = g_export;
			w.busy = true;
			w.error.clear();
			Core::QueueMainTask([req = B::ExportRequest{ w.project, w.mod, a_again, w.unowned, w.unownedRules }]() {
				std::string      note;
				auto             err = B::PlacementStore::GetSingleton()->Export(req, note);
				std::scoped_lock lk(g_lock);
				g_results.exported = std::pair{ std::move(err), std::move(note) };
			});
		}

		// What somebody who gets the mod needs for the rules in it, and what never goes along.
		void DrawNeeds()
		{
			ImGui::TextColored(Theme::kWarn, "%s", Tr("Placed objects, moves and deletions work for everybody. Light, effects, sounds, materials, swapped models and items work only where Krypton is installed too; light also needs ENB, and objects replaced by another one (Form) need Base Object Swapper."));
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Not in the mod: frozen objects, switched-off collision."));
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Swapped models are copied from other mods: ask their authors before you publish the mod."));
		}

		void DrawExportWindow()
		{
			auto& w = g_export;
			if (!w.open) {
				return;
			}
			const auto info = Info(w.project);
			if (!info) {
				w.open = false;
				return;
			}
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
			ImGui::SetNextWindowSize(ImVec2(std::min(ImGui::GetFontSize() * 38.0f, vp->WorkSize.x * 0.95f), 0.0f));
			const bool mo2 = !Core::DataPlace::ModsDir().empty();
			if (ImGui::Begin(std::format("{}###KryptonExport", TrF("Export \"{}\" as a mod", w.project)).c_str(), &w.open,
					ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
				ImGui::PushTextWrapPos(0.0f);
				if (!w.done.empty()) {
					ImGui::TextColored(Theme::kGood, "%s", Tr("The mod is ready."));
					ImGui::TextUnformatted(w.done.c_str());
					ImGui::TextColored(Theme::kMuted, "%s", Tr("Once the game has started with the mod on, the project lives in the mod: switch the mod off and everything of the project is gone."));
					if (info->rules > 0) {
						DrawNeeds();
					}
					ImGui::PopTextWrapPos();
					if (mo2 && ImGui::Button(Tr("Open folder##ex"))) {
						OpenInExplorer(ModDir(w.mod));
					}
					ImGui::SameLine();
					if (Widgets::PrimaryButton(Tr("Close##ex"))) {
						w.open = false;
					}
					ImGui::End();
					return;
				}
				const auto pending = B::PlacementStore::GetSingleton()->Pending();
				const bool inUse = B::PlacementStore::GetSingleton()->Current() == w.project;
				const auto rules = info->rules + (inUse ? pending.newRules : 0);
				ImGui::TextUnformatted(TrF("Goes along: {} placed object(s), {} change(s) of existing objects, {} other rule(s) (light, effects, sounds, materials, models, items, replaced objects).", info->count,
					info->edits, rules).c_str());
				const auto here = pending.bySet.contains(w.project) ? pending.bySet.at(w.project) : B::PendingInfo::Of{};
				const auto added = inUse ? pending.added : 0;
				if (added + here.All() > 0) {
					ImGui::TextUnformatted(TrF("Unsaved work is saved into the project first: {} new, {} moved, {} removed, {} change(s) of existing objects.", added,
						here.moved, here.removed, here.edits).c_str());
				}
				if (w.unownedCount > 0) {
					ImGui::Checkbox(TrF("Also take {} change(s) of existing objects that belong to no project##exU", w.unownedCount).c_str(), &w.unowned);
				}
				if (w.unownedRuleCount > 0) {
					ImGui::Checkbox(TrF("Also take {} rule(s) that belong to no project##exR", w.unownedRuleCount).c_str(), &w.unownedRules);
					Widgets::Tooltip(Tr("Light, effects, sounds, materials, models, items, replaced objects."));
				}
				if (rules > 0 || w.unownedRules) {
					DrawNeeds();
				}
				if (const auto frozen = B::PlacementStore::GetSingleton()->FrozenEdits(w.project); !frozen.empty()) {
					std::string names;
					for (std::size_t i = 0; i < std::min<std::size_t>(frozen.size(), 6); ++i) {
						names += (i ? ", " : "") + frozen[i];
					}
					ImGui::TextColored(Theme::kWarn, "%s", TrF("{} of them are frozen in place or have no collision. A plugin cannot hold that: it works only with Krypton and its saved change, without them the object can fall: {}", frozen.size(), names).c_str());
				}
				if (info->kind == B::SetKind::Esl) {
					ImGui::TextUnformatted(TrF("The present {} is put aside (*.moved) at the next game start, because it would hide the one in the mod.", B::PluginFileOf(w.project)).c_str());
				}
				if (info->off) {
					ImGui::TextColored(Theme::kWarn, "%s", Tr("The project is switched off here; the mod will show its objects all the same."));
				}
				ImGui::Separator();
				B::ExportRequest req{ w.project, w.mod, false, w.unowned, w.unownedRules };
				std::string      why;
				if (mo2) {
					ImGui::TextUnformatted(Tr("Name of the mod in Mod Organizer"));
					ImGui::SetNextItemWidth(-1.0f);
					ImGui::InputText("##exMod", w.mod, sizeof(w.mod));
					req.mod = w.mod;
				}
				const auto target = B::PlacementStore::GetSingleton()->CheckExport(req, why);
				if (!why.empty()) {
					ImGui::TextColored(Theme::kBad, "%s", Message(why).c_str());
				} else {
					auto path = mo2 ? ModDir(w.mod) : std::filesystem::path{ "Data" };
					ImGui::TextColored(Theme::kMuted, "%s", FormUtils::PathToUtf8(path.make_preferred()).c_str());
				}
				if (!w.error.empty()) {
					ImGui::TextColored(Theme::kBad, "%s", Message(w.error).c_str());
				}
				ImGui::PopTextWrapPos();
				ImGui::Separator();
				ImGui::BeginDisabled(w.busy || target == B::PlacementStore::ExportTarget::Taken);
				const bool again = target == B::PlacementStore::ExportTarget::Again;
				if (Widgets::PrimaryButton(w.busy ? Tr("Exporting...") : again ? Tr("Update the mod##ex") : Tr("Export##ex"))) {
					if (again) {
						Widgets::Ask(Tr("Update the mod?"), TrF("The project \"{}\" in the mod \"{}\" is replaced by its present state.", w.project, w.mod),
							{ Widgets::DialogChoice{ Tr("Update"), []() { StartExport(true); }, false, true } });
					} else {
						StartExport(false);
					}
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				if (ImGui::Button(Tr("Cancel##ex")) || (!w.busy && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput && !Widgets::IsDialogOpen())) {
					w.open = false;
				}
			}
			ImGui::End();
		}
	}

	bool IsOpen() { return g_export.open || g_name.what != Ask::None; }

	void OpenExport(const std::string& a_project)
	{
		const auto info = Info(a_project);
		g_export = {};
		g_export.open = info.has_value();
		g_export.project = a_project;
		std::snprintf(g_export.mod, sizeof(g_export.mod), "%s", info && !info->mod.empty() ? info->mod.c_str() : a_project.c_str());
		Core::QueueMainTask([]() {
			auto*            st = B::PlacementStore::GetSingleton();
			const auto       n = std::pair{ static_cast<int>(st->UnownedEdits()), static_cast<int>(st->UnownedRules()) };
			std::scoped_lock lk(g_lock);
			g_results.unowned = n;
		});
	}

	void DrawPicker()
	{
		auto*      store = B::PlacementStore::GetSingleton();
		const auto current = store->Current();
		ImGui::PushStyleColor(ImGuiCol_Text, current.empty() ? Theme::kWarn : ImGui::GetStyleColorVec4(ImGuiCol_Text));
		if (ImGui::Button(std::format("{}##prPick", current.empty() ? std::string(Tr("Project: choose")) : TrF("Project: {}", current)).c_str())) {
			ImGui::OpenPopup("##prList");
		}
		ImGui::PopStyleColor();
		Widgets::Tooltip(Tr("New objects, changes of existing objects, light, effects, sounds, materials, models, items and replaced objects go to this project when you save them."));
		if (ImGui::BeginPopup("##prList")) {
			for (const auto& s : store->Sets()) {
				auto label = std::format("{}  ({})", s.name, s.count);
				if (s.off || s.modOff) {
					label += std::string("  ") + (s.off ? Tr("off") : Tr("its mod is off"));
				}
				if (ImGui::MenuItem(std::format("{}##pr_{}", label, s.name).c_str(), nullptr, s.name == current)) {
					Do([name = s.name]() { return B::PlacementStore::GetSingleton()->SetCurrent(name); });
				}
			}
			ImGui::Separator();
			if (ImGui::MenuItem(Tr("New project..."))) {
				AskName(Ask::New, {});
			}
			if (ImGui::BeginMenu(Tr("Bring back a deleted project"))) {
				static std::vector<std::string> s_deleted;
				if (ImGui::IsWindowAppearing()) {
					s_deleted = store->Deleted();
				}
				if (s_deleted.empty()) {
					ImGui::TextColored(Theme::kMuted, "%s", Tr("Nothing here."));
				}
				for (const auto& f : s_deleted) {
					if (ImGui::MenuItem(f.c_str())) {
						Do([f]() { return B::PlacementStore::GetSingleton()->Undelete(f); });
					}
				}
				ImGui::EndMenu();
			}
			if (ImGui::MenuItem(Tr("Export as mod..."), nullptr, false, !current.empty())) {
				OpenExport(current);
			}
			if (ImGui::MenuItem(Tr("Objects and settings of the projects..."))) {
				ShowPlacedObjects(current);
			}
			ImGui::EndPopup();
		}
	}

	void DrawActions(const std::string& a_project)
	{
		const auto info = Info(a_project);
		if (!info) {
			return;
		}
		auto*      store = B::PlacementStore::GetSingleton();
		const bool inUse = store->Current() == a_project;
		const bool plugin = info->kind == B::SetKind::Esl || !info->mod.empty();
		const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
		const auto  next = [&](const char* a_label) {  // the next button on this line if it fits
            const float w = ImGui::CalcTextSize(a_label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + w < right) {
                ImGui::SameLine();
            }
		};
		ImGui::BeginDisabled(inUse);
		if (ImGui::Button(inUse ? Tr("In use##prA") : Tr("Use##prA"))) {
			Do([a_project, wasOff = info->off]() {
				auto err = B::PlacementStore::GetSingleton()->SetCurrent(a_project);
				return !err.empty() || !wasOff ? err : B::PlacementStore::GetSingleton()->SwitchNote(a_project);
			});
		}
		ImGui::EndDisabled();
		const char* exportLabel = info->mod.empty() ? Tr("Export as mod...##prA") : Tr("Update the mod...##prA");
		next(exportLabel);
		if (Widgets::PrimaryButton(exportLabel)) {
			OpenExport(a_project);
		}
		const char* offLabel = info->off ? Tr("Switch on##prA") : Tr("Switch off##prA");
		next(offLabel);
		if (ImGui::Button(offLabel)) {
			Do([a_project, off = !info->off]() {
				auto err = B::PlacementStore::GetSingleton()->SetProjectOff(a_project, off);
				return err.empty() ? B::PlacementStore::GetSingleton()->SwitchNote(a_project) : err;
			});
		}
		Widgets::Tooltip(Tr("Off: Krypton takes all of this project out of the game: its objects, changes of existing objects, light, effects, sounds, materials, models, items and replaced objects. Switched on, it all comes back, except what another project has changed meanwhile. New items you carry stay in the save."));
		next(Tr("Rename...##prA"));
		ImGui::BeginDisabled(plugin);
		if (ImGui::Button(Tr("Rename...##prA"))) {
			AskName(Ask::Rename, a_project);
		}
		ImGui::EndDisabled();
		if (plugin) {
			Widgets::Tooltip(Tr("This project has a plugin; the plugin's name stands in the load order. Copy the project under the new name instead."));
		}
		next(Tr("Copy...##prA"));
		if (ImGui::Button(Tr("Copy...##prA"))) {
			AskName(Ask::Copy, a_project);
		}
		next(Tr("Open folder##prA"));
		if (ImGui::Button(Tr("Open folder##prA"))) {
			OpenInExplorer(!info->mod.empty() && !Core::DataPlace::ModsDir().empty() ? ModDir(info->mod) : B::PlacementStore::Folder());
		}
		next(Tr("Delete...##prA"));
		if (Widgets::DangerButton(Tr("Delete...##prA"))) {
			Widgets::Ask(TrF("Delete the project \"{}\"?", a_project),
				info->mod.empty() ? TrF("Its {} object(s), its changes of existing objects and its other rules (light, effects, sounds, materials, models, items, replaced objects) disappear from the world; its new items also vanish from inventories at the next start. The project can be brought back from the list of projects.", info->count) :
									TrF("Its {} object(s), its changes of existing objects and its other rules (light, effects, sounds, materials, models, items, replaced objects) disappear from the world; its new items also vanish from inventories at the next start. The project can be brought back from the list of projects. The exported mod \"{}\" stays.", info->count, info->mod),
				{ Widgets::DialogChoice{ Tr("Delete"), [a_project]() {
					 Do([a_project]() {
						 std::string note;
						 auto        err = B::PlacementStore::GetSingleton()->DeleteSet(a_project, note);
						 return err.empty() ? note : err;
					 });
				 }, true, false } });
		}
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextColored(Theme::kMuted, "%s", TrF("Objects: {}. Changes of existing objects: {}. Other rules: {}.", info->count, info->edits, info->rules).c_str());
		ImGui::PopTextWrapPos();
		Widgets::Tooltip(Tr("Light, effects, sounds, materials, models, items, replaced objects."));
		if (const auto note = store->SwitchNote(a_project); !note.empty()) {
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kWarn, "%s", note.c_str());
			ImGui::PopTextWrapPos();
		}
		if (info->modOff) {
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kWarn, "%s", TrF("The mod \"{}\" is off in Mod Organizer, so the objects and changes of this project are not in the game.", info->mod).c_str());
			ImGui::PopTextWrapPos();
			if (ImGui::Button(Tr("Show them with Krypton again##prA"))) {
				Do([a_project]() { return B::PlacementStore::GetSingleton()->TakeBack(a_project); });
			}
		}
		if (!info->mod.empty()) {
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(info->modStale ? Theme::kWarn : Theme::kMuted, "%s",
				(info->modStale ? TrF("Exported to the mod \"{}\"; changed since then.", info->mod) : TrF("Exported to the mod \"{}\".", info->mod)).c_str());
			ImGui::PopTextWrapPos();
		}
	}

	void DrawWindows()
	{
		{
			std::scoped_lock lk(g_lock);
			if (g_results.error) {
				Widgets::Notify(Message(*g_results.error));
				g_results.error.reset();
			}
			if (g_results.unowned) {
				std::tie(g_export.unownedCount, g_export.unownedRuleCount) = *g_results.unowned;
				g_results.unowned.reset();
			}
			if (g_results.exported) {
				g_export.busy = false;
				g_export.error = g_results.exported->first;
				g_export.done = g_export.error.empty() ? g_results.exported->second : std::string{};
				g_results.exported.reset();
			}
		}
		DrawNameWindow();
		DrawExportWindow();
	}
}
