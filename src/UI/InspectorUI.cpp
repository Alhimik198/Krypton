#include "UI/InspectorUI.h"
#include "Core/MainTask.h"
#include "Assets/BsaIndex.h"
#include "Assets/MeshVariantResolver.h"
#include "BOS/BOSConfigParser.h"
#include "MO2/ModIndex.h"
#include "Override/OverrideGenerator.h"
#include "Preview/PreviewSession.h"
#include "Runtime/BookmarkManager.h"
#include "Runtime/EffectShaderEngine.h"
#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"
#include "Runtime/ModelSwapEngine.h"
#include "Runtime/SoundAttachEngine.h"
#include "Runtime/TransformOverrideEngine.h"
#include "Runtime/VfxAttachEngine.h"
#include "UI/EffectsTabsUI.h"
#include "UI/HotkeyManager.h"
#include "UI/ObjectOverviewTab.h"
#include "UI/OverlayRenderer.h"
#include "UI/Theme.h"
#include "UI/TransformGizmo.h"
#include "Utils/FormUtils.h"

namespace Krypton::UI
{
	namespace
	{
		using Theme::kAccent;
		using Theme::kBad;
		using Theme::kBsaTint;
		using Theme::kFormTint;
		using Theme::kGood;
		using Theme::kMeshTint;
		using Theme::kMuted;
		using Theme::kWarn;

		void Queue(std::function<void()> a_fn, std::source_location a_loc = std::source_location::current())
		{
			Core::QueueMainTask(std::move(a_fn), a_loc);
		}

		void CopyButton(const char* a_id, const std::string& a_value)
		{
			if (a_value.empty()) {
				return;
			}
			ImGui::SameLine(0.0f, 6.0f);
			if (ImGui::SmallButton(a_id)) {
				ImGui::SetClipboardText(a_value.c_str());
			}
		}

		bool IsErrorStatus(std::string_view a_status)
		{
			const auto lowered = FormUtils::ToLower(a_status);
			return lowered.find("error") != std::string::npos ||
				   lowered.find("fail") != std::string::npos ||
				   lowered.find("cannot") != std::string::npos ||
				   lowered.find("refused") != std::string::npos ||
				   lowered.find("no object") != std::string::npos;
		}

		bool IsSuccessStatus(std::string_view a_status)
		{
			const auto lowered = FormUtils::ToLower(a_status);
			return lowered.starts_with("saved") || lowered.starts_with("reverted") ||
				   lowered.starts_with("restored") || lowered.starts_with("deleted") ||
				   lowered.starts_with("removed");
		}

		void DrawStatusLine(std::string_view a_status, const std::string& a_toggleKey)
		{
			ImGui::Separator();
			if (!a_status.empty()) {
				const ImVec4 col = IsErrorStatus(a_status) ? kBad : (IsSuccessStatus(a_status) ? kGood : kMuted);
				ImGui::TextColored(col, "%.*s", static_cast<int>(a_status.size()), a_status.data());
			} else {
				ImGui::TextColored(kMuted, "Click any object in the scene to inspect. Close: %s or [X].", a_toggleKey.c_str());
			}
		}

		void DrawIdleView(const Preview::SessionSnapshot& a_snap, const std::string& a_toggleKey, std::size_t a_backupCount)
		{
			ImGui::Spacing();
			ImGui::TextColored(kAccent, "Click any object in the 3D scene to inspect it.");
			ImGui::TextWrapped("Left-click anywhere outside this window to select and inspect a reference immediately.");
			ImGui::TextColored(kMuted, "Mouse wheel over the scene cycles overlapping hits. Press %s to close.", a_toggleKey.c_str());

			ImGui::Spacing();
			ImGui::Separator();

			const auto* bos = BOS::BOSConfigParser::GetSingleton();
			const auto* mo2 = MO2::ModIndex::GetSingleton();
			const auto* bsa = Assets::BsaIndex::GetSingleton();
			const auto* lights = Runtime::EnbLightEngine::GetSingleton();
			const auto* bm = Runtime::BookmarkManager::GetSingleton();
			ImGui::TextWrapped("BOS: %zu INIs (%zu rules)  |  MO2: %zu enabled mods  |  BSA: %zu archives (%zu NIFs)",
				bos->GetIniCount(), bos->GetRuleCount(), mo2->GetEnabledModCount(),
				bsa->GetArchiveCount(), bsa->GetIndexedNifCount());
			ImGui::TextColored(kMuted, "Saved Lights: %zu  |  Bookmarks: %zu  |  Backups: %zu",
				lights->GetPersistentCount(), bm->GetBookmarkCount(), a_backupCount);
			if (ImGui::SmallButton("Reload Indexes")) {
				Queue([]() {
					auto* s = Preview::PreviewSession::GetSingleton();
					s->ReloadBosInis();
					s->ReloadModIndex();
				});
			}

			if (a_snap.canUndoDelete) {
				ImGui::SameLine();
				if (ImGui::SmallButton("Undo Delete")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->UndoLastDelete(); });
				}
				if (ImGui::IsItemHovered() && !a_snap.lastDeletedLabel.empty()) {
					ImGui::SetTooltip("Restore deleted ref: %s", a_snap.lastDeletedLabel.c_str());
				}
			}

