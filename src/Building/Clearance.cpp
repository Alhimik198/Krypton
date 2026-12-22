#include "Building/Clearance.h"
#include "Building/SurfaceRay.h"
#include "Utils/FormUtils.h"

namespace Krypton::Building
{
	namespace
	{
		constexpr float kSquareTolerance = 12.0f;  // degrees: a turn this close to the neighbour's is squared
		constexpr float kMaxNeighborRadius = 4000.0f;

		float Dot(const RE::NiPoint3& a_l, const RE::NiPoint3& a_r) { return a_l.Dot(a_r); }

		float Extent(const Box& a_b, int a_worldAxis)
		{
			float e = 0.0f;
			for (int i = 0; i < 3; ++i) {
				const float c = a_worldAxis == 0 ? a_b.axis[i].x : (a_worldAxis == 1 ? a_b.axis[i].y : a_b.axis[i].z);
				e += std::abs(c) * (&a_b.half.x)[i];
			}
			return e;
		}

		bool IsMarker(RE::TESBoundObject* a_base)
		{
			const auto path = FormUtils::GetModelPath(a_base);
			return path.empty() || FormUtils::ToLower(path).find("marker") != std::string::npos;
		}

		bool Upright(const RE::NiPoint3& a_ang)
		{
			const auto tiny = [](float a) { return std::abs(std::remainder(a, 2.0f * std::numbers::pi_v<float>)) < 0.02f; };
			return tiny(a_ang.x) && tiny(a_ang.y);
		}
	}

	namespace
	{
		std::shared_mutex                           g_measuredLock;
		std::unordered_map<RE::FormID, LocalBounds> g_measured;
	}

	bool HasPluginBounds(const RE::TESBoundObject* a_base)
	{
		const auto& b = a_base->boundData;
		return std::max({ std::abs(b.boundMax.x - b.boundMin.x), std::abs(b.boundMax.y - b.boundMin.y), std::abs(b.boundMax.z - b.boundMin.z) }) > 1;
	}

	void SetMeasuredBounds(RE::FormID a_base, const LocalBounds& a_bounds)
	{
		std::unique_lock lk(g_measuredLock);
		g_measured[a_base] = a_bounds;
	}

	LocalBounds BoundsOf(const RE::TESBoundObject* a_base)
	{
		if (HasPluginBounds(a_base)) {
			const auto& b = a_base->boundData;
			return { { static_cast<float>(b.boundMin.x), static_cast<float>(b.boundMin.y), static_cast<float>(b.boundMin.z) },
				{ static_cast<float>(b.boundMax.x), static_cast<float>(b.boundMax.y), static_cast<float>(b.boundMax.z) } };
		}
		std::shared_lock lk(g_measuredLock);
		if (const auto it = g_measured.find(a_base->GetFormID()); it != g_measured.end()) {
			return it->second;
		}
		return { { -8.0f, -8.0f, 0.0f }, { 8.0f, 8.0f, 16.0f } };
	}

	float Box::Bottom() const { return center.z - Extent(*this, 2); }
	float Box::Top() const { return center.z + Extent(*this, 2); }

	Box MakeBox(const RE::TESBoundObject* a_base, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rotRad, float a_scale)
	{
		Box b;
		RE::NiMatrix3 m;
		m.EulerAnglesToAxesZXY(a_rotRad);
		for (int i = 0; i < 3; ++i) {
			b.axis[i] = { m.entry[0][i], m.entry[1][i], m.entry[2][i] };
		}
		if (!a_base) {
			b.center = a_pos;
			return b;
		}
		const auto [mn, mx] = BoundsOf(a_base);
		const RE::NiPoint3 lc = (mn + mx) * (0.5f * a_scale);
		b.half = { std::abs(mx.x - mn.x) * 0.5f * a_scale, std::abs(mx.y - mn.y) * 0.5f * a_scale, std::abs(mx.z - mn.z) * 0.5f * a_scale };
		b.center = a_pos + b.axis[0] * lc.x + b.axis[1] * lc.y + b.axis[2] * lc.z;
		return b;
	}

