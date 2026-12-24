#pragma once

#include "Vision/VisionConfig.h"
#include "Vision/RefMetrics.h"
#include "Vision/VisionData.h"

namespace RE::BSScript
{
	class IObjectHandlePolicy;
	namespace Internal
	{
		class VirtualMachine;
	}
}

namespace Krypton::Vision
{
	struct BatchScriptCache
	{
		RE::BSScript::Internal::VirtualMachine*  vm{ nullptr };
		const RE::BSScript::IObjectHandlePolicy* policy{ nullptr };
		bool                                     valid{ false };

		void Query(const RE::TESForm* a_form, std::size_t& a_count, std::string& a_firstName) const;
	};

	// Collision shapes of objects that do not move, kept between scans while the object stays in place.
	struct FixedShapeKey
	{
		RE::NiPoint3 pos;
		RE::NiPoint3 angle;
		float        scale{ 1.0f };

		bool operator==(const FixedShapeKey& a_o) const { return pos == a_o.pos && angle == a_o.angle && scale == a_o.scale; }
	};

	struct FixedShapes
	{
		FixedShapeKey key;
		HavokWireData shapes;
		std::size_t   cap{ 0 };  // triangles allowed when it was read; a cut shape is read again when more are
	};

	using FixedShapeCache = std::unordered_map<RE::FormID, FixedShapes>;

	const char* MotionName(std::string_view a_type);
	const char* LightKindName(std::string_view a_flags);

	struct BosLiteInfo
	{
		bool hasSwap{ false };
		bool baseSwapped{ false };
		bool transformChanged{ false };
	};

	VisionObjectEntry BuildVisionEntry(
		RE::TESObjectREFR*                              a_ref,
		float                                           a_dist,
		bool                                            a_isSelected,
		std::uint32_t                                   a_matchedModeMask,
		bool                                            a_aiDetectorEligible,
		const BosLiteInfo*                              a_bosObs,
		const AiDetectionContext&            a_aiCtx,
		const VisionSettings&                     a_cfg,
		const BatchScriptCache&                         a_scriptCache,
		const std::unordered_set<RE::FormID>&           a_shadowConflicts,
		FixedShapeCache&  a_fixedHavokCache,
		std::size_t&                                    a_newHavokTris,    // left to read in this scan
		std::size_t&                                    a_shownHavokTris,  // left to show in this scan
		int&                                            a_aiDetBudget,
		const RE::PlayerCharacter*                      a_player,
		const RE::NiPoint3&                             a_playerEyePos,
		int&                                            a_aiLosBudget);
}
