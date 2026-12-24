#include "Vision/VisionRenderHelpers.h"
#include "Vision/VisionEntryBuilder.h"
#include "UI/Localization.h"
#include "World/WorldLayers.h"

namespace Krypton::Vision::RenderDetail
{
	using UI::Tr;
	using UI::TrF;

	void Plate(ImDrawList* a_dl, const ImVec2& a_at, ImU32 a_col, const std::string& a_text)
	{
		const ImVec2 sz = ImGui::CalcTextSize(a_text.c_str());
		const ImVec2 tl(a_at.x, a_at.y - sz.y * 0.5f - 3.0f);
		const ImVec2 br(tl.x + sz.x + 10.0f, tl.y + sz.y + 6.0f);
		a_dl->AddRectFilled(tl, br, WithAlpha(IM_COL32(10, 14, 20, 255), 0.86f), 4.0f);
		a_dl->AddRect(tl, br, a_col, 4.0f, 0, 1.1f);
		a_dl->AddText(ImVec2(tl.x + 5.0f, tl.y + 3.0f), a_col, a_text.c_str());
	}

	void RenderBoundsOverlay(
		ImDrawList*                    a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&       a_entry,
		const VisionSettings&    a_cfg,
		float                          a_distFade,
		float                          a_layerAlpha)
	{
		if (!a_entry.hasBounds) return;
		const RE::NiPoint3 worldPos{ a_entry.worldPos[0], a_entry.worldPos[1], a_entry.worldPos[2] };
		const float        s = std::max(a_entry.scale, 0.01f);
		const RE::NiPoint3 halfExt{
			(a_entry.boundMax[0] - a_entry.boundMin[0]) * 0.5f * s,
			(a_entry.boundMax[1] - a_entry.boundMin[1]) * 0.5f * s,
			(a_entry.boundMax[2] - a_entry.boundMin[2]) * 0.5f * s
		};
		const RE::NiPoint3 localMid{
			(a_entry.boundMin[0] + a_entry.boundMax[0]) * 0.5f * s,
			(a_entry.boundMin[1] + a_entry.boundMax[1]) * 0.5f * s,
			(a_entry.boundMin[2] + a_entry.boundMax[2]) * 0.5f * s
		};
		auto toWorld = [&](float lx, float ly, float lz) -> RE::NiPoint3 {
			return {
				worldPos.x + a_entry.rotMatrix[0][0] * lx + a_entry.rotMatrix[0][1] * ly + a_entry.rotMatrix[0][2] * lz,
				worldPos.y + a_entry.rotMatrix[1][0] * lx + a_entry.rotMatrix[1][1] * ly + a_entry.rotMatrix[1][2] * lz,
				worldPos.z + a_entry.rotMatrix[2][0] * lx + a_entry.rotMatrix[2][1] * ly + a_entry.rotMatrix[2][2] * lz
			};
		};
		const RE::NiPoint3 boxCenter = toWorld(localMid.x, localMid.y, localMid.z);
		const ImU32        bEdge = WithAlpha(a_entry.isSelected ? UI::Theme::kTargetRingCol32 : UI::Theme::kVisionTeal32, a_distFade);
		const ImU32        bFill = WithAlpha(bEdge, a_layerAlpha * (a_entry.isSelected ? 1.25f : 0.85f) * a_distFade);
		DebugDraw3D::DrawFilledOBB3D(a_dl, a_proj, boxCenter, halfExt, a_entry.rotMatrix,
			bFill, bEdge, a_entry.isSelected ? 2.0f : 1.2f);

		if (a_cfg.boundsShowAxes) {
			constexpr float axLen = 36.0f;
			DebugDraw3D::DrawLine3D(a_dl, a_proj, worldPos, toWorld(axLen, 0, 0), IM_COL32(255, 85, 85, 235), 2.0f);
			DebugDraw3D::DrawLine3D(a_dl, a_proj, worldPos, toWorld(0, axLen, 0), IM_COL32(85, 255, 115, 235), 2.0f);
			DebugDraw3D::DrawLine3D(a_dl, a_proj, worldPos, toWorld(0, 0, axLen), IM_COL32(95, 165, 255, 235), 2.0f);
		}
	}

