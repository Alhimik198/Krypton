#include "Building/BuildMode.h"
#include "Building/BuildCatalog.h"
#include "Building/Favorites.h"
#include "Building/PlacementStore.h"
#include "Building/SurfaceRay.h"
#include "Core/MainTask.h"
#include "Preview/PreviewSession.h"
#include "Runtime/ReferenceScanner.h"
#include "UI/BuildUI.h"
#include "World/WorldLayers.h"
#include "UI/Localization.h"
#include "UI/Widgets.h"
#include "Utils/FormUtils.h"

namespace Krypton::Building
{
	namespace
	{
		constexpr float kGrid = 32.0f;
		constexpr float kRotStep = 15.0f;
		constexpr float kRayLength = 8192.0f;
		constexpr float kSnapReach = 20.0f;      // how close a face must be to line up with it
		constexpr float kTouchTolerance = 2.0f;  // boxes this deep into each other only touch

		float WrapDeg(float a_deg)
		{
			a_deg = std::fmod(a_deg, 360.0f);
			return a_deg < 0.0f ? a_deg + 360.0f : a_deg;
		}

		// Reference angles (degrees, game convention: EulerAnglesToAxesZXY) whose up axis is a_normal
		// and whose heading is a_yawDeg.
		RE::NiPoint3 AnglesForNormal(const RE::NiPoint3& a_normal, float a_yawDeg)
		{
			const float z = RE::deg_to_rad(a_yawDeg);
			const float ux = std::cos(z) * a_normal.x - std::sin(z) * a_normal.y;
			const float uy = std::sin(z) * a_normal.x + std::cos(z) * a_normal.y;
			const float y = std::asin(std::clamp(-ux, -1.0f, 1.0f));
			const float x = std::atan2(uy, a_normal.z);
			return { RE::rad_to_deg(x), RE::rad_to_deg(y), a_yawDeg };
		}

		RE::NiPoint3 ToRad(const RE::NiPoint3& a_deg)
		{
			return { RE::deg_to_rad(a_deg.x), RE::deg_to_rad(a_deg.y), RE::deg_to_rad(a_deg.z) };
		}
	}

	BuildMode* BuildMode::GetSingleton()
	{
		static BuildMode instance;
		return &instance;
	}

	BuildMode::Params BuildMode::GetParams() const
	{
		std::scoped_lock lk(mutex_);
		return params_;
	}

	BuildMode::Result BuildMode::GetResult() const
	{
		std::scoped_lock lk(mutex_);
		return result_;
	}

	void BuildMode::EditParams(const std::function<void(Params&)>& a_fn)
	{
		std::scoped_lock lk(mutex_);
		a_fn(params_);
		params_.scale = std::clamp(params_.scale, 0.01f, 10.0f);
		params_.yawDeg = WrapDeg(params_.yawDeg);
	}

	void BuildMode::SetPinned(bool a_pin)
	{
		const Result r = GetResult();
		std::scoped_lock lk(mutex_);
		if (a_pin && !params_.pinned) {
			if (!r.hasPose) {
				return;
			}
			params_.anchor = r.surfacePos;
			params_.anchorUp = r.up;
			params_.anchorOnSurface = r.onSurface;
			params_.offset = r.snapDelta;  // keep where snapping put it
			if (r.snapRef != 0) {
				params_.yawDeg = r.rotDeg.z;
			}
		} else {
			params_.offset = {};
		}
		params_.pinned = a_pin;
	}

	void BuildMode::ResetPose()
	{
		EditParams([](Params& p) {
			p.yawDeg = p.pitchDeg = p.rollDeg = p.lift = 0.0f;
			p.scale = 1.0f;
			p.offset = {};
		});
	}

	void BuildMode::RequestPlace()
	{
		Core::QueueMainTask([this]() { PlaceCurrent(); });
	}

	void BuildMode::Nudge(float a_forward, float a_right, float a_up)
	{
		const Result r = GetResult();
		if (!GetParams().pinned) {
			SetPinned(true);
		}
		const RE::NiPoint3 fwd = r.viewFwd;
		const RE::NiPoint3 right{ fwd.y, -fwd.x, 0.0f };
		EditParams([&](Params& p) {
			if (p.pinned) {
				p.offset += fwd * a_forward + right * a_right;
				p.lift += a_up;
			}
		});
	}

