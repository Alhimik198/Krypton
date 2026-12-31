#include "UI/Widgets.h"
#include "Building/PlacementStore.h"
#include "UI/InspectorUI.h"
#include "Runtime/TextureSlots.h"
#include "UI/Settings.h"
#include "UI/OverlayRenderer.h"
#include "UI/Theme.h"
#include "Utils/FormUtils.h"

namespace Krypton::UI::Widgets
{
	namespace
	{
		struct Dialog
		{
			std::string               title;
			std::string               body;
			std::vector<DialogChoice> choices;
		};

		std::optional<Dialog> s_pending;   // requested, popup not opened yet
		std::optional<Dialog> s_open;      // currently shown

		struct LogEntry
		{
			std::string text;
			std::string time;
			ImVec4      color;
		};

		std::deque<LogEntry> s_log;  // newest first
		std::string          s_lastStatus;

		struct Toast
		{
			std::string                           text;
			ImVec4                                color;
			std::chrono::steady_clock::time_point born;
		};
		std::deque<Toast> s_toasts;

		bool IsErrorText(std::string_view a_s)
		{
			const auto l = FormUtils::ToLower(a_s);
			for (const char* k : { "error", "fail", "cannot", "refused", "not loaded", "no object", "invalid",
					 "ошиб", "не удал", "нельзя", "отказ", "не загруж" }) {
				if (l.find(k) != std::string::npos) {
					return true;
				}
			}
			return false;
		}

		bool IsSuccessText(std::string_view a_s)
		{
			const auto l = FormUtils::ToLower(a_s);
			for (const char* k : { "saved", "reverted", "restored", "deleted", "removed", "сохран", "отмен", "восстанов",
					 "удал" }) {
				if (l.starts_with(k)) {
					return true;
				}
			}
			return false;
		}

		ImVec4 ColorFor(std::string_view a_s)
		{
			if (IsErrorText(a_s)) return Theme::kBad;
			if (IsSuccessText(a_s)) return Theme::kGood;
			return Theme::kTabTextIdle;
		}

		void AddLog(std::string a_text)
		{
			const auto color = ColorFor(a_text);
			s_log.push_front({ a_text, FormUtils::FormatTimestampNow(), color });
			if (s_log.size() > 60) {
				s_log.pop_back();
			}
			if (Settings::GetSingleton()->Get().showToasts) {
				s_toasts.push_back({ std::move(a_text), color, std::chrono::steady_clock::now() });
				if (s_toasts.size() > 4) {
					s_toasts.pop_front();
				}
			}
		}
	}

	// ---------------------------------------------------------------------------------------------
	void Ask(std::string a_title, std::string a_body, std::vector<DialogChoice> a_choices)
	{
		s_pending = Dialog{ std::move(a_title), std::move(a_body), std::move(a_choices) };
	}

	void Confirm(std::string a_title, std::string a_body, std::string a_okLabel, std::function<void()> a_onOk)
	{
		if (!Settings::GetSingleton()->Get().confirmDangerous) {
			if (a_onOk) a_onOk();
			return;
		}
		Ask(std::move(a_title), std::move(a_body), { DialogChoice{ std::move(a_okLabel), std::move(a_onOk), true, false } });
	}

	bool IsDialogOpen()
	{
		return s_pending.has_value() || s_open.has_value();
	}

	void DrawDialogs()
	{
		constexpr const char* kPopupId = "##kryptonDialog";
		if (s_pending) {
			s_open = std::move(*s_pending);
			s_pending.reset();
			ImGui::OpenPopup(kPopupId);
		}
		if (!s_open) {
			return;
		}

		const ImGuiViewport* vp = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSizeConstraints(ImVec2(360.0f, 0.0f), ImVec2(560.0f, FLT_MAX));
		ImGui::PushStyleColor(ImGuiCol_PopupBg, Theme::kCardBg);
		const bool visible = ImGui::BeginPopupModal(kPopupId, nullptr,
			ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
		ImGui::PopStyleColor();
		if (!visible) {
			s_open.reset();
			return;
		}

		ImGui::TextColored(Theme::kAccent, "%s", s_open->title.c_str());
		ImGui::Separator();
		ImGui::Spacing();
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 520.0f);
		ImGui::TextUnformatted(s_open->body.c_str());
		ImGui::PopTextWrapPos();
		ImGui::Spacing();
		ImGui::Separator();

		std::function<void()> toRun;
		bool                  close = false;
		for (std::size_t i = 0; i < s_open->choices.size(); ++i) {
			const auto& c = s_open->choices[i];
			if (i > 0) ImGui::SameLine();
			const bool clicked = c.danger ? DangerButton(c.label.c_str(), ImVec2(0, 0)) :
			                     (c.primary ? PrimaryButton(c.label.c_str(), ImVec2(0, 0)) : ImGui::Button(c.label.c_str()));
			if (clicked) {
				toRun = c.action;
				close = true;
			}
		}
		ImGui::SameLine();
		if (ImGui::Button(Tr("Cancel##dlg")) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
			close = true;
		}
		if (close) {
			ImGui::CloseCurrentPopup();
			s_open.reset();
		}
		ImGui::EndPopup();
		if (toRun) {
			toRun();
		}
	}

	// ---------------------------------------------------------------------------------------------
	void BulletWrapped(const std::string& a_text)
	{
		ImGui::Bullet();
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextUnformatted(a_text.c_str());
		ImGui::PopTextWrapPos();
	}