	void RenderPhysicsOverlay(
		ImDrawList*                    a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&       a_entry,
		const VisionSettings&    a_cfg,
		float                          a_distFade,
		float                          a_layerAlpha)
	{
		if (!a_entry.hasPhysics && a_entry.weaponCapsules.empty()) return;
		const RE::NiPoint3 anchorPos{ a_entry.anchorPos[0], a_entry.anchorPos[1], a_entry.anchorPos[2] };

		if (a_entry.hasPhysics) {
			const ImU32 physCol = (a_entry.physicsMotionType == "Dynamic") ? UI::Theme::kVisionGreen32 :
			                      (a_entry.physicsMotionType == "Fixed" ? UI::Theme::kVisionMuted32 : UI::Theme::kVisionAmber32);
			const bool hasExact = !a_entry.physicsShapes.Empty();
			if (a_cfg.physicsShowExactShapes && hasExact) {
				const ImU32 sFill = WithAlpha(physCol, a_layerAlpha * 0.90f * a_distFade);
				const ImU32 sEdge = WithAlpha(physCol, 0.88f * a_distFade);
				for (const auto& b : a_entry.physicsShapes.boxes) {
					DebugDraw3D::DrawFilledOBB3D(a_dl, a_proj,
						{ b.center[0], b.center[1], b.center[2] },
						{ b.halfExtents[0], b.halfExtents[1], b.halfExtents[2] },
						b.rot, sFill, sEdge, 1.5f);
				}
				for (const auto& sp : a_entry.physicsShapes.spheres) {
					DebugDraw3D::DrawFilledSphere3D(a_dl, a_proj,
						{ sp.center[0], sp.center[1], sp.center[2] }, sp.radius, sFill, sEdge, 1.4f);
				}
				for (const auto& cp : a_entry.physicsShapes.capsules) {
					DebugDraw3D::DrawFilledCapsule3D(a_dl, a_proj,
						{ cp.a[0], cp.a[1], cp.a[2] }, { cp.b[0], cp.b[1], cp.b[2] }, cp.radius, sFill, sEdge, 1.4f);
				}
				const ImU32 triFill = WithAlpha(physCol, a_layerAlpha * 0.72f * a_distFade);
				const ImU32 triEdge = WithAlpha(physCol, 0.75f * a_distFade);
				DebugDraw3D::ScopedNoAAFill triBatchNoAA(a_dl);
				for (const auto& t : a_entry.physicsShapes.triangles) {
					DebugDraw3D::DrawFilledTriangle3D(a_dl, a_proj,
						{ t.v[0][0], t.v[0][1], t.v[0][2] },
						{ t.v[1][0], t.v[1][1], t.v[1][2] },
						{ t.v[2][0], t.v[2][1], t.v[2][2] },
						triFill, triEdge, 1.0f);
				}
			}
			if (a_entry.physicsHasAabb && (!a_cfg.physicsShowExactShapes || !hasExact)) {
				DebugDraw3D::DrawFilledAABB3D(a_dl, a_proj,
					{ a_entry.physicsAabbMin[0], a_entry.physicsAabbMin[1], a_entry.physicsAabbMin[2] },
					{ a_entry.physicsAabbMax[0], a_entry.physicsAabbMax[1], a_entry.physicsAabbMax[2] },
					WithAlpha(physCol, a_layerAlpha * 0.85f * a_distFade), WithAlpha(physCol, a_distFade), 1.3f);
			}
			if (a_entry.physicsSpeed > 1.0f) {
				DebugDraw3D::DrawArrow3D(a_dl, a_proj, anchorPos,
					{ anchorPos.x + a_entry.physicsVelocity[0] * 0.35f,
					  anchorPos.y + a_entry.physicsVelocity[1] * 0.35f,
					  anchorPos.z + a_entry.physicsVelocity[2] * 0.35f },
					UI::Theme::kVisionCyan32, 2.0f);
			}
		}

		if (!a_entry.weaponCapsules.empty()) {
			constexpr ImU32 kCapCol = IM_COL32(255, 195, 45, 235);
			const ImU32     wFill = WithAlpha(kCapCol, std::max(a_layerAlpha, 0.14f) * a_distFade);
			const ImU32     wEdge = WithAlpha(kCapCol, 0.92f * a_distFade);
			for (const auto& wc : a_entry.weaponCapsules) {
				DebugDraw3D::DrawFilledCapsule3D(a_dl, a_proj,
					{ wc.a[0], wc.a[1], wc.a[2] },
					{ wc.b[0], wc.b[1], wc.b[2] },
					wc.radius, wFill, wEdge, 1.7f);
			}
		}
	}

