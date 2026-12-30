#include "Preview/PreviewSession.h"
#include "Preview/PreviewHelpers.h"
#include "Core/MainTask.h"
#include "History/EditHistory.h"
#include "Assets/EffectLibrary.h"
#include "Runtime/BookmarkManager.h"
#include "Runtime/EffectShaderEngine.h"
#include "Runtime/EnbLightEngine.h"
#include "Runtime/MaterialOverrideEngine.h"
#include "Runtime/SoundAttachEngine.h"
#include "Runtime/VfxAttachEngine.h"
#include "Utils/FormUtils.h"

// Light / VFX / material / shader / sound editing of the inspected object.
//
// All five follow the same life cycle, implemented once by the *Axis templates below:
//   Preview  - show an unsaved rule on the object (engine preview slot), mark the tab dirty
//   Save     - write the rule to the engine's JSON, drop the preview, refresh matching objects
//   Revert   - drop the preview, show whatever saved rule applies again
//   Remove   - delete the saved rule of the current scope (or just revert if nothing is saved)
//   RevertSaved(scope, key) - delete any saved rule (Changes tab), refresh the inspected object
// Each effect only describes where its state lives and how it differs (an *Axis traits struct).

namespace Krypton::Preview
{
	// ---------------------------------------------------------------------------------------------
	// Per-effect traits
	// ---------------------------------------------------------------------------------------------
	struct PreviewSession::LightAxis
	{
		static constexpr const char* kSavedLabel = "Saved light";
		static constexpr const char* kRemovedLabel = "Removed light";
		using Engine = Runtime::EnbLightEngine;
		using Rule = Runtime::EnbLightRecord;
		static constexpr bool        kStopAuditionOnPreview = true;
		static constexpr const char* kKeyError = "Save failed: cannot determine target FormSpec/NIF path for ENB light.";
		static constexpr const char* kReverted = "Reverted unsaved ENB light changes";

		static Rule& RuleOf(PreviewSession& s) { return s.activeLight_; }
		static bool& ActiveOf(PreviewSession& s) { return s.lightActive_; }
		static bool& DirtyOf(PreviewSession& s) { return s.lightDirty_; }
		static bool& SavedOf(PreviewSession& s) { return s.hasSavedLightForTarget_; }
		static bool  HasItems(const Rule& r) { return !r.emitters.empty(); }
		static bool  IsOn(const Rule& r) { return r.enabled && std::ranges::any_of(r.emitters, [](const auto& e) { return e.enabled; }); }
		static void  SetPreview(Engine* e, RE::FormID id, const Rule& r) { e->SetPreviewLight(id, r); }
		static void  ClearPreview(Engine* e, RE::FormID id) { e->ClearPreviewLight(id); }
		static void  StopAudition(Engine* e) { e->StopAudition(); }
		static void  AfterSync(PreviewSession&, RE::TESObjectREFR*) {}
	};

	struct PreviewSession::VfxAxis
	{
		static constexpr const char* kSavedLabel = "Saved VFX";
		static constexpr const char* kRemovedLabel = "Removed VFX";
		using Engine = Runtime::VfxAttachEngine;
		using Rule = Runtime::VfxRule;
		static constexpr bool        kStopAuditionOnPreview = true;
		static constexpr const char* kKeyError = "Save failed: cannot resolve target key for VFX rule.";
		static constexpr const char* kReverted = "Reverted unsaved VFX changes";

		static Rule& RuleOf(PreviewSession& s) { return s.activeVfx_; }
		static bool& ActiveOf(PreviewSession& s) { return s.vfxActive_; }
		static bool& DirtyOf(PreviewSession& s) { return s.vfxDirty_; }
		static bool& SavedOf(PreviewSession& s) { return s.hasSavedVfxForTarget_; }
		static bool  HasItems(const Rule& r) { return !r.attachments.empty(); }
		static const char* Refuses(const Rule& r)  // such an item is dropped when the rules are read again
		{
			return std::ranges::any_of(r.attachments, [](const auto& i) { return FormUtils::Trim(i.nifPath).empty(); }) ? "Not saved: an effect in the list has no model. Choose a model or remove it from the list." : nullptr;
		}
		static bool  IsOn(const Rule& r) { return r.enabled && HasItems(r); }
		static void  SetPreview(Engine* e, RE::FormID id, const Rule& r) { e->SetPreviewRule(id, r); }
		static void  ClearPreview(Engine* e, RE::FormID id) { e->ClearPreviewRule(id); }
		static void  StopAudition(Engine* e) { e->StopAudition(); }
		static void  AfterSync(PreviewSession&, RE::TESObjectREFR*) {}
	};

