#include "UI/ViewModesUI.h"
#include "UI/Localization.h"
#include "Core/MainTask.h"
#include "Preview/PreviewSession.h"
#include "UI/DiagnosticsUI.h"
#include "UI/PanelRegistry.h"
#include "UI/Settings.h"
#include "UI/Theme.h"
#include "Utils/FormUtils.h"
#include "Vision/VisionConfig.h"
#include "Vision/NavPathfinder.h"
#include "Vision/VisionScanner.h"

#include <RE/B/BSNavmesh.h>

// Radar: a map of the surroundings seen from above, with search and a walk test over the navmesh.
// Ported from X-Ray.

namespace Krypton::UI
{
	namespace
	{
		void Queue(std::function<void()> a_fn, std::source_location a_loc = std::source_location::current())
		{
			Core::QueueMainTask(std::move(a_fn), a_loc);
		}

		ImU32 WithAlpha(ImU32 a_col, float a_alpha01)
		{
			const auto a = static_cast<std::uint32_t>(std::clamp(a_alpha01, 0.0f, 1.0f) * 255.0f);
			return (a_col & 0x00FFFFFFu) | (a << 24);
		}

		std::string WalkText(const Vision::NavPathResult& a_walk)
		{
			if (!a_walk.problem.empty()) {
				return Tr(a_walk.problem.c_str());
			}
			return a_walk.reachable ? TrF("Can be reached, {:.0f} to walk", a_walk.pathLength) :
			                          TrF("Cannot be reached: the path stops {:.0f} short of the goal", a_walk.leftToGoal);
		}

		struct ScopedNoAAAll
		{
			ImDrawList*     dl{ nullptr };
			ImDrawListFlags prevFlags{ 0 };

			explicit ScopedNoAAAll(ImDrawList* a_dl) noexcept :
				dl(a_dl), prevFlags(a_dl ? a_dl->Flags : 0)
			{
				if (dl) {
					dl->Flags &= ~(ImDrawListFlags_AntiAliasedFill | ImDrawListFlags_AntiAliasedLines);
				}
			}

			~ScopedNoAAAll() noexcept
			{
				if (dl) {
					dl->Flags = prevFlags;
				}
			}
		};
	}

