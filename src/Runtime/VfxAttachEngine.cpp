#include "Runtime/VfxAttachEngine.h"

#include "Assets/MeshVariantResolver.h"
#include "MO2/ModIndex.h"
#include "Runtime/ModelSwapEngine.h"
#include "Utils/FormUtils.h"

#include <RE/B/BSModelDB.h>
#include <RE/B/BSVisit.h>
#include <nlohmann/json.hpp>

#include <charconv>

namespace Krypton::Runtime
{
	namespace
	{
		constexpr std::string_view kSlotPrefix = "Krypton_Vfx_";
		constexpr std::string_view kTagPrefix = "VfxTag:";

		RE::NiAVObject* FindDirectChildByName(RE::NiNode* a_parent, std::string_view a_name)
		{
			if (!a_parent) {
				return nullptr;
			}
			for (const auto& ch : a_parent->GetChildren()) {
				if (ch && ch->name.c_str() && a_name == ch->name.c_str()) {
					return ch.get();
				}
			}
			return nullptr;
		}

		std::string ExtractSlotTag(RE::NiNode* a_slotNode)
		{
			if (!a_slotNode) {
				return {};
			}
			for (const auto& ch : a_slotNode->GetChildren()) {
				if (ch && ch->name.c_str()) {
					const std::string_view nm{ ch->name.c_str() };
					if (nm.starts_with(kTagPrefix)) {
						return std::string(nm.substr(kTagPrefix.size()));
					}
				}
			}
			return {};
		}

