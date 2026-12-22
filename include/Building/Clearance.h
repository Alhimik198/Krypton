#pragma once

// Fitting the object in hand against what is already there: its box against nearby objects
// (overlap warning), snapping its faces flush to a neighbour's, and the support under its footprint
// (drop to the floor). Boxes are the objects' bounds (OBND), turned and scaled like the reference.
// Main thread.

namespace Krypton::Building
{
	struct Box
	{
		RE::NiPoint3 center{};
		RE::NiPoint3 axis[3]{ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };  // world directions of the local x / y / z
		RE::NiPoint3 half{};

		float Radius() const { return half.Length(); }
		float Bottom() const;  // lowest z of the box
		float Top() const;
	};

	struct LocalBounds
	{
		RE::NiPoint3 min{};
		RE::NiPoint3 max{};
	};

	// The object's bounds from its plugin (OBND). Many mods leave them empty: then what was measured
	// from the model (SetMeasuredBounds), else a small cube. Any thread.
	LocalBounds BoundsOf(const RE::TESBoundObject* a_base);
	bool        HasPluginBounds(const RE::TESBoundObject* a_base);
	void        SetMeasuredBounds(RE::FormID a_base, const LocalBounds& a_bounds);

	Box MakeBox(const RE::TESBoundObject* a_base, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rotRad, float a_scale);

	// Separating-axis test; touching (within a_tolerance) does not count.
	bool Overlaps(const Box& a_a, const Box& a_b, float a_tolerance);
	bool Contains(const Box& a_outer, const RE::NiPoint3& a_point);

	struct Neighbor
	{
		RE::FormID refID{ 0 };
		RE::FormID baseID{ 0 };
		Box        box;
		float      yawRad{ 0.0f };
		bool       upright{ true };  // no tilt: its faces can be snapped to
	};

	class Neighbors
	{
	public:
		// Collects the loaded objects around a_center (kept until the center moves far or a while
		// passes; Invalidate after placing or removing something).
		const std::vector<Neighbor>& Around(const RE::NiPoint3& a_center, float a_radius);
		void                         Invalidate() { valid_ = false; }

	private:
		std::vector<Neighbor> items_;
		RE::NiPoint3          center_{};
		float                 radius_{ 0.0f };
		std::uint32_t         age_{ 0 };
		bool                  valid_{ false };
	};

	struct SnapResult
	{
		bool         snapped{ false };
		RE::NiPoint3 pos{};
		float        yawDeg{ 0.0f };
		RE::FormID   target{ 0 };
	};

	// Moves the box (and its reference position a_pos) so a face or edge lines up with a nearby
	// upright object's when it is within a_reach; also squares the turn to that object's.
	SnapResult SnapToNeighbors(const RE::TESBoundObject* a_base, const RE::NiPoint3& a_pos, float a_yawDeg, float a_scale,
		const std::vector<Neighbor>& a_nearby, float a_reach, RE::FormID a_ignoreRef = 0);

	// Highest support under the box's footprint (rays straight down from its top). Empty: nothing below.
	std::optional<float> SupportBelow(const Box& a_box, RE::FormID a_ignoreRef = 0);
}
