#include "Core/MainTask.h"
#include "Internal.h"
#include "UI/Localization.h"
#include "Utils/FormUtils.h"

#include <DirectXPackedVector.h>
#include <RE/B/BSLightingShaderMaterialBase.h>
#include <RE/B/BSLightingShaderProperty.h>
#include <RE/B/BSModelDB.h>

// Loads a base object's model through the game's model cache (so its vertex / index buffers and
// textures are the game's own GPU resources) and describes each drawable piece for the preview
// renderer. The model is never attached to the scene.

namespace Krypton::UI::ModelPreview::Detail
{
	namespace
	{
		using Vertex = RE::BSGraphics::Vertex;

		bool IsHelperName(const char* a_name)
		{
			if (!a_name || !a_name[0]) {
				return false;
			}
			const auto lower = FormUtils::ToLower(a_name);
			return lower.find("editormarker") != std::string::npos || lower.find("marker:") != std::string::npos;
		}

		// Hidden, culled, camera-facing or helper ancestors are not part of the solid model.
		bool IsShown(RE::NiAVObject* a_obj)
		{
			for (auto* o = a_obj; o; o = o->parent) {
				if (o->GetFlags().all(RE::NiAVObject::Flag::kHidden) || o->GetAppCulled() || IsHelperName(o->name.c_str()) ||
					netimmerse_cast<RE::NiBillboardNode*>(o)) {
					return false;
				}
			}
			return true;
		}

