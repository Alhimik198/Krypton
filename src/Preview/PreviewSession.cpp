#include "Preview/PreviewSession.h"
#include "Preview/PreviewHelpers.h"
#include "Core/MainTask.h"
#include "Core/SaveGuard.h"
#include "History/EditHistory.h"
#include "Assets/EffectLibrary.h"
#include "Assets/MeshVariantResolver.h"
#include "BOS/BOSConfigParser.h"
#include "Building/PlacementStore.h"
#include "Items/ItemForge.h"
#include "MO2/ModIndex.h"
#include "Runtime/BaseFormManager.h"
#include "Runtime/BookmarkManager.h"
#include "Runtime/EffectShaderEngine.h"
#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"
#include "Runtime/ModelSwapEngine.h"
#include "Runtime/ReferenceScanner.h"
#include "Runtime/SoundAttachEngine.h"
#include "Runtime/TransformOverrideEngine.h"
#include "Runtime/VfxAttachEngine.h"
#include "UI/OverlayRenderer.h"
#include "Utils/FormUtils.h"

namespace Krypton::Preview
{
	PreviewSession* PreviewSession::GetSingleton()
	{
		static PreviewSession instance;
		return &instance;
	}

	std::size_t PreviewSession::FindCandidateIndexLocked(RE::FormID a_baseID) const
	{
		for (std::size_t i = 0; i < report_.allCandidates.size(); ++i) {
			if (report_.allCandidates[i].formID == a_baseID) {
				return i;
			}
		}
		return 0;
	}

