#include "Building/PlacementStore.h"
#include "Core/MainTask.h"
#include "UI/BuildUI.h"
#include "UI/Localization.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"

// Saving the build edits: the "unsaved edits" line of the Build section and the window that asks for the project.
// What the save does in detail (the check) is folded and opens by itself only for a real problem.

namespace Krypton::UI::BuildSave
{
	namespace
	{
		namespace B = Krypton::Building;

		struct State
		{
			bool        open{ false };
			bool        fresh{ false };  // a new project
			char        name[49]{};
			std::string project;         // an existing one
			std::string error;
			bool        busy{ false };
			bool        others{ false };  // also save the other projects

			// Check results (main thread -> render thread).
			std::vector<B::CheckLine> check;
			bool                      checking{ false };
			bool                      showDetails{ false };  // open them once: a problem was found
			std::string               checkedFor;            // request it was made for
		};

		State& S()
		{
			static State s;
			return s;
		}

		// Result of the save task (main thread -> render thread).
		std::mutex                               g_resultLock;
		std::optional<std::string>               g_result;
		std::string                              g_resultTarget;
		std::optional<std::vector<B::CheckLine>> g_check;

		std::string RequestKey(const B::SaveRequest& a_r) { return std::format("{}|{}", a_r.name, a_r.isNew); }

		void StartCheck(const B::SaveRequest& a_req)
		{
			auto& s = S();
			if (s.checkedFor != RequestKey(a_req)) {
				s.check.clear();  // about another project
			}
			s.checking = true;
			s.checkedFor = RequestKey(a_req);
			Core::QueueMainTask([req = a_req]() {
				auto lines = B::PlacementStore::GetSingleton()->Check(req);
				std::ranges::stable_sort(lines, [](const B::CheckLine& a, const B::CheckLine& b) { return a.level > b.level; });  // the worst first
				std::scoped_lock lk(g_resultLock);
				g_check = std::move(lines);
			});
		}

		void Open()
		{
			auto& s = S();
			s.open = true;
			s.error.clear();
			s.checkedFor.clear();
			s.others = false;
			auto* store = B::PlacementStore::GetSingleton();
			s.project = store->Current();
			const auto sets = store->Sets();
			if (s.project.empty() && !sets.empty()) {
				s.project = sets.front().name;
			}
			s.fresh = s.project.empty();
		}

		void StartSave(B::SaveRequest a_req)
		{
			auto& s = S();
			s.busy = true;
			s.error.clear();
			Core::QueueMainTask([req = std::move(a_req)]() {
				auto err = B::PlacementStore::GetSingleton()->Save(req);
				std::scoped_lock lk(g_resultLock);
				g_result = std::move(err);
				g_resultTarget = req.name;
			});
		}

		void CollectResult()
		{
			std::optional<std::string> result;
			std::string                target;
			auto&                      s = S();
			{
				std::scoped_lock lk(g_resultLock);
				result.swap(g_result);
				target = g_resultTarget;
				if (g_check) {
					s.check = std::move(*g_check);
					s.checking = false;
					s.showDetails = std::ranges::any_of(s.check, [](const B::CheckLine& l) { return l.level == B::CheckLine::Level::Bad; });
					g_check.reset();
				}
			}
			if (!result) {
				return;
			}
			s.busy = false;
			if (result->empty()) {
				s.open = false;
				s.name[0] = '\0';
				const auto note = B::PlacementStore::GetSingleton()->LastSaveNote();
				Widgets::Notify(TrF("Saved in the project \"{}\".", target) + (note.empty() ? "" : "\n" + note));
			} else {
				s.error = Widgets::TranslateStatus(*result);
			}
		}
	}

	bool IsOpen() { return S().open; }

