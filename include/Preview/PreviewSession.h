#pragma once

#include "Assets/EffectLibrary.h"
#include "Assets/MeshVariantResolver.h"
#include "BOS/BOSRuleResolver.h"
#include "History/HistoryManager.h"
#include "Override/OverrideGenerator.h"
#include "Runtime/EffectShaderEngine.h"
#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"
#include "Runtime/ModelSwapEngine.h"
#include "Runtime/ObjectTransformManager.h"
#include "Runtime/ReferenceScanner.h"
#include "Runtime/SoundAttachEngine.h"
#include "Runtime/TransformOverrideEngine.h"
#include "Runtime/VfxAttachEngine.h"

namespace Krypton::Preview
{
	struct UnifiedVariant
	{
		enum class Kind
		{
			Form,
			Mesh
		};

		Kind        kind{ Kind::Form };
		std::size_t sourceIndex{ 0 };  // into report.allCandidates or meshVariants
		std::string label;
		std::string detail;
		bool        isCurrentlyApplied{ false };
	};

	struct SessionSnapshot
	{
		bool                               active{ false };
		bool                               isDirty{ false };
		std::uint32_t                      outerEdits{ 0 };  // see NoteOuterEdit
		BOS::InspectionReport              report{};
		RE::FormID                         sessionStartBaseID{ 0 };
		RE::FormID                         activeBaseID{ 0 };
		std::size_t                        currentIndex{ 0 };
		Override::OverrideMode             overrideMode{ Override::OverrideMode::ThisReference };
		std::string                        customConditions;
		std::string                        statusMessage;
		bool                               canUndo{ false };
		bool                               canRedo{ false };
		std::vector<History::HistoryEntry> historyEntries;

		// Asset axis
		std::vector<Assets::MeshVariant> meshVariants;
		std::size_t                      meshIndex{ 0 };
		std::string                      sessionStartModel;
		std::string                      activeModel;
		bool                             meshDirty{ false };
		std::string                      meshStatus;

		// Unified cycle
		std::vector<UnifiedVariant> unified;
		std::size_t                 unifiedIndex{ 0 };
		bool                        activeAxisIsMesh{ false };

		// Mouse screen-pick state & world marker
		std::size_t  rayHitIndex{ 0 };
		std::size_t  rayHitCount{ 0 };
		bool         hasTargetWorldPos{ false };
		RE::NiPoint3 targetWorldPos{};
		float        targetWorldRadius{ 0.0f };

		// Delete / undo-delete & swap diagnostics
		bool        canUndoDelete{ false };
		// Session-wide edit journal (Ctrl+Z / Ctrl+Y)
		bool        canUndoEdit{ false };
		bool        canRedoEdit{ false };
		std::string undoEditLabel;
		std::string redoEditLabel;
		std::string lastDeletedLabel;
		bool        lastSwapFailed{ false };

		// 1. ENB Particle Light editor state
		bool                    lightActive{ false };
		bool                    lightDirty{ false };
		bool                    hasSavedLightForTarget{ false };
		Runtime::EnbLightRecord activeLight{};

		// 2. VFX 3D Attach state
		bool             vfxActive{ false };
		bool             vfxDirty{ false };
		bool             hasSavedVfxForTarget{ false };
		Runtime::VfxRule activeVfx{};

		// 3. Material & SubMesh Parts state
		bool                              matActive{ false };
		bool                              matDirty{ false };
		bool                              hasSavedMatForTarget{ false };
		Runtime::MaterialRule             activeMaterial{};
		std::vector<Runtime::SubMeshInfo> subMeshes;
		std::vector<std::string>          vfxAttachNodes;  // named nodes of the target model (VFX attach points)

		// 4. Overlay EffectShader state
		bool                      shaderActive{ false };
		bool                      shaderDirty{ false };
		bool                      hasSavedShaderForTarget{ false };
		Runtime::EffectShaderRule activeShaders{};

		// 5. Positional 3D Sound state
		bool               soundActive{ false };
		bool               soundDirty{ false };
		bool               hasSavedSoundForTarget{ false };
		Runtime::SoundRule activeSounds{};

		// 6. Transform & Static Lock state
		bool                   transActive{ false };
		bool                   transDirty{ false };
		bool                   hasSavedTransForTarget{ false };
		Runtime::TransformRule activeTransform{};