	void RenderLightOverlay(
		ImDrawList*                    a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&       a_entry,
		const VisionSettings&    a_cfg,
		float                          a_distFade,
		float                          a_layerAlpha,
		bool                           a_panelOpen)
	{
		if (!a_entry.hasLight || a_entry.lightRadius <= 1.0f) return;
		const bool         allowFill = (a_layerAlpha > 0.005f);
		const RE::NiPoint3 worldPos{ a_entry.worldPos[0], a_entry.worldPos[1], a_entry.worldPos[2] };
		const RE::NiPoint3 lCenter = a_entry.hasCustomLightPos
		                                 ? RE::NiPoint3{ a_entry.lightPos[0], a_entry.lightPos[1], a_entry.lightPos[2] }
		                                 : worldPos;

		if (a_cfg.lightsShowRadii) {
			const float rVis = std::min(a_entry.lightRadius, 4096.0f);
			const ImU32 lEdge = a_entry.lightShadowConflict
			                        ? WithAlpha(UI::Theme::kVisionRed32, a_distFade)
			                        : ColorFromFloat3(a_entry.lightColor, 0.88f * a_distFade);
			const ImU32 lFill = !allowFill
			                        ? 0u
			                        : (a_entry.lightShadowConflict
			                                  ? WithAlpha(UI::Theme::kVisionRed32, std::max(a_layerAlpha, 0.14f) * a_distFade)
			                                  : ColorFromFloat3(a_entry.lightColor, std::max(a_layerAlpha * 0.85f, 0.13f) * a_distFade));
			DebugDraw3D::DrawFilledSphere3D(a_dl, a_proj, lCenter, rVis, lFill, lEdge, a_entry.lightShadowConflict ? 2.0f : 1.2f);
		}

		if (a_cfg.lightsShowInvisibleCores && a_entry.isInvisibleLight) {
			ImVec2     lpx{};
			const bool lOnScreen = DebugDraw3D::ProjectPoint(a_proj, lCenter, lpx);
			const bool lHovered = lOnScreen && AddMarker(lpx, a_entry.refFormID, a_panelOpen);
			const ImU32 lCoreCol = (lHovered || a_entry.isSelected)
			                           ? IM_COL32(255, 235, 70, 255)
			                           : (a_entry.lightShadowConflict ? IM_COL32(255, 85, 85, 255)
			                                                          : ColorFromFloat3(a_entry.lightColor, 0.96f * a_distFade));
			DebugDraw3D::DrawFilledSphere3D(a_dl, a_proj, lCenter, 18.0f,
				allowFill ? WithAlpha(lCoreCol, 0.34f * a_distFade) : 0u,
				lCoreCol, (lHovered || a_entry.isSelected) ? 2.4f : 1.7f);
			if (lOnScreen) {
				a_dl->AddCircle(lpx, 9.0f, lCoreCol, 16, 1.5f);
				a_dl->AddCircle(lpx, 5.0f, IM_COL32(255, 255, 255, 220), 12, 1.0f);
				auto text = TrF("{}: light, radius {:.0f}, {}", a_entry.displayName, a_entry.lightRadius, LightKindName(a_entry.lightFlags));
				if (lHovered) {
					text += std::string(". ") + Tr("Click to select");
				}
				Plate(a_dl, ImVec2(lpx.x + 13.0f, lpx.y), lCoreCol, text);
			}
		}
	}

