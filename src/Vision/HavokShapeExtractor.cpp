#include "Vision/HavokShapeExtractor.h"

#include <RE/B/bhkRigidBody.h>
#include <RE/B/bhkWorld.h>
#include <RE/H/hkQsTransform.h>
#include <RE/H/hkTransform.h>
#include <RE/H/hkpBoxShape.h>
#include <RE/H/hkpCapsuleShape.h>
#include <RE/H/hkpCompressedMeshShape.h>
#include <RE/H/hkpListShape.h>
#include <RE/H/hkpMoppBvTreeShape.h>
#include <RE/H/hkpRigidBody.h>
#include <RE/H/hkpSphereShape.h>

namespace Krypton::Vision
{
	namespace
	{
		RE::NiPoint3 HK4ToPt(const RE::hkVector4& a_v)
		{
			const auto* f = reinterpret_cast<const float*>(&a_v.quad);
			return { f[0], f[1], f[2] };
		}

		RE::NiPoint3 ApplyHkTransformWorld(const RE::hkTransform& a_xf, const RE::NiPoint3& a_local, float a_invScale)
		{
			const auto c0 = HK4ToPt(a_xf.rotation.col0);
			const auto c1 = HK4ToPt(a_xf.rotation.col1);
			const auto c2 = HK4ToPt(a_xf.rotation.col2);
			const auto tr = HK4ToPt(a_xf.translation);
			return {
				(c0.x * a_local.x + c1.x * a_local.y + c2.x * a_local.z + tr.x) * a_invScale,
				(c0.y * a_local.x + c1.y * a_local.y + c2.y * a_local.z + tr.y) * a_invScale,
				(c0.z * a_local.x + c1.z * a_local.y + c2.z * a_local.z + tr.z) * a_invScale
			};
		}

		RE::NiPoint3 ApplyQsTransformLocal(const RE::hkQsTransform& a_qs, const RE::NiPoint3& a_pt)
		{
			const auto   sc = HK4ToPt(a_qs.scale);
			const auto   tr = HK4ToPt(a_qs.translation);
			const auto*  qf = reinterpret_cast<const float*>(&a_qs.rotation.vec.quad);
			const float  qx = qf[0], qy = qf[1], qz = qf[2], qw = qf[3];

			const float vx = a_pt.x * sc.x;
			const float vy = a_pt.y * sc.y;
			const float vz = a_pt.z * sc.z;

			const float tx = 2.0f * (qy * vz - qz * vy);
			const float ty = 2.0f * (qz * vx - qx * vz);
			const float tz = 2.0f * (qx * vy - qy * vx);

			return {
				vx + qw * tx + (qy * tz - qz * ty) + tr.x,
				vy + qw * ty + (qz * tx - qx * tz) + tr.y,
				vz + qw * tz + (qx * ty - qy * tx) + tr.z
			};
		}

		bool PushTriangle(
			const RE::NiPoint3& a_p0,
			const RE::NiPoint3& a_p1,
			const RE::NiPoint3& a_p2,
			HavokWireData&      a_out,
			std::size_t         a_maxTris)
		{
			if (a_out.triangles.size() >= a_maxTris) {
				a_out.truncated = true;
				return false;
			}
			HavokTriPrim tri{};
			tri.v[0][0] = a_p0.x; tri.v[0][1] = a_p0.y; tri.v[0][2] = a_p0.z;
			tri.v[1][0] = a_p1.x; tri.v[1][1] = a_p1.y; tri.v[1][2] = a_p1.z;
			tri.v[2][0] = a_p2.x; tri.v[2][1] = a_p2.y; tri.v[2][2] = a_p2.z;
			a_out.triangles.push_back(tri);
			return true;
		}

