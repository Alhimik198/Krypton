#include "UI/ObjectOverviewTab.h"
#include "Core/MainTask.h"

#include "Runtime/ModelSwapEngine.h"
#include "UI/Theme.h"
#include "UI/Widgets.h"

namespace Krypton::UI::ObjectOverview
{
	namespace
	{
		void Queue(std::function<void()> a_fn, std::source_location a_loc = std::source_location::current())
		{
			Core::QueueMainTask(std::move(a_fn), a_loc);
		}

		bool HasFormOverride(const Preview::SessionSnapshot& a_snap)
		{
			const auto& r = a_snap.report;
			return r.isBosSwapped ||
				   a_snap.isDirty ||
				   (a_snap.activeBaseID != 0 && r.originalBaseID != 0 && a_snap.activeBaseID != r.originalBaseID);
		}

		std::optional<Runtime::MeshOverrideRecord> FindPersistentMesh(const Preview::SessionSnapshot& a_snap)
		{
			const auto& r = a_snap.report;
			if (r.refFormID == 0) {
				return std::nullopt;
			}
			return Runtime::ModelSwapEngine::GetSingleton()->FindPersistentOverride(r.refFormID, r.currentBaseID);
		}

		std::string SummarizeMaterialPart(const Runtime::SubMeshOverride& a_p)
		{
			std::string s;
			auto        add = [&](std::string_view tok) {
				if (!s.empty()) {
					s += ", ";
				}
				s += tok;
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
			return s.empty() ? std::string(Tr("unchanged")) : s;
		}

		const char* StateText(bool a_enabled, bool a_dirty, bool a_saved)
		{
			if (!a_enabled) return Tr("off");
			if (a_dirty) return Tr("unsaved");
			return a_saved ? Tr("saved") : Tr("from a rule");
		}

		ImVec4 StateColor(bool a_enabled, bool a_dirty)
		{
			return !a_enabled ? Theme::kMuted : (a_dirty ? Theme::kWarn : Theme::kGood);
		}

		// Removes one entry; when it is the last entry of a saved rule this deletes the rule, so ask.
		bool RemoveButton(bool a_deletesSaved, std::function<void()> a_fn)
		{
			const bool clicked = ImGui::SmallButton(Tr("Remove"));
			Widgets::Tooltip(a_deletesSaved ? Tr("Deletes the saved rule (asks first).") : Tr("Remove from the object."));
			if (clicked) {
				if (a_deletesSaved) {
					Widgets::Confirm(Tr("Delete the saved rule?"), Tr("This removes the saved rule from Krypton's files."), Tr("Delete"), std::move(a_fn));
				} else {
					a_fn();
				}
			}
			return clicked;
		}
	}

	ObjectEffectCounts GetObjectEffectCounts(const Preview::SessionSnapshot& a_snap)
	{
		ObjectEffectCounts counts;
		if (!a_snap.active) {
			return counts;
		}
		if (HasFormOverride(a_snap)) ++counts.variants;
		if (a_snap.meshDirty || FindPersistentMesh(a_snap).has_value()) ++counts.variants;
		if (a_snap.transActive || a_snap.transDirty || a_snap.hasSavedTransForTarget) counts.transform = 1;
		counts.light = static_cast<int>(a_snap.activeLight.emitters.size());
		counts.vfx = static_cast<int>(a_snap.activeVfx.attachments.size());
		counts.material = static_cast<int>(a_snap.activeMaterial.parts.size());
		counts.shader = static_cast<int>(a_snap.activeShaders.shaders.size());
		counts.sound = static_cast<int>(a_snap.activeSounds.sounds.size());
		counts.total = counts.variants + counts.transform + counts.light +
					   counts.vfx + counts.material + counts.shader + counts.sound;
		return counts;
	}

	int CountObjectEffects(const Preview::SessionSnapshot& a_snap)
	{
		return GetObjectEffectCounts(a_snap).total;
	}