	void RenderSceneGraphOverlay(
		ImDrawList*                    a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&       a_entry,
		const VisionSettings&    a_cfg)
	{
		if (a_entry.sceneNodes.empty()) return;
		constexpr std::size_t             kMaxSceneNodes = 64;
		std::array<ImVec2, kMaxSceneNodes> projNodes{};
		std::array<bool, kMaxSceneNodes>   projOk{};
		const std::size_t                  nodeCount = std::min(a_entry.sceneNodes.size(), kMaxSceneNodes);
		for (std::size_t ni = 0; ni < nodeCount; ++ni) {
			const auto& sn = a_entry.sceneNodes[ni];
			projOk[ni] = DebugDraw3D::ProjectPoint(a_proj, { sn.worldPos[0], sn.worldPos[1], sn.worldPos[2] }, projNodes[ni]);
		}
		for (std::size_t ni = 0; ni < nodeCount; ++ni) {
			if (!projOk[ni]) continue;
			const auto& sn = a_entry.sceneNodes[ni];
			if (sn.parentIdx >= 0 && static_cast<std::size_t>(sn.parentIdx) < nodeCount && projOk[sn.parentIdx]) {
				a_dl->AddLine(projNodes[sn.parentIdx], projNodes[ni], UI::Theme::kVisionCyan32, 1.2f);
			}
			const ImU32 dotCol = sn.isHidden ? UI::Theme::kVisionRed32 :
			                     (sn.isGeometry ? UI::Theme::kVisionGreen32 : UI::Theme::kVisionCyan32);
			a_dl->AddCircleFilled(projNodes[ni], 2.8f, dotCol, 8);
			if (a_cfg.density >= 2 || (a_entry.isSelected && a_cfg.density >= 1)) {
				a_dl->AddText(ImVec2(projNodes[ni].x + 5.0f, projNodes[ni].y - 6.0f), dotCol, sn.name.c_str());
			}
		}
	}