		void ExtractCompressedMesh(
			const RE::hkpCompressedMeshShape* a_cms,
			const RE::hkTransform&            a_xform,
			float                             a_invScale,
			HavokWireData&                    a_out,
			std::size_t                       a_maxTris)
		{
			if (!a_cms) return;

			const auto nBigVerts = static_cast<std::size_t>(a_cms->bigVertices.size());
			const auto nBigTris = static_cast<std::size_t>(a_cms->bigTriangles.size());
			const auto nTransforms = static_cast<std::size_t>(a_cms->transforms.size());

			auto xformLocal = [&](const RE::NiPoint3& p, std::uint16_t xfIdx) -> RE::NiPoint3 {
				RE::NiPoint3 lp = p;
				if (xfIdx < nTransforms) {
					lp = ApplyQsTransformLocal(a_cms->transforms[static_cast<std::int32_t>(xfIdx)], lp);
				}
				return ApplyHkTransformWorld(a_xform, lp, a_invScale);
			};

			// 1. Big Triangles
			for (std::size_t i = 0; i < nBigTris; ++i) {
				const auto& bt = a_cms->bigTriangles[static_cast<std::int32_t>(i)];
				if (bt.a >= nBigVerts || bt.b >= nBigVerts || bt.c >= nBigVerts) continue;
				const auto p0 = xformLocal(HK4ToPt(a_cms->bigVertices[bt.a]), bt.transformIndex);
				const auto p1 = xformLocal(HK4ToPt(a_cms->bigVertices[bt.b]), bt.transformIndex);
				const auto p2 = xformLocal(HK4ToPt(a_cms->bigVertices[bt.c]), bt.transformIndex);
				if (!PushTriangle(p0, p1, p2, a_out, a_maxTris)) {
					return;
				}
			}

			// 2. Quantized Chunks
			const float err = a_cms->error;
			if (err <= 0.0f) return;

			const auto nChunks = static_cast<std::size_t>(a_cms->chunks.size());
			for (std::size_t ci = 0; ci < nChunks; ++ci) {
				const auto& ch = a_cms->chunks[static_cast<std::int32_t>(ci)];
				const RE::hkpCompressedMeshShape::Chunk* src = &ch;
				if (ch.vertices.empty() && ch.reference != 0xFFFF && ch.reference < nChunks) {
					src = &a_cms->chunks[static_cast<std::int32_t>(ch.reference)];
				}
				const std::size_t vSize = static_cast<std::size_t>(src->vertices.size());
				const std::size_t iSize = static_cast<std::size_t>(src->indices.size());
				if (vSize < 9 || iSize < 3) continue;

				const std::size_t numVerts = vSize / 3;
				const auto        origin = HK4ToPt(src->offset);
				const std::uint16_t xfIdx = ch.transformIndex;

				auto decodeVert = [&](std::uint16_t vi) -> RE::NiPoint3 {
					const std::int32_t k = static_cast<std::int32_t>(vi) * 3;
					const RE::NiPoint3 local{
						origin.x + static_cast<float>(src->vertices[k]) * err,
						origin.y + static_cast<float>(src->vertices[k + 1]) * err,
						origin.z + static_cast<float>(src->vertices[k + 2]) * err
					};
					return xformLocal(local, xfIdx);
				};

				std::size_t cursor = 0;
				const auto  nStrips = static_cast<std::size_t>(src->stripLengths.size());
				for (std::size_t si = 0; si < nStrips; ++si) {
					const std::size_t sLen = src->stripLengths[static_cast<std::int32_t>(si)];
					if (cursor + sLen > iSize) break;
					for (std::size_t k = 2; k < sLen; ++k) {
						const auto a = src->indices[static_cast<std::int32_t>(cursor + k - 2)];
						const auto b = src->indices[static_cast<std::int32_t>(cursor + k - 1)];
						const auto c = src->indices[static_cast<std::int32_t>(cursor + k)];
						if (a == b || b == c || a == c || a >= numVerts || b >= numVerts || c >= numVerts) {
							continue;
						}
						const auto p0 = decodeVert(a);
						const auto p1 = (k % 2 == 0) ? decodeVert(b) : decodeVert(c);
						const auto p2 = (k % 2 == 0) ? decodeVert(c) : decodeVert(b);
						if (!PushTriangle(p0, p1, p2, a_out, a_maxTris)) {
							return;
						}
					}
					cursor += sLen;
				}

				while (cursor + 2 < iSize) {
					const auto a = src->indices[static_cast<std::int32_t>(cursor)];
					const auto b = src->indices[static_cast<std::int32_t>(cursor + 1)];
					const auto c = src->indices[static_cast<std::int32_t>(cursor + 2)];
					cursor += 3;
					if (a == b || b == c || a == c || a >= numVerts || b >= numVerts || c >= numVerts) {
						continue;
					}
					if (!PushTriangle(decodeVert(a), decodeVert(b), decodeVert(c), a_out, a_maxTris)) {
						return;
					}
				}
			}
		}