		// In-world collector caches
		std::vector<Assets::NearbyFxHit>      targetFxHits;
		std::vector<Assets::NearbyFxHit>      nearbyFxHits;
		std::vector<Runtime::ActiveShaderHit> activeShaderHits;
		std::vector<Assets::NearbySoundHit>   nearbySoundHits;

		// Non-committing transient "Show" audition state
		std::string auditionVfxNif;
		RE::FormID  auditionShaderID{ 0 };
		RE::FormID  auditionSoundID{ 0 };
		std::string auditionLightPreset;
	};

	class PreviewSession
	{
	public:
		static PreviewSession* GetSingleton();

		void OpenPanel();
		void ClosePanel();

		void InspectAtScreenPoint(float a_mouseX, float a_mouseY, float a_viewportW, float a_viewportH);
		void CycleRayHit(int a_delta);
		void InspectUnderCrosshair();

		void CycleNext();
		void CyclePrevious();
		void SelectCandidate(std::size_t a_index);
		void SelectMeshVariant(std::size_t a_index);
		void SelectUnified(std::size_t a_index);
		void KeepVariant(std::size_t a_unifiedIndex);

		void RevertPreview();
		void RestoreOriginal();
		void RestorePrevious();
		void Undo();
		void Redo();

		void ConfirmAndSave();
		void CancelAndClose();
		void Deselect();  // drops the object and its unsaved previews, the panel stays open
		void DeleteTarget();
		void UndoLastDelete();

		// Session-wide undo/redo of saved rules, gizmo moves and deletes (any object).
		void UndoEdit();
		void RedoEdit();

		// 1. ENB Particle Light controls
		void PreviewLight(const Runtime::EnbLightRecord& a_cfg);
		void SaveActiveLight();
		void RevertActiveLight();
		void RemoveActiveLight();

		// 2. VFX 3D Attach controls
		void PreviewVfx(const Runtime::VfxRule& a_cfg);
		void SaveActiveVfx();
		void RevertActiveVfx();
		void RemoveActiveVfx();
		void RefreshNearbyFx();

		// 3. Material & SubMesh controls
		void PreviewMaterial(const Runtime::MaterialRule& a_cfg);
		void SaveActiveMaterial();
		void RevertActiveMaterial();
		void RemoveActiveMaterial();
		void RefreshSubMeshes();

		// 4. Overlay EffectShader controls
		void PreviewShaders(const Runtime::EffectShaderRule& a_cfg);
		void SaveActiveShaders();
		void RevertActiveShaders();
		void RemoveActiveShaders();
		void RefreshActiveShadersScan();

		// 5. Positional 3D Sound controls
		void PreviewSounds(const Runtime::SoundRule& a_cfg);
		void SaveActiveSounds();
		void RevertActiveSounds();
		void RemoveActiveSounds();
		void RefreshNearbySounds();
		void TestPlaySound(RE::FormID a_descID, float a_volume = 1.0f);
		void StopTestSound();

		// 6. Transform & Havok Lock controls
		void PreviewTransform(const Runtime::TransformRule& a_cfg, bool a_isLiveDrag = false);
		void SaveActiveTransform();
		void RevertActiveTransform();
		void RemoveActiveTransform();
		void SnapActiveToGround();

		// Non-committing "Show" auditions & batch save/revert
		void ShowVfxAudition(std::string_view a_nifPath);
		void ShowShaderAudition(RE::FormID a_shaderID);
		void ShowLightAudition(std::string_view a_presetName, const Runtime::EnbEmitter& a_emitter);
		void StopAllAuditions();
		void SaveAllDirty();
		void RevertAllDirty();

		// Saved Changes viewer / revert actions
		void ShowSwaps(const std::unordered_set<RE::FormID>& a_forms);  // main thread: rules for these references or base objects came or went
		void RevertSavedBosRule(std::string_view a_section, std::string_view a_lhsSpec, bool a_isDelete);
		void RevertSavedMeshRule(RE::FormID a_formID, bool a_byReference);
		void RevertSavedLightRule(Runtime::LightScope a_scope, std::string_view a_key);
		void RevertSavedVfxRule(Runtime::EffectScope a_scope, std::string_view a_key);
		void RevertSavedMaterialRule(Runtime::EffectScope a_scope, std::string_view a_key);
		void RevertSavedShaderRule(Runtime::EffectScope a_scope, std::string_view a_key);
		void RevertSavedSoundRule(Runtime::EffectScope a_scope, std::string_view a_key);
		void RevertSavedTransformRule(std::string_view a_refSpec, bool a_undoStep = true);
		void CleanupUnusedPermanentMeshes();
		static std::vector<Assets::MeshVariantResolver::Orphan> UnusedMeshes();  // main thread