	void RenderAiPerceptionOverlay(
		ImDrawList*                    a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&       a_entry,
		const VisionSettings&    a_cfg,
		float                          a_distFade,
		float                          a_layerAlpha)
	{
		if (!a_entry.hasAI || !a_entry.aiDetectorEligible) return;
		const bool allowFill = (a_layerAlpha > 0.005f);

		const RE::NiPoint3 worldPos{ a_entry.worldPos[0], a_entry.worldPos[1], a_entry.worldPos[2] };
		const RE::NiPoint3 eye{ a_entry.eyePos[0], a_entry.eyePos[1], a_entry.eyePos[2] };
		const float        hearZ = worldPos.z + 2.0f;
		const float        sightZ = worldPos.z + 3.5f;

		const bool  alertOrDetect = (a_entry.detectionLevel > 0 || a_entry.isInCombat);
		const ImU32 sightBase = alertOrDetect ? IM_COL32(255, 68, 56, 255) :
		                        ((a_entry.aiAlerted || a_entry.npcDetectAlert) ? IM_COL32(255, 130, 35, 255) :
		                                                                         IM_COL32(255, 192, 48, 255));
		const ImU32 sightCol = WithAlpha(sightBase, a_distFade);

		// 1. Acoustic Hearing Circle (always visible via baseline awareness even when player stands still)
		constexpr ImU32 kHearLive = IM_COL32(45, 210, 255, 255);
		constexpr ImU32 kHearBase = IM_COL32(70, 175, 255, 255);
		constexpr ImU32 kHearWall = IM_COL32(95, 145, 255, 255);

		if (a_cfg.aiShowHearingDisc) {
			if (a_entry.hearingRange > 1.0f) {
				DebugDraw3D::DrawFilledDisc3D(a_dl, a_proj, { worldPos.x, worldPos.y, hearZ },
					a_entry.hearingRange, 24,
					allowFill ? WithAlpha(kHearLive, std::max(a_layerAlpha * 0.85f, 0.13f) * a_distFade) : 0u,
					WithAlpha(kHearLive, 0.90f * a_distFade), 1.6f);
				if (a_entry.hearingRangeNoLos > 16.0f && a_entry.hearingRangeNoLos < a_entry.hearingRange * 0.90f) {
					DebugDraw3D::DrawFilledDisc3D(a_dl, a_proj, { worldPos.x, worldPos.y, hearZ + 0.5f },
						a_entry.hearingRangeNoLos, 24,
						allowFill ? WithAlpha(kHearWall, std::max(a_layerAlpha * 0.50f, 0.08f) * a_distFade) : 0u,
						WithAlpha(kHearWall, 0.65f * a_distFade), 1.2f);
				}
				if (a_cfg.aiShowBaselineHearing && a_entry.hearingBaselineRange > a_entry.hearingRange * 1.15f) {
					DebugDraw3D::DrawFilledDisc3D(a_dl, a_proj, { worldPos.x, worldPos.y, hearZ },
						a_entry.hearingBaselineRange, 24, 0u,
						WithAlpha(kHearBase, 0.38f * a_distFade), 1.1f);
				}
			} else if (a_cfg.aiShowBaselineHearing && a_entry.hearingBaselineRange > 1.0f) {
				DebugDraw3D::DrawFilledDisc3D(a_dl, a_proj, { worldPos.x, worldPos.y, hearZ },
					a_entry.hearingBaselineRange, 24,
					allowFill ? WithAlpha(kHearBase, std::max(a_layerAlpha * 0.45f, 0.06f) * a_distFade) : 0u,
					WithAlpha(kHearBase, 0.55f * a_distFade), 1.3f);
			}
		}

		if (a_cfg.aiShowHearingSphere) {
			const float sphR = (a_entry.hearingRange > 1.0f)
			                       ? a_entry.hearingRange
			                       : (a_cfg.aiShowBaselineHearing ? a_entry.hearingBaselineRange : 0.0f);
			if (sphR > 1.0f && a_entry.distance < sphR + 1500.0f) {
				DebugDraw3D::DrawFilledSphere3D(a_dl, a_proj, { worldPos.x, worldPos.y, worldPos.z + 60.0f },
					sphR,
					allowFill ? WithAlpha(kHearLive, std::max(a_layerAlpha * 0.55f, 0.09f) * a_distFade) : 0u,
					WithAlpha(kHearLive, 0.42f * a_distFade), 1.0f);
			}
		}

		// 2. Visual Sight Cone (NavMesh-style flat ground wedge by default, or optional 3D sector)
		if (a_cfg.aiShowMaxVision || a_cfg.aiShowCone) {
			const float baseYaw = std::atan2(a_entry.facingDir[0], a_entry.facingDir[1]);
			if (a_cfg.aiFlatGroundMode) {
				const RE::NiPoint3 groundOrg{ worldPos.x, worldPos.y, sightZ };
				if (a_cfg.aiShowMaxVision && a_entry.visionMaxRange > 1.0f &&
					a_entry.detectionRadius < a_entry.visionMaxRange * 0.92f) {
					DebugDraw3D::DrawGroundSector3D(a_dl, a_proj, groundOrg, baseYaw, a_entry.detectionHalfFovRad,
						a_entry.visionMaxRange, 18, 0u, WithAlpha(sightBase, 0.38f * a_distFade), 1.0f, false);
				}
				if (a_cfg.aiShowCone) {
					if (a_entry.detectionRadius > 1.0f) {
						DebugDraw3D::DrawGroundSector3D(a_dl, a_proj, groundOrg, baseYaw, a_entry.detectionHalfFovRad,
							a_entry.detectionRadius, 20,
							allowFill ? WithAlpha(sightBase, std::max(a_layerAlpha * 1.10f, 0.18f) * a_distFade) : 0u,
							sightCol, 1.7f, true);
					} else {
						DebugDraw3D::DrawGroundSector3D(a_dl, a_proj, groundOrg, baseYaw, a_entry.detectionHalfFovRad,
							180.0f, 10,
							allowFill ? WithAlpha(sightBase, 0.05f * a_distFade) : 0u,
							WithAlpha(sightBase, 0.35f * a_distFade), 1.1f, true);
					}
				}
			} else {
				if (a_cfg.aiShowMaxVision && a_entry.detectionRadius < a_entry.visionMaxRange * 0.90f && a_entry.visionMaxRange > 1.0f) {
					DebugDraw3D::DrawFilledSector3D(a_dl, a_proj, eye, baseYaw, a_entry.detectionHalfFovRad,
						a_entry.visionMaxRange, worldPos.z + 6.0f, 12, 0u, WithAlpha(sightCol, 0.42f * a_distFade), 1.1f);
				}
				if (a_cfg.aiShowCone && a_entry.detectionRadius > 1.0f) {
					DebugDraw3D::DrawFilledSector3D(a_dl, a_proj, eye, baseYaw, a_entry.detectionHalfFovRad,
						a_entry.detectionRadius, worldPos.z + 8.0f, 16,
						allowFill ? WithAlpha(sightCol, std::max(a_layerAlpha * 1.25f, 0.21f) * a_distFade) : 0u,
						sightCol, 1.6f);
				}
			}
		}

		if (a_cfg.aiShowTargetLine && a_entry.hasTarget) {
			DebugDraw3D::DrawArrow3D(a_dl, a_proj, eye,
				{ a_entry.targetPos[0], a_entry.targetPos[1], a_entry.targetPos[2] },
				UI::Theme::kVisionRed32, 2.2f, a_entry.targetName.c_str());
		}

		// 3. Optional NPC-to-Player Havok Line-of-Sight ray & obstacle marker
		if (a_cfg.aiShowLosRay && a_entry.hasLosResult) {
			const RE::NiPoint3 tgt{ a_entry.losTargetPos[0], a_entry.losTargetPos[1], a_entry.losTargetPos[2] };
			if (!a_entry.losBlocked) {
				const float dx = tgt.x - eye.x;
				const float dy = tgt.y - eye.y;
				const float hLen = std::sqrt(dx * dx + dy * dy);
				const float dot = (hLen > 1e-3f) ? ((dx * a_entry.facingDir[0] + dy * a_entry.facingDir[1]) / hLen) : 1.0f;
				const bool  inCone = (a_entry.visionConeDeg >= 355.0f) || (dot >= std::cosf(a_entry.detectionHalfFovRad));
				const bool  exposed = alertOrDetect ||
				                      (!a_entry.playerInvisible && !a_entry.npcBlind && a_entry.distance <= a_entry.detectionRadius && inCone);
				const ImU32 losCol = exposed ? IM_COL32(255, 85, 50, 235) : IM_COL32(75, 240, 130, 200);
				DebugDraw3D::DrawLine3D(a_dl, a_proj, eye, tgt, WithAlpha(losCol, a_distFade), exposed ? 2.2f : 1.5f);

				if (a_cfg.density >= 1 || a_entry.isSelected) {
					const RE::NiPoint3 mid{ (eye.x + tgt.x) * 0.5f, (eye.y + tgt.y) * 0.5f, (eye.z + tgt.z) * 0.5f };
					ImVec2             mpx{};
					if (DebugDraw3D::ProjectPoint(a_proj, mid, mpx)) {
						const char* losTxt = exposed ? Tr("In plain sight") : Tr("Nothing in the way");
						Plate(a_dl, ImVec2(mpx.x - ImGui::CalcTextSize(losTxt).x * 0.5f - 5.0f, mpx.y), WithAlpha(losCol, a_distFade), losTxt);
					}
				}
			} else {
				const RE::NiPoint3 hit{ a_entry.losHitPos[0], a_entry.losHitPos[1], a_entry.losHitPos[2] };
				const ImU32        segClearCol = WithAlpha(IM_COL32(255, 200, 60, 230), a_distFade);
				const ImU32        segBlockedCol = WithAlpha(IM_COL32(220, 65, 65, 95), a_distFade);
				const ImU32        obsCol = WithAlpha(IM_COL32(255, 70, 70, 255), a_distFade);
				DebugDraw3D::DrawLine3D(a_dl, a_proj, eye, hit, segClearCol, 2.0f);
				DebugDraw3D::DrawLine3D(a_dl, a_proj, hit, tgt, segBlockedCol, 1.1f);
				DebugDraw3D::DrawFilledSphere3D(a_dl, a_proj, hit, 8.0f,
					WithAlpha(IM_COL32(255, 65, 65, 255), 0.25f * a_distFade), obsCol, 1.6f);

				ImVec2 hpx{};
				if (DebugDraw3D::ProjectPoint(a_proj, hit, hpx)) {
					a_dl->AddLine({ hpx.x - 6.0f, hpx.y - 6.0f }, { hpx.x + 6.0f, hpx.y + 6.0f }, obsCol, 2.2f);
					a_dl->AddLine({ hpx.x + 6.0f, hpx.y - 6.0f }, { hpx.x - 6.0f, hpx.y + 6.0f }, obsCol, 2.2f);
					const auto& what = a_entry.losObstacleName.empty() ? a_entry.losObstacleLayer : a_entry.losObstacleName;
					Plate(a_dl, ImVec2(hpx.x + 10.0f, hpx.y), obsCol, TrF("Sight blocked by {} at {:.0f}", what.empty() ? std::string(Tr("an object")) : what, a_entry.losHitDist));
				}
			}
		}

		// 4. Compact inline detection pill above NPC eye
		ImVec2 eyePx{};
		if (a_cfg.aiShowDetectionBadge && DebugDraw3D::ProjectPoint(a_proj, { eye.x, eye.y, eye.z + 24.0f }, eyePx)) {
			std::string sight = a_entry.playerInvisible ? std::string(Tr("you are invisible")) :
			                    a_entry.npcBlind        ? std::string(Tr("the NPC is blind")) :
			                                              TrF("sees {:.0f}", a_entry.detectionRadius);
			const auto  hear = a_entry.hearingRange > 1.0f ? a_entry.hearingRange : 0.0f;
			const auto  text = TrF("{}: detection {:+}, {}, hears {:.0f}", a_entry.displayName, a_entry.detectionLevel, sight, hear);
			Plate(a_dl, ImVec2(eyePx.x - ImGui::CalcTextSize(text.c_str()).x * 0.5f - 5.0f, eyePx.y - 10.0f), sightCol, text);
		}
	}