	void DrawObjectOverviewTab(const Preview::SessionSnapshot& a_snap)
	{
		const auto& r = a_snap.report;
		const int   total = CountObjectEffects(a_snap);

		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextColored(Theme::kAccent, "%s", TrF("Everything Krypton changes on \"{}\" ({})", r.objectDisplayName, total).c_str());

		if (total == 0) {
			ImGui::Separator();
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Nothing is changed on this object yet."));
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Use the buttons above to change it: Model, Position, Light, Sound..."));
			ImGui::PopTextWrapPos();
			return;
		}
		ImGui::TextColored(Theme::kMuted, "%s", Tr("Switch entries on / off here, or remove them. Unsaved ones are kept only until you save or discard."));
		ImGui::PopTextWrapPos();

		const float tableH = std::max(160.0f, ImGui::GetContentRegionAvail().y - 26.0f);
		constexpr auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
							   ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;

		if (!ImGui::BeginTable("objOverviewTbl", 4, flags, ImVec2(0.0f, tableH))) {
			return;
		}
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn(Tr("Type"), ImGuiTableColumnFlags_WidthFixed, 70.0f);
		ImGui::TableSetupColumn(Tr("What"), ImGuiTableColumnFlags_WidthStretch, 1.25f);
		ImGui::TableSetupColumn(Tr("For / state"), ImGuiTableColumnFlags_WidthStretch, 0.90f);
		ImGui::TableSetupColumn("##ctl", ImGuiTableColumnFlags_WidthFixed, 110.0f);
		ImGui::TableHeadersRow();

		int uid = 0;

		// 1. Form Swap
		if (HasFormOverride(a_snap)) {
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kFormTint, "%s", Tr("Form"));
			ImGui::TableNextColumn();
			const auto curName = r.currentBaseEditorID.empty() ? r.currentBaseSpec : r.currentBaseEditorID;
			ImGui::TextUnformatted(curName.c_str());
			ImGui::TableNextColumn();
			if (a_snap.isDirty) {
				ImGui::TextColored(Theme::kWarn, "%s", Tr("unsaved"));
			} else if (r.appliedRule && r.appliedRule->sourceIni == "zz_Krypton_SWAP.ini") {
				ImGui::TextColored(Theme::kGood, "%s", Tr("saved"));
			} else {
				ImGui::TextColored(Theme::kMuted, "%s", Tr("by another BOS mod"));
			}
			ImGui::TableNextColumn();
			if (ImGui::SmallButton(Tr("Original##ovForm"))) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->RestoreOriginal(); });
			}
			Widgets::Tooltip(Tr("Preview the original form (save afterwards to keep it)."));
			ImGui::PopID();
		}

		// 2. Mesh Swap
		const auto persistentMesh = FindPersistentMesh(a_snap);
		if (a_snap.meshDirty || persistentMesh) {
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kMeshTint, "%s", Tr("Model"));
			ImGui::TableNextColumn();
			const std::string label = persistentMesh ? persistentMesh->sourceMod : a_snap.activeModel;
			ImGui::TextUnformatted(label.c_str());
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("%s", persistentMesh ? persistentMesh->targetModel.c_str() : a_snap.activeModel.c_str());
			}
			ImGui::TableNextColumn();
			if (a_snap.meshDirty) {
				ImGui::TextColored(Theme::kWarn, "%s", Tr("unsaved"));
			} else if (persistentMesh) {
				ImGui::TextColored(Theme::kGood, "%s", TrF("saved, {}", persistentMesh->byReference ? Tr("only this object") : Tr("all copies of this base")).c_str());
			}
			ImGui::TableNextColumn();
			if (a_snap.meshDirty) {
				if (ImGui::SmallButton(Tr("Discard##ovMesh"))) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RevertPreview(); });
				}
			} else if (persistentMesh) {
				const RE::FormID id = persistentMesh->formID;
				const bool       byRef = persistentMesh->byReference;
				RemoveButton(true, [id, byRef]() {
					Queue([id, byRef]() { Preview::PreviewSession::GetSingleton()->RevertSavedMeshRule(id, byRef); });
				});
			}
			ImGui::PopID();
		}

		// 3. Transform & Static Lock
		if (a_snap.transActive || a_snap.transDirty || a_snap.hasSavedTransForTarget) {
			Runtime::TransformRule tCopy = a_snap.activeTransform;
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kAccent, "%s", Tr("Position"));
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(TrF("size x{:.2f}{}{}", tCopy.scale, tCopy.staticLock ? Tr(", physics frozen") : "",
				tCopy.disableCollision ? Tr(", no collision") : "").c_str());
			Widgets::Tooltip(TrF("Position: {:.1f}, {:.1f}, {:.1f}\nRotation: {:.1f}, {:.1f}, {:.1f}",
				tCopy.posX, tCopy.posY, tCopy.posZ, tCopy.rotX, tCopy.rotY, tCopy.rotZ).c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(StateColor(tCopy.enabled, a_snap.transDirty), "%s",
				StateText(tCopy.enabled, a_snap.transDirty, a_snap.hasSavedTransForTarget));
			ImGui::TableNextColumn();
			if (ImGui::Checkbox("##ovTrEn", &tCopy.enabled)) {
				Queue([tCopy]() { Preview::PreviewSession::GetSingleton()->PreviewTransform(tCopy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			RemoveButton(a_snap.hasSavedTransForTarget, []() {
				Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveTransform(); });
			});
			ImGui::PopID();
		}

		// 4. ENB Lights (per emitter)
		for (std::size_t i = 0; i < a_snap.activeLight.emitters.size(); ++i) {
			const auto& em = a_snap.activeLight.emitters[i];
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kWarn, "%s", Tr("Light"));
			ImGui::TableNextColumn();
			ImGui::ColorButton("##ovLc", ImVec4(em.colorR, em.colorG, em.colorB, 1.0f),
				ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(12.0f, 12.0f));
			ImGui::SameLine(0.0f, 5.0f);
			ImGui::TextUnformatted(TrF("{} (brightness {:.1f}, radius {:.0f})", em.name, em.intensity, em.radius).c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(em.enabled ? Theme::kGood : Theme::kMuted, "%s | %s",
				Widgets::ScopeName(static_cast<int>(a_snap.activeLight.scope)), em.enabled ? Tr("on") : Tr("off"));
			ImGui::TableNextColumn();
			bool en = em.enabled && a_snap.activeLight.enabled;
			if (ImGui::Checkbox("##ovLEn", &en)) {
				auto copy = a_snap.activeLight;
				copy.enabled = true;
				copy.emitters[i].enabled = en;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewLight(copy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			RemoveButton(a_snap.activeLight.emitters.size() <= 1 && a_snap.hasSavedLightForTarget, [rule = a_snap.activeLight, i]() {
				if (rule.emitters.size() <= 1) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveLight(); });
				} else {
					auto copy = rule;
					copy.emitters.erase(copy.emitters.begin() + static_cast<std::ptrdiff_t>(i));
					Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewLight(copy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
				}
			});
			ImGui::PopID();
		}

		// 5. VFX NIF Attachments
		for (std::size_t i = 0; i < a_snap.activeVfx.attachments.size(); ++i) {
			const auto& att = a_snap.activeVfx.attachments[i];
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kGood, "VFX");
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(att.name.c_str());
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", att.nifPath.c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(att.enabled ? Theme::kGood : Theme::kMuted, "%s | %s",
				Widgets::ScopeName(static_cast<int>(a_snap.activeVfx.scope)), att.enabled ? Tr("on") : Tr("off"));
			ImGui::TableNextColumn();
			bool en = att.enabled && a_snap.activeVfx.enabled;
			if (ImGui::Checkbox("##ovVxEn", &en)) {
				auto copy = a_snap.activeVfx;
				copy.enabled = true;
				copy.attachments[i].enabled = en;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewVfx(copy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			RemoveButton(a_snap.activeVfx.attachments.size() <= 1 && a_snap.hasSavedVfxForTarget, [rule = a_snap.activeVfx, i]() {
				if (rule.attachments.size() <= 1) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveVfx(); });
				} else {
					auto copy = rule;
					copy.attachments.erase(copy.attachments.begin() + static_cast<std::ptrdiff_t>(i));
					Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewVfx(copy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
				}
			});
			ImGui::PopID();
		}

		// 6. Material Sub-Mesh Overrides
		for (std::size_t i = 0; i < a_snap.activeMaterial.parts.size(); ++i) {
			const auto& p = a_snap.activeMaterial.parts[i];
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kAccent, "%s", Tr("Material"));
			ImGui::TableNextColumn();
			const std::string pName = p.shapeName.empty() ? TrF("Part #{}", p.shapeIndex) : p.shapeName;
			ImGui::Text("%s (%s)", pName.c_str(), SummarizeMaterialPart(p).c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(p.enabled ? Theme::kGood : Theme::kMuted, "%s | %s",
				Widgets::ScopeName(static_cast<int>(a_snap.activeMaterial.scope)), p.enabled ? Tr("on") : Tr("off"));
			ImGui::TableNextColumn();
			bool en = p.enabled && a_snap.activeMaterial.enabled;
			if (ImGui::Checkbox("##ovMtEn", &en)) {
				auto copy = a_snap.activeMaterial;
				copy.enabled = true;
				copy.parts[i].enabled = en;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewMaterial(copy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			RemoveButton(a_snap.activeMaterial.parts.size() <= 1 && a_snap.hasSavedMatForTarget, [rule = a_snap.activeMaterial, i]() {
				if (rule.parts.size() <= 1) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveMaterial(); });
				} else {
					auto copy = rule;
					copy.parts.erase(copy.parts.begin() + static_cast<std::ptrdiff_t>(i));
					Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewMaterial(copy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
				}
			});
			ImGui::PopID();
		}

		// 7. EffectShader Overlays
		for (std::size_t i = 0; i < a_snap.activeShaders.shaders.size(); ++i) {
			const auto& sh = a_snap.activeShaders.shaders[i];
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kBsaTint, "%s", Tr("Shader"));
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(sh.shaderName.c_str());
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", sh.shaderSpec.c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(sh.enabled ? Theme::kGood : Theme::kMuted, "%s | %s",
				Widgets::ScopeName(static_cast<int>(a_snap.activeShaders.scope)), sh.enabled ? Tr("on") : Tr("off"));
			ImGui::TableNextColumn();
			bool en = sh.enabled && a_snap.activeShaders.enabled;
			if (ImGui::Checkbox("##ovShEn", &en)) {
				auto copy = a_snap.activeShaders;
				copy.enabled = true;
				copy.shaders[i].enabled = en;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewShaders(copy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			RemoveButton(a_snap.activeShaders.shaders.size() <= 1 && a_snap.hasSavedShaderForTarget, [rule = a_snap.activeShaders, i]() {
				if (rule.shaders.size() <= 1) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveShaders(); });
				} else {
					auto copy = rule;
					copy.shaders.erase(copy.shaders.begin() + static_cast<std::ptrdiff_t>(i));
					Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewShaders(copy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
				}
			});
			ImGui::PopID();
		}

		// 8. Positional 3D Sounds
		for (std::size_t i = 0; i < a_snap.activeSounds.sounds.size(); ++i) {
			const auto& snd = a_snap.activeSounds.sounds[i];
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kWarn, "%s", Tr("Sound"));
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(TrF("{} (volume {:.2f})", snd.soundName, snd.volume).c_str());
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", snd.soundSpec.c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(snd.enabled ? Theme::kGood : Theme::kMuted, "%s | %s",
				Widgets::ScopeName(static_cast<int>(a_snap.activeSounds.scope)), snd.enabled ? Tr("on") : Tr("off"));
			ImGui::TableNextColumn();
			bool en = snd.enabled && a_snap.activeSounds.enabled;
			if (ImGui::Checkbox("##ovSnEn", &en)) {
				auto copy = a_snap.activeSounds;
				copy.enabled = true;
				copy.sounds[i].enabled = en;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewSounds(copy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			RemoveButton(a_snap.activeSounds.sounds.size() <= 1 && a_snap.hasSavedSoundForTarget, [rule = a_snap.activeSounds, i]() {
				if (rule.sounds.size() <= 1) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveSounds(); });
				} else {
					auto copy = rule;
					copy.sounds.erase(copy.sounds.begin() + static_cast<std::ptrdiff_t>(i));
					Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewSounds(copy); Preview::PreviewSession::GetSingleton()->NoteOuterEdit(); });
				}
			});
			ImGui::PopID();
		}

		ImGui::EndTable();
	}
}