		// Navigation, Bookmarks & Backup Restore
		void TeleportToRule(std::string_view a_key);
		void TeleportBack();
		void InspectByRefSpec(std::string_view a_refSpec);
		void RestoreBackup(const std::filesystem::path& a_backupPath, std::string_view a_prefix);
		void PruneOldBackups();

		void SetOverrideMode(Override::OverrideMode a_mode);
		void SetCustomConditions(std::string_view a_conds);
		void ReloadBosInis();
		void ReloadModIndex();

		void OnGameRevertOrLoad();
		void OnGameSave();

		bool            IsActive() const;
		SessionSnapshot GetSnapshot() const;

		// A Preview... call that did not come from the tab of its kind (a command, the overview): the tab keeps
		// a copy being edited and takes the new values over when this count changes. Call it after the preview.
		void NoteOuterEdit() { outerEdits_.fetch_add(1); }

	private:
		PreviewSession() = default;

		void EndSession(bool a_closePanel);

		// Shared life cycle of the five effect tabs (light, VFX, material, shader, sound);
		// see PreviewEffects.cpp. Each *Axis struct tells the templates where its state lives.
		struct LightAxis;
		struct VfxAxis;
		struct MaterialAxis;
		struct ShaderAxis;
		struct SoundAxis;
		template <class A> void PreviewAxis(const typename A::Rule& a_cfg);
		template <class A> void SaveAxis();
		template <class A> void RevertAxis();
		template <class A> void RemoveAxis();
		template <class A> void RevertSavedAxis(Runtime::EffectScope a_scope, std::string_view a_key);
		template <class A> void SyncAxisLocked(RE::TESObjectREFR* a_ref);
		template <class A> void PushAxisStep(std::string a_label, Runtime::EffectScope a_scope, std::string a_key, RE::FormID a_formID,
			RE::FormID a_refID, std::optional<typename A::Rule> a_before, std::optional<typename A::Rule> a_after);
		template <class A> std::string ApplyAxisState(Runtime::EffectScope a_scope, const std::string& a_key, RE::FormID a_formID,
			RE::FormID a_refID, const std::optional<typename A::Rule>& a_state);

		void        PushTransformSaveStep(std::string a_label, const std::string& a_spec, RE::FormID a_refID,
				   std::optional<Runtime::TransformRule> a_before, std::optional<Runtime::TransformRule> a_after);
		std::string ApplyTransformSavedState(const std::string& a_spec, RE::FormID a_refID, const std::optional<Runtime::TransformRule>& a_state);
		std::string ApplyTransformPreviewState(RE::FormID a_refID, const Runtime::TransformRule& a_rule);
		// A swapped form: its rule in the BOS file and the base object its copies show (0 = leave them).
		struct FormSwapState
		{
			std::optional<Override::SavedBosRule> rule;
			RE::FormID                            baseID{ 0 };
			bool                                  byRules{ false };  // instead: what the rules left give each copy
		};
		void        PushFormSwapStep(std::string a_label, const std::string& a_section, const std::string& a_lhsSpec, std::vector<RE::FormID> a_refs,
				   FormSwapState a_before, FormSwapState a_after);
		std::string ApplyFormSwapState(const std::string& a_section, const std::string& a_lhsSpec, const std::vector<RE::FormID>& a_refs, const FormSwapState& a_state);
		bool        ShowBasesByRules(const std::vector<RE::FormID>& a_refs);
		void        ShowSavedBase(RE::FormID a_refID, RE::FormID a_baseID);
		void        PushModelStep(std::string a_label, RE::FormID a_formID, bool a_byReference, RE::FormID a_refID,
				   std::optional<Runtime::MeshOverrideRecord> a_before, std::optional<Runtime::MeshOverrideRecord> a_after);
		std::string ApplyModelState(RE::FormID a_formID, bool a_byReference, RE::FormID a_refID, const std::optional<Runtime::MeshOverrideRecord>& a_state);
		void        RunEditStep(bool a_undo);

		void InspectReference(RE::TESObjectREFR* a_ref, std::string_view a_source);
		void UpdateTargetWorldPosLocked(RE::TESObjectREFR* a_ref);

