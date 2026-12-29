#include "UI/EffectsCommon.h"

namespace Krypton::UI::EffectsTabs
{
	using namespace Detail;

	namespace
	{
		// Shared by the Material and Textures sections: both edit one material rule.
		struct MaterialEditState
		{
			RE::FormID            lastRefID{ 0 };
			bool                  lastDirty{ false };
			Runtime::MaterialRule edited{};
			int                   selShapeIdx{ 0 };
			int                   suppress{ 0 };
			char                  presetName[64]{};
			int                   lastHoverPart{ -1 };
		};
		MaterialEditState g_mat;

		Runtime::SubMeshOverride* FindPart(std::uint32_t a_shapeIdx)
		{
			for (auto& p : g_mat.edited.parts) {
				if (p.shapeIndex == static_cast<std::int32_t>(a_shapeIdx)) return &p;
			}
			return nullptr;
		}

		Runtime::SubMeshOverride& CreatePart(const Runtime::SubMeshInfo& a_sm)
		{
			if (auto* ex = FindPart(a_sm.index); ex) return *ex;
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
			g_mat.edited.parts.push_back(std::move(fresh));
			return g_mat.edited.parts.back();
		}

		// Sync with the session, scope / save bar. Returns true when the scope changed.
		bool BeginMaterialEdit(const Preview::SessionSnapshot& a_snap)
		{
			const auto& r = a_snap.report;
			SyncEditedState(r.refFormID, a_snap.outerEdits, a_snap.matDirty, a_snap.activeMaterial, g_mat.lastRefID, g_mat.lastDirty, g_mat.edited, g_mat.suppress);
			const bool changed = DrawTabTopBar("mat", g_mat.edited.scope, !r.currentModelPath.empty(), r.refFormID, a_snap.matDirty, a_snap.hasSavedMatForTarget,
				a_snap.matActive, a_snap.activeMaterial.scope, a_snap.activeMaterial.key, "Krypton_Materials.json",
				[]() { Queue([]() { Session()->RevertActiveMaterial(); }); });
			if (a_snap.subMeshes.empty()) {
				ImGui::TextColored(kMuted, "%s", Tr("No editable parts were found on this model."));
				ImGui::SameLine();
				if (ImGui::SmallButton(Tr("Look again##matScan"))) {
					Queue([]() { Session()->RefreshSubMeshes(); });
				}
				return changed;
			}
			g_mat.selShapeIdx = std::clamp(g_mat.selShapeIdx, 0, static_cast<int>(a_snap.subMeshes.size()) - 1);
			return changed;
		}

		void CommitMaterialEdit(bool a_changed)
		{
			if (!a_changed) {
				return;
			}
			PruneEmptyMaterialParts(g_mat.edited);
			g_mat.suppress = 4;
			if (g_mat.edited.parts.empty()) {
				Queue([]() { Session()->RemoveActiveMaterial(); });
			} else {
				g_mat.edited.enabled = true;
				Queue([copy = g_mat.edited]() { Session()->PreviewMaterial(copy); });
			}
		}

