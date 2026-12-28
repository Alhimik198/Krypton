#pragma once

// What the view modes cost, for the log: a line every 30 seconds while something is shown, and one when it
// stops. PerfMonitor sees the same work, but only as "a task" and "the overlay".

#include <nlohmann/json_fwd.hpp>

namespace Krypton::Vision::ViewStats
{
	enum class Part : std::uint8_t
	{
		// steps of a scan, main thread
		References = 0,
		RadarObjects,
		Objects,
		Sounds,
		World,
		NavMesh,
		Volumes,
		// other main-thread work
		PluginColors,
		PlayedSounds,
		// render thread
		Draw,
		DrawRadar,
		Count
	};

	void Add(Part a_part, std::uint64_t a_us);
	void AddStep(std::uint64_t a_us);  // all the scan work done in one frame
	void AddScan(std::uint32_t a_frames, std::uint64_t a_us, std::size_t a_objects);
	void AddVertices(int a_count);
	void Tick(bool a_shown);  // every frame
	nlohmann::json Json();    // any thread: the numbers since the last line of the log, and those of that line

	class Timer
	{
	public:
		explicit Timer(Part a_part) noexcept :
			part_(a_part), t0_(std::chrono::steady_clock::now()) {}
		~Timer() { Add(part_, static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0_).count())); }
		Timer(const Timer&) = delete;
		Timer& operator=(const Timer&) = delete;

	private:
		Part                                  part_;
		std::chrono::steady_clock::time_point t0_;
	};
}
