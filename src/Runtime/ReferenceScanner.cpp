#include "Runtime/ReferenceScanner.h"
#include "Runtime/TransformOverrideEngine.h"
#include "Utils/FormUtils.h"

namespace Krypton::Runtime
{
	namespace
	{
		RE::TESObjectREFR* ResolveRefFromAVObject(RE::NiAVObject* a_av, const RE::NiAVObject* a_player3D)
		{
			for (auto* cur = a_av; cur != nullptr; cur = cur->parent) {
				if (a_player3D && cur == a_player3D) {
					return nullptr;
				}
				if (auto* ref = cur->GetUserData(); ref) {
					return ref->IsPlayerRef() ? nullptr : ref;
				}
			}
			return nullptr;
		}

		class CrosshairRayCollector
		{
		public:
			struct HitResult
			{
				float                hitFraction{ 1.0f };
				const RE::hkpCdBody* body{ nullptr };

				RE::NiAVObject* GetAVObject() const
				{
					using Fn = RE::NiAVObject* (*)(const RE::hkpCdBody*);
					static REL::Relocation<Fn> fn{ RELOCATION_ID(76160, 77988) };
					return body ? fn(body) : nullptr;
				}
			};

			explicit CrosshairRayCollector(std::function<bool(RE::NiAVObject*)> a_eval, bool a_collectAll = false) :
				eval_(std::move(a_eval)),
				collectAll_(a_collectAll)
			{}

			virtual void AddRayHit(const RE::hkpCdBody& a_body, const RE::hkpShapeRayCastCollectorOutput& a_hitInfo)
			{
				const RE::hkpCdBody* root = &a_body;
				while (root && root->parent) {
					root = root->parent;
				}
				if (!root) {
					return;
				}

				const auto* collidable = static_cast<const RE::hkpCollidable*>(root);
				const auto  layer = collidable->broadPhaseHandle.collisionFilterInfo.GetCollisionLayer();

				switch (layer) {
				case RE::COL_LAYER::kUnidentified:
				case RE::COL_LAYER::kStatic:
				case RE::COL_LAYER::kAnimStatic:
				case RE::COL_LAYER::kTransparent:
				case RE::COL_LAYER::kClutter:
				case RE::COL_LAYER::kWeapon:
				case RE::COL_LAYER::kProjectile:
				case RE::COL_LAYER::kTrees:
				case RE::COL_LAYER::kProps:
				case RE::COL_LAYER::kTrap:
				case RE::COL_LAYER::kPortal:
				case RE::COL_LAYER::kDebrisSmall:
				case RE::COL_LAYER::kDebrisLarge:
				case RE::COL_LAYER::kTransparentSmallAnim:
				case static_cast<RE::COL_LAYER>(29):  // kClutterLarge (named kWard in this CommonLib)
				case RE::COL_LAYER::kItemPick:
				case RE::COL_LAYER::kDroppingPick:
					break;
				case RE::COL_LAYER::kBiped:
				case RE::COL_LAYER::kDeadBip:
				case RE::COL_LAYER::kBipedNoCC:
					if (!collectAll_) {
						return;
					}
					break;
				default:
					return;
				}

				HitResult hit{ a_hitInfo.hitFraction, root };
				auto*     av = hit.GetAVObject();
				if (!av || (eval_ && !eval_(av))) {
					return;
				}

				if (!collectAll_) {
					earlyOutHitFraction_ = hit.hitFraction;
				}
				hits_.push_back(hit);
			}

			virtual ~CrosshairRayCollector() = default;

			const std::vector<HitResult>& GetHits() const { return hits_; }

		private:
			float                                earlyOutHitFraction_{ 1.0f };
			std::uint32_t                        pad0C_{ 0 };
			RE::hkpWorldRayCastOutput            rayHit_{};
			std::function<bool(RE::NiAVObject*)> eval_;
			bool                                 collectAll_{ false };
			std::vector<HitResult>               hits_;
		};

