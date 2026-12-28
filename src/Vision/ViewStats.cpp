#include "Vision/ViewStats.h"
#include "Vision/VisionConfig.h"

#include <nlohmann/json.hpp>

namespace Krypton::Vision::ViewStats
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr auto        kPeriod = std::chrono::seconds(30);
		constexpr auto        kShortest = std::chrono::seconds(3);  // shorter looks are not worth a line
		constexpr std::size_t kParts = static_cast<std::size_t>(Part::Count);
		constexpr std::array<const char*, kParts> kNames{
			"references", "radar objects", "objects", "sounds", "cells", "navmesh", "volumes",
			"plugin colors", "played sounds", "drawing", "radar drawing"
		};

		struct Sum
		{
			std::uint64_t us{ 0 };
			std::uint64_t max{ 0 };
			std::uint32_t count{ 0 };

			void Add(std::uint64_t a_us)
			{
				us += a_us;
				max = std::max(max, a_us);
				++count;
			}
			double Avg() const { return count ? static_cast<double>(us) / count / 1000.0 : 0.0; }
			double Max() const { return static_cast<double>(max) / 1000.0; }
		};

		struct Window
		{
			std::array<Sum, kParts> parts{};
			Sum                     steps;
			Sum                     scans;
			std::uint64_t           scanFrames{ 0 };
			std::size_t             objects{ 0 };
			int                     vertices{ 0 };
			Clock::time_point       start{};
			bool                    running{ false };
		};

		std::mutex g_lock;
		Window     g_w;
		Window     g_last;      // the one the last line was about
		double     g_lastSec{ 0.0 };

		nlohmann::json ToJson(const Window& a_w, double a_seconds)
		{
			const auto     ms = [](double a_v) { return std::round(a_v * 1000.0) / 1000.0; };
			nlohmann::json parts = nlohmann::json::object();
			for (std::size_t i = 0; i < kParts; ++i) {
				if (const auto& p = a_w.parts[i]; p.count > 0) {
					parts[kNames[i]] = { { "count", p.count }, { "avg_ms", ms(p.Avg()) }, { "max_ms", ms(p.Max()) } };
				}
			}
			return { { "seconds", ms(a_seconds) }, { "scans", a_w.scans.count },
				{ "frames_per_scan", ms(a_w.scans.count ? static_cast<double>(a_w.scanFrames) / a_w.scans.count : 0.0) }, { "scan_avg_ms", ms(a_w.scans.Avg()) },
				{ "scan_max_ms", ms(a_w.scans.Max()) }, { "frame_max_ms", ms(a_w.steps.Max()) }, { "objects", a_w.objects }, { "vertices", a_w.vertices }, { "parts", parts } };
		}

		void Log(const Window& a_w, Clock::duration a_span)
		{
			const auto  cfg = VisionConfig::GetSingleton()->GetVision();
			std::string modes;
			for (std::size_t i = 0; i < cfg.modes.size(); ++i) {
				if (cfg.modes[i]) {
					modes += (modes.empty() ? "" : ", ") + std::string(VisionModeKey(static_cast<VisionMode>(i)));
				}
			}
			if (cfg.showRadar) {
				modes += modes.empty() ? "radar" : ", radar";
			}
			std::string parts;
			for (std::size_t i = 0; i < kParts; ++i) {
				if (a_w.parts[i].count > 0) {
					parts += std::format("{}{} {:.2f}/{:.2f}", parts.empty() ? "" : ", ", kNames[i], a_w.parts[i].Avg(), a_w.parts[i].Max());
				}
			}
			logger::info(
				"[ViewModes] {:.0f} s, on now: {}. {} scans of {:.1f} frames, {:.2f} ms each (max {:.2f}), the most in one frame {:.2f} ms; "
				"up to {} objects, {} vertices. Avg/max ms: {}.",
				std::chrono::duration<double>(a_span).count(), modes.empty() ? "nothing" : modes, a_w.scans.count,
				a_w.scans.count ? static_cast<double>(a_w.scanFrames) / a_w.scans.count : 0.0, a_w.scans.Avg(), a_w.scans.Max(), a_w.steps.Max(),
				a_w.objects, a_w.vertices, parts.empty() ? "none" : parts);
		}
	}

	void Add(Part a_part, std::uint64_t a_us)
	{
		std::scoped_lock lk(g_lock);
		g_w.parts[static_cast<std::size_t>(a_part)].Add(a_us);
	}

	void AddStep(std::uint64_t a_us)
	{
		std::scoped_lock lk(g_lock);
		g_w.steps.Add(a_us);
	}

	void AddScan(std::uint32_t a_frames, std::uint64_t a_us, std::size_t a_objects)
	{
		std::scoped_lock lk(g_lock);
		g_w.scans.Add(a_us);
		g_w.scanFrames += a_frames;
		g_w.objects = std::max(g_w.objects, a_objects);
	}

	void AddVertices(int a_count)
	{
		std::scoped_lock lk(g_lock);
		g_w.vertices = std::max(g_w.vertices, a_count);
	}

	nlohmann::json Json()
	{
		std::scoped_lock lk(g_lock);
		return { { "now", g_w.running ? ToJson(g_w, std::chrono::duration<double>(Clock::now() - g_w.start).count()) : nlohmann::json(nullptr) },
			{ "last", g_lastSec > 0.0 ? ToJson(g_last, g_lastSec) : nlohmann::json(nullptr) } };
	}

	void Tick(bool a_shown)
	{
		static bool s_running = false;  // render thread
		if (!a_shown && !s_running) {
			return;
		}
		const auto      now = Clock::now();
		Window          done;
		Clock::duration span{};
		{
			std::scoped_lock lk(g_lock);
			if (!g_w.running) {
				g_w = {};
				g_w.start = now;
				g_w.running = a_shown;
				s_running = a_shown;
				return;
			}
			span = now - g_w.start;
			if (a_shown && span < kPeriod) {
				return;
			}
			done = g_w;
			if (span >= kShortest) {
				g_last = g_w;
				g_lastSec = std::chrono::duration<double>(span).count();
			}
			g_w = {};
			g_w.start = now;
			g_w.running = a_shown;
			s_running = a_shown;
		}
		if (span >= kShortest) {
			Log(done, span);
		}
	}
}
