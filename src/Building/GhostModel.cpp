#include "Building/GhostModel.h"
#include "Utils/FormUtils.h"

#include <RE/B/BSEffectShaderData.h>
#include <RE/B/BSModelDB.h>

// Scene-graph handling follows DeathX's ShardVisual (loose models parented under the temp node
// manager outside, under the portal room inside) which is known to draw and light correctly.

namespace Krypton::Building
{
	namespace
	{
		bool IsMarkerName(const char* a_name)
		{
			if (!a_name || !a_name[0]) {
				return false;
			}
			const auto lower = FormUtils::ToLower(a_name);
			return lower.find("editormarker") != std::string::npos || lower.find("marker:") != std::string::npos;
		}

		RE::NiNode* TempNodeManager()
		{
			auto* tes = RE::TES::GetSingleton();
			if (tes && tes->objRoot && !tes->objRoot->GetChildren().empty() && tes->objRoot->GetChildren()[0]) {
				return tes->objRoot->GetChildren()[0]->AsNode();
			}
			return nullptr;
		}

		RE::NiNode* PortalRoom(RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_pos)
		{
			auto* ld = (a_cell && a_cell->IsInteriorCell()) ? a_cell->GetRuntimeData().loadedData : nullptr;
			if (!ld || !ld->portalGraph || !ld->cell3D) {
				return nullptr;
			}
			RE::NiNode* found = nullptr;
			RE::BSVisit::TraverseScenegraphObjects(ld->cell3D.get(), [&](RE::NiAVObject* a_obj) {
				auto* mb = a_obj ? a_obj->AsMultiBoundNode() : nullptr;
				if (mb && mb->GetMultiBoundRoom() && mb->GetRuntimeData().multiBound && mb->QPointWithin(a_pos)) {
					found = mb;
					return RE::BSVisit::BSVisitControl::kStop;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return found;
		}

		RE::NiNode* ParentFor(const RE::NiPoint3& a_pos)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (auto* room = PortalRoom(pc ? pc->GetParentCell() : nullptr, a_pos); room) {
				return room;
			}
			return TempNodeManager();
		}

		RE::BSTSmartPointer<RE::BSEffectShaderData> MakeTint(const RE::NiColorA& a_fill, const RE::NiColorA& a_rim)
		{
			auto* gs = RE::BSGraphics::State::GetSingleton();
			if (!gs || !gs->GetRuntimeData().defaultTextureWhite) {
				return {};
			}
			RE::BSTSmartPointer<RE::BSEffectShaderData> sd(new RE::BSEffectShaderData());
			sd->baseTexture = gs->GetRuntimeData().defaultTextureWhite;
			sd->fillColor = a_fill;
			sd->rimColor = a_rim;
			sd->baseFillScale = 1.0f;
			sd->baseFillAlpha = 1.0f;
			sd->baseRimAlpha = 1.0f;
			sd->edgeExponent = 1.4f;
			sd->srcBlend = RE::NiAlphaProperty::AlphaFunction::kSrcAlpha;
			sd->destBlend = RE::NiAlphaProperty::AlphaFunction::kInvSrcAlpha;
			sd->zTestFunc = RE::BSGraphics::DepthStencilDepthMode::kTest;
			return sd;
		}

		void Prepare(RE::NiNode* a_root)
		{
			RE::BSVisit::TraverseScenegraphObjects(a_root, [](RE::NiAVObject* a_obj) {
				if (!a_obj) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				a_obj->collisionObject.reset();  // the ghost must never block the placement ray
				if (IsMarkerName(a_obj->name.c_str())) {
					a_obj->SetAppCulled(true);
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				a_obj->GetFlags().set(RE::NiAVObject::Flag::kAlwaysDraw, RE::NiAVObject::Flag::kIgnoreFade);
				a_obj->fadeAmount = 1.0f;
				if (auto* fade = a_obj->AsFadeNode(); fade) {
					fade->GetRuntimeData().currentFade = 1.0f;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		void Update(RE::NiNode* a_node)
		{
			RE::NiUpdateData ud{};
			ud.flags.set(RE::NiUpdateData::Flag::kDirty, RE::NiUpdateData::Flag::kDisableCollision);
			a_node->Update(ud);
		}
	}

	bool GhostModel::SetBase(RE::TESBoundObject* a_base)
	{
		const auto id = a_base ? a_base->GetFormID() : 0;
		if (id == baseID_ && (node_ || id == 0)) {
			return node_ != nullptr;
		}
		Reset();
		baseID_ = id;
		auto path = FormUtils::GetModelPath(a_base);
		if (path.empty()) {
			return false;
		}
		if (FormUtils::ToLower(path).starts_with("meshes\\")) {
			path.erase(0, 7);
		}
		RE::NiPointer<RE::NiNode>         proto;
		RE::BSModelDB::DBTraits::ArgsType args{};
		if (RE::BSModelDB::Demand(path.c_str(), proto, args) != RE::BSResource::ErrorCode::kNone || !proto) {
			logger::warn("[Build] Preview model '{}' could not be loaded.", path);
			return false;
		}
		auto* mesh = netimmerse_cast<RE::NiAVObject*>(proto->Clone());
		if (!mesh) {
			return false;
		}
		auto* wrap = RE::NiNode::Create(1);
		wrap->name = "Krypton_BuildGhost";
		wrap->AttachChild(mesh, true);
		Prepare(wrap);
		node_ = RE::NiPointer<RE::NiNode>(wrap);
		tint_ = -1;
		return true;
	}

	void GhostModel::Tint(bool a_valid)
	{
		if (!node_ || tint_ == static_cast<int>(a_valid)) {
			return;
		}
		if (!okShader_) {
			okShader_ = MakeTint({ 0.30f, 0.80f, 1.00f, 0.30f }, { 0.55f, 0.95f, 1.00f, 1.00f });
			badShader_ = MakeTint({ 1.00f, 0.45f, 0.15f, 0.35f }, { 1.00f, 0.65f, 0.25f, 1.00f });
		}
		const auto& sd = a_valid ? okShader_ : badShader_;
		if (!sd) {
			return;
		}
		RE::BSVisit::TraverseScenegraphGeometries(node_.get(), [&](RE::BSGeometry* a_geo) {
			if (auto* sp = a_geo ? a_geo->GetGeometryRuntimeData().shaderProperty.get() : nullptr; sp && sp->AcceptsEffectData()) {
				sp->SetEffectShaderData(sd);
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		tint_ = static_cast<int>(a_valid);
	}

	void GhostModel::SetPose(const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rotRad, float a_scale, bool a_valid)
	{
		if (!node_) {
			return;
		}
		auto*      pc = RE::PlayerCharacter::GetSingleton();
		const auto cellID = pc && pc->GetParentCell() ? pc->GetParentCell()->GetFormID() : 0;
		if (!parent_ || cellID != parentCell_ || ++parentAge_ >= 20) {
			parent_.reset(ParentFor(a_pos));
			parentCell_ = cellID;
			parentAge_ = 0;
		}
		auto* parent = parent_.get();
		if (!parent) {
			return;
		}
		if (node_->parent != parent) {
			if (node_->parent) {
				node_->parent->DetachChild(node_.get());
			}
			parent->AttachChild(node_.get(), true);
		}
		node_->SetAppCulled(false);
		// Placed references take their parent's world into account; the temp node manager and room
		// nodes sit at the world origin, so local = world here.
		node_->local.translate = a_pos;
		node_->local.rotate.EulerAnglesToAxesZXY(a_rotRad);  // same convention as reference angles
		node_->local.scale = std::max(0.01f, a_scale);
		Tint(a_valid);
		Update(node_.get());
	}

	void GhostModel::Hide()
	{
		if (node_ && node_->parent) {
			node_->parent->DetachChild(node_.get());
		}
	}

	void GhostModel::Reset()
	{
		Hide();
		node_.reset();
		parent_.reset();
		parentCell_ = 0;
		baseID_ = 0;
		tint_ = -1;
	}
}