	void BuildMode::DropToFloor()
	{
		Core::QueueMainTask([this]() { DropNow(); });
	}

	void BuildMode::DropNow()
	{
		auto*        base = RE::TESForm::LookupByID<RE::TESBoundObject>(base_.load());
		const Result r = GetResult();
		if (!base || !r.hasPose) {
			return;
		}
		const Box  box = MakeBox(base, r.pos, ToRad(r.rotDeg), GetParams().scale);
		const auto support = SupportBelow(box);
		if (!support) {
			Message(UI::TrN("Nothing below to rest on."));
			return;
		}
		if (!GetParams().pinned) {
			SetPinned(true);
		}
		const float dz = *support - box.Bottom();
		EditParams([&](Params& a_p) { a_p.lift += dz; });
	}

	void BuildMode::Message(std::string a_text)
	{
		std::scoped_lock lk(mutex_);
		message_ = std::move(a_text);
	}

	void BuildMode::SetActive(bool a_active)
	{
		if (active_.exchange(a_active) == a_active) {
			return;
		}
		if (a_active) {
			BuildCatalog::GetSingleton()->RequestBuild();
		} else {
			Core::QueueMainTask([this]() {
				if (!active_.load()) {
					ghost_.Hide();
				}
			});
		}
	}

	BuildMode::Ruler BuildMode::GetRuler() const
	{
		std::scoped_lock lk(mutex_);
		return ruler_;
	}

	void BuildMode::SetRuler(bool a_on)
	{
		std::scoped_lock lk(mutex_);
		ruler_ = {};
		ruler_.on = a_on;
	}

	void BuildMode::SelectBase(RE::FormID a_base)
	{
		base_.store(a_base);
		SetActive(true);
	}

	void BuildMode::OnGameLoad()
	{
		active_.store(false);
		ghost_.Reset();  // its parent node belongs to the old scene
		std::scoped_lock lk(mutex_);
		result_ = {};
	}

	// ---- main thread ----