		RE::NiPoint3 QuaternionToEuler(const RE::NiQuaternion& q)
		{
			RE::NiPoint3 euler;
			const double sinr_cosp = 2.0 * (q.w * q.x + q.y * q.z);
			const double cosr_cosp = 1.0 - 2.0 * (q.x * q.x + q.y * q.y);
			euler.x = static_cast<float>(-std::atan2(sinr_cosp, cosr_cosp));

			const double sinp = 2.0 * (q.w * q.y - q.z * q.x);
			if (std::abs(sinp) >= 1.0) {
				euler.y = static_cast<float>(std::copysign(3.14159265358979323846 / 2.0, sinp));
			} else {
				euler.y = static_cast<float>(std::asin(sinp));
			}

			const double siny_cosp = 2.0 * (q.w * q.z + q.x * q.y);
			const double cosy_cosp = 1.0 - 2.0 * (q.y * q.y + q.z * q.z);
			euler.z = static_cast<float>(-std::atan2(siny_cosp, cosy_cosp));
			return euler;
		}

		RE::NiPoint3 AnglesToDir(const RE::NiPoint3& a_angles)
		{
			const float sinx = std::sinf(a_angles.x);
			const float cosx = std::cosf(a_angles.x);
			const float sinz = std::sinf(a_angles.z);
			const float cosz = std::cosf(a_angles.z);
			return { cosx * sinz, cosx * cosz, -sinx };
		}

		RE::NiCamera* FindNiCamera(RE::NiAVObject* a_obj)
		{
			if (!a_obj) {
				return nullptr;
			}
			if (auto* cam = netimmerse_cast<RE::NiCamera*>(a_obj); cam) {
				return cam;
			}
			if (auto* node = a_obj->AsNode(); node) {
				for (const auto& child : node->GetChildren()) {
					if (auto* found = FindNiCamera(child.get()); found) {
						return found;
					}
				}
			}
			return nullptr;
		}

		RE::NiCamera* ResolveActiveNiCamera()
		{
			if (auto* cam = RE::Main::WorldRootCamera(); cam) {
				return cam;
			}
			if (const auto* playerCam = RE::PlayerCamera::GetSingleton(); playerCam && playerCam->cameraRoot) {
				return FindNiCamera(playerCam->cameraRoot.get());
			}
			return nullptr;
		}

		bool InvertMatrix4x4(const float a_in[4][4], double a_out[4][4])
		{
			double aug[4][8]{};
			for (int r = 0; r < 4; ++r) {
				for (int c = 0; c < 4; ++c) {
					aug[r][c] = static_cast<double>(a_in[r][c]);
					aug[r][c + 4] = (r == c) ? 1.0 : 0.0;
				}
			}

			for (int col = 0; col < 4; ++col) {
				int    pivotRow = col;
				double maxAbs = std::abs(aug[col][col]);
				for (int r = col + 1; r < 4; ++r) {
					const double v = std::abs(aug[r][col]);
					if (v > maxAbs) {
						maxAbs = v;
						pivotRow = r;
					}
				}
				if (maxAbs < 1e-12) {
					return false;
				}
				if (pivotRow != col) {
					for (int k = 0; k < 8; ++k) {
						std::swap(aug[col][k], aug[pivotRow][k]);
					}
				}

				const double invPivot = 1.0 / aug[col][col];
				for (int k = 0; k < 8; ++k) {
					aug[col][k] *= invPivot;
				}
				for (int r = 0; r < 4; ++r) {
					if (r == col) {
						continue;
					}
					const double factor = aug[r][col];
					if (factor == 0.0) {
						continue;
					}
					for (int k = 0; k < 8; ++k) {
						aug[r][k] -= factor * aug[col][k];
					}
				}
			}

			for (int r = 0; r < 4; ++r) {
				for (int c = 0; c < 4; ++c) {
					a_out[r][c] = aug[r][c + 4];
				}
			}
			return true;
		}

		bool UnprojectClipPoint(const double a_inv[4][4], double a_ndcX, double a_ndcY, double a_ndcZ, RE::NiPoint3& a_out)
		{
			const double v[4] = { a_ndcX, a_ndcY, a_ndcZ, 1.0 };
			double       res[4]{};
			for (int r = 0; r < 4; ++r) {
				res[r] = a_inv[r][0] * v[0] + a_inv[r][1] * v[1] + a_inv[r][2] * v[2] + a_inv[r][3] * v[3];
			}
			if (std::abs(res[3]) < 1e-12) {
				return false;
			}
			a_out.x = static_cast<float>(res[0] / res[3]);
			a_out.y = static_cast<float>(res[1] / res[3]);
			a_out.z = static_cast<float>(res[2] / res[3]);
			return true;
		}
	}