		// Part list: click selects (and blinks) a part, pointing at a row blinks it once.
		void DrawPartTable(const Preview::SessionSnapshot& a_snap)
		{
			const auto& r = a_snap.report;
			auto&       s_selShapeIdx = g_mat.selShapeIdx;
			auto&       s_lastHoverPart = g_mat.lastHoverPart;
			auto        findPartByShape = [](std::uint32_t a_shapeIdx) { return FindPart(a_shapeIdx); };
			ImGui::TextColored(kMuted, "%s", Tr("A model is made of parts (shapes). Pick one, then change how it looks."));
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Look again##matScan2"))) {
				Queue([]() { Session()->RefreshSubMeshes(); });
			}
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
		}
	}

	// =============================================================================================
	// Material
	// =============================================================================================
	void DrawMaterialsTab(const Preview::SessionSnapshot& a_snap)
	{
		const auto& r = a_snap.report;
		auto*       lib = Assets::EffectLibrary::GetSingleton();
		auto&       s_edited = g_mat.edited;
		auto&       s_selShapeIdx = g_mat.selShapeIdx;
		auto&       s_suppress = g_mat.suppress;
		auto&       s_presetName = g_mat.presetName;

		bool changed = BeginMaterialEdit(a_snap);
		if (a_snap.subMeshes.empty()) {
			return;
		}
		const auto& info = a_snap.subMeshes[s_selShapeIdx];
		auto        findPartByShape = [](std::uint32_t a_shapeIdx) { return FindPart(a_shapeIdx); };
		auto        createPartForInfo = [](const Runtime::SubMeshInfo& a_sm) -> Runtime::SubMeshOverride& { return CreatePart(a_sm); };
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
				DrawPartTable(a_snap);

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
				bool uvOn = view.overrideUV;
				if (ImGui::Checkbox(Tr("Texture position (UV)##mtP"), &uvOn)) {
					createPartForInfo(info).overrideUV = uvOn;
					changed = true;
				}
				Widgets::Tooltip(Tr("Shift, stretch or scroll the textures on this part (moving water, lava, conveyor belts, banners)."));
				{
					Runtime::EffectCondition cond = view.condition;
					ImGui::SameLine(0.0f, 14.0f);
					ImGui::TextColored(kMuted, "%s", Tr("Active:"));
					ImGui::SameLine();
					if (DrawConditionSelector("mtCond", cond, 130.0f)) {
						createPartForInfo(info).condition = cond;
						changed = true;
					}
					Widgets::Tooltip(Tr("When this part's changes are shown. Outside that time / place the part looks as in the model."));
				}

				if (curOv = findPartByShape(info.index); curOv) {
					if (curOv->overrideEmissive) {
						float ec[3]{ curOv->emissiveR, curOv->emissiveG, curOv->emissiveB };
						if (ImGui::ColorEdit3(Tr("Glow color##matEC"), ec)) {
							curOv->emissiveR = ec[0];
							curOv->emissiveG = ec[1];
							curOv->emissiveB = ec[2];
							changed = true;
						}
						Widgets::Tooltip(Tr("Double-click or Ctrl+click a number to type it."));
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
						Widgets::Tooltip(Tr("Double-click or Ctrl+click a number to type it."));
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
					if (curOv->overrideUV) {
						float off[2]{ curOv->uvOffsetU, curOv->uvOffsetV };
						float scl[2]{ curOv->uvScaleU, curOv->uvScaleV };
						float scr[2]{ curOv->uvScrollU, curOv->uvScrollV };
						if (ImGui::DragFloat2(Tr("Shift (U, V)##matUvO"), off, 0.005f, -4.0f, 4.0f, "%.3f")) {
							curOv->uvOffsetU = off[0];
							curOv->uvOffsetV = off[1];
							changed = true;
						}
						if (ImGui::DragFloat2(Tr("Repeat (U, V)##matUvS"), scl, 0.01f, 0.05f, 32.0f, "%.2f")) {
							curOv->uvScaleU = scl[0];
							curOv->uvScaleV = scl[1];
							changed = true;
						}
						Widgets::Tooltip(Tr("How many times the texture fits on the part: 2 = twice as small, 0.5 = twice as big."));
						if (ImGui::DragFloat2(Tr("Scroll per second (U, V)##matUvR"), scr, 0.005f, -4.0f, 4.0f, "%.3f")) {
							curOv->uvScrollU = scr[0];
							curOv->uvScrollV = scr[1];
							changed = true;
						}
						Widgets::Tooltip(Tr("Moves the texture continuously (0 = still). Small values like 0.05 look like flowing water."));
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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ Tr("All parts"), "x" }));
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
						ImGui::SameLine(0.0f, 3.0f);
						if (ImGui::SmallButton("x")) {
							Widgets::Confirm(Tr("Delete preset?"),
								mp.builtin ? TrF("\"{}\" comes with Krypton: it is hidden from the list (it can be brought back).", mp.name) :
								             TrF("\"{}\" is removed from your presets.", mp.name),
								Tr("Delete"), [name = mp.name]() {
									std::string msg;
									LibResult(Assets::EffectLibrary::GetSingleton()->RemoveMaterialPreset(name, msg), msg);
								});
						}
						Widgets::Tooltip(mp.builtin ? Tr("Hide this built-in preset.") : Tr("Delete this preset."));
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				RestoreBuiltinsButton("mat");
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

		CommitMaterialEdit(changed);
	}

	// =============================================================================================
	// Textures (same material rule as the Material section: saved, scoped and undone together)
	// =============================================================================================
	void DrawTexturesTab(const Preview::SessionSnapshot& a_snap)
	{
		bool changed = BeginMaterialEdit(a_snap);
		if (a_snap.subMeshes.empty()) {
			return;
		}
		const auto& info = a_snap.subMeshes[g_mat.selShapeIdx];
		auto        findPartByShape = [](std::uint32_t a_shapeIdx) { return FindPart(a_shapeIdx); };
		auto        createPartForInfo = [](const Runtime::SubMeshInfo& a_sm) -> Runtime::SubMeshOverride& { return CreatePart(a_sm); };

		ImGui::BeginChild("##texScroll", ImVec2(0.0f, 0.0f));
		DrawPartTable(a_snap);
		Widgets::SectionTitle(TrF("Part \"{}\"", info.name).c_str());
		if (info.shaderKind != "Lighting") {
			ImGui::TextColored(kMuted, "%s", Tr("This part uses an effect shader: its textures cannot be replaced here."));
		}
		if (info.shaderKind == "Lighting") {
			static int  s_texSlot = 0;
			static char s_texManual[260]{};
			bool        openPick = false;
			bool        openTxst = false;
			Widgets::SectionTitle(Tr("Textures"));
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(kMuted, "%s", Tr("Replace the images this part uses. Distant (LOD) models keep theirs."));
			if (info.pbr) {
				ImGui::TextColored(kWarn, "%s", Tr("This part uses PBR textures (Community Shaders): their slots work differently, so they cannot be replaced here."));
			} else if (info.maybeComplex) {
				ImGui::TextColored(kWarn, "%s", Tr("This part has a reflection map with a mask: it may use ENB Complex Material. Replacing Reflection or Reflection mask can change its look a lot."));
			}
			ImGui::PopTextWrapPos();
			ImGui::BeginDisabled(info.pbr);
			if (ImGui::BeginTable("##texSlots", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
				ImGui::TableSetupColumn("##slot", ImGuiTableColumnFlags_WidthFixed, 120.0f);
				ImGui::TableSetupColumn("##file", ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ Tr("Choose...##tex"), "x" }));
				for (std::size_t t = 0; t < Runtime::kTextureSlots; ++t) {
					const auto*        ovNow = findPartByShape(info.index);
					const std::string& cur = info.textures[t];
					const std::string  repl = ovNow ? ovNow->textures[t] : std::string{};
					const bool         used = !cur.empty() || !repl.empty();
					ImGui::PushID(static_cast<int>(t));
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextColored(used ? kAccent : kMuted, "%s", Widgets::TextureSlotName(t));
					ImGui::TableNextColumn();
					const bool cube = t == Runtime::TexSlot::kCube;
					if (!repl.empty()) {
						ImGui::TextColored(kGood, "%s", ExtractFileName(repl).c_str());
						Widgets::TexturePreviewTooltip(repl, TrF("Replaced: {}\nModel's own: {}", repl, cur.empty() ? std::string("-") : cur), cube);
					} else if (!cur.empty()) {
						ImGui::TextColored(kMuted, "%s", ExtractFileName(cur).c_str());
						Widgets::TexturePreviewTooltip(cur, cur, cube);
					} else {
						ImGui::TextColored(kMuted, "%s", Tr("not used by this part"));
						Widgets::Tooltip(Tr("The model does not use this slot. With \"Adjust the shader\" on, a texture in Glow, Height "
									"or Reflection switches the shader to use it (plain materials only); other slots may have no effect."));
					}
					ImGui::TableNextColumn();
					if (ImGui::SmallButton(Tr("Choose...##tex"))) {
						s_texSlot = static_cast<int>(t);
						std::snprintf(s_texManual, sizeof(s_texManual), "%s", (!repl.empty() ? repl : cur).c_str());
						openPick = true;
					}
					if (!repl.empty()) {
						ImGui::SameLine(0.0f, 3.0f);
						if (ImGui::SmallButton("x##texRst")) {
							createPartForInfo(info).textures[t].clear();
							changed = true;
						}
						Widgets::Tooltip(Tr("Use the model's own texture again."));
					}
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
			if (ImGui::SmallButton(Tr("Texture set from the game...##txst"))) {
				openTxst = true;
			}
			Widgets::Tooltip(Tr("Copy all images of a texture set (TXST) from Skyrim or a mod onto this part."));
			ImGui::SameLine(0.0f, 14.0f);
			{
				const auto* ovNow = findPartByShape(info.index);
				bool        link = ovNow ? ovNow->linkShader : true;
				if (ImGui::Checkbox(Tr("Adjust the shader##texLink"), &link)) {
					createPartForInfo(info).linkShader = link;
					changed = true;
				}
				Widgets::Tooltip(Tr("When a texture goes into a slot the model did not use (Glow, Height, Reflection), switch the "
									"part's shader so it uses it: glow map, parallax or environment map. Only for plain materials. "
									"Off: only the image is replaced."));
			}
			ImGui::EndDisabled();

			// Pickers are ordinary windows (popups always auto-size to their content: the browser
			// stretched them off screen). Movable, resizable, kept inside the screen.
			static bool s_pickOpen = false;
			static bool s_txstOpen = false;
			const auto  preparePicker = [](bool a_justOpened) {
				const ImGuiViewport* vp = ImGui::GetMainViewport();
				ImGui::SetNextWindowSize(ImVec2(std::min(860.0f, vp->WorkSize.x * 0.6f), std::min(620.0f, vp->WorkSize.y * 0.7f)), ImGuiCond_FirstUseEver);
				ImGui::SetNextWindowSizeConstraints(ImVec2(460.0f, 320.0f), ImVec2(vp->WorkSize.x - 40.0f, vp->WorkSize.y - 40.0f));
				if (a_justOpened) {
					ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
					ImGui::SetNextWindowFocus();
				}
			};

			// Texture browser for one slot.
			if (openPick) {
				s_pickOpen = true;
			}
			bool       pickVisible = false;
			const bool pickBegun = s_pickOpen;
			if (pickBegun) {
				preparePicker(openPick);
				pickVisible = ImGui::Begin(TrF("Choose a texture###texPickWin").c_str(), &s_pickOpen, ImGuiWindowFlags_NoCollapse);
			}
			if (pickBegun && pickVisible) {
				ImGui::TextColored(kAccent, "%s", TrF("Texture for \"{}\": {}", info.name, Widgets::TextureSlotName(static_cast<std::size_t>(s_texSlot))).c_str());
				ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 80.0f);
				const bool enter = ImGui::InputTextWithHint("##texPath", Tr("textures\\path\\file.dds"), s_texManual, sizeof(s_texManual),
					ImGuiInputTextFlags_EnterReturnsTrue);
				ImGui::SameLine();
				if ((ImGui::SmallButton(Tr("Use##texPath")) || enter) && s_texManual[0] != '\0') {
					createPartForInfo(info).textures[s_texSlot] = FormUtils::Trim(s_texManual);
					changed = true;
					s_pickOpen = false;
				}
				AssetBrowser::Callbacks cb;
				cb.preview = [&](const std::string& a_rel) {
					createPartForInfo(info).textures[s_texSlot] = "textures\\" + a_rel;
					changed = true;
					s_pickOpen = false;
				};
				cb.isPreviewing = [&](const std::string& a_rel) {
					const auto* p = findPartByShape(info.index);
					return p && FormUtils::IEquals(p->textures[s_texSlot], "textures\\" + a_rel);
				};
				AssetBrowser::DrawBrowser(AssetBrowser::Kind::Textures, "texBrowser", ImGui::GetContentRegionAvail().y - 4.0f, cb);
			}
			if (pickBegun) {
				ImGui::End();
			}

			// Texture sets (TXST) from the loaded plugins.
			if (openTxst) {
				s_txstOpen = true;
			}
			bool       txstVisible = false;
			const bool txstBegun = s_txstOpen;
			if (txstBegun) {
				preparePicker(openTxst);
				txstVisible = ImGui::Begin(TrF("Texture sets from the game###txstPickWin").c_str(), &s_txstOpen, ImGuiWindowFlags_NoCollapse);
			}
			if (txstBegun && txstVisible) {
				struct TxstRow
				{
					RE::FormID  id;
					std::string label;  // lower-case search text
					std::string shown;
				};
				static std::vector<TxstRow> s_rows;
				static char                 s_find[96]{};
				if (s_rows.empty()) {
					if (auto* dh = RE::TESDataHandler::GetSingleton(); dh) {
						for (auto* ts : dh->GetFormArray<RE::BGSTextureSet>()) {
							if (!ts) continue;
							const char* diff = ts->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse);
							TxstRow     row{ ts->GetFormID(), {}, {} };
							row.shown = std::format("{}  |  {}", FormUtils::FormatBosFormSpec(ts), diff ? diff : "");
							row.label = row.shown;
							std::ranges::transform(row.label, row.label.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
							s_rows.push_back(std::move(row));
						}
					}
				}
				ImGui::TextColored(kAccent, "%s", TrF("Texture sets in your load order: {}", s_rows.size()).c_str());
				Widgets::SearchBox("##txstFind", s_find, sizeof(s_find), Tr("Search by plugin or texture path (e.g. whiterun stone)"), ImGui::GetContentRegionAvail().x);
				const auto        query = Widgets::ParseQuery(s_find);
				std::vector<int>  hits;
				for (int i = 0; i < static_cast<int>(s_rows.size()); ++i) {
					if (query.Empty() || Widgets::MatchScore(s_rows[i].label, query) >= 0) hits.push_back(i);
				}
				if (ImGui::BeginChild("##txstList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
					ImGuiListClipper clip;
					clip.Begin(static_cast<int>(hits.size()));
					while (clip.Step()) {
						for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r) {
							const auto& row = s_rows[hits[r]];
							ImGui::PushID(hits[r]);
							if (ImGui::Selectable(row.shown.c_str())) {
								if (auto* ts = RE::TESForm::LookupByID<RE::BGSTextureSet>(row.id); ts) {
									auto& p = createPartForInfo(info);
									for (std::size_t t = 0; t < Runtime::kTextureSlots; ++t) {
										const char* path = ts->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(t));
										p.textures[t] = path ? path : "";
									}
									changed = true;
								}
								s_txstOpen = false;
							}
							if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
								if (auto* ts = RE::TESForm::LookupByID<RE::BGSTextureSet>(row.id); ts) {
									std::array<std::string, 8> slots;
									for (std::size_t t = 0; t < slots.size(); ++t) {
										const char* path = ts->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(t));
										slots[t] = path ? path : "";
									}
									Widgets::TextureSetPreviewTooltip(slots, FormUtils::FormatBosFormSpec(ts));
								}
							}
							ImGui::PopID();
						}
					}
				}
				ImGui::EndChild();
			}
			if (txstBegun) {
				ImGui::End();
			}
		}

		ImGui::EndChild();
		CommitMaterialEdit(changed);
	}
}
