#include "Core/MainTask.h"
#include "Preview/PreviewSession.h"
#include "Runtime/SoundAttachEngine.h"
#include "UI/DiagnosticsUI.h"
#include "UI/Localization.h"
#include "UI/PanelRegistry.h"
#include "UI/Theme.h"
#include "UI/ViewModesUI.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"
#include "Vision/VisionData.h"

// The list of sound sources around the player, inside the Sounds view mode.

namespace Krypton::UI::SoundFinder
{
	namespace
	{
		char g_search[128]{};
		bool g_onlyPlaying = false;

		std::string FileName(const World::SoundSource& a_s)
		{
			const auto cut = a_s.file.find_last_of('\\');
			return cut == std::string::npos ? a_s.file : a_s.file.substr(cut + 1);
		}

		bool Matches(const World::SoundSource& a_s, const std::string& a_lower)
		{
			if (g_onlyPlaying && !a_s.playing) {
				return false;
			}
			if (a_lower.empty()) {
				return true;
			}
			for (const auto* text : { &a_s.label, &a_s.sound.descriptorName, &a_s.file, &a_s.plugin, &a_s.sound.category }) {
				if (FormUtils::ToLower(*text).find(a_lower) != std::string::npos) {
					return true;
				}
			}
			return false;
		}

		const char* StateText(const World::SoundSource& a_s)
		{
			return a_s.muted   ? Tr("Silenced by a Krypton rule") :
			       a_s.playing ? Tr("Playing now") :
			       a_s.known   ? Tr("Not playing now") :
			                     Tr("The game does not tell whether this one is playing");
		}