	std::pair<RE::NiPoint3, RE::NiPoint3> ReferenceScanner::GetCameraPose()
	{
		auto* camera = RE::PlayerCamera::GetSingleton();
		if (!camera || !camera->currentState) {
			return {};
		}

		RE::NiQuaternion rotation;
		RE::NiPoint3     translation;

		const auto stateID = camera->currentState->id;
		if (stateID == RE::CameraState::kFirstPerson) {
			auto* fp = static_cast<RE::FirstPersonState*>(camera->currentState.get());
			fp->GetRotation(rotation);
			fp->GetTranslation(translation);
			translation += fp->dampeningOffset;
		} else if (stateID == RE::CameraState::kThirdPerson) {
			auto* tp = static_cast<RE::ThirdPersonState*>(camera->currentState.get());
			rotation = tp->rotation;
			translation = tp->translation;
		} else {
			camera->currentState->GetRotation(rotation);
			camera->currentState->GetTranslation(translation);
		}

		return { QuaternionToEuler(rotation), translation };
	}

	bool ReferenceScanner::ScreenPointToWorldRay(
		float         a_mouseX,
		float         a_mouseY,
		float         a_viewportW,
		float         a_viewportH,
		RE::NiPoint3& a_outOrigin,
		RE::NiPoint3& a_outDir,
		bool          a_log)
	{
		if (a_viewportW <= 1.0f || a_viewportH <= 1.0f) {
			return false;
		}

		auto* cam = ResolveActiveNiCamera();
		if (!cam) {
			logger::warn("[ReferenceScanner] ScreenPointToWorldRay: no active NiCamera.");
			return false;
		}

		double inv[4][4]{};
		if (!InvertMatrix4x4(cam->GetRuntimeData().worldToCam, inv)) {
			logger::warn("[ReferenceScanner] ScreenPointToWorldRay: worldToCam matrix is singular.");
			return false;
		}

		// Top-left viewport origin (ImGui MousePos) -> NDC [-1, 1] with +Y upward.
		const double ndcX = 2.0 * (static_cast<double>(a_mouseX) / static_cast<double>(a_viewportW)) - 1.0;
		const double ndcY = 1.0 - 2.0 * (static_cast<double>(a_mouseY) / static_cast<double>(a_viewportH));

		RE::NiPoint3 p0;
		RE::NiPoint3 p1;
		if (!UnprojectClipPoint(inv, ndcX, ndcY, 0.2, p0) ||
			!UnprojectClipPoint(inv, ndcX, ndcY, 0.8, p1)) {
			return false;
		}

		RE::NiPoint3 dir = p1 - p0;
		if (dir.Length() < 1e-5f) {
			return false;
		}
		dir.Unitize();

		// Ensure the ray points into the scene (front direction of the camera),
		// even if the depth convention swaps z=0.2 and z=0.8 ordering.
		if (const auto* playerCam = RE::PlayerCamera::GetSingleton(); playerCam && playerCam->currentState) {
			const auto [camRot, camPos] = GetCameraPose();
			const RE::NiPoint3 forward = AnglesToDir(camRot);
			if (dir.Dot(forward) < 0.0f) {
				dir = -dir;
			}
			(void)camPos;
		} else {
			// Fallback check using projected point sign along clip w
			const RE::NiPoint3 probe = cam->world.translate + dir * 200.0f;
			float              sx = 0.0f, sy = 0.0f, sz = 0.0f;
			if (!RE::NiCamera::WorldPtToScreenPt3(cam->GetRuntimeData().worldToCam, cam->GetRuntimeData2().port, probe, sx, sy, sz, 1e-5f)) {
				dir = -dir;
			}
		}

		a_outOrigin = cam->world.translate;
		a_outDir = dir;

		// Self-calibration log: reproject a point along the computed ray back to screen pixels.
		float sx = 0.0f, sy = 0.0f, sz = 0.0f;
		if (a_log && RE::NiCamera::WorldPtToScreenPt3(cam->GetRuntimeData().worldToCam, cam->GetRuntimeData2().port,
				a_outOrigin + dir * 200.0f, sx, sy, sz, 1e-5f)) {
			const float px = sx * a_viewportW;
			const float py = (1.0f - sy) * a_viewportH;
			logger::info("[ReferenceScanner] ScreenRay click=({:.1f},{:.1f}) in {}x{} -> reproj=({:.1f},{:.1f}) z={:.4f}",
				a_mouseX, a_mouseY, a_viewportW, a_viewportH, px, py, sz);
		}
		return true;
	}