		void StripCollisionRecursive(RE::NiAVObject* a_root)
		{
			if (!a_root) {
				return;
			}
			RE::BSVisit::TraverseScenegraphObjects(a_root, [](RE::NiAVObject* a_obj) -> RE::BSVisit::BSVisitControl {
				a_obj->collisionObject.reset();
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		RE::NiNode* WrapClonedPrototype(RE::NiNode* a_proto, std::string_view a_nodeName, std::string_view a_tag)
		{
			if (!a_proto) {
				return nullptr;
			}
			RE::NiAVObject* cloned = a_proto->Clone();
			if (!cloned) {
				return nullptr;
			}
			StripCollisionRecursive(cloned);

			auto* slotNode = RE::NiNode::Create();
			auto* tagNode = RE::NiNode::Create();
			if (!slotNode || !tagNode) {
				return nullptr;
			}
			slotNode->name = a_nodeName;
			tagNode->name = a_tag;
			tagNode->AttachChild(cloned, true);
			slotNode->AttachChild(tagNode, true);
			return slotNode;
		}

		VfxAttachment ParseAttachmentJson(const nlohmann::json& a_j, std::size_t a_idx)
		{
			VfxAttachment a;
			a.nifPath = NormalizeModelKey(a_j.value("nifPath", std::string{}));
			a.name = a_j.value("name", std::format("FX {}", a_idx + 1));
			if (a_j.contains("offset") && a_j["offset"].is_array() && a_j["offset"].size() >= 3) {
				a.offsetX = a_j["offset"][0].get<float>();
				a.offsetY = a_j["offset"][1].get<float>();
				a.offsetZ = a_j["offset"][2].get<float>();
			}
			if (a_j.contains("rot") && a_j["rot"].is_array() && a_j["rot"].size() >= 3) {
				a.rotX = a_j["rot"][0].get<float>();
				a.rotY = a_j["rot"][1].get<float>();
				a.rotZ = a_j["rot"][2].get<float>();
			}
			a.scale = a_j.value("scale", 1.0f);
			a.condition.mode = ConditionModeFromString(a_j.value("condition", "always"));
			a.condition.startHour = a_j.value("startHour", 19.0f);
			a.condition.endHour = a_j.value("endHour", 6.0f);
			a.enabled = a_j.value("enabled", true);
			return a;
		}

		nlohmann::json SerializeAttachmentJson(const VfxAttachment& a_a)
		{
			nlohmann::json obj;
			obj["name"] = a_a.name;
			obj["nifPath"] = a_a.nifPath;
			obj["offset"] = { a_a.offsetX, a_a.offsetY, a_a.offsetZ };
			obj["rot"] = { a_a.rotX, a_a.rotY, a_a.rotZ };
			obj["scale"] = a_a.scale;
			obj["condition"] = ConditionModeToString(a_a.condition.mode);
			if (a_a.condition.mode == ConditionMode::CustomHours) {
				obj["startHour"] = a_a.condition.startHour;
				obj["endHour"] = a_a.condition.endHour;
			}
			obj["enabled"] = a_a.enabled;
			return obj;
		}
	}

	VfxAttachEngine* VfxAttachEngine::GetSingleton()
	{
		static VfxAttachEngine instance;
		return &instance;
	}

	std::filesystem::path VfxAttachEngine::GetConfigFilePath()
	{
		return GetKryptonDataDir() / "Krypton_Vfx.json";
	}

	void VfxAttachEngine::Initialize()
	{
		LoadConfig();
		logger::info("[VfxAttachEngine] Initialized ({} saved VFX rule(s)).", GetPersistentCount());
	}

	void VfxAttachEngine::RecomputeFastPathLocked()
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
				if (std::ranges::any_of(r.attachments, [](const VfxAttachment& a) {
						return a.enabled && !a.condition.IsUnconditional();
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

	std::optional<VfxRule> VfxAttachEngine::ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const
	{
		if (!a_ref) {
			return std::nullopt;
		}
		if (const auto it = previewByRef_.find(a_ref->GetFormID()); it != previewByRef_.end()) {
			return it->second;
		}
		const auto refSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(a_ref));
		if (!refSpec.empty()) {
			if (const auto it = byRefKey_.find(refSpec); it != byRefKey_.end()) {
				return it->second;
			}
		}
		const auto* base = a_ref->GetBaseObject();
		if (base) {
			const auto baseSpec = NormalizeSpecKey(FormUtils::FormatBosFormSpec(base));
			if (!baseSpec.empty()) {
				if (const auto it = byBaseKey_.find(baseSpec); it != byBaseKey_.end()) {
					return it->second;
				}
			}
			const auto modelKey = NormalizeModelKey(FormUtils::GetModelPath(base));
			if (!modelKey.empty()) {
				if (const auto it = byModelKey_.find(modelKey); it != byModelKey_.end()) {
					return it->second;
				}
			}
		}
		return std::nullopt;
	}

	RE::NiPointer<RE::NiNode> VfxAttachEngine::LoadPrototype(std::string_view a_normNif)
	{
		const std::string key = NormalizeModelKey(a_normNif);
		if (key.empty()) {
			return {};
		}
		{
			std::shared_lock lock(mutex_);
			if (const auto it = protoCache_.find(key); it != protoCache_.end()) {
				return it->second;
			}
			if (const auto it = protoFailedAt_.find(key);
				it != protoFailedAt_.end() && std::chrono::steady_clock::now() - it->second < std::chrono::seconds(30)) {
				return {};
			}
		}

		// Register if present as an unindexed loose file under Data\meshes\ first
		std::error_code ec;
		const auto      looseFull = std::filesystem::path{ "Data" } / "meshes" / std::filesystem::path(key);
		if (std::filesystem::is_regular_file(looseFull, ec)) {
			std::string regErr;
			ModelSwapEngine::RegisterLooseAsset(key, &regErr);
		}

		RE::NiPointer<RE::NiNode>         proto;
		RE::BSModelDB::DBTraits::ArgsType args{};
		auto                              err = RE::BSModelDB::Demand(key.c_str(), proto, args);

		// Fallback: resolve via MO2/BSA MeshVariantResolver & materialize to preview if needed
		if ((err != RE::BSResource::ErrorCode::kNone || !proto) && !std::filesystem::is_regular_file(looseFull, ec)) {
			auto variants = Assets::MeshVariantResolver::GetSingleton()->Resolve(key);
			if (!variants.empty()) {
				std::string extErr;
				std::string regErr;
				if (Assets::MeshVariantResolver::GetSingleton()->Materialize(variants.front(), true, extErr) &&
					!variants.front().modelPath.empty()) {
					ModelSwapEngine::RegisterLooseAsset(variants.front().modelPath, &regErr);
					err = RE::BSModelDB::Demand(variants.front().modelPath.c_str(), proto, args);
				}
			}
		}

		if (err != RE::BSResource::ErrorCode::kNone || !proto) {
			logger::warn("[VfxAttachEngine] Failed loading FX NIF '{}' (err={}, node={}); next retry in 30 s.",
				key, static_cast<int>(err), proto != nullptr);
			std::unique_lock lock(mutex_);
			protoFailedAt_[key] = std::chrono::steady_clock::now();
			return {};
		}

		std::unique_lock lock(mutex_);
		protoFailedAt_.erase(key);
		protoCache_[key] = proto;
		return proto;
	}

	bool VfxAttachEngine::ShouldAttachToRef(const RE::TESObjectREFR* a_ref) const
	{
		if (!hasAny_.load(std::memory_order_relaxed) || !a_ref) {
			return false;
		}
		std::shared_lock lock(mutex_);
		const auto       eff = ResolveEffectiveLocked(a_ref);
		return eff.has_value() && eff->enabled && !eff->attachments.empty();
	}

	bool VfxAttachEngine::ApplyToRef(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref || a_ref->IsDeleted()) {
			return false;
		}
		auto* root3D = a_ref->Get3D();
		auto* rootNode = root3D ? root3D->AsNode() : nullptr;
		if (!rootNode) {
			return false;
		}

		std::optional<VfxRule> effective;
		{
			std::shared_lock lock(mutex_);
			effective = ResolveEffectiveLocked(a_ref);
		}

		const RE::FormID refID = a_ref->GetFormID();
		RE::NiAVObject*  containerObj = FindDirectChildByName(rootNode, kVfxRootName);
		RE::NiNode*      container = containerObj ? containerObj->AsNode() : nullptr;

		if (!effective || !effective->enabled || effective->attachments.empty()) {
			{
				std::unique_lock lock(mutex_);
				trackedCondRefs_.erase(refID);
			}
			if (containerObj) {
				rootNode->DetachChild(containerObj);
				RE::NiUpdateData ud{};
				ud.flags = RE::NiUpdateData::Flag::kDirty;
				rootNode->Update(ud);
				return true;
			}
			return false;
		}

		if (!container) {
			container = RE::NiNode::Create();
			if (!container) {
				return false;
			}
			container->name = kVfxRootName;
			rootNode->AttachChild(container, true);
		}

		std::vector<RE::NiAVObject*> toDetach;
		for (const auto& ch : container->GetChildren()) {
			if (!ch) {
				continue;
			}
			const char* nm = ch->name.c_str();
			if (!nm || !std::string_view(nm).starts_with(kSlotPrefix)) {
				toDetach.push_back(ch.get());
				continue;
			}
			const auto tail = std::string_view(nm).substr(kSlotPrefix.size());
			std::size_t idx = static_cast<std::size_t>(-1);
			const auto [ptr, ec] = std::from_chars(tail.data(), tail.data() + tail.size(), idx);
			if (ec != std::errc() || ptr != tail.data() + tail.size() || idx >= effective->attachments.size()) {
				toDetach.push_back(ch.get());
			}
		}
		for (auto* stale : toDetach) {
			container->DetachChild(stale);
		}

		bool hasCond = false;
		for (std::size_t i = 0; i < effective->attachments.size(); ++i) {
			const auto&       att = effective->attachments[i];
			const std::string slotName = std::format("{}{}", kSlotPrefix, i);
			const std::string normPath = NormalizeModelKey(att.nifPath);
			if (att.enabled && !att.condition.IsUnconditional()) {
				hasCond = true;
			}

			RE::NiAVObject* existingObj = FindDirectChildByName(container, slotName);
			RE::NiNode*     slotNode = existingObj ? existingObj->AsNode() : nullptr;

			if (slotNode && ExtractSlotTag(slotNode) != normPath) {
				container->DetachChild(slotNode);
				slotNode = nullptr;
			}

			if (!slotNode) {
				auto proto = LoadPrototype(normPath);
				slotNode = WrapClonedPrototype(proto.get(), slotName, std::format("{}{}", kTagPrefix, normPath));
				if (!slotNode) {
					continue;
				}
				container->AttachChild(slotNode, true);
			}

			slotNode->local.translate = RE::NiPoint3(att.offsetX, att.offsetY, att.offsetZ);
			slotNode->local.rotate.SetEulerAnglesXYZ(
				RE::deg_to_rad(att.rotX),
				RE::deg_to_rad(att.rotY),
				RE::deg_to_rad(att.rotZ));
			slotNode->local.scale = std::clamp(att.scale, 0.02f, 25.0f);

			const bool condOk = att.enabled && EvaluateCondition(att.condition, a_ref);
			slotNode->SetAppCulled(!condOk);
		}

		{
			std::unique_lock lock(mutex_);
			if (hasCond) {
				trackedCondRefs_.insert(refID);
			} else {
				trackedCondRefs_.erase(refID);
			}
		}

		RE::NiUpdateData ud{};
		ud.flags = RE::NiUpdateData::Flag::kDirty;
		rootNode->Update(ud);
		return true;
	}

	bool VfxAttachEngine::ApplyToHandle(RE::ObjectRefHandle a_handle)
	{
		auto  ptr = a_handle.get();
		auto* ref = ptr.get();
		return ref ? ApplyToRef(ref) : false;
	}

	void VfxAttachEngine::OnConditionTick()
	{
		if (!hasConditioned_.load(std::memory_order_relaxed)) {
			return;
		}
		std::vector<RE::FormID> refs;
		{
			std::shared_lock lock(mutex_);
			refs.assign(trackedCondRefs_.begin(), trackedCondRefs_.end());
		}
		for (const auto refID : refs) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(refID);
			auto* root3D = ref ? ref->Get3D() : nullptr;
			auto* rootNode = root3D ? root3D->AsNode() : nullptr;
			if (!ref || !rootNode) {
				continue;
			}
			RE::NiAVObject* containerObj = FindDirectChildByName(rootNode, kVfxRootName);
			RE::NiNode*     container = containerObj ? containerObj->AsNode() : nullptr;
			if (!container) {
				continue;
			}
			std::optional<VfxRule> eff;
			{
				std::shared_lock lock(mutex_);
				eff = ResolveEffectiveLocked(ref);
			}
			if (!eff) {
				continue;
			}
			for (std::size_t i = 0; i < eff->attachments.size(); ++i) {
				const auto& att = eff->attachments[i];
				if (att.condition.IsUnconditional()) {
					continue;
				}
				const std::string slotName = std::format("{}{}", kSlotPrefix, i);
				if (auto* slot = FindDirectChildByName(container, slotName); slot) {
					const bool wantVisible = eff->enabled && att.enabled && EvaluateCondition(att.condition, ref);
					if (slot->GetAppCulled() == wantVisible) {
						slot->SetAppCulled(!wantVisible);
					}
				}
			}
		}
	}

	void VfxAttachEngine::ClearTrackedRefs()
	{
		std::unique_lock lock(mutex_);
		auditionRefID_ = 0;
		auditionNifPath_.clear();
		trackedCondRefs_.clear();
	}

	bool VfxAttachEngine::ShowAudition(RE::TESObjectREFR* a_ref, std::string_view a_nifPath)
	{
		if (!a_ref) {
			StopAudition();
			return false;
		}
		auto* root3D = a_ref->Get3D();
		auto* rootNode = root3D ? root3D->AsNode() : nullptr;
		if (!rootNode) {
			return false;
		}

		const std::string normPath = NormalizeModelKey(a_nifPath);
		if (normPath.empty()) {
			StopAudition();
			return false;
		}

		{
			std::shared_lock lock(mutex_);
			if (auditionRefID_ == a_ref->GetFormID() && auditionNifPath_ == normPath &&
				FindDirectChildByName(rootNode, kAuditionNodeName) != nullptr) {
				lock.unlock();
				StopAudition();
				return false;
			}
		}

		StopAudition();

		auto proto = LoadPrototype(normPath);
		auto* audNode = WrapClonedPrototype(proto.get(), kAuditionNodeName, std::format("{}{}", kTagPrefix, normPath));
		if (!audNode) {
			return false;
		}

		audNode->local.translate = RE::NiPoint3(0.0f, 0.0f, 15.0f);
		audNode->local.scale = 1.0f;
		rootNode->AttachChild(audNode, true);

		RE::NiUpdateData ud{};
		ud.flags = RE::NiUpdateData::Flag::kDirty;
		rootNode->Update(ud);

		{
			std::unique_lock lock(mutex_);
			auditionRefID_ = a_ref->GetFormID();
			auditionNifPath_ = normPath;
		}
		return true;
	}

	void VfxAttachEngine::StopAudition()
	{
		RE::FormID prevID = 0;
		{
			std::unique_lock lock(mutex_);
			prevID = auditionRefID_;
			auditionRefID_ = 0;
			auditionNifPath_.clear();
		}
		if (prevID == 0) {
			return;
		}
		auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(prevID);
		auto* root3D = ref ? ref->Get3D() : nullptr;
		auto* rootNode = root3D ? root3D->AsNode() : nullptr;
		if (!rootNode) {
			return;
		}
		if (auto* audObj = FindDirectChildByName(rootNode, kAuditionNodeName); audObj) {
			rootNode->DetachChild(audObj);
			RE::NiUpdateData ud{};
			ud.flags = RE::NiUpdateData::Flag::kDirty;
			rootNode->Update(ud);
		}
	}

	std::string VfxAttachEngine::GetAuditionNifPath() const
	{
		std::shared_lock lock(mutex_);
		return auditionNifPath_;
	}

	void VfxAttachEngine::RefreshAllLoaded()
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
			logger::info("[VfxAttachEngine] RefreshAllLoaded: updated {} ref(s).", applied);
		}
	}

