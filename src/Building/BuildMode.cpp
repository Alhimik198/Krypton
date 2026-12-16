#include "Building/BuildMode.h"
#include "Building/BuildCatalog.h"
#include "Building/PlacementStore.h"
#include "Building/SurfaceRay.h"
#include "Core/MainTask.h"
#include "Runtime/ReferenceScanner.h"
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
		if (!Runtime::ReferenceScanner::ScreenPointToWorldRay(a_mx, a_my, a_vw, a_vh, origin, dir)) {
			ghost_.Hide();
			return;
		}
		const auto hit = CastSurfaceRay(origin, dir, kRayLength);

		Result r;
		if (hit.ref) {
			r.hoverRef = hit.ref->GetFormID();
			r.hoverBase = hit.ref->GetBaseObject() ? hit.ref->GetBaseObject()->GetFormID() : 0;
			r.hoverPlaced = PlacementStore::GetSingleton()->FindByRef(r.hoverRef).has_value();
		}

		if (base) {
			r.onSurface = hit.hit && hit.distance <= p.reach;
			RE::NiPoint3 pos = r.onSurface ? hit.pos : origin + dir * std::min(p.reach, hit.hit ? hit.distance : p.reach);
			const bool   align = p.alignToSurface && r.onSurface;
			const auto   up = align ? hit.normal : RE::NiPoint3{ 0.0f, 0.0f, 1.0f };
			// OBND: rest the object's lowest point on the surface, not its origin.
			const float bottom = -static_cast<float>(base->boundData.boundMin.z);
			if (p.snap) {
				pos.x = std::round(pos.x / kGrid) * kGrid;
				pos.y = std::round(pos.y / kGrid) * kGrid;
			}
			pos += up * (bottom + p.lift);
			const float yaw = p.snap ? std::round(p.yawDeg / kRotStep) * kRotStep : p.yawDeg;
			r.rotDeg = align ? AnglesForNormal(up, yaw) : RE::NiPoint3{ 0.0f, 0.0f, WrapDeg(yaw) };
			r.pos = pos;
			r.hasPose = true;
			r.hasModel = ghost_.SetBase(base);
			ghost_.SetPose(r.pos, ToRad(r.rotDeg), 1.0f, r.onSurface);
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
		pl.label = BuildCatalog::Label(base);
		PlacementStore::GetSingleton()->Add(std::move(pl));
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
				UI::Widgets::Notify(UI::Tr(msg.c_str()));
			}
		}

		const ImGuiIO& io = ImGui::GetIO();
		const auto     queue = [](std::function<void()> a_fn) { Core::QueueMainTask(std::move(a_fn)); };

		// Keys (not while typing in a text field or while a dialog asks something).
		if (!io.WantTextInput && !UI::Widgets::IsDialogOpen()) {
			if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
				SetActive(false);
				return false;
			}
			if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
				EditParams([](Params& p) { p.yawDeg = 0.0f; p.lift = 0.0f; });
			}
			if (ImGui::IsKeyPressed(ImGuiKey_V, false)) {
				EditParams([](Params& p) { p.snap = !p.snap; });
			}
			if (ImGui::IsKeyPressed(ImGuiKey_N, false)) {
				EditParams([](Params& p) { p.alignToSurface = !p.alignToSurface; });
			}
			if (ImGui::IsKeyPressed(ImGuiKey_C, false)) {
				queue([this]() { CopyHovered(); });
			}
			if (ImGui::IsKeyPressed(ImGuiKey_X, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
				queue([this]() { RemoveHovered(); });
			}
			const auto recent = PlacementStore::GetSingleton()->Recent();
			for (int i = 0; i < 9; ++i) {
				if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false) && i < static_cast<int>(recent.size())) {
					base_.store(recent[i]);
				}
			}
		}

		// Mouse over the scene: wheel adjusts the pose, a click places.
		bool consumed = false;
		if (a_canInteract || a_freeLook) {
			if (io.MouseWheel != 0.0f && a_canInteract) {
				const float dir = io.MouseWheel > 0.0f ? 1.0f : -1.0f;
				const bool  fine = io.KeyCtrl;
				EditParams([&](Params& p) {
					if (io.KeyShift) {
						p.yawDeg = WrapDeg(p.yawDeg + dir * (fine ? 1.0f : kRotStep));
					} else if (io.KeyAlt) {
						p.lift += dir * (fine ? 1.0f : 8.0f);
					} else {
						p.reach = std::clamp(p.reach + dir * 100.0f, 150.0f, 6000.0f);
					}
				});
				consumed = true;
			}
			if (a_canInteract && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
				queue([this]() { PlaceCurrent(); });
				consumed = true;
			}
			if (!tickPending_.exchange(true)) {
				// Free look hides the cursor: aim with the middle of the screen.
				const float mx = a_freeLook ? a_viewW * 0.5f : a_mouseX;
				const float my = a_freeLook ? a_viewH * 0.5f : a_mouseY;
				queue([this, mx, my, a_viewW, a_viewH]() { Tick(mx, my, a_viewW, a_viewH); });
			}
		}
		return consumed || a_canInteract;
	}
}
