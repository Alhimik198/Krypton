#include "Vision/VisionRenderer.h"
#include "UI/Localization.h"
#include "UI/Theme.h"
#include "Vision/DebugDraw3D.h"
#include "Vision/NavPathfinder.h"
#include "Vision/VisionRenderHelpers.h"

#include <RE/B/BSNavmesh.h>

// Draws the last snapshot of VisionScanner over the scene, every frame. Render thread. Ported from X-Ray.

namespace Krypton::Vision
{
	using UI::Tr;
	using UI::TrF;

	namespace
	{
		struct Marker
		{
			ImVec2     px;
			RE::FormID ref;
		};

		constexpr float     kPickRadius = 14.0f;
		std::vector<Marker> s_markers;  // render thread

		std::atomic<std::uint64_t> s_lastRenderUs{ 0 };
		std::atomic<int>           s_lastVtxCount{ 0 };

		class LabelPlacer
		{
		public:
			void Reset(float a_vw, float a_vh, bool a_avoidOverlap)
			{
				vw_ = a_vw;
				vh_ = a_vh;
				avoidOverlap_ = a_avoidOverlap;
				placed_.clear();
			}

			bool Place(const ImVec2& a_anchor, float a_boxW, float a_boxH, bool a_priority, ImVec2& a_outTL)
			{
				constexpr float kMargin = 10.0f;
				const float     maxX = std::max(kMargin, vw_ - a_boxW - kMargin);
				const float     maxY = std::max(kMargin, vh_ - a_boxH - kMargin);

				auto clampPt = [&](float x, float y) -> ImVec2 {
					return ImVec2(std::clamp(x, kMargin, maxX), std::clamp(y, kMargin, maxY));
				};

				const ImVec2 base = clampPt(a_anchor.x - a_boxW * 0.5f, a_anchor.y - a_boxH - 22.0f);
				if (!avoidOverlap_) {
					placed_.push_back({ base.x, base.y, base.x + a_boxW, base.y + a_boxH });
					a_outTL = base;
					return true;
				}

				const float stepY = a_boxH + 8.0f;
				struct Offset { float dx, dy; };
				const std::array<Offset, 9> candidates{ {
					{ -a_boxW * 0.5f, -a_boxH - 22.0f },
					{ -a_boxW * 0.5f, 22.0f },
					{ 22.0f, -a_boxH * 0.5f },
					{ -a_boxW - 22.0f, -a_boxH * 0.5f },
					{ 18.0f, -a_boxH - 16.0f },
					{ -a_boxW - 18.0f, -a_boxH - 16.0f },
					{ 18.0f, 16.0f },
					{ -a_boxW - 18.0f, 16.0f },
					{ -a_boxW * 0.5f, -a_boxH - 22.0f - stepY }
				} };

				float  bestDistSq = 1e12f;
				ImVec2 bestTL = base;
				bool   foundFree = false;

				for (const auto& off : candidates) {
					const ImVec2 cand = clampPt(a_anchor.x + off.dx, a_anchor.y + off.dy);
					if (!OverlapsAny(cand.x, cand.y, cand.x + a_boxW, cand.y + a_boxH)) {
						const float cx = cand.x + a_boxW * 0.5f - a_anchor.x;
						const float cy = cand.y + a_boxH * 0.5f - a_anchor.y;
						const float d2 = cx * cx + cy * cy;
						if (d2 < bestDistSq) {
							bestDistSq = d2;
							bestTL = cand;
							foundFree = true;
						}
					}
				}

				if (!foundFree && !a_priority) {
					return false;
				}

				placed_.push_back({ bestTL.x, bestTL.y, bestTL.x + a_boxW, bestTL.y + a_boxH });
				a_outTL = bestTL;
				return true;
			}

		private:
			bool OverlapsAny(float x1, float y1, float x2, float y2) const noexcept
			{
				for (const auto& r : placed_) {
					if (x1 < r.z + 5.0f && x2 + 5.0f > r.x && y1 < r.w + 5.0f && y2 + 5.0f > r.y) {
						return true;
					}
				}
				return false;
			}

			float               vw_{ 0.0f };
			float               vh_{ 0.0f };
			bool                avoidOverlap_{ false };
			std::vector<ImVec4> placed_;
		};

		struct CardSizeEntry
		{
			float boxW{ 0.0f };
			float boxH{ 0.0f };
		};