	float ButtonsWidth(std::initializer_list<const char*> a_labels)
	{
		const auto& st = ImGui::GetStyle();
		float       w = 0.0f;
		for (const auto* l : a_labels) {
			w += ImGui::CalcTextSize(l, nullptr, true).x + st.FramePadding.x * 2.0f + st.ItemSpacing.x;
		}
		return w;
	}

	namespace
	{
		// Messages the engines build in English: the same sentence with its parts filled in.
		constexpr const char* kStatusTemplates[] = {
			TrN("The mod with Krypton's data is switched off in Mod Organizer: nothing can be saved."),
			TrN("This cannot be the name of a folder."),
			TrN("The item changes were replaced since; nothing to do."),
			TrN("Item changed: {}"),
			TrN("New item: {}"),
			TrN("Clone deleted: {}"),
			TrN("Clone options: {}"),
			TrN("Added to loot: {}"),
			TrN("Removed from loot: {}"),
			TrN("A mod of this name exists already."),
			TrN("Mod Organizer was not found."),
			TrN("Krypton's folder could not be read."),
			TrN("The files could not be copied; nothing was changed. ({})"),
			TrN("This project has a plugin; the plugin's name stands in the load order. Copy the project under the new name instead."),
			TrN("The game has the plugin of this project loaded: switch its mod off in Mod Organizer."),
			TrN("The game has the plugin of this set loaded."),
			TrN("Could not delete the file. See Krypton.log."),
			TrN("This mod holds Krypton's data. Take another name."),
			TrN("This mod holds an earlier export of the project. Confirm that it may be replaced."),
			TrN("The project is empty: there is nothing to export."),
			TrN("Deleted: {}"),
			TrN("Restored: {}"),
			TrN("Saved change removed: {}"),
			TrN("3D rebuild queued."),
			TrN("Cannot save transform: dynamic or invalid reference FormSpec."),
			TrN("No asset variant selected."),
			TrN("Nothing to save: the list is empty and there is no saved rule."),
			TrN("Not saved: an effect in the list has no model. Choose a model or remove it from the list."),
			TrN("Not saved: a shader effect in the list names no shader. Choose one or remove it from the list."),
			TrN("Not saved: a sound in the list names no sound. Choose one or remove it from the list."),
			TrN("Reference is gone."),
			TrN("Target form could not be resolved."),
			TrN("Target form has no plugin-qualified FormID (dynamic form?)."),
			TrN("Blocked: Actors/NPCs are not supported for BOS Base Swap"),
			TrN("Blocked: Dynamic reference (0xFF) cannot be saved into BOS INI"),
			TrN("Blocked: Reference has no base object"),
			TrN("No saved ENB light rule for '{}' ({})."),
			TrN("No saved EffectShader rule for '{}'."),
			TrN("No saved VFX rule for '{}' ({})."),
			TrN("No saved material rule for '{}'."),
			TrN("No saved sound rule for '{}'."),
			TrN("No saved transform rule for '{}'."),
			TrN("Reference '{}' is not loaded nearby (use TP to travel there)."),
			TrN("Reloaded {} BOS INI files ({} rules)"),
			TrN("Removed ENB light rule '{}' ({})."),
			TrN("Removed EffectShader rule '{}' ({})."),
			TrN("Removed VFX rule '{}' ({})."),
			TrN("Removed material rule '{}' ({})."),
			TrN("Removed sound rule '{}' ({})."),
			TrN("Removed transform rule for '{}'."),
			TrN("Restored active form -> {} ({})"),
			TrN("Reverted mesh override (refreshed {} loaded ref(s))"),
			TrN("Saved ENB light ({}, {} emitter(s)) for '{}' to {}"),
			TrN("Saved material override ({} part(s), {}) for '{}'."),
			TrN("Saved transform{}{} for '{}' to {}"),
			TrN("Saved {} 3D sound(s){} ({}) for '{}'."),
			TrN("Saved {} EffectShader(s) ({}) for '{}'."),
			TrN("Saved {} VFX attachment(s) ({}) for '{}'."),
			TrN("Swapped models saved: {}"),
			TrN("Cannot add empty NIF path to library."),
			TrN("Updated '{}' in VFX Library."),
			TrN("Saved '{}' to VFX Library."),
			TrN("Item not found in user VFX Library."),
			TrN("Removed '{}' from VFX Library."),
			TrN("Empty shader FormSpec."),
			TrN("Updated shader '{}' in Library."),
			TrN("Saved shader '{}' to Library."),
			TrN("Shader not found in Library."),
			TrN("Removed shader '{}' from Library."),
			TrN("Empty sound FormSpec."),
			TrN("Updated sound '{}' in Library."),
			TrN("Saved sound '{}' to Library."),
			TrN("Sound not found in Library."),
			TrN("Removed sound '{}' from Library."),
			TrN("Preset name is empty."),
			TrN("Updated light preset '{}'."),
			TrN("Saved light preset '{}'."),
			TrN("Light preset not found."),
			TrN("Removed light preset '{}'."),
			TrN("Updated material preset '{}'."),
			TrN("Saved material preset '{}'."),
			TrN("Material preset not found."),
			TrN("Removed material preset '{}'."),
			TrN("No built-in entries are hidden."),
			TrN("Brought back {} built-in entries."),
			TrN("Preview asset -> {}"),
			TrN("Saved permanent asset -> mod '{}'"),
			TrN("Only 1 BSA provider: {} [{}] (no conflict)."),
			TrN("Only 1 loose provider: {} (no overwrite conflict)."),
			TrN("{} providers overwrite this NIF (loose={}, BSA={})."),
			TrN("Swap error"),
			TrN("Revert error"),
			TrN("Delete failed"),
			TrN("Revert failed"),
			TrN("Restore failed"),
			TrN("Selected: {}"),
			TrN("Already active: {}"),
			TrN("Saved position: {}"),
			TrN("Removed placed object: {}"),
			TrN("Refused: cannot delete player reference."),
			TrN("Refused: cannot persist BOS delete for dynamic (0xFF...) reference."),
			TrN("Save failed: dynamic (0xFF...) reference cannot be persisted."),
			TrN("Delete failed: reference is no longer loaded."),
			TrN("Effect file not found: meshes\\{}"),
			TrN("Pruned {} old backup file(s) (kept newest 15 per file)."),
			TrN("Backups already within retention limit (<= 15 per file)."),
			TrN("Error: MO2 build layout not found (see Krypton.log)"),
			TrN("Player reference is unavailable."),
			TrN("Cannot resolve target cell '{}' / '{}' (plugin unloaded?)."),
			TrN("Teleported to {} ({}, {}, {})"),
			TrN("No saved player position bookmark for '{}'."),
			TrN("No pre-teleport return position saved."),
			TrN("Backup file missing: '{}'."),
			TrN("Cannot open backup '{}'."),
			TrN("Refusing to restore empty backup '{}'."),
			TrN("Restored {} from '{}'"),
			TrN("Unused model files deleted: {} ({} KB)"),
			TrN("Saved: cleared override for {} (mod '{}' already wins)"),
			TrN("Already active: mod '{}' wins the overwrite order"),
			TrN("Scanned active EffectShaders: {} found"),
			TrN("Scanned nearby 3D sounds: {} found"),
			TrN("Scanned nearby FX: {} target + {} nearby object(s)"),
			TrN("Snapped Z to {} (click Save to keep)"),
		};

