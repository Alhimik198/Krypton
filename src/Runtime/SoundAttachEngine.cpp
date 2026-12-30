#include "Runtime/SoundAttachEngine.h"
#include "Building/ProjectRules.h"

#include "Core/MainTask.h"
#include "Utils/FormUtils.h"

#include <RE/B/BGSSoundCategory.h>
#include <RE/B/BGSSoundDescriptor.h>
#include <RE/B/BGSSoundDescriptorForm.h>
#include <RE/B/BGSStandardSoundDef.h>
#include <RE/B/BSAudioManager.h>
#include <RE/E/ExtraSound.h>
#include <RE/S/ScriptEventSourceHolder.h>
#include <RE/T/TESCellFullyLoadedEvent.h>
#include <nlohmann/json.hpp>

namespace Krypton::Runtime
{
	namespace
	{
		bool ContainsAny(std::string_view a_text, std::initializer_list<std::string_view> a_tokens)
		{
			for (const auto tok : a_tokens) {
				if (a_text.find(tok) != std::string_view::npos) {
					return true;
				}
			}
			return false;
		}

		std::string ClassifySoundCategory(std::string_view a_edidLower, std::string_view a_catLower)
		{
			if (ContainsAny(a_edidLower, { "fire", "flame", "torch", "burn", "forge", "candle", "brazier", "campfire", "hearth" })) {
				return "Fire";
			}
			if (ContainsAny(a_edidLower, { "water", "river", "waterfall", "stream", "drip", "rain", "bubble", "ocean", "splash", "brook" })) {
				return "Water";
			}
			if (ContainsAny(a_edidLower, { "mag", "spell", "portal", "stone", "nirn", "ward", "soul", "hum", "enchant", "shout", "dragon", "arcane", "rune" })) {
				return "Magic";
			}
			if (ContainsAny(a_edidLower, { "wind", "amb", "bird", "cricket", "fly", "swarm", "weather", "insect", "crow", "hawk", "owl", "forest", "nature" })) {
				return "Ambient";
			}
			if (ContainsAny(a_edidLower, { "dwe", "steam", "mill", "gear", "wood", "creak", "chain", "door", "gate", "trap", "pulley", "clock", "metal", "anvil", "bellows" })) {
				return "Mech";
			}
			if (ContainsAny(a_edidLower, { "draugr", "ghost", "whisper", "ice", "cave", "rumble", "crypt", "dungeon", "vamp", "falmer", "spider", "chaurus", "skeleton", "undead" })) {
				return "Creepy";
			}

			if (!a_catLower.empty()) {
				if (ContainsAny(a_catLower, { "mag", "spell", "shout" })) {
					return "Magic";
				}
				if (ContainsAny(a_catLower, { "amb", "weather", "nature" })) {
					return "Ambient";
				}
			}
			return "Other";
		}

		bool DetectDescriptorLooping(const RE::BGSSoundDescriptorForm* a_desc, std::string_view a_edidLower)
		{
			if (a_desc && a_desc->soundDescriptor) {
				if (const auto* stdDef = skyrim_cast<const RE::BGSStandardSoundDef*>(a_desc->soundDescriptor); stdDef) {
					using Loop = RE::BGSStandardSoundDef::LengthCharacteristics::Looping;
					if (stdDef->lengthCharacteristics.looping.any(Loop::kLoop, Loop::kEnvelopeFast, Loop::kEnvelopeSlow)) {
						return true;
					}
				}
			}
			return a_edidLower.ends_with("lp") || a_edidLower.ends_with("lpm") ||
				   a_edidLower.find("loop") != std::string::npos || a_edidLower.find("amb") != std::string::npos;
		}

		// Sound markers may have no model; for them an attached cell is enough.
		bool IsPlaced(RE::TESObjectREFR* a_ref)
		{
			if (!a_ref || a_ref->IsDisabled() || a_ref->IsDeleted()) {
				return false;
			}
			if (a_ref->Get3D()) {
				return true;
			}
			const auto* base = a_ref->GetBaseObject();
			const auto* cell = a_ref->GetParentCell();
			return base && base->Is(RE::FormType::Sound) && cell && cell->IsAttached();
		}