	void DrawBar()
	{
		auto*      store = B::PlacementStore::GetSingleton();
		const auto pending = store->Pending();
		if (!pending.Any()) {
			ImGui::TextColored(Theme::kMuted, "%s", Tr("All build edits are saved."));
			return;
		}
		std::string text = TrF("Unsaved: {} new, {} moved, {} removed", pending.added, pending.moved, pending.removed);
		if (pending.edits > 0) {
			text += ", " + TrF("{} change(s) of existing objects", pending.edits);
		}
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextColored(Theme::kWarn, "%s", text.c_str());
		ImGui::PopTextWrapPos();
		if (Widgets::PrimaryButton(Tr("Save...##bsave"))) {
			Open();
		}
		Widgets::Tooltip(Tr("Save the edits in a project."));
		ImGui::SameLine();
		ImGui::BeginDisabled(!pending.Objects());
		if (Widgets::DangerButton(Tr("Revert##bsave"))) {
			Widgets::Confirm(Tr("Revert build edits"),
				TrF("Throw away the edits made since the last save ({} new, {} moved, {} removed)? New objects disappear, moved ones go back, "
					"removed ones return.",
					pending.added, pending.moved, pending.removed),
				Tr("Revert"), []() { Core::QueueMainTask([]() { B::PlacementStore::GetSingleton()->Revert(); }); });
		}
		ImGui::EndDisabled();
	}

