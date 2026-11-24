#include "UI/ObjectOverviewTab.h"
#include "Core/MainTask.h"

#include "Runtime/ModelSwapEngine.h"
#include "UI/Theme.h"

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
			if (a_p.hidden) add("Hidden");
			if (a_p.overrideEmissive) add(std::format("Glow x{:.1f}", a_p.emissiveMult));
			if (a_p.overrideSpecular) add("Spec");
			if (a_p.overrideEnvMap) add(std::format("Env x{:.1f}", a_p.envMapScale));
			if (a_p.overrideAlpha) add(std::format("Alpha {:.2f}", a_p.alpha));
			if (a_p.disableSnow) add("NoSnow");
			if (a_p.forceTwoSided) add("2-Sided");
			return s.empty() ? "No flags" : s;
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

		ImGui::TextColored(Theme::kAccent, "All Overrides & Effects on %s (%d)", r.objectDisplayName.c_str(), total);

		if (total == 0) {
			ImGui::Separator();
			ImGui::TextColored(Theme::kMuted, "No overrides or effects applied on this object yet.");
			ImGui::TextColored(Theme::kMuted, "Use Variants, Transform, Light, VFX, Material, Shader, or Sound tabs.");
			return;
		}

		const float tableH = std::max(160.0f, ImGui::GetContentRegionAvail().y - 26.0f);
		constexpr auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
							   ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;

		if (!ImGui::BeginTable("objOverviewTbl", 4, flags, ImVec2(0.0f, tableH))) {
			return;
		}
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Axis", ImGuiTableColumnFlags_WidthFixed, 54.0f);
		ImGui::TableSetupColumn("Effect / Rule", ImGuiTableColumnFlags_WidthStretch, 1.25f);
		ImGui::TableSetupColumn("Scope / State", ImGuiTableColumnFlags_WidthStretch, 0.90f);
		ImGui::TableSetupColumn("Controls", ImGuiTableColumnFlags_WidthFixed, 108.0f);
		ImGui::TableHeadersRow();

		int uid = 0;

		// 1. Form Swap
		if (HasFormOverride(a_snap)) {
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kFormTint, "FORM");
			ImGui::TableNextColumn();
			const auto curName = r.currentBaseEditorID.empty() ? r.currentBaseSpec : r.currentBaseEditorID;
			ImGui::TextUnformatted(curName.c_str());
			ImGui::TableNextColumn();
			if (a_snap.isDirty) {
				ImGui::TextColored(Theme::kWarn, "[UNSAVED]");
			} else if (r.appliedRule && r.appliedRule->sourceIni == "zz_Krypton_SWAP.ini") {
				ImGui::TextColored(Theme::kGood, "[SAVED]");
			} else {
				ImGui::TextColored(Theme::kMuted, "[BOS]");
			}
			ImGui::TableNextColumn();
			if (ImGui::SmallButton("Restore##ovForm")) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->RestoreOriginal(); });
			}
			ImGui::PopID();
		}

		// 2. Mesh Swap
		const auto persistentMesh = FindPersistentMesh(a_snap);
		if (a_snap.meshDirty || persistentMesh) {
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kMeshTint, "MESH");
			ImGui::TableNextColumn();
			const std::string label = persistentMesh ? persistentMesh->sourceMod : a_snap.activeModel;
			ImGui::TextUnformatted(label.c_str());
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("%s", persistentMesh ? persistentMesh->targetModel.c_str() : a_snap.activeModel.c_str());
			}
			ImGui::TableNextColumn();
			if (a_snap.meshDirty) {
				ImGui::TextColored(Theme::kWarn, "[UNSAVED]");
			} else if (persistentMesh) {
				ImGui::TextColored(Theme::kGood, "%s [SAVED]", persistentMesh->byReference ? "ref" : "base");
			}
			ImGui::TableNextColumn();
			if (a_snap.meshDirty) {
				if (ImGui::SmallButton("Revert##ovMesh")) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RevertPreview(); });
				}
			} else if (persistentMesh) {
				const RE::FormID id = persistentMesh->formID;
				const bool       byRef = persistentMesh->byReference;
				if (ImGui::SmallButton("Del##ovMesh")) {
					Queue([id, byRef]() { Preview::PreviewSession::GetSingleton()->RevertSavedMeshRule(id, byRef); });
				}
			}
			ImGui::PopID();
		}

		// 3. Transform & Static Lock
		if (a_snap.transActive || a_snap.transDirty || a_snap.hasSavedTransForTarget) {
			Runtime::TransformRule tCopy = a_snap.activeTransform;
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kAccent, "TRANS");
			ImGui::TableNextColumn();
			ImGui::Text("Scale %.2f%s%s", tCopy.scale,
				tCopy.staticLock ? " [Static Lock]" : "",
				tCopy.disableCollision ? " [No Collision]" : "");
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Pos: %.1f, %.1f, %.1f\nRot: %.1f, %.1f, %.1f",
					tCopy.posX, tCopy.posY, tCopy.posZ, tCopy.rotX, tCopy.rotY, tCopy.rotZ);
			}
			ImGui::TableNextColumn();
			ImGui::TextColored(tCopy.enabled ? (a_snap.transDirty ? Theme::kWarn : Theme::kGood) : Theme::kMuted,
				tCopy.enabled ? (a_snap.transDirty ? "[UNSAVED]" : "Active") : "Disabled");
			ImGui::TableNextColumn();
			if (ImGui::Checkbox("##ovTrEn", &tCopy.enabled)) {
				Queue([tCopy]() { Preview::PreviewSession::GetSingleton()->PreviewTransform(tCopy); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			if (ImGui::SmallButton("Del##ovTr")) {
				Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveTransform(); });
			}
			ImGui::PopID();
		}

		// 4. ENB Lights (per emitter)
		for (std::size_t i = 0; i < a_snap.activeLight.emitters.size(); ++i) {
			const auto& em = a_snap.activeLight.emitters[i];
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kWarn, "LIGHT");
			ImGui::TableNextColumn();
			ImGui::ColorButton("##ovLc", ImVec4(em.colorR, em.colorG, em.colorB, 1.0f),
				ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(12.0f, 12.0f));
			ImGui::SameLine(0.0f, 5.0f);
			ImGui::Text("%s (i=%.1f r=%.0f)", em.name.c_str(), em.intensity, em.radius);
			ImGui::TableNextColumn();
			ImGui::TextColored(em.enabled ? Theme::kGood : Theme::kMuted, "%s | %s",
				Runtime::ScopeToString(a_snap.activeLight.scope), em.enabled ? "On" : "Off");
			ImGui::TableNextColumn();
			bool en = em.enabled && a_snap.activeLight.enabled;
			if (ImGui::Checkbox("##ovLEn", &en)) {
				auto copy = a_snap.activeLight;
				copy.enabled = true;
				copy.emitters[i].enabled = en;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewLight(copy); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			if (ImGui::SmallButton("Del##ovL")) {
				if (a_snap.activeLight.emitters.size() <= 1) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveLight(); });
				} else {
					auto copy = a_snap.activeLight;
					copy.emitters.erase(copy.emitters.begin() + static_cast<std::ptrdiff_t>(i));
					Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewLight(copy); });
				}
			}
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
				Runtime::ScopeToString(a_snap.activeVfx.scope), att.enabled ? "On" : "Off");
			ImGui::TableNextColumn();
			bool en = att.enabled && a_snap.activeVfx.enabled;
			if (ImGui::Checkbox("##ovVxEn", &en)) {
				auto copy = a_snap.activeVfx;
				copy.enabled = true;
				copy.attachments[i].enabled = en;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewVfx(copy); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			if (ImGui::SmallButton("Del##ovVx")) {
				if (a_snap.activeVfx.attachments.size() <= 1) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveVfx(); });
				} else {
					auto copy = a_snap.activeVfx;
					copy.attachments.erase(copy.attachments.begin() + static_cast<std::ptrdiff_t>(i));
					Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewVfx(copy); });
				}
			}
			ImGui::PopID();
		}

		// 6. Material Sub-Mesh Overrides
		for (std::size_t i = 0; i < a_snap.activeMaterial.parts.size(); ++i) {
			const auto& p = a_snap.activeMaterial.parts[i];
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kAccent, "MAT");
			ImGui::TableNextColumn();
			const std::string pName = p.shapeName.empty() ? std::format("Part #{}", p.shapeIndex) : p.shapeName;
			ImGui::Text("%s (%s)", pName.c_str(), SummarizeMaterialPart(p).c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(p.enabled ? Theme::kGood : Theme::kMuted, "%s | %s",
				Runtime::ScopeToString(a_snap.activeMaterial.scope), p.enabled ? "On" : "Off");
			ImGui::TableNextColumn();
			bool en = p.enabled && a_snap.activeMaterial.enabled;
			if (ImGui::Checkbox("##ovMtEn", &en)) {
				auto copy = a_snap.activeMaterial;
				copy.enabled = true;
				copy.parts[i].enabled = en;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewMaterial(copy); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			if (ImGui::SmallButton("Del##ovMt")) {
				if (a_snap.activeMaterial.parts.size() <= 1) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveMaterial(); });
				} else {
					auto copy = a_snap.activeMaterial;
					copy.parts.erase(copy.parts.begin() + static_cast<std::ptrdiff_t>(i));
					Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewMaterial(copy); });
				}
			}
			ImGui::PopID();
		}

		// 7. EffectShader Overlays
		for (std::size_t i = 0; i < a_snap.activeShaders.shaders.size(); ++i) {
			const auto& sh = a_snap.activeShaders.shaders[i];
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kBsaTint, "SHDR");
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(sh.shaderName.c_str());
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", sh.shaderSpec.c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(sh.enabled ? Theme::kGood : Theme::kMuted, "%s | %s",
				Runtime::ScopeToString(a_snap.activeShaders.scope), sh.enabled ? "On" : "Off");
			ImGui::TableNextColumn();
			bool en = sh.enabled && a_snap.activeShaders.enabled;
			if (ImGui::Checkbox("##ovShEn", &en)) {
				auto copy = a_snap.activeShaders;
				copy.enabled = true;
				copy.shaders[i].enabled = en;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewShaders(copy); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			if (ImGui::SmallButton("Del##ovSh")) {
				if (a_snap.activeShaders.shaders.size() <= 1) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveShaders(); });
				} else {
					auto copy = a_snap.activeShaders;
					copy.shaders.erase(copy.shaders.begin() + static_cast<std::ptrdiff_t>(i));
					Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewShaders(copy); });
				}
			}
			ImGui::PopID();
		}

		// 8. Positional 3D Sounds
		for (std::size_t i = 0; i < a_snap.activeSounds.sounds.size(); ++i) {
			const auto& snd = a_snap.activeSounds.sounds[i];
			ImGui::PushID(uid++);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextColored(Theme::kWarn, "SND");
			ImGui::TableNextColumn();
			ImGui::Text("%s (vol %.2f)", snd.soundName.c_str(), snd.volume);
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", snd.soundSpec.c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(snd.enabled ? Theme::kGood : Theme::kMuted, "%s | %s",
				Runtime::ScopeToString(a_snap.activeSounds.scope), snd.enabled ? "On" : "Off");
			ImGui::TableNextColumn();
			bool en = snd.enabled && a_snap.activeSounds.enabled;
			if (ImGui::Checkbox("##ovSnEn", &en)) {
				auto copy = a_snap.activeSounds;
				copy.enabled = true;
				copy.sounds[i].enabled = en;
				Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewSounds(copy); });
			}
			ImGui::SameLine(0.0f, 6.0f);
			if (ImGui::SmallButton("Del##ovSn")) {
				if (a_snap.activeSounds.sounds.size() <= 1) {
					Queue([]() { Preview::PreviewSession::GetSingleton()->RemoveActiveSounds(); });
				} else {
					auto copy = a_snap.activeSounds;
					copy.sounds.erase(copy.sounds.begin() + static_cast<std::ptrdiff_t>(i));
					Queue([copy]() { Preview::PreviewSession::GetSingleton()->PreviewSounds(copy); });
				}
			}
			ImGui::PopID();
		}

		ImGui::EndTable();
	}
}
