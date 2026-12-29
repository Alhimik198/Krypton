#include "UI/EffectsCommon.h"
#include "World/WorldLayers.h"

namespace Krypton::UI::EffectsTabs
{
	using namespace Detail;

	// =============================================================================================
	// Sound
	// =============================================================================================
	void DrawSoundsTab(const Preview::SessionSnapshot& a_snap)
	{
		const auto&               r = a_snap.report;
		auto*                     lib = Assets::EffectLibrary::GetSingleton();
		static RE::FormID         s_lastRefID = 0;
		static bool               s_lastDirty = false;
		static Runtime::SoundRule s_edited{};
		static int                s_suppress = 0;

		SyncEditedState(r.refFormID, a_snap.outerEdits, a_snap.soundDirty, a_snap.activeSounds, s_lastRefID, s_lastDirty, s_edited, s_suppress);

		bool changed = DrawTabTopBar("snd", s_edited.scope, !r.currentModelPath.empty(), r.refFormID, a_snap.soundDirty,
			a_snap.hasSavedSoundForTarget, a_snap.soundActive, a_snap.activeSounds.scope, a_snap.activeSounds.key, "Krypton_Sounds.json",
			[]() { Queue([]() { Session()->RevertActiveSounds(); }); });

		auto attachSound = [&](std::string_view a_spec, std::string_view a_name, RE::FormID a_id) {
			const auto normSpec = Runtime::NormalizeSpecKey(a_spec);
			if (std::ranges::any_of(s_edited.sounds, [&](const auto& e) { return e.soundSpec == normSpec; })) {
				Widgets::Notify(Tr("This sound is already on the object."));
				return false;
			}
			StopAuditions();
			Runtime::SoundAttachment s;
			s.soundSpec = normSpec;
			s.soundName = a_name.empty() ? s.soundSpec : std::string(a_name);
			s.soundFormID = a_id;
			s.volume = 1.0f;
			s.enabled = true;
			s_edited.sounds.push_back(std::move(s));
			s_edited.enabled = true;
			changed = true;
			return true;
		};
		auto listen = [](RE::FormID a_id, float a_vol) { Queue([a_id, a_vol]() { Session()->TestPlaySound(a_id, a_vol); }); };
		// The object's own constant sound: silencing it and adding another one is a replacement.
		static RE::FormID       s_ownBase = 0;
		static World::SoundInfo s_own;
		static std::string      s_ownFile;
		static bool             s_ownCanMute = false;
		if (s_ownBase != r.currentBaseID) {
			s_ownBase = r.currentBaseID;
			const auto* base = RE::TESForm::LookupByID(r.currentBaseID);
			s_own = World::SoundOf(base);
			s_ownCanMute = s_own.valid && Runtime::SoundAttachEngine::CanMute(base);
			s_ownFile.clear();
		}
		if (s_own.valid && s_ownFile.empty() && !s_own.fileKeys.empty()) {
			s_ownFile = World::SoundFiles::Find(s_own.fileKeys.front());
		}
		if (s_own.valid) {
			ImGui::TextColored(kAccent, "%s", Tr("Own sound of the object"));
			ImGui::SameLine();
			ImGui::TextUnformatted(s_own.descriptorName.c_str());
			if (!s_ownFile.empty()) {
				Widgets::Tooltip(s_ownFile.c_str());
			}
			ImGui::SameLine();
			if (ImGui::SmallButton(a_snap.auditionSoundID == s_own.descriptor ? Tr("Stop##own") : Tr("Listen##own"))) {
				listen(s_own.descriptor, 1.0f);
			}
			if (s_ownCanMute) {
				if (ImGui::Checkbox(Tr("Silence it"), &s_edited.muteOriginal)) {
					s_edited.enabled = changed = true;
				}
				Widgets::Tooltip(Tr("Always, whatever the conditions of the sounds below. Untick to bring the sound back."));
				ImGui::SameLine();
				ImGui::TextColored(kMuted, "%s", Tr("\"Replace\" in the list below silences it and plays the chosen sound instead."));
			} else {
				ImGui::TextColored(kWarn, "%s", Tr("This kind of object cannot be silenced: sounds can only be added to it."));
			}
		} else {
			ImGui::TextColored(kMuted, "%s", Tr("The object has no constant sound of its own. Sounds of its animations and scripts cannot be replaced here."));
			if (s_edited.muteOriginal && ImGui::Checkbox(Tr("Silence it"), &s_edited.muteOriginal)) {
				changed = true;
			}
		}
		// Replacing again swaps the sound put in place of the own one, it does not pile them up.
		auto replaceSound = [&](std::string_view a_spec, std::string_view a_name, RE::FormID a_id) {
			auto old = s_edited.sounds;
			if (s_edited.muteOriginal && old.size() == 1) {
				s_edited.sounds.clear();
			}
			if (attachSound(a_spec, a_name, a_id)) {
				s_edited.muteOriginal = true;
			} else {
				s_edited.sounds = std::move(old);
			}
		};
		auto rowActions = [&](std::string_view a_spec, std::string_view a_name, RE::FormID a_id) {
			if (s_ownCanMute) {
				if (ImGui::SmallButton(Tr("Replace##snR"))) replaceSound(a_spec, a_name, a_id);
				Widgets::Tooltip(Tr("Plays this sound instead of the object's own one."));
				ImGui::SameLine(0.0f, 3.0f);
			}
			if (ImGui::SmallButton(Tr("Add"))) attachSound(a_spec, a_name, a_id);
		};
		const float actionW = s_ownCanMute ? Widgets::ButtonsWidth({ Tr("Replace##snR"), Tr("Add"), "+ " }) : Widgets::ButtonsWidth({ Tr("Add"), "+ " });
		const bool  playingAny = a_snap.auditionSoundID != 0;

		const bool hasSaved = a_snap.hasSavedSoundForTarget;
		DrawAppliedHeader("sn", Tr("On this object"), s_edited.sounds.size(), hasSaved, [&]() {
			s_edited.sounds.clear();
			s_edited.muteOriginal = false;
			s_suppress = 4;
			Queue([]() { Session()->RemoveActiveSounds(); });
		});
		if (s_edited.sounds.empty()) {
			ImGui::TextColored(kMuted, "%s", Tr("No sounds yet: pick one below (click to listen, \"Add\" to keep)."));
		} else if (ImGui::BeginTable("##snAppTbl", 4, kListFlags, ImVec2(0.0f, std::min(120.0f, 28.0f + 26.0f * static_cast<float>(s_edited.sounds.size()))))) {
			ImGui::TableSetupColumn("##on", ImGuiTableColumnFlags_WidthFixed, 26.0f);
			ImGui::TableSetupColumn(Tr("Sound"), ImGuiTableColumnFlags_WidthStretch, 0.9f);
			ImGui::TableSetupColumn(Tr("Volume / active"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
			ImGui::TableSetupColumn("##del", ImGuiTableColumnFlags_WidthFixed, 26.0f);
			for (int i = 0; i < static_cast<int>(s_edited.sounds.size()); ++i) {
				auto&      snd = s_edited.sounds[i];
				const auto id = snd.soundFormID;
				const bool playing = (id != 0 && a_snap.auditionSoundID == id);
				ImGui::PushID(800 + i);
				ImGui::TableNextRow();
				if (playing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
				ImGui::TableNextColumn();
				if (ImGui::Checkbox("##snEn", &snd.enabled)) s_edited.enabled = changed = true;
				ImGui::TableNextColumn();
				if (ImGui::Selectable(std::format("{}##snAppRow", snd.soundName).c_str(), playing, ImGuiSelectableFlags_AllowOverlap)) {
					listen(id, snd.volume);
				}
				Widgets::Tooltip(TrF("Click to listen\n{}", snd.soundSpec).c_str());
				ImGui::SameLine();
				if (const bool inLib = lib->ContainsSound(snd.soundSpec); LibraryStar(inLib)) {
					std::string msg;
					const bool  ok = inLib ? lib->RemoveSoundFavorite(snd.soundSpec, msg) :
					                         lib->AddSoundFavorite({ snd.soundName, snd.soundSpec, snd.soundName, "", "Collected", false, snd.soundFormID }, msg);
					LibResult(ok, msg);
				}
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(80.0f);
				changed |= ImGui::SliderFloat("##snVol", &snd.volume, 0.05f, 2.0f, "%.2f");
				Widgets::Tooltip(Tr("Volume (1.00 = as recorded)"));
				ImGui::SameLine(0.0f, 3.0f);
				changed |= DrawConditionSelector("snC", snd.condition, 120.0f);
				ImGui::TableNextColumn();
				const bool removed = RemoveRowButton(s_edited.sounds.size() <= 1 && !s_edited.muteOriginal && hasSaved, [&, i]() {
					if (s_edited.sounds.size() <= 1 && !s_edited.muteOriginal) {
						s_edited.sounds.clear();
						s_suppress = 4;
						Queue([]() { Session()->RemoveActiveSounds(); });
					} else {
						s_edited.sounds.erase(s_edited.sounds.begin() + i);
						s_suppress = 4;
						Queue([copy = s_edited]() { Session()->PreviewSounds(copy); });
					}
				});
				ImGui::PopID();
				if (removed) break;
			}
			ImGui::EndTable();
		}

		ImGui::Separator();
		const auto  favs = lib->GetSoundFavorites();
		const float pickerH = std::max(150.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - 6.0f);

		if (ImGui::BeginTabBar("##soundPickerTabs")) {
			if (ImGui::BeginTabItem(Tr("All sounds##sn"))) {
				static FormListState         s_st;
				static bool                  s_loopOnly = true;
				static constexpr const char* kCats[] = { "*", "Fire", "Water", "Magic", "Ambient", "Mech", "Creepy", "Other" };
				const char*                  catLabels[] = { Tr("all"), Tr("fire"), Tr("water"), Tr("magic"), Tr("ambience"), Tr("mechanisms"),
                    Tr("creepy"), Tr("other") };
				const auto&                  catalog = Runtime::SoundAttachEngine::GetSingleton()->GetCatalog();
				DrawFormListToolbar(s_st, Tr("Search sounds: words in any order, -word excludes"), kCats, catLabels);
				ImGui::SameLine(0.0f, 10.0f);
				ImGui::Checkbox(Tr("Looping only##snLp"), &s_loopOnly);
				Widgets::Tooltip(Tr("Looping sounds play continuously (fire, water, machines). One-shots play once."));
				StopPreviewButton(playingAny, "snStop");
				FilterCatalog(s_st, catalog, [](const Runtime::SoundCatalogEntry& e) { return !s_loopOnly || e.isLooping; }, s_loopOnly ? "L" : "A");
				ImGui::TextColored(kMuted, "%s", TrF("{} of {} sounds. Click a row to listen.", s_st.rows.size(), catalog.size()).c_str());
				if (ImGui::BeginTable("##snCatTbl", 5, kListFlags, ImVec2(0.0f, pickerH - 4.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Sound"), ImGuiTableColumnFlags_WidthStretch, 1.15f);
					ImGui::TableSetupColumn(Tr("Type"), ImGuiTableColumnFlags_WidthFixed, 54.0f);
					ImGui::TableSetupColumn(Tr("Group"), ImGuiTableColumnFlags_WidthFixed, 60.0f);
					ImGui::TableSetupColumn(Tr("Plugin"), ImGuiTableColumnFlags_WidthStretch, 0.55f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, actionW);
					ImGui::TableHeadersRow();
					ImGuiListClipper clip;
					clip.Begin(static_cast<int>(s_st.rows.size()));
					while (clip.Step()) {
						for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
							const auto& e = catalog[s_st.rows[row]];
							const bool  playing = (e.formID != 0 && a_snap.auditionSoundID == e.formID);
							ImGui::PushID(s_st.rows[row]);
							ImGui::TableNextRow();
							if (playing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
							ImGui::TableNextColumn();
							if (ImGui::Selectable(std::format("{}##snRow", e.editorID).c_str(), playing,
									ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
								listen(e.formID, 1.0f);
							}
							Widgets::Tooltip(TrF("Click to listen\n{}", e.formSpec).c_str());
							if (playing) {
								ImGui::SameLine(0.0f, 6.0f);
								Widgets::Badge(Tr("playing"), kAccent);
							}
							ImGui::TableNextColumn();
							ImGui::TextColored(e.isLooping ? kGood : kMuted, "%s", e.isLooping ? Tr("loop") : Tr("once"));
							ImGui::TableNextColumn();
							ImGui::TextColored(kMuted, "%s", e.category.c_str());
							ImGui::TableNextColumn();
							ImGui::TextColored(kMuted, "%s", e.plugin.c_str());
							ImGui::TableNextColumn();
							rowActions(e.formSpec, e.editorID, e.formID);
							ImGui::SameLine(0.0f, 3.0f);
							const bool inLib = lib->ContainsSound(e.formSpec);
							if (LibraryStar(inLib)) {
								std::string msg;
								const bool ok = inLib ? lib->RemoveSoundFavorite(e.formSpec, msg) : lib->AddSoundFavorite({ e.editorID, e.formSpec, e.editorID, e.plugin, e.category, e.isLooping, e.formID }, msg);
								LibResult(ok, msg);
							}
							ImGui::PopID();
						}
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(TrF("My library ({})###snLibTab", favs.size()).c_str())) {
				StopPreviewButton(playingAny, "snStopL");
				if (favs.empty()) {
					ImGui::TextColored(kMuted, "%s", Tr("Empty. Press \"+\" next to a sound to keep it here."));
				}
				if (!favs.empty() && ImGui::BeginTable("##snFavTbl", 4, kListFlags, ImVec2(0.0f, pickerH - 2.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Sound"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn(Tr("Group"), ImGuiTableColumnFlags_WidthFixed, 70.0f);
					ImGui::TableSetupColumn(Tr("Plugin"), ImGuiTableColumnFlags_WidthFixed, 110.0f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, actionW);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(favs.size()); ++i) {
						const auto&      f = favs[i];
						const RE::FormID id = f.formID;
						const bool       playing = (id != 0 && a_snap.auditionSoundID == id);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (playing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}##snFRow", f.name).c_str(), playing,
								ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							listen(id, 1.0f);
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kGood, "%s", f.category.c_str());
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", f.plugin.c_str());
						ImGui::TableNextColumn();
						rowActions(f.formSpec, f.name, id);
						ImGui::SameLine(0.0f, 3.0f);
						if (ImGui::SmallButton("x")) {
							std::string msg;
							LibResult(lib->RemoveSoundFavorite(f.formSpec, msg), msg);
						}
						Widgets::Tooltip(Tr("Remove from your library"));
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(Tr("Nearby##sn"))) {
				if (ImGui::SmallButton(Tr("Find sounds around me##snSc"))) {
					Queue([]() { Session()->RefreshNearbySounds(); });
				}
				Widgets::Tooltip(Tr("Lists the sound markers and sound-emitting objects around you."));
				StopPreviewButton(playingAny, "snStopN");
				ImGui::SameLine();
				ImGui::TextColored(kMuted, "%s", TrF("{} found", a_snap.nearbySoundHits.size()).c_str());
				if (ImGui::BeginTable("##snNearTbl", 4, kListFlags, ImVec2(0.0f, pickerH - 2.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Distance"), ImGuiTableColumnFlags_WidthFixed, 64.0f);
					ImGui::TableSetupColumn(Tr("Source"), ImGuiTableColumnFlags_WidthStretch, 0.85f);
					ImGui::TableSetupColumn(Tr("Sound"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, actionW);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(a_snap.nearbySoundHits.size()); ++i) {
						const auto& n = a_snap.nearbySoundHits[i];
						const bool  playing = (n.soundFormID != 0 && a_snap.auditionSoundID == n.soundFormID);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (playing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%.0f", n.distance);
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(n.objectName.c_str());
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}{}##snNRow", n.soundName, n.isLooping ? std::string(" (") + Tr("loop") + ")" : "").c_str(), playing,
								ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							listen(n.soundFormID, 1.0f);
						}
						ImGui::TableNextColumn();
						rowActions(n.soundSpec, n.soundName, n.soundFormID);
						ImGui::SameLine(0.0f, 3.0f);
						const bool inLib = lib->ContainsSound(n.soundSpec);
						if (LibraryStar(inLib)) {
							std::string msg;
							const bool ok = inLib ? lib->RemoveSoundFavorite(n.soundSpec, msg) : lib->AddSoundFavorite({ n.soundName, n.soundSpec, n.soundName, "", "Collected", n.isLooping, n.soundFormID }, msg);
							LibResult(ok, msg);
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		if (changed) {
			s_suppress = 4;
			Queue([copy = s_edited]() { Session()->PreviewSounds(copy); });
		}
	}
}