	void RenderSoundSources(
		ImDrawList*                    a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionFrameData&         a_data,
		const VisionSettings&          a_cfg,
		RE::FormID                     a_selected,
		bool                           a_panelOpen)
	{
		constexpr float    kPulse = 150.0f;    // the wave around a source, about 2 m
		constexpr float    kNameDist = 1300.0f;
		constexpr int      kMaxNames = 24;     // sources come nearest first
		const float        alpha = a_cfg.EffectiveLayerOpacity(VisionMode::Audio);
		const bool         fill = alpha > 0.005f;
		const float        range = std::max(a_cfg.EffectiveLayerDistance(VisionMode::Audio), 200.0f);
		const RE::NiPoint3 pc{ a_data.playerPos[0], a_data.playerPos[1], a_data.playerPos[2] };
		int                names = 0;
		for (const auto& s : a_data.sounds) {
			ImVec2     px{};
			const bool onScreen = DebugDraw3D::ProjectPoint(a_proj, s.pos, px);
			const bool hovered = onScreen && AddMarker(px, s.refID, a_panelOpen);
			const bool selected = s.refID == a_selected;
			const bool focus = selected || hovered;
			const float fade = focus ? 1.0f : std::clamp(1.15f - s.pos.GetDistance(pc) / range, 0.28f, 1.0f);
			const ImU32 col = focus     ? IM_COL32(255, 225, 65, 255) :
			                  s.muted   ? IM_COL32(150, 150, 160, 255) :
			                  s.playing ? IM_COL32(85, 255, 210, 255) :
			                  s.marker  ? IM_COL32(235, 130, 255, 255) :
			                              IM_COL32(140, 215, 255, 255);

			const float core = s.marker ? 18.0f : 14.0f;
			DebugDraw3D::DrawFilledSphere3D(a_dl, a_proj, s.pos, core, fill ? WithAlpha(col, 0.28f * fade) : 0u, WithAlpha(col, fade), focus ? 2.3f : 1.7f);

			// Each source pulses in its own time, so that a group does not blink as one.
			const float offset = static_cast<float>((s.refID * 2654435761u) & 0xFFFFu) / 65536.0f;
			const float phase = static_cast<float>(std::fmod(ImGui::GetTime() * 0.55 + static_cast<double>(offset), 1.0));
			const float reach = s.sound.maxRadius > 1.0f ? std::min(s.sound.maxRadius, kPulse) : kPulse;
			DebugDraw3D::DrawFilledDisc3D(a_dl, a_proj, s.pos, core + phase * std::max(24.0f, reach - core), 16, 0u,
				WithAlpha(col, 0.88f * (1.0f - phase * 0.85f) * fade), focus ? 2.0f : 1.5f);

			// The whole hearing radius would flood the screen: only for the one in focus, or when asked for.
			if ((focus || a_cfg.audioShowStaticRadii) && s.sound.maxRadius > 1.0f) {
				const float outer = std::min(s.sound.maxRadius, 8192.0f);
				DebugDraw3D::DrawFilledSphere3D(a_dl, a_proj, s.pos, outer, fill ? WithAlpha(col, alpha * 0.4f * fade) : 0u, WithAlpha(col, 0.7f * fade), focus ? 1.8f : 1.2f);
				DebugDraw3D::DrawFilledDisc3D(a_dl, a_proj, s.pos, outer, 24, 0u, WithAlpha(col, 0.9f * fade), 1.8f);
				if (s.sound.minRadius > 1.0f && s.sound.minRadius < outer) {
					DebugDraw3D::DrawFilledDisc3D(a_dl, a_proj, s.pos, s.sound.minRadius, 24, 0u, WithAlpha(col, 0.6f * fade), 1.2f);
				}
			}

			const bool labels = a_cfg.layers[static_cast<std::size_t>(VisionMode::Audio)].showLabels;
			if (onScreen && (focus || (labels && s.dist < kNameDist && names < kMaxNames))) {
				names += focus ? 0 : 1;
				a_dl->AddCircle(px, 10.0f, col, 16, 1.6f);
				std::string text = s.sound.descriptorName;
				if (focus) {
					if (const auto file = ShortFileName(s.file); !file.empty()) {
						text += std::format(" ({})", file);
					}
					text += std::string(", ") + (s.sound.maxRadius > 1.0f ? TrF("heard within {:.0f}", s.sound.maxRadius) : std::string(Tr("heard everywhere")));
				}
				if (s.muted) {
					text += std::string(", ") + Tr("silenced");
				}
				if (hovered) {
					text += std::string(". ") + Tr("Click to select");
				}
				Plate(a_dl, ImVec2(px.x + 14.0f, px.y), WithAlpha(col, focus ? 1.0f : 0.9f * fade), text);
			}
		}
	}