		// The parts of a_text where a_template has {}; nullopt when it is another sentence.
		std::optional<std::vector<std::string>> Fits(std::string_view a_text, std::string_view a_template)
		{
			std::vector<std::string> parts;
			std::size_t              at = 0;
			for (bool first = true;; first = false) {
				const auto hole = a_template.find("{}");
				const auto words = a_template.substr(0, hole);
				std::size_t found = 0;
				if (hole == std::string_view::npos && !first) {
					if (a_text.size() < at + words.size() || !a_text.ends_with(words)) return std::nullopt;
					found = a_text.size() - words.size();
				} else {
					found = a_text.find(words, at);
				}
				if (found == std::string_view::npos || (first && found != 0)) return std::nullopt;
				if (!first) parts.emplace_back(a_text.substr(at, found - at));
				at = found + words.size();
				if (hole == std::string_view::npos) {
					return at == a_text.size() ? std::optional{ parts } : std::nullopt;
				}
				a_template.remove_prefix(hole + 2);
			}
		}
	}

	// Words the engines put into their status texts.
	static std::string StatusWord(const std::string& a_word)
	{
		return a_word == "reference"           ? ScopeName(0) :
			   a_word == "base"                ? ScopeName(1) :
			   a_word == "model"               ? ScopeName(2) :
			   a_word == ", own sound silenced" ? Tr(", own sound silenced") :
			   a_word == "<Base Game (BSA)>"   ? Tr("the game's own archives") :
												 a_word;
	}

	// "placed:<id>", the key of an object placed with Krypton, says nothing to a player: its name instead.
	static std::string NamePlaced(std::string a_text)
	{
		constexpr std::string_view kKey = "placed:";
		for (std::size_t at = 0; (at = a_text.find(kKey, at)) != std::string::npos;) {
			auto end = at + kKey.size();
			while (end < a_text.size() && std::isalnum(static_cast<unsigned char>(a_text[end]))) {
				++end;
			}
			std::string name;
			if (const auto pl = Building::PlacementStore::GetSingleton()->Get(a_text.substr(at + kKey.size(), end - at - kKey.size())); pl) {
				const auto* form = RE::TESForm::LookupByID(pl->baseID);
				const char* full = form ? form->GetName() : nullptr;
				name = full && *full ? full : pl->label;
			}
			if (name.empty()) {
				name = Tr("placed object");
			}
			a_text.replace(at, end - at, name);
			at += name.size();
		}
		return a_text;
	}

	static std::string Translated(std::string_view a_status)
	{
		if (a_status.empty()) {
			return {};
		}
		const std::string s(a_status);
		const char*       whole = Tr(s.c_str());
		if (whole != s.c_str() && std::string_view(whole) != s) {
			return whole;
		}
		for (const auto* tpl : kStatusTemplates) {
			const char* tr = Tr(tpl);
			if (tr == tpl) {
				break;  // English
			}
			if (const auto parts = Fits(s, tpl); parts) {
				std::string out(tr);
				std::size_t from = 0;
				for (const auto& part : *parts) {
					const std::string p = StatusWord(part);
					const auto hole = out.find("{}", from);
					if (hole == std::string::npos) break;
					out.replace(hole, 2, p);
					from = hole + p.size();
				}
				return out;
			}
		}
		// "Prefix: details" -> translate the prefix only.
		if (const auto colon = s.find(": "); colon != std::string::npos && colon < 48) {
			const std::string head = s.substr(0, colon);
			const char*       tr = Tr(head.c_str());
			if (std::string_view(tr) != head) {
				return std::string(tr) + ": " + Translated(std::string_view(s).substr(colon + 2));
			}
		}
		return s;
	}

