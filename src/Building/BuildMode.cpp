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
		constexpr float kMinRay = 40.0f;         // the camera standing inside something
		constexpr float kAirReach = 1200.0f;     // how far it floats when nothing is under the cursor
		constexpr float kDragStart = 6.0f;       // pixels before a held click starts turning
		constexpr float kDragTurn = 0.5f;        // degrees per pixel
		constexpr float kSnapReach = 20.0f;      // how close a face must be to line up with it
		constexpr float kTouchTolerance = 2.0f;  // boxes this deep into each other only touch

		float WrapDeg(float a_deg)
		{
			a_deg = std::fmod(a_deg, 360.0f);
			return a_deg < 0.0f ? a_deg + 360.0f : a_deg;
		}

		float SignedDeg(float a_deg)
		{
			const float d = std::remainder(a_deg, 360.0f);
			return std::abs(d) < 0.01f ? 0.0f : d;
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
			params_.liftBefore = params_.lift;
			if (r.snapRef != 0) {
				params_.yawDeg = r.rotDeg.z;
			}
		} else if (!a_pin && params_.pinned) {
			// What moved it by hand was for this spot only: the next object starts on the surface again.
			params_.offset = {};
			params_.lift = params_.liftBefore;
		}
		params_.pinned = a_pin;
	}

	void BuildMode::ResetPose()
	{
		EditParams([](Params& p) {
			p.yawDeg = p.pitchDeg = p.rollDeg = p.lift = p.liftBefore = 0.0f;
			p.scale = 1.0f;
			p.offset = {};
			p.reach = kDefaultReach;
		});
	}

	void BuildMode::RequestPlace()
	{
		Core::QueueMainTask([this]() {
			Aim aim;
			{
				std::scoped_lock lk(mutex_);
				aim = aim_;
			}
			if (aim.w > 0.0f && active_.load()) {
				Tick(aim);  // the turn and position of this very moment
			}
			PlaceCurrent();
		});
	}

	void BuildMode::FreeLookClick()
	{
		if (GetRuler().on) {
			return;
		}
		if (base_.load() != 0) {
			RequestPlace();
		} else {
			Core::QueueMainTask([this]() { GrabHovered(); });
		}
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
		RE::FormID ignore = 0;
		{
			std::scoped_lock lk(mutex_);
			ignore = moving_.ref;
		}
		const auto support = SupportBelow(box, ignore);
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
			EndMoving(true);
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
		TakeBase(a_base);
		SetActive(true);
	}

	void BuildMode::StartMoving()
	{
		TakeBase(0);
		SetActive(true);
	}

	bool BuildMode::IsMoving() const
	{
		std::scoped_lock lk(mutex_);
		return !moving_.id.empty();
	}

	void BuildMode::TakeBase(RE::FormID a_base)
	{
		EndMoving(false);
		const auto before = base_.exchange(a_base);
		std::scoped_lock lk(mutex_);
		// Whatever was in hand before, the new object starts at the mouse, on the surface: a pin, lift
		// or reach left over from the last one would put it out of sight.
		params_.pinned = false;
		params_.offset = {};
		params_.lift = params_.liftBefore = 0.0f;
		params_.reach = kDefaultReach;
		if (a_base != before) {
			params_.scale = 1.0f;
			params_.pitchDeg = params_.rollDeg = 0.0f;
		}
		if (a_base != before) {
			result_.hasPose = false;  // the pose on record is the other object's
		}
	}

	void BuildMode::EndMoving(bool a_takeBack)
	{
		Moving m;
		{
			std::scoped_lock lk(mutex_);
			m = std::exchange(moving_, {});
			if (m.id.empty()) {
				return;
			}
			params_.pinned = false;
			params_.offset = {};
			params_.lift = params_.liftBefore = 0.0f;
			params_.pitchDeg = params_.rollDeg = 0.0f;
			params_.scale = 1.0f;
			result_.hasPose = false;
		}
		if (a_takeBack) {
			base_.store(m.before);
		}
		Core::QueueMainTask([ref = m.ref]() {
			if (auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(ref); r && r->Get3D()) {
				r->Get3D()->SetAppCulled(false);
			}
		});
	}

	void BuildMode::OnGameLoad()
	{
		active_.store(false);
		ghost_.Reset();  // its parent node belongs to the old scene
		std::scoped_lock lk(mutex_);
		result_ = {};
		if (!moving_.id.empty()) {
			base_.store(moving_.before);
			moving_ = {};
		}
		params_.pinned = false;
		params_.offset = {};
		params_.lift = params_.liftBefore = 0.0f;
	}

	// ---- main thread ----

	void BuildMode::Tick(const Aim& a_aim)
	{
		tickPending_.store(false);
		if (!active_.load()) {
			ghost_.Hide();
			return;
		}
		auto* base = RE::TESForm::LookupByID<RE::TESBoundObject>(base_.load());
		const Params p = GetParams();
		RE::FormID   moved = 0;
		{
			std::scoped_lock lk(mutex_);
			moved = moving_.ref;
		}
		if (moved != 0) {
			// The original is hidden while it is carried (its 3D may have been reloaded since).
			if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(moved); ref && ref->Get3D()) {
				ref->Get3D()->SetAppCulled(true);
			}
		}

		RE::NiPoint3 origin, dir;
		if (!Runtime::ReferenceScanner::ScreenPointToWorldRay(a_aim.x, a_aim.y, a_aim.w, a_aim.h, origin, dir, false)) {
			ghost_.Hide();
			return;
		}
		const auto hit = CastSurfaceRay(origin, dir, kRayLength, moved, kMinRay);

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
			r.hasModel = ghost_.SetBase(base);  // first: it may measure the object's size
			RE::NiPoint3 surf, normal;
			if (p.pinned) {
				surf = p.anchor;
				normal = p.anchorUp;
				r.onSurface = p.anchorOnSurface;
			} else {
				r.onSurface = hit.hit && hit.distance <= p.reach;
				// In the air: far enough from the camera to be seen whole, not around it.
				const auto  b = BoundsOf(base);
				const float room = (b.max - b.min).Length() * 0.5f * p.scale * 1.5f + 150.0f;
				const float air = std::max(room, std::min(p.reach, kAirReach));
				surf = r.onSurface ? hit.pos : origin + dir * (hit.hit ? std::min(air, hit.distance) : air);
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
			const float bottom = -BoundsOf(base).min.z * p.scale;
			r.pos = surf + p.offset + up * (bottom + p.lift);
			const float yaw = p.snap ? std::round(p.yawDeg / kRotStep) * kRotStep : p.yawDeg;
			r.rotDeg = align ? AnglesForNormal(up, yaw) : RE::NiPoint3{ p.pitchDeg, p.rollDeg, WrapDeg(yaw) };
			r.hasPose = true;

			// Line up with a neighbour (only while following the mouse: a pinned object is fine-tuned by hand).
			const Box   rough = MakeBox(base, r.pos, ToRad(r.rotDeg), p.scale);
			const auto& nearby = neighbors_.Around(rough.center, rough.Radius() + 64.0f);
			const bool  upright = !align && std::abs(p.pitchDeg) < 0.01f && std::abs(p.rollDeg) < 0.01f;
			if (p.snapToObjects && !p.pinned && upright) {
				if (const auto s = SnapToNeighbors(base, r.pos, r.rotDeg.z, p.scale, nearby, kSnapReach, moved); s.snapped) {
					r.snapDelta = s.pos - r.pos;
					r.pos = s.pos;
					r.rotDeg.z = WrapDeg(s.yawDeg);
					r.snapRef = s.target;
				}
			}
			const Box mine = MakeBox(base, r.pos, ToRad(r.rotDeg), p.scale);
			r.box = mine;
			for (const auto& n : nearby) {
				if (n.refID != moved && Overlaps(mine, n.box, kTouchTolerance) && !Contains(n.box, mine.center)) {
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
			ghost_.SetPose(r.pos, ToRad(r.rotDeg), p.scale, r.onSurface && r.overlapRef == 0);
		} else {
			ghost_.Hide();
		}
		std::scoped_lock lk(mutex_);
		if (base_.load() == (base ? base->GetFormID() : 0)) {  // not when another object was taken meanwhile
			result_ = r;
		}
	}

	std::optional<Placement> BuildMode::PlacementHere(RE::TESBoundObject* a_base, std::string& a_error)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* cell = player ? player->GetParentCell() : nullptr;
		Placement pl;
		pl.baseSpec = FormUtils::FormatBosFormSpec(a_base);
		if (pl.baseSpec.empty()) {
			a_error = UI::TrN("This object was created during the game and cannot be placed.");
			return std::nullopt;
		}
		if (cell && cell->IsInteriorCell()) {
			pl.cellSpec = FormUtils::FormatBosFormSpec(cell);
		} else if (auto* world = cell ? player->GetWorldspace() : nullptr; world) {
			pl.worldSpec = FormUtils::FormatBosFormSpec(world);
		}
		if (pl.cellSpec.empty() && pl.worldSpec.empty()) {
			a_error = UI::TrN("Objects cannot be placed in this location.");
			return std::nullopt;
		}
		pl.label = BuildCatalog::Label(a_base);
		return pl;
	}

	void BuildMode::PlaceCurrent()
	{
		auto*        base = RE::TESForm::LookupByID<RE::TESBoundObject>(base_.load());
		const Result r = GetResult();
		auto*        player = RE::PlayerCharacter::GetSingleton();
		auto*        cell = player ? player->GetParentCell() : nullptr;
		if (!base) {
			return;
		}
		if (!r.hasPose || !cell) {
			logger::warn("[Build] Not placed: '{}' has no position yet (cell {}).", BuildCatalog::Label(base), cell ? "known" : "unknown");
			Message(UI::TrN("Point at the place first: the object has no position yet."));
			return;
		}
		Moving moving;
		{
			std::scoped_lock lk(mutex_);
			moving = moving_;
		}
		if (!moving.id.empty()) {
			auto*      store = PlacementStore::GetSingleton();
			const auto old = store->Get(moving.id);
			const auto spec = FormUtils::FormatBosFormSpec(cell->IsInteriorCell() ? static_cast<RE::TESForm*>(cell) : player->GetWorldspace());
			if (old && !FormUtils::IEquals(old->IsInterior() ? old->cellSpec : old->worldSpec, spec)) {
				Message(UI::TrN("It cannot be carried to another location. Put it down where it came from or press Esc."));
				return;
			}
			const float scale = GetParams().scale;
			const bool  done = old && store->SetTransform(moving.id, r.pos, r.rotDeg, scale);
			EndMoving(true);
			neighbors_.Invalidate();
			if (!done) {
				Message(UI::TrN("This object no longer exists."));
			}
			return;
		}
		std::string why;
		auto        pl = PlacementHere(base, why);
		if (!pl) {
			Message(std::move(why));
			return;
		}
		pl->pos = r.pos;
		pl->rotDeg = r.rotDeg;
		pl->scale = GetParams().scale;
		PlacementStore::GetSingleton()->Add(std::move(*pl));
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
		TakeBase(form->GetFormID());
		// Like the one it was taken from: same turn, tilt and size.
		if (const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(r.hoverRef); ref) {
			const auto ang = ref->GetAngle();
			EditParams([&](Params& a_p) {
				a_p.pitchDeg = SignedDeg(RE::rad_to_deg(ang.x));
				a_p.rollDeg = SignedDeg(RE::rad_to_deg(ang.y));
				a_p.yawDeg = RE::rad_to_deg(ang.z);
				a_p.scale = ref->GetScale();
			});
		}
		PlacementStore::GetSingleton()->PushRecent(form->GetFormID());
	}

	void BuildMode::GrabHovered()
	{
		const Result r = GetResult();
		auto*        store = PlacementStore::GetSingleton();
		const auto   id = r.hoverPlaced ? store->FindByRef(r.hoverRef) : std::nullopt;
		const auto   pl = id ? store->Get(*id) : std::nullopt;
		if (!pl || pl->baseID == 0) {
			Message(UI::TrN("Point at an object placed with Krypton to pick it up."));
			return;
		}
		EndMoving(true);
		const auto before = base_.load();
		TakeBase(pl->baseID);
		std::scoped_lock lk(mutex_);
		moving_ = { *id, r.hoverRef, before };
		params_.pitchDeg = SignedDeg(pl->rotDeg.x);
		params_.rollDeg = SignedDeg(pl->rotDeg.y);
		params_.yawDeg = WrapDeg(pl->rotDeg.z);
		params_.scale = pl->scale;
		logger::info("[Build] Picked up {} '{}'.", *id, pl->label);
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

		// Build mode was off for a while: a press from back then is not a click now.
		if (const auto now = std::chrono::steady_clock::now(); now - std::exchange(lastFrame_, now) > std::chrono::seconds(1)) {
			press_ = {};
		}

		const ImGuiIO& io = ImGui::GetIO();
		const auto     queue = [](std::function<void()> a_fn) { Core::QueueMainTask(std::move(a_fn)); };

		const Params p = GetParams();
		const float  step = io.KeyCtrl ? 1.0f : (p.snap ? kGrid : 8.0f);

		// Keys (not while typing in a text field or while a dialog asks something).
		if (!io.WantTextInput && !UI::Widgets::IsDialogOpen() && !UI::BuildSave::IsOpen() && !UI::BuildQuick::IsOpen() && !a_freeLook) {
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
				if (press_.down) {
					press_.down = false;
					SetPinned(press_.wasPinned);
					EditParams([&](Params& a_p) { a_p.yawDeg = press_.yaw; });
				} else if (IsMoving()) {
					EndMoving(true);  // back where it was
				} else if (p.pinned) {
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
			// These act on what is under the cursor: only while the cursor is over the scene.
			if (a_canInteract && ImGui::IsKeyPressed(ImGuiKey_E, false)) {
				queue([this]() { GrabHovered(); });
			}
			if (a_canInteract && ImGui::IsKeyPressed(ImGuiKey_C, false)) {
				if (io.KeyShift) {
					queue([this]() { FavoriteHovered(); });
				} else {
					queue([this]() { CopyHovered(); });
				}
			}
			if (a_canInteract && (ImGui::IsKeyPressed(ImGuiKey_X, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false))) {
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
					TakeBase(recent[i]);
				}
			}
		}

		// Mouse over the scene: the wheel turns the object, a click places it (hold and drag: turn it
		// first), the middle button pins.
		bool       consumed = false;
		const bool scene = a_canInteract || a_freeLook;
		if (scene && io.MouseWheel != 0.0f) {
			const float dir = io.MouseWheel > 0.0f ? 1.0f : -1.0f;
			const bool  fine = io.KeyCtrl;
			EditParams([&](Params& a_p) {
				if (io.KeyShift) {
					a_p.lift += dir * (fine ? 1.0f : 8.0f);
				} else if (io.KeyAlt) {
					a_p.reach = std::clamp(a_p.reach + dir * 100.0f, 150.0f, 6000.0f);
				} else {
					a_p.yawDeg += dir * (fine && !a_p.snap ? 1.0f : kRotStep);
				}
			});
			consumed = true;
		}
		{
			std::scoped_lock lk(mutex_);
			if (a_freeLook) {
				aim_ = { a_viewW * 0.5f, a_viewH * 0.5f, a_viewW, a_viewH };  // the cursor is hidden: aim with the middle of the screen
			} else if (a_canInteract && !press_.down) {
				aim_ = { a_mouseX, a_mouseY, a_viewW, a_viewH };
			} else if (aim_.w != a_viewW || aim_.h != a_viewH) {
				aim_ = { a_viewW * 0.5f, a_viewH * 0.5f, a_viewW, a_viewH };  // never over the scene yet
			}
		}
		if (press_.down) {
			if (a_freeLook) {
				press_.down = false;  // looking around instead: do not place
				SetPinned(press_.wasPinned);
				EditParams([&](Params& a_p) { a_p.yawDeg = press_.yaw; });
			} else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
				const float dx = a_mouseX - press_.x;
				press_.turning |= std::abs(dx) > kDragStart;
				if (press_.turning) {
					EditParams([&](Params& a_p) { a_p.yawDeg = press_.yaw + dx * kDragTurn; });
				}
			} else {
				press_.down = false;
				RequestPlace();
			}
			consumed = true;
		} else if (a_canInteract && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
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
			} else if (base_.load() == 0) {
				queue([this]() { GrabHovered(); });
			} else {
				press_ = {};
				press_.down = true;
				press_.wasPinned = p.pinned;
				press_.x = a_mouseX;
				SetPinned(true);  // stays put while it is turned
				press_.yaw = GetParams().yawDeg;
			}
			consumed = true;
		}
		if (a_canInteract && !press_.down && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
			SetPinned(!p.pinned);
			consumed = true;
		}
		// Recomputed every frame, also with the mouse over a window: an object just taken from the
		// catalog shows up at once, where the mouse last was over the scene.
		if (!tickPending_.exchange(true)) {
			Aim aim;
			{
				std::scoped_lock lk(mutex_);
				aim = aim_;
			}
			queue([this, aim]() { Tick(aim); });
		}
		return consumed || a_canInteract;
	}
}
