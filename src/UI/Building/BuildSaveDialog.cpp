#include "Building/PlacementStore.h"
#include "Core/MainTask.h"
#include "UI/BuildUI.h"
#include "UI/Localization.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"

// Saving the build edits: the "unsaved edits" line of the Build section and the window that picks
// where they go (a new or an existing file, JSON or a light plugin).

namespace Krypton::UI::BuildSave
{
	namespace
	{
		namespace B = Krypton::Building;

		struct State
		{
			bool        open{ false };
			bool        existing{ false };
			char        name[49]{};
			bool        esl{ false };
			int         pick{ -1 };  // index into Sets()
			std::string error;
			bool        busy{ false };
			// ESL: also write changes of existing objects. A new file starts without them: they may belong elsewhere.
			bool        worldEditsNew{ false };
			bool        worldEditsOld{ true };

			// Check results (main thread -> render thread).
			std::vector<B::CheckLine> check;
			bool                      checking{ false };
			std::string               checkedFor;  // request it was made for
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

		std::string RequestKey(const B::SaveRequest& a_r)
		{
			return std::format("{}|{}|{}|{}", a_r.name, static_cast<int>(a_r.kind), a_r.isNew, a_r.worldEdits);
		}

		void StartCheck(const B::SaveRequest& a_req)
		{
			auto& s = S();
			if (s.checkedFor != RequestKey(a_req)) {
				s.check.clear();  // about another file or format
			}
			s.checking = true;
			s.checkedFor = RequestKey(a_req);
			Core::QueueMainTask([req = a_req]() {
				auto lines = B::PlacementStore::GetSingleton()->Check(req);
				std::scoped_lock lk(g_resultLock);
				g_check = std::move(lines);
			});
		}

		const char* KindLabel(B::SetKind a_kind) { return a_kind == B::SetKind::Esl ? "ESP" : "JSON"; }

		void Open()
		{
			auto& s = S();
			s.open = true;
			s.error.clear();
			const auto sets = B::PlacementStore::GetSingleton()->Sets();
			s.existing = !sets.empty();
			if (s.pick < 0 || s.pick >= static_cast<int>(sets.size())) {
				s.pick = sets.empty() ? -1 : 0;
			}
			if (s.name[0] == '\0') {
				std::snprintf(s.name, sizeof(s.name), "%s", "KryptonBuild");
			}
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
				g_resultTarget = req.kind == B::SetKind::Esl ? B::PluginFileOf(req.name) : req.name + ".json";
			});
		}