	void RenderPlayingSounds(
		ImDrawList*                    a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionFrameData&         a_data,
		const VisionSettings&          a_cfg)
	{
		const float        range = std::max(a_cfg.EffectiveLayerDistance(VisionMode::Audio), 200.0f);
		const RE::NiPoint3 pc{ a_data.playerPos[0], a_data.playerPos[1], a_data.playerPos[2] };
		for (const auto& p : World::PlayingSounds::Snapshot()) {
			if (p.pos.GetDistance(pc) > range) {
				continue;
			}
			const float fade = std::clamp(1.0f - p.age / std::max(p.life, 0.1f), 0.2f, 1.0f);
			const ImU32 col = WithAlpha(p.playing ? IM_COL32(110, 255, 130, 255) : IM_COL32(180, 180, 190, 255), fade);
			DebugDraw3D::DrawFilledDisc3D(a_dl, a_proj, p.pos, 14.0f + std::fmod(p.age, 1.0f) * 110.0f, 16, 0u, col, 1.6f);
			if (a_cfg.audioShowStaticRadii) {
				DebugDraw3D::DrawFilledDisc3D(a_dl, a_proj, p.pos, p.maxRadius, 24, 0u, WithAlpha(col, 0.5f * fade), 1.2f);
			}
			ImVec2 px{};
			if (DebugDraw3D::ProjectPoint(a_proj, p.pos, px)) {
				a_dl->AddCircleFilled(px, 3.5f, col);
				Plate(a_dl, ImVec2(px.x + 9.0f, px.y), col, p.name);
			}
		}
	}