	bool Overlaps(const Box& a_a, const Box& a_b, float a_tolerance)
	{
		const float ha[3]{ std::max(0.0f, a_a.half.x - a_tolerance), std::max(0.0f, a_a.half.y - a_tolerance), std::max(0.0f, a_a.half.z - a_tolerance) };
		const float hb[3]{ std::max(0.0f, a_b.half.x - a_tolerance), std::max(0.0f, a_b.half.y - a_tolerance), std::max(0.0f, a_b.half.z - a_tolerance) };
		float       r[3][3], ar[3][3];
		for (int i = 0; i < 3; ++i) {
			for (int j = 0; j < 3; ++j) {
				r[i][j] = Dot(a_a.axis[i], a_b.axis[j]);
				ar[i][j] = std::abs(r[i][j]) + 1e-5f;
			}
		}
		const RE::NiPoint3 d = a_b.center - a_a.center;
		const float        t[3]{ Dot(d, a_a.axis[0]), Dot(d, a_a.axis[1]), Dot(d, a_a.axis[2]) };
		for (int i = 0; i < 3; ++i) {
			if (std::abs(t[i]) > ha[i] + hb[0] * ar[i][0] + hb[1] * ar[i][1] + hb[2] * ar[i][2]) {
				return false;
			}
		}
		for (int j = 0; j < 3; ++j) {
			const float tj = t[0] * r[0][j] + t[1] * r[1][j] + t[2] * r[2][j];
			if (std::abs(tj) > ha[0] * ar[0][j] + ha[1] * ar[1][j] + ha[2] * ar[2][j] + hb[j]) {
				return false;
			}
		}
		for (int i = 0; i < 3; ++i) {
			const int i1 = (i + 1) % 3, i2 = (i + 2) % 3;
			for (int j = 0; j < 3; ++j) {
				const int   j1 = (j + 1) % 3, j2 = (j + 2) % 3;
				const float ra = ha[i1] * ar[i2][j] + ha[i2] * ar[i1][j];
				const float rb = hb[j1] * ar[i][j2] + hb[j2] * ar[i][j1];
				if (std::abs(t[i2] * r[i1][j] - t[i1] * r[i2][j]) > ra + rb) {
					return false;
				}
			}
		}
		return true;
	}

	bool Contains(const Box& a_outer, const RE::NiPoint3& a_point)
	{
		const RE::NiPoint3 d = a_point - a_outer.center;
		return std::abs(Dot(d, a_outer.axis[0])) <= a_outer.half.x && std::abs(Dot(d, a_outer.axis[1])) <= a_outer.half.y &&
		       std::abs(Dot(d, a_outer.axis[2])) <= a_outer.half.z;
	}

