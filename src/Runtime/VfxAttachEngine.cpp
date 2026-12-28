#include "Runtime/VfxAttachEngine.h"
#include "Building/ProjectRules.h"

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

		// Every Krypton_VfxRoot container in the object's model: one per attach node in use.
		std::vector<RE::NiNode*> CollectContainers(RE::NiNode* a_root)
		{
			std::vector<RE::NiNode*> out;
			if (!a_root) {
				return out;
			}
			RE::BSVisit::TraverseScenegraphObjects(a_root, [&](RE::NiAVObject* a_obj) -> RE::BSVisit::BSVisitControl {
				if (a_obj->name.c_str() && VfxAttachEngine::kVfxRootName == a_obj->name.c_str()) {
					if (auto* node = a_obj->AsNode(); node) {
						out.push_back(node);
					}
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return out;
		}

		RE::NiNode* FindSlot(const std::vector<RE::NiNode*>& a_containers, std::string_view a_slotName, RE::NiNode** a_outContainer = nullptr)
		{
			for (auto* c : a_containers) {
				if (auto* obj = FindDirectChildByName(c, a_slotName); obj) {
					if (a_outContainer) {
						*a_outContainer = c;
					}
					return obj->AsNode();
				}
			}
			return nullptr;
		}

		RE::NiNode* ResolveAttachParent(RE::NiNode* a_root, std::string_view a_nodeName)
		{
			if (a_nodeName.empty()) {
				return a_root;
			}
			if (auto* obj = a_root->GetObjectByName(RE::BSFixedString(std::string(a_nodeName))); obj) {
				if (auto* node = obj->AsNode(); node) {
					return node;
				}
			}
			return a_root;  // node gone (model changed): fall back to the root instead of dropping the effect
		}

		std::string MakeSlotTag(const VfxAttachment& a_att, std::string_view a_normPath)
		{
			if (!a_att.HasColorChange()) {
				return std::string(a_normPath);
			}
			return std::format("{}|{:.3f},{:.3f},{:.3f},{:.3f},{:.3f}", a_normPath, a_att.tintR, a_att.tintG, a_att.tintB,
				a_att.brightness, a_att.alpha);
		}

		// Recolor a freshly cloned effect. The clone owns its shader properties, but materials are shared
		// through the game's material cache, so each changed material is replaced by an uncached copy.
		void ApplyColor(RE::NiAVObject* a_root, const VfxAttachment& a_att)
		{
			if (!a_root || !a_att.HasColorChange()) {
				return;
			}
			const float tr = std::clamp(a_att.tintR, 0.0f, 4.0f);
			const float tg = std::clamp(a_att.tintG, 0.0f, 4.0f);
			const float tb = std::clamp(a_att.tintB, 0.0f, 4.0f);
			const float br = std::clamp(a_att.brightness, 0.0f, 20.0f);
			const float al = std::clamp(a_att.alpha, 0.0f, 1.0f);
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geo) -> RE::BSVisit::BSVisitControl {
				auto* sp = a_geo->GetGeometryRuntimeData().shaderProperty.get();
				if (!sp) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				if (auto* ep = netimmerse_cast<RE::BSEffectShaderProperty*>(sp); ep && ep->material &&
					ep->material->GetType() == RE::BSShaderMaterial::Type::kEffect) {
					auto* cur = static_cast<RE::BSEffectShaderMaterial*>(ep->material);
					if (auto* copy = static_cast<RE::BSEffectShaderMaterial*>(cur->Create()); copy) {
						copy->CopyMembers(cur);
						copy->hashKey = static_cast<std::uint32_t>(-1);
						copy->unk30 = 0;
						copy->baseColor.red = std::min(copy->baseColor.red * tr, 1.0f);
						copy->baseColor.green = std::min(copy->baseColor.green * tg, 1.0f);
						copy->baseColor.blue = std::min(copy->baseColor.blue * tb, 1.0f);
						copy->baseColor.alpha *= al;
						copy->baseColorScale *= br;
						ep->SetMaterial(copy, true);
						if (ep->material != copy) {
							delete copy;
						}
					}
					ep->alpha *= al;
				} else if (auto* lp = netimmerse_cast<RE::BSLightingShaderProperty*>(sp); lp) {
					if (lp->emissiveColor) {
						lp->emissiveColor->red = std::min(lp->emissiveColor->red * tr, 1.0f);
						lp->emissiveColor->green = std::min(lp->emissiveColor->green * tg, 1.0f);
						lp->emissiveColor->blue = std::min(lp->emissiveColor->blue * tb, 1.0f);
					}
					lp->emissiveMult *= br;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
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
			RE::NiAVObject* cloned = netimmerse_cast<RE::NiAVObject*>(a_proto->Clone());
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
			a.attachNode = a_j.value("attachNode", std::string{});
			if (a_j.contains("tint") && a_j["tint"].is_array() && a_j["tint"].size() >= 3) {
				a.tintR = a_j["tint"][0].get<float>();
				a.tintG = a_j["tint"][1].get<float>();
				a.tintB = a_j["tint"][2].get<float>();
			}
			a.brightness = a_j.value("brightness", 1.0f);
			a.alpha = a_j.value("alpha", 1.0f);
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
			if (!a_a.attachNode.empty()) {
				obj["attachNode"] = a_a.attachNode;
			}
			if (a_a.HasColorChange()) {
				obj["tint"] = { a_a.tintR, a_a.tintG, a_a.tintB };
				obj["brightness"] = a_a.brightness;
				obj["alpha"] = a_a.alpha;
			}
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
			!store_.Empty(),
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
		scanMap(store_.preview);
		if (!anyCond) scanMap(store_.byRef);
		if (!anyCond) scanMap(store_.byBase);
		if (!anyCond) scanMap(store_.byModel);
		if (!anyCond) scanMap(store_.modRef);
		if (!anyCond) scanMap(store_.modBase);
		if (!anyCond) scanMap(store_.modModel);
		hasConditioned_.store(anyCond, std::memory_order_relaxed);
	}

	std::optional<VfxRule> VfxAttachEngine::ResolveEffectiveLocked(const RE::TESObjectREFR* a_ref) const
	{
		return store_.Resolve(a_ref);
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
		auto             containers = CollectContainers(rootNode);

		const auto updateRoot = [rootNode]() {
			RE::NiUpdateData ud{};
			ud.flags = RE::NiUpdateData::Flag::kDirty;
			rootNode->Update(ud);
		};

		if (!effective || !effective->enabled || effective->attachments.empty()) {
			{
				std::unique_lock lock(mutex_);
				trackedCondRefs_.erase(refID);
			}
			if (containers.empty()) {
				return false;
			}
			for (auto* c : containers) {
				if (auto* parent = c->parent; parent) {
					parent->DetachChild(c);
				}
			}
			updateRoot();
			return true;
		}

		// Drop stale children: non-slot nodes and slots past the end of the attachment list.
		for (auto* c : containers) {
			std::vector<RE::NiAVObject*> toDetach;
			for (const auto& ch : c->GetChildren()) {
				if (!ch) {
					continue;
				}
				const char* nm = ch->name.c_str();
				if (!nm || !std::string_view(nm).starts_with(kSlotPrefix)) {
					toDetach.push_back(ch.get());
					continue;
				}
				const auto  tail = std::string_view(nm).substr(kSlotPrefix.size());
				std::size_t idx = static_cast<std::size_t>(-1);
				const auto [ptr, ec] = std::from_chars(tail.data(), tail.data() + tail.size(), idx);
				if (ec != std::errc() || ptr != tail.data() + tail.size() || idx >= effective->attachments.size()) {
					toDetach.push_back(ch.get());
				}
			}
			for (auto* stale : toDetach) {
				c->DetachChild(stale);
			}
		}

		bool hasCond = false;
		for (std::size_t i = 0; i < effective->attachments.size(); ++i) {
			const auto&       att = effective->attachments[i];
			const std::string slotName = std::format("{}{}", kSlotPrefix, i);
			const std::string normPath = NormalizeModelKey(att.nifPath);
			const std::string tag = MakeSlotTag(att, normPath);
			if (att.enabled && !att.condition.IsUnconditional()) {
				hasCond = true;
			}

			RE::NiNode* parent = ResolveAttachParent(rootNode, att.attachNode);
			RE::NiNode* container = nullptr;
			if (auto* obj = FindDirectChildByName(parent, kVfxRootName); obj) {
				container = obj->AsNode();
			}
			if (!container) {
				container = RE::NiNode::Create();
				if (!container) {
					continue;
				}
				container->name = kVfxRootName;
				parent->AttachChild(container, true);
				containers.push_back(container);
			}

			RE::NiNode* owner = nullptr;
			RE::NiNode* slotNode = FindSlot(containers, slotName, &owner);
			// Rebuild when the file, the color or the attach node changed.
			if (slotNode && (ExtractSlotTag(slotNode) != tag || owner != container)) {
				owner->DetachChild(slotNode);
				slotNode = nullptr;
			}

			if (!slotNode) {
				auto proto = LoadPrototype(normPath);
				slotNode = WrapClonedPrototype(proto.get(), slotName, std::format("{}{}", kTagPrefix, tag));
				if (!slotNode) {
					continue;
				}
				ApplyColor(slotNode, att);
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

		// Containers left empty (attach node no longer used) go away.
		for (auto* c : containers) {
			if (c->GetChildren().empty() || std::ranges::none_of(c->GetChildren(), [](const auto& ch) { return ch != nullptr; })) {
				if (auto* parent = c->parent; parent) {
					parent->DetachChild(c);
				}
			}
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
			const auto containers = CollectContainers(rootNode);
			if (containers.empty()) {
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
				if (auto* slot = FindSlot(containers, slotName); slot) {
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

	std::vector<std::string> VfxAttachEngine::ListAttachNodes(RE::TESObjectREFR* a_ref)
	{
		std::vector<std::string> out;
		auto*                    root = a_ref ? a_ref->Get3D() : nullptr;
		if (!root) {
			return out;
		}
		std::unordered_set<std::string> seen;
		// Manual walk so our own subtrees (effect containers and the effect models inside them) are skipped.
		const auto walk = [&](auto&& a_self, RE::NiAVObject* a_obj) -> void {
			if (!a_obj) {
				return;
			}
			const char* nm = a_obj->name.c_str();
			const std::string_view name{ nm ? nm : "" };
			if (name.starts_with("Krypton_")) {
				return;
			}
			auto* node = a_obj->AsNode();
			if (!node) {
				return;
			}
			if (a_obj != root && !name.empty() && seen.insert(std::string(name)).second) {
				out.emplace_back(name);
			}
			for (const auto& ch : node->GetChildren()) {
				a_self(a_self, ch.get());
			}
		};
		walk(walk, root);
		return out;
	}

	bool VfxAttachEngine::HasLoadFailed(std::string_view a_nifPath) const
	{
		const std::string key = NormalizeModelKey(a_nifPath);
		std::shared_lock  lock(mutex_);
		return protoFailedAt_.contains(key);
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
		store_.preview[a_refID] = a_rule;
		RecomputeFastPathLocked();
	}

	void VfxAttachEngine::ClearPreviewRule(RE::FormID a_refID)
	{
		std::unique_lock lock(mutex_);
		store_.preview.erase(a_refID);
		RecomputeFastPathLocked();
	}

	void VfxAttachEngine::ClearAllPreviews()
	{
		std::unique_lock lock(mutex_);
		store_.preview.clear();
		RecomputeFastPathLocked();
	}

	std::optional<VfxRule> VfxAttachEngine::GetPreviewRule(RE::FormID a_refID) const
	{
		std::shared_lock lock(mutex_);
		return store_.FindPreview(a_refID);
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
			// Nothing in it and nothing saved before: there is nothing to remove either.
			if (!FindPersistentRecord(norm.scope, norm.key)) {
				a_outMessage = "Nothing to save: the list is empty and there is no saved rule.";
				logger::info("[Save] {} ({})", a_outMessage, norm.key);
				return true;
			}
			return RemoveRecord(norm.scope, norm.key, a_outMessage);
		}
		for (auto& att : norm.attachments) {
			att.nifPath = NormalizeModelKey(att.nifPath);
		}

		{
			std::unique_lock lock(mutex_);
			store_.PutSaved(norm);
			RecomputeFastPathLocked();
		}
		if (!SaveConfig(a_outMessage)) {
			return false;
		}
		a_outMessage = std::format("Saved {} VFX attachment(s) ({}) for '{}'.",
			norm.attachments.size(), ScopeToString(norm.scope), norm.key);
		logger::info("[VfxAttachEngine] {}", a_outMessage);
		Building::ProjectRules::Changed("vfx", static_cast<int>(norm.scope), norm.key, false);
		return true;
	}

	bool VfxAttachEngine::RemoveRecord(EffectScope a_scope, std::string_view a_key, std::string& a_outMessage)
	{
		const std::string normKey = a_scope == EffectScope::ModelPath ? NormalizeModelKey(a_key) : NormalizeSpecKey(a_key);
		bool              removed = false;
		{
			std::unique_lock lock(mutex_);
			removed = store_.EraseSaved(a_scope, normKey);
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
		Building::ProjectRules::Changed("vfx", static_cast<int>(a_scope), normKey, true);
		return true;
	}

	std::optional<VfxRule> VfxAttachEngine::FindEffectiveRecord(const RE::TESObjectREFR* a_ref) const
	{
		std::shared_lock lock(mutex_);
		return ResolveEffectiveLocked(a_ref);
	}

	std::optional<VfxRule> VfxAttachEngine::FindPersistentRecord(EffectScope a_scope, std::string_view a_key) const
	{
		std::shared_lock lock(mutex_);
		return store_.FindSaved(a_scope, a_key);
	}

	std::vector<VfxRule> VfxAttachEngine::GetAllRecords() const
	{
		std::shared_lock lock(mutex_);
		return store_.AllSaved();
	}

	std::size_t VfxAttachEngine::GetPersistentCount() const
	{
		std::shared_lock lock(mutex_);
		return store_.SavedCount();
	}

	namespace
	{
		HeldRules g_heldRules;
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
				ifs.close();
				QuarantineBrokenConfig(path, "unexpected layout");
				return false;
			}
			std::unordered_map<std::string, VfxRule> newRef, newBase, newModel;
			std::size_t                              loaded = 0;

			g_heldRules.Clear();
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
					if (rec.formID == 0 && !IsPlacedKey(rec.key)) {
						g_heldRules.Add(item.dump());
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
				store_.ReplaceSaved(std::move(newRef), std::move(newBase), std::move(newModel));
				RecomputeFastPathLocked();
			}
			logger::info("[VfxAttachEngine] Loaded '{}': {} VFX rule(s).", FormUtils::PathToUtf8(path), loaded);
			if (const auto held = g_heldRules.Count(); held > 0) {
				logger::warn("[VfxAttachEngine] {} rule(s) kept on hold: their plugin is not loaded. They stay in the file and apply again once it is.", held);
			}
			return true;
		} catch (const std::exception& e) {
			logger::error("[VfxAttachEngine] Parse error in '{}': {}", FormUtils::PathToUtf8(path), e.what());
			ifs.close();
			QuarantineBrokenConfig(path, e.what());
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

		for (const auto& held : g_heldRules.Snapshot()) {
			try {
				root["vfx"].push_back(nlohmann::json::parse(held));
			} catch (...) {
			}
		}

		return WriteTextAtomicWithBackup(
			GetConfigFilePath(),
			GetKryptonBackupDir(),
			"Krypton_Vfx",
			root.dump(2),
			a_outMessage);
	}

	nlohmann::json VfxAttachEngine::ItemToJson(const VfxAttachment& a_item) { return SerializeAttachmentJson(a_item); }
	VfxAttachment VfxAttachEngine::ItemFromJson(const nlohmann::json& a_j) { return ParseAttachmentJson(a_j, 0); }

	void VfxAttachEngine::SetModRules(std::vector<VfxRule> a_rules)
	{
		std::unique_lock lock(mutex_);
		store_.ReplaceMods(std::move(a_rules));
		RecomputeFastPathLocked();
	}
}
