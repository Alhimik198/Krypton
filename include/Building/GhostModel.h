#pragma once

namespace Krypton::Building
{
	// Preview of the object about to be placed: a clone of its model hung in the scene graph (no
	// reference is created, nothing reaches the save) with a see-through tint. Main thread only.
	class GhostModel
	{
	public:
		// Loads the base object's model (once per object). False: no model to show.
		bool SetBase(RE::TESBoundObject* a_base);
		void SetPose(const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rotRad, float a_scale, bool a_valid);
		void Hide();
		void Reset();  // drops the loaded model too
		bool HasModel() const { return node_ != nullptr; }

	private:
		void Tint(bool a_valid);

		RE::NiPointer<RE::NiNode>                   node_;
		RE::FormID                                  baseID_{ 0 };
		bool                                        failed_{ false };  // no model for baseID_: do not try again every frame
		RE::BSTSmartPointer<RE::BSEffectShaderData> okShader_;
		RE::BSTSmartPointer<RE::BSEffectShaderData> badShader_;
		int                                         tint_{ -1 };
		RE::NiPointer<RE::NiNode>                   parent_;          // cached: finding the room walks the cell's scene graph
		RE::FormID                                  parentCell_{ 0 };
		std::uint32_t                               parentAge_{ 0 };
	};
}
