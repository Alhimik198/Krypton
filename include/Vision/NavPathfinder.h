#pragma once

namespace Krypton::Vision
{
	// Walk test: a path over the loaded navmeshes, the way an NPC would go. Ported from X-Ray.
	struct NavPathResult
	{
		bool                      valid{ false };
		bool                      reachable{ false };
		float                     startPos[3]{};
		float                     goalPos[3]{};
		float                     closestReachedPos[3]{};
		std::vector<RE::NiPoint3> pathPoints;
		std::size_t               visitedTriangles{ 0 };
		float                     pathLength{ 0.0f };
		std::string               problem;           // why no path could be looked for (English UI string)
		float                     leftToGoal{ 0.0f };
	};

	class NavPathfinder
	{
	public:
		static NavPathfinder* GetSingleton();

		// Must be called on the main game thread (reads live BSNavmesh graphs)
		NavPathResult ComputeWalkPath(const RE::NiPoint3& a_start, const RE::NiPoint3& a_goal);
		NavPathResult GetLastResult() const;
		bool          HasActivePath() const noexcept { return hasActivePath_.load(std::memory_order_acquire); }
		void          Clear();

	private:
		NavPathfinder() = default;

		mutable std::mutex mutex_;
		NavPathResult      lastResult_{};
		std::atomic<bool>  hasActivePath_{ false };
	};
}
