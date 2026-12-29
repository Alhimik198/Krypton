#include "UI/EffectsCommon.h"

namespace Krypton::UI::EffectsTabs
{
	using namespace Detail;

	// =============================================================================================
	// Light
	// =============================================================================================
	void DrawEnbLightTab(const Preview::SessionSnapshot& a_snap)
	{
		auto*       engine = Runtime::EnbLightEngine::GetSingleton();
		auto*       lib = Assets::EffectLibrary::GetSingleton();
		const auto& r = a_snap.report;

		static RE::FormID              s_lastRefID = 0;
		static bool                    s_lastDirty = false;
		static Runtime::EnbLightRecord s_edited{};
		static int                     s_emitterIdx = 0;
		static int                     s_suppress = 0;
		static char                    s_presetName[64]{};
		static char                    s_presetFilter[64]{};

		SyncEditedState(r.refFormID, a_snap.outerEdits, a_snap.lightDirty, a_snap.activeLight, s_lastRefID, s_lastDirty, s_edited, s_suppress);

		if (!engine->IsReady()) {
			ImGui::TextColored(kBad, "%s", Tr("Light templates were not loaded. See Krypton.log."));
			return;
		}

		bool changed = DrawTabTopBar("el", s_edited.scope, !r.currentModelPath.empty(), r.refFormID, a_snap.lightDirty,
			a_snap.hasSavedLightForTarget, a_snap.lightActive, a_snap.activeLight.scope, a_snap.activeLight.key, "Krypton_Lights.json",
			[]() { Queue([]() { Session()->RevertActiveLight(); }); });

		auto addEmitter = [&](Runtime::EnbEmitter a_em) {
			if (a_em.name.empty() || a_em.name == "Light 1") {
				a_em.name = TrF("Light {}", s_edited.emitters.size() + 1);
			}
			a_em.enabled = true;
			StopAuditions();
			s_edited.emitters.push_back(std::move(a_em));
			s_emitterIdx = static_cast<int>(s_edited.emitters.size()) - 1;
			s_edited.enabled = true;
			changed = true;
		};

		const auto  presets = lib->GetLightPresets();
		const float bodyH = std::max(150.0f, ImGui::GetContentRegionAvail().y - 4.0f);

		if (ImGui::BeginTabBar("##lightSubTabs")) {
			if (ImGui::BeginTabItem(TrF("Lights on the object ({})###elEdTab", s_edited.emitters.size()).c_str())) {
				ImGui::BeginChild("##elEdScroll", ImVec2(0.0f, bodyH - ImGui::GetFrameHeightWithSpacing()));
				if (s_edited.emitters.empty()) {
					ImGui::Spacing();
					ImGui::TextColored(kMuted, "%s", Tr("No lights on this object yet."));
					if (Widgets::PrimaryButton(Tr("Add a light##elEmptyAdd"))) {
						addEmitter(Runtime::EnbEmitter{});
					}
					ImGui::SameLine();
					ImGui::TextColored(kMuted, "%s", Tr("or pick a ready-made one on the \"Presets\" tab."));
				} else {
					s_emitterIdx = std::clamp(s_emitterIdx, 0, static_cast<int>(s_edited.emitters.size()) - 1);

					// One chip per light, by name
					for (int i = 0; i < static_cast<int>(s_edited.emitters.size()); ++i) {
						const auto& em = s_edited.emitters[i];
						if (i > 0) ImGui::SameLine(0.0f, 4.0f);
						ImGui::ColorButton(std::format("##elc{}", i).c_str(), ImVec4(em.colorR, em.colorG, em.colorB, 1.0f),
							ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(12.0f, 12.0f));
						ImGui::SameLine(0.0f, 3.0f);
						if (Widgets::Chip(std::format("{}##elSel{}", em.name, i).c_str(), i == s_emitterIdx,
								em.enabled ? nullptr : Tr("switched off"))) {
							s_emitterIdx = i;
						}
					}
					ImGui::SameLine(0.0f, 8.0f);
					if (Widgets::DangerButton(Tr("Remove all##elClr"), ImVec2(0, 0), true)) {
						auto clearAll = []() {
							s_edited.emitters.clear();
							s_suppress = 4;
							Queue([]() { Session()->RemoveActiveLight(); });
						};
						if (a_snap.hasSavedLightForTarget) {
							Widgets::Confirm(Tr("Remove everything from this tab?"),
								Tr("The saved rule of this tab is deleted from Krypton's files and the object goes back to normal."), Tr("Remove"), clearAll);
						} else {
							clearAll();
						}
					}
					ImGui::SameLine(0.0f, 4.0f);
					if (ImGui::SmallButton(Tr("+ Another light##elAdd"))) {
						Runtime::EnbEmitter copy = s_edited.emitters[s_emitterIdx];
						copy.name = TrF("Light {}", s_edited.emitters.size() + 1);
						copy.offsetX += 15.0f;
						addEmitter(std::move(copy));
					}
					Widgets::Tooltip(Tr("Adds a copy of the selected light next to it."));

					auto& em = s_edited.emitters[s_emitterIdx];
					ImGui::Separator();

					char nameBuf[64]{};
					strncpy_s(nameBuf, em.name.c_str(), _TRUNCATE);
					ImGui::SetNextItemWidth(200.0f);
					if (ImGui::InputText(Tr("Name##elName"), nameBuf, sizeof(nameBuf))) {
						em.name = nameBuf;
						changed = true;
					}
					ImGui::SameLine();
					if (ImGui::Checkbox(Tr("On##elE"), &em.enabled)) {
						s_edited.enabled = changed = true;
					}
					ImGui::SameLine();
					if (RemoveRowButton(s_edited.emitters.size() <= 1 && a_snap.hasSavedLightForTarget, [&]() {
							if (s_edited.emitters.size() <= 1) {
								s_edited.emitters.clear();
								s_suppress = 4;
								Queue([]() { Session()->RemoveActiveLight(); });
							} else {
								s_edited.emitters.erase(s_edited.emitters.begin() + s_emitterIdx);
								s_emitterIdx = std::max(0, s_emitterIdx - 1);
								s_edited.enabled = true;
								s_suppress = 4;
								Queue([copy = s_edited]() { Session()->PreviewLight(copy); });
							}
						})) {
					}
					if (s_edited.emitters.empty()) {
						ImGui::EndChild();
						ImGui::EndTabItem();
						ImGui::EndTabBar();
						return;
					}
					auto& cur = s_edited.emitters[std::clamp(s_emitterIdx, 0, static_cast<int>(s_edited.emitters.size()) - 1)];

					int styleInt = static_cast<int>(cur.style);
					ImGui::TextColored(kMuted, "%s", Tr("Look:"));
					ImGui::SameLine();
					if (ImGui::RadioButton(Tr("Light only##elS"), &styleInt, 0)) {
						cur.style = Runtime::LightStyle::PureLight;
						changed = true;
					}
					Widgets::Tooltip(Tr("Only lights up the surroundings; the light source itself is invisible."));
					ImGui::SameLine();
					if (ImGui::RadioButton(Tr("Light + glowing halo##elS"), &styleInt, 1)) {
						cur.style = Runtime::LightStyle::GlowAndLight;
						changed = true;
					}
					Widgets::Tooltip(Tr("Also draws a soft glowing sphere at the light's position, like a lamp flame."));
					ImGui::SameLine();
					if (ImGui::RadioButton(Tr("Shadow##elS"), &styleInt, 2)) {
						cur.style = Runtime::LightStyle::Darkness;
						changed = true;
					}
					Widgets::Tooltip(Tr("A \"black light\": darkens the area around it instead of lighting it (ENB). Good for dark corners and spooky spots."));

					float col[3]{ cur.colorR, cur.colorG, cur.colorB };
					if (ImGui::ColorEdit3(Tr("Color##elCol"), col)) {
						cur.colorR = col[0];
						cur.colorG = col[1];
						cur.colorB = col[2];
						cur.enabled = s_edited.enabled = changed = true;
					}
					Widgets::Tooltip(Tr("Double-click or Ctrl+click a number to type it."));
					if (ImGui::SliderFloat(Tr("Brightness##elInt"), &cur.intensity, 0.1f, 15.0f, "%.2f")) {
						cur.enabled = s_edited.enabled = changed = true;
					}
					if (ImGui::SliderFloat(Tr("Radius##elRad"), &cur.radius, 15.0f, 600.0f, Tr("%.0f units"))) {
						cur.enabled = s_edited.enabled = changed = true;
					}
					Widgets::Tooltip(Tr("How far the light reaches. 70 units is about one metre."));
					float off[3]{ cur.offsetX, cur.offsetY, cur.offsetZ };
					if (ImGui::DragFloat3(Tr("Offset X Y Z##elOff"), off, 0.5f, -300.0f, 300.0f, "%.1f")) {
						cur.offsetX = off[0];
						cur.offsetY = off[1];
						cur.offsetZ = off[2];
						cur.enabled = s_edited.enabled = changed = true;
					}
					Widgets::Tooltip(Tr("Where the light sits relative to the object's centre."));

					const char* animNames[] = { Tr("steady"), Tr("flicker"), Tr("pulse"), Tr("color cycle") };
					int         animInt = static_cast<int>(cur.animMode);
					ImGui::SetNextItemWidth(160.0f);
					if (ImGui::Combo(Tr("Animation##elAnim"), &animInt, animNames, IM_ARRAYSIZE(animNames))) {
						cur.animMode = static_cast<Runtime::LightAnimMode>(animInt);
						cur.enabled = s_edited.enabled = changed = true;
					}
					// The animation block always takes the same room, so the window does not jump.
					ImGui::BeginDisabled(cur.animMode == Runtime::LightAnimMode::Static);
					ImGui::SetNextItemWidth(160.0f);
					changed |= ImGui::SliderFloat(Tr("Speed##elSpd"), &cur.animSpeed, 0.2f, 12.0f, "%.1fx");
					if (cur.animMode == Runtime::LightAnimMode::ColorCycle) {
						float c2[3]{ cur.color2R, cur.color2G, cur.color2B };
						if (ImGui::ColorEdit3(Tr("Second color##elCol2"), c2)) {
							cur.color2R = c2[0];
							cur.color2G = c2[1];
							cur.color2B = c2[2];
							changed = true;
						}
						Widgets::Tooltip(Tr("Double-click or Ctrl+click a number to type it."));
					} else {
						ImGui::SetNextItemWidth(160.0f);
						changed |= ImGui::SliderFloat(Tr("Strength##elAmp"), &cur.animAmplitude, 0.05f, 0.90f, "%.2f");
						ImGui::BeginDisabled(cur.animMode != Runtime::LightAnimMode::Flicker);
						ImGui::SameLine();
						ImGui::SetNextItemWidth(120.0f);
						changed |= ImGui::SliderFloat(Tr("Wobble##elJit"), &cur.flickerJitter, 0.0f, 6.0f, "%.1f");
						ImGui::EndDisabled();
						Widgets::Tooltip(Tr("Flicker only: the light also shakes a little, like a real flame."));
					}
					ImGui::EndDisabled();

					ImGui::TextColored(kMuted, "%s", Tr("Active:"));
					ImGui::SameLine();
					changed |= DrawConditionSelector("elCond", cur.condition);

					ImGui::Separator();
					ImGui::SetNextItemWidth(200.0f);
					ImGui::InputTextWithHint("##elPrName", Tr("preset name"), s_presetName, sizeof(s_presetName));
					ImGui::SameLine();
					ImGui::BeginDisabled(s_presetName[0] == '\0');
					if (ImGui::SmallButton(Tr("Save as preset##elPrDo"))) {
						std::string msg;
						const bool  ok = lib->AddLightPreset({ s_presetName, "Custom", cur, false }, msg);
						LibResult(ok, ok ? TrF("Preset saved: {}", s_presetName) : msg);
						if (ok) s_presetName[0] = '\0';
					}
					ImGui::EndDisabled();
					Widgets::Tooltip(Tr("Keep this light in your preset list to reuse it on other objects."));
				}
				ImGui::EndChild();
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(TrF("Presets ({})###elLibTab", presets.size()).c_str())) {
				Widgets::SearchBox("##elPrF", s_presetFilter, sizeof(s_presetFilter), Tr("Filter presets..."),
					ImGui::GetContentRegionAvail().x - (a_snap.auditionLightPreset.empty() ? 0.0f : 130.0f));
				StopPreviewButton(!a_snap.auditionLightPreset.empty(), "elStop");
				ImGui::TextColored(kMuted, "%s", Tr("Click a preset to see it on the object. \"Add\" keeps it, \"Use\" replaces the selected light."));
				if (!s_edited.emitters.empty()) {
					const int sel = std::clamp(s_emitterIdx, 0, static_cast<int>(s_edited.emitters.size()) - 1);
					ImGui::SetNextItemWidth(200.0f);
					ImGui::InputTextWithHint("##elPrName2", Tr("preset name"), s_presetName, sizeof(s_presetName));
					ImGui::SameLine();
					ImGui::BeginDisabled(s_presetName[0] == '\0');
					if (ImGui::SmallButton(TrF("Save \"{}\" as preset##elPrDo2", s_edited.emitters[sel].name).c_str())) {
						std::string msg;
						const bool  ok = lib->AddLightPreset({ s_presetName, "Custom", s_edited.emitters[sel], false }, msg);
						LibResult(ok, ok ? TrF("Preset saved: {}", s_presetName) : msg);
						if (ok) s_presetName[0] = '\0';
					}
					ImGui::EndDisabled();
					Widgets::Tooltip(Tr("Adds the selected light of the object to this list."));
				}
				const auto query = Widgets::ParseQuery(s_presetFilter);
				if (ImGui::BeginTable("##elPrTbl", 4, kListFlags, ImVec2(0.0f, bodyH - 3.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Preset"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn(Tr("Group"), ImGuiTableColumnFlags_WidthFixed, 70.0f);
					ImGui::TableSetupColumn(Tr("Settings"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ Tr("Add"), Tr("Use"), "x" }));
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
						const auto& pr = presets[i];
						if (!query.Empty() && Widgets::MatchScore(FormUtils::ToLower(pr.name + " " + pr.category), query) < 0) continue;
						const bool previewing = (a_snap.auditionLightPreset == pr.name);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (previewing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						ImGui::TableNextColumn();
						ImGui::ColorButton("##elPc", ImVec4(pr.emitter.colorR, pr.emitter.colorG, pr.emitter.colorB, 1.0f),
							ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(11.0f, 11.0f));
						ImGui::SameLine(0.0f, 5.0f);
						if (ImGui::Selectable(std::format("{}##elPrRow", pr.name).c_str(), previewing,
								ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							Queue([pName = pr.name, pe = pr.emitter]() { Session()->ShowLightAudition(pName, pe); });
						}
						PreviewMark(previewing);
						ImGui::TableNextColumn();
						ImGui::TextColored(pr.builtin ? kMuted : kGood, "%s", pr.builtin ? pr.category.c_str() : Tr("mine"));
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", SummarizeEmitter(pr.emitter).c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton(Tr("Add"))) addEmitter(pr.emitter);
						Widgets::Tooltip(Tr("Add as a new light on the object."));
						if (!s_edited.emitters.empty()) {
							ImGui::SameLine(0.0f, 3.0f);
							if (ImGui::SmallButton(Tr("Use"))) {
								const int   idx = std::clamp(s_emitterIdx, 0, static_cast<int>(s_edited.emitters.size()) - 1);
								auto&       dst = s_edited.emitters[idx];
								const float ox = dst.offsetX, oy = dst.offsetY, oz = dst.offsetZ;
								const auto  nm = dst.name;
								dst = pr.emitter;
								dst.offsetX = ox;
								dst.offsetY = oy;
								dst.offsetZ = oz;
								dst.name = nm;
								s_edited.enabled = changed = true;
							}
							Widgets::Tooltip(Tr("Replace the settings of the selected light (keeps its position)."));
						}
						ImGui::SameLine(0.0f, 3.0f);
						if (ImGui::SmallButton("x")) {
							Widgets::Confirm(Tr("Delete preset?"),
								pr.builtin ? TrF("\"{}\" comes with Krypton: it is hidden from the list (it can be brought back).", pr.name) :
								             TrF("\"{}\" is removed from your presets.", pr.name),
								Tr("Delete"), [name = pr.name]() {
									std::string msg;
									LibResult(Assets::EffectLibrary::GetSingleton()->RemoveLightPreset(name, msg), msg);
								});
						}
						Widgets::Tooltip(pr.builtin ? Tr("Hide this built-in preset.") : Tr("Delete this preset."));
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				RestoreBuiltinsButton("light");
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		if (changed) {
			s_suppress = 4;
			Queue([copy = s_edited]() { Session()->PreviewLight(copy); });
		}
	}
}