	void BuildMode::Tick(float a_mx, float a_my, float a_vw, float a_vh)
	{
		tickPending_.store(false);
		if (!active_.load()) {
			ghost_.Hide();
			return;
		}
		auto* base = RE::TESForm::LookupByID<RE::TESBoundObject>(base_.load());
		const Params p = GetParams();

		RE::NiPoint3 origin, dir;
		if (!Runtime::ReferenceScanner::ScreenPointToWorldRay(a_mx, a_my, a_vw, a_vh, origin, dir, false)) {
			ghost_.Hide();
			return;
		}
		const auto hit = CastSurfaceRay(origin, dir, kRayLength);

		Result r;
		if (RE::NiPoint3 flat{ dir.x, dir.y, 0.0f }; flat.Length() > 1e-3f) {
			flat.Unitize();
			r.viewFwd = flat;
		}
		r.cursorHit = hit.hit;
		r.cursorPos = hit.pos;
		if (hit.ref) {
			if (auto* hb = hit.ref->GetBaseObject(); hb) {
				const Box hbox = MakeBox(hb, hit.ref->GetPosition(), hit.ref->GetAngle(), hit.ref->GetScale());
				r.hoverSize = hbox.half * 2.0f;
			}
			r.hoverRef = hit.ref->GetFormID();
			r.hoverBase = hit.ref->GetBaseObject() ? hit.ref->GetBaseObject()->GetFormID() : 0;
			r.hoverPlaced = PlacementStore::GetSingleton()->FindByRef(r.hoverRef).has_value();
		}

		if (base) {
			RE::NiPoint3 surf, normal;
			if (p.pinned) {
				surf = p.anchor;
				normal = p.anchorUp;
				r.onSurface = p.anchorOnSurface;
			} else {
				r.onSurface = hit.hit && hit.distance <= p.reach;
				surf = r.onSurface ? hit.pos : origin + dir * std::min(p.reach, hit.hit ? hit.distance : p.reach);
				normal = r.onSurface ? hit.normal : RE::NiPoint3{ 0.0f, 0.0f, 1.0f };
				if (p.snap) {
					surf.x = std::round(surf.x / kGrid) * kGrid;
					surf.y = std::round(surf.y / kGrid) * kGrid;
				}
			}
			r.surfacePos = surf;
			r.up = normal;
			const bool align = p.alignToSurface && r.onSurface;
			const auto up = align ? normal : RE::NiPoint3{ 0.0f, 0.0f, 1.0f };
			// OBND: rest the object's lowest point on the surface, not its origin.
			const float bottom = -static_cast<float>(base->boundData.boundMin.z) * p.scale;
			r.pos = surf + p.offset + up * (bottom + p.lift);
			const float yaw = p.snap ? std::round(p.yawDeg / kRotStep) * kRotStep : p.yawDeg;
			r.rotDeg = align ? AnglesForNormal(up, yaw) : RE::NiPoint3{ p.pitchDeg, p.rollDeg, WrapDeg(yaw) };
			r.hasPose = true;

			// Line up with a neighbour (only while following the mouse: a pinned object is fine-tuned by hand).
			const Box   rough = MakeBox(base, r.pos, ToRad(r.rotDeg), p.scale);
			const auto& nearby = neighbors_.Around(rough.center, rough.Radius() + 64.0f);
			const bool  upright = !align && std::abs(p.pitchDeg) < 0.01f && std::abs(p.rollDeg) < 0.01f;
			if (p.snapToObjects && !p.pinned && upright) {
				if (const auto s = SnapToNeighbors(base, r.pos, r.rotDeg.z, p.scale, nearby, kSnapReach); s.snapped) {
					r.snapDelta = s.pos - r.pos;
					r.pos = s.pos;
					r.rotDeg.z = WrapDeg(s.yawDeg);
					r.snapRef = s.target;
				}
			}
			const Box mine = MakeBox(base, r.pos, ToRad(r.rotDeg), p.scale);
			for (const auto& n : nearby) {
				if (Overlaps(mine, n.box, kTouchTolerance) && !Contains(n.box, mine.center)) {
					r.overlapRef = n.refID;
					r.overlapBase = n.baseID;
					break;
				}
			}
			if (navCheckedBase_ != base->GetFormID() || navCheckedAt_.GetDistance(r.pos) > 8.0f) {
				navCheckedBase_ = base->GetFormID();
				navCheckedAt_ = r.pos;
				navUnder_ = World::NavmeshUnder(mine);
			}
			r.onNavmesh = navUnder_;
			r.hasModel = ghost_.SetBase(base);
			ghost_.SetPose(r.pos, ToRad(r.rotDeg), p.scale, r.onSurface && r.overlapRef == 0);
		} else {
			ghost_.Hide();
		}
		std::scoped_lock lk(mutex_);
		result_ = r;
	}

	void BuildMode::PlaceCurrent()
	{
		auto*        base = RE::TESForm::LookupByID<RE::TESBoundObject>(base_.load());
		const Result r = GetResult();
		auto*        player = RE::PlayerCharacter::GetSingleton();
		auto*        cell = player ? player->GetParentCell() : nullptr;
		if (!base || !r.hasPose || !cell) {
			return;
		}
		Placement pl;
		pl.baseSpec = FormUtils::FormatBosFormSpec(base);
		if (pl.baseSpec.empty()) {
			Message(UI::TrN("This object was created during the game and cannot be placed."));
			return;
		}
		if (cell->IsInteriorCell()) {
			pl.cellSpec = FormUtils::FormatBosFormSpec(cell);
		} else if (auto* world = player->GetWorldspace(); world) {
			pl.worldSpec = FormUtils::FormatBosFormSpec(world);
		}
		if (pl.cellSpec.empty() && pl.worldSpec.empty()) {
			Message(UI::TrN("Objects cannot be placed in this location."));
			return;
		}
		pl.pos = r.pos;
		pl.rotDeg = r.rotDeg;
		pl.scale = GetParams().scale;
		pl.label = BuildCatalog::Label(base);
		PlacementStore::GetSingleton()->Add(std::move(pl));
		neighbors_.Invalidate();  // the new object is a neighbour now
		SetPinned(false);         // the next one follows the mouse again
	}