		void DrawGlassCard(
			ImDrawList*                     a_dl,
			LabelPlacer&                    a_placer,
			const ImVec2&                   a_anchorPx,
			ImU32                           a_accentCol,
			const std::vector<std::string>& a_rawLines,
			std::size_t                     a_entryIdx,
			std::uint64_t                   a_frameKey,
			bool                            a_drawLeaderLine,
			bool                            a_priority)
		{
			if (a_rawLines.empty()) return;

			static std::uint64_t              s_cachedFrame{ 0 };
			static std::vector<CardSizeEntry> s_sizeCache;
			if (s_cachedFrame != a_frameKey) {
				s_cachedFrame = a_frameKey;
				s_sizeCache.clear();
			}
			if (a_entryIdx >= s_sizeCache.size()) {
				s_sizeCache.resize(a_entryIdx + 1);
			}

			constexpr float padX = 9.0f;
			constexpr float padY = 5.0f;
			const float     lineH = ImGui::GetTextLineHeight() + 2.0f;

			CardSizeEntry& cached = s_sizeCache[a_entryIdx];
			if (cached.boxW <= 0.0f) {
				float maxW = 0.0f;
				for (const auto& raw : a_rawLines) {
					maxW = std::max(maxW, ImGui::CalcTextSize(raw.c_str(), raw.c_str() + raw.size()).x);
				}
				maxW = std::min(maxW, 340.0f);
				cached.boxW = maxW + padX * 2.0f + 5.0f;
				cached.boxH = static_cast<float>(a_rawLines.size()) * lineH + padY * 2.0f;
			}

			ImVec2 tl{};
			if (!a_placer.Place(a_anchorPx, cached.boxW, cached.boxH, a_priority, tl)) {
				a_dl->AddCircleFilled(a_anchorPx, 2.5f, RenderDetail::WithAlpha(a_accentCol, 0.55f), 8);
				return;
			}
			const ImVec2 br(tl.x + cached.boxW, tl.y + cached.boxH);

			if (a_drawLeaderLine) {
				const float cx = std::clamp(a_anchorPx.x, tl.x + 8.0f, br.x - 8.0f);
				const float cy = (br.y < a_anchorPx.y) ? br.y : ((tl.y > a_anchorPx.y) ? tl.y : std::clamp(a_anchorPx.y, tl.y + 6.0f, br.y - 6.0f));
				a_dl->AddCircleFilled(a_anchorPx, 3.0f, a_accentCol, 10);
				a_dl->AddLine(a_anchorPx, ImVec2(cx, cy), RenderDetail::WithAlpha(a_accentCol, 0.65f), 1.2f);
			}

			a_dl->AddRectFilled(tl, br, UI::Theme::kVisionGlassBg32, 5.0f);
			a_dl->AddRectFilled(tl, ImVec2(tl.x + 3.0f, br.y), a_accentCol, 2.0f);
			a_dl->AddRect(tl, br, RenderDetail::WithAlpha(a_accentCol, 0.72f), 5.0f, 0, 1.0f);

			float y = tl.y + padY;
			for (std::size_t i = 0; i < a_rawLines.size(); ++i) {
				const ImU32 textCol = (i == 0) ? IM_COL32(246, 249, 253, 252) : IM_COL32(194, 210, 226, 238);
				const auto& ln = a_rawLines[i];
				a_dl->AddText(ImVec2(tl.x + padX + 3.0f, y), textCol, ln.c_str(), ln.c_str() + ln.size());
				y += lineH;
			}
		}
	}

	bool RenderDetail::AddMarker(const ImVec2& a_px, RE::FormID a_ref, bool a_panelOpen)
	{
		if (!a_panelOpen) {
			return false;
		}
		s_markers.push_back({ a_px, a_ref });
		const ImVec2 m = ImGui::GetIO().MousePos;
		return !ImGui::GetIO().WantCaptureMouse && std::hypot(m.x - a_px.x, m.y - a_px.y) <= kPickRadius;
	}

	RE::FormID VisionRenderer::MarkerAt(float a_x, float a_y)
	{
		RE::FormID best = 0;
		float      bestDist = kPickRadius;
		for (const auto& m : s_markers) {
			if (const float d = std::hypot(m.px.x - a_x, m.px.y - a_y); d <= bestDist) {
				bestDist = d;
				best = m.ref;
			}
		}
		return best;
	}

