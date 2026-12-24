#pragma once

#include "Vision/VisionData.h"
#include "Vision/VisionEntryBuilder.h"

namespace Krypton::Vision
{
	// Reads the world for the view modes. A scan is a job made of steps: each frame does as much of it as
	// fits a couple of milliseconds, and the result is shown when all of it is ready.
	class VisionScanner
	{
	public:
		static VisionScanner* GetSingleton();

		// Every frame while the modes are on screen: starts a scan when one is due (or forced) and moves
		// the running one along.
		void                                   Update(bool a_panelOpen, bool a_force);
		void                                   Clear();  // main thread
		std::shared_ptr<const VisionFrameData> GetSnapshot() const;

	private:
		struct Job;

		// What the navmesh or the volumes were collected for; collected again when it differs.
		struct GeometryKey
		{
			RE::FormID cell{ 0 };
			float      distance{ -1.0f };
			int        maxTriangles{ 0 };
			bool       cover{ false };
			bool       portals{ false };

			bool operator==(const GeometryKey&) const = default;
		};

		VisionScanner();
		~VisionScanner();

		bool IsDue(bool a_panelOpen);

		// Main thread.
		void Step();
		bool Begin();
		bool RunStage(Job& a_job, std::int64_t a_deadlineUs);  // true: the stage is finished
		void GatherReferences(Job& a_job);
		bool BuildRadarObjects(Job& a_job, std::int64_t a_deadlineUs);
		bool BuildObjects(Job& a_job, std::int64_t a_deadlineUs);
		void CollectWorld(Job& a_job);
		void UpdateNavMesh(Job& a_job);
		void UpdateVolumes(Job& a_job);
		void Publish(Job& a_job);

		mutable std::mutex                     mutex_;
		std::shared_ptr<const VisionFrameData> frameData_{ std::make_shared<const VisionFrameData>() };

		// Render thread.
		std::chrono::steady_clock::time_point lastScanTime_{};
		RE::NiPoint3                          lastScanPos_{};
		float                                 lastScanYaw_{ 0.0f };
		bool                                  forced_{ false };

		std::atomic<bool>          stepPending_{ false };
		std::atomic<bool>          jobRunning_{ false };
		std::atomic<std::uint64_t> lastScanDurationUs_{ 0 };

		// Main thread.
		std::unique_ptr<Job>                                job_;
		RE::FormID                                          lastScanCellID_{ 0 };
		FixedShapeCache                                     fixedHavokCache_;
		std::shared_ptr<const VisionNavMeshData>            cachedNavMesh_{ std::make_shared<const VisionNavMeshData>() };
		std::shared_ptr<const std::vector<VisionVolumeBox>> cachedVolumes_{ std::make_shared<const std::vector<VisionVolumeBox>>() };
		GeometryKey                                         navKey_;
		GeometryKey                                         volumesKey_;
		RE::NiPoint3                                        navOrigin_{};
		RE::NiPoint3                                        volumesOrigin_{};
	};
}