		class CellLoadSink : public RE::BSTEventSink<RE::TESCellFullyLoadedEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESCellFullyLoadedEvent* a_ev, RE::BSTEventSource<RE::TESCellFullyLoadedEvent>*) override
			{
				if (a_ev && a_ev->cell && SoundAttachEngine::GetSingleton()->HasAnyRule()) {
					Core::QueueMainTask([id = a_ev->cell->GetFormID()]() {
						if (auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(id); cell && cell->IsAttached()) {
							SoundAttachEngine::GetSingleton()->OnCellLoaded(cell);
						}
					});
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		SoundAttachment ParseSoundAttachmentJson(const nlohmann::json& a_j)
		{
			SoundAttachment s;
			s.soundSpec = NormalizeSpecKey(a_j.value("soundSpec", std::string{}));
			s.soundName = a_j.value("soundName", s.soundSpec);
			s.soundFormID = s.soundSpec.empty() ? 0 : FormUtils::ResolveFormSpec(s.soundSpec);
			s.volume = a_j.value("volume", 1.0f);
			s.condition.mode = ConditionModeFromString(a_j.value("condition", "always"));
			s.condition.startHour = a_j.value("startHour", 19.0f);
			s.condition.endHour = a_j.value("endHour", 6.0f);
			s.enabled = a_j.value("enabled", true);
			return s;
		}

		nlohmann::json SerializeSoundAttachmentJson(const SoundAttachment& a_s)
		{
			nlohmann::json obj;
			obj["soundSpec"] = a_s.soundSpec;
			obj["soundName"] = a_s.soundName;
			obj["volume"] = a_s.volume;
			obj["condition"] = ConditionModeToString(a_s.condition.mode);
			if (a_s.condition.mode == ConditionMode::CustomHours) {
				obj["startHour"] = a_s.condition.startHour;
				obj["endHour"] = a_s.condition.endHour;
			}
			obj["enabled"] = a_s.enabled;
			return obj;
		}
	}

	SoundAttachEngine* SoundAttachEngine::GetSingleton()
	{
		static SoundAttachEngine instance;
		return &instance;
	}

	std::filesystem::path SoundAttachEngine::GetConfigFilePath()
	{
		return GetKryptonDataDir() / "Krypton_Sounds.json";
	}

	void SoundAttachEngine::Initialize()
	{
		LoadConfig();
		EnsureCatalogBuilt();
		static CellLoadSink sink;
		static bool         installed = false;
		if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton(); holder && !installed) {
			holder->AddEventSink<RE::TESCellFullyLoadedEvent>(&sink);
			installed = true;
		}
		logger::info("[SoundAttachEngine] Initialized ({} saved sound rule(s), {} catalog entries).",
			GetPersistentCount(), catalog_.size());
	}

	void SoundAttachEngine::EnsureCatalogBuilt()
	{
		if (catalogBuilt_.load(std::memory_order_acquire)) {
			return;
		}
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return;
		}

		std::vector<SoundCatalogEntry> built;
		const auto&                    arr = dh->GetFormArray<RE::BGSSoundDescriptorForm>();
		built.reserve(arr.size());

		std::size_t                                 edidResolved = 0;
		std::unordered_map<std::string, std::size_t> catCounts;

		for (const auto* desc : arr) {
			if (!desc || desc->IsDeleted()) {
				continue;
			}
			const auto spec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(desc));
			if (spec.empty()) {
				continue;
			}
			const auto rawEdid = FormUtils::GetEditorID(desc);
			if (!rawEdid.empty()) {
				++edidResolved;
			}
			const auto edid = rawEdid.empty() ? FormUtils::GetDisplayName(desc) : rawEdid;
			const auto edidLow = FormUtils::ToLower(edid);

			std::string catHint;
			if (desc->soundDescriptor && desc->soundDescriptor->category) {
				const auto* cat = desc->soundDescriptor->category;
				catHint = FormUtils::ToLower(FormUtils::GetEditorID(cat) + " " + (cat->GetName() ? cat->GetName() : ""));
			}