	void VisionRenderer::Render(
		const VisionFrameData&      a_data,
		const VisionSettings& a_cfg,
		float                       a_viewW,
		float                       a_viewH,
		bool                        a_panelOpen,
		RE::FormID                  a_selected)
	{
		s_markers.clear();
		if (!a_cfg.masterEnabled || (!a_panelOpen && !a_cfg.showWhenMenuClosed)) {
			return;
		}

		auto*       cam = RE::Main::WorldRootCamera();
		ImDrawList* dl = ImGui::GetBackgroundDrawList();
		if (!dl) {
			return;
		}

		const auto rt0 = std::chrono::steady_clock::now();
		const int  vtxStart = dl->VtxBuffer.Size;
		const auto proj = DebugDraw3D::BuildCameraProj(cam, a_viewW, a_viewH);
		auto modeOn = [&](VisionMode m) -> bool {
			return a_cfg.modes[std::to_underlying(m)];
		};
		auto modeGeoOn = [&](VisionMode m) -> bool {
			return modeOn(m) && a_cfg.layers[std::to_underlying(m)].showGeometry;
		};
		auto entryModeGeoOn = [&](const VisionObjectEntry& e, VisionMode m) -> bool {
			if (!modeGeoOn(m)) return false;
			if (e.isSelected || e.matchedModeMask == 0) return true;
			return (e.matchedModeMask & (1u << std::to_underlying(m))) != 0;
		};

		// A. Multi-Cell Translucent Ground Sectors + Boundary Walls (World & Cells)
		if (proj.valid && modeGeoOn(VisionMode::WorldCells) && a_cfg.worldShowCellGrid) {
			const float worldAlpha = a_cfg.EffectiveLayerOpacity(VisionMode::WorldCells);
			char        secLblBuf[128];
			for (const auto& sec : a_data.cellSectors) {
				if (!sec.valid || sec.isInterior) continue;
				const ImU32 baseCol = sec.isCurrent ? UI::Theme::kVisionBlue32 : UI::Theme::kVisionPurple32;
				const float fAlpha = sec.isCurrent ? worldAlpha * 0.65f : worldAlpha * 0.35f;
				const float wAlpha = sec.isCurrent ? worldAlpha * 0.45f : 0.0f;
				const char* lblPtr = nullptr;
				if ((sec.isCurrent || a_cfg.density >= 1) && a_cfg.layers[std::to_underlying(VisionMode::WorldCells)].showLabels) {
					if (sec.cellName.empty()) {
						std::snprintf(secLblBuf, sizeof(secLblBuf), Tr("Cell (%d, %d)"), sec.gridX, sec.gridY);
					} else {
						std::snprintf(secLblBuf, sizeof(secLblBuf), "%s (%d, %d)", sec.cellName.c_str(), sec.gridX, sec.gridY);
					}
					lblPtr = secLblBuf;
				}
				DebugDraw3D::DrawCellSector3D(dl, proj,
					sec.minX, sec.minY, sec.maxX, sec.maxY, sec.groundZ, 220.0f,
					RenderDetail::WithAlpha(baseCol, fAlpha),
					RenderDetail::WithAlpha(baseCol, wAlpha),
					RenderDetail::WithAlpha(baseCol, sec.isCurrent ? 0.85f : 0.45f),
					lblPtr);
			}
		}

		// B. Live 3D Filled NavMesh (batched under ScopedNoAAFill for minimal vtx count)
		if (proj.valid && modeGeoOn(VisionMode::NavMesh) && a_data.navMesh) {
			using TF = RE::BSNavmeshTriangle::TriangleFlag;
			const auto& nm = *a_data.navMesh;
			const float navDist = std::max(100.0f, a_cfg.EffectiveLayerDistance(VisionMode::NavMesh));
			const float maxD2 = navDist * navDist;
			const float navAlpha = a_cfg.EffectiveLayerOpacity(VisionMode::NavMesh);

			{
				DebugDraw3D::ScopedNoAAFill navNoAA(dl);
				for (const auto& tri : nm.triangles) {
					const RE::NiPoint3 p0{ tri.v[0][0], tri.v[0][1], tri.v[0][2] };
					const RE::NiPoint3 p1{ tri.v[1][0], tri.v[1][1], tri.v[1][2] };
					const RE::NiPoint3 p2{ tri.v[2][0], tri.v[2][1], tri.v[2][2] };

					const float fade = 1.0f - 0.5f * std::clamp(tri.distSq / maxD2, 0.0f, 1.0f);
					ImU32       baseCol = IM_COL32(65, 195, 255, 255);
					if ((tri.flags & static_cast<std::uint16_t>(TF::kDeleted)) != 0) {
						baseCol = UI::Theme::kVisionRed32;
					} else if (tri.isObstacle) {
						baseCol = IM_COL32(235, 85, 225, 255);
					} else if (tri.isDoorPortal) {
						baseCol = UI::Theme::kVisionAmber32;
					} else if ((tri.flags & static_cast<std::uint16_t>(TF::kOverlapping)) != 0) {
						baseCol = UI::Theme::kVisionOrange32;
					} else if ((tri.flags & static_cast<std::uint16_t>(TF::kNoLargeCreatures)) != 0) {
						baseCol = UI::Theme::kVisionTeal32;
					} else if ((tri.flags & static_cast<std::uint16_t>(TF::kPreferred)) != 0) {
						baseCol = UI::Theme::kVisionGreen32;
					}

					const ImU32  triFill = (navAlpha > 0.005f) ? RenderDetail::WithAlpha(baseCol, std::max(navAlpha, 0.12f) * fade) : 0u;
					const ImU32  triWire = (tri.distSq <= maxD2 * 0.3025f) ? RenderDetail::WithAlpha(baseCol, 0.40f * fade) : 0u;
					std::uint8_t borderMask = 0;
					std::uint8_t linkMask = 0;
					if (a_cfg.navMeshShowBorders) {
						borderMask = static_cast<std::uint8_t>((tri.border[0] ? 1u : 0u) | (tri.border[1] ? 2u : 0u) | (tri.border[2] ? 4u : 0u));
						linkMask = static_cast<std::uint8_t>((tri.linkEdge[0] ? 1u : 0u) | (tri.linkEdge[1] ? 2u : 0u) | (tri.linkEdge[2] ? 4u : 0u));
					}
					DebugDraw3D::DrawNavTriangle3D(dl, proj, p0, p1, p2,
						triFill, triWire, borderMask, linkMask,
						RenderDetail::WithAlpha(IM_COL32(255, 255, 255, 255), 0.78f * fade),
						RenderDetail::WithAlpha(UI::Theme::kVisionAmber32, 0.90f * fade));
				}
			}

			if (a_cfg.navMeshShowCover) {
				constexpr ImU32             kCoverLime = IM_COL32(180, 235, 90, 255);
				const ImU32                 covFill = RenderDetail::WithAlpha(kCoverLime, 0.08f);
				const ImU32                 covEdge = RenderDetail::WithAlpha(kCoverLime, 0.80f);
				DebugDraw3D::ScopedNoAAFill covNoAA(dl);
				for (const auto& ce : nm.coverEdges) {
					const RE::NiPoint3 a0{ ce.a[0], ce.a[1], ce.a[2] };
					const RE::NiPoint3 b0{ ce.b[0], ce.b[1], ce.b[2] };
					const RE::NiPoint3 b1{ ce.b[0], ce.b[1], ce.b[2] + ce.height };
					const RE::NiPoint3 a1{ ce.a[0], ce.a[1], ce.a[2] + ce.height };
					DebugDraw3D::DrawFilledQuad3D(dl, proj, a0, b0, b1, a1, covFill, covEdge, 1.3f);
				}
			}

			if (a_cfg.navMeshShowPortals) {
				for (const auto& pe : nm.portalEdges) {
					const ImU32 col = (pe.edgeType == 1 || pe.edgeType == 2) ? UI::Theme::kVisionPurple32 : UI::Theme::kVisionAmber32;
					DebugDraw3D::DrawLine3D(dl, proj,
						{ pe.a[0], pe.a[1], pe.a[2] }, { pe.b[0], pe.b[1], pe.b[2] }, col, 2.6f);
				}
				for (const auto& dm : nm.doorMarkers) {
					ImVec2 dpx{};
					if (DebugDraw3D::ProjectPoint(proj, { dm.pos[0], dm.pos[1], dm.pos[2] }, dpx)) {
						dl->AddCircleFilled(dpx, 5.0f, UI::Theme::kVisionAmber32, 12);
						dl->AddText(ImVec2(dpx.x + 7.0f, dpx.y - 6.0f), UI::Theme::kVisionAmber32, dm.label.c_str());
					}
				}
			}
		}

		// C. Spatial Volumes (RoomBounds, Occlusion Planes, Triggers)
		if (proj.valid && a_data.volumes && (modeGeoOn(VisionMode::OcclusionRooms) || modeGeoOn(VisionMode::TriggersZones))) {
			const bool showOccRooms = modeGeoOn(VisionMode::OcclusionRooms);
			const bool showTriggers = modeGeoOn(VisionMode::TriggersZones);
			const float occAlpha = a_cfg.EffectiveLayerOpacity(VisionMode::OcclusionRooms);
			const float trigAlpha = a_cfg.EffectiveLayerOpacity(VisionMode::TriggersZones);
			const bool occLabels = a_cfg.layers[std::to_underlying(VisionMode::OcclusionRooms)].showLabels;
			const bool trigLabels = a_cfg.layers[std::to_underlying(VisionMode::TriggersZones)].showLabels;
			for (const auto& vol : *a_data.volumes) {
				if (vol.kind == 2 && !showTriggers) continue;
				if ((vol.kind == 0 || vol.kind == 1) && !showOccRooms) continue;

				const ImU32        baseCol = (vol.kind == 0) ? UI::Theme::kVisionBlue32 :
				                             (vol.kind == 1 ? UI::Theme::kVisionPurple32 : UI::Theme::kVisionOrange32);
				const float        va = (vol.kind == 2) ? trigAlpha : occAlpha;
				const ImU32        vFill = (va > 0.005f) ? RenderDetail::WithAlpha(baseCol, std::max(va, 0.12f)) : 0u;
				const ImU32        vEdge = RenderDetail::WithAlpha(baseCol, 0.82f);
				const RE::NiPoint3 c{ vol.center[0], vol.center[1], vol.center[2] };
				const RE::NiPoint3 he{ vol.halfExtents[0], vol.halfExtents[1], vol.halfExtents[2] };
				DebugDraw3D::DrawFilledOBB3D(dl, proj, c, he, vol.rot, vFill, vEdge, 1.4f);

				ImVec2 lpx{};
				if (DebugDraw3D::ProjectPoint(proj, c, lpx)) {
					dl->AddCircleFilled(lpx, 3.5f, vEdge, 10);
					const bool showVolLbl = (vol.kind == 2) ? trigLabels : occLabels;
					if (showVolLbl && a_cfg.density >= 1) {
						dl->AddText(ImVec2(lpx.x + 6.0f, lpx.y - 7.0f), vEdge, vol.label.c_str());
					}
				}
			}
		}

		static LabelPlacer s_placer;
		s_placer.Reset(a_viewW, a_viewH, a_cfg.avoidOverlap);

		if (proj.valid) {
			constexpr ImU32 kFxCol = IM_COL32(255, 110, 45, 235);
			const float     boundsAlpha = a_cfg.EffectiveLayerOpacity(VisionMode::ObjectBounds);
			const float     physAlpha = a_cfg.EffectiveLayerOpacity(VisionMode::Physics);
			const float     lightsAlpha = a_cfg.EffectiveLayerOpacity(VisionMode::Lights);
			const float     aiAlpha = a_cfg.EffectiveLayerOpacity(VisionMode::AIPerception);
			const float     fxAlpha = std::max({ lightsAlpha, a_cfg.EffectiveLayerOpacity(VisionMode::TriggersZones), aiAlpha });

			bool hasSelectedAiNpc = false;
			if (a_cfg.aiOnlySelectedNpc && modeOn(VisionMode::AIPerception)) {
				for (const auto& se : a_data.entries) {
					if (se.isSelected && se.hasAI) {
						hasSelectedAiNpc = true;
						break;
					}
				}
			}

			int nonPriorityCardCount = 0;
			for (std::size_t ei = 0; ei < a_data.entries.size(); ++ei) {
				const auto& entry = a_data.entries[ei];
				const RE::NiPoint3 worldPos{ entry.worldPos[0], entry.worldPos[1], entry.worldPos[2] };
				const RE::NiPoint3 anchorPos{ entry.anchorPos[0], entry.anchorPos[1], entry.anchorPos[2] };
				const ImU32        accent = RenderDetail::AccentForType(entry, a_cfg);
				const float        distFade = entry.isSelected ?
				                                  1.0f :
				                                  std::clamp(1.15f - entry.distance / std::max(a_cfg.maxDistance, 200.0f), 0.28f, 1.0f);

				if (entryModeGeoOn(entry, VisionMode::ObjectBounds)) {
					RenderDetail::RenderBoundsOverlay(dl, proj, entry, a_cfg, distFade, boundsAlpha);
				}
				if (entryModeGeoOn(entry, VisionMode::Physics)) {
					RenderDetail::RenderPhysicsOverlay(dl, proj, entry, a_cfg, distFade, physAlpha);
				}
				if (entryModeGeoOn(entry, VisionMode::Lights)) {
					RenderDetail::RenderLightOverlay(dl, proj, entry, a_cfg, distFade, lightsAlpha, a_panelOpen);
				}
				if (entryModeGeoOn(entry, VisionMode::SceneGraph)) {
					RenderDetail::RenderSceneGraphOverlay(dl, proj, entry, a_cfg);
				}
				if (entryModeGeoOn(entry, VisionMode::AIPerception) && entry.hasAI &&
					entry.aiDetectorEligible && (!a_cfg.aiOnlySelectedNpc || !hasSelectedAiNpc || entry.isSelected)) {
					RenderDetail::RenderAiPerceptionOverlay(dl, proj, entry, a_cfg, distFade, aiAlpha);
				}
				if (entry.hasEffectRadius && entry.effectRadius > 1.0f &&
					(entryModeGeoOn(entry, VisionMode::Lights) ||
					 entryModeGeoOn(entry, VisionMode::TriggersZones) ||
					 entryModeGeoOn(entry, VisionMode::AIPerception))) {
					const float fxR = std::min(entry.effectRadius, 4096.0f);
					DebugDraw3D::DrawFilledSphere3D(dl, proj, worldPos, fxR,
						(fxAlpha > 0.005f) ? RenderDetail::WithAlpha(kFxCol, std::max(fxAlpha * 0.80f, 0.14f) * distFade) : 0u,
						RenderDetail::WithAlpha(kFxCol, 0.90f * distFade), 1.5f);
				}

				if (entryModeGeoOn(entry, VisionMode::ReferenceLinks)) {
					RenderDetail::RenderLinksOverlay(dl, proj, entry, a_cfg);
				}

				if (entry.cardLines.empty()) {
					continue;
				}
				ImVec2 anchorPx{};
				if (!DebugDraw3D::ProjectPoint(proj, anchorPos, anchorPx)) {
					continue;
				}
				if (anchorPx.x < 0.0f || anchorPx.x > a_viewW || anchorPx.y < 0.0f || anchorPx.y > a_viewH) {
					continue;
				}

				if (!entry.is3DLoaded) {
					RenderDetail::AddMarker(anchorPx, entry.refFormID, a_panelOpen);
				}

				const bool isPrio = entry.isSelected;
				if (!isPrio && nonPriorityCardCount >= 20) {
					dl->AddCircleFilled(anchorPx, 2.5f, RenderDetail::WithAlpha(accent, 0.55f), 8);
					continue;
				}
				if (!isPrio) {
					++nonPriorityCardCount;
				}
				DrawGlassCard(dl, s_placer, anchorPx, accent, entry.cardLines, ei, a_data.scanSeq, a_cfg.showLeaderLines, isPrio);
			}
		}

		// D. Active 3D NavMesh Walk Test Route
		if (proj.valid && NavPathfinder::GetSingleton()->HasActivePath()) {
			const auto walk = NavPathfinder::GetSingleton()->GetLastResult();
			if (walk.valid && !walk.pathPoints.empty()) {
				const ImU32 pathCol = walk.reachable ? IM_COL32(255, 224, 55, 245) : UI::Theme::kVisionRed32;
				for (std::size_t i = 1; i < walk.pathPoints.size(); ++i) {
					DebugDraw3D::DrawLine3D(dl, proj, walk.pathPoints[i - 1], walk.pathPoints[i], pathCol, 3.2f);
					ImVec2 wp{};
					if (DebugDraw3D::ProjectPoint(proj, walk.pathPoints[i], wp)) {
						dl->AddCircleFilled(wp, 3.0f, pathCol, 8);
					}
				}
				const RE::NiPoint3 sPt{ walk.startPos[0], walk.startPos[1], walk.startPos[2] };
				const RE::NiPoint3 gPt{ walk.goalPos[0], walk.goalPos[1], walk.goalPos[2] };
				const RE::NiPoint3 cPt{ walk.closestReachedPos[0], walk.closestReachedPos[1], walk.closestReachedPos[2] };
				ImVec2             spx{}, gpx{};
				if (DebugDraw3D::ProjectPoint(proj, sPt, spx)) {
					dl->AddCircleFilled(spx, 6.0f, UI::Theme::kVisionGreen32, 14);
					dl->AddText(ImVec2(spx.x + 8.0f, spx.y - 8.0f), UI::Theme::kVisionGreen32, Tr("Start"));
				}
				if (DebugDraw3D::ProjectPoint(proj, gPt, gpx)) {
					dl->AddCircle(gpx, 9.0f, UI::Theme::kVisionCyan32, 16, 2.5f);
					dl->AddText(ImVec2(gpx.x + 10.0f, gpx.y - 8.0f), UI::Theme::kVisionCyan32, walk.reachable ? Tr("Can be reached") : Tr("Cannot be reached"));
				}
				if (!walk.reachable) {
					ImVec2 cpx{};
					if (DebugDraw3D::ProjectPoint(proj, cPt, cpx)) {
						dl->AddLine({ cpx.x - 8, cpx.y - 8 }, { cpx.x + 8, cpx.y + 8 }, UI::Theme::kVisionRed32, 3.0f);
						dl->AddLine({ cpx.x + 8, cpx.y - 8 }, { cpx.x - 8, cpx.y + 8 }, UI::Theme::kVisionRed32, 3.0f);
					}
				}
			}
		}

		if (proj.valid && modeGeoOn(VisionMode::Audio)) {
			RenderDetail::RenderSoundSources(dl, proj, a_data, a_cfg, a_selected, a_panelOpen);
			if (a_cfg.audioShowDynamicSounds) {
				RenderDetail::RenderPlayingSounds(dl, proj, a_data, a_cfg);
			}
		}

		// Status plate in the corner: what is on and where we are. With the panel open the panel says it.
		if (!a_panelOpen && a_cfg.worldShowTelemetryHud) {
			static std::uint64_t          s_lastSeq = 0;
			static std::string            s_line1;
			static std::string            s_line2;
			if (s_lastSeq != a_data.scanSeq || s_line1.empty()) {
				s_lastSeq = a_data.scanSeq;
				s_line1.clear();
				int count = 0;
				for (std::size_t i = 0; i < a_cfg.modes.size(); ++i) {
					if (a_cfg.modes[i] && ++count <= 4) {
						s_line1 += (s_line1.empty() ? "" : ", ") + std::string(Tr(VisionModeName(static_cast<VisionMode>(i))));
					}
				}
				if (count > 4) {
					s_line1 += std::format(" +{}", count - 4);
				}
				const auto& t = a_data.telemetry;
				s_line2.clear();
				if (!t.cellName.empty()) {
					const int minutes = static_cast<int>(t.gameHour * 60.0f);
					s_line2 = TrF("{} | {:02}:{:02} | {} | objects {} | active NPCs {}", t.cellName, (minutes / 60) % 24, minutes % 60,
						t.weatherName.empty() ? std::string("-") : t.weatherName, a_data.entries.size(), t.highActors);
				}
			}
			const ImVec2 s1 = ImGui::CalcTextSize(s_line1.c_str());
			const ImVec2 s2 = s_line2.empty() ? ImVec2(0.0f, 0.0f) : ImGui::CalcTextSize(s_line2.c_str());
			const ImVec2 tl(16.0f, 16.0f);
			const ImVec2 br(tl.x + std::max(s1.x, s2.x) + 20.0f, tl.y + s1.y + s2.y + 14.0f);
			dl->AddRectFilled(tl, br, UI::Theme::kVisionGlassBg32, 6.0f);
			dl->AddText(ImVec2(tl.x + 10.0f, tl.y + 5.0f), UI::Theme::kVisionCyan32, s_line1.c_str());
			dl->AddText(ImVec2(tl.x + 10.0f, tl.y + 7.0f + s1.y), IM_COL32(210, 224, 238, 240), s_line2.c_str());
		}

		const auto rt1 = std::chrono::steady_clock::now();
		s_lastRenderUs.store(
			static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(rt1 - rt0).count()),
			std::memory_order_relaxed);
		s_lastVtxCount.store(dl->VtxBuffer.Size - vtxStart, std::memory_order_relaxed);
	}

	std::uint64_t VisionRenderer::GetLastRenderUs() noexcept
	{
		return s_lastRenderUs.load(std::memory_order_relaxed);
	}

	int VisionRenderer::GetLastVtxCount() noexcept
	{
		return s_lastVtxCount.load(std::memory_order_relaxed);
	}
}