	void BuildMode::CopyHovered()
	{
		const Result r = GetResult();
		auto*        form = r.hoverBase ? RE::TESForm::LookupByID<RE::TESBoundObject>(r.hoverBase) : nullptr;
		if (!form || form->IsDynamicForm()) {
			Message(UI::TrN("Point at an object to take its base."));
			return;
		}
		base_.store(form->GetFormID());
		PlacementStore::GetSingleton()->PushRecent(form->GetFormID());
	}

	void BuildMode::FavoriteHovered()
	{
		const Result r = GetResult();
		auto*        form = r.hoverBase ? RE::TESForm::LookupByID<RE::TESBoundObject>(r.hoverBase) : nullptr;
		if (!form || form->IsDynamicForm()) {
			Message(UI::TrN("Point at an object to add it to favorites."));
			return;
		}
		auto*      fav = Favorites::GetSingleton();
		const auto group = fav->CurrentGroup();
		fav->Add(form->GetFormID(), group);
		Message(std::format("{}|{}|{}", UI::TrN("Added {} to {}."), BuildCatalog::Label(form), group));
	}

	void BuildMode::RemoveHovered()
	{
		const Result r = GetResult();
		auto*        store = PlacementStore::GetSingleton();
		const auto   id = r.hoverPlaced ? store->FindByRef(r.hoverRef) : std::nullopt;
		if (!id) {
			Message(UI::TrN("Only objects placed with Krypton can be removed here."));
			return;
		}
		store->Remove(*id);
		neighbors_.Invalidate();
	}

	// ---- render thread ----