	void PreviewSession::UpdateTargetWorldPosLocked(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) {
			hasTargetWorldPos_ = false;
			targetWorldPos_ = {};
			targetWorldRadius_ = 0.0f;
			return;
		}
		if (auto* node = a_ref->Get3D(); node) {
			targetWorldPos_ = node->worldBound.center;
			targetWorldRadius_ = node->worldBound.radius;
			if (targetWorldPos_.SqrLength() < 1.0f && a_ref->GetPosition().SqrLength() > 100.0f) {
				targetWorldPos_ = a_ref->GetPosition();
				targetWorldRadius_ = 32.0f;
			}
		} else {
			targetWorldPos_ = a_ref->GetPosition();
			targetWorldRadius_ = 32.0f;
		}
		hasTargetWorldPos_ = true;
	}

	void PreviewSession::OpenPanel()
	{
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				statusMessage_.clear();
				rayHits_.clear();
				rayHitIndex_ = 0;
				hasTargetWorldPos_ = false;
			}
		}
		UI::OverlayRenderer::GetSingleton()->SetVisible(true);
		UI::OverlayRenderer::GetSingleton()->LockGameControls(true);
		logger::info("[PreviewSession] Panel opened (game input locked, mouse-picking enabled).");
	}

	void PreviewSession::ClosePanel()
	{
		CancelAndClose();
	}

	void PreviewSession::InspectAtScreenPoint(float a_mouseX, float a_mouseY, float a_viewportW, float a_viewportH)
	{
		auto pick = Runtime::ReferenceScanner::PickAtScreenPoint(a_mouseX, a_mouseY, a_viewportW, a_viewportH);
		if (!pick.cameraValid) {
			std::scoped_lock lock(mutex_);
			statusMessage_ = "Error: active camera unavailable";
			return;
		}
		if (pick.hits.empty()) {
			std::scoped_lock lock(mutex_);
			rayHits_.clear();
			rayHitIndex_ = 0;
			statusMessage_ = "No inspectable object at click point";
			return;
		}

		RE::TESObjectREFR* firstValid = nullptr;
		std::size_t        firstIdx = 0;
		for (std::size_t i = 0; i < pick.hits.size(); ++i) {
			if (auto* ref = pick.hits[i].handle.get().get(); ref) {
				firstValid = ref;
				firstIdx = i;
				break;
			}
		}
		if (!firstValid) {
			std::scoped_lock lock(mutex_);
			rayHits_.clear();
			rayHitIndex_ = 0;
			statusMessage_ = "No loaded object at click point";
			return;
		}

		std::size_t totalHits = 0;
		{
			std::scoped_lock lock(mutex_);
			rayHits_ = std::move(pick.hits);
			rayHitIndex_ = firstIdx;
			totalHits = rayHits_.size();
		}

		InspectReference(firstValid, std::format("MousePick ({}/{})", firstIdx + 1, totalHits));
	}

	void PreviewSession::CycleRayHit(int a_delta)
	{
		RE::ObjectRefHandle handle;
		std::size_t         idx = 0;
		std::size_t         count = 0;
		{
			std::scoped_lock lock(mutex_);
			if (rayHits_.size() <= 1) {
				return;
			}
			const auto n = static_cast<std::ptrdiff_t>(rayHits_.size());
			const auto next = ((static_cast<std::ptrdiff_t>(rayHitIndex_) + a_delta) % n + n) % n;
			rayHitIndex_ = static_cast<std::size_t>(next);
			idx = rayHitIndex_;
			count = rayHits_.size();
			handle = rayHits_[rayHitIndex_].handle;
		}

		auto* ref = handle.get().get();
		if (!ref) {
			std::scoped_lock lock(mutex_);
			statusMessage_ = "Overlapping reference is no longer loaded";
			return;
		}
		InspectReference(ref, std::format("MousePick ({}/{})", idx + 1, count));
	}

	void PreviewSession::InspectUnderCrosshair()
	{
		const auto scan = Runtime::ReferenceScanner::ScanTarget();
		if (!scan.ref) {
			if (!UI::OverlayRenderer::GetSingleton()->IsVisible()) {
				RE::SendHUDMessage::ShowHUDMessage("[Krypton] No object under crosshair");
			} else {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "No object under crosshair";
			}
			return;
		}

		{
			std::scoped_lock lock(mutex_);
			rayHits_.clear();
			rayHitIndex_ = 0;
		}
		InspectReference(scan.ref, scan.source);
	}

	void PreviewSession::InspectReference(RE::TESObjectREFR* a_ref, std::string_view a_source)
	{
		if (!a_ref) {
			return;
		}

		auto report = BOS::BOSRuleResolver::GetSingleton()->Resolve(a_ref);
		if (report.refFormID == 0 || report.currentBaseID == 0) {
			std::scoped_lock lock(mutex_);
			statusMessage_ = "Error: failed to resolve object forms";
			return;
		}

		History::HistoryManager::GetSingleton()->EnsureSeededFromReport(report);
		StopAllAuditions();

		// Revert unsaved preview on any previous reference before switching targets.
		{
			bool                oldFormDirty = false;
			RE::ObjectRefHandle oldHandle;
			RE::FormID          oldRefID = 0;
			RE::FormID          oldBaseID = 0;
			bool                oldMeshDirty = false;
			bool                oldLightDirty = false;
			bool                oldVfxDirty = false;
			bool                oldMatDirty = false;
			bool                oldShaderDirty = false;
			bool                oldSoundDirty = false;
			bool                oldTransDirty = false;
			{
				std::scoped_lock lock(mutex_);
				if (active_ && report_.refFormID != report.refFormID &&
					(isDirty_ || meshDirty_ || lightDirty_ || vfxDirty_ || matDirty_ || shaderDirty_ || soundDirty_ || transDirty_)) {
					oldFormDirty = isDirty_ && (activeBaseID_ != sessionStartBaseID_);
					oldHandle = refHandle_;
					oldRefID = report_.refFormID;
					oldBaseID = sessionStartBaseID_;
					oldMeshDirty = meshDirty_;
					oldLightDirty = lightDirty_;
					oldVfxDirty = vfxDirty_;
					oldMatDirty = matDirty_;
					oldShaderDirty = shaderDirty_;
					oldSoundDirty = soundDirty_;
					oldTransDirty = transDirty_;
				}
			}
			if (oldLightDirty) {
				Runtime::EnbLightEngine::GetSingleton()->ClearPreviewLight(oldRefID);
				if (!oldFormDirty && !oldMeshDirty) Runtime::EnbLightEngine::GetSingleton()->ApplyToHandle(oldHandle);
			}
			if (oldVfxDirty) {
				Runtime::VfxAttachEngine::GetSingleton()->ClearPreviewRule(oldRefID);
				if (!oldFormDirty && !oldMeshDirty) Runtime::VfxAttachEngine::GetSingleton()->ApplyToHandle(oldHandle);
			}
			if (oldMatDirty) {
				Runtime::MaterialOverrideEngine::GetSingleton()->ClearPreviewRule(oldRefID);
				if (!oldFormDirty && !oldMeshDirty) Runtime::MaterialOverrideEngine::GetSingleton()->ApplyToHandle(oldHandle);
			}
			if (oldShaderDirty) {
				Runtime::EffectShaderEngine::GetSingleton()->ClearPreviewRule(oldRefID);
				if (!oldFormDirty && !oldMeshDirty) Runtime::EffectShaderEngine::GetSingleton()->ApplyToHandle(oldHandle);
			}
			if (oldSoundDirty) {
				Runtime::SoundAttachEngine::GetSingleton()->ClearPreviewRule(oldRefID);
				if (!oldFormDirty && !oldMeshDirty) Runtime::SoundAttachEngine::GetSingleton()->ApplyToHandle(oldHandle);
			}
			if (oldTransDirty) {
				auto* trEng = Runtime::TransformOverrideEngine::GetSingleton();
				trEng->ClearPreviewRule(oldRefID);
				if (auto* oldRef = oldHandle.get().get(); oldRef) {
					trEng->ApplyToRef(oldRef, false);
				}
			}
			if (oldFormDirty || oldMeshDirty) {
				if (oldMeshDirty) {
					Runtime::ModelSwapEngine::GetSingleton()->ClearPreviewOverride(oldRefID);
					if (!oldFormDirty) {
						if (auto* oldRef = oldHandle.get().get(); oldRef) {
							std::string msg;
							Runtime::ModelSwapEngine::Refresh3D(oldRef, msg, [](bool, const std::string&) {
								Assets::MeshVariantResolver::CleanupPreviewFiles(
									Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
							});
						} else {
							Assets::MeshVariantResolver::CleanupPreviewFiles(
								Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
						}
					}
				}
				if (oldFormDirty && oldBaseID != 0) {
					Runtime::BaseFormManager::ApplyBaseFormAsync(oldHandle, oldBaseID, [oldMeshDirty](bool, const std::string&) {
						if (oldMeshDirty) {
							Assets::MeshVariantResolver::CleanupPreviewFiles(
								Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
						}
					});
				}
				logger::info("[PreviewSession] Auto-reverted unsaved preview on Ref {} before inspecting Ref {}.",
					FormUtils::FormatHexFormID(oldRefID), FormUtils::FormatHexFormID(report.refFormID));
			}
		}

		{
			std::scoped_lock lock(mutex_);
			active_ = true;
			isDirty_ = false;
			lastSwapFailed_ = false;
			refHandle_ = a_ref->GetHandle();
			report_ = std::move(report);
			sessionStartBaseID_ = report_.currentBaseID;
			activeBaseID_ = report_.currentBaseID;
			sessionStartTransform_ = Runtime::ObjectTransformManager::Capture(a_ref);
			currentIndex_ = FindCandidateIndexLocked(activeBaseID_);
			BuildMeshVariantsLocked(a_ref);
			BuildUnifiedLocked();
			UpdateTargetWorldPosLocked(a_ref);

			lightDirty_ = false;
			if (const auto effLight = Runtime::EnbLightEngine::GetSingleton()->FindEffectiveRecord(a_ref); effLight) {
				activeLight_ = *effLight;
				lightActive_ = effLight->enabled && !effLight->emitters.empty();
				hasSavedLightForTarget_ = Runtime::EnbLightEngine::GetSingleton()->FindPersistentRecord(
					activeLight_.scope, activeLight_.key).has_value();
			} else {
				activeLight_ = MakeDefaultRuleForReport<Runtime::EnbLightRecord>(report_);
				lightActive_ = false;
				hasSavedLightForTarget_ = false;
			}

			vfxDirty_ = false;
			if (const auto effVfx = Runtime::VfxAttachEngine::GetSingleton()->FindEffectiveRecord(a_ref); effVfx) {
				activeVfx_ = *effVfx;
				vfxActive_ = effVfx->enabled && !effVfx->attachments.empty();
				hasSavedVfxForTarget_ = Runtime::VfxAttachEngine::GetSingleton()->FindPersistentRecord(
					activeVfx_.scope, activeVfx_.key).has_value();
			} else {
				activeVfx_ = MakeDefaultRuleForReport<Runtime::VfxRule>(report_);
				vfxActive_ = false;
				hasSavedVfxForTarget_ = false;
			}

			matDirty_ = false;
			subMeshes_ = Runtime::MaterialOverrideEngine::InspectSubMeshes(a_ref);
			vfxAttachNodes_ = Runtime::VfxAttachEngine::ListAttachNodes(a_ref);
			if (const auto effMat = Runtime::MaterialOverrideEngine::GetSingleton()->FindEffectiveRecord(a_ref); effMat) {
				activeMaterial_ = *effMat;
				matActive_ = effMat->enabled && !effMat->parts.empty();
				hasSavedMatForTarget_ = Runtime::MaterialOverrideEngine::GetSingleton()->FindPersistentRecord(
					activeMaterial_.scope, activeMaterial_.key).has_value();
			} else {
				activeMaterial_ = MakeDefaultRuleForReport<Runtime::MaterialRule>(report_);
				matActive_ = false;
				hasSavedMatForTarget_ = false;
			}

			shaderDirty_ = false;
			if (const auto effSh = Runtime::EffectShaderEngine::GetSingleton()->FindEffectiveRecord(a_ref); effSh) {
				activeShaders_ = *effSh;
				shaderActive_ = effSh->enabled && !effSh->shaders.empty();
				hasSavedShaderForTarget_ = Runtime::EffectShaderEngine::GetSingleton()->FindPersistentRecord(
					activeShaders_.scope, activeShaders_.key).has_value();
			} else {
				activeShaders_ = MakeDefaultRuleForReport<Runtime::EffectShaderRule>(report_);
				shaderActive_ = false;
				hasSavedShaderForTarget_ = false;
			}

			soundDirty_ = false;
			if (const auto effSnd = Runtime::SoundAttachEngine::GetSingleton()->FindEffectiveRecord(a_ref); effSnd) {
				activeSounds_ = *effSnd;
				soundActive_ = effSnd->enabled && effSnd->HasContent();
				hasSavedSoundForTarget_ = Runtime::SoundAttachEngine::GetSingleton()->FindPersistentRecord(
					activeSounds_.scope, activeSounds_.key).has_value();
			} else {
				activeSounds_ = MakeDefaultRuleForReport<Runtime::SoundRule>(report_);
				soundActive_ = false;
				hasSavedSoundForTarget_ = false;
			}

			transDirty_ = false;
			transInLiveDrag_ = false;
			if (const auto effTr = Runtime::TransformOverrideEngine::GetSingleton()->FindEffectiveRecord(a_ref); effTr) {
				activeTransform_ = *effTr;
				transActive_ = effTr->enabled && effTr->HasAnyEffect();
				hasSavedTransForTarget_ = Runtime::TransformOverrideEngine::GetSingleton()->FindPersistentRecord(
					activeTransform_.refSpec).has_value();
			} else {
				activeTransform_ = Runtime::TransformOverrideEngine::CaptureFromRef(a_ref);
				transActive_ = false;
				hasSavedTransForTarget_ = false;
			}

			targetFxHits_ = Assets::EffectLibrary::ScanTargetFx(a_ref);
			nearbyFxHits_.clear();
			activeShaderHits_.clear();
			nearbySoundHits_.clear();

			// User-facing: just the object name (translated prefix), plus the position among
			// overlapping objects under the cursor when there is more than one. The technical
			// details (pick source, BOS certainty, candidate counts) go to the log below.
			const std::string shownName = report_.objectDisplayName.empty()
			                                  ? FormUtils::FormatHexFormID(report_.refFormID)
			                                  : report_.objectDisplayName;
			if (a_source.starts_with("MousePick") && rayHits_.size() > 1) {
				statusMessage_ = std::format("Selected: {} [{}/{}]", shownName, rayHitIndex_ + 1, rayHits_.size());
			} else {
				statusMessage_ = std::format("Selected: {}", shownName);
			}

			logger::info("[PreviewSession] Inspect Ref={} ('{}') via {} | OrigBase={} ({}) | CurBase={} ({}) | Swapped={} ({}) | Candidates={} Meshes={}",
				FormUtils::FormatHexFormID(report_.refFormID),
				report_.objectDisplayName,
				a_source,
				FormUtils::FormatHexFormID(report_.originalBaseID),
				report_.originalBasePlugin,
				FormUtils::FormatHexFormID(report_.currentBaseID),
				report_.currentBasePlugin,
				report_.isBosSwapped,
				BOS::CertaintyToString(report_.swapCertainty),
				report_.allCandidates.size(),
				meshVariants_.size());
		}

		if (!UI::OverlayRenderer::GetSingleton()->IsVisible()) {
			UI::OverlayRenderer::GetSingleton()->SetVisible(true);
			UI::OverlayRenderer::GetSingleton()->LockGameControls(true);
		}
	}

	void PreviewSession::ApplyBaseFormWithTracking(RE::FormID a_targetBaseID, History::HistoryEventType a_eventType, std::string_view a_desc)
	{
		RE::ObjectRefHandle handle;
		RE::FormID          refID = 0;
		RE::FormID          prevBaseID = 0;
		RE::FormID          startBaseID = 0;
		bool                hadMeshDirty = false;

		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			if (!report_.isSafeToSwap) {
				statusMessage_ = report_.safetyWarning;
				return;
			}
			handle = refHandle_;
			refID = report_.refFormID;
			prevBaseID = activeBaseID_;
			startBaseID = sessionStartBaseID_;
			hadMeshDirty = meshDirty_;

			if (hadMeshDirty) {
				meshDirty_ = false;
				activeModel_ = sessionStartModel_;
				if (!meshVariants_.empty()) {
					meshIndex_ = 0;
				}
			}

			activeAxis_ = UnifiedVariant::Kind::Form;
			activeBaseID_ = a_targetBaseID;
			currentIndex_ = FindCandidateIndexLocked(a_targetBaseID);
			isDirty_ = (activeBaseID_ != startBaseID);
			statusMessage_ = std::string(a_desc);

			for (std::size_t i = 0; i < unified_.size(); ++i) {
				if (unified_[i].kind == UnifiedVariant::Kind::Form && unified_[i].sourceIndex == currentIndex_) {
					unifiedIndex_ = i;
					break;
				}
			}
			RefreshUnifiedCursorLocked();
		}

		if (hadMeshDirty) {
			Core::QueueMainTask([refID]() {
				Runtime::ModelSwapEngine::GetSingleton()->ClearPreviewOverride(refID);
			});
		}

		if (a_eventType == History::HistoryEventType::UserPreview) {
			History::HistoryManager::GetSingleton()->RecordPreview(refID, prevBaseID, a_targetBaseID, a_desc);
		} else if (a_eventType == History::HistoryEventType::UserRollback) {
			History::HistoryManager::GetSingleton()->RecordRollback(refID, prevBaseID, a_targetBaseID, a_desc);
		}

		Runtime::BaseFormManager::ApplyBaseFormAsync(handle, a_targetBaseID, [this, refID, a_targetBaseID, hadMeshDirty](bool a_ok, const std::string& a_msg) {
			if (hadMeshDirty) {
				Assets::MeshVariantResolver::CleanupPreviewFiles(
					Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
			}
			std::scoped_lock lock(mutex_);
			if (active_ && report_.refFormID == refID) {
				if (!a_ok) {
					lastSwapFailed_ = true;
					statusMessage_ = "Swap error: " + a_msg;
				} else if (const auto* f = RE::TESForm::LookupByID(a_targetBaseID); f) {
					lastSwapFailed_ = false;
					report_.currentBaseID = a_targetBaseID;
					report_.currentBaseSpec = FormUtils::FormatBosFormSpec(f);
					report_.currentBasePlugin = FormUtils::GetPluginName(f);
					report_.currentBaseEditorID = FormUtils::GetEditorID(f);
					report_.currentModelPath = FormUtils::GetModelPath(f);
					report_.refFormType = FormUtils::GetFormTypeName(f->GetFormType());
					report_.objectDisplayName = FormUtils::GetDisplayName(f);
					RebuildMeshChainForCurrentFormLocked();
					UpdateTargetWorldPosLocked(refHandle_.get().get());
				}
			}
		});
	}

	void PreviewSession::ApplyIndexLocked(std::size_t a_newIdx, History::HistoryEventType a_eventType, std::string_view a_desc)
	{
		if (!active_ || report_.allCandidates.empty() || a_newIdx >= report_.allCandidates.size()) {
			return;
		}
		if (!report_.isSafeToSwap) {
			statusMessage_ = report_.safetyWarning;
			return;
		}

		const auto targetBaseID = report_.allCandidates[a_newIdx].formID;
		const auto candName = report_.allCandidates[a_newIdx].displayName;
		const auto total = report_.allCandidates.size();

		const auto handle = refHandle_;
		const auto refID = report_.refFormID;
		const auto prevBaseID = activeBaseID_;

		currentIndex_ = a_newIdx;
		activeBaseID_ = targetBaseID;
		isDirty_ = (activeBaseID_ != sessionStartBaseID_);
		statusMessage_ = std::format("Preview [{}/{}]: {}", a_newIdx + 1, total, candName);

		if (a_eventType == History::HistoryEventType::UserPreview) {
			History::HistoryManager::GetSingleton()->RecordPreview(refID, prevBaseID, targetBaseID, a_desc);
		} else if (a_eventType == History::HistoryEventType::UserRollback) {
			History::HistoryManager::GetSingleton()->RecordRollback(refID, prevBaseID, targetBaseID, a_desc);
		}

		Runtime::BaseFormManager::ApplyBaseFormAsync(handle, targetBaseID, [this, refID, targetBaseID](bool a_ok, const std::string& a_msg) {
			Assets::MeshVariantResolver::CleanupPreviewFiles(
				Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
			std::scoped_lock lock(mutex_);
			if (active_ && report_.refFormID == refID) {
				if (!a_ok) {
					lastSwapFailed_ = true;
					statusMessage_ = "Swap error: " + a_msg;
				} else if (const auto* f = RE::TESForm::LookupByID(targetBaseID); f) {
					lastSwapFailed_ = false;
					report_.currentBaseID = targetBaseID;
					report_.currentBaseSpec = FormUtils::FormatBosFormSpec(f);
					report_.currentBasePlugin = FormUtils::GetPluginName(f);
					report_.currentBaseEditorID = FormUtils::GetEditorID(f);
					report_.currentModelPath = FormUtils::GetModelPath(f);
					report_.refFormType = FormUtils::GetFormTypeName(f->GetFormType());
					report_.objectDisplayName = FormUtils::GetDisplayName(f);
					RebuildMeshChainForCurrentFormLocked();
					UpdateTargetWorldPosLocked(refHandle_.get().get());
				}
			}
		});
	}

	void PreviewSession::BuildMeshVariantsLocked(RE::TESObjectREFR* a_ref)
	{
		meshVariants_.clear();
		meshIndex_ = 0;
		meshDirty_ = false;
		meshStatus_.clear();
		sessionStartModel_.clear();
		activeModel_.clear();

		if (!a_ref) {
			return;
		}

		const auto* base = a_ref->GetBaseObject();
		if (!base) {
			return;
		}

		auto model = FormUtils::GetModelPath(base);
		if (model.empty()) {
			meshStatus_ = "Base form carries no model path (no asset variants).";
			return;
		}

		if (!MO2::ModIndex::GetSingleton()->IsReady()) {
			meshStatus_ = "MO2 build layout unknown — set [MO2] in Krypton.ini.";
			return;
		}

		meshVariants_ = Assets::MeshVariantResolver::GetSingleton()->Resolve(model);
		sessionStartModel_ = Assets::MeshVariantResolver::NormalizeModelPath(model);
		if (const auto persistent = Runtime::ModelSwapEngine::GetSingleton()->FindPersistentOverride(
				a_ref->GetFormID(), base->GetFormID());
			persistent && !persistent->targetModel.empty()) {
			sessionStartModel_ = Assets::MeshVariantResolver::NormalizeModelPath(persistent->targetModel);
		}
		activeModel_ = sessionStartModel_;

		for (std::size_t i = 0; i < meshVariants_.size(); ++i) {
			const auto permPath = Assets::MeshVariantResolver::MakePermanentModelPath(meshVariants_[i]);
			if (FormUtils::IEquals(meshVariants_[i].modelPath, activeModel_) ||
				(!meshVariants_[i].isWinner && FormUtils::IEquals(permPath, activeModel_))) {
				meshIndex_ = i;
				break;
			}
		}

		if (meshVariants_.empty()) {
			meshStatus_ = "Asset not found in loose mod folders, Stock Game, or mounted BSAs.";
		} else if (meshVariants_.size() == 1) {
			const auto& v = meshVariants_.front();
			meshStatus_ = v.isFromBsa ?
							  std::format("Only 1 BSA provider: {} [{}] (no conflict).", v.modName, v.bsaName) :
							  std::format("Only 1 loose provider: {} (no overwrite conflict).", v.modName);
		} else {
			std::size_t looseCnt = 0;
			std::size_t bsaCnt = 0;
			for (const auto& v : meshVariants_) {
				if (v.isFromBsa) {
					++bsaCnt;
				} else {
					++looseCnt;
				}
			}
			meshStatus_ = std::format("{} providers overwrite this NIF (loose={}, BSA={}).",
				meshVariants_.size(), looseCnt, bsaCnt);
		}

		logger::info("[PreviewSession] Mesh chain for '{}': {} provider(s){}",
			sessionStartModel_, meshVariants_.size(),
			meshVariants_.empty() ? "" : std::format(" (winner='{}' {})",
											 meshVariants_.front().modName,
											 meshVariants_.front().isFromBsa ?
												 std::format("[BSA: {}]", meshVariants_.front().bsaName) :
												 "[LOOSE]"));
		for (std::size_t i = 0; i < meshVariants_.size(); ++i) {
			const auto& v = meshVariants_[i];
			logger::info("[PreviewSession]   [{}] {} {} | mod='{}' | prio={} | rank={} | size={}B",
				i + 1,
				v.isWinner ? "[WINNER]" : "[ALT]   ",
				v.isFromBsa ? std::format("BSA({})", v.bsaName) : "LOOSE",
				v.modName,
				v.priority,
				v.bsaRank,
				v.fileSize);
		}
	}

	void PreviewSession::RebuildMeshChainForCurrentFormLocked()
	{
		auto  refPtr = refHandle_.get();
		auto* ref = refPtr.get();
		if (!ref) {
			return;
		}

		const auto previousCount = meshVariants_.size();
		BuildMeshVariantsLocked(ref);

		const auto axis = activeAxis_;
		const auto cursor = unifiedIndex_;
		BuildUnifiedLocked();
		activeAxis_ = axis;
		if (cursor < unified_.size()) {
			unifiedIndex_ = cursor;
		}
		RefreshUnifiedCursorLocked();

		logger::info("[PreviewSession] Mesh chain rebuilt for current form: {} -> {} provider(s).",
			previousCount, meshVariants_.size());
	}

	void PreviewSession::ApplyMeshIndexLocked(std::size_t a_newIdx, std::string_view a_desc)
	{
		if (!active_ || a_newIdx >= meshVariants_.size()) {
			return;
		}
		if (!report_.isSafeToSwap) {
			statusMessage_ = report_.safetyWarning;
			return;
		}

		const auto        prevIndex = meshIndex_;
		const std::string prevModel = activeModel_;
		const bool        prevDirty = meshDirty_;
		const std::string prevStatus = meshStatus_;

		auto&       variant = meshVariants_[a_newIdx];
		std::string error;
		if (!Assets::MeshVariantResolver::GetSingleton()->Materialize(variant, true, error)) {
			lastSwapFailed_ = true;
			meshStatus_ = std::format("Swap error ({}): {}", variant.modName, error);
			statusMessage_ = meshStatus_;
			return;
		}

		const auto handle = refHandle_;
		const auto refID = report_.refFormID;
		const auto target = variant.modelPath;
		const auto modName = variant.modName;
		const bool isWinner = variant.isWinner;
		const bool isFromBsa = variant.isFromBsa;
		const auto bsaName = variant.bsaName;
		const auto total = meshVariants_.size();

		lastSwapFailed_ = false;
		meshIndex_ = a_newIdx;
		activeModel_ = target;
		meshDirty_ = !FormUtils::IEquals(activeModel_, sessionStartModel_);
		meshStatus_ = std::format("Asset [{}/{}]: {}{}",
			a_newIdx + 1, total, modName,
			isFromBsa ? std::format(" [BSA: {}]", bsaName) : "");
		statusMessage_ = std::string(a_desc);

		History::HistoryManager::GetSingleton()->RecordNote(refID, History::HistoryEventType::UserPreview,
			std::format("Mesh preview -> {} ({})", modName, target));

		Core::QueueMainTask([this, handle, refID, target, isWinner, modName, prevIndex, prevModel, prevDirty, prevStatus]() {
			auto* engine = Runtime::ModelSwapEngine::GetSingleton();
			if (isWinner) {
				engine->ClearPreviewOverride(refID);
				engine->ClearLastLoadError(refID);
			} else {
				std::string regErr;
				if (!Runtime::ModelSwapEngine::RegisterLooseAsset(target, &regErr)) {
					logger::error("[PreviewSession] Pre-swap registration/Demand failed for Ref={} '{}': {}",
						FormUtils::FormatHexFormID(refID), target, regErr);
					std::scoped_lock lock(mutex_);
					if (active_ && report_.refFormID == refID) {
						meshIndex_ = prevIndex;
						activeModel_ = prevModel;
						meshDirty_ = prevDirty;
						meshStatus_ = "Swap error: " + regErr;
						statusMessage_ = meshStatus_;
						lastSwapFailed_ = true;
						RefreshUnifiedCursorLocked();
					}
					Assets::MeshVariantResolver::CleanupPreviewFiles(engine->GetActivePreviewPaths());
					return;
				}
				engine->SetPreviewOverride(refID, target);
			}

			auto* ref = handle.get().get();
			if (!ref) {
				logger::warn("[PreviewSession] Mesh preview: reference {} is no longer loaded.",
					FormUtils::FormatHexFormID(refID));
				return;
			}

			std::string msg;
			const bool  queued = Runtime::ModelSwapEngine::Refresh3D(ref, msg,
				[this, refID, target, modName, prevIndex, prevModel, prevDirty](bool a_ok, const std::string& a_refreshMsg) {
					auto* eng = Runtime::ModelSwapEngine::GetSingleton();
					const std::string loadErr = eng->GetLastLoadError(refID);

					if (!a_ok || !loadErr.empty()) {
						eng->ClearPreviewOverride(refID);
						eng->ClearLastLoadError(refID);
						std::scoped_lock lock(mutex_);
						if (active_ && report_.refFormID == refID) {
							meshIndex_ = prevIndex;
							activeModel_ = prevModel;
							meshDirty_ = prevDirty;
							lastSwapFailed_ = true;
							statusMessage_ = std::format("Swap error ({}): {}",
								modName, loadErr.empty() ? a_refreshMsg : loadErr);
							meshStatus_ = statusMessage_;
							RefreshUnifiedCursorLocked();
						}
					} else {
						std::scoped_lock lock(mutex_);
						if (active_ && report_.refFormID == refID) {
							lastSwapFailed_ = false;
							UpdateTargetWorldPosLocked(refHandle_.get().get());
						}
					}
					Assets::MeshVariantResolver::CleanupPreviewFiles(eng->GetActivePreviewPaths());
				});

			if (!queued) {
				logger::error("[PreviewSession] Mesh preview 3D refresh failed: {}", msg);
				std::scoped_lock lock(mutex_);
				if (active_ && report_.refFormID == refID) {
					lastSwapFailed_ = true;
					statusMessage_ = "Swap error: " + msg;
				}
				return;
			}
			logger::info("[PreviewSession] Mesh preview queued: Ref={} -> mod '{}' ('{}').",
				FormUtils::FormatHexFormID(refID), modName, target);
		});
	}

	void PreviewSession::SelectMeshVariant(std::size_t a_index)
	{
		std::scoped_lock lock(mutex_);
		if (!active_ || a_index >= meshVariants_.size()) {
			return;
		}
		activeAxis_ = UnifiedVariant::Kind::Mesh;
		ApplyMeshIndexLocked(a_index, std::format("Preview asset -> {}", meshVariants_[a_index].modName));
		for (std::size_t i = 0; i < unified_.size(); ++i) {
			if (unified_[i].kind == UnifiedVariant::Kind::Mesh && unified_[i].sourceIndex == a_index) {
				unifiedIndex_ = i;
				break;
			}
		}
		RefreshUnifiedCursorLocked();
	}

	void PreviewSession::BuildUnifiedLocked()
	{
		unified_.clear();
		unifiedIndex_ = 0;

		for (std::size_t i = 0; i < report_.allCandidates.size(); ++i) {
			const auto& cand = report_.allCandidates[i];
			UnifiedVariant entry;
			entry.kind = UnifiedVariant::Kind::Form;
			entry.sourceIndex = i;
			entry.label = cand.displayName.empty() ? cand.bosSpec : cand.displayName;
			entry.detail = cand.sourceIni.empty() ? cand.pluginName : std::format("{} | {}", cand.pluginName, cand.sourceIni);
			unified_.push_back(std::move(entry));
		}

		if (meshVariants_.size() > 1) {
			for (std::size_t i = 0; i < meshVariants_.size(); ++i) {
				const auto& v = meshVariants_[i];
				if (v.isWinner && report_.allCandidates.size() <= 1) {
					continue;
				}
				UnifiedVariant entry;
				entry.kind = UnifiedVariant::Kind::Mesh;
				entry.sourceIndex = i;
				entry.label = v.modName;
				entry.detail = v.isFromBsa ?
								   std::format("BSA: {} | {}", v.bsaName, v.isWinner ? "winner" : "archive") :
								   std::format("prio {} | {}", v.priority, v.isWinner ? "winner" : "loose NIF");
				unified_.push_back(std::move(entry));
			}
		}

		activeAxis_ = UnifiedVariant::Kind::Form;
		RefreshUnifiedCursorLocked();

		for (std::size_t i = 0; i < unified_.size(); ++i) {
			if (unified_[i].isCurrentlyApplied) {
				unifiedIndex_ = i;
				break;
			}
		}
	}

	void PreviewSession::RefreshUnifiedCursorLocked()
	{
		for (auto& entry : unified_) {
			if (entry.kind == UnifiedVariant::Kind::Form) {
				entry.isCurrentlyApplied = activeAxis_ == UnifiedVariant::Kind::Form &&
										   entry.sourceIndex < report_.allCandidates.size() &&
										   report_.allCandidates[entry.sourceIndex].formID == activeBaseID_;
			} else {
				entry.isCurrentlyApplied = activeAxis_ == UnifiedVariant::Kind::Mesh &&
										   entry.sourceIndex == meshIndex_;
			}
		}
	}

	void PreviewSession::SelectUnified(std::size_t a_index)
	{
		std::scoped_lock lock(mutex_);
		if (!active_ || a_index >= unified_.size()) {
			return;
		}

		const auto entry = unified_[a_index];
		unifiedIndex_ = a_index;

		if (entry.kind == UnifiedVariant::Kind::Form) {
			if (entry.sourceIndex >= report_.allCandidates.size()) {
				return;
			}
			const auto& cand = report_.allCandidates[entry.sourceIndex];
			if (!meshDirty_ && activeAxis_ == UnifiedVariant::Kind::Form && cand.formID == activeBaseID_) {
				statusMessage_ = std::format("Already active: {}", cand.displayName);
				RefreshUnifiedCursorLocked();
				return;
			}
			activeAxis_ = UnifiedVariant::Kind::Form;
			if (meshDirty_) {
				const auto refID = report_.refFormID;
				const auto handle = refHandle_;
				const bool formWillChange = (cand.formID != activeBaseID_);
				meshDirty_ = false;
				activeModel_ = sessionStartModel_;
				if (!meshVariants_.empty()) {
					meshIndex_ = 0;
				}
				Core::QueueMainTask([refID, handle, formWillChange]() {
					auto* eng = Runtime::ModelSwapEngine::GetSingleton();
					eng->ClearPreviewOverride(refID);
					if (!formWillChange) {
						if (auto* ref = handle.get().get(); ref) {
							std::string msg;
							Runtime::ModelSwapEngine::Refresh3D(ref, msg, [eng](bool, const std::string&) {
								Assets::MeshVariantResolver::CleanupPreviewFiles(eng->GetActivePreviewPaths());
							});
							return;
						}
						Assets::MeshVariantResolver::CleanupPreviewFiles(eng->GetActivePreviewPaths());
					}
				});
				if (!formWillChange) {
					currentIndex_ = entry.sourceIndex;
					lastSwapFailed_ = false;
					statusMessage_ = std::format("Restored active form -> {} ({})", cand.displayName, cand.pluginName);
					RefreshUnifiedCursorLocked();
					return;
				}
			}
			ApplyIndexLocked(entry.sourceIndex, History::HistoryEventType::UserPreview,
				std::format("Preview form -> {} ({})", cand.displayName, cand.pluginName));
		} else {
			activeAxis_ = UnifiedVariant::Kind::Mesh;
			ApplyMeshIndexLocked(entry.sourceIndex,
				std::format("Preview asset -> {}", meshVariants_[entry.sourceIndex].modName));
		}

		RefreshUnifiedCursorLocked();
	}

	void PreviewSession::KeepVariant(std::size_t a_unifiedIndex)
	{
		SelectUnified(a_unifiedIndex);
		ConfirmAndSave();
	}

	void PreviewSession::CycleNext()
	{
		std::size_t target{ 0 };
		{
			std::scoped_lock lock(mutex_);
			if (!active_ || unified_.size() <= 1) {
				return;
			}
			target = (unifiedIndex_ + 1) % unified_.size();
		}
		SelectUnified(target);
	}

	void PreviewSession::CyclePrevious()
	{
		std::size_t target{ 0 };
		{
			std::scoped_lock lock(mutex_);
			if (!active_ || unified_.size() <= 1) {
				return;
			}
			target = (unifiedIndex_ + unified_.size() - 1) % unified_.size();
		}
		SelectUnified(target);
	}

	void PreviewSession::SelectCandidate(std::size_t a_index)
	{
		std::scoped_lock lock(mutex_);
		if (!active_ || a_index >= report_.allCandidates.size()) {
			return;
		}
		if (report_.allCandidates[a_index].formID == activeBaseID_ && activeAxis_ == UnifiedVariant::Kind::Form) {
			return;
		}

		if (meshDirty_) {
			const auto refID = report_.refFormID;
			Runtime::ModelSwapEngine::GetSingleton()->ClearPreviewOverride(refID);
			meshDirty_ = false;
			activeModel_ = sessionStartModel_;
			meshIndex_ = 0;
		}
		activeAxis_ = UnifiedVariant::Kind::Form;

		const auto& cand = report_.allCandidates[a_index];
		ApplyIndexLocked(a_index, History::HistoryEventType::UserPreview,
			std::format("Select Variant -> {} ({})", cand.displayName, cand.pluginName));

		for (std::size_t i = 0; i < unified_.size(); ++i) {
			if (unified_[i].kind == UnifiedVariant::Kind::Form && unified_[i].sourceIndex == a_index) {
				unifiedIndex_ = i;
				break;
			}
		}
		RefreshUnifiedCursorLocked();
	}

	void PreviewSession::RevertPreview()
	{
		bool                revertForm = false;
		bool                revertMesh = false;
		RE::ObjectRefHandle handle;
		RE::FormID          revertBaseID = 0;
		RE::FormID          refID = 0;
		RE::FormID          curBaseID = 0;

		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			revertForm = isDirty_ && (activeBaseID_ != sessionStartBaseID_);
			revertMesh = meshDirty_;
			if (!revertForm && !revertMesh) {
				statusMessage_ = "Nothing to revert";
				return;
			}

			handle = refHandle_;
			revertBaseID = sessionStartBaseID_;
			refID = report_.refFormID;
			curBaseID = activeBaseID_;

			activeBaseID_ = sessionStartBaseID_;
			currentIndex_ = FindCandidateIndexLocked(sessionStartBaseID_);
			isDirty_ = false;
			meshDirty_ = false;
			activeModel_ = sessionStartModel_;
			meshIndex_ = 0;
			for (std::size_t i = 0; i < meshVariants_.size(); ++i) {
				if (FormUtils::IEquals(meshVariants_[i].modelPath, sessionStartModel_)) {
					meshIndex_ = i;
					break;
				}
			}
			activeAxis_ = UnifiedVariant::Kind::Form;
			for (std::size_t i = 0; i < unified_.size(); ++i) {
				if (unified_[i].kind == UnifiedVariant::Kind::Form && unified_[i].sourceIndex == currentIndex_) {
					unifiedIndex_ = i;
					break;
				}
			}
			RefreshUnifiedCursorLocked();
			meshStatus_.clear();
			statusMessage_ = "Saved state restored (preview reverted)";
		}

		if (revertMesh) {
			Runtime::ModelSwapEngine::GetSingleton()->ClearPreviewOverride(refID);
			History::HistoryManager::GetSingleton()->RecordNote(refID, History::HistoryEventType::UserRollback,
				"Reverted unsaved asset preview");
		}

		if (revertForm) {
			History::HistoryManager::GetSingleton()->RecordRollback(refID, curBaseID, revertBaseID, "Reverted unsaved form preview");
			Runtime::BaseFormManager::ApplyBaseFormAsync(handle, revertBaseID, [this, refID, revertBaseID, revertMesh](bool a_ok, const std::string& a_msg) {
				if (revertMesh) {
					Assets::MeshVariantResolver::CleanupPreviewFiles(
						Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
				}
				std::scoped_lock lock(mutex_);
				if (active_ && report_.refFormID == refID) {
					if (!a_ok) {
						statusMessage_ = "Revert error: " + a_msg;
					} else if (const auto* f = RE::TESForm::LookupByID(revertBaseID); f) {
						lastSwapFailed_ = false;
						report_.currentBaseID = revertBaseID;
						report_.currentBaseSpec = FormUtils::FormatBosFormSpec(f);
						report_.currentBasePlugin = FormUtils::GetPluginName(f);
						report_.currentBaseEditorID = FormUtils::GetEditorID(f);
						report_.currentModelPath = FormUtils::GetModelPath(f);
						report_.refFormType = FormUtils::GetFormTypeName(f->GetFormType());
						report_.objectDisplayName = FormUtils::GetDisplayName(f);
						RebuildMeshChainForCurrentFormLocked();
						UpdateTargetWorldPosLocked(refHandle_.get().get());
					}
				}
			});
		} else if (revertMesh) {
			if (auto* ref = handle.get().get(); ref) {
				std::string msg;
				Runtime::ModelSwapEngine::Refresh3D(ref, msg, [](bool, const std::string&) {
					Assets::MeshVariantResolver::CleanupPreviewFiles(
						Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
				});
			} else {
				Assets::MeshVariantResolver::CleanupPreviewFiles(
					Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
			}
		}
	}

	void PreviewSession::RestoreOriginal()
	{
		RE::FormID origID = 0;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			origID = report_.originalBaseID;
		}
		ApplyBaseFormWithTracking(origID, History::HistoryEventType::UserRollback, "Restored Original Base Form");
	}

	void PreviewSession::RestorePrevious()
	{
		RE::FormID targetID = 0;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			if (activeBaseID_ != sessionStartBaseID_) {
				targetID = sessionStartBaseID_;
			} else if (report_.appliedHistory.size() > 1) {
				targetID = report_.appliedHistory[0].formID;
			} else {
				targetID = report_.originalBaseID;
			}
		}
		ApplyBaseFormWithTracking(targetID, History::HistoryEventType::UserRollback, "Restored Previous Base Form");
	}

	void PreviewSession::Undo()
	{
		RE::FormID refID = 0;
		RE::FormID curID = 0;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			refID = report_.refFormID;
			curID = activeBaseID_;
		}
		if (auto target = History::HistoryManager::GetSingleton()->PopUndo(refID, curID); target) {
			ApplyBaseFormWithTracking(*target, History::HistoryEventType::UserUndo,
				std::format("Undo -> {}", FormUtils::FormatHexFormID(*target)));
		}
	}

	void PreviewSession::Redo()
	{
		RE::FormID refID = 0;
		RE::FormID curID = 0;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			refID = report_.refFormID;
			curID = activeBaseID_;
		}
		if (auto target = History::HistoryManager::GetSingleton()->PopRedo(refID, curID); target) {
			ApplyBaseFormWithTracking(*target, History::HistoryEventType::UserRedo,
				std::format("Redo -> {}", FormUtils::FormatHexFormID(*target)));
		}
	}

	namespace
	{
		std::optional<Runtime::MeshOverrideRecord> FindModelRule(RE::FormID a_formID, bool a_byReference)
		{
			for (auto& r : Runtime::ModelSwapEngine::GetSingleton()->GetPersistentRecords()) {
				if (r.formID == a_formID && r.byReference == a_byReference) {
					return std::move(r);
				}
			}
			return std::nullopt;
		}

		// Main thread: rebuild every loaded copy a model rule speaks of.
		std::size_t RefreshModelCopies(RE::FormID a_formID, bool a_byReference)
		{
			auto*       eng = Runtime::ModelSwapEngine::GetSingleton();
			std::size_t refreshed = 0;
			std::string msg;
			if (a_byReference) {
				if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_formID); ref && ref->Get3D() && eng->Refresh3D(ref, msg)) {
					++refreshed;
				}
			} else if (auto* tes = RE::TES::GetSingleton(); tes) {
				tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
					if (a_ref && a_ref->Get3D() && a_ref->GetBaseObject() && a_ref->GetBaseObject()->GetFormID() == a_formID && eng->Refresh3D(a_ref, msg)) {
						++refreshed;
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			return refreshed;
		}
	}

	bool PreviewSession::SaveMeshOverride(std::string& a_outMessage)
	{
		Runtime::MeshOverrideRecord rec;
		Assets::MeshVariant         chosenVariant;
		bool                        byReference = true;
		bool                        isWinner = false;
		RE::FormID                  refID = 0;
		RE::ObjectRefHandle         handle;
		std::string                 modName;

		{
			std::scoped_lock lock(mutex_);
			if (!active_ || meshIndex_ >= meshVariants_.size()) {
				a_outMessage = "No asset variant selected.";
				return false;
			}
			chosenVariant = meshVariants_[meshIndex_];
			byReference = overrideMode_ != Override::OverrideMode::ThisBaseForm;
			refID = report_.refFormID;
			handle = refHandle_;
			modName = chosenVariant.modName;
			isWinner = chosenVariant.isWinner;

			rec.byReference = byReference;
			rec.formID = byReference ? report_.refFormID : report_.currentBaseID;
			rec.originalModel = chosenVariant.originalModel;
			rec.sourceMod = Assets::MeshVariantResolver::FormatSourceSpec(chosenVariant);
			rec.targetModel = isWinner ?
								  chosenVariant.originalModel :
								  Assets::MeshVariantResolver::MakePermanentModelPath(chosenVariant);
		}

		const auto* form = RE::TESForm::LookupByID(rec.formID);
		if (!form) {
			a_outMessage = "Target form could not be resolved.";
			return false;
		}
		rec.spec = FormUtils::FormatBosFormSpec(form);
		if (rec.spec.empty()) {
			a_outMessage = "Target form has no plugin-qualified FormID (dynamic form?).";
			return false;
		}

		auto*      engine = Runtime::ModelSwapEngine::GetSingleton();
		const auto before = FindModelRule(rec.formID, rec.byReference);
		const auto stepLabel = std::format("Saved model: {}", FormUtils::GetDisplayName(form));

		if (isWinner) {
			const bool removed = engine->RemovePersistentOverride(rec.formID, rec.byReference);
			if (removed) {
				if (!engine->WritePatchFile(a_outMessage)) {
					return false;
				}
				PushModelStep(stepLabel, rec.formID, rec.byReference, refID, before, std::nullopt);
				a_outMessage = std::format("Saved: cleared override for {} (mod '{}' already wins)", rec.spec, modName);
			} else {
				a_outMessage = std::format("Already active: mod '{}' wins the overwrite order", modName);
			}
			Core::QueueMainTask([engine, refID, handle]() {
				engine->ClearPreviewOverride(refID);
				if (auto* ref = handle.get().get(); ref) {
					std::string msg;
					Runtime::ModelSwapEngine::Refresh3D(ref, msg, [engine](bool, const std::string&) {
						Assets::MeshVariantResolver::CleanupPreviewFiles(engine->GetActivePreviewPaths());
					});
					return;
				}
				Assets::MeshVariantResolver::CleanupPreviewFiles(engine->GetActivePreviewPaths());
			});
			std::scoped_lock lock(mutex_);
			meshDirty_ = false;
			lastSwapFailed_ = false;
			meshStatus_ = a_outMessage;
			statusMessage_ = a_outMessage;
			return true;
		}

		// Promote unconfirmed preview asset into permanent storage under meshes\Krypton\<slug>\...
		chosenVariant.modelPath = rec.targetModel;
		if (!Assets::MeshVariantResolver::GetSingleton()->Materialize(chosenVariant, false, a_outMessage)) {
			logger::error("[PreviewSession] Failed to promote mesh '{}' for Save: {}", rec.targetModel, a_outMessage);
			return false;
		}
		rec.targetModel = chosenVariant.modelPath;

		engine->SavePersistentOverride(rec);
		if (!engine->WritePatchFile(a_outMessage)) {
			engine->RemovePersistentOverride(rec.formID, rec.byReference);
			return false;
		}
		PushModelStep(stepLabel, rec.formID, rec.byReference, refID, before, rec);

		{
			std::string bmDisplay;
			{
				std::scoped_lock lock(mutex_);
				bmDisplay = report_.objectDisplayName;
			}
			Runtime::BookmarkManager::GetSingleton()->RecordCurrentPlayerLocation(rec.spec, bmDisplay);
		}

		const std::string permModel = rec.targetModel;
		Core::QueueMainTask([engine, refID, handle, permModel]() {
			std::string regErr;
			Runtime::ModelSwapEngine::RegisterLooseAsset(permModel, &regErr);
			engine->ClearPreviewOverride(refID);
			if (auto* ref = handle.get().get(); ref) {
				std::string msg;
				Runtime::ModelSwapEngine::Refresh3D(ref, msg, [engine](bool, const std::string&) {
					Assets::MeshVariantResolver::CleanupPreviewFiles(engine->GetActivePreviewPaths());
				});
				return;
			}
			Assets::MeshVariantResolver::CleanupPreviewFiles(engine->GetActivePreviewPaths());
		});

		{
			std::scoped_lock lock(mutex_);
			if (meshIndex_ < meshVariants_.size()) {
				meshVariants_[meshIndex_].modelPath = permModel;
			}
			sessionStartModel_ = permModel;
			activeModel_ = permModel;
			meshDirty_ = false;
			lastSwapFailed_ = false;
			meshStatus_ = std::format("Saved permanent asset -> mod '{}'", modName);
			statusMessage_ = "Saved: " + a_outMessage;
			RefreshUnifiedCursorLocked();
		}

		History::HistoryManager::GetSingleton()->RecordNote(refID, History::HistoryEventType::UserSaved,
			std::format("Saved asset override ({}) -> {} [{}]",
				byReference ? "Reference" : "Base Form", modName, permModel));
		return true;
	}

	void PreviewSession::ConfirmAndSave()
	{
		bool saveMesh = false;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			saveMesh = activeAxis_ == UnifiedVariant::Kind::Mesh || meshDirty_;
		}

		if (saveMesh) {
			std::string msg;
			if (!SaveMeshOverride(msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Save failed: " + msg;
				logger::error("[PreviewSession] {}", statusMessage_);
			}
			return;
		}

		BOS::InspectionReport  rep;
		BOS::VariantCandidate  chosen;
		Override::OverrideMode mode{};
		std::string            conds;
		RE::FormID             prevStart = 0;

		{
			std::scoped_lock lock(mutex_);
			if (!active_ || report_.allCandidates.empty()) {
				return;
			}
			rep = report_;
			chosen = report_.allCandidates[currentIndex_ < report_.allCandidates.size() ? currentIndex_ : 0];
			mode = overrideMode_;
			conds = customConditions_;
			prevStart = sessionStartBaseID_;
		}

		std::string msg;
		const auto  val = Override::OverrideGenerator::ValidateAndPreview(rep, chosen, mode, conds);
		const auto  before = Override::OverrideGenerator::FindRule(val.sectionHeader, val.lhsSpec);
		if (Override::OverrideGenerator::SaveOverride(rep, chosen, mode, conds, msg)) {
			PushFormSwapStep(std::format("Saved swap: {}", rep.objectDisplayName), val.sectionHeader, val.lhsSpec, { rep.refFormID },
				{ before, prevStart }, { Override::OverrideGenerator::FindRule(val.sectionHeader, val.lhsSpec), chosen.formID });
			const std::string bmKey = !val.lhsSpec.empty() ?
										  val.lhsSpec :
										  (mode == Override::OverrideMode::ThisReference ? rep.refBosSpec : rep.originalBaseSpec);
			Runtime::BookmarkManager::GetSingleton()->RecordCurrentPlayerLocation(bmKey, rep.objectDisplayName);

			History::HistoryManager::GetSingleton()->RecordSaved(rep.refFormID, prevStart, chosen.formID, msg);
			BOS::BOSConfigParser::GetSingleton()->LoadAll();
			if (const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(rep.refFormID)) {
				if (const auto now = BOS::BOSRuleResolver::GetSingleton()->Predict(ref); now.rule && now.baseID != chosen.formID) {
					msg += std::format(". But a rule in {} (line {}) is stronger for this object: after a restart it shows {}", now.rule->sourceIni, now.rule->lineNumber,
						FormUtils::FormatHexFormID(now.baseID));
					logger::warn("[PreviewSession] {}", msg);
				}
			}

			if (mode != Override::OverrideMode::ThisReference) {  // Base Object Swapper itself reads the rule at the next start
				Core::QueueMainTask([this, base = FormUtils::ResolveFormSpec(val.lhsSpec)]() { ShowSwaps({ base }); });
			}

			std::scoped_lock lock(mutex_);
			sessionStartBaseID_ = chosen.formID;
			activeBaseID_ = chosen.formID;
			isDirty_ = false;
			statusMessage_ = "Saved: " + msg;
		} else {
			std::scoped_lock lock(mutex_);
			statusMessage_ = "Save failed: " + msg;
				logger::error("[PreviewSession] {}", statusMessage_);
		}
	}

	void PreviewSession::CancelAndClose() { EndSession(true); }
	void PreviewSession::Deselect() { EndSession(false); }

	void PreviewSession::EndSession(bool a_closePanel)
	{
		bool                shouldRevert = false;
		bool                shouldRevertMesh = false;
		bool                shouldRevertLight = false;
		bool                shouldRevertVfx = false;
		bool                shouldRevertMat = false;
		bool                shouldRevertShader = false;
		bool                shouldRevertSound = false;
		bool                shouldRevertTrans = false;
		RE::ObjectRefHandle handle;
		RE::FormID          revertBaseID = 0;
		RE::FormID          refID = 0;
		RE::FormID          curBaseID = 0;

		{
			std::scoped_lock lock(mutex_);
			if (active_) {
				shouldRevert = isDirty_ && (activeBaseID_ != sessionStartBaseID_);
				shouldRevertMesh = meshDirty_;
				shouldRevertLight = lightDirty_;
				shouldRevertVfx = vfxDirty_;
				shouldRevertMat = matDirty_;
				shouldRevertShader = shaderDirty_;
				shouldRevertSound = soundDirty_;
				shouldRevertTrans = transDirty_;
				handle = refHandle_;
				revertBaseID = sessionStartBaseID_;
				refID = report_.refFormID;
				curBaseID = activeBaseID_;
			}
			active_ = false;
			isDirty_ = false;
			meshDirty_ = false;
			lightDirty_ = false;
			lightActive_ = false;
			hasSavedLightForTarget_ = false;
			vfxDirty_ = false;
			vfxActive_ = false;
			hasSavedVfxForTarget_ = false;
			matDirty_ = false;
			matActive_ = false;
			hasSavedMatForTarget_ = false;
			subMeshes_.clear();
			vfxAttachNodes_.clear();
			shaderDirty_ = false;
			shaderActive_ = false;
			hasSavedShaderForTarget_ = false;
			soundDirty_ = false;
			soundActive_ = false;
			hasSavedSoundForTarget_ = false;
			transDirty_ = false;
			transActive_ = false;
			hasSavedTransForTarget_ = false;
			refHandle_ = {};
			statusMessage_.clear();
			meshStatus_.clear();
			meshVariants_.clear();
			unified_.clear();
			unifiedIndex_ = 0;
			meshIndex_ = 0;
			activeAxis_ = UnifiedVariant::Kind::Form;
			rayHits_.clear();
			rayHitIndex_ = 0;
			hasTargetWorldPos_ = false;
			targetWorldPos_ = {};
			targetWorldRadius_ = 0.0f;
		}

		StopAllAuditions();

		if (shouldRevertLight || shouldRevertVfx || shouldRevertMat || shouldRevertShader || shouldRevertSound || shouldRevertTrans) {
			Core::QueueMainTask([handle, refID, shouldRevert, shouldRevertMesh,
												   shouldRevertLight, shouldRevertVfx, shouldRevertMat,
												   shouldRevertShader, shouldRevertSound, shouldRevertTrans]() {
				if (shouldRevertLight)  Runtime::EnbLightEngine::GetSingleton()->ClearPreviewLight(refID);
				if (shouldRevertVfx)    Runtime::VfxAttachEngine::GetSingleton()->ClearPreviewRule(refID);
				if (shouldRevertMat)    Runtime::MaterialOverrideEngine::GetSingleton()->ClearPreviewRule(refID);
				if (shouldRevertShader) Runtime::EffectShaderEngine::GetSingleton()->ClearPreviewRule(refID);
				if (shouldRevertSound)  Runtime::SoundAttachEngine::GetSingleton()->ClearPreviewRule(refID);
				if (shouldRevertTrans)  Runtime::TransformOverrideEngine::GetSingleton()->ClearPreviewRule(refID);

				if (!shouldRevert && !shouldRevertMesh) {
					if (shouldRevertLight)  Runtime::EnbLightEngine::GetSingleton()->ApplyToHandle(handle);
					if (shouldRevertVfx)    Runtime::VfxAttachEngine::GetSingleton()->ApplyToHandle(handle);
					if (shouldRevertMat)    Runtime::MaterialOverrideEngine::GetSingleton()->ApplyToHandle(handle);
					if (shouldRevertShader) Runtime::EffectShaderEngine::GetSingleton()->ApplyToHandle(handle);
					if (shouldRevertSound)  Runtime::SoundAttachEngine::GetSingleton()->ApplyToHandle(handle);
					if (shouldRevertTrans) {
						if (auto* ref = handle.get().get(); ref) {
							Runtime::TransformOverrideEngine::GetSingleton()->ApplyToRef(ref, false);
						}
					}
				}
			});
		}

		if (shouldRevertMesh) {
			Core::QueueMainTask([handle, refID, shouldRevert]() {
				auto* eng = Runtime::ModelSwapEngine::GetSingleton();
				eng->ClearPreviewOverride(refID);
				if (!shouldRevert) {
					if (auto* ref = handle.get().get(); ref) {
						std::string msg;
						Runtime::ModelSwapEngine::Refresh3D(ref, msg, [eng](bool, const std::string&) {
							Assets::MeshVariantResolver::CleanupPreviewFiles(eng->GetActivePreviewPaths());
						});
						return;
					}
					Assets::MeshVariantResolver::CleanupPreviewFiles(eng->GetActivePreviewPaths());
				}
			});
			History::HistoryManager::GetSingleton()->RecordNote(refID, History::HistoryEventType::UserRollback,
				"Reverted asset preview on close");
		} else {
			Assets::MeshVariantResolver::CleanupPreviewFiles(
				Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
		}

		if (shouldRevert) {
			History::HistoryManager::GetSingleton()->RecordRollback(refID, curBaseID, revertBaseID, "Reverted preview on close");
			Runtime::BaseFormManager::ApplyBaseFormAsync(handle, revertBaseID, [shouldRevertMesh](bool, const std::string&) {
				if (shouldRevertMesh) {
					Assets::MeshVariantResolver::CleanupPreviewFiles(
						Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
				}
			});
		}

		if (!a_closePanel) {
			return;
		}
		UI::OverlayRenderer::GetSingleton()->SetVisible(false);
		UI::OverlayRenderer::GetSingleton()->LockGameControls(false);
		logger::info("[PreviewSession] Panel closed (controls restored, revertForm={}, revertMesh={}).",
			shouldRevert, shouldRevertMesh);
	}

	void PreviewSession::DeleteTarget()
	{
		RE::ObjectRefHandle handle;
		RE::FormID          refID = 0;
		std::string         refSpec;
		std::string         displayName;
		bool                hadMeshDirty = false;

		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			handle = refHandle_;
			refID = report_.refFormID;
			refSpec = report_.refBosSpec;
			displayName = report_.objectDisplayName;
			hadMeshDirty = meshDirty_;
		}

		Core::QueueMainTask([this, handle, refID, refSpec, displayName, hadMeshDirty]() {
			auto* ref = handle.get().get();
			if (!ref) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Delete failed: reference is no longer loaded.";
				return;
			}
			if (refID == 0x14 || ref->IsPlayerRef()) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Refused: cannot delete player reference.";
				return;
			}
			// Placed in build mode: drop it from Placements.json (the store records the undo step).
			if (const auto placedId = Building::PlacementStore::GetSingleton()->FindByRef(refID); placedId) {
				Building::PlacementStore::GetSingleton()->Remove(*placedId);
				std::scoped_lock lock(mutex_);
				active_ = false;
				isDirty_ = false;
				meshDirty_ = false;
				refHandle_ = {};
				rayHits_.clear();
				rayHitIndex_ = 0;
				hasTargetWorldPos_ = false;
				statusMessage_ = std::format("Removed placed object: {}", displayName);
				return;
			}
			if (ref->IsDynamicForm()) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Refused: cannot persist BOS delete for dynamic (0xFF...) reference.";
				return;
			}

			if (hadMeshDirty) {
				Runtime::ModelSwapEngine::GetSingleton()->ClearPreviewOverride(refID);
				Assets::MeshVariantResolver::CleanupPreviewFiles(
					Runtime::ModelSwapEngine::GetSingleton()->GetActivePreviewPaths());
			}

			std::string msg;
			if (!Override::OverrideGenerator::SaveDisableTransform(ref, msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Delete failed: " + msg;
				logger::error("[PreviewSession] {}", statusMessage_);
				return;
			}

			Runtime::BookmarkManager::GetSingleton()->RecordCurrentPlayerLocation(refSpec, displayName, ref);
			ref->Disable();
			// The BOS ini rule hides it on every future load; the save must not pin the disabled flag,
			// or the object would stay hidden after the rule (or Krypton) is removed.
			Core::SaveGuard::Track(refID, Core::SaveGuard::kFormFlagsBits);
			Core::SaveGuard::MarkDeleted(refID);
			BOS::BOSConfigParser::GetSingleton()->LoadAll();
			History::HistoryManager::GetSingleton()->RecordNote(refID, History::HistoryEventType::UserSaved,
				std::format("Deleted reference {} [posA(..., -30000), flags(0x800)]", refSpec));

			DeletedRefRecord delRec{
				handle,
				refID,
				refSpec.empty() ? FormUtils::FormatBosFormSpec(ref) : refSpec,
				displayName
			};
			{
				History::EditStep step;
				step.label = std::format("Deleted object: {}", displayName);
				step.undo = [this, delRec]() {
					if (!Core::SaveGuard::IsDeletedThisSession(delRec.refFormID)) {
						return std::format("Already restored: {}", delRec.displayName);
					}
					{
						std::scoped_lock lk(mutex_);
						std::erase_if(deletedStack_, [&](const DeletedRefRecord& d) { return d.refFormID == delRec.refFormID; });
					}
					return RestoreDeletedNow(delRec);
				};
				History::EditHistory::GetSingleton()->Push(std::move(step));
			}
			std::scoped_lock lock(mutex_);
			deletedStack_.push_back(std::move(delRec));
			active_ = false;
			isDirty_ = false;
			meshDirty_ = false;
			lastSwapFailed_ = false;
			refHandle_ = {};
			meshVariants_.clear();
			unified_.clear();
			unifiedIndex_ = 0;
			meshIndex_ = 0;
			activeAxis_ = UnifiedVariant::Kind::Form;
			rayHits_.clear();
			rayHitIndex_ = 0;
			hasTargetWorldPos_ = false;
			targetWorldPos_ = {};
			targetWorldRadius_ = 0.0f;
			statusMessage_ = msg;
		});
	}

	void PreviewSession::UndoLastDelete()
	{
		DeletedRefRecord rec;
		{
			std::scoped_lock lock(mutex_);
			if (deletedStack_.empty()) {
				statusMessage_ = "Nothing to undelete.";
				return;
			}
			rec = std::move(deletedStack_.back());
			deletedStack_.pop_back();
		}

		Core::QueueMainTask([this, rec]() {
			auto msg = RestoreDeletedNow(rec);
			std::scoped_lock lock(mutex_);
			statusMessage_ = std::move(msg);
		});
	}

	// Main thread: undo one delete (drop the BOS hide rule, show the object again).
	std::string PreviewSession::RestoreDeletedNow(const DeletedRefRecord& a_rec)
	{
		Core::SaveGuard::UnmarkDeleted(a_rec.refFormID);
		Core::SaveGuard::Untrack(a_rec.refFormID, Core::SaveGuard::kFormFlagsBits);
		std::string msg;
		if (!Override::OverrideGenerator::RemoveDisableTransform(a_rec.refBosSpec, msg)) {
			logger::warn("[PreviewSession] UndoDelete INI removal warning: {}", msg);
		} else {
			BOS::BOSConfigParser::GetSingleton()->LoadAll();
		}

		auto* ref = a_rec.handle.get().get();
		if (!ref && a_rec.refFormID != 0) {
			ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_rec.refFormID);
		}
		if (!ref) {
			return std::format("Removed INI delete rule for {}, but reference is not loaded in cell.", a_rec.refBosSpec);
		}

		ref->Enable(false);
		History::HistoryManager::GetSingleton()->RecordNote(a_rec.refFormID, History::HistoryEventType::UserRollback,
			std::format("Undid delete for {}", a_rec.refBosSpec));
		InspectReference(ref, "UndoDelete");
		return std::format("Restored {} ({})", a_rec.displayName, a_rec.refBosSpec);
	}

	void PreviewSession::RevertSavedBosRule(std::string_view a_section, std::string_view a_lhsSpec, bool a_isDelete)
	{
		const std::string section{ a_section };
		const std::string lhsSpec{ a_lhsSpec };
		Core::QueueMainTask([this, section, lhsSpec, a_isDelete]() {
			std::string msg;
			const auto  before = Override::OverrideGenerator::FindRule(section, lhsSpec);
			if (!Override::OverrideGenerator::RemoveRule(section, lhsSpec, msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Revert failed: " + msg;
				return;
			}

			BOS::BOSConfigParser::GetSingleton()->LoadAll();
			const RE::FormID formID = FormUtils::ResolveFormSpec(lhsSpec);
			bool             updatedLive = false;
			if (!a_isDelete && !FormUtils::IEquals(section, "[Transforms]")) {
				const RE::FormID        shown = before ? FormUtils::ResolveFormSpec(before->TargetSpec()) : 0;
				std::vector<RE::FormID> refs;
				if (FormUtils::IEquals(section, "[References]")) {
					if (RE::TESForm::LookupByID<RE::TESObjectREFR>(formID)) {
						refs.push_back(formID);
					}
				} else if (auto* tes = RE::TES::GetSingleton(); tes && formID != 0 && shown != 0) {
					tes->ForEachReference([&](RE::TESObjectREFR* a_ref) {
						if (a_ref && a_ref->GetBaseObject() && a_ref->GetBaseObject()->GetFormID() == shown && BOS::BOSRuleResolver::PluginBaseOf(a_ref) == formID) {
							refs.push_back(a_ref->GetFormID());
						}
						return RE::BSContainer::ForEachResult::kContinue;
					});
				}
				// Another mod may swap the same object: its rule counts again.
				if (!ShowBasesByRules(refs)) {
					msg += "; another mod picks one of several objects here, a restart shows which";
				}
				updatedLive = !refs.empty();
				PushFormSwapStep(std::format("Removed swap: {}", lhsSpec), section, lhsSpec, std::move(refs), { before, shown }, { std::nullopt, 0, true });
			}

			if (a_isDelete && formID != 0) {
				Core::SaveGuard::UnmarkDeleted(formID);
				Core::SaveGuard::Untrack(formID, Core::SaveGuard::kFormFlagsBits);
				if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(formID); ref) {
					if (ref->GetPosition().z < -25000.0f) {
						if (const auto bm = Runtime::BookmarkManager::GetSingleton()->FindBookmark(lhsSpec); bm && bm->hasObjOrigPos) {
							const RE::NiPoint3 origPos{ bm->objOrigX, bm->objOrigY, bm->objOrigZ };
							const RE::NiPoint3 origRotRad{
								RE::deg_to_rad(bm->objOrigRotX),
								RE::deg_to_rad(bm->objOrigRotY),
								RE::deg_to_rad(bm->objOrigRotZ)
							};
							Runtime::BookmarkManager::MoveRefDirect(ref, ref->GetParentCell(), ref->GetWorldspace(), origPos, origRotRad);
						}
					}
					ref->Enable(false);
					updatedLive = true;
				}
				std::scoped_lock lock(mutex_);
				std::erase_if(deletedStack_, [&](const DeletedRefRecord& d) {
					return d.refFormID == formID || FormUtils::IEquals(d.refBosSpec, lhsSpec);
				});
			}

			std::scoped_lock lock(mutex_);
			statusMessage_ = updatedLive ?
								 std::format("{} (applied live)", msg) :
								 std::format("{} (INI updated; takes full effect on cell/game reload)", msg);
		});
	}

	void PreviewSession::RevertSavedMeshRule(RE::FormID a_formID, bool a_byReference)
	{
		Core::QueueMainTask([this, a_formID, a_byReference]() {
			auto* eng = Runtime::ModelSwapEngine::GetSingleton();
			const auto before = FindModelRule(a_formID, a_byReference);
			if (!eng->RemovePersistentOverride(a_formID, a_byReference)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Mesh rule already removed.";
				return;
			}

			std::string msg;
			if (!eng->WritePatchFile(msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Save failed: " + msg;
				logger::error("[PreviewSession] {}", statusMessage_);
				return;
			}

			// Its model copy stays for Undo. From the next start "Clean up files" offers to delete it.
			PushModelStep(std::format("Removed model: {}", before ? before->spec : std::string{}), a_formID, a_byReference, a_byReference ? a_formID : 0, before, std::nullopt);

			const std::size_t refreshed = RefreshModelCopies(a_formID, a_byReference);

			std::scoped_lock lock(mutex_);
			if (active_ && ((a_byReference && report_.refFormID == a_formID) ||
							   (!a_byReference && report_.currentBaseID == a_formID))) {
				RebuildMeshChainForCurrentFormLocked();
			}
			statusMessage_ = std::format("Reverted mesh override (refreshed {} loaded ref(s))", refreshed);
		});
	}

	// ---------------------------------------------------------------------
	// Module 3: Material & SubMesh Parts
	// ---------------------------------------------------------------------

	// ---------------------------------------------------------------------
	// Module 5: Positional 3D Sounds
	// ---------------------------------------------------------------------

	void PreviewSession::PreviewTransform(const Runtime::TransformRule& a_cfg, bool a_isLiveDrag)
	{
		Runtime::TransformRule norm = a_cfg;
		RE::ObjectRefHandle    handle;
		RE::FormID             refID = 0;
		std::optional<std::string> placedId;  // placed in build mode: a finished move goes to its build set
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			if (!a_isLiveDrag) {
				placedId = Building::PlacementStore::GetSingleton()->FindByRef(report_.refFormID);
			}
			norm.refSpec = Runtime::NormalizeSpecKey(report_.refBosSpec);
			norm.refFormID = report_.refFormID;
			norm.displayName = report_.objectDisplayName;
			norm.enabled = a_cfg.enabled;
			handle = refHandle_;
			refID = report_.refFormID;
			if (a_isLiveDrag && !transInLiveDrag_) {
				transInLiveDrag_ = true;
				transDragStart_ = activeTransform_;
			}
			if (!a_isLiveDrag) {
				const auto before = transInLiveDrag_ ? transDragStart_ : activeTransform_;
				transInLiveDrag_ = false;
				const auto same = [](const Runtime::TransformRule& a, const Runtime::TransformRule& b) {
					return a.posX == b.posX && a.posY == b.posY && a.posZ == b.posZ && a.rotX == b.rotX && a.rotY == b.rotY &&
					       a.rotZ == b.rotZ && a.scale == b.scale && a.staticLock == b.staticLock &&
					       a.disableCollision == b.disableCollision && a.enabled == b.enabled && a.hasTransform == b.hasTransform;
				};
				if (!placedId && before.refFormID == refID && !same(before, norm)) {
					History::EditStep step;
					step.label = std::format("Moved: {}", norm.displayName);
					step.mergeKey = std::format("move:{:08X}", refID);
					step.undo = [this, refID, before]() { return ApplyTransformPreviewState(refID, before); };
					step.redo = [this, refID, norm]() { return ApplyTransformPreviewState(refID, norm); };
					History::EditHistory::GetSingleton()->Push(std::move(step));
				}
			}
			activeTransform_ = norm;
			transActive_ = norm.enabled && norm.HasAnyEffect();
			transDirty_ = true;
			hasSavedTransForTarget_ = Runtime::TransformOverrideEngine::GetSingleton()->FindPersistentRecord(norm.refSpec).has_value();
		}
		if (placedId) {
			// The build set records the move (unsaved build edits, with its own undo step).
			Core::QueueMainTask([this, handle, refID, norm, id = *placedId]() {
				const bool ok = norm.hasTransform && Building::PlacementStore::GetSingleton()->SetTransform(id, { norm.posX, norm.posY, norm.posZ },
					{ norm.rotX, norm.rotY, norm.rotZ }, norm.scale);
				Runtime::TransformOverrideEngine::GetSingleton()->ClearPreviewRule(refID);
				std::scoped_lock lock(mutex_);
				if (active_ && report_.refFormID == refID) {
					transDirty_ = !ok;
					UpdateTargetWorldPosLocked(handle.get().get());
				}
			});
			return;
		}
		Core::QueueMainTask([this, handle, refID, norm, a_isLiveDrag]() {
			auto* eng = Runtime::TransformOverrideEngine::GetSingleton();
			eng->SetPreviewRule(refID, norm);
			eng->ApplyToHandle(handle, a_isLiveDrag);
			std::scoped_lock lock(mutex_);
			if (active_ && report_.refFormID == refID) {
				UpdateTargetWorldPosLocked(handle.get().get());
			}
		});
	}

	void PreviewSession::SaveActiveTransform()
	{
		Runtime::TransformRule rec;
		RE::FormID             refID = 0;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			rec = activeTransform_;
			rec.refSpec = Runtime::NormalizeSpecKey(report_.refBosSpec);
			rec.refFormID = report_.refFormID;
			rec.displayName = report_.objectDisplayName;
			rec.enabled = true;
			refID = report_.refFormID;
		}
		// Placed in build mode: its position lives in Placements.json, not in a transform rule.
		if (const auto placedId = Building::PlacementStore::GetSingleton()->FindByRef(refID); placedId) {
			Core::QueueMainTask([this, rec, refID, id = *placedId]() {
				const RE::NiPoint3 pos{ rec.posX, rec.posY, rec.posZ };
				const RE::NiPoint3 rot{ rec.rotX, rec.rotY, rec.rotZ };
				const bool         ok = rec.hasTransform && Building::PlacementStore::GetSingleton()->SetTransform(id, pos, rot, rec.scale);
				Runtime::TransformOverrideEngine::GetSingleton()->ClearPreviewRule(refID);
				std::scoped_lock lock(mutex_);
				if (active_ && report_.refFormID == refID) {
					transDirty_ = false;
					statusMessage_ = ok ? std::format("Saved position: {}", rec.displayName) : "Nothing to save.";
				}
			});
			return;
		}
		if (rec.refSpec.empty()) {
			std::scoped_lock lock(mutex_);
			statusMessage_ = "Save failed: dynamic (0xFF...) reference cannot be persisted.";
			return;
		}
		Core::QueueMainTask([this, rec, refID]() {
			auto*       eng = Runtime::TransformOverrideEngine::GetSingleton();
			std::string msg;
			auto        before = eng->FindPersistentRecord(rec.refSpec);
			if (!eng->SaveRecord(rec, msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Save failed: " + msg;
				logger::error("[PreviewSession] {}", statusMessage_);
				return;
			}
			PushTransformSaveStep(std::format("Saved position: {}", rec.displayName), rec.refSpec, refID,
				std::move(before), eng->FindPersistentRecord(rec.refSpec));
			Runtime::BookmarkManager::GetSingleton()->RecordCurrentPlayerLocation(rec.refSpec, rec.displayName);
			eng->ClearPreviewRule(refID);
			if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(refID); ref) {
				eng->ApplyToRef(ref);
			}
			std::scoped_lock lock(mutex_);
			if (active_ && report_.refFormID == refID) {
				activeTransform_ = rec;
				transActive_ = rec.HasAnyEffect();
				transDirty_ = false;
				hasSavedTransForTarget_ = rec.HasAnyEffect();
				statusMessage_ = msg;
			}
		});
	}

	void PreviewSession::RevertActiveTransform()
	{
		RE::ObjectRefHandle handle;
		RE::FormID          refID = 0;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			handle = refHandle_;
			refID = report_.refFormID;
		}
		Core::QueueMainTask([this, handle, refID]() {
			auto* eng = Runtime::TransformOverrideEngine::GetSingleton();
			eng->ClearPreviewRule(refID);
			auto* ref = handle.get().get();
			if (ref) {
				eng->ApplyToRef(ref, false);
			}
			std::scoped_lock lock(mutex_);
			if (active_ && report_.refFormID == refID) {
				transDirty_ = false;
				if (const auto eff = ref ? eng->FindEffectiveRecord(ref) : std::nullopt; eff) {
					activeTransform_ = *eff;
					transActive_ = eff->enabled && eff->HasAnyEffect();
					hasSavedTransForTarget_ = true;
				} else if (ref) {
					activeTransform_ = Runtime::TransformOverrideEngine::CaptureFromRef(ref);
					transActive_ = false;
					hasSavedTransForTarget_ = false;
				}
				UpdateTargetWorldPosLocked(ref);
				statusMessage_ = "Reverted unsaved transform changes";
			}
		});
	}

	void PreviewSession::RemoveActiveTransform()
	{
		std::string refSpec;
		RE::FormID  refID = 0;
		bool        hasSaved = false;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			refSpec = report_.refBosSpec;
			refID = report_.refFormID;
			hasSaved = Runtime::TransformOverrideEngine::GetSingleton()->FindPersistentRecord(refSpec).has_value();
		}
		if (!hasSaved) {
			RevertActiveTransform();
			return;
		}
		Core::QueueMainTask([refID]() {
			Runtime::TransformOverrideEngine::GetSingleton()->ClearPreviewRule(refID);
		});
		RevertSavedTransformRule(refSpec);
		std::scoped_lock lock(mutex_);
		if (active_ && report_.refFormID == refID) {
			transDirty_ = false;
		}
	}

	void PreviewSession::SnapActiveToGround()
	{
		RE::ObjectRefHandle    handle;
		RE::FormID             refID = 0;
		Runtime::TransformRule cur;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			handle = refHandle_;
			refID = report_.refFormID;
			cur = activeTransform_;
		}
		Core::QueueMainTask([this, handle, refID, cur]() mutable {
			auto* ref = handle.get().get();
			if (!ref) {
				return;
			}
			if (!Runtime::TransformOverrideEngine::SnapToGround(ref, cur)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Snap to ground found no surface below object.";
				return;
			}
			auto* eng = Runtime::TransformOverrideEngine::GetSingleton();
			eng->SetPreviewRule(refID, cur);
			eng->ApplyToHandle(handle);
			std::scoped_lock lock(mutex_);
			if (active_ && report_.refFormID == refID) {
				activeTransform_ = cur;
				transActive_ = true;
				transDirty_ = true;
				UpdateTargetWorldPosLocked(ref);
				statusMessage_ = std::format("Snapped Z to {:.2f} (click Save to keep)", cur.posZ);
			}
		});
	}

	void PreviewSession::PushTransformSaveStep(std::string a_label, const std::string& a_spec, RE::FormID a_refID,
		std::optional<Runtime::TransformRule> a_before, std::optional<Runtime::TransformRule> a_after)
	{
		History::EditStep step;
		step.label = std::move(a_label);
		step.undo = [this, a_spec, a_refID, a_before]() { return ApplyTransformSavedState(a_spec, a_refID, a_before); };
		step.redo = [this, a_spec, a_refID, a_after]() { return ApplyTransformSavedState(a_spec, a_refID, a_after); };
		History::EditHistory::GetSingleton()->Push(std::move(step));
	}

	// Main thread: make the saved transform rule of a_spec equal a_state (nullopt = no rule), drop any preview.
	std::string PreviewSession::ApplyTransformSavedState(const std::string& a_spec, RE::FormID a_refID,
		const std::optional<Runtime::TransformRule>& a_state)
	{
		auto*       eng = Runtime::TransformOverrideEngine::GetSingleton();
		std::string msg;
		eng->ClearPreviewRule(a_refID);
		if (a_state) {
			if (!eng->SaveRecord(*a_state, msg)) {
				return "Undo failed: " + msg;
			}
		} else if (eng->FindPersistentRecord(a_spec)) {
			if (!eng->RemoveRecord(a_spec, msg)) {
				return "Undo failed: " + msg;
			}
		}
		auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refID);
		if (ref) {
			eng->ApplyToRef(ref, false);
		}
		std::scoped_lock lock(mutex_);
		if (active_ && report_.refFormID == a_refID) {
			if (a_state) {
				activeTransform_ = *a_state;
			} else if (ref) {
				activeTransform_ = Runtime::TransformOverrideEngine::CaptureFromRef(ref);
			}
			transActive_ = a_state && a_state->HasAnyEffect();
			transDirty_ = false;
			transInLiveDrag_ = false;
			hasSavedTransForTarget_ = a_state.has_value();
			UpdateTargetWorldPosLocked(ref);
		}
		return msg;
	}

	// Main thread: put an unsaved (preview) transform back on the object, as one gizmo move undone.
	std::string PreviewSession::ApplyTransformPreviewState(RE::FormID a_refID, const Runtime::TransformRule& a_rule)
	{
		auto*      eng = Runtime::TransformOverrideEngine::GetSingleton();
		auto*      ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refID);
		const auto saved = eng->FindPersistentRecord(a_rule.refSpec);
		// Back at the saved (or untouched) state: no preview needed, the tab is clean again.
		const bool atSaved = saved ? (saved->posX == a_rule.posX && saved->posY == a_rule.posY && saved->posZ == a_rule.posZ &&
										 saved->rotX == a_rule.rotX && saved->rotY == a_rule.rotY && saved->rotZ == a_rule.rotZ &&
										 saved->scale == a_rule.scale && saved->staticLock == a_rule.staticLock &&
										 saved->disableCollision == a_rule.disableCollision) :
		                             !a_rule.HasAnyEffect();
		if (atSaved) {
			eng->ClearPreviewRule(a_refID);
		} else {
			eng->SetPreviewRule(a_refID, a_rule);
		}
		if (ref) {
			eng->ApplyToRef(ref, false);
		}
		std::scoped_lock lock(mutex_);
		if (active_ && report_.refFormID == a_refID) {
			activeTransform_ = (atSaved && ref && !saved) ? Runtime::TransformOverrideEngine::CaptureFromRef(ref) : a_rule;
			transActive_ = a_rule.enabled && a_rule.HasAnyEffect();
			transDirty_ = !atSaved;
			transInLiveDrag_ = false;
			hasSavedTransForTarget_ = saved.has_value();
			UpdateTargetWorldPosLocked(ref);
		}
		return {};
	}

	void PreviewSession::PushFormSwapStep(std::string a_label, const std::string& a_section, const std::string& a_lhsSpec, std::vector<RE::FormID> a_refs,
		FormSwapState a_before, FormSwapState a_after)
	{
		History::EditStep step;
		step.label = std::move(a_label);
		step.undo = [this, a_section, a_lhsSpec, a_refs, a_before]() { return ApplyFormSwapState(a_section, a_lhsSpec, a_refs, a_before); };
		step.redo = [this, a_section, a_lhsSpec, a_refs, a_after]() { return ApplyFormSwapState(a_section, a_lhsSpec, a_refs, a_after); };
		History::EditHistory::GetSingleton()->Push(std::move(step));
	}

	// Main thread: put a swap rule and the base object of its copies back to a_state.
	std::string PreviewSession::ApplyFormSwapState(const std::string& a_section, const std::string& a_lhsSpec, const std::vector<RE::FormID>& a_refs, const FormSwapState& a_state)
	{
		std::string msg;
		if (!Override::OverrideGenerator::PutRule(a_section, a_lhsSpec, a_state.rule, msg)) {
			return "Undo failed: " + msg;
		}
		BOS::BOSConfigParser::GetSingleton()->LoadAll();
		if (a_state.byRules) {
			ShowBasesByRules(a_refs);
		} else if (a_state.baseID != 0) {
			for (const auto id : a_refs) {
				ShowSavedBase(id, a_state.baseID);
			}
		}
		if (!FormUtils::IEquals(a_section, "[References]")) {
			Core::QueueMainTask([this, base = FormUtils::ResolveFormSpec(a_lhsSpec)]() { ShowSwaps({ base }); });  // the other copies
		}
		return {};
	}

	// Main thread: every copy shows what the rules in the files give it. false: for one of them it is a guess.
	bool PreviewSession::ShowBasesByRules(const std::vector<RE::FormID>& a_refs)
	{
		bool sure = true;
		for (const auto id : a_refs) {
			if (const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id)) {
				const auto now = BOS::BOSRuleResolver::GetSingleton()->Predict(ref);
				logger::info("[PreviewSession] {}: the rules left give {} ({}{}).", FormUtils::FormatHexFormID(id), FormUtils::FormatHexFormID(now.baseID),
					now.rule ? std::format("{}:{}", now.rule->sourceIni, now.rule->lineNumber) : "no rule", now.sure ? "" : ", by chance");
				sure &= now.sure;
				if (now.baseID != 0) {
					ShowSavedBase(id, now.baseID);
				}
			}
		}
		return sure;
	}

	void PreviewSession::ShowSwaps(const std::unordered_set<RE::FormID>& a_forms)
	{
		BOS::BOSConfigParser::GetSingleton()->LoadAll();
		std::vector<RE::FormID> refs;
		if (auto* tes = RE::TES::GetSingleton(); tes) {
			tes->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				if (a_ref && a_ref->GetBaseObject() && (a_forms.contains(a_ref->GetFormID()) || a_forms.contains(BOS::BOSRuleResolver::PluginBaseOf(a_ref)))) {
					const auto now = BOS::BOSRuleResolver::GetSingleton()->Predict(a_ref);
					if (now.baseID != 0 && now.baseID != a_ref->GetBaseObject()->GetFormID()) {
						refs.push_back(a_ref->GetFormID());
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}
		ShowBasesByRules(refs);
	}

	// Main thread: the copy shows a_baseID, which is its saved state now.
	void PreviewSession::ShowSavedBase(RE::FormID a_refID, RE::FormID a_baseID)
	{
		auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refID);
		if (!ref) {
			return;
		}
		bool open = false;
		{
			std::scoped_lock lock(mutex_);
			open = active_ && report_.refFormID == a_refID;
			if (open) {
				sessionStartBaseID_ = a_baseID;  // nothing to confirm
			}
		}
		if (open) {
			ApplyBaseFormWithTracking(a_baseID, History::HistoryEventType::UserUndo, "");
		} else {
			Runtime::BaseFormManager::ApplyBaseFormAsync(ref->GetHandle(), a_baseID);
		}
	}

	void PreviewSession::PushModelStep(std::string a_label, RE::FormID a_formID, bool a_byReference, RE::FormID a_refID,
		std::optional<Runtime::MeshOverrideRecord> a_before, std::optional<Runtime::MeshOverrideRecord> a_after)
	{
		History::EditStep step;
		step.label = std::move(a_label);
		step.undo = [this, a_formID, a_byReference, a_refID, a_before]() { return ApplyModelState(a_formID, a_byReference, a_refID, a_before); };
		step.redo = [this, a_formID, a_byReference, a_refID, a_after]() { return ApplyModelState(a_formID, a_byReference, a_refID, a_after); };
		for (const auto* r : { &a_before, &a_after }) {
			if (*r) {
				step.models.push_back(FormUtils::ToLower(Assets::MeshVariantResolver::NormalizeModelPath((*r)->targetModel)));
			}
		}
		History::EditHistory::GetSingleton()->Push(std::move(step));
	}

	// Main thread: make the saved model rule equal a_state (nullopt = no rule). The model copy stays on disk for a redo.
	std::string PreviewSession::ApplyModelState(RE::FormID a_formID, bool a_byReference, RE::FormID a_refID, const std::optional<Runtime::MeshOverrideRecord>& a_state)
	{
		auto*      eng = Runtime::ModelSwapEngine::GetSingleton();
		const auto put = [&](const std::optional<Runtime::MeshOverrideRecord>& a_rule) {
			if (a_rule) {
				eng->SavePersistentOverride(*a_rule);
			} else {
				eng->RemovePersistentOverride(a_formID, a_byReference);
			}
		};
		const auto  now = FindModelRule(a_formID, a_byReference);
		std::string msg;
		put(a_state);
		if (!eng->WritePatchFile(msg)) {
			put(now);
			return "Undo failed: " + msg;
		}
		eng->ClearPreviewOverride(a_refID);
		RefreshModelCopies(a_formID, a_byReference);

		std::scoped_lock lock(mutex_);
		if (active_ && (report_.refFormID == a_refID || (!meshDirty_ && !a_byReference && report_.currentBaseID == a_formID))) {
			meshDirty_ = false;
			lastSwapFailed_ = false;
			RebuildMeshChainForCurrentFormLocked();
		}
		return {};
	}

	void PreviewSession::UndoEdit()
	{
		RunEditStep(true);
	}

	void PreviewSession::RedoEdit()
	{
		RunEditStep(false);
	}

	void PreviewSession::RunEditStep(bool a_undo)
	{
		auto* eh = History::EditHistory::GetSingleton();
		auto  step = a_undo ? eh->PopUndo() : eh->PopRedo();
		if (!step) {
			std::scoped_lock lock(mutex_);
			statusMessage_ = a_undo ? "Nothing to undo." : "Nothing to redo.";
			return;
		}
		Core::QueueMainTask([this, a_undo, step = std::move(*step)]() mutable {
			std::string msg;
			{
				History::EditHistory::ReplayScope replay;
				try {
					msg = a_undo ? step.undo() : step.redo();
				} catch (const std::exception& e) {
					msg = std::format("Undo failed: {}", e.what());
				}
			}
			const bool  failed = msg.starts_with("Undo failed");
			const auto  label = step.label;
			auto*       eh = History::EditHistory::GetSingleton();
			if (failed) {
				// Put it back where it was so the journal stays consistent.
				if (a_undo) {
					eh->PushUndoKeepRedo(std::move(step));
				} else {
					eh->PushRedo(std::move(step));
				}
			} else if (a_undo) {
				eh->PushRedo(std::move(step));
			} else {
				eh->PushUndoKeepRedo(std::move(step));
			}
			logger::info("[EditHistory] {} '{}'{}", a_undo ? "Undo" : "Redo", label, failed ? " FAILED: " + msg : std::string{});
			std::scoped_lock lock(mutex_);
			statusMessage_ = failed ? msg : std::format("{}: {}", a_undo ? "Undone" : "Redone", label);
		});
	}

	void PreviewSession::RevertSavedTransformRule(std::string_view a_refSpec, bool a_undoStep)
	{
		const std::string spec{ a_refSpec };
		Core::QueueMainTask([this, spec, a_undoStep]() {
			auto*       eng = Runtime::TransformOverrideEngine::GetSingleton();
			std::string msg;
			auto        before = eng->FindPersistentRecord(spec);
			if (!eng->RemoveRecord(spec, msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = msg;
				return;
			}
			if (before && a_undoStep) {
				PushTransformSaveStep(std::format("Removed position: {}", before->displayName), Runtime::NormalizeSpecKey(spec),
					before->refFormID != 0 ? before->refFormID : FormUtils::ResolveFormSpec(spec), before, std::nullopt);
			}
			std::scoped_lock lock(mutex_);
			if (active_ && Runtime::NormalizeSpecKey(report_.refBosSpec) == Runtime::NormalizeSpecKey(spec)) {
				if (auto* ref = refHandle_.get().get(); ref) {
					activeTransform_ = Runtime::TransformOverrideEngine::CaptureFromRef(ref);
					transActive_ = false;
					hasSavedTransForTarget_ = false;
					UpdateTargetWorldPosLocked(ref);
				}
			}
			statusMessage_ = msg;
		});
	}

	void PreviewSession::ShowVfxAudition(std::string_view a_nifPath)
	{
		RE::ObjectRefHandle handle;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			handle = refHandle_;
		}
		const std::string path{ a_nifPath };
		Core::QueueMainTask([this, handle, path]() {
			auto* ref = handle.get().get();
			if (!ref) {
				return;
			}
			auto*      engine = Runtime::VfxAttachEngine::GetSingleton();
			const auto norm = Runtime::NormalizeModelKey(path);
			const bool togglingOff = engine->GetAuditionNifPath() == norm;
			if (!engine->ShowAudition(ref, path) && !togglingOff && engine->HasLoadFailed(norm)) {
				// Otherwise the click looks like it did nothing: the plugin points at a file the build does not have.
				std::scoped_lock lock(mutex_);
				statusMessage_ = std::format("Effect file not found: meshes\\{}", norm);
			}
		});
	}

	void PreviewSession::ShowShaderAudition(RE::FormID a_shaderID)
	{
		RE::ObjectRefHandle handle;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			handle = refHandle_;
		}
		Core::QueueMainTask([handle, a_shaderID]() {
			if (auto* ref = handle.get().get(); ref) {
				Runtime::EffectShaderEngine::GetSingleton()->ShowAudition(ref, a_shaderID);
			}
		});
	}

	void PreviewSession::ShowLightAudition(std::string_view a_presetName, const Runtime::EnbEmitter& a_emitter)
	{
		RE::ObjectRefHandle handle;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			handle = refHandle_;
		}
		const std::string label{ a_presetName };
		Core::QueueMainTask([handle, label, a_emitter]() {
			if (auto* ref = handle.get().get(); ref) {
				Runtime::EnbLightEngine::GetSingleton()->ShowAuditionEmitter(ref, label, a_emitter);
			}
		});
	}

	void PreviewSession::StopAllAuditions()
	{
		Core::QueueMainTask([]() {
			Runtime::SoundAttachEngine::GetSingleton()->StopTestSound();
			Runtime::VfxAttachEngine::GetSingleton()->StopAudition();
			Runtime::EffectShaderEngine::GetSingleton()->StopAudition();
			Runtime::EnbLightEngine::GetSingleton()->StopAudition();
		});
	}

	void PreviewSession::SaveAllDirty()
	{
		StopAllAuditions();
		bool f = false, m = false, t = false, l = false, v = false, mat = false, sh = false, snd = false;
		std::string name, spec;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			name = report_.objectDisplayName;
			spec = report_.refBosSpec;
			f = isDirty_;
			m = meshDirty_;
			t = transDirty_;
			l = lightDirty_;
			v = vfxDirty_;
			mat = matDirty_;
			sh = shaderDirty_;
			snd = soundDirty_;
		}
		logger::info("[PreviewSession] Save requested for '{}' ({}):{}{}{}{}{}{}{}.", name, spec,
			f ? " base swap" : "", m ? " mesh" : "", t ? " position" : "", l ? " light" : "", v ? " vfx" : "", mat ? " material" : "",
			sh ? " shader" : "", snd ? " sound" : "");
		if (f || m) ConfirmAndSave();
		if (t) SaveActiveTransform();
		if (l) SaveActiveLight();
		if (v) SaveActiveVfx();
		if (mat) SaveActiveMaterial();
		if (sh) SaveActiveShaders();
		if (snd) SaveActiveSounds();
	}

	void PreviewSession::RevertAllDirty()
	{
		StopAllAuditions();
		bool f = false, m = false, t = false, l = false, v = false, mat = false, sh = false, snd = false;
		std::string name, spec;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			name = report_.objectDisplayName;
			spec = report_.refBosSpec;
			f = isDirty_;
			m = meshDirty_;
			t = transDirty_;
			l = lightDirty_;
			v = vfxDirty_;
			mat = matDirty_;
			sh = shaderDirty_;
			snd = soundDirty_;
		}
		if (f || m) RevertPreview();
		if (t) RevertActiveTransform();
		if (l) RevertActiveLight();
		if (v) RevertActiveVfx();
		if (mat) RevertActiveMaterial();
		if (sh) RevertActiveShaders();
		if (snd) RevertActiveSounds();
		std::scoped_lock lock(mutex_);
		if (active_) {
			statusMessage_ = "Reverted all unsaved changes";
		}
	}

	std::vector<Assets::MeshVariantResolver::Orphan> PreviewSession::UnusedMeshes()
	{
		std::unordered_set<std::string> keep;
		for (const auto& r : Runtime::ModelSwapEngine::GetSingleton()->GetPersistentRecords()) {
			keep.insert(FormUtils::ToLower(Assets::MeshVariantResolver::NormalizeModelPath(r.targetModel)));
		}
		return Assets::MeshVariantResolver::FindOrphans(keep);
	}

	void PreviewSession::CleanupUnusedPermanentMeshes()
	{
		std::unordered_set<std::string> keep;
		for (const auto& r : Runtime::ModelSwapEngine::GetSingleton()->GetPersistentRecords()) {
			keep.insert(FormUtils::ToLower(Assets::MeshVariantResolver::NormalizeModelPath(r.targetModel)));
		}
		std::uintmax_t    freed = 0;
		const std::size_t removed = Assets::MeshVariantResolver::CleanupOrphanedPermanentFiles(keep, &freed);
		std::scoped_lock  lock(mutex_);
		statusMessage_ = removed > 0 ?
							 std::format("Unused model files deleted: {} ({:.0f} KB)", removed, static_cast<double>(freed) / 1024.0) :
							 "No unused model files.";
	}

	void PreviewSession::TeleportToRule(std::string_view a_key)
	{
		const std::string key{ a_key };
		Core::QueueMainTask([this, key]() {
			StopAllAuditions();
			bool        crossCell = false;
			std::string msg;
			if (!Runtime::BookmarkManager::GetSingleton()->TeleportPlayerToKey(key, crossCell, msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = msg;
				return;
			}
			if (crossCell) {
				CancelAndClose();
				RE::SendHUDMessage::ShowHUDMessage(std::format("[Krypton] {}", msg).c_str());
				return;
			}
			if (const auto formID = FormUtils::ResolveFormSpec(key); formID != 0) {
				if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(formID);
					ref && !ref->IsDeleted() && !ref->IsDisabled() && ref->Get3D()) {
					InspectReference(ref, "Teleport");
				}
			}
			std::scoped_lock lock(mutex_);
			statusMessage_ = msg;
		});
	}

	void PreviewSession::TeleportBack()
	{
		Core::QueueMainTask([this]() {
			StopAllAuditions();
			bool        crossCell = false;
			std::string msg;
			if (!Runtime::BookmarkManager::GetSingleton()->TeleportPlayerBack(crossCell, msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = msg;
				return;
			}
			if (crossCell) {
				CancelAndClose();
				RE::SendHUDMessage::ShowHUDMessage(std::format("[Krypton] {}", msg).c_str());
				return;
			}
			std::scoped_lock lock(mutex_);
			statusMessage_ = msg;
		});
	}

	void PreviewSession::InspectByRefSpec(std::string_view a_refSpec)
	{
		const std::string spec{ a_refSpec };
		Core::QueueMainTask([this, spec]() {
			const auto formID = FormUtils::ResolveFormSpec(spec);
			auto*      ref = formID != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(formID) : nullptr;
			// Sound markers, triggers and lights have no model: a loaded cell is enough for them.
			const auto* cell = ref ? ref->GetParentCell() : nullptr;
			if (!ref || ref->IsDeleted() || ref->IsDisabled() || (!ref->Get3D() && !(cell && cell->IsAttached()))) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = std::format("Reference '{}' is not loaded nearby (use TP to travel there).", spec);
				return;
			}
			InspectReference(ref, "ChangesList");
		});
	}

	void PreviewSession::RestoreBackup(const std::filesystem::path& a_backupPath, std::string_view a_prefix)
	{
		const std::string prefix{ a_prefix };
		Core::QueueMainTask([this, a_backupPath, prefix]() {
			std::string msg;
			if (!Runtime::RestoreBackupFile(a_backupPath, prefix, msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Restore failed: " + msg;
				return;
			}

			if (FormUtils::IEquals(prefix, "zz_Krypton_SWAP")) {
				BOS::BOSConfigParser::GetSingleton()->LoadAll();
				msg += " (reloaded INIs; cell/save reload for BOS transforms)";
			} else if (FormUtils::IEquals(prefix, "Krypton_Meshes")) {
				auto* eng = Runtime::ModelSwapEngine::GetSingleton();
				const auto oldRecords = eng->GetPersistentRecords();
				eng->LoadPatchFile();
				const auto newRecords = eng->GetPersistentRecords();

				std::unordered_set<std::string> keep;
				std::unordered_set<RE::FormID>  refIds;
				std::unordered_set<RE::FormID>  baseIds;
				auto                            collectIds = [&](const std::vector<Runtime::MeshOverrideRecord>& a_list) {
					for (const auto& r : a_list) {
						if (r.byReference && r.formID != 0) {
							refIds.insert(r.formID);
						} else if (!r.byReference && r.formID != 0) {
							baseIds.insert(r.formID);
						}
					}
				};
				collectIds(oldRecords);
				collectIds(newRecords);
				for (const auto& r : newRecords) {
					keep.insert(FormUtils::ToLower(Assets::MeshVariantResolver::NormalizeModelPath(r.targetModel)));
				}
				std::unordered_set<std::string> before;
				for (const auto& r : oldRecords) {
					before.insert(FormUtils::ToLower(Assets::MeshVariantResolver::NormalizeModelPath(r.targetModel)));
				}
				Assets::MeshVariantResolver::CleanupOrphanedPermanentFiles(keep, nullptr, &before);

				if (auto* tes = RE::TES::GetSingleton(); tes && (!refIds.empty() || !baseIds.empty())) {
					tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
						if (a_ref && a_ref->Get3D()) {
							const auto base = a_ref->GetBaseObject();
							if (refIds.contains(a_ref->GetFormID()) || (base && baseIds.contains(base->GetFormID()))) {
								std::string rmsg;
								Runtime::ModelSwapEngine::Refresh3D(a_ref, rmsg);
							}
						}
						return RE::BSContainer::ForEachResult::kContinue;
					});
				}
			} else if (FormUtils::IEquals(prefix, "Krypton_Lights")) {
				auto* le = Runtime::EnbLightEngine::GetSingleton();
				le->ClearAllPreviews();
				le->LoadConfig();
				le->RefreshAllLoaded();
			} else if (FormUtils::IEquals(prefix, "Krypton_Vfx")) {
				auto* ve = Runtime::VfxAttachEngine::GetSingleton();
				ve->ClearAllPreviews();
				ve->LoadConfig();
				ve->RefreshAllLoaded();
			} else if (FormUtils::IEquals(prefix, "Krypton_Materials")) {
				auto* me = Runtime::MaterialOverrideEngine::GetSingleton();
				me->ClearAllPreviews();
				me->LoadConfig();
				me->RefreshAllLoaded();
			} else if (FormUtils::IEquals(prefix, "Krypton_Shaders")) {
				auto* se = Runtime::EffectShaderEngine::GetSingleton();
				se->ClearAllPreviews();
				se->LoadConfig();
				se->RefreshAllLoaded();
			} else if (FormUtils::IEquals(prefix, "Krypton_Sounds")) {
				auto* sn = Runtime::SoundAttachEngine::GetSingleton();
				sn->ClearAllPreviews();
				sn->LoadConfig();
				sn->RefreshAllLoaded();
			} else if (FormUtils::IEquals(prefix, "Krypton_Transforms")) {
				auto* te = Runtime::TransformOverrideEngine::GetSingleton();
				te->ClearAllPreviews();
				te->LoadConfig();
				te->RefreshAllLoaded();
			} else if (FormUtils::IEquals(prefix, "Krypton_Items")) {
				Items::ItemForge::GetSingleton()->Reload();
			} else if (FormUtils::IEquals(prefix, "Krypton_Library")) {
				Assets::EffectLibrary::GetSingleton()->Load();
			} else if (FormUtils::IEquals(prefix, "Krypton_Bookmarks")) {
				Runtime::BookmarkManager::GetSingleton()->LoadConfig();
			}

			RE::ObjectRefHandle curHandle;
			bool                wasActive = false;
			{
				std::scoped_lock lock(mutex_);
				wasActive = active_;
				curHandle = refHandle_;
			}
			if (wasActive) {
				if (auto* curRef = curHandle.get().get(); curRef) {
					InspectReference(curRef, "BackupRestore");
				}
			}
			std::scoped_lock lock(mutex_);
			statusMessage_ = msg;
		});
	}

	void PreviewSession::PruneOldBackups()
	{
		const std::size_t removed = Runtime::PruneAllBackups(15);
		std::scoped_lock  lock(mutex_);
		statusMessage_ = removed > 0 ?
							 std::format("Pruned {} old backup file(s) (kept newest 15 per file).", removed) :
							 "Backups already within retention limit (<= 15 per file).";
	}

	void PreviewSession::SetOverrideMode(Override::OverrideMode a_mode)
	{
		std::scoped_lock lock(mutex_);
		overrideMode_ = a_mode;
	}

	void PreviewSession::SetCustomConditions(std::string_view a_conds)
	{
		std::scoped_lock lock(mutex_);
		customConditions_ = std::string(a_conds);
	}

	void PreviewSession::ReloadBosInis()
	{
		BOS::BOSConfigParser::GetSingleton()->LoadAll();
		std::scoped_lock lock(mutex_);
		statusMessage_ = std::format("Reloaded {} BOS INI files ({} rules)",
			BOS::BOSConfigParser::GetSingleton()->GetIniCount(),
			BOS::BOSConfigParser::GetSingleton()->GetRuleCount());
	}

	void PreviewSession::ReloadModIndex()
	{
		MO2::ModIndex::GetSingleton()->Initialize();
		const auto* index = MO2::ModIndex::GetSingleton();
		const auto* bsa = Assets::BsaIndex::GetSingleton();
		std::scoped_lock lock(mutex_);
		statusMessage_ = index->IsReady() ?
							 std::format("MO2 [{}]: {} mods ({} enabled) | BSA: {} archives ({} NIFs) | '{}'",
								 MO2::SourceToString(index->GetSource()),
								 index->GetModCount(), index->GetEnabledModCount(),
								 bsa->GetArchiveCount(), bsa->GetIndexedNifCount(),
								 index->GetProfileName()) :
							 "Error: MO2 build layout not found (see Krypton.log)";
	}

	void PreviewSession::OnGameRevertOrLoad()
	{
		{
			std::scoped_lock lock(mutex_);
			active_ = false;
			isDirty_ = false;
			meshDirty_ = false;
			lastSwapFailed_ = false;
			refHandle_ = {};
			report_ = {};
			deletedStack_.clear();
			statusMessage_.clear();
			meshStatus_.clear();
			meshVariants_.clear();
			unified_.clear();
			unifiedIndex_ = 0;
			meshIndex_ = 0;
			activeAxis_ = UnifiedVariant::Kind::Form;
			rayHits_.clear();
			rayHitIndex_ = 0;
			hasTargetWorldPos_ = false;
			targetWorldPos_ = {};
			targetWorldRadius_ = 0.0f;
		}
		Runtime::ModelSwapEngine::GetSingleton()->ClearAllPreviews();
		Runtime::EnbLightEngine::GetSingleton()->ClearAllPreviews();
		Runtime::EnbLightEngine::GetSingleton()->ClearTrackedRefs();
		Runtime::VfxAttachEngine::GetSingleton()->ClearAllPreviews();
		Runtime::VfxAttachEngine::GetSingleton()->ClearTrackedRefs();
		Runtime::MaterialOverrideEngine::GetSingleton()->ClearAllPreviews();
		Runtime::MaterialOverrideEngine::GetSingleton()->ClearAllOriginals();
		Runtime::EffectShaderEngine::GetSingleton()->ClearAllPreviews();
		Runtime::EffectShaderEngine::GetSingleton()->ClearRuntimeState();
		Runtime::SoundAttachEngine::GetSingleton()->ClearAllPreviews();
		Runtime::SoundAttachEngine::GetSingleton()->StopAllSounds();
		Runtime::TransformOverrideEngine::GetSingleton()->ClearAllPreviews();
		Runtime::TransformOverrideEngine::GetSingleton()->ClearRuntimeState();
		Assets::MeshVariantResolver::CleanupPreviewFiles();
		History::HistoryManager::GetSingleton()->ClearAll();
		UI::OverlayRenderer::GetSingleton()->ResetGameControlsOnLoad();
		{
			std::scoped_lock lock(mutex_);
			lightActive_ = false;
			lightDirty_ = false;
			hasSavedLightForTarget_ = false;
			activeLight_ = {};
			vfxActive_ = false;
			vfxDirty_ = false;
			hasSavedVfxForTarget_ = false;
			activeVfx_ = {};
			matActive_ = false;
			matDirty_ = false;
			hasSavedMatForTarget_ = false;
			activeMaterial_ = {};
			subMeshes_.clear();
			vfxAttachNodes_.clear();
			shaderActive_ = false;
			shaderDirty_ = false;
			hasSavedShaderForTarget_ = false;
			activeShaders_ = {};
			soundActive_ = false;
			soundDirty_ = false;
			hasSavedSoundForTarget_ = false;
			activeSounds_ = {};
			transActive_ = false;
			transDirty_ = false;
			hasSavedTransForTarget_ = false;
			activeTransform_ = {};
			targetFxHits_.clear();
			nearbyFxHits_.clear();
			activeShaderHits_.clear();
			nearbySoundHits_.clear();
		}
		logger::info("[PreviewSession] Session cleared on game load/revert.");
	}

	void PreviewSession::OnGameSave()
	{
		std::scoped_lock lock(mutex_);
		if (active_ && isDirty_) {
			logger::warn("[PreviewSession] Game saved while preview session is dirty (Ref={}, PreviewBase={}).",
				FormUtils::FormatHexFormID(report_.refFormID),
				FormUtils::FormatHexFormID(activeBaseID_));
		}
	}

	bool PreviewSession::IsActive() const
	{
		std::scoped_lock lock(mutex_);
		return active_;
	}

	SessionSnapshot PreviewSession::GetSnapshot() const
	{
		SessionSnapshot snap;
		{
			std::scoped_lock lock(mutex_);
			snap.active = active_;
			snap.isDirty = isDirty_;
			snap.outerEdits = outerEdits_.load();
			snap.report = report_;
			snap.sessionStartBaseID = sessionStartBaseID_;
			snap.activeBaseID = activeBaseID_;
			snap.currentIndex = currentIndex_;
			snap.overrideMode = overrideMode_;
			snap.customConditions = customConditions_;
			snap.statusMessage = statusMessage_;

			snap.meshVariants = meshVariants_;
			snap.meshIndex = meshIndex_;
			snap.sessionStartModel = sessionStartModel_;
			snap.activeModel = activeModel_;
			snap.meshDirty = meshDirty_;
			snap.meshStatus = meshStatus_;
			snap.unified = unified_;
			snap.unifiedIndex = unifiedIndex_;
			snap.activeAxisIsMesh = activeAxis_ == UnifiedVariant::Kind::Mesh;

			snap.rayHitIndex = rayHitIndex_;
			snap.rayHitCount = rayHits_.size();
			snap.hasTargetWorldPos = hasTargetWorldPos_;
			snap.targetWorldPos = targetWorldPos_;
			snap.targetWorldRadius = targetWorldRadius_;

			snap.canUndoDelete = !deletedStack_.empty();
			{
				auto* eh = History::EditHistory::GetSingleton();
				snap.canUndoEdit = eh->CanUndo();
				snap.canRedoEdit = eh->CanRedo();
				snap.undoEditLabel = eh->UndoLabel();
				snap.redoEditLabel = eh->RedoLabel();
			}
			if (!deletedStack_.empty()) {
				const auto& top = deletedStack_.back();
				snap.lastDeletedLabel = std::format("{} ({})", top.displayName, top.refBosSpec);
			}
			snap.lastSwapFailed = lastSwapFailed_;

			snap.lightActive = lightActive_;
			snap.lightDirty = lightDirty_;
			snap.hasSavedLightForTarget = hasSavedLightForTarget_;
			snap.activeLight = activeLight_;

			snap.vfxActive = vfxActive_;
			snap.vfxDirty = vfxDirty_;
			snap.hasSavedVfxForTarget = hasSavedVfxForTarget_;
			snap.activeVfx = activeVfx_;

			snap.matActive = matActive_;
			snap.matDirty = matDirty_;
			snap.hasSavedMatForTarget = hasSavedMatForTarget_;
			snap.activeMaterial = activeMaterial_;
			snap.subMeshes = subMeshes_;
			snap.vfxAttachNodes = vfxAttachNodes_;

			snap.shaderActive = shaderActive_;
			snap.shaderDirty = shaderDirty_;
			snap.hasSavedShaderForTarget = hasSavedShaderForTarget_;
			snap.activeShaders = activeShaders_;

			snap.soundActive = soundActive_;
			snap.soundDirty = soundDirty_;
			snap.hasSavedSoundForTarget = hasSavedSoundForTarget_;
			snap.activeSounds = activeSounds_;

			snap.transActive = transActive_;
			snap.transDirty = transDirty_;
			snap.hasSavedTransForTarget = hasSavedTransForTarget_;
			snap.activeTransform = activeTransform_;

			snap.targetFxHits = targetFxHits_;
			snap.nearbyFxHits = nearbyFxHits_;
			snap.activeShaderHits = activeShaderHits_;
			snap.nearbySoundHits = nearbySoundHits_;

			snap.auditionVfxNif = Runtime::VfxAttachEngine::GetSingleton()->GetAuditionNifPath();
			snap.auditionShaderID = Runtime::EffectShaderEngine::GetSingleton()->GetAuditionShaderID();
			snap.auditionSoundID = Runtime::SoundAttachEngine::GetSingleton()->GetAuditionSoundID();
			snap.auditionLightPreset = Runtime::EnbLightEngine::GetSingleton()->GetAuditionPresetName();
		}
		if (snap.active) {
			const auto* hm = History::HistoryManager::GetSingleton();
			snap.canUndo = hm->CanUndo(snap.report.refFormID);
			snap.canRedo = hm->CanRedo(snap.report.refFormID);
			snap.historyEntries = hm->GetHistory(snap.report.refFormID);
		}
		return snap;
	}
}