	void VfxAttachEngine::RefreshMatchingLoaded(EffectScope a_scope, std::string_view a_key, RE::FormID a_formID)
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

	void VfxAttachEngine::SetPreviewRule(RE::FormID a_refID, const VfxRule& a_rule)
	{
		if (a_refID == 0) {
			return;
		}
		std::unique_lock lock(mutex_);
		previewByRef_[a_refID] = a_rule;
		RecomputeFastPathLocked();
	}

	void VfxAttachEngine::ClearPreviewRule(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		previewByRef_.erase(a_refID);
		RecomputeFastPathLocked();
	}

	void VfxAttachEngine::ClearAllPreviews()
	{
		std::unique_lock lock(mutex_);
		previewByRef_.clear();
		RecomputeFastPathLocked();
	}

	std::optional<VfxRule> VfxAttachEngine::GetPreviewRule(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		if (const auto it = previewByRef_.find(a_refID); it != previewByRef_.end()) {
			return it->second;
		}
		return std::nullopt;
	}

	bool VfxAttachEngine::SaveRecord(const VfxRule& a_rule, std::string& a_outMessage)
	{
		VfxRule norm = a_rule;
		norm.key = norm.scope == EffectScope::ModelPath ? NormalizeModelKey(norm.key) : NormalizeSpecKey(norm.key);
		if (norm.key.empty()) {
			a_outMessage = "VFX rule key is empty.";
			return false;
		}
		if (norm.scope != EffectScope::ModelPath && norm.formID == 0) {
			norm.formID = FormUtils::ResolveFormSpec(norm.key);
		}
		if (norm.attachments.empty()) {
			return RemoveRecord(norm.scope, norm.key, a_outMessage);
		}
		for (auto& att : norm.attachments) {
			att.nifPath = NormalizeModelKey(att.nifPath);
		}

		{
			std::unique_lock lock(mutex_);
			switch (norm.scope) {
			case EffectScope::Reference:
				byRefKey_[norm.key] = norm;
				break;
			case EffectScope::BaseForm:
				byBaseKey_[norm.key] = norm;
				break;
			case EffectScope::ModelPath:
				byModelKey_[norm.key] = norm;
				break;
			}
			RecomputeFastPathLocked();
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Saved {} VFX attachment(s) ({}) for '{}'.",
			norm.attachments.size(), ScopeToString(norm.scope), norm.key);
		logger::info("[VfxAttachEngine] {}", a_outMessage);
		return true;
	}

