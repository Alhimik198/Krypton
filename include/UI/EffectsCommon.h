#pragma once

// Shared building blocks of the effect tabs (scope bar, applied lists, presets, search).
// Each tab lives in its own src/UI/Effects/*Tab.cpp.

#include "Building/ProjectRules.h"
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
#include "UI/EffectsTabsUI.h"

namespace Krypton::UI::EffectsTabs::Detail
{
		using Theme::kAccent;
		using Theme::kBad;
		using Theme::kGood;
		using Theme::kMuted;
		using Theme::kWarn;

		inline void Queue(std::function<void()> a_fn, std::source_location a_loc = std::source_location::current())
		{
			Core::QueueMainTask(std::move(a_fn), a_loc);
		}

		inline Preview::PreviewSession* Session()
		{
			return Preview::PreviewSession::GetSingleton();
		}

		inline std::string ExtractFileName(std::string_view a_path)
		{
			if (a_path.empty()) {
				return {};
			}
			const auto slash = a_path.find_last_of("\\/");
			return std::string(slash == std::string_view::npos ? a_path : a_path.substr(slash + 1));
		}

		inline constexpr auto kListFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;

		// "Applies to:" scope picker, with how many loaded objects each choice touches.
		inline bool DrawScopeBar(const char* a_id, Runtime::EffectScope& a_scope, bool a_hasModel, RE::FormID a_refID)
		{
			bool       changed = false;
			int        scopeInt = static_cast<int>(a_scope);
			const auto counts = GetScopeCounts(a_refID);
			const auto next = [](const std::string& a_label) {  // on the same line if it fits
				ImGui::SameLine();
				if (ImGui::GetContentRegionAvail().x < ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(a_label.c_str()).x) {
					ImGui::NewLine();
				}
			};
			ImGui::TextColored(kMuted, "%s", Tr("Applies to:"));
			next(Tr("only this object"));
			if (ImGui::RadioButton(std::format("{}##{}", Tr("only this object"), a_id).c_str(), &scopeInt, 0)) {
				a_scope = Runtime::EffectScope::Reference;
				changed = true;
			}
			const std::string baseLbl = counts.ready ? TrF("all copies (~{})", counts.sameBase) : std::string(Tr("all copies"));
			next(baseLbl);
			if (ImGui::RadioButton(std::format("{}##{}b", baseLbl, a_id).c_str(), &scopeInt, 1)) {
				a_scope = Runtime::EffectScope::BaseForm;
				changed = true;
			}
			Widgets::Tooltip(Tr("Every object in the world with the same base form. The number counts the ones loaded nearby."));
			const std::string mdlLbl = counts.ready ? TrF("same model (~{})", counts.sameModel) : std::string(Tr("same model"));
			next(mdlLbl);
			ImGui::BeginDisabled(!a_hasModel);
			if (ImGui::RadioButton(std::format("{}##{}m", mdlLbl, a_id).c_str(), &scopeInt, 2)) {
				a_scope = Runtime::EffectScope::ModelPath;
				changed = true;
			}
			ImGui::EndDisabled();
			Widgets::Tooltip(Tr("Every object that uses the same .nif model, whatever its form. The number counts the ones loaded nearby."));
			return changed;
		}

		// The project whose exported mod brings this rule, or empty.
		inline std::string ModOfRule(Runtime::EffectScope a_scope, std::string_view a_key, std::string_view a_jsonFile)
		{
			constexpr std::pair<std::string_view, const char*> kFiles[] = { { "Lights", "light" }, { "Vfx", "vfx" }, { "Materials", "material" }, { "Shaders", "shader" }, { "Sounds", "sound" } };
			for (const auto& [part, kind] : kFiles) {
				if (a_jsonFile.find(part) != std::string_view::npos) {
					const char* scope = a_scope == Runtime::EffectScope::Reference ? "ref" : a_scope == Runtime::EffectScope::BaseForm ? "base" : "model";
					return Building::ProjectRules::FromMod(std::format("{}|{}|{}", kind, scope, a_key));
				}
			}
			return {};
		}

		template <typename UndoFn>
		inline bool DrawTabTopBar(const char* a_id, Runtime::EffectScope& a_scope, bool a_hasModel, RE::FormID a_refID, bool a_dirty, bool a_hasSaved,
			bool a_active, const Runtime::EffectScope a_ruleScope, std::string_view a_ruleKey, const char* a_jsonFile, UndoFn&& a_onUndoTab)
		{
			const bool scopeChanged = DrawScopeBar(a_id, a_scope, a_hasModel, a_refID);
			if (a_dirty) {
				ImGui::TextColored(kWarn, "%s", Tr("Unsaved preview. Press Save below to keep it."));
				ImGui::SameLine();
				if (ImGui::SmallButton(std::format("{}##{}undo", Tr("Discard tab"), a_id).c_str())) {
					a_onUndoTab();
				}
				Widgets::Tooltip(Tr("Throw away the unsaved changes of this tab only."));
			} else if (a_hasSaved) {
				ImGui::TextColored(kGood, "%s", TrF("Saved ({})", Widgets::ScopeName(static_cast<int>(a_ruleScope))).c_str());
				Widgets::Tooltip(TrF("Stored in {}", a_jsonFile).c_str());
			} else if (const auto mod = a_active ? ModOfRule(a_ruleScope, a_ruleKey, a_jsonFile) : std::string{}; !mod.empty()) {
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextColored(kAccent, "%s", TrF("From the mod of the project \"{}\" ({}).", mod, Widgets::ScopeName(static_cast<int>(a_ruleScope))).c_str());
				ImGui::TextColored(kMuted, "%s", Tr("A change here makes your own copy, which is used instead. To remove it altogether, switch the mod off in Mod Organizer, or press \"Show them with Krypton again\" for the project."));
				ImGui::PopTextWrapPos();
			} else if (a_active) {
				ImGui::TextColored(kAccent, "%s", TrF("Comes from a saved rule for {}", Widgets::ScopeName(static_cast<int>(a_ruleScope))).c_str());
				Widgets::Tooltip(TrF("Rule key: {}\nFile: {}", a_ruleKey, a_jsonFile).c_str());
			} else if (std::string_view(a_id) != "el") {  // the light tab has no list, and says so itself
				ImGui::TextColored(kMuted, "%s", Tr("Nothing here yet. Click an entry in a list below to try it on the object."));
			}
			ImGui::Separator();
			return scopeChanged;
		}