	struct PreviewSession::MaterialAxis
	{
		static constexpr const char* kSavedLabel = "Saved material";
		static constexpr const char* kRemovedLabel = "Removed material";
		using Engine = Runtime::MaterialOverrideEngine;
		using Rule = Runtime::MaterialRule;
		static constexpr bool        kStopAuditionOnPreview = false;
		static constexpr const char* kKeyError = "Save failed: cannot resolve target key for material rule.";
		static constexpr const char* kReverted = "Reverted unsaved material changes";

		static Rule& RuleOf(PreviewSession& s) { return s.activeMaterial_; }
		static bool& ActiveOf(PreviewSession& s) { return s.matActive_; }
		static bool& DirtyOf(PreviewSession& s) { return s.matDirty_; }
		static bool& SavedOf(PreviewSession& s) { return s.hasSavedMatForTarget_; }
		static bool  HasItems(const Rule& r) { return !r.parts.empty(); }
		static bool  IsOn(const Rule& r) { return r.enabled && HasItems(r); }
		static void  SetPreview(Engine* e, RE::FormID id, const Rule& r) { e->SetPreviewRule(id, r); }
		static void  ClearPreview(Engine* e, RE::FormID id) { e->ClearPreviewRule(id); }
		static void  StopAudition(Engine*) {}
		// Part list (names, hidden state) changes with the material: re-read it.
		static void AfterSync(PreviewSession& s, RE::TESObjectREFR* a_ref)
		{
			if (a_ref) {
				s.subMeshes_ = Runtime::MaterialOverrideEngine::InspectSubMeshes(a_ref);
			}
		}
	};

	struct PreviewSession::ShaderAxis
	{
		static constexpr const char* kSavedLabel = "Saved shader";
		static constexpr const char* kRemovedLabel = "Removed shader";
		using Engine = Runtime::EffectShaderEngine;
		using Rule = Runtime::EffectShaderRule;
		static constexpr bool        kStopAuditionOnPreview = true;
		static constexpr const char* kKeyError = "Save failed: cannot resolve target key for shader rule.";
		static constexpr const char* kReverted = "Reverted unsaved EffectShader changes";

		static Rule& RuleOf(PreviewSession& s) { return s.activeShaders_; }
		static bool& ActiveOf(PreviewSession& s) { return s.shaderActive_; }
		static bool& DirtyOf(PreviewSession& s) { return s.shaderDirty_; }
		static bool& SavedOf(PreviewSession& s) { return s.hasSavedShaderForTarget_; }
		static bool  HasItems(const Rule& r) { return !r.shaders.empty(); }
		static const char* Refuses(const Rule& r)  // such an item is dropped when the rules are read again
		{
			return std::ranges::any_of(r.shaders, [](const auto& i) { return FormUtils::Trim(i.shaderSpec).empty(); }) ? "Not saved: a shader effect in the list names no shader. Choose one or remove it from the list." : nullptr;
		}
		static bool  IsOn(const Rule& r) { return r.enabled && HasItems(r); }
		static void  SetPreview(Engine* e, RE::FormID id, const Rule& r) { e->SetPreviewRule(id, r); }
		static void  ClearPreview(Engine* e, RE::FormID id) { e->ClearPreviewRule(id); }
		static void  StopAudition(Engine* e) { e->StopAudition(); }
		static void  AfterSync(PreviewSession&, RE::TESObjectREFR*) {}
	};

	struct PreviewSession::SoundAxis
	{
		static constexpr const char* kSavedLabel = "Saved sound";
		static constexpr const char* kRemovedLabel = "Removed sound";
		using Engine = Runtime::SoundAttachEngine;
		using Rule = Runtime::SoundRule;
		static constexpr bool        kStopAuditionOnPreview = false;
		static constexpr const char* kKeyError = "Save failed: cannot resolve target key for sound rule.";
		static constexpr const char* kReverted = "Reverted unsaved sound changes";

