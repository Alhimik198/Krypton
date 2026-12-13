#include "UI/EffectsCommon.h"

namespace Krypton::UI::EffectsTabs
{
	using namespace Detail;

	// =============================================================================================
	// Material
	// =============================================================================================
	void DrawMaterialsTab(const Preview::SessionSnapshot& a_snap)
	{
		const auto&                  r = a_snap.report;
		auto*                        lib = Assets::EffectLibrary::GetSingleton();
		static RE::FormID            s_lastRefID = 0;
		static bool                  s_lastDirty = false;
		static Runtime::MaterialRule s_edited{};
		static int                   s_selShapeIdx = 0;
		static int                   s_suppress = 0;
		static char                  s_presetName[64]{};

		SyncEditedState(r.refFormID, a_snap.matDirty, a_snap.activeMaterial, s_lastRefID, s_lastDirty, s_edited, s_suppress);

		bool changed = DrawTabTopBar("mat", s_edited.scope, !r.currentModelPath.empty(), r.refFormID, a_snap.matDirty, a_snap.hasSavedMatForTarget,
			a_snap.matActive, a_snap.activeMaterial.scope, a_snap.activeMaterial.key, "Krypton_Materials.json",
			[]() { Queue([]() { Session()->RevertActiveMaterial(); }); });

		if (a_snap.subMeshes.empty()) {
			ImGui::TextColored(kMuted, "%s", Tr("No editable parts were found on this model."));
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Look again##matScan"))) {
				Queue([]() { Session()->RefreshSubMeshes(); });
			}
			return;
		}

		s_selShapeIdx = std::clamp(s_selShapeIdx, 0, static_cast<int>(a_snap.subMeshes.size()) - 1);
		const auto& info = a_snap.subMeshes[s_selShapeIdx];

		auto findPartByShape = [&](std::uint32_t a_shapeIdx) -> Runtime::SubMeshOverride* {
			for (auto& p : s_edited.parts) {
				if (p.shapeIndex == static_cast<std::int32_t>(a_shapeIdx)) return &p;
			}
			return nullptr;
		};
		auto createPartForInfo = [&](const Runtime::SubMeshInfo& a_sm) -> Runtime::SubMeshOverride& {
			if (auto* ex = findPartByShape(a_sm.index); ex) return *ex;
			Runtime::SubMeshOverride fresh;
			fresh.shapeIndex = static_cast<std::int32_t>(a_sm.index);
			fresh.shapeName = a_sm.name;
			fresh.hidden = a_sm.isCulled;
			fresh.emissiveR = a_sm.emissiveR;
			fresh.emissiveG = a_sm.emissiveG;
			fresh.emissiveB = a_sm.emissiveB;
			fresh.emissiveMult = a_sm.emissiveMult > 0.01f ? a_sm.emissiveMult : 1.5f;
			fresh.specularR = a_sm.specularR;
			fresh.specularG = a_sm.specularG;
			fresh.specularB = a_sm.specularB;
			fresh.specularPower = a_sm.specularPower;
			fresh.specularStrength = a_sm.specularStrength;
			fresh.envMapScale = a_sm.envMapScale;
			fresh.alpha = a_sm.alpha;
			fresh.enabled = true;
			s_edited.parts.push_back(std::move(fresh));
			return s_edited.parts.back();
		};
		auto applyPresetToInfo = [&](const Runtime::SubMeshInfo& a_sm, const Runtime::SubMeshOverride& a_props) {
			auto& dst = createPartForInfo(a_sm);
			const auto keepIdx = dst.shapeIndex;
			const auto keepName = dst.shapeName;
			dst = a_props;
			dst.shapeIndex = keepIdx;
			dst.shapeName = keepName;
			dst.overrideSpecular = (a_sm.shaderKind == "Lighting") ? a_props.overrideSpecular : false;
			dst.overrideEnvMap = a_sm.hasEnvMap ? a_props.overrideEnvMap : false;
			dst.enabled = true;
			s_edited.enabled = true;
			changed = true;
		};

		const auto  presets = lib->GetMaterialPresets();
		const float bodyH = std::max(170.0f, ImGui::GetContentRegionAvail().y - 4.0f);