	bool BuildMode::Frame(float a_mouseX, float a_mouseY, float a_viewW, float a_viewH, bool a_canInteract, bool a_freeLook)
	{
		if (!active_.load()) {
			return false;
		}
		{
			std::string msg;
			{
				std::scoped_lock lk(mutex_);
				msg.swap(message_);
			}
			if (!msg.empty()) {
				// "format|arg|arg" for messages with names in them.
				if (const auto bar = msg.find('|'); bar != std::string::npos) {
					const auto fmt = msg.substr(0, bar);
					const auto rest = msg.substr(bar + 1);
					const auto bar2 = rest.find('|');
					UI::Widgets::Notify(UI::TrF(fmt.c_str(), rest.substr(0, bar2), bar2 == std::string::npos ? std::string{} : rest.substr(bar2 + 1)));
				} else {
					UI::Widgets::Notify(UI::Tr(msg.c_str()));
				}
			}
		}

		const ImGuiIO& io = ImGui::GetIO();
		const auto     queue = [](std::function<void()> a_fn) { Core::QueueMainTask(std::move(a_fn)); };

		const Params p = GetParams();
		const float  step = io.KeyCtrl ? 1.0f : (p.snap ? kGrid : 8.0f);

		// Keys (not while typing in a text field or while a dialog asks something).
		if (!io.WantTextInput && !UI::Widgets::IsDialogOpen() && !UI::BuildSave::IsOpen() && !UI::BuildQuick::IsOpen()) {
			// Undo / redo of edits, also while the Krypton window is closed.
			if (io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
				Preview::PreviewSession::GetSingleton()->UndoEdit();
			}
			if (io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_Y, false) || (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z, false)))) {
				Preview::PreviewSession::GetSingleton()->RedoEdit();
			}
			if (ImGui::IsKeyPressed(ImGuiKey_M, false)) {
				SetRuler(!GetRuler().on);
			}
			if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && GetRuler().on) {
				SetRuler(false);
			} else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
				if (p.pinned) {
					SetPinned(false);
				} else {
					SetActive(false);
					return false;
				}
			}
			if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
				ResetPose();
			}
			if (ImGui::IsKeyPressed(ImGuiKey_V, false)) {
				EditParams([](Params& a_p) { a_p.snap = !a_p.snap; });
			}
			if (ImGui::IsKeyPressed(ImGuiKey_N, false)) {
				EditParams([](Params& a_p) { a_p.alignToSurface = !a_p.alignToSurface; });
			}
			if (ImGui::IsKeyPressed(ImGuiKey_B, false)) {
				EditParams([](Params& a_p) { a_p.snapToObjects = !a_p.snapToObjects; });
			}
			if (ImGui::IsKeyPressed(ImGuiKey_G, false)) {
				DropToFloor();
			}
			if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
				SetPinned(!p.pinned);
			}
			if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
				RequestPlace();
			}
			if (ImGui::IsKeyPressed(ImGuiKey_C, false)) {
				if (io.KeyShift) {
					queue([this]() { FavoriteHovered(); });
				} else {
					queue([this]() { CopyHovered(); });
				}
			}
			if (ImGui::IsKeyPressed(ImGuiKey_X, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
				queue([this]() { RemoveHovered(); });
			}
			// Arrows / PgUp / PgDn move the object (pinning it first), relative to the view.
			const auto pressed = [](ImGuiKey a_key) { return ImGui::IsKeyPressed(a_key, true); };
			if (pressed(ImGuiKey_UpArrow)) Nudge(step, 0.0f, 0.0f);
			if (pressed(ImGuiKey_DownArrow)) Nudge(-step, 0.0f, 0.0f);
			if (pressed(ImGuiKey_RightArrow)) Nudge(0.0f, step, 0.0f);
			if (pressed(ImGuiKey_LeftArrow)) Nudge(0.0f, -step, 0.0f);
			if (pressed(ImGuiKey_PageUp)) Nudge(0.0f, 0.0f, step);
			if (pressed(ImGuiKey_PageDown)) Nudge(0.0f, 0.0f, -step);
			// + / - scale.
			const float sstep = io.KeyCtrl ? 0.01f : 0.05f;
			if (pressed(ImGuiKey_Equal) || pressed(ImGuiKey_KeypadAdd)) {
				EditParams([&](Params& a_p) { a_p.scale += sstep; });
			}
			if (pressed(ImGuiKey_Minus) || pressed(ImGuiKey_KeypadSubtract)) {
				EditParams([&](Params& a_p) { a_p.scale -= sstep; });
			}
			const auto recent = PlacementStore::GetSingleton()->Recent();
			for (int i = 0; i < 9; ++i) {
				if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false) && i < static_cast<int>(recent.size())) {
					base_.store(recent[i]);
				}
			}
		}

		// Mouse over the scene: wheel adjusts the pose, a click places, the middle button pins.
		bool consumed = false;
		if (a_canInteract && io.MouseWheel != 0.0f) {
			const float dir = io.MouseWheel > 0.0f ? 1.0f : -1.0f;
			const bool  fine = io.KeyCtrl;
			EditParams([&](Params& a_p) {
				if (io.KeyShift) {
					a_p.yawDeg += dir * (fine ? 1.0f : kRotStep);
				} else if (io.KeyAlt || a_p.pinned) {
					a_p.lift += dir * (fine ? 1.0f : 8.0f);
				} else {
					a_p.reach = std::clamp(a_p.reach + dir * 100.0f, 150.0f, 6000.0f);
				}
			});
			consumed = true;
		}
		if (a_canInteract && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
			if (const auto ruler = GetRuler(); ruler.on) {
				const auto r = GetResult();
				if (r.cursorHit) {
					std::scoped_lock lk(mutex_);
					if (ruler_.points != 1) {
						ruler_.a = r.cursorPos;
						ruler_.points = 1;
					} else {
						ruler_.b = r.cursorPos;
						ruler_.points = 2;
					}
				}
			} else {
				RequestPlace();
			}
			consumed = true;
		}
		if (a_canInteract && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
			SetPinned(!p.pinned);
			consumed = true;
		}
		// The pose is recomputed while the mouse is over the scene, and always while pinned (the
		// adjust window changes it with the mouse over the window).
		if ((a_canInteract || a_freeLook || p.pinned) && !tickPending_.exchange(true)) {
			// Free look hides the cursor: aim with the middle of the screen.
			const float mx = a_freeLook ? a_viewW * 0.5f : a_mouseX;
			const float my = a_freeLook ? a_viewH * 0.5f : a_mouseY;
			queue([this, mx, my, a_viewW, a_viewH]() { Tick(mx, my, a_viewW, a_viewH); });
		}
		return consumed || a_canInteract;
	}
}