		static Rule& RuleOf(PreviewSession& s) { return s.activeSounds_; }
		static bool& ActiveOf(PreviewSession& s) { return s.soundActive_; }
		static bool& DirtyOf(PreviewSession& s) { return s.soundDirty_; }
		static bool& SavedOf(PreviewSession& s) { return s.hasSavedSoundForTarget_; }
		static bool  HasItems(const Rule& r) { return r.HasContent(); }
		static const char* Refuses(const Rule& r)  // such an item is dropped when the rules are read again
		{
			return std::ranges::any_of(r.sounds, [](const auto& i) { return FormUtils::Trim(i.soundSpec).empty(); }) ? "Not saved: a sound in the list names no sound. Choose one or remove it from the list." : nullptr;
		}
		static bool  IsOn(const Rule& r) { return r.enabled && HasItems(r); }
		static void  SetPreview(Engine* e, RE::FormID id, const Rule& r) { e->SetPreviewRule(id, r); }
		static void  ClearPreview(Engine* e, RE::FormID id) { e->ClearPreviewRule(id); }
		static void  StopAudition(Engine*) {}
		static void  AfterSync(PreviewSession&, RE::TESObjectREFR*) {}
	};

	// ---------------------------------------------------------------------------------------------
	// Generic life cycle
	// ---------------------------------------------------------------------------------------------

	// Call with mutex_ held: reload the tab state from whatever rule now applies to a_ref.
	template <class A>
	void PreviewSession::SyncAxisLocked(RE::TESObjectREFR* a_ref)
	{
		auto* eng = A::Engine::GetSingleton();
		if (const auto eff = a_ref ? eng->FindEffectiveRecord(a_ref) : std::nullopt; eff) {
			A::RuleOf(*this) = *eff;
			A::ActiveOf(*this) = A::IsOn(*eff);
			A::SavedOf(*this) = eng->FindPersistentRecord(eff->scope, eff->key).has_value();
		} else {
			A::RuleOf(*this) = MakeDefaultRuleForReport<typename A::Rule>(report_);
			A::ActiveOf(*this) = false;
			A::SavedOf(*this) = false;
		}
		A::AfterSync(*this, a_ref);
	}