	void RenderLinksOverlay(
		ImDrawList*                    a_dl,
		const DebugDraw3D::CameraProj& a_proj,
		const VisionObjectEntry&       a_entry,
		const VisionSettings&    a_cfg)
	{
		const RE::NiPoint3 worldPos{ a_entry.worldPos[0], a_entry.worldPos[1], a_entry.worldPos[2] };
		if (a_entry.hasEnableParent) {
			DebugDraw3D::DrawArrow3D(a_dl, a_proj, worldPos,
				{ a_entry.enableParentPos[0], a_entry.enableParentPos[1], a_entry.enableParentPos[2] },
				UI::Theme::kVisionAmber32, 2.0f, Tr("Enable parent"));
		}
		for (const auto& lr : a_entry.linkedRefs) {
			DebugDraw3D::DrawArrow3D(a_dl, a_proj, worldPos,
				{ lr.targetPos[0], lr.targetPos[1], lr.targetPos[2] },
				UI::Theme::kVisionPurple32, 2.0f,
				lr.keyword.empty() ? Tr("Linked") : lr.keyword.c_str());
		}
		if (a_entry.hasTeleport && a_cfg.linksShowTeleports) {
			DebugDraw3D::DrawArrow3D(a_dl, a_proj, worldPos,
				{ a_entry.teleportPos[0], a_entry.teleportPos[1], a_entry.teleportPos[2] },
				UI::Theme::kVisionCyan32, 1.8f, Tr("Leads here"));
		}
	}
}
