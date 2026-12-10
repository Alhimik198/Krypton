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
#include "UI/AssetBrowser.h"
#include "UI/ScopeStats.h"
#include "UI/Theme.h"
#include "UI/TransformGizmo.h"
#include "UI/Widgets.h"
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

		Preview::PreviewSession* Session()
		{
			return Preview::PreviewSession::GetSingleton();
		}

		std::string ExtractFileName(std::string_view a_path)
		{
			if (a_path.empty()) {
				return {};
			}
			const auto slash = a_path.find_last_of("\\/");
			return std::string(slash == std::string_view::npos ? a_path : a_path.substr(slash + 1));
		}

		constexpr auto kListFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;

		// "Applies to:" scope picker, with how many loaded objects each choice touches.
		bool DrawScopeBar(const char* a_id, Runtime::EffectScope& a_scope, bool a_hasModel, RE::FormID a_refID)
		{
			bool       changed = false;
			int        scopeInt = static_cast<int>(a_scope);
			const auto counts = GetScopeCounts(a_refID);
			ImGui::TextColored(kMuted, "%s", Tr("Applies to:"));
			ImGui::SameLine();
			if (ImGui::RadioButton(std::format("{}##{}", Tr("only this object"), a_id).c_str(), &scopeInt, 0)) {
				a_scope = Runtime::EffectScope::Reference;
				changed = true;
			}
			ImGui::SameLine();
			const std::string baseLbl = counts.ready ? TrF("all copies (~{})", counts.sameBase) : std::string(Tr("all copies"));
			if (ImGui::RadioButton(std::format("{}##{}b", baseLbl, a_id).c_str(), &scopeInt, 1)) {
				a_scope = Runtime::EffectScope::BaseForm;
				changed = true;
			}
			Widgets::Tooltip(Tr("Every object in the world with the same base form. The number counts the ones loaded nearby."));
			ImGui::SameLine();
			ImGui::BeginDisabled(!a_hasModel);
			const std::string mdlLbl = counts.ready ? TrF("same model (~{})", counts.sameModel) : std::string(Tr("same model"));
			if (ImGui::RadioButton(std::format("{}##{}m", mdlLbl, a_id).c_str(), &scopeInt, 2)) {
				a_scope = Runtime::EffectScope::ModelPath;
				changed = true;
			}
			ImGui::EndDisabled();
			Widgets::Tooltip(Tr("Every object that uses the same .nif model, whatever its form. The number counts the ones loaded nearby."));
			return changed;
		}

		template <typename UndoFn>
		bool DrawTabTopBar(const char* a_id, Runtime::EffectScope& a_scope, bool a_hasModel, RE::FormID a_refID, bool a_dirty, bool a_hasSaved,
			bool a_active, const Runtime::EffectScope a_ruleScope, std::string_view a_ruleKey, const char* a_jsonFile, UndoFn&& a_onUndoTab)
		{
			const bool scopeChanged = DrawScopeBar(a_id, a_scope, a_hasModel, a_refID);
			if (a_dirty) {
				ImGui::TextColored(kWarn, "%s", Tr("Unsaved preview. Press Save at the top to keep it."));
				ImGui::SameLine();
				if (ImGui::SmallButton(std::format("{}##{}undo", Tr("Discard tab"), a_id).c_str())) {
					a_onUndoTab();
				}
				Widgets::Tooltip(Tr("Throw away the unsaved changes of this tab only."));
			} else if (a_hasSaved) {
				ImGui::TextColored(kGood, "%s", TrF("Saved ({})", Widgets::ScopeName(static_cast<int>(a_ruleScope))).c_str());
				Widgets::Tooltip(TrF("Stored in {}", a_jsonFile).c_str());
			} else if (a_active) {
				ImGui::TextColored(kAccent, "%s", TrF("Comes from a saved rule for {}", Widgets::ScopeName(static_cast<int>(a_ruleScope))).c_str());
				Widgets::Tooltip(TrF("Rule key: {}\nFile: {}", a_ruleKey, a_jsonFile).c_str());
			} else {
				ImGui::TextColored(kMuted, "%s", Tr("Nothing here yet. Click an entry in a list below to try it on the object."));
			}
			ImGui::Separator();
			return scopeChanged;
		}

		// Title of the "on this object" list with a "remove all" button. Removing a saved rule asks first.
		template <typename ClearFn>
		void DrawAppliedHeader(const char* a_id, const char* a_label, std::size_t a_count, bool a_hasSaved, ClearFn&& a_onClearAll)
		{
			ImGui::Separator();
			ImGui::TextColored(kAccent, "%s (%zu)", a_label, a_count);
			ImGui::SameLine();
			ImGui::BeginDisabled(a_count == 0);
			if (Widgets::DangerButton(std::format("{}##{}Clr", Tr("Remove all"), a_id).c_str(), ImVec2(0, 0), true)) {
				if (a_hasSaved) {
					Widgets::Confirm(Tr("Remove everything from this tab?"),
						Tr("The saved rule of this tab is deleted from Krypton's files and the object goes back to normal."),
						Tr("Remove"), std::function<void()>(a_onClearAll));
				} else {
					a_onClearAll();
				}
			}
			ImGui::EndDisabled();
			Widgets::Tooltip(a_hasSaved ? Tr("Deletes the saved rule of this tab (asks first).") : Tr("Removes all entries from the preview."));
		}

		// Small "x" in an "on this object" row. Removing the last entry of a saved rule deletes the rule.
		bool RemoveRowButton(bool a_lastOfSaved, std::function<void()> a_remove)
		{
			const bool clicked = ImGui::SmallButton("x");
			Widgets::Tooltip(a_lastOfSaved ? Tr("Remove (this deletes the saved rule, asks first)") : Tr("Remove from the list"));
			if (clicked) {
				if (a_lastOfSaved) {
					Widgets::Confirm(Tr("Delete the saved rule?"), Tr("This is the last entry: removing it deletes the saved rule of this tab."),
						Tr("Delete"), std::move(a_remove));
				} else {
					a_remove();
				}
			}
			return clicked;
		}

		bool DrawConditionSelector(const char* a_id, Runtime::EffectCondition& a_cond, float a_comboWidth = 150.0f)
		{
			bool        changed = false;
			const char* names[] = { Tr("Always"), Tr("At night (19-06)"), Tr("By day (06-19)"), Tr("Indoors only"), Tr("Outdoors only"),
				Tr("Custom hours") };
			int modeInt = static_cast<int>(a_cond.mode);
			ImGui::SetNextItemWidth(a_comboWidth);
			if (ImGui::Combo(std::format("##cond{}", a_id).c_str(), &modeInt, names, IM_ARRAYSIZE(names))) {
				a_cond.mode = static_cast<Runtime::ConditionMode>(modeInt);
				changed = true;
			}
			Widgets::Tooltip(Tr("When this entry is active."));
			if (a_cond.mode == Runtime::ConditionMode::CustomHours) {
				ImGui::SameLine();
				ImGui::SetNextItemWidth(64.0f);
				changed |= ImGui::DragFloat(std::format("##from{}", a_id).c_str(), &a_cond.startHour, 0.25f, 0.0f, 24.0f, Tr("from %.1fh"));
				ImGui::SameLine();
				ImGui::SetNextItemWidth(64.0f);
				changed |= ImGui::DragFloat(std::format("##to{}", a_id).c_str(), &a_cond.endHour, 0.25f, 0.0f, 24.0f, Tr("to %.1fh"));
			}
			return changed;
		}

		bool HasAnyMaterialFlag(const Runtime::SubMeshOverride& a_p)
		{
			return a_p.hidden || a_p.overrideEmissive || a_p.overrideSpecular || a_p.overrideEnvMap || a_p.overrideAlpha ||
			       a_p.disableSnow || a_p.forceTwoSided;
		}

		void PruneEmptyMaterialParts(Runtime::MaterialRule& a_rule)
		{
			std::erase_if(a_rule.parts, [](const Runtime::SubMeshOverride& a_p) { return !HasAnyMaterialFlag(a_p); });
		}

		std::string SummarizeMaterialFlags(const Runtime::SubMeshOverride& a_p)
		{
			std::string out;
			auto        add = [&](std::string_view a_s) {
				if (!out.empty()) out += ", ";
				out += a_s;
			};
			if (a_p.hidden) add(Tr("hidden"));
			if (a_p.overrideEmissive) add(TrF("glow x{:.1f}", a_p.emissiveMult));
			if (a_p.overrideSpecular) add(Tr("shine"));
			if (a_p.overrideEnvMap) add(Tr("reflection"));
			if (a_p.overrideAlpha) add(TrF("opacity {:.2f}", a_p.alpha));
			if (a_p.disableSnow) add(Tr("no snow"));
			if (a_p.forceTwoSided) add(Tr("two-sided"));
			return out.empty() ? std::string(Tr("unchanged")) : out;
		}

		const char* AnimName(Runtime::LightAnimMode a_m)
		{
			switch (a_m) {
			case Runtime::LightAnimMode::Flicker: return Tr("flicker");
			case Runtime::LightAnimMode::Pulse: return Tr("pulse");
			case Runtime::LightAnimMode::ColorCycle: return Tr("color cycle");
			default: return Tr("steady");
			}
		}

		std::string SummarizeEmitter(const Runtime::EnbEmitter& a_em)
		{
			return TrF("brightness {:.1f}, radius {:.0f}, {}", a_em.intensity, a_em.radius, AnimName(a_em.animMode));
		}

		template <typename RuleT>
		void SyncEditedState(RE::FormID a_refID, bool a_dirty, const RuleT& a_snapRule, RE::FormID& a_lastRefID, bool& a_lastDirty,
			RuleT& a_edited, int& a_suppress)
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

		// Library operations report their result (success or the reason it failed) as a notification.
		void LibResult(bool a_ok, const std::string& a_msg)
		{
			if (!a_msg.empty()) {
				Widgets::Notify(Widgets::TranslateStatus(a_msg));
			} else if (!a_ok) {
				Widgets::Notify(Tr("Library: the change could not be saved (see Krypton.log)."));
			}
		}

		// Trying something on is over once it is added for real.
		void StopAuditions()
		{
			Queue([]() { Session()->StopAllAuditions(); });
		}

		// Library star: "+" adds to the personal library, "*" (highlighted) removes.
		bool LibraryStar(bool a_inLib)
		{
			return Widgets::Chip(a_inLib ? "*##lib" : "+##lib", a_inLib,
				a_inLib ? Tr("In your library (click to remove)") : Tr("Add to your library for quick access"));
		}

		void PreviewMark(bool a_previewing)
		{
			if (a_previewing) {
				ImGui::SameLine(0.0f, 6.0f);
				Widgets::Badge(Tr("preview"), kAccent);
			}
		}

		bool StopPreviewButton(bool a_active, const char* a_id)
		{
			if (!a_active) {
				return false;
			}
			ImGui::SameLine();
			const bool clicked = Widgets::PrimaryButton(std::format("{}##{}", Tr("Stop preview"), a_id).c_str(), ImVec2(0, 0), true);
			if (clicked) {
				Queue([]() { Session()->StopAllAuditions(); });
			}
			return clicked;
		}

		// Shared "browse game forms" list for shaders and sounds: word search, category and plugin filter.
		struct FormListState
		{
			char                     search[96]{};
			std::string              cat{ "*" };
			int                      plugin{ 0 };  // 0 = all
			std::vector<std::string> plugins;
			std::size_t              pluginsFor{ static_cast<std::size_t>(-1) };
			std::string              lastKey;
			std::vector<int>         rows;
		};

		template <class Entry, class Filter>
		void FilterCatalog(FormListState& a_st, const std::vector<Entry>& a_catalog, Filter&& a_extra, const std::string& a_extraKey)
		{
			if (a_st.pluginsFor != a_catalog.size()) {
				a_st.pluginsFor = a_catalog.size();
				std::set<std::string> uniq;
				for (const auto& e : a_catalog) uniq.insert(e.plugin);
				a_st.plugins.assign(uniq.begin(), uniq.end());
				a_st.plugin = 0;
			}
			const std::string key = std::format("{}|{}|{}|{}|{}", a_st.search, a_st.cat, a_st.plugin, a_catalog.size(), a_extraKey);
			if (key == a_st.lastKey) {
				return;
			}
			a_st.lastKey = key;
			a_st.rows.clear();
			const auto query = Widgets::ParseQuery(a_st.search);
			const std::string wantPlugin = a_st.plugin > 0 && a_st.plugin <= static_cast<int>(a_st.plugins.size()) ? a_st.plugins[a_st.plugin - 1] : "";
			std::vector<std::pair<int, int>> scored;
			for (int i = 0; i < static_cast<int>(a_catalog.size()); ++i) {
				const auto& e = a_catalog[i];
				if (a_st.cat != "*" && e.category != a_st.cat) continue;
				if (!wantPlugin.empty() && e.plugin != wantPlugin) continue;
				if (!a_extra(e)) continue;
				int score = 0;
				if (!query.Empty()) {
					score = Widgets::MatchScore(FormUtils::ToLower(e.editorID + " " + e.plugin + " " + e.category), query);
					if (score < 0) continue;
				}
				scored.emplace_back(-score, i);
			}
			if (!query.Empty()) {
				std::ranges::stable_sort(scored);
			}
			a_st.rows.reserve(scored.size());
			for (const auto& [_, i] : scored) a_st.rows.push_back(i);
		}

		void DrawFormListToolbar(FormListState& a_st, const char* a_hint, std::span<const char* const> a_cats, std::span<const char* const> a_catLabels)
		{
			Widgets::SearchBox("##flSearch", a_st.search, sizeof(a_st.search), a_hint, std::max(160.0f, ImGui::GetContentRegionAvail().x - 190.0f));
			ImGui::SameLine();
			ImGui::SetNextItemWidth(180.0f);
			const char* preview = a_st.plugin == 0 ? Tr("all plugins") : a_st.plugins[a_st.plugin - 1].c_str();
			if (ImGui::BeginCombo("##flPlugin", preview, ImGuiComboFlags_HeightLarge)) {
				if (ImGui::Selectable(Tr("all plugins"), a_st.plugin == 0)) a_st.plugin = 0;
				for (int i = 0; i < static_cast<int>(a_st.plugins.size()); ++i) {
					if (ImGui::Selectable(a_st.plugins[i].c_str(), a_st.plugin == i + 1)) a_st.plugin = i + 1;
				}
				ImGui::EndCombo();
			}
			Widgets::Tooltip(Tr("Show only entries from one plugin."));
			for (std::size_t ci = 0; ci < a_cats.size(); ++ci) {
				if (ci > 0) ImGui::SameLine(0.0f, 3.0f);
				if (Widgets::Chip(a_catLabels[ci], a_st.cat == a_cats[ci])) {
					a_st.cat = a_cats[ci];
				}
			}
		}
	}

	// =============================================================================================
	// Position (transform)
	// =============================================================================================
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
			ImGui::TextColored(kWarn, "%s", r.safetyWarning.empty() ? Tr("Position changes of temporary objects and actors cannot be saved.") :
			                                                           Widgets::TranslateStatus(r.safetyWarning).c_str());
		}

		if (a_snap.transDirty) {
			ImGui::TextColored(kWarn, "%s", Tr("Unsaved preview. Press Save at the top to keep it."));
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Discard tab##trUndo"))) {
				s_suppress = 4;
				Queue([]() { Session()->RevertActiveTransform(); });
			}
		} else if (a_snap.hasSavedTransForTarget) {
			ImGui::TextColored(kGood, "%s", Tr("Saved position (applied on every load)."));
		} else {
			ImGui::TextColored(kMuted, "%s", Tr("Original position. Drag the arrows in the world or type numbers below."));
		}
		ImGui::Separator();

		// Gizmo mode
		ImGui::TextColored(kAccent, "%s", Tr("Handles in the world:"));
		const struct
		{
			const char*               lbl;
			const char*               key;
			TransformGizmo::GizmoMode mode;
		} kModes[] = {
			{ Tr("Move"), "W", TransformGizmo::GizmoMode::Move },
			{ Tr("Rotate"), "E", TransformGizmo::GizmoMode::Rotate },
			{ Tr("Scale"), "R", TransformGizmo::GizmoMode::Scale },
			{ Tr("Off"), "Q", TransformGizmo::GizmoMode::Off },
		};
		for (const auto& m : kModes) {
			ImGui::SameLine(0.0f, 5.0f);
			if (Widgets::Chip(std::format("{} ({})##gzMode", m.lbl, m.key).c_str(), gizmo->GetMode() == m.mode)) {
				gizmo->SetMode(m.mode);
			}
		}
		const bool isLocal = (gizmo->GetSpace() == TransformGizmo::GizmoSpace::Local);
		ImGui::TextColored(kMuted, "%s", Tr("Axes:"));
		ImGui::SameLine();
		if (Widgets::Chip(Tr("World##gzW"), !isLocal, Tr("Arrows follow the world axes (north / east / up)."))) {
			gizmo->SetSpace(TransformGizmo::GizmoSpace::World);
		}
		ImGui::SameLine(0.0f, 3.0f);
		if (Widgets::Chip(Tr("Object##gzL"), isLocal, Tr("Arrows follow the object's own rotation."))) {
			gizmo->SetSpace(TransformGizmo::GizmoSpace::Local);
		}
		ImGui::SameLine(0.0f, 12.0f);
		bool pin = gizmo->IsPinVisible();
		if (ImGui::Checkbox(Tr("Always show##gzPin"), &pin)) {
			gizmo->SetPinVisible(pin);
		}
		Widgets::Tooltip(Tr("Keep the handles visible even when another tab is open."));
		ImGui::SameLine();
		bool snap = gizmo->IsSnapEnabled();
		if (ImGui::Checkbox(Tr("Snap to steps##gzSnap"), &snap)) {
			gizmo->SetSnapEnabled(snap);
		}
		Widgets::Tooltip(Tr("Move / rotate / scale in fixed steps (set below). Holding Ctrl while dragging does the same; Shift drags finely."));

		bool changed = false;
		bool isLiveDrag = false;
		bool commitNeeded = false;

		// Numbers (always visible)
		Widgets::SectionTitle(Tr("Exact values"));
		float pos3[3]{ s_edited.posX, s_edited.posY, s_edited.posZ };
		if (ImGui::DragFloat3(Tr("Position X Y Z##trP3"), pos3, 0.5f, 0.0f, 0.0f, "%.1f")) {
			s_edited.posX = pos3[0];
			s_edited.posY = pos3[1];
			s_edited.posZ = pos3[2];
			s_edited.hasTransform = s_edited.enabled = changed = true;
			if (ImGui::IsItemActive()) isLiveDrag = true;
		}
		if (ImGui::IsItemDeactivatedAfterEdit()) commitNeeded = true;
		Widgets::Tooltip(Tr("Drag to change, or double-click to type a number."));
		float rot3[3]{ s_edited.rotX, s_edited.rotY, s_edited.rotZ };
		if (ImGui::DragFloat3(Tr("Rotation X Y Z##trR3"), rot3, 0.5f, -180.0f, 180.0f, "%.1f°")) {
			s_edited.rotX = rot3[0];
			s_edited.rotY = rot3[1];
			s_edited.rotZ = rot3[2];
			s_edited.hasTransform = s_edited.enabled = changed = true;
			if (ImGui::IsItemActive()) isLiveDrag = true;
		}
		if (ImGui::IsItemDeactivatedAfterEdit()) commitNeeded = true;
		if (ImGui::DragFloat(Tr("Size##trSc"), &s_edited.scale, 0.01f, 0.05f, 10.0f, "%.2fx")) {
			s_edited.hasTransform = s_edited.enabled = changed = true;
			if (ImGui::IsItemActive()) isLiveDrag = true;
		}
		if (ImGui::IsItemDeactivatedAfterEdit()) commitNeeded = true;

		if (a_snap.transActive || a_snap.transDirty || a_snap.hasSavedTransForTarget) {
			bool on = s_edited.enabled;
			if (ImGui::Checkbox(Tr("Position change is on##trEnApp"), &on)) {
				s_edited.enabled = on;
				changed = true;
			}
			Widgets::Tooltip(Tr("Switch the whole position change off / on without deleting it."));
		}

		// Physics
		Widgets::SectionTitle(Tr("Physics"));
		bool frozen = s_edited.staticLock;
		if (ImGui::Checkbox(Tr("Freeze physics##trSL"), &frozen)) {
			s_edited.staticLock = frozen;
			s_edited.enabled = changed = true;
		}
		Widgets::Tooltip(Tr("Loose items (plates, books...) can no longer be knocked over. Furniture and buildings are always fixed anyway."));
		ImGui::SameLine(0.0f, 16.0f);
		bool noCol = s_edited.disableCollision;
		if (ImGui::Checkbox(Tr("No collision##trCol"), &noCol)) {
			s_edited.disableCollision = noCol;
			s_edited.enabled = changed = true;
		}
		Widgets::Tooltip(Tr("Characters and the camera pass through the object. It stays clickable in Krypton."));

		if (ImGui::Button(Tr("Put on the ground##trSnap"))) {
			s_suppress = 4;
			Queue([]() { Session()->SnapActiveToGround(); });
		}
		Widgets::Tooltip(Tr("Drop the object straight down until it touches the surface below."));
		ImGui::SameLine();
		const bool hasAny = a_snap.transActive || a_snap.transDirty || a_snap.hasSavedTransForTarget;
		ImGui::BeginDisabled(!hasAny);
		if (ImGui::Button(Tr("Back to the original position##trVanilla"))) {
			auto reset = []() {
				s_suppress = 4;
				Queue([]() { Session()->RemoveActiveTransform(); });
			};
			if (a_snap.hasSavedTransForTarget) {
				Widgets::Confirm(Tr("Remove the saved position?"),
					Tr("The object returns to where the game plugins put it, and the saved position rule is deleted."), Tr("Remove"), reset);
			} else {
				reset();
			}
		}
		ImGui::EndDisabled();
		Widgets::Tooltip(a_snap.hasSavedTransForTarget ? Tr("Deletes the saved position rule (asks first).") : Tr("Undo all moves of this object."));

		if (ImGui::CollapsingHeader(Tr("Snap steps##trNum"))) {
			float mvStep = gizmo->GetSnapMoveStep();
			float rtStep = gizmo->GetSnapRotStep();
			float scStep = gizmo->GetSnapScaleStep();
			ImGui::SetNextItemWidth(90.0f);
			if (ImGui::DragFloat(Tr("move##trSM"), &mvStep, 0.5f, 0.1f, 200.0f, "%.1f")) gizmo->SetSnapMoveStep(mvStep);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(90.0f);
			if (ImGui::DragFloat(Tr("rotate##trSR"), &rtStep, 1.0f, 1.0f, 90.0f, "%.0f°")) gizmo->SetSnapRotStep(rtStep);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(90.0f);
			if (ImGui::DragFloat(Tr("size##trSS"), &scStep, 0.02f, 0.01f, 2.0f, "%.2f")) gizmo->SetSnapScaleStep(scStep);
		}

		ImGui::Spacing();
		ImGui::TextColored(kMuted, "%s", TrF("Now: X {:.1f}  Y {:.1f}  Z {:.1f}  |  {:.1f}° {:.1f}° {:.1f}°  |  x{:.2f}", s_edited.posX, s_edited.posY,
			s_edited.posZ, s_edited.rotX, s_edited.rotY, s_edited.rotZ, s_edited.scale).c_str());

		if (changed || commitNeeded) {
			s_suppress = 4;
			const auto copy = s_edited;
			const bool live = isLiveDrag && !commitNeeded;
			Queue([copy, live]() { Session()->PreviewTransform(copy, live); });
		}
	}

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

		SyncEditedState(r.refFormID, a_snap.lightDirty, a_snap.activeLight, s_lastRefID, s_lastDirty, s_edited, s_suppress);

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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 110.0f);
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
						if (!pr.builtin) {
							ImGui::SameLine(0.0f, 3.0f);
							if (ImGui::SmallButton("x")) {
								Widgets::Confirm(Tr("Delete preset?"), TrF("\"{}\" is removed from your presets.", pr.name), Tr("Delete"),
									[name = pr.name]() {
										std::string msg;
										LibResult(Assets::EffectLibrary::GetSingleton()->RemoveLightPreset(name, msg), msg);
									});
							}
							Widgets::Tooltip(Tr("Delete this preset."));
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
			Queue([copy = s_edited]() { Session()->PreviewLight(copy); });
		}
	}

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

		SyncEditedState(r.refFormID, a_snap.vfxDirty, a_snap.activeVfx, s_lastRefID, s_lastDirty, s_edited, s_suppress);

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
					ImGui::TextColored(kMuted, "%s", TrF("height {:.0f}, size x{:.2f}", att.offsetZ, att.scale).c_str());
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
					float off[3]{ curAtt.offsetX, curAtt.offsetY, curAtt.offsetZ };
					if (ImGui::DragFloat3(Tr("Offset X Y Z##vxOff"), off, 0.5f, -500.0f, 500.0f, "%.1f")) {
						curAtt.offsetX = off[0];
						curAtt.offsetY = off[1];
						curAtt.offsetZ = off[2];
						changed = true;
					}
					float rot[3]{ curAtt.rotX, curAtt.rotY, curAtt.rotZ };
					if (ImGui::SliderFloat3(Tr("Rotation X Y Z##vxRot"), rot, -180.0f, 180.0f, "%.0f°")) {
						curAtt.rotX = rot[0];
						curAtt.rotY = rot[1];
						curAtt.rotZ = rot[2];
						changed = true;
					}
					changed |= ImGui::SliderFloat(Tr("Size##vxSc"), &curAtt.scale, 0.05f, 6.0f, "%.2fx");
					ImGui::TextColored(kMuted, "%s", Tr("Active:"));
					ImGui::SameLine();
					changed |= DrawConditionSelector("vxCond", curAtt.condition);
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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 92.0f);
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
						if (!it.builtin) {
							ImGui::SameLine(0.0f, 3.0f);
							if (ImGui::SmallButton("x")) {
								std::string msg;
								LibResult(lib->RemoveVfxItem(it.nifPath, msg), msg);
							}
							Widgets::Tooltip(Tr("Remove from your library"));
						} else {
							ImGui::SameLine(0.0f, 3.0f);
							ImGui::TextColored(kMuted, "%s", Tr("built-in"));
							Widgets::Tooltip(Tr("Comes with Krypton and cannot be removed."));
						}
						ImGui::PopID();
					}
					ImGui::EndTable();
				}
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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 92.0f);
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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 92.0f);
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
				ImGui::TextColored(kMuted, "%s", Tr("Point at a row: that part blinks on the object."));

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

		SyncEditedState(r.refFormID, a_snap.shaderDirty, a_snap.activeShaders, s_lastRefID, s_lastDirty, s_edited, s_suppress);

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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 76.0f);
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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 76.0f);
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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 76.0f);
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

		SyncEditedState(r.refFormID, a_snap.soundDirty, a_snap.activeSounds, s_lastRefID, s_lastDirty, s_edited, s_suppress);

		bool changed = DrawTabTopBar("snd", s_edited.scope, !r.currentModelPath.empty(), r.refFormID, a_snap.soundDirty,
			a_snap.hasSavedSoundForTarget, a_snap.soundActive, a_snap.activeSounds.scope, a_snap.activeSounds.key, "Krypton_Sounds.json",
			[]() { Queue([]() { Session()->RevertActiveSounds(); }); });

		auto attachSound = [&](std::string_view a_spec, std::string_view a_name, RE::FormID a_id) {
			const auto normSpec = Runtime::NormalizeSpecKey(a_spec);
			if (std::ranges::any_of(s_edited.sounds, [&](const auto& e) { return e.soundSpec == normSpec; })) {
				Widgets::Notify(Tr("This sound is already on the object."));
				return;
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
		};
		auto listen = [](RE::FormID a_id, float a_vol) { Queue([a_id, a_vol]() { Session()->TestPlaySound(a_id, a_vol); }); };
		const bool playingAny = a_snap.auditionSoundID != 0;

		const bool hasSaved = a_snap.hasSavedSoundForTarget;
		DrawAppliedHeader("sn", Tr("On this object"), s_edited.sounds.size(), hasSaved, [&]() {
			s_edited.sounds.clear();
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
				const bool removed = RemoveRowButton(s_edited.sounds.size() <= 1 && hasSaved, [&, i]() {
					if (s_edited.sounds.size() <= 1) {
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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 76.0f);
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
							if (ImGui::SmallButton(Tr("Add"))) attachSound(e.formSpec, e.editorID, e.formID);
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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 76.0f);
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
						if (ImGui::SmallButton(Tr("Add"))) attachSound(f.formSpec, f.name, id);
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
					ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 76.0f);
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
						if (ImGui::SmallButton(Tr("Add"))) attachSound(n.soundSpec, n.soundName, n.soundFormID);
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
