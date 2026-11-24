#pragma once

namespace Krypton::Runtime
{
	struct TransformSnapshot
	{
		RE::NiPoint3  pos{};
		RE::NiPoint3  rot{};
		std::uint16_t refScale{ 100 };
		bool          wasDisabled{ false };
		std::uint32_t formFlags{ 0 };
	};

	class ObjectTransformManager
	{
	public:
		static TransformSnapshot Capture(const RE::TESObjectREFR* a_ref);
		static void              Restore(RE::TESObjectREFR* a_ref, const TransformSnapshot& a_snap);
	};
}
