#pragma once

namespace Krypton::Vision
{
	struct HavokBoxPrim
	{
		float center[3]{};
		float halfExtents[3]{};
		float rot[3][3]{};
	};

	struct HavokSpherePrim
	{
		float center[3]{};
		float radius{ 0.0f };
	};

	struct HavokCapsulePrim
	{
		float a[3]{};
		float b[3]{};
		float radius{ 0.0f };
	};

	struct HavokTriPrim
	{
		float v[3][3]{};
	};

	struct HavokWireData
	{
		std::vector<HavokBoxPrim>     boxes;
		std::vector<HavokSpherePrim>  spheres;
		std::vector<HavokCapsulePrim> capsules;
		std::vector<HavokTriPrim>     triangles;
		bool                          truncated{ false };

		bool Empty() const noexcept
		{
			return boxes.empty() && spheres.empty() && capsules.empty() && triangles.empty();
		}
	};

	class HavokShapeExtractor
	{
	public:
		static void ExtractRigidBodyGeometry(
			RE::bhkRigidBody* a_rb,
			HavokWireData&    a_out,
			std::size_t       a_maxTris = 256);
	};
}
