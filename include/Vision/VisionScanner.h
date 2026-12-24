#pragma once

#include "Vision/VisionData.h"
#include "Vision/VisionEntryBuilder.h"

namespace Krypton::Vision
{
	class VisionScanner
	{
	public:
		static VisionScanner* GetSingleton();

		void                                   RequestScanIfDue(bool a_panelOpen);
		void                                   ForceScan();
		void                                   Clear();
		std::shared_ptr<const VisionFrameData> GetSnapshot() const;

	private:
		VisionScanner() = default;

		void ScanNow();

		mutable std::mutex                     mutex_;
		std::shared_ptr<const VisionFrameData> frameData_{ std::make_shared<const VisionFrameData>() };
		std::chrono::steady_clock::time_point  lastScanTime_{};
		RE::NiPoint3                           lastScanPos_{};
		float                                  lastScanYaw_{ 0.0f };
		std::atomic<bool>                      scanPending_{ false };
		RE::FormID                             lastScanCellID_{ 0 };

		// Throttled cache for heavier geometry (NavMesh / Spatial Volumes)
		std::shared_ptr<const VisionNavMeshData>            cachedNavMesh_{ std::make_shared<const VisionNavMeshData>() };
		std::shared_ptr<const std::vector<VisionVolumeBox>> cachedVolumes_{ std::make_shared<const std::vector<VisionVolumeBox>>() };
		RE::FormID                            cachedCellID_{ 0 };
		RE::NiPoint3                          cachedNavOrigin_{};
		std::chrono::steady_clock::time_point lastGeoScanTime_{};
		std::atomic<bool>                     forceGeoRebuild_{ true };
		int                                   cachedKinds_{ 0 };
		std::atomic<std::uint64_t>            lastScanDurationUs_{ 0 };
		FixedShapeCache                       fixedHavokCache_;
	};
}