#include "UI/EffectsTabsUI.h"
#include "Core/MainTask.h"

#include "Assets/EffectLibrary.h"
#include "Runtime/EffectCommon.h"
#include "Runtime/EffectShaderEngine.h"
#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"
#include "Runtime/SoundAttachEngine.h"
#include "Runtime/TransformOverrideEngine.h"
#include "Runtime/VfxAttachEngine.h"
#include "UI/Theme.h"
#include "UI/TransformGizmo.h"
#include "Utils/FormUtils.h"

namespace Krypton::UI::EffectsTabs
{
	namespace
	{
		using Theme::kAccent;
		using Theme::kBad;
		using Theme::kGood;
		using Theme::kMuted;
		using Theme::kWarn;

		void Queue(std::function<void()> a_fn, std::source_location a_loc = std::source_location::current())
		{
			Core::QueueMainTask(std::move(a_fn), a_loc);
		}

		std::string ExtractFileName(std::string_view a_path)
		{
			if (a_path.empty()) {
				return {};
			}
			const auto slash = a_path.find_last_of("\\/");
			return std::string(slash == std::string_view::npos ? a_path : a_path.substr(slash + 1));
		}

		bool DrawTogglePillButton(const char* a_label, bool a_active, const char* a_tooltip = nullptr)
		{
			if (a_active) {
				Theme::PushActiveButtonStyle();
			}
			const bool clicked = ImGui::SmallButton(a_label);
			if (a_active) {
				Theme::PopActiveButtonStyle();
			}
			if (a_tooltip && ImGui::IsItemHovered()) {
				ImGui::SetTooltip("%s", a_tooltip);
			}
			return clicked;
		}

		bool DrawScopeBar(const char* a_id, Runtime::EffectScope& a_scope, bool a_hasModel)
		{
			bool changed = false;
			int  scopeInt = static_cast<int>(a_scope);
			ImGui::TextColored(kMuted, "Apply to:");
			ImGui::SameLine();
			if (ImGui::RadioButton(std::format("This Ref##{}", a_id).c_str(), &scopeInt, 0)) {
				a_scope = Runtime::EffectScope::Reference;
				changed = true;
			}
			ImGui::SameLine();
			if (ImGui::RadioButton(std::format("Base Form##{}", a_id).c_str(), &scopeInt, 1)) {
				a_scope = Runtime::EffectScope::BaseForm;
				changed = true;
			}
			ImGui::SameLine();
			ImGui::BeginDisabled(!a_hasModel);
			if (ImGui::RadioButton(std::format("NIF Path##{}", a_id).c_str(), &scopeInt, 2)) {
				a_scope = Runtime::EffectScope::ModelPath;
				changed = true;
			}
			ImGui::EndDisabled();
			return changed;
		}

		template <typename UndoFn>
		bool DrawTabTopBar(
			const char*           a_id,
			Runtime::EffectScope& a_scope,
			bool                  a_hasModel,
			bool                  a_dirty,
			bool                  a_hasSaved,
			bool                  a_active,
			const Runtime::EffectScope a_ruleScope,
			std::string_view      a_ruleKey,
			const char*           a_jsonFile,
			UndoFn&&              a_onUndoTab)
		{
			const bool scopeChanged = DrawScopeBar(a_id, a_scope, a_hasModel);
			if (a_dirty) {
				ImGui::SameLine(0.0f, 10.0f);
				if (ImGui::SmallButton(std::format("Undo Tab##{}", a_id).c_str())) {
					a_onUndoTab();
				}
			}

			if (a_dirty) {
				ImGui::TextColored(kWarn, "Unsaved preview — use Save at top to keep (Target: %s)", a_jsonFile);
			} else if (a_hasSaved) {
				ImGui::TextColored(kGood, "Saved in %s (%s)", a_jsonFile, Runtime::ScopeToString(a_ruleScope));
			} else if (a_active) {
				ImGui::TextColored(kAccent, "Inherited rule (%s: %.*s)",
					Runtime::ScopeToString(a_ruleScope),
					static_cast<int>(a_ruleKey.size()), a_ruleKey.data());
			} else {
				ImGui::TextColored(kMuted, "None attached yet (click any row below to preview)");
			}
			ImGui::Separator();
			return scopeChanged;
		}

		template <typename ClearFn>
		void DrawAppliedSectionHeader(const char* a_id, const char* a_label, std::size_t a_count, ClearFn&& a_onClearAll)
		{
			ImGui::Separator();
			ImGui::TextColored(kAccent, "%s (%zu):", a_label, a_count);
			ImGui::SameLine();
			ImGui::BeginDisabled(a_count == 0);
			ImGui::PushStyleColor(ImGuiCol_Button, Theme::kBtnDanger);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::kBtnDangerHover);
			if (ImGui::SmallButton(std::format("Clear All##{}Clr", a_id).c_str())) {
				a_onClearAll();
			}
			ImGui::PopStyleColor(2);
			ImGui::EndDisabled();
		}

		bool DrawConditionSelector(const char* a_id, Runtime::EffectCondition& a_cond, float a_comboWidth = 148.0f)
		{
			bool changed = false;
			static constexpr const char* kCondNames[] = {
				"Always",
				"Night (19-06)",
				"Day (06-19)",
				"Interior Only",
				"Exterior Only",
				"Custom Hours"
			};
			int modeInt = static_cast<int>(a_cond.mode);
			ImGui::SetNextItemWidth(a_comboWidth);
			if (ImGui::Combo(std::format("Cond##{}", a_id).c_str(), &modeInt, kCondNames, IM_ARRAYSIZE(kCondNames))) {
				a_cond.mode = static_cast<Runtime::ConditionMode>(modeInt);
				changed = true;
			}
			if (a_cond.mode == Runtime::ConditionMode::CustomHours) {
				ImGui::SameLine();
				ImGui::SetNextItemWidth(60.0f);
				if (ImGui::DragFloat(std::format("From##{}", a_id).c_str(), &a_cond.startHour, 0.25f, 0.0f, 24.0f, "%.1fh")) {
					changed = true;
				}
				ImGui::SameLine();
				ImGui::SetNextItemWidth(60.0f);
				if (ImGui::DragFloat(std::format("To##{}", a_id).c_str(), &a_cond.endHour, 0.25f, 0.0f, 24.0f, "%.1fh")) {
					changed = true;
				}
			}
			return changed;
		}

		bool HasAnyMaterialFlag(const Runtime::SubMeshOverride& a_p)
		{
			return a_p.hidden || a_p.overrideEmissive || a_p.overrideSpecular ||
				   a_p.overrideEnvMap || a_p.overrideAlpha || a_p.disableSnow || a_p.forceTwoSided;
		}

		void PruneEmptyMaterialParts(Runtime::MaterialRule& a_rule)
		{
			std::erase_if(a_rule.parts, [](const Runtime::SubMeshOverride& a_p) {
				return !HasAnyMaterialFlag(a_p);
			});
		}

		std::string SummarizeMaterialFlags(const Runtime::SubMeshOverride& a_p)
		{
			std::string out;
			auto        add = [&](std::string_view a_s) {
				if (!out.empty()) out += ", ";
				out += a_s;
			};
			if (a_p.hidden) add("Hidden");
			if (a_p.overrideEmissive) add(std::format("Emissive x{:.1f}", a_p.emissiveMult));
			if (a_p.overrideSpecular) add("Spec");
			if (a_p.overrideEnvMap) add("Env");
			if (a_p.overrideAlpha) add(std::format("Alpha {:.2f}", a_p.alpha));
			if (a_p.disableSnow) add("NoSnow");
			if (a_p.forceTwoSided) add("2-Sided");
			return out.empty() ? "Default" : out;
		}

		std::string SummarizeEmitter(const Runtime::EnbEmitter& a_em)
		{
			return std::format("i={:.1f} r={:.0f} {}", a_em.intensity, a_em.radius,
				Runtime::EnbLightEngine::AnimModeToString(a_em.animMode));
		}

