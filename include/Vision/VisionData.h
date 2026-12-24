#pragma once

#include "Vision/HavokShapeExtractor.h"
#include "World/WorldLayers.h"

// What the view modes draw: gathered by VisionScanner on the main thread, read by the overlay.

namespace Krypton::Vision
{
	struct VisionNodePoint
	{
		std::string name;
		float       worldPos[3]{};
		int         parentIdx{ -1 };
		bool        isHidden{ false };
		bool        isGeometry{ false };
	};

	struct VisionLinkTarget
	{
		std::string keyword;
		std::string targetName;
		float       targetPos[3]{};
	};

	struct VisionObjectEntry
	{
		RE::FormID   refFormID{ 0 };
		RE::FormID   baseFormID{ 0 };
		std::string  displayName;
		std::string  editorID;
		std::string  pluginName;
		std::size_t  overrideCount{ 1 };
		std::string  formTypeName;
		RE::FormType formType{ RE::FormType::None };
		float        worldPos[3]{};
		float        anchorPos[3]{};
		float        distance{ 0.0f };
		bool         isSelected{ false };
		bool         isDisabled{ false };
		bool         isActor{ false };
		bool         isInCombat{ false };
		std::uint32_t matchedModeMask{ 0 };

		// Bounds & local transform
		bool  hasBounds{ false };
		float boundMin[3]{};
		float boundMax[3]{};
		float rotMatrix[3][3]{};
		float scale{ 1.0f };

		// Scene Graph payload
		std::vector<VisionNodePoint> sceneNodes;
		std::uint32_t                triangleCount{ 0 };

		// Physics payload
		bool          hasPhysics{ false };
		std::string   physicsMotionType;
		float         physicsMass{ 0.0f };
		float         physicsSpeed{ 0.0f };
		float         physicsVelocity[3]{};
		std::string   physicsLayer;
		bool          physicsHasAabb{ false };
		float                         physicsAabbMin[3]{};
		float                         physicsAabbMax[3]{};
		HavokWireData                 physicsShapes{};
		std::vector<HavokCapsulePrim> weaponCapsules;

		// Material payload
		bool        hasMaterial{ false };
		std::string shaderType;
		std::string shaderFeature;
		std::string diffuseTex;
		std::string normalTex;
		int         subMeshCount{ 0 };
		bool        hasParallax{ false };
		float       materialAlpha{ 1.0f };

		// AI & Perception payload
		bool        hasAI{ false };
		bool        aiDetectorEligible{ false };
		bool        aiAlerted{ false };
		bool        npcDetectAlert{ false };
		int         detectionLevel{ 0 };
		std::string aiPackage;
		float       eyePos[3]{};
		float       facingDir[3]{};
		bool        hasTarget{ false };
		float       targetPos[3]{};
		std::string targetName;
		float       detectionRadius{ 512.0f };
		float       detectionHalfFovRad{ 1.658063f };
		float       visionMaxRange{ 2500.0f };
		float       visionConeDeg{ 190.0f };
		float       hearingRange{ 0.0f };
		float       hearingRangeNoLos{ 0.0f };
		float       hearingBaselineRange{ 0.0f };
		float       playerLightLevel{ 0.0f };
		float       playerNoiseLevel{ 0.0f };
		float       playerMuffleMult{ 1.0f };
		float       npcSneakSkill{ 0.0f };
		float       playerSneakSkill{ 0.0f };
		float       npcDetectionMod{ 0.0f };
		bool        playerInvisible{ false };
		bool        npcBlind{ false };
		bool        hasLosResult{ false };
		bool        losBlocked{ false };
		float       losTargetPos[3]{};
		float       losHitPos[3]{};
		float       losHitDist{ 0.0f };
		RE::FormID  losObstacleFormID{ 0 };
		std::string losObstacleName;
		std::string losObstacleLayer;

		// Animation payload
		bool        hasAnimation{ false };
		std::string animProject;
		std::string animSummary;
		int         animControllerCount{ 0 };

		// World & Cells payload
		std::string cellName;
		int         gridX{ 0 };
		int         gridY{ 0 };
		bool        is3DLoaded{ false };
		bool        hasLOD{ false };
		bool        hasOcclusion{ false };

		// Reference Links & Teleports payload
		bool                          hasEnableParent{ false };
		float                         enableParentPos[3]{};
		std::string                   enableParentName;
		std::vector<VisionLinkTarget> linkedRefs;
		bool                          hasTeleport{ false };
		float                         teleportPos[3]{};
		std::string                   teleportDestName;

		// Lights payload
		bool        hasLight{ false };
		bool        isInvisibleLight{ false };
		float       lightRadius{ 0.0f };
		float       lightPos[3]{};
		bool        hasCustomLightPos{ false };
		float       lightColor[3]{ 1.0f, 1.0f, 1.0f };
		float       lightFade{ 1.0f };
		bool        lightShadow{ false };
		bool        lightShadowConflict{ false };
		std::string lightFlags;