	const std::vector<Neighbor>& Neighbors::Around(const RE::NiPoint3& a_center, float a_radius)
	{
		++age_;
		if (valid_ && age_ < 90 && center_.GetDistance(a_center) < 256.0f && a_radius <= radius_) {
			return items_;
		}
		items_.clear();
		valid_ = true;
		age_ = 0;
		center_ = a_center;
		radius_ = a_radius + 256.0f;
		auto* tes = RE::TES::GetSingleton();
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!tes || !player) {
			return items_;
		}
		const float range = player->GetPosition().GetDistance(a_center) + radius_ + kMaxNeighborRadius;
		tes->ForEachReferenceInRange(player, range, [&](RE::TESObjectREFR* a_ref) {
			if (!a_ref || a_ref == player || a_ref->IsActor() || a_ref->IsDisabled() || a_ref->IsDeleted() || !a_ref->Get3D()) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			auto* base = a_ref->GetBaseObject();
			if (!base || IsMarker(base)) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			const auto ang = a_ref->GetAngle();
			Box        box = MakeBox(base, a_ref->GetPosition(), ang, a_ref->GetScale());
			const float r = box.Radius();
			if (r < 1.0f || r > kMaxNeighborRadius || box.center.GetDistance(a_center) > radius_ + r) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			items_.push_back({ a_ref->GetFormID(), base->GetFormID(), box, ang.z, Upright(ang) });
			return RE::BSContainer::ForEachResult::kContinue;
		});
		return items_;
	}

	SnapResult SnapToNeighbors(const RE::TESBoundObject* a_base, const RE::NiPoint3& a_pos, float a_yawDeg, float a_scale,
		const std::vector<Neighbor>& a_nearby, float a_reach, RE::FormID a_ignoreRef)
	{
		SnapResult best;
		float      bestCost = std::numeric_limits<float>::max();
		for (const auto& n : a_nearby) {
			if (!n.upright || (a_ignoreRef != 0 && n.refID == a_ignoreRef)) {
				continue;
			}
			const float nYaw = RE::rad_to_deg(n.yawRad);
			const float rel = a_yawDeg - nYaw;
			const float k = std::round(rel / 90.0f);
			if (std::abs(rel - k * 90.0f) > kSquareTolerance) {
				continue;
			}
			const float yaw = nYaw + k * 90.0f;
			const Box   mine = MakeBox(a_base, a_pos, { 0.0f, 0.0f, RE::deg_to_rad(yaw) }, a_scale);
			if (Contains(n.box, mine.center)) {
				continue;  // inside a bigger object (a room): its walls are not for snapping
			}
			const RE::NiPoint3 d = mine.center - n.box.center;
			const float        dl[2]{ Dot(d, n.box.axis[0]), Dot(d, n.box.axis[1]) };
			const bool         swap = static_cast<int>(std::abs(k)) % 2 == 1;
			const float        ho[2]{ swap ? mine.half.y : mine.half.x, swap ? mine.half.x : mine.half.y };
			const float        hn[2]{ n.box.half.x, n.box.half.y };

			float delta[2]{ 0.0f, 0.0f };
			int   axes = 0;
			float cost = 0.0f;
			for (int a = 0; a < 2; ++a) {
				const int o = 1 - a;
				if (std::abs(dl[o]) > hn[o] + ho[o] + a_reach) {
					continue;  // not beside it along this axis
				}
				float bestD = a_reach;
				for (const float c : { hn[a] + ho[a], -(hn[a] + ho[a]), hn[a] - ho[a], -(hn[a] - ho[a]) }) {
					if (std::abs(c - dl[a]) < std::abs(bestD)) {
						bestD = c - dl[a];
					}
				}
				if (std::abs(bestD) < a_reach) {
					delta[a] = bestD;
					cost += std::abs(bestD);
					++axes;
				}
			}
			float dz = 0.0f;
			for (const float target : { n.box.Bottom(), n.box.Top() }) {
				const float c = target - mine.Bottom();
				if (std::abs(c) < a_reach && (dz == 0.0f || std::abs(c) < std::abs(dz))) {
					dz = c;
				}
			}
			if (axes == 0) {
				continue;
			}
			cost += std::abs(dz);
			if (cost < bestCost) {
				bestCost = cost;
				best.snapped = true;
				best.yawDeg = yaw;
				best.target = n.refID;
				best.pos = a_pos + n.box.axis[0] * delta[0] + n.box.axis[1] * delta[1] + RE::NiPoint3{ 0.0f, 0.0f, dz };
			}
		}
		return best;
	}

	std::optional<float> SupportBelow(const Box& a_box, RE::FormID a_ignoreRef)
	{
		const float top = a_box.Top() + 2.0f;
		std::optional<float> best;
		for (const auto [u, v] : { std::pair{ 0.0f, 0.0f }, { 0.85f, 0.85f }, { 0.85f, -0.85f }, { -0.85f, 0.85f }, { -0.85f, -0.85f } }) {
			RE::NiPoint3 p = a_box.center + a_box.axis[0] * (a_box.half.x * u) + a_box.axis[1] * (a_box.half.y * v);
			p.z = top;
			const auto hit = CastSurfaceRay(p, { 0.0f, 0.0f, -1.0f }, 8192.0f, a_ignoreRef);
			if (hit.hit && (!best || hit.pos.z > *best)) {
				best = hit.pos.z;
			}
		}
		return best;
	}
}