	void Radar::Draw(const Vision::VisionFrameData& a_frame, const Vision::VisionSettings& a_cfg, const PanelContext& a_ctx, bool a_panelOpen)
	{
		if (!a_cfg.showRadar) return;
		if (!a_panelOpen && !a_cfg.showWhenMenuClosed) return;

		static bool s_showNav = true;
		static bool s_showLights = true;
		static bool s_showLightRadiiFill = false;
		static bool s_showSounds = true;
		static bool s_showActors = true;
		static bool s_showDoors = true;
		static bool s_showContainers = true;
		static bool s_showVolumes = true;
		static bool s_showSearchDrawer = true;
		static int  s_filterCategory = 0;  // 0=All,1=NPC,2=Light,3=Sound,4=Door,5=Cont,6=Conflict
		static char s_searchBuf[128]{};

		const RE::FormID selectedID = a_ctx.snap.active ? a_ctx.snap.report.refFormID : 0;
		auto cfgMut = a_cfg;
		bool cfgChanged = false;

		const ImGuiViewport* vp = ImGui::GetMainViewport();
		// Beside the left panel, not over it (its width: see BeginDock).
		const auto& ui = Settings::GetSingleton()->Get();
		const float dock = !ui.leftDockOpen ? 0.0f : ui.leftDockW > 0.0f ? ui.leftDockW : std::clamp(vp->WorkSize.x * 0.16f, 240.0f, 340.0f);
		ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + dock + 18.0f, vp->WorkPos.y + ImGui::GetFrameHeight() * 2.0f + 40.0f), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 27.0f, 540.0f), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSizeConstraints(ImVec2(ImGui::GetFontSize() * 23.0f, 290.0f), ImVec2(1100.0f, 1000.0f));

		const ImGuiWindowFlags wflags = a_panelOpen ?
		                                    ImGuiWindowFlags_NoCollapse :
		                                    (ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar);

		bool open = true;
		if (!ImGui::Begin(Tr("Radar###KryptonRadarMap"), a_panelOpen ? &open : nullptr, wflags)) {
			ImGui::End();
			return;
		}
		if (a_panelOpen && !open) {
			cfgMut.showRadar = false;
			Vision::VisionConfig::GetSingleton()->SetVision(cfgMut);
			ImGui::End();
			return;
		}

		// Top control bar (visible cleanly when interactive or compact header)
		if (a_panelOpen) {
			ImGui::SetNextItemWidth(90.0f);
			cfgChanged |= ImGui::SliderFloat("##radZoom", &cfgMut.radarZoom, 0.35f, 5.0f, "%.2fx");
			ImGui::SameLine();
			if (ImGui::SmallButton(cfgMut.radarRotateWithPlayer ? Tr("Turns with you##rad") : Tr("North on top##rad"))) {
				cfgMut.radarRotateWithPlayer = !cfgMut.radarRotateWithPlayer;
				cfgChanged = true;
			}
			ImGui::SameLine();
			if (cfgMut.colorByPlugin) Theme::PushActiveButtonStyle();
			if (ImGui::SmallButton(Tr("By plugin##rad"))) {
				cfgMut.colorByPlugin = !cfgMut.colorByPlugin;
				cfgChanged = true;
			}
			if (cfgMut.colorByPlugin) Theme::PopActiveButtonStyle();
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Show##rad"))) {
				ImGui::OpenPopup("radLayersPop");
			}
			if (ImGui::BeginPopup("radLayersPop")) {
				ImGui::Checkbox(Tr("Navmesh"), &s_showNav);
				ImGui::Checkbox(Tr("Lights"), &s_showLights);
				ImGui::Checkbox(Tr("Fill the light radius"), &s_showLightRadiiFill);
				ImGui::Checkbox(Tr("Sounds"), &s_showSounds);
				ImGui::Checkbox(Tr("NPCs"), &s_showActors);
				ImGui::Checkbox(Tr("Doors"), &s_showDoors);
				ImGui::Checkbox(Tr("Containers"), &s_showContainers);
				ImGui::Checkbox(Tr("Rooms and triggers"), &s_showVolumes);
				ImGui::Separator();
				ImGui::Checkbox(Tr("List with search"), &s_showSearchDrawer);
				ImGui::EndPopup();
			}

			if (ImGui::SmallButton(Tr("Walk to the selected object"))) {
				const RE::FormID selID = selectedID;
				const RE::NiPoint3 pStart{ a_frame.playerPos[0], a_frame.playerPos[1], a_frame.playerPos[2] };
				Queue([pStart, selID]() {
					auto* player = RE::PlayerCharacter::GetSingleton();
					const RE::NiPoint3 sPos = player ? player->GetPosition() : pStart;
					RE::NiPoint3 gPos = sPos;
					if (selID != 0) {
						if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(selID); ref) {
							gPos = ref->GetPosition();
						}
					}
					Vision::NavPathfinder::GetSingleton()->ComputeWalkPath(sPos, gPos);
				});
			}
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Clear the path"))) {
				Vision::NavPathfinder::GetSingleton()->Clear();
			}
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Shift+click: walk there"));
			ImGui::PopTextWrapPos();
		} else {
			ImGui::TextColored(Theme::kCyan, "%s", a_frame.cellName.c_str());
		}

		if (cfgChanged) {
			Vision::VisionConfig::GetSingleton()->SetVision(cfgMut);
		}

		const float drawerH = (a_panelOpen && s_showSearchDrawer) ? 165.0f : 26.0f;
		const float canvasH = std::max(140.0f, ImGui::GetContentRegionAvail().y - drawerH);
		const ImVec2 canvasPos = ImGui::GetCursorScreenPos();
		const ImVec2 canvasSize(std::max(120.0f, ImGui::GetContentRegionAvail().x), canvasH);
		const ImVec2 canvasMax(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y);
		const ImVec2 center(canvasPos.x + canvasSize.x * 0.5f, canvasPos.y + canvasSize.y * 0.5f);

		ImDrawList* dl = ImGui::GetWindowDrawList();
		dl->AddRectFilled(canvasPos, canvasMax, IM_COL32(10, 13, 18, 232), 6.0f);
		dl->AddRect(canvasPos, canvasMax, IM_COL32(45, 58, 72, 220), 6.0f, 0, 1.0f);
		dl->PushClipRect(canvasPos, canvasMax, true);

		const float pxPerUnit = 0.085f * cfgMut.radarZoom;  // ~1500u fits inside 300px radius at 1.5x
		// The player moves between scans, so the middle of the map is read every frame.
		const auto*        pc = RE::PlayerCharacter::GetSingleton();
		const RE::NiPoint3 at = pc ? pc->GetPosition() : RE::NiPoint3{ a_frame.playerPos[0], a_frame.playerPos[1], a_frame.playerPos[2] };
		const float        px = at.x;
		const float        py = at.y;
		const float        pz = at.z;
		const float        yaw = pc ? pc->GetAngleZ() : a_frame.playerYaw;
		const float cosY = std::cosf(yaw);
		const float sinY = std::sinf(yaw);

		auto toScreen = [&](float a_wx, float a_wy) -> ImVec2 {
			const float rx = a_wx - px;
			const float ry = a_wy - py;
			if (cfgMut.radarRotateWithPlayer) {
				const float lx = rx * cosY - ry * sinY;
				const float ly = rx * sinY + ry * cosY;
				return { center.x + lx * pxPerUnit, center.y - ly * pxPerUnit };
			}
			return { center.x + rx * pxPerUnit, center.y - ry * pxPerUnit };
		};

		auto toWorld = [&](const ImVec2& a_sp) -> RE::NiPoint3 {
			const float lx = (a_sp.x - center.x) / pxPerUnit;
			const float ly = -(a_sp.y - center.y) / pxPerUnit;
			if (cfgMut.radarRotateWithPlayer) {
				return { px + lx * cosY + ly * sinY, py - lx * sinY + ly * cosY, pz };
			}
			return { px + lx, py + ly, pz };
		};

		// Subtle range rings (500u, 1000u, 2000u)
		for (const float rU : { 500.0f, 1000.0f, 2000.0f }) {
			const float rPx = rU * pxPerUnit;
			if (rPx > 14.0f && rPx < canvasSize.x * 1.2f) {
				dl->AddCircle(center, rPx, IM_COL32(60, 80, 96, 55), 36, 1.0f);
			}
		}

		// 1. Exterior Cell Borders
		for (const auto& sec : a_frame.cellSectors) {
			if (!sec.valid || sec.isInterior) continue;
			const ImVec2 c0 = toScreen(sec.minX, sec.minY);
			const ImVec2 c1 = toScreen(sec.maxX, sec.minY);
			const ImVec2 c2 = toScreen(sec.maxX, sec.maxY);
			const ImVec2 c3 = toScreen(sec.minX, sec.maxY);
			const ImU32  col = sec.isCurrent ? WithAlpha(Theme::kVisionCyan32, 0.35f) : IM_COL32(130, 100, 210, 45);
			const ImVec2 poly[4] = { c0, c1, c2, c3 };
			dl->AddPolyline(poly, 4, col, ImDrawFlags_Closed, sec.isCurrent ? 1.5f : 1.0f);
		}

		// 2. Live 2D NavMesh Triangles (cached 2D projection + horizontal pre-cull + sub-pixel skip)
		if (s_showNav && a_frame.navMesh && !a_frame.navMesh->triangles.empty()) {
			using TF = RE::BSNavmeshTriangle::TriangleFlag;
			struct CachedRadarTri
			{
				ImVec2       p0, p1, p2;
				ImU32        fillCol{ 0 };
				std::uint8_t borderMask{ 0 };
			};
			static const Vision::VisionNavMeshData* s_lastNmPtr = nullptr;
			static std::size_t                      s_lastNmTriCnt = 0;
			static float                            s_lastPx = 0.0f, s_lastPy = 0.0f, s_lastYaw = 0.0f, s_lastZoom = 0.0f;
			static bool                             s_lastRot = false;
			static ImVec2                           s_lastCMin{}, s_lastCMax{};
			static std::vector<CachedRadarTri>      s_cachedNavTris;

			const auto* nmPtr = a_frame.navMesh.get();
			const bool  rotChanged = (cfgMut.radarRotateWithPlayer != s_lastRot) ||
			                         (cfgMut.radarRotateWithPlayer && std::abs(yaw - s_lastYaw) > 0.002f);
			const bool  needRebuild =
				(nmPtr != s_lastNmPtr) ||
				(nmPtr->triangles.size() != s_lastNmTriCnt) ||
				rotChanged ||
				(std::abs(px - s_lastPx) > 0.25f) ||
				(std::abs(py - s_lastPy) > 0.25f) ||
				(std::abs(cfgMut.radarZoom - s_lastZoom) > 0.001f) ||
				(std::abs(canvasPos.x - s_lastCMin.x) > 0.5f) ||
				(std::abs(canvasPos.y - s_lastCMin.y) > 0.5f) ||
				(std::abs(canvasMax.x - s_lastCMax.x) > 0.5f) ||
				(std::abs(canvasMax.y - s_lastCMax.y) > 0.5f);

			if (needRebuild) {
				s_lastNmPtr = nmPtr;
				s_lastNmTriCnt = nmPtr->triangles.size();
				s_lastPx = px;
				s_lastPy = py;
				s_lastYaw = yaw;
				s_lastZoom = cfgMut.radarZoom;
				s_lastRot = cfgMut.radarRotateWithPlayer;
				s_lastCMin = canvasPos;
				s_lastCMax = canvasMax;
				s_cachedNavTris.clear();

				const float halfDiag = std::hypot(canvasSize.x, canvasSize.y) * 0.5f;
				const float maxWorldR = halfDiag / std::max(pxPerUnit, 0.001f) + 450.0f;
				const float maxWorldRSq = maxWorldR * maxWorldR;

				for (const auto& tri : nmPtr->triangles) {
					const float hcx = (tri.v[0][0] + tri.v[1][0] + tri.v[2][0]) * (1.0f / 3.0f) - px;
					const float hcy = (tri.v[0][1] + tri.v[1][1] + tri.v[2][1]) * (1.0f / 3.0f) - py;
					if (hcx * hcx + hcy * hcy > maxWorldRSq) {
						continue;
					}
					const ImVec2 p0 = toScreen(tri.v[0][0], tri.v[0][1]);
					const ImVec2 p1 = toScreen(tri.v[1][0], tri.v[1][1]);
					const ImVec2 p2 = toScreen(tri.v[2][0], tri.v[2][1]);
					const float  minX = std::min({ p0.x, p1.x, p2.x });
					const float  maxX = std::max({ p0.x, p1.x, p2.x });
					const float  minY = std::min({ p0.y, p1.y, p2.y });
					const float  maxY = std::max({ p0.y, p1.y, p2.y });
					if (maxX < canvasPos.x || minX > canvasMax.x || maxY < canvasPos.y || minY > canvasMax.y) {
						continue;
					}
					if ((maxX - minX) < 2.0f && (maxY - minY) < 2.0f) {
						continue;
					}
					ImU32 base = IM_COL32(55, 175, 240, 255);
					if ((tri.flags & static_cast<std::uint16_t>(TF::kDeleted)) != 0) base = Theme::kVisionRed32;
					else if (tri.isObstacle) base = IM_COL32(225, 85, 220, 255);
					else if (tri.isDoorPortal) base = Theme::kVisionAmber32;
					else if ((tri.flags & static_cast<std::uint16_t>(TF::kPreferred)) != 0) base = Theme::kVisionGreen32;

					const std::uint8_t bMask = static_cast<std::uint8_t>(
						(tri.border[0] ? 1u : 0u) | (tri.border[1] ? 2u : 0u) | (tri.border[2] ? 4u : 0u));
					s_cachedNavTris.push_back({ p0, p1, p2, WithAlpha(base, 0.16f), bMask });
				}
			}

			ScopedNoAAAll   noAA(dl);
			const bool      drawBorders = (pxPerUnit >= 0.055f);
			constexpr ImU32 kBorderCol = IM_COL32(225, 240, 255, 130);
			for (const auto& ct : s_cachedNavTris) {
				dl->AddTriangleFilled(ct.p0, ct.p1, ct.p2, ct.fillCol);
				if (drawBorders && ct.borderMask != 0) {
					if ((ct.borderMask & 1u) != 0) dl->AddLine(ct.p0, ct.p1, kBorderCol, 1.2f);
					if ((ct.borderMask & 2u) != 0) dl->AddLine(ct.p1, ct.p2, kBorderCol, 1.2f);
					if ((ct.borderMask & 4u) != 0) dl->AddLine(ct.p2, ct.p0, kBorderCol, 1.2f);
				}
			}
		}

		// 3. Spatial Volumes (RoomBounds / Triggers)
		if (s_showVolumes && a_frame.volumes) {
			ScopedNoAAAll noAA(dl);
			for (const auto& vol : *a_frame.volumes) {
				const float  hx = vol.halfExtents[0];
				const float  hy = vol.halfExtents[1];
				auto cornerW = [&](float lx, float ly) -> ImVec2 {
					return toScreen(
						vol.center[0] + vol.rot[0][0] * lx + vol.rot[0][1] * ly,
						vol.center[1] + vol.rot[1][0] * lx + vol.rot[1][1] * ly);
				};
				const ImVec2 poly[4] = { cornerW(-hx, -hy), cornerW(+hx, -hy), cornerW(+hx, +hy), cornerW(-hx, +hy) };
				const ImU32  vCol = vol.kind == 2 ? Theme::kVisionOrange32 : Theme::kVisionPurple32;
				dl->AddPolyline(poly, 4, WithAlpha(vCol, 0.45f), ImDrawFlags_Closed, 1.0f);
			}
		}

		// 4. POIs & Lights
		const Vision::RadarPoi* hoveredPoi = nullptr;
		float                   bestHoverDistSq = 12.0f * 12.0f;
		const ImVec2            mousePos = ImGui::GetMousePos();
		const bool              canvasHovered = a_panelOpen && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup) &&
		                           mousePos.x >= canvasPos.x && mousePos.x <= canvasMax.x &&
		                           mousePos.y >= canvasPos.y && mousePos.y <= canvasMax.y;

		struct LegendSlot
		{
			std::string_view name;
			ImU32            col{ 0 };
		};
		std::array<LegendSlot, 8> pluginLegend{};
		std::size_t               pluginLegendCount = 0;
		{
			ScopedNoAAAll noAA(dl);
			for (const auto& poi : a_frame.radarPois) {
				const ImVec2 sp = toScreen(poi.worldPos[0], poi.worldPos[1]);
				const float  rMargin = (poi.isLight && s_showLights) ? std::min(poi.lightRadius * pxPerUnit, 420.0f) + 16.0f : 16.0f;
				if (sp.x + rMargin < canvasPos.x || sp.x - rMargin > canvasMax.x ||
					sp.y + rMargin < canvasPos.y || sp.y - rMargin > canvasMax.y) {
					continue;
				}

				if (poi.isLight && s_showLights) {
					const float rPx = std::min(poi.lightRadius * pxPerUnit, 420.0f);
					const ImU32 lc = poi.lightConflict ? Theme::kVisionRed32 :
					                 (cfgMut.colorByPlugin ? FormUtils::PluginColor32(poi.pluginName) : Theme::kVisionAmber32);
					if (poi.lightConflict || poi.isSelected || s_showLightRadiiFill) {
						dl->AddCircleFilled(sp, rPx, WithAlpha(lc, poi.lightConflict ? 0.14f : 0.05f), 14);
					}
					dl->AddCircle(sp, rPx, WithAlpha(lc, poi.lightConflict ? 0.85f : 0.25f), 14, poi.lightConflict ? 1.8f : 0.9f);
					dl->AddCircleFilled(sp, poi.lightConflict ? 4.5f : 3.0f, lc, 8);
				}

			bool showMarker = poi.isSelected;
			if (poi.isActor && s_showActors) showMarker = true;
			if (poi.isDoor && s_showDoors) showMarker = true;
			if (poi.isContainer && s_showContainers) showMarker = true;
			if (poi.isLight && s_showLights) showMarker = true;
			if (poi.isSound && s_showSounds) showMarker = true;
			if (!showMarker) continue;

			ImU32 col = Theme::kVisionCyan32;
			if (cfgMut.colorByPlugin) {
				col = FormUtils::PluginColor32(poi.pluginName);
				if (pluginLegendCount < pluginLegend.size() && !poi.pluginName.empty()) {
					bool exists = false;
					for (std::size_t li = 0; li < pluginLegendCount; ++li) {
						if (pluginLegend[li].name == poi.pluginName) {
							exists = true;
							break;
						}
					}
					if (!exists) {
						pluginLegend[pluginLegendCount++] = { poi.pluginName, col };
					}
				}
			} else if (poi.isInCombat || poi.lightConflict) {
				col = Theme::kVisionRed32;
			} else if (poi.isHostile) {
				col = Theme::kVisionOrange32;
			} else if (poi.isActor) {
				col = Theme::kVisionAmber32;
			} else if (poi.isSound) {
				col = Theme::kVisionTeal32;
			} else if (poi.isDoor) {
				col = Theme::kVisionOrange32;
			} else if (poi.isContainer) {
				col = Theme::kVisionGreen32;
			}

			if (poi.isActor) {
				// Directional arrow triangle for NPCs
				const float ang = cfgMut.radarRotateWithPlayer ? (poi.facingYaw - yaw) : poi.facingYaw;
				const float fx = std::sinf(ang), fy = -std::cosf(ang);
				const float rx = cosf(ang), ry = std::sinf(ang);
				const ImVec2 tip(sp.x + fx * 6.5f, sp.y + fy * 6.5f);
				const ImVec2 lft(sp.x - fx * 4.0f - rx * 4.0f, sp.y - fy * 4.0f - ry * 4.0f);
				const ImVec2 rgt(sp.x - fx * 4.0f + rx * 4.0f, sp.y - fy * 4.0f + ry * 4.0f);
				dl->AddTriangleFilled(tip, lft, rgt, col);
			} else if (poi.isDoor) {
				dl->AddQuadFilled(
					{ sp.x, sp.y - 4.5f }, { sp.x + 4.5f, sp.y },
					{ sp.x, sp.y + 4.5f }, { sp.x - 4.5f, sp.y }, col);
			} else if (poi.isContainer) {
				dl->AddRectFilled({ sp.x - 3.5f, sp.y - 3.5f }, { sp.x + 3.5f, sp.y + 3.5f }, col);
			} else if (poi.isSound) {
				dl->AddCircleFilled(sp, 3.5f, col, 10);
			}

			if (poi.isSelected) {
				dl->AddCircle(sp, 8.5f, Theme::kTargetRingCol32, 16, 2.0f);
			}

			if (canvasHovered) {
				const float dx = mousePos.x - sp.x;
				const float dy = mousePos.y - sp.y;
				const float d2 = dx * dx + dy * dy;
				if (d2 < bestHoverDistSq) {
					bestHoverDistSq = d2;
					hoveredPoi = &poi;
				}
			}
			}
		}

		// 5. A* Walk Test Path Overlay
		Vision::NavPathResult walk{};
		if (Vision::NavPathfinder::GetSingleton()->HasActivePath()) {
			walk = Vision::NavPathfinder::GetSingleton()->GetLastResult();
		}
		if (walk.valid && !walk.pathPoints.empty()) {
			const ImU32 pathCol = walk.reachable ? IM_COL32(255, 224, 55, 245) : Theme::kVisionRed32;
			static std::vector<ImVec2> s_walkPts;
			s_walkPts.clear();
			s_walkPts.reserve(walk.pathPoints.size());
			for (const auto& wp : walk.pathPoints) s_walkPts.push_back(toScreen(wp.x, wp.y));
			if (s_walkPts.size() >= 2) {
				dl->AddPolyline(s_walkPts.data(), static_cast<int>(s_walkPts.size()), pathCol, 0, 2.4f);
			}
			const ImVec2 s2 = toScreen(walk.startPos[0], walk.startPos[1]);
			const ImVec2 g2 = toScreen(walk.goalPos[0], walk.goalPos[1]);
			dl->AddCircleFilled(s2, 5.0f, Theme::kVisionGreen32, 12);
			dl->AddCircle(g2, 7.0f, Theme::kVisionCyan32, 14, 2.0f);
			if (!walk.reachable) {
				const ImVec2 c2 = toScreen(walk.closestReachedPos[0], walk.closestReachedPos[1]);
				dl->AddLine({ c2.x - 6, c2.y - 6 }, { c2.x + 6, c2.y + 6 }, Theme::kVisionRed32, 2.5f);
				dl->AddLine({ c2.x + 6, c2.y - 6 }, { c2.x - 6, c2.y + 6 }, Theme::kVisionRed32, 2.5f);
			}
		}

		// 6. Player chevron + FOV cone in center
		{
			const float pAng = cfgMut.radarRotateWithPlayer ? 0.0f : yaw;
			const float fx = std::sinf(pAng), fy = -std::cosf(pAng);
			const float rx = std::cosf(pAng), ry = std::sinf(pAng);
			const float coneR = 72.0f;
			const float halfSpread = 0.62f;
			const ImVec2 cL(center.x + std::sinf(pAng - halfSpread) * coneR, center.y - std::cosf(pAng - halfSpread) * coneR);
			const ImVec2 cR(center.x + std::sinf(pAng + halfSpread) * coneR, center.y - std::cosf(pAng + halfSpread) * coneR);
			dl->AddTriangleFilled(center, cL, cR, IM_COL32(60, 218, 245, 34));
			dl->AddLine(center, cL, IM_COL32(60, 218, 245, 110), 1.0f);
			dl->AddLine(center, cR, IM_COL32(60, 218, 245, 110), 1.0f);

			const ImVec2 pTip(center.x + fx * 8.0f, center.y + fy * 8.0f);
			const ImVec2 pL(center.x - fx * 5.0f - rx * 5.5f, center.y - fy * 5.0f - ry * 5.5f);
			const ImVec2 pR(center.x - fx * 5.0f + rx * 5.5f, center.y - fy * 5.0f + ry * 5.5f);
			dl->AddTriangleFilled(pTip, pL, pR, Theme::kVisionCyan32);
			dl->AddTriangle(pTip, pL, pR, IM_COL32(255, 255, 255, 230), 1.2f);
		}

		// Plugin Legend overlay in ColorByPlugin mode
		if (cfgMut.colorByPlugin && pluginLegendCount > 0) {
			float ly = canvasPos.y + 6.0f;
			for (std::size_t li = 0; li < pluginLegendCount; ++li) {
				const auto& slot = pluginLegend[li];
				dl->AddRectFilled({ canvasPos.x + 6.0f, ly + 2.0f }, { canvasPos.x + 14.0f, ly + 10.0f }, slot.col, 2.0f);
				dl->AddText({ canvasPos.x + 18.0f, ly - 1.0f }, slot.col, slot.name.data(), slot.name.data() + slot.name.size());
				ly += 15.0f;
			}
		}

		dl->PopClipRect();

		// Reserve canvas space via InvisibleButton so scrolling/clicking works seamlessly
		ImGui::SetCursorScreenPos(canvasPos);
		ImGui::InvisibleButton("##radarCanvasHit", canvasSize);

		if (a_panelOpen && ImGui::IsItemHovered()) {
			const float wheel = ImGui::GetIO().MouseWheel;
			if (wheel != 0.0f) {
				cfgMut.radarZoom = std::clamp(cfgMut.radarZoom * (wheel > 0.0f ? 1.15f : 0.87f), 0.35f, 5.0f);
				Vision::VisionConfig::GetSingleton()->SetVision(cfgMut);
			}
		}

		if (hoveredPoi) {
			ImGui::BeginTooltip();
			ImGui::TextColored(Theme::kCyan, "%s (%s)", hoveredPoi->displayName.c_str(), hoveredPoi->formTypeName.c_str());
			ImGui::Text(Tr("%s | %s | %.0f (height %+.0f)"),
				FormUtils::FormatHexFormID(hoveredPoi->refFormID).c_str(),
				hoveredPoi->pluginName.c_str(), hoveredPoi->distance, hoveredPoi->worldPos[2] - pz);
			if (!hoveredPoi->editorID.empty()) {
				ImGui::TextColored(Theme::kGood, "%s", hoveredPoi->editorID.c_str());
			}
			if (hoveredPoi->lightConflict) {
				ImGui::TextColored(Theme::kBad, "%s", Tr("More than 4 shadow lights overlap here: shadows may flicker"));
			}
			ImGui::TextColored(Theme::kMuted, "%s", Tr("Click: select. Shift+click: test the walk there."));
			ImGui::EndTooltip();
		}

		if (a_panelOpen && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
			if (ImGui::GetIO().KeyShift) {
				const RE::NiPoint3 goalW = toWorld(mousePos);
				const RE::NiPoint3 startW{ px, py, pz };
				Queue([startW, goalW]() {
					auto* player = RE::PlayerCharacter::GetSingleton();
					Vision::NavPathfinder::GetSingleton()->ComputeWalkPath(
						player ? player->GetPosition() : startW, goalW);
				});
			} else if (hoveredPoi) {
				const RE::FormID targetID = hoveredPoi->refFormID;
				Diagnostics::SelectReference(a_ctx, targetID);
			}
		}

		// Walk status bar
		if (walk.valid) {
			ImGui::TextColored(walk.reachable ? Theme::kGood : Theme::kBad, "%s", WalkText(walk).c_str());
		} else {
			ImGui::TextColored(Theme::kMuted, "%s", TrF("{} object(s) on the radar", a_frame.radarPois.size()).c_str());
		}

		// Live Cell Reference Search & Filter Drawer
		if (a_panelOpen && s_showSearchDrawer) {
			ImGui::Separator();
			ImGui::SetNextItemWidth(175.0f);
			ImGui::InputTextWithHint("##radSearch", Tr("Name, EditorID, plugin or ID..."), s_searchBuf, sizeof(s_searchBuf));
			ImGui::SameLine();
			const char* kCatNames[] = { Tr("All"), Tr("NPCs"), Tr("Lights"), Tr("Sounds"), Tr("Doors"), Tr("Containers"), Tr("Conflicts") };
			ImGui::SetNextItemWidth(130.0f);
			ImGui::Combo("##radCat", &s_filterCategory, kCatNames, 7);

			static std::uint64_t                  s_lastFilterSeq = ~0ull;
			static std::size_t                    s_lastPoiCount = static_cast<std::size_t>(-1);
			static int                            s_lastFilterCat = -1;
			static std::string                    s_lastFilterQuery;
			static std::vector<std::size_t>       s_filteredPois;

			if (a_frame.scanSeq != s_lastFilterSeq || a_frame.radarPois.size() != s_lastPoiCount ||
			    s_filterCategory != s_lastFilterCat || s_lastFilterQuery != s_searchBuf) {
				s_lastFilterSeq = a_frame.scanSeq;
				s_lastPoiCount = a_frame.radarPois.size();
				s_lastFilterCat = s_filterCategory;
				s_lastFilterQuery = s_searchBuf;
				s_filteredPois.clear();

				const bool        hasQuery = !s_lastFilterQuery.empty();
				const std::string qLower = hasQuery ? FormUtils::ToLower(s_lastFilterQuery) : std::string{};
				for (std::size_t pi = 0; pi < a_frame.radarPois.size(); ++pi) {
					const auto& poi = a_frame.radarPois[pi];
					if (s_filterCategory == 1 && !poi.isActor) continue;
					if (s_filterCategory == 2 && !poi.isLight) continue;
					if (s_filterCategory == 3 && !poi.isSound) continue;
					if (s_filterCategory == 4 && !poi.isDoor) continue;
					if (s_filterCategory == 5 && !poi.isContainer) continue;
					if (s_filterCategory == 6 && !poi.lightConflict && poi.overrideCount <= 1) continue;

					if (hasQuery) {
						char hexBuf[16]{};
						std::snprintf(hexBuf, sizeof(hexBuf), "%08x", poi.refFormID);
						if (FormUtils::ToLower(poi.displayName).find(qLower) == std::string::npos &&
							FormUtils::ToLower(poi.editorID).find(qLower) == std::string::npos &&
							FormUtils::ToLower(poi.pluginName).find(qLower) == std::string::npos &&
							std::string_view(hexBuf).find(qLower) == std::string_view::npos) {
							continue;
						}
					}
					s_filteredPois.push_back(pi);
				}
			}

			const RE::FormID  selID = selectedID;
			static RE::FormID s_lastScrolledPoi = 0;

			if (ImGui::BeginChild("radPoiList", ImVec2(0, 0), true)) {
				if (selID != 0 && s_lastScrolledPoi != selID) {
					for (std::size_t fi = 0; fi < s_filteredPois.size(); ++fi) {
						if (a_frame.radarPois[s_filteredPois[fi]].refFormID == selID) {
							ImGui::SetScrollY(std::max(0.0f, static_cast<float>(fi) * ImGui::GetTextLineHeightWithSpacing() - 48.0f));
							s_lastScrolledPoi = selID;
							break;
						}
					}
				} else if (selID == 0) {
					s_lastScrolledPoi = 0;
				}

				ImGuiListClipper clipper;
				clipper.Begin(static_cast<int>(s_filteredPois.size()));
				while (clipper.Step()) {
					for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
						const auto& poi = a_frame.radarPois[s_filteredPois[static_cast<std::size_t>(row)]];
						ImGui::PushID(static_cast<int>(poi.refFormID));
						char rowBuf[192]{};
						std::snprintf(rowBuf, sizeof(rowBuf), "%s (%s) [%s] %.0f",
							poi.displayName.c_str(), poi.formTypeName.c_str(), poi.pluginName.c_str(), poi.distance);
						if (poi.lightConflict) ImGui::PushStyleColor(ImGuiCol_Text, Theme::kBad);
						else if (poi.isSelected) ImGui::PushStyleColor(ImGuiCol_Text, Theme::kCyan);
						else if (poi.isSound) ImGui::PushStyleColor(ImGuiCol_Text, Theme::kPurple);
						else ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.92f, 0.94f, 0.96f, 1.0f));

						if (ImGui::Selectable(rowBuf, poi.isSelected)) {
							const RE::FormID id = poi.refFormID;
							Diagnostics::SelectReference(a_ctx, id);
						}
						ImGui::PopStyleColor();
						ImGui::PopID();
					}
				}
			}
			ImGui::EndChild();
		}

		ImGui::End();
	}
}