	ScreenPickResult ReferenceScanner::PickAtScreenPoint(
		float a_mouseX,
		float a_mouseY,
		float a_viewportW,
		float a_viewportH,
		float a_maxDist)
	{
		ScreenPickResult result;

		const auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->parentCell) {
			return result;
		}

		auto* physicsWorld = player->parentCell->GetbhkWorld();
		if (!physicsWorld) {
			return result;
		}

		if (!ScreenPointToWorldRay(a_mouseX, a_mouseY, a_viewportW, a_viewportH, result.rayOrigin, result.rayDir)) {
			return result;
		}
		result.cameraValid = true;

		RE::NiAVObject* player3D = nullptr;
		if (player->loadedData && player->loadedData->data3D) {
			player3D = player->loadedData->data3D.get();
		}

		const RE::NiPoint3 rayStart = result.rayOrigin;
		const RE::NiPoint3 rayEnd = rayStart + result.rayDir * a_maxDist;

		const float    havokScale = RE::bhkWorld::GetWorldScale();
		RE::bhkPickData pickData;
		pickData.rayInput.from = rayStart * havokScale;
		pickData.rayInput.to = rayEnd * havokScale;

		CrosshairRayCollector collector([player3D](RE::NiAVObject* a_av) -> bool {
			auto* ref = ResolveRefFromAVObject(a_av, player3D);
			if (!ref || ref->IsDisabled() || ref->IsDeleted() || !ref->GetBaseObject()) {
				return false;
			}
			return true;
		}, true);

		pickData.closestRayHitCollector = reinterpret_cast<RE::hkpClosestRayHitCollector*>(&collector);
		physicsWorld->PickObject(pickData);

		std::vector<CrosshairRayCollector::HitResult> sorted = collector.GetHits();
		std::ranges::sort(sorted, [](const auto& a, const auto& b) {
			return a.hitFraction < b.hitFraction;
		});

		std::unordered_set<RE::FormID> seenRefs;
		for (const auto& h : sorted) {
			if (!h.body) {
				continue;
			}
			auto* ref = ResolveRefFromAVObject(h.GetAVObject(), player3D);
			if (!ref || !seenRefs.insert(ref->GetFormID()).second) {
				continue;
			}

			ScreenPickHit pickHit;
			pickHit.handle = ref->GetHandle();
			pickHit.formID = ref->GetFormID();
			pickHit.hitPos = rayStart + (rayEnd - rayStart) * h.hitFraction;
			pickHit.distance = a_maxDist * h.hitFraction;
			result.hits.push_back(std::move(pickHit));
		}