	std::string TranslateStatus(std::string_view a_status) { return NamePlaced(Translated(a_status)); }

	void TrackStatus(const std::string& a_status)
	{
		if (a_status == s_lastStatus) {
			return;
		}
		s_lastStatus = a_status;
		if (!a_status.empty()) {
			AddLog(TranslateStatus(a_status));
		}
	}

	void Notify(const std::string& a_text)
	{
		if (!a_text.empty()) {
			AddLog(a_text);
		}
	}

	std::vector<std::pair<std::string, std::string>> RecentMessages(std::size_t a_max)
	{
		std::vector<std::pair<std::string, std::string>> out;
		for (const auto& e : s_log) {
			if (out.size() >= a_max) {
				break;
			}
			out.emplace_back(e.time, e.text);
		}
		return out;
	}

	void DrawToasts()
	{
		if (s_toasts.empty()) {
			return;
		}
		using namespace std::chrono;
		const auto now = steady_clock::now();
		while (!s_toasts.empty() && now - s_toasts.front().born > seconds(5)) {
			s_toasts.pop_front();
		}
		const ImGuiViewport* vp = ImGui::GetMainViewport();
		float                y = InspectorUI::FreeArea().w - 8.0f;  // above Save and Delete
		auto*                dl = ImGui::GetForegroundDrawList();
		const float          maxW = 420.0f;
		for (auto it = s_toasts.rbegin(); it != s_toasts.rend(); ++it) {
			const float age = duration<float>(now - it->born).count();
			const float alpha = std::clamp(age < 0.2f ? age / 0.2f : (5.0f - age) / 0.6f, 0.0f, 1.0f);
			const ImVec2 ts = ImGui::CalcTextSize(it->text.c_str(), nullptr, false, maxW);
			const ImVec2 pad(12.0f, 8.0f);
			const float  w = ts.x + pad.x * 2.0f + 6.0f;
			const float  h = ts.y + pad.y * 2.0f;
			const ImVec2 p0(vp->WorkPos.x + vp->WorkSize.x - w - 24.0f, y - h);
			const ImVec2 p1(p0.x + w, p0.y + h);
			dl->AddRectFilled(p0, p1, ImGui::GetColorU32(ImVec4(Theme::kCardBg.x, Theme::kCardBg.y, Theme::kCardBg.z, 0.94f * alpha)), 8.0f);
			dl->AddRectFilled(p0, ImVec2(p0.x + 4.0f, p1.y), ImGui::GetColorU32(ImVec4(it->color.x, it->color.y, it->color.z, alpha)), 8.0f,
				ImDrawFlags_RoundCornersLeft);
			dl->AddText(nullptr, 0.0f, ImVec2(p0.x + pad.x + 4.0f, p0.y + pad.y),
				ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, alpha)), it->text.c_str(), nullptr, maxW);
			y = p0.y - 8.0f;
		}
	}

	void DrawStatusBar(const char* a_idleHint)
	{
		ImGui::Separator();
		const bool  hasMsg = !s_log.empty();
		const auto& top = hasMsg ? s_log.front() : LogEntry{};
		const float btnW = ImGui::CalcTextSize(Tr("History")).x + 24.0f;
		const float textW = ImGui::GetContentRegionAvail().x - btnW - 8.0f;
		ImGui::BeginGroup();
		ImGui::PushClipRect(ImGui::GetCursorScreenPos(),
			ImVec2(ImGui::GetCursorScreenPos().x + textW, ImGui::GetCursorScreenPos().y + ImGui::GetTextLineHeightWithSpacing()), true);
		if (hasMsg) {
			ImGui::TextColored(top.color, "%s", top.text.c_str());
		} else {
			ImGui::TextColored(Theme::kMuted, "%s", a_idleHint);
		}
		ImGui::PopClipRect();
		ImGui::EndGroup();
		if (hasMsg && ImGui::IsItemHovered()) {
			ImGui::SetTooltip("%s", top.text.c_str());
		}
		ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - btnW);
		if (ImGui::SmallButton(Tr("History##statusLog"))) {
			ImGui::OpenPopup("##statusLogPopup");
		}
		if (ImGui::BeginPopup("##statusLogPopup")) {
			ImGui::TextColored(Theme::kAccent, "%s", Tr("Recent messages"));
			ImGui::Separator();
			if (s_log.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("Nothing yet."));
			}
			ImGui::BeginChild("##logScroll", ImVec2(520.0f, std::min(360.0f, 24.0f + 22.0f * static_cast<float>(s_log.size()))));
			for (const auto& e : s_log) {
				ImGui::TextColored(Theme::kMuted, "%s", e.time.size() > 11 ? e.time.substr(11).c_str() : e.time.c_str());
				ImGui::SameLine();
				ImGui::PushStyleColor(ImGuiCol_Text, e.color);
				ImGui::TextWrapped("%s", e.text.c_str());
				ImGui::PopStyleColor();
			}
			ImGui::EndChild();
			ImGui::EndPopup();
		}
	}

	// ---------------------------------------------------------------------------------------------
	void HelpMarker(const char* a_text)
	{
		ImGui::SameLine(0.0f, 4.0f);
		ImGui::TextColored(Theme::kMuted, "(?)");
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
			ImGui::BeginTooltip();
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
			ImGui::TextUnformatted(a_text);
			ImGui::PopTextWrapPos();
			ImGui::EndTooltip();
		}
	}

	void Tooltip(const char* a_text)
	{
		if (a_text && *a_text && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) {
			ImGui::BeginTooltip();
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
			ImGui::TextUnformatted(a_text);
			ImGui::PopTextWrapPos();
			ImGui::EndTooltip();
		}
	}

	std::string FitName(const std::string& a_name, float a_width)
	{
		if (ImGui::CalcTextSize(a_name.c_str()).x <= a_width) {
			return a_name;
		}
		const auto inside = [&](std::size_t a_i) { return a_i < a_name.size() && (static_cast<unsigned char>(a_name[a_i]) & 0xC0) == 0x80; };
		for (std::size_t keep = a_name.size() - 1; keep > 2; --keep) {
			std::size_t head = keep / 2;
			std::size_t tail = a_name.size() - (keep - head);
			while (head > 0 && inside(head)) --head;  // whole UTF-8 characters
			while (inside(tail)) ++tail;
			auto text = a_name.substr(0, head) + ".." + a_name.substr(tail);
			if (ImGui::CalcTextSize(text.c_str()).x <= a_width) {
				return text;
			}
		}
		return a_name;
	}

	bool Chip(const char* a_label, bool a_active, const char* a_tooltip)
	{
		if (a_active) {
			Theme::PushActiveButtonStyle();
		}
		const bool clicked = ImGui::SmallButton(a_label);
		if (a_active) {
			Theme::PopActiveButtonStyle();
		}
		Tooltip(a_tooltip);
		return clicked;
	}

	bool DangerButton(const char* a_label, const ImVec2& a_size, bool a_small)
	{
		ImGui::PushStyleColor(ImGuiCol_Button, Theme::kBtnDanger);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::kBtnDangerHover);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, Theme::kBtnDanger);
		const bool clicked = a_small ? ImGui::SmallButton(a_label) : ImGui::Button(a_label, a_size);
		ImGui::PopStyleColor(3);
		return clicked;
	}

	bool PrimaryButton(const char* a_label, const ImVec2& a_size, bool a_small)
	{
		Theme::PushActiveButtonStyle();
		const bool clicked = a_small ? ImGui::SmallButton(a_label) : ImGui::Button(a_label, a_size);
		Theme::PopActiveButtonStyle();
		return clicked;
	}

	void SectionTitle(const char* a_text)
	{
		ImGui::Spacing();
		ImGui::TextColored(Theme::kAccent, "%s", a_text);
		const ImVec2 p = ImGui::GetCursorScreenPos();
		ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y - 2.0f),
			ImVec2(p.x + ImGui::GetContentRegionAvail().x, p.y - 2.0f),
			ImGui::GetColorU32(ImVec4(Theme::kAccent.x, Theme::kAccent.y, Theme::kAccent.z, 0.35f)));
		ImGui::Spacing();
	}

	void Badge(const char* a_text, const ImVec4& a_color)
	{
		const ImVec2 ts = ImGui::CalcTextSize(a_text);
		const ImVec2 p = ImGui::GetCursorScreenPos();
		const float  padX = 6.0f;
		const float  h = ImGui::GetTextLineHeight() + 2.0f;
		auto*        dl = ImGui::GetWindowDrawList();
		dl->AddRectFilled(p, ImVec2(p.x + ts.x + padX * 2.0f, p.y + h),
			ImGui::GetColorU32(ImVec4(a_color.x, a_color.y, a_color.z, 0.22f)), h * 0.5f);
		dl->AddText(ImVec2(p.x + padX, p.y + 1.0f), ImGui::GetColorU32(a_color), a_text);
		ImGui::Dummy(ImVec2(ts.x + padX * 2.0f, h));
	}

	bool SearchBox(const char* a_id, char* a_buf, std::size_t a_bufSize, const char* a_hint, float a_width)
	{
		const bool hasText = a_buf[0] != '\0';
		const float clearW = hasText ? ImGui::GetFrameHeight() + 4.0f : 0.0f;
		ImGui::SetNextItemWidth(a_width < 0.0f ? ImGui::GetContentRegionAvail().x - clearW : a_width);
		bool changed = ImGui::InputTextWithHint(a_id, a_hint, a_buf, a_bufSize);
		if (hasText) {
			ImGui::SameLine(0.0f, 4.0f);
			ImGui::PushID(a_id);
			if (ImGui::Button("x", ImVec2(ImGui::GetFrameHeight(), 0.0f))) {
				a_buf[0] = '\0';
				changed = true;
			}
			Tooltip(Tr("Clear search"));
			ImGui::PopID();
		}
		return changed;
	}

	const char* ScopeName(int a_scope)
	{
		switch (a_scope) {
		case 1:
			return Tr("all copies of this base");
		case 2:
			return Tr("everything with this model");
		default:
			return Tr("only this object");
		}
	}

	// ---------------------------------------------------------------------------------------------
	Query ParseQuery(std::string_view a_text)
	{
		Query       q;
		std::string cur;
		auto        flush = [&]() {
			if (cur.empty()) return;
			if (cur.size() > 1 && cur[0] == '-') {
				q.exclude.push_back(FormUtils::ToLower(std::string_view(cur).substr(1)));
			} else if (cur != "-") {
				q.include.push_back(FormUtils::ToLower(cur));
			}
			cur.clear();
		};
		for (const char c : a_text) {
			if (c == ' ' || c == '\t' || c == ',') {
				flush();
			} else {
				cur.push_back(c);
			}
		}
		flush();
		return q;
	}

	int MatchScore(std::string_view a_hay, const Query& a_q)
	{
		for (const auto& ex : a_q.exclude) {
			if (a_hay.find(ex) != std::string_view::npos) {
				return -1;
			}
		}
		int score = 0;
		for (const auto& word : a_q.include) {
			const auto pos = a_hay.find(word);
			if (pos == std::string_view::npos) {
				return -1;
			}
			score += 10;
			const bool atWordStart = pos == 0 || !std::isalnum(static_cast<unsigned char>(a_hay[pos - 1]));
			if (atWordStart) score += 6;
			if (pos == 0) score += 4;
			const auto end = pos + word.size();
			if (end == a_hay.size() || !std::isalnum(static_cast<unsigned char>(a_hay[end]))) score += 3;
		}
		// Shorter names are usually the "main" match.
		score -= static_cast<int>(std::min<std::size_t>(a_hay.size(), 60) / 12);
		return score;
	}

	const char* TextureSlotName(std::size_t a_slot)
	{
		return Tr(Runtime::TexSlot::Label(a_slot));
	}

	std::string SummarizeTextures(const std::array<std::string, 8>& a_slots)
	{
		std::string list;
		for (std::size_t i = 0; i < a_slots.size(); ++i) {
			if (!a_slots[i].empty()) {
				if (!list.empty()) list += ", ";
				list += TextureSlotName(i);
			}
		}
		return list.empty() ? std::string{} : TrF("textures: {}", list);
	}

	namespace
	{
		// Previews are decoded here, not through BSShaderManager::GetTexture: a background request
		// returns the engine's flat placeholder, and a demand request for a texture the scene does not
		// use never finishes. The DDS is read through the game's file system (loose files and BSA),
		// and one mip level of about 256 px is uploaded as its own D3D11 texture.
		struct PreviewEntry
		{
			ID3D11ShaderResourceView* srv{ nullptr };
			std::uint32_t             width{ 0 };   // of the full texture
			std::uint32_t             height{ 0 };
			std::string               error;        // why there is no picture
			std::uint64_t             lastUse{ 0 };
		};

		std::string PreviewKey(std::string a_path)
		{
			std::ranges::replace(a_path, '/', '\\');
			std::ranges::transform(a_path, a_path.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (!a_path.starts_with("textures\\")) {
				a_path = "textures\\" + a_path;
			}
			return a_path;
		}

		constexpr std::uint32_t FourCC(char a, char b, char c, char d)
		{
			return static_cast<std::uint32_t>(static_cast<std::uint8_t>(a)) | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b)) << 8) |
			       (static_cast<std::uint32_t>(static_cast<std::uint8_t>(c)) << 16) | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(d)) << 24);
		}

