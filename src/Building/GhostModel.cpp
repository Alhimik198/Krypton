#include "Building/GhostModel.h"
#include "Building/Clearance.h"
#include "Utils/FormUtils.h"

#include <RE/B/BSEffectShaderData.h>
#include <RE/B/BSModelDB.h>

#include <DirectXPackedVector.h>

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

		// Keep every node drawn at full fade wherever the camera is (DeathX ShardVisual's fade lock):
		// a loose BSFadeNode that is not a top fade node is otherwise faded out by the culler.
		void FadeLock(RE::NiAVObject* a_obj, bool a_unhide)
		{
			if (!a_unhide && a_obj->GetFlags().all(RE::NiAVObject::Flag::kHidden)) {
				return;  // pre-hidden helper nodes stay hidden
			}
			if (a_unhide) {
				a_obj->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
			}
			a_obj->GetFlags().set(RE::NiAVObject::Flag::kSelectiveUpdate, RE::NiAVObject::Flag::kSelectiveUpdateTransforms,
				RE::NiAVObject::Flag::kSelectiveUpdateController, RE::NiAVObject::Flag::kAlwaysDraw, RE::NiAVObject::Flag::kIgnoreFade);
			a_obj->fadeAmount = 1.0f;
			if (auto* fade = a_obj->AsFadeNode(); fade) {
				fade->GetFlags().set(RE::NiAVObject::Flag::kTopFadeNode);
				auto& rd = fade->GetRuntimeData();
				rd.currentFade = 1.0f;
				rd.unk140 = 1.0f;
			}
		}

		struct Audit
		{
			int geometries{ 0 };
			int withRenderer{ 0 };
			int withShader{ 0 };
		};

		Audit Prepare(RE::NiNode* a_wrap, RE::NiAVObject* a_mesh)
		{
			bool selective = true;
			bool rigid = false;
			a_wrap->SetSelectiveUpdateFlags(selective, true, rigid);
			RE::BSVisit::TraverseScenegraphObjects(a_wrap, [&](RE::NiAVObject* a_obj) {
				if (!a_obj) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				a_obj->collisionObject.reset();  // the ghost must never block the placement ray
				if (IsMarkerName(a_obj->name.c_str())) {
					a_obj->SetAppCulled(true);
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				FadeLock(a_obj, a_obj == a_wrap || a_obj == a_mesh);
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			Audit audit;
			RE::BSVisit::TraverseScenegraphGeometries(a_wrap, [&](RE::BSGeometry* a_geo) {
				if (!a_geo || a_geo->GetFlags().all(RE::NiAVObject::Flag::kHidden) || IsMarkerName(a_geo->name.c_str())) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				++audit.geometries;
				const auto& gd = a_geo->GetGeometryRuntimeData();
				audit.withRenderer += gd.rendererData != nullptr;
				audit.withShader += gd.shaderProperty != nullptr;
				a_geo->SetAppCulled(false);
				a_geo->GetFlags().set(RE::NiAVObject::Flag::kAlwaysDraw, RE::NiAVObject::Flag::kIgnoreFade);
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return audit;
		}

		// Fallback when the update left no world bound (seen with some loose clones).
		void ForceWorld(RE::NiAVObject* a_obj, const RE::NiTransform& a_parentWorld)
		{
			a_obj->world = a_parentWorld * a_obj->local;
			a_obj->previousWorld = a_obj->world;
			if (auto* node = a_obj->AsNode(); node) {
				for (auto& ch : node->GetChildren()) {
					if (ch) {
						ForceWorld(ch.get(), a_obj->world);
					}
				}
			}
			a_obj->UpdateWorldBound();
		}

		void Update(RE::NiNode* a_node)
		{
			RE::NiUpdateData ud{};
			ud.flags.set(RE::NiUpdateData::Flag::kDirty, RE::NiUpdateData::Flag::kDisableCollision);
			a_node->Update(ud);
		}

		// Bounds of the model itself, for objects whose plugin leaves them empty. a_wrap stands at the
		// origin, unturned. From the vertices when the game kept a copy, else from the bounding spheres.
		std::optional<LocalBounds> Measure(RE::NiNode* a_wrap)
		{
			using Vertex = RE::BSGraphics::Vertex;
			constexpr float kBig = std::numeric_limits<float>::max();
			LocalBounds     b{ { kBig, kBig, kBig }, { -kBig, -kBig, -kBig } };
			const auto      grow = [&](const RE::NiPoint3& a_p) {
                b.min = { std::min(b.min.x, a_p.x), std::min(b.min.y, a_p.y), std::min(b.min.z, a_p.z) };
                b.max = { std::max(b.max.x, a_p.x), std::max(b.max.y, a_p.y), std::max(b.max.z, a_p.z) };
			};
			RE::BSVisit::TraverseScenegraphGeometries(a_wrap, [&](RE::BSGeometry* a_geo) {
				if (!a_geo || a_geo->GetFlags().all(RE::NiAVObject::Flag::kHidden) || IsMarkerName(a_geo->name.c_str())) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				auto*       tri = a_geo->AsTriShape();
				const auto* gpu = tri ? a_geo->GetGeometryRuntimeData().rendererData : nullptr;
				const auto  count = tri ? tri->GetTrishapeRuntimeData().vertexCount : 0;
				if (gpu && gpu->rawVertexData && count > 0) {
					auto          desc = gpu->vertexDesc;
					const auto    stride = desc.GetSize();
					std::uint32_t next = stride;
					for (const auto [flag, attr] : { std::pair{ Vertex::VF_UV, Vertex::VA_TEXCOORD0 }, std::pair{ Vertex::VF_NORMAL, Vertex::VA_NORMAL },
							 std::pair{ Vertex::VF_COLORS, Vertex::VA_COLOR } }) {
						if (const auto off = desc.HasFlag(flag) ? desc.GetAttributeOffset(attr) : 0u; off > 0) {
							next = std::min(next, off);
						}
					}
					const bool full = desc.HasFlag(Vertex::VF_FULLPREC) || next >= 16;
					if (stride >= (full ? 12u : 8u)) {
						for (std::uint32_t i = 0, step = std::max(1u, count / 2048u); i < count; i += step) {
							const auto*  v = gpu->rawVertexData + static_cast<std::size_t>(i) * stride;
							RE::NiPoint3 p;
							if (full) {
								const auto* f = reinterpret_cast<const float*>(v);
								p = { f[0], f[1], f[2] };
							} else {
								using DirectX::PackedVector::XMConvertHalfToFloat;
								const auto* h = reinterpret_cast<const DirectX::PackedVector::HALF*>(v);
								p = { XMConvertHalfToFloat(h[0]), XMConvertHalfToFloat(h[1]), XMConvertHalfToFloat(h[2]) };
							}
							grow(a_geo->world * p);
						}
						return RE::BSVisit::BSVisitControl::kContinue;
					}
				}
				if (const auto& wb = a_geo->worldBound; wb.radius > 0.0f) {
					grow(wb.center - RE::NiPoint3{ wb.radius, wb.radius, wb.radius });
					grow(wb.center + RE::NiPoint3{ wb.radius, wb.radius, wb.radius });
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			const auto size = b.max - b.min;
			if (!(size.x >= 0.0f) || !(size.Length() > 0.5f) || size.Length() > 100000.0f) {
				return std::nullopt;
			}
			return b;
		}
	}

	bool GhostModel::SetBase(RE::TESBoundObject* a_base)
	{
		const auto id = a_base ? a_base->GetFormID() : 0;
		if (id == baseID_ && (node_ || failed_ || id == 0)) {
			return node_ != nullptr;
		}
		Reset();
		baseID_ = id;
		failed_ = true;  // until the model is there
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
		// The game replaces the root's own offset with the reference's pose: do the same.
		mesh->local.translate = {};
		mesh->local.rotate = RE::NiMatrix3{};
		auto* wrap = RE::NiNode::Create(1);
		wrap->name = "Krypton_BuildGhost";
		wrap->AttachChild(mesh, true);
		const auto audit = Prepare(wrap, mesh);
		logger::info("[Build] Preview '{}': {} geometries, {} with renderer data, {} with a shader.", path, audit.geometries,
			audit.withRenderer, audit.withShader);
		node_ = RE::NiPointer<RE::NiNode>(wrap);
		tint_ = -1;
		failed_ = false;
		if (!HasPluginBounds(a_base)) {
			Update(wrap);
			if (const auto b = Measure(wrap); b) {
				SetMeasuredBounds(id, *b);
				logger::info("[Build] '{}' has no bounds in its plugin; measured {:.0f} x {:.0f} x {:.0f} from the model.", path, b->max.x - b->min.x,
					b->max.y - b->min.y, b->max.z - b->min.z);
			}
		}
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
			// Attaching can reset fade state on the top nodes: lock them again (as DeathX does).
			FadeLock(node_.get(), true);
			const auto& kids = node_->GetChildren();
			for (std::size_t i = 0; i < kids.size(); ++i) {
				if (kids[i]) {
					FadeLock(kids[i].get(), i == 0);
				}
			}
		}
		node_->SetAppCulled(false);
		// Placed references take their parent's world into account; the temp node manager and room
		// nodes sit at the world origin, so local = world here.
		node_->local.translate = a_pos;
		node_->local.rotate.EulerAnglesToAxesZXY(a_rotRad);  // same convention as reference angles
		node_->local.scale = std::max(0.01f, a_scale);
		Tint(a_valid);
		Update(node_.get());
		if (node_->worldBound.radius <= 0.0f) {
			ForceWorld(node_.get(), parent->world);
		}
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
		failed_ = false;
		tint_ = -1;
	}
}
