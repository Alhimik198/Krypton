#include "Runtime/SoundAttachEngine.h"

#include "Utils/FormUtils.h"

#include <RE/B/BGSSoundCategory.h>
#include <RE/B/BGSSoundDescriptor.h>
#include <RE/B/BGSSoundDescriptorForm.h>
#include <RE/B/BGSStandardSoundDef.h>
#include <RE/B/BSAudioManager.h>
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
			!previewByRef_.empty() || !byRefKey_.empty() || !byBaseKey_.empty() || !byModelKey_.empty(),
			std::memory_order_relaxed);
		hasActiveHandles_.store(!activeSounds_.empty(), std::memory_order_relaxed);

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
		scanMap(previewByRef_);
		if (!anyCond) scanMap(byRefKey_);
		if (!anyCond) scanMap(byBaseKey_);
		if (!anyCond) scanMap(byModelKey_);
		hasConditioned_.store(anyCond, std::memory_order_relaxed);
	}

	std::optional<SoundRule> SoundAttachEngine::ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const
	{
		if (!a_ref) {
			return std::nullopt;
		}
		if (const auto it = previewByRef_.find(a_ref->GetFormID()); it != previewByRef_.end()) {
			return it->second;
		}
		const auto refSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_ref));
		if (!refSpec.empty()) {
			if (const auto it = byRefKey_.find(refSpec); it != byRefKey_.end()) return it->second;
		}
		const auto* base = a_ref->GetBaseObject();
		if (base) {
			const auto baseSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(base));
			if (!baseSpec.empty()) {
				if (const auto it = byBaseKey_.find(baseSpec); it != byBaseKey_.end()) return it->second;
			}
			const auto modelKey = NormalizeModelKey(FormUtils::GetModelPath(base));
			if (!modelKey.empty()) {
				if (const auto it = byModelKey_.find(modelKey); it != byModelKey_.end()) return it->second;
			}
		}
		return std::nullopt;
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
		hasActiveHandles_.store(!activeSounds_.empty(), std::memory_order_relaxed);
	}

	bool SoundAttachEngine::ShouldApplyToRef(const RE::TESObjectREFR* a_ref) const
	{
		if (!hasAny_.load(std::memory_order_relaxed) || !a_ref) {
			return false;
		}
		std::shared_lock lock(mutex_);
		const auto       eff = ResolveEffectiveLocked(a_ref);
		return eff.has_value() && eff->enabled && !eff->sounds.empty();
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
		if (root3D && !a_ref->IsDisabled() && effective && effective->enabled) {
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
		if (hasCond) {
			trackedCondRefs_.insert(refID);
		} else {
			trackedCondRefs_.erase(refID);
		}
		auto&            slots = activeSounds_[refID];

		if (desired.empty()) {
			if (slots.empty()) {
				activeSounds_.erase(refID);
				hasActiveHandles_.store(!activeSounds_.empty(), std::memory_order_relaxed);
				return false;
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
			if (am->BuildSoundDataFromDescriptor(h, desc, 0x1A)) {
				h.SetVolume(d.volume);
				h.SetObjectToFollow(root3D);
				if (h.Play()) {
					slots.push_back(ActiveSoundSlot{ d.descID, h, d.volume });
				}
			}
		}

		if (slots.empty()) {
			activeSounds_.erase(refID);
		}
		hasActiveHandles_.store(!activeSounds_.empty(), std::memory_order_relaxed);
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
		if (!am->BuildSoundDataFromDescriptor(h, desc, 0x1A)) {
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
		}

		for (const auto id : toCheck) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
			if (!ref || !ref->Get3D() || ref->IsDisabled()) {
				std::unique_lock lock(mutex_);
				StopRefSoundsLocked(id);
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
		activeSounds_.clear();
		trackedCondRefs_.clear();
		hasActiveHandles_.store(false, std::memory_order_relaxed);
	}

	void SoundAttachEngine::RefreshAllLoaded()
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes) {
			return;
		}
		std::size_t applied = 0;
		tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
			if (a_ref && a_ref->Get3D() && ApplyToRef(a_ref)) {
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
			if (a_ref && a_ref->Get3D() && RefMatchesRule(a_ref, a_scope, normKey, a_formID)) {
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
		previewByRef_[a_refID] = a_rule;
		RecomputeFastPathLocked();
	}

	void SoundAttachEngine::ClearPreviewRule(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		previewByRef_.erase(a_refID);
		RecomputeFastPathLocked();
	}

	void SoundAttachEngine::ClearAllPreviews()
	{
		std::unique_lock lock(mutex_);
		previewByRef_.clear();
		RecomputeFastPathLocked();
	}

	std::optional<SoundRule> SoundAttachEngine::GetPreviewRule(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = previewByRef_.find(a_refID); it != previewByRef_.end()) {
			return it->second;
		}
		return std::nullopt;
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
		if (norm.sounds.empty()) {
			return RemoveRecord(norm.scope, norm.key, a_outMessage);
		}

		{
			std::unique_lock lock(mutex_);
			switch (norm.scope) {
			case EffectScope::Reference: byRefKey_[norm.key] = norm; break;
			case EffectScope::BaseForm: byBaseKey_[norm.key] = norm; break;
			case EffectScope::ModelPath: byModelKey_[norm.key] = norm; break;
			}
			RecomputeFastPathLocked();
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Saved {} 3D sound(s) ({}) for '{}'.",
			norm.sounds.size(), ScopeToString(norm.scope), norm.key);
		logger::info("[SoundAttachEngine] {}", a_outMessage);
		return true;
	}

	bool SoundAttachEngine::RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage)
	{
		const std::string normKey = a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		bool              removed = false;
		{
			std::unique_lock lock(mutex_);
			switch (a_scope) {
			case EffectScope::Reference: removed = byRefKey_.erase(normKey) > 0; break;
			case EffectScope::BaseForm: removed = byBaseKey_.erase(normKey) > 0; break;
			case EffectScope::ModelPath: removed = byModelKey_.erase(normKey) > 0; break;
			}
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
		return true;
	}

	std::optional<SoundRule> SoundAttachEngine::FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const
	{
		std::shared_lock lock(mutex_);
		return ResolveEffectiveLocked(a_ref);
	}

	std::optional<SoundRule> SoundAttachEngine::FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const
	{
		const std::string normKey = a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		std::shared_lock  lock(mutex_);
		switch (a_scope) {
		case EffectScope::Reference:
			if (const auto it = byRefKey_.find(normKey); it != byRefKey_.end()) return it->second;
			break;
		case EffectScope::BaseForm:
			if (const auto it = byBaseKey_.find(normKey); it != byBaseKey_.end()) return it->second;
			break;
		case EffectScope::ModelPath:
			if (const auto it = byModelKey_.find(normKey); it != byModelKey_.end()) return it->second;
			break;
		}
		return std::nullopt;
	}

	std::vector<SoundRule> SoundAttachEngine::GetAllRecords() const
	{
		std::vector<SoundRule> out;
		{
			std::shared_lock lock(mutex_);
			out.reserve(byRefKey_.size() + byBaseKey_.size() + byModelKey_.size());
			for (const auto& [k, r] : byRefKey_) out.push_back(r);
			for (const auto& [k, r] : byBaseKey_) out.push_back(r);
			for (const auto& [k, r] : byModelKey_) out.push_back(r);
		}
		std::ranges::sort(out, [](const SoundRule& a, const SoundRule& b) {
			return a.scope != b.scope ? static_cast<int>(a.scope) < static_cast<int>(b.scope) : a.key < b.key;
		});
		return out;
	}

	std::size_t SoundAttachEngine::GetPersistentCount() const
	{
		std::shared_lock lock(mutex_);
		return byRefKey_.size() + byBaseKey_.size() + byModelKey_.size();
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
				return false;
			}
			std::unordered_map<std::string, SoundRule> newRef, newBase, newModel;
			std::size_t                                loaded = 0;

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
					if (rec.formID == 0) {
						continue;
					}
				}
				rec.displayName = item.value("displayName", rec.key);
				rec.enabled = item.value("enabled", true);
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
				if (rec.sounds.empty()) {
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
				byRefKey_ = std::move(newRef);
				byBaseKey_ = std::move(newBase);
				byModelKey_ = std::move(newModel);
				RecomputeFastPathLocked();
			}
			logger::info("[SoundAttachEngine] Loaded '{}': {} sound rule(s).", FormUtils::PathToUtf8(path), loaded);
			return true;
		} catch (const std::exception& e) {
			logger::error("[SoundAttachEngine] Parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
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
			item["entries"] = nlohmann::json::array();
			for (const auto& s : rec.sounds) {
				item["entries"].push_back(SerializeSoundAttachmentJson(s));
			}
			root["sounds"].push_back(std::move(item));
		}

		return WriteTextAtomicWithBackup(
			GetConfigFilePath(),
			GetKryptonBackupDir(),
			"Krypton_Sounds",
			root.dump(2),
			a_outMessage);
	}
}
