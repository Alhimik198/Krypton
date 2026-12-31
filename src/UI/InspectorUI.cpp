#include "UI/InspectorUI.h"
#include "Building/PlacementStore.h"
#include "Building/ProjectRules.h"
#include "Building/BuildMode.h"
#include "UI/DataPlaceUI.h"
#include "UI/ProjectUI.h"
#include "UI/DiagnosticsUI.h"
#include "UI/BuildUI.h"
#include "UI/ViewModesUI.h"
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
#include "UI/AssetBrowser.h"
#include "UI/EffectsTabsUI.h"
#include "UI/HotkeyManager.h"
#include "UI/ObjectOverviewTab.h"
#include "UI/OverlayRenderer.h"
#include "UI/PanelRegistry.h"
#include "UI/ScopeStats.h"
#include "UI/Settings.h"
#include "UI/Theme.h"
#include "UI/TransformGizmo.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"
#include "Items/ItemForge.h"
#include "UI/ItemPanel.h"
#include "KryptonVersion.h"


#include <imgui_internal.h>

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

		std::atomic<bool> s_closeRequested{ false };

		void Queue(std::function<void()> a_fn, std::source_location a_loc = std::source_location::current())
		{
			Core::QueueMainTask(std::move(a_fn), a_loc);
		}

		Preview::PreviewSession* Session()
		{
			return Preview::PreviewSession::GetSingleton();
		}

		int DirtyCount(const Preview::SessionSnapshot& a_snap)
		{
			return ((a_snap.isDirty || a_snap.meshDirty) ? 1 : 0) + (a_snap.transDirty ? 1 : 0) +
			       (a_snap.lightDirty ? 1 : 0) + (a_snap.vfxDirty ? 1 : 0) + (a_snap.matDirty ? 1 : 0) +
			       (a_snap.shaderDirty ? 1 : 0) + (a_snap.soundDirty ? 1 : 0);
		}

		std::string DirtyList(const Preview::SessionSnapshot& a_snap)
		{
			std::vector<const char*> parts;
			if (a_snap.isDirty || a_snap.meshDirty) parts.push_back(Tr("model"));
			if (a_snap.transDirty) parts.push_back(Tr("position"));
			if (a_snap.lightDirty) parts.push_back(Tr("light"));
			if (a_snap.vfxDirty) parts.push_back(Tr("VFX"));
			if (a_snap.matDirty) parts.push_back(Tr("material"));
			if (a_snap.shaderDirty) parts.push_back(Tr("shader"));
			if (a_snap.soundDirty) parts.push_back(Tr("sound"));
			std::string out;
			for (const auto* p : parts) {
				if (!out.empty()) out += ", ";
				out += p;
			}
			return out;
		}

		std::mutex                                                      s_unusedLock;  // main thread -> render thread
		std::optional<std::vector<Assets::MeshVariantResolver::Orphan>> s_unused;

		std::string RefSpecOf(const BOS::InspectionReport& a_r)
		{
			return a_r.refBosSpec.empty() ? FormUtils::FormatHexFormID(a_r.refFormID) : a_r.refBosSpec;
		}

		void CopyButton(const char* a_id, const std::string& a_value)
		{
			if (a_value.empty()) {
				return;
			}
			ImGui::SameLine(0.0f, 6.0f);
			ImGui::PushID(a_id);
			if (ImGui::SmallButton(Tr("Copy"))) {
				ImGui::SetClipboardText(a_value.c_str());
				Widgets::Notify(TrF("Copied: {}", a_value));
			}
			ImGui::PopID();
		}

		// ------------------------------------------------------------------------------------------
		// Menu bar: settings & help
		// ------------------------------------------------------------------------------------------
		void DrawMenuBar(const std::string& a_toggleKey)
		{
			if (!ImGui::BeginMenuBar()) {
				return;
			}
			auto* settings = Settings::GetSingleton();
			ImGui::TextColored(kAccent, "Krypton");
			if (ImGui::BeginMenu(Tr("Settings"))) {
				auto& s = settings->Edit();
				bool  changed = false;

				if (ImGui::BeginMenu(Tr("Language"))) {
					const auto current = GetLanguageCode();
					for (const auto& l : GetLanguages()) {
						if (ImGui::MenuItem(l.name.c_str(), l.code.c_str(), current == l.code)) {
							s.language = l.code;
							settings->ApplyLanguage();
							changed = true;
						}
					}
					ImGui::EndMenu();
				}

				ImGui::SetNextItemWidth(160.0f);
				if (ImGui::SliderFloat(Tr("Interface size"), &s.uiScale, 0.8f, 1.6f, "%.2fx")) {
					changed = true;
				}
				ImGui::Separator();
				changed |= ImGui::MenuItem(Tr("Free look with right mouse button"), nullptr, &s.freeLook);
				Widgets::Tooltip(Tr("Hold the right mouse button over the game world to walk (WASD) and look around. "
									"The panel stays open and your previews are kept."));
				changed |= ImGui::MenuItem(Tr("Ask before deleting"), nullptr, &s.confirmDangerous);
				Widgets::Tooltip(Tr("Show a confirmation before actions that delete saved rules, objects or files."));
				changed |= ImGui::MenuItem(Tr("Gizmo hotkeys (W / E / R / Q)"), nullptr, &s.gizmoHotkeys);
				changed |= ImGui::MenuItem(Tr("Pop-up notifications"), nullptr, &s.showToasts);
				if (changed) {
					settings->SaveAsync();
				}
				ImGui::Separator();
				ImGui::TextColored(kMuted, "%s", TrF("Panel key: {} (change it in Krypton.ini)", a_toggleKey).c_str());
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu(Tr("Help"))) {
				ImGui::TextColored(kAccent, "%s", Tr("Controls"));
				ImGui::Separator();
				const std::pair<std::string, const char*> rows[] = {
					{ a_toggleKey, Tr("open / close the panel") },
					{ Tr("Left click"), Tr("select the object under the cursor") },
					{ Tr("Mouse wheel"), Tr("next / previous object under the cursor (when several overlap)") },
					{ Tr("Hold right button"), Tr("free look: walk and look around, the panel stays open") },
					{ "Esc", Tr("close the open list, then the panel") },
					{ "Ctrl+S", Tr("save all changes of the object") },
					{ "Ctrl+Z / Ctrl+Y", Tr("undo / redo the last edit (saves, removals, moves, deletes)") },
					{ "W / E / R / Q", Tr("gizmo: move / rotate / scale / off") },
					{ "Shift / Ctrl", Tr("while dragging the gizmo: fine steps / snapping") },
				};
				if (ImGui::BeginTable("##helpKeys", 2, ImGuiTableFlags_SizingFixedFit)) {
					for (const auto& [k, v] : rows) {
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::TextColored(kWarn, "%s", k.c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(v);
					}
					ImGui::EndTable();
				}
				ImGui::Spacing();
				ImGui::TextColored(kAccent, "%s", Tr("How it works"));
				ImGui::Separator();
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 460.0f);
				ImGui::TextUnformatted(Tr(
					"Every change is first a live preview: you see it in the game, but nothing is written yet. "
					"Tabs with unsaved changes are marked with *. \"Save\" writes all of them to Krypton's rule "
					"files; \"Discard\" throws them away. Saved rules are applied again on every load and never "
					"stored in your save game, so removing a rule (or Krypton) cleanly restores the object."));
				ImGui::PopTextWrapPos();
				ImGui::Spacing();
				ImGui::TextColored(kMuted, "Krypton %s", KRYPTON_VERSION_STRING);
				ImGui::EndMenu();
			}
			// Quick language switch (EN / RU / ...) at the right edge of the menu bar.
			{
				const auto& langs = GetLanguages();
				const auto  current = GetLanguageCode();
				std::string curUpper = current;
				for (auto& c : curUpper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
				const float w = ImGui::CalcTextSize("WW").x + ImGui::GetStyle().FramePadding.x * 2.0f + 18.0f;
				ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - w);
				if (ImGui::BeginMenu(std::format("{}##langQuick", curUpper).c_str())) {
					for (const auto& l : langs) {
						if (ImGui::MenuItem(l.name.c_str(), l.code.c_str(), current == l.code)) {
							settings->Edit().language = l.code;
							settings->ApplyLanguage();
							settings->SaveAsync();
						}
					}
					ImGui::EndMenu();
				}
				Widgets::Tooltip(Tr("Interface language"));
			}
			ImGui::EndMenuBar();
		}

		// ------------------------------------------------------------------------------------------
		// Start screen (no object selected)
		// ------------------------------------------------------------------------------------------
		void DrawFindObject(const Preview::SessionSnapshot& a_snap)
		{
			static char s_find[96]{};
			ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 70.0f));
			const bool enter = ImGui::InputTextWithHint("##findRef", Tr("FormID or EditorID, e.g. 0x1A2B3~Skyrim.esm"),
				s_find, sizeof(s_find), ImGuiInputTextFlags_EnterReturnsTrue);
			ImGui::SameLine();
			if ((ImGui::SmallButton(Tr("Find##findRef")) || enter) && s_find[0] != '\0') {
				std::string spec = FormUtils::Trim(s_find);
				InspectorUI::GuardedSwitch(a_snap, [spec]() { Session()->InspectByRefSpec(spec); });
			}
			Widgets::Tooltip(Tr("Selects a reference that is loaded nearby by its FormID (with or without ~Plugin.esp) or EditorID."));
		}

		void DrawRecent(const Preview::SessionSnapshot& a_snap)
		{
			const auto& recent = Settings::GetSingleton()->Get().recentRefs;
			if (recent.empty()) {
				return;
			}
			Widgets::SectionTitle(Tr("Recently inspected"));
			int i = 0;
			for (const auto& e : recent) {
				const auto  bar = e.find('|');
				std::string spec = e.substr(0, bar);
				std::string name = bar == std::string::npos ? spec : e.substr(bar + 1);
				ImGui::PushID(i++);
				const float left = ImGui::GetContentRegionAvail().x * 0.62f;
				if (ImGui::Selectable(std::format("{}##rec", Widgets::FitName(name.empty() ? spec : name, left - 8.0f)).c_str(), false)) {
					InspectorUI::GuardedSwitch(a_snap, [spec]() { Session()->InspectByRefSpec(spec); });
				}
				Widgets::Tooltip(TrF("{}\nClick to select it again (it must be loaded nearby).", name.empty() || name == spec ? spec : name + "\n" + spec).c_str());
				ImGui::SameLine(left);
				ImGui::TextColored(kMuted, "%s", Widgets::FitName(spec, ImGui::GetContentRegionAvail().x - 8.0f).c_str());
				ImGui::PopID();
			}
		}

		// Right dock while nothing is selected.
		void DrawStart(const Preview::SessionSnapshot& a_snap)
		{
			ImGui::Spacing();
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(kAccent, "%s", Tr("Click any object in the world to edit it"));
			ImGui::PopTextWrapPos();
			ImGui::Spacing();
			DrawRecent(a_snap);
		}

		// Left dock, top: find an object by id, recently inspected objects.
		void DrawFindBlock(const Preview::SessionSnapshot& a_snap)
		{
			DrawFindObject(a_snap);
			if (!Settings::GetSingleton()->Get().recentRefs.empty() && ImGui::CollapsingHeader(Tr("Recently inspected"))) {
				DrawRecent(a_snap);
			}
		}

		void DrawAboutLoadOrder(std::size_t a_backupCount)
		{
			if (ImGui::CollapsingHeader(Tr("About this load order"))) {
				const auto* bos = BOS::BOSConfigParser::GetSingleton();
				const auto* mo2 = MO2::ModIndex::GetSingleton();
				const auto* bsa = Assets::BsaIndex::GetSingleton();
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextColored(kMuted, "%s", TrF("Base Object Swapper: {} ini files, {} rules", bos->GetIniCount(), bos->GetRuleCount()).c_str());
				ImGui::TextColored(kMuted, "%s", TrF("Mod Organizer: {} enabled mods", mo2->GetEnabledModCount()).c_str());
				ImGui::TextColored(kMuted, "%s", TrF("Archives: {} BSA files with {} meshes", bsa->GetArchiveCount(), bsa->GetIndexedNifCount()).c_str());
				ImGui::TextColored(kMuted, "%s", TrF("Saved lights: {}  |  Bookmarks: {}  |  Backups: {}",
					Runtime::EnbLightEngine::GetSingleton()->GetPersistentCount(),
					Runtime::BookmarkManager::GetSingleton()->GetBookmarkCount(), a_backupCount).c_str());
				ImGui::PopTextWrapPos();
				if (ImGui::SmallButton(Tr("Reload indexes"))) {
					AssetBrowser::Invalidate();
					Queue([]() {
						Session()->ReloadBosInis();
						Session()->ReloadModIndex();
					});
				}
				Widgets::Tooltip(Tr("Read BOS ini files and the MO2 mod list again (after changing mods without restarting)."));
			}
		}

		// ------------------------------------------------------------------------------------------
		// Selected object header
		// ------------------------------------------------------------------------------------------
		void DrawTargetHeader(const Preview::SessionSnapshot& a_snap)
		{
			const auto& r = a_snap.report;

			ImGui::SetWindowFontScale(1.12f);
			ImGui::TextColored(kAccent, "%s", r.objectDisplayName.empty() ? Tr("(unnamed object)") : r.objectDisplayName.c_str());
			ImGui::SetWindowFontScale(1.0f);
			ImGui::SameLine(0.0f, 8.0f);
			Widgets::Badge(r.refFormType.c_str(), kMuted);
			if (DirtyCount(a_snap) > 0) {
				ImGui::SameLine(0.0f, 6.0f);
				Widgets::Badge(Tr("unsaved"), kWarn);
				Widgets::Tooltip(TrF("Unsaved previews: {}", DirtyList(a_snap)).c_str());
			}

			if (a_snap.rayHitCount > 1) {
				const std::string hitTag = TrF("object {} of {}", a_snap.rayHitIndex + 1, a_snap.rayHitCount);
				const float       needW = ImGui::CalcTextSize(hitTag.c_str()).x + 70.0f;
				const float       rightX = ImGui::GetWindowContentRegionMax().x - needW;
				ImGui::SameLine(rightX > ImGui::GetCursorPosX() ? rightX : 0.0f);
				if (ImGui::SmallButton("<##hit")) {
					InspectorUI::GuardedSwitch(a_snap, []() { Queue([]() { Session()->CycleRayHit(-1); }); });
				}
				ImGui::SameLine(0.0f, 4.0f);
				ImGui::TextColored(kMuted, "%s", hitTag.c_str());
				Widgets::Tooltip(Tr("Several objects overlap under the cursor. Switch with these arrows or the mouse wheel."));
				ImGui::SameLine(0.0f, 4.0f);
				if (ImGui::SmallButton(">##hit")) {
					InspectorUI::GuardedSwitch(a_snap, []() { Queue([]() { Session()->CycleRayHit(1); }); });
				}
			}

			const auto refLabel = RefSpecOf(r);
			ImGui::TextColored(kMuted, "%s", Tr("Object:"));
			ImGui::SameLine();
			ImGui::TextUnformatted(refLabel.c_str());
			CopyButton("cpRef", refLabel);

			const auto baseLabel = r.currentBaseEditorID.empty() ? r.currentBaseSpec : r.currentBaseEditorID;
			ImGui::TextColored(kMuted, "%s", Tr("Base:"));
			ImGui::SameLine();
			ImGui::Text("%s  (%s)", baseLabel.c_str(), r.currentBasePlugin.c_str());
			CopyButton("cpBase", r.currentBaseSpec);

			if (r.isBosSwapped) {
				ImGui::TextColored(kGood, "%s", Tr("Replaced by Base Object Swapper"));
				if (r.appliedRule) {
					ImGui::SameLine(0.0f, 6.0f);
					ImGui::TextColored(kMuted, "(%s:%d)", r.appliedRule->sourceIni.c_str(), r.appliedRule->lineNumber);
				}
			} else if (!r.matchingRules.empty()) {
				ImGui::TextColored(kWarn, "%s", TrF("{} Base Object Swapper rule(s) target this object (conditions not met)", r.matchingRules.size()).c_str());
			}

			if (Items::IsEditableItem(RE::TESForm::LookupByID(r.currentBaseID))) {
				if (ImGui::Button(Tr("Item stats##target"))) {
					ItemPanel::Open(r.currentBaseID);
				}
				Widgets::Tooltip(Tr("Weight, price, damage, armor rating, loot lists and recipes of this item. They change for every copy in the game."));
			}

			if (!r.currentModelPath.empty()) {
				ImGui::TextColored(kMuted, "%s %s", Tr("Model:"), r.currentModelPath.c_str());
				Widgets::Tooltip(r.currentModelPath.c_str());
				CopyButton("cpNif", r.currentModelPath);
			}

			// An object placed with Krypton is created during the game too, but its changes are kept with it.
			if (!r.safetyWarning.empty() && !Building::PlacementStore::GetSingleton()->FindByRef(r.refFormID)) {
				ImGui::TextColored(r.isSafeToSwap ? kWarn : kBad, "%s", Widgets::TranslateStatus(r.safetyWarning).c_str());
			}
		}

		// Height reserved under the tab area for the action row and the status line.
		float FooterHeight()
		{
			const auto& st = ImGui::GetStyle();
			return ImGui::GetFrameHeightWithSpacing() + ImGui::GetTextLineHeightWithSpacing() + st.ItemSpacing.y * 4.0f + 6.0f;
		}

		void DrawActionBar(const Preview::SessionSnapshot& a_snap)
		{
			const int  dirtyCount = DirtyCount(a_snap);
			const bool anyDirty = dirtyCount > 0;
			const bool hasTarget = a_snap.active;
			const bool anyAudition =
				!a_snap.auditionVfxNif.empty() || a_snap.auditionShaderID != 0 ||
				a_snap.auditionSoundID != 0 || !a_snap.auditionLightPreset.empty();
			const bool placed = Building::PlacementStore::GetSingleton()->FindByRef(a_snap.report.refFormID).has_value();
			const bool canDelete = (a_snap.report.isSafeToSwap || placed) && a_snap.report.refFormID != 0 && a_snap.report.refFormID != 0x14;
			if (hasTarget) {
			ImGui::BeginDisabled(!anyDirty);
			const std::string saveLbl = anyDirty ? TrF("Save ({})##globalSave", dirtyCount) : std::string(Tr("Save##globalSave"));
			if (anyDirty ? Widgets::PrimaryButton(saveLbl.c_str()) : ImGui::Button(saveLbl.c_str())) {
				Queue([]() { Session()->SaveAllDirty(); });
			}
			Widgets::Tooltip(anyDirty ? TrF("Write all unsaved changes ({}) to Krypton's rule files. Ctrl+S", DirtyList(a_snap)).c_str() :
			                            Tr("Nothing to save: change something on the object first."));
			ImGui::SameLine();
			if (ImGui::Button(Tr("Discard##globalRev"))) {
				Queue([]() { Session()->RevertAllDirty(); });
			}
			Widgets::Tooltip(Tr("Throw away all unsaved previews on this object. Saved rules are not touched."));
			ImGui::EndDisabled();

			if (anyAudition) {
				ImGui::SameLine();
				if (Widgets::PrimaryButton(Tr("Stop preview##globalStopAud"))) {
					Queue([]() { Session()->StopAllAuditions(); });
				}
				Widgets::Tooltip(Tr("Stop the effect / sound / light you are trying out from a list."));
			}

			}

			if (!hasTarget) {
				return;
			}
			// Delete sits at the right edge, away from Save.
			const float deleteW = ImGui::CalcTextSize(Tr("Delete object##globalDel"), nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
			const float rightX = ImGui::GetWindowContentRegionMax().x - deleteW;
			ImGui::SameLine(rightX > ImGui::GetCursorPosX() + 8.0f ? rightX : 0.0f);
			ImGui::BeginDisabled(!canDelete);
			if (Widgets::DangerButton(Tr("Delete object##globalDel"))) {
				const auto name = a_snap.report.objectDisplayName;
				if (placed) {
					// Placed in build mode: it only leaves the build (no rule is written).
					Widgets::Confirm(Tr("Remove this placed object?"),
						TrF("\"{}\" was placed in build mode. It is removed from the build; no Base Object Swapper rule is written.\n\n"
							"Ctrl+Z in build mode brings it back.",
							name),
						Tr("Remove"), []() { Queue([]() { Session()->DeleteTarget(); }); });
				} else {
					Widgets::Confirm(Tr("Delete this object?"),
						TrF("\"{}\" will disappear from the world. Krypton writes a Base Object Swapper rule that hides it on every load.\n\n"
							"You can bring it back with \"Restore deleted\" or by removing the rule in the Changes tab.",
							name),
						Tr("Delete"), []() { Queue([]() { Session()->DeleteTarget(); }); });
				}
			}
			ImGui::EndDisabled();
			Widgets::Tooltip(!canDelete ? Tr("This object cannot be deleted (player, actor or a temporary object).") :
			                 placed     ? Tr("Remove the placed object from the build (Ctrl+Z brings it back).") :
			                              Tr("Remove the object from the world (reversible)."));
		}

		// ------------------------------------------------------------------------------------------
		// "Model" tab (form / mesh variants)
		// ------------------------------------------------------------------------------------------
		void DrawVariantsTab(const Preview::SessionSnapshot& a_snap, char* a_condBuf, std::size_t a_condBufSize)
		{
			auto*       session = Session();
			const auto& unified = a_snap.unified;
			const int   formCount = static_cast<int>(a_snap.report.allCandidates.size());
			const int   meshCount = static_cast<int>(a_snap.meshVariants.size());
			const bool  hasCycle = unified.size() > 1;
			const bool  varDirty = a_snap.isDirty || a_snap.meshDirty;
			const bool  safe = a_snap.report.isSafeToSwap;

			ImGui::TextColored(kMuted, "%s", Tr("Replace the object with another form (via Base Object Swapper) or show another mod's model."));

			ImGui::BeginDisabled(!hasCycle);
			if (ImGui::SmallButton(Tr("< Previous##var"))) {
				Queue([]() { Session()->CyclePrevious(); });
			}
			ImGui::SameLine(0.0f, 4.0f);
			if (ImGui::SmallButton(Tr("Next >##var"))) {
				Queue([]() { Session()->CycleNext(); });
			}
			ImGui::EndDisabled();

			ImGui::SameLine(0.0f, 10.0f);
			ImGui::BeginDisabled(!safe || a_snap.report.originalBaseID == 0);
			if (ImGui::SmallButton(Tr("Original##var"))) {
				Queue([]() { Session()->RestoreOriginal(); });
			}
			ImGui::EndDisabled();
			Widgets::Tooltip(Tr("Show the object as the game plugins define it (before any swap)."));

			ImGui::SameLine(0.0f, 10.0f);
			ImGui::BeginDisabled(!a_snap.canUndo);
			if (ImGui::SmallButton(Tr("Step back##var"))) {
				Queue([]() { Session()->Undo(); });
			}
			ImGui::EndDisabled();
			ImGui::SameLine(0.0f, 4.0f);
			ImGui::BeginDisabled(!a_snap.canRedo);
			if (ImGui::SmallButton(Tr("Step forward##var"))) {
				Queue([]() { Session()->Redo(); });
			}
			ImGui::EndDisabled();

			if (varDirty) {
				ImGui::SameLine(0.0f, 10.0f);
				if (ImGui::SmallButton(Tr("Discard tab##varRev"))) {
					Queue([]() { Session()->RevertPreview(); });
				}
				Widgets::Tooltip(Tr("Throw away the unsaved changes of this tab only."));
			}

			ImGui::TextColored(kMuted, "%s", TrF("{} forms and {} models available. Click a row to try it on.", formCount, meshCount).c_str());

			const bool  meshAxis = a_snap.activeAxisIsMesh || a_snap.meshDirty;
			const bool  showCondInput = !meshAxis && a_snap.overrideMode == Override::OverrideMode::CustomRule;
			const float footerH = (showCondInput ? 3.0f : 2.0f) * ImGui::GetFrameHeightWithSpacing() + 10.0f;
			const float tableH = std::max(160.0f, ImGui::GetContentRegionAvail().y - footerH - 30.0f);

			if (unified.empty()) {
				ImGui::BeginChild("##emptyChain", ImVec2(0.0f, tableH), ImGuiChildFlags_Borders);
				ImGui::TextColored(kMuted, "%s", Tr("No other forms or models were found for this object."));
				ImGui::EndChild();
			} else {
				constexpr auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
				                            ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
				if (ImGui::BeginTable("##variantsChain", 4, tableFlags, ImVec2(0.0f, tableH))) {
					ImGui::TableSetupScrollFreeze(0, 1);
					ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 30.0f);
					ImGui::TableSetupColumn(Tr("Kind"), ImGuiTableColumnFlags_WidthFixed, 62.0f);
					ImGui::TableSetupColumn(Tr("Variant"), ImGuiTableColumnFlags_WidthStretch, 1.35f);
					ImGui::TableSetupColumn(Tr("Source"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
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
						const std::string rowId = std::format("{}{}##row", entry.isCurrentlyApplied ? ">" : " ", i + 1);
						if (ImGui::Selectable(rowId.c_str(), cursor, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							Queue([i]() { Session()->SelectUnified(i); });
						}
						if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
							if (isMesh && entry.sourceIndex < a_snap.meshVariants.size()) {
								const auto& v = a_snap.meshVariants[entry.sourceIndex];
								ImGui::SetTooltip("%s", TrF("Model from: {}\nMod: {}\nPriority: {} | Size: {} KB\nFile: {}",
									v.isFromBsa ? TrF("archive {} (rank {})", v.bsaName, v.bsaRank) : std::string(Tr("loose file")),
									v.modName, v.priority, v.fileSize / 1024, FormUtils::PathToUtf8(v.realPath)).c_str());
							} else if (!isMesh && entry.sourceIndex < a_snap.report.allCandidates.size()) {
								const auto& c = a_snap.report.allCandidates[entry.sourceIndex];
								ImGui::SetTooltip("%s", TrF("Form: {}\nPlugin: {}\nOffered by: {}", c.bosSpec, c.pluginName,
									c.sourceIni.empty() ? std::string(Tr("the original base form")) : c.sourceIni).c_str());
							}
						}

						ImGui::TableNextColumn();
						ImGui::TextColored(isMesh ? kMeshTint : kFormTint, "%s", isMesh ? Tr("Model") : Tr("Form"));

						ImGui::TableNextColumn();
						ImGui::TextUnformatted(entry.label.c_str());
						if (isMesh && entry.sourceIndex < a_snap.meshVariants.size()) {
							const auto& mv = a_snap.meshVariants[entry.sourceIndex];
							if (mv.isFromBsa) {
								ImGui::SameLine(0.0f, 6.0f);
								Widgets::Badge("BSA", kBsaTint);
								Widgets::Tooltip(Tr("Packed in a BSA archive."));
							}
							if (mv.isWinner) {
								ImGui::SameLine(0.0f, 6.0f);
								Widgets::Badge(Tr("in game now"), kGood);
								Widgets::Tooltip(Tr("This file wins the MO2 conflict: it is what the game loads without Krypton."));
							}
						} else if (!isMesh && entry.sourceIndex < a_snap.report.allCandidates.size()) {
							const auto& c = a_snap.report.allCandidates[entry.sourceIndex];
							if (c.isOriginal) {
								ImGui::SameLine(0.0f, 6.0f);
								Widgets::Badge(Tr("original"), kMuted);
							} else if (c.isRuntimeApplied) {
								ImGui::SameLine(0.0f, 6.0f);
								Widgets::Badge(Tr("set by BOS"), kWarn);
								Widgets::Tooltip(Tr("Base Object Swapper put this form here when the game loaded."));
							}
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

			// Where the choice is saved
			ImGui::Separator();
			int mode = a_snap.overrideMode == Override::OverrideMode::ThisBaseForm ? 1 :
			           (a_snap.overrideMode == Override::OverrideMode::CustomRule ? 2 : 0);
			const auto counts = GetScopeCounts(a_snap.report.refFormID);

			ImGui::TextColored(kMuted, "%s", Tr("Save for:"));
			ImGui::SameLine();
			if (ImGui::RadioButton(Tr("only this object"), &mode, 0)) {
				session->SetOverrideMode(Override::OverrideMode::ThisReference);
			}
			ImGui::SameLine();
			const std::string allLbl = counts.ready ? TrF("all copies (~{} nearby)##scopeAll", counts.sameBase) :
			                                          std::string(Tr("all copies##scopeAll"));
			if (ImGui::RadioButton(allLbl.c_str(), &mode, 1)) {
				session->SetOverrideMode(Override::OverrideMode::ThisBaseForm);
			}
			Widgets::Tooltip(Tr("Every object in the world that uses the same base form, not only the ones nearby."));
			ImGui::SameLine();
			ImGui::BeginDisabled(meshAxis);
			if (ImGui::RadioButton(Tr("custom BOS rule"), &mode, 2)) {
				session->SetOverrideMode(Override::OverrideMode::CustomRule);
			}
			ImGui::EndDisabled();
			Widgets::Tooltip(meshAxis ? Tr("Only for form swaps.") :
			                            Tr("Like \"all copies\", but only where the Base Object Swapper conditions you type below are true."));
			Widgets::HelpMarker(meshAxis ?
				TrF("Model choices are written to {}.", FormUtils::PathToUtf8(Runtime::ModelSwapEngine::GetPatchFilePath())).c_str() :
				TrF("Form choices are written as Base Object Swapper rules to {}.",
					FormUtils::PathToUtf8(Override::OverrideGenerator::GetOutputIniPath())).c_str());

			if (showCondInput) {
				if (a_condBuf[0] == '\0' && !a_snap.customConditions.empty()) {
					strncpy_s(a_condBuf, a_condBufSize, a_snap.customConditions.c_str(), _TRUNCATE);
				}
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::InputTextWithHint("##bosCond", Tr("BOS conditions, e.g. Location|0x... or a cell EditorID"), a_condBuf, a_condBufSize)) {
					session->SetCustomConditions(a_condBuf);
				}
			}
			if (meshAxis && a_snap.meshIndex < a_snap.meshVariants.size() && a_snap.meshVariants[a_snap.meshIndex].isWinner) {
				ImGui::TextColored(kWarn, "%s", Tr("This is the model the game uses anyway: saving removes Krypton's earlier model rule."));
			}
		}

		// ------------------------------------------------------------------------------------------
		// "Details" tab
		// ------------------------------------------------------------------------------------------
		void DrawDetailsTab(const Preview::SessionSnapshot& a_snap, const char* a_condBuf)
		{
			const auto& r = a_snap.report;
			const bool  meshAxis = a_snap.activeAxisIsMesh || a_snap.meshDirty;
			const float availH = std::max(180.0f, ImGui::GetContentRegionAvail().y - 4.0f);

			if (!ImGui::BeginChild("##detailsScroll", ImVec2(0.0f, availH))) {
				ImGui::EndChild();
				return;
			}

			if (ImGui::CollapsingHeader(Tr("What \"Save\" will write (model tab)"), ImGuiTreeNodeFlags_DefaultOpen)) {
				if (meshAxis) {
					ImGui::TextColored(kMeshTint, "%s", TrF("File: {}", FormUtils::PathToUtf8(Runtime::ModelSwapEngine::GetPatchFilePath())).c_str());
					if (a_snap.meshIndex < a_snap.meshVariants.size()) {
						const auto& v = a_snap.meshVariants[a_snap.meshIndex];
						const auto  spec = a_snap.overrideMode == Override::OverrideMode::ThisBaseForm ? r.currentBaseSpec : RefSpecOf(r);
						if (v.isWinner) {
							ImGui::TextColored(kWarn, "%s", TrF("This model already wins in MO2: saving removes the custom model rule of {}.", spec).c_str());
						} else {
							ImGui::TextWrapped("%s = %s | %s | %s", spec.c_str(), v.originalModel.c_str(),
								Assets::MeshVariantResolver::FormatSourceSpec(v).c_str(),
								Assets::MeshVariantResolver::MakePermanentModelPath(v).c_str());
						}
					}
				} else if (!r.allCandidates.empty()) {
					const auto& chosen = r.allCandidates[a_snap.currentIndex < r.allCandidates.size() ? a_snap.currentIndex : 0];
					const auto  val = Override::OverrideGenerator::ValidateAndPreview(r, chosen, a_snap.overrideMode,
						 a_snap.overrideMode == Override::OverrideMode::CustomRule ? std::string_view(a_condBuf) :
						                                                             std::string_view(a_snap.customConditions));
					ImGui::TextColored(kFormTint, "%s", TrF("File: {}", FormUtils::PathToUtf8(Override::OverrideGenerator::GetOutputIniPath())).c_str());
					if (!val.valid) {
						ImGui::TextColored(kBad, "%s", TrF("Cannot save: {}", val.error).c_str());
					} else {
						for (const auto& w : val.warnings) {
							ImGui::TextColored(kWarn, "%s", w.c_str());
						}
						ImGui::TextUnformatted(val.previewText.c_str());
					}
				} else {
					ImGui::TextColored(kMuted, "%s", Tr("Nothing to save."));
				}
			}

			if (ImGui::CollapsingHeader(Tr("Base Object Swapper rules"))) {
				if (r.appliedHistory.empty()) {
					ImGui::TextColored(kMuted, "%s", Tr("Base Object Swapper did not change this object in this session."));
				} else {
					for (std::size_t i = 0; i < r.appliedHistory.size(); ++i) {
						const auto& h = r.appliedHistory[i];
						ImGui::BulletText("%zu. %s (%s) %s", i + 1, h.displayName.c_str(), h.pluginName.c_str(), h.sourceIni.c_str());
					}
				}
				ImGui::Separator();
				if (r.matchingRules.empty()) {
					ImGui::TextColored(kGood, "%s", Tr("No *_SWAP.ini rule mentions this object."));
				} else {
					for (const auto& rule : r.matchingRules) {
						ImGui::TextColored(kWarn, "%s (%s %d) [%s]", rule.sourceIni.c_str(), Tr("line"), rule.lineNumber, rule.rawSection.c_str());
						ImGui::TextColored(kMuted, "  %s", rule.rawLine.c_str());
					}
				}
			}

			if (ImGui::CollapsingHeader(Tr("Where the model comes from (MO2 / BSA)"))) {
				const auto* index = MO2::ModIndex::GetSingleton();
				const auto* bsa = Assets::BsaIndex::GetSingleton();
				ImGui::TextColored(kMuted, "%s", TrF("{} | {} mods ({} enabled) | profile '{}'", MO2::SourceToString(index->GetSource()),
					index->GetModCount(), index->GetEnabledModCount(),
					index->GetProfileName().empty() ? std::string("?") : index->GetProfileName()).c_str());
				ImGui::TextColored(kMuted, "%s", TrF("{} archives, {} meshes, {} of them in more than one archive",
					bsa->GetArchiveCount(), bsa->GetIndexedNifCount(), bsa->GetConflictNifCount()).c_str());
				if (!a_snap.meshStatus.empty()) {
					ImGui::TextWrapped("%s", Widgets::TranslateStatus(a_snap.meshStatus).c_str());
				}
				if (!a_snap.meshVariants.empty() && ImGui::BeginTable("##assetsDetail", 3,
						ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
					ImGui::TableSetupColumn(Tr("Priority"), ImGuiTableColumnFlags_WidthFixed, 72.0f);
					ImGui::TableSetupColumn(Tr("Mod / archive"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn(Tr("Size"), ImGuiTableColumnFlags_WidthFixed, 68.0f);
					ImGui::TableHeadersRow();
					for (std::size_t i = 0; i < a_snap.meshVariants.size(); ++i) {
						const auto& v = a_snap.meshVariants[i];
						ImGui::PushID(static_cast<int>(1000 + i));
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						const auto prioLbl = v.isFromBsa ? std::format("r{}##m", v.bsaRank) : std::format("{}##m", v.priority);
						if (ImGui::Selectable(prioLbl.c_str(), i == a_snap.meshIndex && a_snap.activeAxisIsMesh, ImGuiSelectableFlags_SpanAllColumns)) {
							Queue([i]() { Session()->SelectMeshVariant(i); });
						}
						Widgets::Tooltip(FormUtils::PathToUtf8(v.realPath).c_str());
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(v.modName.c_str());
						if (v.isFromBsa) {
							ImGui::SameLine(0.0f, 6.0f);
							ImGui::TextColored(kBsaTint, "[%s]", v.bsaName.c_str());
						}
						if (v.isWinner) {
							ImGui::SameLine(0.0f, 6.0f);
							Widgets::Badge(Tr("in game now"), kGood);
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%llu KB", static_cast<unsigned long long>(v.fileSize / 1024));
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
			}

			if (ImGui::CollapsingHeader(Tr("Session log"))) {
				if (a_snap.historyEntries.empty()) {
					ImGui::TextColored(kMuted, "%s", Tr("Nothing recorded yet."));
				} else {
					for (const auto& entry : a_snap.historyEntries) {
						ImGui::TextColored(kMuted, "[%s] [%s]", entry.timestamp.c_str(), History::HistoryEventTypeToString(entry.type));
						ImGui::SameLine();
						ImGui::TextWrapped("%s", entry.description.c_str());
					}
				}
			}
			ImGui::EndChild();
		}

		// ------------------------------------------------------------------------------------------
		// "Changes" tab: every saved rule of the load order
		// ------------------------------------------------------------------------------------------
		struct SavedChangeRow
		{
			int                   axisId{ 0 };  // 1=Forms, 2=Delete, 3=Model, 4=Light, 5=VFX, 6=Material, 7=Shader, 8=Sound, 9=Position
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

		const char* AxisName(int a_axis)
		{
			switch (a_axis) {
			case 1: return Tr("Form");
			case 2: return Tr("Deleted");
			case 3: return Tr("Model");
			case 4: return Tr("Light");
			case 5: return "VFX";
			case 6: return Tr("Material");
			case 7: return Tr("Shader");
			case 8: return Tr("Sound");
			case 9: return Tr("Position");
			default: return "?";
			}
		}

		std::string ScopeTag(Runtime::EffectScope a_scope)
		{
			return std::format("[{}]", Widgets::ScopeName(static_cast<int>(a_scope)));
		}

		struct CachedSavedState
		{
			std::vector<SavedChangeRow>           rows;
			std::vector<Runtime::BackupEntry>     backups;
			std::chrono::steady_clock::time_point lastRefresh{};
			bool                                  forceRefresh{ true };

			std::size_t TotalCount() const { return rows.size(); }

			void RefreshIfDue()
			{
				const auto now = std::chrono::steady_clock::now();
				if (!forceRefresh && (now - lastRefresh) < std::chrono::milliseconds(1000)) {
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

				auto finalizeRow = [&](SavedChangeRow& a_row) {
					const std::string normBm = Runtime::BookmarkManager::NormalizeBookmarkKey(a_row.bookmarkKey);
					if (const auto it = bmMap.find(normBm); it != bmMap.end()) {
						const auto& bm = it->second;
						a_row.hasBookmark = true;
						a_row.cellLabel = bm.cellName.empty() ? bm.cellSpec : bm.cellName;
						a_row.bookmarkTooltip = TrF("Cell: {}\nYou stood at ({:.0f}, {:.0f}, {:.0f})\nSaved: {}", a_row.cellLabel,
							bm.playerX, bm.playerY, bm.playerZ, bm.savedAt.empty() ? "-" : bm.savedAt);
					} else {
						a_row.hasBookmark = false;
						a_row.cellLabel = "-";
					}
					a_row.searchBlobLower = FormUtils::ToLower(std::string(AxisName(a_row.axisId)) + " " + a_row.targetLabel + " " +
					                                           a_row.ruleSummary + " " + a_row.bookmarkKey + " " + a_row.cellLabel);
					rows.push_back(std::move(a_row));
				};

				for (const auto& br : bosRules) {
					SavedChangeRow r;
					r.axisId = br.isDeleteTransform ? 2 : 1;
					r.typeColor = br.isDeleteTransform ? kBad : kFormTint;
					r.targetLabel = br.lhsSpec;
					r.targetTooltip = TrF("File: Data\\zz_Krypton_SWAP.ini {}\nObject: {}\nValue: {}{}", br.section, br.lhsSpec, br.rhsSpec,
						br.comment.empty() ? std::string() : "\n" + br.comment);
					r.ruleSummary = br.isDeleteTransform ? (br.comment.empty() ? std::string(Tr("hidden from the world")) : br.comment) :
					                                       std::format("-> {}", FormUtils::IEquals(br.section, "[Transforms]") ? br.rhsSpec : br.TargetSpec());
					r.bookmarkKey = br.lhsSpec;
					if (FormUtils::IEquals(br.section, "[References]") && !br.isDeleteTransform) {
						r.refSpecToSelect = br.lhsSpec;
					}
					r.onRevert = [sec = br.section, lhs = br.lhsSpec, isDel = br.isDeleteTransform]() {
						Session()->RevertSavedBosRule(sec, lhs, isDel);
					};
					finalizeRow(r);
				}
				for (const auto& mr : meshRules) {
					SavedChangeRow r;
					r.axisId = 3;
					r.typeColor = kMeshTint;
					r.targetLabel = std::format("{} [{}]", mr.spec, mr.byReference ? Tr("only this object") : Tr("all copies of this base"));
					r.targetTooltip = TrF("Original model: {}\nFrom mod: {}\nLoaded file: {}", mr.originalModel, mr.sourceMod, mr.targetModel);
					r.ruleSummary = TrF("model from {}", mr.sourceMod);
					r.bookmarkKey = mr.spec;
					if (mr.byReference) r.refSpecToSelect = mr.spec;
					r.onRevert = [id = mr.formID, byRef = mr.byReference]() { Session()->RevertSavedMeshRule(id, byRef); };
					finalizeRow(r);
				}
				for (const auto& lr : lightRules) {
					SavedChangeRow r;
					r.axisId = 4;
					r.typeColor = kWarn;
					r.targetLabel = std::format("{} {}", lr.displayName, ScopeTag(lr.scope));
					r.targetTooltip = TrF("Key: {}\nLight points: {}", lr.key, lr.emitters.size());
					if (!lr.emitters.empty()) {
						const auto& em = lr.emitters.front();
						r.hasColor = true;
						r.colorR = em.colorR;
						r.colorG = em.colorG;
						r.colorB = em.colorB;
						r.ruleSummary = TrF("{} light(s), brightness {:.1f}, radius {:.0f}", lr.emitters.size(), em.intensity, em.radius);
					}
					r.bookmarkKey = lr.key;
					if (lr.scope == Runtime::EffectScope::Reference) r.refSpecToSelect = lr.key;
					r.onRevert = [sc = lr.scope, ky = lr.key]() { Session()->RevertSavedLightRule(sc, ky); };
					finalizeRow(r);
				}
				for (const auto& vr : vfxRules) {
					SavedChangeRow r;
					r.axisId = 5;
					r.typeColor = kGood;
					r.targetLabel = std::format("{} {}", vr.displayName, ScopeTag(vr.scope));
					r.targetTooltip = TrF("Key: {}", vr.key);
					r.ruleSummary = TrF("{} effect(s): {}", vr.attachments.size(), vr.attachments.empty() ? "" : vr.attachments.front().name);
					r.bookmarkKey = vr.key;
					if (vr.scope == Runtime::EffectScope::Reference) r.refSpecToSelect = vr.key;
					r.onRevert = [sc = vr.scope, ky = vr.key]() { Session()->RevertSavedVfxRule(sc, ky); };
					finalizeRow(r);
				}
				for (const auto& mr : matRules) {
					SavedChangeRow r;
					r.axisId = 6;
					r.typeColor = kAccent;
					r.targetLabel = std::format("{} {}", mr.displayName, ScopeTag(mr.scope));
					r.targetTooltip = TrF("Key: {}", mr.key);
					r.ruleSummary = TrF("{} part(s) changed", mr.parts.size());
					r.bookmarkKey = mr.key;
					if (mr.scope == Runtime::EffectScope::Reference) r.refSpecToSelect = mr.key;
					r.onRevert = [sc = mr.scope, ky = mr.key]() { Session()->RevertSavedMaterialRule(sc, ky); };
					finalizeRow(r);
				}
				for (const auto& sr : shaderRules) {
					SavedChangeRow r;
					r.axisId = 7;
					r.typeColor = kFormTint;
					r.targetLabel = std::format("{} {}", sr.displayName, ScopeTag(sr.scope));
					r.targetTooltip = TrF("Key: {}", sr.key);
					r.ruleSummary = TrF("{} shader(s): {}", sr.shaders.size(), sr.shaders.empty() ? "" : sr.shaders.front().shaderName);
					r.bookmarkKey = sr.key;
					if (sr.scope == Runtime::EffectScope::Reference) r.refSpecToSelect = sr.key;
					r.onRevert = [sc = sr.scope, ky = sr.key]() { Session()->RevertSavedShaderRule(sc, ky); };
					finalizeRow(r);
				}
				for (const auto& sn : soundRules) {
					SavedChangeRow r;
					r.axisId = 8;
					r.typeColor = kWarn;
					r.targetLabel = std::format("{} {}", sn.displayName, ScopeTag(sn.scope));
					r.targetTooltip = TrF("Key: {}", sn.key);
					r.ruleSummary = TrF("{} sound(s): {}", sn.sounds.size(), sn.sounds.empty() ? "" : sn.sounds.front().soundName);
					if (sn.muteOriginal) {
						r.ruleSummary += std::string(". ") + Tr("Own sound silenced");
					}
					r.bookmarkKey = sn.key;
					if (sn.scope == Runtime::EffectScope::Reference) r.refSpecToSelect = sn.key;
					r.onRevert = [sc = sn.scope, ky = sn.key]() { Session()->RevertSavedSoundRule(sc, ky); };
					finalizeRow(r);
				}
				for (const auto& tr : transRules) {
					SavedChangeRow r;
					r.axisId = 9;
					r.typeColor = kAccent;
					r.targetLabel = std::format("{} ({})", tr.displayName, tr.refSpec);
					r.targetTooltip = TrF("Position: ({:.1f}, {:.1f}, {:.1f})\nRotation: ({:.1f}, {:.1f}, {:.1f})", tr.posX, tr.posY, tr.posZ,
						tr.rotX, tr.rotY, tr.rotZ);
					r.ruleSummary = TrF("scale {:.2f}{}{}", tr.scale, tr.staticLock ? Tr(", physics frozen") : "",
						tr.disableCollision ? Tr(", no collision") : "");
					r.bookmarkKey = tr.refSpec;
					r.refSpecToSelect = tr.refSpec;
					r.onRevert = [sp = tr.refSpec]() { Session()->RevertSavedTransformRule(sp); };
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

		void DrawSavedRulesSubTab(const Preview::SessionSnapshot& a_snap, CachedSavedState& a_cache)
		{
			static char s_search[96]{};
			static int  s_filter = 0;

			Widgets::SearchBox("##chgSearch", s_search, sizeof(s_search), Tr("Search by name, FormID, cell..."),
				std::max(140.0f, ImGui::GetContentRegionAvail().x - 330.0f));
			ImGui::SameLine(0.0f, 5.0f);
			std::string comboItems = std::string(Tr("All types")) + '\0';
			for (int a = 1; a <= 9; ++a) {
				comboItems += AxisName(a);
				comboItems += '\0';
			}
			ImGui::SetNextItemWidth(120.0f);
			ImGui::Combo("##chgAxis", &s_filter, comboItems.c_str());
			ImGui::SameLine(0.0f, 5.0f);
			if (ImGui::SmallButton(Tr("Clean up files##chgClean"))) {
				Queue([]() {
					auto             list = Preview::PreviewSession::UnusedMeshes();
					std::scoped_lock lk(s_unusedLock);
					s_unused = std::move(list);
				});
			}
			{
				std::optional<std::vector<Assets::MeshVariantResolver::Orphan>> found;
				{
					std::scoped_lock lk(s_unusedLock);
					found.swap(s_unused);
				}
				if (found) {
					std::string mine, foreign;
					std::size_t nMine = 0, nForeign = 0;
					for (const auto& o : *found) {
						auto&       text = o.ours ? mine : foreign;
						const auto  n = ++(o.ours ? nMine : nForeign);
						if (n <= 10) {
							text += std::format("\n{}  ({:.1f} KB)", FormUtils::PathToUtf8(o.real), static_cast<double>(o.size) / 1024.0);
						} else if (n == 11) {
							text += "\n...";
						}
					}
					if (!Runtime::ModelSwapEngine::GetSingleton()->RulesKnown()) {
						Widgets::Notify(Tr("Nothing is deleted: the saved model rules were not read, so it is not known which files are needed."));
					} else if (nMine == 0) {
						Widgets::Notify(nForeign == 0 ? std::string(Tr("No unused model files.")) :
						                                TrF("Nothing to delete: the {} unused model file(s) lie in other mods and are left alone.", nForeign));
					} else {
						auto body = TrF("No saved rule uses these {} model copies in Krypton's own folders:", nMine) + mine;
						if (nForeign > 0) {
							body += "\n\n" + TrF("{} more lie in other mods and are left alone:", nForeign) + foreign;
						}
						Widgets::Ask(Tr("Delete unused model files?"), body,
							{ Widgets::DialogChoice{ Tr("Delete files"), []() { Queue([]() { Session()->CleanupUnusedPermanentMeshes(); }); }, true, false } });
					}
				}
			}
			Widgets::Tooltip(Tr("Delete model copies that Krypton made earlier but no rule uses any more."));
			ImGui::SameLine(0.0f, 4.0f);
			if (ImGui::SmallButton(Tr("Refresh##chg"))) {
				a_cache.forceRefresh = true;
			}

			const auto        query = Widgets::ParseQuery(s_search);
			const float       tableH = std::max(160.0f, ImGui::GetContentRegionAvail().y - 26.0f);
			constexpr auto    flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
			                       ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
			int displayed = 0;
			if (ImGui::BeginTable("##savedChangesTbl", 5, flags, ImVec2(0.0f, tableH))) {
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableSetupColumn(Tr("Type"), ImGuiTableColumnFlags_WidthFixed, 70.0f);
				ImGui::TableSetupColumn(Tr("Object"), ImGuiTableColumnFlags_WidthStretch, 0.95f);
				ImGui::TableSetupColumn(Tr("Where"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
				ImGui::TableSetupColumn(Tr("What"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 190.0f);
				ImGui::TableHeadersRow();

				for (int i = 0; i < static_cast<int>(a_cache.rows.size()); ++i) {
					const auto& row = a_cache.rows[i];
					if (s_filter != 0 && row.axisId != s_filter) continue;
					if (!query.Empty() && Widgets::MatchScore(row.searchBlobLower, query) < 0) continue;

					++displayed;
					ImGui::PushID(i);
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextColored(row.typeColor, "%s", AxisName(row.axisId));
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(row.targetLabel.c_str());
					Widgets::Tooltip(row.targetTooltip.c_str());
					ImGui::TableNextColumn();
					ImGui::TextColored(row.hasBookmark ? Theme::kTabTextActive : kMuted, "%s", row.cellLabel.c_str());
					Widgets::Tooltip(row.hasBookmark ? row.bookmarkTooltip.c_str() :
					                                   Tr("Krypton does not know where this was made (save the change again to remember the place)."));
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
						if (ImGui::SmallButton(Tr("Go there"))) {
							Queue([ky = row.bookmarkKey]() { Session()->TeleportToRule(ky); });
						}
						ImGui::PopStyleColor(2);
						Widgets::Tooltip(TrF("Teleport to the place where this change was made.\n{}", row.bookmarkTooltip).c_str());
						ImGui::SameLine(0.0f, 3.0f);
					}
					if (!row.refSpecToSelect.empty()) {
						if (ImGui::SmallButton(Tr("Select"))) {
							InspectorUI::GuardedSwitch(a_snap, [sp = row.refSpecToSelect]() { Session()->InspectByRefSpec(sp); });
						}
						Widgets::Tooltip(Tr("Open this object in the panel (it must be loaded nearby)."));
						ImGui::SameLine(0.0f, 3.0f);
					}
					if (Widgets::DangerButton(Tr("Remove"), ImVec2(0, 0), true)) {
						auto fn = row.onRevert;
						Widgets::Confirm(Tr("Remove this saved change?"),
							TrF("{}: {}\n{}\n\nThe object goes back to how it looks without this rule.", AxisName(row.axisId), row.targetLabel,
								row.ruleSummary),
							Tr("Remove"), [fn, &a_cache]() {
								a_cache.forceRefresh = true;
								Queue([fn]() {
									if (fn) fn();
								});
							});
					}
					Widgets::Tooltip(Tr("Delete this rule from Krypton's files (asks first)."));
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
			if (displayed == 0) {
				ImGui::TextColored(kMuted, "%s", a_cache.rows.empty() ? Tr("No saved changes yet.") : Tr("Nothing matches the filter."));
			}
		}

		void DrawBackupsSubTab(CachedSavedState& a_cache)
		{
			static int                   s_bkpFilter = 0;
			static constexpr const char* kPrefixValues[] = { "", "zz_Krypton_SWAP", "Krypton_Meshes", "Krypton_Transforms",
				"Krypton_Lights", "Krypton_Vfx", "Krypton_Materials", "Krypton_Shaders", "Krypton_Sounds", "Krypton_Items", "Krypton_Library",
				"Krypton_Bookmarks" };
			const std::string labels = std::string(Tr("All files")) + '\0' +
			                           "zz_Krypton_SWAP.ini\0Krypton_Meshes.ini\0Krypton_Transforms.json\0Krypton_Lights.json\0"
			                           "Krypton_Vfx.json\0Krypton_Materials.json\0Krypton_Shaders.json\0Krypton_Sounds.json\0"
			                           "Krypton_Items.json\0Krypton_Library.json\0Krypton_Bookmarks.json\0";
			ImGui::SetNextItemWidth(200.0f);
			ImGui::Combo("##bkpPrefFilt", &s_bkpFilter, labels.c_str(), static_cast<int>(std::size(kPrefixValues)));
			ImGui::SameLine(0.0f, 6.0f);
			if (ImGui::SmallButton(Tr("Keep only the 15 newest##bkpPrune"))) {
				Widgets::Confirm(Tr("Delete old backups?"), Tr("For every rule file only the 15 newest backups are kept; older ones are deleted."),
					Tr("Delete old"), [&a_cache]() {
						a_cache.forceRefresh = true;
						Queue([]() { Session()->PruneOldBackups(); });
					});
			}
			ImGui::SameLine(0.0f, 4.0f);
			if (ImGui::SmallButton(Tr("Refresh##bkpRef"))) {
				a_cache.forceRefresh = true;
			}
			ImGui::TextColored(kMuted, "%s", Tr("Krypton backs up a rule file every time it changes it. Restoring backs up the current file first."));

			const std::string wantPrefix = kPrefixValues[std::clamp(s_bkpFilter, 0, static_cast<int>(std::size(kPrefixValues)) - 1)];
			const float       tableH = std::max(150.0f, ImGui::GetContentRegionAvail().y - 26.0f);
			constexpr auto    flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
			int               shown = 0;
			if (ImGui::BeginTable("##backupsTbl", 4, flags, ImVec2(0.0f, tableH))) {
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableSetupColumn(Tr("File"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableSetupColumn(Tr("Saved"), ImGuiTableColumnFlags_WidthFixed, 140.0f);
				ImGui::TableSetupColumn(Tr("Size"), ImGuiTableColumnFlags_WidthFixed, 64.0f);
				ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 96.0f);
				ImGui::TableHeadersRow();
				for (int i = 0; i < static_cast<int>(a_cache.backups.size()); ++i) {
					const auto& b = a_cache.backups[i];
					if (!wantPrefix.empty() && !FormUtils::IEquals(b.prefix, wantPrefix)) continue;
					++shown;
					ImGui::PushID(50000 + i);
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(b.targetDisplay.c_str());
					Widgets::Tooltip(b.fileName.c_str());
					ImGui::TableNextColumn();
					ImGui::TextColored(kMuted, "%s", b.timestampLabel.empty() ? "-" : b.timestampLabel.c_str());
					ImGui::TableNextColumn();
					ImGui::TextColored(kMuted, "%.1f KB", static_cast<double>(b.sizeBytes) / 1024.0);
					ImGui::TableNextColumn();
					if (ImGui::SmallButton(Tr("Restore"))) {
						Widgets::Confirm(Tr("Restore this backup?"),
							TrF("{} will be replaced by the version from {}. The current file is backed up first.", b.targetDisplay, b.timestampLabel),
							Tr("Restore"), [path = b.filePath, pref = b.prefix, &a_cache]() {
								a_cache.forceRefresh = true;
								Queue([path, pref]() { Session()->RestoreBackup(path, pref); });
							});
					}
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
			if (shown == 0) {
				ImGui::TextColored(kMuted, "%s", Tr("No backups for this filter."));
			}
		}

		// Changes of mods that do not show because another mod changes the same thing.
		void DrawModConflicts()
		{
			const auto list = Building::ProjectRules::Conflicts();
			if (list.empty()) {
				return;
			}
			ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
			const bool open = ImGui::CollapsingHeader(TrF("Overridden by another mod: {}###chgConflicts", list.size()).c_str());
			ImGui::PopStyleColor();
			if (!open) {
				return;
			}
			ImGui::PushTextWrapPos(0.0f);
			for (const auto& c : list) {
				const auto kind = c.kind == "vfx" ? TrN("VFX") : c.kind == "item" ? TrN("item stats") : c.kind == "clone" ? TrN("new item") : c.kind == "loot" ? TrN("loot") : c.kind == "swap" ? TrN("swapped object") : c.kind.c_str();
				Widgets::BulletWrapped(TrF("{} ({}): \"{}\" is used, \"{}\" is not.", c.name, Tr(kind), c.used, c.ignored));
			}
			ImGui::PopTextWrapPos();
		}

		void DrawMissingModels()
		{
			const auto list = Runtime::ModelSwapEngine::GetSingleton()->MissingModels();
			if (list.empty()) {
				return;
			}
			ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
			const bool open = ImGui::CollapsingHeader(TrF("Swapped models without a file: {}###chgMissing", list.size()).c_str());
			ImGui::PopStyleColor();
			if (!open) {
				return;
			}
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(kMuted, "%s", Tr("The original model is shown. Krypton makes the file again at the next game start if the mod it came from is still there."));
			for (const auto& m : list) {
				Widgets::BulletWrapped("meshes\\" + m);
			}
			ImGui::PopTextWrapPos();
		}

		void DrawChangesTab(const Preview::SessionSnapshot& a_snap)
		{
			auto& cache = GetSavedChangesCache();
			cache.RefreshIfDue();
			DrawModConflicts();
			DrawMissingModels();
			if (ImGui::BeginTabBar("##changesSubTabs")) {
				if (ImGui::BeginTabItem(TrF("Saved changes ({})###chgRulesSub", cache.TotalCount()).c_str())) {
					DrawSavedRulesSubTab(a_snap, cache);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem(TrF("Backups ({})###chgBkpSub", cache.backups.size()).c_str())) {
					DrawBackupsSubTab(cache);
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}
		}

		// ------------------------------------------------------------------------------------------
		// Tabs
		// ------------------------------------------------------------------------------------------
		void HandleHotkeys(const Preview::SessionSnapshot& a_snap)
		{
			const ImGuiIO& io = ImGui::GetIO();
			if (io.WantTextInput || Widgets::IsDialogOpen() || OverlayRenderer::GetSingleton()->IsFreeLook()) {
				return;
			}
			// Esc: an open list or menu first, then out of building or items, then the panel (which asks when something is
			// unsaved). The object in hand and the save window have an Esc of their own.
			if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !Building::BuildMode::GetSingleton()->IsActive() && !BuildSave::IsOpen() &&
				!DataPlaceUI::IsOpen() && !ProjectUI::IsOpen() && !ImGui::IsAnyMouseDown()) {
				if (ImGui::GetCurrentContext()->OpenPopupStack.Size > 0) {
					ImGui::ClosePopupToLevel(ImGui::GetCurrentContext()->OpenPopupStack.Size - 1, true);
				} else if (auto* reg = PanelRegistry::GetSingleton(); reg->Back()) {
					reg->GoBack();
				} else if (reg->CurrentMode() != PanelRegistry::Mode::Properties) {
					reg->ToProperties(false);
				} else {
					InspectorUI::RequestClose();
				}
				return;
			}
			if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) {
				if (DirtyCount(a_snap) > 0) {
					Queue([]() { Session()->SaveAllDirty(); });
				}
				if (ItemPanel::Unsaved()) {
					ItemPanel::Save();
				}
			}
			const bool buildKeys = Building::BuildMode::GetSingleton()->IsActive();  // build mode handles undo itself
			if (!buildKeys && io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z, false) && a_snap.canUndoEdit) {
				Queue([]() { Session()->UndoEdit(); });
			}
			if (!buildKeys && io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_Y, false) || (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z, false))) &&
				a_snap.canRedoEdit) {
				Queue([]() { Session()->RedoEdit(); });
			}
			if (!Settings::GetSingleton()->Get().gizmoHotkeys || io.KeyCtrl || Building::BuildMode::GetSingleton()->IsActive()) {
				return;
			}
			auto* gizmo = TransformGizmo::GetSingleton();
			if (ImGui::IsKeyPressed(ImGuiKey_W, false)) gizmo->SetMode(TransformGizmo::GizmoMode::Move);
			if (ImGui::IsKeyPressed(ImGuiKey_E, false)) gizmo->SetMode(TransformGizmo::GizmoMode::Rotate);
			if (ImGui::IsKeyPressed(ImGuiKey_R, false)) gizmo->SetMode(TransformGizmo::GizmoMode::Scale);
			if (ImGui::IsKeyPressed(ImGuiKey_Q, false)) gizmo->SetMode(TransformGizmo::GizmoMode::Off);
		}

		void HandleCloseRequest(const Preview::SessionSnapshot& a_snap)
		{
			if (!s_closeRequested.exchange(false) || Widgets::IsDialogOpen()) {
				return;
			}
			if (ItemPanel::Unsaved()) {  // these first: they would act until the game ends and then be lost
				Widgets::Ask(Tr("Close with unsaved changes?"), Tr("Your changes of items (stats, names, new items, loot) are not saved. Without saving they are taken back."),
					{ Widgets::DialogChoice{ Tr("Save and close"), []() {
						  if (ItemPanel::Save()) {
							  Queue([]() { InspectorUI::RequestClose(); });  // the selected object may have something unsaved too
						  }
					  }, false, true },
						Widgets::DialogChoice{ Tr("Close without saving"), []() {
							 ItemPanel::Discard();
							 Queue([]() { InspectorUI::RequestClose(); });
						 }, true, false } });
				return;
			}
			if (!InspectorUI::HasUnsaved(a_snap)) {
				Queue([]() { Session()->ClosePanel(); });
				return;
			}
			Widgets::Ask(Tr("Close with unsaved changes?"),
				TrF("\"{}\" has unsaved previews ({}). Closing the panel throws them away.", a_snap.report.objectDisplayName, DirtyList(a_snap)),
				{ Widgets::DialogChoice{ Tr("Save and close"), []() {
					  Queue([]() {
						  Session()->SaveAllDirty();
						  Queue([]() { Session()->ClosePanel(); });
					  });
				  }, false, true },
					Widgets::DialogChoice{ Tr("Close without saving"), []() { Queue([]() { Session()->ClosePanel(); }); }, true, false } });
		}

		void TrackRecent(const Preview::SessionSnapshot& a_snap)
		{
			static RE::FormID s_last = 0;
			if (!a_snap.active || a_snap.report.refFormID == 0 || a_snap.report.refFormID == s_last) {
				return;
			}
			s_last = a_snap.report.refFormID;
			if ((s_last >> 24) != 0xFF) {
				Settings::GetSingleton()->AddRecentRef(RefSpecOf(a_snap.report), a_snap.report.objectDisplayName);
			}
		}
	}

	// ==============================================================================================

	bool InspectorUI::HasUnsaved(const Preview::SessionSnapshot& a_snap)
	{
		return a_snap.active && DirtyCount(a_snap) > 0;
	}

	void InspectorUI::RequestClose()
	{
		s_closeRequested.store(true);
	}

	void InspectorUI::GuardedSwitch(const Preview::SessionSnapshot& a_snap, std::function<void()> a_switch)
	{
		if (Widgets::IsDialogOpen()) {
			return;
		}
		if (!HasUnsaved(a_snap)) {
			if (a_switch) a_switch();
			return;
		}
		Widgets::Ask(Tr("Unsaved changes"),
			TrF("\"{}\" has unsaved previews ({}). Choosing another object throws them away.", a_snap.report.objectDisplayName, DirtyList(a_snap)),
			{ Widgets::DialogChoice{ Tr("Save and continue"), [a_switch]() {
				  Queue([a_switch]() {
					  Session()->SaveAllDirty();
					  if (a_switch) a_switch();
				  });
			  }, false, true },
				Widgets::DialogChoice{ Tr("Discard and continue"), a_switch, true, false } });
	}

	// ==============================================================================================
	// Layout: top bar (menus + toolbar), left dock, right dock (inspector), bottom bar (actions +
	// status). The middle of the screen stays free for picking objects and dragging the gizmo.
	// ==============================================================================================

	namespace
	{
		// Per-frame values the registered panels read (computed once in Render).
		struct FrameData
		{
			ObjectOverview::ObjectEffectCounts fx{};
			int                                totalSaved{ 0 };
			std::size_t                        backupCount{ 0 };
		};
		FrameData s_frame;
		char      s_condBuf[256]{};
		bool      s_dockSizeDirty{ false };

		bool FxDirty(const Preview::SessionSnapshot& a_s)
		{
			return a_s.lightDirty || a_s.vfxDirty || a_s.matDirty || a_s.shaderDirty || a_s.soundDirty;
		}

		void RegisterBuiltins()
		{
			static bool s_done = false;
			if (s_done) {
				return;
			}
			s_done = true;
			auto* reg = PanelRegistry::GetSingleton();

			// ---- Sections of the properties mode ----
			reg->Add({ .id = "StartTab", .group = TrN("Krypton"), .title = TrN("Start"), .order = 10, .needs = PanelNeeds::NoTarget,
				.draw = [](const PanelContext& c) { DrawStart(c.snap); } });

			reg->Add({ .id = "ObjectFxTab", .group = TrN("Object"), .title = TrN("Overview"), .tooltip = TrN("Everything Krypton changes on this object, in one list."),
				.order = 100, .needs = PanelNeeds::Target,
				.badge = [](const PanelContext&) { return s_frame.fx.total; },
				.dirty = [](const PanelContext& c) { return DirtyCount(c.snap) > 0; },
				.draw = [](const PanelContext& c) { ObjectOverview::DrawObjectOverviewTab(c.snap); } });
			reg->Add({ .id = "VariantsTab", .group = TrN("Object"), .title = TrN("Model"), .tooltip = TrN("Swap the object for another form, or use another mod's model."),
				.order = 200, .needs = PanelNeeds::Target,
				.badge = [](const PanelContext&) { return s_frame.fx.variants; },
				.dirty = [](const PanelContext& c) { return c.snap.isDirty || c.snap.meshDirty; },
				.draw = [](const PanelContext& c) { DrawVariantsTab(c.snap, s_condBuf, sizeof(s_condBuf)); } });
			reg->Add({ .id = "TransformTab", .group = TrN("Object"), .title = TrN("Position"), .tooltip = TrN("Move, rotate and scale; freeze physics; collision."),
				.order = 300, .needs = PanelNeeds::Target,
				.badge = [](const PanelContext&) { return s_frame.fx.transform; },
				.dirty = [](const PanelContext& c) { return c.snap.transDirty; },
				.draw = [](const PanelContext& c) { EffectsTabs::DrawTransformTab(c.snap); } });

			reg->Add({ .id = "MaterialTab", .group = TrN("Appearance"), .title = TrN("Material"), .tooltip = TrN("Glow, shine, transparency or hide parts of the model."),
				.order = 400, .needs = PanelNeeds::Target,
				.badge = [](const PanelContext&) { return s_frame.fx.material; },
				.dirty = [](const PanelContext& c) { return c.snap.matDirty; },
				.draw = [](const PanelContext& c) { EffectsTabs::DrawMaterialsTab(c.snap); } });
			reg->Add({ .id = "TexturesTab", .group = TrN("Appearance"), .title = TrN("Textures"), .tooltip = TrN("Replace the images (textures) of the model's parts."),
				.order = 450, .needs = PanelNeeds::Target,
				.badge = [](const PanelContext& c) {
					int n = 0;
					for (const auto& p : c.snap.activeMaterial.parts) n += p.HasTextures() ? 1 : 0;
					return n;
				},
				.dirty = [](const PanelContext& c) { return c.snap.matDirty; },
				.draw = [](const PanelContext& c) { EffectsTabs::DrawTexturesTab(c.snap); } });

			reg->Add({ .id = "LightTab", .group = TrN("Effects"), .title = TrN("Light"), .tooltip = TrN("Add ENB / particle lights to the object."),
				.order = 500, .needs = PanelNeeds::Target,
				.badge = [](const PanelContext&) { return s_frame.fx.light; },
				.dirty = [](const PanelContext& c) { return c.snap.lightDirty; },
				.draw = [](const PanelContext& c) { EffectsTabs::DrawEnbLightTab(c.snap); } });
			reg->Add({ .id = "VfxTab", .group = TrN("Effects"), .title = TrN("VFX"), .tooltip = TrN("Attach visual effects (fire, smoke, magic...) from any .nif."),
				.order = 600, .needs = PanelNeeds::Target,
				.badge = [](const PanelContext&) { return s_frame.fx.vfx; },
				.dirty = [](const PanelContext& c) { return c.snap.vfxDirty; },
				.draw = [](const PanelContext& c) { EffectsTabs::DrawVfxTab(c.snap); } });
			reg->Add({ .id = "ShaderTab", .group = TrN("Effects"), .title = TrN("Shader"), .tooltip = TrN("Overlay game effect shaders (burning, frost, ghost...)."),
				.order = 700, .needs = PanelNeeds::Target,
				.badge = [](const PanelContext&) { return s_frame.fx.shader; },
				.dirty = [](const PanelContext& c) { return c.snap.shaderDirty; },
				.draw = [](const PanelContext& c) { EffectsTabs::DrawShadersTab(c.snap); } });
			reg->Add({ .id = "SoundTab", .group = TrN("Effects"), .title = TrN("Sound"), .tooltip = TrN("Play sounds from the object in 3D."),
				.order = 800, .needs = PanelNeeds::Target,
				.badge = [](const PanelContext&) { return s_frame.fx.sound; },
				.dirty = [](const PanelContext& c) { return c.snap.soundDirty; },
				.draw = [](const PanelContext& c) { EffectsTabs::DrawSoundsTab(c.snap); } });

			reg->Add({ .id = "DetailsTab", .group = TrN("Krypton"), .title = TrN("Details"), .tooltip = TrN("Technical information: rule files, BOS, MO2 sources, log."),
				.order = 900, .needs = PanelNeeds::Target, .place = PanelPlace::More,
				.draw = [](const PanelContext& c) { DrawDetailsTab(c.snap, s_condBuf); } });
			reg->Add({ .id = "ChangesTab", .group = TrN("Krypton"), .title = TrN("Changes"), .tooltip = TrN("Everything Krypton has saved in this load order."),
				.order = 950, .place = PanelPlace::More,
				.badge = [](const PanelContext&) { return s_frame.totalSaved; },
				.draw = [](const PanelContext& c) { DrawChangesTab(c.snap); } });

			ItemPanel::Register();                    // Item: stats, clones, loot lists, recipes
			Diagnostics::RegisterDiagnosticsPanels();  // Files, Mod rules, Cell check
			RegisterViewModePanels();                 // View modes (a window) + toolbar button
			RegisterBuildPanels();                    // Building mode + the project in the toolbar

			// ---- Toolbar ----
			reg->AddToolbar({ .id = "mode", .align = ToolbarAlign::Left, .order = 10,
				.draw = [](const PanelContext&) {
					auto*      r = PanelRegistry::GetSingleton();
					const auto mode = r->CurrentMode();
					using Mode = PanelRegistry::Mode;
					const auto button = [](const char* a_label, bool a_on) { return a_on ? Widgets::PrimaryButton(a_label) : ImGui::Button(a_label); };
					const auto show = []() { Settings::GetSingleton()->Edit().rightDockOpen = true; };
					if (button(Tr("Properties##mode"), mode == Mode::Properties)) {
						r->ToProperties(false);
						show();
					}
					Widgets::Tooltip(Tr("Click an object in the world and change it: light, sound, material, position..."));
					ImGui::SameLine(0.0f, 2.0f);
					if (button(Tr("Building##mode"), mode == Mode::Build)) {
						r->ToBuild();
						show();
					}
					Widgets::Tooltip(Tr("Build: pick an object in the catalog and place it in the world."));
					ImGui::SameLine(0.0f, 2.0f);
					const bool unsaved = ItemPanel::Unsaved();
					if (button(std::format("{}{}###itemsMode", Tr("Items"), unsaved ? " *" : "").c_str(), mode == Mode::Items)) {
						r->ToItems(false);
						show();
					}
					Widgets::Tooltip(unsaved ? Tr("Item changes are not saved yet.") :
					                           Tr("Stats of weapons, armor and other items; new items cloned from them; loot lists and recipes."));
				} });
			reg->AddToolbar({ .id = "pick", .align = ToolbarAlign::Left, .order = 100,
				.draw = [](const PanelContext& c) {
					if (ImGui::Button(Tr("Pick under crosshair##tb"))) {
						InspectorUI::GuardedSwitch(c.snap, []() { Queue([]() { Session()->InspectUnderCrosshair(); }); });
					}
					Widgets::Tooltip(Tr("Selects the object in the middle of the screen (where the crosshair points)."));
				} });
			reg->AddToolbar({ .id = "history", .align = ToolbarAlign::Left, .order = 200,
				.draw = [](const PanelContext& c) {
					const auto& s = c.snap;
					ImGui::BeginDisabled(!s.canUndoEdit);
					if (ImGui::Button(Tr("Undo##edit"))) {
						Queue([]() { Session()->UndoEdit(); });
					}
					ImGui::EndDisabled();
					Widgets::Tooltip(s.canUndoEdit ? TrF("Undo: {} (Ctrl+Z)", Widgets::TranslateStatus(s.undoEditLabel)).c_str() :
					                                 Tr("Nothing to undo yet. Saves, removals, gizmo moves and deletes can be undone (Ctrl+Z)."));
					ImGui::SameLine(0.0f, 4.0f);
					ImGui::BeginDisabled(!s.canRedoEdit);
					if (ImGui::Button(Tr("Redo##edit"))) {
						Queue([]() { Session()->RedoEdit(); });
					}
					ImGui::EndDisabled();
					if (s.canRedoEdit) {
						Widgets::Tooltip(TrF("Redo: {} (Ctrl+Y)", Widgets::TranslateStatus(s.redoEditLabel)).c_str());
					}
				} });
			reg->AddToolbar({ .id = "navigate", .align = ToolbarAlign::Left, .order = 300,
				.draw = [](const PanelContext& c) {
					const auto* bm = Runtime::BookmarkManager::GetSingleton();
					if (bm->HasReturnLocation()) {
						if (ImGui::Button(Tr("Go back##globalRet"))) {
							Queue([]() { Session()->TeleportBack(); });
						}
						Widgets::Tooltip(TrF("Teleport back to where you were before the last jump: {}", bm->GetReturnLocationLabel()).c_str());
						ImGui::SameLine();
					}
					if (c.snap.canUndoDelete) {
						if (ImGui::Button(Tr("Restore deleted##globalUndoDel"))) {
							Queue([]() { Session()->UndoLastDelete(); });
						}
						Widgets::Tooltip(TrF("Brings back the last object you deleted: {}", c.snap.lastDeletedLabel).c_str());
						ImGui::SameLine();
					}
					ImGui::NewLine();
				} });

			// Right side: show / hide the docks, close.
			auto dockToggle = [](const char* a_label, bool& a_open, const char* a_tip) {
				ImGui::PushStyleColor(ImGuiCol_Button, a_open ? ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive) : ImGui::GetStyleColorVec4(ImGuiCol_Button));
				if (ImGui::Button(a_label)) {
					a_open = !a_open;
					Settings::GetSingleton()->SaveAsync();
				}
				ImGui::PopStyleColor();
				Widgets::Tooltip(a_tip);
			};
			reg->AddToolbar({ .id = "docks", .align = ToolbarAlign::Right, .order = 100,
				.width = [](const PanelContext&) {
					const float pad = ImGui::GetStyle().FramePadding.x * 2.0f;
					return ImGui::CalcTextSize(Tr("Lists##dockL"), nullptr, true).x + ImGui::CalcTextSize(Tr("Inspector##dockR"), nullptr, true).x +
				           pad * 2.0f + ImGui::GetStyle().ItemSpacing.x;
				},
				.draw = [dockToggle](const PanelContext&) {
					auto& s = Settings::GetSingleton()->Edit();
					dockToggle(Tr("Lists##dockL"), s.leftDockOpen, Tr("Show or hide the left panel (search, recent objects)."));
					ImGui::SameLine();
					dockToggle(Tr("Inspector##dockR"), s.rightDockOpen, Tr("Show or hide the right panel (the selected object)."));
				} });
			reg->AddToolbar({ .id = "close", .align = ToolbarAlign::Right, .order = 900,
				.width = [](const PanelContext&) { return ImGui::CalcTextSize(Tr("Close##krClose"), nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f; },
				.draw = [](const PanelContext& c) {
					if (ImGui::Button(Tr("Close##krClose"))) {
						InspectorUI::RequestClose();
					}
					Widgets::Tooltip(TrF("Close Krypton ({})", c.toggleKey).c_str());
				} });
		}

		constexpr ImGuiWindowFlags kBarFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
		                                       ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
		                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse;

		void PrepareWindow(ImVec2 a_pos, ImVec2 a_size)
		{
			ImGui::SetNextWindowPos(a_pos, ImGuiCond_Always);
			ImGui::SetNextWindowSize(a_size, ImGuiCond_Always);
			if (OverlayRenderer::GetSingleton()->IsFreeLook()) {
				ImGui::SetNextWindowBgAlpha(0.55f);
			}
		}

		int s_toolbarRows{ 1 };  // of the last frame: a narrow screen needs more than one

		float TopBarHeight()
		{
			const auto& st = ImGui::GetStyle();
			return ImGui::GetFrameHeight() * 2.0f + st.WindowPadding.y * 2.0f + ImGui::GetFrameHeightWithSpacing() * static_cast<float>(s_toolbarRows - 1);
		}

		float BottomBarHeight()
		{
			return FooterHeight() + ImGui::GetStyle().WindowPadding.y * 2.0f;
		}

		void DrawTopBar(const PanelContext& a_ctx)
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			PrepareWindow(vp->WorkPos, ImVec2(vp->WorkSize.x, TopBarHeight()));
			if (ImGui::Begin("##KryptonTop", nullptr, kBarFlags | ImGuiWindowFlags_MenuBar)) {
				DrawMenuBar(a_ctx.toggleKey);
				auto*        reg = PanelRegistry::GetSingleton();
				const ImVec2 start = ImGui::GetCursorPos();
				const auto   right = reg->Toolbar(ToolbarAlign::Right);
				float      rightW = 0.0f;
				for (const auto* t : right) {
					rightW += (t->width ? t->width(a_ctx) : 80.0f) + 14.0f;
				}
				const float rightEdge = ImGui::GetWindowContentRegionMax().x;
				const float x = std::max(start.x, rightEdge - rightW + 14.0f);
				ImGui::SetCursorPos(ImVec2(x, start.y));
				for (const auto* t : right) {
					if (t != right.front()) ImGui::SameLine(0.0f, 14.0f);
					ImGui::PushID(t->id.c_str());
					ImGui::BeginGroup();
					t->draw(a_ctx);
					ImGui::EndGroup();
					ImGui::PopID();
				}

				// The left items flow around them; what does not fit goes to the next row.
				static std::unordered_map<std::string, float> s_width;  // measured in the last frame
				ImGui::SetCursorPos(start);
				int  rows = 1;
				bool first = true;
				for (const auto* t : reg->Toolbar(ToolbarAlign::Left)) {
					if (!first) {
						ImGui::SameLine(0.0f, 14.0f);
						if (ImGui::GetCursorPosX() + s_width[t->id] > (rows == 1 ? x - 14.0f : rightEdge)) {
							++rows;
							ImGui::SetCursorPos(ImVec2(start.x, start.y + ImGui::GetFrameHeightWithSpacing() * static_cast<float>(rows - 1)));
						}
					}
					first = false;
					ImGui::PushID(t->id.c_str());
					ImGui::BeginGroup();
					t->draw(a_ctx);
					ImGui::EndGroup();
					s_width[t->id] = ImGui::GetItemRectSize().x;
					ImGui::PopID();
				}
				s_toolbarRows = rows;
			}
			ImGui::End();
		}

		float DockMinWidth(bool a_left) { return a_left ? 220.0f : 400.0f; }
		float DockMaxWidth(bool a_left) { return std::max(DockMinWidth(a_left), ImGui::GetMainViewport()->WorkSize.x * (a_left ? 0.4f : 0.55f)); }
		float DockWidth(bool a_left, float a_width)
		{
			const float vw = ImGui::GetMainViewport()->WorkSize.x;
			const float automatic = a_left ? std::clamp(vw * 0.16f, 240.0f, 340.0f) : std::clamp(vw * 0.36f, 480.0f, 720.0f);
			return std::clamp(a_width > 0.0f ? a_width : automatic, DockMinWidth(a_left), DockMaxWidth(a_left));
		}

		ImVec4 s_free{};

		// A dock window glued to one screen edge; its inner edge can be dragged to resize.
		bool BeginDock(const char* a_id, bool a_left, float& a_width, float a_top, float a_bottom)
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			const float          vw = vp->WorkSize.x;
			const float          h = std::max(120.0f, vp->WorkSize.y - a_top - a_bottom);
			const bool           left = a_left;
			const float          minW = DockMinWidth(left);
			const float          maxW = DockMaxWidth(left);
			const float          w = DockWidth(left, a_width);

			ImGui::SetNextWindowSizeConstraints(ImVec2(minW, h), ImVec2(maxW, h));
			PrepareWindow(ImVec2(left ? vp->WorkPos.x : vp->WorkPos.x + vw - w, vp->WorkPos.y + a_top), ImVec2(w, h));
			const bool open = ImGui::Begin(a_id, nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
			                                                ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
			const float newW = ImGui::GetWindowWidth();
			if (std::abs(newW - w) > 0.5f) {
				a_width = newW;
				s_dockSizeDirty = true;
			}
			return open;
		}

	}

	void InspectorUI::RegisterSections() { RegisterBuiltins(); }

	ImVec4 InspectorUI::FreeArea()
	{
		const ImGuiViewport* vp = ImGui::GetMainViewport();
		return s_free.z > s_free.x ? s_free : ImVec4(vp->WorkPos.x, vp->WorkPos.y, vp->WorkPos.x + vp->WorkSize.x, vp->WorkPos.y + vp->WorkSize.y);
	}

	void InspectorUI::Render()
	{
		if (!OverlayRenderer::GetSingleton()->IsVisible()) {
			return;
		}
		RegisterBuiltins();

		const auto        snap = Session()->GetSnapshot();
		const std::string toggleKey = HotkeyManager::GetSingleton()->GetToggleKeyName();
		Widgets::TrackStatus(snap.statusMessage);
		TrackRecent(snap);
		HandleCloseRequest(snap);
		HandleHotkeys(snap);  // undo / redo work with nothing selected too

		auto& cache = GetSavedChangesCache();
		cache.RefreshIfDue();
		s_frame.totalSaved = static_cast<int>(cache.TotalCount());
		s_frame.backupCount = cache.backups.size();
		s_frame.fx = snap.active ? ObjectOverview::GetObjectEffectCounts(snap) : ObjectOverview::ObjectEffectCounts{};
		TransformGizmo::GetSingleton()->NotifyTransformTabOpen(false);

		const PanelContext ctx{ snap, toggleKey };
		auto*              reg = PanelRegistry::GetSingleton();
		auto&              ui = Settings::GetSingleton()->Edit();
		if (reg->Validate(ctx)) {
			ui.rightDockOpen = true;  // the properties must be there when an object is clicked
		}
		const float          top = TopBarHeight();
		const float          bottom = BottomBarHeight();
		const ImGuiViewport* vp = ImGui::GetMainViewport();
		s_free = ImVec4(vp->WorkPos.x + (ui.leftDockOpen ? DockWidth(true, ui.leftDockW) : 0.0f), vp->WorkPos.y + top,
			vp->WorkPos.x + vp->WorkSize.x - (ui.rightDockOpen ? DockWidth(false, ui.rightDockW) : 0.0f), vp->WorkPos.y + vp->WorkSize.y - bottom);

		DrawTopBar(ctx);

		if (ui.leftDockOpen) {
			if (BeginDock("##KryptonLeft", true, ui.leftDockW, top, bottom)) {
				DataPlaceUI::DrawNotice();
				DrawFindBlock(snap);
				ImGui::Spacing();
				DrawAboutLoadOrder(s_frame.backupCount);
			}
			ImGui::End();
		}

		if (ui.rightDockOpen) {
			if (BeginDock("##KryptonRight", false, ui.rightDockW, top, bottom)) {
				using Mode = PanelRegistry::Mode;
				if (const auto back = reg->Back()) {
					const char* label = *back == Mode::Build ? Tr("< Back to building") : *back == Mode::Items ? Tr("< Back to items") : Tr("< Back to properties");
					if (Widgets::PrimaryButton(label)) {
						reg->GoBack();
					}
					Widgets::Tooltip(*back == Mode::Build ? Tr("The catalog is where you left it. (Esc)") : Tr("Everything is where you left it. (Esc)"));
					ImGui::Separator();
				}
				if (reg->CurrentMode() == Mode::Build) {
					reg->DrawBuild(ctx);
				} else if (reg->CurrentMode() == Mode::Items) {
					reg->DrawItems(ctx);
				} else {
					if (snap.active) {
						DrawTargetHeader(snap);
						ImGui::Separator();
					}
					reg->DrawTabs(ctx);
					reg->DrawSection(ctx);
				}
			}
			ImGui::End();
		}

		if (s_dockSizeDirty && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
			s_dockSizeDirty = false;
			Settings::GetSingleton()->SaveAsync();
		}

		// Save / Discard / Delete and the status line, full width at the bottom.
		PrepareWindow(ImVec2(vp->WorkPos.x, vp->WorkPos.y + vp->WorkSize.y - bottom), ImVec2(vp->WorkSize.x, bottom));
		if (ImGui::Begin("##KryptonBottom", nullptr, kBarFlags)) {
			DrawActionBar(snap);
			const std::string idleHint = TrF("Click an object to edit it. Hold the right mouse button to look around. {}: close.", toggleKey);
			Widgets::DrawStatusBar(idleHint.c_str());
		}
		Widgets::DrawDialogs();
		ImGui::End();
		reg->DrawWindows(ctx, s_free);
		DataPlaceUI::DrawWindow();
		ProjectUI::DrawWindows();
	}
}