		if (ImGui::BeginTabBar("##matSubTabs")) {
			if (ImGui::BeginTabItem(Tr("Parts of the model##mtEdTab"))) {
				ImGui::BeginChild("##mtEdScroll", ImVec2(0.0f, bodyH - ImGui::GetFrameHeightWithSpacing()));
				ImGui::TextColored(kMuted, "%s", Tr("A model is made of parts (shapes). Pick one, then change how it looks."));
				ImGui::SameLine();
				if (ImGui::SmallButton(Tr("Look again##matScan2"))) {
					Queue([]() { Session()->RefreshSubMeshes(); });
				}
				static int s_lastHoverPart = -1;
				int        hoveredPart = -1;
				const float smTblH = std::min(130.0f, 30.0f + 22.0f * static_cast<float>(a_snap.subMeshes.size()));
				if (ImGui::BeginTable("##subMeshTbl", 3, kListFlags, ImVec2(0.0f, smTblH))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Part"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn(Tr("Texture"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn(Tr("Changes"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(a_snap.subMeshes.size()); ++i) {
						const auto& sm = a_snap.subMeshes[i];
						const auto* ov = findPartByShape(sm.index);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (i == s_selShapeIdx) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}  #{}##sm", sm.name, sm.index).c_str(), i == s_selShapeIdx, ImGuiSelectableFlags_SpanAllColumns)) {
							s_selShapeIdx = i;
							// Clicking a row blinks that part too (hover only fires once per row).
							Queue([refID = r.refFormID, idx = sm.index]() {
								Runtime::MaterialOverrideEngine::GetSingleton()->FlashSubMesh(refID, static_cast<std::uint32_t>(idx));
							});
						}
						if (ImGui::IsItemHovered()) {
							hoveredPart = static_cast<int>(sm.index);
						}
						Widgets::Tooltip(TrF("Shader: {}\nTexture: {}", sm.shaderKind, sm.diffuseTex).c_str());
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", ExtractFileName(sm.diffuseTex).c_str());
						ImGui::TableNextColumn();
						ImGui::TextColored(ov ? kAccent : kMuted, "%s", ov ? SummarizeMaterialFlags(*ov).c_str() : (sm.isCulled ? Tr("hidden") : "-"));
						ImGui::PopID();
					}
					ImGui::EndTable();
				}

				// Hovering a row blinks that part on the model once, so it is clear what the row is.
				if (hoveredPart != s_lastHoverPart) {
					s_lastHoverPart = hoveredPart;
					if (hoveredPart >= 0) {
						Queue([refID = r.refFormID, idx = static_cast<std::uint32_t>(hoveredPart)]() {
							Runtime::MaterialOverrideEngine::GetSingleton()->FlashSubMesh(refID, idx);
						});
					}
				}
				ImGui::TextColored(kMuted, "%s", Tr("Point at or click a row: that part blinks on the object."));

				Runtime::SubMeshOverride* curOv = findPartByShape(info.index);
				Runtime::SubMeshOverride  view = curOv ? *curOv : Runtime::SubMeshOverride{};
				if (!curOv) {
					view.hidden = info.isCulled;
				}

				Widgets::SectionTitle(TrF("Part \"{}\"", info.name).c_str());
				bool hide = view.hidden;
				if (ImGui::Checkbox(Tr("Hide##mtP"), &hide)) {
					createPartForInfo(info).hidden = hide;
					changed = true;
				}
				Widgets::Tooltip(Tr("Make this part invisible (e.g. remove a cloth or a candle from a model)."));
				ImGui::SameLine(0.0f, 14.0f);
				bool glow = view.overrideEmissive;
				if (ImGui::Checkbox(Tr("Glow##mtP"), &glow)) {
					auto& p = createPartForInfo(info);
					p.overrideEmissive = glow;
					if (glow && p.emissiveR == 0.0f && p.emissiveG == 0.0f && p.emissiveB == 0.0f) {
						p.emissiveR = 1.0f;
						p.emissiveG = 0.78f;
						p.emissiveB = 0.40f;
						p.emissiveMult = std::max(1.5f, p.emissiveMult);
					}
					changed = true;
				}
				Widgets::Tooltip(Tr("The part shines by itself, even in the dark."));
				if (info.shaderKind == "Lighting") {
					ImGui::SameLine(0.0f, 14.0f);
					bool spec = view.overrideSpecular;
					if (ImGui::Checkbox(Tr("Shine##mtP"), &spec)) {
						createPartForInfo(info).overrideSpecular = spec;
						changed = true;
					}
					Widgets::Tooltip(Tr("Glossy highlights (wet, polished, metal)."));
					if (info.hasEnvMap) {
						ImGui::SameLine(0.0f, 14.0f);
						bool env = view.overrideEnvMap;
						if (ImGui::Checkbox(Tr("Reflection##mtP"), &env)) {
							createPartForInfo(info).overrideEnvMap = env;
							changed = true;
						}
						Widgets::Tooltip(Tr("Strength of the mirror-like reflection this part already has."));
					}
				}
				bool alpha = view.overrideAlpha;
				if (ImGui::Checkbox(Tr("Transparency##mtP"), &alpha)) {
					createPartForInfo(info).overrideAlpha = alpha;
					changed = true;
				}
				ImGui::SameLine(0.0f, 14.0f);
				bool noSnow = view.disableSnow;
				if (ImGui::Checkbox(Tr("No snow##mtP"), &noSnow)) {
					createPartForInfo(info).disableSnow = noSnow;
					changed = true;
				}
				Widgets::Tooltip(Tr("Remove the snow layer that the game puts on top of this part."));
				ImGui::SameLine(0.0f, 14.0f);
				bool twoSided = view.forceTwoSided;
				if (ImGui::Checkbox(Tr("Two-sided##mtP"), &twoSided)) {
					createPartForInfo(info).forceTwoSided = twoSided;
					changed = true;
				}
				Widgets::Tooltip(Tr("Draw the back side too (fixes leaves or cloth that vanish when seen from behind)."));

				if (curOv = findPartByShape(info.index); curOv) {
					if (curOv->overrideEmissive) {
						float ec[3]{ curOv->emissiveR, curOv->emissiveG, curOv->emissiveB };
						if (ImGui::ColorEdit3(Tr("Glow color##matEC"), ec)) {
							curOv->emissiveR = ec[0];
							curOv->emissiveG = ec[1];
							curOv->emissiveB = ec[2];
							changed = true;
						}
						changed |= ImGui::SliderFloat(Tr("Glow strength##matEM"), &curOv->emissiveMult, 0.0f, 15.0f, "%.2f");
					}
					if (curOv->overrideSpecular && info.shaderKind == "Lighting") {
						float sc[3]{ curOv->specularR, curOv->specularG, curOv->specularB };
						if (ImGui::ColorEdit3(Tr("Shine color##matSC"), sc)) {
							curOv->specularR = sc[0];
							curOv->specularG = sc[1];
							curOv->specularB = sc[2];
							changed = true;
						}
						changed |= ImGui::SliderFloat(Tr("Sharpness##matGl"), &curOv->specularPower, 1.0f, 200.0f, "%.1f");
						Widgets::Tooltip(Tr("Small values: broad soft shine. Large values: small sharp highlight."));
						changed |= ImGui::SliderFloat(Tr("Shine strength##matSS"), &curOv->specularStrength, 0.0f, 8.0f, "%.2f");
					}
					if (curOv->overrideEnvMap && info.hasEnvMap) {
						changed |= ImGui::SliderFloat(Tr("Reflection strength##matEv"), &curOv->envMapScale, 0.0f, 6.0f, "%.2f");
					}
					if (curOv->overrideAlpha) {
						changed |= ImGui::SliderFloat(Tr("Opacity##matAl"), &curOv->alpha, 0.05f, 1.0f, "%.2f");
					}

					ImGui::Spacing();
					if (ImGui::SmallButton(Tr("Reset this part##mtRstP"))) {
						std::erase_if(s_edited.parts, [&](const auto& p) { return p.shapeIndex == static_cast<std::int32_t>(info.index); });
						changed = true;
					}
					Widgets::Tooltip(Tr("Remove all changes of this part."));
					ImGui::SameLine();
					ImGui::SetNextItemWidth(170.0f);
					ImGui::InputTextWithHint("##mtPrName", Tr("preset name"), s_presetName, sizeof(s_presetName));
					ImGui::SameLine();
					ImGui::BeginDisabled(s_presetName[0] == '\0');
					if (ImGui::SmallButton(Tr("Save as preset##mtPrDo"))) {
						std::string msg;
						if (auto* p = findPartByShape(info.index); p) {
							const bool ok = lib->AddMaterialPreset({ s_presetName, "Custom", *p, false }, msg);
							LibResult(ok, ok ? TrF("Preset saved: {}", s_presetName) : msg);
						}
						s_presetName[0] = '\0';
					}
					ImGui::EndDisabled();
				}
				ImGui::EndChild();
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(TrF("Presets ({})###mtLibTab", presets.size()).c_str())) {
				ImGui::TextColored(kMuted, "%s", TrF("Click a preset to apply it to the part \"{}\". \"All parts\" applies it to the whole model.", info.name).c_str());
				if (auto* selOv = findPartByShape(info.index); selOv) {
					ImGui::SetNextItemWidth(200.0f);
					ImGui::InputTextWithHint("##mtPrName2", Tr("preset name"), s_presetName, sizeof(s_presetName));
					ImGui::SameLine();
					ImGui::BeginDisabled(s_presetName[0] == '\0');
					if (ImGui::SmallButton(TrF("Save part \"{}\" as preset##mtPrDo2", info.name).c_str())) {
						std::string msg;
						const bool  ok = lib->AddMaterialPreset({ s_presetName, "Custom", *selOv, false }, msg);
						LibResult(ok, ok ? TrF("Preset saved: {}", s_presetName) : msg);
						if (ok) s_presetName[0] = '\0';
					}
					ImGui::EndDisabled();
				} else {
					ImGui::TextColored(kMuted, "%s", Tr("To save a new preset, change the part on the \"Parts of the model\" tab first."));
				}
				if (ImGui::BeginTable("##mtPrTbl", 4, kListFlags, ImVec2(0.0f, bodyH - 2.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Preset"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn(Tr("Group"), ImGuiTableColumnFlags_WidthFixed, 64.0f);
					ImGui::TableSetupColumn(Tr("Does"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 100.0f);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
						const auto& mp = presets[i];
						ImGui::PushID(i);
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}##mtPrRow", mp.name).c_str(), false,
								ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							applyPresetToInfo(info, mp.props);
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(mp.builtin ? kMuted : kGood, "%s", mp.builtin ? mp.category.c_str() : Tr("mine"));
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", SummarizeMaterialFlags(mp.props).c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton(Tr("All parts"))) {
							for (const auto& sm : a_snap.subMeshes) applyPresetToInfo(sm, mp.props);
						}
						if (!mp.builtin) {
							ImGui::SameLine(0.0f, 3.0f);
							if (ImGui::SmallButton("x")) {
								Widgets::Confirm(Tr("Delete preset?"), TrF("\"{}\" is removed from your presets.", mp.name), Tr("Delete"),
									[name = mp.name]() {
										std::string msg;
										LibResult(Assets::EffectLibrary::GetSingleton()->RemoveMaterialPreset(name, msg), msg);
									});
							}
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(TrF("Changed parts ({})###mtApplied", s_edited.parts.size()).c_str())) {
				PruneEmptyMaterialParts(s_edited);
				DrawAppliedHeader("mt", Tr("Changed parts"), s_edited.parts.size(), a_snap.hasSavedMatForTarget, [&]() {
					s_edited.parts.clear();
					s_suppress = 4;
					Queue([]() { Session()->RemoveActiveMaterial(); });
				});
				if (!s_edited.parts.empty() && ImGui::BeginTable("##matAppTbl", 4, kListFlags, ImVec2(0.0f, bodyH - 3.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupColumn("##on", ImGuiTableColumnFlags_WidthFixed, 26.0f);
					ImGui::TableSetupColumn(Tr("Part"), ImGuiTableColumnFlags_WidthStretch, 0.9f);
					ImGui::TableSetupColumn(Tr("Changes"), ImGuiTableColumnFlags_WidthStretch, 1.15f);
					ImGui::TableSetupColumn("##del", ImGuiTableColumnFlags_WidthFixed, 26.0f);
					for (int i = 0; i < static_cast<int>(s_edited.parts.size()); ++i) {
						auto& p = s_edited.parts[i];
						ImGui::PushID(700 + i);
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						changed |= ImGui::Checkbox("##mtEn", &p.enabled);
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}##mtAppRow", p.shapeName.empty() ? std::format("#{}", p.shapeIndex) : p.shapeName).c_str(), false,
								ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							for (int si = 0; si < static_cast<int>(a_snap.subMeshes.size()); ++si) {
								if (static_cast<std::int32_t>(a_snap.subMeshes[si].index) == p.shapeIndex) s_selShapeIdx = si;
							}
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", SummarizeMaterialFlags(p).c_str());
						ImGui::TableNextColumn();
						const bool removed = RemoveRowButton(s_edited.parts.size() <= 1 && a_snap.hasSavedMatForTarget, [&, i]() {
							if (s_edited.parts.size() <= 1) {
								s_edited.parts.clear();
								s_suppress = 4;
								Queue([]() { Session()->RemoveActiveMaterial(); });
							} else {
								s_edited.parts.erase(s_edited.parts.begin() + i);
								s_suppress = 4;
								s_edited.enabled = true;
								Queue([copy = s_edited]() { Session()->PreviewMaterial(copy); });
							}
						});
						ImGui::PopID();
						if (removed) break;
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		if (changed) {
			PruneEmptyMaterialParts(s_edited);
			s_suppress = 4;
			if (s_edited.parts.empty()) {
				Queue([]() { Session()->RemoveActiveMaterial(); });
			} else {
				s_edited.enabled = true;
				Queue([copy = s_edited]() { Session()->PreviewMaterial(copy); });
			}
		}
	}
}