	void DrawDialog()
	{
		CollectResult();
		auto& s = S();
		if (!s.open) {
			return;
		}
		auto*      store = B::PlacementStore::GetSingleton();
		const auto sets = store->Sets();
		const auto pending = store->Pending();

		const ImGuiViewport* vp = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.4f), ImGuiCond_Appearing,
			ImVec2(0.5f, 0.5f));
		// The height follows the contents every frame (the check arrives later and changes its length); on
		// a small screen it stops at the screen's height and the window scrolls. The width follows the font.
		ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, vp->WorkSize.y * 0.94f));
		ImGui::SetNextWindowSize(ImVec2(std::min(ImGui::GetFontSize() * 34.0f, vp->WorkSize.x * 0.95f), 0.0f), ImGuiCond_Always);
		bool keep = true;
		if (!ImGui::Begin(std::format("{}###KryptonBuildSave", Tr("Save build edits")).c_str(), &keep,
				ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
			ImGui::End();
			s.open = keep;
			return;
		}
		if (const auto at = ImGui::GetWindowPos(); at.y + ImGui::GetWindowSize().y > vp->WorkPos.y + vp->WorkSize.y) {
			ImGui::SetWindowPos(ImVec2(at.x, std::max(vp->WorkPos.y, vp->WorkPos.y + vp->WorkSize.y - ImGui::GetWindowSize().y)));  // grew past the bottom
		}
		ImGui::PushTextWrapPos(0.0f);

		// Where to: a project or a new one.
		auto it = std::ranges::find(sets, s.project, &B::SetInfo::name);
		if (it == sets.end()) {
			s.fresh = true;
		}
		ImGui::TextUnformatted(Tr("Project"));
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::BeginCombo("##bsProject", s.fresh ? Tr("New project...") : s.project.c_str())) {
			for (const auto& set : sets) {
				if (ImGui::Selectable(std::format("{}  ({})##bsp_{}", set.name, set.count, set.name).c_str(), !s.fresh && set.name == s.project)) {
					s.project = set.name;
					s.fresh = false;
				}
			}
			if (ImGui::Selectable(Tr("New project..."), s.fresh)) {
				s.fresh = true;
			}
			ImGui::EndCombo();
		}
		it = std::ranges::find(sets, s.project, &B::SetInfo::name);
		B::SaveRequest req;
		std::string    why;
		if (s.fresh || it == sets.end()) {
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputTextWithHint("##bsName", Tr("Name of the new project"), s.name, sizeof(s.name));
			req = { .name = s.name, .kind = B::SetKind::Json, .isNew = true };
			// Checked as a plugin: a later export needs the name.
			why = store->ValidateSetName({ .name = s.name, .kind = B::SetKind::Esl, .isNew = true });
			if (!why.empty() && s.name[0] != '\0') {
				ImGui::TextColored(Theme::kBad, "%s", Widgets::TranslateStatus(why).c_str());
			}
		} else {
			req = { .name = it->name, .kind = it->kind, .isNew = false };
			why = store->ValidateSetName(req);
			if (!why.empty()) {
				ImGui::TextColored(Theme::kBad, "%s", Widgets::TranslateStatus(why).c_str());
			}
			if (it->off) {
				ImGui::TextColored(Theme::kWarn, "%s", Tr("This project is switched off: saved objects disappear from the world until it is switched on."));
			}
			if (it->legacyActive) {
				ImGui::TextColored(Theme::kWarn, "%s", B::LegacyNote(it->name, it->pluginActive).c_str());
			}
		}

		// What is saved, in one or two lines.
		if (pending.added > 0) {
			ImGui::TextUnformatted(TrF("{} new object(s) go to this project.", pending.added).c_str());
		}
		const auto here = !req.isNew && pending.bySet.contains(req.name) ? pending.bySet.at(req.name) : B::PendingInfo::Of{};
		if (here.moved + here.removed > 0) {
			ImGui::TextUnformatted(TrF("In this project: {} moved, {} removed.", here.moved, here.removed).c_str());
		}
		if (here.edits > 0) {
			ImGui::TextUnformatted(TrF("In this project: {} change(s) of existing objects.", here.edits).c_str());
		}
		std::string others;
		for (const auto& [name, of] : pending.bySet) {
			if (name != req.name && of.All() > 0) {
				others += std::format("{}{} ({})", others.empty() ? "" : ", ", name, of.All());
			}
		}
		if (!others.empty()) {
			ImGui::Checkbox(TrF("Also save what is unsaved in other projects: {}##bsOthers", others).c_str(), &s.others);
		}
		req.others = !others.empty() && s.others;
		const bool hasWork = pending.added > 0 || here.All() > 0 || req.others;
		if (!hasWork) {
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Nothing unsaved in this project."));
		}
		if (!req.isNew && it != sets.end() && !it->mod.empty()) {
			ImGui::TextColored(Theme::kMuted, "%s", TrF("The mod \"{}\" gets them when you export the project again.", it->mod).c_str());
		}

		// The check of what will be written.
		if (!why.empty()) {
			s.check.clear();
			s.checkedFor.clear();
		} else if (s.checkedFor != RequestKey(req) && !s.checking) {
			StartCheck(req);
		}
		const auto bad = std::ranges::count(s.check, B::CheckLine::Level::Bad, &B::CheckLine::level);
		const auto warn = std::ranges::count(s.check, B::CheckLine::Level::Warn, &B::CheckLine::level);
		if (s.showDetails) {
			ImGui::SetNextItemOpen(true);
			s.showDetails = false;
		}
		const auto head = s.checking ? std::string(Tr("Details: checking...")) :
		                  bad > 0    ? TrF("Details: {} problem(s)", bad) :
		                  warn > 0   ? TrF("Details: {} thing(s) to know", warn) :
		                               std::string(Tr("Details"));
		if (!s.check.empty() && ImGui::CollapsingHeader((head + "###bsDetails").c_str())) {
			ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, vp->WorkSize.y * 0.4f));
			if (ImGui::BeginChild("##bsCheck", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
				ImGui::PushTextWrapPos(0.0f);
				for (const auto& line : s.check) {
					const ImVec4 col = line.level == B::CheckLine::Level::Bad ? Theme::kBad : line.level == B::CheckLine::Level::Warn ? Theme::kWarn : Theme::kMuted;
					ImGui::TextColored(col, "%s %s", line.level == B::CheckLine::Level::Info ? "-" : "!", line.text.c_str());
				}
				ImGui::PopTextWrapPos();
			}
			ImGui::EndChild();
		}
		if (!s.error.empty()) {
			ImGui::TextColored(Theme::kBad, "%s", s.error.c_str());
		}
		ImGui::PopTextWrapPos();
		ImGui::Separator();
		ImGui::BeginDisabled(s.busy || !why.empty() || !hasWork);
		if (Widgets::PrimaryButton(s.busy ? Tr("Saving...") : Tr("Save##bsDo"))) {
			StartSave(req);
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::Button(Tr("Cancel##bsDo"))) {
			keep = false;
		}
		if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput && !Widgets::IsDialogOpen()) {
			keep = false;
		}
		ImGui::End();
		s.open = keep || s.busy;
	}
}
