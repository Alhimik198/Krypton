#include "Runtime/EffectShaderEngine.h"

#include "Utils/FormUtils.h"

#include <RE/P/ProcessLists.h>
#include <RE/S/ShaderReferenceEffect.h>
#include <nlohmann/json.hpp>

namespace Krypton::Runtime
{
	namespace
	{
		std::string ClassifyShaderCategory(std::string_view a_edidLower)
		{
			if (a_edidLower.find("fire") != std::string::npos || a_edidLower.find("flame") != std::string::npos ||
				a_edidLower.find("burn") != std::string::npos || a_edidLower.find("ember") != std::string::npos) {
				return "Fire";
			}
			if (a_edidLower.find("frost") != std::string::npos || a_edidLower.find("ice") != std::string::npos ||
				a_edidLower.find("cold") != std::string::npos || a_edidLower.find("snow") != std::string::npos) {
				return "Frost";
			}
			if (a_edidLower.find("shock") != std::string::npos || a_edidLower.find("lightn") != std::string::npos ||
				a_edidLower.find("spark") != std::string::npos) {
				return "Shock";
			}
			if (a_edidLower.find("ghost") != std::string::npos || a_edidLower.find("ethereal") != std::string::npos ||
				a_edidLower.find("spirit") != std::string::npos || a_edidLower.find("spectral") != std::string::npos) {
				return "Ghost";
			}
			if (a_edidLower.find("dark") != std::string::npos || a_edidLower.find("poison") != std::string::npos ||
				a_edidLower.find("shadow") != std::string::npos || a_edidLower.find("daedr") != std::string::npos) {
				return "Dark";
			}
			if (a_edidLower.find("mag") != std::string::npos || a_edidLower.find("ench") != std::string::npos ||
				a_edidLower.find("soul") != std::string::npos || a_edidLower.find("ward") != std::string::npos ||
				a_edidLower.find("dragon") != std::string::npos || a_edidLower.find("glow") != std::string::npos) {
				return "Magic";
			}
			return "Other";
		}

		EffectShaderEntry ParseShaderEntryJson(const nlohmann::json& a_j)
		{
			EffectShaderEntry e;
			e.shaderSpec = NormalizeSpecKey(a_j.value("shaderSpec", std::string{}));
			e.shaderName = a_j.value("shaderName", e.shaderSpec);
			e.shaderFormID = e.shaderSpec.empty() ? 0 : FormUtils::ResolveFormSpec(e.shaderSpec);
			e.condition.mode = ConditionModeFromString(a_j.value("condition", "always"));
			e.condition.startHour = a_j.value("startHour", 19.0f);
			e.condition.endHour = a_j.value("endHour", 6.0f);
			e.enabled = a_j.value("enabled", true);
			return e;
		}

		nlohmann::json SerializeShaderEntryJson(const EffectShaderEntry& a_e)
		{
			nlohmann::json obj;
			obj["shaderSpec"] = a_e.shaderSpec;
			obj["shaderName"] = a_e.shaderName;
			obj["condition"] = ConditionModeToString(a_e.condition.mode);
			if (a_e.condition.mode == ConditionMode::CustomHours) {
				obj["startHour"] = a_e.condition.startHour;
				obj["endHour"] = a_e.condition.endHour;
			}
			obj["enabled"] = a_e.enabled;
			return obj;
		}
	}

	EffectShaderEngine* EffectShaderEngine::GetSingleton()
	{
		static EffectShaderEngine instance;
		return &instance;
	}

	std::filesystem::path EffectShaderEngine::GetConfigFilePath()
	{
		return GetKryptonDataDir() / "Krypton_Shaders.json";
	}

	void EffectShaderEngine::Initialize()
	{
		LoadConfig();
		EnsureCatalogBuilt();
		logger::info("[EffectShaderEngine] Initialized ({} saved shader rule(s), {} catalog entries).",
			GetPersistentCount(), catalog_.size());
	}

	void EffectShaderEngine::EnsureCatalogBuilt()
	{
		if (catalogBuilt_.load(std::memory_order_acquire)) {
			return;
		}
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return;
		}

		std::vector<ShaderCatalogEntry> built;
		const auto&                     arr = dh->GetFormArray<RE::TESEffectShader>();
		built.reserve(arr.size());