		void ExtractShape(
			const RE::hkpShape*    a_shape,
			const RE::hkTransform& a_xform,
			float                  a_invScale,
			HavokWireData&         a_out,
			std::size_t            a_maxTris,
			int                    a_depth)
		{
			if (!a_shape || a_depth > 6) return;

			switch (a_shape->type) {
			case RE::hkpShapeType::kBox:
			{
				const auto* box = static_cast<const RE::hkpBoxShape*>(a_shape);
				const auto  he = HK4ToPt(box->halfExtents);
				const auto  c0 = HK4ToPt(a_xform.rotation.col0);
				const auto  c1 = HK4ToPt(a_xform.rotation.col1);
				const auto  c2 = HK4ToPt(a_xform.rotation.col2);
				const auto  tr = HK4ToPt(a_xform.translation);

				HavokBoxPrim outB{};
				outB.center[0] = tr.x * a_invScale;
				outB.center[1] = tr.y * a_invScale;
				outB.center[2] = tr.z * a_invScale;
				outB.halfExtents[0] = std::abs(he.x) * a_invScale;
				outB.halfExtents[1] = std::abs(he.y) * a_invScale;
				outB.halfExtents[2] = std::abs(he.z) * a_invScale;
				outB.rot[0][0] = c0.x; outB.rot[1][0] = c0.y; outB.rot[2][0] = c0.z;
				outB.rot[0][1] = c1.x; outB.rot[1][1] = c1.y; outB.rot[2][1] = c1.z;
				outB.rot[0][2] = c2.x; outB.rot[1][2] = c2.y; outB.rot[2][2] = c2.z;
				a_out.boxes.push_back(outB);
				break;
			}
			case RE::hkpShapeType::kSphere:
			{
				const auto* sph = static_cast<const RE::hkpSphereShape*>(a_shape);
				const auto  tr = HK4ToPt(a_xform.translation);
				HavokSpherePrim outS{};
				outS.center[0] = tr.x * a_invScale;
				outS.center[1] = tr.y * a_invScale;
				outS.center[2] = tr.z * a_invScale;
				outS.radius = std::abs(sph->radius) * a_invScale;
				if (outS.radius > 0.25f) {
					a_out.spheres.push_back(outS);
				}
				break;
			}
			case RE::hkpShapeType::kCapsule:
			{
				const auto* cap = static_cast<const RE::hkpCapsuleShape*>(a_shape);
				const auto  wa = ApplyHkTransformWorld(a_xform, HK4ToPt(cap->vertexA), a_invScale);
				const auto  wb = ApplyHkTransformWorld(a_xform, HK4ToPt(cap->vertexB), a_invScale);
				HavokCapsulePrim outC{};
				outC.a[0] = wa.x; outC.a[1] = wa.y; outC.a[2] = wa.z;
				outC.b[0] = wb.x; outC.b[1] = wb.y; outC.b[2] = wb.z;
				outC.radius = std::abs(cap->radius) * a_invScale;
				if (outC.radius > 0.25f) {
					a_out.capsules.push_back(outC);
				}
				break;
			}
			case RE::hkpShapeType::kList:
			{
				const auto* list = static_cast<const RE::hkpListShape*>(a_shape);
				const std::int32_t n = std::min<std::int32_t>(list->childInfo.size(), 32);
				for (std::int32_t i = 0; i < n; ++i) {
					if (const auto* chShape = list->childInfo[i].shape; chShape) {
						ExtractShape(chShape, a_xform, a_invScale, a_out, a_maxTris, a_depth + 1);
					}
				}
				break;
			}
			case RE::hkpShapeType::kMOPP:
			{
				const auto* mopp = static_cast<const RE::hkpMoppBvTreeShape*>(a_shape);
				if (mopp->child.childShape) {
					ExtractShape(mopp->child.childShape, a_xform, a_invScale, a_out, a_maxTris, a_depth + 1);
				}
				break;
			}
			case RE::hkpShapeType::kCompressedMesh:
			{
				const auto* cms = static_cast<const RE::hkpCompressedMeshShape*>(a_shape);
				ExtractCompressedMesh(cms, a_xform, a_invScale, a_out, a_maxTris);
				break;
			}
			default:
				break;
			}
		}
	}

	void HavokShapeExtractor::ExtractRigidBodyGeometry(
		RE::bhkRigidBody* a_rb,
		HavokWireData&    a_out,
		std::size_t       a_maxTris)
	{
		if (!a_rb || !a_rb->referencedObject) {
			return;
		}
		const auto* hkpRb = static_cast<const RE::hkpRigidBody*>(a_rb->referencedObject.get());
		if (!hkpRb) {
			return;
		}
		const auto* shape = hkpRb->collidable.GetShape();
		if (!shape) {
			return;
		}

		RE::hkTransform xf{};
		a_rb->GetTransform(xf);
		const auto c0 = HK4ToPt(xf.rotation.col0);
		if (c0.x == 0.0f && c0.y == 0.0f && c0.z == 0.0f) {
			xf = hkpRb->motion.motionState.transform;
		}

		const float invScale = 1.0f / std::max(RE::bhkWorld::GetWorldScale(), 1e-4f);
		ExtractShape(shape, xf, invScale, a_out, a_maxTris, 0);
	}
}