		void        ApplyBaseFormWithTracking(RE::FormID a_targetBaseID, History::HistoryEventType a_eventType, std::string_view a_desc);
		void        ApplyIndexLocked(std::size_t a_newIdx, History::HistoryEventType a_eventType, std::string_view a_desc);
		std::size_t FindCandidateIndexLocked(RE::FormID a_baseID) const;

		void ApplyMeshIndexLocked(std::size_t a_newIdx, std::string_view a_desc);
		void BuildMeshVariantsLocked(RE::TESObjectREFR* a_ref);
		void RebuildMeshChainForCurrentFormLocked();
		void BuildUnifiedLocked();
		void RefreshUnifiedCursorLocked();
		bool SaveMeshOverride(std::string& a_outMessage);

		std::atomic<std::uint32_t> outerEdits_{ 0 };
		mutable std::mutex         mutex_;
		bool                       active_{ false };
		bool                       isDirty_{ false };
		RE::ObjectRefHandle        refHandle_{};
		BOS::InspectionReport      report_{};
		RE::FormID                 sessionStartBaseID_{ 0 };
		RE::FormID                 activeBaseID_{ 0 };
		Runtime::TransformSnapshot sessionStartTransform_{};
		std::size_t                currentIndex_{ 0 };
		Override::OverrideMode     overrideMode_{ Override::OverrideMode::ThisReference };
		std::string                customConditions_;
		std::string                statusMessage_;

		std::vector<Assets::MeshVariant> meshVariants_;
		std::size_t                      meshIndex_{ 0 };
		std::string                      sessionStartModel_;
		std::string                      activeModel_;
		bool                             meshDirty_{ false };
		std::string                      meshStatus_;

		std::vector<UnifiedVariant> unified_;
		std::size_t                 unifiedIndex_{ 0 };
		UnifiedVariant::Kind        activeAxis_{ UnifiedVariant::Kind::Form };

		struct DeletedRefRecord
		{
			RE::ObjectRefHandle handle;
			RE::FormID          refFormID{ 0 };
			std::string         refBosSpec;
			std::string         displayName;
		};

		std::vector<DeletedRefRecord> deletedStack_;
		std::string                   RestoreDeletedNow(const DeletedRefRecord& a_rec);

		// Gizmo / slider drag in progress: the transform it started from (one undo step per drag).
		bool                   transInLiveDrag_{ false };
		Runtime::TransformRule transDragStart_{};
		bool                          lastSwapFailed_{ false };

		// 6 Object Effect Modules
		bool                    lightActive_{ false };
		bool                    lightDirty_{ false };
		bool                    hasSavedLightForTarget_{ false };
		Runtime::EnbLightRecord activeLight_{};

		bool             vfxActive_{ false };
		bool             vfxDirty_{ false };
		bool             hasSavedVfxForTarget_{ false };
		Runtime::VfxRule activeVfx_{};

		bool                              matActive_{ false };
		bool                              matDirty_{ false };
		bool                              hasSavedMatForTarget_{ false };
		Runtime::MaterialRule             activeMaterial_{};
		std::vector<Runtime::SubMeshInfo> subMeshes_;
		std::vector<std::string>          vfxAttachNodes_;

		bool                      shaderActive_{ false };
		bool                      shaderDirty_{ false };
		bool                      hasSavedShaderForTarget_{ false };
		Runtime::EffectShaderRule activeShaders_{};

		bool               soundActive_{ false };
		bool               soundDirty_{ false };
		bool               hasSavedSoundForTarget_{ false };
		Runtime::SoundRule activeSounds_{};

		bool                   transActive_{ false };
		bool                   transDirty_{ false };
		bool                   hasSavedTransForTarget_{ false };
		Runtime::TransformRule activeTransform_{};

		// Collectors cache
		std::vector<Assets::NearbyFxHit>      targetFxHits_;
		std::vector<Assets::NearbyFxHit>      nearbyFxHits_;
		std::vector<Runtime::ActiveShaderHit> activeShaderHits_;
		std::vector<Assets::NearbySoundHit>   nearbySoundHits_;

		std::vector<Runtime::ScreenPickHit> rayHits_;
		std::size_t                         rayHitIndex_{ 0 };
		bool                                hasTargetWorldPos_{ false };
		RE::NiPoint3                        targetWorldPos_{};
		float                               targetWorldRadius_{ 0.0f };
	};
}