		template <typename RuleT>
		void SyncEditedState(
			RE::FormID   a_refID,
			bool         a_dirty,
			const RuleT& a_snapRule,
			RE::FormID&  a_lastRefID,
			bool&        a_lastDirty,
			RuleT&       a_edited,
			int&         a_suppress)
		{
			if (a_lastRefID != a_refID) {
				a_lastRefID = a_refID;
				a_edited = a_snapRule;
				a_lastDirty = a_dirty;
				a_suppress = 0;
			} else if (a_suppress > 0) {
				--a_suppress;
				if (!a_dirty && a_lastDirty) {
					a_edited = a_snapRule;
				}
			} else if (!a_dirty) {
				a_edited = a_snapRule;
			}
			a_lastDirty = a_dirty;
		}
	}

	// =========================================================================
	// Module 6: Direct 3D Gizmo Transform, Static Lock & Collision Toggle
	// =========================================================================

	void DrawTransformTab(const Preview::SessionSnapshot& a_snap)
	{
		TransformGizmo::GetSingleton()->NotifyTransformTabOpen(true);

		const auto&                   r = a_snap.report;
		auto*                         gizmo = TransformGizmo::GetSingleton();
		static RE::FormID             s_lastRefID = 0;
		static bool                   s_lastDirty = false;
		static Runtime::TransformRule s_edited{};
		static int                    s_suppress = 0;

		if (s_lastRefID != r.refFormID) {
			s_lastRefID = r.refFormID;
			s_edited = a_snap.activeTransform;
			s_lastDirty = a_snap.transDirty;
			s_suppress = 0;
		} else if (Runtime::TransformRule dragRule; gizmo->GetLiveDragRule(r.refFormID, dragRule)) {
			s_edited = dragRule;
			s_suppress = 2;
		} else if (s_suppress > 0) {
			--s_suppress;
			if (!a_snap.transDirty && s_lastDirty) {
				s_edited = a_snap.activeTransform;
			}
		} else if (!a_snap.transDirty) {
			s_edited = a_snap.activeTransform;
		}
		s_lastDirty = a_snap.transDirty;

		if (r.refBosSpec.empty() || !r.isSafeToSwap) {
			ImGui::TextColored(kWarn, "Note: %s", r.safetyWarning.empty() ?
													   "Dynamic (0xFF...) / actor references cannot persist transforms." :
													   r.safetyWarning.c_str());
		}

		// Status & Quick Reset line
		if (a_snap.transDirty) {
			ImGui::TextColored(kWarn, "Unsaved transform preview — use Save at top to persist");
		} else if (a_snap.hasSavedTransForTarget) {
			ImGui::TextColored(kGood, "Saved in Krypton_Transforms.json%s%s",
				s_edited.staticLock ? " [Static Locked]" : "",
				s_edited.disableCollision ? " [No Collision]" : "");
		} else {
			ImGui::TextColored(kMuted, "Vanilla placement — drag 3D handles or use toggles below");
		}
		if (a_snap.transDirty) {
			ImGui::SameLine();
			if (ImGui::SmallButton("Undo Tab##trUndo")) {
				s_suppress = 4;
				Queue([]() { Preview::PreviewSession::GetSingleton()->RevertActiveTransform(); });
			}
		}
		ImGui::Separator();

		// 3D Gizmo Bar
		ImGui::TextColored(kAccent, "3D Gizmo:");
		const struct { const char* lbl; TransformGizmo::GizmoMode mode; } kModes[] = {
			{ "Move", TransformGizmo::GizmoMode::Move },
			{ "Rotate", TransformGizmo::GizmoMode::Rotate },
			{ "Scale", TransformGizmo::GizmoMode::Scale },
			{ "Off", TransformGizmo::GizmoMode::Off }
		};
		for (const auto& m : kModes) {
			ImGui::SameLine(0.0f, 5.0f);
			if (DrawTogglePillButton(std::format("{}##gzMode", m.lbl).c_str(), gizmo->GetMode() == m.mode)) {
				gizmo->SetMode(m.mode);
			}
		}
		ImGui::SameLine(0.0f, 10.0f);
		const bool isLocal = (gizmo->GetSpace() == TransformGizmo::GizmoSpace::Local);
		if (ImGui::SmallButton(std::format("Space: {}##gzSpace", isLocal ? "Local" : "World").c_str())) {
			gizmo->SetSpace(isLocal ? TransformGizmo::GizmoSpace::World : TransformGizmo::GizmoSpace::Local);
		}

		bool pin = gizmo->IsPinVisible();
		if (ImGui::Checkbox("Pin Gizmo##gzPin", &pin)) {
			gizmo->SetPinVisible(pin);
		}
		ImGui::SameLine();
		bool snap = gizmo->IsSnapEnabled();
		if (ImGui::Checkbox("Snap##gzSnap", &snap)) {
			gizmo->SetSnapEnabled(snap);
		}
		ImGui::SameLine();
		ImGui::TextColored(kMuted, "(Shift: Fine | Ctrl: Snap)");

		// Live coordinates card
		if (ImGui::BeginChild("trCoordsCard", ImVec2(0.0f, 66.0f), true)) {
			ImGui::Text("Pos:  X = %.2f   Y = %.2f   Z = %.2f", s_edited.posX, s_edited.posY, s_edited.posZ);
			ImGui::Text("Rot:  X = %.1f   Y = %.1f   Z = %.1f deg", s_edited.rotX, s_edited.rotY, s_edited.rotZ);
			ImGui::Text("Scale: %.2fx%s%s", s_edited.scale,
				s_edited.staticLock ? "   [Static Lock]" : "",
				s_edited.disableCollision ? "   [No Collision]" : "");
		}
		ImGui::EndChild();

		// Explicit property / action toggles
		bool changed = false;
		bool isLiveDrag = false;
		bool commitNeeded = false;
		if (DrawTogglePillButton(
				s_edited.staticLock ? "Static Lock: ON##trSL" : "Static Lock: OFF##trSL",
				s_edited.staticLock,
				"Freeze dynamic Havok clutter (kKeyframed) so items cannot be knocked around.\nStatic furniture/architecture is already fixed in Havok and unaffected.")) {
			s_edited.staticLock = !s_edited.staticLock;
			s_edited.enabled = true;
			changed = true;
		}
		ImGui::SameLine(0.0f, 6.0f);
		if (DrawTogglePillButton(
				s_edited.disableCollision ? "Collision: OFF##trCol" : "Collision: ON##trCol",
				s_edited.disableCollision,
				"Disable collision (kNonCollidable) for actors and camera.\nDynamic clutter physics freeze while off; object stays clickable in Krypton.")) {
			s_edited.disableCollision = !s_edited.disableCollision;
			s_edited.enabled = true;
			changed = true;
		}
		ImGui::SameLine(0.0f, 6.0f);
		if (ImGui::SmallButton("Snap to Ground##trSnap")) {
			s_suppress = 4;
			Queue([]() { Preview::PreviewSession::GetSingleton()->SnapActiveToGround(); });
		}
		ImGui::SameLine(0.0f, 6.0f);
		ImGui::BeginDisabled(!a_snap.transActive && !a_snap.transDirty && !a_snap.hasSavedTransForTarget);
		if (ImGui::SmallButton("Reset Vanilla##trVanilla")) {
			s_suppress = 4;
			Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveTransform(); });
		}
		ImGui::EndDisabled();

		// Collapsible numeric fine-tuning
		if (ImGui::CollapsingHeader("Fine-Tune Numeric & Snap Steps##trNum")) {
			float pos3[3]{ s_edited.posX, s_edited.posY, s_edited.posZ };
			if (ImGui::DragFloat3("Pos XYZ##trP3", pos3, 0.5f, 0.0f, 0.0f, "%.2f")) {
				s_edited.posX = pos3[0];
				s_edited.posY = pos3[1];
				s_edited.posZ = pos3[2];
				s_edited.hasTransform = true;
				s_edited.enabled = true;
				changed = true;
				if (ImGui::IsItemActive()) isLiveDrag = true;
			}
			if (ImGui::IsItemDeactivatedAfterEdit()) commitNeeded = true;

			float rot3[3]{ s_edited.rotX, s_edited.rotY, s_edited.rotZ };
			if (ImGui::DragFloat3("Rot XYZ##trR3", rot3, 0.5f, -180.0f, 180.0f, "%.1f")) {
				s_edited.rotX = rot3[0];
				s_edited.rotY = rot3[1];
				s_edited.rotZ = rot3[2];
				s_edited.hasTransform = true;
				s_edited.enabled = true;
				changed = true;
				if (ImGui::IsItemActive()) isLiveDrag = true;
			}
			if (ImGui::IsItemDeactivatedAfterEdit()) commitNeeded = true;

			if (ImGui::DragFloat("Scale##trSc", &s_edited.scale, 0.01f, 0.05f, 10.0f, "%.2f")) {
				s_edited.hasTransform = true;
				s_edited.enabled = true;
				changed = true;
				if (ImGui::IsItemActive()) isLiveDrag = true;
			}
			if (ImGui::IsItemDeactivatedAfterEdit()) commitNeeded = true;

			float mvStep = gizmo->GetSnapMoveStep();
			float rtStep = gizmo->GetSnapRotStep();
			float scStep = gizmo->GetSnapScaleStep();
			ImGui::SetNextItemWidth(76.0f);
			if (ImGui::DragFloat("Snap Move##trSM", &mvStep, 0.5f, 0.1f, 200.0f, "%.1f")) gizmo->SetSnapMoveStep(mvStep);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(76.0f);
			if (ImGui::DragFloat("Rot##trSR", &rtStep, 1.0f, 1.0f, 90.0f, "%.0f°")) gizmo->SetSnapRotStep(rtStep);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(76.0f);
			if (ImGui::DragFloat("Scale##trSS", &scStep, 0.02f, 0.01f, 2.0f, "%.2f")) gizmo->SetSnapScaleStep(scStep);
		}

		// Bottom Applied Transform summary
		const bool        hasAppliedTr = a_snap.transActive || a_snap.transDirty || a_snap.hasSavedTransForTarget;
		const std::size_t trCount = hasAppliedTr ? 1u : 0u;
		DrawAppliedSectionHeader("tr", "Applied Transform", trCount, []() {
			Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveTransform(); });
		});

		if (hasAppliedTr) {
			if (ImGui::BeginTable("trAppTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, 44.0f))) {
				ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 28.0f);
				ImGui::TableSetupColumn("Properties", ImGuiTableColumnFlags_WidthStretch, 1.5f);
				ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 68.0f);
				ImGui::TableSetupColumn("Del", ImGuiTableColumnFlags_WidthFixed, 34.0f);
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				if (ImGui::Checkbox("##trEnApp", &s_edited.enabled)) {
					changed = true;
				}
				ImGui::TableNextColumn();
				ImGui::Text("Scale %.2fx%s%s", s_edited.scale,
					s_edited.staticLock ? " [Static Lock]" : "",
					s_edited.disableCollision ? " [No Collision]" : "");
				ImGui::TableNextColumn();
				ImGui::TextColored(a_snap.transDirty ? kWarn : kGood, "%s", a_snap.transDirty ? "Unsaved" : "Saved");
				ImGui::TableNextColumn();
				if (ImGui::SmallButton("X##trAppDel")) {
					s_suppress = 4;
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveTransform(); });
				}
				ImGui::EndTable();
			}
		} else {
			ImGui::TextColored(kMuted, "  Vanilla placement.");
		}

		if (changed || commitNeeded) {
			s_suppress = 4;
			const auto copy = s_edited;
			const bool live = isLiveDrag && !commitNeeded;
			Queue([copy, live]() { Preview::PreviewSession::GetSingleton()->PreviewTransform(copy, live); });
		}
	}

	// =========================================================================
	// Module 1: ENB Particle Light + Local Presets & Library
	// =========================================================================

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
		static bool                    s_showSavePreset = false;
		static char                    s_presetName[64]{};

		SyncEditedState(r.refFormID, a_snap.lightDirty, a_snap.activeLight,
			s_lastRefID, s_lastDirty, s_edited, s_suppress);

		if (!engine->IsReady()) {
			ImGui::TextColored(kBad, "ENB Light templates not loaded — check Krypton.log.");
			return;
		}

		bool changed = DrawTabTopBar("el", s_edited.scope, !r.currentModelPath.empty(),
			a_snap.lightDirty, a_snap.hasSavedLightForTarget, a_snap.lightActive,
			a_snap.activeLight.scope, a_snap.activeLight.key, "Krypton_Lights.json",
			[]() { Queue([]() { Preview::PreviewSession::GetSingleton()->RevertActiveLight(); }); });

		auto addEmitter = [&](Runtime::EnbEmitter a_em) {
			if (a_em.name.empty() || a_em.name == "Light 1") {
				a_em.name = std::format("Light {}", s_edited.emitters.size() + 1);
			}
			a_em.enabled = true;
			s_edited.emitters.push_back(std::move(a_em));
			s_emitterIdx = static_cast<int>(s_edited.emitters.size()) - 1;
			s_edited.enabled = true;
			changed = true;
		};

		const auto  presets = lib->GetLightPresets();
		const float appliedH = s_edited.emitters.empty() ? 42.0f : 112.0f;
		const float pickerH = std::max(140.0f, ImGui::GetContentRegionAvail().y - appliedH - 36.0f);

		if (ImGui::BeginTabBar("lightSubTabs")) {
			if (ImGui::BeginTabItem("Editor##elEdTab")) {
				if (ImGui::BeginChild("elEdScroll", ImVec2(0.0f, pickerH), false)) {
					if (s_edited.emitters.empty()) {
						ImGui::Spacing();
						ImGui::TextColored(kMuted, "No ENB lights on this object yet.");
						Theme::PushActiveButtonStyle();
						if (ImGui::Button("+ Add Light##elEmptyAdd")) {
							addEmitter(Runtime::EnbEmitter{});
						}
						Theme::PopActiveButtonStyle();
						ImGui::SameLine();
						ImGui::TextColored(kMuted, "or pick from Presets & Library tab.");
					} else {
						s_emitterIdx = std::clamp(s_emitterIdx, 0, static_cast<int>(s_edited.emitters.size()) - 1);

						ImGui::TextColored(kMuted, "Point:");
						for (int i = 0; i < static_cast<int>(s_edited.emitters.size()); ++i) {
							ImGui::SameLine(0.0f, 4.0f);
							if (DrawTogglePillButton(std::format("#{}##elSel", i + 1).c_str(), i == s_emitterIdx)) {
								s_emitterIdx = i;
							}
						}
						ImGui::SameLine(0.0f, 8.0f);
						if (ImGui::SmallButton("+ Add##elAdd")) {
							Runtime::EnbEmitter copy = s_edited.emitters[s_emitterIdx];
							copy.name = std::format("Light {}", s_edited.emitters.size() + 1);
							copy.offsetX += 15.0f;
							addEmitter(std::move(copy));
						}
						ImGui::SameLine(0.0f, 6.0f);
						if (DrawTogglePillButton("+Lib##elSavePrBtn", s_showSavePreset, "Save this light config into local Light Library")) {
							s_showSavePreset = !s_showSavePreset;
							if (s_showSavePreset && s_presetName[0] == '\0') {
								strncpy_s(s_presetName, sizeof(s_presetName), s_edited.emitters[s_emitterIdx].name.c_str(), _TRUNCATE);
							}
						}

						if (s_showSavePreset) {
							ImGui::SetNextItemWidth(170.0f);
							ImGui::InputTextWithHint("##elPrName", "Preset name...", s_presetName, sizeof(s_presetName));
							ImGui::SameLine();
							if (ImGui::SmallButton("Save Preset##elPrDo")) {
								std::string msg;
								lib->AddLightPreset({ s_presetName, "Custom", s_edited.emitters[s_emitterIdx], false }, msg);
								s_showSavePreset = false;
								s_presetName[0] = '\0';
							}
							ImGui::SameLine();
							if (ImGui::SmallButton("Cancel##elPrCan")) {
								s_showSavePreset = false;
							}
						}

						auto& em = s_edited.emitters[s_emitterIdx];

						int styleInt = static_cast<int>(em.style);
						ImGui::TextColored(kMuted, "Style:");
						ImGui::SameLine();
						if (ImGui::RadioButton("Pure Light##elS", &styleInt, 0)) {
							em.style = Runtime::LightStyle::PureLight;
							changed = true;
						}
						ImGui::SameLine();
						if (ImGui::RadioButton("Glow + Light##elS", &styleInt, 1)) {
							em.style = Runtime::LightStyle::GlowAndLight;
							changed = true;
						}
						ImGui::SameLine();
						if (ImGui::Checkbox("Enabled##elE", &em.enabled)) {
							s_edited.enabled = true;
							changed = true;
						}

						float col[3]{ em.colorR, em.colorG, em.colorB };
						if (ImGui::ColorEdit3("Color##elCol", col)) {
							em.colorR = col[0]; em.colorG = col[1]; em.colorB = col[2];
							em.enabled = true; s_edited.enabled = true; changed = true;
						}
						if (ImGui::SliderFloat("Intensity##elInt", &em.intensity, 0.1f, 15.0f, "%.2f")) {
							em.enabled = true; s_edited.enabled = true; changed = true;
						}
						if (ImGui::SliderFloat("Radius##elRad", &em.radius, 15.0f, 600.0f, "%.0f units")) {
							em.enabled = true; s_edited.enabled = true; changed = true;
						}
						float off[3]{ em.offsetX, em.offsetY, em.offsetZ };
						if (ImGui::DragFloat3("Offset XYZ##elOff", off, 0.5f, -300.0f, 300.0f, "%.1f")) {
							em.offsetX = off[0]; em.offsetY = off[1]; em.offsetZ = off[2];
							em.enabled = true; s_edited.enabled = true; changed = true;
						}

						static constexpr const char* kAnimNames[] = { "Static", "Flicker", "Pulse", "Color Cycle" };
						int                          animInt = static_cast<int>(em.animMode);
						ImGui::SetNextItemWidth(130.0f);
						if (ImGui::Combo("Animation##elAnim", &animInt, kAnimNames, IM_ARRAYSIZE(kAnimNames))) {
							em.animMode = static_cast<Runtime::LightAnimMode>(animInt);
							em.enabled = true; s_edited.enabled = true; changed = true;
						}
						if (em.animMode != Runtime::LightAnimMode::Static) {
							ImGui::SameLine();
							ImGui::SetNextItemWidth(95.0f);
							if (ImGui::SliderFloat("Speed##elSpd", &em.animSpeed, 0.2f, 12.0f, "%.1fx")) changed = true;
							if (em.animMode == Runtime::LightAnimMode::ColorCycle) {
								float c2[3]{ em.color2R, em.color2G, em.color2B };
								if (ImGui::ColorEdit3("Color 2##elCol2", c2)) {
									em.color2R = c2[0]; em.color2G = c2[1]; em.color2B = c2[2]; changed = true;
								}
							} else {
								if (ImGui::SliderFloat("Amplitude##elAmp", &em.animAmplitude, 0.05f, 0.90f, "%.2f")) changed = true;
								if (em.animMode == Runtime::LightAnimMode::Flicker) {
									if (ImGui::SliderFloat("Jitter XYZ##elJit", &em.flickerJitter, 0.0f, 6.0f, "%.1f")) changed = true;
								}
							}
						}

						if (DrawConditionSelector("elCond", em.condition)) {
							changed = true;
						}
					}
				}
				ImGui::EndChild();
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(std::format("Presets & Library ({})###elLibTab", presets.size()).c_str())) {
				ImGui::TextColored(kMuted, "Click any row to preview on object. Click + Add to attach.");
				if (ImGui::BeginTable("elPrTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, pickerH - 22.0f))) {
					ImGui::TableSetupColumn("Preset", ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("Cat", ImGuiTableColumnFlags_WidthFixed, 54.0f);
					ImGui::TableSetupColumn("Params", ImGuiTableColumnFlags_WidthStretch, 0.95f);
					ImGui::TableSetupColumn("Add", ImGuiTableColumnFlags_WidthFixed, !s_edited.emitters.empty() ? 116.0f : 72.0f);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
						const auto& pr = presets[i];
						const bool  previewing = (a_snap.auditionLightPreset == pr.name);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (previewing) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}
						ImGui::TableNextColumn();
						ImGui::ColorButton("##elPc", ImVec4(pr.emitter.colorR, pr.emitter.colorG, pr.emitter.colorB, 1.0f),
							ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(11.0f, 11.0f));
						ImGui::SameLine(0.0f, 5.0f);
						if (ImGui::Selectable(std::format("{}{}##elPrRow", pr.name, previewing ? " [Preview]" : "").c_str(),
								previewing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							const std::string      pName = pr.name;
							const Runtime::EnbEmitter pe = pr.emitter;
							Queue([pName, pe]() { Preview::PreviewSession::GetSingleton()->ShowLightAudition(pName, pe); });
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(pr.builtin ? kMuted : kGood, "%s", pr.category.c_str());
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", SummarizeEmitter(pr.emitter).c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("+ Add")) {
							addEmitter(pr.emitter);
						}
						if (!s_edited.emitters.empty()) {
							ImGui::SameLine(0.0f, 3.0f);
							if (ImGui::SmallButton("Set")) {
								const int idx = std::clamp(s_emitterIdx, 0, static_cast<int>(s_edited.emitters.size()) - 1);
								auto&     dst = s_edited.emitters[idx];
								const float ox = dst.offsetX, oy = dst.offsetY, oz = dst.offsetZ;
								dst = pr.emitter;
								dst.offsetX = ox; dst.offsetY = oy; dst.offsetZ = oz;
								s_edited.enabled = true;
								changed = true;
							}
						}
						if (!pr.builtin) {
							ImGui::SameLine(0.0f, 3.0f);
							if (ImGui::SmallButton("X")) {
								std::string msg;
								lib->RemoveLightPreset(pr.name, msg);
							}
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		// Bottom Applied Lights list
		DrawAppliedSectionHeader("el", "Applied Lights", s_edited.emitters.size(), []() {
			s_edited.emitters.clear();
			s_suppress = 4;
			Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveLight(); });
		});

		if (s_edited.emitters.empty()) {
			ImGui::TextColored(kMuted, "  No ENB lights attached.");
		} else {
			const float listH = std::min(100.0f, std::max(54.0f, ImGui::GetContentRegionAvail().y - 4.0f));
			if (ImGui::BeginTable("elAppTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, listH))) {
				ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 28.0f);
				ImGui::TableSetupColumn("Emitter", ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableSetupColumn("Params", ImGuiTableColumnFlags_WidthStretch, 0.9f);
				ImGui::TableSetupColumn("Del", ImGuiTableColumnFlags_WidthFixed, 34.0f);
				for (int i = 0; i < static_cast<int>(s_edited.emitters.size()); ++i) {
					auto& row = s_edited.emitters[i];
					ImGui::PushID(500 + i);
					ImGui::TableNextRow();
					if (i == s_emitterIdx) {
						ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
					}
					ImGui::TableNextColumn();
					if (ImGui::Checkbox("##elRowEn", &row.enabled)) {
						s_edited.enabled = true;
						changed = true;
					}
					ImGui::TableNextColumn();
					ImGui::ColorButton("##elRc", ImVec4(row.colorR, row.colorG, row.colorB, 1.0f),
						ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(11.0f, 11.0f));
					ImGui::SameLine(0.0f, 5.0f);
					if (ImGui::Selectable(std::format("#{} {}##elAppRow", i + 1, row.name).c_str(),
							i == s_emitterIdx, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
						s_emitterIdx = i;
					}
					ImGui::TableNextColumn();
					ImGui::TextColored(kMuted, "%s", SummarizeEmitter(row).c_str());
					ImGui::TableNextColumn();
					if (ImGui::SmallButton("X")) {
						if (s_edited.emitters.size() <= 1) {
							s_edited.emitters.clear();
							s_suppress = 4;
							Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveLight(); });
						} else {
							s_edited.emitters.erase(s_edited.emitters.begin() + i);
							s_emitterIdx = std::max(0, s_emitterIdx - (i <= s_emitterIdx ? 1 : 0));
							changed = true;
						}
						ImGui::PopID();
						break;
					}
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
		}

		if (changed) {
			s_suppress = 4;
			const auto copy = s_edited;
			Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewLight(copy); });
		}
	}

	// =========================================================================
	// Module 2: VFX 3D Attach + Click-Row Preview + Local VFX Library
	// =========================================================================

	void DrawVfxTab(const Preview::SessionSnapshot& a_snap)
	{
		const auto& r = a_snap.report;
		auto*       lib = Assets::EffectLibrary::GetSingleton();

		static RE::FormID       s_lastRefID = 0;
		static bool             s_lastDirty = false;
		static Runtime::VfxRule s_edited{};
		static int              s_selIdx = 0;
		static int              s_suppress = 0;

		SyncEditedState(r.refFormID, a_snap.vfxDirty, a_snap.activeVfx,
			s_lastRefID, s_lastDirty, s_edited, s_suppress);

		bool changed = DrawTabTopBar("vfx", s_edited.scope, !r.currentModelPath.empty(),
			a_snap.vfxDirty, a_snap.hasSavedVfxForTarget, a_snap.vfxActive,
			a_snap.activeVfx.scope, a_snap.activeVfx.key, "Krypton_Vfx.json",
			[]() { Queue([]() { Preview::PreviewSession::GetSingleton()->RevertActiveVfx(); }); });

		auto attachNif = [&](std::string_view a_name, std::string_view a_nifPath) {
			Runtime::VfxAttachment att;
			att.name = a_name.empty() ? ExtractFileName(a_nifPath) : std::string(a_name);
			att.nifPath = Runtime::NormalizeModelKey(a_nifPath);
			att.offsetZ = 15.0f;
			att.scale = 1.0f;
			att.enabled = true;
			s_edited.attachments.push_back(std::move(att));
			s_selIdx = static_cast<int>(s_edited.attachments.size()) - 1;
			s_edited.enabled = true;
			changed = true;
		};

		if (!s_edited.attachments.empty()) {
			s_selIdx = std::clamp(s_selIdx, 0, static_cast<int>(s_edited.attachments.size()) - 1);
			auto& curAtt = s_edited.attachments[s_selIdx];
			if (ImGui::CollapsingHeader(std::format("Selected VFX Placement: {}###vxEditHdr", curAtt.name).c_str())) {
				ImGui::TextColored(kMuted, "NIF: %s", curAtt.nifPath.c_str());
				float off[3]{ curAtt.offsetX, curAtt.offsetY, curAtt.offsetZ };
				if (ImGui::DragFloat3("Offset XYZ##vxOff", off, 0.5f, -500.0f, 500.0f, "%.1f")) {
					curAtt.offsetX = off[0]; curAtt.offsetY = off[1]; curAtt.offsetZ = off[2];
					changed = true;
				}
				float rot[3]{ curAtt.rotX, curAtt.rotY, curAtt.rotZ };
				if (ImGui::SliderFloat3("Rot XYZ##vxRot", rot, -180.0f, 180.0f, "%.0f")) {
					curAtt.rotX = rot[0]; curAtt.rotY = rot[1]; curAtt.rotZ = rot[2];
					changed = true;
				}
				if (ImGui::SliderFloat("Scale##vxSc", &curAtt.scale, 0.05f, 6.0f, "%.2f")) changed = true;
				if (DrawConditionSelector("vxCond", curAtt.condition)) changed = true;
			}
		}

		const auto  items = lib->GetVfxItems();
		const float appliedBlockH = s_edited.attachments.empty() ? 48.0f : 120.0f;
		const float pickerH = std::max(115.0f, ImGui::GetContentRegionAvail().y - appliedBlockH - 54.0f);

		if (ImGui::BeginTabBar("vfxPickerTabs")) {
			if (ImGui::BeginTabItem(std::format("Library ({})###vxLibTab", items.size()).c_str())) {
				static char libFilter[96]{};
				ImGui::SetNextItemWidth(-1.0f);
				ImGui::InputTextWithHint("##vxLibFilt", "Filter presets & saved FX (click row to preview)...", libFilter, sizeof(libFilter));
				const std::string fLow = FormUtils::ToLower(libFilter);

				if (ImGui::BeginTable("vxLibTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, pickerH))) {
					ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthFixed, 84.0f);
					ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed, 76.0f);
					ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 92.0f);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(items.size()); ++i) {
						const auto& it = items[i];
						if (!fLow.empty() &&
							FormUtils::ToLower(it.name).find(fLow) == std::string::npos &&
							FormUtils::ToLower(it.category).find(fLow) == std::string::npos &&
							FormUtils::ToLower(it.nifPath).find(fLow) == std::string::npos) {
							continue;
						}
						const bool previewing = (a_snap.auditionVfxNif == Runtime::NormalizeModelKey(it.nifPath));
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (previewing) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}##vxLRow", it.category).c_str(), previewing,
								ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							const std::string p = it.nifPath;
							Queue([p]() { Preview::PreviewSession::GetSingleton()->ShowVfxAudition(p); });
						}
						if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click row to preview\n%s", it.nifPath.c_str());
						ImGui::TableNextColumn();
						ImGui::Text("%s%s", it.name.c_str(), previewing ? " [Preview]" : "");
						ImGui::TableNextColumn();
						ImGui::TextColored(it.builtin ? kMuted : kGood, "%s", it.sourceMod.c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("+ Add")) {
							attachNif(it.name, it.nifPath);
						}
						if (!it.builtin) {
							ImGui::SameLine(0.0f, 3.0f);
							if (ImGui::SmallButton("X")) {
								std::string msg;
								lib->RemoveVfxItem(it.nifPath, msg);
							}
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Browse NIFs##vx")) {
				static char                              s_query[96]{ "effects" };
				static std::vector<Assets::VfxSearchHit> s_results;
				static bool                              s_initDone = false;
				bool                                     doSearch = !s_initDone;
				ImGui::SetNextItemWidth(220.0f);
				if (ImGui::InputTextWithHint("##vxNifQ", "Search BSA & ArtObjects (e.g. flame, mist)", s_query, sizeof(s_query), ImGuiInputTextFlags_EnterReturnsTrue)) {
					doSearch = true;
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Search##vxFind")) doSearch = true;
				if (doSearch) {
					s_results = Assets::EffectLibrary::SearchGameVfxNifs(s_query, 150);
					s_initDone = true;
				}
				ImGui::SameLine();
				ImGui::TextColored(kMuted, "%zu match(es)", s_results.size());

				if (ImGui::BeginTable("vxFindTbl", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, pickerH))) {
					ImGui::TableSetupColumn("NIF Path", ImGuiTableColumnFlags_WidthStretch, 1.3f);
					ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthStretch, 0.7f);
					ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 96.0f);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(s_results.size()); ++i) {
						const auto& hit = s_results[i];
						const bool  previewing = (a_snap.auditionVfxNif == Runtime::NormalizeModelKey(hit.nifPath));
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (previewing) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}{}##vxFRow", hit.nifPath, previewing ? " [Preview]" : "").c_str(),
								previewing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							const std::string p = hit.nifPath;
							Queue([p]() { Preview::PreviewSession::GetSingleton()->ShowVfxAudition(p); });
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", hit.source.c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("+ Add")) {
							attachNif(hit.displayName, hit.nifPath);
						}
						ImGui::SameLine(0.0f, 3.0f);
						const bool inLib = lib->ContainsVfx(hit.nifPath);
						if (DrawTogglePillButton("+Lib", inLib, "Save / remove from local VFX Library")) {
							std::string msg;
							if (inLib) lib->RemoveVfxItem(hit.nifPath, msg);
							else lib->AddVfxItem({ hit.displayName, "Collected", hit.nifPath, hit.source, false }, msg);
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Scan Scene##vx")) {
				if (ImGui::SmallButton("Scan Target & Nearby##vxSc")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RefreshNearbyFx(); });
				}
				ImGui::SameLine();
				ImGui::TextColored(kMuted, "Found: %zu target, %zu nearby (click row to preview)",
					a_snap.targetFxHits.size(), a_snap.nearbyFxHits.size());

				if (ImGui::BeginTable("vxScanTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, pickerH))) {
					ImGui::TableSetupColumn("Dist", ImGuiTableColumnFlags_WidthFixed, 52.0f);
					ImGui::TableSetupColumn("Object / Plugin", ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("FX", ImGuiTableColumnFlags_WidthFixed, 28.0f);
					ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 96.0f);
					ImGui::TableHeadersRow();

					auto drawScanRow = [&](const Assets::NearbyFxHit& a_hit, int a_uid, bool a_isTarget) {
						const bool previewing = (a_snap.auditionVfxNif == Runtime::NormalizeModelKey(a_hit.nifPath));
						ImGui::PushID(a_uid);
						ImGui::TableNextRow();
						if (previewing) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}##vxSRow", a_isTarget ? "TARGET" : std::format("{:.0f}", a_hit.distance)).c_str(),
								previewing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							const std::string p = a_hit.nifPath;
							Queue([p]() { Preview::PreviewSession::GetSingleton()->ShowVfxAudition(p); });
						}
						if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click row to preview\nNIF: %s", a_hit.nifPath.c_str());
						ImGui::TableNextColumn();
						ImGui::Text("%s [%s]%s", a_hit.displayName.c_str(), a_hit.sourcePlugin.c_str(), previewing ? " [Preview]" : "");
						ImGui::TableNextColumn();
						ImGui::TextColored(a_hit.hasParticlesOrEffect ? kGood : kMuted, "%s", a_hit.hasParticlesOrEffect ? "FX" : "-");
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("+ Add")) {
							attachNif(a_hit.displayName, a_hit.nifPath);
						}
						ImGui::SameLine(0.0f, 3.0f);
						const bool inLib = lib->ContainsVfx(a_hit.nifPath);
						if (DrawTogglePillButton("+Lib", inLib, "Save / remove from local VFX Library")) {
							std::string msg;
							if (inLib) lib->RemoveVfxItem(a_hit.nifPath, msg);
							else lib->AddVfxItem({ a_hit.displayName, a_hit.hasParticlesOrEffect ? "Mod FX" : "Mod 3D", a_hit.nifPath, a_hit.sourcePlugin, false }, msg);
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

		DrawAppliedSectionHeader("vx", "Applied VFX", s_edited.attachments.size(), []() {
			s_edited.attachments.clear();
			s_suppress = 4;
			Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveVfx(); });
		});

		if (s_edited.attachments.empty()) {
			ImGui::TextColored(kMuted, "  No VFX attached.");
		} else {
			const float appH = std::min(104.0f, std::max(54.0f, ImGui::GetContentRegionAvail().y - 4.0f));
			if (ImGui::BeginTable("vxAppTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, appH))) {
				ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 28.0f);
				ImGui::TableSetupColumn("VFX Name", ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableSetupColumn("Placement", ImGuiTableColumnFlags_WidthStretch, 0.8f);
				ImGui::TableSetupColumn("Del", ImGuiTableColumnFlags_WidthFixed, 34.0f);
				for (int i = 0; i < static_cast<int>(s_edited.attachments.size()); ++i) {
					auto& att = s_edited.attachments[i];
					ImGui::PushID(400 + i);
					ImGui::TableNextRow();
					if (i == s_selIdx) {
						ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
					}
					ImGui::TableNextColumn();
					if (ImGui::Checkbox("##vxEn", &att.enabled)) {
						s_edited.enabled = true;
						changed = true;
					}
					ImGui::TableNextColumn();
					if (ImGui::Selectable(std::format("{}##vxAppRow", att.name).c_str(), i == s_selIdx,
							ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
						s_selIdx = i;
					}
					if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", att.nifPath.c_str());
					ImGui::TableNextColumn();
					ImGui::TextColored(kMuted, "z=%.0f s=%.2f", att.offsetZ, att.scale);
					ImGui::TableNextColumn();
					if (ImGui::SmallButton("X")) {
						if (s_edited.attachments.size() <= 1) {
							s_edited.attachments.clear();
							s_suppress = 4;
							Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveVfx(); });
						} else {
							s_edited.attachments.erase(s_edited.attachments.begin() + i);
							s_selIdx = std::max(0, s_selIdx - (i <= s_selIdx ? 1 : 0));
							changed = true;
						}
						ImGui::PopID();
						break;
					}
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
		}

		if (changed) {
			s_suppress = 4;
			const auto copy = s_edited;
			Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewVfx(copy); });
		}
	}

	// =========================================================================
	// Module 3: Sub-Mesh Materials + Explicit Property Toggles + Local Presets
	// =========================================================================

	void DrawMaterialsTab(const Preview::SessionSnapshot& a_snap)
	{
		const auto&                  r = a_snap.report;
		auto*                        lib = Assets::EffectLibrary::GetSingleton();
		static RE::FormID            s_lastRefID = 0;
		static bool                  s_lastDirty = false;
		static Runtime::MaterialRule s_edited{};
		static int                   s_selShapeIdx = 0;
		static int                   s_suppress = 0;
		static bool                  s_showSavePreset = false;
		static char                  s_presetName[64]{};

		SyncEditedState(r.refFormID, a_snap.matDirty, a_snap.activeMaterial,
			s_lastRefID, s_lastDirty, s_edited, s_suppress);

		bool changed = DrawTabTopBar("mat", s_edited.scope, !r.currentModelPath.empty(),
			a_snap.matDirty, a_snap.hasSavedMatForTarget, a_snap.matActive,
			a_snap.activeMaterial.scope, a_snap.activeMaterial.key, "Krypton_Materials.json",
			[]() { Queue([]() { Preview::PreviewSession::GetSingleton()->RevertActiveMaterial(); }); });

		if (a_snap.subMeshes.empty()) {
			ImGui::TextColored(kMuted, "No editable sub-meshes found on this object.");
			ImGui::SameLine();
			if (ImGui::SmallButton("Rescan##matScan")) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->RefreshSubMeshes(); });
			}
			return;
		}

		s_selShapeIdx = std::clamp(s_selShapeIdx, 0, static_cast<int>(a_snap.subMeshes.size()) - 1);
		const auto& info = a_snap.subMeshes[s_selShapeIdx];

		auto findPartByShape = [&](std::uint32_t a_shapeIdx) -> Runtime::SubMeshOverride* {
			for (auto& p : s_edited.parts) {
				if (p.shapeIndex == static_cast<std::int32_t>(a_shapeIdx)) {
					return &p;
				}
			}
			return nullptr;
		};

		auto createPartForInfo = [&](const Runtime::SubMeshInfo& a_sm) -> Runtime::SubMeshOverride& {
			if (auto* ex = findPartByShape(a_sm.index); ex) {
				return *ex;
			}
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
			dst.hidden = a_props.hidden;
			dst.overrideEmissive = a_props.overrideEmissive;
			dst.emissiveR = a_props.emissiveR;
			dst.emissiveG = a_props.emissiveG;
			dst.emissiveB = a_props.emissiveB;
			dst.emissiveMult = a_props.emissiveMult;
			dst.overrideSpecular = (a_sm.shaderKind == "Lighting") ? a_props.overrideSpecular : false;
			dst.specularR = a_props.specularR;
			dst.specularG = a_props.specularG;
			dst.specularB = a_props.specularB;
			dst.specularPower = a_props.specularPower;
			dst.specularStrength = a_props.specularStrength;
			dst.overrideEnvMap = a_sm.hasEnvMap ? a_props.overrideEnvMap : false;
			dst.envMapScale = a_props.envMapScale;
			dst.overrideAlpha = a_props.overrideAlpha;
			dst.alpha = a_props.alpha;
			dst.disableSnow = a_props.disableSnow;
			dst.forceTwoSided = a_props.forceTwoSided;
			dst.enabled = true;
			s_edited.enabled = true;
			changed = true;
		};

		const auto  presets = lib->GetMaterialPresets();
		const float appliedH = s_edited.parts.empty() ? 42.0f : 104.0f;
		const float editorH = std::max(150.0f, ImGui::GetContentRegionAvail().y - appliedH - 36.0f);

		if (ImGui::BeginTabBar("matSubTabs")) {
			if (ImGui::BeginTabItem("Sub-Mesh Editor##mtEdTab")) {
				if (ImGui::BeginChild("mtEdScroll", ImVec2(0.0f, editorH), false)) {
					ImGui::TextColored(kAccent, "Sub-Meshes (%zu):", a_snap.subMeshes.size());
					ImGui::SameLine();
					if (ImGui::SmallButton("Rescan##matScan2")) {
						Queue([]() { Preview::PreviewSession::GetSingleton()->RefreshSubMeshes(); });
					}

					const float smTblH = std::min(110.0f, 30.0f + 22.0f * static_cast<float>(a_snap.subMeshes.size()));
					if (ImGui::BeginTable("subMeshTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, smTblH))) {
						ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 28.0f);
						ImGui::TableSetupColumn("Part Name", ImGuiTableColumnFlags_WidthStretch, 1.0f);
						ImGui::TableSetupColumn("Diffuse", ImGuiTableColumnFlags_WidthStretch, 1.0f);
						ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 64.0f);
						ImGui::TableHeadersRow();
						for (int i = 0; i < static_cast<int>(a_snap.subMeshes.size()); ++i) {
							const auto& sm = a_snap.subMeshes[i];
							const bool  hasEdit = findPartByShape(sm.index) != nullptr;
							ImGui::PushID(i);
							ImGui::TableNextRow();
							if (i == s_selShapeIdx) {
								ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
							}
							ImGui::TableNextColumn();
							if (ImGui::Selectable(std::format("{}##sm", sm.index).c_str(), i == s_selShapeIdx, ImGuiSelectableFlags_SpanAllColumns)) {
								s_selShapeIdx = i;
							}
							ImGui::TableNextColumn();
							ImGui::TextColored(sm.isCulled ? kWarn : (hasEdit ? kAccent : ImVec4(1, 1, 1, 1)),
								"%s%s%s", sm.name.c_str(), sm.isCulled ? " [Hidden]" : "", (!sm.isCulled && hasEdit) ? " *" : "");
							ImGui::TableNextColumn();
							ImGui::TextColored(kMuted, "%s", ExtractFileName(sm.diffuseTex).c_str());
							ImGui::TableNextColumn();
							ImGui::TextColored(kMuted, "%s", sm.shaderKind.c_str());
							ImGui::PopID();
						}
						ImGui::EndTable();
					}

					Runtime::SubMeshOverride* curOv = findPartByShape(info.index);
					Runtime::SubMeshOverride  view = curOv ? *curOv : Runtime::SubMeshOverride{};
					if (!curOv) {
						view.shapeIndex = static_cast<std::int32_t>(info.index);
						view.shapeName = info.name;
						view.hidden = info.isCulled;
						view.emissiveR = info.emissiveR; view.emissiveG = info.emissiveG; view.emissiveB = info.emissiveB;
						view.emissiveMult = info.emissiveMult;
						view.specularR = info.specularR; view.specularG = info.specularG; view.specularB = info.specularB;
						view.specularPower = info.specularPower; view.specularStrength = info.specularStrength;
						view.envMapScale = info.envMapScale;
						view.alpha = info.alpha;
					}

					ImGui::Separator();
					ImGui::TextColored(kAccent, "Part #%u: %s", info.index, info.name.c_str());
					if (curOv) {
						ImGui::SameLine(0.0f, 8.0f);
						if (DrawTogglePillButton("+Lib##mtPrBtn", s_showSavePreset, "Save this part's overrides as a Material Preset")) {
							s_showSavePreset = !s_showSavePreset;
							if (s_showSavePreset && s_presetName[0] == '\0') {
								strncpy_s(s_presetName, sizeof(s_presetName), info.name.c_str(), _TRUNCATE);
							}
						}
						ImGui::SameLine(0.0f, 4.0f);
						if (ImGui::SmallButton("Reset Part##mtRstP")) {
							std::erase_if(s_edited.parts, [&](const auto& p) {
								return p.shapeIndex == static_cast<std::int32_t>(info.index);
							});
							changed = true;
						}
					}

					if (s_showSavePreset && curOv) {
						ImGui::SetNextItemWidth(170.0f);
						ImGui::InputTextWithHint("##mtPrName", "Preset name...", s_presetName, sizeof(s_presetName));
						ImGui::SameLine();
						if (ImGui::SmallButton("Save Preset##mtPrDo")) {
							std::string msg;
							lib->AddMaterialPreset({ s_presetName, "Custom", *curOv, false }, msg);
							s_showSavePreset = false;
							s_presetName[0] = '\0';
						}
						ImGui::SameLine();
						if (ImGui::SmallButton("Cancel##mtPrCan")) {
							s_showSavePreset = false;
						}
					}

					// Explicit Property Add/Remove Toggle Toolbar
					ImGui::TextColored(kMuted, "Properties:");
					if (DrawTogglePillButton("Hide##mtP", view.hidden)) {
						createPartForInfo(info).hidden = !view.hidden;
						changed = true;
					}
					ImGui::SameLine(0.0f, 4.0f);
					if (DrawTogglePillButton("Emissive##mtP", view.overrideEmissive)) {
						auto& p = createPartForInfo(info);
						p.overrideEmissive = !view.overrideEmissive;
						if (p.overrideEmissive && p.emissiveR == 0.0f && p.emissiveG == 0.0f && p.emissiveB == 0.0f) {
							p.emissiveR = 1.0f; p.emissiveG = 0.78f; p.emissiveB = 0.40f;
							p.emissiveMult = std::max(1.5f, p.emissiveMult);
						}
						changed = true;
					}
					if (info.shaderKind == "Lighting") {
						ImGui::SameLine(0.0f, 4.0f);
						if (DrawTogglePillButton("Specular##mtP", view.overrideSpecular)) {
							createPartForInfo(info).overrideSpecular = !view.overrideSpecular;
							changed = true;
						}
						if (info.hasEnvMap) {
							ImGui::SameLine(0.0f, 4.0f);
							if (DrawTogglePillButton("EnvMap##mtP", view.overrideEnvMap)) {
								createPartForInfo(info).overrideEnvMap = !view.overrideEnvMap;
								changed = true;
							}
						}
					}
					ImGui::SameLine(0.0f, 4.0f);
					if (DrawTogglePillButton("Alpha##mtP", view.overrideAlpha)) {
						createPartForInfo(info).overrideAlpha = !view.overrideAlpha;
						changed = true;
					}
					ImGui::SameLine(0.0f, 4.0f);
					if (DrawTogglePillButton("No Snow##mtP", view.disableSnow)) {
						createPartForInfo(info).disableSnow = !view.disableSnow;
						changed = true;
					}
					ImGui::SameLine(0.0f, 4.0f);
					if (DrawTogglePillButton("2-Sided##mtP", view.forceTwoSided)) {
						createPartForInfo(info).forceTwoSided = !view.forceTwoSided;
						changed = true;
					}

					// Active property controls
					if (curOv = findPartByShape(info.index); curOv) {
						if (curOv->overrideEmissive) {
							float ec[3]{ curOv->emissiveR, curOv->emissiveG, curOv->emissiveB };
							if (ImGui::ColorEdit3("Emissive Color##matEC", ec)) {
								curOv->emissiveR = ec[0]; curOv->emissiveG = ec[1]; curOv->emissiveB = ec[2];
								changed = true;
							}
							if (ImGui::SliderFloat("Emissive Mult##matEM", &curOv->emissiveMult, 0.0f, 15.0f, "%.2f")) changed = true;
						}
						if (curOv->overrideSpecular && info.shaderKind == "Lighting") {
							float sc[3]{ curOv->specularR, curOv->specularG, curOv->specularB };
							if (ImGui::ColorEdit3("Specular Color##matSC", sc)) {
								curOv->specularR = sc[0]; curOv->specularG = sc[1]; curOv->specularB = sc[2];
								changed = true;
							}
							if (ImGui::SliderFloat("Glossiness##matGl", &curOv->specularPower, 1.0f, 200.0f, "%.1f")) changed = true;
							if (ImGui::SliderFloat("Spec Strength##matSS", &curOv->specularStrength, 0.0f, 8.0f, "%.2f")) changed = true;
						}
						if (curOv->overrideEnvMap && info.hasEnvMap) {
							if (ImGui::SliderFloat("EnvMap Scale##matEv", &curOv->envMapScale, 0.0f, 6.0f, "%.2f")) changed = true;
						}
						if (curOv->overrideAlpha) {
							if (ImGui::SliderFloat("Alpha##matAl", &curOv->alpha, 0.05f, 1.0f, "%.2f")) changed = true;
						}
					}
				}
				ImGui::EndChild();
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(std::format("Presets & Library ({})###mtLibTab", presets.size()).c_str())) {
				ImGui::TextColored(kMuted, "Selected part: #%u %s  |  Click row to apply preset to this part.", info.index, info.name.c_str());
				if (ImGui::BeginTable("mtPrTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, editorH - 22.0f))) {
					ImGui::TableSetupColumn("Preset", ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("Cat", ImGuiTableColumnFlags_WidthFixed, 58.0f);
					ImGui::TableSetupColumn("Effects", ImGuiTableColumnFlags_WidthStretch, 0.95f);
					ImGui::TableSetupColumn("Apply", ImGuiTableColumnFlags_WidthFixed, 108.0f);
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
						ImGui::TextColored(mp.builtin ? kMuted : kGood, "%s", mp.category.c_str());
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", SummarizeMaterialFlags(mp.props).c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("All Parts")) {
							for (const auto& sm : a_snap.subMeshes) {
								applyPresetToInfo(sm, mp.props);
							}
						}
						if (!mp.builtin) {
							ImGui::SameLine(0.0f, 3.0f);
							if (ImGui::SmallButton("X")) {
								std::string msg;
								lib->RemoveMaterialPreset(mp.name, msg);
							}
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		// Bottom Applied Sub-Mesh Overrides
		PruneEmptyMaterialParts(s_edited);
		DrawAppliedSectionHeader("mt", "Applied Material Overrides", s_edited.parts.size(), []() {
			s_edited.parts.clear();
			s_suppress = 4;
			Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveMaterial(); });
		});

		if (s_edited.parts.empty()) {
			ImGui::TextColored(kMuted, "  No material overrides applied.");
		} else {
			const float appH = std::min(96.0f, std::max(50.0f, ImGui::GetContentRegionAvail().y - 4.0f));
			if (ImGui::BeginTable("matAppTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, appH))) {
				ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 28.0f);
				ImGui::TableSetupColumn("Part", ImGuiTableColumnFlags_WidthStretch, 0.9f);
				ImGui::TableSetupColumn("Properties", ImGuiTableColumnFlags_WidthStretch, 1.15f);
				ImGui::TableSetupColumn("Del", ImGuiTableColumnFlags_WidthFixed, 34.0f);
				for (int i = 0; i < static_cast<int>(s_edited.parts.size()); ++i) {
					auto& p = s_edited.parts[i];
					ImGui::PushID(700 + i);
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					if (ImGui::Checkbox("##mtEn", &p.enabled)) {
						changed = true;
					}
					ImGui::TableNextColumn();
					if (ImGui::Selectable(std::format("#{} {}##mtAppRow", p.shapeIndex, p.shapeName.empty() ? "*" : p.shapeName).c_str(),
							false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
						for (int si = 0; si < static_cast<int>(a_snap.subMeshes.size()); ++si) {
							if (static_cast<std::int32_t>(a_snap.subMeshes[si].index) == p.shapeIndex) {
								s_selShapeIdx = si;
								break;
							}
						}
					}
					ImGui::TableNextColumn();
					ImGui::TextColored(kMuted, "%s", SummarizeMaterialFlags(p).c_str());
					ImGui::TableNextColumn();
					if (ImGui::SmallButton("X")) {
						if (s_edited.parts.size() <= 1) {
							s_edited.parts.clear();
							s_suppress = 4;
							Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveMaterial(); });
						} else {
							s_edited.parts.erase(s_edited.parts.begin() + i);
							changed = true;
						}
						ImGui::PopID();
						break;
					}
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
		}

		if (changed) {
			PruneEmptyMaterialParts(s_edited);
			if (s_edited.parts.empty()) {
				s_suppress = 4;
				Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveMaterial(); });
			} else {
				s_edited.enabled = true;
				s_suppress = 4;
				const auto copy = s_edited;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewMaterial(copy); });
			}
		}
	}

	// =========================================================================
	// Module 4: Overlay EffectShaders + Click-Row Preview + Local Shader Library
	// =========================================================================

	void DrawShadersTab(const Preview::SessionSnapshot& a_snap)
	{
		const auto&                      r = a_snap.report;
		auto*                            lib = Assets::EffectLibrary::GetSingleton();
		static RE::FormID                s_lastRefID = 0;
		static bool                      s_lastDirty = false;
		static Runtime::EffectShaderRule s_edited{};
		static int                       s_suppress = 0;

		SyncEditedState(r.refFormID, a_snap.shaderDirty, a_snap.activeShaders,
			s_lastRefID, s_lastDirty, s_edited, s_suppress);

		bool changed = DrawTabTopBar("shd", s_edited.scope, !r.currentModelPath.empty(),
			a_snap.shaderDirty, a_snap.hasSavedShaderForTarget, a_snap.shaderActive,
			a_snap.activeShaders.scope, a_snap.activeShaders.key, "Krypton_Shaders.json",
			[]() { Queue([]() { Preview::PreviewSession::GetSingleton()->RevertActiveShaders(); }); });

		auto attachShader = [&](std::string_view a_spec, std::string_view a_name, RE::FormID a_id) {
			const auto normSpec = Runtime::NormalizeSpecKey(a_spec);
			if (std::ranges::any_of(s_edited.shaders, [&](const auto& e) { return e.shaderSpec == normSpec; })) {
				return;
			}
			Runtime::EffectShaderEntry entry;
			entry.shaderSpec = normSpec;
			entry.shaderName = a_name.empty() ? entry.shaderSpec : std::string(a_name);
			entry.shaderFormID = a_id;
			entry.enabled = true;
			s_edited.shaders.push_back(std::move(entry));
			s_edited.enabled = true;
			changed = true;
		};

		const auto  favs = lib->GetShaderFavorites();
		const float appliedBlockH = s_edited.shaders.empty() ? 48.0f : 120.0f;
		const float pickerH = std::max(120.0f, ImGui::GetContentRegionAvail().y - appliedBlockH - 54.0f);

		if (ImGui::BeginTabBar("shaderPickerTabs")) {
			if (ImGui::BeginTabItem("Browse##sh")) {
				static char        s_search[96]{};
				static std::string s_cat = "All";
				ImGui::SetNextItemWidth(220.0f);
				ImGui::InputTextWithHint("##shSearch", "Search EFSH (click row to preview)...", s_search, sizeof(s_search));
				const std::string qLow = FormUtils::ToLower(s_search);

				static constexpr const char* kCats[] = { "All", "Fire", "Frost", "Shock", "Magic", "Ghost", "Dark", "Other" };
				for (int ci = 0; ci < IM_ARRAYSIZE(kCats); ++ci) {
					if (ci > 0) ImGui::SameLine(0.0f, 3.0f);
					if (DrawTogglePillButton(kCats[ci], s_cat == kCats[ci])) {
						s_cat = kCats[ci];
					}
				}

				const auto& catalog = Runtime::EffectShaderEngine::GetSingleton()->GetCatalog();
				if (ImGui::BeginTable("shCatTbl", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, pickerH))) {
					ImGui::TableSetupColumn("Col", ImGuiTableColumnFlags_WidthFixed, 20.0f);
					ImGui::TableSetupColumn("Cat", ImGuiTableColumnFlags_WidthFixed, 46.0f);
					ImGui::TableSetupColumn("EditorID", ImGuiTableColumnFlags_WidthStretch, 1.1f);
					ImGui::TableSetupColumn("Plugin", ImGuiTableColumnFlags_WidthStretch, 0.65f);
					ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 96.0f);
					ImGui::TableHeadersRow();

					int shown = 0;
					for (int i = 0; i < static_cast<int>(catalog.size()) && shown < 250; ++i) {
						const auto& e = catalog[i];
						if (s_cat != "All" && e.category != s_cat) continue;
						if (!qLow.empty() &&
							FormUtils::ToLower(e.editorID).find(qLow) == std::string::npos &&
							FormUtils::ToLower(e.plugin).find(qLow) == std::string::npos) {
							continue;
						}
						++shown;
						const bool previewing = (a_snap.auditionShaderID == e.formID && e.formID != 0);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (previewing) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}
						ImGui::TableNextColumn();
						ImGui::ColorButton("##sc", ImVec4(e.r, e.g, e.b, 1.0f), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(12, 12));
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", e.category.c_str());
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}{}##shRow", e.editorID, previewing ? " [Preview]" : "").c_str(),
								previewing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							const RE::FormID sid = e.formID;
							Queue([sid]() { Preview::PreviewSession::GetSingleton()->ShowShaderAudition(sid); });
						}
						if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click row to preview\n%s\nFill:%d Particles:%d", e.formSpec.c_str(), e.hasFill, e.hasParticles);
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", e.plugin.c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("+ Add")) {
							attachShader(e.formSpec, e.editorID, e.formID);
						}
						ImGui::SameLine(0.0f, 3.0f);
						const bool inLib = lib->ContainsShader(e.formSpec);
						if (DrawTogglePillButton("+Lib", inLib, "Save / remove from local Shader Library")) {
							std::string msg;
							if (inLib) lib->RemoveShaderFavorite(e.formSpec, msg);
							else lib->AddShaderFavorite({ e.editorID, e.formSpec, e.editorID, e.plugin, e.category, e.formID }, msg);
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(std::format("Library ({})###shLibTab", favs.size()).c_str())) {
				if (ImGui::BeginTable("shFavTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, pickerH))) {
					ImGui::TableSetupColumn("Cat", ImGuiTableColumnFlags_WidthFixed, 54.0f);
					ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("Plugin", ImGuiTableColumnFlags_WidthFixed, 92.0f);
					ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 92.0f);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(favs.size()); ++i) {
						const auto&      f = favs[i];
						const RE::FormID sid = f.formID;
						const bool       previewing = (sid != 0 && a_snap.auditionShaderID == sid);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (previewing) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kGood, "%s", f.category.c_str());
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}{}##shFRow", f.name, previewing ? " [Preview]" : "").c_str(),
								previewing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							Queue([sid]() { Preview::PreviewSession::GetSingleton()->ShowShaderAudition(sid); });
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", f.plugin.c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("+ Add")) attachShader(f.formSpec, f.name, sid);
						ImGui::SameLine(0.0f, 3.0f);
						if (ImGui::SmallButton("X")) {
							std::string msg;
							lib->RemoveShaderFavorite(f.formSpec, msg);
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Scan Scene##sh")) {
				if (ImGui::SmallButton("Scan Active World Shaders##shSc")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RefreshActiveShadersScan(); });
				}
				ImGui::SameLine();
				ImGui::TextColored(kMuted, "%zu active (click row to preview)", a_snap.activeShaderHits.size());
				if (ImGui::BeginTable("shActTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, pickerH))) {
					ImGui::TableSetupColumn("Dist", ImGuiTableColumnFlags_WidthFixed, 50.0f);
					ImGui::TableSetupColumn("On Object", ImGuiTableColumnFlags_WidthStretch, 0.85f);
					ImGui::TableSetupColumn("Shader", ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 96.0f);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(a_snap.activeShaderHits.size()); ++i) {
						const auto& hHit = a_snap.activeShaderHits[i];
						const bool  previewing = (hHit.shaderFormID != 0 && a_snap.auditionShaderID == hHit.shaderFormID);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (previewing) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%.0f", hHit.distance);
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(hHit.targetName.c_str());
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{} [{}]{}##shARow", hHit.editorID, hHit.plugin, previewing ? " [Preview]" : "").c_str(),
								previewing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							const RE::FormID sid = hHit.shaderFormID;
							Queue([sid]() { Preview::PreviewSession::GetSingleton()->ShowShaderAudition(sid); });
						}
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("+ Add")) attachShader(hHit.formSpec, hHit.editorID, hHit.shaderFormID);
						ImGui::SameLine(0.0f, 3.0f);
						const bool inLib = lib->ContainsShader(hHit.formSpec);
						if (DrawTogglePillButton("+Lib", inLib, "Save / remove from local Shader Library")) {
							std::string msg;
							if (inLib) lib->RemoveShaderFavorite(hHit.formSpec, msg);
							else lib->AddShaderFavorite({ hHit.editorID, hHit.formSpec, hHit.editorID, hHit.plugin, "Collected", hHit.shaderFormID }, msg);
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		DrawAppliedSectionHeader("sh", "Applied Shaders", s_edited.shaders.size(), []() {
			s_edited.shaders.clear();
			s_suppress = 4;
			Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveShaders(); });
		});

		if (s_edited.shaders.empty()) {
			ImGui::TextColored(kMuted, "  No EffectShaders attached.");
		} else {
			const float appH = std::min(104.0f, std::max(54.0f, ImGui::GetContentRegionAvail().y - 4.0f));
			if (ImGui::BeginTable("shAppTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, appH))) {
				ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 28.0f);
				ImGui::TableSetupColumn("Shader", ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableSetupColumn("Condition", ImGuiTableColumnFlags_WidthFixed, 132.0f);
				ImGui::TableSetupColumn("Del", ImGuiTableColumnFlags_WidthFixed, 34.0f);
				for (int i = 0; i < static_cast<int>(s_edited.shaders.size()); ++i) {
					auto& sh = s_edited.shaders[i];
					ImGui::PushID(600 + i);
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					if (ImGui::Checkbox("##shEn", &sh.enabled)) {
						s_edited.enabled = true;
						changed = true;
					}
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(sh.shaderName.c_str());
					if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", sh.shaderSpec.c_str());
					ImGui::TableNextColumn();
					if (DrawConditionSelector("shC", sh.condition, 118.0f)) changed = true;
					ImGui::TableNextColumn();
					if (ImGui::SmallButton("X")) {
						if (s_edited.shaders.size() <= 1) {
							s_edited.shaders.clear();
							s_suppress = 4;
							Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveShaders(); });
						} else {
							s_edited.shaders.erase(s_edited.shaders.begin() + i);
							changed = true;
						}
						ImGui::PopID();
						break;
					}
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
		}

		if (changed) {
			s_suppress = 4;
			const auto copy = s_edited;
			Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewShaders(copy); });
		}
	}

	// =========================================================================
	// Module 5: Positional 3D Sound + Click-Row Audition + Local Sound Library
	// =========================================================================

	void DrawSoundsTab(const Preview::SessionSnapshot& a_snap)
	{
		const auto&               r = a_snap.report;
		auto*                     lib = Assets::EffectLibrary::GetSingleton();
		static RE::FormID         s_lastRefID = 0;
		static bool               s_lastDirty = false;
		static Runtime::SoundRule s_edited{};
		static int                s_suppress = 0;

		SyncEditedState(r.refFormID, a_snap.soundDirty, a_snap.activeSounds,
			s_lastRefID, s_lastDirty, s_edited, s_suppress);

		bool changed = DrawTabTopBar("snd", s_edited.scope, !r.currentModelPath.empty(),
			a_snap.soundDirty, a_snap.hasSavedSoundForTarget, a_snap.soundActive,
			a_snap.activeSounds.scope, a_snap.activeSounds.key, "Krypton_Sounds.json",
			[]() { Queue([]() { Preview::PreviewSession::GetSingleton()->RevertActiveSounds(); }); });

		auto attachSound = [&](std::string_view a_spec, std::string_view a_name, RE::FormID a_id) {
			const auto normSpec = Runtime::NormalizeSpecKey(a_spec);
			if (std::ranges::any_of(s_edited.sounds, [&](const auto& e) { return e.soundSpec == normSpec; })) {
				return;
			}
			Runtime::SoundAttachment s;
			s.soundSpec = normSpec;
			s.soundName = a_name.empty() ? s.soundSpec : std::string(a_name);
			s.soundFormID = a_id;
			s.volume = 1.0f;
			s.enabled = true;
			s_edited.sounds.push_back(std::move(s));
			s_edited.enabled = true;
			changed = true;
		};

		const auto  favs = lib->GetSoundFavorites();
		const float appliedBlockH = s_edited.sounds.empty() ? 48.0f : 120.0f;
		const float pickerH = std::max(120.0f, ImGui::GetContentRegionAvail().y - appliedBlockH - 54.0f);

		if (ImGui::BeginTabBar("soundPickerTabs")) {
			if (ImGui::BeginTabItem("Browse##sn")) {
				static char        s_search[96]{};
				static bool        s_loopOnly = true;
				static std::string s_cat = "All";

				ImGui::SetNextItemWidth(190.0f);
				ImGui::InputTextWithHint("##snSearch", "Search sound (click row to listen)...", s_search, sizeof(s_search));
				ImGui::SameLine();
				ImGui::Checkbox("Looping only##snLp", &s_loopOnly);
				const std::string qLow = FormUtils::ToLower(s_search);

				static constexpr const char* kCats[] = { "All", "Fire", "Water", "Magic", "Ambient", "Mech", "Creepy", "Other" };
				for (int ci = 0; ci < IM_ARRAYSIZE(kCats); ++ci) {
					if (ci > 0) ImGui::SameLine(0.0f, 3.0f);
					if (DrawTogglePillButton(kCats[ci], s_cat == kCats[ci])) {
						s_cat = kCats[ci];
					}
				}

				const auto& catalog = Runtime::SoundAttachEngine::GetSingleton()->GetCatalog();
				if (ImGui::BeginTable("snCatTbl", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, pickerH))) {
					ImGui::TableSetupColumn("Cat", ImGuiTableColumnFlags_WidthFixed, 54.0f);
					ImGui::TableSetupColumn("Sound EditorID", ImGuiTableColumnFlags_WidthStretch, 1.15f);
					ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 32.0f);
					ImGui::TableSetupColumn("Plugin", ImGuiTableColumnFlags_WidthStretch, 0.58f);
					ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 96.0f);
					ImGui::TableHeadersRow();

					int shown = 0;
					for (int i = 0; i < static_cast<int>(catalog.size()) && shown < 250; ++i) {
						const auto& e = catalog[i];
						if (s_loopOnly && !e.isLooping) continue;
						if (s_cat != "All" && e.category != s_cat) continue;
						if (!qLow.empty() &&
							FormUtils::ToLower(e.editorID).find(qLow) == std::string::npos &&
							FormUtils::ToLower(e.plugin).find(qLow) == std::string::npos) {
							continue;
						}
						++shown;
						const bool playing = (e.formID != 0 && a_snap.auditionSoundID == e.formID);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (playing) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", e.category.c_str());
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}{}##snRow", e.editorID, playing ? " [Playing]" : "").c_str(),
								playing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							const auto id = e.formID;
							Queue([id]() { Preview::PreviewSession::GetSingleton()->TestPlaySound(id, 1.0f); });
						}
						if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click row to listen\n%s", e.formSpec.c_str());
						ImGui::TableNextColumn();
						ImGui::TextColored(e.isLooping ? kGood : kMuted, "%s", e.isLooping ? "LP" : "1x");
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", e.plugin.c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("+ Add")) {
							attachSound(e.formSpec, e.editorID, e.formID);
						}
						ImGui::SameLine(0.0f, 3.0f);
						const bool inLib = lib->ContainsSound(e.formSpec);
						if (DrawTogglePillButton("+Lib", inLib, "Save / remove from local Sound Library")) {
							std::string msg;
							if (inLib) lib->RemoveSoundFavorite(e.formSpec, msg);
							else lib->AddSoundFavorite({ e.editorID, e.formSpec, e.editorID, e.plugin, e.category, e.isLooping, e.formID }, msg);
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(std::format("Library ({})###snLibTab", favs.size()).c_str())) {
				if (ImGui::BeginTable("snFavTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, pickerH))) {
					ImGui::TableSetupColumn("Cat", ImGuiTableColumnFlags_WidthFixed, 54.0f);
					ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("Plugin", ImGuiTableColumnFlags_WidthFixed, 92.0f);
					ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 92.0f);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(favs.size()); ++i) {
						const auto&      f = favs[i];
						const RE::FormID id = f.formID;
						const bool       playing = (id != 0 && a_snap.auditionSoundID == id);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (playing) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kGood, "%s", f.category.c_str());
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}{}##snFRow", f.name, playing ? " [Playing]" : "").c_str(),
								playing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							Queue([id]() { Preview::PreviewSession::GetSingleton()->TestPlaySound(id, 1.0f); });
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%s", f.plugin.c_str());
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("+ Add")) attachSound(f.formSpec, f.name, id);
						ImGui::SameLine(0.0f, 3.0f);
						if (ImGui::SmallButton("X")) {
							std::string msg;
							lib->RemoveSoundFavorite(f.formSpec, msg);
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Scan Scene##sn")) {
				if (ImGui::SmallButton("Scan Nearby World Sounds##snSc")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RefreshNearbySounds(); });
				}
				ImGui::SameLine();
				ImGui::TextColored(kMuted, "%zu nearby (click row to listen)", a_snap.nearbySoundHits.size());
				if (ImGui::BeginTable("snNearTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, pickerH))) {
					ImGui::TableSetupColumn("Dist", ImGuiTableColumnFlags_WidthFixed, 50.0f);
					ImGui::TableSetupColumn("Source Object", ImGuiTableColumnFlags_WidthStretch, 0.85f);
					ImGui::TableSetupColumn("Sound", ImGuiTableColumnFlags_WidthStretch, 1.0f);
					ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 96.0f);
					ImGui::TableHeadersRow();
					for (int i = 0; i < static_cast<int>(a_snap.nearbySoundHits.size()); ++i) {
						const auto& n = a_snap.nearbySoundHits[i];
						const bool  playing = (n.soundFormID != 0 && a_snap.auditionSoundID == n.soundFormID);
						ImGui::PushID(i);
						ImGui::TableNextRow();
						if (playing) {
							ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
						}
						ImGui::TableNextColumn();
						ImGui::TextColored(kMuted, "%.0f", n.distance);
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(n.objectName.c_str());
						ImGui::TableNextColumn();
						if (ImGui::Selectable(std::format("{}{}{}##snNRow",
								n.soundName, n.isLooping ? " [LP]" : "", playing ? " [Playing]" : "").c_str(),
								playing, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
							const auto id = n.soundFormID;
							Queue([id]() { Preview::PreviewSession::GetSingleton()->TestPlaySound(id, 1.0f); });
						}
						ImGui::TableNextColumn();
						if (ImGui::SmallButton("+ Add")) attachSound(n.soundSpec, n.soundName, n.soundFormID);
						ImGui::SameLine(0.0f, 3.0f);
						const bool inLib = lib->ContainsSound(n.soundSpec);
						if (DrawTogglePillButton("+Lib", inLib, "Save / remove from local Sound Library")) {
							std::string msg;
							if (inLib) lib->RemoveSoundFavorite(n.soundSpec, msg);
							else lib->AddSoundFavorite({ n.soundName, n.soundSpec, n.soundName, "", "Collected", n.isLooping, n.soundFormID }, msg);
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		DrawAppliedSectionHeader("sn", "Applied 3D Sounds", s_edited.sounds.size(), []() {
			s_edited.sounds.clear();
			s_suppress = 4;
			Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveSounds(); });
		});

		if (s_edited.sounds.empty()) {
			ImGui::TextColored(kMuted, "  No 3D sounds attached.");
		} else {
			const float appH = std::min(104.0f, std::max(54.0f, ImGui::GetContentRegionAvail().y - 4.0f));
			if (ImGui::BeginTable("snAppTbl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0.0f, appH))) {
				ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 28.0f);
				ImGui::TableSetupColumn("Sound", ImGuiTableColumnFlags_WidthStretch, 0.9f);
				ImGui::TableSetupColumn("Vol / Cond", ImGuiTableColumnFlags_WidthStretch, 1.15f);
				ImGui::TableSetupColumn("Del", ImGuiTableColumnFlags_WidthFixed, 34.0f);
				for (int i = 0; i < static_cast<int>(s_edited.sounds.size()); ++i) {
					auto&      snd = s_edited.sounds[i];
					const auto id = snd.soundFormID;
					const bool playing = (id != 0 && a_snap.auditionSoundID == id);
					ImGui::PushID(800 + i);
					ImGui::TableNextRow();
					if (playing) {
						ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, Theme::kRowSelectedCol32);
					}
					ImGui::TableNextColumn();
					if (ImGui::Checkbox("##snEn", &snd.enabled)) {
						s_edited.enabled = true;
						changed = true;
					}
					ImGui::TableNextColumn();
					if (ImGui::Selectable(std::format("{}{}##snAppRow", snd.soundName, playing ? " [Playing]" : "").c_str(),
							playing, ImGuiSelectableFlags_AllowOverlap)) {
						const float vol = snd.volume;
						Queue([id, vol]() { Preview::PreviewSession::GetSingleton()->TestPlaySound(id, vol); });
					}
					if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click name to audition\n%s", snd.soundSpec.c_str());
					ImGui::TableNextColumn();
					ImGui::SetNextItemWidth(72.0f);
					if (ImGui::SliderFloat("##snVol", &snd.volume, 0.05f, 2.0f, "%.2f")) changed = true;
					ImGui::SameLine(0.0f, 3.0f);
					if (DrawConditionSelector("snC", snd.condition, 94.0f)) changed = true;
					ImGui::TableNextColumn();
					if (ImGui::SmallButton("X")) {
						if (s_edited.sounds.size() <= 1) {
							s_edited.sounds.clear();
							s_suppress = 4;
							Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveSounds(); });
						} else {
							s_edited.sounds.erase(s_edited.sounds.begin() + i);
							changed = true;
						}
						ImGui::PopID();
						break;
					}
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
		}

		if (changed) {
			s_suppress = 4;
			const auto copy = s_edited;
			Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewSounds(copy); });
		}
	}
}