		// Triggers & Markers payload
		bool        isTriggerOrMarker{ false };
		std::string markerCategory;

		// Scripts & Overrides payload
		std::size_t scriptCount{ 0 };
		std::string firstScriptName;
		std::size_t aliasCount{ 0 };
		std::string lockSummary;

		// BOS Swaps & Active Effect Radii payload
		bool        hasBosSwap{ false };
		bool        bosBaseSwapped{ false };
		bool        bosTransformChanged{ false };
		std::string bosIniName;
		bool        hasEffectRadius{ false };
		float       effectRadius{ 0.0f };
		std::string effectLabel;

		// Pre-formatted diagnostic card lines (zero per-frame formatting)
		std::vector<std::string> cardLines;
	};

	struct VisionNavTri
	{
		float         v[3][3]{};
		std::uint16_t flags{ 0 };
		bool          border[3]{};
		bool          linkEdge[3]{};
		bool          isDoorPortal{ false };
		bool          isObstacle{ false };
		float         distSq{ 0.0f };
	};

	struct VisionNavCoverEdge
	{
		float a[3]{};
		float b[3]{};
		float height{ 64.0f };
		bool  left{ false };
		bool  right{ false };
	};

	struct VisionNavPortalEdge
	{
		float         a[3]{};
		float         b[3]{};
		std::uint32_t edgeType{ 0 };  // 0=Portal, 1=LedgeUp, 2=LedgeDown, 3=EnableDisable
	};

	struct VisionNavDoorMarker
	{
		float       pos[3]{};
		std::string label;
	};

	struct VisionNavMeshData
	{
		std::vector<VisionNavTri>        triangles;
		std::vector<VisionNavCoverEdge>  coverEdges;
		std::vector<VisionNavPortalEdge> portalEdges;
		std::vector<VisionNavDoorMarker> doorMarkers;
		std::size_t                      navMeshCount{ 0 };
		std::size_t                      totalCellTriangles{ 0 };
	};

	struct VisionVolumeBox
	{
		float        center[3]{};
		float        halfExtents[3]{};
		float        rot[3][3]{};
		std::string  label;
		std::uint8_t kind{ 0 };  // 0=RoomBound, 1=Occlusion, 2=Trigger, 3=Portal
	};

	struct VisionCellSector
	{
		bool        valid{ false };
		bool        isInterior{ false };
		bool        isCurrent{ false };
		std::string cellName;
		int         gridX{ 0 };
		int         gridY{ 0 };
		float       minX{ 0.0f };
		float       minY{ 0.0f };
		float       maxX{ 0.0f };
		float       maxY{ 0.0f };
		float       groundZ{ 0.0f };
	};

	struct VisionTelemetryHud
	{
		std::string cellName;
		std::string worldspaceName;
		std::string weatherName;
		float       gameHour{ 0.0f };
		std::size_t highActors{ 0 };
		std::size_t midHighActors{ 0 };
		std::size_t lowActors{ 0 };
	};

	struct RadarPoi
	{
		RE::FormID   refFormID{ 0 };
		std::string  displayName;
		std::string  editorID;
		std::string  formTypeName;
		RE::FormType formType{ RE::FormType::None };
		std::string  pluginName;
		float        worldPos[3]{};
		float        facingYaw{ 0.0f };
		float        distance{ 0.0f };
		float        lightRadius{ 0.0f };
		bool         isActor{ false };
		bool         isInCombat{ false };
		bool         isHostile{ false };
		bool         isLight{ false };
		bool         lightShadow{ false };
		bool         lightConflict{ false };
		bool         isDoor{ false };
		bool         isContainer{ false };
		bool         isSound{ false };
		bool         isSelected{ false };
		std::size_t  overrideCount{ 1 };
	};

	struct VisionFrameData
	{
		std::uint64_t                  scanSeq{ 0 };  // monotonically increasing per published scan
		float                          playerPos[3]{};
		float                          playerYaw{ 0.0f };
		std::string                    cellName;
		std::vector<VisionObjectEntry> entries;
		std::vector<RadarPoi>          radarPois;
		std::vector<World::SoundSource> sounds;  // Sounds mode, nearest first
		std::vector<VisionCellSector>  cellSectors;
		std::shared_ptr<const VisionNavMeshData>            navMesh{ std::make_shared<const VisionNavMeshData>() };
		std::shared_ptr<const std::vector<VisionVolumeBox>> volumes{ std::make_shared<const std::vector<VisionVolumeBox>>() };
		VisionTelemetryHud             telemetry{};
		std::uint64_t                  scanDurationUs{ 0 };
		std::size_t                    totalCandidates{ 0 };
	};
}