		void CollectResult()
		{
			std::optional<std::string> result;
			std::string                target;
			{
				std::scoped_lock lk(g_resultLock);
				result.swap(g_result);
				target = g_resultTarget;
			}
			{
				std::scoped_lock lk(g_resultLock);
				if (g_check) {
					S().check = std::move(*g_check);
					S().checking = false;
					g_check.reset();
				}
			}
			if (!result) {
				return;
			}
			auto& s = S();
			s.busy = false;
			if (result->empty()) {
				s.open = false;
				s.checkedFor.clear();
				const auto note = B::PlacementStore::GetSingleton()->LastSaveNote();
				Widgets::Notify(note.empty() ? TrF("Saved to {}.", target) : TrF("Saved to {}.", target) + "\n" + note);
			} else {
				s.error = Tr(result->c_str());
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
			if (const auto we = B::WorldEdits::Count(); we.Total() > 0) {
				ImGui::SameLine();
				if (ImGui::SmallButton(Tr("Save changes of existing objects to a plugin...##bsWE"))) {
					Open();
					S().esl = true;
					S().worldEditsNew = S().worldEditsOld = true;
				}
				Widgets::Tooltip(TrF("{} moved and {} deleted objects from plugins (Position tab, Delete object) can go into a plugin as overrides.",
					we.moved, we.hidden).c_str());
			}
			return;
		}
		ImGui::TextColored(Theme::kWarn, "%s", TrF("Unsaved: {} new, {} moved, {} removed", pending.added, pending.moved, pending.removed).c_str());
		ImGui::SameLine();
		if (Widgets::PrimaryButton(Tr("Save...##bsave"))) {
			Open();
		}
		Widgets::Tooltip(Tr("Write the edits made since the last save to a JSON file or a plugin."));
		ImGui::SameLine();
		if (Widgets::DangerButton(Tr("Revert##bsave"))) {
			Widgets::Confirm(Tr("Revert build edits"),
				TrF("Throw away the edits made since the last save ({} new, {} moved, {} removed)? New objects disappear, moved ones go back, "
					"removed ones return.",
					pending.added, pending.moved, pending.removed),
				Tr("Revert"), []() { Core::QueueMainTask([]() { B::PlacementStore::GetSingleton()->Revert(); }); });
		}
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
		const float maxH = vp->WorkSize.y * 0.94f;
		ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, maxH));
		ImGui::SetNextWindowSize(ImVec2(std::min(ImGui::GetFontSize() * 40.0f, vp->WorkSize.x * 0.95f), 0.0f), ImGuiCond_Always);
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
		ImGui::TextUnformatted(TrF("{} new, {} moved, {} removed", pending.added, pending.moved, pending.removed).c_str());
		ImGui::Separator();

		if (ImGui::RadioButton(Tr("New file"), !s.existing)) {
			s.existing = false;
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(sets.empty());
		if (ImGui::RadioButton(Tr("Existing file"), s.existing)) {
			s.existing = true;
		}
		ImGui::EndDisabled();

		B::SaveRequest req;
		if (!s.existing || sets.empty()) {
			ImGui::TextUnformatted(Tr("Name"));
			ImGui::SameLine(ImGui::GetFontSize() * 6.0f);
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputText("##bsName", s.name, sizeof(s.name));
			if (const auto why = store->ValidateSetName({ s.name, s.esl ? B::SetKind::Esl : B::SetKind::Json, true }); !why.empty()) {
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextColored(Theme::kBad, "%s", Tr(why.c_str()));
				ImGui::PopTextWrapPos();
			}
			ImGui::TextUnformatted(Tr("Format"));
			ImGui::SameLine(ImGui::GetFontSize() * 6.0f);
			if (ImGui::RadioButton("JSON##bsK", !s.esl)) {
				s.esl = false;
			}
			ImGui::SameLine();
			if (ImGui::RadioButton("ESP##bsK", s.esl)) {
				s.esl = true;
			}
			req = { s.name, s.esl ? B::SetKind::Esl : B::SetKind::Json, true };
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s",
				s.esl ? TrF("Data\\{}.esp: a light plugin (no plugin slot) with the objects. Enable it in your mod manager and put it at the end of the load order; until then "
				             "Krypton places them itself.", s.name).c_str() :
				        TrF("Data\\SKSE\\Plugins\\Krypton\\Placements\\{}.json: Krypton places the objects when their cell loads. No plugin slot is used.", s.name).c_str());
			ImGui::PopTextWrapPos();
		} else {
			s.pick = std::clamp(s.pick, 0, static_cast<int>(sets.size()) - 1);
			const auto label = [](const B::SetInfo& a_s) {
				return std::format("{}.{}  ({})", a_s.name, a_s.kind == B::SetKind::Esl ? "esp" : "json", a_s.count);
			};
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##bsPick", label(sets[s.pick]).c_str())) {
				for (int i = 0; i < static_cast<int>(sets.size()); ++i) {
					if (ImGui::Selectable(label(sets[i]).c_str(), i == s.pick)) {
						s.pick = i;
					}
				}
				ImGui::EndCombo();
			}
			const auto& set = sets[s.pick];
			req = { set.name, set.kind, false };
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s", TrF("New objects are added to {} ({}).", set.name, KindLabel(set.kind)).c_str());
			if (set.kind == B::SetKind::Esl && set.pluginActive) {
				ImGui::TextColored(Theme::kWarn, "%s",
					Tr("The game has this plugin loaded: the new version is put in place at the next game start. Until then Krypton places the "
					   "new objects itself."));
			}
			if (set.legacyActive) {
				ImGui::TextColored(Theme::kWarn, "%s", B::LegacyNote(set.name, set.pluginActive).c_str());
			}
			ImGui::PopTextWrapPos();
		}
		if (!pending.touchedSets.empty()) {
			std::string list;
			for (const auto& n : pending.touchedSets) {
				list += (list.empty() ? "" : ", ") + n;
			}
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s", TrF("Moved or removed objects are written to their own files: {}.", list).c_str());
			ImGui::PopTextWrapPos();
		}

		const bool eslTarget = req.kind == B::SetKind::Esl;
		const auto we = B::WorldEdits::Count();
		if (eslTarget) {
			ImGui::Checkbox(TrF("Also write changes of existing objects ({} moved, {} deleted)##bsWE", we.moved, we.hidden).c_str(), req.isNew ? &s.worldEditsNew : &s.worldEditsOld);
			Widgets::Tooltip(Tr("Objects from plugins moved with the Position tab or deleted with Delete object become overrides of their references "
			                    "in this plugin (deleted ones are turned off, not removed). Krypton keeps applying its own rules too, so the game looks "
			                    "the same with or without the plugin."));
			req.worldEdits = req.isNew ? s.worldEditsNew : s.worldEditsOld;
		}
		const bool hasWork = pending.Any() || (eslTarget && req.worldEdits && (we.Total() > 0 || !req.isNew));

		// The check of what will be written.
		ImGui::Separator();
		const bool nameOk = store->ValidateSetName(req).empty();
		if (!nameOk) {
			s.check.clear();
			s.checkedFor.clear();
		} else if (s.checkedFor != RequestKey(req) && !s.checking) {
			StartCheck(req);
		}
		ImGui::BeginDisabled(!nameOk);
		if (ImGui::SmallButton(Tr("Check again##bsChk"))) {
			StartCheck(req);
		}
		ImGui::EndDisabled();
		if (s.checking) {
			ImGui::SameLine();
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Checking..."));
		}
		if (!s.check.empty()) {
			ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, vp->WorkSize.y * 0.4f));
		}
		if (!s.check.empty() && ImGui::BeginChild("##bsCheck", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
			ImGui::PushTextWrapPos(0.0f);
			for (const auto& line : s.check) {
				const ImVec4 col = line.level == B::CheckLine::Level::Bad ? Theme::kBad : line.level == B::CheckLine::Level::Warn ? Theme::kWarn : Theme::kMuted;
				ImGui::TextColored(col, "%s %s", line.level == B::CheckLine::Level::Info ? "-" : "!", line.text.c_str());
			}
			ImGui::PopTextWrapPos();
		}
		if (!s.check.empty()) {
			ImGui::EndChild();
		}

		const auto check = store->ValidateSetName(req);
		if (!s.error.empty()) {
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kBad, "%s", s.error.c_str());
			ImGui::PopTextWrapPos();
		}
		ImGui::Separator();
		ImGui::BeginDisabled(s.busy || !check.empty() || !hasWork);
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