		DirectX::XMFLOAT4X4 ToRowMatrix(const RE::NiTransform& a_t)
		{
			// NiTransform maps p -> R * p * s + t (column vectors); row vectors need the transpose.
			DirectX::XMFLOAT4X4 m{};
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					m.m[r][c] = a_t.rotate.entry[c][r] * a_t.scale;
				}
			}
			m.m[3][0] = a_t.translate.x;
			m.m[3][1] = a_t.translate.y;
			m.m[3][2] = a_t.translate.z;
			m.m[3][3] = 1.0f;
			return m;
		}

		void Grow(Mesh& a_mesh, const RE::NiPoint3& a_p, bool& a_any)
		{
			if (!a_any) {
				a_mesh.boundMin = a_mesh.boundMax = a_p;
				a_any = true;
				return;
			}
			a_mesh.boundMin = { std::min(a_mesh.boundMin.x, a_p.x), std::min(a_mesh.boundMin.y, a_p.y), std::min(a_mesh.boundMin.z, a_p.z) };
			a_mesh.boundMax = { std::max(a_mesh.boundMax.x, a_p.x), std::max(a_mesh.boundMax.y, a_p.y), std::max(a_mesh.boundMax.z, a_p.z) };
		}

		// Exact bounds from the CPU copy of the vertices, when the game kept one.
		bool GrowFromVertices(Mesh& a_mesh, const Surface& a_s, const RE::BSGraphics::TriShape& a_gpu, std::uint32_t a_count,
			const RE::NiTransform& a_world, bool& a_any)
		{
			if (!a_gpu.rawVertexData || a_count == 0) {
				return false;
			}
			const std::uint32_t step = std::max(1u, a_count / 4096);  // big meshes: a sample is enough
			for (std::uint32_t i = 0; i < a_count; i += step) {
				const auto*  v = a_gpu.rawVertexData + static_cast<std::size_t>(i) * a_s.stride;
				RE::NiPoint3 p;
				if (a_s.fullPrecision) {
					const auto* f = reinterpret_cast<const float*>(v);
					p = { f[0], f[1], f[2] };
				} else {
					const auto* h = reinterpret_cast<const DirectX::PackedVector::HALF*>(v);
					p = { DirectX::PackedVector::XMConvertHalfToFloat(h[0]), DirectX::PackedVector::XMConvertHalfToFloat(h[1]),
						DirectX::PackedVector::XMConvertHalfToFloat(h[2]) };
				}
				Grow(a_mesh, a_world * p, a_any);
			}
			return true;
		}
	}

	Mesh* LoadMesh(RE::FormID a_base)
	{
		auto* mesh = new Mesh();
		mesh->formID = a_base;
		auto* form = RE::TESForm::LookupByID<RE::TESBoundObject>(a_base);
		auto  path = form ? FormUtils::GetModelPath(form) : std::string{};
		if (path.empty()) {
			mesh->error = UI::TrN("This object has no model.");
			return mesh;
		}
		if (FormUtils::ToLower(path).starts_with("meshes\\")) {
			path.erase(0, 7);
		}
		RE::NiPointer<RE::NiNode>         proto;
		RE::BSModelDB::DBTraits::ArgsType args{};
		if (RE::BSModelDB::Demand(path.c_str(), proto, args) != RE::BSResource::ErrorCode::kNone || !proto) {
			mesh->error = UI::TrN("The model could not be loaded.");
			return mesh;
		}
		auto* clone = netimmerse_cast<RE::NiNode*>(proto->Clone());
		if (!clone) {
			mesh->error = UI::TrN("The model could not be loaded.");
			return mesh;
		}
		mesh->root.reset(clone);
		clone->local = {};
		RE::NiUpdateData ud{};
		ud.flags.set(RE::NiUpdateData::Flag::kDirty, RE::NiUpdateData::Flag::kDisableCollision);
		clone->Update(ud);

		bool any = false;
		RE::BSVisit::TraverseScenegraphGeometries(clone, [&](RE::BSGeometry* a_geo) {
			const auto type = a_geo ? a_geo->GetType().get() : RE::BSGeometry::Type::kGeometry;
			if (!a_geo || (type != RE::BSGeometry::Type::kTriShape && type != RE::BSGeometry::Type::kMeshLODTriShape) || !IsShown(a_geo)) {
				return RE::BSVisit::BSVisitControl::kContinue;  // dynamic / particle / sky geometry is not drawn here
			}
			const auto& gd = a_geo->GetGeometryRuntimeData();
			auto*       prop = netimmerse_cast<RE::BSLightingShaderProperty*>(gd.shaderProperty.get());
			auto*       gpu = gd.rendererData;
			auto*       shape = a_geo->AsTriShape();
			if (!prop || !prop->material || prop->material->GetType() != RE::BSShaderMaterial::Type::kLighting || !gpu ||
				!gpu->vertexBuffer || !gpu->indexBuffer || !shape || !gpu->vertexDesc.HasFlag(Vertex::VF_VERTEX) ||
				gpu->vertexDesc.HasFlag(Vertex::VF_SKINNED)) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			const auto& td = shape->GetTrishapeRuntimeData();
			std::uint64_t raw = 0;
			std::memcpy(&raw, &gpu->vertexDesc, sizeof(raw));

			Surface s;
			s.vertices = reinterpret_cast<ID3D11Buffer*>(gpu->vertexBuffer);
			s.indices = reinterpret_cast<ID3D11Buffer*>(gpu->indexBuffer);
			s.stride = static_cast<std::uint32_t>(raw & 0xF) * 4;
			s.indexCount = static_cast<std::uint32_t>(td.triangleCount) * 3;
			s.hasUV = gpu->vertexDesc.HasFlag(Vertex::VF_UV);
			s.hasNormal = gpu->vertexDesc.HasFlag(Vertex::VF_NORMAL);
			s.hasColor = gpu->vertexDesc.HasFlag(Vertex::VF_COLORS);
			s.uvOffset = s.hasUV ? gpu->vertexDesc.GetAttributeOffset(Vertex::VA_TEXCOORD0) : 0;
			s.normalOffset = s.hasNormal ? gpu->vertexDesc.GetAttributeOffset(Vertex::VA_NORMAL) : 0;
			s.colorOffset = s.hasColor ? gpu->vertexDesc.GetAttributeOffset(Vertex::VA_COLOR) : 0;
			// The position takes 16 bytes as floats or 8 as halves: whatever comes first after it tells.
			std::uint32_t next = s.stride;
			for (const auto [has, off] : { std::pair{ s.hasUV, s.uvOffset }, std::pair{ s.hasNormal, s.normalOffset }, std::pair{ s.hasColor, s.colorOffset } }) {
				if (has && off > 0) {
					next = std::min(next, off);
				}
			}
			s.fullPrecision = gpu->vertexDesc.HasFlag(Vertex::VF_FULLPREC) || next >= 16;
			const std::uint32_t posSize = s.fullPrecision ? 12 : 8;
			if (s.stride < posSize || s.indexCount == 0 || (s.hasUV && s.uvOffset + 4 > s.stride) ||
				(s.hasNormal && s.normalOffset + 4 > s.stride) || (s.hasColor && s.colorOffset + 4 > s.stride)) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			D3D11_BUFFER_DESC vb{}, ib{};
			s.vertices->GetDesc(&vb);
			s.indices->GetDesc(&ib);
			if (static_cast<std::uint64_t>(td.vertexCount) * s.stride > vb.ByteWidth || s.indexCount * 2ull > ib.ByteWidth) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}

			auto* mat = static_cast<RE::BSLightingShaderMaterialBase*>(prop->material);
			s.diffuse = mat->diffuseTexture;
			s.uvTransform[0] = mat->texCoordScale[0].x;
			s.uvTransform[1] = mat->texCoordScale[0].y;
			s.uvTransform[2] = mat->texCoordOffset[0].x;
			s.uvTransform[3] = mat->texCoordOffset[0].y;
			if (auto* alpha = gd.alphaProperty.get(); alpha) {
				if (alpha->GetAlphaTesting()) {
					s.alphaRef = std::max(alpha->alphaThreshold / 255.0f, 0.02f);
				} else if (alpha->GetAlphaBlending()) {
					s.alphaRef = 0.25f;  // see-through parts (leaves, cloth edges) drawn as cut-outs
				}
			}
			s.world = ToRowMatrix(a_geo->world);
			if (!GrowFromVertices(*mesh, s, *gpu, td.vertexCount, a_geo->world, any)) {
				const auto& wb = a_geo->worldBound;
				Grow(*mesh, wb.center - RE::NiPoint3{ wb.radius, wb.radius, wb.radius }, any);
				Grow(*mesh, wb.center + RE::NiPoint3{ wb.radius, wb.radius, wb.radius }, any);
			}
			mesh->triangles += td.triangleCount;
			mesh->surfaces.push_back(std::move(s));
			return RE::BSVisit::BSVisitControl::kContinue;
		});

		if (mesh->surfaces.empty()) {
			mesh->error = UI::TrN("The model has no surfaces that can be previewed.");
		} else if (!any || (mesh->boundMax - mesh->boundMin).Length() < 0.01f) {
			const auto& b = form->boundData;
			mesh->boundMin = { static_cast<float>(b.boundMin.x), static_cast<float>(b.boundMin.y), static_cast<float>(b.boundMin.z) };
			mesh->boundMax = { static_cast<float>(b.boundMax.x), static_cast<float>(b.boundMax.y), static_cast<float>(b.boundMax.z) };
		}
		return mesh;
	}

	void Release(Mesh* a_mesh)
	{
		if (a_mesh) {
			Core::QueueMainTask([a_mesh]() { delete a_mesh; });
		}
	}
}