		for (const auto* efsh : arr) {
			if (!efsh || efsh->IsDeleted()) {
				continue;
			}
			const auto spec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(efsh));
			if (spec.empty()) {
				continue;
			}
			const auto edid = FormUtils::GetDisplayName(efsh);
			const auto edidLow = FormUtils::ToLower(edid);

			ShaderCatalogEntry entry;
			entry.formID = efsh->GetFormID();
			entry.formSpec = spec;
			entry.editorID = edid;
			entry.plugin = FormUtils::GetPluginName(efsh);
			entry.category = ClassifyShaderCategory(edidLow);
			using F = RE::EffectShaderData::Flags;
			entry.hasFill = !efsh->data.flags.all(F::kDisableTextureShader);
			entry.hasParticles = !efsh->data.flags.all(F::kDisableParticleShader);
			const auto col = entry.hasFill ? efsh->data.fillTextureEffectColorKey1 : efsh->data.edgeEffectColor;
			entry.r = static_cast<float>(col.red) / 255.0f;
			entry.g = static_cast<float>(col.green) / 255.0f;
			entry.b = static_cast<float>(col.blue) / 255.0f;
			built.push_back(std::move(entry));
		}

		std::ranges::sort(built, [](const ShaderCatalogEntry& a, const ShaderCatalogEntry& b) {
			return a.editorID < b.editorID;
		});

		catalog_ = std::move(built);
		catalogBuilt_.store(true, std::memory_order_release);
		logger::info("[EffectShaderEngine] Built TESEffectShader catalog ({} shader forms).", catalog_.size());
	}

	const std::vector<ShaderCatalogEntry>& EffectShaderEngine::GetCatalog()
	{
		static const std::vector<ShaderCatalogEntry> kEmpty;
		if (!catalogBuilt_.load(std::memory_order_acquire)) {
			return kEmpty;
		}
		return catalog_;
	}

	std::vector<ActiveShaderHit> EffectShaderEngine::CollectActiveShaders(RE::TESObjectREFR* a_target, float a_nearbyRadius)
	{
		std::vector<ActiveShaderHit> out;
		auto*                        pl = RE::ProcessLists::GetSingleton();
		if (!pl) {
			return out;
		}

		const auto   origin = a_target ? a_target->GetPosition() :
							  (RE::PlayerCharacter::GetSingleton() ? RE::PlayerCharacter::GetSingleton()->GetPosition() : RE::NiPoint3{});
		const auto   targetID = a_target ? a_target->GetFormID() : 0u;
		std::unordered_set<std::uint64_t> seen;

		pl->ForEachShaderEffect([&](RE::ShaderReferenceEffect* a_eff) -> RE::BSContainer::ForEachResult {
			if (!a_eff || a_eff->finished || !a_eff->effectData) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			auto  refPtr = a_eff->target.get();
			auto* ref = refPtr.get();
			if (!ref) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			const float dist = origin.GetDistance(ref->GetPosition());
			if (ref->GetFormID() != targetID && dist > a_nearbyRadius) {
				return RE::BSContainer::ForEachResult::kContinue;
			}

			const auto key = (static_cast<std::uint64_t>(ref->GetFormID()) << 32) | a_eff->effectData->GetFormID();
			if (!seen.insert(key).second) {
				return RE::BSContainer::ForEachResult::kContinue;
			}

			const auto spec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_eff->effectData));
			if (spec.empty()) {
				return RE::BSContainer::ForEachResult::kContinue;
			}

			ActiveShaderHit hit;
			hit.targetRefID = ref->GetFormID();
			hit.targetName = FormUtils::GetDisplayName(ref->GetBaseObject() ? static_cast<const RE::TESForm*>(ref->GetBaseObject()) : ref);
			hit.shaderFormID = a_eff->effectData->GetFormID();
			hit.formSpec = spec;
			hit.editorID = FormUtils::GetDisplayName(a_eff->effectData);
			hit.plugin = FormUtils::GetPluginName(a_eff->effectData);
			hit.distance = dist;
			out.push_back(std::move(hit));
			return RE::BSContainer::ForEachResult::kContinue;
		});

		std::ranges::sort(out, [targetID](const ActiveShaderHit& a, const ActiveShaderHit& b) {
			const bool aT = a.targetRefID == targetID;
			const bool bT = b.targetRefID == targetID;
			if (aT != bT) {
				return aT > bT;
			}
			return a.distance < b.distance;
		});
		return out;
	}

	void EffectShaderEngine::RecomputeFastPathLocked()
	{
		hasAny_.store(
			!previewByRef_.empty() || !byRefKey_.empty() || !byBaseKey_.empty() || !byModelKey_.empty(),
			std::memory_order_relaxed);

		bool anyCond = false;
		const auto scanMap = [&](const auto& a_map) {
			for (const auto& [k, r] : a_map) {
				if (!r.enabled) {
					continue;
				}
				if (std::ranges::any_of(r.shaders, [](const EffectShaderEntry& s) {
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

	std::optional<EffectShaderRule> EffectShaderEngine::ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const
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

	bool EffectShaderEngine::ShouldApplyToRef(const RE::TESObjectREFR* a_ref) const
	{
		if (!hasAny_.load(std::memory_order_relaxed) || !a_ref) {
			return false;
		}
		std::shared_lock lock(mutex_);
		const auto       eff = ResolveEffectiveLocked(a_ref);
		return eff.has_value() && eff->enabled && !eff->shaders.empty();
	}

	bool EffectShaderEngine::ApplyToRef(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref || a_ref->IsDeleted() || !a_ref->Get3D() || a_ref->IsDisabled()) {
			return false;
		}

		std::optional<EffectShaderRule> effective;
		{
			std::shared_lock lock(mutex_);
			effective = ResolveEffectiveLocked(a_ref);
		}

		std::vector<RE::FormID> desired;
		bool                    hasCond = false;
		if (effective && effective->enabled) {
			for (const auto& s : effective->shaders) {
				if (!s.enabled) {
					continue;
				}
				if (!s.condition.IsUnconditional()) {
					hasCond = true;
				}
				if (!EvaluateCondition(s.condition, a_ref)) {
					continue;
				}
				RE::FormID id = s.shaderFormID;
				if (id == 0 && !s.shaderSpec.empty()) {
					id = FormUtils::ResolveFormSpec(s.shaderSpec);
				}
				if (id != 0 && std::ranges::find(desired, id) == desired.end()) {
					desired.push_back(id);
				}
			}
		}

		const auto              refID = a_ref->GetFormID();
		std::vector<RE::FormID> prevApplied;
		{
			std::unique_lock lock(mutex_);
			if (const auto it = appliedByRef_.find(refID); it != appliedByRef_.end()) {
				prevApplied = it->second;
			}
			if (hasCond) {
				trackedCondRefs_.insert(refID);
			} else {
				trackedCondRefs_.erase(refID);
			}
		}

		if (desired.empty() && prevApplied.empty()) {
			return false;
		}

		// Collect currently live shaders on this target inside ProcessLists
		std::unordered_set<RE::FormID> liveSet;
		const auto                     handle = a_ref->GetHandle();
		if (auto* pl = RE::ProcessLists::GetSingleton(); pl) {
			pl->ForEachShaderEffect([&](RE::ShaderReferenceEffect* a_eff) -> RE::BSContainer::ForEachResult {
				if (!a_eff || a_eff->finished || a_eff->target != handle || !a_eff->effectData) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				const RE::FormID eid = a_eff->effectData->GetFormID();
				const bool       wasAppliedByUs = std::ranges::find(prevApplied, eid) != prevApplied.end();
				const bool       stillWanted = std::ranges::find(desired, eid) != desired.end();
				if (wasAppliedByUs && !stillWanted) {
					a_eff->finished = true;
				} else if (stillWanted) {
					liveSet.insert(eid);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}

		for (const auto id : desired) {
			if (liveSet.contains(id)) {
				continue;
			}
			if (auto* efsh = RE::TESForm::LookupByID<RE::TESEffectShader>(id); efsh) {
				a_ref->ApplyEffectShader(efsh, -1.0f);
			}
		}

		{
			std::unique_lock lock(mutex_);
			if (desired.empty()) {
				appliedByRef_.erase(refID);
			} else {
				appliedByRef_[refID] = std::move(desired);
			}
		}
		return true;
	}

	bool EffectShaderEngine::ApplyToHandle(RE::ObjectRefHandle a_handle)
	{
		auto  ptr = a_handle.get();
		auto* ref = ptr.get();
		return ref ? ApplyToRef(ref) : false;
	}

	void EffectShaderEngine::OnConditionTick()
	{
		if (!hasConditioned_.load(std::memory_order_relaxed)) {
			return;
		}
		std::vector<RE::FormID> refs;
		{
			std::shared_lock lock(mutex_);
			refs.assign(trackedCondRefs_.begin(), trackedCondRefs_.end());
		}
		for (const auto id : refs) {
			if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); ref && ref->Get3D()) {
				ApplyToRef(ref);
			}
		}
	}

	void EffectShaderEngine::ClearRuntimeState()
	{
		std::unique_lock lock(mutex_);
		auditionRefID_ = 0;
		auditionShaderID_.store(0, std::memory_order_relaxed);
		appliedByRef_.clear();
		trackedCondRefs_.clear();
	}

	bool EffectShaderEngine::ShowAudition(RE::TESObjectREFR* a_ref, RE::FormID a_shaderID)
	{
		if (!a_ref || a_shaderID == 0 || !a_ref->Get3D()) {
			StopAudition();
			return false;
		}
		const RE::FormID refID = a_ref->GetFormID();
		{
			std::shared_lock lock(mutex_);
			if (auditionRefID_ == refID && auditionShaderID_.load(std::memory_order_relaxed) == a_shaderID) {
				lock.unlock();
				StopAudition();
				return false;
			}
		}

		StopAudition();

		auto* efsh = RE::TESForm::LookupByID<RE::TESEffectShader>(a_shaderID);
		if (!efsh) {
			return false;
		}
		a_ref->ApplyEffectShader(efsh, -1.0f);

		{
			std::unique_lock lock(mutex_);
			auditionRefID_ = refID;
			auditionShaderID_.store(a_shaderID, std::memory_order_relaxed);
		}
		return true;
	}

	void EffectShaderEngine::StopAudition()
	{
		RE::FormID refID = 0;
		RE::FormID shaderID = 0;
		bool       keepBecauseApplied = false;
		{
			std::unique_lock lock(mutex_);
			refID = auditionRefID_;
			shaderID = auditionShaderID_.exchange(0, std::memory_order_relaxed);
			auditionRefID_ = 0;
			if (refID != 0 && shaderID != 0) {
				if (const auto it = appliedByRef_.find(refID); it != appliedByRef_.end()) {
					keepBecauseApplied = std::ranges::find(it->second, shaderID) != it->second.end();
				}
			}
		}
		if (refID == 0 || shaderID == 0 || keepBecauseApplied) {
			return;
		}
		auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(refID);
		auto* pl = RE::ProcessLists::GetSingleton();
		if (!ref || !pl) {
			return;
		}
		const auto handle = ref->GetHandle();
		pl->ForEachShaderEffect([&](RE::ShaderReferenceEffect* a_eff) -> RE::BSContainer::ForEachResult {
			if (a_eff && !a_eff->finished && a_eff->target == handle &&
				a_eff->effectData && a_eff->effectData->GetFormID() == shaderID) {
				a_eff->finished = true;
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
	}

	RE::FormID EffectShaderEngine::GetAuditionShaderID() const
	{
		return auditionShaderID_.load(std::memory_order_relaxed);
	}

	void EffectShaderEngine::RefreshAllLoaded()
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
			logger::info("[EffectShaderEngine] RefreshAllLoaded: updated {} ref(s).", applied);
		}
	}

	void EffectShaderEngine::RefreshMatchingLoaded(EffectScope a_scope, std::string_view a_key, RE::FormID a_formID)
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

	void EffectShaderEngine::SetPreviewRule(RE::FormID a_refID, const EffectShaderRule& a_rule)
	{
		if (a_refID == 0) {
			return;
		}
		std::unique_lock lock(mutex_);
		previewByRef_[a_refID] = a_rule;
		RecomputeFastPathLocked();
	}

	void EffectShaderEngine::ClearPreviewRule(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		previewByRef_.erase(a_refID);
		RecomputeFastPathLocked();
	}

	void EffectShaderEngine::ClearAllPreviews()
	{
		std::unique_lock lock(mutex_);
		previewByRef_.clear();
		RecomputeFastPathLocked();
	}

	std::optional<EffectShaderRule> EffectShaderEngine::GetPreviewRule(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = previewByRef_.find(a_refID); it != previewByRef_.end()) {
			return it->second;
		}
		return std::nullopt;
	}

	bool EffectShaderEngine::SaveRecord(const EffectShaderRule& a_rule, std::string& a_outMessage)
	{
		EffectShaderRule norm = a_rule;
		norm.key = norm.scope == EffectScope::ModelPath ? NormalizeModelKey(norm.key) : NormalizeSpecKey(norm.key);
		if (norm.key.empty()) {
			a_outMessage = "EffectShader rule key is empty.";
			return false;
		}
		if (norm.scope != EffectScope::ModelPath && norm.formID == 0) {
			norm.formID = FormUtils::ResolveFormSpec(norm.key);
		}
		if (norm.shaders.empty()) {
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
		a_outMessage = std::format("Saved {} EffectShader(s) ({}) for '{}'.",
			norm.shaders.size(), ScopeToString(norm.scope), norm.key);
		logger::info("[EffectShaderEngine] {}", a_outMessage);
		return true;
	}

	bool EffectShaderEngine::RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage)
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
			a_outMessage = std::format("No saved EffectShader rule for '{}'.", normKey);
			return false;
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Removed EffectShader rule '{}' ({}).", normKey, ScopeToString(a_scope));
		return true;
	}

	std::optional<EffectShaderRule> EffectShaderEngine::FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const
	{
		std::shared_lock lock(mutex_);
		return ResolveEffectiveLocked(a_ref);
	}

	std::optional<EffectShaderRule> EffectShaderEngine::FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const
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

	std::vector<EffectShaderRule> EffectShaderEngine::GetAllRecords() const
	{
		std::vector<EffectShaderRule> out;
		{
			std::shared_lock lock(mutex_);
			out.reserve(byRefKey_.size() + byBaseKey_.size() + byModelKey_.size());
			for (const auto& [k, r] : byRefKey_) out.push_back(r);
			for (const auto& [k, r] : byBaseKey_) out.push_back(r);
			for (const auto& [k, r] : byModelKey_) out.push_back(r);
		}
		std::ranges::sort(out, [](const EffectShaderRule& a, const EffectShaderRule& b) {
			return a.scope != b.scope ? static_cast<int>(a.scope) < static_cast<int>(b.scope) : a.key < b.key;
		});
		return out;
	}

	std::size_t EffectShaderEngine::GetPersistentCount() const
	{
		std::shared_lock lock(mutex_);
		return byRefKey_.size() + byBaseKey_.size() + byModelKey_.size();
	}

	bool EffectShaderEngine::LoadConfig()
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
			if (!j.is_object() || !j.contains("shaders") || !j["shaders"].is_array()) {
				return false;
			}
			std::unordered_map<std::string, EffectShaderRule> newRef, newBase, newModel;
			std::size_t                                       loaded = 0;

			for (const auto& item : j["shaders"]) {
				if (!item.is_object()) {
					continue;
				}
				const auto scopeOpt = ScopeFromString(item.value("scope", "reference"));
				if (!scopeOpt) {
					continue;
				}
				EffectShaderRule rec;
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
					for (const auto& ej : item["entries"]) {
						if (ej.is_object()) {
							auto entry = ParseShaderEntryJson(ej);
							if (!entry.shaderSpec.empty() && entry.shaderFormID != 0) {
								rec.shaders.push_back(std::move(entry));
							}
						}
					}
				}
				if (rec.shaders.empty()) {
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
			logger::info("[EffectShaderEngine] Loaded '{}': {} EffectShader rule(s).", FormUtils::PathToUtf8(path), loaded);
			return true;
		} catch (const std::exception& e) {
			logger::error("[EffectShaderEngine] Parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
			return false;
		}
	}

	bool EffectShaderEngine::SaveConfig(std::string& a_outMessage)
	{
		const auto     all = GetAllRecords();
		nlohmann::json root;
		root["version"] = 1;
		root["shaders"] = nlohmann::json::array();

		for (const auto& rec : all) {
			nlohmann::json item;
			item["scope"] = ScopeToString(rec.scope);
			item["key"] = rec.key;
			item["displayName"] = rec.displayName;
			item["enabled"] = rec.enabled;
			item["entries"] = nlohmann::json::array();
			for (const auto& s : rec.shaders) {
				item["entries"].push_back(SerializeShaderEntryJson(s));
			}
			root["shaders"].push_back(std::move(item));
		}

		return WriteTextAtomicWithBackup(
			GetConfigFilePath(),
			GetKryptonBackupDir(),
			"Krypton_Shaders",
			root.dump(2),
			a_outMessage);
	}
}