		// Ray-sphere fallback for loaded objects the Havok ray cannot hit: objects without any collision
		// (decals, small clutter, many plants and FX meshes) and objects whose collision Krypton disabled
		// (kNonCollidable), so the user can still click to inspect them.
		{
			const auto colDisabledList = TransformOverrideEngine::GetSingleton()->GetCollisionDisabledRefIDs();
			const std::unordered_set<RE::FormID> colDisabled(colDisabledList.begin(), colDisabledList.end());
			bool                                 addedFallback = false;
			std::vector<ScreenPickHit>           fxHits;

			const auto tryAdd = [&](RE::TESObjectREFR* a_ref) {
				if (!a_ref || a_ref->IsPlayerRef() || a_ref->IsDisabled() || a_ref->IsDeleted() || !a_ref->GetBaseObject()) {
					return;
				}
				const auto refID = a_ref->GetFormID();
				if (seenRefs.contains(refID)) {
					return;
				}
				auto* node = a_ref->Get3D();
				if (!node || node->GetAppCulled()) {
					return;
				}
				const float rawRadius = node->worldBound.radius;
				if (rawRadius <= 0.5f || rawRadius > 2048.0f) {  // skip empty nodes and sky/water-sized planes
					return;
				}
				RE::NiPoint3 center = node->worldBound.center;
				if (center.SqrLength() < 1.0f) {
					center = a_ref->GetPosition();
				}
				const float        radius = std::max(rawRadius, 8.0f);
				const RE::NiPoint3 oc = center - rayStart;
				const float        proj = oc.Dot(result.rayDir);
				if (proj <= 0.0f || proj - radius >= a_maxDist) {
					return;
				}
				const float distSq = oc.SqrLength() - proj * proj;
				if (distSq > radius * radius) {
					return;
				}
				// Objects with live collision were already tested by the Havok ray: a miss there is a real miss.
				if (!colDisabled.contains(refID)) {
					const auto visit = RE::BSVisit::TraverseScenegraphCollision(node, [](RE::bhkNiCollisionObject*) {
						return RE::BSVisit::BSVisitControl::kStop;
					});
					if (visit == RE::BSVisit::BSVisitControl::kStop) {
						return;
					}
				}
				// The root sphere above is only a quick reject: it is far too loose for big volumes
				// (dust beams, light shafts, fog) whose sphere holds the camera and won every click at
				// distance 0. Test each part's own sphere, and note whether a solid part was hit.
				float bestDist = std::numeric_limits<float>::max();
				bool  solid = false;
				RE::BSVisit::TraverseScenegraphGeometries(node, [&](RE::BSGeometry* a_geo) -> RE::BSVisit::BSVisitControl {
					if (!a_geo || a_geo->GetAppCulled()) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					const float        r = std::max(a_geo->worldBound.radius, 4.0f);
					const RE::NiPoint3 goc = a_geo->worldBound.center - rayStart;
					const float        gproj = goc.Dot(result.rayDir);
					const float        gDistSq = goc.SqrLength() - gproj * gproj;
					if (gproj <= 0.0f || gDistSq > r * r) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					// Camera inside the part's sphere: use the centre distance, not 0.
					const bool  inside = goc.SqrLength() < r * r;
					const float d = inside ? gproj : gproj - std::sqrt(r * r - gDistSq);
					bestDist = std::min(bestDist, d);
					auto*      prop = a_geo->GetGeometryRuntimeData().shaderProperty.get();
					const bool fx = a_geo->AsParticlesGeom() != nullptr || !prop ||
					                netimmerse_cast<RE::BSEffectShaderProperty*>(prop) != nullptr;
					solid |= !fx;
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				if (bestDist == std::numeric_limits<float>::max()) {
					return;
				}
				ScreenPickHit pickHit;
				pickHit.handle = a_ref->GetHandle();
				pickHit.formID = refID;
				pickHit.hitPos = rayStart + result.rayDir * bestDist;
				pickHit.distance = bestDist;
				// Effect-only objects (dust, beams, particles) go after everything else; the mouse
				// wheel still reaches them.
				(solid ? result.hits : fxHits).push_back(std::move(pickHit));
				seenRefs.insert(refID);
				addedFallback = true;
			};

			if (auto* tes = RE::TES::GetSingleton(); tes) {
				tes->ForEachReference([&](RE::TESObjectREFR* a_ref) -> RE::BSContainer::ForEachResult {
					tryAdd(a_ref);
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			const auto byDist = [](const ScreenPickHit& a, const ScreenPickHit& b) { return a.distance < b.distance; };
			if (addedFallback) {
				std::ranges::sort(result.hits, byDist);
			}
			std::ranges::sort(fxHits, byDist);
			for (auto& h : fxHits) {
				result.hits.push_back(std::move(h));
			}
		}

		if (!result.hits.empty()) {
			const auto* topRef = result.hits.front().handle.get().get();
			logger::info("[ReferenceScanner] ScreenPick hits={} | top Ref={} ('{}') dist={:.1f}",
				result.hits.size(),
				FormUtils::FormatHexFormID(result.hits.front().formID),
				topRef ? FormUtils::GetDisplayName(topRef) : "?",
				result.hits.front().distance);
		} else {
			logger::info("[ReferenceScanner] ScreenPick at ({:.1f},{:.1f}): 0 hits.", a_mouseX, a_mouseY);
		}

		return result;
	}

	RE::TESObjectREFR* ReferenceScanner::CastCrosshairRay(RE::NiPoint3& a_outHitPos, float a_maxDist)
	{
		const auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->parentCell) {
			return nullptr;
		}

		auto* physicsWorld = player->parentCell->GetbhkWorld();
		if (!physicsWorld) {
			return nullptr;
		}

		RE::NiAVObject* player3D = nullptr;
		if (player->loadedData && player->loadedData->data3D) {
			player3D = player->loadedData->data3D.get();
		}

		const auto [camRot, camPos] = GetCameraPose();
		const RE::NiPoint3 dir = AnglesToDir(camRot);
		const RE::NiPoint3 rayStart = camPos;
		const RE::NiPoint3 rayEnd = rayStart + dir * a_maxDist;

		const float    havokScale = RE::bhkWorld::GetWorldScale();
		RE::bhkPickData pickData;
		pickData.rayInput.from = rayStart * havokScale;
		pickData.rayInput.to = rayEnd * havokScale;

		CrosshairRayCollector collector([player3D](RE::NiAVObject* a_av) -> bool {
			return ResolveRefFromAVObject(a_av, player3D) != nullptr;
		}, false);

		pickData.closestRayHitCollector = reinterpret_cast<RE::hkpClosestRayHitCollector*>(&collector);
		physicsWorld->PickObject(pickData);

		const CrosshairRayCollector::HitResult* best = nullptr;
		for (const auto& h : collector.GetHits()) {
			if (!best || h.hitFraction < best->hitFraction) {
				best = &h;
			}
		}

		if (!best || !best->body) {
			return nullptr;
		}

		a_outHitPos = rayStart + (rayEnd - rayStart) * best->hitFraction;
		return ResolveRefFromAVObject(best->GetAVObject(), player3D);
	}

	ScanResult ReferenceScanner::ScanTarget()
	{
		ScanResult result;

		auto* ui = RE::UI::GetSingleton();
		const bool consoleOpen = ui && ui->IsMenuOpen(RE::Console::MENU_NAME);

		if (consoleOpen) {
			if (auto sel = RE::Console::GetSelectedRef(); sel) {
				result.ref = sel.get();
				result.hitPos = result.ref->GetPosition();
				result.source = "Console (Open)";
			}
		}

		if (!result.ref) {
			if (auto* rayRef = CastCrosshairRay(result.hitPos, 4096.0f); rayRef) {
				result.ref = rayRef;
				result.source = "HavokRayCast";
			}
		}

		if (!result.ref) {
			if (const auto* pick = RE::CrosshairPickData::GetSingleton(); pick) {
				if (auto target = pick->target.get(); target) {
					result.ref = target.get();
					result.hitPos = pick->collisionPoint;
					result.source = "CrosshairPickData";
				}
			}
		}

		if (!result.ref) {
			if (auto sel = RE::Console::GetSelectedRef(); sel) {
				result.ref = sel.get();
				result.hitPos = result.ref->GetPosition();
				result.source = "Console (LastSelected)";
			}
		}

		if (result.ref) {
			const auto* base = result.ref->GetBaseObject();
			logger::info("[ReferenceScanner] Acquired target via {}: Ref={} ('{}'), Base={} ({}), NIF='{}'",
				result.source,
				FormUtils::FormatHexFormID(result.ref->GetFormID()),
				FormUtils::GetDisplayName(result.ref),
				base ? FormUtils::FormatHexFormID(base->GetFormID()) : "0x0",
				base ? FormUtils::GetPluginName(base) : "None",
				base ? FormUtils::GetModelPath(base) : "");
		} else {
			logger::info("[ReferenceScanner] No valid target under crosshair or selected in console.");
		}

		return result;
	}
}