		// Title of the "on this object" list with a "remove all" button. Removing a saved rule asks first.
		template <typename ClearFn>
		inline void DrawAppliedHeader(const char* a_id, const char* a_label, std::size_t a_count, bool a_hasSaved, ClearFn&& a_onClearAll)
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
		inline bool RemoveRowButton(bool a_lastOfSaved, std::function<void()> a_remove)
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

		inline bool DrawConditionSelector(const char* a_id, Runtime::EffectCondition& a_cond, float a_comboWidth = 150.0f)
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

		inline bool HasAnyMaterialFlag(const Runtime::SubMeshOverride& a_p)
		{
			return a_p.hidden || a_p.overrideEmissive || a_p.overrideSpecular || a_p.overrideEnvMap || a_p.overrideAlpha ||
			       a_p.disableSnow || a_p.forceTwoSided || a_p.HasTextures() || a_p.overrideUV;
		}

		inline void PruneEmptyMaterialParts(Runtime::MaterialRule& a_rule)
		{
			std::erase_if(a_rule.parts, [](const Runtime::SubMeshOverride& a_p) { return !HasAnyMaterialFlag(a_p) && a_p.condition.IsUnconditional(); });
		}

		inline std::string SummarizeMaterialFlags(const Runtime::SubMeshOverride& a_p)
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
			if (a_p.HasTextures()) add(Widgets::SummarizeTextures(a_p.textures));
			if (a_p.overrideUV) add((a_p.uvScrollU != 0.0f || a_p.uvScrollV != 0.0f) ? Tr("UV scroll") : Tr("UV"));
			if (!a_p.condition.IsUnconditional()) add(TrF("only: {}", Tr(Runtime::ConditionModeToString(a_p.condition.mode))));
			return out.empty() ? std::string(Tr("unchanged")) : out;
		}

		inline const char* AnimName(Runtime::LightAnimMode a_m)
		{
			switch (a_m) {
			case Runtime::LightAnimMode::Flicker: return Tr("flicker");
			case Runtime::LightAnimMode::Pulse: return Tr("pulse");
			case Runtime::LightAnimMode::ColorCycle: return Tr("color cycle");
			default: return Tr("steady");
			}
		}

		inline std::string SummarizeEmitter(const Runtime::EnbEmitter& a_em)
		{
			return TrF("brightness {:.1f}, radius {:.0f}, {}", a_em.intensity, a_em.radius, AnimName(a_em.animMode));
		}

		template <typename RuleT>
		inline void SyncEditedState(RE::FormID a_refID, std::uint32_t a_outer, bool a_dirty, const RuleT& a_snapRule, RE::FormID& a_lastRefID, bool& a_lastDirty,
			RuleT& a_edited, int& a_suppress)
		{
			static std::uint32_t s_outer = 0;  // one per rule type, so one per tab
			if (std::exchange(s_outer, a_outer) != a_outer || a_lastRefID != a_refID) {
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
		inline void LibResult(bool a_ok, const std::string& a_msg)
		{
			if (!a_msg.empty()) {
				Widgets::Notify(Widgets::TranslateStatus(a_msg));
			} else if (!a_ok) {
				Widgets::Notify(Tr("Library: the change could not be saved (see Krypton.log)."));
			}
		}

		// Trying something on is over once it is added for real.
		inline void StopAuditions()
		{
			Queue([]() { Session()->StopAllAuditions(); });
		}

		// "Bring back hidden built-ins (N)" under a library list; nothing while none is hidden.
		inline void RestoreBuiltinsButton(const char* a_id)
		{
			auto*      lib = Assets::EffectLibrary::GetSingleton();
			const auto n = lib->HiddenBuiltinCount();
			if (n == 0) {
				return;
			}
			if (ImGui::SmallButton(TrF("Bring back hidden built-in entries ({})##{}", n, a_id).c_str())) {
				std::string msg;
				LibResult(lib->RestoreBuiltins(msg), msg);
			}
			Widgets::Tooltip(Tr("Shows again the built-in VFX, light and material entries you removed."));
		}

		// Library star: "+" adds to the personal library, "*" (highlighted) removes.
		inline bool LibraryStar(bool a_inLib)
		{
			return Widgets::Chip(a_inLib ? "*##lib" : "+##lib", a_inLib,
				a_inLib ? Tr("In your library (click to remove)") : Tr("Add to your library for quick access"));
		}

		inline void PreviewMark(bool a_previewing)
		{
			if (a_previewing) {
				ImGui::SameLine(0.0f, 6.0f);
				Widgets::Badge(Tr("preview"), kAccent);
			}
		}

		inline bool StopPreviewButton(bool a_active, const char* a_id)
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
		inline void FilterCatalog(FormListState& a_st, const std::vector<Entry>& a_catalog, Filter&& a_extra, const std::string& a_extraKey)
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

		inline void DrawFormListToolbar(FormListState& a_st, const char* a_hint, std::span<const char* const> a_cats, std::span<const char* const> a_catLabels)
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
