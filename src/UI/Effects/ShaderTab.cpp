#include "UI/EffectsCommon.h"

namespace Krypton::UI::EffectsTabs
{
	using namespace Detail;

	// =============================================================================================
	// Shader
	// =============================================================================================
	void DrawShadersTab(const Preview::SessionSnapshot& a_snap)
	{
		const auto&                      r = a_snap.report;
		auto*                            lib = Assets::EffectLibrary::GetSingleton();
		static RE::FormID                s_lastRefID = 0;
		static bool                      s_lastDirty = false;
		static Runtime::EffectShaderRule s_edited{};
		static int                       s_suppress = 0;

		SyncEditedState(r.refFormID, a_snap.outerEdits, a_snap.shaderDirty, a_snap.activeShaders, s_lastRefID, s_lastDirty, s_edited, s_suppress);

		bool changed = DrawTabTopBar("shd", s_edited.scope, !r.currentModelPath.empty(), r.refFormID, a_snap.shaderDirty,
			a_snap.hasSavedShaderForTarget, a_snap.shaderActive, a_snap.activeShaders.scope, a_snap.activeShaders.key, "Krypton_Shaders.json",
			[]() { Queue([]() { Session()->RevertActiveShaders(); }); });

		auto attachShader = [&](std::string_view a_spec, std::string_view a_name, RE::FormID a_id) {
			const auto normSpec = Runtime::NormalizeSpecKey(a_spec);
			if (std::ranges::any_of(s_edited.shaders, [&](const auto& e) { return e.shaderSpec == normSpec; })) {
				Widgets::Notify(Tr("This shader is already on the object."));
				return;
			}
			StopAuditions();
			Runtime::EffectShaderEntry entry;
			entry.shaderSpec = normSpec;
			entry.shaderName = a_name.empty() ? entry.shaderSpec : std::string(a_name);
			entry.shaderFormID = a_id;
			entry.enabled = true;
			s_edited.shaders.push_back(std::move(entry));
			s_edited.enabled = true;
			changed = true;
		};
		auto audition = [](RE::FormID a_id) { Queue([a_id]() { Session()->ShowShaderAudition(a_id); }); };
		const bool auditioning = a_snap.auditionShaderID != 0;

		// On the object
		const bool hasSaved = a_snap.hasSavedShaderForTarget;
		DrawAppliedHeader("sh", Tr("On this object"), s_edited.shaders.size(), hasSaved, [&]() {
			s_edited.shaders.clear();
			s_suppress = 4;
			Queue([]() { Session()->RemoveActiveShaders(); });
		});
		if (s_edited.shaders.empty()) {
			ImGui::TextColored(kMuted, "%s", Tr("No shaders yet: pick one below (click to try, \"Add\" to keep)."));
		} else if (ImGui::BeginTable("##shAppTbl", 4, kListFlags, ImVec2(0.0f, std::min(110.0f, 28.0f + 26.0f * static_cast<float>(s_edited.shaders.size()))))) {
			ImGui::TableSetupColumn("##on", ImGuiTableColumnFlags_WidthFixed, 26.0f);
			ImGui::TableSetupColumn(Tr("Shader"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn(Tr("Active"), ImGuiTableColumnFlags_WidthFixed, 160.0f);
			ImGui::TableSetupColumn("##del", ImGuiTableColumnFlags_WidthFixed, 26.0f);
			for (int i = 0; i < static_cast<int>(s_edited.shaders.size()); ++i) {
				auto& sh = s_edited.shaders[i];
				ImGui::PushID(600 + i);
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				if (ImGui::Checkbox("##shEn", &sh.enabled)) s_edited.enabled = changed = true;
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(sh.shaderName.c_str());
				Widgets::Tooltip(sh.shaderSpec.c_str());
				ImGui::SameLine();
				if (const bool inLib = lib->ContainsShader(sh.shaderSpec); LibraryStar(inLib)) {
					std::string msg;
					const bool  ok = inLib ? lib->RemoveShaderFavorite(sh.shaderSpec, msg) :
					                         lib->AddShaderFavorite({ sh.shaderName, sh.shaderSpec, sh.shaderName, "", "Collected", sh.shaderFormID }, msg);
					LibResult(ok, msg);
				}
				ImGui::TableNextColumn();
				changed |= DrawConditionSelector("shC", sh.condition, 150.0f);
				ImGui::TableNextColumn();
				const bool removed = RemoveRowButton(s_edited.shaders.size() <= 1 && hasSaved, [&, i]() {
					if (s_edited.shaders.size() <= 1) {
						s_edited.shaders.clear();
						s_suppress = 4;
						Queue([]() { Session()->RemoveActiveShaders(); });
					} else {
						s_edited.shaders.erase(s_edited.shaders.begin() + i);
						s_suppress = 4;
						Queue([copy = s_edited]() { Session()->PreviewShaders(copy); });
					}
				});
				ImGui::PopID();
				if (removed) break;
			}
			ImGui::EndTable();
		}

		ImGui::Separator();
		const auto  favs = lib->GetShaderFavorites();
		const float pickerH = std::max(150.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - 6.0f);

		if (ImGui::BeginTabBar("##shaderPickerTabs")) {
			if (ImGui::BeginTabItem(Tr("All shaders##sh"))) {
				static FormListState         s_st;
				static constexpr const char* kCats[] = { "*", "Fire", "Frost", "Shock", "Magic", "Ghost", "Dark", "Other" };
				const char*                  catLabels[] = { Tr("all"), Tr("fire"), Tr("frost"), Tr("shock"), Tr("magic"), Tr("ghost"), Tr("dark"), Tr("other") };
				const auto&                  catalog = Runtime::EffectShaderEngine::GetSingleton()->GetCatalog();
				DrawFormListToolbar(s_st, Tr("Search shaders: words in any order, -word excludes"), kCats, catLabels);
				StopPreviewButton(auditioning, "shStop");
				FilterCatalog(s_st, catalog, [](const auto&) { return true; }, "");
				ImGui::TextColored(kMuted, "%s", TrF("{} of {} shaders. Click a row to see it on the object.", s_st.rows.size(), catalog.size()).c_str());
				if (ImGui::BeginTable("##shCatTbl", 5, kListFlags, ImVec2(0.0f, pickerH - 4.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn("##col", ImGuiTableColumnFlags_WidthFixed, 18.0f);
					ImGui::TableSetupColumn(Tr("Shader"), ImGuiTableColumnFlags_WidthStretch, 1.1f);
					ImGui::TableSetupColumn(Tr("Group"), ImGuiTableColumnFlags_WidthFixed, 60.0f);
					ImGui::TableSetupColumn(Tr("Plugin"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ Tr("Add"), "+ " }));
					ImGui::TableHeadersRow();
					ImGuiListClipper clip;
					clip.Begin(static_cast<int>(s_st.rows.size()));
					while (clip.Step()) {
						for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
							const auto& e = catalog[s_st.rows[row]];
							const bool  previewing = (a_snap.auditionShaderID == e.formID && e.formID != 0);
							ImGui::PushID(s_st.rows[row]);
							ImGui::TableNextRow();
							if (previewing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
							ImGui::TableNextColumn();
							ImGui::ColorButton("##sc", ImVec4(e.r, e.g, e.b, 1.0f), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(12, 12));
							ImGui::TableNextColumn();
							if (ImGui::Selectable(std::format("{}##shRow", e.editorID).c_str(), previewing,
									ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
								audition(e.formID);
							}
							Widgets::Tooltip(TrF("Click to preview on the object\n{}\nSurface fill: {}  Particles: {}", e.formSpec,
								e.hasFill ? Tr("yes") : Tr("no"), e.hasParticles ? Tr("yes") : Tr("no")).c_str());
							PreviewMark(previewing);
							ImGui::TableNextColumn();
							ImGui::TextColored(kMuted, "%s", e.category.c_str());
							ImGui::TableNextColumn();
							ImGui::TextColored(kMuted, "%s", e.plugin.c_str());
							ImGui::TableNextColumn();
							if (ImGui::SmallButton(Tr("Add"))) attachShader(e.formSpec, e.editorID, e.formID);
							ImGui::SameLine(0.0f, 3.0f);
							const bool inLib = lib->ContainsShader(e.formSpec);
							if (LibraryStar(inLib)) {
								std::string msg;
								const bool ok = inLib ? lib->RemoveShaderFavorite(e.formSpec, msg) : lib->AddShaderFavorite({ e.editorID, e.formSpec, e.editorID, e.plugin, e.category, e.formID }, msg);
								LibResult(ok, msg);
							}
							ImGui::PopID();
						}
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(TrF("My library ({})###shLibTab", favs.size()).c_str())) {
				StopPreviewButton(auditioning, "shStopL");
				if (favs.empty()) {
					ImGui::TextColored(kMuted, "%s", Tr("Empty. Press \"+\" next to a shader to keep it here."));
				}
				if (!favs.empty() && ImGui::BeginTable("##shFavTbl", 4, kListFlags, ImVec2(0.0f, pickerH - 2.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Shader"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn(Tr("Group"), ImGuiTableColumnFlags_WidthFixed, 70.0f);
					ImGui::TableSetupColumn(Tr("Plugin"), ImGuiTableColumnFlags_WidthFixed, 110.0f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ Tr("Add"), "+ " }));
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(favs.size()); ++i) {
						const auto&      f = favs[i];
						const RE::FormID sid = f.formID;
						const bool       previewing = (sid != 0 && a_snap.auditionShaderID == sid);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (previewing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}##shFRow", f.name).c_str(), previewing,
								ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							audition(sid);
						}
						PreviewMark(previewing);
						ImGui::TableNextColumn();
						ImGui::TextColored(kGood, "%s", f.category.c_str());
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", f.plugin.c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton(Tr("Add"))) attachShader(f.formSpec, f.name, sid);
						ImGui::SameLine(0.0f, 3.0f);
						if (ImGui::SmallButton("x")) {
							std::string msg;
							LibResult(lib->RemoveShaderFavorite(f.formSpec, msg), msg);
						}
						Widgets::Tooltip(Tr("Remove from your library"));
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(Tr("Nearby##sh"))) {
				if (ImGui::SmallButton(Tr("Find shaders around me##shSc"))) {
					Queue([]() { Session()->RefreshActiveShadersScan(); });
				}
				Widgets::Tooltip(Tr("Lists the effect shaders that are playing on objects around you right now."));
				StopPreviewButton(auditioning, "shStopN");
				ImGui::SameLine();
				ImGui::TextColored(kMuted, "%s", TrF("{} found", a_snap.activeShaderHits.size()).c_str());
				if (ImGui::BeginTable("##shActTbl", 4, kListFlags, ImVec2(0.0f, pickerH - 2.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Distance"), ImGuiTableColumnFlags_WidthFixed, 64.0f);
					ImGui::TableSetupColumn(Tr("On object"), ImGuiTableColumnFlags_WidthStretch, 0.85f);
					ImGui::TableSetupColumn(Tr("Shader"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ Tr("Add"), "+ " }));
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(a_snap.activeShaderHits.size()); ++i) {
						const auto& h = a_snap.activeShaderHits[i];
						const bool  previewing = (h.shaderFormID != 0 && a_snap.auditionShaderID == h.shaderFormID);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (previewing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%.0f", h.distance);
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(h.targetName.c_str());
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{} [{}]##shARow", h.editorID, h.plugin).c_str(), previewing,
								ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							audition(h.shaderFormID);
						}
						PreviewMark(previewing);
						ImGui::TableNextColumn();
						if (ImGui::SmallButton(Tr("Add"))) attachShader(h.formSpec, h.editorID, h.shaderFormID);
						ImGui::SameLine(0.0f, 3.0f);
						const bool inLib = lib->ContainsShader(h.formSpec);
						if (LibraryStar(inLib)) {
							std::string msg;
							const bool ok = inLib ? lib->RemoveShaderFavorite(h.formSpec, msg) : lib->AddShaderFavorite({ h.editorID, h.formSpec, h.editorID, h.plugin, "Collected", h.shaderFormID }, msg);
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
			Queue([copy = s_edited]() { Session()->PreviewShaders(copy); });
		}
	}
}