			SoundCatalogEntry entry;
			entry.formID = desc->GetFormID();
			entry.formSpec = spec;
			entry.editorID = edid;
			entry.plugin = FormUtils::GetPluginName(desc);
			entry.category = ClassifySoundCategory(edidLow, catHint);
			entry.isLooping = DetectDescriptorLooping(desc, edidLow);
			++catCounts[entry.category];
			built.push_back(std::move(entry));
		}

		std::ranges::sort(built, [](const SoundCatalogEntry& a, const SoundCatalogEntry& b) {
			return a.editorID < b.editorID;
		});

		catalog_ = std::move(built);
		catalogBuilt_.store(true, std::memory_order_release);
		logger::info("[SoundAttachEngine] Built BGSSoundDescriptorForm catalog ({} descriptors, edidResolved={}): "
					 "Fire={} Water={} Magic={} Ambient={} Mech={} Creepy={} Other={}.",
			catalog_.size(), edidResolved,
			catCounts["Fire"], catCounts["Water"], catCounts["Magic"],
			catCounts["Ambient"], catCounts["Mech"], catCounts["Creepy"], catCounts["Other"]);
	}

	const std::vector<SoundCatalogEntry>& SoundAttachEngine::GetCatalog()
	{
		static const std::vector<SoundCatalogEntry> kEmpty;
		if (!catalogBuilt_.load(std::memory_order_acquire)) {
			return kEmpty;
		}
		return catalog_;
	}

	void SoundAttachEngine::RecomputeFastPathLocked()
	{
		hasAny_.store(
			!store_.Empty(),
			std::memory_order_relaxed);
		UpdateActiveLocked();

		bool anyCond = false;
		const auto scanMap = [&](const auto& a_map) {
			for (const auto& [k, r] : a_map) {
				if (!r.enabled) continue;
				if (std::ranges::any_of(r.sounds, [](const SoundAttachment& s) {
						return s.enabled && !s.condition.IsUnconditional();
					})) {
					anyCond = true;
					break;
				}
			}
		};
		scanMap(store_.preview);
		if (!anyCond) scanMap(store_.byRef);
		if (!anyCond) scanMap(store_.byBase);
		if (!anyCond) scanMap(store_.byModel);
		if (!anyCond) scanMap(store_.modRef);
		if (!anyCond) scanMap(store_.modBase);
		if (!anyCond) scanMap(store_.modModel);
		hasConditioned_.store(anyCond, std::memory_order_relaxed);
	}

	std::optional<SoundRule> SoundAttachEngine::ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const
	{
		return store_.Resolve(a_ref);
	}

	void SoundAttachEngine::UpdateActiveLocked()
	{
		hasActiveHandles_.store(!activeSounds_.empty() || !muted_.empty(), std::memory_order_relaxed);
		hasMutes_.store(!muted_.empty(), std::memory_order_relaxed);
	}

	bool SoundAttachEngine::CanMute(const RE::TESForm* a_base)
	{
		if (!a_base) {
			return false;
		}
		// The types handled by the game's own play/stop function for reference sounds
		// (id 19401 on 1.5.97, 19828 on 1.6.1170), read from both executables.
		switch (a_base->GetFormType()) {
		case RE::FormType::Sound:
		case RE::FormType::Activator:
		case RE::FormType::Door:
		case RE::FormType::Light:
		case RE::FormType::MovableStatic:
			return true;
		default:
			return false;
		}
	}

	bool SoundAttachEngine::IsMuted(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		return muted_.contains(a_refID);
	}

	// The volume is turned down rather than the sound stopped: turning it back up is a full undo.
	void SoundAttachEngine::SetMutedLocked(RE::TESObjectREFR* a_ref, bool a_mute)
	{
		const auto refID = a_ref->GetFormID();
		const auto it = muted_.find(refID);
		if (!a_mute && it == muted_.end()) {
			return;
		}
		auto* extra = a_ref->extraList.GetByType<RE::ExtraSound>();
		auto* handle = extra && extra->handle.IsValid() ? &extra->handle : nullptr;
		if (a_mute) {
			auto& id = it != muted_.end() ? it->second : muted_.emplace(refID, RE::BSSoundHandle::kInvalidID).first->second;
			if (handle && handle->soundID != id && handle->SetVolume(0.0f)) {
				id = handle->soundID;
			}
		} else {
			if (handle && handle->soundID == it->second) {
				handle->SetVolume(1.0f);
			}
			muted_.erase(it);
		}
		UpdateActiveLocked();
	}

	void SoundAttachEngine::EnforceMutes()
	{
		std::unique_lock        lock(mutex_);
		std::vector<RE::FormID> gone;
		std::vector<RE::TESObjectREFR*> here;
		for (const auto& [id, sound] : muted_) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
			if (IsPlaced(ref)) {
				here.push_back(ref);
			} else {
				gone.push_back(id);
			}
		}
		for (auto* ref : here) {
			SetMutedLocked(ref, true);
		}
		for (const auto id : gone) {
			muted_.erase(id);
		}
		UpdateActiveLocked();
	}

	void SoundAttachEngine::OnCellLoaded(RE::TESObjectCELL* a_cell)
	{
		std::vector<RE::ObjectRefHandle> todo;
		a_cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
			if (const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr; base && base->Is(RE::FormType::Sound) && ShouldApplyToRef(a_ref)) {
				todo.push_back(a_ref->GetHandle());
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		for (const auto& h : todo) {
			ApplyToHandle(h);
		}
	}

	void SoundAttachEngine::StopRefSoundsLocked(RE::FormID a_refID)
	{
		const auto it = activeSounds_.find(a_refID);
		if (it == activeSounds_.end()) {
			return;
		}
		for (auto& slot : it->second) {
			if (slot.handle.IsValid() || slot.handle.IsPlaying()) {
				slot.handle.Stop();
			}
		}
		activeSounds_.erase(it);
		UpdateActiveLocked();
	}

	bool SoundAttachEngine::ShouldApplyToRef(const RE::TESObjectREFR* a_ref) const
	{
		if (!hasAny_.load(std::memory_order_relaxed) || !a_ref) {
			return false;
		}
		std::shared_lock lock(mutex_);
		const auto       eff = ResolveEffectiveLocked(a_ref);
		return eff.has_value() && eff->enabled && eff->HasContent();
	}

	SoundAttachEngine::AddedSound SoundAttachEngine::AddedTo(const RE::TESObjectREFR* a_ref) const
	{
		if (!hasAny_.load(std::memory_order_relaxed) || !a_ref) {
			return {};
		}
		std::shared_lock lock(mutex_);
		const auto       eff = ResolveEffectiveLocked(a_ref);
		if (!eff || !eff->enabled) {
			return {};
		}
		if (const auto it = activeSounds_.find(a_ref->GetFormID()); it != activeSounds_.end()) {
			for (const auto& slot : it->second) {
				if (slot.handle.IsPlaying()) {
					return { slot.soundFormID, true };
				}
			}
		}
		for (const auto& s : eff->sounds) {
			if (!s.enabled) {
				continue;
			}
			if (const auto id = s.soundFormID != 0 ? s.soundFormID : FormUtils::ResolveFormSpec(s.soundSpec); id != 0) {
				return { id, false };
			}
		}
		return {};
	}

	bool SoundAttachEngine::ApplyToRef(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref || a_ref->IsDeleted()) {
			return false;
		}
		const RE::FormID refID = a_ref->GetFormID();
		auto*            root3D = a_ref->Get3D();

		std::optional<SoundRule> effective;
		{
			std::shared_lock lock(mutex_);
			effective = ResolveEffectiveLocked(a_ref);
		}

		struct DesiredSlot
		{
			RE::FormID descID;
			float      volume;
		};
		std::vector<DesiredSlot> desired;
		bool                     hasCond = false;
		const bool placed = IsPlaced(a_ref);
		if (placed && effective && effective->enabled) {
			for (const auto& s : effective->sounds) {
				if (!s.enabled) {
					continue;
				}
				if (!s.condition.IsUnconditional()) {
					hasCond = true;
				}
				if (!EvaluateCondition(s.condition, a_ref)) {
					continue;
				}
				RE::FormID id = s.soundFormID;
				if (id == 0 && !s.soundSpec.empty()) {
					id = FormUtils::ResolveFormSpec(s.soundSpec);
				}
				if (id != 0) {
					desired.push_back({ id, std::clamp(s.volume, 0.0f, 3.0f) });
				}
			}
		}

		auto* am = RE::BSAudioManager::GetSingleton();
		if (!am) {
			return false;
		}

		std::unique_lock lock(mutex_);
		const bool       wasMuted = muted_.contains(refID);
		const bool       mute = placed && effective && effective->enabled && effective->muteOriginal && CanMute(a_ref->GetBaseObject());
		SetMutedLocked(a_ref, mute);
		if (hasCond) {
			trackedCondRefs_.insert(refID);
		} else {
			trackedCondRefs_.erase(refID);
		}
		auto&            slots = activeSounds_[refID];

		if (desired.empty()) {
			if (slots.empty()) {
				activeSounds_.erase(refID);
				UpdateActiveLocked();
				return mute || wasMuted;
			}
			StopRefSoundsLocked(refID);
			return true;
		}

		// Stop slots no longer in desired list
		std::erase_if(slots, [&](ActiveSoundSlot& s) {
			const bool keep = std::ranges::any_of(desired, [&](const DesiredSlot& d) {
				return d.descID == s.soundFormID;
			});
			if (!keep && (s.handle.IsValid() || s.handle.IsPlaying())) {
				s.handle.Stop();
			}
			return !keep;
		});

		for (const auto& d : desired) {
			auto existing = std::ranges::find_if(slots, [&](const ActiveSoundSlot& s) {
				return s.soundFormID == d.descID;
			});
			if (existing != slots.end()) {
				if (std::fabs(existing->volume - d.volume) > 0.01f && existing->handle.IsValid()) {
					existing->handle.SetVolume(d.volume);
					existing->volume = d.volume;
				}
				continue;
			}

			auto* desc = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(d.descID);
			if (!desc) {
				continue;
			}
			RE::BSSoundHandle h;
			if (am->GetSoundHandle(h, desc, 0x1A)) {
				h.SetVolume(d.volume);
				if (root3D) {
					h.SetObjectToFollow(root3D);
				} else {
					h.SetPosition(a_ref->GetPosition());
				}
				if (h.Play()) {
					slots.push_back(ActiveSoundSlot{ d.descID, h, d.volume });
				}
			}
		}

		if (slots.empty()) {
			activeSounds_.erase(refID);
		}
		UpdateActiveLocked();
		return true;
	}

	bool SoundAttachEngine::ApplyToHandle(RE::ObjectRefHandle a_handle)
	{
		auto  ptr = a_handle.get();
		auto* ref = ptr.get();
		return ref ? ApplyToRef(ref) : false;
	}

	void SoundAttachEngine::TestPlaySound(RE::FormID a_descID, RE::ObjectRefHandle a_targetHandle, float a_volume)
	{
		if (a_descID != 0 && a_descID == auditionDescID_.load(std::memory_order_relaxed) && IsTestSoundPlaying()) {
			StopTestSound();
			return;
		}
		StopTestSound();
		auto* am = RE::BSAudioManager::GetSingleton();
		auto* desc = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(a_descID);
		if (!am || !desc) {
			return;
		}
		RE::BSSoundHandle h;
		if (!am->GetSoundHandle(h, desc, 0x1A)) {
			return;
		}
		h.SetVolume(std::clamp(a_volume, 0.0f, 3.0f));
		if (auto targetPtr = a_targetHandle.get(); targetPtr) {
			if (auto* n3d = targetPtr->Get3D(); n3d) {
				h.SetObjectToFollow(n3d);
			} else {
				h.SetPosition(targetPtr->GetPosition());
			}
		} else if (auto* pc = RE::PlayerCharacter::GetSingleton(); pc) {
			h.SetPosition(pc->GetPosition());
		}
		if (h.Play()) {
			auditionHandle_ = h;
			auditionDescID_.store(a_descID, std::memory_order_relaxed);
		}
	}

	void SoundAttachEngine::StopTestSound()
	{
		if (auditionHandle_.IsValid() || auditionHandle_.IsPlaying()) {
			auditionHandle_.Stop();
		}
		auditionHandle_ = RE::BSSoundHandle{};
		auditionDescID_.store(0, std::memory_order_relaxed);
	}

	bool SoundAttachEngine::IsTestSoundPlaying() const
	{
		return auditionHandle_.IsValid() && auditionHandle_.IsPlaying();
	}

	RE::FormID SoundAttachEngine::GetAuditionSoundID() const
	{
		const RE::FormID id = auditionDescID_.load(std::memory_order_relaxed);
		return (id != 0 && IsTestSoundPlaying()) ? id : 0;
	}

	void SoundAttachEngine::OnHygieneAndConditionTick()
	{
		std::unordered_set<RE::FormID> toCheck;
		{
			std::shared_lock lock(mutex_);
			for (const auto& [id, vec] : activeSounds_) {
				toCheck.insert(id);
			}
			for (const auto id : trackedCondRefs_) {
				toCheck.insert(id);
			}
			for (const auto& [id, sound] : muted_) {
				toCheck.insert(id);
			}
		}

		for (const auto id : toCheck) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
			if (!IsPlaced(ref)) {
				std::unique_lock lock(mutex_);
				StopRefSoundsLocked(id);
				muted_.erase(id);
				UpdateActiveLocked();
			} else {
				ApplyToRef(ref);
			}
		}
	}

	void SoundAttachEngine::StopAllSounds()
	{
		StopTestSound();
		std::unique_lock lock(mutex_);
		for (auto& [refID, slots] : activeSounds_) {
			for (auto& s : slots) {
				if (s.handle.IsValid() || s.handle.IsPlaying()) {
					s.handle.Stop();
				}
			}
		}
		for (const auto& [refID, soundID] : muted_) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(refID);
			auto* extra = ref ? ref->extraList.GetByType<RE::ExtraSound>() : nullptr;
			if (extra && extra->handle.IsValid() && extra->handle.soundID == soundID) {
				extra->handle.SetVolume(1.0f);
			}
		}
		muted_.clear();
		activeSounds_.clear();
		trackedCondRefs_.clear();
		UpdateActiveLocked();
	}

	void SoundAttachEngine::RefreshAllLoaded()
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes) {
			return;
		}
		std::size_t applied = 0;
		tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (IsPlaced(a_ref) && ApplyToRef(a_ref)) {
				++applied;
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		if (applied > 0) {
			logger::info("[SoundAttachEngine] RefreshAllLoaded: updated {} ref(s).", applied);
		}
	}

	void SoundAttachEngine::RefreshMatchingLoaded(EffectScope a_scope, std::string_view a_key, RE::FormID a_formID)
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes) {
			return;
		}
		const std::string normKey = a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (IsPlaced(a_ref) && RefMatchesRule(a_ref, a_scope, normKey, a_formID)) {
				ApplyToRef(a_ref);
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
	}

	void SoundAttachEngine::SetPreviewRule(RE::FormID a_refID, const SoundRule& a_rule)
	{
		if (a_refID == 0) {
			return;
		}
		std::unique_lock lock(mutex_);
		store_.preview[a_refID] = a_rule;
		RecomputeFastPathLocked();
	}

	void SoundAttachEngine::ClearPreviewRule(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		store_.preview.erase(a_refID);
		RecomputeFastPathLocked();
	}

	void SoundAttachEngine::ClearAllPreviews()
	{
		std::unique_lock lock(mutex_);
		store_.preview.clear();
		RecomputeFastPathLocked();
	}

	std::optional<SoundRule> SoundAttachEngine::GetPreviewRule(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		return store_.FindPreview(a_refID);
	}

	bool SoundAttachEngine::SaveRecord(const SoundRule& a_rule, std::string& a_outMessage)
	{
		SoundRule norm = a_rule;
		norm.key = norm.scope == EffectScope::ModelPath ? NormalizeModelKey(norm.key) : NormalizeSpecKey(norm.key);
		if (norm.key.empty()) {
			a_outMessage = "Sound rule key is empty.";
			return false;
		}
		if (norm.scope != EffectScope::ModelPath && norm.formID == 0) {
			norm.formID = FormUtils::ResolveFormSpec(norm.key);
		}
		if (!norm.HasContent()) {
			// Nothing in it and nothing saved before: there is nothing to remove either.
			if (!FindPersistentRecord(norm.scope, norm.key)) {
				a_outMessage = "Nothing to save: the list is empty and there is no saved rule.";
				logger::info("[Save] {} ({})", a_outMessage, norm.key);
				return true;
			}
			return RemoveRecord(norm.scope, norm.key, a_outMessage);
		}

		{
			std::unique_lock lock(mutex_);
			store_.PutSaved(norm);
			RecomputeFastPathLocked();
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Saved {} 3D sound(s){} ({}) for '{}'.",
			norm.sounds.size(), norm.muteOriginal ? ", own sound silenced" : "", ScopeToString(norm.scope), norm.key);
		logger::info("[SoundAttachEngine] {}", a_outMessage);
		Building::ProjectRules::Changed("sound", static_cast<int>(norm.scope), norm.key, false);
		return true;
	}

	bool SoundAttachEngine::RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage)
	{
		const std::string normKey = a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		bool              removed = false;
		{
			std::unique_lock lock(mutex_);
			removed = store_.EraseSaved(a_scope, normKey);
			RecomputeFastPathLocked();
		}
		if (!removed) {
			a_outMessage = std::format("No saved sound rule for '{}'.", normKey);
			return false;
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Removed sound rule '{}' ({}).", normKey, ScopeToString(a_scope));
		Building::ProjectRules::Changed("sound", static_cast<int>(a_scope), normKey, true);
		return true;
	}

	std::optional<SoundRule> SoundAttachEngine::FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const
	{
		std::shared_lock lock(mutex_);
		return ResolveEffectiveLocked(a_ref);
	}

	std::optional<SoundRule> SoundAttachEngine::FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const
	{
		std::shared_lock lock(mutex_);
		return store_.FindSaved(a_scope, a_key);
	}

	std::vector<SoundRule> SoundAttachEngine::GetAllRecords() const
	{
		std::shared_lock lock(mutex_);
		return store_.AllSaved();
	}

	std::size_t SoundAttachEngine::GetPersistentCount() const
	{
		std::shared_lock lock(mutex_);
		return store_.SavedCount();
	}

	namespace
	{
		HeldRules g_heldRules;
	}

	bool SoundAttachEngine::LoadConfig()
	{
		const auto      path = GetConfigFilePath();
		std::error_code ec;
		if (!std::filesystem::exists(path, ec)) {
			return true;
		}
		std::ifstream ifs(path);
		if (!ifs) {
			return false;
		}
		try {
			nlohmann::json j;
			ifs >> j;
			if (!j.is_object() || !j.contains("sounds") || !j["sounds"].is_array()) {
				ifs.close();
				QuarantineBrokenConfig(path, "unexpected layout");
				return false;
			}
			std::unordered_map<std::string, SoundRule> newRef, newBase, newModel;
			std::size_t                                loaded = 0;

			g_heldRules.Clear();
			for (const auto& item : j["sounds"]) {
				if (!item.is_object()) {
					continue;
				}
				const auto scopeOpt = ScopeFromString(item.value("scope", "reference"));
				if (!scopeOpt) {
					continue;
				}
				SoundRule rec;
				rec.scope = *scopeOpt;
				rec.key = rec.scope == EffectScope::ModelPath ?
							  NormalizeModelKey(item.value("key", std::string{})) :
							  NormalizeSpecKey(item.value("key", std::string{}));
				if (rec.key.empty()) {
					continue;
				}
				if (rec.scope != EffectScope::ModelPath) {
					rec.formID = FormUtils::ResolveFormSpec(rec.key);
					if (rec.formID == 0 && !IsPlacedKey(rec.key)) {
						g_heldRules.Add(item.dump());
						continue;
					}
				}
				rec.displayName = item.value("displayName", rec.key);
				rec.enabled = item.value("enabled", true);
				rec.muteOriginal = item.value("muteOriginal", false);
				if (item.contains("entries") && item["entries"].is_array()) {
					for (const auto& sj : item["entries"]) {
						if (sj.is_object()) {
							auto att = ParseSoundAttachmentJson(sj);
							if (!att.soundSpec.empty() && att.soundFormID != 0) {
								if (att.soundName.starts_with("0x")) {
									if (const auto* d = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(att.soundFormID); d) {
										const auto resolvedName = FormUtils::GetDisplayName(d);
										if (!resolvedName.empty() && !resolvedName.starts_with("0x")) {
											att.soundName = resolvedName;
										}
									}
								}
								rec.sounds.push_back(std::move(att));
							}
						}
					}
				}
				if (!rec.HasContent()) {
					continue;
				}
				switch (rec.scope) {
				case EffectScope::Reference: newRef[rec.key] = std::move(rec); break;
				case EffectScope::BaseForm: newBase[rec.key] = std::move(rec); break;
				case EffectScope::ModelPath: newModel[rec.key] = std::move(rec); break;
				}
				++loaded;
			}

			{
				std::unique_lock lock(mutex_);
				store_.ReplaceSaved(std::move(newRef), std::move(newBase), std::move(newModel));
				RecomputeFastPathLocked();
			}
			logger::info("[SoundAttachEngine] Loaded '{}': {} sound rule(s).", FormUtils::PathToUtf8(path), loaded);
			if (const auto held = g_heldRules.Count(); held > 0) {
				logger::warn("[SoundAttachEngine] {} rule(s) kept on hold: their plugin is not loaded. They stay in the file and apply again once it is.", held);
			}
			return true;
		} catch (const std::exception& e) {
			logger::error("[SoundAttachEngine] Parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
			ifs.close();
			QuarantineBrokenConfig(path, e.what());
			return false;
		}
	}

	bool SoundAttachEngine::SaveConfig(std::string& a_outMessage)
	{
		const auto     all = GetAllRecords();
		nlohmann::json root;
		root["version"] = 1;
		root["sounds"] = nlohmann::json::array();

		for (const auto& rec : all) {
			nlohmann::json item;
			item["scope"] = ScopeToString(rec.scope);
			item["key"] = rec.key;
			item["displayName"] = rec.displayName;
			item["enabled"] = rec.enabled;
			if (rec.muteOriginal) {
				item["muteOriginal"] = true;
			}
			item["entries"] = nlohmann::json::array();
			for (const auto& s : rec.sounds) {
				item["entries"].push_back(SerializeSoundAttachmentJson(s));
			}
			root["sounds"].push_back(std::move(item));
		}

		for (const auto& held : g_heldRules.Snapshot()) {
			try {
				root["sounds"].push_back(nlohmann::json::parse(held));
			} catch (...) {
			}
		}

		return WriteTextAtomicWithBackup(
			GetConfigFilePath(),
			GetKryptonBackupDir(),
			"Krypton_Sounds",
			root.dump(2),
			a_outMessage);
	}

	nlohmann::json SoundAttachEngine::ItemToJson(const SoundAttachment& a_item) { return SerializeSoundAttachmentJson(a_item); }
	SoundAttachment SoundAttachEngine::ItemFromJson(const nlohmann::json& a_j) { return ParseSoundAttachmentJson(a_j); }

	void SoundAttachEngine::SetModRules(std::vector<SoundRule> a_rules)
	{
		std::unique_lock lock(mutex_);
		store_.ReplaceMods(std::move(a_rules));
		RecomputeFastPathLocked();
	}
}