#pragma pack(push, 1)
		struct DdsPixelFormat
		{
			std::uint32_t size, flags, fourCC, rgbBits, rMask, gMask, bMask, aMask;
		};
		struct DdsHeader
		{
			std::uint32_t  size, flags, height, width, pitch, depth, mipCount, reserved[11];
			DdsPixelFormat pf;
			std::uint32_t  caps, caps2, caps3, caps4, reserved2;
		};
		struct DdsHeader10
		{
			std::uint32_t format, dimension, miscFlag, arraySize, miscFlags2;
		};
#pragma pack(pop)
		static_assert(sizeof(DdsHeader) == 124 && sizeof(DdsHeader10) == 20);

		// Bytes per 4x4 block for block-compressed formats, else 0.
		std::uint32_t BlockBytes(DXGI_FORMAT f)
		{
			switch (f) {
			case DXGI_FORMAT_BC1_UNORM:
			case DXGI_FORMAT_BC1_UNORM_SRGB:
			case DXGI_FORMAT_BC4_UNORM:
			case DXGI_FORMAT_BC4_SNORM:
				return 8;
			case DXGI_FORMAT_BC2_UNORM:
			case DXGI_FORMAT_BC2_UNORM_SRGB:
			case DXGI_FORMAT_BC3_UNORM:
			case DXGI_FORMAT_BC3_UNORM_SRGB:
			case DXGI_FORMAT_BC5_UNORM:
			case DXGI_FORMAT_BC5_SNORM:
			case DXGI_FORMAT_BC6H_UF16:
			case DXGI_FORMAT_BC6H_SF16:
			case DXGI_FORMAT_BC7_UNORM:
			case DXGI_FORMAT_BC7_UNORM_SRGB:
				return 16;
			default:
				return 0;
			}
		}

		// Bits per pixel for the uncompressed formats we show, else 0.
		std::uint32_t PixelBits(DXGI_FORMAT f)
		{
			switch (f) {
			case DXGI_FORMAT_R8G8B8A8_UNORM:
			case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
			case DXGI_FORMAT_B8G8R8A8_UNORM:
			case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
			case DXGI_FORMAT_B8G8R8X8_UNORM:
				return 32;
			case DXGI_FORMAT_R8G8_UNORM:
			case DXGI_FORMAT_B5G6R5_UNORM:
			case DXGI_FORMAT_B5G5R5A1_UNORM:
				return 16;
			case DXGI_FORMAT_R8_UNORM:
			case DXGI_FORMAT_A8_UNORM:
				return 8;
			default:
				return 0;
			}
		}

		DXGI_FORMAT LegacyFormat(const DdsPixelFormat& pf)
		{
			if (pf.flags & 0x4) {  // DDPF_FOURCC
				switch (pf.fourCC) {
				case FourCC('D', 'X', 'T', '1'): return DXGI_FORMAT_BC1_UNORM;
				case FourCC('D', 'X', 'T', '2'):
				case FourCC('D', 'X', 'T', '3'): return DXGI_FORMAT_BC2_UNORM;
				case FourCC('D', 'X', 'T', '4'):
				case FourCC('D', 'X', 'T', '5'): return DXGI_FORMAT_BC3_UNORM;
				case FourCC('A', 'T', 'I', '1'):
				case FourCC('B', 'C', '4', 'U'): return DXGI_FORMAT_BC4_UNORM;
				case FourCC('B', 'C', '4', 'S'): return DXGI_FORMAT_BC4_SNORM;
				case FourCC('A', 'T', 'I', '2'):
				case FourCC('B', 'C', '5', 'U'): return DXGI_FORMAT_BC5_UNORM;
				case FourCC('B', 'C', '5', 'S'): return DXGI_FORMAT_BC5_SNORM;
				default: return DXGI_FORMAT_UNKNOWN;
				}
			}
			if (pf.rgbBits == 32) {
				if (pf.rMask == 0x00FF0000 && pf.gMask == 0x0000FF00 && pf.bMask == 0x000000FF) {
					return pf.aMask ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_B8G8R8X8_UNORM;
				}
				if (pf.rMask == 0x000000FF && pf.gMask == 0x0000FF00 && pf.bMask == 0x00FF0000) {
					return DXGI_FORMAT_R8G8B8A8_UNORM;
				}
			} else if (pf.rgbBits == 16) {
				if (pf.rMask == 0xF800 && pf.gMask == 0x07E0 && pf.bMask == 0x001F) return DXGI_FORMAT_B5G6R5_UNORM;
				if (pf.rMask == 0x7C00 && pf.gMask == 0x03E0 && pf.bMask == 0x001F) return DXGI_FORMAT_B5G5R5A1_UNORM;
				if (pf.rMask == 0x00FF && pf.gMask == 0xFF00) return DXGI_FORMAT_R8G8_UNORM;
			} else if (pf.rgbBits == 8) {
				return pf.rMask ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_A8_UNORM;
			}
			return DXGI_FORMAT_UNKNOWN;
		}

		std::uint64_t MipBytes(DXGI_FORMAT f, std::uint32_t w, std::uint32_t h, std::uint32_t* a_rowPitch)
		{
			if (const auto bb = BlockBytes(f); bb) {
				const std::uint32_t bw = std::max(1u, (w + 3) / 4), bh = std::max(1u, (h + 3) / 4);
				*a_rowPitch = bw * bb;
				return static_cast<std::uint64_t>(bw) * bb * bh;
			}
			*a_rowPitch = w * PixelBits(f) / 8;
			return static_cast<std::uint64_t>(*a_rowPitch) * h;
		}

		bool ReadExact(RE::BSResourceNiBinaryStream& a_s, void* a_dst, std::uint32_t a_bytes)
		{
			return a_s.read(static_cast<std::uint8_t*>(a_dst), a_bytes);
		}

		PreviewEntry LoadPreview(const std::string& a_key)
		{
			PreviewEntry e;
			auto*        device = OverlayRenderer::GetSingleton()->GetDevice();
			if (!device) {
				e.error = Tr("No preview: the renderer is not ready");
				return e;
			}
			RE::BSResourceNiBinaryStream s(a_key);
			if (!s.good()) {
				e.error = Tr("File not found");
				return e;
			}
			std::uint32_t magic = 0;
			DdsHeader     hdr{};
			if (!ReadExact(s, &magic, 4) || magic != FourCC('D', 'D', 'S', ' ') || !ReadExact(s, &hdr, sizeof(hdr)) || hdr.size != 124) {
				e.error = Tr("Not a DDS file");
				return e;
			}
			e.width = hdr.width;
			e.height = hdr.height;
			DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
			bool        array = false;
			if ((hdr.pf.flags & 0x4) && hdr.pf.fourCC == FourCC('D', 'X', '1', '0')) {
				DdsHeader10 h10{};
				if (!ReadExact(s, &h10, sizeof(h10))) {
					e.error = Tr("Not a DDS file");
					return e;
				}
				fmt = static_cast<DXGI_FORMAT>(h10.format);
				array = h10.arraySize > 1 || (h10.miscFlag & 0x4) || h10.dimension != 3;  // cube / array / not 2D
			} else {
				fmt = LegacyFormat(hdr.pf);
			}
			if ((hdr.caps2 & 0x200) || array || (hdr.caps2 & 0x200000)) {  // cubemap, volume
				e.error = Tr("No preview for cube maps");
				return e;
			}
			if (fmt == DXGI_FORMAT_UNKNOWN || (!BlockBytes(fmt) && !PixelBits(fmt)) || !hdr.width || !hdr.height) {
				e.error = Tr("No preview for this texture format");
				return e;
			}

			// Skip to the first mip level no larger than 256 px (block formats need sides of 4 or more).
			const std::uint32_t mips = std::max(1u, hdr.mipCount);
			const bool          bc = BlockBytes(fmt) != 0;
			std::uint32_t       w = hdr.width, h = hdr.height, level = 0;
			std::uint64_t       skip = 0;
			while (level + 1 < mips && std::max(w, h) > 256) {
				const std::uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
				if (bc && (nw < 4 || nh < 4 || nw % 4 || nh % 4)) {
					break;
				}
				std::uint32_t pitch = 0;
				skip += MipBytes(fmt, w, h, &pitch);
				w = nw;
				h = nh;
				++level;
			}
			std::uint32_t       pitch = 0;
			const std::uint64_t bytes = MipBytes(fmt, w, h, &pitch);
			if (bytes > (64ull << 20) || (bc && (w % 4 || h % 4))) {
				e.error = Tr("No preview for this texture format");
				return e;
			}
			std::vector<std::uint8_t> pixels(static_cast<std::size_t>(bytes));
			while (skip > 0) {  // seek() takes a signed 32-bit step
				const auto step = static_cast<std::int32_t>(std::min<std::uint64_t>(skip, 0x40000000ull));
				s.seek(step);
				skip -= static_cast<std::uint64_t>(step);
			}
			if (!ReadExact(s, pixels.data(), static_cast<std::uint32_t>(bytes))) {
				e.error = Tr("The file is cut short");
				return e;
			}

			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = w;
			desc.Height = h;
			desc.MipLevels = 1;
			desc.ArraySize = 1;
			desc.Format = fmt;
			desc.SampleDesc.Count = 1;
			desc.Usage = D3D11_USAGE_IMMUTABLE;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			D3D11_SUBRESOURCE_DATA init{ pixels.data(), pitch, 0 };
			ID3D11Texture2D* tex = nullptr;
			if (FAILED(device->CreateTexture2D(&desc, &init, &tex)) || !tex) {
				e.error = Tr("No preview for this texture format");
				return e;
			}
			if (FAILED(device->CreateShaderResourceView(tex, nullptr, &e.srv))) {
				e.srv = nullptr;
				e.error = Tr("No preview for this texture format");
			}
			tex->Release();
			return e;
		}
	}

	namespace
	{
		std::uint64_t g_previewTick = 0;  // advanced once per tooltip

		PreviewEntry& CachedPreview(const std::string& a_path)
		{
			static std::unordered_map<std::string, PreviewEntry> s_cache;
			const std::string key = PreviewKey(a_path);
			auto              it = s_cache.find(key);
			if (it == s_cache.end()) {
				if (s_cache.size() >= 48) {  // drop the least recently shown
					auto oldest = std::ranges::min_element(s_cache, {}, [](const auto& kv) { return kv.second.lastUse; });
					if (oldest->second.srv) {
						oldest->second.srv->Release();
					}
					s_cache.erase(oldest);
				}
				it = s_cache.emplace(key, LoadPreview(key)).first;
			}
			it->second.lastUse = g_previewTick;
			return it->second;
		}

		// Picture of a_path fitted into a_side x a_side, with its size (or why there is none) below.
		void DrawPreview(const std::string& a_path, float a_side)
		{
			auto& e = CachedPreview(a_path);
			ImGui::BeginGroup();
			if (e.srv) {
				const float scale = a_side / static_cast<float>(std::max(e.width, e.height));
				// Drawn without alpha blending: Skyrim keeps transparency, gloss or parallax in the alpha
				// channel, which would make many pictures look empty.
				auto* dl = ImGui::GetWindowDrawList();
				dl->AddCallback([](const ImDrawList*, const ImDrawCmd*) {
					if (auto* ctx = OverlayRenderer::GetSingleton()->GetContext(); ctx) {
						const float blend[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
						ctx->OMSetBlendState(nullptr, blend, 0xFFFFFFFFu);
					}
				}, nullptr);
				ImGui::Image((ImTextureID)(std::uintptr_t)e.srv,
					ImVec2(static_cast<float>(e.width) * scale, static_cast<float>(e.height) * scale));
				dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
				ImGui::TextColored(Theme::kMuted, "%u x %u", e.width, e.height);
			} else if (!e.error.empty()) {
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + a_side);
				ImGui::TextColored(Theme::kMuted, "%s", e.error.c_str());
				ImGui::PopTextWrapPos();
			}
			ImGui::EndGroup();
		}
	}

	void TexturePreviewTooltip(const std::string& a_path, const std::string& a_text, bool a_cubeMap)
	{
		if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
			return;
		}
		++g_previewTick;
		ImGui::BeginTooltip();
		if (!a_text.empty()) {
			ImGui::TextUnformatted(a_text.c_str());
		}
		if (!a_path.empty() && !a_cubeMap) {
			DrawPreview(a_path, 160.0f);
		}
		ImGui::EndTooltip();
	}

	void TextureSetPreviewTooltip(const std::array<std::string, 8>& a_slots, const std::string& a_text)
	{
		if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
			return;
		}
		++g_previewTick;
		ImGui::BeginTooltip();
		if (!a_text.empty()) {
			ImGui::TextUnformatted(a_text.c_str());
		}
		// Pictures of the color, normal and glow maps side by side.
		bool first = true;
		for (const std::size_t slot : { std::size_t{ 0 }, std::size_t{ 1 }, std::size_t{ 2 } }) {
			if (a_slots[slot].empty()) {
				continue;
			}
			if (!first) {
				ImGui::SameLine(0.0f, 12.0f);
			}
			first = false;
			ImGui::BeginGroup();
			ImGui::TextColored(Theme::kMuted, "%s", TextureSlotName(slot));
			DrawPreview(a_slots[slot], 128.0f);
			ImGui::EndGroup();
		}
		ImGui::Separator();
		for (std::size_t i = 0; i < a_slots.size(); ++i) {
			if (!a_slots[i].empty()) {
				ImGui::TextColored(Theme::kMuted, "%s:", TextureSlotName(i));
				ImGui::SameLine();
				ImGui::TextUnformatted(a_slots[i].c_str());
			}
		}
		ImGui::EndTooltip();
	}
}