	template <class A>
	void PreviewSession::PreviewAxis(const typename A::Rule& a_cfg)
	{
		typename A::Rule    norm = a_cfg;
		RE::ObjectRefHandle handle;
		RE::FormID          refID = 0;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			PopulateRuleKeyForScope(norm, report_);
			handle = refHandle_;
			refID = report_.refFormID;
			A::RuleOf(*this) = norm;
			A::ActiveOf(*this) = A::IsOn(norm);
			A::SavedOf(*this) = A::Engine::GetSingleton()->FindPersistentRecord(norm.scope, norm.key).has_value();
			// An empty list with no saved rule is nothing to save (e.g. the scope switched before
			// anything was added): the preview is cleared, the tab is not marked unsaved.
			A::DirtyOf(*this) = A::HasItems(norm) || A::SavedOf(*this);
		}
		Core::QueueMainTask([handle, refID, norm]() {
			auto* eng = A::Engine::GetSingleton();
			if constexpr (A::kStopAuditionOnPreview) {
				A::StopAudition(eng);
			}
			A::SetPreview(eng, refID, norm);
			eng->ApplyToHandle(handle);
		});
	}

	template <class A>
	void PreviewSession::SaveAxis()
	{
		typename A::Rule rec;
		RE::FormID       refID = 0;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			rec = A::RuleOf(*this);
			PopulateRuleKeyForScope(rec, report_);
			rec.enabled = true;
			refID = report_.refFormID;
		}
		if (rec.key.empty()) {
			std::scoped_lock lock(mutex_);
			statusMessage_ = A::kKeyError;
			return;
		}
		if constexpr (requires { A::Refuses(rec); }) {
			if (const char* why = A::Refuses(rec)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = why;
				logger::warn("[PreviewSession] {} ({})", why, rec.key);
				return;
			}
		}
		Core::QueueMainTask([this, rec, refID]() {
			auto*       eng = A::Engine::GetSingleton();
			std::string msg;
			const auto  normKey = rec.scope == Runtime::EffectScope::ModelPath ? Runtime::NormalizeModelKey(rec.key) : Runtime::NormalizeSpecKey(rec.key);
			auto        before = eng->FindPersistentRecord(rec.scope, normKey);
			logger::info("[PreviewSession] {}: scope {}, key '{}', {}, saved rule before: {}.", A::kSavedLabel, Runtime::ScopeToString(rec.scope),
				normKey, A::HasItems(rec) ? "has items" : "EMPTY", before ? "yes" : "no");
			if (!eng->SaveRecord(rec, msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = "Save failed: " + msg;
				logger::error("[PreviewSession] {}", statusMessage_);
				return;
			}
			PushAxisStep<A>(std::format("{}: {}", A::kSavedLabel, rec.displayName.empty() ? normKey : rec.displayName),
				rec.scope, normKey, rec.formID, refID, std::move(before), eng->FindPersistentRecord(rec.scope, normKey));
			Runtime::BookmarkManager::GetSingleton()->RecordCurrentPlayerLocation(rec.key, rec.displayName);
			A::ClearPreview(eng, refID);
			eng->RefreshMatchingLoaded(rec.scope, rec.key, rec.formID);
			std::scoped_lock lock(mutex_);
			if (active_ && report_.refFormID == refID) {
				A::RuleOf(*this) = rec;
				A::ActiveOf(*this) = A::HasItems(rec);
				A::DirtyOf(*this) = false;
				A::SavedOf(*this) = A::HasItems(rec);
				A::AfterSync(*this, refHandle_.get().get());
				statusMessage_ = msg;
			}
		});
	}

	template <class A>
	void PreviewSession::RevertAxis()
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
			auto* eng = A::Engine::GetSingleton();
			A::ClearPreview(eng, refID);
			eng->ApplyToHandle(handle);
			auto*            ref = handle.get().get();
			std::scoped_lock lock(mutex_);
			if (active_ && report_.refFormID == refID) {
				A::DirtyOf(*this) = false;
				SyncAxisLocked<A>(ref);
				statusMessage_ = A::kReverted;
			}
		});
	}

	template <class A>
	void PreviewSession::RemoveAxis()
	{
		Runtime::EffectScope scope{};
		std::string          key;
		RE::FormID           refID = 0;
		bool                 hasSaved = false;
		{
			std::scoped_lock lock(mutex_);
			if (!active_) {
				return;
			}
			auto cur = A::RuleOf(*this);
			PopulateRuleKeyForScope(cur, report_);
			scope = cur.scope;
			key = cur.key;
			refID = report_.refFormID;
			hasSaved = A::Engine::GetSingleton()->FindPersistentRecord(scope, key).has_value();
		}
		if (!hasSaved) {
			RevertAxis<A>();
			return;
		}
		Core::QueueMainTask([refID]() { A::ClearPreview(A::Engine::GetSingleton(), refID); });
		RevertSavedAxis<A>(scope, key);
		std::scoped_lock lock(mutex_);
		if (active_ && report_.refFormID == refID) {
			A::DirtyOf(*this) = false;
		}
	}

	template <class A>
	void PreviewSession::RevertSavedAxis(Runtime::EffectScope a_scope, std::string_view a_key)
	{
		Core::QueueMainTask([this, a_scope, key = std::string(a_key)]() {
			auto*       eng = A::Engine::GetSingleton();
			std::string msg;
			const auto  normKey = a_scope == Runtime::EffectScope::ModelPath ? Runtime::NormalizeModelKey(key) : Runtime::NormalizeSpecKey(key);
			auto        before = eng->FindPersistentRecord(a_scope, normKey);
			if (!eng->RemoveRecord(a_scope, key, msg)) {
				std::scoped_lock lock(mutex_);
				statusMessage_ = msg;
				return;
			}
			const RE::FormID id = (a_scope == Runtime::EffectScope::ModelPath) ? 0 : FormUtils::ResolveFormSpec(key);
			if (before) {
				const auto label = std::format("{}: {}", A::kRemovedLabel, before->displayName.empty() ? normKey : before->displayName);
				PushAxisStep<A>(label, a_scope, normKey, id, a_scope == Runtime::EffectScope::Reference ? id : 0,
					std::move(before), std::nullopt);
			}
			eng->RefreshMatchingLoaded(a_scope, key, id);
			std::scoped_lock lock(mutex_);
			if (active_) {
				SyncAxisLocked<A>(refHandle_.get().get());
			}
			statusMessage_ = msg;
		});
	}

	// ---------------------------------------------------------------------------------------------
	// Undo / redo of saved rules
	// ---------------------------------------------------------------------------------------------

	template <class A>
	void PreviewSession::PushAxisStep(std::string a_label, Runtime::EffectScope a_scope, std::string a_key, RE::FormID a_formID,
		RE::FormID a_refID, std::optional<typename A::Rule> a_before, std::optional<typename A::Rule> a_after)
	{
		History::EditStep step;
		step.label = std::move(a_label);
		step.undo = [this, a_scope, a_key, a_formID, a_refID, a_before]() {
			return ApplyAxisState<A>(a_scope, a_key, a_formID, a_refID, a_before);
		};
		step.redo = [this, a_scope, a_key, a_formID, a_refID, a_after]() {
			return ApplyAxisState<A>(a_scope, a_key, a_formID, a_refID, a_after);
		};
		History::EditHistory::GetSingleton()->Push(std::move(step));
	}

	// Main thread: make the saved rule (scope, key) equal a_state (nullopt = no rule) and show it.
	template <class A>
	std::string PreviewSession::ApplyAxisState(Runtime::EffectScope a_scope, const std::string& a_key, RE::FormID a_formID,
		RE::FormID a_refID, const std::optional<typename A::Rule>& a_state)
	{
		auto*       eng = A::Engine::GetSingleton();
		std::string msg;
		if (a_refID != 0) {
			A::ClearPreview(eng, a_refID);
		}
		if (a_state) {
			if (!eng->SaveRecord(*a_state, msg)) {
				return "Undo failed: " + msg;
			}
		} else if (eng->FindPersistentRecord(a_scope, a_key)) {
			if (!eng->RemoveRecord(a_scope, a_key, msg)) {
				return "Undo failed: " + msg;
			}
		}
		eng->RefreshMatchingLoaded(a_scope, a_key, a_formID);
		if (a_refID != 0) {
			if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_refID); ref) {
				eng->ApplyToHandle(ref->GetHandle());
			}
		}
		std::scoped_lock lock(mutex_);
		if (active_ && (report_.refFormID == a_refID || !A::DirtyOf(*this))) {
			A::DirtyOf(*this) = false;
			SyncAxisLocked<A>(refHandle_.get().get());
		}
		return msg;
	}

	// ---------------------------------------------------------------------------------------------
	// Public entry points
	// ---------------------------------------------------------------------------------------------

	void PreviewSession::PreviewLight(const Runtime::EnbLightRecord& a_cfg)
	{
		PreviewAxis<LightAxis>(a_cfg);
	}

	void PreviewSession::SaveActiveLight()
	{
		SaveAxis<LightAxis>();
	}

	void PreviewSession::RevertActiveLight()
	{
		RevertAxis<LightAxis>();
	}

	void PreviewSession::RemoveActiveLight()
	{
		RemoveAxis<LightAxis>();
	}

	void PreviewSession::RevertSavedLightRule(Runtime::LightScope a_scope, std::string_view a_key)
	{
		RevertSavedAxis<LightAxis>(a_scope, a_key);
	}

	void PreviewSession::PreviewVfx(const Runtime::VfxRule& a_cfg)
	{
		PreviewAxis<VfxAxis>(a_cfg);
	}

	void PreviewSession::SaveActiveVfx()
	{
		SaveAxis<VfxAxis>();
	}

	void PreviewSession::RevertActiveVfx()
	{
		RevertAxis<VfxAxis>();
	}

	void PreviewSession::RemoveActiveVfx()
	{
		RemoveAxis<VfxAxis>();
	}

	void PreviewSession::RevertSavedVfxRule(Runtime::EffectScope a_scope, std::string_view a_key)
	{
		RevertSavedAxis<VfxAxis>(a_scope, a_key);
	}

	void PreviewSession::PreviewMaterial(const Runtime::MaterialRule& a_cfg)
	{
		PreviewAxis<MaterialAxis>(a_cfg);
	}

	void PreviewSession::SaveActiveMaterial()
	{
		SaveAxis<MaterialAxis>();
	}

	void PreviewSession::RevertActiveMaterial()
	{
		RevertAxis<MaterialAxis>();
	}

	void PreviewSession::RemoveActiveMaterial()
	{
		RemoveAxis<MaterialAxis>();
	}

	void PreviewSession::RevertSavedMaterialRule(Runtime::EffectScope a_scope, std::string_view a_key)
	{
		RevertSavedAxis<MaterialAxis>(a_scope, a_key);
	}

	void PreviewSession::PreviewShaders(const Runtime::EffectShaderRule& a_cfg)
	{
		PreviewAxis<ShaderAxis>(a_cfg);
	}

	void PreviewSession::SaveActiveShaders()
	{
		SaveAxis<ShaderAxis>();
	}

	void PreviewSession::RevertActiveShaders()
	{
		RevertAxis<ShaderAxis>();
	}

	void PreviewSession::RemoveActiveShaders()
	{
		RemoveAxis<ShaderAxis>();
	}

	void PreviewSession::RevertSavedShaderRule(Runtime::EffectScope a_scope, std::string_view a_key)
	{
		RevertSavedAxis<ShaderAxis>(a_scope, a_key);
	}

	void PreviewSession::PreviewSounds(const Runtime::SoundRule& a_cfg)
	{
		PreviewAxis<SoundAxis>(a_cfg);
	}

	void PreviewSession::SaveActiveSounds()
	{
		SaveAxis<SoundAxis>();
	}

	void PreviewSession::RevertActiveSounds()
	{
		RevertAxis<SoundAxis>();
	}

	void PreviewSession::RemoveActiveSounds()
	{
		RemoveAxis<SoundAxis>();
	}

	void PreviewSession::RevertSavedSoundRule(Runtime::EffectScope a_scope, std::string_view a_key)
	{
		RevertSavedAxis<SoundAxis>(a_scope, a_key);
	}

	// ---------------------------------------------------------------------------------------------
	// Effect-specific helpers (scans, part list, sound test)
	// ---------------------------------------------------------------------------------------------


	void PreviewSession::RefreshNearbyFx()
	{
		RE::ObjectRefHandle handle;
		{
			std::scoped_lock lock(mutex_);
			handle = refHandle_;
		}
		Core::QueueMainTask([this, handle]() {
			auto* target = handle.get().get();
			auto* origin = target ? target : static_cast<RE::TESObjectREFR*>(RE::PlayerCharacter::GetSingleton());
			auto  tHits = target ? Assets::EffectLibrary::ScanTargetFx(target) : std::vector<Assets::NearbyFxHit>{};
			auto  nHits = origin ? Assets::EffectLibrary::ScanNearbyFx(origin, 1400.0f) : std::vector<Assets::NearbyFxHit>{};
			std::scoped_lock lock(mutex_);
			targetFxHits_ = std::move(tHits);
			nearbyFxHits_ = std::move(nHits);
			statusMessage_ = std::format("Scanned nearby FX: {} target + {} nearby object(s)",
				targetFxHits_.size(), nearbyFxHits_.size());
		});
	}


	void PreviewSession::RefreshSubMeshes()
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
			auto* ref = handle.get().get();
			auto  list = ref ? Runtime::MaterialOverrideEngine::InspectSubMeshes(ref) : std::vector<Runtime::SubMeshInfo>{};
			auto  nodes = ref ? Runtime::VfxAttachEngine::ListAttachNodes(ref) : std::vector<std::string>{};
			std::scoped_lock lock(mutex_);
			if (active_ && report_.refFormID == refID) {
				subMeshes_ = std::move(list);
				vfxAttachNodes_ = std::move(nodes);
			}
		});
	}


	void PreviewSession::RefreshActiveShadersScan()
	{
		RE::ObjectRefHandle handle;
		{
			std::scoped_lock lock(mutex_);
			handle = refHandle_;
		}
		Core::QueueMainTask([this, handle]() {
			auto* target = handle.get().get();
			auto  hits = Runtime::EffectShaderEngine::CollectActiveShaders(target, 1400.0f);
			std::scoped_lock lock(mutex_);
			activeShaderHits_ = std::move(hits);
			statusMessage_ = std::format("Scanned active EffectShaders: {} found", activeShaderHits_.size());
		});
	}


	void PreviewSession::RefreshNearbySounds()
	{
		RE::ObjectRefHandle handle;
		{
			std::scoped_lock lock(mutex_);
			handle = refHandle_;
		}
		Core::QueueMainTask([this, handle]() {
			auto* origin = handle.get().get();
			if (!origin) {
				origin = RE::PlayerCharacter::GetSingleton();
			}
			auto hits = origin ? Assets::EffectLibrary::ScanNearbySounds(origin, 1600.0f) : std::vector<Assets::NearbySoundHit>{};
			std::scoped_lock lock(mutex_);
			nearbySoundHits_ = std::move(hits);
			statusMessage_ = std::format("Scanned nearby 3D sounds: {} found", nearbySoundHits_.size());
		});
	}


	void PreviewSession::TestPlaySound(RE::FormID a_descID, float a_volume)
	{
		RE::ObjectRefHandle handle;
		{
			std::scoped_lock lock(mutex_);
			handle = refHandle_;
		}
		Core::QueueMainTask([a_descID, handle, a_volume]() {
			Runtime::SoundAttachEngine::GetSingleton()->TestPlaySound(a_descID, handle, a_volume);
		});
	}


	void PreviewSession::StopTestSound()
	{
		Core::QueueMainTask([]() {
			Runtime::SoundAttachEngine::GetSingleton()->StopTestSound();
		});
	}
}