	bool VfxAttachEngine::RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage)
	{
		const std::string normKey = a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		bool              removed = false;
		{
			std::unique_lock lock(mutex_);
			switch (a_scope) {
			case EffectScope::Reference:
				removed = byRefKey_.erase(normKey) > 0;
				break;
			case EffectScope::BaseForm:
				removed = byBaseKey_.erase(normKey) > 0;
				break;
			case EffectScope::ModelPath:
				removed = byModelKey_.erase(normKey) > 0;
				break;
			}
			RecomputeFastPathLocked();
		}
		if (!removed) {
			a_outMessage = std::format("No saved VFX rule for '{}' ({}).", normKey, ScopeToString(a_scope));
			return false;
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Removed VFX rule '{}' ({}).", normKey, ScopeToString(a_scope));
		return true;
	}

	std::optional<VfxRule> VfxAttachEngine::FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const
	{
		std::shared_lock lock(mutex_);
		return ResolveEffectiveLocked(a_ref);
	}

	std::optional<VfxRule> VfxAttachEngine::FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const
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

	std::vector<VfxRule> VfxAttachEngine::GetAllRecords() const
	{
		std::vector<VfxRule> out;
		{
			std::shared_lock lock(mutex_);
			out.reserve(byRefKey_.size() + byBaseKey_.size() + byModelKey_.size());
			for (const auto& [k, r] : byRefKey_) out.push_back(r);
			for (const auto& [k, r] : byBaseKey_) out.push_back(r);
			for (const auto& [k, r] : byModelKey_) out.push_back(r);
		}
		std::ranges::sort(out, [](const VfxRule& a, const VfxRule& b) {
			return a.scope != b.scope ? static_cast<int>(a.scope) < static_cast<int>(b.scope) : a.key < b.key;
		});
		return out;
	}

	std::size_t VfxAttachEngine::GetPersistentCount() const
	{
		std::shared_lock lock(mutex_);
		return byRefKey_.size() + byBaseKey_.size() + byModelKey_.size();
	}

	bool VfxAttachEngine::LoadConfig()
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
			if (!j.is_object() || !j.contains("vfx") || !j["vfx"].is_array()) {
				return false;
			}
			std::unordered_map<std::string, VfxRule> newRef, newBase, newModel;
			std::size_t                              loaded = 0;

			for (const auto& item : j["vfx"]) {
				if (!item.is_object()) {
					continue;
				}
				const auto scopeOpt = ScopeFromString(item.value("scope", "reference"));
				if (!scopeOpt) {
					continue;
				}
				VfxRule rec;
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
				if (item.contains("attachments") && item["attachments"].is_array()) {
					std::size_t idx = 0;
					for (const auto& aj : item["attachments"]) {
						if (aj.is_object()) {
							auto att = ParseAttachmentJson(aj, idx++);
							if (!att.nifPath.empty()) {
								rec.attachments.push_back(std::move(att));
							}
						}
					}
				}
				if (rec.attachments.empty()) {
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
			logger::info("[VfxAttachEngine] Loaded '{}': {} VFX rule(s).", FormUtils::PathToUtf8(path), loaded);
			return true;
		} catch (const std::exception& e) {
			logger::error("[VfxAttachEngine] Parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
			return false;
		}
	}

	bool VfxAttachEngine::SaveConfig(std::string& a_outMessage)
	{
		const auto     all = GetAllRecords();
		nlohmann::json root;
		root["version"] = 1;
		root["vfx"] = nlohmann::json::array();

		for (const auto& rec : all) {
			nlohmann::json item;
			item["scope"] = ScopeToString(rec.scope);
			item["key"] = rec.key;
			item["displayName"] = rec.displayName;
			item["enabled"] = rec.enabled;
			item["attachments"] = nlohmann::json::array();
			for (const auto& att : rec.attachments) {
				item["attachments"].push_back(SerializeAttachmentJson(att));
			}
			root["vfx"].push_back(std::move(item));
		}

		return WriteTextAtomicWithBackup(
			GetConfigFilePath(),
			GetKryptonBackupDir(),
			"Krypton_Vfx",
			root.dump(2),
			a_outMessage);
	}
}
