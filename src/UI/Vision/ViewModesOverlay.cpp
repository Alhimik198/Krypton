#include "Core/MainTask.h"
#include "Preview/PreviewSession.h"
#include "UI/PanelRegistry.h"
#include "UI/ViewModesUI.h"
#include "Utils/FormUtils.h"
#include "Vision/ViewStats.h"
#include "Vision/NavPathfinder.h"
#include "Vision/VisionConfig.h"
#include "Vision/VisionRenderer.h"
#include "Vision/VisionScanner.h"
#include "World/WorldLayers.h"

// Runs the view modes frame by frame: asks for scans while something is shown, stops everything the
// moment it is not, and draws the last scan.

namespace Krypton::UI::ViewModes
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		struct State  // render thread
		{
			bool              scanning{ false };
			bool              listening{ false };  // watching played sounds
			std::uint32_t     revision{ 0 };
			Clock::time_point lastForce{};
			Clock::time_point lastResolve{};
		};

		State             g;
		std::atomic<bool> g_resolvePending{ false };
	}

	void Tick(bool a_panelOpen, bool a_onScreen)
	{
		if (a_panelOpen) {
			FormUtils::PrepareEditorIDs();  // in the background, before a mode or a list needs them
		}
		auto* mgr = Vision::VisionConfig::GetSingleton();
		PluginHighlight::ReleaseIfOff(a_panelOpen);
		mgr->MaybeSave();

		const bool shown = a_panelOpen || mgr->IsHudOverlayActive();
		const bool scan = shown && mgr->NeedsScan();
		if (g.scanning && !scan) {
			Core::QueueMainTask([]() { Vision::VisionScanner::GetSingleton()->Clear(); });
			Vision::NavPathfinder::GetSingleton()->Clear();
		}
		g.scanning = scan;

		const bool listen = shown && mgr->IsModeOn(Vision::VisionMode::Audio) && mgr->GetVision().audioShowDynamicSounds;
		if (listen != g.listening) {
			g.listening = listen;
			World::PlayingSounds::SetEnabled(listen);
		}

		Vision::ViewStats::Tick(a_onScreen && (scan || (shown && mgr->IsModeOn(Vision::VisionMode::PluginColors))));
		if (!a_onScreen) {
			return;  // a pause, a menu or a loading screen: what was found stays, nothing new is collected
		}

		const auto now = Clock::now();
		if (listen && now - g.lastResolve > std::chrono::milliseconds(100) && !g_resolvePending.exchange(true)) {
			g.lastResolve = now;
			Core::QueueMainTask([]() {
				Vision::ViewStats::Timer timer(Vision::ViewStats::Part::PlayedSounds);
				World::PlayingSounds::Resolve();
				g_resolvePending.store(false);
			});
		}
		if (!scan) {
			return;
		}
		// A changed setting is seen at once, but a dragged slider does not cause a scan per frame.
		bool force = false;
		if (const auto rev = mgr->Revision(); rev != g.revision && now - g.lastForce > std::chrono::milliseconds(150)) {
			g.revision = rev;
			g.lastForce = now;
			force = true;
		}
		Vision::VisionScanner::GetSingleton()->Update(a_panelOpen, force);
	}

	void Draw(const Preview::SessionSnapshot& a_snap, float a_viewW, float a_viewH, bool a_panelOpen)
	{
		PluginHighlight::DrawOverlay(a_viewW, a_viewH);
		if (!g.scanning) {
			return;
		}
		const auto cfg = Vision::VisionConfig::GetSingleton()->GetVision();
		const auto frame = Vision::VisionScanner::GetSingleton()->GetSnapshot();
		Vision::VisionRenderer::Render(*frame, cfg, a_viewW, a_viewH, a_panelOpen, a_snap.active ? a_snap.report.refFormID : 0);
		if (!cfg.showRadar) {
			return;
		}
		static const std::string s_noKey;
		Vision::ViewStats::Timer timer(Vision::ViewStats::Part::DrawRadar);
		Radar::Draw(*frame, cfg, PanelContext{ a_snap, s_noKey }, a_panelOpen);
	}

	RE::FormID MarkerAt(float a_x, float a_y)
	{
		return g.scanning ? Vision::VisionRenderer::MarkerAt(a_x, a_y) : 0;
	}
}