			if (bm->HasReturnLocation()) {
				ImGui::SameLine();
				Theme::PushActiveButtonStyle();
				if (ImGui::SmallButton("Return##idleRet")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->TeleportBack(); });
				}
				Theme::PopActiveButtonStyle();
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Return to pre-teleport location: %s", bm->GetReturnLocationLabel().c_str());
				}
			}
		}

		void DrawTargetHeader(const Preview::SessionSnapshot& a_snap)
		{
			const auto& r = a_snap.report;
			const bool  anyDirty =
				a_snap.isDirty || a_snap.meshDirty || a_snap.transDirty ||
				a_snap.lightDirty || a_snap.vfxDirty || a_snap.matDirty ||
				a_snap.shaderDirty || a_snap.soundDirty;

			// Row 1: Display name + type + dirty flag + optional overlapping hit switcher
			ImGui::TextColored(kAccent, "%s", r.objectDisplayName.c_str());
			ImGui::SameLine(0.0f, 6.0f);
			ImGui::TextColored(kMuted, "(%s)", r.refFormType.c_str());
			if (anyDirty) {
				ImGui::SameLine(0.0f, 6.0f);
				ImGui::TextColored(kWarn, "[UNSAVED]");
			}

			if (a_snap.rayHitCount > 1) {
				const std::string hitTag = std::format("Hit {}/{}", a_snap.rayHitIndex + 1, a_snap.rayHitCount);
				const float       needW = ImGui::CalcTextSize(hitTag.c_str()).x + 68.0f;
				const float       rightX = ImGui::GetWindowContentRegionMax().x - needW;
				if (rightX > ImGui::GetCursorPosX()) {
					ImGui::SameLine(rightX);
				} else {
					ImGui::SameLine();
				}
				if (ImGui::SmallButton("<##hit")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->CycleRayHit(-1); });
				}
				ImGui::SameLine(0.0f, 4.0f);
				ImGui::TextColored(kMuted, "%s", hitTag.c_str());
				ImGui::SameLine(0.0f, 4.0f);
				if (ImGui::SmallButton(">##hit")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->CycleRayHit(1); });
				}
			}

			// Row 2: Ref & Base form IDs with Copy buttons
			const auto refLabel = r.refBosSpec.empty() ? FormUtils::FormatHexFormID(r.refFormID) : r.refBosSpec;
			ImGui::Text("Ref: %s", refLabel.c_str());
			CopyButton("Copy##ref", refLabel);

			const auto baseLabel = r.currentBaseEditorID.empty() ? r.currentBaseSpec : r.currentBaseEditorID;
			ImGui::Text("Base: %s  (%s)", baseLabel.c_str(), r.currentBasePlugin.c_str());
			CopyButton("Copy##base", r.currentBaseSpec);

			// Row 3: BOS status badge + NIF path
			if (r.isBosSwapped) {
				ImGui::TextColored(kGood, "BOS: SWAPPED [%s]", BOS::CertaintyToString(r.swapCertainty));
				if (r.appliedRule) {
					ImGui::SameLine(0.0f, 6.0f);
					ImGui::TextColored(kMuted, "(%s:%d)", r.appliedRule->sourceIni.c_str(), r.appliedRule->lineNumber);
				}
			} else if (!r.matchingRules.empty()) {
				ImGui::TextColored(kWarn, "BOS: matching rules [%s]", BOS::CertaintyToString(r.swapCertainty));
			} else {
				ImGui::TextColored(kMuted, "BOS: vanilla / not swapped");
			}

			if (!r.currentModelPath.empty()) {
				ImGui::TextColored(kMuted, "NIF: %s", r.currentModelPath.c_str());
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("%s", r.currentModelPath.c_str());
				}
				CopyButton("Copy##nif", r.currentModelPath);
			}

			if (!r.safetyWarning.empty()) {
				ImGui::TextColored(r.isSafeToSwap ? kWarn : kBad, "Warning: %s", r.safetyWarning.c_str());
			}
		}

		void DrawActionBar(const Preview::SessionSnapshot& a_snap)
		{
			const int dirtyCount =
				((a_snap.isDirty || a_snap.meshDirty) ? 1 : 0) +
				(a_snap.transDirty ? 1 : 0) +
				(a_snap.lightDirty ? 1 : 0) +
				(a_snap.vfxDirty ? 1 : 0) +
				(a_snap.matDirty ? 1 : 0) +
				(a_snap.shaderDirty ? 1 : 0) +
				(a_snap.soundDirty ? 1 : 0);
			const bool anyDirty = dirtyCount > 0;
			const bool anyAudition =
				!a_snap.auditionVfxNif.empty() || a_snap.auditionShaderID != 0 ||
				a_snap.auditionSoundID != 0 || !a_snap.auditionLightPreset.empty();
			const bool safe = a_snap.report.isSafeToSwap;
			const bool canDelete = safe && a_snap.report.refFormID != 0 && a_snap.report.refFormID != 0x14;
			const auto* bm = Runtime::BookmarkManager::GetSingleton();

			ImGui::Separator();

			// Unified Save All (single Save button for the whole object)
			ImGui::BeginDisabled(!anyDirty);
			if (anyDirty) {
				Theme::PushActiveButtonStyle();
			}
			const std::string saveLbl = anyDirty ?
											std::format("Save ({})##globalSave", dirtyCount) :
											std::string("Save##globalSave");
			if (ImGui::Button(saveLbl.c_str(), ImVec2(92.0f, 0.0f))) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->SaveAllDirty(); });
			}
			if (anyDirty) {
				Theme::PopActiveButtonStyle();
			}
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("Save all unsaved changes across Variants, Transform, Light, VFX, Material, Shader, and Sound.");
			}
			ImGui::EndDisabled();

			ImGui::SameLine();
			ImGui::BeginDisabled(!anyDirty);
			if (ImGui::Button("Revert All##globalRev", ImVec2(86.0f, 0.0f))) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->RevertAllDirty(); });
			}
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("Discard all unsaved live previews on this object.");
			}
			ImGui::EndDisabled();

			if (anyAudition) {
				ImGui::SameLine();
				Theme::PushActiveButtonStyle();
				if (ImGui::Button("Stop Preview##globalStopAud")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->StopAllAuditions(); });
				}
				Theme::PopActiveButtonStyle();
			}

			ImGui::SameLine();
			ImGui::BeginDisabled(!canDelete);
			ImGui::PushStyleColor(ImGuiCol_Button, Theme::kBtnDanger);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::kBtnDangerHover);
			if (ImGui::Button("Delete##globalDel", ImVec2(70.0f, 0.0f))) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->DeleteTarget(); });
			}
			ImGui::PopStyleColor(2);
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("Disable in world and save [Transforms] posA(x,y,-30000.0),flags(0x00000800) to zz_Krypton_SWAP.ini");
			}

			if (a_snap.canUndoDelete) {
				if (ImGui::GetContentRegionAvail().x > 96.0f) {
					ImGui::SameLine();
				}
				if (ImGui::Button("Undo Delete##globalUndoDel")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->UndoLastDelete(); });
				}
				if (ImGui::IsItemHovered() && !a_snap.lastDeletedLabel.empty()) {
					ImGui::SetTooltip("Restore last deleted ref: %s", a_snap.lastDeletedLabel.c_str());
				}
			}

			if (bm->HasReturnLocation()) {
				if (ImGui::GetContentRegionAvail().x > 76.0f) {
					ImGui::SameLine();
				}
				Theme::PushActiveButtonStyle();
				if (ImGui::Button("Return##globalRet")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->TeleportBack(); });
				}
				Theme::PopActiveButtonStyle();
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Return to pre-teleport location: %s", bm->GetReturnLocationLabel().c_str());
				}
			}
		}

		void DrawVariantsTab(const Preview::SessionSnapshot& a_snap, char* a_condBuf, std::size_t a_condBufSize)
		{
			auto*       session = Preview::PreviewSession::GetSingleton();
			const auto& unified = a_snap.unified;
			const int   formCount = static_cast<int>(a_snap.report.allCandidates.size());
			const int   meshCount = static_cast<int>(a_snap.meshVariants.size());
			const bool  hasCycle = unified.size() > 1;
			const bool  varDirty = a_snap.isDirty || a_snap.meshDirty;
			const bool  safe = a_snap.report.isSafeToSwap;

			// Variant navigation & form-history bar
			ImGui::BeginDisabled(!hasCycle);
			if (ImGui::SmallButton("< Prev##var")) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->CyclePrevious(); });
			}
			ImGui::SameLine(0.0f, 4.0f);
			if (ImGui::SmallButton("Next >##var")) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->CycleNext(); });
			}
			ImGui::EndDisabled();

			ImGui::SameLine(0.0f, 8.0f);
			ImGui::BeginDisabled(!safe || a_snap.report.originalBaseID == 0);
			if (ImGui::SmallButton("Original##var")) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->RestoreOriginal(); });
			}
			ImGui::EndDisabled();

			ImGui::SameLine(0.0f, 4.0f);
			ImGui::BeginDisabled(!a_snap.canUndo);
			if (ImGui::SmallButton("Undo##var")) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->Undo(); });
			}
			ImGui::EndDisabled();

			ImGui::SameLine(0.0f, 4.0f);
			ImGui::BeginDisabled(!a_snap.canRedo);
			if (ImGui::SmallButton("Redo##var")) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->Redo(); });
			}
			ImGui::EndDisabled();

			if (varDirty) {
				ImGui::SameLine(0.0f, 8.0f);
				if (ImGui::SmallButton("Undo Var##varRev")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RevertPreview(); });
				}
			}

			ImGui::TextColored(kMuted, "Step %zu/%zu  |  Forms: %d, Meshes: %d  (click a row to preview)",
				unified.empty() ? 0 : (a_snap.unifiedIndex + 1), unified.size(), formCount, meshCount);

			const bool  meshAxis = a_snap.activeAxisIsMesh || a_snap.meshDirty;
			const bool  showCondInput = !meshAxis && a_snap.overrideMode == Override::OverrideMode::CustomRule;
			const float scopeFooterH = showCondInput ? 96.0f : 66.0f;
			const float tableH = std::max(180.0f, ImGui::GetContentRegionAvail().y - scopeFooterH - 28.0f);

			if (unified.empty()) {
				ImGui::BeginChild("emptyChain", ImVec2(0.0f, tableH), true);
				ImGui::TextColored(kMuted, "No alternate form or mesh (loose or BSA) variants found for this reference.");
				ImGui::EndChild();
			} else {
				constexpr auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
											ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;

				if (ImGui::BeginTable("variantsChain", 4, tableFlags, ImVec2(0.0f, tableH))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 34.0f);
					ImGui::TableSetupColumn("Axis", ImGuiTableColumnFlags_WidthFixed, 46.0f);
					ImGui::TableSetupColumn("Variant", ImGuiTableColumnFlags_WidthStretch, 1.35f);
					ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthStretch, 1.25f);
					ImGui::TableHeadersRow();

					for (std::size_t i = 0; i < unified.size(); ++i) {
						const auto& entry = unified[i];
						const bool  isMesh = entry.kind == Preview::UnifiedVariant::Kind::Mesh;
						const bool  cursor = (i == a_snap.unifiedIndex);

						ImGui::PushID(static_cast<int>(i));
						ImGui::TableNextRow();

						if (entry.isCurrentlyApplied) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowAppliedCol32);
						} else if (cursor) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}

						ImGui::TableNextColumn();
						const std::string rowId = std::format("{}{}##row{}", entry.isCurrentlyApplied ? ">" : " ", i + 1, i);
						if (ImGui::Selectable(rowId.c_str(), cursor,
								ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							Queue([i]() { Preview::PreviewSession::GetSingleton()->SelectUnified(i); });
						}

						if (ImGui::IsItemHovered()) {
							if (isMesh && entry.sourceIndex < a_snap.meshVariants.size()) {
								const auto& v = a_snap.meshVariants[entry.sourceIndex];
								ImGui::SetTooltip("Source: %s\nMod: %s\nPriority: %d | Size: %llu KB\nFile: %s",
									v.isFromBsa ? std::format("BSA ({}, rank {})", v.bsaName, v.bsaRank).c_str() : "Loose file",
									v.modName.c_str(),
									v.priority,
									static_cast<unsigned long long>(v.fileSize / 1024),
									FormUtils::PathToUtf8(v.realPath).c_str());
							} else if (!isMesh && entry.sourceIndex < a_snap.report.allCandidates.size()) {
								const auto& c = a_snap.report.allCandidates[entry.sourceIndex];
								ImGui::SetTooltip("Spec: %s\nPlugin: %s\nSource: %s",
									c.bosSpec.c_str(), c.pluginName.c_str(),
									c.sourceIni.empty() ? "Base Form" : c.sourceIni.c_str());
							}
						}

						ImGui::TableNextColumn();
						ImGui::TextColored(isMesh ? kMeshTint : kFormTint, "%s", isMesh ? "MESH" : "FORM");

						ImGui::TableNextColumn();
						std::string name = entry.label;
						std::string tag;
						bool        showBsaBadge = false;
						if (isMesh && entry.sourceIndex < a_snap.meshVariants.size()) {
							const auto& mv = a_snap.meshVariants[entry.sourceIndex];
							showBsaBadge = mv.isFromBsa;
							if (mv.isWinner) {
								tag = " [WIN]";
							}
						} else if (!isMesh && entry.sourceIndex < a_snap.report.allCandidates.size()) {
							const auto& c = a_snap.report.allCandidates[entry.sourceIndex];
							if (c.isOriginal) {
								tag = " [ORIG]";
							} else if (c.isRuntimeApplied) {
								tag = " [BOS]";
							}
						}
						ImGui::TextUnformatted(name.c_str());
						if (showBsaBadge) {
							ImGui::SameLine(0.0f, 4.0f);
							ImGui::TextColored(kBsaTint, "[BSA]");
						}
						if (!tag.empty()) {
							ImGui::SameLine(0.0f, 0.0f);
							ImGui::TextColored(kWarn, "%s", tag.c_str());
						}

						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", entry.detail.c_str());

						if (cursor && !ImGui::IsItemVisible()) {
							ImGui::SetScrollHereY(0.5f);
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
			}

			// Inline Save Scope selector
			ImGui::Separator();
			int mode = a_snap.overrideMode == Override::OverrideMode::ThisBaseForm ? 1 :
					   (a_snap.overrideMode == Override::OverrideMode::CustomRule ? 2 : 0);

			ImGui::TextColored(kMuted, "Save as:");
			ImGui::SameLine();
			if (ImGui::RadioButton("This ref", &mode, 0)) {
				session->SetOverrideMode(Override::OverrideMode::ThisReference);
			}
			ImGui::SameLine();
			if (ImGui::RadioButton("All of base", &mode, 1)) {
				session->SetOverrideMode(Override::OverrideMode::ThisBaseForm);
			}
			ImGui::SameLine();
			ImGui::BeginDisabled(meshAxis);
			if (ImGui::RadioButton("Custom BOS", &mode, 2)) {
				session->SetOverrideMode(Override::OverrideMode::CustomRule);
			}
			ImGui::EndDisabled();

			if (showCondInput) {
				if (a_condBuf[0] == '\0' && !a_snap.customConditions.empty()) {
					strncpy_s(a_condBuf, a_condBufSize, a_snap.customConditions.c_str(), _TRUNCATE);
				}
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::InputTextWithHint("##bosCond", "BOS conditions (e.g. Location|0x... or Cell)", a_condBuf, a_condBufSize)) {
					session->SetCustomConditions(a_condBuf);
				}
			}

			if (meshAxis) {
				if (a_snap.meshIndex < a_snap.meshVariants.size() && a_snap.meshVariants[a_snap.meshIndex].isWinner) {
					ImGui::TextColored(kWarn, "Winner mod active — Save clears any earlier Krypton_Meshes.ini rule.");
				} else {
					ImGui::TextColored(kMuted, "Patch file: Data\\SKSE\\Plugins\\Krypton\\Krypton_Meshes.ini");
				}
			} else {
				ImGui::TextColored(kMuted, "Patch file: Data\\zz_Krypton_SWAP.ini");
			}
		}

		void DrawDetailsTab(const Preview::SessionSnapshot& a_snap, const char* a_condBuf)
		{
			const auto& r = a_snap.report;
			const bool  meshAxis = a_snap.activeAxisIsMesh || a_snap.meshDirty;
			const float availH = std::max(180.0f, ImGui::GetContentRegionAvail().y - 28.0f);

			if (!ImGui::BeginChild("detailsScroll", ImVec2(0.0f, availH), false)) {
				ImGui::EndChild();
				return;
			}

			if (ImGui::CollapsingHeader("Patch Rule Preview", ImGuiTreeNodeFlags_DefaultOpen)) {
				if (meshAxis) {
					ImGui::TextColored(kMeshTint, "Target: %s",
						FormUtils::PathToUtf8(Runtime::ModelSwapEngine::GetPatchFilePath()).c_str());
					if (a_snap.meshIndex < a_snap.meshVariants.size()) {
						const auto& v = a_snap.meshVariants[a_snap.meshIndex];
						const auto  spec = a_snap.overrideMode == Override::OverrideMode::ThisBaseForm ?
											   r.currentBaseSpec :
											   (r.refBosSpec.empty() ? FormUtils::FormatHexFormID(r.refFormID) : r.refBosSpec);
						if (v.isWinner) {
							ImGui::TextColored(kWarn, "Winner mod active — Save clears any custom override for %s.", spec.c_str());
							ImGui::TextWrapped("%s -> %s (%s)",
								spec.c_str(), v.originalModel.c_str(), v.modName.c_str());
						} else {
							const auto permTarget = Assets::MeshVariantResolver::MakePermanentModelPath(v);
							const auto srcSpec = Assets::MeshVariantResolver::FormatSourceSpec(v);
							ImGui::TextWrapped("%s = %s | %s | %s",
								spec.c_str(), v.originalModel.c_str(), srcSpec.c_str(), permTarget.c_str());
						}
					}
				} else if (!r.allCandidates.empty()) {
					const auto& chosen = r.allCandidates[a_snap.currentIndex < r.allCandidates.size() ? a_snap.currentIndex : 0];
					const auto  val = Override::OverrideGenerator::ValidateAndPreview(r, chosen, a_snap.overrideMode,
						 a_snap.overrideMode == Override::OverrideMode::CustomRule ? std::string_view(a_condBuf) :
																					std::string_view(a_snap.customConditions));
					ImGui::TextColored(kFormTint, "Target: %s",
						FormUtils::PathToUtf8(Override::OverrideGenerator::GetOutputIniPath()).c_str());
					if (!val.valid) {
						ImGui::TextColored(kBad, "Cannot save: %s", val.error.c_str());
					} else {
						for (const auto& w : val.warnings) {
							ImGui::TextColored(kWarn, "Warning: %s", w.c_str());
						}
						ImGui::TextUnformatted(val.previewText.c_str());
					}
				} else {
					ImGui::TextColored(kMuted, "No candidate available.");
				}
			}

			if (ImGui::CollapsingHeader("BOS Rules & Verified History")) {
				if (r.appliedHistory.empty()) {
					ImGui::TextColored(kMuted, "No runtime BOS swap observed for this reference.");
				} else {
					for (std::size_t i = 0; i < r.appliedHistory.size(); ++i) {
						const auto& h = r.appliedHistory[i];
						ImGui::BulletText("%zu. %s (%s) %s", i + 1, h.displayName.c_str(), h.pluginName.c_str(),
							h.sourceIni.c_str());
					}
				}
				ImGui::Separator();
				if (r.matchingRules.empty()) {
					ImGui::TextColored(kGood, "No *_SWAP.ini rule targets this object.");
				} else {
					for (const auto& rule : r.matchingRules) {
						ImGui::TextColored(kWarn, "%s (line %d) [%s]",
							rule.sourceIni.c_str(), rule.lineNumber, rule.rawSection.c_str());
						ImGui::TextColored(kMuted, "  %s", rule.rawLine.c_str());
					}
				}
			}

			if (ImGui::CollapsingHeader("MO2 Asset Providers")) {
				const auto* index = MO2::ModIndex::GetSingleton();
				const auto* bsa = Assets::BsaIndex::GetSingleton();
				ImGui::TextColored(kMuted, "Source: %s | %zu mods (%zu enabled) | profile '%s'",
					MO2::SourceToString(index->GetSource()),
					index->GetModCount(),
					index->GetEnabledModCount(),
					index->GetProfileName().empty() ? "?" : index->GetProfileName().c_str());
				ImGui::SameLine();
				if (ImGui::SmallButton("Reload Indexes")) {
					Queue([]() {
						auto* s = Preview::PreviewSession::GetSingleton();
						s->ReloadBosInis();
						s->ReloadModIndex();
					});
				}
				ImGui::TextColored(kMuted, "BSA Index: %zu mounted archives | %zu NIFs (%zu conflicts)",
					bsa->GetArchiveCount(), bsa->GetIndexedNifCount(), bsa->GetConflictNifCount());
				if (!a_snap.meshStatus.empty()) {
					ImGui::TextWrapped("%s", a_snap.meshStatus.c_str());
				}
				if (!a_snap.meshVariants.empty() && ImGui::BeginTable("assetsDetail", 3,
						ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
					ImGui::TableSetupColumn("Prio/Rank", ImGuiTableColumnFlags_WidthFixed, 72.0f);
					ImGui::TableSetupColumn("Source / Mod", ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 68.0f);
					ImGui::TableHeadersRow();
					for (std::size_t i = 0; i < a_snap.meshVariants.size(); ++i) {
						const auto& v = a_snap.meshVariants[i];
						ImGui::PushID(static_cast<int>(1000 + i));
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						const auto prioLbl = v.isFromBsa ?
												 std::format("r{}##m{}", v.bsaRank, i) :
												 std::format("{}##m{}", v.priority, i);
						if (ImGui::Selectable(prioLbl.c_str(), i == a_snap.meshIndex && a_snap.activeAxisIsMesh,
								ImGuiSelectableFlags_SpanAllColumns)) {
							Queue([i]() { Preview::PreviewSession::GetSingleton()->SelectMeshVariant(i); });
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("%s\nPath: %s",
								v.isFromBsa ? std::format("BSA: {} (rank {}, mod prio {})", v.bsaName, v.bsaRank, v.priority).c_str() : "Loose file",
								FormUtils::PathToUtf8(v.realPath).c_str());
						}
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(v.modName.c_str());
						if (v.isFromBsa) {
							ImGui::SameLine(0.0f, 6.0f);
							ImGui::TextColored(kBsaTint, "[BSA: %s]", v.bsaName.c_str());
						}
						if (v.isWinner) {
							ImGui::SameLine(0.0f, 6.0f);
							ImGui::TextColored(kGood, "[WIN]");
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%llu KB", static_cast<unsigned long long>(v.fileSize / 1024));
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
			}

			if (ImGui::CollapsingHeader("Session Log")) {
				if (a_snap.historyEntries.empty()) {
					ImGui::TextColored(kMuted, "No history recorded yet.");
				} else {
					for (const auto& entry : a_snap.historyEntries) {
						ImGui::TextColored(kMuted, "[%s] [%s]",
							entry.timestamp.c_str(), History::HistoryEventTypeToString(entry.type));
						ImGui::SameLine();
						ImGui::TextWrapped("%s", entry.description.c_str());
					}
				}
			}

			ImGui::EndChild();
		}

		struct SavedChangeRow
		{
			int                   axisId{ 0 };  // 1=Forms, 2=Del, 3=Mesh, 4=Light, 5=VFX, 6=Mat, 7=Shd, 8=Snd, 9=Trans
			const char*           typeTag{ "" };
			ImVec4                typeColor{};
			std::string           targetLabel;
			std::string           targetTooltip;
			std::string           ruleSummary;
			std::string           bookmarkKey;
			std::string           refSpecToSelect;
			bool                  hasBookmark{ false };
			std::string           cellLabel;
			std::string           bookmarkTooltip;
			bool                  hasColor{ false };
			float                 colorR{ 1.0f };
			float                 colorG{ 1.0f };
			float                 colorB{ 1.0f };
			std::string           searchBlobLower;
			std::function<void()> onRevert;
		};

		struct CachedSavedState
		{
			std::vector<SavedChangeRow>        rows;
			std::vector<Runtime::BackupEntry>  backups;
			std::chrono::steady_clock::time_point lastRefresh{};
			bool                               forceRefresh{ true };

			std::size_t TotalCount() const
			{
				return rows.size();
			}

			void RefreshIfDue()
			{
				const auto now = std::chrono::steady_clock::now();
				if (!forceRefresh && (now - lastRefresh) < std::chrono::milliseconds(300)) {
					return;
				}

				const auto bosRules = Override::OverrideGenerator::ListSavedRules();
				const auto meshRules = Runtime::ModelSwapEngine::GetSingleton()->GetPersistentRecords();
				const auto lightRules = Runtime::EnbLightEngine::GetSingleton()->GetAllRecords();
				const auto vfxRules = Runtime::VfxAttachEngine::GetSingleton()->GetAllRecords();
				const auto matRules = Runtime::MaterialOverrideEngine::GetSingleton()->GetAllRecords();
				const auto shaderRules = Runtime::EffectShaderEngine::GetSingleton()->GetAllRecords();
				const auto soundRules = Runtime::SoundAttachEngine::GetSingleton()->GetAllRecords();
				const auto transRules = Runtime::TransformOverrideEngine::GetSingleton()->GetAllRecords();
				const auto bmMap = Runtime::BookmarkManager::GetSingleton()->GetAllBookmarksMap();

				backups = Runtime::ListBackups();
				rows.clear();
				rows.reserve(bosRules.size() + meshRules.size() + lightRules.size() +
							 vfxRules.size() + matRules.size() + shaderRules.size() +
							 soundRules.size() + transRules.size());

				auto finalizeRow = [&](SavedChangeRow& a_row) {
					const std::string normBm = Runtime::BookmarkManager::NormalizeBookmarkKey(a_row.bookmarkKey);
					if (const auto it = bmMap.find(normBm); it != bmMap.end()) {
						const auto& bm = it->second;
						a_row.hasBookmark = true;
						a_row.cellLabel = bm.cellName.empty() ? bm.cellSpec : bm.cellName;
						a_row.bookmarkTooltip = std::format(
							"Cell: {}\nPlayer Standpoint: ({:.1f}, {:.1f}, {:.1f})\nSaved: {}",
							a_row.cellLabel,
							bm.playerX, bm.playerY, bm.playerZ,
							bm.savedAt.empty() ? "-" : bm.savedAt);
					} else {
						a_row.hasBookmark = false;
						a_row.cellLabel = "-";
					}
					a_row.searchBlobLower = FormUtils::ToLower(
						std::string(a_row.typeTag) + " " + a_row.targetLabel + " " +
						a_row.ruleSummary + " " + a_row.bookmarkKey + " " + a_row.cellLabel);
					rows.push_back(std::move(a_row));
				};

				for (const auto& br : bosRules) {
					SavedChangeRow r;
					r.axisId = br.isDeleteTransform ? 2 : 1;
					r.typeTag = br.isDeleteTransform ? "DEL" : "FORM";
					r.typeColor = br.isDeleteTransform ? kBad : kFormTint;
					r.targetLabel = br.lhsSpec;
					r.targetTooltip = std::format("INI: Data\\zz_Krypton_SWAP.ini {}\nTarget: {}\nValue: {}{}",
						br.section, br.lhsSpec, br.rhsSpec,
						br.comment.empty() ? "" : std::format("\nNote: {}", br.comment));
					r.ruleSummary = br.isDeleteTransform ?
										(br.comment.empty() ? "Disabled + Z=-30000" : br.comment) :
										std::format("{} {}", br.section, br.rhsSpec);
					r.bookmarkKey = br.lhsSpec;
					if (FormUtils::IEquals(br.section, "[References]") && !br.isDeleteTransform) {
						r.refSpecToSelect = br.lhsSpec;
					}
					const auto sec = br.section;
					const auto lhs = br.lhsSpec;
					const bool isDel = br.isDeleteTransform;
					r.onRevert = [sec, lhs, isDel]() {
						Preview::PreviewSession::GetSingleton()->RevertSavedBosRule(sec, lhs, isDel);
					};
					finalizeRow(r);
				}

				for (const auto& mr : meshRules) {
					SavedChangeRow r;
					r.axisId = 3;
					r.typeTag = "MESH";
					r.typeColor = kMeshTint;
					r.targetLabel = std::format("{} ({})", mr.spec, mr.byReference ? "Ref" : "Base");
					r.targetTooltip = std::format("Original: {}\nSource: {}\nLoaded: {}",
						mr.originalModel, mr.sourceMod, mr.targetModel);
					r.ruleSummary = std::format("{} -> {}", mr.sourceMod, mr.originalModel);
					r.bookmarkKey = mr.spec;
					if (mr.byReference) {
						r.refSpecToSelect = mr.spec;
					}
					const RE::FormID id = mr.formID;
					const bool       byRef = mr.byReference;
					r.onRevert = [id, byRef]() {
						Preview::PreviewSession::GetSingleton()->RevertSavedMeshRule(id, byRef);
					};
					finalizeRow(r);
				}

				for (const auto& lr : lightRules) {
					SavedChangeRow r;
					r.axisId = 4;
					r.typeTag = "LIGHT";
					r.typeColor = kWarn;
					r.targetLabel = std::format("{} [{}]", lr.displayName, Runtime::ScopeToString(lr.scope));
					r.targetTooltip = std::format("Key: {}\nScope: {}\nEmitters: {}",
						lr.key, Runtime::ScopeToString(lr.scope), lr.emitters.size());
					if (!lr.emitters.empty()) {
						const auto& em = lr.emitters.front();
						r.hasColor = true;
						r.colorR = em.colorR;
						r.colorG = em.colorG;
						r.colorB = em.colorB;
						r.ruleSummary = std::format("{} pt(s) | {} | i={:.1f} r={:.0f}",
							lr.emitters.size(), Runtime::EnbLightEngine::AnimModeToString(em.animMode),
							em.intensity, em.radius);
					}
					r.bookmarkKey = lr.key;
					if (lr.scope == Runtime::EffectScope::Reference) {
						r.refSpecToSelect = lr.key;
					}
					const auto sc = lr.scope;
					const auto ky = lr.key;
					r.onRevert = [sc, ky]() {
						Preview::PreviewSession::GetSingleton()->RevertSavedLightRule(sc, ky);
					};
					finalizeRow(r);
				}

				for (const auto& vr : vfxRules) {
					SavedChangeRow r;
					r.axisId = 5;
					r.typeTag = "VFX";
					r.typeColor = kGood;
					r.targetLabel = std::format("{} [{}]", vr.displayName, Runtime::ScopeToString(vr.scope));
					r.targetTooltip = std::format("Key: {}\nScope: {}", vr.key, Runtime::ScopeToString(vr.scope));
					r.ruleSummary = std::format("{} FX ({})", vr.attachments.size(),
						vr.attachments.empty() ? "" : vr.attachments.front().nifPath);
					r.bookmarkKey = vr.key;
					if (vr.scope == Runtime::EffectScope::Reference) {
						r.refSpecToSelect = vr.key;
					}
					const auto sc = vr.scope;
					const auto ky = vr.key;
					r.onRevert = [sc, ky]() {
						Preview::PreviewSession::GetSingleton()->RevertSavedVfxRule(sc, ky);
					};
					finalizeRow(r);
				}

				for (const auto& mr : matRules) {
					SavedChangeRow r;
					r.axisId = 6;
					r.typeTag = "MAT";
					r.typeColor = kAccent;
					r.targetLabel = std::format("{} [{}]", mr.displayName, Runtime::ScopeToString(mr.scope));
					r.targetTooltip = std::format("Key: {}\nScope: {}", mr.key, Runtime::ScopeToString(mr.scope));
					r.ruleSummary = std::format("{} sub-mesh override(s)", mr.parts.size());
					r.bookmarkKey = mr.key;
					if (mr.scope == Runtime::EffectScope::Reference) {
						r.refSpecToSelect = mr.key;
					}
					const auto sc = mr.scope;
					const auto ky = mr.key;
					r.onRevert = [sc, ky]() {
						Preview::PreviewSession::GetSingleton()->RevertSavedMaterialRule(sc, ky);
					};
					finalizeRow(r);
				}

				for (const auto& sr : shaderRules) {
					SavedChangeRow r;
					r.axisId = 7;
					r.typeTag = "SHDR";
					r.typeColor = kFormTint;
					r.targetLabel = std::format("{} [{}]", sr.displayName, Runtime::ScopeToString(sr.scope));
					r.targetTooltip = std::format("Key: {}\nScope: {}", sr.key, Runtime::ScopeToString(sr.scope));
					r.ruleSummary = std::format("{} shader(s) ({})", sr.shaders.size(),
						sr.shaders.empty() ? "" : sr.shaders.front().shaderName);
					r.bookmarkKey = sr.key;
					if (sr.scope == Runtime::EffectScope::Reference) {
						r.refSpecToSelect = sr.key;
					}
					const auto sc = sr.scope;
					const auto ky = sr.key;
					r.onRevert = [sc, ky]() {
						Preview::PreviewSession::GetSingleton()->RevertSavedShaderRule(sc, ky);
					};
					finalizeRow(r);
				}

				for (const auto& sn : soundRules) {
					SavedChangeRow r;
					r.axisId = 8;
					r.typeTag = "SND";
					r.typeColor = kWarn;
					r.targetLabel = std::format("{} [{}]", sn.displayName, Runtime::ScopeToString(sn.scope));
					r.targetTooltip = std::format("Key: {}\nScope: {}", sn.key, Runtime::ScopeToString(sn.scope));
					r.ruleSummary = std::format("{} sound(s) ({})", sn.sounds.size(),
						sn.sounds.empty() ? "" : sn.sounds.front().soundName);
					r.bookmarkKey = sn.key;
					if (sn.scope == Runtime::EffectScope::Reference) {
						r.refSpecToSelect = sn.key;
					}
					const auto sc = sn.scope;
					const auto ky = sn.key;
					r.onRevert = [sc, ky]() {
						Preview::PreviewSession::GetSingleton()->RevertSavedSoundRule(sc, ky);
					};
					finalizeRow(r);
				}

				for (const auto& tr : transRules) {
					SavedChangeRow r;
					r.axisId = 9;
					r.typeTag = "TRANS";
					r.typeColor = kAccent;
					r.targetLabel = std::format("{} ({})", tr.displayName, tr.refSpec);
					r.targetTooltip = std::format("Ref: {}\nPos: ({:.1f}, {:.1f}, {:.1f})\nRot: ({:.1f}, {:.1f}, {:.1f})",
						tr.refSpec, tr.posX, tr.posY, tr.posZ, tr.rotX, tr.rotY, tr.rotZ);
					r.ruleSummary = std::format("S={:.2f}{}{}", tr.scale,
						tr.staticLock ? " [Static Lock]" : "",
						tr.disableCollision ? " [No Collision]" : "");
					r.bookmarkKey = tr.refSpec;
					r.refSpecToSelect = tr.refSpec;
					const auto sp = tr.refSpec;
					r.onRevert = [sp]() {
						Preview::PreviewSession::GetSingleton()->RevertSavedTransformRule(sp);
					};
					finalizeRow(r);
				}

				lastRefresh = now;
				forceRefresh = false;
			}
		};

		CachedSavedState& GetSavedChangesCache()
		{
			static CachedSavedState s_cache;
			return s_cache;
		}

		void DrawSavedRulesSubTab(CachedSavedState& a_cache)
		{
			static char s_search[96]{};
			static int  s_filter = 0;

			ImGui::SetNextItemWidth(185.0f);
			ImGui::InputTextWithHint("##chgSearch", "Filter name, FormID, cell...", s_search, sizeof(s_search));
			ImGui::SameLine(0.0f, 5.0f);
			static constexpr const char* kAxisNames =
				"All\0Forms\0Deletes\0Meshes\0Lights\0VFX\0Materials\0Shaders\0Sounds\0Transforms\0";
			ImGui::SetNextItemWidth(98.0f);
			ImGui::Combo("##chgAxis", &s_filter, kAxisNames);

			const auto* bm = Runtime::BookmarkManager::GetSingleton();
			if (bm->HasReturnLocation()) {
				ImGui::SameLine(0.0f, 5.0f);
				Theme::PushActiveButtonStyle();
				if (ImGui::SmallButton("Return##chgRet")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->TeleportBack(); });
				}
				Theme::PopActiveButtonStyle();
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Return to pre-teleport location: %s", bm->GetReturnLocationLabel().c_str());
				}
			}

			ImGui::SameLine(0.0f, 5.0f);
			if (ImGui::SmallButton("Clean NIFs##chgClean")) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->CleanupUnusedPermanentMeshes(); });
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Remove orphaned permanent .nif files under Data\\meshes\\Krypton no longer listed in Krypton_Meshes.ini");
			}
			ImGui::SameLine(0.0f, 4.0f);
			if (ImGui::SmallButton("Refresh##chg")) {
				a_cache.forceRefresh = true;
			}

			const std::string qLow = FormUtils::ToLower(FormUtils::Trim(s_search));
			const float       tableH = std::max(160.0f, ImGui::GetContentRegionAvail().y - 24.0f);
			constexpr auto    flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
									  ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;

			int displayed = 0;
			if (ImGui::BeginTable("savedChangesTbl", 5, flags, ImVec2(0.0f, tableH))) {
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 46.0f);
				ImGui::TableSetupColumn("Target", ImGuiTableColumnFlags_WidthStretch, 0.95f);
				ImGui::TableSetupColumn("Location", ImGuiTableColumnFlags_WidthStretch, 0.72f);
				ImGui::TableSetupColumn("Rule / Effect", ImGuiTableColumnFlags_WidthStretch, 1.05f);
				ImGui::TableSetupColumn("Nav / Act", ImGuiTableColumnFlags_WidthFixed, 108.0f);
				ImGui::TableHeadersRow();

				for (int i = 0; i < static_cast<int>(a_cache.rows.size()); ++i) {
					const auto& row = a_cache.rows[i];
					if (s_filter != 0 && row.axisId != s_filter) {
						continue;
					}
					if (!qLow.empty() && row.searchBlobLower.find(qLow) == std::string::npos) {
						continue;
					}

					++displayed;
					ImGui::PushID(i);
					ImGui::TableNextRow();

					ImGui::TableNextColumn();
					ImGui::TextColored(row.typeColor, "%s", row.typeTag);

					ImGui::TableNextColumn();
					ImGui::TextUnformatted(row.targetLabel.c_str());
					if (ImGui::IsItemHovered() && !row.targetTooltip.empty()) {
						ImGui::SetTooltip("%s", row.targetTooltip.c_str());
					}

					ImGui::TableNextColumn();
					ImGui::TextColored(row.hasBookmark ? Theme::kTabTextActive : kMuted, "%s", row.cellLabel.c_str());
					if (ImGui::IsItemHovered()) {
						if (row.hasBookmark) {
							ImGui::SetTooltip("%s", row.bookmarkTooltip.c_str());
						} else {
							ImGui::SetTooltip("No saved player coordinate bookmark yet (save an edit again to record your current standpoint).");
						}
					}

					ImGui::TableNextColumn();
					if (row.hasColor) {
						ImGui::ColorButton("##lc", ImVec4(row.colorR, row.colorG, row.colorB, 1.0f),
							ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(11.0f, 11.0f));
						ImGui::SameLine(0.0f, 5.0f);
					}
					ImGui::TextColored(kMuted, "%s", row.ruleSummary.c_str());

					ImGui::TableNextColumn();
					if (row.hasBookmark) {
						ImGui::PushStyleColor(ImGuiCol_Button, Theme::kBtnGreen);
						ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::kBtnGreenHover);
						if (ImGui::SmallButton("TP")) {
							const auto ky = row.bookmarkKey;
							Queue([ky]() { Preview::PreviewSession::GetSingleton()->TeleportToRule(ky); });
						}
						ImGui::PopStyleColor(2);
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Teleport player to saved standpoint:\n%s", row.bookmarkTooltip.c_str());
						}
						ImGui::SameLine(0.0f, 3.0f);
					}

					if (!row.refSpecToSelect.empty()) {
						if (ImGui::SmallButton("Sel")) {
							const auto sp = row.refSpecToSelect;
							Queue([sp]() { Preview::PreviewSession::GetSingleton()->InspectByRefSpec(sp); });
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Select this reference in the inspector (if loaded nearby)");
						}
						ImGui::SameLine(0.0f, 3.0f);
					}

					if (ImGui::SmallButton("Rev")) {
						auto fn = row.onRevert;
						a_cache.forceRefresh = true;
						Queue([fn = std::move(fn)]() {
							if (fn) {
								fn();
							}
						});
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Revert / delete this saved rule");
					}

					ImGui::PopID();
				}
				ImGui::EndTable();
			}

			if (displayed == 0) {
				ImGui::TextColored(kMuted, "No saved modifications match current filter.");
			}
		}

		void DrawBackupsSubTab(CachedSavedState& a_cache)
		{
			static int s_bkpFilter = 0;
			static constexpr const char* kPrefixValues[] = {
				"",
				"zz_Krypton_SWAP",
				"Krypton_Meshes",
				"Krypton_Transforms",
				"Krypton_Lights",
				"Krypton_Vfx",
				"Krypton_Materials",
				"Krypton_Shaders",
				"Krypton_Sounds",
				"Krypton_Library",
				"Krypton_Bookmarks"
			};
			static constexpr const char* kPrefixLabels =
				"All Files\0zz_Krypton_SWAP.ini\0Krypton_Meshes.ini\0Krypton_Transforms.json\0"
				"Krypton_Lights.json\0Krypton_Vfx.json\0Krypton_Materials.json\0"
				"Krypton_Shaders.json\0Krypton_Sounds.json\0Krypton_Library.json\0Krypton_Bookmarks.json\0";

			ImGui::SetNextItemWidth(185.0f);
			ImGui::Combo("##bkpPrefFilt", &s_bkpFilter, kPrefixLabels);
			ImGui::SameLine(0.0f, 6.0f);
			if (ImGui::SmallButton("Prune (Keep 15)##bkpPrune")) {
				a_cache.forceRefresh = true;
				Queue([]() { Preview::PreviewSession::GetSingleton()->PruneOldBackups(); });
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Keep the 15 newest backups per config file and delete older snapshots.");
			}
			ImGui::SameLine(0.0f, 4.0f);
			if (ImGui::SmallButton("Refresh##bkpRef")) {
				a_cache.forceRefresh = true;
			}
			ImGui::TextColored(kMuted, "Snapshots in Data\\SKSE\\Plugins\\Krypton\\Backups (Restoring auto-backs up current file first)");

			const std::string wantPrefix = kPrefixValues[std::clamp(s_bkpFilter, 0, static_cast<int>(std::size(kPrefixValues)) - 1)];
			const float       tableH = std::max(150.0f, ImGui::GetContentRegionAvail().y - 24.0f);
			constexpr auto    flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
									  ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;

			int shown = 0;
			if (ImGui::BeginTable("backupsTbl", 4, flags, ImVec2(0.0f, tableH))) {
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableSetupColumn("Config File", ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableSetupColumn("Saved At", ImGuiTableColumnFlags_WidthFixed, 134.0f);
				ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 64.0f);
				ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 68.0f);
				ImGui::TableHeadersRow();

				for (int i = 0; i < static_cast<int>(a_cache.backups.size()); ++i) {
					const auto& b = a_cache.backups[i];
					if (!wantPrefix.empty() && !FormUtils::IEquals(b.prefix, wantPrefix)) {
						continue;
					}
					++shown;
					ImGui::PushID(50000 + i);
					ImGui::TableNextRow();

					ImGui::TableNextColumn();
					ImGui::TextUnformatted(b.targetDisplay.c_str());
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("File: %s", b.fileName.c_str());
					}

					ImGui::TableNextColumn();
					ImGui::TextColored(kMuted, "%s", b.timestampLabel.empty() ? "-" : b.timestampLabel.c_str());

					ImGui::TableNextColumn();
					if (b.sizeBytes >= 1024) {
						ImGui::TextColored(kMuted, "%.1f KB", static_cast<double>(b.sizeBytes) / 1024.0);
					} else {
						ImGui::TextColored(kMuted, "%llu B", static_cast<unsigned long long>(b.sizeBytes));
					}

					ImGui::TableNextColumn();
					if (ImGui::SmallButton("Restore")) {
						const auto path = b.filePath;
						const auto pref = b.prefix;
						a_cache.forceRefresh = true;
						Queue([path, pref]() {
							Preview::PreviewSession::GetSingleton()->RestoreBackup(path, pref);
						});
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Back up current %s and restore this snapshot live", b.targetDisplay.c_str());
					}

					ImGui::PopID();
				}
				ImGui::EndTable();
			}

			if (shown == 0) {
				ImGui::TextColored(kMuted, "No backup snapshots found for this filter.");
			}
		}

		void DrawChangesTab()
		{
			auto& cache = GetSavedChangesCache();
			cache.RefreshIfDue();

			if (ImGui::BeginTabBar("changesSubTabs")) {
				if (ImGui::BeginTabItem(std::format("Saved Rules ({})###chgRulesSub", cache.TotalCount()).c_str())) {
					DrawSavedRulesSubTab(cache);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem(std::format("Backups ({})###chgBkpSub", cache.backups.size()).c_str())) {
					DrawBackupsSubTab(cache);
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}
		}

		bool BeginStyledTab(const char* a_label, const char* a_id, int a_count, bool a_showZeroCount, bool a_dirty)
		{
			std::string title;
			if (a_count > 0 || (a_showZeroCount && a_count >= 0)) {
				title = a_dirty ?
							std::format("{} ({}*)###{}", a_label, a_count, a_id) :
							std::format("{} ({})###{}", a_label, a_count, a_id);
			} else if (a_dirty) {
				title = std::format("{}*###{}", a_label, a_id);
			} else {
				title = std::format("{}###{}", a_label, a_id);
			}

			const bool highlight = (a_count > 0 || a_dirty);
			ImGui::PushStyleColor(ImGuiCol_Text, highlight ? Theme::kTabTextActive : Theme::kTabTextIdle);
			if (highlight) {
				ImGui::PushStyleColor(ImGuiCol_Tab, Theme::kTabCountedBg);
			}
			const bool openTab = ImGui::BeginTabItem(title.c_str());
			ImGui::PopStyleColor(highlight ? 2 : 1);
			return openTab;
		}
	}

	void InspectorUI::Render()
	{
		if (!OverlayRenderer::GetSingleton()->IsVisible()) {
			return;
		}

		const auto        snap = Preview::PreviewSession::GetSingleton()->GetSnapshot();
		const std::string toggleKey = HotkeyManager::GetSingleton()->GetToggleKeyName();

		const ImGuiViewport* vp = ImGui::GetMainViewport();
		const float          winW = std::min(620.0f, std::max(520.0f, vp->WorkSize.x * 0.42f));
		const float          winH = std::min(840.0f, std::max(640.0f, vp->WorkSize.y - 64.0f));
		const float          posX = std::max(vp->WorkPos.x + 12.0f, vp->WorkPos.x + vp->WorkSize.x - winW - 20.0f);
		const float          posY = vp->WorkPos.y + 36.0f;

		ImGui::SetNextWindowPos(ImVec2(posX, posY), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSize(ImVec2(winW, winH), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSizeConstraints(ImVec2(480.0f, 380.0f),
			ImVec2(vp->WorkSize.x - 24.0f, vp->WorkSize.y - 24.0f));

		bool open = true;
		const auto title = std::format("Krypton [{}]###KryptonWin", toggleKey);
		if (!ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_NoCollapse)) {
			ImGui::End();
			return;
		}
		if (!open) {
			ImGui::End();
			Queue([]() { Preview::PreviewSession::GetSingleton()->ClosePanel(); });
			return;
		}

		auto& cache = GetSavedChangesCache();
		cache.RefreshIfDue();
		const int totalSaved = static_cast<int>(cache.TotalCount());

		TransformGizmo::GetSingleton()->NotifyTransformTabOpen(false);

		if (!snap.active) {
			if (ImGui::BeginTabBar("kryptonIdleTabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
				if (BeginStyledTab("Pick Target", "IdlePickTab", -1, false, false)) {
					DrawIdleView(snap, toggleKey, cache.backups.size());
					ImGui::EndTabItem();
				}
				if (BeginStyledTab("Changes", "ChangesTab", totalSaved, true, false)) {
					DrawChangesTab();
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}
			DrawStatusLine(snap.statusMessage, toggleKey);
			ImGui::End();
			return;
		}

		DrawTargetHeader(snap);
		DrawActionBar(snap);

		const auto fxCounts = ObjectOverview::GetObjectEffectCounts(snap);
		const bool varDirty = snap.isDirty || snap.meshDirty;
		const bool anyDirty = varDirty || snap.transDirty || snap.lightDirty ||
							  snap.vfxDirty || snap.matDirty || snap.shaderDirty || snap.soundDirty;

		static char condBuf[256]{};
		if (ImGui::BeginTabBar("kryptonTabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
			if (BeginStyledTab("Variants", "VariantsTab", fxCounts.variants, false, varDirty)) {
				DrawVariantsTab(snap, condBuf, sizeof(condBuf));
				ImGui::EndTabItem();
			}
			if (BeginStyledTab("Active", "ObjectFxTab", fxCounts.total, true, anyDirty)) {
				ObjectOverview::DrawObjectOverviewTab(snap);
				ImGui::EndTabItem();
			}
			if (BeginStyledTab("Transform", "TransformTab", fxCounts.transform, false, snap.transDirty)) {
				EffectsTabs::DrawTransformTab(snap);
				ImGui::EndTabItem();
			}
			if (BeginStyledTab("Light", "LightTab", fxCounts.light, false, snap.lightDirty)) {
				EffectsTabs::DrawEnbLightTab(snap);
				ImGui::EndTabItem();
			}
			if (BeginStyledTab("VFX", "VfxTab", fxCounts.vfx, false, snap.vfxDirty)) {
				EffectsTabs::DrawVfxTab(snap);
				ImGui::EndTabItem();
			}
			if (BeginStyledTab("Material", "MaterialTab", fxCounts.material, false, snap.matDirty)) {
				EffectsTabs::DrawMaterialsTab(snap);
				ImGui::EndTabItem();
			}
			if (BeginStyledTab("Shader", "ShaderTab", fxCounts.shader, false, snap.shaderDirty)) {
				EffectsTabs::DrawShadersTab(snap);
				ImGui::EndTabItem();
			}
			if (BeginStyledTab("Sound", "SoundTab", fxCounts.sound, false, snap.soundDirty)) {
				EffectsTabs::DrawSoundsTab(snap);
				ImGui::EndTabItem();
			}
			if (BeginStyledTab("Changes", "ChangesTab", totalSaved, true, false)) {
				DrawChangesTab();
				ImGui::EndTabItem();
			}
			if (BeginStyledTab("Details", "DetailsTab", -1, false, false)) {
				DrawDetailsTab(snap, condBuf);
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		DrawStatusLine(snap.statusMessage, toggleKey);
		ImGui::End();
	}
}