		void RowTooltip(const World::SoundSource& a_s)
		{
			const auto& i = a_s.sound;
			ImGui::BeginTooltip();
			ImGui::TextColored(Theme::kAccent, "%s", a_s.label.c_str());
			ImGui::TextUnformatted(TrF("Sound: {}", i.descriptorName).c_str());
			if (!a_s.file.empty()) {
				ImGui::TextUnformatted(TrF("File: {}", a_s.file).c_str());
			}
			ImGui::TextUnformatted(i.maxRadius > 1.0f ? TrF("Full volume within {:.0f}, silent beyond {:.0f}", i.minRadius, i.maxRadius).c_str() : Tr("Heard everywhere"));
			if (a_s.ownRadius) {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("The radius is set on this copy."));
			}
			ImGui::TextColored(Theme::kMuted, "%s", TrF("{}, {} file(s), {:.1f} dB", i.looping ? Tr("looping") : Tr("one-shot"), i.files, -i.staticDb).c_str());
			ImGui::TextUnformatted(StateText(a_s));
			if (!a_s.known) {
				ImGui::TextColored(Theme::kWarn, "%s", Tr("This kind of object cannot be silenced: sounds can only be added to it."));
			}
			if (!i.category.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", TrF("Category: {}", i.category).c_str());
			}
			if (!i.outputModel.empty()) {
				ImGui::TextColored(Theme::kMuted, "%s", TrF("Output: {}", i.outputModel).c_str());
			}
			ImGui::TextColored(Theme::kMuted, "%s", TrF("Place: {:.0f}, {:.0f}, {:.0f}", a_s.pos.x, a_s.pos.y, a_s.pos.z).c_str());
			ImGui::TextColored(Theme::kMuted, "%s", FormUtils::FormatHexFormID(a_s.refID).c_str());
			ImGui::EndTooltip();
		}
	}

	void Draw(const PanelContext& a_ctx, const Vision::VisionFrameData& a_frame)
	{
		ImGui::Separator();
		ImGui::SetNextItemWidth(260.0f);
		ImGui::InputTextWithHint("##sfSearch", Tr("Sound, file, object or plugin..."), g_search, sizeof(g_search));
		ImGui::SameLine();
		ImGui::Checkbox(Tr("Only playing##sf"), &g_onlyPlaying);

		const auto                             query = FormUtils::ToLower(g_search);
		const auto                             selected = a_ctx.snap.active ? a_ctx.snap.report.refFormID : 0;
		std::vector<const World::SoundSource*> rows;
		for (const auto& s : a_frame.sounds) {
			if (Matches(s, query)) {
				rows.push_back(&s);
			}
		}
		ImGui::TextColored(Theme::kMuted, "%s", TrF("Sound sources: {} of {}", rows.size(), a_frame.sounds.size()).c_str());
		if (rows.empty()) {
			return;
		}

		constexpr auto kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
		const auto listenID = a_ctx.snap.auditionSoundID;
		if (!ImGui::BeginTable("##sfList", 6, kFlags, ImVec2(0.0f, std::min(300.0f, 26.0f * (rows.size() + 1.5f))))) {
			return;
		}
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("##play", ImGuiTableColumnFlags_WidthFixed, 18.0f);
		ImGui::TableSetupColumn(Tr("Sound"), ImGuiTableColumnFlags_WidthStretch, 1.6f);
		ImGui::TableSetupColumn(Tr("Object"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
		ImGui::TableSetupColumn(Tr("Plugin"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableSetupColumn(Tr("Distance"), ImGuiTableColumnFlags_WidthFixed, 80.0f);
		ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 190.0f);
		ImGui::TableHeadersRow();
		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(rows.size()));
		while (clipper.Step()) {
			for (int n = clipper.DisplayStart; n < clipper.DisplayEnd; ++n) {
				const auto& s = *rows[static_cast<std::size_t>(n)];
				ImGui::PushID(static_cast<int>(s.refID));
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				if (s.playing || s.muted || !s.known) {
					const ImVec2 p = ImGui::GetCursorScreenPos();
					const float  h = ImGui::GetTextLineHeight();
					ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + 7.0f, p.y + h * 0.5f), 4.0f,
						s.playing ? IM_COL32(85, 255, 210, 255) : s.muted ? IM_COL32(230, 80, 80, 255) : IM_COL32(120, 120, 130, 255));
				}
				ImGui::TableNextColumn();
				const auto file = FileName(s);
				const auto text = file.empty() ? s.sound.descriptorName : std::format("{} ({})", s.sound.descriptorName, file);
				if (ImGui::Selectable(text.c_str(), s.refID == selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
					Diagnostics::SelectReference(a_ctx, s.refID);
				}
				if (ImGui::IsItemHovered()) {
					RowTooltip(s);
				}
				ImGui::TableNextColumn();
				ImGui::TextColored(s.marker ? Theme::kPurple : Theme::kMuted, "%s", s.label.c_str());
				ImGui::TableNextColumn();
				ImGui::TextColored(Theme::kMuted, "%s", s.plugin.empty() ? Tr("made in game") : s.plugin.c_str());
				ImGui::TableNextColumn();
				ImGui::Text("%.0f", s.dist);
				ImGui::TableNextColumn();
				const bool listening = listenID != 0 && listenID == s.sound.descriptor;
				if (ImGui::SmallButton(listening ? Tr("Stop##sf") : Tr("Listen##sf"))) {
					// Beside the player: the source itself may be too far to hear.
					Core::QueueMainTask([id = s.sound.descriptor]() { Runtime::SoundAttachEngine::GetSingleton()->TestPlaySound(id, {}, 1.0f); });
				}
				ImGui::SameLine(0.0f, 4.0f);
				if (ImGui::SmallButton(s.ruled ? Tr("Edit...##sf") : Tr("Replace...##sf"))) {
					PanelRegistry::GetSingleton()->SelectForTarget("SoundTab");
					if (s.refID != selected) {
						Diagnostics::SelectReference(a_ctx, s.refID);
					}
				}
				Widgets::Tooltip(Tr("Selects the object and opens its Sound section."));
				ImGui::PopID();
			}
		}
		ImGui::EndTable();
	}
}
