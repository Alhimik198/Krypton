#include "UI/EffectsCommon.h"

namespace Krypton::UI::EffectsTabs
{
	using namespace Detail;

	// =============================================================================================
	// VFX
	// =============================================================================================
	void DrawVfxTab(const Preview::SessionSnapshot& a_snap)
	{
		const auto& r = a_snap.report;
		auto*       lib = Assets::EffectLibrary::GetSingleton();

		static RE::FormID       s_lastRefID = 0;
		static bool             s_lastDirty = false;
		static Runtime::VfxRule s_edited{};
		static int              s_selIdx = 0;
		static int              s_suppress = 0;

		SyncEditedState(r.refFormID, a_snap.outerEdits, a_snap.vfxDirty, a_snap.activeVfx, s_lastRefID, s_lastDirty, s_edited, s_suppress);

		bool changed = DrawTabTopBar("vfx", s_edited.scope, !r.currentModelPath.empty(), r.refFormID, a_snap.vfxDirty, a_snap.hasSavedVfxForTarget,
			a_snap.vfxActive, a_snap.activeVfx.scope, a_snap.activeVfx.key, "Krypton_Vfx.json",
			[]() { Queue([]() { Session()->RevertActiveVfx(); }); });

		auto attachNif = [&](std::string_view a_name, std::string_view a_nifPath) {
			Runtime::VfxAttachment att;
			att.name = a_name.empty() ? ExtractFileName(a_nifPath) : std::string(a_name);
			att.nifPath = Runtime::NormalizeModelKey(a_nifPath);
			att.offsetZ = 15.0f;
			att.scale = 1.0f;
			att.enabled = true;
			StopAuditions();
			s_edited.attachments.push_back(std::move(att));
			s_selIdx = static_cast<int>(s_edited.attachments.size()) - 1;
			s_edited.enabled = true;
			changed = true;
			Widgets::Notify(TrF("Added: {} (unsaved)", s_edited.attachments.back().name));
		};
		auto audition = [](const std::string& a_nif) { Queue([a_nif]() { Session()->ShowVfxAudition(a_nif); }); };
		auto isPreviewing = [&](const std::string& a_nif) { return a_snap.auditionVfxNif == Runtime::NormalizeModelKey(a_nif); };
		auto toggleLib = [lib](const std::string& a_nif, const std::string& a_name, const std::string& a_source, const char* a_cat) {
			std::string msg;
			const bool  ok = lib->ContainsVfx(a_nif) ? lib->RemoveVfxItem(a_nif, msg) : lib->AddVfxItem({ a_name, a_cat, a_nif, a_source, false }, msg);
			LibResult(ok, msg);
		};

		// Attached list on top: it is what the user is editing.
		const bool hasSaved = a_snap.hasSavedVfxForTarget;
		DrawAppliedHeader("vx", Tr("On this object"), s_edited.attachments.size(), hasSaved, [&]() {
			s_edited.attachments.clear();
			s_suppress = 4;
			Queue([]() { Session()->RemoveActiveVfx(); });
		});
		if (s_edited.attachments.empty()) {
			ImGui::TextColored(kMuted, "%s", Tr("No effects yet: pick one below (click to try, \"Attach\" to add)."));
		} else {
			s_selIdx = std::clamp(s_selIdx, 0, static_cast<int>(s_edited.attachments.size()) - 1);
			const float listH = std::min(110.0f, 28.0f + 24.0f * static_cast<float>(s_edited.attachments.size()));
			if (ImGui::BeginTable("##vxAppTbl", 4, kListFlags, ImVec2(0.0f, listH))) {
				ImGui::TableSetupColumn("##on", ImGuiTableColumnFlags_WidthFixed, 26.0f);
				ImGui::TableSetupColumn(Tr("Effect"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableSetupColumn(Tr("Placement"), ImGuiTableColumnFlags_WidthStretch, 0.7f);
				ImGui::TableSetupColumn("##del", ImGuiTableColumnFlags_WidthFixed, 26.0f);
				for (int i = 0; i < static_cast<int>(s_edited.attachments.size()); ++i) {
					auto& att = s_edited.attachments[i];
					ImGui::PushID(400 + i);
					ImGui::TableNextRow();
					if (i == s_selIdx) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
					ImGui::TableNextColumn();
					if (ImGui::Checkbox("##vxEn", &att.enabled)) s_edited.enabled = changed = true;
					Widgets::Tooltip(Tr("Switch this effect on / off"));
					ImGui::TableNextColumn();
					if (ImGui::Selectable(std::format("{}##vxAppRow", att.name).c_str(), i == s_selIdx,
							ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
						s_selIdx = i;
					}
					Widgets::Tooltip(TrF("{}\nClick to edit its placement below.", att.nifPath).c_str());
					ImGui::TableNextColumn();
					if (Runtime::VfxAttachEngine::GetSingleton()->HasLoadFailed(att.nifPath)) {
						ImGui::TextColored(kBad, "%s", Tr("file missing"));
						Widgets::Tooltip(TrF("meshes\\{}\nThis file is not in your build (a plugin points at a missing mesh), so nothing is shown.", att.nifPath).c_str());
					} else {
						ImGui::TextColored(kMuted, "%s", att.attachNode.empty() ?
							TrF("height {:.0f}, size x{:.2f}", att.offsetZ, att.scale).c_str() :
							TrF("on {}, size x{:.2f}", att.attachNode, att.scale).c_str());
					}
					ImGui::SameLine();
					if (LibraryStar(lib->ContainsVfx(att.nifPath))) toggleLib(att.nifPath, att.name, "", "Collected");
					ImGui::TableNextColumn();
					const bool removed = RemoveRowButton(s_edited.attachments.size() <= 1 && hasSaved, [&, i]() {
						if (s_edited.attachments.size() <= 1) {
							s_edited.attachments.clear();
							s_suppress = 4;
							Queue([]() { Session()->RemoveActiveVfx(); });
						} else {
							s_edited.attachments.erase(s_edited.attachments.begin() + i);
							s_selIdx = std::max(0, s_selIdx - (i <= s_selIdx ? 1 : 0));
							s_suppress = 4;
							Queue([copy = s_edited]() { Session()->PreviewVfx(copy); });
						}
					});
					ImGui::PopID();
					if (removed) break;
				}
				ImGui::EndTable();
			}
			if (!s_edited.attachments.empty()) {
				s_selIdx = std::clamp(s_selIdx, 0, static_cast<int>(s_edited.attachments.size()) - 1);
				auto& curAtt = s_edited.attachments[s_selIdx];
				if (ImGui::CollapsingHeader(TrF("Placement of \"{}\"###vxEditHdr", curAtt.name).c_str())) {
					char nameBuf[96]{};
					std::snprintf(nameBuf, sizeof(nameBuf), "%s", curAtt.name.c_str());
					ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
					if (ImGui::InputText(Tr("Name##vxName"), nameBuf, sizeof(nameBuf)) && nameBuf[0] != '\0') {
						curAtt.name = nameBuf;
						changed = true;
					}
					ImGui::SameLine();
					if (ImGui::SmallButton(Tr("Duplicate##vxDup"))) {
						auto copy = curAtt;
						copy.name += Tr(" (copy)");
						s_edited.attachments.insert(s_edited.attachments.begin() + s_selIdx + 1, std::move(copy));
						++s_selIdx;
						changed = true;
					}
					Widgets::Tooltip(Tr("Add a second copy of this effect, e.g. to place it on the other side."));
					ImGui::SameLine();
					if (ImGui::SmallButton(Tr("Reset##vxReset"))) {
						auto& a = s_edited.attachments[s_selIdx];
						a.offsetX = a.offsetY = 0.0f;
						a.offsetZ = 15.0f;
						a.rotX = a.rotY = a.rotZ = 0.0f;
						a.scale = 1.0f;
						changed = true;
					}
					Widgets::Tooltip(Tr("Back to the default placement: 15 units above the object's origin, no rotation, size x1."));
					auto& curAtt2 = s_edited.attachments[s_selIdx];  // re-fetched: Duplicate may reallocate

					// Attach point: a named node of the object's model (candle wick, chimney, torch head...).
					{
						const auto& nodes = a_snap.vfxAttachNodes;
						const bool  known = curAtt2.attachNode.empty() ||
						                   std::ranges::find(nodes, curAtt2.attachNode) != nodes.end();
						const std::string preview = curAtt2.attachNode.empty() ? std::string(Tr("Object origin")) :
						                            known ? curAtt2.attachNode :
						                                    TrF("{} (not in this model)", curAtt2.attachNode);
						ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
						if (ImGui::BeginCombo(Tr("Attach to##vxNode"), preview.c_str(), ImGuiComboFlags_HeightLarge)) {
							if (ImGui::Selectable(Tr("Object origin"), curAtt2.attachNode.empty())) {
								curAtt2.attachNode.clear();
								changed = true;
							}
							for (const auto& n : nodes) {
								if (ImGui::Selectable(n.c_str(), curAtt2.attachNode == n)) {
									curAtt2.attachNode = n;
									changed = true;
								}
							}
							ImGui::EndCombo();
						}
						Widgets::Tooltip(Tr("Node of the object's model the effect follows. Offset, rotation and size are then\nmeasured from that node. If the model no longer has it, the object origin is used."));
						ImGui::SameLine();
						if (ImGui::SmallButton(Tr("Refresh##vxNodes"))) {
							Queue([]() { Session()->RefreshSubMeshes(); });
						}
						Widgets::Tooltip(Tr("Read the model's nodes again (after the model was swapped)."));
					}
					float off[3]{ curAtt2.offsetX, curAtt2.offsetY, curAtt2.offsetZ };
					if (ImGui::DragFloat3(Tr("Offset X Y Z##vxOff"), off, 0.5f, -4096.0f, 4096.0f, "%.1f")) {
						curAtt2.offsetX = off[0];
						curAtt2.offsetY = off[1];
						curAtt2.offsetZ = off[2];
						changed = true;
					}
					float rot[3]{ curAtt2.rotX, curAtt2.rotY, curAtt2.rotZ };
					if (ImGui::SliderFloat3(Tr("Rotation X Y Z##vxRot"), rot, -180.0f, 180.0f, "%.0f°")) {
						curAtt2.rotX = rot[0];
						curAtt2.rotY = rot[1];
						curAtt2.rotZ = rot[2];
						changed = true;
					}
					changed |= ImGui::SliderFloat(Tr("Size##vxSc"), &curAtt2.scale, 0.02f, 25.0f, "%.2fx", ImGuiSliderFlags_Logarithmic);
					Widgets::Tooltip(Tr("Ctrl+click any field to type an exact value."));
					ImGui::TextColored(kMuted, "%s", Tr("Active:"));
					ImGui::SameLine();
					changed |= DrawConditionSelector("vxCond", curAtt2.condition);

					// Color of the effect's own shaders.
					ImGui::SeparatorText(Tr("Color"));
					float tint[3]{ curAtt2.tintR, curAtt2.tintG, curAtt2.tintB };
					if (ImGui::ColorEdit3(Tr("Tint##vxTint"), tint, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR)) {
						curAtt2.tintR = std::clamp(tint[0], 0.0f, 4.0f);
						curAtt2.tintG = std::clamp(tint[1], 0.0f, 4.0f);
						curAtt2.tintB = std::clamp(tint[2], 0.0f, 4.0f);
						changed = true;
					}
					Widgets::Tooltip((std::string(Tr("Double-click or Ctrl+click a number to type it.")) + "\n" + Tr("Multiplies the effect's own color. White keeps it as it is.\nWorks on effect shaders (fire, glow, particles) and on the glow of regular meshes.")).c_str());
					changed |= ImGui::SliderFloat(Tr("Brightness##vxBr"), &curAtt2.brightness, 0.0f, 20.0f, "%.2fx", ImGuiSliderFlags_Logarithmic);
					changed |= ImGui::SliderFloat(Tr("Opacity##vxAl"), &curAtt2.alpha, 0.0f, 1.0f, "%.2f");
					Widgets::Tooltip(Tr("Effect shaders only; regular meshes stay opaque."));
					if (curAtt2.HasColorChange()) {
						if (ImGui::SmallButton(Tr("Original color##vxColRst"))) {
							curAtt2.tintR = curAtt2.tintG = curAtt2.tintB = 1.0f;
							curAtt2.brightness = curAtt2.alpha = 1.0f;
							changed = true;
						}
					}
				}
			}
		}

		ImGui::Separator();
		const auto  items = lib->GetVfxItems();
		const float pickerH = std::max(160.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - 6.0f);

		if (ImGui::BeginTabBar("##vfxPickerTabs")) {
			if (ImGui::BeginTabItem(Tr("All meshes##vxBrowse"))) {
				StopPreviewButton(!a_snap.auditionVfxNif.empty(), "vxStopB");
				AssetBrowser::Callbacks cb;
				cb.preview = audition;
				cb.attach = [&](const std::string& a_rel, const std::string& a_name) { attachNif(a_name, a_rel); };
				cb.inLibrary = [lib](const std::string& a_rel) { return lib->ContainsVfx(a_rel); };
				cb.toggleLibrary = [&](const std::string& a_rel, const std::string& a_name, const std::string& a_src) {
					toggleLib(a_rel, a_name, a_src, "Collected");
				};
				cb.isPreviewing = isPreviewing;
				AssetBrowser::DrawMeshBrowser("vfx", pickerH - ImGui::GetFrameHeightWithSpacing(), cb);
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(TrF("My library ({})###vxLibTab", items.size()).c_str())) {
				static char libFilter[96]{};
				Widgets::SearchBox("##vxLibFilt", libFilter, sizeof(libFilter), Tr("Filter your library..."),
					ImGui::GetContentRegionAvail().x - (a_snap.auditionVfxNif.empty() ? 0.0f : 130.0f));
				StopPreviewButton(!a_snap.auditionVfxNif.empty(), "vxStopL");
				const auto query = Widgets::ParseQuery(libFilter);
				if (ImGui::BeginTable("##vxLibTbl", 4, kListFlags, ImVec2(0.0f, pickerH - 2.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Group"), ImGuiTableColumnFlags_WidthFixed, 84.0f);
					ImGui::TableSetupColumn(Tr("Name"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn(Tr("From"), ImGuiTableColumnFlags_WidthFixed, 90.0f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ Tr("Attach"), "+ " }));
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(items.size()); ++i) {
						const auto& it = items[i];
						if (!query.Empty() && Widgets::MatchScore(FormUtils::ToLower(it.name + " " + it.category + " " + it.nifPath), query) < 0) continue;
						const bool previewing = isPreviewing(it.nifPath);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (previewing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}##vxLRow", it.category).c_str(), previewing,
								ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							audition(it.nifPath);
						}
						Widgets::Tooltip(TrF("Click to preview on the object\n{}", it.nifPath).c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(it.name.c_str());
						PreviewMark(previewing);
						ImGui::TableNextColumn();
						ImGui::TextColored(it.builtin ? kMuted : kGood, "%s", it.sourceMod.c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton(Tr("Attach"))) attachNif(it.name, it.nifPath);
						ImGui::SameLine(0.0f, 3.0f);
						if (ImGui::SmallButton("x")) {
							std::string msg;
							LibResult(lib->RemoveVfxItem(it.nifPath, msg), msg);
						}
						Widgets::Tooltip(it.builtin ? Tr("Comes with Krypton: hide it from the list (it can be brought back).") :
						                              Tr("Remove from your library"));
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				RestoreBuiltinsButton("vfx");
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(Tr("Game effects##vxForms"))) {
				static char                              s_query[96]{ "fire" };
				static std::vector<Assets::VfxSearchHit> s_results;
				static std::string                       s_last;
				if (s_last != s_query) {
					s_last = s_query;
					s_results = Assets::EffectLibrary::SearchGameVfxNifs(s_query, 400);
				}
				Widgets::SearchBox("##vxNifQ", s_query, sizeof(s_query), Tr("Search art objects and effect meshes (e.g. flame, mist, glow)"),
					ImGui::GetContentRegionAvail().x - (a_snap.auditionVfxNif.empty() ? 0.0f : 130.0f));
				StopPreviewButton(!a_snap.auditionVfxNif.empty(), "vxStopS");
				ImGui::TextColored(kMuted, "%s", TrF("{} found. Art objects from plugins and meshes from archives.", s_results.size()).c_str());
				if (ImGui::BeginTable("##vxFindTbl", 3, kListFlags, ImVec2(0.0f, pickerH - 3.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Effect"), ImGuiTableColumnFlags_WidthStretch, 1.3f);
					ImGui::TableSetupColumn(Tr("From"), ImGuiTableColumnFlags_WidthStretch, 0.7f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ Tr("Attach"), "+ " }));
					ImGui::TableHeadersRow();
					ImGuiListClipper clip;
					clip.Begin(static_cast<int>(s_results.size()));
					while (clip.Step()) {
						for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
							const auto& hit = s_results[i];
							const bool  previewing = isPreviewing(hit.nifPath);
							ImGui::PushID(i);
							ImGui::TableNextRow();
							if (previewing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
							ImGui::TableNextColumn();
							if (ImGui::Selectable(std::format("{}##vxFRow", hit.nifPath).c_str(), previewing,
									ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
								audition(hit.nifPath);
							}
							PreviewMark(previewing);
							ImGui::TableNextColumn();
							ImGui::TextColored(kMuted, "%s", hit.source.c_str());
							ImGui::TableNextColumn();
							if (ImGui::SmallButton(Tr("Attach"))) attachNif(hit.displayName, hit.nifPath);
							ImGui::SameLine(0.0f, 3.0f);
							if (LibraryStar(lib->ContainsVfx(hit.nifPath))) toggleLib(hit.nifPath, hit.displayName, hit.source, "Collected");
							ImGui::PopID();
						}
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(Tr("Nearby##vxScan"))) {
				if (ImGui::SmallButton(Tr("Find effects around me##vxSc"))) {
					Queue([]() { Session()->RefreshNearbyFx(); });
				}
				Widgets::Tooltip(Tr("Lists the effect meshes used by this object and by objects around you."));
				StopPreviewButton(!a_snap.auditionVfxNif.empty(), "vxStopN");
				ImGui::SameLine();
				ImGui::TextColored(kMuted, "%s", TrF("on the object: {}, around: {}", a_snap.targetFxHits.size(), a_snap.nearbyFxHits.size()).c_str());
				if (ImGui::BeginTable("##vxScanTbl", 4, kListFlags, ImVec2(0.0f, pickerH - 2.0f * ImGui::GetFrameHeightWithSpacing()))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn(Tr("Distance"), ImGuiTableColumnFlags_WidthFixed, 64.0f);
					ImGui::TableSetupColumn(Tr("Object / plugin"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("FX", ImGuiTableColumnFlags_WidthFixed, 28.0f);
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, Widgets::ButtonsWidth({ Tr("Attach"), "+ " }));
					ImGui::TableHeadersRow();
					auto drawScanRow = [&](const Assets::NearbyFxHit& a_hit, int a_uid, bool a_isTarget) {
						const bool previewing = isPreviewing(a_hit.nifPath);
						ImGui::PushID(a_uid);
						ImGui::TableNextRow();
						if (previewing) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}##vxSRow", a_isTarget ? Tr("this") : std::format("{:.0f}", a_hit.distance)).c_str(),
								previewing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							audition(a_hit.nifPath);
						}
						Widgets::Tooltip(TrF("Click to preview on the object\n{}", a_hit.nifPath).c_str());
						ImGui::TableNextColumn();
						ImGui::Text("%s [%s]", a_hit.displayName.c_str(), a_hit.sourcePlugin.c_str());
						PreviewMark(previewing);
						ImGui::TableNextColumn();
						ImGui::TextColored(a_hit.hasParticlesOrEffect ? kGood : kMuted, "%s", a_hit.hasParticlesOrEffect ? "FX" : "-");
						Widgets::Tooltip(a_hit.hasParticlesOrEffect ? Tr("Has particles or effect shaders.") : Tr("Plain model without particles."));
						ImGui::TableNextColumn();
						if (ImGui::SmallButton(Tr("Attach"))) attachNif(a_hit.displayName, a_hit.nifPath);
						ImGui::SameLine(0.0f, 3.0f);
						if (LibraryStar(lib->ContainsVfx(a_hit.nifPath))) {
							toggleLib(a_hit.nifPath, a_hit.displayName, a_hit.sourcePlugin, a_hit.hasParticlesOrEffect ? "Mod FX" : "Mod 3D");
						}
						ImGui::PopID();
					};
					int rowId = 0;
					for (const auto& t : a_snap.targetFxHits) drawScanRow(t, 1000 + rowId++, true);
					for (const auto& n : a_snap.nearbyFxHits) drawScanRow(n, 2000 + rowId++, false);
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		if (changed) {
			s_suppress = 4;
			Queue([copy = s_edited]() { Session()->PreviewVfx(copy); });
		}
	}
}
